#include "dsp/analysis/tempo_key.h"

#include <algorithm>
#include <cmath>
#include <complex>

#include "dsp/util/fft.h"

namespace surge::analysis {

namespace {

using cf = std::complex<float>;
constexpr double kPi = 3.14159265358979323846;

std::vector<float> hann(int n) {
    std::vector<float> w(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) w[size_t(i)] = float(0.5 - 0.5 * std::cos(2 * kPi * i / n));
    return w;
}

int pitchClass(double midi) {
    return ((int(std::lround(midi)) % 12) + 12) % 12;
}

// Dos cuadros reales en una sola FFT: 'z' lleva uno en la parte real y otro en la imaginaria.
cf realPart(const std::vector<cf>& z, int k) {
    return (z[size_t(k)] + std::conj(z[z.size() - size_t(k)])) * 0.5f;
}
cf imagPart(const std::vector<cf>& z, int k) {
    return (z[size_t(k)] - std::conj(z[z.size() - size_t(k)])) * cf(0, -0.5f);
}

// ---------------------------------------------------------------------------
// Golpes
// ---------------------------------------------------------------------------

constexpr int kBands = 32;

struct Onsets {
    std::vector<float> all, low;  // fuerza de los golpes en cada cuadro (5 ms): todas las bandas y solo 30-130 Hz
    double fps = 200;
    double firstSound = 0;  // segundos: primera muestra por encima del 1 % del pico
    int64_t size() const { return int64_t(all.size()); }
};

// Quita la media local (1 s) y deja la media cuadratica en 1.
void whiten(std::vector<float>& v, double fps) {
    const int64_t n = int64_t(v.size()), half = int64_t(fps / 2);
    std::vector<double> sum(size_t(n) + 1, 0.0);
    for (int64_t t = 0; t < n; ++t) sum[size_t(t + 1)] = sum[size_t(t)] + v[size_t(t)];
    double power = 0;
    for (int64_t t = 0; t < n; ++t) {
        const int64_t a = std::max<int64_t>(0, t - half), b = std::min(n, t + half);
        v[size_t(t)] = std::max(0.0f, v[size_t(t)] - float((sum[size_t(b)] - sum[size_t(a)]) / double(b - a)));
        power += double(v[size_t(t)]) * v[size_t(t)];
    }
    const double rms = std::sqrt(power / double(std::max<int64_t>(1, n)));
    if (rms > 0)
        for (float& x : v) x = float(x / rms);
}

bool findOnsets(const float* x, int64_t n, int sr, Onsets& r, const Progress& progress) {
    const int N = sr > 70000 ? 4096 : 2048, hop = std::max(1, int(std::lround(sr / 200.0)));
    const int64_t frames = n / hop;
    r.fps = double(sr) / hop;
    double peak = 0;
    for (int64_t i = 0; i < n; ++i) peak = std::max(peak, double(std::fabs(x[i])));
    if (peak <= 0 || frames < 8) return false;
    int64_t first = 0;
    while (first < n && std::fabs(x[first]) <= peak * 0.01) ++first;
    r.firstSound = double(first) / sr;

    // Bordes de las bandas (mel, 30 Hz a 14 kHz), solapadas a la mitad.
    auto mel = [](double f) { return 2595 * std::log10(1 + f / 700); };
    auto hz = [](double m) { return 700 * (std::pow(10.0, m / 2595) - 1); };
    const double m0 = mel(30), m1 = mel(std::min(14000.0, sr * 0.45));
    std::vector<int> edge(kBands + 2);
    for (int b = 0; b < kBands + 2; ++b) {
        edge[size_t(b)] = std::max(1, int(std::lround(hz(m0 + (m1 - m0) * b / (kBands + 1)) * N / sr)));
        if (b > 0) edge[size_t(b)] = std::max(edge[size_t(b)], edge[size_t(b - 1)] + 1);
    }
    const int low0 = std::max(1, int(30.0 * N / sr)), low1 = std::max(2, int(130.0 * N / sr));

    // Energia en logaritmo de cada banda y de los graves, relativa al pico del audio.
    const std::vector<float> window = hann(N);
    std::vector<float> level(size_t(frames) * kBands), lowLevel(static_cast<size_t>(frames));
    const dsp::Fft fft(N);
    std::vector<cf> z(static_cast<size_t>(N));
    const double ref = peak * peak + 1e-12, scale = 16.0 / (double(N) * N);
    for (int64_t t = 0; t < frames; t += 2) {
        if (progress && (t & 1023) == 0 && !progress(float(t) / float(frames))) return false;
        for (int i = 0; i < N; ++i) {
            const int64_t a = t * hop + i - N / 2, b = a + hop;
            z[size_t(i)] = cf(a >= 0 && a < n ? x[a] : 0.0f, b >= 0 && b < n ? x[b] : 0.0f) * window[size_t(i)];
        }
        fft.forward(z.data());
        for (int64_t s = t; s < std::min(t + 2, frames); ++s) {
            auto power = [&](int k) { return double(std::norm(s == t ? realPart(z, k) : imagPart(z, k))) * scale; };
            for (int b = 0; b < kBands; ++b) {
                const int k0 = edge[size_t(b)], k1 = edge[size_t(b + 2)];
                double e = 0;
                for (int k = k0; k < std::min(k1, N / 2); ++k) e += power(k);
                level[size_t(s) * kBands + size_t(b)] = float(std::log10(1.0 + 1e5 * e / (k1 - k0) / ref));
            }
            double e = 0;
            for (int k = low0; k <= low1; ++k) e += power(k);
            lowLevel[size_t(s)] = float(std::log10(1.0 + 1e4 * e / ref));
        }
    }
    // Flujo: cuanto sube cada banda respecto a 15 ms antes.
    constexpr int64_t kLag = 3;
    r.all.assign(size_t(frames), 0.0f);
    r.low.assign(size_t(frames), 0.0f);
    for (int64_t t = kLag; t < frames; ++t) {
        for (size_t b = 0; b < size_t(kBands); ++b)
            r.all[size_t(t)] += std::max(0.0f, level[size_t(t) * kBands + b] - level[size_t(t - kLag) * kBands + b]);
        r.low[size_t(t)] = std::max(0.0f, lowLevel[size_t(t)] - lowLevel[size_t(t - kLag)]);
    }
    whiten(r.all, r.fps);
    whiten(r.low, r.fps);
    return true;
}

// Componente de frecuencia f (Hz) de la fuerza de los golpes.
std::complex<double> component(const std::vector<float>& o, double f, double fps) {
    const double w = 2 * kPi * f / fps;
    std::complex<double> sum = 0, rot = 1;
    const std::complex<double> step(std::cos(w), -std::sin(w));
    for (size_t t = 0; t < o.size(); ++t) {
        sum += double(o[t]) * rot;
        rot *= step;
        if ((t & 1023) == 1023) rot /= std::abs(rot);
    }
    return sum / double(std::max<size_t>(1, o.size()));
}

// Media de la fuerza en t0, t0+period, t0+2*period... (con +-15 ms de margen).
double strengthAt(const std::vector<float>& v, double fps, double t0, double period) {
    const int64_t n = int64_t(v.size());
    const double end = double(n) / fps - 0.05;
    double sum = 0;
    int count = 0;
    for (double t = t0; t < end; t += period, ++count) {
        const int64_t i = std::lround(t * fps);
        float m = 0;
        for (int64_t j = std::max<int64_t>(0, i - 3); j <= std::min(n - 1, i + 3); ++j) m = std::max(m, v[size_t(j)]);
        sum += m;
    }
    return sum / std::max(1, count);
}

// ---------------------------------------------------------------------------
// Tempo
// ---------------------------------------------------------------------------

struct Candidate {
    double bpm, score;
};

// Tempos posibles, del mejor al peor.
std::vector<Candidate> tempoCandidates(const Onsets& on) {
    const std::vector<float>& o = on.all;
    const int64_t n = on.size();
    const int maxLag = int(std::min<int64_t>(n - 1, int64_t(4 * 60.0 / 55 * on.fps) + 2));
    std::vector<double> ac(size_t(maxLag) + 1, 0.0);
    double mean = 0;
    for (int l = 0; l <= maxLag; ++l) {
        double s = 0;
        for (int64_t t = l; t < n; ++t) s += double(o[size_t(t)]) * o[size_t(t - l)];
        ac[size_t(l)] = s / double(n - l);
        mean += ac[size_t(l)] / double(maxLag + 1);
    }
    const double top = std::max(1e-9, ac[0] - mean);
    for (double& v : ac) v = (v - mean) / top;
    // Valor en un retardo con decimales, con un cuadro de margen (tempos que no caen justos).
    auto at = [&](double lag) {
        const int a = int(lag);
        if (a + 1 > maxLag) return 0.0;
        const double f = lag - a;
        double best = 0;
        for (int d = -1; d <= 1; ++d) {
            const size_t i = size_t(std::clamp(a + d, 0, maxLag - 1));
            best = std::max(best, ac[i] * (1 - f) + ac[i + 1] * f);
        }
        return best;
    };
    std::vector<Candidate> all, peaks;
    for (double bpm = 60; bpm <= 200; bpm += 0.25) {
        const double beat = 60 / bpm * on.fps, oct = std::log2(bpm / 108.0) / 0.55;
        const double score =
            at(beat) + 0.7 * at(2 * beat) + 0.35 * at(3 * beat) + 0.7 * at(4 * beat) + 0.35 * at(beat / 2);
        all.push_back({bpm, score * std::exp(-0.5 * oct * oct)});
    }
    for (size_t i = 1; i + 1 < all.size(); ++i)
        if (all[i].score > all[i - 1].score && all[i].score >= all[i + 1].score) peaks.push_back(all[i]);
    std::sort(peaks.begin(), peaks.end(), [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
    return peaks;
}

// Afina el tempo (+-1,5 %) con los golpes de todo el audio en 1, 2 y 4 veces el tiempo. 'coarse': solo para compararlo con otros.
double refineTempo(const Onsets& on, double bpm0, double seconds, bool coarse = false) {
    auto score = [&](double bpm) {
        const double f = bpm / 60;
        return std::abs(component(on.all, f, on.fps)) + std::abs(component(on.all, 2 * f, on.fps)) +
               1.5 * std::abs(component(on.all, 4 * f, on.fps));
    };
    const double step = std::max(0.004, 60.0 / seconds / (coarse ? 10 : 24));
    double best = bpm0, bestScore = -1;
    for (double b = bpm0 * 0.985; b <= bpm0 * 1.015; b += step)
        if (const double s = score(b); s > bestScore) {
            bestScore = s;
            best = b;
        }
    double h = step;
    for (int k = 0; k < 6; ++k, h *= 0.5) {  // maximo de la parabola por tres puntos
        const double a = score(best - h), m = score(best), c = score(best + h), den = a - 2 * m + c;
        if (den < 0) best += std::clamp(0.5 * h * (a - c) / den, -h, h);
    }
    return best;
}

// Cuantos golpes caen en la rejilla de ese tempo: en los tiempos y en las corcheas y semicorcheas, o en los tresillos si los tiempos tambien se marcan. Un 3-3-2 (drill, dembow)
// se repite cada tres semicorcheas, y a la autocorrelacion le parece otro tempo, a 2/3 del de verdad: ahi casi no cae ninguno.
double gridSupport(const Onsets& on, double bpm) {
    const auto c = [&](int k) { return std::abs(component(on.all, k * bpm / 60, on.fps)); };
    const double one = c(1), three = c(3);
    return one + std::max(c(2) + 1.5 * c(4), one > 0.25 * three ? three + 1.5 * c(6) : 0.0);
}

// Las lecturas que se sostienen, de la mejor a la peor, con el tempo sin afinar.
std::vector<Candidate> standing(const Onsets& on, const std::vector<Candidate>& peaks, double seconds) {
    std::vector<Candidate> some;   // las distintas: alrededor de un tempo hay varios picos seguidos
    for (const Candidate& p : peaks)
        if (some.size() < 6 && p.score > 0.25 * peaks[0].score && std::none_of(some.begin(), some.end(), [&](const Candidate& x) { return std::fabs(x.bpm / p.bpm - 1) < 0.015; })) some.push_back(p);
    if (some.size() < 2) return some;
    std::vector<double> support;
    for (const Candidate& p : some) support.push_back(gridSupport(on, refineTempo(on, p.bpm, seconds, true)));
    const double top = *std::max_element(support.begin(), support.end());
    std::vector<Candidate> out;
    for (size_t i = 0; i < some.size(); ++i)
        if (support[i] >= 0.4 * top) out.push_back(some[i]);
    return out;
}

// Cuanto cambia el acorde en cada tiempo respecto al anterior (0..1), agrupado por su posicion en el compas.
bool chordNovelty(const float* x, int64_t n, int sr, double beat0, double beat, double novelty[4],
                  const Progress& progress) {
    int N = 4096;
    while (N < 0.35 * sr) N *= 2;
    const int beats = std::max(0, int((double(n) / sr - beat0) / beat));
    const int64_t len = std::min<int64_t>(N, int64_t((beat - 0.04) * sr));
    const dsp::Fft fft(N);
    std::vector<cf> z(static_cast<size_t>(N));
    double previous[12] = {};
    int count[4] = {};
    for (int j = 0; j < 4; ++j) novelty[j] = 0;
    for (int b = 0; b < beats; ++b) {
        if (progress && (b & 15) == 0 && !progress(float(b) / float(beats))) return false;
        const int64_t a = int64_t((beat0 + b * beat + 0.02) * sr);
        for (int i = 0; i < N; ++i) {
            const int64_t k = a + i;
            const bool in = i < len && k < n;
            z[size_t(i)] = in ? cf(x[k] * float(0.5 - 0.5 * std::cos(2 * kPi * i / double(len))), 0) : cf(0, 0);
        }
        fft.forward(z.data());
        double chroma[12] = {}, norm = 0, same = 0;
        for (int k = int(100.0 * N / sr); k < int(1600.0 * N / sr); ++k) {
            const double m = std::abs(z[size_t(k)]);
            if (m > std::abs(z[size_t(k - 1)]) && m >= std::abs(z[size_t(k + 1)]))
                chroma[pitchClass(69 + 12 * std::log2(double(k) * sr / N / 440))] += m;
        }
        for (double v : chroma) norm += v * v;
        norm = std::sqrt(norm);
        for (int q = 0; q < 12; ++q) {
            if (norm > 0) chroma[q] /= norm;
            same += chroma[q] * previous[q];
            previous[q] = chroma[q];
        }
        if (b == 0) continue;
        novelty[b % 4] += 1 - same;
        ++count[b % 4];
    }
    for (int j = 0; j < 4; ++j) novelty[j] /= std::max(1, count[j]);
    return true;
}

void standardize(double v[4]) {
    const double mean = (v[0] + v[1] + v[2] + v[3]) / 4;
    double var = 0;
    for (int j = 0; j < 4; ++j) var += (v[j] - mean) * (v[j] - mean) / 4;
    for (int j = 0; j < 4; ++j) v[j] = (v[j] - mean) / (std::sqrt(var) + 1e-9);
}

}  // namespace

TempoResult detectTempo(const float* mono, int64_t frames, int sr, const Progress& progress) {
    TempoResult r;
    if (!mono || sr <= 0 || frames < int64_t(sr) * 6) return r;
    const int64_t n = std::min<int64_t>(frames, int64_t(sr) * 150);
    auto part = [&](float from, float to) -> Progress {
        if (!progress) return nullptr;
        return [&progress, from, to](float p) { return progress(from + (to - from) * p); };
    };
    Onsets on;
    if (!findOnsets(mono, n, sr, on, part(0.0f, 0.6f))) return r;
    std::vector<Candidate> peaks = tempoCandidates(on);
    if (peaks.empty() || peaks[0].score <= 0) return r;
    if (progress && !progress(0.65f)) return r;
    const double seconds = double(on.size()) / on.fps;
    peaks = standing(on, peaks, seconds);
    r.bpmRaw = r.bpm = refineTempo(on, peaks[0].bpm, seconds);
    // Se redondea solo si con el tempo redondo el audio entero se desvia menos de 0,12 tiempos (0,06 si es medio).
    const double beats = seconds * r.bpmRaw / 60;
    if (std::fabs(r.bpmRaw - std::round(r.bpmRaw)) / r.bpmRaw * beats < 0.12)
        r.bpm = std::round(r.bpmRaw);
    else if (std::fabs(r.bpmRaw - std::round(r.bpmRaw * 2) / 2) / r.bpmRaw * beats < 0.06)
        r.bpm = std::round(r.bpmRaw * 2) / 2;
    const double beat = 60 / r.bpm;

    // La rejilla de semicorcheas sale de la fase; el tiempo es la semicorchea con mas graves y mas golpe.
    double grid = -std::arg(component(on.all, 4 * r.bpm / 60, on.fps)) / (2 * kPi) * (beat / 4);
    if (grid < 0) grid += beat / 4;
    double beat0 = grid, best = -1;
    for (int q = 0; q < 4; ++q) {
        const double t0 = grid + q * beat / 4;
        const double s = 1.4 * strengthAt(on.low, on.fps, t0, beat) + strengthAt(on.all, on.fps, t0, beat);
        if (s > best) {
            best = s;
            beat0 = t0;
        }
    }
    beat0 = std::fmod(beat0, beat);

    // El 1 del compas: graves, cambio de acorde y que ahi empiece a sonar.
    double low[4], novelty[4];
    for (int j = 0; j < 4; ++j) low[j] = strengthAt(on.low, on.fps, beat0 + j * beat, 4 * beat);
    if (!chordNovelty(mono, n, sr, beat0, beat, novelty, part(0.7f, 1.0f))) return r;
    const bool chordsMove = *std::max_element(novelty, novelty + 4) > 0.03;
    standardize(low);
    standardize(novelty);
    int one = 0;
    double oneScore = -1e9;
    for (int j = 0; j < 4; ++j) {
        const double off = std::remainder(on.firstSound - beat0 - j * beat, 4 * beat);
        const double s =
            0.35 * low[j] + (chordsMove ? 1.0 : 0.2) * novelty[j] + (std::fabs(off) < beat / 8 ? 0.8 : 0.0);
        if (s > oneScore) {
            oneScore = s;
            one = j;
        }
    }
    double downbeat = beat0 + one * beat;
    while (downbeat - 4 * beat > on.firstSound - beat / 8) downbeat -= 4 * beat;
    while (downbeat < on.firstSound - beat / 8) downbeat += 4 * beat;
    r.firstDownbeat = std::max(0.0, downbeat);

    // Confianza: cuanto gana a la mejor lectura que tambien se sostiene y no es la misma a la mitad o al doble. A 2/3 seria otro tempo: si las dos valen, no se sabe.
    double rival = 0;
    for (size_t i = 1; i < peaks.size() && rival <= 0; ++i) {
        bool related = false;
        for (double q : {0.5, 2.0}) related = related || std::fabs(peaks[i].bpm / peaks[0].bpm - q) < 0.03;
        if (!related) rival = peaks[i].score;
    }
    r.confidence =
        float(std::clamp((peaks[0].score - rival) / peaks[0].score * std::min(1.0, peaks[0].score / 0.6), 0.0, 1.0));
    for (double q : {0.5, 2.0, 2.0 / 3, 1.5})
        if (r.bpm * q >= 50 && r.bpm * q <= 210) r.alternatives.push_back(r.bpm * q);
    r.ok = true;
    return r;
}

// ---------------------------------------------------------------------------
// Tonalidad
// ---------------------------------------------------------------------------

namespace {

struct Partial {
    double midi, weight;
};

// Picos claros del espectro (50 a 2100 Hz) en ventanas de ~0,7 s con la mitad de solape.
bool findPartials(const float* x, int64_t n, int sr, std::vector<Partial>& out, const Progress& progress) {
    int N = 8192;
    while (N < sr * 0.65) N *= 2;
    const std::vector<float> window = hann(N);
    const dsp::Fft fft(N);
    std::vector<cf> z(static_cast<size_t>(N));
    std::vector<double> mag(size_t(N / 2));
    const int k0 = int(50.0 * N / sr), k1 = int(2100.0 * N / sr);
    for (int64_t a = 0; a + N <= n; a += N) {
        if (progress && !progress(float(a) / float(n))) return false;
        for (int i = 0; i < N; ++i) {
            const int64_t b = a + i + N / 2;
            z[size_t(i)] = cf(x[a + i], b < n ? x[b] : 0.0f) * window[size_t(i)];
        }
        fft.forward(z.data());
        for (int half = 0; half < 2; ++half) {
            double total = 0;
            for (int k = 1; k < std::min(k1 + 40, N / 2); ++k) {
                mag[size_t(k)] = std::abs(half ? imagPart(z, k) : realPart(z, k));
                total += mag[size_t(k)] * mag[size_t(k)];
            }
            total = std::sqrt(total);
            if (total < 1e-3) continue;
            for (int k = k0; k < k1; ++k) {
                const double m = mag[size_t(k)];
                if (!(m > mag[size_t(k - 1)] && m >= mag[size_t(k + 1)]) || m < 0.003 * total) continue;
                // Tiene que sobresalir 2,5 veces de lo que tiene alrededor (un semitono y medio a cada lado).
                const int around = std::max(6, k / 12);
                double sum = 0;
                int count = 0;
                for (int j = std::max(1, k - around); j <= std::min(k + around, N / 2 - 1); ++j, ++count)
                    sum += mag[size_t(j)];
                if (m < 2.5 * sum / count) continue;
                const double la = std::log(mag[size_t(k - 1)] + 1e-12), lb = std::log(m + 1e-12),
                             lc = std::log(mag[size_t(k + 1)] + 1e-12);
                const double shift = std::clamp(0.5 * (la - lc) / (la - 2 * lb + lc), -0.5, 0.5);
                out.push_back({69 + 12 * std::log2((k + shift) * sr / N / 440), std::sqrt(m / total)});
            }
        }
    }
    return true;
}

void normalizeMax(double v[12]) {
    const double top = *std::max_element(v, v + 12);
    if (top > 0)
        for (int i = 0; i < 12; ++i) v[i] /= top;
}

// Nota fundamental del bajo al empezar cada compas; la de cada vuelta de 4 (y la primera y la ultima) pesa mas.
void bassOnDownbeats(const float* x, int64_t n, int sr, const TempoResult& tempo, double tuning, double out[12]) {
    const double beat = 60 / tempo.bpm, bar = 4 * beat;
    int N = 4096;
    while (N < 0.30 * sr) N *= 2;
    const int64_t len = std::min<int64_t>(N, int64_t(1.5 * beat * sr));
    const int bars = int((double(n) / sr - tempo.firstDownbeat) / bar);
    const dsp::Fft fft(N);
    std::vector<cf> z(static_cast<size_t>(N));
    for (int b = 0; b < bars; ++b) {
        const int64_t a = int64_t((tempo.firstDownbeat + b * bar + 0.01) * sr);
        double energy = 0;
        for (int i = 0; i < N; ++i) {
            const float y = i < len && a + i < n ? x[a + i] : 0.0f;
            energy += double(y) * y;
            z[size_t(i)] = cf(y * float(0.5 - 0.5 * std::cos(2 * kPi * i / double(len))), 0);
        }
        if (energy / double(len) < 1e-7) continue;
        fft.forward(z.data());
        double best = 0, total = 0;
        int note = -1;
        for (int m = 33; m <= 60; ++m) {  // La1 a Do4: la nota cuyos 4 primeros armonicos suman mas
            double s = 0;
            for (int h = 1; h <= 4; ++h) {
                const int k = int(std::lround(440 * std::pow(2.0, (m + tuning - 69) / 12) * h * N / sr));
                double top = 0;
                for (int d = -1; d <= 1; ++d) top = std::max(top, double(std::abs(z[size_t(std::max(1, k + d))])));
                s += top * (h == 1 ? 1.0 : 0.5 / h);
            }
            total += s;
            if (s > best) {
                best = s;
                note = m;
            }
        }
        if (note < 0) continue;
        const double edge = b == 0 || b == bars - 1 ? 1.5 : 1.0;
        out[note % 12] += (b % 4 == 0 ? 1.0 : 0.25) * edge * best / std::max(1e-12, total);
    }
}

double profileMatch(const double chroma[12], const double profile[12], int key) {
    double mc = 0, mp = 0, scp = 0, sc = 0, sp = 0;
    for (int i = 0; i < 12; ++i) {
        mc += chroma[i] / 12;
        mp += profile[i] / 12;
    }
    for (int i = 0; i < 12; ++i) {
        const double c = chroma[(i + key) % 12] - mc, p = profile[i] - mp;
        scp += c * p;
        sc += c * c;
        sp += p * p;
    }
    return scp / std::sqrt(sc * sp + 1e-12);
}

}  // namespace

MixKey detectMixKey(const float* mono, int64_t frames, int sr, const TempoResult* tempo, const Progress& progress) {
    // Perfiles de Krumhansl-Kessler (1982).
    static const double kMajor[12] = {6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88};
    static const double kMinor[12] = {6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17};
    MixKey r;
    if (!mono || sr <= 0 || frames < int64_t(sr) * 3) return r;
    const int64_t n = std::min<int64_t>(frames, int64_t(sr) * 180);
    std::vector<Partial> partials;
    if (!findPartials(mono, n, sr, partials, progress) || partials.empty()) return r;

    std::complex<double> fine = 0;  // desviacion media de los picos respecto a la escala temperada
    for (const Partial& p : partials) fine += p.weight * std::exp(std::complex<double>(0, 2 * kPi * p.midi));
    const double tuning = std::arg(fine) / (2 * kPi);
    r.tuningCents = float(tuning * 100);

    // Cada pico puede ser la fundamental o un armonico (2, 3, 4) de una nota mas grave.
    double chroma[12] = {}, bass[12] = {}, one[12] = {};
    for (const Partial& p : partials) {
        const double m = p.midi - tuning;
        for (int h = 1; h <= 4; ++h) {
            const double root = m - 12 * std::log2(double(h));
            if (root < 28) break;
            const double off = root - double(std::lround(root));
            chroma[pitchClass(root)] += p.weight * std::max(0.0, std::cos(kPi * off)) * std::pow(0.6, h - 1);
        }
        if (m < 52) bass[pitchClass(m)] += p.weight;
    }
    normalizeMax(chroma);
    normalizeMax(bass);
    if (tempo && tempo->ok && tempo->bpm > 0) {
        bassOnDownbeats(mono, n, sr, *tempo, tuning, one);
        normalizeMax(one);
    }
    struct Guess {
        double score;
        int key;
        bool minor;
    };
    // Una tonalidad y su relativa (La menor y Do mayor) tienen las mismas notas: solo las separa el bajo, sobre todo el
    // del primer compas de cada cuatro. Pesos elegidos con 160 beats sinteticos: 145 exactos y 160 exactos o relativos.
    std::vector<Guess> g;
    for (int k = 0; k < 12; ++k)
        for (bool minor : {false, true})
            g.push_back({profileMatch(chroma, minor ? kMinor : kMajor, k) + 0.10 * bass[k] + 0.20 * one[k], k, minor});
    std::stable_sort(g.begin(), g.end(), [](const Guess& a, const Guess& b) { return a.score > b.score; });
    r.ok = true;
    r.key = g[0].key;
    r.minor = g[0].minor;
    r.secondKey = g[1].key;
    r.secondMinor = g[1].minor;
    r.confidence =
        float(std::clamp((g[0].score - g[1].score) / 0.12, 0.0, 1.0) * std::clamp(g[0].score / 0.7, 0.0, 1.0));
    return r;
}

std::string projectKeyName(int key, bool minor) {
    static const char* kMajorNames[12] = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
    static const char* kMinorNames[12] = {"Cm", "C#m", "Dm", "Ebm", "Em", "Fm", "F#m", "Gm", "G#m", "Am", "Bbm", "Bm"};
    const int k = ((key % 12) + 12) % 12;
    return minor ? kMinorNames[k] : kMajorNames[k];
}

}  // namespace surge::analysis
