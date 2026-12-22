#include "dsp/analysis/latency.h"

#include <algorithm>
#include <cmath>

namespace surge {

LatencyTestSignal makeLatencyTestSignal(int sampleRate, int bursts) {
    LatencyTestSignal t;
    t.sampleRate = sampleRate;
    t.burstLength = std::max(64, sampleRate / 100);  // ~10 ms
    t.maxLatency = int64_t(sampleRate) * 400 / 1000;
    const int64_t spacing = int64_t(sampleRate) / 2;
    const int64_t first = int64_t(sampleRate) / 10;
    bursts = std::max(1, bursts);
    const int64_t total = first + spacing * (bursts - 1) + t.burstLength;
    t.signal.allocate(1, total, sampleRate);
    float* s = t.signal.channels[0].data();
    uint32_t state = 0x9E3779B9u;
    for (int b = 0; b < bursts; ++b) {
        const int64_t st = first + spacing * b;
        t.burstStart.push_back(st);
        state ^= uint32_t(b + 1) * 0x85EBCA6Bu;  // ruido distinto en cada rafaga
        for (int i = 0; i < t.burstLength; ++i) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            const float u = float(state) / 4294967295.0f * 2.0f - 1.0f;
            const float w = 0.5f - 0.5f * std::cos(2.0f * 3.14159265f * float(i) / float(t.burstLength - 1));
            s[st + i] = u * w * 0.5f;  // pico <= -6 dBFS, RMS cerca de -18 dBFS
        }
    }
    return t;
}

std::vector<float> strongestChannel(const std::vector<float>& x, int channels) {
    const size_t ch = size_t(std::max(1, channels));
    const size_t n = x.size() / ch;
    std::vector<double> e(ch, 0.0);
    for (size_t i = 0; i < n; ++i)
        for (size_t c = 0; c < ch; ++c) e[c] += double(x[i * ch + c]) * x[i * ch + c];
    const size_t c = size_t(std::max_element(e.begin(), e.end()) - e.begin());
    std::vector<float> out(n);
    for (size_t i = 0; i < n; ++i) out[i] = x[i * ch + c];
    return out;
}

LatencyResult measureLatency(const LatencyTestSignal& test, const std::vector<float>& x) {
    LatencyResult r;
    r.burstsTotal = int(test.burstStart.size());
    const int len = test.burstLength;
    const float* sig = test.signal.channels.empty() ? nullptr : test.signal.channel(0);
    if (!sig || len <= 0) {
        r.message = "Señal de prueba vacía";
        return r;
    }
    constexpr double kMinCorr = 0.25;
    double worst = 1.0;
    int negatives = 0;
    for (int64_t st : test.burstStart) {
        double te = 0;
        for (int i = 0; i < len; ++i) te += double(sig[st + i]) * sig[st + i];
        const int64_t maxLag = std::min<int64_t>(test.maxLatency, int64_t(x.size()) - st - len);
        if (maxLag < 0 || te <= 0) continue;
        // Energia de la ventana de captura, deslizante.
        double we = 0;
        for (int i = 0; i < len; ++i) we += double(x[size_t(st + i)]) * x[size_t(st + i)];
        double best = 0;
        int64_t bestLag = -1;
        for (int64_t lag = 0; lag <= maxLag; ++lag) {
            if (lag > 0) {
                const double a = x[size_t(st + lag - 1)], b = x[size_t(st + lag + len - 1)];
                we += b * b - a * a;
            }
            if (we <= 1e-12) continue;
            double c = 0;
            const float* xp = x.data() + st + lag;
            const float* tp = sig + st;
            for (int i = 0; i < len; ++i) c += double(tp[i]) * xp[i];
            const double nc = c / std::sqrt(te * std::max(we, 1e-12));
            if (std::fabs(nc) > std::fabs(best)) {
                best = nc;
                bestLag = lag;
            }
        }
        if (bestLag < 0 || std::fabs(best) < kMinCorr) continue;
        r.perBurst.push_back(bestLag);
        worst = std::min(worst, std::fabs(best));
        if (best < 0) ++negatives;
    }
    r.burstsFound = int(r.perBurst.size());
    r.minCorrelation = r.burstsFound ? worst : 0.0;
    if (r.burstsFound == 0) {
        r.message = "No se detectó la señal en la entrada. Conecta la salida a la entrada (cable o "
                    "altavoz cerca del micrófono) y sube el nivel de entrada.";
        return r;
    }
    auto sorted = r.perBurst;
    std::sort(sorted.begin(), sorted.end());
    r.frames = sorted[sorted.size() / 2];
    r.spread = sorted.back() - sorted.front();
    r.ms = test.sampleRate > 0 ? 1000.0 * double(r.frames) / test.sampleRate : 0.0;
    r.inverted = negatives * 2 > r.burstsFound;
    if (r.burstsFound < r.burstsTotal) {
        r.message = "Solo se encontraron " + std::to_string(r.burstsFound) + " de " +
                    std::to_string(r.burstsTotal) + " ráfagas: medición no fiable. Repite con más nivel o menos ruido.";
        return r;
    }
    if (r.spread > 2) {
        r.message = "Las ráfagas dieron retardos distintos (diferencia de " + std::to_string(r.spread) +
                    " muestras): medición inestable. Repite la prueba.";
        return r;
    }
    r.valid = true;
    r.message = "Medida estable en " + std::to_string(r.burstsFound) + " rafagas.";
    return r;
}

}  // namespace surge
