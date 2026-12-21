#include "dsp/instruments/instrument.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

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

const InstrumentInfo kInfos[] = {
    {InstrumentType::Synth, "synth", "SURGE Synth",
     "Sintetizador sustractivo: dos osciladores, filtro paso bajo resonante y envolventes",
     int(sizeof kSynth / sizeof kSynth[0]), kSynth},
    {InstrumentType::Sampler, "sampler", "Sampler",
     "Toca un audio a distintas alturas desde una nota raiz, con envolvente", int(sizeof kSampler / sizeof kSampler[0]),
     kSampler},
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

const InstrumentInfo& instrumentInfo(InstrumentType t) {
    const int i = std::clamp(int(t), 0, int(InstrumentType::Count) - 1);
    return kInfos[i];
}

bool instrumentTypeFromKey(const std::string& key, InstrumentType& out) {
    for (const auto& i : kInfos)
        if (key == i.key) {
            out = i.type;
            return true;
        }
    return false;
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
    return fmt("%.2f", v);
}

double instrumentTailSeconds(InstrumentType t, const InstParams& p) {
    // La liberacion llega a -40 dB en su tiempo y a -80 dB (fin de la voz) en el doble.
    const float rel = t == InstrumentType::Synth ? p[instp::SyRel] : p[instp::SaRel];
    return 2.0 * double(std::max(5.0f, rel)) / 1000.0 + 0.01;
}

// ---------------------------------------------------------------------------

InstrumentProcessor::InstrumentProcessor(InstrumentType type, int sampleRate)
    : type_(type), sr_(std::max(8000, sampleRate)) {
    for (auto& e : liveBuf_) e.store(0);
}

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

void InstrumentProcessor::renderVoices(int64_t pos, int from, int to, bool timeline, const InstParams& p,
                                       const SampleRef& smp, float* L, float* R) {
    if (to <= from) return;
    using namespace instp;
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

void InstrumentProcessor::render(const InstNote* notes, size_t count, int64_t pos, int n, bool timeline,
                                 const InstParams& p, const SampleRef& smp, float* L, float* R) {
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
