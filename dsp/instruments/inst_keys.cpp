// SURGE Keys: campanas, laminas y pianos electricos. Cada modelo son hasta ocho parejas de FM (portadora y moduladora
// con su envolvente); con el indice a cero una pareja es un modo de una lamina, asi la kalimba y la campana comparten
// motor. El indice baja en los agudos para que las bandas laterales no pasen de la mitad de la frecuencia de muestreo.
#include "dsp/instruments/inst_engine.h"

namespace surge::inst {
namespace {

const char* const kModels[] = {"Campana de cristal", "Campana oscura", "Caja de música", "Celesta", "Kalimba", "Marimba",
                               "Vibráfono", "Piano eléctrico", "Piano eléctrico digital", "Órgano suave", "Pulsado digital", "Steel drum"};
enum Model { Crystal, DarkBell, MusicBox, Celesta, Kalimba, Marimba, Vibes, Rhodes, DxEp, Organ, DigiPluck, Steel, ModelCount };

struct Pair {
    float c, m, idx, idxMs;   // portadora, moduladora (veces la nota), indice (vueltas*2pi) y su caida
    float lvl, ms, pan;       // nivel, caida a -60 dB en Do4, lado
    float cents;              // desafinacion fija
};
struct ModelDef {
    int n;
    Pair p[8];
    float sustain;      // 0 se apaga solo, 1 organo
    float releaseMs;    // al soltar, si el parametro esta en 100 %
    float keyDecay;     // cuanto se acorta por octava hacia arriba
    float thump, thumpHz, thumpMs;  // golpe de la maza o del martillo
    float gain;
};
const ModelDef kDefs[ModelCount] = {
    // Campana de cristal: ataque FM brillante y cuerpo limpio.
    {6, {{1, 3, 2.0f, 420, 0.62f, 2600, 0, 0}, {1, 1, 0.35f, 900, 0.34f, 3200, -0.3f, 4}, {2, 7.01f, 1.5f, 150, 0.26f, 1200, 0.35f, -3},
         {4.02f, 1, 0.6f, 120, 0.14f, 620, -0.45f, 5}, {6.83f, 0, 0, 1, 0.07f, 300, 0.5f, 0}, {3, 0, 0, 1, 0.12f, 900, 0.2f, 2}},
     0, 700, 0.42f, 0.10f, 5200, 6, 0.74f},
    // Campana oscura: proporciones inarmonicas, para trap y drill.
    {6, {{1, 3.5f, 2.3f, 950, 0.55f, 3000, 0, 0}, {1, 1.4f, 1.1f, 1300, 0.36f, 2600, -0.25f, -5}, {2.0f, 0, 0, 1, 0.20f, 2100, 0.3f, 3},
         {2.76f, 0, 0, 1, 0.15f, 1100, -0.4f, 0}, {5.42f, 0, 0, 1, 0.09f, 480, 0.45f, 0}, {0.5f, 0, 0, 1, 0.16f, 3000, 0, 0}},
     0, 900, 0.36f, 0.12f, 2800, 8, 0.74f},
    {6, {{1, 4, 0.55f, 160, 0.66f, 1900, 0, 0}, {3.0f, 0, 0, 1, 0.16f, 800, 0.3f, 6}, {6.27f, 0, 0, 1, 0.15f, 320, -0.4f, 0},
         {11.6f, 0, 0, 1, 0.06f, 130, 0.5f, 0}, {1.0f, 0, 0, 1, 0.22f, 1700, -0.2f, 7}, {2.0f, 0, 0, 1, 0.10f, 1200, 0.2f, -6}},
     0, 800, 0.48f, 0.16f, 6500, 5, 0.85f},
    {5, {{1, 0, 0, 1, 0.72f, 1500, 0, 0}, {4.0f, 0, 0, 1, 0.20f, 520, 0.25f, 4}, {2.0f, 1, 0.5f, 200, 0.16f, 900, -0.25f, 0},
         {8.9f, 0, 0, 1, 0.07f, 170, 0.45f, 0}, {1.0f, 0, 0, 1, 0.18f, 1300, 0.3f, 5}},
     0, 500, 0.44f, 0.14f, 3600, 7, 0.86f},
    // Kalimba: lengueta con parciales muy separados y la caja.
    {5, {{1, 0, 0, 1, 0.82f, 980, 0, 0}, {5.42f, 0, 0, 1, 0.14f, 150, -0.2f, 0}, {2.0f, 1, 0.4f, 90, 0.16f, 420, 0.2f, 3},
         {8.93f, 0, 0, 1, 0.05f, 60, 0.3f, 0}, {1.0f, 0, 0, 1, 0.14f, 820, 0.35f, -6}},
     0, 420, 0.40f, 0.34f, 900, 16, 0.92f},
    {4, {{1, 0, 0, 1, 0.88f, 620, 0, 0}, {3.93f, 0, 0, 1, 0.24f, 190, -0.2f, 0}, {9.24f, 0, 0, 1, 0.09f, 60, 0.3f, 0},
         {2.0f, 0, 0, 1, 0.06f, 260, 0.2f, 4}},
     0, 300, 0.46f, 0.30f, 1100, 10, 0.96f},
    {4, {{1, 0, 0, 1, 0.84f, 3600, 0, 0}, {4.0f, 0, 0, 1, 0.20f, 900, 0.2f, 2}, {10.0f, 0, 0, 1, 0.05f, 160, -0.3f, 0},
         {1.0f, 0, 0, 1, 0.12f, 3200, -0.3f, 3}},
     0, 420, 0.40f, 0.16f, 1500, 9, 0.86f},
    // Piano electrico de varillas: fundamental casi pura, "campanita" corta y cuerpo que gruñe al tocar fuerte.
    {5, {{1, 1, 1.15f, 1500, 0.66f, 3300, 0, 0}, {1, 14.0f, 0.42f, 110, 0.22f, 700, 0.1f, 0}, {2, 1, 0.4f, 700, 0.15f, 1600, -0.2f, 2},
         {1, 0, 0, 1, 0.24f, 3600, 0.2f, -4}, {7.02f, 0, 0, 1, 0.05f, 210, 0.3f, 0}},
     0, 190, 0.40f, 0.12f, 1900, 8, 0.86f},
    {6, {{1, 14.0f, 0.95f, 200, 0.34f, 1500, -0.35f, -5}, {1, 1, 0.95f, 1300, 0.40f, 2800, 0.35f, 5}, {1, 1, 0.7f, 1700, 0.34f, 3000, -0.2f, 9},
         {2, 0, 0, 1, 0.08f, 1500, 0.3f, 4}, {1, 0, 0, 1, 0.20f, 3000, 0, 0}, {14.0f, 0, 0, 1, 0.025f, 160, 0.4f, 0}},
     0, 210, 0.42f, 0.05f, 4000, 5, 0.86f},
    {6, {{1, 0, 0, 1, 0.50f, 9000, 0, 0}, {2, 0, 0, 1, 0.34f, 9000, -0.2f, 1}, {3, 0, 0, 1, 0.18f, 9000, 0.2f, -1},
         {0.5f, 0, 0, 1, 0.26f, 9000, 0, 0}, {4, 0, 0, 1, 0.09f, 9000, 0.3f, 2}, {6, 0, 0, 1, 0.05f, 240, -0.3f, 0}},
     1, 90, 0.0f, 0.07f, 1700, 5, 0.66f},
    // Pulsado digital: el sonido corto y con cuerpo del pop y el perreo.
    {4, {{1, 2, 1.9f, 130, 0.60f, 640, 0, 0}, {1, 1, 0.8f, 220, 0.34f, 760, 0.3f, 6}, {2, 3, 0.9f, 70, 0.20f, 300, -0.35f, -5},
         {0.5f, 0, 0, 1, 0.18f, 420, 0, 0}},
     0, 180, 0.32f, 0.12f, 2600, 6, 0.88f},
    {6, {{1, 1, 0.7f, 380, 0.52f, 1300, 0, 0}, {2.0f, 1, 0.9f, 260, 0.42f, 1000, 0.2f, 5}, {3.01f, 0, 0, 1, 0.20f, 620, -0.3f, 0},
         {4.04f, 0, 0, 1, 0.14f, 420, 0.35f, 0}, {5.1f, 0, 0, 1, 0.07f, 240, -0.4f, 0}, {1.0f, 0, 0, 1, 0.16f, 1100, 0.3f, -7}},
     0, 320, 0.36f, 0.20f, 1300, 9, 0.80f},
};

enum P { Mdl, Decay, Bright, Attack, Release, Trem, TremHz, Chor, Wow, Thump, Width, Warm, Gain, Vel, PCount };
const FxParamInfo kPar[] = {
    choice("model", "Modelo", kModels, ModelCount),
    par("decay", "Duración", "%", 20, 300, 100),
    par("bright", "Brillo", "%", 0, 200, 100),
    par("attack", "Ataque", "ms", 0.5f, 400, 1.2f, FxScale::Log),
    par("release", "Al soltar", "%", 10, 400, 100),
    par("trem", "Trémolo", "%", 0, 100, 0),
    par("trem_hz", "Trémolo: velocidad", "Hz", 0.5f, 9, 4.8f),
    par("chorus", "Chorus", "%", 0, 100, 20),
    par("wow", "Cinta vieja", "%", 0, 100, 0),
    par("thump", "Golpe de la maza", "%", 0, 200, 100),
    par("width", "Anchura", "%", 0, 150, 100),
    par("warm", "Calidez", "%", 0, 100, 10),
    par("gain", "Volumen", "dB", -24, 12, 0),
    par("velocity", "Sensibilidad a la velocidad", "%", 0, 100, 70),
};
static_assert(sizeof kPar / sizeof kPar[0] == PCount);

const InstrumentInfo& info() {
    static const InstrumentInfo i{InstrumentType::Keys, "keys", "SURGE Keys",
                                  "Campanas, caja de música, kalimba, marimba, pianos eléctricos y órgano por FM y modos", PCount, kPar};
    return i;
}

struct KeyVoice : VoiceBase {
    int n = 0;
    uint8_t src[8];  // pareja de la tabla
    uint32_t pc[8], pm[8];
    uint32_t ic[8], im[8];
    float idx[8], ki[8], a[8], ka[8], gl[8], gr[8];
    float env = 0, envA = 1, rel = 1, relK = 1, amp = 1, sus = 0;
    float th = 0, thK = 1;
    Svf thF;
    uint32_t rng = 1;
};

class KeysEngine final : public PolyEngine<KeysEngine, KeyVoice, kInstVoices> {
public:
    static constexpr float kPostTailMs = 60.0f;
    static constexpr bool kSameKeyCuts = false;  // repetir una campana la deja sonar debajo

    explicit KeysEngine(int sr) : PolyEngine(sr) { chorus_.init(sr_, 0.63f, 180.0f); }

    void begin(KeyVoice& v, const NoteEvent& e, const InstParams& p) {
        const ModelDef& d = kDefs[model_];
        const float oct = (float(e.pitch) - 60.0f) / 12.0f;
        const float len = p[Decay] * 0.01f * std::exp2(-oct * d.keyDecay);
        const float f = noteHz(float(e.pitch));
        const float el = float(e.elapsed);
        const float width = p[Width] * 0.01f;
        v.rng = e.seed;
        // Las notas repetidas no crecen sin limite: la anterior de la misma tecla se apaga suave.
        for (KeyVoice& o : v_)
            if (&o != &v && o.on && o.pitch == e.pitch) o.relK = std::min(o.relK, fall60(260.0f, sr_)), o.released = true;
        v.n = 0;
        for (int i = 0; i < d.n; ++i) {
            const Pair& q = d.p[i];
            const float hz = f * q.c * ratioOf(q.cents * 0.01f);
            if (hz > 0.43f * sr_) continue;
            const int j = v.n++;
            v.src[j] = uint8_t(i);
            // Toda la energia lateral por debajo de 0,45 de la frecuencia de muestreo.
            const float room = q.m > 0 ? std::max(0.0f, (0.44f * sr_ - hz) / (f * q.m) - 1.0f) : 0.0f;
            const float scale = p[Bright] * 0.01f * (0.45f + 0.75f * e.vel) * std::clamp(std::exp2(-oct * 0.4f), 0.35f, 1.5f);
            v.idx[j] = std::min(q.idx * scale, room) / kTauF;
            v.ki[j] = fall60(q.idxMs * std::exp2(-oct * 0.35f), sr_);
            v.ka[j] = d.sustain > 0 && q.ms > 5000 ? 1.0f : fall60(q.ms * len, sr_);
            v.a[j] = q.lvl * (q.c > 1.5f && q.m == 0 ? mix(0.55f, 1.0f, e.vel) * std::min(1.4f, 0.5f + 0.5f * p[Bright] * 0.01f) : 1.0f);
            v.ic[j] = phaseInc(hz, sr_);
            v.im[j] = phaseInc(f * q.m, sr_);
            v.pc[j] = uint32_t(uint64_t(e.elapsed) * v.ic[j]);
            v.pm[j] = uint32_t(uint64_t(e.elapsed) * v.im[j]);
            if (e.elapsed > 0) {
                v.a[j] *= std::pow(v.ka[j], el);
                v.idx[j] *= std::pow(v.ki[j], el);
            }
            const float pan = std::clamp(q.pan * width, -1.0f, 1.0f);
            v.gl[j] = std::min(1.0f, 1.0f - pan);
            v.gr[j] = std::min(1.0f, 1.0f + pan);
        }
        v.env = 0;
        v.envA = glideCoef(p[Attack] * 0.6f, sr_);
        v.rel = 1;
        v.relK = 1;
        const float vs = p[Vel] * 0.01f;
        v.amp = d.gain * 0.5f * ((1.0f - vs) + vs * std::pow(e.vel, 1.5f));
        v.th = e.elapsed > 0 ? 0.0f : d.thump * p[Thump] * 0.01f * (0.3f + 0.7f * e.vel);
        v.thK = fall60(d.thumpMs * 2.0f, sr_);
        v.thF.clear();
    }

    void drop(KeyVoice& v, const InstParams& p) {
        v.relK = std::min(v.relK, fall60(kDefs[model_].releaseMs * p[Release] * 0.01f, sr_));
    }

    int run(KeyVoice& v, int n, const InstParams&, float* l, float* r) {
        int i = 0;
        while (i < n) {
            const int ph = int(v.t & (kCtl - 1));
            if (ph == 0 && !control(v)) {
                v.on = false;
                return i;
            }
            const int m = std::min(n - i, kCtl - ph);
            for (int k = 0; k < m; ++k) {
                float x = 0, y = 0;
                for (int j = 0; j < v.n; ++j) {
                    const float s = v.a[j] * (v.idx[j] > 1e-5f ? sinPm(v.pc[j], v.idx[j] * sinP(v.pm[j])) : sinP(v.pc[j]));
                    v.pc[j] += v.ic[j];
                    v.pm[j] += v.im[j];
                    v.a[j] *= v.ka[j];
                    v.idx[j] *= v.ki[j];
                    x += s * v.gl[j];
                    y += s * v.gr[j];
                }
                if (v.th > 1e-4f) {
                    const float t = v.thF.band(thK_, noise1(v.rng)) * v.th;
                    v.th *= v.thK;
                    x += t;
                    y += t;
                }
                v.env += v.envA * (1.0f - v.env);
                v.rel *= v.relK;
                const float g = v.env * v.rel * v.amp;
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
        thK_.set(kDefs[model_].thumpHz, 0.8f, sr_);
        tremInc_ = phaseInc(p[TremHz], sr_);
        warm_ = p[Warm] * 0.01f;
        wow_ = p[Wow] * 0.01f;
        out_ = dbGain(p[Gain]);
    }

    void post(int64_t pos, int n, const InstParams& p, float* l, float* r) {
        if (warm_ > 0) {
            // Un poco de asimetria: armonicos pares, como la pastilla de un piano electrico.
            const float g = 1.0f + 2.2f * warm_, b = 0.35f * warm_;
            for (int k = 0; k < n; ++k) {
                l[k] = dcL_.run(softSat(g * l[k] + b * g * l[k] * l[k])) / g * (1.0f + 0.6f * warm_);
                r[k] = dcR_.run(softSat(g * r[k] + b * g * r[k] * r[k])) / g * (1.0f + 0.6f * warm_);
            }
        }
        if (p[Chor] > 0) chorus_.run(pos, n, p[Chor] * 0.01f, 2.6f, l, r);
        const float tr = p[Trem] * 0.0045f;
        for (int k = 0; k < n; ++k) {
            float gl = out_, gr = out_;
            if (tr > 0) {
                const float s = sinP(lfoPhase(pos + k, tremInc_));  // de lado a lado
                gl *= 1.0f + tr * s;
                gr *= 1.0f - tr * s;
            }
            l[k] *= gl;
            r[k] *= gr;
        }
    }

private:
    bool control(KeyVoice& v) {
        float lv = 0;
        for (int j = 0; j < v.n; ++j) lv = std::max(lv, v.a[j]);
        v.level = lv * v.rel * v.amp;
        if (v.level < 6e-5f && v.t > 64) return false;
        if (wow_ > 0) {
            // Deriva lenta de cinta: todas las notas a la vez, segun el sitio de la cancion.
            const int64_t at = v.start + v.t;
            const float w = sinP(lfoPhase(at, wowA_)) * 0.7f + sinP(lfoPhase(at, wowB_)) * 0.3f;
            const float c = ratioOf(0.16f * wow_ * w);
            const float f = noteHz(float(v.pitch)) * c;
            const ModelDef& d = kDefs[model_];
            for (int j = 0; j < v.n; ++j) {
                const Pair& q = d.p[v.src[j]];
                v.ic[j] = phaseInc(f * q.c * ratioOf(q.cents * 0.01f), sr_);
            }
        }
        return true;
    }

    int model_ = 0;
    SvfK thK_;
    uint32_t tremInc_ = 0;
    const uint32_t wowA_ = phaseInc(0.55, sr_), wowB_ = phaseInc(3.1, sr_);
    float warm_ = 0, out_ = 1, wow_ = 0;
    DcBlock dcL_, dcR_;
    Chorus chorus_;
};

}  // namespace

EngineEntry keysEntry() {
    static const std::vector<InstrumentPreset> presets = {
        preset(info(), "campana_cristal", "Campana de cristal", {{"model", Crystal}, {"chorus", 25}}),
        preset(info(), "campana_oscura", "Campana oscura", {{"model", DarkBell}, {"bright", 80}, {"chorus", 30}}),
        preset(info(), "campana_hielo", "Campana de hielo", {{"model", Crystal}, {"bright", 150}, {"decay", 70}, {"chorus", 45}, {"width", 130}}),
        preset(info(), "caja_musica", "Caja de música", {{"model", MusicBox}, {"wow", 12}}),
        preset(info(), "celesta", "Celesta", {{"model", Celesta}}),
        preset(info(), "kalimba", "Kalimba", {{"model", Kalimba}, {"chorus", 12}}),
        preset(info(), "marimba", "Marimba", {{"model", Marimba}, {"chorus", 8}}),
        preset(info(), "vibrafono", "Vibráfono", {{"model", Vibes}, {"trem", 45}, {"trem_hz", 5.2f}, {"chorus", 10}}),
        preset(info(), "piano_electrico", "Piano eléctrico", {{"model", Rhodes}, {"trem", 25}, {"trem_hz", 4.2f}, {"chorus", 22}, {"warm", 28}}),
        preset(info(), "piano_electrico_lofi", "Piano eléctrico lo-fi",
               {{"model", Rhodes}, {"bright", 60}, {"trem", 15}, {"chorus", 25}, {"warm", 45}, {"wow", 55}}),
        preset(info(), "piano_electrico_digital", "Piano eléctrico digital", {{"model", DxEp}, {"chorus", 45}, {"warm", 6}}),
        preset(info(), "organo_suave", "Órgano suave", {{"model", Organ}, {"attack", 6}, {"chorus", 40}, {"warm", 20}, {"velocity", 40}}),
        preset(info(), "pulsado_digital", "Pulsado digital", {{"model", DigiPluck}, {"chorus", 25}}),
        preset(info(), "steel_drum", "Steel drum", {{"model", Steel}, {"chorus", 15}}),
    };
    return {info(), presets};
}

std::unique_ptr<InstEngine> makeKeys(int sr) { return std::make_unique<KeysEngine>(sr); }

}  // namespace surge::inst
