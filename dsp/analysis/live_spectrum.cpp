#include "dsp/analysis/live_spectrum.h"

#include <algorithm>
#include <cmath>

#include "dsp/restore/restore.h"

namespace surge {

static constexpr float kLowHz = 40.0f, kSpan = 400.0f;  // 40 Hz * 400 = 16 kHz

LiveSpectrum::LiveSpectrum() : ring_(kRing, 0.0f), win_(kFft, 0.0f), hann_(kFft), buf_(kFft) {
    for (int i = 0; i < kFft; ++i) hann_[size_t(i)] = 0.5f - 0.5f * std::cos(6.2831853f * float(i) / float(kFft));
    db_.fill(-120.0f);
}

float LiveSpectrum::bandHz(int i) { return kLowHz * std::pow(kSpan, (float(i) + 0.5f) / float(kBands)); }

void LiveSpectrum::push(const float* stereo, int frames) {
    const uint64_t w = w_.load(std::memory_order_relaxed);
    const uint64_t r = r_.load(std::memory_order_acquire);
    const int n = std::min(frames, int(uint64_t(kRing) - (w - r)));
    for (int i = 0; i < n; ++i) ring_[size_t(w + uint64_t(i)) & size_t(kRing - 1)] = 0.5f * (stereo[2 * i] + stereo[2 * i + 1]);
    w_.store(w + uint64_t(std::max(0, n)), std::memory_order_release);
}

void LiveSpectrum::update(int sampleRate, float dt) {
    const float fall = 60.0f * std::clamp(dt, 0.0f, 0.25f);
    uint64_t r = r_.load(std::memory_order_relaxed);
    const uint64_t w = w_.load(std::memory_order_acquire);
    const bool fresh = w != r;
    if (w - r > uint64_t(kFft)) r = w - uint64_t(kFft);  // tras una pausa interesa lo ultimo
    for (; r != w; ++r) {
        win_[size_t(wpos_)] = ring_[size_t(r) & size_t(kRing - 1)];
        wpos_ = (wpos_ + 1) & (kFft - 1);
    }
    r_.store(w, std::memory_order_release);
    if (!fresh || sampleRate <= 0) {
        for (float& v : db_) v = std::max(-120.0f, v - fall);
        return;
    }
    for (int i = 0; i < kFft; ++i) buf_[size_t(i)] = {win_[size_t((wpos_ + i) & (kFft - 1))] * hann_[size_t(i)], 0.0f};
    restore::fft(buf_.data(), kFft, false);
    const float binHz = float(sampleRate) / float(kFft);
    auto mag = [&](float bin) {  // interpolacion entre dos casillas (los graves tienen menos de una)
        bin = std::clamp(bin, 0.0f, float(kFft / 2 - 1));
        const int k = int(bin);
        const float f = bin - float(k);
        return std::abs(buf_[size_t(k)]) * (1 - f) + std::abs(buf_[size_t(k + 1)]) * f;
    };
    for (int b = 0; b < kBands; ++b) {
        const float f0 = kLowHz * std::pow(kSpan, float(b) / kBands), f1 = kLowHz * std::pow(kSpan, float(b + 1) / kBands);
        float m = std::max(mag(f0 / binHz), mag(f1 / binHz));
        for (int k = int(std::ceil(f0 / binHz)); float(k) * binHz < f1 && k < kFft / 2; ++k) m = std::max(m, std::abs(buf_[size_t(k)]));
        const float amp = m * 4.0f / float(kFft);  // un seno a 0 dBFS da 1 con ventana de Hann
        const float v = amp > 1e-6f ? 20.0f * std::log10(amp) : -120.0f;
        db_[size_t(b)] = std::max(v, std::max(-120.0f, db_[size_t(b)] - fall));
    }
}

float LiveSpectrum::unit(int b) const {
    const float tilt = 3.5f * std::log2(bandHz(b) / 1000.0f);
    return std::clamp((db_[size_t(b)] + tilt + 66.0f) / 54.0f, 0.0f, 1.0f);
}

float LiveSpectrum::energy(float hz0, float hz1) const {
    float m = 0;
    for (int b = 0; b < kBands; ++b)
        if (bandHz(b) >= hz0 && bandHz(b) <= hz1) m = std::max(m, unit(b));
    return m;
}

}  // namespace surge
