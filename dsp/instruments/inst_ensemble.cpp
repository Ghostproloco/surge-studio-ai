// SURGE Conjuntos: secciones de cuerda, pads y coro. Una nota son varios musicos: cada oscilador tiene su afinacion, su
// deriva lenta, su vibrato y su sitio en el estereo, y por eso se oye una seccion y no un acorde de organo.
// El coro pasa la suma por los formantes de una vocal, que puede moverse de "u" a "a".
#include "dsp/instruments/inst_engine.h"

namespace surge::inst {
namespace {

const char* const kModels[] = {"Cuerdas", "Cuerdas cortas", "Cuerdas oscuras", "Pad cálido", "Pad ancho", "Pad de cristal",
                               "Coro", "Coro grave", "Voces suaves"};
enum Model { Strings, Spicc, DarkStr, WarmPad, WidePad, GlassPad, Choir, LowChoir, SoftVox, ModelCount };

struct BodyMode {
    float hz, q, g;
};
struct ModelDef {
    int osc;
    int wave;                 // WaveBank::Wave
    float cents;              // separacion total
    float cut, cutVel, key;   // corte (Hz en Do4), cuanto lo abre la fuerza, seguimiento del teclado
    float env, envMs;         // golpe de filtro al empezar
    float vib, vibHz;         // centesimas
    float air, airHz;         // roce del arco o aliento
    float octave;             // mezcla de la octava alta
    float atk, dec, sus, rel; // ms, ms, 0..1, ms (el ataque y el final los multiplica el parametro)
    float hp;
    int modes;
    BodyMode body[4];
    float gain;
    bool formant, low;        // coro; formantes de hombre
};
const ModelDef kDefs[ModelCount] = {
    {6, WaveBank::Saw, 17, 3300, 0.9f, 0.45f, 0.15f, 220, 9, 5.4f, 0.030f, 3600, 0, 95, 900, 0.86f, 260, 150,
     4, {{285, 2.2f, 0.30f}, {470, 2.5f, 0.35f}, {1150, 1.6f, 0.22f}, {2700, 1.3f, 0.30f}}, 0.92f, false, false},
    {6, WaveBank::Saw, 15, 3600, 1.1f, 0.45f, 0.9f, 90, 2, 5.4f, 0.075f, 3900, 0, 7, 430, 0.10f, 130, 150,
     4, {{285, 2.4f, 0.35f}, {470, 2.6f, 0.42f}, {1150, 1.6f, 0.25f}, {2700, 1.3f, 0.30f}}, 1.25f, false, false},
    {6, WaveBank::Saw, 19, 1250, 0.9f, 0.35f, 0.1f, 300, 8, 5.0f, 0.020f, 2600, 0, 140, 1200, 0.9f, 420, 85,
     3, {{190, 2.0f, 0.35f}, {340, 2.4f, 0.38f}, {780, 1.6f, 0.20f}, {0, 0, 0}}, 1.05f, false, false},
    {4, WaveBank::Saw, 16, 780, 0.8f, 0.35f, 0.5f, 1500, 2, 4.6f, 0.004f, 3000, 0, 320, 1800, 0.85f, 700, 60,
     0, {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}}, 1.10f, false, false},
    {7, WaveBank::Saw, 34, 2600, 0.8f, 0.35f, 0.7f, 1200, 1, 4.6f, 0.010f, 7000, 0.12f, 160, 1600, 0.85f, 520, 140,
     0, {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}}, 0.78f, false, false},
    {5, WaveBank::Tri, 14, 5200, 0.6f, 0.3f, 0.3f, 900, 3, 5.0f, 0.050f, 8200, 0.55f, 240, 2400, 0.72f, 900, 170,
     1, {{3300, 1.4f, 0.30f}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}}, 1.25f, false, false},
    {6, WaveBank::Saw, 24, 4300, 0.5f, 0.2f, 0, 100, 15, 5.5f, 0.055f, 2800, 0, 150, 900, 0.92f, 360, 130,
     0, {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}}, 2.3f, true, false},
    {6, WaveBank::Saw, 22, 3000, 0.5f, 0.2f, 0, 100, 12, 5.0f, 0.045f, 2200, 0, 190, 900, 0.92f, 460, 70,
     0, {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}}, 2.1f, true, true},
    {5, WaveBank::Soft, 18, 5200, 0.4f, 0.2f, 0, 100, 10, 5.2f, 0.16f, 3600, 0, 110, 1300, 0.8f, 520, 160,
     0, {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}}, 2.9f, true, false},
};

// Formantes de tres vocales (Hz, dB, ancho en Hz): agudas y graves.
struct Formant {
    float hz, db, bw;
};
const Formant kVowels[2][3][5] = {
    {{{330, 0, 90}, {700, -13, 100}, {2700, -26, 160}, {3700, -32, 190}, {4900, -44, 220}},      // u
     {{460, 0, 100}, {830, -8, 110}, {2830, -20, 160}, {3800, -23, 190}, {4900, -40, 220}},      // o
     {{800, 0, 120}, {1180, -5, 130}, {2900, -17, 170}, {3850, -19, 200}, {4950, -36, 230}}},    // a
    {{{300, 0, 80}, {600, -14, 90}, {2350, -24, 140}, {2850, -26, 160}, {3400, -34, 190}},
     {{400, 0, 85}, {760, -8, 95}, {2450, -20, 140}, {2850, -20, 160}, {3350, -32, 190}},
     {{620, 0, 100}, {1040, -5, 110}, {2550, -13, 150}, {2950, -14, 170}, {3350, -26, 190}}}};

enum P { Mdl, Attack, Release, Bright, Move, Detune, Vib, Vowel, Air, SubOct, Length, Width, Chor, Gain, Vel, PCount };
const FxParamInfo kPar[] = {
    choice("model", "Modelo", kModels, ModelCount),
    par("attack", "Ataque", "%", 5, 500, 100, FxScale::Log),
    par("release", "Al soltar", "%", 10, 500, 100, FxScale::Log),
    par("bright", "Brillo", "%", 20, 300, 100, FxScale::Log),
    par("move", "Movimiento", "%", 0, 100, 30),
    par("detune", "Desafinación", "%", 0, 250, 100),
    par("vibrato", "Vibrato", "%", 0, 250, 100),
    par("vowel", "Coro: vocal (u, o, a)", "%", 0, 100, 60),
    par("air", "Aire", "%", 0, 400, 100),
    par("sub", "Octava grave", "%", 0, 100, 0),
    par("length", "Sostenido", "%", 0, 200, 100),
    par("width", "Anchura", "%", 0, 150, 100),
    par("chorus", "Chorus", "%", 0, 100, 15),
    par("gain", "Volumen", "dB", -24, 12, 0),
    par("velocity", "Sensibilidad a la velocidad", "%", 0, 100, 60),
};
static_assert(sizeof kPar / sizeof kPar[0] == PCount);

const InstrumentInfo& info() {
    static const InstrumentInfo i{InstrumentType::Ensemble, "ensemble", "SURGE Conjuntos",
                                  "Secciones de cuerda, pads anchos y coro sintético con vocales", PCount, kPar};
    return i;
}

constexpr int kMaxOsc = 7;

struct EnsVoice : VoiceBase {
    int n = 0;
    uint32_t ph[kMaxOsc], inc[kMaxOsc], dph[kMaxOsc], dinc[kMaxOsc], vph[kMaxOsc], vinc[kMaxOsc];
    float cents[kMaxOsc], gl[kMaxOsc], gr[kMaxOsc], oct[kMaxOsc];
    uint32_t oph[kMaxOsc];
    uint32_t sph = 0, sinc = 0;
    const float* tab = nullptr;
    const float* tabO = nullptr;
    float baseHz = 440;
    Adsr env;
    float fenv = 0, fk = 1;
    SvfK k;
    Svf l1, l2, r1, r2, airL, airR;
    SvfK airK;
    uint32_t rng = 1;
    float amp = 1;
};

class EnsembleEngine final : public PolyEngine<EnsembleEngine, EnsVoice, kInstVoices> {
public:
    static constexpr float kPostTailMs = 90.0f;
    static constexpr bool kSameKeyCuts = false;

    explicit EnsembleEngine(int sr) : PolyEngine(sr), bank_(WaveBank::get()) { chorus_.init(sr_, 0.41f, 160.0f); }

    void begin(EnsVoice& v, const NoteEvent& e, const InstParams& p) {
        const ModelDef& d = kDefs[model_];
        v.rng = e.seed;
        v.n = d.osc;
        v.baseHz = noteHz(float(e.pitch));
        const float width = p[Width] * 0.01f;
        for (int i = 0; i < d.osc; ++i) {
            // Reparto parejo de afinaciones y de sitios (los extremos, uno a cada lado).
            const float u = d.osc > 1 ? 2.0f * float(i) / float(d.osc - 1) - 1.0f : 0.0f;
            v.cents[i] = 0.5f * d.cents * p[Detune] * 0.01f * (u + 0.18f * noise1(v.rng));
            const float side = (i & 1 ? 1.0f : -1.0f) * (0.35f + 0.65f * std::fabs(u)) * width;
            const float pan = std::clamp(side, -1.0f, 1.0f);
            v.gl[i] = std::sqrt(0.5f * (1.0f - pan)) * 1.414f;
            v.gr[i] = std::sqrt(0.5f * (1.0f + pan)) * 1.414f;
            v.ph[i] = nextRand(v.rng);
            v.oph[i] = nextRand(v.rng);
            v.dph[i] = nextRand(v.rng);
            v.dinc[i] = phaseInc(0.13f + 0.35f * rand01(v.rng), sr_ / kCtl);
            v.vph[i] = nextRand(v.rng);
            v.vinc[i] = phaseInc(d.vibHz * (0.92f + 0.16f * rand01(v.rng)), sr_ / kCtl);
        }
        v.sph = 0;
        const float at = d.atk * p[Attack] * 0.01f * (1.0f + 0.35f * (0.8f - e.vel));
        const float sus = clamp01(d.sus * p[Length] * 0.01f);
        v.env = Adsr{};
        v.env.set(at, d.dec * std::max(0.3f, p[Length] * 0.01f), sus, d.rel * p[Release] * 0.01f, sr_);
        v.env.on();
        v.fenv = 1;
        v.fk = fall60(d.envMs * 2.5f, sr_ / kCtl);
        if (e.elapsed > 0) {
            v.env.jump(float(e.elapsed));
            v.fenv = std::pow(v.fk, float(e.elapsed) / kCtl);
        }
        for (Svf* f : {&v.l1, &v.l2, &v.r1, &v.r2, &v.airL, &v.airR}) f->clear();
        v.airK.set(d.airHz, 0.8f, sr_);
        const float vs = p[Vel] * 0.01f;
        v.amp = 0.16f * d.gain * ((1.0f - vs) + vs * std::pow(e.vel, 1.3f)) / std::sqrt(float(d.osc));
        control(v, p);
    }

    void drop(EnsVoice& v, const InstParams&) { v.env.off(); }

    int run(EnsVoice& v, int n, const InstParams& p, float* l, float* r) {
        const ModelDef& d = kDefs[model_];
        const float air = d.air * p[Air] * 0.01f * 3.2f;
        const float sub = p[SubOct] * 0.008f;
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
                    float s = waveAt(v.tab, v.ph[j]);
                    v.ph[j] += v.inc[j];
                    if (d.octave > 0) {
                        s += d.octave * waveAt(v.tabO, v.oph[j]);
                        v.oph[j] += v.inc[j] * 2u + 40000u;
                    }
                    x += s * v.gl[j];
                    y += s * v.gr[j];
                }
                if (sub > 0) {
                    const float s = 2.0f * sub * sinP(v.sph);
                    v.sph += v.sinc;
                    x += s;
                    y += s;
                }
                if (air > 0) {
                    x += air * v.airL.band(v.airK, noise1(v.rng));
                    y += air * v.airR.band(v.airK, noise1(v.rng));
                }
                x = v.l2.low(v.k, v.l1.low(v.k, x));
                y = v.r2.low(v.k, v.r1.low(v.k, y));
                const float g = v.env.run() * v.amp;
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
        out_ = dbGain(p[Gain]);
        moveInc_ = phaseInc(0.071, sr_);
        for (float& a : fa_) a = -1.0f;
    }

    void post(int64_t pos, int n, const InstParams& p, float* l, float* r) {
        const ModelDef& d = kDefs[model_];
        for (int k = 0; k < n; ++k) {
            float x = l[k], y = r[k];
            if (d.formant) {
                if ((uint64_t(pos + k) & 63u) == 0 || fa_[0] < 0) setVowel(pos + k, p, d.low);
                float a = 0, b = 0;
                for (int i = 0; i < 5; ++i) {
                    a += fL_[i].band(fk_[i], x) * fa_[i];
                    b += fR_[i].band(fk_[i], y) * fa_[i];
                }
                // Un poco de la fuente sin formantes: cuerpo por debajo de la primera resonancia.
                x = a + 0.05f * x;
                y = b + 0.05f * y;
            } else if (d.modes) {
                float a = 0, b = 0;
                for (int i = 0; i < d.modes; ++i) {
                    a += bL_[i].band(bk_[i], x) * d.body[i].g;
                    b += bR_[i].band(bk_[i], y) * d.body[i].g;
                }
                x = 0.72f * x + a;
                y = 0.72f * y + b;
            }
            l[k] = hpL_.high(hpK_, x) * out_;
            r[k] = hpR_.high(hpK_, y) * out_;
        }
        if (p[Chor] > 0) chorus_.run(pos, n, p[Chor] * 0.01f, 3.0f, l, r);
    }

private:
    bool control(EnsVoice& v, const InstParams& p) {
        const ModelDef& d = kDefs[model_];
        v.level = v.env.v * v.amp;
        if (v.env.stage == Adsr::Idle) return false;
        const float ts = float(v.t) / sr_;
        const float grow = clamp01((ts - 0.12f) / 0.5f);  // el vibrato entra poco a poco
        const float vib = d.vib * p[Vib] * 0.01f * grow;
        const float drift = 3.5f * (0.4f + 0.012f * p[Move]);
        float top = 0;
        for (int j = 0; j < v.n; ++j) {
            const float c = v.cents[j] + vib * sinP(v.vph[j]) + drift * sinP(v.dph[j]);
            v.vph[j] += v.vinc[j];
            v.dph[j] += v.dinc[j];
            const float f = v.baseHz * (1.0f + c * 5.7779e-4f);
            v.inc[j] = uint32_t(int64_t(double(f) / sr_ * 4294967296.0));
            top = std::max(top, f);
        }
        v.sinc = v.inc[0] >> 1;
        v.tab = bank_.pick(d.wave, top / sr_);
        v.tabO = bank_.pick(d.wave, 2.02f * top / sr_);
        v.fenv *= v.fk;
        const int64_t at = v.start + v.t;
        const float slow = sinP(lfoPhase(at, moveInc_) + (v.seed & 0x3FFFFFFFu));
        const float open = 1.0f + d.cutVel * (v.vel - 0.6f) + d.env * v.fenv + 0.0055f * p[Move] * slow;
        const float cut = d.cut * p[Bright] * 0.01f * std::max(0.15f, open) * std::pow(v.baseHz / 261.6f, d.key);
        v.k.set(std::min(cut, 19000.0f), 0.62f, sr_);
        return true;
    }
    // Vocal del momento: la elegida, con un vaiven si hay movimiento.
    void setVowel(int64_t at, const InstParams& p, bool low) {
        float u = p[Vowel] * 0.02f + 0.006f * p[Move] * sinP(lfoPhase(at, moveInc_ * 2u));
        u = std::clamp(u, 0.0f, 2.0f);
        const int i = std::min(1, int(u));
        const float f = u - float(i);
        for (int k = 0; k < 5; ++k) {
            const Formant &a = kVowels[low][i][k], &b = kVowels[low][i + 1][k];
            const float hz = mix(a.hz, b.hz, f), bw = mix(a.bw, b.bw, f) * 1.5f;
            fk_[k].set(hz, hz / bw, sr_);
            fa_[k] = dbGain(mix(a.db, b.db, f)) * (k >= 2 ? std::sqrt(p[Bright] * 0.01f) : 1.0f);
        }
    }

    const WaveBank& bank_;
    int model_ = 0;
    float out_ = 1;
    uint32_t moveInc_ = 0;
    SvfK bk_[4], hpK_, fk_[5];
    float fa_[5] = {-1, 0, 0, 0, 0};
    Svf bL_[4], bR_[4], hpL_, hpR_, fL_[5], fR_[5];
    Chorus chorus_;
};

}  // namespace

EngineEntry ensembleEntry() {
    static const std::vector<InstrumentPreset> presets = {
        preset(info(), "cuerdas", "Cuerdas", {{"chorus", 10}}),
        preset(info(), "cuerdas_cortas", "Cuerdas cortas", {{"model", Spicc}, {"chorus", 5}}),
        preset(info(), "cuerdas_oscuras", "Cuerdas oscuras", {{"model", DarkStr}, {"chorus", 12}}),
        preset(info(), "pad_calido", "Pad cálido", {{"model", WarmPad}, {"chorus", 35}, {"move", 45}}),
        preset(info(), "pad_ancho", "Pad ancho", {{"model", WidePad}, {"chorus", 25}, {"move", 40}, {"width", 120}}),
        preset(info(), "pad_oscuro", "Pad oscuro", {{"model", WarmPad}, {"bright", 55}, {"sub", 25}, {"move", 60}, {"chorus", 40}}),
        preset(info(), "pad_cristal", "Pad de cristal", {{"model", GlassPad}, {"chorus", 40}, {"move", 40}}),
        preset(info(), "coro", "Coro", {{"model", Choir}, {"vowel", 70}, {"chorus", 20}}),
        preset(info(), "coro_oscuro", "Coro oscuro", {{"model", LowChoir}, {"vowel", 45}, {"bright", 75}, {"chorus", 25}}),
        preset(info(), "voces_suaves", "Voces suaves", {{"model", SoftVox}, {"vowel", 40}, {"move", 55}, {"chorus", 35}}),
    };
    return {info(), presets};
}

std::unique_ptr<InstEngine> makeEnsemble(int sr) { return std::make_unique<EnsembleEngine>(sr); }

}  // namespace surge::inst
