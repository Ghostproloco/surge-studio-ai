// Cambio de frecuencia de muestreo: nivel plano, sin tonos falsos, sin retraso y con la duracion justa.
#include <cmath>
#include <cstdio>
#include <vector>

#include "dsp/util/resampler.h"
#include "test_framework.h"

using namespace surge;

namespace {

constexpr double kPi = 3.14159265358979323846;

std::vector<float> tone(double hz, int rate, double seconds, double phase = 0) {
    std::vector<float> x(size_t(seconds * rate));
    for (size_t i = 0; i < x.size(); ++i) x[i] = float(0.5 * std::sin(2 * kPi * hz * double(i) / rate + phase));
    return x;
}

// Nivel (dB) del tono en la salida, y cuanto queda si se le quita (dB por debajo de el).
void measure(const std::vector<float>& y, double hz, int rate, double phase, double& level, double& rest) {
    const size_t a = y.size() / 4, b = y.size() * 3 / 4;
    double gain = 0, energy = 0, error = 0;
    for (size_t i = a; i < b; ++i) {
        const double s = std::sin(2 * kPi * hz * double(i) / rate + phase);
        gain += y[i] * s;
        energy += s * s;
    }
    gain /= energy;  // se compara con el seno en su sitio exacto: un retraso cuenta como error
    for (size_t i = a; i < b; ++i) {
        const double d = y[i] - gain * std::sin(2 * kPi * hz * double(i) / rate + phase);
        error += d * d;
    }
    level = 20 * std::log10(std::fabs(gain) / 0.5 + 1e-12);
    rest = 10 * std::log10(error / (gain * gain * energy) + 1e-30);
}

}  // namespace

TEST(remuestreo_deja_los_agudos_como_estaban) {
    const std::pair<int, int> kRates[] = {{44100, 48000}, {48000, 44100}, {40000, 48000}, {22050, 48000}, {96000, 48000}, {48000, 96000}, {44100, 44101}};
    for (const auto& [from, to] : kRates) {
        const double top = std::min(from, to) / 2.0 * 0.90;
        for (const double hz : {60.0, 997.0, 5000.0, top * 0.75, top}) {
            const auto y = dsp::resample(tone(hz, from, 0.5, 0.3), from, to);
            double level = 0, rest = 0;
            measure(y, hz, to, 0.3, level, rest);
            if (std::fabs(level) > 0.01 || rest > -95) std::printf("  %d -> %d, %.0f Hz: nivel %+.3f dB, resto %.1f dB\n", from, to, hz, level, rest);
            CHECK(std::fabs(level) < 0.01);
            CHECK(rest < -95);
        }
    }
}

TEST(remuestreo_quita_lo_que_no_cabe) {
    // 23 kHz a 48 kHz no existe a 44,1 kHz: no puede volver como un tono de 21,1 kHz.
    const auto y = dsp::resample(tone(23000, 48000, 0.5), 48000, 44100);
    double peak = 0;
    for (size_t i = 2000; i + 2000 < y.size(); ++i) peak = std::max(peak, double(std::fabs(y[i])));
    CHECK(20 * std::log10(peak / 0.5 + 1e-12) < -95);
}

TEST(remuestreo_por_trozos_igual_que_de_una_vez) {
    std::vector<float> x(50000);
    unsigned seed = 5;
    for (float& v : x) v = float(int((seed = seed * 1664525u + 1013904223u) >> 16) - 32768) / 40000.0f;
    const auto whole = dsp::resample(x, 44100, 48000);
    CHECK(whole.size() == size_t(std::llround(50000.0 * 48000 / 44100)));
    dsp::Resampler r(44100, 48000);
    std::vector<float> parts;
    for (size_t i = 0, step = 1; i < x.size(); i += step, step = step * 3 % 7001 + 1) r.process(&x[i], std::min(step, x.size() - i), parts);
    r.finish(parts);
    CHECK(parts == whole);
    CHECK(dsp::resample(x, 48000, 48000) == x);
    CHECK(dsp::resample({}, 44100, 48000).empty());
    CHECK(dsp::resample({0.5f}, 44100, 48000).size() == 1);
}

TEST(remuestreo_no_mueve_los_golpes) {
    std::vector<float> x(44100, 0.0f);
    x[22050] = 1.0f;  // a los 0,5 s
    const auto y = dsp::resample(x, 44100, 48000);
    size_t best = 0;
    for (size_t i = 0; i < y.size(); ++i)
        if (std::fabs(y[i]) > std::fabs(y[best])) best = i;
    CHECK(best == 24000);
}
