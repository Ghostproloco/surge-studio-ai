#include "dsp/analysis/live_loudness.h"

#include <algorithm>
#include <cmath>

namespace surge {

namespace {
constexpr double kFloorLufs = -70.0;
constexpr double kBinLu = 0.05;
inline double loudOf(double ms) { return ms > 0 ? -0.691 + 10.0 * std::log10(ms) : -200.0; }
}  // namespace

LiveLoudness::LiveLoudness() {
    truePeakCoeffs(tpc_);
    setSampleRate(48000);
}

void LiveLoudness::setSampleRate(int sr) {
    sr_ = std::max(8000, sr);
    hop_ = std::max(1, int(std::lround(0.1 * sr_)));
    for (int c = 0; c < 2; ++c) {
        shelf_[c] = KBiquad();
        hp_[c] = KBiquad();
        kWeighting(double(sr_), shelf_[c], hp_[c]);
    }
    acc_ = 0;
    accN_ = 0;
    sub_.fill(0.0);
    subPos_ = subCount_ = 0;
    for (auto& h : hist_)
        for (double& v : h) v = 0;
    hpos_ = 0;
    resetIntegrated();
}

void LiveLoudness::resetIntegrated() {
    binSum_.fill(0.0);
    binCount_.fill(0);
    blocks_ = 0;
    tpMax_ = spMax_ = 0;
}

double LiveLoudness::meanOf(int subs) const {
    if (subCount_ < subs) return -1.0;
    double s = 0;
    for (int k = 1; k <= subs; ++k) s += sub_[size_t((subPos_ - k + kSub) % kSub)];
    return s / subs;
}

void LiveLoudness::closeSub() {
    sub_[size_t(subPos_)] = acc_ / double(std::max(1, accN_));
    subPos_ = (subPos_ + 1) % kSub;
    subCount_ = std::min(subCount_ + 1, kSub);
    acc_ = 0;
    accN_ = 0;
    // Un bloque de 400 ms nuevo cada 100 ms (solape del 75 %).
    const double z = meanOf(4);
    if (z < 0) return;
    const double l = loudOf(z);
    if (l <= kFloorLufs) return;
    const int bin = std::clamp(int((l - kFloorLufs) / kBinLu), 0, kBins - 1);
    binSum_[size_t(bin)] += z;
    binCount_[size_t(bin)] += 1;
    ++blocks_;
}

void LiveLoudness::process(const float* L, const float* R, int n) {
    const float* ch[2] = {L, R};
    for (int i = 0; i < n; ++i) {
        double e = 0;
        for (int c = 0; c < 2; ++c) {
            const double x = ch[c][i];
            const double y = hp_[c].process(shelf_[c].process(x));
            e += y * y;
            // True peak: la muestra nueva entra en el anillo; se interpolan las 3 posiciones entre las
            // muestras centrales de la ventana de 24.
            hist_[c][hpos_] = x;
            hist_[c][hpos_ + 2 * kTpHalf] = x;
            const double ax = std::fabs(x);
            if (ax > spMax_) spMax_ = ax;
            if (ax > tpMax_) tpMax_ = ax;
        }
        hpos_ = (hpos_ + 1) % (2 * kTpHalf);
        for (int c = 0; c < 2; ++c) {
            const double* w = hist_[c] + hpos_;  // las 24 ultimas muestras, de la mas antigua a la nueva
            for (int p = 0; p < 3; ++p) {
                double v = 0;
                const double* k = tpc_[p];
                for (int j = 0; j < 2 * kTpHalf; ++j) v += k[j] * w[j];
                v = std::fabs(v);
                if (v > tpMax_) tpMax_ = v;
            }
        }
        // Proteccion: un NaN no envenena la medida.
        if (std::isfinite(e)) acc_ += e;
        if (++accN_ >= hop_) closeSub();
    }
}

double LiveLoudness::momentary() const {
    const double z = meanOf(4);
    return z < 0 ? -200.0 : loudOf(z);
}

double LiveLoudness::shortTerm() const {
    const double z = meanOf(kSub);
    return z < 0 ? -200.0 : loudOf(z);
}

double LiveLoudness::integrated() const {
    if (blocks_ == 0) return -200.0;
    double s = 0;
    int64_t n = 0;
    for (int b = 0; b < kBins; ++b) {
        s += binSum_[size_t(b)];
        n += binCount_[size_t(b)];
    }
    const double gate = loudOf(s / double(n)) - 10.0;
    s = 0;
    n = 0;
    for (int b = 0; b < kBins; ++b) {
        if (!binCount_[size_t(b)]) continue;
        // Loudness media de los bloques del bin, para decidir con la compuerta relativa.
        const double lb = loudOf(binSum_[size_t(b)] / double(binCount_[size_t(b)]));
        if (lb <= gate) continue;
        s += binSum_[size_t(b)];
        n += binCount_[size_t(b)];
    }
    return n ? loudOf(s / double(n)) : -200.0;
}

}  // namespace surge
