// Estirar sin cambiar el tono, cambiar el tono sin cambiar la duracion y la FFT con tablas.
#include <algorithm>
#include <cmath>
#include <complex>
#include <random>

#include "dsp/restore/restore.h"
#include "dsp/stretch/stretch.h"
#include "dsp/util/fft.h"
#include "services/smartedit/smart_edit.h"
#include "test_framework.h"

using namespace surge;
using stretch::Channels;
using stretch::Mode;
using stretch::Params;

namespace {

constexpr int kSr = 48000;
constexpr double kPi = 3.14159265358979323846;

Channels tones(std::initializer_list<double> hz, double seconds) {
    Channels x(1, std::vector<float>(size_t(seconds * kSr)));
    for (size_t i = 0; i < x[0].size(); ++i)
        for (double f : hz) x[0][i] += float(0.18 * std::sin(2 * kPi * f * double(i) / kSr));
    return x;
}

// Frecuencia exacta cerca de f0: avance de fase entre dos ventanas de medio segundo separadas 20 ms.
double frequencyNear(const std::vector<float>& x, double f0) {
    const int N = kSr / 2, shift = kSr / 50;
    const size_t start = x.size() / 3;
    auto phase = [&](size_t s) {
        std::complex<double> sum = 0;
        for (int i = 0; i < N; ++i) {
            const double w = 0.5 - 0.5 * std::cos(2 * kPi * i / N);
            sum += double(x[s + size_t(i)]) * w * std::polar(1.0, -2 * kPi * f0 * double(s + size_t(i)) / kSr);
        }
        return std::arg(sum);
    };
    const double d = std::remainder(phase(start + size_t(shift)) - phase(start), 2 * kPi);
    return f0 + d / (2 * kPi) * kSr / shift;
}

double cents(double a, double b) {
    return 1200 * std::log2(a / b);
}

double rms(const std::vector<float>& x) {
    double s = 0;
    for (size_t i = x.size() / 4; i < x.size() * 3 / 4; ++i) s += double(x[i]) * x[i];
    return std::sqrt(s / double(x.size() / 2));
}

Channels run(const Channels& x, double ratio, double semitones, Mode m) {
    Params p;
    p.ratio = ratio;
    p.semitones = semitones;
    p.mode = m;
    if (m == Mode::Rhythm) p.transients = smartedit::transients(x[0].data(), int64_t(x[0].size()), kSr, {});
    return stretch::process(x, kSr, p);
}

}  // namespace

TEST(estirar_duracion_exacta_y_sin_desafinar) {
    const Channels x = tones({110, 277.18, 659.26, 1760}, 4);
    for (Mode m : {Mode::Rhythm, Mode::Voice})
        for (double r : {0.8, 0.93, 1.07, 1.5}) {
            const Channels y = run(x, r, 0, m);
            CHECK(int64_t(y[0].size()) == std::llround(double(x[0].size()) * r));
            for (double f : {110.0, 277.18, 659.26, 1760.0})
                CHECK_NEAR(cents(frequencyNear(y[0], f), f), 0.0, m == Mode::Rhythm ? 0.05 : 8.0);
            CHECK_NEAR(20 * std::log10(rms(y[0]) / rms(x[0])), 0.0, 0.1);
        }
}

TEST(estirar_deja_los_golpes_en_su_sitio) {
    std::mt19937 rng(3);
    std::normal_distribution<float> noise(0, 1);
    Channels x(1, std::vector<float>(size_t(kSr) * 8));
    std::vector<double> hits;
    for (int k = 0; k < 26; ++k) {
        hits.push_back(0.2 + k * 0.29);
        const size_t a = size_t(hits.back() * kSr);
        for (size_t i = 0; i < size_t(kSr / 5); ++i) {
            const double u = double(i) / kSr;
            const double kick = 0.8 * std::sin(2 * kPi * (50 * u + 3 * (1 - std::exp(-30 * u)))) * std::exp(-u * 14);
            x[0][a + i] += float(k % 2 ? 0.5 * noise(rng) * std::exp(-u * 40) : kick);
        }
    }
    auto power = [](const std::vector<float>& v, double from, double to) {
        double s = 0;
        const size_t a = size_t(from * kSr), b = size_t(to * kSr);
        for (size_t i = a; i < b; ++i) s += double(v[i]) * v[i];
        return s / double(b - a);
    };
    for (double r : {0.8, 0.93, 1.07, 1.5}) {
        const Channels y = run(x, r, 0, Mode::Rhythm);
        const auto found = smartedit::transients(y[0].data(), int64_t(y[0].size()), kSr, {});
        CHECK(found.size() == hits.size());  // ni golpes repetidos ni perdidos
        for (size_t i = 0; i < std::min(found.size(), hits.size()); ++i) {
            const double at = hits[i] * r, hit = power(y[0], at, at + 0.020);
            CHECK_NEAR(double(found[i]) / kSr, at, 0.001);
            CHECK(power(y[0], at - 0.020, at - 0.001) < hit * 1e-6);  // nada se adelanta al golpe (-60 dB)
            CHECK_NEAR(10 * std::log10(power(y[0], at, at + 0.005) / power(x[0], hits[i], hits[i] + 0.005)), 0.0, 0.5);
        }
    }
}

TEST(estirar_con_golpes_encima_no_hace_temblar_lo_que_ya_sonaba) {
    std::mt19937 rng(9);
    std::normal_distribution<float> noise(0, 1);
    Channels x = tones({55, 220}, 8);
    Params p;
    for (int k = 1; k < 49; ++k) {
        const size_t a = size_t(k * 0.161 * kSr);
        p.transients.push_back(int64_t(a));
        float last = 0;
        for (size_t i = 0; i < size_t(kSr / 20) && a + i < x[0].size(); ++i) {
            const float v = float(0.3 * noise(rng) * std::exp(-double(i) / kSr * 60));
            x[0][a + i] += v - last;
            last = v;
        }
    }
    for (double r : {0.93, 1.07, 1.25}) {
        p.ratio = r;
        const Channels y = stretch::process(x, kSr, p);
        for (double f : {55.0, 220.0}) {
            const int window = int(kSr * 3 / 55.0);
            double low = 1e9;
            for (size_t s = size_t(kSr); s + size_t(window) < y[0].size() - size_t(kSr); s += size_t(kSr / 100)) {
                std::complex<double> sum = 0;
                double g = 0;
                for (int i = 0; i < window; ++i) {
                    const double w = 0.5 - 0.5 * std::cos(2 * kPi * i / window);
                    sum += double(y[0][s + size_t(i)]) * w * std::polar(1.0, -2 * kPi * f * i / kSr);
                    g += w;
                }
                low = std::min(low, 2 * std::abs(sum) / g);
            }
            CHECK(20 * std::log10(low / 0.18) > -3.5);
        }
    }
}

TEST(cambiar_el_tono_no_cambia_la_duracion) {
    const Channels x = tones({220, 554.37}, 4);
    for (double st : {-3.0, 2.0, 7.0}) {
        const Channels y = run(x, 1, st, Mode::Rhythm);
        CHECK(y[0].size() == x[0].size());
        const double k = std::pow(2.0, st / 12);
        CHECK_NEAR(cents(frequencyNear(y[0], 220 * k), 220 * k), 0.0, 0.1);
        CHECK_NEAR(cents(frequencyNear(y[0], 554.37 * k), 554.37 * k), 0.0, 0.1);
    }
}

TEST(cinta_cambia_el_tono_con_la_velocidad) {
    const Channels x = tones({440}, 4), y = run(x, 0.5, 0, Mode::Tape);
    CHECK(y[0].size() == x[0].size() / 2);
    CHECK_NEAR(cents(frequencyNear(y[0], 880), 880), 0.0, 0.01);
}

TEST(estirar_conserva_el_estereo) {
    // El derecho es el izquierdo a -6 dB y con la polaridad al reves: tiene que seguir siendolo.
    Channels x = tones({130.8, 311.1, 987.8}, 3);
    x.push_back(x[0]);
    for (float& v : x[1]) v *= -0.5f;
    for (Mode m : {Mode::Rhythm, Mode::Voice, Mode::Tape}) {
        const Channels y = run(x, 1.12, 0, m);
        CHECK(y.size() == 2 && y[0].size() == y[1].size());
        double error = 0, power = 0;
        for (size_t i = 0; i < y[0].size(); ++i) {
            error += std::pow(double(y[1][i]) + 0.5 * y[0][i], 2);
            power += double(y[0][i]) * y[0][i];
        }
        CHECK(10 * std::log10(error / power + 1e-20) < -90);
    }
}

TEST(estirar_por_pasos_da_lo_mismo_y_se_cancela) {
    const Channels x = tones({200, 900}, 3);
    Params p;
    p.ratio = 1.1;
    p.semitones = 1;
    const Channels whole = stretch::process(x, kSr, p);
    stretch::Stretcher s(x, kSr, p);
    float last = 0;
    bool rising = true;
    while (s.step()) {
        rising = rising && s.progress() >= last;
        last = s.progress();
    }
    CHECK(rising && last > 0.9f && s.progress() == 1.0f);
    const Channels stepped = s.take();
    CHECK(int64_t(stepped[0].size()) == s.outputFrames());
    CHECK(stepped == whole);
    CHECK(stretch::process(x, kSr, p, [](float) { return false; }).empty());
}

TEST(estirar_casos_limite) {
    const Channels x = tones({300}, 1);
    CHECK(run(x, 1, 0, Mode::Rhythm) == x);  // nada que hacer: las mismas muestras
    for (Mode m : {Mode::Rhythm, Mode::Voice, Mode::Tape}) {
        const Channels silence = run(Channels(2, std::vector<float>(30000, 0.0f)), 1.3, 0, m);
        CHECK(silence[0].size() == 39000);
        CHECK(std::all_of(silence[1].begin(), silence[1].end(), [](float v) { return v == 0.0f; }));
        const Channels tiny = run(Channels(1, std::vector<float>(10, 0.5f)), 2, 0, m);  // mas corto que una ventana
        CHECK(tiny[0].size() == 20);
        CHECK(std::all_of(tiny[0].begin(), tiny[0].end(), [](float v) { return std::isfinite(v); }));
    }
    CHECK(stretch::process({}, kSr, {}).empty());
}

TEST(fft_con_tablas_igual_que_la_de_restauracion) {
    std::mt19937 rng(1);
    std::normal_distribution<float> noise(0, 1);
    for (int n : {2, 4, 8, 512, 4096}) {
        std::vector<std::complex<float>> a(static_cast<size_t>(n));
        for (auto& v : a) v = {noise(rng), noise(rng)};
        auto x = a, y = a;
        const dsp::Fft fft(n);
        restore::fft(x.data(), n, false);
        fft.forward(y.data());
        double error = 0, power = 0;
        for (size_t i = 0; i < x.size(); ++i) {
            error += std::norm(x[i] - y[i]);
            power += std::norm(x[i]);
        }
        CHECK(10 * std::log10(error / power + 1e-20) < -120);
        fft.inverse(y.data());
        for (size_t i = 0; i < y.size(); ++i) CHECK(std::abs(y[i] / float(n) - a[i]) < 1e-5f);
    }
}
