// SURGE Lead: sintetizador para melodias, pulsados, golpes de acorde y bajos. Osciladores sin aliasing con unisono
// estereo, sub, filtro de 24 dB por octava con su envolvente y saturacion.
// Con el glide a cero es polifonico; con glide es monofonico: al solapar dos notas el tono resbala, y al soltar la
// segunda vuelve a la primera si sigue pisada.
#include "dsp/instruments/inst_engine.h"

namespace surge::inst {
namespace {

const char* const kWaves[] = {"Sierra", "Cuadrada", "Triángulo", "Seno", "Pulso estrecho"};
enum WaveSel { WSaw, WSquare, WTri, WSine, WPulse, WCount };
const char* const kUnison[] = {"1 voz", "3 voces", "5 voces", "7 voces"};

enum P { Wv, Uni, Detune, Sub, Cutoff, Reso, EnvAmt, FDecay, Attack, Decay, Sustain, Release, Glide, Vib, Drive, Width, Chor, Gain, Vel, PCount };
const FxParamInfo kPar[] = {
    choice("wave", "Onda", kWaves, WCount),
    choice("unison", "Unísono", kUnison, 4),
    par("detune", "Desafinación", "ct", 0, 60, 12),
    par("sub", "Octava grave", "%", 0, 100, 0),
    par("cutoff", "Filtro: corte", "Hz", 60, 18000, 4200, FxScale::Log),
    par("reso", "Filtro: resonancia", "%", 0, 100, 12),
    par("env", "Filtro: envolvente", "%", 0, 100, 30),
    par("f_decay", "Filtro: caída", "ms", 10, 4000, 260, FxScale::Log),
    par("attack", "Ataque", "ms", 0.5f, 2000, 2, FxScale::Log),
    par("decay", "Caída", "ms", 20, 6000, 500, FxScale::Log),
    par("sustain", "Sostenido", "%", 0, 100, 70),
    par("release", "Al soltar", "ms", 10, 4000, 160, FxScale::Log),
    par("glide", "Glide (0 = polifónico)", "ms", 0, 500, 0),
    par("vibrato", "Vibrato", "ct", 0, 60, 6),
    par("drive", "Saturación", "%", 0, 100, 10),
    par("width", "Anchura", "%", 0, 100, 70),
    par("chorus", "Chorus", "%", 0, 100, 0),
    par("gain", "Volumen", "dB", -24, 12, 0),
    par("velocity", "Sensibilidad a la velocidad", "%", 0, 100, 60),
};
static_assert(sizeof kPar / sizeof kPar[0] == PCount && PCount <= kInstMaxParams);

const InstrumentInfo& info() {
    static const InstrumentInfo i{InstrumentType::Lead, "lead", "SURGE Lead",
                                  "Sintetizador de melodías, pulsados, acordes cortos y bajos, con unísono y glide", PCount, kPar};
    return i;
}

struct LeadVoice : VoiceBase {
    int n = 1;
    uint32_t ph[7], inc[7];
    float cents[7], gl[7], gr[7];
    uint32_t sph = 0, sinc = 0, vph = 0;
    const float* tab = nullptr;
    const float* tab2 = nullptr;
    Adsr env;
    float fenv = 1, fk = 1;
    SvfK k1, k2;
    Svf l1, l2, r1, r2;
    float from = 60, to = 60, cur = 60, glideN = 1, glideLen = 1;
    int back = -1;            // nota que sigue pisada debajo
    int64_t backAt = 0, backEnd = 0;
    uint32_t rng = 1;
    float amp = 1;
};

class LeadEngine final : public PolyEngine<LeadEngine, LeadVoice, kInstVoices> {
public:
    static constexpr float kPostTailMs = 40.0f;
    static constexpr bool kSameKeyCuts = false;

    explicit LeadEngine(int sr) : PolyEngine(sr), bank_(WaveBank::get()) { chorus_.init(sr_, 0.55f, 200.0f); }

    void start(const NoteEvent& e, const InstParams& p) override {
        if (p[Glide] > 0.5f) {
            for (LeadVoice& v : v_)
                if (v.on && !v.released && v.live == e.live && (v.live || v.end > e.start)) {
                    v.back = !v.live && v.end > e.end ? v.pitch : -1;
                    v.backAt = e.end;
                    v.backEnd = v.end;
                    v.pitch = e.pitch;
                    if (!v.live && v.back < 0) v.end = e.end;
                    glideTo(v, float(e.pitch), p, float(e.elapsed));
                    v.fenv = std::max(v.fenv, 0.55f);  // un poco de acento en la nota ligada
                    return;
                }
            // Monofonico: lo que quede sonando se apaga.
            for (LeadVoice& v : v_)
                if (v.on) v.env.aR = std::min(v.env.aR, fall60(35.0f, sr_)), v.env.off(), v.released = true;
        }
        PolyEngine::start(e, p);
    }

    void begin(LeadVoice& v, const NoteEvent& e, const InstParams& p) {
        v.rng = e.seed;
        v.n = 1 + 2 * std::clamp(int(p[Uni]), 0, 3);
        const float width = p[Width] * 0.01f;
        for (int i = 0; i < v.n; ++i) {
            const float u = v.n > 1 ? 2.0f * float(i) / float(v.n - 1) - 1.0f : 0.0f;
            v.cents[i] = p[Detune] * 0.5f * u * (1.0f + 0.1f * noise1(v.rng));
            const float pan = std::clamp((i & 1 ? 1.0f : -1.0f) * std::fabs(u) * width, -1.0f, 1.0f);
            v.gl[i] = std::sqrt(0.5f * (1.0f - pan)) * 1.414f;
            v.gr[i] = std::sqrt(0.5f * (1.0f + pan)) * 1.414f;
            v.ph[i] = v.n > 1 ? nextRand(v.rng) : 0u;
        }
        v.sph = 0;
        v.vph = 0;
        v.env = Adsr{};
        v.env.set(p[Attack], p[Decay], p[Sustain] * 0.01f, p[Release], sr_);
        v.env.on();
        v.fenv = 1;
        v.fk = fall60(p[FDecay] * 1.5f, sr_ / kCtl);
        if (e.elapsed > 0) {
            v.env.jump(float(e.elapsed));
            v.fenv = std::pow(v.fk, float(e.elapsed) / kCtl);
        }
        for (Svf* f : {&v.l1, &v.l2, &v.r1, &v.r2}) f->clear();
        v.from = v.to = v.cur = float(e.pitch);
        v.glideN = v.glideLen = 1;
        v.back = -1;
        const float vs = p[Vel] * 0.01f;
        v.amp = 0.30f * ((1.0f - vs) + vs * std::pow(e.vel, 1.4f)) / std::sqrt(float(v.n));
        control(v, p);
    }

    void drop(LeadVoice& v, const InstParams&) { v.env.off(); }

    int run(LeadVoice& v, int n, const InstParams& p, float* l, float* r) {
        const float sub = p[Sub] * 0.012f * std::sqrt(float(v.n));
        const int wave = int(p[Wv]);
        int i = 0;
        while (i < n) {
            const int ph = int(v.t & (kCtl - 1));
            if (ph == 0 && !control(v, p)) {
                v.on = false;
                return i;
            }
            const int m = std::min(n - i, kCtl - ph);
            for (int k = 0; k < m; ++k) {
                float x = 0, y = 0;
                for (int j = 0; j < v.n; ++j) {
                    float s;
                    if (wave == WSine) s = sinP(v.ph[j]);
                    else if (wave == WPulse) s = 0.8f * (waveAt(v.tab, v.ph[j]) - waveAt(v.tab, v.ph[j] + 0x38000000u));
                    else s = waveAt(v.tab, v.ph[j]);
                    v.ph[j] += v.inc[j];
                    x += s * v.gl[j];
                    y += s * v.gr[j];
                }
                if (sub > 0) {
                    const float s = sub * waveAt(v.tab2, v.sph);
                    v.sph += v.sinc;
                    x += s;
                    y += s;
                }
                const float e = v.env.run() * v.amp;
                x = v.l2.low(v.k2, v.l1.low(v.k1, x));
                y = v.r2.low(v.k2, v.r1.low(v.k1, y));
                l[i + k] += x * e;
                r[i + k] += y * e;
            }
            v.t += m;
            i += m;
        }
        return n;
    }

    void configure(const InstParams& p) {
        const float d = p[Drive] * 0.01f;
        drive_ = d;
        pre_ = 1.0f + 11.0f * d * d + 2.0f * d;
        inv_ = 1.0f / std::pow(pre_, 0.72f);
        out_ = dbGain(p[Gain]);
    }

    void post(int64_t pos, int n, const InstParams& p, float* l, float* r) {
        if (drive_ > 0)
            for (int k = 0; k < n; ++k) {
                l[k] = satL_.run(l[k] * pre_) * inv_;
                r[k] = satR_.run(r[k] * pre_) * inv_;
            }
        if (p[Chor] > 0) chorus_.run(pos, n, p[Chor] * 0.01f, 2.8f, l, r);
        for (int k = 0; k < n; ++k) {
            l[k] *= out_;
            r[k] *= out_;
        }
    }

private:
    void glideTo(LeadVoice& v, float target, const InstParams& p, float elapsed) {
        v.from = v.cur;
        v.to = target;
        v.glideLen = std::max(1.0f, p[Glide] * 0.001f * sr_ / kCtl);
        v.glideN = elapsed / kCtl;
    }

    bool control(LeadVoice& v, const InstParams& p) {
        v.level = v.env.v * v.amp;
        if (v.env.stage == Adsr::Idle) return false;
        if (v.back >= 0 && v.start + v.t >= v.backAt) {
            v.pitch = v.back;
            v.back = -1;
            glideTo(v, float(v.pitch), p, 0);
        }
        if (v.glideN < v.glideLen) v.glideN += 1.0f;
        const float x = clamp01(v.glideN / v.glideLen);
        v.cur = mix(v.from, v.to, x * x * (3.0f - 2.0f * x));
        const float ts = float(v.t) / sr_;
        const float vib = p[Vib] * clamp01((ts - 0.2f) / 0.4f) * sinP(phaseOf(5.4f * ts));
        const float base = noteHz(v.cur) * (1.0f + vib * 5.7779e-4f);
        for (int j = 0; j < v.n; ++j) v.inc[j] = uint32_t(int64_t(double(base * (1.0f + v.cents[j] * 5.7779e-4f)) / sr_ * 4294967296.0));
        v.sinc = v.inc[v.n / 2] >> 1;
        static constexpr int kBankWave[WCount] = {WaveBank::Saw, WaveBank::Square, WaveBank::Tri, WaveBank::Tri, WaveBank::Saw};
        v.tab = bank_.pick(kBankWave[std::clamp(int(p[Wv]), 0, int(WCount) - 1)], 1.03f * base / sr_);
        v.tab2 = bank_.pick(WaveBank::Square, 0.52f * base / sr_);
        v.fenv *= v.fk;
        // La envolvente abre hasta seis octavas; la fuerza y la nota tambien abren el filtro.
        const float cut = p[Cutoff] * std::exp2(0.06f * p[EnvAmt] * v.fenv * (0.5f + 0.5f * v.vel) + 0.35f * (v.cur - 60.0f) / 12.0f +
                                                0.8f * (v.vel - 0.75f));
        const float q = p[Reso] * 0.01f;
        v.k1.set(cut, 0.55f, sr_);
        v.k2.set(cut, 0.85f + 7.0f * q * q, sr_);
        return true;
    }

    const WaveBank& bank_;
    float drive_ = 0, pre_ = 1, inv_ = 1, out_ = 1;
    AdaaTanh satL_, satR_;
    Chorus chorus_;
};

}  // namespace

EngineEntry leadEntry() {
    static const std::vector<InstrumentPreset> presets = {
        preset(info(), "lead_perreo", "Lead de perreo",
               {{"wave", WSquare}, {"cutoff", 2600}, {"env", 28}, {"f_decay", 160}, {"decay", 320}, {"sustain", 55}, {"release", 90}, {"glide", 38}, {"vibrato", 9}, {"drive", 26}, {"width", 0}, {"chorus", 18}}),
        preset(info(), "lead_trap", "Lead de trap",
               {{"unison", 1}, {"detune", 11}, {"cutoff", 3400}, {"env", 22}, {"decay", 700}, {"sustain", 65}, {"release", 190}, {"glide", 65}, {"vibrato", 12}, {"drive", 22}, {"chorus", 25}}),
        preset(info(), "lead_flauta", "Flauta sintética",
               {{"wave", WTri}, {"cutoff", 3800}, {"env", 8}, {"attack", 14}, {"sustain", 85}, {"release", 180}, {"glide", 55}, {"vibrato", 16}, {"drive", 8}, {"width", 0}, {"chorus", 22}}),
        preset(info(), "lead_seno", "Seno con glide",
               {{"wave", WSine}, {"cutoff", 9000}, {"env", 0}, {"attack", 8}, {"sustain", 85}, {"release", 160}, {"glide", 70}, {"vibrato", 14}, {"drive", 18}, {"width", 0}, {"chorus", 20}}),
        preset(info(), "pluck_tropical", "Pulsado tropical",
               {{"unison", 1}, {"detune", 9}, {"cutoff", 900}, {"reso", 16}, {"env", 58}, {"f_decay", 190}, {"decay", 420}, {"sustain", 0}, {"release", 220}, {"drive", 14}, {"width", 80}}),
        preset(info(), "pluck_oscuro", "Pulsado oscuro",
               {{"wave", WSquare}, {"unison", 1}, {"detune", 7}, {"cutoff", 480}, {"reso", 22}, {"env", 46}, {"f_decay", 150}, {"decay", 360}, {"sustain", 0}, {"release", 200}, {"drive", 22}, {"chorus", 20}}),
        preset(info(), "pluck_pulso", "Pulsado brillante",
               {{"wave", WPulse}, {"unison", 1}, {"detune", 8}, {"cutoff", 1700}, {"env", 50}, {"f_decay", 130}, {"decay", 300}, {"sustain", 0}, {"release", 160}, {"drive", 12}, {"chorus", 25}}),
        preset(info(), "stab_house", "Golpe de acorde",
               {{"unison", 2}, {"detune", 18}, {"cutoff", 1500}, {"reso", 18}, {"env", 42}, {"f_decay", 230}, {"decay", 380}, {"sustain", 12}, {"release", 140}, {"drive", 20}, {"width", 100}}),
        preset(info(), "supersierra", "Supersierra",
               {{"unison", 3}, {"detune", 26}, {"sub", 14}, {"cutoff", 7200}, {"env", 14}, {"attack", 6}, {"decay", 1200}, {"sustain", 80}, {"release", 320}, {"drive", 10}, {"width", 100}, {"chorus", 12}}),
        preset(info(), "bajo_sinte", "Bajo sintético",
               {{"wave", WSaw}, {"sub", 8}, {"cutoff", 420}, {"reso", 18}, {"env", 34}, {"f_decay", 170}, {"decay", 500}, {"sustain", 70}, {"release", 70}, {"glide", 40}, {"vibrato", 0}, {"drive", 30}, {"width", 0}}),
        preset(info(), "bajo_pulsado", "Bajo pulsado",
               {{"wave", WSquare}, {"sub", 6}, {"cutoff", 300}, {"reso", 24}, {"env", 48}, {"f_decay", 120}, {"decay", 260}, {"sustain", 25}, {"release", 60}, {"vibrato", 0}, {"drive", 26}, {"width", 0}}),
    };
    return {info(), presets};
}

std::unique_ptr<InstEngine> makeLead(int sr) { return std::make_unique<LeadEngine>(sr); }

}  // namespace surge::inst
