#include "dsp/analysis/loudness.h"

#include <algorithm>
#include <cmath>

namespace surge {

// Coeficientes de ponderacion K para cualquier frecuencia de muestreo.
void kWeighting(double fs, KBiquad& shelf, KBiquad& hp) {
    const double pi = 3.14159265358979323846;
    {
        double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
        double K = std::tan(pi * f0 / fs);
        double Vh = std::pow(10.0, G / 20.0);
        double Vb = std::pow(Vh, 0.4996667741545416);
        double a0 = 1.0 + K / Q + K * K;
        shelf.b0 = (Vh + Vb * K / Q + K * K) / a0;
        shelf.b1 = 2.0 * (K * K - Vh) / a0;
        shelf.b2 = (Vh - Vb * K / Q + K * K) / a0;
        shelf.a1 = 2.0 * (K * K - 1.0) / a0;
        shelf.a2 = (1.0 - K / Q + K * K) / a0;
    }
    {
        double f0 = 38.13547087602444, Q = 0.5003270373238773;
        double K = std::tan(pi * f0 / fs);
        double a0 = 1.0 + K / Q + K * K;
        hp.b0 = 1.0;
        hp.b1 = -2.0;
        hp.b2 = 1.0;
        hp.a1 = 2.0 * (K * K - 1.0) / a0;
        hp.a2 = (1.0 - K / Q + K * K) / a0;
    }
}


LoudnessIntegrator::LoudnessIntegrator(int sampleRate, int channels)
    : hop_(std::max<int64_t>(1, int64_t(std::llround(0.1 * sampleRate)))), shelf_(size_t(channels)), hp_(size_t(channels)) {
    for (int c = 0; c < channels; ++c) kWeighting(sampleRate, shelf_[size_t(c)], hp_[size_t(c)]);
}

void LoudnessIntegrator::process(const float* const* ch, int64_t frames) {
    for (int64_t pos = 0; pos < frames;) {
        const int64_t n = std::min(frames - pos, hop_ - filled_);
        for (size_t c = 0; c < shelf_.size(); ++c) {
            KBiquad s = shelf_[c], h = hp_[c];  // copias locales: el compilador las deja en registros
            const float* x = ch[c] + pos;
            double sum = 0;
            for (int64_t i = 0; i < n; ++i) {
                const double y = h.process(s.process(x[i]));
                sum += y * y;
            }
            shelf_[c] = s;
            hp_[c] = h;
            acc_ += sum;
        }
        pos += n;
        filled_ += n;
        if (filled_ == hop_) {
            hops_.push_back(acc_);
            acc_ = 0;
            filled_ = 0;
        }
    }
}

double LoudnessIntegrator::integrated() const {
    // Bloques de 400 ms (4 tramos) cada 100 ms.
    auto loud = [](double ms) { return ms > 0 ? -0.691 + 10.0 * std::log10(ms) : -200.0; };
    std::vector<double> z;
    for (size_t i = 0; i + 4 <= hops_.size(); ++i)
        z.push_back((hops_[i] + hops_[i + 1] + hops_[i + 2] + hops_[i + 3]) / double(4 * hop_));
    double sum = 0;
    size_t n = 0;
    for (double v : z)
        if (loud(v) > -70.0) {
            sum += v;
            ++n;
        }
    if (n == 0) return -200.0;
    const double relGate = loud(sum / double(n)) - 10.0;
    sum = 0;
    n = 0;
    for (double v : z)
        if (loud(v) > -70.0 && loud(v) > relGate) {
            sum += v;
            ++n;
        }
    return n ? loud(sum / double(n)) : -200.0;
}

double integratedLoudness(const AudioBuffer& buf) {
    // Un archivo mono se reproduce en ambos canales: BS.1770 lo trata como un solo canal; se mantiene
    // esa convencion.
    const int nch = buf.numChannels();
    if (nch == 0 || buf.frames == 0) return -200.0;
    std::vector<const float*> ch;
    for (int c = 0; c < nch; ++c) ch.push_back(buf.channel(c));
    LoudnessIntegrator li(buf.sampleRate, nch);
    li.process(ch.data(), buf.frames);
    return li.integrated();
}

void truePeakCoeffs(double c[3][2 * kTpHalf]) {
    // Interpolador polifasico: sinc con ventana de Blackman, 12 vecinos por lado.
    constexpr int kOver = 4, kHalf = kTpHalf;
    const double pi = 3.14159265358979323846;
    for (int p = 1; p < kOver; ++p) {
        double frac = double(p) / kOver;
        for (int k = 0; k < 2 * kHalf; ++k) {
            double t = double(k - kHalf + 1) - frac;  // distancia a la muestra k
            double sinc = std::fabs(t) < 1e-12 ? 1.0 : std::sin(pi * t) / (pi * t);
            double w = 0.42 + 0.5 * std::cos(pi * t / kHalf) + 0.08 * std::cos(2 * pi * t / kHalf);
            if (std::fabs(t) >= kHalf) w = 0;
            c[p - 1][k] = sinc * w;
        }
    }
}

TruePeakMeter::TruePeakMeter(int channels) : x_(size_t(channels), std::vector<float>(size_t(kTpHalf - 1), 0.0f)) {  // antes del audio, ceros
    double c[3][2 * kTpHalf];
    truePeakCoeffs(c);
    for (int p = 0; p < 3; ++p)
        for (int k = 0; k < 2 * kTpHalf; ++k) c_[p][k] = float(c[p][k]);
}

void TruePeakMeter::run(std::vector<float>& x) {
    // Por coeficiente, acumulando sobre 256 muestras, para que el compilador lo haga de 4 en 4 (SSE en el PC, SIMD de
    // WebAssembly en el navegador) sin instrucciones especiales.
    constexpr size_t kTaps = 2 * kTpHalf, kRun = 256;
    size_t i = 0;
    while (x.size() >= i + kTaps) {
        const size_t n = std::min(kRun, x.size() - i - (kTaps - 1));
        const float* at = x.data() + i;
        for (size_t k = 0; k < n; ++k) peak_ = std::max(peak_, std::fabs(at[k + kTpHalf - 1]));
        for (int p = 0; p < 3; ++p) {
            float acc[kRun] = {};
            for (size_t k = 0; k < kTaps; ++k) {
                const float co = c_[p][k];
                const float* xs = at + k;
                for (size_t j = 0; j < n; ++j) acc[j] += co * xs[j];
            }
            for (size_t j = 0; j < n; ++j) peak_ = std::max(peak_, std::fabs(acc[j]));
        }
        i += n;
    }
    x.erase(x.begin(), x.begin() + std::ptrdiff_t(i));
}

void TruePeakMeter::process(const float* const* channels, int64_t frames) {
    constexpr int64_t kChunk = 4096;
    for (size_t c = 0; c < x_.size(); ++c)
        for (int64_t pos = 0; pos < frames; pos += kChunk) {
            x_[c].insert(x_[c].end(), channels[c] + pos, channels[c] + std::min(frames, pos + kChunk));
            run(x_[c]);
        }
}

double TruePeakMeter::finish() {
    for (auto& x : x_) {
        x.insert(x.end(), size_t(kTpHalf), 0.0f);  // despues del audio, ceros
        run(x);
    }
    return linToDb(double(peak_));
}

double truePeak4x(const AudioBuffer& buf) {
    std::vector<const float*> ch;
    for (int c = 0; c < buf.numChannels(); ++c) ch.push_back(buf.channel(c));
    TruePeakMeter m(buf.numChannels());
    m.process(ch.data(), buf.frames);
    return m.finish();
}

LevelMeter::LevelMeter(int sampleRate, int channels) : loud_(sampleRate, channels), tp_(channels), channels_(channels) {}

void LevelMeter::process(const float* const* channels, int64_t frames) {
    for (int c = 0; c < channels_; ++c) {
        const float* x = channels[c];
        for (int64_t i = 0; i < frames; ++i) {
            const bool ok = std::isfinite(x[i]);
            const double v = ok ? double(x[i]) : 0.0;
            nonFinite_ |= !ok;
            peak_ = std::max(peak_, std::fabs(v));
            sum_ += v * v;
        }
    }
    count_ += frames * channels_;
    if (nonFinite_) return;  // con valores imposibles, ni sonoridad ni pico real
    tp_.process(channels, frames);
    loud_.process(channels, frames);
}

LevelReport LevelMeter::finish() {
    LevelReport r;
    r.hasNonFinite = nonFinite_;
    r.samplePeakDb = linToDb(peak_);
    r.rmsDb = count_ ? linToDb(std::sqrt(sum_ / double(count_))) : -200.0;
    r.silent = r.samplePeakDb < -120.0;
    if (!nonFinite_) {
        r.truePeakDb = tp_.finish();
        r.integratedLufs = channels_ ? loud_.integrated() : -200.0;
    }
    return r;
}

LevelReport measureLevels(const AudioBuffer& buf) {
    std::vector<const float*> ch;
    for (int c = 0; c < buf.numChannels(); ++c) ch.push_back(buf.channel(c));
    LevelMeter m(buf.sampleRate, buf.numChannels());
    m.process(ch.data(), buf.frames);
    return m.finish();
}

}  // namespace surge
