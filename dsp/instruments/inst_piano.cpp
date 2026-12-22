// SURGE Piano: piano por suma de parciales, con la fisica que hace que suene a piano y no a organo:
//  - cuerdas inarmonicas (los parciales se abren hacia arriba), mas en los extremos del teclado;
//  - el martillo pega a un octavo de la cuerda y cuanto mas fuerte, mas brillante;
//  - caida doble: un ataque que se va deprisa y una cola larga, con batidos entre las cuerdas de cada nota;
//  - golpe de madera de la tabla y roce del fieltro; imagen estereo que no toca los graves.
// Sumar parciales no tiene aliasing y permite entrar a mitad de una nota con su nivel exacto.
#include "dsp/instruments/inst_engine.h"

namespace surge::inst {
namespace {

const char* const kModels[] = {"Cola", "Vertical", "Fieltro"};
enum Model { Grand, Upright, Felt, ModelCount };

enum P { Mdl, Bright, Hammer, Decay, Damper, Detune, Wow, Width, Tone, Warm, Gain, Vel, PCount };
const FxParamInfo kPar[] = {
    choice("model", "Modelo", kModels, ModelCount),
    par("bright", "Brillo", "%", 0, 200, 100),
    par("hammer", "Golpe del martillo", "%", 0, 200, 100),
    par("decay", "Duración", "%", 20, 200, 100),
    par("damper", "Apagador", "ms", 30, 3000, 190, FxScale::Log),
    par("detune", "Desafinación entre cuerdas", "%", 0, 400, 100),
    par("wow", "Cinta vieja", "%", 0, 100, 0),
    par("width", "Anchura", "%", 0, 150, 100),
    par("tone", "Tono", "Hz", 500, 20000, 20000, FxScale::Log),
    par("warm", "Calidez", "%", 0, 100, 0),
    par("gain", "Volumen", "dB", -24, 12, 0),
    par("velocity", "Sensibilidad a la velocidad", "%", 0, 100, 75),
};
static_assert(sizeof kPar / sizeof kPar[0] == PCount);

const InstrumentInfo& info() {
    static const InstrumentInfo i{InstrumentType::Piano, "piano", "SURGE Piano",
                                  "Piano calculado parcial a parcial: cola, vertical y de fieltro", PCount, kPar};
    return i;
}

constexpr int kMaxOsc = 72;   // osciladores por nota (los parciales graves llevan dos)
constexpr int kKnock = 4;     // modos de la tabla armonica

struct PianoVoice : VoiceBase {
    int n = 0;
    alignas(16) float re[kMaxOsc], im[kMaxOsc], c[kMaxOsc], s[kMaxOsc], c0[kMaxOsc], s0[kMaxOsc], w[kMaxOsc], gl[kMaxOsc], gr[kMaxOsc];
    float kr[kKnock], ki[kKnock], kc[kKnock], ks[kKnock];
    float env = 0, envA = 1, rel = 1, relK = 1, amp = 1;
    float felt = 0, feltK = 1;
    Svf feltF;
    uint32_t rng = 1;
};

class PianoEngine final : public PolyEngine<PianoEngine, PianoVoice, kInstVoices> {
public:
    static constexpr float kPostTailMs = 30.0f;
    static constexpr bool kSameKeyCuts = false;

    explicit PianoEngine(int sr) : PolyEngine(sr) { feltK_.set(2100.0f, 0.7f, sr_); }

    void begin(PianoVoice& v, const NoteEvent& e, const InstParams& p) {
        const float key = float(e.pitch);
        const float f0 = noteHz(key);
        const float vel = e.vel;
        v.rng = noteSeed(e.pitch * 7919, e.pitch);  // la tecla suena siempre igual; lo que varia es la mano
        uint32_t hand = e.seed;
        for (PianoVoice& o : v_)  // la misma tecla: el martillo corta lo que quedaba
            if (&o != &v && o.on && o.pitch == e.pitch) o.relK = std::min(o.relK, fall60(70.0f, sr_)), o.released = true;

        const float inh = (model_ == Upright ? 1.7f : 1.0f) *
                          (7.5e-5f * std::exp(0.092f * (key - 40.0f)) + 2.2e-4f * std::exp(-0.11f * (key - 21.0f)));
        const float strike = model_ == Upright ? 0.135f : 0.122f;
        // Caida del brillo en dB por kHz: tocar fuerte endurece el fieltro.
        float slope = mix(17.0f, 6.2f, std::pow(vel, 0.8f)) * (model_ == Felt ? 1.75f : model_ == Upright ? 0.92f : 1.0f);
        slope /= std::max(0.15f, 0.25f + 0.75f * p[Bright] * 0.01f);
        const float t60 = 1000.0f * p[Decay] * 0.01f * (model_ == Felt ? 0.7f : model_ == Upright ? 0.75f : 1.0f) *
                          std::clamp(13.0f * std::exp2(-(key - 36.0f) / 17.0f), 0.5f, 18.0f);
        const float cents = 0.55f * p[Detune] * 0.01f * (model_ == Upright ? 1.9f : 1.0f);
        const float panKey = std::clamp((key - 62.0f) / 70.0f, -0.38f, 0.38f) * width_;
        const float el = float(e.elapsed);
        v.n = 0;
        float power = 0.0f;
        for (int k = 1; k <= 56 && v.n < kMaxOsc - 1; ++k) {
            const float fk = f0 * float(k) * std::sqrt(1.0f + inh * float(k) * float(k));
            if (fk > std::min(12500.0f, 0.44f * sr_)) break;
            const float kHz = fk * 0.001f;
            float a = std::fabs(std::sin(kPiF * float(k) * strike)) / std::pow(float(k), 0.32f);
            a *= dbGain(-slope * (fk - f0) * 0.001f * (1.0f - 0.028f * std::min(kHz, 9.0f)) + board(fk));
            a *= 1.0f + 0.22f * noise1(v.rng);
            if (a < 2e-5f && k > 6) continue;
            power += a * a;
            const float tk = t60 / (1.0f + 0.55f * kHz + 0.14f * kHz * kHz);
            // Diferencia entre lados por parcial, como dos microfonos; por debajo de 180 Hz, centrado.
            const float side = clamp01((fk - 180.0f) / 500.0f) * width_ * 0.42f * noise1(v.rng);
            const float gl = std::clamp(1.0f - panKey * clamp01(fk / 250.0f) + side, 0.0f, 1.6f);
            const float gr = std::clamp(1.0f + panKey * clamp01(fk / 250.0f) - side, 0.0f, 1.6f);
            // Signo al azar (fijo por tecla): todos los parciales empiezan en cero sin sumarse en un pico.
            if (nextRand(v.rng) & 64u) a = -a;
            const bool two = k <= 18;
            const float dt = cents * (0.6f + 0.8f * rand01(v.rng));
            addOsc(v, fk * ratioOf(-0.004f * dt), a * (two ? 0.74f : 1.0f), tk * (two ? 0.5f : 0.75f), gl, gr, el);
            if (two) addOsc(v, fk * ratioOf(0.008f * dt), a * 0.26f, tk * 1.8f, gl * 1.05f, gr * 0.97f, el);
        }
        while (v.n & 7) addOsc(v, 1.0f, 0.0f, 100.0f, 0, 0, 0);  // multiplo de 8 para sumar por grupos
        // Nivel parejo en todo el teclado.
        const float norm = 0.36f / std::sqrt(std::max(1e-6f, power)) * std::exp2(-(key - 60.0f) / 60.0f);
        const float vs = p[Vel] * 0.01f;
        v.amp = norm * ((1.0f - vs) + vs * std::pow(vel, 1.55f)) * (1.0f + 0.04f * noise1(hand));
        v.env = 0;
        v.envA = glideCoef(mix(1.6f, 0.35f, vel) * std::exp2(-(key - 60.0f) / 48.0f) * (model_ == Felt ? 3.0f : 1.0f), sr_);
        v.rel = v.relK = 1;
        // Golpe de la tabla: tres modos graves que se apagan en menos de una decima.
        static constexpr float hz[kKnock] = {86.0f, 137.0f, 211.0f, 344.0f}, dec[kKnock] = {150, 120, 85, 50};
        const float hm = e.elapsed > 0 ? 0.0f : p[Hammer] * 0.01f * (model_ == Felt ? 0.75f : model_ == Upright ? 1.25f : 0.8f);
        for (int j = 0; j < kKnock; ++j) {
            const float w = kTauF * hz[j] * (1.0f + 0.03f * noise1(hand)) / sr_, d = fall60(dec[j], sr_);
            v.kc[j] = std::cos(w) * d;
            v.ks[j] = std::sin(w) * d;
            v.kr[j] = 0;
            v.ki[j] = hm * 0.055f / std::max(0.2f, norm) * (0.5f + 0.5f * noise1(hand) * 0.4f);
        }
        v.felt = hm * (model_ == Felt ? 0.10f : 0.06f) / std::max(0.2f, norm);
        v.feltK = fall60(22.0f, sr_);
        v.feltF.clear();
    }

    void drop(PianoVoice& v, const InstParams& p) {
        if (v.pitch > 90) return;  // las cuerdas mas agudas no tienen apagador
        v.relK = std::min(v.relK, fall60(p[Damper] * std::clamp(std::exp2(-(float(v.pitch) - 60.0f) / 30.0f), 0.6f, 2.2f) * 1.6f, sr_));
    }

    int run(PianoVoice& v, int n, const InstParams&, float* l, float* r) {
        int i = 0;
        while (i < n) {
            const int ph = int(v.t & (kCtl - 1));
            if (ph == 0 && !control(v)) {
                v.on = false;
                return i;
            }
            const int m = std::min(n - i, kCtl - ph);
            for (int k = 0; k < m; ++k) {
                float xl[8] = {}, xr[8] = {};
                for (int j = 0; j < v.n; j += 8)
                    for (int q = 0; q < 8; ++q) {
                        const int o = j + q;
                        const float a = v.re[o] * v.c[o] - v.im[o] * v.s[o];
                        v.im[o] = v.re[o] * v.s[o] + v.im[o] * v.c[o];
                        v.re[o] = a;
                        xl[q] += v.im[o] * v.gl[o];
                        xr[q] += v.im[o] * v.gr[o];
                    }
                float x = (xl[0] + xl[4]) + (xl[1] + xl[5]) + (xl[2] + xl[6]) + (xl[3] + xl[7]);
                float y = (xr[0] + xr[4]) + (xr[1] + xr[5]) + (xr[2] + xr[6]) + (xr[3] + xr[7]);
                v.env += v.envA * (1.0f - v.env);
                x *= v.env;
                y *= v.env;
                if (v.felt > 1e-4f) {
                    float kn = v.feltF.band(feltK_, noise1(v.rng)) * v.felt;
                    v.felt *= v.feltK;
                    x += kn;
                    y += kn;
                }
                if (v.t < 24000) {
                    float kn = 0;
                    for (int j = 0; j < kKnock; ++j) {
                        const float a = v.kr[j] * v.kc[j] - v.ki[j] * v.ks[j];
                        v.ki[j] = v.kr[j] * v.ks[j] + v.ki[j] * v.kc[j];
                        v.kr[j] = a;
                        kn += a;
                    }
                    x += kn;
                    y += kn;
                }
                v.rel *= v.relK;
                const float g = v.amp * v.rel;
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
        width_ = p[Width] * 0.01f;
        wow_ = p[Wow] * 0.01f;
        warm_ = p[Warm] * 0.01f;
        toneOn_ = p[Tone] < 19000.0f;
        toneK_.set(p[Tone], 0.6f, sr_);
        out_ = dbGain(p[Gain]);
    }

    void post(int64_t, int n, const InstParams&, float* l, float* r) {
        const float g = 1.0f + 2.5f * warm_, inv = 1.0f / g * (1.0f + 0.9f * warm_);
        for (int k = 0; k < n; ++k) {
            if (warm_ > 0) {
                l[k] = softSat(l[k] * g) * inv;
                r[k] = softSat(r[k] * g) * inv;
            }
            if (toneOn_) {
                l[k] = toneL_.low(toneK_, l[k]);
                r[k] = toneR_.low(toneK_, r[k]);
            }
            l[k] *= out_;
            r[k] *= out_;
        }
    }

private:
    // Respuesta de la tabla armonica: cae por debajo de unos 100 Hz y ondula unos dB en el resto.
    static float board(float f) {
        const float x = std::log(f);
        const float low = -10.0f * std::log10(1.0f + std::pow(95.0f / f, 3.0f));
        return low + 2.2f * std::sin(5.1f * x + 1.0f) + 1.8f * std::sin(11.7f * x + 0.4f) + 1.3f * std::sin(23.1f * x);
    }
    void addOsc(PianoVoice& v, float hz, float a, float ms, float gl, float gr, float el) {
        const int j = v.n++;
        const float w = kTauF * hz / sr_, d = fall60(ms, sr_);
        const float ph = el > 0 ? std::fmod(w * el, kTauF) : 0.0f;
        const float g = el > 0 ? a * std::pow(d, el) : a;
        v.re[j] = g * std::cos(ph);
        v.im[j] = g * std::sin(ph);
        v.w[j] = w;
        v.c[j] = v.c0[j] = std::cos(w) * d;
        v.s[j] = v.s0[j] = std::sin(w) * d;
        v.gl[j] = gl;
        v.gr[j] = gr;
    }
    bool control(PianoVoice& v) {
        // Los parciales altos se callan antes: se dejan de calcular.
        while (v.n > 8) {
            float top = 0;
            for (int j = v.n - 8; j < v.n; ++j) top = std::max(top, std::fabs(v.re[j]) + std::fabs(v.im[j]));
            if (top > 2e-5f) break;
            v.n -= 8;
        }
        float lv = 0;
        for (int j = 0; j < 8; ++j) lv = std::max(lv, std::fabs(v.re[j]) + std::fabs(v.im[j]));
        v.level = lv * v.rel * v.amp;
        if (v.level < 2.5e-5f && v.t > 256) return false;
        if (wow_ > 0) {
            // Cinta vieja: gira un poco mas o menos cada parcial (rotacion pequena, sin senos por parcial).
            const int64_t at = v.start + v.t;
            const float e = 0.0095f * wow_ * (0.7f * sinP(lfoPhase(at, wowA_)) + 0.3f * sinP(lfoPhase(at, wowB_)));
            for (int j = 0; j < v.n; ++j) {
                const float d = v.w[j] * e;
                v.c[j] = v.c0[j] - v.s0[j] * d - 0.5f * d * d * v.c0[j];
                v.s[j] = v.s0[j] + v.c0[j] * d - 0.5f * d * d * v.s0[j];
            }
        }
        return true;
    }

    int model_ = 0;
    float width_ = 1, wow_ = 0, warm_ = 0, out_ = 1;
    bool toneOn_ = false;
    SvfK feltK_, toneK_;
    Svf toneL_, toneR_;
    const uint32_t wowA_ = phaseInc(0.55, sr_), wowB_ = phaseInc(3.1, sr_);
};

}  // namespace

EngineEntry pianoEntry() {
    static const std::vector<InstrumentPreset> presets = {
        preset(info(), "piano_cola", "Piano de cola", {}),
        preset(info(), "piano_pop", "Piano pop brillante", {{"bright", 150}, {"warm", 14}, {"width", 120}}),
        preset(info(), "piano_oscuro", "Piano oscuro", {{"bright", 45}, {"tone", 3800}, {"warm", 12}, {"damper", 320}}),
        preset(info(), "piano_vertical", "Piano vertical", {{"model", Upright}, {"detune", 140}}),
        preset(info(), "piano_fieltro", "Piano de fieltro", {{"model", Felt}, {"hammer", 130}, {"damper", 260}}),
        preset(info(), "piano_lofi", "Piano lo-fi",
               {{"model", Upright}, {"bright", 55}, {"tone", 2600}, {"wow", 55}, {"warm", 40}, {"detune", 160}, {"width", 60}}),
    };
    return {info(), presets};
}

std::unique_ptr<InstEngine> makePiano(int sr) { return std::make_unique<PianoEngine>(sr); }

}  // namespace surge::inst
