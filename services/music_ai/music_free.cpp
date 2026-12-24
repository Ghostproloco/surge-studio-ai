#include "services/music_ai/music_free.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <functional>
#include <map>
#include <numeric>
#include <tuple>

#include "dsp/analysis/tempo_key.h"
#include "dsp/util/fft.h"
#include "engine/timeline/project.h"
#include "services/stretch/clip_render.h"

namespace surge::musicai {

namespace {

constexpr double kPi = 3.14159265358979323846;
using cf = std::complex<float>;

std::vector<float> hann(int n) {
    std::vector<float> w(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) w[size_t(i)] = float(0.5 - 0.5 * std::cos(2 * kPi * i / n));
    return w;
}

struct Ear {
    std::vector<double> hits, low, snare;          // golpes cada 'step' segundos; solo los graves; y solo de 1,3 a 4 kHz, donde chasquean la caja y la palmada
    std::vector<std::vector<double>> look;         // como suena cada decima, para ver donde cambian las partes: 40 zonas, y cuanto golpea en cuatro
    double lookStep = 0;
    std::vector<std::array<double, 12>> notes, bass;
    double step = 0, noteStep = 0, seconds = 0, highsDb = 0;
    std::vector<double> level;                     // dB cada 'step'
};

// Quita la media de un segundo alrededor y deja la media cuadratica en uno.
void whiten(std::vector<double>& v, int half) {
    const int n = int(v.size());
    std::vector<double> sum(size_t(n) + 1, 0.0);
    for (int i = 0; i < n; ++i) sum[size_t(i + 1)] = sum[size_t(i)] + v[size_t(i)];
    double power = 0;
    for (int i = 0; i < n; ++i) {
        const int a = std::max(0, i - half), b = std::min(n, i + half);
        v[size_t(i)] = std::max(0.0, v[size_t(i)] - (sum[size_t(b)] - sum[size_t(a)]) / (b - a));
        power += v[size_t(i)] * v[size_t(i)];
    }
    const double rms = std::sqrt(power / std::max(1, n));
    if (rms > 0)
        for (double& x : v) x /= rms;
}

// Cuanto suena cada nota, solo con los picos del espectro.
std::vector<std::array<double, 12>> chroma(const std::vector<float>& x, int sr, int size, double lo, double hi) {
    constexpr int kHop = 2048;
    std::vector<std::array<double, 12>> out;
    const dsp::Fft fft(size);
    const std::vector<float> w = hann(size);
    std::vector<std::pair<int, int>> bins;
    for (int k = 2; k < size / 2 - 1; ++k) {
        const double hz = double(k) * sr / size, note = 69 + 12 * std::log2(hz / 440.0);
        if (hz > lo && hz < hi && std::fabs(note - std::round(note)) < 0.35) bins.emplace_back(k, (int(std::lround(note)) % 12 + 12) % 12);
    }
    std::vector<cf> z(static_cast<size_t>(size));
    for (int64_t at = -size / 2; at + size / 2 < int64_t(x.size()); at += kHop) {
        for (int i = 0; i < size; ++i) {
            const int64_t k = at + i;
            z[size_t(i)] = k >= 0 && k < int64_t(x.size()) ? x[size_t(k)] * w[size_t(i)] : 0.0f;
        }
        fft.forward(z.data());
        std::array<double, 12> c{};
        for (const auto& [k, p] : bins) {
            const float m = std::abs(z[size_t(k)]);
            if (m >= std::abs(z[size_t(k - 1)]) && m >= std::abs(z[size_t(k + 1)])) c[size_t(p)] += m;
        }
        out.push_back(c);
    }
    return out;
}

Ear listen(const AudioBuffer& a) {
    Ear e;
    const int sr = a.sampleRate, size = 2048, hop = sr / 188;
    std::vector<float> x(size_t(a.frames), 0.0f);
    for (const auto& ch : a.channels)
        for (size_t i = 0; i < x.size(); ++i) x[i] += ch[i] / float(a.channels.size());
    e.seconds = double(a.frames) / sr;
    e.step = double(hop) / sr;
    e.noteStep = 2048.0 / sr;
    e.notes = chroma(x, sr, 8192, 110, 2100);
    e.bass = chroma(x, sr, 16384, 38, 140);
    constexpr int kBands = 40;
    const auto mel = [](double f) { return 2595 * std::log10(1 + f / 700); };
    std::array<int, kBands + 2> edge{};
    for (int b = 0; b < kBands + 2; ++b) {
        const double hz = 700 * (std::pow(10.0, (mel(30) + (mel(16000) - mel(30)) * b / (kBands + 1)) / 2595) - 1);
        edge[size_t(b)] = std::max(b ? edge[size_t(b - 1)] + 1 : 1, int(std::lround(hz * size / sr)));
    }
    const dsp::Fft fft(size);
    const std::vector<float> w = hann(size);
    std::vector<cf> z(static_cast<size_t>(size));
    std::vector<std::array<double, kBands>> band;
    double top = 1e-12, high = 0, all = 1e-12;
    const int k4 = int(4000.0 * size / sr), k16 = std::min(size / 2, int(16000.0 * size / sr));
    for (int64_t at = -size / 2; at + size / 2 < a.frames; at += hop) {
        double power = 1e-12;
        for (int i = 0; i < size; ++i) {
            const int64_t k = at + i;
            const float v = k >= 0 && k < a.frames ? x[size_t(k)] : 0.0f;
            power += double(v) * v / size;
            z[size_t(i)] = v * w[size_t(i)];
        }
        fft.forward(z.data());
        e.level.push_back(10 * std::log10(power));
        std::array<double, kBands> q{};
        for (int k = 1; k < size / 2; ++k) {
            const double m = std::norm(z[size_t(k)]);
            all += m;
            if (k >= k4 && k < k16) high += m;
        }
        for (int b = 0; b < kBands; ++b) {
            for (int k = edge[size_t(b)]; k < std::min(size / 2, edge[size_t(b + 2)]); ++k) q[size_t(b)] += std::norm(z[size_t(k)]);
            q[size_t(b)] /= edge[size_t(b + 2)] - edge[size_t(b)];
            top = std::max(top, q[size_t(b)]);
        }
        band.push_back(q);
    }
    e.highsDb = 10 * std::log10(high / all + 1e-9);
    e.hits.assign(band.size(), 0.0);
    e.low = e.snare = e.hits;
    for (auto& q : band)
        for (double& v : q) v = std::log10(1 + 1e5 * v / top);
    constexpr size_t kLow = 5, kCrack = 13, kAir = 24;
    const size_t slow = std::max<size_t>(1, size_t(std::lround(0.1 / e.step)));
    e.lookStep = double(slow) * e.step;
    e.look.assign(band.size() / slow, std::vector<double>(size_t(kBands) + 4, 0.0));
    for (size_t i = 0; i < band.size(); ++i) {
        std::array<double, 4> zone{};
        for (size_t b = 0; b < size_t(kBands); ++b) {
            const double up = i < 3 ? 0.0 : std::max(0.0, band[i][b] - band[i - 3][b]);
            e.hits[i] += up;
            if (b < kLow) e.low[i] += up;
            if (b >= kCrack && b < kAir) e.snare[i] += up;
            zone[b < kLow ? 0 : b < kCrack ? 1 : b < kAir ? 2 : 3] += up;
            if (i / slow < e.look.size()) e.look[i / slow][b] += band[i][b] / double(slow);
        }
        if (i / slow < e.look.size())
            for (size_t q = 0; q < 4; ++q) e.look[i / slow][size_t(kBands) + q] += zone[q] / double(slow);
    }
    for (std::vector<double>* const v : {&e.hits, &e.low, &e.snare}) whiten(*v, int(0.5 / e.step));
    return e;
}

std::complex<double> component(const std::vector<double>& o, double hz, double step, size_t from = 0, size_t count = SIZE_MAX, bool window = false) {
    const size_t to = std::min(o.size(), count == SIZE_MAX ? o.size() : from + count);
    std::complex<double> sum = 0;
    for (size_t i = from; i < to; ++i) {
        const double g = window ? 0.5 - 0.5 * std::cos(2 * kPi * double(i - from) / double(to - from)) : 1, p = -2 * kPi * hz * double(i) * step;
        sum += o[i] * g * std::complex<double>(std::cos(p), std::sin(p));
    }
    return sum;
}

double strongest(const std::vector<double>& v, double t0, double every, double step, double end) {
    double sum = 0;
    int n = 0;
    for (double t = t0; t < end - 0.1; t += every, ++n) {
        const long i = std::lround(t / step);
        double m = 0;
        for (long j = std::max(0L, i - 3); j <= std::min(long(v.size()) - 1, i + 3); ++j) m = std::max(m, v[size_t(j)]);
        sum += m;
    }
    return sum / std::max(1, n);
}

std::array<double, 12> sumOf(const std::vector<std::array<double, 12>>& c, double from, double to, double step) {
    std::array<double, 12> s{};
    for (long i = std::max(0L, std::lround(from / step)); i < std::min(long(c.size()), std::lround(to / step)); ++i)
        for (size_t p = 0; p < 12; ++p) s[p] += c[size_t(i)][p];
    return s;
}
double norm(const std::array<double, 12>& a) { return std::sqrt(std::inner_product(a.begin(), a.end(), a.begin(), 0.0)); }

constexpr const char* kNames[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
// La triada que mejor explica ese trozo, con un poco de peso a la nota del bajo.
std::pair<double, std::string> chordOf(const Ear& e, double from, double to) {
    const auto c = sumOf(e.notes, from, to, e.noteStep), b = sumOf(e.bass, from, to, e.noteStep);
    const double n = norm(c) + 1e-9, all = std::accumulate(b.begin(), b.end(), 1e-9);
    std::pair<double, std::string> best{-1, ""};
    for (size_t r = 0; r < 12; ++r)
        for (const bool minor : {false, true}) {
            const double s = (c[r] + c[(r + (minor ? 3 : 4)) % 12] + c[(r + 7) % 12]) / (n * std::sqrt(3.0)) + 0.15 * b[r] / all;
            if (s > best.first) best = {s, std::string(kNames[r]) + (minor ? "m" : "")};
        }
    return best;
}

// La media de una medida entre dos segundos, sin sumar cada vez.
struct Spans {
    std::vector<std::vector<double>> sum;
    double step;
    template <class Row>
    Spans(const std::vector<Row>& v, double every) : sum(v.size() + 1, std::vector<double>(v.empty() ? 0 : v[0].size(), 0.0)), step(every) {
        for (size_t i = 0; i < v.size(); ++i)
            for (size_t k = 0; k < v[i].size(); ++k) sum[i + 1][k] = sum[i][k] + v[i][k];
    }
    std::vector<double> operator()(double from, double to) const {
        const int n = int(sum.size()) - 1, a = std::clamp(int(std::lround(from / step)), 0, n - 1), b = std::max(a + 1, std::clamp(int(std::lround(to / step)), 0, n));
        std::vector<double> m(sum[0].size());
        for (size_t k = 0; k < m.size(); ++k) m[k] = (sum[size_t(b)][k] - sum[size_t(a)][k]) / (b - a);
        return m;
    }
};
double middle(std::vector<double> v) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v.size() % 2 ? v[v.size() / 2] : 0.5 * (v[v.size() / 2 - 1] + v[v.size() / 2]);
}

// Los cambios grandes de la canción (entra la batería, empieza el estribillo): en cuáles de esos instantes caen. Como mucho doce, separados dos compases.
std::vector<int> partsOf(const Ear& e, const std::vector<double>& at, double beat) {
    constexpr int kPerBeat = 4, kMost = 12;
    std::vector<std::vector<double>> v = e.look;
    if (v.empty()) return {};
    const size_t wide = v[0].size(), bands = wide - 4;
    for (auto& row : v)
        for (size_t k = bands; k < wide; ++k) row[k] = std::sqrt(row[k]);
    for (const auto& [from, to, weight] : {std::tuple{size_t(0), bands, 1.0}, std::tuple{bands, wide, 2.0}}) {   // las dos mitades, en desviaciones de lo normal
        const double n = double(v.size() * (to - from));
        double all = 0, var = 0;
        for (const auto& row : v)
            for (size_t k = from; k < to; ++k) all += row[k] / n;
        for (const auto& row : v)
            for (size_t k = from; k < to; ++k) var += (row[k] - all) * (row[k] - all) / n;
        for (auto& row : v)
            for (size_t k = from; k < to; ++k) row[k] *= weight / (std::sqrt(var) + 1e-6);
    }
    const Spans s(v, e.lookStep);
    const auto jump = [&](double t, double beats) {
        const auto a = s(t - beats * beat, t), b = s(t, t + beats * beat);
        double sum = 0;
        for (size_t k = 0; k < wide; ++k) sum += (b[k] - a[k]) * (b[k] - a[k]);
        return std::sqrt(sum / double(wide));
    };
    const double end = double(v.size()) * e.lookStep;
    std::vector<double> big, sharp, some;
    for (const double t : at) {
        big.push_back(t < 2 * beat || t > end - 2 * beat ? 0.0 : jump(t, 4));
        sharp.push_back(jump(t, 0.5) + jump(t, 1) + jump(t, 2));
        if (big.back() > 0) some.push_back(big.back());
    }
    const double usual = middle(some);
    for (double& x : some) x = std::fabs(x - usual);
    const double least = usual + 3 * middle(some);
    std::vector<int> out;
    std::vector<double> left = big;
    const int n = int(at.size());
    while (int(out.size()) < kMost) {
        const int i = int(std::max_element(left.begin(), left.end()) - left.begin());
        if (left[size_t(i)] <= least) break;
        int best = std::max(0, i - 2 * kPerBeat);
        double top = -1;   // el sitio exacto: donde el corte es más limpio
        for (int k = best; k < std::min(n, i + 2 * kPerBeat + 1); ++k)
            if (const double x = big[size_t(k)] > 0.75 * big[size_t(i)] ? sharp[size_t(k)] : 0; x > top) top = x, best = k;
        out.push_back(best);
        std::fill(left.begin() + std::max(0, i - 8 * kPerBeat), left.begin() + std::min(n, i + 8 * kPerBeat + 1), 0.0);
    }
    return out;
}

// Dónde empieza el primer compás de lo que compone ella. Casi siempre es el pulso más cercano al principio, pero no siempre: un trap entró casi un pulso después, y la rejilla quedaba corrida. Un
// compás suelto engaña (un acorde que se adelanta, un relleno de batería); se suma lo que dicen todos, y solo se va lejos si está muy claro. Son las pistas de
// ai/worker/surge_voice/bars.py con sus mismos pesos, que se ajustaron con canciones de uno conocido.
double firstBar(const Ear& e, double grid, double beat, int beats) {
    enum { Chord1, Chord2, Chord4, Bass1, Bass2, Kick, Snare, Hit, kClues };
    constexpr double kWeight[kClues] = {1.4, 1.7, 0.5, 0.9, 1.8, 1.85, -0.4, 1.5}, kMost[kClues] = {1.5, 1.5, 1.5, 1.5, 1.5, 3, 1.5, 3};   // el bombo del uno suele ir más fuerte: que se vea
    constexpr double kOtherBeats = 1.5, kPart = 0.53;   // que haya golpe también en los demás pulsos, y cada parte que empieza ahí
    constexpr double kFar = 2.5, kReach = 1.5;          // lo que cuesta cada pulso que se aleje del principio, y hasta dónde se busca
    const double six = beat / 4, bar = beats * beat, near = std::remainder(grid, six);
    const size_t n = size_t(4 * beats);
    std::vector<double> at;
    for (int k = int(std::ceil((0.3 - grid) / six)); grid + k * six <= e.seconds - 0.3; ++k) at.push_back(grid + k * six);
    const size_t bars = at.size() / n;
    if (bars < 2 || e.notes.empty() || e.bass.empty()) return near;

    std::vector<std::array<double, 12>> notes = e.notes;
    for (size_t p = 0; p < 12; ++p) {   // sin la mitad de lo que suena siempre
        double mean = 0;
        for (const auto& c : notes) mean += c[p] / double(notes.size());
        for (auto& c : notes) c[p] -= 0.5 * mean;
    }
    const Spans chords(notes, e.noteStep), deep(e.bass, e.noteStep);
    // Si entre golpe y golpe no se sostiene ninguna nota (una batería sola), lo que parecen acordes es ruido: ahí mandan los golpes.
    std::vector<double> held;
    for (const auto& c : e.notes) held.push_back(std::accumulate(c.begin(), c.end(), 0.0));
    std::sort(held.begin(), held.end());
    const double trust = std::clamp((held[held.size() / 2] / (held[held.size() * 9 / 10] + 1e-9) - 0.05) / 0.15, 0.0, 1.0);
    const auto turn = [&](const Spans& s, double t, double k) {   // cuánto cambia: los k segundos de antes contra los de después
        const auto a = s(t - 0.96 * k, t - 0.04 * k), b = s(t + 0.04 * k, t + 0.96 * k);
        double ab = 0, aa = 0, bb = 0;
        for (size_t i = 0; i < a.size(); ++i) ab += a[i] * b[i], aa += a[i] * a[i], bb += b[i] * b[i];
        return 1 - ab / (std::sqrt(aa * bb) + 1e-9);
    };
    const auto hit = [&](const std::vector<double>& v, double t) {
        double m = 0;
        for (long i = std::lround(t / e.step), k = i - 3; k <= i + 3; ++k) m = std::max(m, v[size_t(std::clamp(k, 0L, long(v.size()) - 1))]);
        return m;
    };
    std::array<std::vector<double>, kClues> clue;
    for (const double t : at) {
        const double say[kClues] = {turn(chords, t, beat), turn(chords, t, 2 * beat), turn(chords, t, 4 * beat), turn(deep, t, beat), turn(deep, t, 2 * beat), hit(e.low, t), hit(e.snare, t), hit(e.hits, t)};
        for (size_t c = 0; c < kClues; ++c) clue[c].push_back(say[c]);
    }
    std::vector<std::array<double, kClues>> mean(n);
    for (size_t c = 0; c < kClues; ++c) {   // en desviaciones de lo normal en esta canción, y sin que mande un momento suelto
        std::vector<double>& v = clue[c];
        std::vector<double> s = v;
        std::sort(s.begin(), s.end());
        const double pos = 0.97 * double(s.size() - 1), top = s[size_t(pos)] + (pos - std::floor(pos)) * (s[std::min(s.size() - 1, size_t(pos) + 1)] - s[size_t(pos)]);
        double all = 0, var = 0;
        for (double& x : v) x = std::min(x, top), all += x / double(v.size());
        for (const double x : v) var += (x - all) * (x - all) / double(v.size());
        for (size_t i = 0; i < n; ++i) {
            double sum = 0;
            for (size_t b = 0; b < bars; ++b) sum += (v[b * n + i] - all) / (std::sqrt(var) + 1e-9);
            mean[i][c] = std::clamp((c <= Bass2 ? trust : 1.0) * sum / double(bars), -kMost[c], kMost[c]);
        }
    }
    std::vector<int> starts(n, 0);
    for (const int k : partsOf(e, at, beat)) ++starts[size_t(k) % n];
    double best = near, top = -1e9;
    for (size_t i = 0; i < n; ++i) {
        const double t = std::remainder(at[i], bar);
        if (std::fabs(t) > kReach * beat) continue;
        double s = kPart * std::min(starts[i], 5) - kFar * std::fabs(t) / beat;
        for (size_t c = 0; c < kClues; ++c) s += kWeight[c] * mean[i][c];
        for (size_t b = 1; b < size_t(beats); ++b) s += kOtherBeats / (beats - 1) * mean[(i + 4 * b) % n][Hit];
        if (s > top) top = s, best = t;
    }
    return best;
}

Pulse pulseOf(const Ear& e, double asked, int beats, double within, One one) {
    Pulse p;
    if (e.hits.size() < 800 || asked <= 0) return p;   // menos de unos cuatro segundos
    const auto score = [&](double b) {
        return std::abs(component(e.hits, b / 60, e.step)) + std::abs(component(e.hits, 2 * b / 60, e.step)) + 1.5 * std::abs(component(e.hits, 4 * b / 60, e.step));
    };
    std::vector<double> all;
    double best = asked, top = -1, h = asked * 0.0005;
    for (double b = asked * (1 - within); b <= asked * (1 + within); b += h) {
        all.push_back(score(b));
        if (all.back() > top) top = all.back(), best = b;
    }
    for (int k = 0; k < 8; ++k, h *= 0.5) {
        const double l = score(best - h), m = score(best), r = score(best + h), d = l - 2 * m + r;
        if (d < 0) best += std::clamp(0.5 * h * (l - r) / d, -h, h);
    }
    std::nth_element(all.begin(), all.begin() + long(all.size() / 2), all.end());
    p.clear = top / (all[all.size() / 2] + 1e-9);

    // La fase de las semicorcheas en ventanas de seis segundos. En una entrada con solo la melodia casi no hay golpes y la fase baila 10 o 20 ms: ahi no se mira. Con las ventanas
    // donde manda la base se afina el tempo (0,05 % de error son 50 ms al final de una cancion de minuto y medio) y se mide lo que de verdad se adelanta o se atrasa.
    const size_t win = size_t(6 / e.step), hop = size_t(1 / e.step);
    for (int pass = 0; pass < 3; ++pass) {
        const double six = 15 / best;
        std::vector<std::array<double, 3>> w;   // segundo, retraso en ms, fuerza
        double loud = 0;
        for (size_t i = 0; i + win <= e.hits.size(); i += hop) {
            const auto c = component(e.hits, 1 / six, e.step, i, win, true);
            w.push_back({(double(i) + double(win) / 2) * e.step, -std::arg(c) * six / (2 * kPi) * 1000, std::abs(c)});
            loud = std::max(loud, w.back()[2]);
        }
        std::erase_if(w, [&](const auto& x) { return x[2] < 0.4 * loud; });
        if (w.size() < 3) break;
        for (size_t i = 1; i < w.size(); ++i) w[i][1] -= six * 1000 * std::round((w[i][1] - w[i - 1][1]) / (six * 1000));
        double sw = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
        for (const auto& [t, late, f] : w) sw += f, sx += f * t, sy += f * late, sxx += f * t * t, sxy += f * t * late;
        const double den = sw * sxx - sx * sx, slope = den > 1e-9 ? (sw * sxy - sx * sy) / den : 0, base = (sy - slope * sx) / sw;
        if (pass < 2) {
            best = std::clamp(best / (1 + slope / 1000), asked * (1 - within), asked * (1 + within));
            continue;
        }
        double lo = 1e9, hi = -1e9;
        for (const auto& [t, late, f] : w) lo = std::min(lo, late - base - slope * t), hi = std::max(hi, late - base - slope * t);
        p.driftMs = hi - lo;
        p.beat = double(w.size()) * double(hop) / double(std::max<size_t>(1, e.hits.size() - win + hop));
    }
    p.bpm = best;
    const double beat = 60 / best, six = beat / 4;

    // La rejilla y el tiempo.
    double grid = -std::arg(component(e.hits, 4 / beat, e.step)) / (2 * kPi) * six;
    if (grid < 0) grid += six;
    double in = 0, sum = 1e-9;
    for (size_t i = 0; i < e.hits.size(); ++i) {
        sum += e.hits[i];
        if (std::fabs(std::remainder(double(i) * e.step - grid, six)) < 0.02) in += e.hits[i];
    }
    const double chance = 0.04 / six;
    p.onGrid = std::clamp((in / sum - chance) / (1 - chance), 0.0, 1.0);
    const auto marks = [&](double t) { return 1.4 * strongest(e.low, t, beat, e.step, e.seconds) + strongest(e.hits, t, beat, e.step, e.seconds); };
    double beat0 = grid, s0 = -1;
    for (int q = 0; q < 4; ++q)
        if (const double t = grid + q * six, s = marks(t); s > s0) s0 = s, beat0 = t;
    beat0 = std::fmod(beat0, beat);
    p.ok = p.clear > 5 && p.onGrid > 0.6;
    if (one != One::Search) {
        p.one = one == One::Base ? std::remainder(grid, six) : firstBar(e, grid, beat, beats);
        p.oneSure = 2;
        return p;
    }

    // El uno: donde los acordes se parten mas limpios, cambian mas y hay mas grave.
    const double bar = beats * beat;
    std::vector<std::array<double, 3>> q(static_cast<size_t>(beats));
    for (int k = 0; k < beats; ++k) {
        const double t0 = beat0 + k * beat;
        double clean = 0, moves = 0;
        int n = 0, m = 0;
        for (double t = t0; t + bar <= e.seconds; t += bar, ++n) clean += chordOf(e, t, t + bar).first;
        for (double t = t0; t < e.seconds - 0.3; t += bar) {
            if (t < 0.8 * beat) continue;
            const auto a = sumOf(e.notes, t - 0.8 * beat, t, e.noteStep), b = sumOf(e.notes, t + e.noteStep, t + e.noteStep + 0.8 * beat, e.noteStep);
            moves += 1 - std::inner_product(a.begin(), a.end(), b.begin(), 0.0) / (norm(a) * norm(b) + 1e-9), ++m;
        }
        q[size_t(k)] = {clean / std::max(1, n), moves / std::max(1, m), strongest(e.low, t0, bar, e.step, e.seconds)};
    }
    std::vector<double> total(size_t(beats), 0.0);
    constexpr double kWeight[3] = {0.8, 1.0, 0.5};
    for (size_t f = 0; f < 3; ++f) {
        double mean = 0, var = 0;
        for (const auto& x : q) mean += x[f] / beats;
        for (const auto& x : q) var += (x[f] - mean) * (x[f] - mean) / beats;
        for (size_t k = 0; k < q.size(); ++k) total[k] += kWeight[f] * (q[k][f] - mean) / (std::sqrt(var) + 1e-6);
    }
    p.one = beat0 + double(std::max_element(total.begin(), total.end()) - total.begin()) * beat;
    if (p.one > 0.85 * bar) p.one -= bar;   // cae justo antes de empezar
    std::sort(total.begin(), total.end(), std::greater<>());
    p.oneSure = total.size() > 1 ? total[0] - total[1] : 0;
    return p;
}

// El espectro cada 'hop' muestras, solo de 'lo' a 'hi'.
std::vector<std::vector<float>> magnitudes(const std::vector<float>& x, int size, int hop, int lo, int hi) {
    const dsp::Fft fft(size);
    const std::vector<float> w = hann(size);
    std::vector<std::vector<float>> m;
    std::vector<cf> z(static_cast<size_t>(size));
    for (int64_t at = -size / 2; at + size / 2 < int64_t(x.size()); at += hop) {
        for (int i = 0; i < size; ++i) {
            const int64_t k = at + i;
            z[size_t(i)] = k >= 0 && k < int64_t(x.size()) ? x[size_t(k)] * w[size_t(i)] : 0.0f;
        }
        fft.forward(z.data());
        std::vector<float> row(static_cast<size_t>(hi - lo));
        for (int k = lo; k < hi; ++k) row[size_t(k - lo)] = std::abs(z[size_t(k)]);
        m.push_back(std::move(row));
    }
    return m;
}

// Un momento sin los golpes. Una nota es una raya a lo largo del tiempo y un golpe, a lo ancho de las frecuencias: la mediana en cada dirección los separa.
std::vector<double> heldOnly(const std::vector<std::vector<float>>& m, int t, int along, int across) {
    const int n = int(m.size()), wide = int(m[size_t(t)].size());
    std::vector<float> v(size_t(2 * std::max(along, across) + 1));
    const auto middle = [&](int count) {
        std::nth_element(v.begin(), v.begin() + count / 2, v.begin() + count);
        return double(v[size_t(count / 2)]);
    };
    std::vector<double> out(static_cast<size_t>(wide));
    for (int k = 0; k < wide; ++k) {
        int c = 0;
        for (int j = std::max(0, t - along); j <= std::min(n - 1, t + along); ++j) v[size_t(c++)] = m[size_t(j)][size_t(k)];
        const double held = middle(c);
        c = 0;
        for (int j = std::max(0, k - across); j <= std::min(wide - 1, k + across); ++j) v[size_t(c++)] = m[size_t(t)][size_t(j)];
        const double hit = middle(c);
        out[size_t(k)] = double(m[size_t(t)][size_t(k)]) * held * held / (held * held + hit * hit + 1e-20);
    }
    return out;
}

// La mediana de esos compases, sin contar los callados; -1 si no queda ninguno.
double middleOf(const std::vector<double>& bars, int from, int count) {
    std::vector<double> v;
    for (int i = std::max(0, from); i < std::min(int(bars.size()), from + count); ++i)
        if (bars[size_t(i)] >= 0) v.push_back(bars[size_t(i)]);
    if (v.empty()) return -1;
    std::nth_element(v.begin(), v.begin() + long(v.size() / 2), v.end());
    return v[v.size() / 2];
}

}  // namespace

Pulse pulse(const AudioBuffer& a, double asked, int beatsPerBar, One one, double within) { return pulseOf(listen(a), asked, beatsPerBar, within, one); }

double movement(const AudioBuffer& a, double bpm, int beats, double one) {
    if (bpm <= 0 || a.frames < a.sampleRate || a.channels.empty()) return 0;
    const int sr = a.sampleRate, size = 8192, hop = 1024;
    std::vector<float> x(size_t(a.frames), 0.0f);
    for (const auto& ch : a.channels)
        for (size_t i = 0; i < x.size() && i < ch.size(); ++i) x[i] += ch[i] / float(a.channels.size());
    const int lo = std::max(2, int(300.0 * size / sr)), hi = std::min(size / 2 - 2, int(4200.0 * size / sr)), wide = hi - lo;
    std::vector<int> tone(size_t(std::max(0, wide)), 0);
    for (int k = 0; k < wide; ++k) tone[size_t(k)] = (int(std::lround(69 + 12 * std::log2(double(k + lo) * sr / size / 440.0))) % 12 + 12) % 12;
    const auto m = magnitudes(x, size, hop, lo, hi);
    const int n = int(m.size());
    std::vector<std::array<double, 12>> notes(static_cast<size_t>(n));
    std::vector<double> level(size_t(n), 0.0);
    for (int t = 0; t < n; ++t) {
        const std::vector<double> e = heldOnly(m, t, 4, 8);
        for (int k = 0; k < wide; ++k) notes[size_t(t)][size_t(tone[size_t(k)])] += e[size_t(k)] * e[size_t(k)];
        double sum = 0;
        for (double& p : notes[size_t(t)]) sum += p, p = std::sqrt(p);
        level[size_t(t)] = std::sqrt(sum);
        if (sum > 0)
            for (double& p : notes[size_t(t)]) p /= level[size_t(t)];
    }
    if (n < 4) return 0;
    std::vector<double> sorted = level;
    std::nth_element(sorted.begin(), sorted.begin() + n * 95 / 100, sorted.end());
    const double floor = 0.05 * sorted[size_t(n * 95 / 100)], half = 30 / bpm, step = double(hop) / sr;
    double sum = 0;
    int pairs = 0;
    std::array<double, 12> last{};
    bool was = false;
    for (int i = 0; one + (i + 1) * half <= double(a.frames) / sr; ++i) {
        std::array<double, 12> now{};
        int c = 0;
        for (int t = std::max(0, int(std::ceil((one + i * half + 0.02) / step))); t < n && t * step < one + (i + 1) * half - 0.02; ++t)
            if (level[size_t(t)] > floor) {
                ++c;
                for (size_t p = 0; p < 12; ++p) now[p] += notes[size_t(t)][p];
            }
        const bool is = c >= 2;
        if (is && was && i % (2 * beats)) sum += 1 - std::inner_product(now.begin(), now.end(), last.begin(), 0.0) / (norm(now) * norm(last) + 1e-9), ++pairs;
        last = now, was = is;
    }
    return pairs ? sum / pairs : 0;
}

std::vector<double> tuneByBar(const AudioBuffer& a, double bpm, int beats, double one) {
    std::vector<double> out;
    if (bpm <= 0 || a.channels.empty() || a.sampleRate <= 0) return out;
    const int sr = a.sampleRate, size = 16384, hop = 2048;
    const int kLow = 55, kTune = 72, kTop = 108;   // sol3, do5 y do8
    std::vector<float> x(size_t(a.frames), 0.0f);
    for (const auto& ch : a.channels)
        for (size_t i = 0; i < x.size() && i < ch.size(); ++i) x[i] += ch[i] / float(a.channels.size());
    const int lo = std::max(2, int(188.0 * size / sr)), hi = std::min(size / 2 - 2, int(4200.0 * size / sr)), wide = hi - lo;
    std::vector<int> tone(static_cast<size_t>(wide));
    for (int k = 0; k < wide; ++k) tone[size_t(k)] = int(std::lround(69 + 12 * std::log2(double(k + lo) * sr / size / 440.0)));
    const auto m = magnitudes(x, size, hop, lo, hi);
    const int n = int(m.size());
    std::vector<std::vector<double>> notes(static_cast<size_t>(n));
    for (int t = 0; t < n; ++t) {
        std::vector<double> p(size_t(kTop), 0.0);
        const std::vector<double> e = heldOnly(m, t, 4, 8);
        for (int k = 0; k < wide; ++k)
            if (const int q = tone[size_t(k)]; q >= kLow && q < kTop) p[size_t(q)] += e[size_t(k)] * e[size_t(k)];
        for (double& v : p) v = std::sqrt(v);
        notes[size_t(t)] = std::move(p);
    }
    const double half = 30 / bpm, step = double(hop) / sr, bar = 2 * beats * half, seconds = double(a.frames) / sr;
    std::vector<double> all;
    for (int b = 0; one + (b + 0.9) * bar <= seconds; ++b) {
        std::vector<std::vector<double>> v;
        for (int i = 0; i < 2 * beats; ++i) {
            const double from = one + b * bar + i * half;
            std::vector<double> now(size_t(kTop), 0.0);
            int c = 0;
            for (int t = std::max(0, int(std::ceil((from + 0.02) / step))); t < n && t * step < from + half - 0.02; ++t, ++c)
                for (int q = kLow; q < kTop; ++q) now[size_t(q)] += notes[size_t(t)][size_t(q)];
            if (!c) continue;
            for (double& y : now) y /= c;
            v.push_back(std::move(now));
        }
        double total = 0, moves = 0;
        for (int q = kLow; q < kTop && !v.empty(); ++q) {
            double mean = 0;
            for (const auto& y : v) mean += y[size_t(q)] / double(v.size()), total += y[size_t(q)] * y[size_t(q)];
            for (const auto& y : v) moves += q >= kTune ? (y[size_t(q)] - mean) * (y[size_t(q)] - mean) : 0;
        }
        all.push_back(total);
        out.push_back(total > 0 ? moves / total : -1);
    }
    if (all.empty()) return out;
    std::vector<double> sorted = all;
    std::nth_element(sorted.begin(), sorted.begin() + long(sorted.size() * 3 / 4), sorted.end());
    for (size_t b = 0; b < out.size(); ++b)
        if (all[b] < 0.02 * sorted[sorted.size() * 3 / 4]) out[b] = -1;
    return out;
}

std::shared_ptr<AudioBuffer> square(const AudioBuffer& a, const Pulse& p, double bpm, int beatsPerBar, int bars, double tail, const std::function<bool(float)>& progress) {
    std::shared_ptr<AudioBuffer> x;
    const double ratio = p.bpm / bpm;
    if (std::fabs(ratio - 1) * double(a.frames) / a.sampleRate > 0.002) {   // menos de 2 ms al final no se oye: no se toca
        ClipStretch s;
        s.ratio = ratio;
        if (std::fabs(ratio - 1) < 0.003) s.mode = 2;   // tan poco se corrige como una cinta: el tono se mueve menos de 5 centesimas y no se toca nada mas
        x = stretch::renderClip(a, s, progress);
        if (!x) return nullptr;
    } else x = std::make_shared<AudioBuffer>(a);
    const int64_t cut = std::llround(p.one * ratio * x->sampleRate);
    int64_t frames = x->frames - cut;
    if (bars > 0) frames = std::min(frames, int64_t(std::llround((bars * beatsPerBar * 60.0 / bpm + tail) * x->sampleRate)));
    const int64_t fade = x->sampleRate / 250;
    for (auto& ch : x->channels) {
        std::vector<float> y(size_t(frames), 0.0f);
        for (int64_t i = 0; i < frames; ++i)
            if (const int64_t k = i + cut; k >= 0 && k < int64_t(ch.size())) y[size_t(i)] = ch[size_t(k)] * (i < fade ? float(i) / float(fade) : 1.0f);
        ch = std::move(y);
    }
    x->frames = frames;
    return x;
}

namespace {

analysis::MixKey keyOf(const AudioBuffer& a, double bpm, double one) {
    std::vector<float> mono(size_t(a.frames), 0.0f);
    for (const auto& ch : a.channels)
        for (size_t i = 0; i < mono.size() && i < ch.size(); ++i) mono[i] += ch[i] / float(a.channels.size());
    analysis::TempoResult tempo;
    tempo.ok = true, tempo.bpm = tempo.bpmRaw = bpm, tempo.firstDownbeat = one, tempo.confidence = 1;
    return analysis::detectMixKey(mono.data(), a.frames, a.sampleRate, &tempo);
}

}  // namespace

FreeVerdict judgeFree(const AudioBuffer& a, double bpm, int key, bool minor, int beats, One one, const Asked& asked) {
    FreeVerdict v;
    const Ear e = listen(a);
    v.pulse = pulseOf(e, bpm, beats, 0.08, one);
    v.highsDb = e.highsDb;
    if (v.pulse.bpm <= 0) return v;
    const double bar = beats * 60 / v.pulse.bpm, from = std::max(0.0, v.pulse.one);
    for (double t = from; t + 0.9 * bar <= e.seconds; t += bar) v.chords.push_back(chordOf(e, t, t + bar).second);

    if (key >= 0) {
        constexpr int kMajor[] = {0, 2, 4, 5, 7, 9, 11}, kMinor[] = {0, 2, 3, 5, 7, 8, 10};
        const auto c = sumOf(e.notes, 0, e.seconds, e.noteStep);
        const double all = std::accumulate(c.begin(), c.end(), 1e-9);
        const auto in = [&](int k) {
            double s = 0;
            for (int i = 0; i < 7; ++i) s += c[size_t(((k + (minor ? kMinor : kMajor)[i]) % 12 + 12) % 12)];
            return s / all;
        };
        v.inKey = in(key);
        if (!asked.chords.empty() && !v.chords.empty()) {
            // Un bucle viene en dos vueltas; en una cancion, lo que pasa del ultimo compas es la cola.
            const size_t bars = asked.chords.size(), n = v.chords.size() + 1 < 2 * bars ? std::min(v.chords.size(), bars) : v.chords.size();
            int hits = 0;
            for (size_t i = 0; i < n; ++i) hits += std::find(asked.chords[i % bars].begin(), asked.chords[i % bars].end(), v.chords[i]) != asked.chords[i % bars].end();
            v.follows = double(hits) / double(n);
        }
        // Lo que suena, con el detector de siempre. El recuento de arriba se confunde con el ruido y los glides del 808: en un trap en su tono daba «otro».
        if (const analysis::MixKey k = keyOf(a, v.pulse.bpm, from); k.ok) {
            v.heard = k.key, v.heardMinor = k.minor, v.heardSure = double(k.confidence);
            const int relative = (key + (minor ? 3 : 9)) % 12;
            v.asAsked = k.confidence < 0.5f || (k.key == key && k.minor == minor) || (k.key == relative && k.minor != minor) || v.follows >= 0.4;
            if (!v.asAsked && asked.mix) {   // ¿y en la de SURGE, que esta en el suyo, que se oye?
                const analysis::MixKey own = keyOf(*asked.mix, bpm, 0);
                v.asAsked = own.ok && own.key == k.key && own.minor == k.minor;
            }
        }
        double best = v.inKey + 0.03;   // solo se mueve si gana de verdad, y si el detector tampoco la oye en su sitio
        for (const int s : {-1, 1, -2, 2})
            if (const double x = in(key - s); x > best && !v.asAsked) best = x, v.shift = s;
    }
    // ¿Hay melodía? La red puede quedarse en la batería, el bajo y los acordes, clavada al tempo y al tono: así salieron las primeras canciones enteras. Se compara con la de SURGE, que
    // la lleva. Medido con 45 piezas: las que no la tienen dan 0,35 o menos en 'tune', y las que sí, 0,50 o más. El movimiento de SURGE se mira hasta 0,13: quien lleva un
    // arpegio de semicorcheas no obliga a la red a llevarlo.
    if (asked.melody && asked.mix) {
        v.moves = movement(a, v.pulse.bpm, beats, from) / std::max(0.01, std::min(movement(*asked.mix, bpm, beats), 0.13));
        const auto mine = tuneByBar(a, v.pulse.bpm, beats, from), own = tuneByBar(*asked.mix, bpm, beats);
        const auto against = [&](int first, int bars) {
            const double x = middleOf(mine, first, bars), y = middleOf(own, first, bars);
            return y < 0.04 ? -1 : std::max(0.0, x) / y;   // en un house, lo de SURGE va por debajo
        };
        v.tune = against(0, int(own.size()));
        for (const auto& [first, bars] : asked.hooks)
            if (const double x = against(first, bars); x >= 0 && v.tune >= 0) v.tune = std::min(v.tune, x);
        // Una guitarra que canta grave da poco en 'tune', pero se mueve tanto como la de SURGE: esa vale.
        v.flat = v.moves < 0.6 || (v.tune >= 0 && v.tune < 0.4 && v.moves < 0.9);
    }
    // Callada: fuera de la entrada y del final.
    std::vector<double> sorted = e.level;
    std::nth_element(sorted.begin(), sorted.begin() + long(sorted.size() * 9 / 10), sorted.end());
    const double loud = sorted[sorted.size() * 9 / 10];
    double run = 0;
    size_t last = e.level.size() - std::min(e.level.size(), size_t(2 / e.step));
    // A una cancion se le piden unos segundos de mas para que se apague: esa cola, y el ultimo compas, pueden ir callados.
    if (const size_t n = asked.chords.size(); n > 1 && v.chords.size() + 1 < 2 * n) last = std::min(last, size_t((from + double(n - 1) * bar) / e.step));
    for (size_t i = size_t(1 / e.step); i < last; ++i) {
        run = e.level[i] < loud - 35 ? run + e.step : 0;
        v.silence = std::max(v.silence, run);
    }
    // Lo que cambia de un compas al que va cuatro despues.
    std::vector<double> bars;
    for (double t = from; t + 0.9 * bar <= e.seconds; t += bar) {
        double s = 0;
        int n = 0;
        for (size_t i = size_t(t / e.step); i < std::min(e.level.size(), size_t((t + bar) / e.step)); ++i, ++n) s += std::pow(10.0, e.level[i] / 10);
        bars.push_back(10 * std::log10(s / std::max(1, n) + 1e-12));
    }
    if (bars.size() > 2) v.change = *std::max_element(bars.begin(), bars.end() - 1) - *std::min_element(bars.begin(), bars.end() - 1);

    const Pulse& p = v.pulse;
    const double off = std::fabs(p.bpm / bpm - 1);
    // Sin batería (un corrido con acordeón y metales) no se le oye el pulso. Pero si los acordes que se le dieron caen cada uno en su compás de principio a fin, va a tempo.
    const bool held = !p.ok && one == One::Base && v.follows >= 0.6 && v.chords.size() >= 6;
    v.usable = (held || (p.ok && p.driftMs < 15 && off < 0.06)) && v.silence < 2.5 && v.asAsked && !v.flat;
    double points = (held ? 35 : 30 * std::clamp((p.onGrid - 0.4) / 0.5, 0.0, 1.0) + 20 * std::clamp(1 - (p.driftMs - 3) / 15, 0.0, 1.0)) + (key < 0 ? 25 : !v.asAsked ? 0 : v.follows >= 0 ? 10 + 15 * v.follows : 15 + 10 * v.heardSure) +
                    15 * std::clamp((v.highsDb + 40) / 18, 0.0, 1.0) + 10 * std::clamp(p.oneSure / 2, 0.0, 1.0);
    points -= 300 * std::max(0.0, off - 0.02) + 10 * std::max(0.0, v.silence - 1) + (v.shift ? 6 : 0);
    if (v.moves >= 0) points -= 35 * std::clamp(1 - std::max(v.tune, 0.7 * v.moves) / 0.9, 0.0, 1.0);
    v.score = int(std::lround(std::clamp(points, 0.0, 100.0)));
    if (!p.ok && !held) v.notes.push_back("Sin tempo claro");
    else if (p.ok && p.driftMs >= 15) v.notes.push_back("El tempo no es constante");
    if (off >= 0.06) v.notes.push_back("Va a otro tempo");
    if (v.flat) v.notes.push_back("Casi sin melodía");
    if (v.silence >= 2.5) v.notes.push_back("Se calla a ratos");
    if (v.highsDb < -34) v.notes.push_back("Suena apagada");
    return v;
}

Harmony harmonyOf(const std::vector<std::string>& chords, const std::vector<int>& sectionBars) {
    std::vector<int> place;   // en que compas de su parte cae cada uno
    for (const int n : sectionBars)
        for (int i = 0; i < n; ++i) place.push_back(i);
    for (int i = 0; place.size() < chords.size(); ++i) place.push_back(i);
    Harmony best;
    for (const int size : {1, 2, 4, 8}) {
        std::vector<std::map<std::string, int>> votes(static_cast<size_t>(size));
        for (size_t i = 0; i < chords.size(); ++i) ++votes[size_t(place[i] % size)][chords[i]];
        Harmony h;
        int hits = 0;
        for (const auto& v : votes) {
            if (v.empty()) break;
            const auto top = std::max_element(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
            h.loop.push_back(top->first), hits += top->second;
        }
        if (h.loop.size() < size_t(size)) break;
        h.agree = double(hits) / double(std::max<size_t>(1, chords.size()));
        if (h.agree > best.agree + 0.12) best = h;   // un ciclo mas largo siempre acierta algo mas: tiene que valer la pena
    }
    return best;
}

}  // namespace surge::musicai
