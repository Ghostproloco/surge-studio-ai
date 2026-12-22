// SURGE Transiciones: subidas, bajadas, impactos, plato al reves, ambiente de vinilo... Cada nota es un efecto y su
// LARGO manda: una subida de dos compases tarda dos compases y acaba justo al final de la nota.
#include "dsp/instruments/inst_engine.h"

namespace surge::inst {
namespace {

enum Kind { None, Impact, SubDrop, NoiseUp, ToneUp, SweepDown, Reverse, Whoosh, Vinyl, Rain, Horn, Siren };

Kind kindOf(int pitch) {
    switch (pitch) {
        case 36: return Impact;
        case 38: return SubDrop;
        case 40: return NoiseUp;
        case 41: return ToneUp;
        case 43: return SweepDown;
        case 45: return Reverse;
        case 47: return Whoosh;
        case 48: return Vinyl;
        case 50: return Rain;
        case 52: return Horn;
        case 53: return Siren;
        default: return None;
    }
}

enum P { Tone, Size, Tune, Width, Drive, Gain, Vel, PCount };
const FxParamInfo kPar[] = {
    par("tone", "Brillo", "%", 20, 200, 100, FxScale::Log),
    par("size", "Tamaño de la cola", "%", 20, 300, 100, FxScale::Log),
    par("tune", "Afinación", "st", -24, 24, 0),
    par("width", "Anchura", "%", 0, 100, 85),
    par("drive", "Saturación", "%", 0, 100, 10),
    par("gain", "Volumen", "dB", -24, 12, 0),
    par("velocity", "Sensibilidad a la velocidad", "%", 0, 100, 80),
};
static_assert(sizeof kPar / sizeof kPar[0] == PCount);

const InstrumentInfo& info() {
    static const InstrumentInfo i{InstrumentType::Fx, "fx", "SURGE Transiciones",
                                  "Subidas, caídas, impactos y ambientes: 36 impacto, 38 caída de sub, 40/41 subidas, 43 barrido, "
                                  "45 plato al revés, 48 vinilo. El largo de la nota manda",
                                  PCount, kPar};
    return i;
}

struct FxVoice : VoiceBase {
    Kind kind = None;
    float len = 48000;       // muestras hasta el final de la nota
    uint32_t ph[5], inc[5];
    float env = 0, a = 0, step = 0, rel = 1, relK = 1, amp = 1;
    float pop = 0, popK = 1, popPan = 0;
    int next = 0;
    int64_t offAt = 0;       // lluvia y vinilo: cuando se solto
    Svf fL, fR, gL, gR, hL, hR;
    SvfK f, g, h;
    const float* tab = nullptr;
    uint32_t rng = 1;
    float x = 0;             // 0..1 recorrido
};

class FxEngine final : public PolyEngine<FxEngine, FxVoice, 8> {
public:
    static constexpr float kPostTailMs = 20.0f;
    static constexpr bool kSameKeyCuts = false;

    explicit FxEngine(int sr) : PolyEngine(sr), bank_(WaveBank::get()) {}

    void start(const NoteEvent& e, const InstParams& p) override {
        if (kindOf(e.pitch) == None) return;
        PolyEngine::start(e, p);
    }

    void begin(FxVoice& v, const NoteEvent& e, const InstParams& p) {
        v.kind = kindOf(e.pitch);
        v.rng = e.seed;
        // En vivo no se sabe cuanto va a durar: dos segundos.
        v.len = e.end == INT64_MAX ? 2.0f * sr_ : float(std::max<int64_t>(e.end - e.start, int64_t(0.05f * sr_)));
        for (int i = 0; i < 5; ++i) {
            v.ph[i] = v.kind == ToneUp || v.kind == Horn ? nextRand(v.rng) : 0u;
            v.inc[i] = 0;
        }
        for (Svf* f : {&v.fL, &v.fR, &v.gL, &v.gR, &v.hL, &v.hR}) f->clear();
        v.env = 0;
        v.rel = v.relK = 1;
        v.step = 0;
        v.pop = v.kind == Impact && e.elapsed == 0 ? 1.0f : 0.0f;
        v.popK = std::exp(-1.0f / (0.012f * sr_));
        v.next = 0;
        const float vs = p[Vel] * 0.01f;
        v.amp = 0.5f * ((1.0f - vs) + vs * std::pow(e.vel, 1.4f));
        control(v, p);
        v.a = v.env;
    }

    void drop(FxVoice& v, const InstParams& p) {
        const float size = p[Size] * 0.01f;
        switch (v.kind) {
            case Impact: return;  // suena entero
            case SubDrop: v.relK = fall60(180.0f, sr_); break;
            case SweepDown: v.relK = fall60(400.0f * size, sr_); break;
            case Vinyl:
            case Rain: v.offAt = v.t; break;  // se funde en control(), a juego con la entrada de la siguiente
            case Horn:
            case Siren: v.relK = fall60(160.0f * size, sr_); break;
            default: v.relK = fall60(45.0f, sr_); break;  // las subidas cortan casi en seco
        }
    }

    int run(FxVoice& v, int n, const InstParams& p, float* l, float* r) {
        const float w = p[Width] * 0.01f, c = std::cos(w * 0.25f * kPiF), s = std::sin(w * 0.25f * kPiF);
        int i = 0;
        while (i < n) {
            const int ph = int(v.t & (kCtl - 1));
            if (ph == 0 && !control(v, p)) {
                v.on = false;
                return i;
            }
            // El paso se fija al empezar el tramo: asi da igual en cuantos bloques se parta.
            if (ph == 0) v.step = (v.env - v.a) / float(kCtl);
            const int m = std::min(n - i, kCtl - ph);
            for (int k = 0; k < m; ++k) {
                v.a += v.step;
                float x = 0, y = 0;
                sample(v, c, s, x, y);
                v.rel *= v.relK;
                const float g = v.a * v.rel * v.amp;
                l[i + k] += x * g;
                r[i + k] += y * g;
            }
            v.t += m;
            i += m;
        }
        return n;
    }

    void configure(const InstParams& p) {
        const float d = p[Drive] * 0.01f;
        pre_ = 1.0f + 5.0f * d;
        inv_ = 1.0f / std::pow(pre_, 0.65f);
        out_ = dbGain(p[Gain]);
    }
    void post(int64_t, int n, const InstParams&, float* l, float* r) {
        for (int k = 0; k < n; ++k) {
            l[k] = softSat(l[k] * pre_) * inv_ * out_;
            r[k] = softSat(r[k] * pre_) * inv_ * out_;
        }
    }

private:
    // Lluvia y vinilo son un fondo continuo: cada seccion de la cancion lleva su nota, y donde acaba una y empieza la
    // siguiente se cruzan con potencia constante para que no se note el cambio.
    static constexpr float kBedFade = 0.35f;
    float bed(const FxVoice& v, float ts) const {
        const float in = std::sin(0.5f * kPiF * std::min(1.0f, ts / kBedFade));
        if (!v.released) return in;
        return in * std::cos(0.5f * kPiF * std::min(1.0f, float(v.t - v.offAt) / (kBedFade * sr_)));
    }
    void tuneAll(FxVoice& v, std::initializer_list<float> hz) {
        int i = 0;
        for (float f : hz) v.inc[i++] = phaseInc(std::clamp(f, 5.0f, 0.4f * sr_), sr_);
    }

    void sample(FxVoice& v, float c, float s, float& x, float& y) {
        float ml = 0, mr = 0;
        const float n1 = noise1(v.rng), n2 = noise1(v.rng);
        const float nl = n1 * c + n2 * s, nr = n1 * c - n2 * s;
        switch (v.kind) {
            case Impact: {
                const float boom = sinP(v.ph[0]);
                v.ph[0] += v.inc[0];
                ml = v.fL.low(v.f, nl);
                mr = v.fR.low(v.f, nr);
                const float b = 1.25f * boom + 0.9f * v.pop * n1;  // pop: el chasquido del principio
                v.pop *= v.popK;
                x = b + 1.5f * ml * v.x;
                y = b + 1.5f * mr * v.x;
                return;
            }
            case SubDrop:
                x = y = softSat(1.8f * sinP(v.ph[0])) * 0.9f;
                v.ph[0] += v.inc[0];
                return;
            case NoiseUp:
            case SweepDown:
            case Whoosh:
                x = 1.7f * v.gL.high(v.g, v.fL.low(v.f, nl)) + 0.8f * v.hL.band(v.h, nl);
                y = 1.7f * v.gR.high(v.g, v.fR.low(v.f, nr)) + 0.8f * v.hR.band(v.h, nr);
                return;
            case ToneUp:
                for (int i = 0; i < 5; ++i) {
                    const float q = waveAt(v.tab, v.ph[i]);
                    v.ph[i] += v.inc[i];
                    const float pan = (float(i) - 2.0f) * 0.4f * s;
                    ml += q * (1.0f - pan);
                    mr += q * (1.0f + pan);
                }
                x = 0.30f * v.fL.low(v.f, ml) + 0.5f * v.gL.high(v.g, nl) * v.x;
                y = 0.30f * v.fR.low(v.f, mr) + 0.5f * v.gR.high(v.g, nr) * v.x;
                return;
            case Reverse:
                x = 1.6f * v.gL.high(v.g, v.fL.low(v.f, nl));
                y = 1.6f * v.gR.high(v.g, v.fR.low(v.f, nr));
                return;
            case Vinyl: {
                // Chasquidos sueltos, siseo suave y un poco de zumbido grave.
                if (--v.next <= 0) {
                    v.next = int(sr_ * (0.012f + 0.19f * rand01(v.rng) * rand01(v.rng)));
                    const float z = rand01(v.rng);
                    v.pop = 0.10f + 0.9f * z * z * z * z;
                    v.popPan = noise1(v.rng) * s;
                    v.popK = fall60(1.2f + 3.0f * rand01(v.rng), sr_);
                }
                const float q = noise1(v.rng) * v.pop;
                v.pop *= v.popK;
                const float a = v.fL.band(v.f, q * (1.0f - v.popPan)), b = v.fR.band(v.f, q * (1.0f + v.popPan));
                x = 1.5f * a + 0.045f * v.gL.low(v.g, nl);
                y = 1.5f * b + 0.045f * v.gR.low(v.g, nr);
                return;
            }
            case Rain: {
                if (--v.next <= 0) {
                    v.next = int(sr_ * 0.0016f * (0.2f + 2.4f * rand01(v.rng)));
                    v.pop = 0.25f + 0.75f * rand01(v.rng);
                    v.popPan = noise1(v.rng) * s;
                    v.popK = fall60(2.0f, sr_);
                }
                const float q = noise1(v.rng) * v.pop;
                v.pop *= v.popK;
                x = 0.7f * v.fL.band(v.f, q * (1.0f - v.popPan)) + 0.12f * v.gL.low(v.g, nl);
                y = 0.7f * v.fR.band(v.f, q * (1.0f + v.popPan)) + 0.12f * v.gR.low(v.g, nr);
                return;
            }
            default:  // bocina y sirena
                for (int i = 0; i < 5; ++i) {
                    if (!v.inc[i]) continue;
                    const float q = waveAt(v.tab, v.ph[i]);
                    v.ph[i] += v.inc[i];
                    const float pan = (float(i) - 2.0f) * 0.25f * s;
                    ml += q * (1.0f - pan);
                    mr += q * (1.0f + pan);
                }
                x = 0.34f * v.fL.low(v.f, ml);
                y = 0.34f * v.fR.low(v.f, mr);
                return;
        }
    }

    // Nivel, tono y filtros del momento. v.env es el nivel al que hay que llegar en el siguiente tramo.
    bool control(FxVoice& v, const InstParams& p) {
        const float tone = p[Tone] * 0.01f, size = p[Size] * 0.01f, tune = ratioOf(p[Tune]);
        const float ts = float(v.t) / sr_, u = clamp01(float(v.t) / v.len);
        v.level = v.a * v.rel * v.amp;
        if ((v.rel < 1e-4f) || (v.kind == Impact && ts > 0.1f && v.env < 1e-4f)) return false;
        if ((v.kind == Vinyl || v.kind == Rain) && v.released && float(v.t - v.offAt) > kBedFade * sr_) return false;
        switch (v.kind) {
            case Impact: {
                v.env = ts < 0.001f ? 1.0f : std::exp(-ts / (0.62f * size));
                tuneAll(v, {(36.0f + 62.0f * std::exp(-ts / 0.09f) + 150.0f * std::exp(-ts / 0.012f)) * tune});
                v.x = std::exp(-ts / (0.9f * size)) * 0.8f;
                v.f.set(std::min(9000.0f, (350.0f + 6500.0f * std::exp(-ts / 0.16f)) * tone), 0.6f, sr_);
                break;
            }
            case SubDrop:
                v.env = std::min(1.0f, ts / 0.004f) * (1.0f - 0.55f * u);
                tuneAll(v, {(27.0f + 105.0f * std::pow(1.0f - u, 2.2f)) * tune});
                break;
            case NoiseUp: {
                v.env = 0.015f + 0.8f * std::pow(u, 1.9f);
                const float hz = 320.0f * std::pow(34.0f, u) * tone;
                v.f.set(std::min(17000.0f, hz * 2.4f), 0.8f, sr_);
                v.g.set(hz * 0.55f, 0.8f, sr_);
                v.h.set(std::min(15000.0f, hz * 1.4f), 5.0f, sr_);
                break;
            }
            case ToneUp: {
                // Sube una octava con el pulso cada vez mas rapido.
                const float f = 174.6f * tune * std::exp2(std::pow(u, 1.4f));
                tuneAll(v, {f * 0.994f, f * 1.006f, f * 1.498f, f * 2.004f, f * 2.991f});
                v.tab = bank_.pick(WaveBank::Saw, 3.1f * f / sr_);
                const float beats = 0.5f * v.len / sr_ * (u + 1.6f * u * u * u) * 4.0f;
                const float gate = 0.55f + 0.45f * sinP(phaseOf(beats - 0.25f));
                v.env = (0.05f + 0.75f * std::pow(u, 1.5f)) * mix(1.0f, gate, 0.75f);
                v.x = u * u;
                v.f.set(std::min(15000.0f, 420.0f * std::pow(26.0f, u) * tone), 0.9f, sr_);
                v.g.set(2500.0f + 4000.0f * u, 0.7f, sr_);
                break;
            }
            case SweepDown: {
                v.env = std::min(1.0f, ts / 0.004f) * std::pow(1.0f - 0.94f * u, 1.7f);
                const float hz = 11000.0f * std::pow(0.028f, u) * tone;
                v.f.set(std::min(17000.0f, hz * 1.6f), 0.8f, sr_);
                v.g.set(hz * 0.35f, 0.7f, sr_);
                v.h.set(std::min(15000.0f, hz), 3.5f, sr_);
                break;
            }
            case Reverse: {
                v.env = 0.9f * std::exp(-(1.0f - u) * 5.2f);
                v.f.set(std::min(16000.0f, (3800.0f + 11000.0f * u) * tone), 0.7f, sr_);
                v.g.set(2600.0f, 0.7f, sr_);
                break;
            }
            case Whoosh: {
                const float b = std::sin(kPiF * std::pow(u, 1.5f));
                v.env = 0.8f * b * b;
                const float hz = (500.0f + 5200.0f * b) * tone;
                v.f.set(hz * 2.0f, 0.8f, sr_);
                v.g.set(hz * 0.5f, 0.8f, sr_);
                v.h.set(hz, 3.0f, sr_);
                break;
            }
            case Vinyl:
                v.env = bed(v, ts);
                v.f.set(2600.0f * tone, 0.55f, sr_);
                v.g.set(5200.0f * tone, 0.6f, sr_);
                break;
            case Rain:
                v.env = bed(v, ts);
                v.f.set(4600.0f * tone, 0.6f, sr_);
                v.g.set(1300.0f * tone, 0.6f, sr_);
                break;
            case Horn: {
                // Acorde de bocina de fiesta: ataque duro y caida de tono al final.
                const float f = 466.2f * tune * (1.0f - 0.10f * std::pow(u, 6.0f)) * (1.0f + 0.04f * std::exp(-ts / 0.015f));
                tuneAll(v, {f * 0.5f, f, f * 1.007f, f * 1.189f, f * 1.498f});
                v.tab = bank_.pick(WaveBank::Saw, 1.52f * f / sr_);
                v.env = std::min(1.0f, ts / 0.006f) * 0.75f;
                v.f.set(std::min(9000.0f, 4200.0f * tone), 0.8f, sr_);
                break;
            }
            default: {
                const float f = 720.0f * tune * std::exp2(0.55f * sinP(phaseOf(1.6f * ts - 0.25f)));
                tuneAll(v, {f * 0.997f, f * 1.003f});
                v.tab = bank_.pick(WaveBank::Square, 1.01f * f / sr_);
                v.env = std::min(1.0f, ts / 0.02f) * 0.55f;
                v.f.set(3200.0f * tone, 0.8f, sr_);
                break;
            }
        }
        return true;
    }

    const WaveBank& bank_;
    float pre_ = 1, inv_ = 1, out_ = 1;
};

}  // namespace

EngineEntry fxEntry() {
    static const std::vector<InstrumentPreset> presets = {
        preset(info(), "transiciones", "Transiciones", {}),
        preset(info(), "transiciones_suaves", "Transiciones suaves", {{"tone", 60}, {"drive", 0}}),
        preset(info(), "transiciones_duras", "Transiciones duras", {{"tone", 135}, {"drive", 40}, {"size", 130}}),
        preset(info(), "ambiente_vinilo", "Ambiente de vinilo", {{"tone", 85}, {"drive", 0}}),
    };
    return {info(), presets};
}

std::unique_ptr<InstEngine> makeFx(int sr) { return std::make_unique<FxEngine>(sr); }

const char* fxNoteName(int pitch) {
    switch (kindOf(pitch)) {
        case Impact: return "Impacto";
        case SubDrop: return "Caída de sub";
        case NoiseUp: return "Subida de ruido";
        case ToneUp: return "Subida con tono";
        case SweepDown: return "Barrido hacia abajo";
        case Reverse: return "Plato al revés";
        case Whoosh: return "Golpe de aire";
        case Vinyl: return "Crujido de vinilo";
        case Rain: return "Lluvia";
        case Horn: return "Bocina";
        case Siren: return "Sirena";
        default: return "";
    }
}

double engineTailSeconds(InstrumentType t, const InstParams& p) {
    const InstrumentInfo& i = instrumentInfo(t);
    auto val = [&](const char* key) {
        for (int k = 0; k < i.numParams; ++k)
            if (std::string(i.params[k].key) == key) return double(p[size_t(k)]);
        return 0.0;
    };
    switch (t) {
        case InstrumentType::Bass808: return 0.2 + 1.5 * val("release") / 1000.0;
        case InstrumentType::Kit: return 0.4 + 3.4 * val("decay") / 100.0;  // el crash largo
        case InstrumentType::Keys: return 0.3 + 1.3 * val("release") / 100.0;
        case InstrumentType::Piano: return 0.4 + 5.0 * val("damper") / 1000.0;
        case InstrumentType::Plucked: return 0.5 + 3.0 * val("damp") / 1000.0;
        case InstrumentType::Ensemble: return 0.3 + 2.2 * val("release") / 100.0;
        case InstrumentType::Wind: return 0.3 + 0.6 * val("release") / 100.0;
        case InstrumentType::Lead: return 0.2 + 2.6 * val("release") / 1000.0;
        default: return 0.7 + 6.5 * val("size") / 100.0;
    }
}

}  // namespace surge::inst
