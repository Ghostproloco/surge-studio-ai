#include <map>

#include "dsp/util/fft.h"
#include "dsp/restore/restore.h"

#include <algorithm>
#include <cmath>

namespace surge::restore {

namespace {
constexpr double kPi = 3.14159265358979323846;

bool tick(const Progress& p, float f) { return !p || p(std::clamp(f, 0.0f, 1.0f)); }

// Ventana raiz de Hann periodica: analisis y sintesis; su producto (Hann) solapado a N/4
// suma exactamente 2.
std::vector<float> sqrtHann(int n) {
    std::vector<float> w(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) w[size_t(i)] = float(std::sqrt(0.5 - 0.5 * std::cos(2.0 * kPi * i / n)));
    return w;
}

// Resuelve A x = b (A simetrica definida positiva, m x m, por filas) por Cholesky.
bool choleskySolve(std::vector<double>& A, std::vector<double>& b, int m) {
    for (int j = 0; j < m; ++j) {
        double d = A[size_t(j) * m + j];
        for (int k = 0; k < j; ++k) d -= A[size_t(j) * m + k] * A[size_t(j) * m + k];
        if (d <= 1e-18) return false;
        d = std::sqrt(d);
        A[size_t(j) * m + j] = d;
        for (int i = j + 1; i < m; ++i) {
            double s = A[size_t(i) * m + j];
            for (int k = 0; k < j; ++k) s -= A[size_t(i) * m + k] * A[size_t(j) * m + k];
            A[size_t(i) * m + j] = s / d;
        }
    }
    for (int i = 0; i < m; ++i) {  // L y = b
        double s = b[size_t(i)];
        for (int k = 0; k < i; ++k) s -= A[size_t(i) * m + k] * b[size_t(k)];
        b[size_t(i)] = s / A[size_t(i) * m + i];
    }
    for (int i = m - 1; i >= 0; --i) {  // L^T x = y
        double s = b[size_t(i)];
        for (int k = i + 1; k < m; ++k) s -= A[size_t(k) * m + i] * b[size_t(k)];
        b[size_t(i)] = s / A[size_t(i) * m + i];
    }
    return true;
}

// Modelo AR a partir de un tramo [a, b) de x (recortado a la senal).
std::vector<double> lpcRange(const float* x, int64_t n, int64_t a, int64_t b, int order) {
    a = std::clamp<int64_t>(a, 0, n);
    b = std::clamp<int64_t>(b, 0, n);
    if (b - a < order * 2) return std::vector<double>(size_t(order), 0.0);
    return lpc(x + a, int(b - a), order);
}

}  // namespace

// ---------------------------------------------------------------------------
// FFT
// ---------------------------------------------------------------------------

void fft(std::complex<float>* x, int n, bool inverse) {
    // Las tablas de cada tamano se calculan una vez por hilo. Solo se usa fuera del hilo de audio.
    thread_local std::map<int, dsp::Fft> cache;
    auto it = cache.find(n);
    if (it == cache.end()) it = cache.emplace(n, dsp::Fft(n)).first;
    if (inverse)
        it->second.inverse(x);
    else
        it->second.forward(x);
}

// ---------------------------------------------------------------------------
// Reduccion de ruido
// ---------------------------------------------------------------------------

int noiseFftSize(int sampleRate) {
    // ~43 ms a 44,1/48 kHz; el doble a 88,2/96 kHz, etc.
    int n = kNoiseFft;
    for (int sr = 64000; sampleRate > sr && n < 16384; sr *= 2) n <<= 1;
    return n;
}

std::vector<float> noiseProfile(const float* x, int64_t n, int sampleRate, bool fromQuietest) {
    const int N = noiseFftSize(sampleRate), H = N / 4, bins = N / 2 + 1;
    const std::vector<float> w = sqrtHann(N);
    std::vector<std::complex<float>> buf(static_cast<size_t>(N));
    std::vector<std::vector<float>> mags;  // [banda][analisis]
    mags.assign(size_t(bins), {});
    auto frame = [&](int64_t start) {
        for (int i = 0; i < N; ++i) {
            const int64_t t = start + i;
            buf[size_t(i)] = {t >= 0 && t < n ? x[t] * w[size_t(i)] : 0.0f, 0.0f};
        }
        fft(buf.data(), N, false);
        for (int k = 0; k < bins; ++k) mags[size_t(k)].push_back(std::abs(buf[size_t(k)]));
    };
    if (n <= N) frame(0);
    else
        for (int64_t s = 0; s + N <= n; s += H) frame(s);
    std::vector<float> prof(static_cast<size_t>(bins), 0.0f);
    for (int k = 0; k < bins; ++k) {
        auto& v = mags[size_t(k)];
        if (v.empty()) continue;
        if (fromQuietest) {
            // Percentil 10 del ruido (Rayleigh) x 2,73 = su media.
            auto it = v.begin() + long(v.size() / 10);
            std::nth_element(v.begin(), it, v.end());
            prof[size_t(k)] = *it * 2.73f;
        } else {
            double s = 0;
            for (float m : v) s += m;
            prof[size_t(k)] = float(s / double(v.size()));
        }
    }
    return prof;
}

bool reduceNoise(const float* in, float* out, int64_t n, int sampleRate, const std::vector<float>& profile,
                 const NoiseParams& p, const Progress& progress) {
    const int N = noiseFftSize(sampleRate), H = N / 4, bins = N / 2 + 1;
    if (n <= 0) return true;
    if (int(profile.size()) != bins) {
        if (out != in) std::copy(in, in + n, out);
        return true;
    }
    const std::vector<float> w = sqrtHann(N);
    const float floorG = float(std::pow(10.0, -std::max(0.0f, p.reductionDb) / 20.0));
    const float alpha = 2.0f * std::clamp(p.sensitivity, 0.1f, 5.0f);  // sobresustraccion
    // Se procesa con N muestras de margen a cada lado; la salida se acumula aparte.
    const int64_t L = n + 2 * int64_t(N);
    std::vector<float> acc(static_cast<size_t>(L), 0.0f);
    std::vector<std::complex<float>> buf(static_cast<size_t>(N));
    std::vector<float> g(static_cast<size_t>(bins)), prevG(static_cast<size_t>(bins), 1.0f), gs(static_cast<size_t>(bins));
    const int64_t frames = (L - N) / H + 1;
    for (int64_t f = 0; f < frames; ++f) {
        const int64_t s = f * H - N;  // posicion en la senal original
        for (int i = 0; i < N; ++i) {
            const int64_t t = s + i;
            buf[size_t(i)] = {t >= 0 && t < n ? in[t] * w[size_t(i)] : 0.0f, 0.0f};
        }
        fft(buf.data(), N, false);
        for (int k = 0; k < bins; ++k) {
            const float m2 = std::norm(buf[size_t(k)]);
            const float nz = alpha * profile[size_t(k)];
            const float r = m2 > 0 ? 1.0f - nz * nz / m2 : 0.0f;
            float gk = std::sqrt(std::max(r, 0.0f));
            // Suelta lenta (evita "ruido musical"), ataque inmediato.
            if (gk < prevG[size_t(k)]) gk = prevG[size_t(k)] * 0.5f + gk * 0.5f;
            g[size_t(k)] = gk;
        }
        for (int k = 0; k < bins; ++k) {  // suavizado en frecuencia (3 bandas)
            const float a = g[size_t(std::max(0, k - 1))], b = g[size_t(k)], c = g[size_t(std::min(bins - 1, k + 1))];
            gs[size_t(k)] = std::max(floorG, (a + 2 * b + c) * 0.25f);
        }
        prevG = g;
        for (int k = 0; k < bins; ++k) {
            buf[size_t(k)] *= gs[size_t(k)];
            if (k > 0 && k < N / 2) buf[size_t(N - k)] = std::conj(buf[size_t(k)]);
        }
        fft(buf.data(), N, true);
        const int64_t base = f * H;
        for (int i = 0; i < N; ++i) acc[size_t(base + i)] += buf[size_t(i)].real() * w[size_t(i)] / float(N);
        if ((f & 63) == 0 && !tick(progress, float(f) / float(frames))) return false;
    }
    for (int64_t t = 0; t < n; ++t) out[t] = acc[size_t(t + N)] * 0.5f;  // suma de Hann a N/4 = 2
    tick(progress, 1.0f);
    return true;
}

// ---------------------------------------------------------------------------
// Prediccion lineal e interpolacion LSAR
// ---------------------------------------------------------------------------

std::vector<double> lpc(const float* x, int n, int order) {
    std::vector<double> a(static_cast<size_t>(order), 0.0);
    if (n <= order) return a;
    std::vector<double> r(static_cast<size_t>(order + 1), 0.0);
    std::vector<double> xw(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) xw[size_t(i)] = x[i] * (0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / n));
    for (int k = 0; k <= order; ++k)
        for (int i = k; i < n; ++i) r[size_t(k)] += xw[size_t(i)] * xw[size_t(i - k)];
    if (r[0] <= 1e-20) return a;
    r[0] *= 1.0 + 1e-6;  // regularizacion (ruido blanco de -60 dB)
    std::vector<double> c(static_cast<size_t>(order + 1), 0.0), tmp;
    c[0] = 1.0;
    double err = r[0];
    for (int i = 1; i <= order; ++i) {
        double acc = r[size_t(i)];
        for (int j = 1; j < i; ++j) acc += c[size_t(j)] * r[size_t(i - j)];
        const double k = -acc / err;
        tmp = c;
        for (int j = 1; j < i; ++j) c[size_t(j)] = tmp[size_t(j)] + k * tmp[size_t(i - j)];
        c[size_t(i)] = k;
        err *= (1.0 - k * k);
        if (err <= 0) break;
    }
    for (int k = 1; k <= order; ++k) a[size_t(k - 1)] = -c[size_t(k)];
    return a;
}

void interpolateAR(float* x, int64_t n, const std::vector<int64_t>& missing, const std::vector<double>& a) {
    const int m = int(missing.size()), p = int(a.size());
    if (m == 0) return;
    // Filtro de error de prediccion c_0 = 1, c_k = -a_k.
    std::vector<double> c(static_cast<size_t>(p + 1));
    c[0] = 1.0;
    for (int k = 1; k <= p; ++k) c[size_t(k)] = -a[size_t(k - 1)];
    auto idx = [&](int64_t t) -> int {  // posicion en 'missing' o -1
        auto it = std::lower_bound(missing.begin(), missing.end(), t);
        return it != missing.end() && *it == t ? int(it - missing.begin()) : -1;
    };
    const int64_t t0 = std::max<int64_t>(missing.front(), p), t1 = std::min<int64_t>(missing.back() + p, n - 1);
    std::vector<double> A(size_t(m) * m, 0.0), b(static_cast<size_t>(m), 0.0);
    std::vector<std::pair<int, double>> row;
    for (int64_t t = t0; t <= t1; ++t) {
        // e[t] = sum_k c_k x[t-k] = (desconocidas) + d
        row.clear();
        double d = 0.0;
        for (int k = 0; k <= p; ++k) {
            const int64_t s = t - k;
            if (s < 0) continue;
            const int j = idx(s);
            if (j >= 0) row.push_back({j, c[size_t(k)]});
            else d += c[size_t(k)] * x[s];
        }
        for (auto& [i, ci] : row) {
            b[size_t(i)] -= ci * d;
            for (auto& [j, cj] : row) A[size_t(i) * m + j] += ci * cj;
        }
    }
    for (int i = 0; i < m; ++i) A[size_t(i) * m + i] += 1e-9;
    bool ok = choleskySolve(A, b, m);
    // Un modelo casi inestable se dispara (un petardo de +30 dB en una voz limpia): lo reconstruido no destaca sobre lo que tiene al
    // lado. Si destaca, una linea recta de lado a lado: son pocas muestras y no se nota.
    float around = 0.0f;
    for (int64_t t = std::max<int64_t>(0, missing.front() - 64); t <= std::min(n - 1, missing.back() + 64); ++t)
        if (idx(t) < 0) around = std::max(around, std::fabs(x[t]));
    for (int i = 0; i < m && ok; ++i) ok = std::fabs(b[size_t(i)]) <= 1.5 * around;
    if (ok) {
        for (int i = 0; i < m; ++i) x[missing[size_t(i)]] = float(b[size_t(i)]);
        return;
    }
    for (int i = 0, j = 0; i < m; i = j + 1) {
        for (j = i; j + 1 < m && missing[size_t(j) + 1] == missing[size_t(j)] + 1;) ++j;
        const int64_t l = missing[size_t(i)] - 1, r = missing[size_t(j)] + 1;
        const float from = l >= 0 ? x[l] : r < n ? x[r] : 0.0f, to = r < n ? x[r] : from;
        for (int k = i; k <= j; ++k) x[missing[size_t(k)]] = from + (to - from) * float(k - i + 1) / float(j - i + 2);
    }
}

// ---------------------------------------------------------------------------
// Clics
// ---------------------------------------------------------------------------

int removeClicks(float* x, int64_t n, int sampleRate, const ClickParams& p, const Progress& progress) {
    const int order = 24, repairOrder = 32;
    const int64_t B = 2048;
    const int64_t maxLen = std::max<int64_t>(4, int64_t(p.maxMs * 0.001 * sampleRate));
    const double thr = 10.0 / std::clamp(p.sensitivity, 0.3f, 4.0f);
    int found = 0;
    std::vector<double> ef(static_cast<size_t>(B)), eb(static_cast<size_t>(B));
    std::vector<double> absE;
    const int64_t blocks = (n + B - 1) / B;
    // Pasadas sobre toda la senal: la primera solo con los clics muy claros (un clic
    // estropea el modelo de su entorno, tambien el del bloque vecino, y hace que los
    // pulsos de la voz parezcan clics); despues, con el modelo ya limpio.
    // Un clic deja residuo de prediccion hacia delante en [t, t+orden] y hacia atras en
    // [t-orden, t]: solo donde los dos son altos esta el clic de verdad. Asi el tramo que
    // se reconstruye es el del clic y no el de su cola.
    std::vector<char> touched(static_cast<size_t>(n), 0);
    for (int pass = 0; pass < 3; ++pass) {
        const double passSeed = pass == 0 ? thr * 4.0 : thr;
        int inPass = 0;
        for (int64_t start = 0; start < n; start += B) {
            const int64_t end = std::min(n, start + B);
            // Dentro del bloque, primero los clics mas fuertes; despues se recalcula el
            // modelo (ya sin ellos) antes de buscar los mas debiles.
            for (int iter = 0; iter < 8; ++iter) {
                const std::vector<double> a = lpcRange(x, n, start - B / 2, end + B / 2, order);
                auto scaleOf = [&](const std::vector<double>& e) {
                    absE.clear();
                    for (int64_t t = start; t < end; ++t) absE.push_back(std::fabs(e[size_t(t - start)]));
                    auto mid = absE.begin() + long(absE.size() / 2);
                    std::nth_element(absE.begin(), mid, absE.end());
                    return std::max(1e-5, *mid * 1.4826);
                };
                for (int64_t t = start; t < end; ++t) {
                    double pf = 0.0, pb = 0.0;
                    for (int k = 1; k <= order; ++k) {
                        if (t - k >= 0) pf += a[size_t(k - 1)] * x[t - k];
                        if (t + k < n) pb += a[size_t(k - 1)] * x[t + k];
                    }
                    ef[size_t(t - start)] = x[t] - pf;
                    eb[size_t(t - start)] = x[t] - pb;
                }
                const double sf = scaleOf(ef), sb = scaleOf(eb);
                auto level = [&](int64_t t) {
                    return std::min(std::fabs(ef[size_t(t - start)]) / sf, std::fabs(eb[size_t(t - start)]) / sb);
                };
                double peak = 0.0;
                for (int64_t t = start; t < end; ++t) peak = std::max(peak, level(t));
                if (peak <= passSeed) break;
                const double seed = std::max(passSeed, peak * 0.75);
                int repaired = 0;
                auto repair = [&](int64_t a0, int64_t a1) {
                    a0 = std::max<int64_t>(0, a0 - 2);
                    a1 = std::min<int64_t>(n - 1, a1 + 2);
                    if (a1 - a0 + 1 > maxLen) return;  // demasiado largo: no es un clic
                    std::vector<double> am = a0 >= 512 ? lpcRange(x, n, a0 - 1024, a0, repairOrder)
                                                       : lpcRange(x, n, a1 + 1, a1 + 1025, repairOrder);
                    std::vector<int64_t> miss;
                    bool fresh = true;
                    for (int64_t t = a0; t <= a1; ++t) {
                        miss.push_back(t);
                        if (touched[size_t(t)]) fresh = false;
                        touched[size_t(t)] = 1;
                    }
                    interpolateAR(x, n, miss, am);
                    ++repaired;
                    if (fresh) ++inPass;
                };
                // Tramos con las dos senales altas; se unen si estan a pocas muestras y, una
                // vez empezado un tramo, basta el umbral normal para alargarlo.
                int64_t r0 = -1, r1 = -1;
                for (int64_t t = start; t < end; ++t) {
                    const double lv = level(t);
                    if (r0 >= 0 && t - r1 <= 4 && lv > thr) {
                        r1 = t;
                        continue;
                    }
                    if (lv <= seed) continue;
                    if (r0 >= 0) repair(r0, r1);
                    r0 = r1 = t;
                }
                if (r0 >= 0) repair(r0, r1);
                if (repaired == 0) break;
            }
            if (!tick(progress, (float(pass) + float(start / B + 1) / float(blocks)) / 3.0f)) return -1;
        }
        found += inPass;
        if (pass > 0 && inPass == 0) break;
    }
    return found;
}

// ---------------------------------------------------------------------------
// Zumbido
// ---------------------------------------------------------------------------

namespace {
// Potencia media de la componente 'f' en bloques de 1 s (Goertzel).
double tonePower(const float* x, int64_t n, int sr, double f) {
    const int64_t blk = sr;
    const double w = 2.0 * kPi * f / sr, cw = 2.0 * std::cos(w);
    double total = 0.0;
    int count = 0;
    for (int64_t s = 0; s + blk <= n && count < 10; s += blk, ++count) {
        double s1 = 0, s2 = 0;
        for (int64_t i = 0; i < blk; ++i) {
            const double s0 = x[s + i] + cw * s1 - s2;
            s2 = s1;
            s1 = s0;
        }
        total += s1 * s1 + s2 * s2 - cw * s1 * s2;
    }
    return count ? total / count : 0.0;
}
}  // namespace

int detectHum(const float* x, int64_t n, int sampleRate) {
    if (n < sampleRate) return 0;
    double best = 0;
    int bestHz = 0;
    for (int base : {50, 60}) {
        // Media de los 3 primeros armonicos, o la fundamental sola (una voz no baja a 50/60
        // Hz; los armonicos 100-180 Hz si pueden ser de la voz).
        double score = 0, first = 0;
        for (int h = 1; h <= 3; ++h) {
            const double f = base * h;
            const double on = tonePower(x, n, sampleRate, f);
            const double off = 0.5 * (tonePower(x, n, sampleRate, f - 7) + tonePower(x, n, sampleRate, f + 7)) + 1e-12;
            const double r = std::log10(on / off + 1e-12);
            score += r;
            if (h == 1) first = r;
        }
        score = std::max(score / 3.0, first);
        if (score > best) {
            best = score;
            bestHz = base;
        }
    }
    return best > 1.0 ? bestHz : 0;  // mas de 10 dB por encima de su entorno
}

void removeHum(const float* in, float* out, int64_t n, int sampleRate, const HumParams& p) {
    std::vector<double> y(in, in + n);
    for (int h = 1; h <= std::max(1, p.harmonics); ++h) {
        const double f = double(p.baseHz) * h;
        if (f >= 0.45 * sampleRate) break;
        // Muesca RBJ; ida y vuelta (sin desfase): la anchura total es la pedida.
        const double w0 = 2.0 * kPi * f / sampleRate, q = f / std::max(0.5, double(p.widthHz));
        const double alpha = std::sin(w0) / (2.0 * q), cw = std::cos(w0), a0 = 1.0 + alpha;
        const double b0 = 1.0 / a0, b1 = -2.0 * cw / a0, b2 = 1.0 / a0, a1 = -2.0 * cw / a0, a2 = (1.0 - alpha) / a0;
        for (int pass = 0; pass < 2; ++pass) {
            double z1 = 0, z2 = 0;
            auto run = [&](int64_t i) {
                const double v = y[size_t(i)];
                const double o = b0 * v + z1;
                z1 = b1 * v - a1 * o + z2;
                z2 = b2 * v - a2 * o;
                y[size_t(i)] = o;
            };
            if (pass == 0)
                for (int64_t i = 0; i < n; ++i) run(i);
            else
                for (int64_t i = n - 1; i >= 0; --i) run(i);
        }
    }
    for (int64_t i = 0; i < n; ++i) out[i] = float(y[size_t(i)]);
}

// ---------------------------------------------------------------------------
// Saturacion
// ---------------------------------------------------------------------------

ClipStats repairClipping(float* x, int64_t n, int sampleRate, const Progress& progress) {
    (void)sampleRate;
    ClipStats st;
    float peak = 0.0f;
    for (int64_t i = 0; i < n; ++i) peak = std::max(peak, std::fabs(x[i]));
    if (peak <= 0.0f) return st;
    const float lvl = peak * (1.0f - 1e-5f);
    // Tramos de >= 3 muestras pegadas al pico con el mismo signo.
    std::vector<std::pair<int64_t, int64_t>> runs;
    for (int64_t i = 0; i < n;) {
        if (std::fabs(x[i]) < lvl) {
            ++i;
            continue;
        }
        int64_t j = i;
        const bool pos = x[i] > 0;
        while (j < n && std::fabs(x[j]) >= lvl && (x[j] > 0) == pos) ++j;
        if (j - i >= 3) runs.push_back({i, j});
        i = j;
    }
    if (runs.empty()) return st;
    st.level = peak;
    // Cada tramo se reconstruye con un polinomio de grado 4 ajustado (minimos cuadrados) a
    // las muestras buenas de los dos lados (unas 0,3 veces la longitud del tramo, sin
    // cruzar otro tramo recortado). Lo reconstruido nunca queda por debajo del nivel de
    // recorte ni cambia de signo, y se limita a 1,4 veces ese nivel (+2,9 dB) para no
    // inventar picos si el ajuste se dispara.
    constexpr int kDeg = 4, kM = kDeg + 1;
    constexpr double kSlopeMargin = 1.5;
    constexpr double kShrink = 0.85;  // algo por debajo del ajuste: si duda, se queda corto
    const float cap = lvl * 1.4f;
    std::vector<double> ts, ys;
    for (size_t r = 0; r < runs.size(); ++r) {
        const auto [i, j] = runs[r];
        const bool pos = x[i] > 0;
        const int64_t L = j - i, K = std::max<int64_t>(kM, int64_t(double(L) * 0.3));
        ts.clear();
        ys.clear();
        for (int64_t t = i - 1; t >= 0 && t >= i - K && std::fabs(x[t]) < lvl; --t) {
            ts.push_back(double(t));
            ys.push_back(x[t]);
        }
        for (int64_t t = j; t < n && t < j + K && std::fabs(x[t]) < lvl; ++t) {
            ts.push_back(double(t));
            ys.push_back(x[t]);
        }
        st.runs++;
        st.samples += L;
        if (int(ts.size()) <= kM) continue;  // sin contexto suficiente: se deja como esta
        // Tope por tramo: un pico de forma parabolica con pendiente s en los bordes sube
        // s*L/4 sobre el nivel de recorte; se deja un margen.
        auto slope = [&](int64_t a, int64_t b) {
            return a >= 0 && b >= 0 && a < n && b < n && std::fabs(x[a]) < lvl && std::fabs(x[b]) < lvl
                       ? std::fabs(double(x[a]) - x[b]) : 0.0;
        };
        const double sEdge = std::max(slope(i - 1, i - 2), slope(j, j + 1));
        const float capRun = std::min(cap, float(lvl + kSlopeMargin * sEdge * double(L) / 4.0));
        const double c = 0.5 * double(i + j - 1), sc = double(L + K);
        double A[kM][kM] = {}, bb[kM] = {};
        for (size_t q = 0; q < ts.size(); ++q) {
            double pw[kM];
            pw[0] = 1.0;
            const double u = (ts[q] - c) / sc;
            for (int k = 1; k < kM; ++k) pw[k] = pw[k - 1] * u;
            for (int k = 0; k < kM; ++k) {
                bb[k] += pw[k] * ys[q];
                for (int l = 0; l < kM; ++l) A[k][l] += pw[k] * pw[l];
            }
        }
        bool ok = true;  // Gauss-Jordan con pivote parcial
        for (int col = 0; col < kM && ok; ++col) {
            int piv = col;
            for (int k = col + 1; k < kM; ++k)
                if (std::fabs(A[k][col]) > std::fabs(A[piv][col])) piv = k;
            if (std::fabs(A[piv][col]) < 1e-12) {
                ok = false;
                break;
            }
            std::swap(A[col], A[piv]);
            std::swap(bb[col], bb[piv]);
            for (int k = 0; k < kM; ++k) {
                if (k == col) continue;
                const double f = A[k][col] / A[col][col];
                for (int l = 0; l < kM; ++l) A[k][l] -= f * A[col][l];
                bb[k] -= f * bb[col];
            }
        }
        if (!ok) continue;
        for (int k = 0; k < kM; ++k) bb[k] /= A[k][k];
        for (int64_t t = i; t < j; ++t) {
            const double u = (double(t) - c) / sc;
            double y = 0.0, pw = 1.0;
            for (int k = 0; k < kM; ++k) {
                y += bb[k] * pw;
                pw *= u;
            }
            const float mag = std::min(capRun, float(lvl + kShrink * ((pos ? y : -y) - lvl)));
            if (mag > std::fabs(x[t])) x[t] = pos ? mag : -mag;
        }
        if ((r & 255) == 0 && !tick(progress, float(j) / float(n))) {
            st.runs = -1;
            return st;
        }
    }
    return st;
}

}  // namespace surge::restore
