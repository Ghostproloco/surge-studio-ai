#include "dsp/util/fft.h"

#include <cmath>
#include <utility>

namespace surge::dsp {

Fft::Fft(int size) : n_(size) {
    for (int i = 1, j = 0; i < n_; ++i) {
        int bit = n_ >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            swaps_.push_back(i);
            swaps_.push_back(j);
        }
    }
    twiddles_.reserve(size_t(n_) * 2);
    for (int h = 2; h < n_; h *= 2)
        for (int k = 0; k < h; ++k) {
            const double a = 3.14159265358979323846 * k / h;
            twiddles_.push_back(float(std::cos(a)));
            twiddles_.push_back(float(-std::sin(a)));
        }
}

void Fft::run(float* d, float sign) const {
    for (size_t i = 0; i < swaps_.size(); i += 2) {
        const size_t a = size_t(swaps_[i]) * 2, b = size_t(swaps_[i + 1]) * 2;
        std::swap(d[a], d[b]);
        std::swap(d[a + 1], d[b + 1]);
    }
    for (int i = 0; i < n_; i += 2) {  // mariposas de 2: sin giros
        float* p = d + size_t(i) * 2;
        const float r = p[2], m = p[3];
        p[2] = p[0] - r;
        p[3] = p[1] - m;
        p[0] += r;
        p[1] += m;
    }
    const float* w = twiddles_.data();
    for (int h = 2; h < n_; h *= 2) {
        for (int i = 0; i < n_; i += 2 * h) {
            float* a = d + size_t(i) * 2;
            float* b = a + size_t(h) * 2;
            for (int k = 0; k < 2 * h; k += 2) {
                const float wr = w[k], wi = w[k + 1] * sign;
                const float r = b[k] * wr - b[k + 1] * wi, m = b[k] * wi + b[k + 1] * wr;
                const float ar = a[k], am = a[k + 1];
                a[k] = ar + r;
                a[k + 1] = am + m;
                b[k] = ar - r;
                b[k + 1] = am - m;
            }
        }
        w += size_t(h) * 2;
    }
}

}  // namespace surge::dsp
