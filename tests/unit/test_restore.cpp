// Pruebas de la restauracion (fase 8) con senales sinteticas.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>

#include "dsp/restore/restore.h"
#include "test_framework.h"

using namespace surge;

namespace {

constexpr int kSr = 48000;
constexpr double kPi = 3.14159265358979323846;

// "Voz" de armonicos con vibrato y rampas de 10 ms (sin saltos bruscos).
std::vector<float> voice(double secs, double f0, float amp = 0.3f) {
    const int64_t n = int64_t(secs * kSr), ramp = kSr / 100;
    std::vector<float> v(static_cast<size_t>(n));
    double ph = 0;
    for (int64_t i = 0; i < n; ++i) {
        const double f = f0 * (1.0 + 0.01 * std::sin(2 * kPi * 5.0 * double(i) / kSr));
        ph += 2 * kPi * f / kSr;
        double s = 0;
        for (int k = 1; k * f < 5000; ++k) s += std::sin(k * ph) / std::pow(k, 1.2);
        const double env = std::min({1.0, double(i) / ramp, double(n - 1 - i) / ramp});
        v[size_t(i)] = float(s * amp * 0.5 * env);
    }
    return v;
}

double rmsDb(const std::vector<float>& v, int64_t a, int64_t b) {
    double s = 0;
    for (int64_t i = a; i < b; ++i) s += double(v[size_t(i)]) * v[size_t(i)];
    return 10 * std::log10(s / double(std::max<int64_t>(1, b - a)) + 1e-30);
}

double errDb(const std::vector<float>& x, const std::vector<float>& ref, int64_t a, int64_t b) {
    double e = 0, r = 0;
    for (int64_t i = a; i < b; ++i) {
        const double d = double(x[size_t(i)]) - ref[size_t(i)];
        e += d * d;
        r += double(ref[size_t(i)]) * ref[size_t(i)];
    }
    return 10 * std::log10(r / std::max(e, 1e-30));  // relacion senal/error
}

}  // namespace

TEST(restaurar_fft_ida_y_vuelta) {
    std::vector<std::complex<float>> x(1024), y;
    std::mt19937 rng(1);
    std::normal_distribution<float> nd;
    for (auto& c : x) c = {nd(rng), nd(rng)};
    y = x;
    restore::fft(y.data(), 1024, false);
    // Parseval
    double ex = 0, ey = 0;
    for (size_t i = 0; i < x.size(); ++i) {
        ex += std::norm(x[i]);
        ey += std::norm(y[i]);
    }
    CHECK_NEAR(ey / 1024.0, ex, ex * 1e-4);
    restore::fft(y.data(), 1024, true);
    double md = 0;
    for (size_t i = 0; i < x.size(); ++i) md = std::max(md, double(std::abs(y[i] / 1024.0f - x[i])));
    CHECK(md < 1e-4);
}

TEST(restaurar_reduce_ruido_y_conserva_la_voz) {
    // 0,6 s de ruido solo y despues voz con el mismo ruido (-46 dBFS RMS).
    std::mt19937 rng(7);
    std::normal_distribution<float> nd(0.0f, 0.005f);
    const auto v = voice(1.4, 220.0);
    const int64_t pre = int64_t(0.6 * kSr), n = pre + int64_t(v.size());
    std::vector<float> clean(static_cast<size_t>(n), 0.0f), noisy(static_cast<size_t>(n));
    std::copy(v.begin(), v.end(), clean.begin() + pre);
    for (int64_t i = 0; i < n; ++i) noisy[size_t(i)] = clean[size_t(i)] + nd(rng);

    // Perfil aprendido del tramo de solo ruido.
    auto prof = restore::noiseProfile(noisy.data(), pre, kSr, false);
    restore::NoiseParams p;
    p.reductionDb = 18;
    std::vector<float> out(static_cast<size_t>(n));
    CHECK(restore::reduceNoise(noisy.data(), out.data(), n, kSr, prof, p));
    const int64_t a = kSr / 10, b = pre - kSr / 20;  // ruido solo, lejos de los bordes
    const double before = rmsDb(noisy, a, b), after = rmsDb(out, a, b);
    std::printf("  [info] ruido solo: %.1f -> %.1f dBFS (reduccion %.1f dB)\n", before, after, before - after);
    CHECK(before - after > 15.0);
    // La voz: nivel casi igual y mejor relacion con la voz limpia.
    const int64_t va = pre + kSr / 10, vb = n - kSr / 10;
    const double lv = rmsDb(out, va, vb) - rmsDb(clean, va, vb);
    const double snrIn = errDb(noisy, clean, va, vb), snrOut = errDb(out, clean, va, vb);
    std::printf("  [info] voz: nivel %+.2f dB, senal/error %.1f -> %.1f dB\n", lv, snrIn, snrOut);
    CHECK(std::fabs(lv) < 1.0);
    CHECK(snrOut > snrIn + 3.0);

    // Perfil automatico (sin elegir tramo): tambien reduce.
    auto prof2 = restore::noiseProfile(noisy.data(), n, kSr, true);
    CHECK(restore::reduceNoise(noisy.data(), out.data(), n, kSr, prof2, p));
    const double after2 = rmsDb(out, a, b);
    std::printf("  [info] perfil automatico: ruido solo %.1f -> %.1f dBFS\n", before, after2);
    CHECK(before - after2 > 12.0);

    // Sin ruido que quitar (perfil cero): la salida es la entrada.
    std::vector<float> zero(prof.size(), 0.0f);
    CHECK(restore::reduceNoise(clean.data(), out.data(), n, kSr, zero, p));
    CHECK(errDb(out, clean, va, vb) > 80.0);
}

TEST(restaurar_quita_clics_sin_tocar_lo_limpio) {
    auto clean = voice(2.0, 196.0);
    std::mt19937 rng(3);
    std::normal_distribution<float> nd(0.0f, 2e-4f);
    for (auto& s : clean) s += nd(rng);  // suelo de ruido realista

    // Sin clics: no debe cambiar nada.
    auto same = clean;
    CHECK(restore::removeClicks(same.data(), int64_t(same.size()), kSr, {}) == 0);
    CHECK(same == clean);

    // 20 clics: impulsos de 1 muestra y rafagas de 5 muestras.
    auto dirty = clean;
    std::vector<int64_t> where;
    for (int i = 0; i < 20; ++i) {
        const int64_t t = kSr / 10 + int64_t(i) * (kSr * 18 / 200) + (i * 37) % 300;
        where.push_back(t);
        const int len = i % 2 ? 5 : 1;
        for (int k = 0; k < len; ++k) dirty[size_t(t + k)] += (i % 3 ? 0.6f : -0.5f) * (k % 2 ? -1.0f : 1.0f);
    }
    auto fixed = dirty;
    const int found = restore::removeClicks(fixed.data(), int64_t(fixed.size()), kSr, {});
    std::printf("  [info] clics: 20 puestos, %d reparados\n", found);
    CHECK(found >= 20 && found <= 24);
    double worst = 1e9;
    for (int64_t t : where) worst = std::min(worst, errDb(fixed, clean, t - 64, t + 64));
    const double dirtyDb = errDb(dirty, clean, where[0] - 64, where[0] + 64);
    std::printf("  [info] clics: senal/error alrededor de cada clic %.1f dB antes, %.1f dB (peor) despues\n", dirtyDb,
                worst);
    CHECK(worst > 20.0);
}

TEST(restaurar_un_modelo_que_se_dispara_no_mete_un_petardo) {
    auto x = voice(0.2, 196.0);
    const float top = *std::max_element(x.begin(), x.end());
    const std::vector<double> wild = {2.6, -1.9, 0.2};  // un modelo que crece solo
    std::vector<int64_t> miss;
    for (int64_t t = 4000; t < 4040; ++t) miss.push_back(t), x[size_t(t)] = 0.0f;
    const float a = x[3999], b = x[4040];
    restore::interpolateAR(x.data(), int64_t(x.size()), miss, wild);
    float most = 0;
    for (int64_t t : miss) most = std::max(most, std::fabs(x[size_t(t)]));
    CHECK(most <= 1.5f * top);
    CHECK(std::fabs(x[4000] - a) < 0.1f && std::fabs(x[4039] - b) < 0.1f);  // sin salto en los bordes
}

TEST(restaurar_quita_el_zumbido) {
    auto clean = voice(3.0, 233.0);
    auto hum = clean;
    for (size_t i = 0; i < hum.size(); ++i) {
        const double t = double(i) / kSr;
        for (int h = 1; h <= 5; ++h) hum[i] += float(0.03 / h * std::sin(2 * kPi * 50.0 * h * t + h));
    }
    CHECK(restore::detectHum(hum.data(), int64_t(hum.size()), kSr) == 50);
    CHECK(restore::detectHum(clean.data(), int64_t(clean.size()), kSr) == 0);
    std::vector<float> out(hum.size());
    restore::HumParams p;
    p.baseHz = 50;
    p.harmonics = 8;
    restore::removeHum(hum.data(), out.data(), int64_t(hum.size()), kSr, p);
    const int64_t a = kSr / 2, b = int64_t(hum.size()) - kSr / 2;
    const double before = errDb(hum, clean, a, b), after = errDb(out, clean, a, b);
    std::printf("  [info] zumbido: senal/error %.1f -> %.1f dB\n", before, after);
    CHECK(after > before + 20.0);
    // 60 Hz tambien se reconoce.
    auto hum60 = clean;
    for (size_t i = 0; i < hum60.size(); ++i) hum60[i] += float(0.02 * std::sin(2 * kPi * 60.0 * double(i) / kSr));
    CHECK(restore::detectHum(hum60.data(), int64_t(hum60.size()), kSr) == 60);
}

TEST(restaurar_recupera_la_saturacion) {
    // Voz con formantes (700, 1200 y 2600 Hz) al 130 % recortada a 1,0 (saturacion digital).
    std::vector<float> clean(static_cast<size_t>(kSr));
    double ph = 0;
    for (size_t i = 0; i < clean.size(); ++i) {
        const double f = 220.0 * (1.0 + 0.01 * std::sin(2 * kPi * 5.0 * double(i) / kSr));
        ph += 2 * kPi * f / kSr;
        double s = 0;
        for (int k = 1; k * f < 5000; ++k) {
            const double fk = k * f;
            const double form = 1 + 2.0 * std::exp(-std::pow((fk - 700) / 150, 2)) +
                                1.5 * std::exp(-std::pow((fk - 1200) / 200, 2)) + 0.8 * std::exp(-std::pow((fk - 2600) / 300, 2));
            s += form * std::sin(k * ph + 0.7 * k * k) / (double(k) * k);
        }
        clean[i] = float(s);
    }
    float pk = 0;
    for (float s : clean) pk = std::max(pk, std::fabs(s));
    for (auto& s : clean) s *= 1.3f / pk;
    auto clip = clean;
    for (auto& s : clip) s = std::clamp(s, -1.0f, 1.0f);
    auto fixed = clip;
    const auto st = restore::repairClipping(fixed.data(), int64_t(fixed.size()), kSr);
    std::printf("  [info] saturacion: %d tramos, %lld muestras, nivel %.3f\n", st.runs, (long long)st.samples, st.level);
    CHECK(st.runs > 10);
    CHECK_NEAR(st.level, 1.0, 1e-4);
    // Error solo en las muestras que estaban recortadas.
    double eClip = 0, eFix = 0;
    for (size_t i = 0; i < clean.size(); ++i)
        if (std::fabs(clean[i]) > 1.0f) {
            eClip += std::pow(double(clip[i]) - clean[i], 2);
            eFix += std::pow(double(fixed[i]) - clean[i], 2);
        }
    std::printf("  [info] saturacion: error en lo recortado %.1f dB menor\n", 10 * std::log10(eClip / eFix));
    CHECK(eFix < eClip * 0.25);
    // Una senal sin recortar no se toca.
    auto ok = voice(1.0, 247.0, 0.5f);
    auto ok2 = ok;
    CHECK(restore::repairClipping(ok2.data(), int64_t(ok2.size()), kSr).runs == 0);
    CHECK(ok2 == ok);
}

TEST(restaurar_coste) {
    auto v = voice(10.0, 220.0);
    std::mt19937 rng(5);
    std::normal_distribution<float> nd(0.0f, 0.003f);
    for (auto& s : v) s += nd(rng);
    const auto t0 = surgetest::CpuClock::now();
    auto prof = restore::noiseProfile(v.data(), int64_t(v.size()), kSr, true);
    restore::reduceNoise(v.data(), v.data(), int64_t(v.size()), kSr, prof, {});
    const auto t1 = surgetest::CpuClock::now();
    restore::removeClicks(v.data(), int64_t(v.size()), kSr, {});
    const auto t2 = surgetest::CpuClock::now();
    const double a = std::chrono::duration<double>(t1 - t0).count(), b = std::chrono::duration<double>(t2 - t1).count();
    std::printf("  [info] 10 s de audio: ruido %.2f s, clics %.2f s\n", a, b);
    CHECK(a < 5.0 && b < 5.0);
}
