// SURGE Kit: percusion sintetizada con un kit por genero. Las piezas (que capas y con que numeros) estan en
// kit_pieces.cpp; aqui solo se tocan. Cada golpe varia un poco (tono, duracion, nivel y ruido) segun el sitio de la
// nota, asi dos golpes seguidos nunca son la misma copia.
#include "dsp/instruments/inst_engine.h"
#include "dsp/instruments/kit_pieces.h"

namespace surge::inst {
namespace {

enum P { Kit, Tune, LvKick, LvSnare, LvHat, LvPerc, Decay, Punch, Bright, Drive, Vary, Width, Gain, Vel, PCount };
const FxParamInfo kPar[] = {
    choice("kit", "Kit", kKitNames, KitCount),
    par("tune", "Afinación", "st", -12, 12, 0),
    par("kick", "Bombo: nivel", "dB", -24, 9, 0),
    par("snare", "Caja y palmas: nivel", "dB", -24, 9, 0),
    par("hat", "Charles y platos: nivel", "dB", -24, 9, 0),
    par("perc", "Percusión: nivel", "dB", -24, 9, 0),
    par("decay", "Duración", "%", 40, 220, 100),
    par("punch", "Pegada", "%", 0, 100, 50),
    par("bright", "Brillo", "dB", -12, 12, 0),
    par("drive", "Saturación", "%", 0, 100, 12),
    par("vary", "Variación por golpe", "%", 0, 100, 50),
    par("width", "Anchura", "%", 0, 150, 100),
    par("gain", "Volumen", "dB", -24, 12, 0),
    par("velocity", "Sensibilidad a la velocidad", "%", 0, 100, 80),
};
static_assert(sizeof kPar / sizeof kPar[0] == PCount);

const InstrumentInfo& info() {
    static const InstrumentInfo i{InstrumentType::Kit, "kit", "SURGE Kit",
                                  "Percusión sintetizada con 13 kits: bombo 36, caja 38, palmas 39, charles 42/46, chasquido 26, "
                                  "congas 62-64, timbales 65/66, güira 73/74, shaker 82",
                                  PCount, kPar};
    return i;
}

struct ToneState {
    uint32_t ph = 0;
    float e = 1, k = 1, e1 = 1, k1 = 1, e2 = 1, k2 = 1, inc = 0;
    int hold = 0;
    void start(const ToneLayer& t, float sr) {
        *this = ToneState{};
        k = fall60(t.ms, sr);
        k1 = std::exp(-1.0f / (std::max(0.1f, t.upMs) * 0.001f * sr));
        k2 = std::exp(-1.0f / (std::max(0.1f, t.up2Ms) * 0.001f * sr));
        inc = t.hz / sr;
        hold = int(t.hold * 0.001f * sr);
    }
    float run(const ToneLayer& t) {
        const float f = inc * (1.0f + t.up * e1 + t.up2 * e2);
        e1 *= k1;
        e2 *= k2;
        ph += uint32_t(int64_t(f * 4294967296.0f));
        const float s = sinP(ph) * e * t.lvl;
        if (hold > 0) --hold;
        else e *= k;
        return s;
    }
};

struct NoiseState {
    Svf hpM, hpS, lpM, lpS, pkM, pkS;
    SvfK hp, lp, pk;
    float e = 1, k = 1, e2 = 1, k2 = 1, ramp = 1, up = 1, g = 0, gk = 0;
    float cw = 1, sw = 0;
    int hits = 0, gap = 0, next = 0, hold = 0, grainNext = 0;
    void start(const NoiseLayer& n, float sr) {
        *this = NoiseState{};
        hp.set(n.hp, 0.7f, sr);
        lp.set(n.lp, 0.7f, sr);
        if (n.pkLvl > 0) pk.set(n.pk, n.pkQ, sr);
        k = fall60(n.ms, sr);
        k2 = fall60(std::max(n.tailMs, 1.0f), sr);
        up = n.atk > 0.05f ? 1.0f / (n.atk * 0.001f * sr) : 1.0f;
        ramp = n.atk > 0.05f ? 0.0f : 1.0f;
        hold = int((n.hold + n.atk) * 0.001f * sr);
        hits = n.hits - 1;
        gap = int(n.gap * 0.001f * sr);
        next = gap;
        cw = std::cos(n.wide * 0.25f * kPiF);
        sw = std::sin(n.wide * 0.25f * kPiF);
        gk = fall60(2.2f, sr);
    }
    float level(const NoiseLayer& n) const { return hits > 0 ? 1.0f : std::max(e * (1.0f - n.tail), n.tail * e2); }
    // Suma medio y lateral ya filtrados.
    void run(const NoiseLayer& n, uint32_t& rng, float sr, float& mid, float& side) {
        if (ramp < 1.0f) ramp = std::min(1.0f, ramp + up);
        float a;
        if (hits > 0) {
            // Palmadas seguidas: cada una con su caida corta; la ultima se queda con la larga.
            a = 0.85f * std::exp(-float(gap - next) / (0.0026f * sr));
            if (--next <= 0) {
                --hits;
                next = int(float(gap) * (0.8f + 0.4f * rand01(rng)));
            }
        } else {
            a = e * (1.0f - n.tail) + n.tail * e2;
            if (hold > 0) --hold;
            else e *= k;
            e2 *= k2;
        }
        float w = noise1(rng);
        if (n.grains > 0) {
            // Semillas o dientes: cada grano es una rafaga de menos de un milisegundo.
            if (--grainNext <= 0) {
                grainNext = std::max(1, int(sr / n.grains * (0.45f + 1.1f * rand01(rng))));
                g = 0.55f + 0.45f * rand01(rng);
            }
            w *= g * 1.7f;
            g *= gk;
        }
        a *= ramp * n.lvl;
        mid += layer(n, w * cw, hpM, lpM, pkM) * a;
        if (sw > 0.0f) side += layer(n, noise1(rng) * sw * (n.grains > 0 ? g * 1.7f : 1.0f), hpS, lpS, pkS) * a;
    }

private:
    float layer(const NoiseLayer& n, float x, Svf& h, Svf& l, Svf& p) {
        x = h.high(hp, x);
        if (n.pkLvl > 0) x += n.pkLvl * 2.0f * p.band(pk, x);
        return l.low(lp, x);
    }
};

struct Hit : VoiceBase {
    Piece pc;
    ToneState a, b;
    NoiseState n1, n2;
    // Modos: fasores que giran y se apagan.
    int modes = 0;
    float mr[kMaxModes], mi[kMaxModes], mc[kMaxModes], ms[kMaxModes], md[kMaxModes], ma[kMaxModes], mw[kMaxModes];
    float bend = 0, bendK = 1;
    // Metal.
    uint32_t mph[6], minc[6];
    const float* sq[6];
    Svf mh, ml, sh, sl;
    SvfK mhK, mlK;
    float me = 1, mk = 1;
    Svf outL, outR;
    SvfK outK;
    uint32_t rng = 1;
    float amp = 1, choke = 1, chokeK = 1, post = 1;
};

class KitEngine final : public PolyEngine<KitEngine, Hit, 24> {
public:
    static constexpr float kPostTailMs = 12.0f;
    static constexpr bool kSameKeyCuts = false;

    explicit KitEngine(int sr) : PolyEngine(sr), bank_(WaveBank::get()) {}

    void start(const NoteEvent& e, const InstParams& p) override {
        Piece pc;
        // Un golpe no se retoma a mitad, y una nota sin pieza no gasta voz.
        if (e.elapsed > 0 || !kitPiece(int(p[Kit]), e.pitch, pc)) return;
        for (Hit& v : v_)
            if (v.on && ((pc.choke && v.pc.choke == pc.choke) || (pc.mono && v.pitch == e.pitch)))
                v.chokeK = std::exp(-1.0f / ((pc.mono ? 0.0025f : 0.0045f) * sr_));
        PolyEngine::start(e, p);
    }

    void begin(Hit& v, const NoteEvent& e, const InstParams& p) {
        kitPiece(int(p[Kit]), e.pitch, v.pc);
        Piece& pc = v.pc;
        v.rng = e.seed;
        const float vary = p[Vary] * 0.01f;
        auto wob = [&](float amount) { return 1.0f + amount * vary * noise1(v.rng); };
        const float tune = ratioOf(p[Tune]) * wob(pc.group == PieceGroup::Kick ? 0.006f : 0.016f);
        const float len = p[Decay] * 0.01f * wob(0.10f);
        const float punch = p[Punch] * 0.02f;  // 1 = como esta en la tabla
        const float soft = 1.0f - e.vel;
        for (ToneLayer* t : {&pc.a, &pc.b}) {
            t->hz *= tune;
            t->ms *= len;
            t->hold *= len;
            t->up *= 0.55f + 0.45f * punch;
            t->up2 *= punch * (1.0f - 0.5f * soft);
        }
        pc.modes.hz *= tune;
        pc.modes.ms *= len;
        pc.metal.mult *= tune;
        pc.metal.ms *= len * (1.0f - 0.35f * soft);
        for (NoiseLayer* n : {&pc.n1, &pc.n2}) {
            n->ms *= len * (1.0f - 0.25f * soft);
            n->tailMs *= len;
            n->hold *= len;
            n->pk *= wob(0.05f);
            n->lp *= (1.0f - 0.38f * soft) * wob(0.03f);  // flojo suena mas oscuro
            n->hp *= wob(0.03f);
        }
        if (pc.group == PieceGroup::Kick) pc.n1.lvl *= punch;
        else if (pc.group == PieceGroup::Snare) pc.n2.lvl *= 0.4f + 0.6f * punch;
        const float width = p[Width] * 0.01f;
        pc.n1.wide = std::min(1.0f, pc.n1.wide * width);
        pc.n2.wide = std::min(1.0f, pc.n2.wide * width);
        pc.pan = std::clamp(pc.pan * width, -1.0f, 1.0f);

        v.a.start(pc.a, sr_);
        v.b.start(pc.b, sr_);
        v.n1.start(pc.n1, sr_);
        v.n2.start(pc.n2, sr_);
        startModes(v);
        startMetal(v);
        if (pc.lp > 0) v.outK.set(pc.lp, 0.65f, sr_);
        v.outL.clear();
        v.outR.clear();
        v.choke = v.chokeK = 1.0f;
        const float vs = p[Vel] * 0.01f;
        const int trim = pc.group == PieceGroup::Kick ? LvKick : pc.group == PieceGroup::Snare ? LvSnare
                         : pc.group == PieceGroup::Hat ? LvHat : LvPerc;
        v.amp = pc.gain * dbGain(p[trim]) * ((1.0f - vs) + vs * std::pow(e.vel, 1.7f)) * dbGain(0.7f * vary * noise1(v.rng));
        v.post = 1.0f + 5.0f * pc.drive * pc.drive + 1.2f * pc.drive;
        v.level = 1.0f;
    }

    void drop(Hit&, const InstParams&) {}  // un golpe suena entero

    int run(Hit& v, int n, const InstParams&, float* l, float* r) {
        const Piece& pc = v.pc;
        const float pl = std::min(1.0f, 1.0f - pc.pan), pr = std::min(1.0f, 1.0f + pc.pan);
        const bool sat = pc.drive > 0.0f;
        const float norm = sat ? 1.0f / softSat(v.post) : 1.0f;
        int i = 0;
        while (i < n) {
            const int ph = int(v.t & (kCtl - 1));
            if (ph == 0 && !control(v)) {
                v.on = false;
                return i;
            }
            const int m = std::min(n - i, kCtl - ph);
            for (int k = 0; k < m; ++k) {
                float mid = 0, side = 0;
                if (pc.a.lvl > 0) mid += v.a.run(pc.a);
                if (pc.b.lvl > 0) mid += v.b.run(pc.b);
                if (v.modes) mid += runModes(v);
                if (pc.metal.lvl > 0) runMetal(v, mid, side);
                if (pc.n1.lvl > 0) v.n1.run(pc.n1, v.rng, sr_, mid, side);
                if (pc.n2.lvl > 0) v.n2.run(pc.n2, v.rng, sr_, mid, side);
                float x = (mid + side) * pl, y = (mid - side) * pr;
                if (sat) {
                    x = softSat(x * v.post) * norm;
                    y = softSat(y * v.post) * norm;
                }
                if (pc.lp > 0) {
                    x = v.outL.low(v.outK, x);
                    y = v.outR.low(v.outK, y);
                }
                const float g = v.amp * v.choke;
                v.choke *= v.chokeK;
                l[i + k] += x * g;
                r[i + k] += y * g;
            }
            v.t += m;
            i += m;
        }
        return n;
    }

    void configure(const InstParams& p) {
        shelf_ = dbGain(p[Bright]) - 1.0f;
        shelfA_ = poleCoef(4200.0f, sr_);
        const float d = p[Drive] * 0.01f;
        drive_ = d;
        pre_ = 1.0f + 2.6f * d;
        norm_ = 0.5f / std::max(0.3f, softSat(0.5f * pre_));  // a -6 dBFS no cambia el nivel
        out_ = 0.8f * dbGain(p[Gain]);
    }

    void post(int64_t, int n, const InstParams&, float* l, float* r) {
        for (int k = 0; k < n; ++k) {
            float x = l[k] + shelf_ * hsL_.high(shelfA_, l[k]);
            float y = r[k] + shelf_ * hsR_.high(shelfA_, r[k]);
            if (drive_ > 0.0f) {
                x = softSat(x * pre_) * norm_;
                y = softSat(y * pre_) * norm_;
            }
            l[k] = x * out_;
            r[k] = y * out_;
        }
    }

private:
    void startModes(Hit& v) {
        const ModeLayer& m = v.pc.modes;
        v.modes = 0;
        v.bend = m.bend;
        v.bendK = std::exp(-float(kCtl) / (std::max(0.5f, m.bendMs) * 0.001f * sr_));
        if (m.lvl <= 0) return;
        const ModeSet& s = kModeSets[m.set];
        for (int i = 0; i < s.n; ++i) {
            const float hz = m.hz * s.ratio[i];
            if (hz > 0.45f * sr_) continue;
            const int j = v.modes++;
            // Cada modo empieza en su fase (0): el golpe arranca en silencio y sin chasquido.
            v.mr[j] = 0.0f;
            v.mi[j] = m.lvl * s.amp[i] * 0.62f * (1.0f + 0.12f * noise1(v.rng));
            v.md[j] = fall60(m.ms * s.dec[i], sr_);
            v.mw[j] = kTauF * hz / sr_;
        }
        turnModes(v);
    }
    static void turnModes(Hit& v) {
        for (int j = 0; j < v.modes; ++j) {
            const float w = v.mw[j] * (1.0f + v.bend);
            v.mc[j] = std::cos(w) * v.md[j];
            v.ms[j] = std::sin(w) * v.md[j];
        }
    }
    static float runModes(Hit& v) {
        float s = 0;
        for (int j = 0; j < v.modes; ++j) {
            const float a = v.mr[j] * v.mc[j] + v.mi[j] * v.ms[j];
            v.mi[j] = v.mi[j] * v.mc[j] - v.mr[j] * v.ms[j];
            v.mr[j] = a;
            s += a;
        }
        return s;
    }

    void startMetal(Hit& v) {
        const MetalLayer& m = v.pc.metal;
        if (m.lvl <= 0) return;
        for (int i = 0; i < 6; ++i) {
            const float hz = kMetalSets[m.set][i] * m.mult;
            v.mph[i] = nextRand(v.rng);
            v.minc[i] = phaseInc(hz, sr_);
            v.sq[i] = bank_.pick(WaveBank::Square, hz / sr_);
        }
        v.mhK.set(m.hp, 0.9f, sr_);
        v.mlK.set(m.lp, 0.7f, sr_);
        v.mh.clear();
        v.ml.clear();
        v.sh.clear();
        v.sl.clear();
        v.me = 1.0f;
        v.mk = fall60(m.ms, sr_);
    }
    static void runMetal(Hit& v, float& mid, float& side) {
        float s[6];
        for (int i = 0; i < 6; ++i) {
            s[i] = waveAt(v.sq[i], v.mph[i]);
            v.mph[i] += v.minc[i];
        }
        float a = s[1] + s[3] + s[5], b = s[0] + s[2] + s[4];
        if (const float r = v.pc.metal.ring; r > 0) {
            // Multiplicarlas da sumas y restas de todos sus armonicos: cientos de parciales en vez de seis notas que se
            // reconocen. Tres productos por lado suenan igual de fuerte que las tres sumadas.
            a += r * (s[0] * s[3] + s[1] * s[4] + s[2] * s[5] - a);
            b += r * (s[0] * s[5] + s[1] * s[2] + s[3] * s[4] - b);
        }
        const float g = v.me * v.pc.metal.lvl * 0.55f;
        v.me *= v.mk;
        mid += v.ml.low(v.mlK, v.mh.high(v.mhK, a + b)) * g;
        side += v.sl.low(v.mlK, v.sh.high(v.mhK, a - b)) * g * 0.35f;
    }

    bool control(Hit& v) {
        const Piece& pc = v.pc;
        float lv = 0;
        if (pc.a.lvl > 0) lv = std::max(lv, v.a.e * pc.a.lvl);
        if (pc.b.lvl > 0) lv = std::max(lv, v.b.e * pc.b.lvl);
        for (int j = 0; j < v.modes; ++j) lv = std::max(lv, std::fabs(v.mr[j]) + std::fabs(v.mi[j]));
        if (pc.metal.lvl > 0) lv = std::max(lv, v.me * pc.metal.lvl);
        for (auto [ns, nl] : {std::pair{&v.n1, &pc.n1}, std::pair{&v.n2, &pc.n2}}) {
            if (nl->lvl <= 0) continue;
            const float e = ns->level(*nl);
            lv = std::max(lv, e * nl->lvl);
            // Los platos se oscurecen mientras se apagan.
            if (nl->dark < 1.0f && ns->hits == 0) ns->lp.set(nl->lp * mix(nl->dark, 1.0f, std::sqrt(clamp01(e))), 0.7f, sr_);
        }
        if (v.modes && v.bend > 0.0005f) {
            v.bend *= v.bendK;
            turnModes(v);
        }
        v.level = lv * v.choke * v.amp;
        return v.level > 1.2e-4f;
    }

    const WaveBank& bank_;
    float shelf_ = 0, shelfA_ = 0, drive_ = 0, pre_ = 1, norm_ = 1, out_ = 1;
    Pole hsL_, hsR_;
};

}  // namespace

EngineEntry kitEntry() {
    static const std::vector<InstrumentPreset> presets = {
        preset(info(), "kit_trap", "Kit Trap", {{"kit", KitTrap}, {"drive", 16}}),
        preset(info(), "kit_reggaeton", "Kit Reggaetón clásico", {{"kit", KitReggaeton}, {"drive", 14}}),
        preset(info(), "kit_perreo", "Kit Perreo", {{"kit", KitPerreo}, {"drive", 20}}),
        preset(info(), "kit_dembow", "Kit Dembow", {{"kit", KitDembow}, {"drive", 30}}),
        preset(info(), "kit_drill", "Kit Drill", {{"kit", KitDrill}, {"drive", 16}}),
        preset(info(), "kit_boombap", "Kit Boom bap", {{"kit", KitBoomBap}, {"drive", 32}, {"vary", 70}}),
        preset(info(), "kit_rnb", "Kit R&B", {{"kit", KitRnB}, {"drive", 8}}),
        preset(info(), "kit_afro", "Kit Afrobeat", {{"kit", KitAfro}, {"drive", 10}, {"vary", 65}}),
        preset(info(), "kit_latino", "Kit Latino", {{"kit", KitLatin}, {"drive", 6}, {"vary", 70}}),
        preset(info(), "kit_house", "Kit House", {{"kit", KitHouse}, {"drive", 18}, {"vary", 30}}),
        preset(info(), "kit_pop", "Kit Pop", {{"kit", KitPop}, {"drive", 12}}),
        preset(info(), "kit_lofi", "Kit Lo-fi", {{"kit", KitLoFi}, {"drive", 30}, {"vary", 75}}),
        preset(info(), "kit_acustico", "Kit Acústico", {{"kit", KitAcoustic}, {"drive", 4}, {"vary", 75}}),
    };
    return {info(), presets};
}

std::unique_ptr<InstEngine> makeKit(int sr) { return std::make_unique<KitEngine>(sr); }

const char* kitNoteName(int pitch) {
    switch (pitch) {
        case 26: return "Chasquido";
        case 54: return "Pandereta";
        case 60: return "Bongó agudo";
        case 61: return "Bongó grave";
        case 62: return "Conga muda";
        case 63: return "Conga aguda";
        case 64: return "Conga grave";
        case 65: return "Timbal agudo";
        case 66: return "Timbal grave";
        case 67: return "Agogó agudo";
        case 68: return "Agogó grave";
        case 69: return "Cabasa";
        case 70: return "Maracas";
        case 73: return "Güira corta";
        case 74: return "Güira larga";
        case 75: return "Claves";
        case 76: return "Caja china aguda";
        case 77: return "Caja china grave";
        case 80: return "Triángulo mudo";
        case 81: return "Triángulo";
        case 82: return "Shaker";
        default: return drumNoteName(pitch);
    }
}

}  // namespace surge::inst
