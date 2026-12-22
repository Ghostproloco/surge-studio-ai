#include "dsp/instruments/instrument.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "dsp/instruments/inst_engine.h"

namespace surge {

namespace {

const char* const kWaves[] = {"Sierra", "Cuadrada", "Triangulo", "Seno"};

FxParamInfo P(const char* key, const char* name, const char* unit, float mn, float mx, float def, FxScale sc) {
    FxParamInfo p{};
    p.key = key;
    p.name = name;
    p.unit = unit;
    p.min = mn;
    p.max = mx;
    p.def = def;
    p.scale = sc;
    return p;
}
using S = FxScale;

FxParamInfo waveParam() {
    FxParamInfo p = P("wave", "Forma de onda", "", 0, 3, 0, S::Choice);
    p.choices = kWaves;
    return p;
}

const FxParamInfo kSynth[] = {
    waveParam(),
    P("detune", "Osc 2: desafinacion", "ct", 0, 50, 7, S::Linear),
    P("osc2", "Osc 2: nivel", "%", 0, 100, 50, S::Linear),
    P("cutoff", "Filtro: corte", "Hz", 40, 18000, 2400, S::Log),
    P("reso", "Filtro: resonancia", "%", 0, 100, 20, S::Linear),
    P("env_amt", "Filtro: envolvente", "%", 0, 100, 40, S::Linear),
    P("f_decay", "Filtro: decaimiento", "ms", 5, 5000, 400, S::Log),
    P("attack", "Ataque", "ms", 1, 5000, 5, S::Log),
    P("decay", "Decaimiento", "ms", 5, 5000, 300, S::Log),
    P("sustain", "Sostenido", "%", 0, 100, 70, S::Linear),
    P("release", "Liberacion", "ms", 5, 10000, 250, S::Log),
    P("gain", "Volumen", "dB", -24, 6, -6, S::Linear),
    P("velocity", "Sensibilidad a la velocidad", "%", 0, 100, 70, S::Linear),
};

const FxParamInfo kSampler[] = {
    P("attack", "Ataque", "ms", 1, 5000, 2, S::Log),
    P("decay", "Decaimiento", "ms", 5, 5000, 500, S::Log),
    P("sustain", "Sostenido", "%", 0, 100, 100, S::Linear),
    P("release", "Liberacion", "ms", 5, 10000, 150, S::Log),
    P("gain", "Volumen", "dB", -24, 12, 0, S::Linear),
    P("velocity", "Sensibilidad a la velocidad", "%", 0, 100, 60, S::Linear),
    P("tune", "Afinacion", "st", -24, 24, 0, S::Linear),
    P("root", "Nota raiz", "nota", 0, 127, 60, S::Linear),
    P("one_shot", "Sonar entera (ignora soltar)", "", 0, 1, 0, S::Toggle),
};

const FxParamInfo kDrums[] = {
    P("kick_tune", "Bombo: afinacion", "Hz", 35, 90, 52, S::Linear),
    P("kick_decay", "Bombo: duracion", "ms", 80, 2000, 450, S::Log),
    P("kick_punch", "Bombo: pegada", "%", 0, 100, 60, S::Linear),
    P("snare_tone", "Caja: tono", "Hz", 120, 320, 190, S::Linear),
    P("snare_decay", "Caja y palmas: duracion", "ms", 40, 800, 190, S::Log),
    P("snappy", "Caja: bordonera", "%", 0, 100, 65, S::Linear),
    P("hat_decay", "Charles cerrado: duracion", "ms", 10, 250, 55, S::Log),
    P("open_decay", "Charles abierto: duracion", "ms", 80, 1500, 420, S::Log),
    P("tom_decay", "Toms: duracion", "ms", 80, 1500, 380, S::Log),
    P("cym_decay", "Platos: duracion", "ms", 300, 5000, 1600, S::Log),
    P("drive", "Saturacion", "%", 0, 100, 15, S::Linear),
    P("gain", "Volumen", "dB", -24, 6, -4, S::Linear),
    P("velocity", "Sensibilidad a la velocidad", "%", 0, 100, 80, S::Linear),
};

const InstrumentInfo kInfos[] = {
    {InstrumentType::Synth, "synth", "SURGE Synth",
     "Sintetizador sustractivo: dos osciladores, filtro paso bajo resonante y envolventes",
     int(sizeof kSynth / sizeof kSynth[0]), kSynth},
    {InstrumentType::Sampler, "sampler", "Sampler",
     "Toca un audio a distintas alturas desde una nota raiz, con envolvente", int(sizeof kSampler / sizeof kSampler[0]),
     kSampler},
    {InstrumentType::Drums, "drums", "SURGE Drums",
     "Bateria sintetizada (mapa General MIDI): bombo 36, caja 38, palmas 39, charles 42/46, toms 41-50, platos 49/51",
     int(sizeof kDrums / sizeof kDrums[0]), kDrums},
};

std::string fmt(const char* f, double v) {
    char b[64];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

inline float dbLin(float db) { return std::pow(10.0f, db / 20.0f); }
// Coeficiente de una curva exponencial que recorre ~99 % (-40 dB) en 'ms'.
inline float expCoef(float ms, int sr) { return std::exp(-4.6f / (std::max(0.1f, ms) * 0.001f * float(sr))); }

// Correccion PolyBLEP de una discontinuidad en la fase 0 (t en [0,1), dt = incremento).
inline float polyBlep(double t, double dt) {
    if (t < dt) {
        t /= dt;
        return float(t + t - t * t - 1.0);
    }
    if (t > 1.0 - dt) {
        t = (t - 1.0) / dt;
        return float(t * t + t + t + 1.0);
    }
    return 0.0f;
}

inline float osc(int wave, double ph, double dt) {
    switch (wave) {
        case 0: return float(2.0 * ph - 1.0) - polyBlep(ph, dt);
        case 1: {
            float v = ph < 0.5 ? 1.0f : -1.0f;
            v += polyBlep(ph, dt);
            double p2 = ph + 0.5;
            if (p2 >= 1.0) p2 -= 1.0;
            return v - polyBlep(p2, dt);
        }
        case 2: return float(4.0 * std::fabs(ph - 0.5) - 1.0);
        default: return float(std::sin(ph * 6.283185307179586));
    }
}

}  // namespace

std::string midiNoteName(int pitch) {
    static const char* const n[] = {"Do", "Do#", "Re", "Re#", "Mi", "Fa", "Fa#", "Sol", "Sol#", "La", "La#", "Si"};
    pitch = std::clamp(pitch, 0, 127);
    return std::string(n[pitch % 12]) + std::to_string(pitch / 12 - 1);
}

InstParams synthPreset(const std::string& key) {
    using namespace instp;
    InstParams p = instrumentDefaults(InstrumentType::Synth);
    auto set = [&](std::initializer_list<std::pair<int, float>> v) {
        for (auto& [i, x] : v) p[size_t(i)] = x;
    };
    if (key == "pad")  // sierras desafinadas, ataque y cola largos, filtro oscuro
        set({{SyWave, 0}, {SyDetune, 14}, {SyMix2, 70}, {SyCutoff, 1600}, {SyReso, 10}, {SyEnvAmt, 15},
             {SyFDecay, 1500}, {SyAtk, 350}, {SyDec, 800}, {SySus, 80}, {SyRel, 900}, {SyGain, -12}, {SyVel, 40}});
    else if (key == "bass")  // cuadrada filtrada y con golpe de filtro
        set({{SyWave, 1}, {SyDetune, 3}, {SyMix2, 30}, {SyCutoff, 420}, {SyReso, 25}, {SyEnvAmt, 45},
             {SyFDecay, 180}, {SyAtk, 2}, {SyDec, 250}, {SySus, 75}, {SyRel, 80}, {SyGain, -6}, {SyVel, 60}});
    else if (key == "lead")
        set({{SyWave, 0}, {SyDetune, 6}, {SyMix2, 40}, {SyCutoff, 3800}, {SyReso, 20}, {SyEnvAmt, 30},
             {SyFDecay, 300}, {SyAtk, 8}, {SyDec, 300}, {SySus, 70}, {SyRel, 220}, {SyGain, -9}, {SyVel, 70}});
    else if (key == "keys")
        set({{SyWave, 2}, {SyDetune, 4}, {SyMix2, 35}, {SyCutoff, 2600}, {SyReso, 5}, {SyEnvAmt, 50},
             {SyFDecay, 600}, {SyAtk, 3}, {SyDec, 900}, {SySus, 30}, {SyRel, 400}, {SyGain, -10}, {SyVel, 70}});
    return p;
}

const char* drumNoteName(int pitch) {
    switch (pitch) {
        case gm::Kick2: return "Bombo 2";
        case gm::Kick: return "Bombo";
        case gm::Rim: return "Aro";
        case gm::Snare: return "Caja";
        case gm::Clap: return "Palmas";
        case gm::Snare2: return "Caja 2";
        case gm::TomLowFloor: return "Tom base grave";
        case gm::HatClosed: return "Charles cerrado";
        case gm::TomHighFloor: return "Tom base";
        case gm::HatPedal: return "Charles pedal";
        case gm::TomLow: return "Tom grave";
        case gm::HatOpen: return "Charles abierto";
        case gm::TomLowMid: return "Tom medio";
        case gm::TomHiMid: return "Tom medio agudo";
        case gm::Crash: return "Crash";
        case gm::TomHigh: return "Tom agudo";
        case gm::Ride: return "Ride";
        case gm::China: return "China";
        case gm::RideBell: return "Campana del ride";
        case gm::Splash: return "Splash";
        case gm::Cowbell: return "Cencerro";
        case gm::Crash2: return "Crash 2";
        case gm::Ride2: return "Ride 2";
        default: return "";
    }
}

namespace {

inst::EngineEntry engineEntry(InstrumentType t) {
    switch (t) {
        case InstrumentType::Bass808: return inst::bass808Entry();
        case InstrumentType::Kit: return inst::kitEntry();
        case InstrumentType::Keys: return inst::keysEntry();
        case InstrumentType::Piano: return inst::pianoEntry();
        case InstrumentType::Plucked: return inst::pluckedEntry();
        case InstrumentType::Ensemble: return inst::ensembleEntry();
        case InstrumentType::Wind: return inst::windEntry();
        case InstrumentType::Lead: return inst::leadEntry();
        default: return inst::fxEntry();
    }
}

std::unique_ptr<inst::InstEngine> makeEngine(InstrumentType t, int sr) {
    switch (t) {
        case InstrumentType::Bass808: return inst::makeBass808(sr);
        case InstrumentType::Kit: return inst::makeKit(sr);
        case InstrumentType::Keys: return inst::makeKeys(sr);
        case InstrumentType::Piano: return inst::makePiano(sr);
        case InstrumentType::Plucked: return inst::makePlucked(sr);
        case InstrumentType::Ensemble: return inst::makeEnsemble(sr);
        case InstrumentType::Wind: return inst::makeWind(sr);
        case InstrumentType::Lead: return inst::makeLead(sr);
        case InstrumentType::Fx: return inst::makeFx(sr);
        default: return nullptr;
    }
}

bool hasEngine(InstrumentType t) { return t >= InstrumentType::Bass808 && t < InstrumentType::Count; }

}  // namespace

const InstrumentInfo& instrumentInfo(InstrumentType t) {
    if (hasEngine(t)) return engineEntry(t).info;
    return kInfos[std::clamp(int(t), 0, int(InstrumentType::Drums))];
}

bool instrumentTypeFromKey(const std::string& key, InstrumentType& out) {
    for (int i = 0; i < int(InstrumentType::Count); ++i)
        if (key == instrumentInfo(InstrumentType(i)).key) {
            out = InstrumentType(i);
            return true;
        }
    return false;
}

const std::vector<InstrumentPreset>& instrumentPresets(InstrumentType t) {
    static const std::vector<InstrumentPreset> none;
    return hasEngine(t) ? engineEntry(t).presets : none;
}

const InstrumentPreset* findInstrumentPreset(const std::string& key) {
    for (int i = int(InstrumentType::Bass808); i < int(InstrumentType::Count); ++i)
        for (const InstrumentPreset& p : instrumentPresets(InstrumentType(i)))
            if (key == p.key) return &p;
    return nullptr;
}

const char* instrumentNoteName(InstrumentType t, int pitch) {
    if (t == InstrumentType::Drums) return drumNoteName(pitch);
    if (t == InstrumentType::Kit) return inst::kitNoteName(pitch);
    if (t == InstrumentType::Fx) return inst::fxNoteName(pitch);
    return "";
}

InstParams instrumentDefaults(InstrumentType t) {
    InstParams p{};
    const InstrumentInfo& in = instrumentInfo(t);
    for (int i = 0; i < in.numParams; ++i) p[size_t(i)] = in.params[i].def;
    return p;
}

float instrumentClampParam(InstrumentType t, int index, float v) {
    const InstrumentInfo& in = instrumentInfo(t);
    if (index < 0 || index >= in.numParams) return 0.0f;
    const FxParamInfo& p = in.params[index];
    if (!std::isfinite(v)) return p.def;
    v = std::clamp(v, p.min, p.max);
    if (p.scale == FxScale::Choice || p.scale == FxScale::Toggle || std::string(p.unit) == "nota" ||
        std::string(p.unit) == "st")
        v = std::round(v);
    return v;
}

std::string instrumentFormatParam(InstrumentType t, int index, float v) {
    const InstrumentInfo& in = instrumentInfo(t);
    if (index < 0 || index >= in.numParams) return "";
    const FxParamInfo& p = in.params[index];
    if (p.scale == FxScale::Choice) return p.choices[std::clamp(int(std::lround(v)), 0, int(p.max))];
    if (p.scale == FxScale::Toggle) return v >= 0.5f ? "Si" : "No";
    const std::string unit = p.unit;
    if (unit == "nota") return midiNoteName(int(std::lround(v)));
    if (unit == "st") return fmt("%+.0f st", v);
    if (unit == "ct") return fmt("%.0f cent.", v);
    if (unit == "Hz") return v >= 1000.0f ? fmt("%.2f kHz", v / 1000.0) : fmt("%.0f Hz", v);
    if (unit == "ms") return fmt(v < 100.0f ? "%.1f ms" : "%.0f ms", v);
    if (unit == "%") return fmt("%.0f %%", v);
    if (unit == "dB") return fmt("%.1f dB", v);
    if (unit == "s") return fmt("%.2f s", v);
    return fmt("%.2f", v);
}

double instrumentTailSeconds(InstrumentType t, const InstParams& p) {
    if (hasEngine(t)) return inst::engineTailSeconds(t, p);
    if (t == InstrumentType::Drums) {
        using namespace instp;
        // Cada golpe dura hasta -80 dB = el doble de su duracion (-40 dB).
        const float m = std::max({p[DrKickDecay], p[DrSnareDecay], p[DrOpenDecay], p[DrTomDecay], p[DrCymDecay]});
        return 2.0 * double(m) / 1000.0 + 0.05;
    }
    // La liberacion llega a -40 dB en su tiempo y a -80 dB (fin de la voz) en el doble.
    const float rel = t == InstrumentType::Synth ? p[instp::SyRel] : p[instp::SaRel];
    return 2.0 * double(std::max(5.0f, rel)) / 1000.0 + 0.01;
}

// ---------------------------------------------------------------------------

InstrumentProcessor::InstrumentProcessor(InstrumentType type, int sampleRate)
    : type_(type), sr_(std::max(8000, sampleRate)), engine_(makeEngine(type, sr_)) {
    for (auto& e : liveBuf_) e.store(0);
}

InstrumentProcessor::~InstrumentProcessor() = default;

bool InstrumentProcessor::pushLive(bool on, int pitch, float velocity) {
    const uint32_t w = liveW_.load(std::memory_order_relaxed);
    if (w - liveR_.load(std::memory_order_acquire) >= kLiveCap) return false;
    const uint32_t vel = uint32_t(std::clamp(int(std::lround(velocity * 127.0f)), 1, 127));
    const uint32_t ev = (on ? 0x80000000u : 0u) | (uint32_t(std::clamp(pitch, 0, 127)) << 8) | vel;
    liveBuf_[w % kLiveCap].store(ev, std::memory_order_relaxed);
    liveW_.store(w + 1, std::memory_order_release);
    return true;
}

void InstrumentProcessor::allLiveOff() { allOff_.store(true, std::memory_order_release); }

bool InstrumentProcessor::active() const {
    return activeCount_.load(std::memory_order_relaxed) > 0 ||
           liveW_.load(std::memory_order_acquire) != liveR_.load(std::memory_order_acquire) ||
           allOff_.load(std::memory_order_acquire);
}

int InstrumentProcessor::activeVoices() const { return activeCount_.load(std::memory_order_relaxed); }

void InstrumentProcessor::resetTimeline() {
    if (engine_) engine_->reset();
    for (Voice& v : voices_)
        if (!v.live) v.on = false;
    expectPos_ = INT64_MIN;
}

void InstrumentProcessor::releaseLive(int pitch) {
    for (Voice& v : voices_)
        if (v.on && v.live && !v.released && v.pitch == pitch) {
            v.released = true;
            v.stage = 2;
        }
}

void InstrumentProcessor::startVoice(int pitch, float vel, bool live, int64_t end, int64_t elapsed,
                                     const InstParams& p) {
    // Voz libre; si no hay, la mas silenciosa de las que se estan soltando o, si no, la mas antigua.
    Voice* v = nullptr;
    for (Voice& c : voices_)
        if (!c.on) {
            v = &c;
            break;
        }
    if (!v) {
        for (Voice& c : voices_)
            if (c.released && (!v || c.env < v->env)) v = &c;
        if (!v)
            for (Voice& c : voices_)
                if (!v || c.age < v->age) v = &c;
    }
    const bool stolen = v->on;
    const float prevEnv = stolen ? v->env : 0.0f;
    if (type_ == InstrumentType::Drums) {
        // Un golpe no se retoma a mitad (tras un salto de posicion).
        if (elapsed > 0) return;
        // El charles cerrado o el de pedal ahogan al abierto.
        if (pitch == gm::HatClosed || pitch == gm::HatPedal)
            for (Voice& c : voices_)
                if (c.on && c.pitch == gm::HatOpen) c.choking = true;
        v->on = true;
        v->live = live;
        v->released = false;
        v->pitch = pitch;
        v->vel = std::clamp(vel, 0.0f, 1.0f);
        v->end = end;
        v->age = ++ageCounter_;
        v->t = 0;
        v->rng = 0x9E3779B9u ^ (uint32_t(pitch) * 2654435761u) ^ v->age;
        for (double& m : v->mph) m = 0.0;
        v->ph1 = v->ph2 = 0.0;
        v->ic1 = v->ic2 = v->d1 = v->d2 = 0.0f;
        v->choke = 1.0f;
        v->choking = false;
        v->env = 1.0f;
        // Un golpe que roba una voz que sonaba empieza con un fundido de 2 ms (sin chasquido).
        v->fenv = stolen && prevEnv > 1e-3f ? 0.0f : 1.0f;
        auto g = [&](double fc) { return float(std::tan(3.141592653589793 * std::min(fc, 0.45 * sr_) / sr_)); };
        switch (pitch) {
            case gm::Snare:
            case gm::Snare2: v->g1 = g(1000); v->g2 = g(5500); break;
            case gm::Clap: v->g1 = g(1150); v->g2 = g(3200); break;
            case gm::HatClosed:
            case gm::HatPedal:
            case gm::HatOpen: v->g1 = g(7200); v->g2 = g(13000); break;
            case gm::Crash:
            case gm::Crash2:
            case gm::Splash:
            case gm::China: v->g1 = g(4800); v->g2 = g(14000); break;
            case gm::Ride:
            case gm::Ride2:
            case gm::RideBell: v->g1 = g(3200); v->g2 = g(12000); break;
            case gm::Cowbell: v->g1 = g(780); break;
            default: v->g1 = g(3000); v->g2 = g(8000); break;
        }
        return;
    }
    const bool synth = type_ == InstrumentType::Synth;
    const float atk = synth ? p[instp::SyAtk] : p[instp::SaAtk];
    const float dec = synth ? p[instp::SyDec] : p[instp::SaDec];
    const float sus = (synth ? p[instp::SySus] : p[instp::SaSus]) / 100.0f;
    v->on = true;
    v->live = live;
    v->released = false;
    v->pitch = pitch;
    v->vel = std::clamp(vel, 0.0f, 1.0f);
    v->end = end;
    v->age = ++ageCounter_;
    if (!stolen) {
        v->ph1 = v->ph2 = 0.0;
        v->ic1 = v->ic2 = 0.0f;
    }
    v->spos = 0.0;
    v->fenv = 1.0f;
    // Una voz robada sigue desde su nivel actual (sin salto de amplitud).
    v->env = prevEnv;
    v->stage = 0;
    if (elapsed > 0) {
        // Arranque a mitad de nota (tras un salto): envolventes en el punto que les toca.
        const double es = double(elapsed);
        const double atkS = double(atk) * 0.001 * sr_;
        if (es < atkS) {
            v->env = float(es / atkS);
        } else {
            v->stage = 1;
            v->env = sus + (1.0f - sus) * std::pow(expCoef(dec, sr_), float(es - atkS));
        }
        if (synth) v->fenv = std::pow(expCoef(p[instp::SyFDecay], sr_), float(es));
        if (!synth) {
            const double step = std::exp2((double(pitch) - double(p[instp::SaRoot]) + double(p[instp::SaTune])) / 12.0);
            v->spos = es * step;
        }
    }
}

float InstrumentProcessor::synthSample(Voice& v, const InstParams& p) {
    using namespace instp;
    const int wave = std::clamp(int(p[SyWave]), 0, 3);
    const double f1 = midiToHz(v.pitch);
    const double f2 = f1 * std::exp2(double(p[SyDetune]) / 1200.0);
    const double dt1 = std::min(0.45, f1 / sr_), dt2 = std::min(0.45, f2 / sr_);
    const float m2 = p[SyMix2] / 100.0f;
    float s = osc(wave, v.ph1, dt1) * (1.0f - 0.5f * m2) + osc(wave, v.ph2, dt2) * m2;
    v.ph1 += dt1;
    if (v.ph1 >= 1.0) v.ph1 -= 1.0;
    v.ph2 += dt2;
    if (v.ph2 >= 1.0) v.ph2 -= 1.0;
    // Filtro de variables de estado (TPT): estable aunque el corte cambie en cada muestra.
    double fc = double(p[SyCutoff]) * std::exp2(4.0 * double(p[SyEnvAmt]) / 100.0 * v.fenv);
    fc = std::clamp(fc, 20.0, 0.45 * sr_);
    const float g = float(std::tan(3.141592653589793 * fc / sr_));
    const float k = 2.0f - 1.96f * p[SyReso] / 100.0f;
    const float a1 = 1.0f / (1.0f + g * (g + k));
    const float a2 = g * a1, a3 = g * a2;
    const float v3 = s - v.ic2;
    const float v1 = a1 * v.ic1 + a2 * v3;
    const float v2 = v.ic2 + a2 * v.ic1 + a3 * v3;
    v.ic1 = 2.0f * v1 - v.ic1;
    v.ic2 = 2.0f * v2 - v.ic2;
    return v2;
}

void InstrumentProcessor::samplerSample(Voice& v, const InstParams& p, const SampleRef& smp, float& l, float& r) {
    l = r = 0.0f;
    if (smp.frames < 2 || !smp.ch[0]) {
        v.on = false;
        return;
    }
    const int64_t i = int64_t(v.spos);
    if (i >= smp.frames - 1) {
        v.on = false;
        return;
    }
    const float t = float(v.spos - double(i));
    // Interpolacion de Hermite (4 puntos).
    auto at = [&](const float* c, int64_t k) { return c[std::clamp<int64_t>(k, 0, smp.frames - 1)]; };
    auto herm = [&](const float* c) {
        const float xm1 = at(c, i - 1), x0 = at(c, i), x1 = at(c, i + 1), x2 = at(c, i + 2);
        const float c1 = 0.5f * (x1 - xm1);
        const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * t + c2) * t + c1) * t + x0;
    };
    l = herm(smp.ch[0]);
    r = (smp.channels > 1 && smp.ch[1]) ? herm(smp.ch[1]) : l;
    v.spos += std::exp2((double(v.pitch) - double(p[instp::SaRoot]) + double(p[instp::SaTune])) / 12.0);
}

namespace {

inline float noise(uint32_t& s) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return float(int32_t(s)) * (1.0f / 2147483648.0f);
}
// Filtro de variables de estado (TPT). k = 1/Q. Devuelve paso bajo, banda y alto.
inline void svf(float x, float g, float k, float& ic1, float& ic2, float& lp, float& bp, float& hp) {
    const float a1 = 1.0f / (1.0f + g * (g + k));
    const float v1 = a1 * (ic1 + g * (x - ic2));
    const float v2 = ic2 + g * v1;
    ic1 = 2.0f * v1 - ic1;
    ic2 = 2.0f * v2 - ic2;
    lp = v2;
    bp = v1;
    hp = x - k * v1 - v2;
}
// Envolvente exponencial que llega a -40 dB en 'sec' segundos.
inline float decayEnv(float ts, float sec) { return std::exp(-4.6f * ts / std::max(0.001f, sec)); }

// Frecuencias de los seis osciladores cuadrados del charles y los platos (inarmonicas, al estilo de
// las cajas de ritmos analogicas).
constexpr double kMetal[6] = {205.3, 304.4, 369.6, 522.7, 540.0, 800.0};

}  // namespace

bool InstrumentProcessor::drumSample(Voice& v, const InstParams& p, float& l, float& r) {
    using namespace instp;
    const float ts = float(v.t) / float(sr_);
    ++v.t;
    const double sr = double(sr_);
    float s = 0.0f, env = 0.0f, pan = 0.0f;
    auto metal = [&](double mult) {
        float m = 0.0f;
        for (int i = 0; i < 6; ++i) {
            v.mph[i] += kMetal[i] * mult / sr;
            if (v.mph[i] >= 1.0) v.mph[i] -= 1.0;
            m += v.mph[i] < 0.5 ? 1.0f : -1.0f;
        }
        return m / 6.0f;
    };
    float lp, bp, hp, lp2, bp2, hp2;
    switch (v.pitch) {
        case gm::Kick2:
        case gm::Kick: {
            const float punch = p[DrKickPunch] / 100.0f;
            const double f = double(p[DrKickTune]) * (v.pitch == gm::Kick2 ? 0.9 : 1.0) *
                             (1.0 + 3.0 * punch * std::exp(-ts / 0.03f));
            v.ph1 += f / sr;
            if (v.ph1 >= 1.0) v.ph1 -= 1.0;
            env = decayEnv(ts, p[DrKickDecay] / 1000.0f);
            const float click = noise(v.rng) * std::exp(-ts / 0.0012f) * 0.35f * punch;
            s = float(std::sin(v.ph1 * 6.283185307179586)) * env + click;
            break;
        }
        case gm::Snare:
        case gm::Snare2:
        case gm::Rim: {
            if (v.pitch == gm::Rim) {
                v.ph1 += 1700.0 / sr;
                v.ph2 += 455.0 / sr;
                if (v.ph1 >= 1.0) v.ph1 -= 1.0;
                if (v.ph2 >= 1.0) v.ph2 -= 1.0;
                env = decayEnv(ts, 0.035f);
                s = (0.6f * float(std::sin(v.ph1 * 6.283185307179586)) + 0.4f * float(std::sin(v.ph2 * 6.283185307179586))) *
                        env + noise(v.rng) * std::exp(-ts / 0.0008f) * 0.4f;
                break;
            }
            const float snappy = p[DrSnappy] / 100.0f;
            const float dec = p[DrSnareDecay] / 1000.0f * (v.pitch == gm::Snare2 ? 0.8f : 1.0f);
            const double f = double(p[DrSnareTone]) * (1.0 + 0.25 * std::exp(-ts / 0.01f));
            v.ph1 += f / sr;
            v.ph2 += f * 1.62 / sr;
            if (v.ph1 >= 1.0) v.ph1 -= 1.0;
            if (v.ph2 >= 1.0) v.ph2 -= 1.0;
            const float te = decayEnv(ts, dec * 0.45f);
            const float tone = (0.65f * float(std::sin(v.ph1 * 6.283185307179586)) +
                                0.35f * float(std::sin(v.ph2 * 6.283185307179586))) * te;
            svf(noise(v.rng), v.g1, 1.4f, v.ic1, v.ic2, lp, bp, hp);
            svf(hp, v.g2, 1.4f, v.d1, v.d2, lp2, bp2, hp2);
            const float ne = decayEnv(ts, dec);
            env = std::max(te, ne);
            s = tone * (1.0f - 0.6f * snappy) + lp2 * ne * snappy * 1.3f;
            break;
        }
        case gm::Clap: {
            const float dec = p[DrSnareDecay] / 1000.0f;
            // Tres palmadas seguidas y la cola.
            float e = 0.0f;
            for (float t0 : {0.0f, 0.011f, 0.022f})
                if (ts >= t0) e = std::max(e, std::exp(-(ts - t0) / 0.0045f));
            const float tail = ts >= 0.031f ? 0.7f * decayEnv(ts - 0.031f, dec * 0.9f) : 0.0f;
            env = std::max(e, tail);
            svf(noise(v.rng), v.g1, 0.7f, v.ic1, v.ic2, lp, bp, hp);
            svf(bp, v.g2, 1.2f, v.d1, v.d2, lp2, bp2, hp2);
            s = lp2 * env * 2.6f;
            if (ts < 0.031f) env = 1.0f;  // no terminar entre palmadas
            break;
        }
        case gm::HatClosed:
        case gm::HatPedal:
        case gm::HatOpen: {
            const float dec = v.pitch == gm::HatOpen ? p[DrOpenDecay] : p[DrHatDecay] * (v.pitch == gm::HatPedal ? 0.7f : 1.0f);
            const float m = metal(1.0) * 0.8f + noise(v.rng) * 0.2f;
            svf(m, v.g1, 1.2f, v.ic1, v.ic2, lp, bp, hp);
            svf(hp, v.g2, 1.0f, v.d1, v.d2, lp2, bp2, hp2);
            env = decayEnv(ts, dec / 1000.0f);
            s = lp2 * env * 1.6f;
            pan = 0.25f;
            break;
        }
        case gm::TomLowFloor:
        case gm::TomHighFloor:
        case gm::TomLow:
        case gm::TomLowMid:
        case gm::TomHiMid:
        case gm::TomHigh: {
            double base = 80;
            switch (v.pitch) {
                case gm::TomLowFloor: base = 78; pan = -0.35f; break;
                case gm::TomHighFloor: base = 92; pan = -0.25f; break;
                case gm::TomLow: base = 110; pan = -0.1f; break;
                case gm::TomLowMid: base = 130; pan = 0.05f; break;
                case gm::TomHiMid: base = 155; pan = 0.2f; break;
                default: base = 185; pan = 0.3f; break;
            }
            v.ph1 += base * (1.0 + 0.6 * std::exp(-ts / 0.06f)) / sr;
            if (v.ph1 >= 1.0) v.ph1 -= 1.0;
            env = decayEnv(ts, p[DrTomDecay] / 1000.0f * float(110.0 / base));
            s = float(std::sin(v.ph1 * 6.283185307179586)) * env + noise(v.rng) * std::exp(-ts / 0.004f) * 0.25f;
            break;
        }
        case gm::Crash:
        case gm::Crash2:
        case gm::Splash:
        case gm::China:
        case gm::Ride:
        case gm::Ride2:
        case gm::RideBell: {
            const bool ride = v.pitch == gm::Ride || v.pitch == gm::Ride2 || v.pitch == gm::RideBell;
            float dec = p[DrCymDecay] / 1000.0f;
            if (ride) dec *= 0.65f;
            if (v.pitch == gm::Splash) dec *= 0.35f;
            const float m = metal(v.pitch == gm::RideBell ? 1.0 : (ride ? 1.45 : 1.9)) * (v.pitch == gm::RideBell ? 0.9f : 0.55f) +
                            noise(v.rng) * (ride ? 0.15f : 0.45f);
            svf(m, v.g1, 1.0f, v.ic1, v.ic2, lp, bp, hp);
            svf(hp, v.g2, 1.0f, v.d1, v.d2, lp2, bp2, hp2);
            env = decayEnv(ts, dec);
            // Ataque de 2 ms en los crash: sin el golpe seco del charles.
            const float atk = ride ? 1.0f : std::min(1.0f, ts / 0.002f);
            s = lp2 * env * atk * (ride ? 1.0f : 1.2f);
            pan = v.pitch == gm::Crash2 || v.pitch == gm::Ride2 ? 0.3f : -0.2f;
            break;
        }
        case gm::Cowbell: {
            float m = 0.0f;
            for (int i = 4; i < 6; ++i) {
                v.mph[i] += kMetal[i] / sr;
                if (v.mph[i] >= 1.0) v.mph[i] -= 1.0;
                m += v.mph[i] < 0.5 ? 0.5f : -0.5f;
            }
            svf(m, v.g1, 0.5f, v.ic1, v.ic2, lp, bp, hp);
            env = decayEnv(ts, 0.18f) * 0.6f + 0.4f * std::exp(-ts / 0.012f);
            s = bp * env;
            pan = 0.15f;
            break;
        }
        default: return false;  // nota que no esta en el kit
    }
    if (v.choking) {
        v.choke *= std::exp(-1.0f / (0.004f * float(sr_)));  // ~4 ms
        s *= v.choke;
        env *= v.choke;
    }
    if (v.fenv < 1.0f) {
        v.fenv = std::min(1.0f, v.fenv + 1.0f / (0.002f * float(sr_)));
        s *= v.fenv;
    }
    l = s * std::min(1.0f, 1.0f - pan);
    r = s * std::min(1.0f, 1.0f + pan);
    v.env = env;
    return env > 1e-4f;
}

void InstrumentProcessor::renderVoices(int64_t pos, int from, int to, bool timeline, const InstParams& p,
                                       const SampleRef& smp, float* L, float* R) {
    if (to <= from) return;
    using namespace instp;
    if (type_ == InstrumentType::Drums) {
        const float velSens = p[DrVel] / 100.0f;
        const float gain = dbLin(p[DrGain]) * 0.7f;
        const float drive = p[DrDrive] / 100.0f;
        const float k = 1.0f + 3.0f * drive;
        const float norm = 1.0f / std::tanh(k);
        for (Voice& v : voices_) {
            if (!v.on) continue;
            const float vg = gain * ((1.0f - velSens) + velSens * v.vel * v.vel);
            for (int i = from; i < to; ++i) {
                float l, r;
                if (!drumSample(v, p, l, r)) {
                    v.on = false;
                    break;
                }
                if (drive > 0.0f) {
                    l = std::tanh(k * l) * norm;
                    r = std::tanh(k * r) * norm;
                }
                L[i] += l * vg;
                R[i] += r * vg;
            }
        }
        return;
    }
    const bool synth = type_ == InstrumentType::Synth;
    const float atkInc = 1.0f / std::max(1.0f, (synth ? p[SyAtk] : p[SaAtk]) * 0.001f * float(sr_));
    const float kd = expCoef(synth ? p[SyDec] : p[SaDec], sr_);
    const float kr = expCoef(synth ? p[SyRel] : p[SaRel], sr_);
    const float kf = synth ? expCoef(p[SyFDecay], sr_) : 1.0f;
    const float sus = (synth ? p[SySus] : p[SaSus]) / 100.0f;
    const float velSens = (synth ? p[SyVel] : p[SaVel]) / 100.0f;
    const float gain = dbLin(synth ? p[SyGain] : p[SaGain]) * (synth ? 0.35f : 1.0f);
    const bool oneShot = !synth && p[SaOneShot] >= 0.5f;
    for (Voice& v : voices_) {
        if (!v.on) continue;
        const float vg = gain * ((1.0f - velSens) + velSens * v.vel * v.vel);
        for (int i = from; i < to && v.on; ++i) {
            if (!v.live && !v.released && !oneShot && (!timeline || pos + i >= v.end)) {
                v.released = true;
                v.stage = 2;
            }
            if (v.live && v.released && oneShot && v.stage == 2) v.stage = 1;  // sonar entera: no se suelta
            // Envolvente.
            if (v.stage == 0) {
                v.env += atkInc;
                if (v.env >= 1.0f) {
                    v.env = 1.0f;
                    v.stage = 1;
                }
            } else if (v.stage == 1) {
                v.env = sus + (v.env - sus) * kd;
            } else {
                v.env *= kr;
                if (v.env < 1e-4f) {
                    v.on = false;
                    break;
                }
            }
            v.fenv *= kf;
            if (synth) {
                const float s = synthSample(v, p) * v.env * vg;
                L[i] += s;
                R[i] += s;
            } else {
                float l, r;
                samplerSample(v, p, smp, l, r);
                const float e = v.env * vg;
                L[i] += l * e;
                R[i] += r * e;
            }
        }
    }
}

// Mismo reparto que render() para los motores 2.0. La nota-off la pone cada motor en su muestra.
// Salto de posicion: se sueltan las notas que sonaban y entran las que ya estaban en curso aqui.
// Un bus con latencia obliga a leer un poco por delante, asi que la nota que cae justo en el punto de partida (o al
// volver al principio de un bucle) parece ya empezada: sin mas, perderia el ataque. Las que han empezado hace nada se
// recorren desde su principio; si aun quedan colas sonando no se pueden adelantar, y entran enteras un poco tarde.
void InstrumentProcessor::jumpEngine(const InstNote* notes, size_t count, int64_t pos, const InstParams& p) {
    constexpr int kCatchUp = 1024;  // muestras: mas que la latencia del limitador del master
    engine_->releaseTimeline();
    auto begin = [&](const InstNote& q, int64_t at, int64_t elapsed) {
        engine_->start(inst::NoteEvent{q.pitch, q.velocity, false, at, q.end, elapsed, inst::noteSeed(q.start, q.pitch)}, p);
    };
    const InstNote* const end = notes + count;
    const InstNote* const recent = std::lower_bound(notes, end, pos - kCatchUp, [](const InstNote& a, int64_t v) { return a.start < v; });
    const bool any = recent != end && recent->start < pos, quiet = engine_->voices() == 0;
    const int64_t from = any && quiet ? recent->start : pos;
    int chased = 0;
    for (const InstNote* q = notes; q != recent && chased < kInstVoices; ++q)
        if (q->end > from) {
            begin(*q, q->start, from - q->start);
            ++chased;
        }
    if (!any) return;
    if (!quiet) {
        for (const InstNote* q = recent; q != end && q->start < pos; ++q)
            if (q->end > pos) begin(*q, pos, 0);
        return;
    }
    float skipL[kCatchUp] = {}, skipR[kCatchUp] = {};
    int cursor = 0;
    for (const InstNote* q = recent; q != end && q->start < pos; ++q) {
        const int off = int(q->start - from);
        engine_->process(from, cursor, off, p, skipL, skipR);
        begin(*q, q->start, 0);
        cursor = off;
    }
    engine_->process(from, cursor, int(pos - from), p, skipL, skipR);
}

void InstrumentProcessor::renderEngine(const InstNote* notes, size_t count, int64_t pos, int n, bool timeline,
                                       const InstParams& p, float* L, float* R) {
    using inst::NoteEvent;
    if (allOff_.exchange(false, std::memory_order_acq_rel)) engine_->releaseLive(-1);
    uint32_t r = liveR_.load(std::memory_order_relaxed);
    const uint32_t w = liveW_.load(std::memory_order_acquire);
    while (r != w) {
        const uint32_t ev = liveBuf_[r % kLiveCap].load(std::memory_order_relaxed);
        ++r;
        const int pitch = int((ev >> 8) & 0x7F);
        if (ev & 0x80000000u)
            engine_->start(NoteEvent{pitch, float(ev & 0x7F) / 127.0f, true, pos, INT64_MAX, 0,
                                     inst::noteSeed(int64_t(++ageCounter_), pitch)},
                           p);
        else
            engine_->releaseLive(pitch);
    }
    liveR_.store(r, std::memory_order_release);

    auto begin = [&](const InstNote& q, int64_t elapsed) {
        engine_->start(NoteEvent{q.pitch, q.velocity, false, q.start, q.end, elapsed, inst::noteSeed(q.start, q.pitch)}, p);
    };
    int cursor = 0;
    if (!timeline) {
        engine_->releaseTimeline();
        if (expectPos_ != INT64_MIN) freePos_ = expectPos_;
        expectPos_ = INT64_MIN;
        pos = freePos_;
        freePos_ += n;
    } else {
        if (pos != expectPos_) jumpEngine(notes, count, pos, p);
        const InstNote* q =
            std::lower_bound(notes, notes + count, pos, [](const InstNote& a, int64_t v) { return a.start < v; });
        for (; q < notes + count && q->start < pos + n; ++q) {
            const int off = int(q->start - pos);
            engine_->process(pos, cursor, off, p, L, R);
            begin(*q, 0);
            cursor = off;
        }
        expectPos_ = pos + n;
    }
    engine_->process(pos, cursor, n, p, L, R);
    activeCount_.store(engine_->voices(), std::memory_order_relaxed);
}

void InstrumentProcessor::render(const InstNote* notes, size_t count, int64_t pos, int n, bool timeline,
                                 const InstParams& p, const SampleRef& smp, float* L, float* R) {
    if (engine_) return renderEngine(notes, count, pos, n, timeline, p, L, R);
    // Notas en vivo (al principio del bloque).
    if (allOff_.exchange(false, std::memory_order_acq_rel))
        for (Voice& v : voices_)
            if (v.on && v.live) {
                v.released = true;
                v.stage = 2;
            }
    uint32_t r = liveR_.load(std::memory_order_relaxed);
    const uint32_t w = liveW_.load(std::memory_order_acquire);
    while (r != w) {
        const uint32_t ev = liveBuf_[r % kLiveCap].load(std::memory_order_relaxed);
        ++r;
        const int pitch = int((ev >> 8) & 0x7F);
        if (ev & 0x80000000u)
            startVoice(pitch, float(ev & 0x7F) / 127.0f, true, INT64_MAX, 0, p);
        else
            releaseLive(pitch);
    }
    liveR_.store(r, std::memory_order_release);

    if (!timeline) {
        expectPos_ = INT64_MIN;
        renderVoices(pos, 0, n, false, p, smp, L, R);
    } else {
        if (pos != expectPos_) {
            // Salto: se sueltan las notas que sonaban y arrancan las que ya estaban en curso aqui.
            for (Voice& v : voices_)
                if (v.on && !v.live && !v.released) {
                    v.released = true;
                    v.stage = 2;
                }
            int chased = 0;
            for (size_t k = 0; k < count && notes[k].start < pos && chased < kInstVoices; ++k)
                if (notes[k].end > pos) {
                    startVoice(notes[k].pitch, notes[k].velocity, false, notes[k].end, pos - notes[k].start, p);
                    ++chased;
                }
        }
        const InstNote* first =
            std::lower_bound(notes, notes + count, pos, [](const InstNote& a, int64_t v) { return a.start < v; });
        int cursor = 0;
        for (const InstNote* q = first; q < notes + count && q->start < pos + n; ++q) {
            const int off = int(q->start - pos);
            renderVoices(pos, cursor, off, true, p, smp, L, R);
            startVoice(q->pitch, q->velocity, false, q->end, 0, p);
            cursor = off;
        }
        renderVoices(pos, cursor, n, true, p, smp, L, R);
        expectPos_ = pos + n;
    }
    int act = 0;
    for (const Voice& v : voices_) act += v.on ? 1 : 0;
    activeCount_.store(act, std::memory_order_relaxed);
}

}  // namespace surge
