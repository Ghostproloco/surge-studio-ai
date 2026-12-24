// El ritmo de la persona que canta: sus frases, contadas al tempo de esta canción, y lo lejos que queda una canción de ellas.
//
// De cada frase solo se sabe en qué paso del compás cae cada sílaba y en cuáles se apoya. Una contada a 92 y puesta tal cual a 140 saldría mucho más deprisa de lo
// que ella canta: se cuenta con los pasos al doble (o a la mitad), que es como la contaría un músico.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>

#include "services/song/song_internal.h"

namespace surge::song {

namespace {

constexpr int kBeat = beat::kTicksPerBeat;
int under(int t, int length) { return ((t % length) + length) % length; }   // el sitio dentro del compás, o del pulso
using Phrase = voice::SingerHabits::Phrase;

// La frase con los pasos al doble ('octave' 1), como están (0) o a la mitad (-1). Si a dos sílabas no les da tiempo o se juntan, sobra una; si son muchas, o el
// dibujo se pierde al cuadrarlo, false.
bool counted(const Phrase& p, int octave, double bpm, int num, OwnPhrase& x) {
    x = {};
    const double unit = double(kBeat) / p.grid * std::exp2(octave), least = kShortest * bpm / 60.0 * kBeat;
    x.step = p.grid == 3 ? kBeat / 3 : kBeat / 4;
    size_t lost = 0;
    for (size_t i = 0; i < p.at.size(); ++i) {
        const double at = p.at[i] * unit;
        const int t = int(std::lround(at / x.step)) * x.step;
        const float lean = std::binary_search(p.on.begin(), p.on.end(), int(i)) ? 2.0f : 1.0f;
        lost += std::fabs(t - at) > 1;
        if (!x.at.empty() && t - x.at.back() < least) {
            ++lost;
            if (lean > x.lean.back() && (x.at.size() < 2 || t - x.at[x.at.size() - 2] >= least)) x.at.back() = t, x.lean.back() = lean;   // se queda la que pisa
            continue;
        }
        x.at.push_back(t), x.lean.push_back(lean);
    }
    if (4 * lost > p.at.size() || x.at.size() < 3) return false;
    x.say = p.say == 0 ? Delivery::Sung : p.say == 1 ? Delivery::Melodic : Delivery::Spoken;
    x.end = std::max(x.at.back() + x.step, int(std::lround(p.end * unit)));
    x.beat = int(kBeat * std::exp2(octave)), x.bar = x.beat * p.num;
    x.next = int(std::lround(p.bars * x.bar));
    x.takes = x.next > 0 ? x.next : x.bar / 2 * ((x.end - x.at[0] + x.beat / 2 + x.bar / 2 - 1) / (x.bar / 2));
    x.haste = std::log2(bpm / p.bpm) - octave;
    x.one = p.one && p.num == num;   // en otro compás, su uno no es el de aquí
    if (!x.one) {
        const int first = int(std::floor(double(x.at[0]) / x.beat)) * x.beat;
        for (int& t : x.at) t -= first;
        x.end -= first;
    }
    return true;
}

}  // namespace

OwnFlow ownFlow(const voice::SingerHabits::Flow& f, double bpm, int num) {
    OwnFlow o;
    std::array<double, 3> all{}, three{};
    for (const Phrase& p : f.lines) {
        const int near = int(std::lround(std::log2(bpm / p.bpm)));
        OwnPhrase x;
        if (!counted(p, near, bpm, num, x) && !counted(p, near + 1, bpm, num, x)) continue;   // si así no hay tiempo de decirla, más despacio
        ++all[size_t(p.say)], three[size_t(p.say)] += p.grid == 3;
        o.lines.push_back(std::move(x));
    }
    o.weight = double(o.lines.size()) / (double(o.lines.size()) + 6.0);
    // Dónde se apoya se mide peor que dónde cae cada sílaba: vale tanto como lo que se repita de una frase a otra.
    std::array<double, 12> inside{};
    double leans = 0, bits = 0;
    for (const OwnPhrase& p : o.lines)
        for (size_t i = 0; i < p.at.size(); ++i)
            if (p.lean[i] >= 2) ++leans, ++inside[size_t(under(p.at[i], p.beat) * 12 / p.beat)];
    for (const double v : inside)
        if (v > 0) bits -= v / leans * std::log2(v / leans);
    o.lean = float(0.55 + 0.4 * std::clamp((2.0 - bits) / 0.4, 0.0, 1.0));
    for (size_t i = 0; i < 3; ++i) o.triplet[i] = (three[i] + 4 * f.triplet) / (all[i] + 4);
    return o;
}

double spanFor(const OwnFlow& own, Delivery d, double n) {
    // Pesan más las que se parecen en largo: una frase corta y una larga no llevan el mismo descanso detrás. Y la de en medio, no la media: quien unas veces va deprisa
    // y otras muy despacio no va nunca a medias.
    std::vector<std::pair<double, double>> v;   // lo que ocupa cada sílaba, y lo que pesa
    double all = 0;
    for (const OwnPhrase& p : own.lines) {
        const double m = double(p.at.size()), w = (p.say == d ? 1.0 : 0.3) * std::exp(-2 * p.haste * p.haste) * (1e-3 + std::exp(-0.5 * std::pow(std::log2(m / n) / 0.35, 2)));
        v.push_back({p.takes / m, w}), all += w;
    }
    std::sort(v.begin(), v.end());
    double sum = 0;
    for (const auto& [each, w] : v)
        if ((sum += w) >= 0.5 * all) return n * each;
    return 0;
}

FlowDef leaning(FlowDef f, const OwnFlow& own, int bar) {
    if (!own.known()) return f;
    // Lo que se apoya de más (o de menos) en cada semicorchea suya del compás o, si no se sabe cuál es el uno, del pulso. Quien se apoya en cualquier sitio no mueve nada.
    std::array<double, 16> at{};
    std::array<double, 4> inside{};
    std::map<int, int> beats;
    double ones = 0, all = 0;
    for (const OwnPhrase& p : own.lines) {
        if (p.step != kBeat / 4) continue;
        ++beats[p.beat];
        for (size_t i = 0; i < p.at.size(); ++i) {
            if (p.lean[i] < 2) continue;
            ++all, ++inside[size_t(under(p.at[i], p.beat) * 4 / p.beat)];
            if (p.one) ++ones, ++at[size_t(under(p.at[i], p.bar) * 4 / p.beat)];
        }
    }
    if (all < 1) return f;
    const int beat = std::max_element(beats.begin(), beats.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first, step = beat / 4, hers = bar / kBeat * beat;
    const auto more = [](double n, double whole, double places) { return std::clamp(std::log2((n + 1) / (whole + places) * places), -1.0, 1.0); };
    const double known = ones / (ones + 30.0);
    for (int g = 0; g < bar / (kBeat / 4); ++g) {
        const int t = g * (kBeat / 4);
        if (t % step) continue;   // entre dos semicorcheas suyas, lo que diga el género
        double lift = 0, times = 0;
        for (int k = 0; k < std::max(1, hers / bar); ++k, ++times) {   // si cuenta al doble, su compás son dos de aquí
            const int here = under(t + k * bar, hers);
            lift += known * more(at[size_t(here / step)], ones, 4.0 * bar / kBeat) + (1 - known) * more(inside[size_t(here % beat / step)], all, 4);
        }
        float& s = f.strong[size_t(g)];
        s = float(std::clamp(double(s) + 0.6 * own.weight * lift / times, 0.02, 1.0));
    }
    return f;
}

FlowGap flowGap(const Song& s, const voice::SingerHabits::Flow& f) {
    FlowGap out;
    const OwnFlow own = ownFlow(f, s.bpm, s.num);
    if (!s.ok || s.parts.empty() || !own.known()) return out;
    const Stage st(s);
    constexpr int kBin = kBeat / 12;   // cabe lo mismo una semicorchea que un tresillo
    using Bins = std::map<int, double>;
    struct Side {
        Bins bar, pulse, leanBar, leanPulse, gaps, first, start;
        double lines = 0, three = 0;
        // 'w': cuánto cuenta. 'one': se sabe el sitio dentro del compás; si no, solo dentro del pulso.
        void add(double w, const std::vector<int>& at, const std::vector<bool>& lean, int bar_, bool one, bool triplet) {
            for (size_t i = 0; i < at.size(); ++i) {
                pulse[under(at[i], kBeat) / kBin] += w;
                if (lean[i]) leanPulse[under(at[i], kBeat) / kBin] += w;
                if (one) bar[under(at[i], bar_) / kBin] += w;
                if (one && lean[i]) leanBar[under(at[i], bar_) / kBin] += w;
                if (i > 0) gaps[std::min((at[i] - at[i - 1]) / kBin, 3 * kBeat / kBin)] += w;
            }
            first[under(at[0], kBeat) / kBin] += w;
            if (one) start[at[0]] += w;
            lines += w, three += triplet ? w : 0;
        }
    };
    const auto total = [](const Bins& a) {
        double x = 0;
        for (const auto& [k, v] : a) x += v;
        return x;
    };
    const auto apart = [&](const Bins& a, const Bins& b) {   // de dos repartos, la parte que no comparten
        const double x = total(a), y = total(b);
        if (x <= 0 || y <= 0) return x == y ? 0.0 : 1.0;
        double both = 0;
        for (const auto& [k, v] : a)
            if (const auto it = b.find(k); it != b.end()) both += std::min(v / x, it->second / y);
        return 1.0 - both;
    };
    const auto shift = [&](const Bins& a, const Bins& b) {   // lo que hay que mover, de media, unas entradas para tener las otras
        const double x = total(a), y = total(b);
        std::map<int, double> steps;
        for (const auto& [k, v] : a) steps[k] += v / x;
        for (const auto& [k, v] : b) steps[k] -= v / y;
        double sum = 0, over = 0;
        int before = 0;
        for (const auto& [k, v] : steps) sum += std::fabs(over) * (k - before), over += v, before = k;
        return sum;
    };
    double weight = 0;
    for (const Delivery say : {Delivery::Sung, Delivery::Melodic, Delivery::Spoken}) {
        Side hers, here;
        std::vector<double> sizes;
        for (const SungLine& l : s.parts[0].lines) {
            if (l.empty() || l.delivery != say) continue;
            std::vector<int> at;
            std::vector<bool> lean;
            const int step = l.triplet ? kBeat / 3 : kBeat / 4;
            for (size_t i = 0; i < l.notes.size(); ++i)   // el balanceo no cuenta: es de la música
                if (!l.notes[i].empty()) at.push_back(int(std::floor(double(l.notes[i][0].start - l.from) / step + 0.5)) * step), lean.push_back(l.line.syllables[i].stress);
            here.add(1, at, lean, st.bar, true, l.triplet);
            sizes.push_back(std::log2(double(at.size())));
        }
        if (sizes.empty()) continue;
        const bool some = std::count_if(own.lines.begin(), own.lines.end(), [&](const OwnPhrase& p) { return p.say == say; }) >= 4;
        for (const OwnPhrase& p : own.lines) {
            if (some && p.say != say) continue;
            std::vector<bool> lean;
            for (const float v : p.lean) lean.push_back(v >= 2);
            double w = 0.02;   // un verso de cuatro sílabas y uno de quince no los dice igual: cuentan más las de largo parecido a los de esta letra
            for (const double n : sizes) w += std::exp(-0.5 * std::pow((std::log2(double(p.at.size())) - n) / 0.35, 2)) / double(sizes.size());
            hers.add(w, p.at, lean, st.bar, p.one, p.step != kBeat / 4);
        }
        // Las entradas se cuentan en pulsos suyos: a la canción que va el doble de deprisa se le mide lo mismo.
        std::map<int, int> beats;
        for (const OwnPhrase& p : own.lines) ++beats[p.beat];
        const double pulse = std::max_element(beats.begin(), beats.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first;
        const double w = double(sizes.size()), known = total(hers.start) >= 0.4 * hers.lines ? 0.5 : 0.0;
        weight += w;
        out.places += w * (known * apart(hers.bar, here.bar) + (1 - known) * apart(hers.pulse, here.pulse));
        out.leans += w * (known * apart(hers.leanBar, here.leanBar) + (1 - known) * apart(hers.leanPulse, here.leanPulse));
        out.gaps += w * apart(hers.gaps, here.gaps);
        out.starts += w * (known > 0 ? std::min(1.0, shift(hers.start, here.start) / pulse) : apart(hers.first, here.first));
        out.triplets += w * std::fabs(hers.three / hers.lines - here.three / here.lines);
        out.lines += int(w);
    }
    for (double* v : {&out.places, &out.leans, &out.gaps, &out.starts, &out.triplets}) *v /= weight > 0 ? weight : 1;
    return out;
}

}  // namespace surge::song
