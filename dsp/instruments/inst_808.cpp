// SURGE 808: bajo monofonico de caja de ritmos. Un seno con caida de tono (el golpe), cola larga y saturacion.
//
// Es monofonico con memoria de las notas pisadas: si una nota empieza antes de que acabe la anterior, el tono RESBALA
// hasta ella sin volver a golpear, y al soltarla vuelve a la que siga pisada. Asi se escriben los glides: solapando
// notas en el piano roll.
#include "dsp/instruments/inst_engine.h"

namespace surge::inst {
namespace {

const char* const kModels[] = {"Limpio", "Saturado", "Roto", "Sub redondo", "Log drum", "Reese"};
enum Model { Clean, Warm, Broken, RoundSub, LogDrum, Reese, ModelCount };

enum P { Mdl, Glide, Length, Punch, Click, Drive, Harm, Tone, Attack, Release, Sustain, Width, Tune, Gain, Vel, PCount };
const FxParamInfo kPar[] = {
    choice("model", "Modelo", kModels, ModelCount),
    par("glide", "Glide", "ms", 0, 600, 90),
    par("length", "Duración", "ms", 80, 8000, 2400, FxScale::Log),
    par("punch", "Golpe", "%", 0, 100, 55),
    par("click", "Clic", "%", 0, 100, 20),
    par("drive", "Distorsión", "%", 0, 100, 30),
    par("harm", "Armónicos pares", "%", 0, 100, 30),
    par("tone", "Tono", "Hz", 80, 14000, 3200, FxScale::Log),
    par("attack", "Ataque", "ms", 0.3f, 80, 1.5f, FxScale::Log),
    par("release", "Al soltar", "ms", 5, 1500, 60, FxScale::Log),
    par("sustain", "Sostenido", "%", 0, 100, 0),
    par("width", "Anchura de los agudos", "%", 0, 100, 0),
    par("tune", "Afinación", "ct", -100, 100, 0),
    par("gain", "Volumen", "dB", -24, 12, 0),
    par("velocity", "Sensibilidad a la velocidad", "%", 0, 100, 45),
};
static_assert(sizeof kPar / sizeof kPar[0] == PCount);

const InstrumentInfo& info() {
    static const InstrumentInfo i{InstrumentType::Bass808, "bass808", "SURGE 808",
                                  "Bajo 808 con golpe, distorsión y glide: solapa dos notas y el tono resbala de una a otra",
                                  PCount, kPar};
    return i;
}

struct Held {
    int pitch;
    float vel;
    int64_t start, end;
    bool live;
};

// Un golpe: fase, envolvente y osciladores auxiliares. Hay dos: el que suena y el que se esta apagando al repicar.
struct Body {
    bool on = false;
    uint32_t ph = 0, ph2 = 0, ph3 = 0;
    int64_t t = 0;           // muestras desde el golpe
    float env = 0.0f;        // nivel actual de la cola
    float amp = 0.0f;        // nivel ya suavizado que oye el oscilador
    float fade = 1.0f, fadeK = 1.0f;
    float gain = 1.0f;       // por velocidad
    float inc = 0.0f;        // incremento de fase ya suavizado
    uint32_t rng = 1;
    bool punchy = true;
};

class Bass808 final : public InstEngine {
public:
    explicit Bass808(int sr) : InstEngine(sr), bank_(WaveBank::get()) {
        side_.allocate(int(0.012f * sr_) + 8);
    }

    void start(const NoteEvent& e, const InstParams& p) override {
        sync(p);
        if (!e.live) expire(e.start);
        const bool legato = heldN_ > 0 && cur_.on && !releasing_ && p[Glide] > 0.5f;
        if (heldN_ == kMaxHeld) removeHeld(0);
        held_[heldN_++] = {e.pitch, e.vel, e.start, e.end, e.live};
        const float vg = velGain(e.vel);
        if (legato) {
            glideTo(float(e.pitch), float(e.elapsed));
            cur_.gain = vg;
            cur_.env = std::max(cur_.env, 0.72f);  // un glide tardio no se queda sin fuerza
            return;
        }
        if (cur_.on) {
            old_ = cur_;
            old_.fadeK = std::exp(-1.0f / (0.0028f * sr_));
        }
        cur_ = Body{};
        cur_.on = true;
        cur_.t = e.elapsed;
        cur_.punchy = e.elapsed == 0;
        cur_.rng = e.seed;
        cur_.gain = vg;
        cur_.env = envAt(float(e.elapsed));
        releasing_ = false;
        pitch_ = from_ = to_ = float(e.pitch);
        glideT_ = glideLen_ = 0.0f;
        tick_ = 0;
        cur_.inc = targetInc(cur_);
    }
    void releaseLive(int pitch) override {
        for (int i = heldN_ - 1; i >= 0; --i)
            if (held_[i].live && (pitch < 0 || held_[i].pitch == pitch)) removeHeld(i);
        settle();
    }
    void releaseTimeline() override {
        bool any = false;
        for (int i = heldN_ - 1; i >= 0; --i)
            if (!held_[i].live) {
                removeHeld(i);
                any = true;
            }
        if (any) settle();
    }
    void reset() override {
        releaseTimeline();
        if (heldN_ == 0) cur_.on = old_.on = false;
        lp_.clear();
        lp2_.clear();
        dc_ = DcBlock{};
        side_.clear();
        hpSide_ = lift1_ = dirtHp_ = Pole{};
        quiet_ = 0;
    }
    int voices() const override { return cur_.on || old_.on || quiet_ > 0 ? 1 : 0; }

    void process(int64_t pos, int from, int to, const InstParams& p, float* L, float* R) override {
        sync(p);
        int i = from;
        while (i < to) {
            const int64_t now = pos + i;
            expire(now);
            if (!cur_.on && !old_.on && quiet_ <= 0) return;
            int m = std::min(to - i, kChunk);
            for (int k = 0; k < heldN_; ++k)
                if (!held_[k].live) m = int(std::min<int64_t>(m, held_[k].end - now));
            m = std::max(1, m);
            for (int k = 0; k < m; ++k) {
                // La cola de los filtros se cuenta por muestras: acaba en el mismo sitio con cualquier bloque.
                if (cur_.on || old_.on) quiet_ = int(0.05f * sr_);
                else if (--quiet_ <= 0) return;
                if (tick_ == 0) control();
                tick_ = (tick_ + 1) & (kCtl - 1);
                float x = 0.0f, level = 0.0f;
                if (cur_.on) {
                    x += body(cur_, incStep_, ampStep_);
                    level += cur_.amp;
                }
                if (old_.on) {
                    x += body(old_, 0.0f, 0.0f);
                    level += old_.amp * old_.fade;
                }
                float y = shape(x);
                y += lift_ * lift1_.high(liftA_, y);
                if (dirt_ > 0.0f) y += dirt_ * dirtHp_.high(liftA_, dirt(x, level));
                y += click();
                y = lp2_.low(lpK_, lp_.low(lpK_, y));
                y = dc_.run(y) * out_;
                side_.push(hpSide_.high(sideA_, y));
                const float s = width_ > 0.0f ? width_ * side_.at(sideDelay_) : 0.0f;
                L[i + k] += y + s;
                R[i + k] += y - s;
            }
            i += m;
        }
    }

private:
    static constexpr int kMaxHeld = 8;

    float velGain(float v) const { return (1.0f - velSens_) + velSens_ * v * v; }
    float envAt(float n) const { return sus_ + (1.0f - sus_) * std::pow(decK_, std::max(0.0f, n - holdN_)); }

    void sync(const InstParams& p) {
        if (ready_ && p == p_) return;
        p_ = p;
        ready_ = true;
        model_ = std::clamp(int(p[Mdl]), 0, int(ModelCount) - 1);
        decK_ = fall60(p[Length] * 1.5f, sr_);
        holdN_ = std::min(0.03f, p[Length] * 0.0002f) * sr_;
        relK_ = fall60(p[Release], sr_);
        atkA_ = glideCoef(p[Attack], sr_);
        sus_ = p[Sustain] * 0.01f;
        velSens_ = p[Vel] * 0.01f;
        const float d = p[Drive] * 0.01f;
        pre_ = model_ == Broken ? 1.2f + 5.5f * d : 0.7f + 9.0f * d * d + 2.6f * d;
        // Realce de los armonicos sobre la fundamental: lo que se oye en un altavoz pequeno.
        lift_ = (model_ == Broken ? 1.5f : model_ == Warm ? 1.2f : model_ == LogDrum ? 0.7f : 0.25f) * d;
        liftA_ = poleCoef(170.0f, sr_);
        bias_ = 0.55f * p[Harm] * 0.01f;
        dirt_ = (model_ == Broken ? 1.2f : model_ == Warm ? 1.7f : model_ == LogDrum || model_ == Reese ? 0.0f : 0.8f) * d;
        dirtIn_ = 4.0f + 12.0f * d;
        // Compensa el nivel: mas distorsion no debe sonar mucho mas fuerte.
        post_ = 1.0f / std::max(0.35f, std::tanh(pre_ * 0.8f));
        lpK_.set(p[Tone], 0.62f, sr_);
        out_ = 0.72f * dbGain(p[Gain]);
        width_ = 0.55f * p[Width] * 0.01f;
        sideDelay_ = int(0.0091f * sr_);
        sideA_ = poleCoef(420.0f, sr_);
        detune_ = p[Tune] * 0.01f;
        click_ = p[Click] * 0.01f;
        clickK_.set(3100.0f, 0.9f, sr_);
        reeseK_.set(std::clamp(p[Tone] * 0.35f, 120.0f, 2400.0f), 1.1f, sr_);
    }

    void removeHeld(int i) {
        for (int k = i; k + 1 < heldN_; ++k) held_[k] = held_[k + 1];
        --heldN_;
    }
    // Quita las notas que ya han terminado en 'now' y deja sonando la que toque.
    void expire(int64_t now) {
        bool any = false;
        for (int i = heldN_ - 1; i >= 0; --i)
            if (!held_[i].live && held_[i].end <= now) {
                removeHeld(i);
                any = true;
            }
        if (any) settle();
    }
    // Tras soltar notas: vuelve a la ultima que siga pisada o se apaga.
    void settle() {
        if (heldN_ == 0) {
            releasing_ = true;
            return;
        }
        const Held& h = held_[heldN_ - 1];
        if (float(h.pitch) != to_) glideTo(float(h.pitch), 0.0f);
    }
    void glideTo(float target, float elapsed) {
        from_ = pitch_;
        to_ = target;
        glideLen_ = std::max(1.0f, p_[Glide] * 0.001f * sr_);
        glideT_ = elapsed;
    }

    float targetInc(const Body& b) const {
        float st = pitch_ + detune_;
        const float ts = float(b.t) / sr_;
        float mult = 1.0f;
        if (b.punchy) {
            const float punch = p_[Punch] * 0.01f;
            if (model_ == LogDrum)  // cae casi una octava en unos 70 ms: el "tum" de madera
                mult += punch * (1.25f * std::exp(-ts / 0.028f) + 1.6f * std::exp(-ts / 0.004f));
            else
                mult += punch * (1.7f * std::exp(-ts / 0.017f) + 4.2f * std::exp(-ts / 0.0028f));
        }
        return noteHz(st) * mult / sr_;
    }

    void control() {
        if (glideT_ < glideLen_) {
            glideT_ += float(kCtl);
            const float x = clamp01(glideT_ / glideLen_);
            pitch_ = mix(from_, to_, x * x * (3.0f - 2.0f * x));  // arranca y llega suave
        } else {
            pitch_ = to_;
        }
        incStep_ = ampStep_ = 0.0f;
        saw_ = bank_.pick(WaveBank::Saw, noteHz(pitch_ + 1.0f) / sr_);
        if (cur_.on) {
            if (releasing_) cur_.env *= std::pow(relK_, float(kCtl));
            else if (float(cur_.t) >= holdN_) cur_.env = sus_ + (cur_.env - sus_) * std::pow(decK_, float(kCtl));
            const float want = cur_.env * cur_.gain;
            ampStep_ = (want - cur_.amp) * (1.0f - std::pow(1.0f - atkA_, float(kCtl))) / float(kCtl);
            incStep_ = (targetInc(cur_) - cur_.inc) / float(kCtl);
            if (cur_.env < 2e-4f && std::fabs(cur_.amp) < 4e-4f) cur_.on = false;
        }
        if (old_.on && old_.fade < 1e-4f) old_.on = false;
    }

    float body(Body& b, float incStep, float ampStep) {
        b.inc += incStep;
        b.amp += ampStep;
        b.fade *= b.fadeK;
        ++b.t;
        const uint32_t inc = uint32_t(int64_t(double(b.inc) * 4294967296.0));
        b.ph += inc;
        const float a = b.amp * b.fade;
        switch (model_) {
            case LogDrum: {
                // Seno mas un segundo parcial que se apaga pronto: madera hueca.
                const float ts = float(b.t) / sr_;
                b.ph2 += uint32_t(uint64_t(inc) * 11u / 5u);
                return a * (sinP(b.ph) + 0.30f * sinP(b.ph2) * std::exp(-ts / 0.045f));
            }
            case Reese: {
                b.ph2 += inc + inc / 190u;
                b.ph3 += inc - inc / 230u;
                const float s = waveAt(saw_, b.ph2) + waveAt(saw_, b.ph3);
                return a * (0.75f * sinP(b.ph) + 0.55f * reese_.low(reeseK_, s));
            }
            case RoundSub: return a * (0.92f * sinP(b.ph) + 0.10f * sinP(b.ph * 2u + 0x40000000u));
            default: return a * sinP(b.ph);
        }
    }

    float shape(float x) const {
        const float g = pre_;
        if (model_ == Broken) {
            // Pliega y recorta: armonicos altos de 808 roto.
            const float f = sinP(phaseOf(0.25f * std::clamp(x * g * 0.55f, -3.9f, 3.9f)));
            const float c = std::clamp(1.4f * (x * g * 0.5f + bias_ * 0.4f * x * x), -0.92f, 0.92f);
            return 0.9f * (0.42f * f + 0.58f * c);
        }
        const float b = bias_ * (model_ == Clean ? 0.5f : 1.0f);
        return softSat(g * x + b * g * x * x) * post_;
    }

    // En un movil no hay graves: el 808 se oye por sus armonicos. Saturando la onda ya nivelada, esos armonicos no se van
    // en cuanto baja la cola, como si llevara un compresor delante de la distorsion.
    float dirt(float x, float level) const {
        const float wave = x / (std::fabs(level) + 0.02f);
        return softSat(dirtIn_ * (wave + 0.5f * bias_)) * 1.25f * level / (0.25f + level);
    }

    float click() {
        if (!cur_.on || !cur_.punchy || click_ <= 0.0f) return 0.0f;
        const float ts = float(cur_.t) / sr_;
        if (ts > 0.02f) return 0.0f;
        const float n = clickF_.band(clickK_, noise1(cur_.rng));
        return cur_.gain * click_ * (1.1f * n * std::exp(-ts / 0.0016f) +
                                     0.35f * sinP(phaseOf(1450.0f * ts)) * std::exp(-ts / 0.0022f));
    }

    const WaveBank& bank_;
    InstParams p_{};
    bool ready_ = false;
    int model_ = 0;
    float decK_ = 1, holdN_ = 0, relK_ = 1, atkA_ = 1, sus_ = 0, velSens_ = 0, pre_ = 1, bias_ = 0, post_ = 1, out_ = 1;
    float width_ = 0, sideA_ = 0, detune_ = 0, click_ = 0, lift_ = 0, liftA_ = 0, dirt_ = 0, dirtIn_ = 1;
    int sideDelay_ = 1;
    SvfK lpK_, clickK_, reeseK_;
    Svf lp_, lp2_, clickF_, reese_;
    DcBlock dc_;
    Pole hpSide_, lift1_, dirtHp_;
    DelayLine side_;

    Held held_[kMaxHeld];
    int heldN_ = 0;
    Body cur_, old_;
    bool releasing_ = false;
    float pitch_ = 36, from_ = 36, to_ = 36, glideT_ = 0, glideLen_ = 0;
    float incStep_ = 0, ampStep_ = 0;
    int tick_ = 0, quiet_ = 0;
    const float* saw_ = nullptr;  // tabla del Reese para el tono actual
};

}  // namespace

EngineEntry bass808Entry() {
    static const std::vector<InstrumentPreset> presets = {
        preset(info(), "808_limpio", "808 limpio", {{"model", Clean}, {"drive", 16}, {"tone", 2200}, {"punch", 50}, {"length", 2600}}),
        preset(info(), "808_saturado", "808 saturado",
               {{"model", Warm}, {"drive", 46}, {"harm", 45}, {"tone", 4200}, {"punch", 60}, {"click", 28}, {"length", 2400}, {"width", 18}}),
        preset(info(), "808_roto", "808 roto",
               {{"model", Broken}, {"drive", 55}, {"harm", 30}, {"tone", 3600}, {"punch", 65}, {"click", 30}, {"length", 2000}, {"width", 30}}),
        preset(info(), "808_drill", "808 de drill",
               {{"model", Warm}, {"drive", 38}, {"harm", 35}, {"tone", 2600}, {"punch", 45}, {"glide", 130}, {"length", 3600}, {"sustain", 20}, {"release", 45}}),
        preset(info(), "808_corto", "808 corto y seco",
               {{"model", Warm}, {"drive", 40}, {"tone", 3000}, {"punch", 70}, {"click", 35}, {"length", 520}, {"release", 40}}),
        preset(info(), "sub_perreo", "Sub de perreo",
               {{"model", Warm}, {"drive", 30}, {"harm", 40}, {"tone", 1500}, {"punch", 25}, {"click", 6}, {"length", 1500}, {"sustain", 35}, {"release", 50}, {"glide", 45}}),
        preset(info(), "sub_redondo", "Sub redondo",
               {{"model", RoundSub}, {"drive", 12}, {"harm", 20}, {"tone", 900}, {"punch", 0}, {"click", 0}, {"attack", 5}, {"length", 4000}, {"sustain", 80}, {"release", 90}, {"glide", 60}}),
        preset(info(), "log_drum", "Log drum",
               {{"model", LogDrum}, {"drive", 34}, {"harm", 30}, {"tone", 2600}, {"punch", 75}, {"click", 22}, {"length", 620}, {"release", 70}, {"glide", 55}}),
        preset(info(), "reese_oscuro", "Reese oscuro",
               {{"model", Reese}, {"drive", 34}, {"harm", 20}, {"tone", 1300}, {"punch", 10}, {"click", 0}, {"attack", 6}, {"length", 6000}, {"sustain", 85}, {"release", 110}, {"glide", 90}, {"width", 40}}),
    };
    return {info(), presets};
}

std::unique_ptr<InstEngine> makeBass808(int sr) { return std::make_unique<Bass808>(sr); }

}  // namespace surge::inst
