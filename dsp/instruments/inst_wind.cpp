// SURGE Viento: flautas, silbido, tuba, charcheta, trombon, trompeta y acordeon.
//  - Flauta: pocos armonicos, soplo filtrado alrededor de la nota, ataque con "tu" y vibrato que entra despues.
//  - Metales: FM 1:1 donde el brillo sigue a la fuerza (asi se abre un metal de verdad) y varios musicos que no
//    atacan a la vez ni del todo afinados.
//  - Acordeon: lenguetas dobles algo desafinadas.
// Los modelos de una sola voz ligan: si dos notas se solapan, el tono pasa de una a otra sin volver a atacar.
#include "dsp/instruments/inst_engine.h"

namespace surge::inst {
namespace {

const char* const kModels[] = {"Flauta", "Flauta de pan", "Silbido", "Tuba", "Charcheta", "Trombón", "Trompeta", "Acordeón"};
enum Model { Flute, PanFlute, Whistle, Tuba, Horn, Trombone, Trumpet, Accordion, ModelCount };

struct ModelDef {
    int players;
    bool fm, mono;
    float idxLo, idxHi;       // indice de FM flojo y fuerte (metales)
    float fb;                 // realimentacion (vueltas): armonicos que caen suave, como los de un labio
    float h2, h3, h4;         // armonicos (flautas)
    float atk, dec, sus, rel; // ms, ms, 0..1, ms
    float over;               // el brillo se pasa un poco al atacar
    float vib, vibHz, trem;   // centesimas, Hz, parte de amplitud
    float breath, chiff;      // soplo continuo y del ataque
    float scoop;              // centesimas por debajo al atacar
    float cents, spreadMs;    // entre musicos
    float hp, lp;
    int modes;
    struct {
        float hz, q, g;
    } body[3];
    float gain;
};
const ModelDef kDefs[ModelCount] = {
    {1, false, true, 0, 0, 0, 0.42f, 0.13f, 0.05f, 46, 500, 0.88f, 95, 0, 11, 5.1f, 0.14f, 0.16f, 0.35f, 28, 0, 0, 180, 9000,
     1, {{1500, 1.0f, 0.15f}, {}, {}}, 1.0f},
    {1, false, true, 0, 0, 0, 0.18f, 0.16f, 0.03f, 30, 700, 0.72f, 130, 0, 9, 4.7f, 0.12f, 0.42f, 0.85f, 45, 0, 0, 200, 8000,
     1, {{1100, 1.1f, 0.20f}, {}, {}}, 1.05f},
    {1, false, true, 0, 0, 0, 0.04f, 0.012f, 0, 38, 700, 0.9f, 80, 0, 16, 5.6f, 0.08f, 0.09f, 0.18f, 60, 0, 0, 300, 9000,
     0, {{}, {}, {}}, 0.95f},
    {2, true, true, 0.6f, 1.9f, 0.105f, 0, 0, 0, 30, 420, 0.78f, 75, 0.35f, 3, 4.8f, 0.03f, 0.05f, 0.30f, 35, 4, 5, 34, 2400,
     3, {{118, 1.6f, 0.45f}, {265, 1.8f, 0.45f}, {620, 1.6f, 0.18f}}, 1.05f},
    {3, true, false, 0.8f, 2.4f, 0.10f, 0, 0, 0, 20, 260, 0.66f, 60, 0.45f, 5, 5.0f, 0.04f, 0.04f, 0.34f, 30, 7, 12, 130, 5200,
     3, {{430, 1.8f, 0.40f}, {900, 1.8f, 0.42f}, {2100, 1.6f, 0.16f}}, 0.85f},
    {2, true, false, 0.7f, 2.7f, 0.115f, 0, 0, 0, 34, 380, 0.82f, 90, 0.40f, 9, 5.0f, 0.05f, 0.04f, 0.30f, 45, 8, 14, 90, 6200,
     3, {{510, 1.8f, 0.42f}, {1350, 1.7f, 0.32f}, {2700, 1.8f, 0.12f}}, 0.82f},
    {2, true, false, 0.9f, 3.2f, 0.12f, 0, 0, 0, 22, 320, 0.82f, 75, 0.45f, 10, 5.4f, 0.05f, 0.035f, 0.30f, 35, 8, 11, 170, 9500,
     3, {{1150, 1.7f, 0.42f}, {2450, 1.9f, 0.32f}, {4300, 2.0f, 0.10f}}, 0.72f},
    {3, false, false, 0, 0, 0, 0, 0, 0, 28, 500, 0.92f, 70, 0, 3, 5.2f, 0.06f, 0.02f, 0.05f, 0, 13, 0, 150, 7200,
     3, {{880, 1.8f, 0.34f}, {2150, 1.6f, 0.30f}, {420, 2.0f, 0.20f}}, 0.80f},
};

enum P { Mdl, Attack, Release, Bright, Breath, Vib, Glide, Section, Scoop, Width, Drive, Gain, Vel, PCount };
const FxParamInfo kPar[] = {
    choice("model", "Modelo", kModels, ModelCount),
    par("attack", "Ataque", "%", 20, 500, 100, FxScale::Log),
    par("release", "Al soltar", "%", 20, 500, 100, FxScale::Log),
    par("bright", "Brillo", "%", 20, 250, 100, FxScale::Log),
    par("breath", "Soplo", "%", 0, 300, 100),
    par("vibrato", "Vibrato", "%", 0, 300, 100),
    par("glide", "Ligado", "ms", 5, 400, 42, FxScale::Log),
    par("section", "Sección (desafinación)", "%", 0, 300, 100),
    par("scoop", "Entrada desde abajo", "%", 0, 300, 100),
    par("width", "Anchura", "%", 0, 150, 100),
    par("drive", "Saturación", "%", 0, 100, 0),
    par("gain", "Volumen", "dB", -24, 12, 0),
    par("velocity", "Sensibilidad a la velocidad", "%", 0, 100, 65),
};
static_assert(sizeof kPar / sizeof kPar[0] == PCount);

const InstrumentInfo& info() {
    static const InstrumentInfo i{InstrumentType::Wind, "wind", "SURGE Viento",
                                  "Flautas, silbido, tuba, charcheta, trombón, trompeta y acordeón sintetizados", PCount, kPar};
    return i;
}

struct Player {
    uint32_t ph = 0, ph2 = 0, inc = 0, inc2 = 0;
    float cents = 0, gl = 1, gr = 1, on = 0, jit = 0, y1 = 0, y2 = 0;
    int late = 0;
};
struct WindVoice : VoiceBase {
    Player pl[3];
    Adsr env;
    float idx = 0, fb = 0, over = 0, overK = 1;
    float noise = 0, chiff = 0, chiffK = 1;
    float from = 60, glideN = 0, glideLen = 1;  // ligado
    float scoop = 0, scoopK = 1;
    uint32_t vph = 0, vinc = 0;
    Svf n1, n2, n3;
    SvfK k1, k2, k3;
    const float* tab = nullptr;
    uint32_t rng = 1;
    float amp = 1, lfo = 0;
};

class WindEngine final : public PolyEngine<WindEngine, WindVoice, 12> {
public:
    static constexpr float kPostTailMs = 40.0f;
    static constexpr bool kSameKeyCuts = false;

    explicit WindEngine(int sr) : PolyEngine(sr), bank_(WaveBank::get()) {}

    void begin(WindVoice& v, const NoteEvent& e, const InstParams& p) {
        const ModelDef& d = kDefs[model_];
        v.rng = e.seed;
        v.from = float(e.pitch);
        v.glideN = v.glideLen = 1;
        bool legato = false;
        if (d.mono && e.elapsed == 0)
            for (WindVoice& o : v_)
                if (&o != &v && o.on && !o.released && (o.live || o.end > e.start)) {
                    v.from = o.from + (float(o.pitch) - o.from) * clamp01(o.glideN / o.glideLen);
                    o.env.aR = fall60(60.0f, sr_);
                    o.env.off();
                    o.released = true;
                    legato = true;
                }
        if (legato) {
            v.glideLen = std::max(1.0f, p[Glide] * 0.001f * sr_ / kCtl);
            v.glideN = 0;
        }
        const float width = p[Width] * 0.01f, sec = p[Section] * 0.01f;
        for (int i = 0; i < d.players; ++i) {
            Player& q = v.pl[i];
            const float u = d.players > 1 ? 2.0f * float(i) / float(d.players - 1) - 1.0f : 0.0f;
            q = Player{};
            q.cents = d.cents * sec * (u + 0.2f * noise1(v.rng));
            q.ph = q.ph2 = d.fm ? 0u : nextRand(v.rng);
            q.late = e.elapsed > 0 ? 0 : int(d.spreadMs * 0.001f * sr_ * sec * rand01(v.rng));
            q.jit = 14.0f * sec * noise1(v.rng);
            const float pan = std::clamp(u * 0.55f * width, -1.0f, 1.0f);
            q.gl = std::min(1.0f, 1.0f - pan);
            q.gr = std::min(1.0f, 1.0f + pan);
        }
        v.env = Adsr{};
        v.env.set((legato ? 0.45f : 1.0f) * d.atk * p[Attack] * 0.01f * (1.25f - 0.4f * e.vel), d.dec, d.sus, d.rel * p[Release] * 0.01f, sr_);
        v.env.on();
        if (e.elapsed > 0) v.env.jump(float(e.elapsed));
        v.over = legato || e.elapsed > 0 ? 0.0f : d.over;
        v.overK = std::exp(-float(kCtl) / (0.055f * sr_));
        v.idx = 0;
        v.chiff = legato || e.elapsed > 0 ? 0.0f : d.chiff * (0.4f + 0.6f * e.vel);
        v.chiffK = fall60(120.0f, sr_);
        v.scoop = legato || e.elapsed > 0 ? 0.0f : -d.scoop * p[Scoop] * 0.01f * (0.7f + 0.3f * noise1(v.rng));
        v.scoopK = std::exp(-float(kCtl) / (0.028f * sr_));
        v.vph = nextRand(v.rng);
        v.vinc = phaseInc(d.vibHz * (0.95f + 0.1f * rand01(v.rng)), sr_ / kCtl);
        for (Svf* f : {&v.n1, &v.n2, &v.n3}) f->clear();
        const float vs = p[Vel] * 0.01f;
        v.amp = 0.34f * d.gain * ((1.0f - vs) + vs * std::pow(e.vel, 1.35f)) / std::sqrt(float(d.players));
        control(v, p);
    }

    void drop(WindVoice& v, const InstParams&) { v.env.off(); }

    int run(WindVoice& v, int n, const InstParams& p, float* l, float* r) {
        const ModelDef& d = kDefs[model_];
        const float breath = d.breath * p[Breath] * 0.01f;
        int i = 0;
        while (i < n) {
            const int ph = int(v.t & (kCtl - 1));
            if (ph == 0 && !control(v, p)) {
                v.on = false;
                return i;
            }
            const int m = std::min(n - i, kCtl - ph);
            for (int k = 0; k < m; ++k) {
                const float e = v.env.run();
                float x = 0, y = 0;
                for (int j = 0; j < d.players; ++j) {
                    Player& q = v.pl[j];
                    if (q.late > 0) {
                        --q.late;
                        continue;
                    }
                    q.on += (1.0f - q.on) * 0.004f;
                    float s;
                    if (d.fm) {
                        // El indice sube y baja con la envolvente: suave es redondo, fuerte es metal.
                        s = sinPm(q.ph, v.idx * e * sinP(q.ph2) * (1.0f / kTauF) + v.fb * e * (q.y1 + q.y2));
                        q.y2 = q.y1;
                        q.y1 = s;
                        q.ph2 += q.inc2;
                    } else if (model_ == Accordion) {
                        s = 0.62f * waveAt(v.tab, q.ph) + 0.35f * waveAt(v.tab, q.ph * 2u + 0x30000000u);
                    } else {
                        s = sinP(q.ph) + d.h2 * e * sinP(q.ph * 2u) + d.h3 * e * sinP(q.ph * 3u + 0x20000000u) + d.h4 * e * e * sinP(q.ph * 4u);
                    }
                    q.ph += q.inc;
                    s *= q.on;
                    x += s * q.gl;
                    y += s * q.gr;
                }
                const float air = breath * e + v.chiff;
                if (air > 1e-4f) {
                    v.chiff *= v.chiffK;
                    const float w = noise1(v.rng);
                    const float b = (1.9f * v.n1.band(v.k1, w) + 0.9f * v.n2.band(v.k2, w) + 0.35f * v.n3.high(v.k3, w)) * air;
                    x += b;
                    y += b;
                }
                const float g = e * v.amp * (1.0f + d.trem * v.lfo);
                l[i + k] += x * g;
                r[i + k] += y * g;
            }
            v.t += m;
            i += m;
        }
        return n;
    }

    void configure(const InstParams& p) {
        model_ = std::clamp(int(p[Mdl]), 0, int(ModelCount) - 1);
        const ModelDef& d = kDefs[model_];
        for (int i = 0; i < d.modes; ++i) bk_[i].set(d.body[i].hz, d.body[i].q, sr_);
        hpK_.set(d.hp, 0.7f, sr_);
        lpK_.set(std::min(20000.0f, d.lp * std::sqrt(p[Bright] * 0.01f)), 0.62f, sr_);
        const float dr = p[Drive] * 0.01f;
        pre_ = 1.0f + 6.0f * dr;
        inv_ = 1.0f / std::pow(pre_, 0.7f);
        out_ = dbGain(p[Gain]);
    }

    void post(int64_t, int n, const InstParams&, float* l, float* r) {
        const ModelDef& d = kDefs[model_];
        for (int k = 0; k < n; ++k) {
            float x = l[k], y = r[k];
            if (d.modes) {
                float a = 0, b = 0;
                for (int i = 0; i < d.modes; ++i) {
                    a += bL_[i].band(bk_[i], x) * d.body[i].g;
                    b += bR_[i].band(bk_[i], y) * d.body[i].g;
                }
                x = 0.45f * x + 1.5f * a;
                y = 0.45f * y + 1.5f * b;
            }
            if (pre_ > 1.0f) {
                x = softSat(x * pre_) * inv_;
                y = softSat(y * pre_) * inv_;
            }
            l[k] = lL_.low(lpK_, hL_.high(hpK_, x)) * out_;
            r[k] = lR_.low(lpK_, hR_.high(hpK_, y)) * out_;
        }
    }

private:
    bool control(WindVoice& v, const InstParams& p) {
        const ModelDef& d = kDefs[model_];
        v.level = v.env.v * v.amp;
        if (v.env.stage == Adsr::Idle) return false;
        const float ts = float(v.t) / sr_;
        v.lfo = sinP(v.vph) * clamp01((ts - 0.18f) / 0.45f) * std::min(1.5f, p[Vib] * 0.01f);
        v.vph += v.vinc;
        if (v.glideN < v.glideLen) v.glideN += 1.0f;
        const float x = clamp01(v.glideN / v.glideLen);
        const float pitch = v.from + (float(v.pitch) - v.from) * x * x * (3.0f - 2.0f * x);
        v.scoop *= v.scoopK;
        v.over *= v.overK;
        const float bright = p[Bright] * 0.01f;
        v.idx = mix(d.idxLo, d.idxHi, std::pow(v.vel, 1.2f)) * bright * (1.0f + v.over) * std::clamp(std::exp2(-(pitch - 58.0f) / 22.0f), 0.35f, 2.6f);
        // El doble de y1+y2 es la media por dos: por encima de 0,16 vueltas la realimentacion haria ruido.
        v.fb = std::min(0.155f, d.fb * (0.35f + 0.75f * v.vel) * std::sqrt(bright) * (1.0f + 0.3f * v.over)) * 0.5f * std::clamp(std::exp2(-(pitch - 72.0f) / 24.0f), 0.2f, 1.0f);
        const float base = noteHz(pitch) * (1.0f + (d.vib * v.lfo + v.scoop) * 5.7779e-4f);
        for (int j = 0; j < d.players; ++j) {
            Player& q = v.pl[j];
            q.jit *= v.scoopK;
            const float f = base * (1.0f + (q.cents + q.jit) * 5.7779e-4f);
            q.inc = uint32_t(int64_t(double(f) / sr_ * 4294967296.0));
            // La moduladora, dos centesimas mas alta: el timbre se mueve solo. En proporcion y no en hercios fijos,
            // porque la banda lateral que cae sobre la fundamental sube el doble: con 0,7 Hz la tuba sonaba 40
            // centesimas alta.
            q.inc2 = uint32_t(int64_t(double(f) * 1.0012 / sr_ * 4294967296.0));
        }
        if (model_ == Accordion) v.tab = bank_.pick(WaveBank::Saw, 2.05f * base / sr_);
        if ((v.t & 255) == 0 || v.t < kCtl) {
            v.k1.set(std::min(base, 0.4f * sr_), 9.0f, sr_);
            v.k2.set(std::min(2.0f * base, 0.4f * sr_), 7.0f, sr_);
            v.k3.set(3600.0f, 0.7f, sr_);
        }
        return true;
    }

    const WaveBank& bank_;
    int model_ = 0;
    float pre_ = 1, inv_ = 1, out_ = 1;
    SvfK bk_[3], hpK_, lpK_;
    Svf bL_[3], bR_[3], hL_, hR_, lL_, lR_;
};

}  // namespace

EngineEntry windEntry() {
    static const std::vector<InstrumentPreset> presets = {
        preset(info(), "flauta", "Flauta", {}),
        preset(info(), "flauta_pan", "Flauta de pan", {{"model", PanFlute}}),
        preset(info(), "flauta_oscura", "Flauta oscura", {{"bright", 55}, {"breath", 150}, {"vibrato", 130}, {"glide", 70}}),
        preset(info(), "silbido", "Silbido", {{"model", Whistle}, {"glide", 75}}),
        preset(info(), "tuba", "Tuba", {{"model", Tuba}, {"vibrato", 0}, {"width", 0}, {"glide", 30}}),
        preset(info(), "charcheta", "Charcheta", {{"model", Horn}, {"width", 120}}),
        preset(info(), "trombon", "Trombón", {{"model", Trombone}}),
        preset(info(), "trompeta", "Trompeta", {{"model", Trumpet}}),
        preset(info(), "acordeon", "Acordeón", {{"model", Accordion}}),
    };
    return {info(), presets};
}

std::unique_ptr<InstEngine> makeWind(int sr) { return std::make_unique<WindEngine>(sr); }

}  // namespace surge::inst
