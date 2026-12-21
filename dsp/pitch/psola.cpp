#include "dsp/pitch/psola.h"

#include <algorithm>
#include <cmath>

#include "dsp/pitch/pitch.h"

namespace surge::pitch {

namespace {
constexpr int kAnRing = 256;
constexpr int kMarkRing = 512;
constexpr int kMaxStep = 256;
constexpr double kPi = 3.14159265358979323846;
}  // namespace

int PsolaShifter::latencyFor(int sampleRate) {
    const int sr = std::max(8000, sampleRate);
    return 2 * maxPeriodFor(sr) + hopFor(sr) + 32;
}

PsolaShifter::PsolaShifter(int sampleRate, int channels)
    : sr_(std::max(8000, sampleRate)), ch_(std::clamp(channels, 1, 2)) {
    maxP_ = maxPeriodFor(sr_);
    hop_ = hopFor(sr_);
    latency_ = latencyFor(sr_);
    puv_ = std::min(maxP_, std::max(16, int(std::lround(sr_ * 0.004))));
    int need = latency_ + 4 * maxP_ + 2 * kMaxStep + 64;
    int size = 1;
    while (size < need) size <<= 1;
    ringMask_ = size - 1;
    for (int c = 0; c < ch_; ++c) {
        in_[c].assign(size_t(size), 0.0f);
        acc_[c].assign(size_t(size), 0.0f);
    }
    wsum_.assign(size_t(size), 0.0f);
    an_.assign(kAnRing, A{0, 0.0f, 1.0f});
    marks_.assign(kMarkRing, M{0.0, 0.0f, false});
    reset();
}

void PsolaShifter::reset() {
    for (int c = 0; c < ch_; ++c) {
        std::fill(in_[c].begin(), in_[c].end(), 0.0f);
        std::fill(acc_[c].begin(), acc_[c].end(), 0.0f);
    }
    std::fill(wsum_.begin(), wsum_.end(), 0.0f);
    anCount_ = 0;
    markCount_ = 0;
    nextMark_ = 0.0;
    candOut_ = 0.0;
    now_ = 0;
}

void PsolaShifter::pushAnalysis(int64_t time, float period, float ratio) {
    if (!std::isfinite(period) || period < 0.0f) period = 0.0f;
    if (!std::isfinite(ratio)) ratio = 1.0f;
    an_[size_t(anCount_ % kAnRing)] = A{time, period, std::clamp(ratio, 0.5f, 2.0f)};
    ++anCount_;
}

void PsolaShifter::lookup(double time, float& period, float& ratio) const {
    period = 0.0f;
    ratio = 1.0f;
    if (anCount_ == 0) return;
    const int64_t oldest = std::max<int64_t>(0, anCount_ - kAnRing);
    int64_t i = anCount_ - 1;
    while (i > oldest && double(an_[size_t(i % kAnRing)].t) > time) --i;
    const A& a = an_[size_t(i % kAnRing)];
    if (double(a.t) > time || i == anCount_ - 1) {  // antes del mas antiguo o despues del mas reciente
        period = a.period;
        ratio = a.ratio;
        return;
    }
    const A& b = an_[size_t((i + 1) % kAnRing)];
    const double span = double(b.t - a.t);
    const float f = span > 0.0 ? float((time - double(a.t)) / span) : 0.0f;
    ratio = a.ratio + (b.ratio - a.ratio) * f;
    if (a.period > 0.0f && b.period > 0.0f)
        period = a.period + (b.period - a.period) * f;
    else
        period = f < 0.5f ? a.period : b.period;
}

void PsolaShifter::genInputMarks(double upTo) {
    while (nextMark_ <= upTo) {
        float p, r;
        lookup(nextMark_, p, r);
        const bool voiced = p > 0.0f;
        float P = voiced ? std::clamp(p, 8.0f, float(maxP_)) : float(puv_);
        marks_[size_t(markCount_ % kMarkRing)] = M{nextMark_, P, voiced};
        ++markCount_;
        nextMark_ += P;
    }
}

float PsolaShifter::readIn(int c, double pos) const {
    const double fl = std::floor(pos);
    const int64_t i0 = int64_t(fl);
    const float f = float(pos - fl);
    const float* b = in_[c].data();
    const float a = (i0 >= 0 && i0 < now_) ? b[i0 & ringMask_] : 0.0f;
    const float d = (i0 + 1 >= 0 && i0 + 1 < now_) ? b[(i0 + 1) & ringMask_] : a;
    return a + (d - a) * f;
}

void PsolaShifter::addGrain(const M& m, double o, double outPeriod) {
    // Medio grano = periodo de entrada; al subir, el de salida (mas corto): los granos
    // vecinos solo se solapan de dos en dos y la suma de ventanas queda cerca de 1.
    const double P = std::min<double>(m.period, outPeriod);
    const int64_t lo = int64_t(std::ceil(o - P)), hi = int64_t(std::floor(o + P));
    const double invP = 1.0 / P;
    for (int64_t t = lo; t <= hi; ++t) {
        const double x = (double(t) - o) * invP;
        const float w = float(0.5 + 0.5 * std::cos(kPi * x));
        if (w <= 0.0f) continue;
        const double pos = m.t + (double(t) - o);
        const int64_t idx = t & ringMask_;
        for (int c = 0; c < ch_; ++c) acc_[c][size_t(idx)] += w * readIn(c, pos);
        wsum_[size_t(idx)] += w;
    }
}

void PsolaShifter::placeGrains(double limit) {
    for (int guard = 0; guard < 4096; ++guard) {
        const double o = candOut_;
        if (o > limit) break;
        genInputMarks(o);
        float P, r;
        lookup(o, P, r);
        if (markCount_ == 0) break;
        const M& last = marks_[size_t((markCount_ - 1) % kMarkRing)];
        if (P <= 0.0f) {
            // Sin tono: la salida coincide con una marca de entrada (copia exacta).
            const double mt = last.t >= o - 1e-9 ? last.t : nextMark_;
            if (mt > limit) break;
            genInputMarks(mt);
            const M& m = marks_[size_t((markCount_ - 1) % kMarkRing)];
            addGrain(m, m.t, m.period);
            candOut_ = m.t + m.period;
        } else {
            // Con tono: grano de la ultima marca de entrada anterior, separado periodo / razon.
            const double pout = double(P) / double(std::clamp(r, 0.5f, 2.0f));
            addGrain(last, o, pout);
            candOut_ = o + std::max(8.0, pout);
        }
    }
}

void PsolaShifter::step(const float* const* in, float* const* out, int off, int n) {
    for (int c = 0; c < ch_; ++c) {
        float* b = in_[c].data();
        for (int i = 0; i < n; ++i) b[(now_ + i) & ringMask_] = in[c][off + i];
    }
    const int64_t t0 = now_ - latency_;
    now_ += n;
    const int64_t t1 = now_ - latency_;
    placeGrains(double(t1 - 1 + maxP_));
    for (int64_t t = t0; t < t1; ++t) {
        const size_t idx = size_t(t & ringMask_);
        const int o = off + int(t - t0);
        if (t < 0) {
            for (int c = 0; c < ch_; ++c) out[c][o] = 0.0f;
        } else {
            // Normalizacion por la suma de ventanas (sin amplificar mas de 2 veces los huecos).
            const float g = 1.0f / std::max(0.5f, wsum_[idx]);
            for (int c = 0; c < ch_; ++c) out[c][o] = acc_[c][idx] * g;
        }
        for (int c = 0; c < ch_; ++c) acc_[c][idx] = 0.0f;
        wsum_[idx] = 0.0f;
    }
}

void PsolaShifter::process(const float* const* in, float* const* out, int n) {
    for (int done = 0; done < n;) {
        const int k = std::min(kMaxStep, n - done);
        step(in, out, done, k);
        done += k;
    }
}

bool renderShift(const float* const* in, int channels, int64_t frames, int sampleRate, const Track& track,
                 const std::vector<float>& shift, float* const* out, const std::function<bool(float)>& progress) {
    const int ch = std::clamp(channels, 1, 2);
    PsolaShifter ps(sampleRate, ch);
    const int L = ps.latency();
    const int hop = std::max(1, track.hop);
    const int64_t total = frames + L;
    std::vector<float> zin[2], zout[2];
    for (int c = 0; c < ch; ++c) {
        zin[c].assign(size_t(kMaxStep), 0.0f);
        zout[c].assign(size_t(kMaxStep), 0.0f);
    }
    size_t k = 0;
    const size_t nk = track.size();
    int64_t pos = 0;
    int64_t lastReport = 0;
    while (pos < total) {
        // Analisis hasta un salto por delante de lo que se procesa.
        while (k < nk && int64_t(k) * hop <= pos + hop + kMaxStep) {
            const float m = track.midi[k];
            const float per = m > 0.0f ? float(sampleRate / midiToHz(m)) : 0.0f;
            const float sh = k < shift.size() ? shift[k] : 0.0f;
            ps.pushAnalysis(int64_t(k) * hop, per, float(std::pow(2.0, double(sh) / 12.0)));
            ++k;
        }
        if (nk == 0 && pos == 0) ps.pushAnalysis(0, 0.0f, 1.0f);
        const int n = int(std::min<int64_t>(kMaxStep, total - pos));
        const float* ip[2];
        float* op[2];
        for (int c = 0; c < ch; ++c) {
            for (int i = 0; i < n; ++i) {
                const int64_t s = pos + i;
                zin[c][size_t(i)] = s < frames ? in[c][s] : 0.0f;
            }
            ip[c] = zin[c].data();
            op[c] = zout[c].data();
        }
        ps.process(ip, op, n);
        for (int i = 0; i < n; ++i) {
            const int64_t d = pos + i - L;
            if (d < 0 || d >= frames) continue;
            for (int c = 0; c < ch; ++c) out[c][d] = zout[c][size_t(i)];
        }
        pos += n;
        if (progress && pos - lastReport >= 48000) {
            lastReport = pos;
            if (!progress(float(double(pos) / double(total)))) return false;
        }
    }
    if (progress) progress(1.0f);
    return true;
}

}  // namespace surge::pitch
