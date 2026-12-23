#include "dsp/effects/fx_processor.h"

#include "dsp/analysis/loudness.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <utility>

#include "dsp/pitch/pitch.h"
#include "dsp/pitch/psola.h"

namespace surge {

using namespace fxp;

namespace {

inline float dbLin(float db) { return std::exp(db * 0.115129254649702f); }  // 10^(db/20)
inline float linDb(float x) { return 20.0f * std::log10(std::max(x, 1e-12f)); }
inline float flushDenormal(float x) { return std::fabs(x) < 1e-20f ? 0.0f : x; }
// Coeficiente de una envolvente de un polo con constante de tiempo 'ms'.
inline float envCoef(double ms, double fs) { return ms <= 0.0 ? 0.0f : float(std::exp(-1.0 / (ms * 0.001 * fs))); }

}  // namespace

// ---------------------------------------------------------------------------
// Base
// ---------------------------------------------------------------------------

FxProcessor::FxProcessor(FxType t, int sampleRate)
    : type_(t), sr_(std::max(8000, sampleRate)), fs_(double(std::max(8000, sampleRate))) {
    // Suavizado de parametros: constante de tiempo de 30 ms, aplicada cada kSub muestras.
    a_ = float(1.0 - std::exp(-double(kSub) / (0.030 * fs_)));
}

void FxProcessor::reset() {
    first_ = true;
    phase_ = 0;
    onReset();
}

void FxProcessor::controlTick(const FxParams& p, const FxContext& ctx) {
    const FxInfo& info = fxInfo(type_);
    bool changed = first_ || ctx.bpm != lastBpm_;
    for (int i = 0; i < info.numParams; ++i) {
        const FxParamInfo& pi = info.params[i];
        float t = p[size_t(i)];
        if (!std::isfinite(t)) t = pi.def;
        t = std::clamp(t, pi.min, pi.max);
        float& s = sm_[i];
        if (first_) {
            s = t;
            continue;
        }
        if (s == t) continue;
        changed = true;
        switch (pi.scale) {
            case FxScale::Choice:
            case FxScale::Toggle: s = t; break;
            case FxScale::Log:
                s = s * std::pow(t / s, a_);
                if (std::fabs(s / t - 1.0f) < 1e-4f) s = t;
                break;
            default:
                s += (t - s) * a_;
                if (std::fabs(t - s) < 1e-4f * (pi.max - pi.min)) s = t;
                break;
        }
    }
    first_ = false;
    lastBpm_ = ctx.bpm;
    if (changed) onParams(sm_, ctx);
}

void FxProcessor::process(float* L, float* R, int n, const FxParams& p, const FxContext& ctx) {
    int i = 0;
    while (i < n) {
        if (phase_ == 0) {
            controlTick(p, ctx);
            onSubBlock();
        }
        const int m = std::min(n - i, kSub - phase_);
        scL_ = ctx.scL ? ctx.scL + i : nullptr;
        scR_ = ctx.scR ? ctx.scR + i : nullptr;
        run(L + i, R + i, m);
        i += m;
        phase_ = (phase_ + m) % kSub;
    }
}

// ---------------------------------------------------------------------------
// EQ parametrico
// ---------------------------------------------------------------------------

void EqDesign::design(const float* v, double sr) {
    // Corte de graves de 24 dB/octava (Butterworth de 4.o orden en dos secciones).
    on[Hp1] = on[Hp2] = v[EqHpf] > 20.5f;
    if (on[Hp1]) {
        band[Hp1].design(BqType::HighPass, v[EqHpf], 0.541196100, 0, sr);
        band[Hp2].design(BqType::HighPass, v[EqHpf], 1.306562965, 0, sr);
    }
    on[Ls] = std::fabs(v[EqLsG]) > 0.01f;
    if (on[Ls]) band[Ls].design(BqType::LowShelf, v[EqLsF], 0.70710678, v[EqLsG], sr);
    const int pf[3] = {EqP1F, EqP2F, EqP3F};
    for (int k = 0; k < 3; ++k) {
        on[P1 + k] = std::fabs(v[pf[k] + 1]) > 0.01f;
        if (on[P1 + k]) band[P1 + k].design(BqType::Peak, v[pf[k]], v[pf[k] + 2], v[pf[k] + 1], sr);
    }
    on[Hs] = std::fabs(v[EqHsG]) > 0.01f;
    if (on[Hs]) band[Hs].design(BqType::HighShelf, v[EqHsF], 0.70710678, v[EqHsG], sr);
    // Corte de agudos de 12 dB/octava.
    on[Lp] = v[EqLpf] < 19999.0f;
    if (on[Lp]) band[Lp].design(BqType::LowPass, v[EqLpf], 0.70710678, 0, sr);
    outGain = dbLin(v[EqOut]);
}

double EqDesign::magnitudeDb(double f, double sr) const {
    double db = 20.0 * std::log10(std::max(1e-9f, outGain));
    for (int b = 0; b < NumBands; ++b)
        if (on[b]) db += band[b].magnitudeDb(f, sr);
    return db;
}

namespace {

// Corte de agudos que se puede mover deprisa. Responde igual que el biquad de EqDesign (los dos salen de la
// transformacion bilineal), pero guarda variables de estado: en forma directa, un filtro automatizado deja un chasquido
// en lo mas agudo con cada cambio brusco de los coeficientes.
struct MovingLowPass {
    double a1 = 0, a2 = 0, a3 = 0;
    double s1[2] = {0, 0}, s2[2] = {0, 0};
    float wet = -1.0f;  // 0 apagado .. 1 encendido: al cruzar los 20 kHz se funde en 5 ms. -1: sin decidir (tras reset)

    void reset() { wet = -1.0f; }
    void design(double freq, double q, double sr) {
        const double g = std::tan(3.14159265358979323846 * std::clamp(freq, 1.0, 0.49 * sr) / sr);
        a1 = 1.0 / (1.0 + g * (g + 1.0 / q));
        a2 = g * a1;
        a3 = g * a2;
    }
    float tick(float x, int ch) {
        const double v3 = x - s2[ch], v1 = a1 * s1[ch] + a2 * v3, v2 = s2[ch] + a2 * s1[ch] + a3 * v3;
        s1[ch] = 2.0 * v1 - s1[ch];
        s2[ch] = 2.0 * v2 - s2[ch];
        return float(v2);
    }
    void run(float* L, float* R, int n, bool on, double sr) {
        const float goal = on ? 1.0f : 0.0f, step = float(1.0 / (0.005 * sr));
        const bool cold = wet <= 0.0f;
        if (wet < 0.0f) wet = goal;
        if (n <= 0 || (!on && wet == 0.0f)) return;
        if (cold) {
            // Arranca quieto en la muestra que entra, sin salto.
            s1[0] = s1[1] = 0.0;
            s2[0] = L[0];
            s2[1] = R[0];
        }
        for (int i = 0; i < n; ++i) {
            if (wet != goal) wet = std::clamp(wet + (on ? step : -step), 0.0f, 1.0f);
            L[i] += (tick(L[i], 0) - L[i]) * wet;
            R[i] += (tick(R[i], 1) - R[i]) * wet;
        }
    }
};

class EqFx final : public FxProcessor {
public:
    explicit EqFx(int sr) : FxProcessor(FxType::Eq, sr) {}

protected:
    void onReset() override {
        for (auto& b : d_.band) b.clear();
        lp_.reset();
    }
    void onParams(const float* v, const FxContext&) override {
        bool was[EqDesign::NumBands];
        std::memcpy(was, d_.on, sizeof was);
        // Los coeficientes cambian; el estado de cada filtro se conserva.
        EqDesign nd;
        for (int b = 0; b < EqDesign::NumBands; ++b) {
            std::memcpy(nd.band[b].z1, d_.band[b].z1, sizeof nd.band[b].z1);
            std::memcpy(nd.band[b].z2, d_.band[b].z2, sizeof nd.band[b].z2);
        }
        nd.design(v, fs_);
        for (int b = 0; b < EqDesign::NumBands; ++b)
            if (nd.on[b] && !was[b]) nd.band[b].clear();  // banda que se activa: sin estado viejo
        if (nd.on[EqDesign::Lp]) lp_.design(v[EqLpf], 0.70710678, fs_);
        d_ = nd;
    }
    void run(float* L, float* R, int n) override {
        for (int b = 0; b < EqDesign::NumBands; ++b) {
            if (b == EqDesign::Lp) {
                lp_.run(L, R, n, d_.on[b], fs_);
                continue;
            }
            if (!d_.on[b]) continue;
            Biquad& q = d_.band[b];
            for (int i = 0; i < n; ++i) {
                L[i] = q.tick(L[i], 0);
                R[i] = q.tick(R[i], 1);
            }
        }
        if (d_.outGain != 1.0f)
            for (int i = 0; i < n; ++i) {
                L[i] *= d_.outGain;
                R[i] *= d_.outGain;
            }
    }

private:
    EqDesign d_;
    MovingLowPass lp_;
};

// ---------------------------------------------------------------------------
// Compresor (feed-forward, estereo enlazado, rodilla suave)
// ---------------------------------------------------------------------------

class CompFx final : public FxProcessor {
public:
    explicit CompFx(int sr) : FxProcessor(FxType::Compressor, sr) { detRel_ = envCoef(5.0, fs_); }

protected:
    void onReset() override {
        det_ = 0.0f;
        gs_ = 0.0f;
    }
    void onParams(const float* v, const FxContext&) override {
        thr_ = v[CompThr];
        slope_ = 1.0f / std::max(1.0f, v[CompRatio]) - 1.0f;
        knee_ = v[CompKnee];
        makeup_ = dbLin(v[CompMakeup]);
        mix_ = v[CompMix] / 100.0f;
        atk_ = envCoef(v[CompAtk], fs_);
        rel_ = envCoef(v[CompRel], fs_);
    }
    float gainComputer(float x) const {
        const float o = x - thr_;
        if (knee_ > 0.0f && 2.0f * std::fabs(o) <= knee_) {
            const float t = o + knee_ * 0.5f;
            return slope_ * t * t / (2.0f * knee_);
        }
        return o > 0.0f ? slope_ * o : 0.0f;
    }
    void run(float* L, float* R, int n) override {
        float minG = 0.0f;
        for (int i = 0; i < n; ++i) {
            const float x = scL_ ? std::max(std::fabs(scL_[i]), std::fabs(scR_[i]))
                                 : std::max(std::fabs(L[i]), std::fabs(R[i]));
            det_ = std::max(x, det_ * detRel_);
            const float gc = gainComputer(linDb(det_));
            gs_ = gc < gs_ ? atk_ * gs_ + (1.0f - atk_) * gc : rel_ * gs_ + (1.0f - rel_) * gc;
            minG = std::min(minG, gs_);
            const float g = (1.0f - mix_) + mix_ * dbLin(gs_) * makeup_;
            L[i] *= g;
            R[i] *= g;
        }
        det_ = flushDenormal(det_);
        reportGr(minG);
    }

private:
    float det_ = 0, gs_ = 0, detRel_ = 0;
    float thr_ = 0, slope_ = 0, knee_ = 0, makeup_ = 1, mix_ = 1, atk_ = 0, rel_ = 0;
};

// ---------------------------------------------------------------------------
// De-esser (deteccion por paso alto; reduce solo los agudos o toda la senal)
// ---------------------------------------------------------------------------

class DeEssFx final : public FxProcessor {
public:
    explicit DeEssFx(int sr) : FxProcessor(FxType::DeEsser, sr) {
        detRel_ = envCoef(10.0, fs_);
        atk_ = envCoef(1.0, fs_);
        rel_ = envCoef(60.0, fs_);
    }

protected:
    void onReset() override {
        hp_.clear();
        keyHp_.clear();
        shelf_.clear();
        det_ = 0;
        gs_ = 0;
        shelfDb_ = 0;
    }
    void onParams(const float* v, const FxContext&) override {
        Biquad nb;
        nb.design(BqType::HighPass, v[DsFreq], 0.70710678, 0, fs_);
        std::memcpy(nb.z1, hp_.z1, sizeof nb.z1);
        std::memcpy(nb.z2, hp_.z2, sizeof nb.z2);
        hp_ = nb;
        std::memcpy(nb.z1, keyHp_.z1, sizeof nb.z1);
        std::memcpy(nb.z2, keyHp_.z2, sizeof nb.z2);
        keyHp_ = nb;
        if (freq_ != v[DsFreq]) {
            freq_ = v[DsFreq];
            if (shelfDb_ != 0.0f) designShelf(shelfDb_);
        }
        thr_ = v[DsThr];
        range_ = v[DsRange];
        split_ = v[DsMode] < 0.5f;
        listen_ = v[DsListen] >= 0.5f;
    }
    void designShelf(float db) {
        Biquad nb;
        nb.design(BqType::HighShelf, freq_, 0.70710678, db, fs_);
        std::memcpy(nb.z1, shelf_.z1, sizeof nb.z1);
        std::memcpy(nb.z2, shelf_.z2, sizeof nb.z2);
        shelf_ = nb;
        shelfDb_ = db;
    }
    // Modo "solo agudos": estanteria de agudos dinamica (sin desfase entre bandas),
    // con la reduccion calculada al principio de cada tramo de 32 muestras.
    void onSubBlock() override {
        if (split_ && !listen_ && std::fabs(gs_ - shelfDb_) > 0.05f) {
            if (shelfDb_ == 0.0f) shelf_.clear();
            designShelf(gs_ > -0.05f ? 0.0f : gs_);
        }
    }
    void run(float* L, float* R, int n) override {
        const bool shelfOn = split_ && !listen_ && shelfDb_ != 0.0f;
        float minG = 0.0f;
        for (int i = 0; i < n; ++i) {
            const float hl = hp_.tick(L[i], 0), hr = hp_.tick(R[i], 1);
            const float kl = scL_ ? keyHp_.tick(scL_[i], 0) : hl, kr = scL_ ? keyHp_.tick(scR_[i], 1) : hr;
            det_ = std::max(std::max(std::fabs(kl), std::fabs(kr)), det_ * detRel_);
            const float over = linDb(det_) - thr_;
            const float target = over > 0.0f ? -std::min(range_, over) : 0.0f;
            gs_ = target < gs_ ? atk_ * gs_ + (1.0f - atk_) * target : rel_ * gs_ + (1.0f - rel_) * target;
            minG = std::min(minG, gs_);
            if (listen_) {
                L[i] = hl;
                R[i] = hr;
                continue;
            }
            if (split_) {
                if (shelfOn) {
                    L[i] = shelf_.tick(L[i], 0);
                    R[i] = shelf_.tick(R[i], 1);
                }
            } else {
                const float g = dbLin(gs_);
                L[i] *= g;
                R[i] *= g;
            }
        }
        det_ = flushDenormal(det_);
        reportGr(minG);
    }

private:
    Biquad hp_, keyHp_, shelf_;
    float shelfDb_ = 0, freq_ = 0;
    float det_ = 0, gs_ = 0, detRel_ = 0, atk_ = 0, rel_ = 0;
    float thr_ = -30, range_ = 8;
    bool split_ = true, listen_ = false;
};

// ---------------------------------------------------------------------------
// Puerta de ruido
// ---------------------------------------------------------------------------

class GateFx final : public FxProcessor {
public:
    explicit GateFx(int sr) : FxProcessor(FxType::Gate, sr) { detRel_ = envCoef(10.0, fs_); }

protected:
    void onReset() override {
        det_ = 0;
        g_ = 1.0f;
        open_ = false;
        holdLeft_ = 0;
    }
    void onParams(const float* v, const FxContext&) override {
        thr_ = v[GateThr];
        closeThr_ = v[GateThr] - v[GateHyst];
        floor_ = dbLin(-v[GateRange]);
        atk_ = envCoef(v[GateAtk], fs_);
        rel_ = envCoef(v[GateRel], fs_);
        hold_ = int(v[GateHold] * 0.001 * fs_);
    }
    void run(float* L, float* R, int n) override {
        float minG = 1.0f;
        for (int i = 0; i < n; ++i) {
            const float x = scL_ ? std::max(std::fabs(scL_[i]), std::fabs(scR_[i]))
                                 : std::max(std::fabs(L[i]), std::fabs(R[i]));
            det_ = std::max(x, det_ * detRel_);
            const float lvl = linDb(det_);
            if (lvl >= thr_) {
                open_ = true;
                holdLeft_ = hold_;
            } else if (holdLeft_ > 0) {
                --holdLeft_;
            } else if (lvl < closeThr_) {
                open_ = false;
            }
            const float target = open_ ? 1.0f : floor_;
            g_ = target > g_ ? atk_ * g_ + (1.0f - atk_) * target : rel_ * g_ + (1.0f - rel_) * target;
            minG = std::min(minG, g_);
            L[i] *= g_;
            R[i] *= g_;
        }
        det_ = flushDenormal(det_);
        reportGr(linDb(minG));
    }

private:
    float det_ = 0, detRel_ = 0, g_ = 1, thr_ = -45, closeThr_ = -49, floor_ = 0.01f, atk_ = 0, rel_ = 0;
    int hold_ = 0, holdLeft_ = 0;
    bool open_ = false;
};

// ---------------------------------------------------------------------------
// Reverb: red de Schroeder-Moorer con la afinacion publica de "Freeverb"
// (Jezar at Dreampoint, dominio publico). Implementacion propia.
// ---------------------------------------------------------------------------

class RevFx final : public FxProcessor {
public:
    explicit RevFx(int sr) : FxProcessor(FxType::Reverb, sr) {
        static const int kComb[8] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
        static const int kAp[4] = {556, 441, 341, 225};
        const double k = fs_ / 44100.0;
        for (int c = 0; c < 2; ++c) {
            const int spread = c ? 23 : 0;
            for (int j = 0; j < 8; ++j) comb_[c][j].buf.assign(size_t(std::max(4.0, (kComb[j] + spread) * k)), 0.0f);
            for (int j = 0; j < 4; ++j) ap_[c][j].buf.assign(size_t(std::max(4.0, (kAp[j] + spread) * k)), 0.0f);
        }
        pre_.assign(size_t(0.2 * fs_) + 4, 0.0f);
    }

protected:
    struct Line {
        std::vector<float> buf;
        size_t idx = 0;
        float store = 0.0f;
    };
    void onReset() override {
        for (auto& ch : comb_)
            for (auto& l : ch) {
                std::fill(l.buf.begin(), l.buf.end(), 0.0f);
                l.idx = 0;
                l.store = 0;
            }
        for (auto& ch : ap_)
            for (auto& l : ch) {
                std::fill(l.buf.begin(), l.buf.end(), 0.0f);
                l.idx = 0;
            }
        std::fill(pre_.begin(), pre_.end(), 0.0f);
        preW_ = 0;
        lo_.clear();
        hi_.clear();
    }
    void onParams(const float* v, const FxContext&) override {
        fb_ = 0.7f + 0.28f * v[RevSize] / 100.0f;
        damp1_ = 0.4f * v[RevDamp] / 100.0f;
        damp2_ = 1.0f - damp1_;
        const float w = v[RevWidth] / 100.0f;
        wet1_ = 0.5f * w + 0.5f;
        wet2_ = 0.5f * (1.0f - w);
        mix_ = v[RevMix] / 100.0f;
        preN_ = std::min(pre_.size() - 1, size_t(v[RevPre] * 0.001 * fs_));
        loOn_ = v[RevLowCut] > 20.5f;
        hiOn_ = v[RevHighCut] < 19999.0f;
        Biquad a = lo_, b = hi_;
        if (loOn_) a.design(BqType::HighPass, v[RevLowCut], 0.70710678, 0, fs_);
        if (hiOn_) b.design(BqType::LowPass, v[RevHighCut], 0.70710678, 0, fs_);
        lo_ = a;
        hi_ = b;
    }
    void run(float* L, float* R, int n) override {
        const size_t pn = pre_.size();
        for (int i = 0; i < n; ++i) {
            float in = (L[i] + R[i]) * 0.015f;
            // Pre-retardo.
            pre_[preW_] = in;
            size_t rd = preW_ + pn - preN_;
            if (rd >= pn) rd -= pn;
            in = pre_[rd];
            if (++preW_ == pn) preW_ = 0;
            float out[2];
            for (int c = 0; c < 2; ++c) {
                float acc = 0.0f;
                for (Line& l : comb_[c]) {
                    const float y = l.buf[l.idx];
                    l.store = flushDenormal(y * damp2_ + l.store * damp1_);
                    l.buf[l.idx] = in + l.store * fb_;
                    if (++l.idx == l.buf.size()) l.idx = 0;
                    acc += y;
                }
                for (Line& l : ap_[c]) {
                    const float b = l.buf[l.idx];
                    l.buf[l.idx] = flushDenormal(acc + b * 0.5f);
                    if (++l.idx == l.buf.size()) l.idx = 0;
                    acc = b - acc;
                }
                out[c] = acc;
            }
            float wl = out[0] * wet1_ + out[1] * wet2_;
            float wr = out[1] * wet1_ + out[0] * wet2_;
            if (loOn_) {
                wl = lo_.tick(wl, 0);
                wr = lo_.tick(wr, 1);
            }
            if (hiOn_) {
                wl = hi_.tick(wl, 0);
                wr = hi_.tick(wr, 1);
            }
            // Escala de salida de la red (x3, como en el diseno original).
            L[i] = L[i] * (1.0f - mix_) + wl * 3.0f * mix_;
            R[i] = R[i] * (1.0f - mix_) + wr * 3.0f * mix_;
        }
    }

private:
    Line comb_[2][8];
    Line ap_[2][4];
    std::vector<float> pre_;
    size_t preW_ = 0, preN_ = 0;
    Biquad lo_, hi_;
    bool loOn_ = false, hiOn_ = false;
    float fb_ = 0.85f, damp1_ = 0.2f, damp2_ = 0.8f, wet1_ = 1, wet2_ = 0, mix_ = 0.25f;
};

// ---------------------------------------------------------------------------
// Delay estereo con ping-pong y filtros en la realimentacion
// ---------------------------------------------------------------------------

class DelayFx final : public FxProcessor {
public:
    explicit DelayFx(int sr) : FxProcessor(FxType::Delay, sr) {
        len_ = size_t(4.0 * fs_) + 8;  // hasta 4 s (1 compas a 60 BPM)
        buf_[0].assign(len_, 0.0f);
        buf_[1].assign(len_, 0.0f);
    }

protected:
    void onReset() override {
        std::fill(buf_[0].begin(), buf_[0].end(), 0.0f);
        std::fill(buf_[1].begin(), buf_[1].end(), 0.0f);
        w_ = 0;
        lo_.clear();
        hi_.clear();
    }
    void onParams(const float* v, const FxContext& ctx) override {
        const int sync = int(std::lround(v[DlySync]));
        const double sec = sync > 0 ? delaySyncBeats(sync) * 60.0 / (ctx.bpm > 0 ? ctx.bpm : 120.0)
                                    : double(v[DlyTime]) / 1000.0;
        d_ = std::clamp(sec * fs_, 1.0, double(len_ - 4));
        fb_ = v[DlyFb] / 100.0f;
        ping_ = v[DlyPing] >= 0.5f;
        mix_ = v[DlyMix] / 100.0f;
        loOn_ = v[DlyLowCut] > 20.5f;
        hiOn_ = v[DlyHighCut] < 19999.0f;
        Biquad a = lo_, b = hi_;
        if (loOn_) a.design(BqType::HighPass, v[DlyLowCut], 0.70710678, 0, fs_);
        if (hiOn_) b.design(BqType::LowPass, v[DlyHighCut], 0.70710678, 0, fs_);
        lo_ = a;
        hi_ = b;
    }
    inline float read(int c) const {
        double rp = double(w_) - d_;
        if (rp < 0) rp += double(len_);
        size_t i0 = size_t(rp);
        const float fr = float(rp - double(i0));
        if (i0 >= len_) i0 -= len_;
        size_t i1 = i0 + 1;
        if (i1 == len_) i1 = 0;
        return buf_[c][i0] + (buf_[c][i1] - buf_[c][i0]) * fr;
    }
    void run(float* L, float* R, int n) override {
        for (int i = 0; i < n; ++i) {
            float dl = read(0), dr = read(1);
            if (loOn_) {
                dl = lo_.tick(dl, 0);
                dr = lo_.tick(dr, 1);
            }
            if (hiOn_) {
                dl = hi_.tick(dl, 0);
                dr = hi_.tick(dr, 1);
            }
            float wl, wr;
            if (ping_) {
                wl = 0.5f * (L[i] + R[i]) + fb_ * dr;
                wr = fb_ * dl;
            } else {
                wl = L[i] + fb_ * dl;
                wr = R[i] + fb_ * dr;
            }
            buf_[0][w_] = flushDenormal(wl);
            buf_[1][w_] = flushDenormal(wr);
            if (++w_ == len_) w_ = 0;
            L[i] = L[i] * (1.0f - mix_) + dl * mix_;
            R[i] = R[i] * (1.0f - mix_) + dr * mix_;
        }
    }

private:
    std::vector<float> buf_[2];
    size_t len_ = 0, w_ = 0;
    double d_ = 1;
    float fb_ = 0, mix_ = 0.25f;
    bool ping_ = false, loOn_ = false, hiOn_ = false;
    Biquad lo_, hi_;
};

// ---------------------------------------------------------------------------
// Saturacion con sobremuestreo (1.5): la curva se aplica a 2x o 4x entre filtros de media banda
// (FIR de fase lineal, Kaiser: 79 coeficientes a -99 dB y 27 a -92 dB) para que los armonicos por
// encima de Nyquist no vuelvan como aliasing. La latencia es fija (kSatLatency) en los tres modos:
// cambiar de modo no mueve el audio en el tiempo y la compensacion es siempre la misma.
// ---------------------------------------------------------------------------

constexpr float kHb1[79] = {
    -2.898653697e-06f, 0.000000000e+00f, 1.700865785e-05f, 0.000000000e+00f,
    -5.223469843e-05f, 0.000000000e+00f, 1.253927504e-04f, 0.000000000e+00f,
    -2.608317911e-04f, 0.000000000e+00f, 4.919071844e-04f, 0.000000000e+00f,
    -8.623460063e-04f, 0.000000000e+00f, 1.427563869e-03f, 0.000000000e+00f,
    -2.256187514e-03f, 0.000000000e+00f, 3.432375758e-03f, 0.000000000e+00f,
    -5.060132551e-03f, 0.000000000e+00f, 7.271950965e-03f, 0.000000000e+00f,
    -1.024652369e-02f, 0.000000000e+00f, 1.424583258e-02f, 0.000000000e+00f,
    -1.969650089e-02f, 0.000000000e+00f, 2.738391272e-02f, 0.000000000e+00f,
    -3.898339160e-02f, 0.000000000e+00f, 5.886952185e-02f, 0.000000000e+00f,
    -1.031627827e-01f, 0.000000000e+00f, 3.173185028e-01f, 4.999997219e-01f,
    3.173185028e-01f, 0.000000000e+00f, -1.031627827e-01f, 0.000000000e+00f,
    5.886952185e-02f, 0.000000000e+00f, -3.898339160e-02f, 0.000000000e+00f,
    2.738391272e-02f, 0.000000000e+00f, -1.969650089e-02f, 0.000000000e+00f,
    1.424583258e-02f, 0.000000000e+00f, -1.024652369e-02f, 0.000000000e+00f,
    7.271950965e-03f, 0.000000000e+00f, -5.060132551e-03f, 0.000000000e+00f,
    3.432375758e-03f, 0.000000000e+00f, -2.256187514e-03f, 0.000000000e+00f,
    1.427563869e-03f, 0.000000000e+00f, -8.623460063e-04f, 0.000000000e+00f,
    4.919071844e-04f, 0.000000000e+00f, -2.608317911e-04f, 0.000000000e+00f,
    1.253927504e-04f, 0.000000000e+00f, -5.223469843e-05f, 0.000000000e+00f,
    1.700865785e-05f, 0.000000000e+00f, -2.898653697e-06f};
constexpr float kHb2[27] = {
    2.239026639e-05f, 0.000000000e+00f, -6.012483534e-04f, 0.000000000e+00f,
    3.420083830e-03f, 0.000000000e+00f, -1.205614698e-02f, 0.000000000e+00f,
    3.320299784e-02f, 0.000000000e+00f, -8.440482292e-02f, 0.000000000e+00f,
    3.104130838e-01f, 5.000073251e-01f, 3.104130838e-01f, 0.000000000e+00f,
    -8.440482292e-02f, 0.000000000e+00f, 3.320299784e-02f, 0.000000000e+00f,
    -1.205614698e-02f, 0.000000000e+00f, 3.420083830e-03f, 0.000000000e+00f,
    -6.012483534e-04f, 0.000000000e+00f, 2.239026639e-05f};

constexpr int kSatLatency = 46;  // muestras: 4x = (39 + 1 + 13 + 39) / 2 a 96 kHz; 2x = 39 + 7; sin sobremuestreo = 46

// Filtro de media banda para doblar o dividir la frecuencia (historial en espejo: lectura contigua).
// Los coeficientes de media banda son cero en los indices impares salvo el central y son simetricos: cada
// salida usa solo los pares (sumados por parejas simetricas) y el central. 21 productos en vez de 79
// (1.9: el sobremuestreo 4x costaba 15 veces la saturacion sin el; la salida es la misma salvo redondeo).
template <int N>
struct HalfbandUp {
    static_assert(N % 4 == 3, "media banda: N = 4k + 3 (central impar)");
    static constexpr int C = (N - 1) / 2;
    const float* h;
    float hist[2 * N] = {};
    int pos = 0;
    void reset() { std::fill(hist, hist + 2 * N, 0.0f); pos = 0; }
    // x[n] -> (y[2n], y[2n+1]), ganancia 2 por los ceros intercalados.
    inline void push(float x, float& y0, float& y1) {
        pos = pos == 0 ? N - 1 : pos - 1;
        hist[pos] = hist[pos + N] = x;  // hist[pos + k] = x[n - k]
        // Rama par: h[j] * x[n - j/2] con j par; h[j] = h[N-1-j], y (N-1-j)/2 = C - j/2.
        const float* x0 = hist + pos;
        float a = 0.0f;
        for (int j = 0; j < C; j += 2) a += h[j] * (x0[j / 2] + x0[C - j / 2]);
        y0 = 2.0f * a;
        y1 = 2.0f * h[C] * x0[(C - 1) / 2];
    }
};

template <int N>
struct HalfbandDown {
    static_assert(N % 4 == 3, "media banda: N = 4k + 3 (central impar)");
    static constexpr int C = (N - 1) / 2;
    const float* h;
    float hist[2 * N] = {};
    int pos = 0;
    void reset() { std::fill(hist, hist + 2 * N, 0.0f); pos = 0; }
    inline void put(float u) {
        pos = pos == 0 ? N - 1 : pos - 1;
        hist[pos] = hist[pos + N] = u;  // hist[pos + j] = u[m - j]
    }
    inline float out() const {
        const float* u = hist + pos;
        float y = h[C] * u[C];
        for (int j = 0; j < C; j += 2) y += h[j] * (u[j] + u[N - 1 - j]);
        return y;
    }
    // (u[2n], u[2n+1]) -> y[n], decimando en el indice par (retardo entero).
    inline float push(float u0, float u1) {
        put(u0);
        const float y = out();
        put(u1);
        return y;
    }
};

class SatFx final : public FxProcessor {
public:
    explicit SatFx(int sr) : FxProcessor(FxType::Saturation, sr) {
        dcR_ = float(1.0 - 2.0 * 3.14159265358979 * 10.0 / fs_);
        int d = 1;
        while (d < kSatLatency + 4096 + 64) d <<= 1;
        dMask_ = d - 1;
        for (int c = 0; c < 2; ++c) {
            in_[c].assign(size_t(d), 0.0f);
            wet2_[c].assign(64, 0.0f);
            up1_[c].h = dn1_[c].h = kHb1;
            up2_[c].h = dn2_[c].h = kHb2;
        }
    }
    int latency() const override { return kSatLatency; }
    void delayedInput(float* L, float* R, int n) override {
        for (int j = 0; j < n; ++j) {
            const int64_t idx = count_ - n + j - kSatLatency;
            L[j] = idx >= 0 ? in_[0][size_t(idx & dMask_)] : 0.0f;
            R[j] = idx >= 0 ? in_[1][size_t(idx & dMask_)] : 0.0f;
        }
    }

protected:
    void onReset() override {
        for (int c = 0; c < 2; ++c) {
            std::fill(in_[c].begin(), in_[c].end(), 0.0f);
            std::fill(wet2_[c].begin(), wet2_[c].end(), 0.0f);
            up1_[c].reset();
            dn1_[c].reset();
            up2_[c].reset();
            dn2_[c].reset();
            mid_[c] = 0.0f;
            x1_[c] = y1_[c] = 0.0f;
        }
        whole_.reset();
        count_ = 0;
        w2_ = 0;
    }
    void onParams(const float* v, const FxContext&) override {
        drive_ = dbLin(v[SatDrive]);
        curve_ = int(std::lround(v[SatType]));
        out_ = dbLin(v[SatOut]);
        mix_ = v[SatMix] / 100.0f;
        const int os = std::clamp(int(std::lround(v[SatOs])), 0, 2);
        if (os != os_) {
            // Al cambiar de modo, los filtros empiezan vacios (evita mezclar estados de otro modo).
            for (int c = 0; c < 2; ++c) {
                up1_[c].reset();
                dn1_[c].reset();
                up2_[c].reset();
                dn2_[c].reset();
                mid_[c] = 0.0f;
                std::fill(wet2_[c].begin(), wet2_[c].end(), 0.0f);
            }
            os_ = os;
        }
    }
    inline float shape(float x) const {
        switch (curve_) {
            case 1: return x / (1.0f + std::fabs(x));  // cinta: rodilla mas abierta
            case 2: {                                   // valvula: asimetrica (armonicos pares)
                static const float k = std::tanh(0.2f);
                return std::tanh(x + 0.2f) - k;
            }
            case 3: return std::clamp(x, -1.0f, 1.0f);  // dura
            default: return std::tanh(x);                // suave
        }
    }
    // La muestra 'x' es una parte de 'k': lleva la ganancia que la curva le da a la entera.
    inline float share(float x, float k) const {
        if (std::fabs(k) > 1e-4f) return x * (shape(k) / k);
        return x * (curve_ == 2 ? 1.0f - std::tanh(0.2f) * std::tanh(0.2f) : 1.0f);  // la pendiente en el centro
    }
    // Una muestra de un canal por el camino del modo actual; sale con kSatLatency de retraso.
    inline float wet(int c, float x) {
        x *= drive_;
        if (os_ == 0) {
            const int64_t idx = count_ - kSatLatency;
            return idx >= 0 ? shape(in_[c][size_t(idx & dMask_)] * drive_) : 0.0f;
        }
        float a, b;
        up1_[c].push(x, a, b);
        float y;
        if (os_ == 1) {
            y = dn1_[c].push(shape(a), shape(b));
            // 39 muestras de los filtros + 7 de linea de retardo = kSatLatency.
            wet2_[c][size_t(w2_)] = y;
            return wet2_[c][size_t((w2_ + 64 - 7) & 63)];
        }
        // 4x: cada muestra a 2x se dobla otra vez. Una muestra de retardo a 2x deja la latencia entera.
        float u[2] = {a, b}, o[2];
        for (int k = 0; k < 2; ++k) {
            const float in2 = mid_[c];
            mid_[c] = u[k];
            float p, q;
            up2_[c].push(in2, p, q);
            o[k] = dn2_[c].push(shape(p), shape(q));
        }
        return dn1_[c].push(o[0], o[1]);
    }
    // Lo mismo para una parte suelta, con la senal entera al lado. Solo al exportar: ahi se puede reservar memoria.
    struct Whole {
        HalfbandUp<79> up1[2] = {{kHb1}, {kHb1}};
        HalfbandUp<27> up2[2] = {{kHb2}, {kHb2}};
        float mid[2] = {0, 0};
        std::vector<float> in[2];
    };
    float wetShare(int c, float x, float k) {
        Whole& w = *whole_;
        if (os_ == 0) {
            const int64_t idx = count_ - kSatLatency;
            return idx >= 0 ? share(in_[c][size_t(idx & dMask_)] * drive_, w.in[c][size_t(idx & dMask_)] * drive_) : 0.0f;
        }
        float u[2], v[2];
        up1_[c].push(x * drive_, u[0], u[1]);
        w.up1[c].push(k * drive_, v[0], v[1]);
        if (os_ == 1) {
            wet2_[c][size_t(w2_)] = dn1_[c].push(share(u[0], v[0]), share(u[1], v[1]));
            return wet2_[c][size_t((w2_ + 64 - 7) & 63)];
        }
        float o[2];
        for (int j = 0; j < 2; ++j) {
            const float u2 = std::exchange(mid_[c], u[j]), v2 = std::exchange(w.mid[c], v[j]);
            float p, q, kp, kq;
            up2_[c].push(u2, p, q);
            w.up2[c].push(v2, kp, kq);
            o[j] = dn2_[c].push(share(p, kp), share(q, kq));
        }
        return dn1_[c].push(o[0], o[1]);
    }
    void run(float* L, float* R, int n) override {
        if (scL_ && !whole_) {
            whole_ = std::make_unique<Whole>();
            for (auto& r : whole_->in) r.assign(size_t(dMask_) + 1, 0.0f);
        }
        for (int i = 0; i < n; ++i) {
            const size_t w = size_t(count_ & dMask_);
            in_[0][w] = L[i];
            in_[1][w] = R[i];
            if (scL_) whole_->in[0][w] = scL_[i], whole_->in[1][w] = scR_[i];
            float wl = scL_ ? wetShare(0, L[i], scL_[i]) : wet(0, L[i]), wr = scL_ ? wetShare(1, R[i], scR_[i]) : wet(1, R[i]);
            if (curve_ == 2) {  // valvula: bloqueo de continua (10 Hz) a la frecuencia base
                const float ol = wl - x1_[0] + dcR_ * y1_[0];
                x1_[0] = wl;
                y1_[0] = flushDenormal(ol);
                const float orr = wr - x1_[1] + dcR_ * y1_[1];
                x1_[1] = wr;
                y1_[1] = flushDenormal(orr);
                wl = ol;
                wr = orr;
            }
            const int64_t di = count_ - kSatLatency;
            const float dl = di >= 0 ? in_[0][size_t(di & dMask_)] : 0.0f;
            const float dr = di >= 0 ? in_[1][size_t(di & dMask_)] : 0.0f;
            L[i] = (dl * (1.0f - mix_) + wl * mix_) * out_;
            R[i] = (dr * (1.0f - mix_) + wr * mix_) * out_;
            ++count_;
            w2_ = (w2_ + 1) & 63;
        }
    }

private:
    float drive_ = 1, out_ = 1, mix_ = 1, dcR_ = 0.999f;
    int curve_ = 0, os_ = 1;
    float x1_[2] = {0, 0}, y1_[2] = {0, 0}, mid_[2] = {0, 0};
    std::vector<float> in_[2], wet2_[2];
    int64_t count_ = 0;
    int dMask_ = 0, w2_ = 0;
    HalfbandUp<79> up1_[2];
    HalfbandDown<79> dn1_[2];
    HalfbandUp<27> up2_[2];
    HalfbandDown<27> dn2_[2];
    std::unique_ptr<Whole> whole_;
};

// ---------------------------------------------------------------------------
// Limitador de pico de muestra sin anticipacion (0 muestras de latencia)
// ---------------------------------------------------------------------------

class LimFx final : public FxProcessor {
public:
    explicit LimFx(int sr) : FxProcessor(FxType::Limiter, sr) {}

protected:
    void onReset() override { g_ = 1.0f; }
    void onParams(const float* v, const FxContext&) override {
        in_ = dbLin(v[LimGain]);
        ceil_ = dbLin(v[LimCeil]);
        rel_ = envCoef(v[LimRel], fs_);
    }
    void run(float* L, float* R, int n) override {
        float minG = 1.0f;
        for (int i = 0; i < n; ++i) {
            const float l = L[i] * in_, r = R[i] * in_;
            const float a = scL_ ? std::max(std::fabs(scL_[i]), std::fabs(scR_[i])) * in_ : std::max(std::fabs(l), std::fabs(r));
            g_ = 1.0f - (1.0f - g_) * rel_;  // recuperacion
            if (a * g_ > ceil_) g_ = ceil_ / a;
            minG = std::min(minG, g_);
            // El recorte final solo absorbe el redondeo de coma flotante. Una parte suelta puede pasarse: la que no se pasa es la suma.
            L[i] = scL_ ? l * g_ : std::clamp(l * g_, -ceil_, ceil_);
            R[i] = scL_ ? r * g_ : std::clamp(r * g_, -ceil_, ceil_);
        }
        reportGr(linDb(minG));
    }

private:
    float g_ = 1, in_ = 1, ceil_ = 0.89f, rel_ = 0;
};

// ---------------------------------------------------------------------------
// Limitador true peak (mastering). Detecta los picos entre muestras con el mismo
// interpolador 4x que el medidor y calcula la ganancia con anticipacion:
//   g_req(p)  = techo / pico alrededor de la muestra p (entre p-1 y p+1)
//   e(p)      = min(g_req(p), recuperacion exponencial de e(p-1))
//   m(p)      = minimo de e en las ultimas L muestras
//   s(p)      = media de m en las ultimas L muestras  (rampa suave de L muestras)
// y aplica s(p) a la muestra p-L+1. Cada termino de la media es <= e(p-L+1), asi que la
// ganancia nunca supera la necesaria. Latencia fija: kTpHalf (vecinos del interpolador) + L - 1.
// Todo por muestra: el resultado no depende del tamano de bloque. Sin reservas en process().
// ---------------------------------------------------------------------------

int tpLookahead(int sr) { return std::max(8, int(std::lround(0.002 * sr))); }
int tpLatency(int sr) { return kTpHalf + tpLookahead(sr) - 1; }

class TpLimFx final : public FxProcessor {
public:
    explicit TpLimFx(int sr) : FxProcessor(FxType::TpLimiter, sr) {
        double c[3][2 * kTpHalf];
        truePeakCoeffs(c);
        for (int p = 0; p < 3; ++p)
            for (int k = 0; k < 2 * kTpHalf; ++k) coef_[p][k] = float(c[p][k]);
        L_ = tpLookahead(sr);
        lat_ = tpLatency(sr);
        int m = 1;
        while (m < L_ + 4) m <<= 1;
        winMask_ = m - 1;
        eRing_.assign(size_t(m), 1.0f);
        mRing_.assign(size_t(m), 1.0f);
        dqIdx_.assign(size_t(m), 0);
        int d = 1;
        while (d < lat_ + 4096 + 64) d <<= 1;
        dMask_ = d - 1;
        for (int ch = 0; ch < 2; ++ch) {
            in_[ch].assign(size_t(d), 0.0f);
            dry_[ch].assign(size_t(d), 0.0f);
        }
    }
    int latency() const override { return lat_; }
    void delayedInput(float* L, float* R, int n) override {
        for (int j = 0; j < n; ++j) {
            const int64_t idx = count_ - n + j - lat_;
            L[j] = idx >= 0 ? dry_[0][size_t(idx & dMask_)] : 0.0f;
            R[j] = idx >= 0 ? dry_[1][size_t(idx & dMask_)] : 0.0f;
        }
    }

protected:
    void onReset() override {
        for (int ch = 0; ch < 2; ++ch) {
            std::fill(in_[ch].begin(), in_[ch].end(), 0.0f);
            std::fill(dry_[ch].begin(), dry_[ch].end(), 0.0f);
        }
        std::fill(eRing_.begin(), eRing_.end(), 1.0f);
        std::fill(mRing_.begin(), mRing_.end(), 1.0f);
        dqHead_ = dqTail_ = 0;
        sum_ = double(L_);
        e_ = 1.0f;
        prevSeg_ = 0.0f;
        count_ = 0;
        sinceExact_ = 0;
    }
    void onParams(const float* v, const FxContext&) override {
        gain_ = dbLin(v[TpGain]);
        // Margen de 0,02 dB: la ganancia varia dentro de la rampa y el pico releido puede subir un pelo.
        ceil_ = dbLin(v[TpCeil] - 0.02f);
        hardCeil_ = dbLin(v[TpCeil]);
        rel_ = envCoef(v[TpRel], fs_);
    }
    void run(float* L, float* R, int n) override {
        float minG = 1.0f;
        float* io[2] = {L, R};
        for (int i = 0; i < n; ++i) {
            const int64_t t = count_;
            for (int ch = 0; ch < 2; ++ch) {
                dry_[ch][size_t(t & dMask_)] = io[ch][i];
                in_[ch][size_t(t & dMask_)] = io[ch][i] * gain_;
            }
            // Pico entre p y p+1 (p = t - kTpHalf): necesita x[p-11 .. p+12] = x[t-23 .. t].
            const int64_t p = t - kTpHalf;
            float seg = 0.0f;
            for (int ch = 0; ch < 2; ++ch) {
                const std::vector<float>& x = in_[ch];
                seg = std::max(seg, std::fabs(x[size_t(p & dMask_)]));
                seg = std::max(seg, std::fabs(x[size_t((p + 1) & dMask_)]));
                for (int ph = 0; ph < 3; ++ph) {
                    float acc = 0.0f;
                    const float* c = coef_[ph];
                    for (int k = 0; k < 2 * kTpHalf; ++k) acc += c[k] * x[size_t((p + k - (kTpHalf - 1)) & dMask_)];
                    seg = std::max(seg, std::fabs(acc));
                }
            }
            const float around = std::max(seg, prevSeg_);  // segmentos (p-1,p) y (p,p+1)
            prevSeg_ = seg;
            const float req = around > ceil_ ? ceil_ / around : 1.0f;
            e_ = std::min(req, 1.0f - (1.0f - e_) * rel_);
            // Minimo deslizante de e en las ultimas L posiciones (cola monotona, memoria fija).
            const int64_t q = t;
            eRing_[size_t(q & winMask_)] = e_;
            while (dqTail_ > dqHead_ && eRing_[size_t(dqIdx_[size_t((dqTail_ - 1) & winMask_)] & winMask_)] >= e_)
                --dqTail_;
            dqIdx_[size_t(dqTail_ & winMask_)] = q;
            ++dqTail_;
            while (dqIdx_[size_t(dqHead_ & winMask_)] <= q - L_) ++dqHead_;
            const float mn = eRing_[size_t(dqIdx_[size_t(dqHead_ & winMask_)] & winMask_)];
            // Media de m en las ultimas L posiciones.
            sum_ += double(mn) - double(mRing_[size_t((q - L_) & winMask_)]);
            mRing_[size_t(q & winMask_)] = mn;
            if (++sinceExact_ >= 65536) {  // recalculo exacto: sin deriva de redondeo
                sinceExact_ = 0;
                double s = 0;
                for (int k = 0; k < L_; ++k) s += mRing_[size_t((q - k) & winMask_)];
                sum_ = s;
            }
            const float g = float(std::min(1.0, sum_ / double(L_)));
            minG = std::min(minG, g);
            // Salida: muestra p - L + 1 = t - lat_.
            const int64_t o = t - lat_;
            for (int ch = 0; ch < 2; ++ch) {
                const float v = o >= 0 ? in_[ch][size_t(o & dMask_)] * g : 0.0f;
                io[ch][i] = std::clamp(v, -hardCeil_, hardCeil_);
            }
            ++count_;
        }
        reportGr(linDb(minG));
    }

private:
    float coef_[3][2 * kTpHalf] = {};
    int L_ = 96, lat_ = 107, winMask_ = 0, dMask_ = 0;
    std::vector<float> in_[2], dry_[2], eRing_, mRing_;
    std::vector<int64_t> dqIdx_;
    int64_t dqHead_ = 0, dqTail_ = 0, count_ = 0;
    int sinceExact_ = 0;
    double sum_ = 96;
    float e_ = 1, prevSeg_ = 0, gain_ = 1, ceil_ = 0.89f, hardCeil_ = 0.89f, rel_ = 0;
};

// ---------------------------------------------------------------------------
// Afinacion automatica (estilo auto-tune): YIN + PSOLA con latencia fija.
// La altura detectada se lleva a la nota mas cercana de la escala; la velocidad
// suaviza el cambio (0 ms = salto inmediato, efecto robotico; mas lento conserva
// el vibrato). Detectar y corregir no reservan memoria.
// ---------------------------------------------------------------------------

class TuneFx final : public FxProcessor {
public:
    explicit TuneFx(int sr) : FxProcessor(FxType::Tune, sr), det_(sr), ps_(sr, 2) {
        hop_ = pitch::hopFor(sr);
        win_ = det_.windowSize();
        lat_ = ps_.latency();
        int m = 1;
        while (m < win_ + hop_ + 64) m <<= 1;
        monoMask_ = m - 1;
        mono_.assign(size_t(m), 0.0f);
        int d = 1;
        while (d < lat_ + 4096 + 64) d <<= 1;  // latencia + el bloque mas largo que lee delayedInput()
        dryMask_ = d - 1;
        dryL_.assign(size_t(d), 0.0f);
        dryR_.assign(size_t(d), 0.0f);
        scratch_.assign(size_t(win_), 0.0f);
    }
    int latency() const override { return lat_; }
    void delayedInput(float* L, float* R, int n) override {
        for (int j = 0; j < n; ++j) {
            const int64_t idx = count_ - n + j - lat_;
            L[j] = idx >= 0 ? dryL_[size_t(idx & dryMask_)] : 0.0f;
            R[j] = idx >= 0 ? dryR_[size_t(idx & dryMask_)] : 0.0f;
        }
    }
    std::atomic<float> monDetected{0.0f}, monTarget{0.0f};

protected:
    void onReset() override {
        ps_.reset();
        std::fill(mono_.begin(), mono_.end(), 0.0f);
        std::fill(dryL_.begin(), dryL_.end(), 0.0f);
        std::fill(dryR_.begin(), dryR_.end(), 0.0f);
        count_ = 0;
        curNote_ = -1.0f;
        curShift_ = 0.0f;
        prevVoiced_ = false;
        monDetected.store(0.0f, std::memory_order_relaxed);
        monTarget.store(0.0f, std::memory_order_relaxed);
    }
    void onParams(const float* v, const FxContext&) override {
        key_ = int(std::lround(v[TuneKey]));
        scale_ = pitch::Scale(std::clamp(int(std::lround(v[TuneScale])), 0, int(pitch::Scale::Count) - 1));
        const double ms = v[TuneSpeed];
        alpha_ = ms <= 0.5 ? 1.0f : float(1.0 - std::exp(-double(hop_) / (ms * 0.001 * fs_)));
        amount_ = std::clamp(v[TuneAmount] / 100.0f, 0.0f, 1.0f);
        mix_ = std::clamp(v[TuneMix] / 100.0f, 0.0f, 1.0f);
    }
    void run(float* L, float* R, int n) override {
        int i = 0;
        while (i < n) {
            const int k = std::min(n - i, hop_ - int(count_ % hop_));
            for (int j = 0; j < k; ++j) {
                const int64_t t = count_ + j;
                mono_[size_t(t & monoMask_)] = 0.5f * (L[i + j] + R[i + j]);
                dryL_[size_t(t & dryMask_)] = L[i + j];
                dryR_[size_t(t & dryMask_)] = R[i + j];
            }
            const float* in[2] = {L + i, R + i};
            float* out[2] = {L + i, R + i};
            ps_.process(in, out, k);
            if (mix_ < 1.0f) {
                for (int j = 0; j < k; ++j) {
                    const int64_t idx = count_ + j - lat_;
                    const float dl = idx >= 0 ? dryL_[size_t(idx & dryMask_)] : 0.0f;
                    const float dr = idx >= 0 ? dryR_[size_t(idx & dryMask_)] : 0.0f;
                    L[i + j] = dl + (L[i + j] - dl) * mix_;
                    R[i + j] = dr + (R[i + j] - dr) * mix_;
                }
            }
            count_ += k;
            i += k;
            if (count_ % hop_ == 0) analyzeHop();
        }
    }

private:
    void analyzeHop() {
        for (int j = 0; j < win_; ++j) {
            const int64_t t = count_ - win_ + j;
            scratch_[size_t(j)] = t >= 0 ? mono_[size_t(t & monoMask_)] : 0.0f;
        }
        const pitch::Detector::Result r = det_.detect(scratch_.data());
        float ratio = 1.0f;
        if (r.voiced) {
            const float midi = float(pitch::hzToMidi(r.hz));
            const float nn = pitch::nearestInScale(midi, key_, scale_);
            // Histeresis: solo se cambia de nota si la nueva queda claramente mas cerca.
            if (curNote_ < 0.0f || (nn != curNote_ && std::fabs(midi - curNote_) - std::fabs(midi - nn) > 0.15f))
                curNote_ = nn;
            const float desired = std::clamp((curNote_ - midi) * amount_, -12.0f, 12.0f);
            if (!prevVoiced_)
                curShift_ = alpha_ >= 1.0f ? desired : 0.0f;
            else
                curShift_ += (desired - curShift_) * alpha_;
            ratio = float(std::pow(2.0, double(curShift_) / 12.0));
            monDetected.store(midi, std::memory_order_relaxed);
            monTarget.store(curNote_, std::memory_order_relaxed);
        } else {
            curNote_ = -1.0f;
            monDetected.store(0.0f, std::memory_order_relaxed);
            monTarget.store(0.0f, std::memory_order_relaxed);
        }
        prevVoiced_ = r.voiced;
        ps_.pushAnalysis(count_ - win_ / 2, r.voiced ? r.period : 0.0f, ratio);
    }

    pitch::Detector det_;
    pitch::PsolaShifter ps_;
    int hop_ = 240, win_ = 0, lat_ = 0;
    int monoMask_ = 0, dryMask_ = 0;
    std::vector<float> mono_, dryL_, dryR_, scratch_;
    int64_t count_ = 0;
    int key_ = 9;
    pitch::Scale scale_ = pitch::Scale::Minor;
    float alpha_ = 1.0f, amount_ = 1.0f, mix_ = 1.0f;
    float curNote_ = -1.0f, curShift_ = 0.0f;
    bool prevVoiced_ = false;
};

}  // namespace

int fxLatency(FxType t, int sampleRate) {
    if (t == FxType::TpLimiter) return tpLatency(sampleRate);
    if (t == FxType::Saturation) return kSatLatency;
    return t == FxType::Tune ? pitch::PsolaShifter::latencyFor(sampleRate) : 0;
}

bool tuneMonitor(FxProcessor* p, float& detected, float& target) {
    auto* t = dynamic_cast<TuneFx*>(p);
    if (!t) return false;
    detected = t->monDetected.load(std::memory_order_relaxed);
    target = t->monTarget.load(std::memory_order_relaxed);
    return true;
}

std::unique_ptr<FxProcessor> createFxProcessor(FxType t, int sr) {
    switch (t) {
        case FxType::Eq: return std::make_unique<EqFx>(sr);
        case FxType::Compressor: return std::make_unique<CompFx>(sr);
        case FxType::DeEsser: return std::make_unique<DeEssFx>(sr);
        case FxType::Gate: return std::make_unique<GateFx>(sr);
        case FxType::Reverb: return std::make_unique<RevFx>(sr);
        case FxType::Delay: return std::make_unique<DelayFx>(sr);
        case FxType::Saturation: return std::make_unique<SatFx>(sr);
        case FxType::Limiter: return std::make_unique<LimFx>(sr);
        case FxType::Tune: return std::make_unique<TuneFx>(sr);
        case FxType::TpLimiter: return std::make_unique<TpLimFx>(sr);
        default: return nullptr;
    }
}

}  // namespace surge
