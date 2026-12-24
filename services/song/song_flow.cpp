// El ritmo de la letra: en qué paso de la rejilla empieza cada sílaba.
//
// Se busca el mejor reparto entre todos los posibles (programación dinámica): acentos en los pulsos y en los acentos del
// género, átonas de paso, el final de la frase en un sitio fuerte, la velocidad que pide el género y, si la línea imita a
// otra, los mismos huecos que ella. El «groove» de cada melodía inclina la balanza hacia unos pasos u otros: así dos
// semillas dan ritmos distintos y las líneas de una misma melodía se parecen.
// Encima de una frase de la persona que la va a cantar (song_person.cpp) manda ella: cada sílaba donde a ella le cae una, los
// acentos de las palabras donde se apoya y los mismos huecos, y solo se aparta lo que haga falta para que se entienda.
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

// El mejor camino de n sílabas por los pasos lo..hi, con una separación de 'least' a 'most': la suma de lo que vale cada sitio, place(i, paso), y cada
// hueco, gap(i, de, a). Vacío si no caben.
template <class Place, class Gap>
std::vector<int> bestPath(int n, int lo, int hi, int least, int most, const Place& place, const Gap& gap, double* score) {
    const size_t N = size_t(n), W = size_t(hi - lo + 1);
    std::vector<double> best(N * W, -1e18);
    std::vector<int> from(N * W, -1);
    for (int g = lo; g <= hi; ++g) best[size_t(g - lo)] = place(0, g);
    for (int i = 1; i < n; ++i)
        for (int g = lo + i; g <= hi; ++g) {
            double top = -1e18;
            int arg = lo - 1;
            for (int d = least; d <= most && g - d >= lo; ++d) {
                const double v = best[size_t(i - 1) * W + size_t(g - d - lo)] + gap(i - 1, g - d, g);
                if (v > top) top = v, arg = g - d;
            }
            if (arg < lo) continue;
            best[size_t(i) * W + size_t(g - lo)] = top + place(i, g);
            from[size_t(i) * W + size_t(g - lo)] = arg;
        }
    double top = -1e17;
    int at = lo - 1;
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

}  // namespace

std::vector<int> placeSyllables(const RhythmIn& in, double* score) {
    const std::vector<Syllable>& syl = in.line->syllables;
    const int n = int(syl.size());
    const int lo = in.earliest, hi = in.latest, width = hi - lo + 1;
    if (n == 0 || width < (n - 1) * in.least + 1) return {};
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
        if (!s.wordEnd && d > in.together && !s.stretch) v -= 5.0;
        if (s.wordEnd && s.weight < 0.25f && !s.pause && i + 1 < n && d > 1.9 * in.pace) v -= 1.0;   // ni se deja colgando un «que»
        v += 0.30 * whim(in.groove.seed, 2, d);
        if (d % 2 == 1 && beat == 4 && in.pace > 1.7 && d != 3) v -= 0.25;     // las semicorcheas sueltas suenan nerviosas en lo lento
        return v;
    };

    std::vector<double> gaps(size_t(n) * size_t(maxGap + 1), 0.0);
    for (int i = 0; i + 1 < n; ++i)
        for (int d = 1; d <= maxGap; ++d) gaps[size_t(i) * size_t(maxGap + 1) + size_t(d)] = gap(i, d);
    return bestPath(n, lo, hi, in.least, maxGap, place, [&](int i, int a, int g) { return gaps[size_t(i) * size_t(maxGap + 1) + size_t(g - a)]; }, score);
}

std::vector<int> followPhrase(const RhythmIn& in, const PhraseSteps& her, double* score) {
    const std::vector<Syllable>& syl = in.line->syllables;
    const int n = int(syl.size()), lo = in.earliest, hi = in.latest, width = hi - lo + 1;
    if (n == 0 || width < (n - 1) * in.least + 1 || her.at.empty()) return {};
    // Lo que hace ella en cada paso, cuántas sílabas lleva dichas hasta ahí y cuánto le queda para la siguiente.
    const size_t W = size_t(width);
    std::vector<float> lean(W, 0.0f);
    std::vector<int> said(W + 1, 0), next(W, 0);
    int before = 0, last = her.at.back(), widest = 0;
    std::vector<int> gaps;
    bool wide = true;   // va a corcheas (o a negras, contada al doble): una semicorchea suelta no es suya
    for (const int g : her.at) wide = wide && (g - her.at[0]) % 2 == 0;
    for (size_t k = 0; k < her.at.size(); ++k) {
        const int g = her.at[k];
        if (k + 1 < her.at.size() && her.lean[k] >= 1 && her.lean[k + 1] >= 1) gaps.push_back(her.at[k + 1] - g), widest = std::max(widest, gaps.back());
        if (her.lean[k] >= 2) last = g;
        if (g < lo) before += her.lean[k] >= 1;
        else if (g <= hi) lean[size_t(g - lo)] = her.lean[k];
    }
    if (gaps.empty()) gaps.push_back(std::max(1, int(in.pace)));
    std::nth_element(gaps.begin(), gaps.begin() + long(gaps.size() / 2), gaps.end());
    const double pace = std::max(double(in.least), double(gaps[gaps.size() / 2]));
    for (size_t g = 0; g < W; ++g) said[g + 1] = said[g] + (lean[g] >= 1);
    for (int g = hi, k = 0; g >= lo; --g) next[size_t(g - lo)] = k, k = lean[size_t(g - lo)] >= 1 ? 1 : k ? k + 1 : 0;
    const int stressEnd = lastStress(*in.line), most = std::min(width, std::max({widest + 2, int(pace * 4), 8}));
    const auto wrap = [&](int g) { return ((g % in.perBar) + in.perBar) % in.perBar; };

    const auto place = [&](int i, int g) {
        const Syllable& s = syl[size_t(i)];
        const float h = lean[size_t(g - lo)], w = s.weight, m = h >= 2 ? std::max(her.strong, in.strong[wrap(g)]) : in.strong[wrap(g)];
        double v = h > 0 ? std::min(1.0f, h) : wide && (g - her.at[0]) % 2 ? -1.15 : -0.55;
        if (s.stress) v += 3.3 * w * (m - 0.46) + (m < 0.3f ? -1.2 * w : 0.0);   // que se entienda va antes que clavar el dibujo
        else if (w >= 0.25f) v += 0.9 * (m - 0.4);
        else if (h >= 2) v -= 0.45;                                        // donde se apoya pide un acento
        else if (h <= 0) v -= 1.3 * std::max(0.0f, m - 0.70f);
        v += 0.12 * whim(in.groove.seed, 1, g);
        if (i == stressEnd && g == last) v += 1.0;
        if (i == 0) v -= 0.4 * (before + said[size_t(g - lo)]) + 0.25 * std::abs(g - her.at[0]);   // entrar donde entra ella
        if (i == n - 1) v -= 0.05 * (said[W] - said[size_t(g - lo) + 1]);
        return v;
    };
    // De un paso a otro: sus huecos, sin saltarse sílabas suyas. Y aparte, lo que piden las palabras.
    const size_t K = size_t(most) + 1;
    std::vector<double> hers(W * K, 0.0), word(size_t(n) * K, 0.0);
    for (size_t a = 0; a < W; ++a)
        for (size_t d = 1; d < K && a + d < W; ++d) {
            const double x = std::log(double(d) / (lean[a] > 0 && next[a] > 0 ? double(next[a]) : pace));
            hers[a * K + d] = -0.5 * (said[a + d] - said[a + 1]) - 0.6 * x * x;
        }
    for (int i = 0; i + 1 < n; ++i)
        for (size_t d = 1; d < K; ++d) {
            const Syllable& s = syl[size_t(i)];
            double& v = word[size_t(i) * K + d];
            if (!s.wordEnd && !s.stretch && double(d) > 2.2 * pace) v -= 1.2;                              // no se parte una palabra...
            if (!s.wordEnd && !s.stretch && double(d) > in.together) v -= 5.0;                             // ...y menos con un silencio en medio
            if (s.wordEnd && s.weight < 0.25f && !s.pause && double(d) > 1.9 * pace) v -= 1.0;             // ni se deja colgando un «que»
            if (s.pause && double(d) < 1.6 * pace) v -= 0.6;                                               // la coma respira
            if (s.stretch && double(d) < 1.8 * pace) v -= 0.6;
        }
    return bestPath(n, lo, hi, in.least, most, place, [&](int i, int a, int g) { return hers[size_t(a - lo) * K + size_t(g - a)] + word[size_t(i) * K + size_t(g - a)]; }, score);
}

}  // namespace surge::song
