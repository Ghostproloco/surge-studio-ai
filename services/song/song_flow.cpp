// El ritmo de la letra: en qué paso de la rejilla empieza cada sílaba.
//
// Se busca el mejor reparto entre todos los posibles (programación dinámica): acentos en los pulsos y en los acentos del
// género, átonas de paso, el final de la frase en un sitio fuerte, la velocidad que pide el género y, si la línea imita a
// otra, los mismos huecos que ella. El «groove» de cada melodía inclina la balanza hacia unos pasos u otros: así dos
// semillas dan ritmos distintos y las líneas de una misma melodía se parecen.
#include <algorithm>
#include <cmath>

#include "services/song/song_internal.h"

namespace surge::song {

int lastStress(const Line& l) {
    for (int i = int(l.syllables.size()) - 1; i >= 0; --i)
        if (l.syllables[size_t(i)].stress) return i;
    return int(l.syllables.size()) - 1;
}

namespace {

// Un número fijo entre -1 y 1 para cada semilla y casilla.
float whim(uint32_t seed, int a, int b) {
    const uint32_t x = mixSeed(mixSeed(seed, uint32_t(a) * 131u + 7u), uint32_t(b) * 17u + 3u);
    return float(x % 20001u) / 10000.0f - 1.0f;
}

}  // namespace

std::vector<int> placeSyllables(const RhythmIn& in, double* score) {
    const std::vector<Syllable>& syl = in.line->syllables;
    const int n = int(syl.size());
    const int lo = in.earliest, hi = in.latest, width = hi - lo + 1;
    if (n == 0 || width < n) return {};
    const int beat = in.perBeat;
    const int cycle = in.groove.echo ? in.perBar : 2 * in.perBar;   // cada cuánto se repite el dibujo
    const int stressEnd = lastStress(*in.line);
    const int maxGap = std::min(width, std::max(8, int(in.pace * 5)));
    std::vector<bool> inModel(size_t(width), false);
    if (in.model)
        for (int g : *in.model)
            if (g >= lo && g <= hi) inModel[size_t(g - lo)] = true;
    const auto wrap = [&](int g) { return ((g % in.perBar) + in.perBar) % in.perBar; };

    // Lo que gana la sílaba i empezando en el paso g.
    const auto place = [&](int i, int g) {
        const Syllable& s = syl[size_t(i)];
        const float m = in.strong[wrap(g)], w = s.weight;
        double v;
        if (s.stress) v = 3.4 * w * (m - 0.46) + (m < 0.3f ? -1.1 * w : 0.0);
        else if (w >= 0.25f) v = 0.9 * (m - 0.4);
        else v = -1.3 * std::max(0.0f, m - 0.70f) - (wrap(g) == 0 && i > 0 ? 0.7 : 0.0);
        // El carácter de esta melodía, que vuelve cada compás o cada dos.
        v += 0.42 * whim(in.groove.seed, 1, ((g % cycle) + cycle) % cycle);
        if (in.model) v += in.grip * (inModel[size_t(g - lo)] ? 0.75 : -0.35);
        if (i == stressEnd) {
            // El último acento, en un pulso; las líneas de una misma melodía riman en el mismo sitio.
            if (wrap(g) % beat == 0) v += 0.9;
            if (in.modelStress > -1000) v += in.grip * (g == in.modelStress ? 2.2 : -0.18 * std::min(6, std::abs(g - in.modelStress)));
        }
        if (i == 0) {
            v -= 0.10 * std::fabs(double(g - in.groove.start));
            if (g == in.groove.start) v += 0.5;
        }
        return v;
    };
    // Lo que gana que entre la sílaba i y la siguiente haya d pasos.
    const auto gap = [&](int i, int d) {
        const Syllable& s = syl[size_t(i)];
        double want = in.pace * in.groove.pace;
        if (s.stress) want *= 1.0 + 0.22 * double(in.groove.drag) + in.hold * double(s.weight);
        else if (s.weight < 0.25f) want *= 0.86;
        if (s.stretch) want *= 2.2;
        if (s.pause && i + 1 < n) want = std::max(want * 2.0, 3.0);          // la coma respira
        if (i == stressEnd && i + 1 < n) want *= 1.35;
        const double x = std::log(double(d) / want);
        double v = -in.steady * x * x;
        if (!s.wordEnd && d > 2.6 * in.pace && !s.stretch) v -= 0.7;           // no se parte una palabra
        if (s.wordEnd && s.weight < 0.25f && !s.pause && i + 1 < n && d > 1.9 * in.pace) v -= 1.0;   // ni se deja colgando un «que»
        v += 0.30 * whim(in.groove.seed, 2, d);
        if (d % 2 == 1 && beat == 4 && in.pace > 1.7 && d != 3) v -= 0.25;     // las semicorcheas sueltas suenan nerviosas en lo lento
        return v;
    };

    const size_t N = size_t(n), W = size_t(width);
    std::vector<double> best(N * W, -1e18);
    std::vector<int> from(N * W, -1);
    for (int g = lo; g <= hi; ++g) best[size_t(g - lo)] = place(0, g);
    for (int i = 1; i < n; ++i) {
        std::vector<double> gaps(size_t(maxGap) + 1, 0.0);
        for (int d = 1; d <= maxGap; ++d) gaps[size_t(d)] = gap(i - 1, d);
        for (int g = lo + i; g <= hi; ++g) {
            double top = -1e18;
            int arg = -1;
            for (int d = 1; d <= maxGap && g - d >= lo; ++d) {
                const double v = best[size_t(i - 1) * W + size_t(g - d - lo)] + gaps[size_t(d)];
                if (v > top) top = v, arg = g - d;
            }
            if (arg < lo) continue;
            best[size_t(i) * W + size_t(g - lo)] = top + place(i, g);
            from[size_t(i) * W + size_t(g - lo)] = arg;
        }
    }
    double top = -1e17;
    int at = -1;
    for (int g = lo; g <= hi; ++g) {
        const double v = best[(N - 1) * W + size_t(g - lo)];
        if (v > top) top = v, at = g;
    }
    if (at < lo) return {};
    if (score) *score = top / double(n);
    std::vector<int> out(N);
    for (int i = n - 1; i >= 0; --i) {
        out[size_t(i)] = at;
        at = i > 0 ? from[size_t(i) * W + size_t(at - lo)] : at;
    }
    return out;
}

}  // namespace surge::song
