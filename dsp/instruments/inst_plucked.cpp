// SURGE Cuerdas pulsadas: guitarra de nailon, requinto, acero, docerola, bajo sexto, electrica, bajos, arpa y
// pizzicato por guia de ondas.
//
// Una cuerda es una linea de retardo de un periodo con un filtro que la va apagando. Lo que la hace creible:
//  - la pua entra en un punto de la cuerda (peine) y su dureza depende de la fuerza;
//  - cada cuerda vibra en dos planos que se apagan a distinta velocidad y baten entre si;
//  - los agudos mueren antes que los graves, con una duracion medida en segundos y no con un factor a ojo;
//  - la tension sube un pelin el tono al atacar;
//  - la caja son resonancias (aire, tapa) distintas en cada instrumento.
#include "dsp/instruments/inst_engine.h"

namespace surge::inst {
namespace {

const char* const kModels[] = {"Guitarra de nailon", "Requinto", "Guitarra de acero", "Docerola", "Bajo sexto", "Eléctrica limpia",
                               "Eléctrica apagada", "Bajo eléctrico", "Tololoche", "Arpa", "Pizzicato"};
enum Model { Nylon, Requinto, Steel, TwelveStr, BajoSexto, Electric, Muted, ElecBass, Tololoche, Harp, Pizz, ModelCount };

constexpr int kMaxCourse = 3;
struct CourseDef {
    float ratio, cents, lvl, pan, lateMs;
};
struct BodyMode {
    float hz, q, g, side;
};
struct ModelDef {
    int courses;
    CourseDef c[kMaxCourse];
    float t60, t60Slope;       // segundos en Mi3 (52) y cuanto cae por octava (en octavas)
    float hiRatio;             // duracion a 3 kHz respecto a la fundamental
    float pickPos;             // 0..0.5 de la cuerda
    float softHz, hardHz;      // brillo de la pua flojo y fuerte
    float pickNoise, noiseMs;
    float bend;                // centesimas al atacar fuerte
    float direct;              // cuerda sin caja
    int modes;
    BodyMode b[8];
    float hp, lp;              // recorte general
    float drive;               // ampli
    float gain;
};
const ModelDef kDefs[ModelCount] = {
    {1, {{1, 0, 1, 0, 0}}, 3.4f, 0.62f, 0.16f, 0.19f, 900, 3300, 0.12f, 9, 7, 0.50f,
     7, {{103, 9, 0.50f, 0.05f}, {204, 14, 0.62f, -0.12f}, {276, 16, 0.34f, 0.2f}, {398, 15, 0.30f, -0.25f}, {563, 14, 0.24f, 0.3f}, {782, 12, 0.18f, -0.3f}, {1130, 8, 0.16f, 0.35f}},
     70, 9500, 0, 1.35f},
    {2, {{1, -4, 0.62f, -0.16f, 0}, {1, 4.5f, 0.55f, 0.16f, 2.4f}}, 3.0f, 0.58f, 0.24f, 0.13f, 1900, 6800, 0.20f, 6, 10, 0.62f,
     7, {{124, 9, 0.34f, 0.05f}, {238, 14, 0.50f, -0.15f}, {331, 15, 0.32f, 0.2f}, {487, 14, 0.28f, -0.25f}, {702, 12, 0.24f, 0.3f}, {1010, 10, 0.20f, -0.3f}, {2350, 3, 0.16f, 0.25f}},
     95, 12500, 0, 1.05f},
    {1, {{1, 0, 1, 0, 0}}, 5.6f, 0.60f, 0.26f, 0.14f, 1700, 6500, 0.16f, 7, 8, 0.62f,
     7, {{98, 10, 0.42f, 0.05f}, {189, 14, 0.52f, -0.12f}, {262, 15, 0.28f, 0.2f}, {372, 14, 0.24f, -0.25f}, {541, 12, 0.20f, 0.3f}, {860, 10, 0.16f, -0.3f}, {2500, 3, 0.15f, 0.3f}},
     75, 12500, 0, 1.15f},
    // Docerola: la cuerda y su octava (como los ordenes graves de una guitarra de doce).
    {2, {{1, -3, 0.66f, -0.14f, 0}, {2, 4, 0.40f, 0.18f, 3.2f}}, 5.2f, 0.60f, 0.28f, 0.13f, 1900, 7200, 0.18f, 7, 8, 0.60f,
     7, {{102, 10, 0.42f, 0.05f}, {196, 14, 0.52f, -0.15f}, {271, 15, 0.28f, 0.2f}, {389, 14, 0.26f, -0.25f}, {566, 12, 0.22f, 0.3f}, {905, 10, 0.18f, -0.3f}, {2600, 3, 0.18f, 0.3f}},
     80, 13000, 0, 1.10f},
    {2, {{1, -4, 0.72f, -0.10f, 0}, {2, 5, 0.34f, 0.14f, 2.6f}}, 3.6f, 0.60f, 0.22f, 0.12f, 1500, 5600, 0.20f, 8, 10, 0.55f,
     6, {{84, 9, 0.52f, 0.05f}, {158, 13, 0.60f, -0.12f}, {229, 14, 0.36f, 0.2f}, {342, 13, 0.28f, -0.25f}, {515, 12, 0.22f, 0.3f}, {905, 8, 0.16f, -0.3f}},
     58, 10500, 0, 1.25f},
    {1, {{1, 0, 1, 0, 0}}, 6.0f, 0.55f, 0.24f, 0.16f, 1500, 5200, 0.05f, 5, 5, 1.0f,
     2, {{2700, 1.6f, 0.42f, 0.0f}, {820, 1.2f, -0.10f, 0.0f}}, 85, 5200, 0.22f, 0.95f},
    {1, {{1, 0, 1, 0, 0}}, 0.42f, 0.30f, 0.20f, 0.13f, 1300, 4200, 0.10f, 5, 6, 1.0f,
     2, {{2300, 1.4f, 0.30f, 0.0f}, {420, 2.0f, 0.25f, 0.0f}}, 90, 4600, 0.28f, 1.55f},
    {1, {{1, 0, 1, 0, 0}}, 5.0f, 0.45f, 0.13f, 0.21f, 500, 2100, 0.05f, 7, 9, 1.0f,
     3, {{92, 2.0f, 0.22f, 0.0f}, {740, 1.2f, 0.18f, 0.0f}, {2300, 1.6f, 0.10f, 0.0f}}, 28, 4200, 0.24f, 1.7f},
    // Tololoche: contrabajo pulsado; caja grande, golpe de dedo y poca cola.
    {1, {{1, 0, 1, 0, 0}}, 1.25f, 0.30f, 0.12f, 0.26f, 420, 1700, 0.24f, 16, 14, 0.62f,
     6, {{62, 7, 0.44f, 0.0f}, {104, 9, 0.58f, 0.0f}, {168, 10, 0.44f, -0.1f}, {246, 10, 0.32f, 0.15f}, {398, 9, 0.24f, -0.2f}, {760, 6, 0.18f, 0.2f}},
     30, 4600, 0.08f, 2.0f},
    {1, {{1, 0, 1, 0, 0}}, 4.6f, 0.75f, 0.17f, 0.36f, 1100, 3600, 0.05f, 6, 4, 0.72f,
     5, {{132, 7, 0.30f, 0.05f}, {251, 9, 0.34f, -0.2f}, {420, 9, 0.24f, 0.25f}, {690, 8, 0.18f, -0.3f}, {1250, 5, 0.14f, 0.3f}},
     60, 11000, 0, 1.2f},
    // Pizzicato de seccion: tres instrumentos algo desafinados y separados.
    {3, {{1, -6, 0.42f, -0.42f, 0}, {1, 1, 0.46f, 0.0f, 5.0f}, {1, 7, 0.42f, 0.42f, 9.0f}}, 0.55f, 0.50f, 0.16f, 0.17f, 1100, 3900, 0.12f, 8, 9, 0.42f,
     7, {{196, 8, 0.36f, 0.0f}, {286, 11, 0.62f, -0.1f}, {462, 12, 0.55f, 0.2f}, {705, 11, 0.34f, -0.25f}, {1020, 9, 0.28f, 0.3f}, {2450, 2.2f, 0.24f, -0.2f}, {3400, 2.5f, 0.12f, 0.3f}},
     120, 9500, 0, 2.3f},
};

// Una tapa de madera radia mejor cuanto mas agudo: sin esto, las de cuerda de acero suenan debajo de una manta.
float airOf(int model) {
    switch (model) {
        case TwelveStr: return 0.95f;
        case Steel: return 0.80f;
        case BajoSexto: return 0.60f;
        case Requinto: return 0.40f;
        case Nylon: return 0.15f;
        default: return 0.0f;
    }
}

enum P { Mdl, Bright, Decay, Damp, PickPos, Pick, Body, Vib, Detune, Drive, Chor, Width, Gain, Vel, PCount };
const FxParamInfo kPar[] = {
    choice("model", "Modelo", kModels, ModelCount),
    par("bright", "Brillo", "%", 20, 220, 100),
    par("decay", "Duración", "%", 10, 250, 100),
    par("damp", "Apagado al soltar", "ms", 20, 3000, 130, FxScale::Log),
    par("pick_pos", "Punto de la púa", "%", 30, 250, 100),
    par("pick", "Ruido de la púa", "%", 0, 300, 100),
    par("body", "Caja", "%", 0, 200, 100),
    par("vibrato", "Vibrato", "ct", 0, 60, 6),
    par("detune", "Desafinación entre cuerdas", "%", 0, 300, 100),
    par("drive", "Saturación", "%", 0, 100, 0),
    par("chorus", "Chorus", "%", 0, 100, 0),
    par("width", "Anchura", "%", 0, 150, 100),
    par("gain", "Volumen", "dB", -24, 12, 0),
    par("velocity", "Sensibilidad a la velocidad", "%", 0, 100, 70),
};
static_assert(sizeof kPar / sizeof kPar[0] == PCount);

const InstrumentInfo& info() {
    static const InstrumentInfo i{InstrumentType::Plucked, "plucked", "SURGE Cuerdas pulsadas",
                                  "Guitarra de nailon, requinto, docerola, eléctrica, bajo, tololoche, arpa y pizzicato por guía de ondas",
                                  PCount, kPar};
    return i;
}

// Una cuerda en un plano de vibracion.
struct Loop {
    DelayLine d;
    float len = 100, g = 0, a = 0, z = 0;   // retardo, ganancia por vuelta y filtro
    float gRel = 0, aRel = 0;
    float in = 1, gl = 1, gr = 1;           // cuanto le llega de la pua y a que lado sale
    void read(float f, float& y) const {
        // Lagrange de cuatro puntos: el tono puede moverse (vibrato, tension) sin saltos.
        // at(0) ya lleva una muestra de retardo; p1 es el retardo entero y p2 el siguiente.
        const int i = int(f) - 2;
        const float t = f - float(i) - 2.0f;
        const float p0 = d.at(i), p1 = d.at(i + 1), p2 = d.at(i + 2), p3 = d.at(i + 3);
        y = p0 * (-t * (t - 1.0f) * (t - 2.0f) / 6.0f) + p1 * ((t + 1.0f) * (t - 1.0f) * (t - 2.0f) * 0.5f) +
            p2 * (-(t + 1.0f) * t * (t - 2.0f) * 0.5f) + p3 * ((t + 1.0f) * t * (t - 1.0f) / 6.0f);
    }
};

struct Course {
    int64_t at = 0;          // muestra en que la pua llega a esta cuerda
    int comb = 10;           // retardo del punto de la pua
    float lvl = 1;
};

struct PluckVoice : VoiceBase {
    Loop lp[kMaxCourse * 2];
    Course cs[kMaxCourse];
    int courses = 1;
    float exAmp = 1, exLen = 20, noiseAmp = 0, noiseK = 1, exA = 1;
    float ex1 = 0, ex2 = 0, ex3 = 0, exB = 1;  // brillo de la pua (dos polos) y la caida natural de la cuerda
    float hist[2048];                        // la excitacion reciente, para el peine
    int hw = 0;
    uint32_t rng = 1;
    float amp = 1, pk = 0, bend = 0, bendK = 1, mod = 1;
    int64_t exEnd = 0;
    int off = -1, offAt = 0;  // tramos desde que se solto, y desde cuando se cierra del todo
};

class PluckEngine final : public PolyEngine<PluckEngine, PluckVoice, kInstVoices> {
public:
    static constexpr float kPostTailMs = 120.0f;
    static constexpr bool kSameKeyCuts = true;

    explicit PluckEngine(int sr) : PolyEngine(sr) {
        const int longest = int(sr_ / noteHz(float(kLowest))) + 8;
        for (PluckVoice& v : v_)
            for (Loop& l : v.lp) l.d.allocate(longest);
        chorus_.init(sr_, 0.72f, 220.0f);
    }

    void begin(PluckVoice& v, const NoteEvent& e, const InstParams& p) {
        const ModelDef& d = kDefs[model_];
        const float key = float(std::max(e.pitch, kLowest));
        const float vel = e.vel;
        v.rng = e.seed;
        v.courses = d.courses;
        const float oct = (key - 52.0f) / 12.0f;
        const float t60 = d.t60 * p[Decay] * 0.01f * std::exp2(-oct * d.t60Slope) * (1.0f + 0.05f * noise1(v.rng));
        const float dulled = e.elapsed > 0 ? std::pow(10.0f, -3.0f * float(e.elapsed) / (t60 * sr_)) : 1.0f;
        const float bright = p[Bright] * 0.01f;
        for (int c = 0; c < d.courses; ++c) {
            const CourseDef& cd = d.c[c];
            Course& cs = v.cs[c];
            cs.at = int64_t(cd.lateMs * (0.7f + 0.6f * rand01(v.rng)) * 0.001f * sr_);
            if (e.elapsed > 0) cs.at = 0;
            cs.lvl = cd.lvl;
            const float hz = noteHz(key) * cd.ratio * ratioOf(cd.cents * 0.01f * p[Detune] * 0.01f);
            const float pos = std::clamp(d.pickPos * p[PickPos] * 0.01f * (1.0f + 0.08f * noise1(v.rng)), 0.03f, 0.48f);
            cs.comb = std::clamp(int(sr_ / hz * pos), 1, 2000);
            for (int q = 0; q < 2; ++q) {
                Loop& l = v.lp[c * 2 + q];
                l.d.clear();
                l.z = 0;
                // Plano vertical: fuerte y corto. Horizontal: flojo, largo y medio cent mas alto.
                const float cents = q ? 0.9f : -0.3f;
                tuneLoop(l, hz * ratioOf(cents * 0.01f), t60 * (q ? 1.5f : 0.72f), d.hiRatio * std::sqrt(bright), p[Damp] * 0.001f);
                l.in = q ? 0.34f : 0.74f;
                const float pan = std::clamp(cd.pan * width_ + (q ? 0.10f : -0.05f) * width_, -1.0f, 1.0f);
                l.gl = std::min(1.0f, 1.0f - pan);
                l.gr = std::min(1.0f, 1.0f + pan);
            }
        }
        // La pua: un pulso corto y algo de roce, con el brillo de la fuerza.
        const float hz = std::min(0.42f * sr_, mix(d.softHz, d.hardHz, std::pow(vel, 1.3f)) * bright * std::exp2(oct * 0.28f)) *
                         (e.elapsed > 0 ? 0.35f : 1.0f);
        v.exA = poleCoef(hz, sr_);
        v.exLen = std::max(4.0f, sr_ / std::max(1800.0f, hz * 1.6f));
        v.ex1 = v.ex2 = v.ex3 = 0;
        // Una cuerda pulsada empuja el puente con una onda casi rectangular: sus armonicos caen 6 dB por octava.
        const float period = sr_ / noteHz(key);
        v.exB = poleCoef(noteHz(key) * 0.8f, sr_);
        v.exAmp = 0.24f * period;
        v.noiseAmp = d.pickNoise * p[Pick] * 0.01f * (0.5f + 0.5f * vel);
        v.noiseK = fall60(d.noiseMs, sr_);
        v.exEnd = int64_t(std::max(d.noiseMs * 0.001f * sr_, v.exLen)) + int64_t(period) + int64_t(0.016f * sr_);
        std::fill(std::begin(v.hist), std::end(v.hist), 0.0f);
        v.hw = 0;
        v.bend = d.bend * vel * vel * 0.01f;
        v.bendK = std::exp(-float(kCtl) / (0.055f * sr_));
        const float vs = p[Vel] * 0.01f;
        v.amp = 0.30f * d.gain * ((1.0f - vs) + vs * std::pow(vel, 1.25f)) * dulled;
        v.pk = 1.0f;
        v.off = -1;
        v.t = 0;  // aunque se entre a mitad, la cuerda hay que ponerla en marcha
    }

    void drop(PluckVoice& v, const InstParams& p) {
        for (int i = 0; i < v.courses * 2; ++i) {
            v.lp[i].g = v.lp[i].gRel;
            v.lp[i].a = v.lp[i].aRel;
        }
        v.off = 0;
        v.offAt = int(p[Damp] * 0.001f * sr_ / kCtl);
    }

    int run(PluckVoice& v, int n, const InstParams& p, float* l, float* r) {
        int i = 0;
        while (i < n) {
            const int ph = int(v.t & (kCtl - 1));
            if (ph == 0 && !control(v, p)) {
                v.on = false;
                return i;
            }
            const int m = std::min(n - i, kCtl - ph);
            for (int k = 0; k < m; ++k, ++v.t) {
                const bool exciting = v.t < v.exEnd;
                if (exciting) excite(v);
                float x = 0, y = 0;
                for (int c = 0; c < v.courses; ++c) {
                    float e = 0;
                    if (exciting && v.t >= v.cs[c].at) {
                        const int back = int(v.t < 2047 ? v.t : 2047);
                        const int64_t at = v.t - v.cs[c].at;
                        const int d0 = int(v.cs[c].at);
                        e = hist(v, d0) - (at >= v.cs[c].comb && d0 + v.cs[c].comb <= back ? hist(v, d0 + v.cs[c].comb) : 0.0f);
                        e *= v.cs[c].lvl;
                    }
                    for (int q = 0; q < 2; ++q) {
                        Loop& lo = v.lp[c * 2 + q];
                        float s;
                        lo.read(lo.len * v.mod, s);
                        lo.z += (1.0f - lo.a) * (s - lo.z);
                        const float w = lo.z * lo.g + e * lo.in;
                        lo.d.push(w);
                        x += w * lo.gl;
                        y += w * lo.gr;
                    }
                }
                x *= v.amp;
                y *= v.amp;
                v.pk = std::max(v.pk, std::fabs(x) + std::fabs(y));
                l[i + k] += x;
                r[i + k] += y;
            }
            i += m;
        }
        return n;
    }

    void configure(const InstParams& p) {
        model_ = std::clamp(int(p[Mdl]), 0, int(ModelCount) - 1);
        const ModelDef& d = kDefs[model_];
        width_ = p[Width] * 0.01f;
        body_ = p[Body] * 0.01f;
        for (int i = 0; i < d.modes; ++i) bk_[i].set(d.b[i].hz, d.b[i].q, sr_);
        hpK_.set(d.hp, 0.7f, sr_);
        lpK_.set(std::min(20000.0f, d.lp * std::sqrt(p[Bright] * 0.01f)), 0.65f, sr_);
        air_ = airOf(model_) * std::min(1.5f, p[Bright] * 0.01f);
        airK_ = poleCoef(3000.0f, sr_);
        drive_ = std::min(1.0f, d.drive + p[Drive] * 0.01f);
        pre_ = 1.0f + 9.0f * drive_ * drive_ + 1.5f * drive_;
        inv_ = 1.0f / std::pow(pre_, 0.72f);
        out_ = dbGain(p[Gain]);
    }

    void post(int64_t pos, int n, const InstParams& p, float* l, float* r) {
        const ModelDef& d = kDefs[model_];
        for (int k = 0; k < n; ++k) {
            const float mid = 0.5f * (l[k] + r[k]), side = 0.5f * (l[k] - r[k]);
            float bm = 0, bs = 0;
            for (int i = 0; i < d.modes; ++i) {
                const float b = bf_[i].band(bk_[i], mid) * d.b[i].g;
                bm += b;
                bs += b * d.b[i].side;
            }
            float m = d.direct * mid + 2.2f * body_ * bm;
            float s = d.direct * side + 2.2f * body_ * bs * width_;
            if (drive_ > 0) m = sat_.run(m * pre_) * inv_;
            airM_ += airK_ * (m - airM_);
            airS_ += airK_ * (s - airS_);
            m += air_ * (m - airM_);
            s += air_ * (s - airS_);
            m = lpM_.low(lpK_, hpM_.high(hpK_, m));
            s = lpS_.low(lpK_, hpS_.high(hpK_, s));
            l[k] = (m + s) * out_;
            r[k] = (m - s) * out_;
        }
        if (p[Chor] > 0) chorus_.run(pos, n, p[Chor] * 0.01f, 2.4f, l, r);
    }

private:
    static constexpr int kLowest = 23;

    // Ganancia y filtro de la vuelta para que la fundamental dure 't60' y los 3 kHz una parte de eso.
    void tuneLoop(Loop& l, float hz, float t60, float hiRatio, float damp) {
        const float per = sr_ / hz;
        auto solve = [&](float t, float ratio, float& g, float& a) {
            const float g0 = std::pow(10.0f, -3.0f * per / (std::max(0.01f, t) * sr_));
            const float w = kTauF * std::clamp(std::max(3000.0f, hz * 3.0f), 100.0f, 0.4f * sr_) / sr_;
            const float gh = std::pow(10.0f, -3.0f * per / (std::max(0.01f, t * std::clamp(ratio, 0.02f, 0.95f)) * sr_));
            const float q = std::min(0.99999f, (gh / g0) * (gh / g0)), c = std::cos(w);
            const float b = 1.0f - q * c, e = 1.0f - q;
            a = e < 1e-6f ? 0.0f : std::clamp((b - std::sqrt(std::max(0.0f, b * b - e * e))) / e, 0.0f, 0.95f);
            // El filtro tambien quita algo en la fundamental: se compensa.
            const float w0 = kTauF * hz / sr_;
            const float m0 = (1.0f - a) / std::sqrt(1.0f - 2.0f * a * std::cos(w0) + a * a);
            g = std::min(0.99995f, g0 / m0);
        };
        solve(t60, hiRatio, l.g, l.a);
        solve(std::min(t60, damp), hiRatio * 0.6f, l.gRel, l.aRel);
        const float w0 = kTauF * hz / sr_;
        const float lag = std::atan2(l.a * std::sin(w0), 1.0f - l.a * std::cos(w0)) / w0;
        l.len = std::max(3.0f, per - lag);
    }

    float hist(const PluckVoice& v, int back) const { return v.hist[(v.hw - 1 - back) & 2047]; }

    void excite(PluckVoice& v) {
        float e = 0;
        const float t = float(v.t);
        if (t < v.exLen) e = 0.5f - 0.5f * std::cos(kTauF * (t + 0.5f) / v.exLen);
        e = e / v.exLen * 6.0f;
        if (v.noiseAmp > 1e-4f) {
            e += noise1(v.rng) * v.noiseAmp * 0.25f;
            v.noiseAmp *= v.noiseK;
        }
        v.ex1 += v.exA * (e - v.ex1);
        v.ex2 += std::min(1.0f, v.exA * 2.2f) * (v.ex1 - v.ex2);
        v.ex3 += v.exB * (v.ex2 - v.ex3);
        v.hist[v.hw] = v.ex3 * v.exAmp;
        v.hw = (v.hw + 1) & 2047;
    }

    bool control(PluckVoice& v, const InstParams& p) {
        v.level = v.pk;
        // Ya apagada con la mano, lo que queda por debajo de la nota (casi continua) tarda en irse: se cierra.
        if (v.off >= 0 && ++v.off > v.offAt) v.amp *= 0.97f;
        if (v.t > v.exEnd && v.pk < 3e-5f) return false;
        v.pk *= 0.90f;
        // Tension al atacar y vibrato que entra cuando la nota ya lleva un rato.
        const float ts = float(v.t) / sr_;
        const float in = clamp01((ts - 0.22f) / 0.35f);
        const float vib = p[Vib] * 0.01f * in * sinP(phaseOf(5.3f * ts + 0.1f * float(v.seed & 7u)));
        v.bend *= v.bendK;
        v.mod = 1.0f / ratioOf(v.bend + vib);
        return true;
    }

    int model_ = 0;
    float width_ = 1, body_ = 1, drive_ = 0, pre_ = 1, inv_ = 1, out_ = 1;
    float air_ = 0, airK_ = 0, airM_ = 0, airS_ = 0;
    SvfK bk_[8], hpK_, lpK_;
    Svf bf_[8], hpM_, hpS_, lpM_, lpS_;
    AdaaTanh sat_;
    Chorus chorus_;
};

}  // namespace

EngineEntry pluckedEntry() {
    static const std::vector<InstrumentPreset> presets = {
        preset(info(), "guitarra_nailon", "Guitarra de nailon", {}),
        preset(info(), "guitarra_romantica", "Guitarra romántica", {{"bright", 80}, {"vibrato", 14}, {"chorus", 14}}),
        preset(info(), "requinto", "Requinto", {{"model", Requinto}, {"vibrato", 12}, {"bright", 165}, {"pick", 200}}),
        preset(info(), "guitarra_acero", "Guitarra acústica", {{"model", Steel}, {"bright", 135}, {"pick", 140}}),
        preset(info(), "docerola", "Docerola", {{"model", TwelveStr}, {"bright", 160}, {"pick", 170}}),
        preset(info(), "bajo_sexto", "Bajo sexto", {{"model", BajoSexto}, {"bright", 140}, {"pick", 140}}),
        preset(info(), "electrica_limpia", "Guitarra eléctrica limpia", {{"model", Electric}, {"chorus", 35}, {"vibrato", 8}}),
        preset(info(), "electrica_oscura", "Guitarra eléctrica oscura", {{"model", Electric}, {"bright", 55}, {"chorus", 45}, {"vibrato", 14}}),
        preset(info(), "electrica_apagada", "Guitarra eléctrica apagada", {{"model", Muted}, {"chorus", 15}}),
        preset(info(), "bajo_electrico", "Bajo eléctrico", {{"model", ElecBass}, {"vibrato", 0}, {"width", 0}}),
        preset(info(), "tololoche", "Tololoche", {{"model", Tololoche}, {"vibrato", 0}, {"width", 40}}),
        preset(info(), "contrabajo", "Contrabajo", {{"model", Tololoche}, {"decay", 160}, {"pick", 50}, {"vibrato", 5}, {"width", 40}}),
        preset(info(), "arpa", "Arpa", {{"model", Harp}, {"vibrato", 0}, {"damp", 900}}),
        preset(info(), "pizzicato", "Pizzicato", {{"model", Pizz}, {"vibrato", 0}}),
    };
    return {info(), presets};
}

std::unique_ptr<InstEngine> makePlucked(int sr) { return std::make_unique<PluckEngine>(sr); }

}  // namespace surge::inst
