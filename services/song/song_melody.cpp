// La melodía: qué nota lleva cada sílaba.
//
// Otra búsqueda del mejor camino, ahora entre alturas. En los sitios fuertes y en las notas largas manda el acorde; entre
// ellos se camina por grados; un salto se compensa volviendo; el dibujo de la frase (arco, bajada, subida) tira de la línea
// y el final descansa o se queda en el aire. Si la frase imita a otra, se le parece mientras los acordes la dejen.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <set>

#include "services/song/song_internal.h"

namespace surge::song {

namespace {
int pc(int p) { return ((p % 12) + 12) % 12; }

float whim(uint32_t seed, int a, int b) {
    const uint32_t x = mixSeed(mixSeed(seed, uint32_t(a) * 131u + 11u), uint32_t(b) * 19u + 5u);
    return float(x % 20001u) / 10000.0f - 1.0f;
}

// De la pentatónica de su modo: en menor sobran la segunda y la sexta; en mayor, la cuarta y la séptima.
bool pentatonic(int pitch, int key, bool major) {
    const int d = pc(pitch - key);
    return major ? d == 0 || d == 2 || d == 4 || d == 7 || d == 9 : d == 0 || d == 3 || d == 5 || d == 7 || d == 10;
}
}  // namespace

int Harmony::loop() const {
    int n = 0;
    for (int t : ticks) n += t;
    return std::max(1, n);
}
int Harmony::indexAt(int tick) const {
    int t = ((tick % loop()) + loop()) % loop();
    for (size_t i = 0; i < ticks.size(); ++i) {
        if (t < ticks[i]) return int(i);
        t -= ticks[i];
    }
    return 0;
}
uint32_t Harmony::maskOver(int chord) const {
    uint32_t m = mask;
    for (int c : compose::chordPitchClasses(chords[size_t(chord)])) {
        const int p = pc(c);
        if ((mask >> p) & 1u) continue;
        // Nota prestada (la sensible del quinto grado...): entra ella y salen sus vecinas de medio tono.
        m |= 1u << p;
        for (int d : {1, 11}) {
            const int q = (p + d) % 12;
            if (!beat::chordHas(chords[size_t(chord)], q)) m &= ~(1u << q);
        }
    }
    return m;
}

float fitOf(const Chord& c, int pitch, bool major) {
    if (beat::chordHas(c, pitch)) return 1.0f;
    const int d = pc(pitch - c.root);
    const bool third = beat::chordHas(c, c.root + 4), minor = beat::chordHas(c, c.root + 3);
    if (minor) return d == 2 || d == 5 || d == 10 ? 0.5f : 0.0f;                   // novena, oncena y séptima
    if (third) return d == 2 || d == 9 || (d == 11 && major) ? 0.5f : 0.0f;        // novena, sexta y séptima mayor
    return d == 2 || d == 5 || d == 7 ? 0.5f : 0.0f;
}

std::vector<int> drawMelody(const std::vector<Slot>& slots, const Harmony& h, const Shape& s, const std::vector<int>& model, double* score) {
    const size_t n = slots.size();
    const int P = s.hi - s.lo + 1;
    if (n == 0 || P < 2) return {};
    const int begin = slots.front().start, end = slots.back().start;
    const auto height = [&](size_t i) {
        const double x = end > begin ? double(slots[i].start - begin) / double(end - begin) * 4.0 : 4.0;
        const size_t k = size_t(std::min(3.0, x));
        return double(s.center) + double(s.span) * (double(s.contour[k]) + (double(s.contour[k + 1]) - double(s.contour[k])) * (x - double(k)));
    };
    constexpr double kNo = -1e15;
    // ---- Lo que vale cada altura en cada sitio ----
    std::vector<double> unary(n * size_t(P), kNo);
    for (size_t i = 0; i < n; ++i) {
        const Slot& t = slots[i];
        const int ci = h.indexFor(t.start, t.length);
        const Chord& c = h.chords[size_t(ci)];
        const uint32_t mask = h.maskOver(ci);
        const double beats = double(t.length) / beat::kTicksPerBeat;
        const bool last = i + 1 == n;
        // Cuánto pide este sitio una nota del acorde.
        double need = 0.15 + 0.55 * std::max(0.0, double(t.strong) - 0.3) + 0.45 * std::min(1.2, beats) + (t.stress ? 0.15 : 0.0) + (last ? 0.3 : 0.0);
        if (s.spoken) need *= 0.35;
        const double target = height(i);
        for (int k = 0; k < P; ++k) {
            const int p = s.lo + k;
            if (!((mask >> pc(p)) & 1u)) continue;
            const float fit = fitOf(c, p, h.major);
            double v = fit > 0.9f ? 0.95 * need : fit > 0.1f ? -0.35 * need : -1.7 * need;
            if (!pentatonic(p, h.key, h.major) && fit < 0.9f) v -= double(s.penta);
            // De paso, sí; quieta y chocando con el acorde, no.
            if (fit < 0.1f) v -= (s.spoken ? 0.5 : 1.1) * std::clamp((double(t.length) * double(s.tick) - 0.20) / 0.15, 0.0, 1.0);
            const double off = std::fabs(p - target);
            v -= (s.spoken ? 0.16 : 0.13) * std::pow(off, 1.25);
            if (k == 0 || k == P - 1) v -= 0.30;                                      // los extremos, con cuentagotas
            else if (k == 1 || k == P - 2) v -= 0.10;
            if (last && !s.spoken) {
                const int d = pc(p - h.key);
                const bool tonic = d == 0, thirdDeg = d == (h.major ? 4 : 3), fifth = d == 7;
                if (s.cadence == Cadence::Closed) v += tonic ? (fit > 0.9f ? 1.5 : 0.4) : thirdDeg ? 0.55 : fifth ? 0.25 : -0.3;
                else v += tonic ? -0.8 : fifth ? 0.6 : thirdDeg ? 0.45 : d == 2 ? 0.45 : 0.2;
            }
            if (!model.empty() && model[i] >= 0) {
                const int e = std::abs(p - model[i]);
                v += double(s.keep) * (e == 0 ? 0.95 : -0.22 * std::min(e, 7));
            }
            v += 0.30 * double(whim(s.seed, int(i) + 1, p)) + 0.22 * double(whim(s.seed, 90, pc(p)));   // el gusto de esta melodía por unas notas
            unary[i * size_t(P) + size_t(k)] = v;
        }
    }
    // ---- Lo que vale cada paso ----
    const auto step = [&](size_t i, int iv) {      // de la nota i-1 a la i, iv semitonos
        const int a = std::abs(iv);
        const Slot& t = slots[i];
        double v;
        switch (a) {
            case 0: v = -0.10 + 0.75 * double(s.repeat); break;
            case 1:
            case 2: v = 0.52; break;
            case 3: v = 0.16 + 0.22 * double(s.leap); break;
            case 4: v = 0.02 + 0.22 * double(s.leap); break;
            case 5: v = -0.18 + 0.40 * double(s.leap); break;
            case 7: v = -0.40 + 0.45 * double(s.leap); break;
            case 8:
            case 9: v = -1.10 + 0.40 * double(s.leap); break;
            case 12: v = -1.25 + 0.60 * double(s.leap); break;
            case 6:
            case 10:
            case 11: v = -3.0; break;
            default: v = -5.0; break;
        }
        if (s.spoken && a > 4) v -= 1.0;
        if (a >= 5 && t.breath) v += 0.35;                       // tras un silencio se puede saltar
        if (a >= 5 && !slots[i - 1].wordEnd) v -= 0.25;          // dentro de una palabra, mejor cerca
        // El acento sube y lo átono cae: así habla el español.
        if (iv > 0) v += t.stress ? 0.16 : -0.14;
        if (iv < 0 && slots[i - 1].stress && !t.stress) v += 0.10;
        if (iv > 2 && !t.stress && t.strong < 0.5f) v -= 0.20;
        return v;
    };
    const auto turn = [&](int before, int now) {   // dos pasos seguidos
        double v = 0;
        const int a = std::abs(before), b = std::abs(now);
        if (a >= 5) {
            const bool back = (before > 0) != (now > 0) && now != 0;
            v += back && b <= 4 ? 0.40 : now == 0 ? 0.05 : back ? -0.2 : -0.9;
        }
        if (a >= 3 && b >= 3 && (before > 0) != (now > 0)) v -= 0.45;    // zigzag
        if (a == 0 && b == 0) v -= 0.65 * (1.0 - double(s.repeat));
        if (a > 0 && a <= 2 && before == -now) v -= 0.16;                // ir y volver a la vecina, una vez; no un trino
        if (a >= 3 && b >= 3 && a + b > 7 && (before > 0) == (now > 0)) v -= 0.7;
        return v;
    };
    std::vector<int> out(n);
    if (n == 1) {
        int best = 0;
        for (int k = 1; k < P; ++k)
            if (unary[size_t(k)] > unary[size_t(best)]) best = k;
        out[0] = s.lo + best;
        if (score) *score = unary[size_t(best)];
        return out;
    }
    const size_t PP = size_t(P) * size_t(P);
    std::vector<double> prev(PP, kNo), next(PP);
    std::vector<int16_t> from(n * PP, -1);
    for (int a = 0; a < P; ++a)
        for (int b = 0; b < P; ++b)
            if (unary[size_t(a)] > kNo && unary[size_t(P + b)] > kNo) prev[size_t(a * P + b)] = unary[size_t(a)] + unary[size_t(P + b)] + step(1, b - a);
    for (size_t i = 2; i < n; ++i) {
        std::fill(next.begin(), next.end(), kNo);
        for (int c = 0; c < P; ++c) {
            const double u = unary[i * size_t(P) + size_t(c)];
            if (u <= kNo) continue;
            for (int b = 0; b < P; ++b) {
                double top = kNo;
                int arg = -1;
                for (int a = 0; a < P; ++a) {
                    const double q = prev[size_t(a * P + b)];
                    if (q <= kNo) continue;
                    const double v = q + turn(b - a, c - b);
                    if (v > top) top = v, arg = a;
                }
                if (arg < 0) continue;
                next[size_t(b * P + c)] = top + u + step(i, c - b);
                from[i * PP + size_t(b * P + c)] = int16_t(arg);
            }
        }
        std::swap(prev, next);
    }
    size_t at = 0;
    for (size_t k = 1; k < PP; ++k)
        if (prev[k] > prev[at]) at = k;
    if (score) *score = prev[at] / double(n);
    int b = int(at) / P, c = int(at) % P;
    for (size_t i = n - 1; i >= 1; --i) {
        out[i] = s.lo + c;
        out[i - 1] = s.lo + b;
        if (i == 1) break;
        const int a = from[i * PP + size_t(b * P + c)];
        c = b;
        b = a;
    }
    return out;
}

double hookScore(const std::vector<Slot>& slots, const std::vector<int>& p, bool chorus, bool spoken) {
    const size_t n = p.size();
    if (n < 3) return 0;
    double v = 0;
    const int hi = *std::max_element(p.begin(), p.end()), lo = *std::min_element(p.begin(), p.end());
    const std::set<int> different(p.begin(), p.end());
    // Media frase en la misma nota aburre.
    int still = 1, longest = 1;
    for (size_t i = 1; i < n; ++i) longest = std::max(longest, still = p[i] == p[i - 1] ? still + 1 : 1);
    v -= 0.09 * std::max(0, longest - (chorus ? 3 : spoken ? 6 : 4));
    if (!spoken) {
        // Ni una sola nota ni un sube y baja sin sentido.
        const double range = hi - lo, want = chorus ? 9.0 : 7.0;
        v -= 0.045 * std::max(0.0, std::fabs(range - want) - 2.0);
        const size_t few = chorus ? (n >= 6 ? 4u : 3u) : n >= 8 ? 4u : 3u;
        if (different.size() < few) v -= (chorus ? 0.40 : 0.25) * double(few - different.size());
        // Un punto alto, no cinco.
        size_t peaks = 0;
        for (size_t i = 0; i < n; ++i)
            if (p[i] == hi && (i == 0 || p[i - 1] != hi)) ++peaks;
        v -= 0.10 * double(peaks > 1 ? peaks - 1 : 0);
        // El punto alto, en una acentuada.
        bool up = false;
        for (size_t i = 0; i < n; ++i) up = up || (p[i] == hi && slots[i].stress);
        if (!up) v -= 0.12;
        int turns = 0, dir = 0;
        for (size_t i = 1; i < n; ++i) {
            const int d = p[i] > p[i - 1] ? 1 : p[i] < p[i - 1] ? -1 : 0;
            if (d != 0 && dir != 0 && d != dir) ++turns;
            if (d != 0) dir = d;
        }
        v -= 0.07 * std::max(0.0, double(turns) - double(n) / 3.0);
        // Un salto reconocible le da identidad.
        int leaps = 0;
        for (size_t i = 1; i < n; ++i) leaps += std::abs(p[i] - p[i - 1]) >= 3 ? 1 : 0;
        if (leaps == 0) v -= 0.12;
        if (leaps > int(n) / 3) v -= 0.06 * (leaps - int(n) / 3);
    }
    // Ritmo con largas y cortas.
    std::set<int> gaps;
    int run = 0, before = 0;
    longest = 0;
    for (size_t i = 1; i < n; ++i) {
        const int d = slots[i].start - slots[i - 1].start;
        gaps.insert(d / 80);
        run = d == before ? run + 1 : 1;
        before = d;
        longest = std::max(longest, run);
    }
    if (gaps.size() < 2) v -= 0.30;
    v -= 0.05 * std::max(0, longest - (spoken ? 7 : 5));
    // Acentos en su sitio.
    double on = 0, all = 0;
    for (const Slot& s : slots)
        if (s.stress) {
            all += s.weight;
            if (s.strong >= kStrong) on += s.weight;
        }
    if (all > 0) v += 0.9 * (on / all - 0.8);
    return v;
}

}  // namespace surge::song
