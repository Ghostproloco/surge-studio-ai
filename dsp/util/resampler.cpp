#include "dsp/util/resampler.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace surge::dsp {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kEdge = 0.907;   // hasta aqui, plano (de la Nyquist mas baja de las dos)
constexpr double kBeta = 11.2;    // Kaiser: unos 110 dB de rechazo
constexpr int kHalf = 76;         // muestras a cada lado (con la banda entera)
constexpr int kMaxPhases = 4096;  // 44100 -> 48000 usa 160

double bessel0(double x) {
    double sum = 1, term = 1;
    for (int k = 1; k < 60 && term > sum * 1e-12; ++k) {
        term *= (x / (2 * k)) * (x / (2 * k));
        sum += term;
    }
    return sum;
}

float dot(const float* a, const float* b, int n) {
    float s[8] = {};
    for (int i = 0; i < n; i += 8)
        for (int k = 0; k < 8; ++k) s[k] += a[i + k] * b[i + k];
    return (s[0] + s[4]) + (s[1] + s[5]) + (s[2] + s[6]) + (s[3] + s[7]);
}

}  // namespace

Resampler::Resampler(int inRate, int outRate) {
    inRate = std::max(1, inRate);
    outRate = std::max(1, outRate);
    const int g = std::gcd(inRate, outRate);
    up_ = outRate / g;
    down_ = inRate / g;
    if (up_ == down_) return;
    const double band = std::min(1.0, double(up_) / double(down_));  // al bajar la frecuencia se filtra mas
    half_ = int(std::ceil(kHalf / band / 4.0)) * 4;
    taps_ = 2 * half_;
    exact_ = up_ <= kMaxPhases;
    phases_ = exact_ ? int(up_) : kMaxPhases;
    const int rows = phases_ + (exact_ ? 0 : 1);
    coef_.resize(size_t(rows) * size_t(taps_));
    const double cut = 0.5 * band * (1.0 + kEdge) / 2.0, norm = bessel0(kBeta);
    std::vector<double> row(static_cast<size_t>(taps_));
    for (int p = 0; p < rows; ++p) {
        const double frac = double(p) / phases_;
        double sum = 0;
        for (int j = 0; j < taps_; ++j) {
            const double t = double(j - half_ + 1) - frac, u = t / half_;
            const double w = std::fabs(u) >= 1 ? 0 : bessel0(kBeta * std::sqrt(1 - u * u)) / norm;
            const double x = 2 * kPi * cut * t;
            sum += row[size_t(j)] = (std::fabs(x) < 1e-9 ? 1.0 : std::sin(x) / x) * w;
        }
        for (int j = 0; j < taps_; ++j) coef_[size_t(p) * size_t(taps_) + size_t(j)] = float(row[size_t(j)] / sum);
    }
    // Antes del principio hay silencio.
    base_ = -(half_ - 1);
    buf_.assign(size_t(half_ - 1), 0.0f);
}

void Resampler::run(std::vector<float>& out, int64_t limit) {
    const int64_t have = base_ + int64_t(buf_.size());
    for (; out_ < limit; ++out_) {
        // La salida k cae en la entrada k * down / up.
        const int64_t num = out_ * down_, i0 = num / up_, rest = num % up_;
        if (i0 + half_ >= have) break;
        const float* x = &buf_[size_t(i0 - half_ + 1 - base_)];
        if (exact_) {
            out.push_back(dot(x, &coef_[size_t(rest) * size_t(taps_)], taps_));
        } else {
            const double q = double(rest) / double(up_) * phases_;
            const int row = std::min(int(q), phases_ - 1);
            const float a = float(q - row), *c = &coef_[size_t(row) * size_t(taps_)];
            out.push_back((1 - a) * dot(x, c, taps_) + a * dot(x, c + taps_, taps_));
        }
    }
    // Se tira lo que ya no hace falta, de vez en cuando.
    const int64_t first = out_ * down_ / up_ - half_ + 1;
    if (first - base_ > 65536) {
        buf_.erase(buf_.begin(), buf_.begin() + std::ptrdiff_t(std::min<int64_t>(first - base_, int64_t(buf_.size()))));
        base_ = have - int64_t(buf_.size());
    }
}

void Resampler::process(const float* in, size_t n, std::vector<float>& out) {
    in_ += int64_t(n);
    if (up_ == down_) {
        out.insert(out.end(), in, in + n);
        return;
    }
    buf_.insert(buf_.end(), in, in + n);
    run(out, INT64_MAX);
}

void Resampler::finish(std::vector<float>& out) {
    if (up_ == down_) return;
    buf_.insert(buf_.end(), size_t(half_ + 1), 0.0f);
    run(out, (in_ * up_ + down_ / 2) / down_);
}

std::vector<float> resample(const std::vector<float>& in, int inRate, int outRate) {
    Resampler r(inRate, outRate);
    std::vector<float> out;
    out.reserve(size_t(double(in.size()) * outRate / std::max(1, inRate)) + 16);
    r.process(in.data(), in.size(), out);
    r.finish(out);
    return out;
}

}  // namespace surge::dsp
