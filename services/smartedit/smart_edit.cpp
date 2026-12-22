#include "services/smartedit/smart_edit.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <numeric>

#include "dsp/restore/restore.h"
#include "services/vocal/vocal_analysis.h"

namespace surge::smartedit {

namespace {

constexpr double kPi = 3.14159265358979323846;

double dbOf(double power) { return 10.0 * std::log10(power + 1e-20); }

double percentile(std::vector<double> v, double q) {
    if (v.empty()) return -200.0;
    const size_t k = std::min(v.size() - 1, static_cast<size_t>(q * double(v.size() - 1) + 0.5));
    std::nth_element(v.begin(), v.begin() + static_cast<long>(k), v.end());
    return v[k];
}

// RMS en dB de bloques de 'block' muestras.
std::vector<double> blockDb(const float* x, int64_t n, int64_t block) {
    const int64_t nb = (n + block - 1) / block;
    std::vector<double> out(static_cast<size_t>(std::max<int64_t>(0, nb)));
    for (int64_t b = 0; b < nb; ++b) {
        const int64_t a = b * block, e = std::min(n, a + block);
        double s = 0;
        for (int64_t i = a; i < e; ++i) s += double(x[i]) * x[i];
        out[static_cast<size_t>(b)] = dbOf(s / double(std::max<int64_t>(1, e - a)));
    }
    return out;
}

bool stopped(const std::atomic<bool>* c) { return c && c->load(); }

}  // namespace

std::vector<float> monoOf(const AudioBuffer& b, int64_t from, int64_t n) {
    std::vector<float> m(static_cast<size_t>(std::max<int64_t>(0, n)), 0.0f);
    const int ch = b.numChannels();
    if (ch == 0) return m;
    const float g = 1.0f / float(ch);
    for (int c = 0; c < ch; ++c) {
        const float* s = b.channel(c);
        for (int64_t i = 0; i < n; ++i) {
            const int64_t k = from + i;
            if (k >= 0 && k < b.frames) m[static_cast<size_t>(i)] += s[k] * g;
        }
    }
    return m;
}

// ---------------------------------------------------------------- Silencios

float autoSilenceThreshold(const float* x, int64_t n, int sr) {
    const auto db = blockDb(x, n, std::max(1, sr / 100));
    std::vector<double> live;
    for (double d : db)
        if (d > -140.0) live.push_back(d);  // sin contar el silencio digital
    if (live.empty()) return -60.0f;
    const double floor = percentile(live, 0.10), loud = percentile(live, 0.95);
    double thr = std::max(floor + 10.0, loud - 45.0);
    thr = std::min(thr, loud - 12.0);
    return float(std::clamp(thr, -80.0, -10.0));
}

std::vector<Range> soundRegions(const float* x, int64_t n, int sr, const SilenceOptions& o, float* used) {
    std::vector<Range> out;
    if (n <= 0 || sr <= 0) return out;
    const int64_t block = std::max(1, sr / 100);
    const float thr = o.thresholdDb < 0.0f ? o.thresholdDb : autoSilenceThreshold(x, n, sr);
    if (used) *used = thr;
    const auto db = blockDb(x, n, block);
    const size_t nb = db.size();
    std::vector<char> on(nb, 0);
    for (size_t k = 0; k < nb; ++k) on[k] = db[k] > thr ? 1 : 0;
    // Silencios cortos: se conservan (se rellenan).
    const auto minSil = static_cast<size_t>(std::max(1.0, o.minSilenceMs / 10.0));
    size_t k = 0;
    bool seenSound = false;
    while (k < nb) {
        if (on[k]) {
            seenSound = true;
            ++k;
            continue;
        }
        size_t e = k;
        while (e < nb && !on[e]) ++e;
        if (seenSound && e < nb && e - k < minSil) std::fill(on.begin() + long(k), on.begin() + long(e), 1);
        k = e;
    }
    // Trozos con sonido.
    const auto minSnd = static_cast<size_t>(std::max(1.0, o.minSoundMs / 10.0));
    std::vector<std::pair<size_t, size_t>> runs;
    for (k = 0; k < nb;) {
        if (!on[k]) {
            ++k;
            continue;
        }
        size_t e = k;
        while (e < nb && on[e]) ++e;
        if (e - k >= minSnd) runs.push_back({k, e});
        k = e;
    }
    const auto pre = static_cast<int64_t>(o.preMs * sr / 1000.0), post = static_cast<int64_t>(o.postMs * sr / 1000.0);
    for (auto& r : runs) {
        Range g{std::max<int64_t>(0, int64_t(r.first) * block - pre), std::min(n, int64_t(r.second) * block + post)};
        if (!out.empty() && g.start <= out.back().end)
            out.back().end = std::max(out.back().end, g.end);
        else
            out.push_back(g);
    }
    return out;
}

// ---------------------------------------------------------------- Respiraciones

std::vector<Range> breaths(const float* x, int64_t n, int sr, const std::atomic<bool>* cancel) {
    std::vector<Range> out;
    if (n <= 0) return out;
    AudioBuffer b;
    b.allocate(1, n, sr);
    std::copy(x, x + n, b.channels[0].begin());
    const auto rep = vocal::analyze(b, cancel);
    if (!rep.ok) return out;
    for (const auto& r : rep.breathAll)
        out.push_back({std::clamp<int64_t>(int64_t(std::llround(r.start * sr)), 0, n),
                       std::clamp<int64_t>(int64_t(std::llround(r.end * sr)), 0, n)});
    return out;
}

// ---------------------------------------------------------------- Transitorios

std::vector<int64_t> transients(const float* x, int64_t n, int sr, const TransientOptions& o) {
    std::vector<int64_t> out;
    const int64_t h = std::max(1, sr / 400);  // 2,5 ms
    if (n < 8 * h) return out;
    const int64_t nf = n / h;
    std::vector<double> e(static_cast<size_t>(nf));
    double peakDb = -200;
    for (int64_t k = 0; k < nf; ++k) {
        const int64_t a = k * h, b = std::min(n, a + 2 * h);
        double s = 0;
        for (int64_t i = a; i < b; ++i) s += double(x[i]) * x[i];
        e[size_t(k)] = dbOf(s / double(b - a));
        peakDb = std::max(peakDb, e[size_t(k)]);
    }
    const float sens = std::clamp(o.sensitivity, 0.0f, 1.0f);
    const double thr = 14.0 - 10.0 * sens;            // subida minima (dB)
    const double gate = peakDb - (30.0 + 25.0 * sens);  // golpes demasiado flojos no cuentan
    std::vector<double> s(static_cast<size_t>(nf), 0.0);
    for (int64_t k = 6; k < nf; ++k) {
        double before = 0;
        for (int64_t j = k - 6; j <= k - 3; ++j) before += std::pow(10.0, e[size_t(j)] / 10.0);
        s[size_t(k)] = e[size_t(k)] - dbOf(before / 4.0);
    }
    const auto minGap = static_cast<int64_t>(o.minGapMs * sr / 1000.0);
    int64_t last = std::numeric_limits<int64_t>::min() / 2;
    for (int64_t k = 6; k < nf; ++k) {
        if (s[size_t(k)] < thr || e[size_t(k)] < gate) continue;
        bool isMax = true;
        for (int64_t j = std::max<int64_t>(0, k - 4); j <= std::min(nf - 1, k + 4) && isMax; ++j)
            if (s[size_t(j)] > s[size_t(k)] || (s[size_t(j)] == s[size_t(k)] && j < k)) isMax = false;
        if (!isMax) continue;
        // Posicion fina: primer cruce del 25 % entre el nivel previo y el pico del golpe.
        const int64_t a = std::max<int64_t>(0, (k - 6) * h), b = std::min(n, (k + 6) * h);
        double pre = 0;
        for (int64_t i = std::max<int64_t>(0, a - 2 * h); i < a; ++i) pre = std::max(pre, double(std::fabs(x[i])));
        double pk = 0;
        for (int64_t i = a; i < b; ++i) pk = std::max(pk, double(std::fabs(x[i])));
        const double lim = pre + 0.25 * (pk - pre);
        int64_t pos = k * h;
        for (int64_t i = a; i < b; ++i)
            if (std::fabs(x[i]) > lim) {
                pos = i;
                break;
            }
        if (pos - last < minGap) continue;
        out.push_back(pos);
        last = pos;
    }
    return out;
}

// ---------------------------------------------------------------- Alinear

namespace {

struct Features {
    int hop = 480;
    int nfft = 1024;
    std::vector<std::vector<float>> f;  // por cuadro
    std::vector<double> energyDb;
};

Features features(const float* x, int64_t n, int sr) {
    Features F;
    F.hop = std::max(32, sr / 100);
    F.nfft = 1;
    while (F.nfft < 2 * F.hop) F.nfft <<= 1;
    const int nb = 20;
    const double lo = 100.0, hi = std::min(8000.0, sr * 0.45);
    std::vector<int> edge(nb + 1);
    for (int b = 0; b <= nb; ++b) {
        const double hz = lo * std::pow(hi / lo, double(b) / nb);
        edge[size_t(b)] = std::clamp(int(hz * F.nfft / sr), 1, F.nfft / 2);
    }
    for (int b = 1; b <= nb; ++b) edge[size_t(b)] = std::max(edge[size_t(b)], edge[size_t(b - 1)] + 1);
    std::vector<float> win(static_cast<size_t>(F.nfft));
    for (int i = 0; i < F.nfft; ++i) win[size_t(i)] = 0.5f - 0.5f * std::cos(2.0f * float(kPi) * i / F.nfft);
    const int64_t frames = n / F.hop + 1;
    std::vector<std::complex<float>> buf(static_cast<size_t>(F.nfft));
    std::vector<std::vector<float>> bands(static_cast<size_t>(frames), std::vector<float>(static_cast<size_t>(nb)));
    F.energyDb.resize(size_t(frames));
    for (int64_t k = 0; k < frames; ++k) {
        const int64_t a = k * F.hop;
        for (int i = 0; i < F.nfft; ++i) {
            const int64_t j = a + i;
            buf[size_t(i)] = {j < n ? x[j] * win[size_t(i)] : 0.0f, 0.0f};
        }
        restore::fft(buf.data(), F.nfft, false);
        double tot = 0;
        for (int b = 0; b < nb; ++b) {
            double s = 0;
            for (int i = edge[size_t(b)]; i < edge[size_t(b + 1)] && i <= F.nfft / 2; ++i) s += std::norm(buf[size_t(i)]);
            tot += s;
            bands[size_t(k)][size_t(b)] = float(dbOf(s / double(edge[size_t(b + 1)] - edge[size_t(b)])));
        }
        F.energyDb[size_t(k)] = dbOf(tot);
    }
    // Normalizacion por banda (media y desviacion): las diferencias de volumen y de EQ no cuentan.
    const int dim = nb + 1;
    F.f.assign(size_t(frames), std::vector<float>(size_t(dim)));
    for (int b = 0; b < dim; ++b) {
        auto val = [&](int64_t k) -> double {
            if (b < nb) return bands[size_t(k)][size_t(b)];
            // Subida de energia: marca los ataques (pesa como 3 bandas).
            return k > 0 ? F.energyDb[size_t(k)] - F.energyDb[size_t(k - 1)] : 0.0;
        };
        double m = 0, v = 0;
        for (int64_t k = 0; k < frames; ++k) m += val(k);
        m /= double(frames);
        for (int64_t k = 0; k < frames; ++k) v += (val(k) - m) * (val(k) - m);
        const double sd = std::sqrt(v / double(frames)) + 1e-6;
        const double w = b < nb ? 1.0 : std::sqrt(3.0);
        for (int64_t k = 0; k < frames; ++k) F.f[size_t(k)][size_t(b)] = float((val(k) - m) / sd * w);
    }
    return F;
}

// Camino DTW: para cada cuadro de la guia, la posicion (en cuadros, con decimales) del doble.
std::vector<double> warpPath(const Features& G, const Features& D, int band, const std::atomic<bool>* cancel) {
    const int64_t M = int64_t(G.f.size()), N = int64_t(D.f.size());
    const int W = std::max(1, band), BW = 2 * W + 1;
    const double inf = 1e30;
    std::vector<double> cost(static_cast<size_t>(M * BW), inf);
    std::vector<unsigned char> from(static_cast<size_t>(M * BW), 0);
    auto dist = [&](int64_t j, int64_t i) {
        double s = 0;
        const auto& a = G.f[size_t(j)];
        const auto& b = D.f[size_t(i)];
        for (size_t c = 0; c < a.size(); ++c) s += double(a[c] - b[c]) * (a[c] - b[c]);
        return std::sqrt(s);
    };
    const double pen = 0.7;  // un paso que no avanza en los dos cuesta mas: evita atascos sin motivo
    for (int64_t j = 0; j < M; ++j) {
        if ((j & 255) == 0 && stopped(cancel)) return {};
        for (int o = 0; o < BW; ++o) {
            const int64_t i = j + o - W;
            if (i < 0 || i >= N) continue;
            const double d = dist(j, i);
            double best = inf;
            unsigned char fr = 0;
            if (i == 0 && j == 0) {
                best = 0;
                fr = 3;
            }
            if (j > 0 && i > 0) {  // diagonal: (j-1, i-1) -> mismo o
                const double c = cost[size_t((j - 1) * BW + o)];
                if (c < best) best = c, fr = 0;
            }
            if (i > 0 && o > 0) {  // solo avanza el doble: (j, i-1) -> o-1
                const double c = cost[size_t(j * BW + o - 1)] + pen;
                if (c < best) best = c, fr = 1;
            }
            if (j > 0 && o + 1 < BW) {  // solo avanza la guia: (j-1, i) -> o+1
                const double c = cost[size_t((j - 1) * BW + o + 1)] + pen;
                if (c < best) best = c, fr = 2;
            }
            if (best < inf) {
                cost[size_t(j * BW + o)] = best + d;
                from[size_t(j * BW + o)] = fr;
            }
        }
    }
    // Final: la esquina (o el mejor punto de la ultima fila si la esquina no esta en la banda).
    int64_t j = M - 1;
    int o = int(std::clamp<int64_t>(N - 1 - j + W, 0, BW - 1));
    if (cost[size_t(j * BW + o)] >= inf) {
        double b = inf;
        for (int k = 0; k < BW; ++k)
            if (cost[size_t(j * BW + k)] < b) b = cost[size_t(j * BW + k)], o = k;
    }
    std::vector<double> sum(static_cast<size_t>(M), 0.0), cnt(static_cast<size_t>(M), 0.0);
    while (j >= 0) {
        const int64_t i = j + o - W;
        sum[size_t(j)] += double(i);
        cnt[size_t(j)] += 1.0;
        const unsigned char fr = from[size_t(j * BW + o)];
        if (fr == 3) break;
        if (fr == 0) --j;
        else if (fr == 1) --o;
        else --j, ++o;
    }
    std::vector<double> path(static_cast<size_t>(M));
    for (int64_t k = 0; k < M; ++k) path[size_t(k)] = cnt[size_t(k)] > 0 ? sum[size_t(k)] / cnt[size_t(k)] : double(k);
    return path;
}

// Suaviza (media de +-3 cuadros) y limita la pendiente a 0,25..4.
void smoothPath(std::vector<double>& p) {
    const size_t M = p.size();
    if (M < 3) return;
    std::vector<double> s(M);
    for (size_t k = 0; k < M; ++k) {
        const size_t a = k >= 3 ? k - 3 : 0, b = std::min(M - 1, k + 3);
        double t = 0;  // se suaviza el desfase (no la posicion), asi los bordes no se mueven
        for (size_t j = a; j <= b; ++j) t += p[j] - double(j);
        s[k] = double(k) + t / double(b - a + 1);
    }
    for (size_t k = 1; k < M; ++k) s[k] = std::clamp(s[k], s[k - 1] + 0.25, s[k - 1] + 4.0);
    p.swap(s);
}

// Cuadros con sonido en la guia (para medir solo donde se canta).
std::vector<char> activeFrames(const Features& G) {
    std::vector<double> v(G.energyDb.begin(), G.energyDb.end());
    const double loud = percentile(v, 0.95);
    std::vector<char> on(v.size(), 0);
    for (size_t k = 0; k < v.size(); ++k) on[k] = v[k] > loud - 30.0 ? 1 : 0;
    return on;
}

}  // namespace

bool measureOffset(const float* guide, const float* dub, int64_t n, int sr, double maxShiftMs, double& meanMs,
                   double& maxMs) {
    meanMs = maxMs = 0;
    if (n < sr / 10) return false;
    const auto G = features(guide, n, sr), D = features(dub, n, sr);
    auto path = warpPath(G, D, int(maxShiftMs / 10.0 + 0.5), nullptr);
    if (path.empty()) return false;
    smoothPath(path);
    const auto on = activeFrames(G);
    double s = 0;
    int c = 0;
    for (size_t k = 0; k < path.size(); ++k) {
        if (!on[k]) continue;
        const double d = std::fabs(path[k] - double(k)) * 1000.0 * G.hop / sr;
        s += d;
        maxMs = std::max(maxMs, d);
        ++c;
    }
    meanMs = c ? s / c : 0.0;
    return c > 0;
}

AlignResult align(const float* guide, int64_t n, const AudioBuffer& dub, const AlignOptions& o,
                  const std::atomic<bool>* cancel, std::atomic<double>* progress) {
    AlignResult r;
    const int sr = dub.sampleRate;
    if (n < sr / 5 || dub.frames <= 0 || dub.numChannels() == 0) {
        r.error = "El audio es demasiado corto para alinearlo (mínimo 0,2 s)";
        return r;
    }
    auto prog = [&](double v) {
        if (progress) progress->store(v);
    };
    const auto dm = monoOf(dub, 0, n);
    const auto G = features(guide, n, sr);
    prog(0.15);
    const auto D = features(dm.data(), n, sr);
    prog(0.3);
    if (stopped(cancel)) return r;
    auto path = warpPath(G, D, int(o.maxShiftMs / 10.0 + 0.5), cancel);
    if (path.empty()) return r;
    smoothPath(path);
    prog(0.5);
    {
        const auto on = activeFrames(G);
        double s = 0;
        int c = 0;
        for (size_t k = 0; k < path.size(); ++k) {
            if (!on[k]) continue;
            const double d = std::fabs(path[k] - double(k)) * 1000.0 * G.hop / sr;
            s += d;
            r.beforeMaxMs = std::max(r.beforeMaxMs, d);
            ++c;
        }
        r.beforeMs = c ? s / c : 0.0;
    }
    const float st = std::clamp(o.strength, 0.0f, 1.0f);
    // Posicion del doble para una muestra de la guia.
    auto dubPos = [&](double t) {
        const double fk = t / G.hop;
        const auto M = int64_t(path.size());
        const int64_t k0 = std::clamp<int64_t>(int64_t(std::floor(fk)), 0, M - 1), k1 = std::min(M - 1, k0 + 1);
        const double fr = std::clamp(fk - double(k0), 0.0, 1.0);
        const double shift = ((path[size_t(k0)] - double(k0)) * (1 - fr) + (path[size_t(k1)] - double(k1)) * fr) * G.hop;
        return t + st * shift;
    };
    // WSOLA: granos de 20 ms con salto de 10 ms (Hann al 50 %, suma 1).
    const int Hs = std::max(16, sr / 100), L = 2 * Hs, tol = std::max(4, sr / 200);
    std::vector<float> win(static_cast<size_t>(L));
    for (int i = 0; i < L; ++i) win[size_t(i)] = 0.5f - 0.5f * std::cos(2.0f * float(kPi) * i / L);
    const int ch = dub.numChannels();
    auto out = std::make_shared<AudioBuffer>();
    out->allocate(ch, n, sr);
    auto at = [&](int64_t i) -> float { return i >= 0 && i < n ? dm[size_t(i)] : 0.0f; };
    int64_t prev = std::numeric_limits<int64_t>::min();
    const int64_t grains = n / Hs + 2;
    for (int64_t g = 0; g < grains; ++g) {
        if ((g & 127) == 0) {
            if (stopped(cancel)) return r;
            prog(0.5 + 0.45 * double(g) / double(grains));
        }
        const int64_t os = g * Hs - Hs;  // inicio del grano en la salida
        const int64_t want = int64_t(std::llround(dubPos(double(os + Hs)))) - Hs;
        int64_t pick = want;
        if (prev != std::numeric_limits<int64_t>::min()) {
            const int64_t nat = prev + Hs;  // lo que seguiria sin cambiar nada
            // Se compara la mitad que se solapa con el grano anterior (su continuacion natural).
            auto score = [&](int64_t c) {
                double sab = 0, saa = 0, sbb = 0;
                for (int i = 0; i < Hs; i += 2) {
                    const double a = at(c + i), b = at(nat + i);
                    sab += a * b;
                    saa += a * a;
                    sbb += b * b;
                }
                return sab / std::sqrt(saa * sbb + 1e-12);
            };
            double best = -2;
            int64_t bc = want;
            for (int64_t d = -tol; d <= tol; d += 4) {
                const double sc = score(want + d);
                if (sc > best) best = sc, bc = want + d;
            }
            for (int64_t d = -3; d <= 3; ++d) {
                const double sc = score(bc + d);
                if (sc > best) best = sc, pick = bc + d;
            }
            if (best <= -2) pick = want;
            // Sin cambio de camino, la continuacion exacta (reconstruccion perfecta).
            if (std::llabs(nat - want) <= tol && score(nat) >= best - 1e-9) pick = nat;
        }
        prev = pick;
        for (int c = 0; c < ch; ++c) {
            const float* s = dub.channel(c);
            float* y = out->channels[size_t(c)].data();
            for (int i = 0; i < L; ++i) {
                const int64_t oi = os + i, si = pick + i;
                if (oi < 0 || oi >= n || si < 0 || si >= dub.frames) continue;
                y[oi] += s[si] * win[size_t(i)];
            }
        }
    }
    prog(0.97);
    // Medida despues, con el mismo metodo.
    const auto om = monoOf(*out, 0, n);
    double mx = 0;
    measureOffset(guide, om.data(), n, sr, o.maxShiftMs, r.afterMs, mx);
    r.audio = out;
    r.ok = true;
    prog(1.0);
    return r;
}

// ---------------------------------------------------------------- Proyecto

namespace {

void fadeEdges(Clip& c, int64_t fadeIn, int64_t fadeOut) {
    if (fadeIn >= 0) c.fadeIn = std::min(std::max(c.fadeIn, fadeIn), c.length / 2);
    if (fadeOut >= 0) c.fadeOut = std::min(std::max(c.fadeOut, fadeOut), c.length / 2);
}

}  // namespace

std::vector<std::string> keepRegions(Project& p, const std::string& clipId, const std::vector<Range>& keep,
                                     int64_t fade) {
    std::vector<std::string> ids;
    Track* owner = nullptr;
    Clip* c0 = p.findClip(clipId, &owner);
    if (!c0 || c0->midi || keep.empty()) return ids;
    const Clip orig = *c0;
    std::vector<Clip> parts;
    for (const Range& r : keep) {
        const int64_t a = std::clamp<int64_t>(r.start, 0, orig.length), b = std::clamp<int64_t>(r.end, 0, orig.length);
        if (b - a < 1) continue;
        Clip k = orig;
        k.id = parts.empty() ? orig.id : newId();
        k.start = orig.start + a;
        k.offset = orig.offset + a;
        k.length = b - a;
        // Fundidos: los del original en sus bordes; los nuevos en los cortes.
        k.fadeIn = a == 0 ? std::min(orig.fadeIn, k.length) : 0;
        k.fadeOut = b == orig.length ? std::min(orig.fadeOut, k.length) : 0;
        fadeEdges(k, a == 0 ? -1 : fade, b == orig.length ? -1 : fade);
        parts.push_back(k);
    }
    if (parts.empty()) return ids;
    auto& v = owner->clips;
    v.erase(std::remove_if(v.begin(), v.end(), [&](const Clip& x) { return x.id == orig.id; }), v.end());
    for (auto& k : parts) {
        ids.push_back(k.id);
        v.push_back(k);
    }
    std::sort(v.begin(), v.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
    return ids;
}

int attenuateRanges(Project& p, const std::string& clipId, const std::vector<Range>& ranges, float db, bool remove,
                    int64_t fade) {
    Clip* c0 = p.findClip(clipId);
    if (!c0 || c0->midi) return 0;
    const int64_t len = c0->length, start = c0->start;
    // Rangos dentro del clip, ordenados y sin solapes.
    std::vector<Range> rs;
    for (Range r : ranges) {
        r.start = std::clamp<int64_t>(r.start, 0, len);
        r.end = std::clamp<int64_t>(r.end, 0, len);
        if (r.length() > 0) rs.push_back(r);
    }
    std::sort(rs.begin(), rs.end(), [](const Range& a, const Range& b) { return a.start < b.start; });
    std::vector<Range> m;
    for (auto& r : rs) {
        if (!m.empty() && r.start <= m.back().end) m.back().end = std::max(m.back().end, r.end);
        else m.push_back(r);
    }
    if (m.empty()) return 0;
    // Se divide en cada borde y se tocan los trozos de dentro.
    std::vector<int64_t> cuts;
    for (auto& r : m) {
        if (r.start > 0) cuts.push_back(r.start);
        if (r.end < len) cuts.push_back(r.end);
    }
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
    std::vector<std::string> pieces{clipId};
    std::string cur = clipId;
    for (int64_t cpos : cuts) {
        const std::string rid = edit::splitClip(p, cur, start + cpos);
        if (rid.empty()) continue;
        pieces.push_back(rid);
        cur = rid;
    }
    int touched = 0;
    for (const std::string& id : pieces) {
        Clip* c = p.findClip(id);
        if (!c) continue;
        const int64_t a = c->start - start, b = a + c->length;
        bool inside = false;
        for (auto& r : m)
            if (a >= r.start && b <= r.end) inside = true;
        if (!inside) continue;
        ++touched;
        if (remove) {
            edit::removeClip(p, id);
            continue;
        }
        c->gainDb = std::max(-60.0f, c->gainDb + db);
        fadeEdges(*c, fade, fade);
    }
    return touched;
}

std::vector<std::string> splitAt(Project& p, const std::string& clipId, const std::vector<int64_t>& positions,
                                 int64_t pre, int64_t fade) {
    std::vector<std::string> ids;
    Clip* c0 = p.findClip(clipId);
    if (!c0 || c0->midi) return ids;
    const int64_t start = c0->start, len = c0->length;
    std::vector<int64_t> cuts;
    for (int64_t q : positions) {
        const int64_t c = q - pre;
        if (c > 0 && c < len) cuts.push_back(c);
    }
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
    ids.push_back(clipId);
    std::string cur = clipId;
    for (int64_t c : cuts) {
        const std::string rid = edit::splitClip(p, cur, start + c);
        if (rid.empty()) continue;
        if (Clip* l = p.findClip(cur)) fadeEdges(*l, -1, std::min(fade, pre));
        if (Clip* r = p.findClip(rid)) fadeEdges(*r, std::min(fade, pre), -1);
        ids.push_back(rid);
        cur = rid;
    }
    return ids;
}

int quantizeSlices(Project& p, const std::vector<std::string>& ids, int64_t pre, double grid, float strength,
                   const std::function<int64_t(const std::string&)>& mediaFrames, int64_t fade) {
    if (grid <= 1.0) return 0;
    const float st = std::clamp(strength, 0.0f, 1.0f);
    std::vector<Clip*> cs;
    for (const auto& id : ids)
        if (Clip* c = p.findClip(id)) cs.push_back(c);
    int moved = 0;
    std::sort(cs.begin(), cs.end(), [](const Clip* a, const Clip* b) { return a->start < b->start; });
    // Con una rejilla mas gruesa que los golpes, varios caen en la misma linea: solo se mueve el mas cercano a
    // ella y los demas se quedan donde estaban. Ningun trozo pasa por encima de otro.
    const size_t n = cs.size();
    std::vector<double> t(n), g(n);
    for (size_t i = 0; i < n; ++i) {
        t[i] = double(cs[i]->start + pre);
        g[i] = std::round(t[i] / grid) * grid;
    }
    std::vector<int64_t> want(n);
    for (size_t i = 0; i < n; ++i) {
        bool winner = true;
        for (size_t j = 0; j < n && winner; ++j)
            if (j != i && g[j] == g[i] && (std::fabs(g[j] - t[j]) < std::fabs(g[i] - t[i]) ||
                                           (std::fabs(g[j] - t[j]) == std::fabs(g[i] - t[i]) && j < i)))
                winner = false;
        want[i] = winner ? std::max<int64_t>(0, cs[i]->start + static_cast<int64_t>(std::llround(st * (g[i] - t[i]))))
                         : cs[i]->start;
    }
    const int64_t minLen = std::max<int64_t>(pre * 2, 1);
    int64_t prev = std::numeric_limits<int64_t>::min() / 2;
    for (size_t i = 0; i < n; ++i) {
        int64_t w = want[i];
        const int64_t next = i + 1 < n ? std::min(want[i + 1], cs[i + 1]->start) : std::numeric_limits<int64_t>::max() / 2;
        if (w < prev + minLen || w > next - minLen) w = cs[i]->start;  // no cruza a sus vecinos
        if (w != cs[i]->start) {
            cs[i]->start = w;
            ++moved;
        }
        prev = cs[i]->start;
    }
    std::sort(cs.begin(), cs.end(), [](const Clip* a, const Clip* b) { return a->start < b->start; });
    for (size_t i = 0; i + 1 < cs.size(); ++i) {
        Clip* a = cs[i];
        const Clip* b = cs[i + 1];
        if (a->end() > b->start) {
            a->length = std::max<int64_t>(1, b->start - a->start);
        } else if (a->end() < b->start) {
            const int64_t room = mediaFrames ? mediaFrames(a->mediaId) - (a->offset + a->length) : 0;
            a->length += std::max<int64_t>(0, std::min(room, b->start - a->end()));
        }
        a->fadeOut = std::min(std::max<int64_t>(fade, 0), a->length / 2);
        a->fadeIn = std::min(a->fadeIn, a->length / 2);
    }
    for (auto& t : p.tracks)
        std::sort(t.clips.begin(), t.clips.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
    return moved;
}

}  // namespace surge::smartedit
