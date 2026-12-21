#include "dsp/analysis/loudness.h"

#include <algorithm>
#include <cmath>

namespace surge {

namespace {

struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    double z1 = 0, z2 = 0;
    double process(double x) {
        double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

// Coeficientes de ponderacion K para cualquier frecuencia de muestreo.
void kWeighting(double fs, Biquad& shelf, Biquad& hp) {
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

}  // namespace

double integratedLoudness(const AudioBuffer& buf) {
    const int nch = buf.numChannels();
    if (nch == 0 || buf.frames == 0) return -200.0;
    const double fs = buf.sampleRate;
    // Energia ponderada por muestra (suma de canales, G = 1 para L/R).
    std::vector<double> weighted(size_t(buf.frames), 0.0);
    for (int c = 0; c < nch; ++c) {
        Biquad s, h;
        kWeighting(fs, s, h);
        const float* x = buf.channel(c);
        for (int64_t i = 0; i < buf.frames; ++i) {
            double y = h.process(s.process(x[i]));
            weighted[size_t(i)] += y * y;
        }
    }
    // Un archivo mono se reproduce en ambos canales: BS.1770 lo trata como un
    // solo canal; se mantiene esa convencion.
    const int64_t block = int64_t(std::llround(0.4 * fs));
    const int64_t hop = int64_t(std::llround(0.1 * fs));
    if (buf.frames < block) return -200.0;
    std::vector<double> z;  // media cuadratica por bloque
    // Suma prefijada para calcular bloques en O(1).
    std::vector<double> prefix(size_t(buf.frames) + 1, 0.0);
    for (int64_t i = 0; i < buf.frames; ++i) prefix[size_t(i) + 1] = prefix[size_t(i)] + weighted[size_t(i)];
    for (int64_t s = 0; s + block <= buf.frames; s += hop)
        z.push_back((prefix[size_t(s + block)] - prefix[size_t(s)]) / double(block));
    auto loud = [](double ms) { return ms > 0 ? -0.691 + 10.0 * std::log10(ms) : -200.0; };
    double sum = 0;
    size_t n = 0;
    for (double v : z)
        if (loud(v) > -70.0) {
            sum += v;
            ++n;
        }
    if (n == 0) return -200.0;
    double relGate = loud(sum / double(n)) - 10.0;
    sum = 0;
    n = 0;
    for (double v : z)
        if (loud(v) > -70.0 && loud(v) > relGate) {
            sum += v;
            ++n;
        }
    if (n == 0) return -200.0;
    return loud(sum / double(n));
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

double truePeak4x(const AudioBuffer& buf) {
    constexpr int kOver = 4, kHalf = kTpHalf;
    double coeff[kOver][2 * kHalf];
    truePeakCoeffs(&coeff[1]);
    double peak = 0;
    for (int c = 0; c < buf.numChannels(); ++c) {
        const float* x = buf.channel(c);
        const int64_t n = buf.frames;
        for (int64_t i = 0; i < n; ++i) {
            peak = std::max(peak, double(std::fabs(x[i])));
            for (int p = 1; p < kOver; ++p) {
                double acc = 0;
                for (int k = 0; k < 2 * kHalf; ++k) {
                    int64_t idx = i + k - kHalf + 1;
                    if (idx >= 0 && idx < n) acc += coeff[p][k] * x[idx];
                }
                peak = std::max(peak, std::fabs(acc));
            }
        }
    }
    return linToDb(peak);
}

LevelReport measureLevels(const AudioBuffer& buf) {
    LevelReport r;
    r.hasNonFinite = buf.hasNonFinite();
    double peak = 0, sumSq = 0;
    int64_t count = 0;
    for (int c = 0; c < buf.numChannels(); ++c) {
        const float* x = buf.channel(c);
        for (int64_t i = 0; i < buf.frames; ++i) {
            double v = std::isfinite(x[i]) ? x[i] : 0.0;
            peak = std::max(peak, std::fabs(v));
            sumSq += v * v;
            ++count;
        }
    }
    r.samplePeakDb = linToDb(peak);
    r.rmsDb = count ? linToDb(std::sqrt(sumSq / double(count))) : -200.0;
    r.silent = r.samplePeakDb < -120.0;
    if (!r.hasNonFinite) {
        r.truePeakDb = truePeak4x(buf);
        r.integratedLufs = integratedLoudness(buf);
    }
    return r;
}

}  // namespace surge
