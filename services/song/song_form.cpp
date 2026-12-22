// La forma: cuántos compases pide cada línea a este tempo y qué partes sin voz hacen falta alrededor.
//
// Una línea ocupa el hueco (medio compás, uno, dos o cuatro) en el que se canta a la velocidad cómoda del género y queda
// aire para respirar. Todas las de una parte usan el mismo hueco, salvo las que se salen mucho, y cada estrofa se
// completa hasta un múltiplo de cuatro compases: ese sobrante es donde respira la voz y contestan los adornos o la
// melodía de la instrumental.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "services/song/song_internal.h"

namespace surge::song {

double lineWeight(const Line& l) {
    double n = double(l.syllables.size());
    for (size_t i = 0; i < l.syllables.size(); ++i) {
        if (l.syllables[i].pause && i + 1 < l.syllables.size()) n += 0.7;
        if (l.syllables[i].stretch) n += 1.5;
    }
    return n;
}

double rateOf(const SongRequest& r, const FlowDef& f, SectionKind k, Delivery d) {
    double rate = k == SectionKind::Chorus || k == SectionKind::Outro || k == SectionKind::Bridge ? f.rateChorus : k == SectionKind::PreChorus ? 0.5 * (f.rateChorus + f.rateVerse) : f.rateVerse;
    // Si se pide una manera de decir que no es la del género, la velocidad va con ella.
    if (d == Delivery::Spoken && f.verse != Delivery::Spoken) rate *= 1.12;
    if (d == Delivery::Sung && f.verse != Delivery::Sung && k == SectionKind::Verse) rate *= 0.88;
    return rate * (1.0 + 0.13 * r.pace);
}

int splitPoint(const Line& l) {
    const int n = int(l.syllables.size());
    int best = 0;
    double low = 1e9;
    static const char* joints[] = {"y", "que", "pero", "porque", "cuando", "donde", "como", "si", "aunque", "para", "pa", "con", "en", "sin", "de", "por", "ni", "o", "mientras", "hasta"};
    for (int i = 1; i < n; ++i) {
        const Syllable &a = l.syllables[size_t(i - 1)], &b = l.syllables[size_t(i)];
        if (!a.wordEnd) continue;
        double cost = std::fabs(double(i) - n / 2.0) / n * 6.0;
        if (a.pause) cost -= 1.6;
        if (a.weight < 0.25f) cost += 1.2;   // no se acaba en «la», «de»...
        const std::string w = size_t(b.word) < l.words.size() ? plainText(l.words[size_t(b.word)]) : "";
        for (const char* j : joints)
            if (w == j) cost -= 0.9;
        if (cost < low) low = cost, best = i;
    }
    return best;
}

namespace {

double idealFill(Delivery d, const FlowDef& f, SectionKind k) {
    double v = d == Delivery::Spoken ? 0.84 : d == Delivery::Melodic ? 0.76 : 0.68;
    if (k == SectionKind::Chorus) v -= 0.02;
    if (f.genre == Genre::Ballad) v -= 0.06;
    return v;
}

struct Fit {
    double rate, rateMax, ideal, bar, breath;   // breath: el mínimo para tomar aire
    // Lo mal que va una línea de 'n' sílabas en 'bars' compases.
    double cost(double n, double bars) const {
        const double t = bars * bar, fill = n / rate / t, x = std::log2(fill / ideal);
        double c = x * x * (x > 0 ? 1.6 : 1.0);
        const double fast = n / std::max(0.05, t - breath);
        if (fast > rateMax) c += 4.0 + 12.0 * (fast / rateMax - 1.0);
        return c;
    }
    bool fits(double n, double bars) const { return n / std::max(0.05, bars * bar - breath) <= rateMax; }
};

std::string seconds(double v) {
    char b[24];
    std::snprintf(b, sizeof b, "%.1f", v);
    for (char* c = b; *c; ++c)
        if (*c == '.') *c = ',';
    return b;
}

// La línea en dos, para proponerlo.
std::string cutText(const Line& l, int at) {
    if (at <= 0) return {};
    std::vector<std::string> tokens(1);
    for (char c : l.text) {
        if (c == ' ') tokens.emplace_back();
        else tokens.back() += c;
    }
    std::erase_if(tokens, [](const std::string& t) { return t.empty(); });
    // Una cifra son varias palabras al cantarla: solo se corta el texto si casan una a una.
    if (tokens.size() != l.words.size()) return {};
    const size_t word = size_t(l.syllables[size_t(at)].word);
    std::string a, b;
    for (size_t k = 0; k < tokens.size(); ++k) {
        std::string& to = k < word ? a : b;
        to += (to.empty() ? "" : " ") + tokens[k];
    }
    return a.empty() || b.empty() ? std::string() : a + "\n" + b;
}

// Compases de cada línea de una parte.
std::vector<LineSlot> planLines(const LyricSection& s, const Fit& fit, bool waltz, int& total, std::vector<Notice>& notices) {
    const size_t n = s.lines.size();
    std::vector<double> w(n);
    for (size_t i = 0; i < n; ++i) w[i] = lineWeight(s.lines[i]);
    // Con un hueco común: las que se salen llevan el doble (las largas) o la mitad, de dos en dos (las cortas).
    const auto barsFor = [&](double base) {
        std::vector<double> bars(n, base);
        for (size_t i = 0; i < n; ++i)
            if (!fit.fits(w[i], base) || fit.cost(w[i], base) > fit.cost(w[i], 2 * base) + 0.9) bars[i] = 2 * base;
        if (waltz) return bars;
        for (size_t i = 0; i + 1 < n; ++i) {
            const double both = fit.cost(w[i], base) + fit.cost(w[i + 1], base), halves = fit.cost(w[i], base / 2) + fit.cost(w[i + 1], base / 2);
            if (bars[i] == base && bars[i + 1] == base && !s.lines[i].stanzaEnd && halves + 0.5 < both) bars[i] = bars[i + 1] = base / 2, ++i;
        }
        return bars;
    };
    // Las partes van de cuatro en cuatro compases; en lo lento, un preestribillo de dos ya es largo.
    const double whole = !waltz && fit.bar > 2.4 && s.kind == SectionKind::PreChorus ? 2 : 4;
    double base = 2, best = 1e18;
    for (double b : waltz ? std::vector<double>{2, 4} : std::vector<double>{1, 2, 4}) {
        double c = 0, total = 0;
        const std::vector<double> v = barsFor(b);
        for (size_t i = 0; i < n; ++i) c += std::min(fit.cost(w[i], v[i]), 8.0) + (v[i] == b ? 0.0 : 0.7), total += v[i];
        // Un compás libre antes de lo que viene da aire; dos o más dejan la canción parada.
        const double gap = std::ceil(total / whole - 1e-9) * whole - total;
        c += 0.55 * gap * gap;
        if (c < best) best = c, base = b;
    }
    const std::vector<double> bars = barsFor(base);
    std::vector<LineSlot> out;
    double at = 0;
    const auto roundUp = [&](double to) { at = std::ceil(at / to - 1e-9) * to; };
    for (size_t i = 0; i < n; ++i) {
        const Line& l = s.lines[i];
        LineSlot x;
        x.line = int(i);
        x.bar = int(at);
        x.half = at - std::floor(at) > 0.25;
        x.bars = int(bars[i]);
        out.push_back(x);
        at += bars[i];
        const bool last = i + 1 == n;
        if (bars[i] > base && fit.cost(w[i], base) > 1.2 && (bars[i] >= 4 || !fit.fits(w[i], base))) {
            const std::string fix = cutText(l, splitPoint(l));
            Notice note{NoticeKind::TooLong, l.source, "La línea «" + l.text + "» es larga para este tempo: " + std::to_string(l.syllables.size()) + " sílabas no caben con calma en " +
                                                           seconds(base * fit.bar) + " s. Le he dado el doble de compases.", {}, fix};
            if (!fix.empty()) note.text += " Quedará mejor si la partes en dos.";
            if (std::none_of(notices.begin(), notices.end(), [&](const Notice& q) { return q.kind == note.kind && q.source == note.source; })) notices.push_back(std::move(note));
        } else if (!fit.fits(w[i], bars[i])) {
            const std::string fix = cutText(l, splitPoint(l));
            Notice note{NoticeKind::TooLong, l.source, "La línea «" + l.text + "» no cabe a este tempo: habría que cantar " + seconds(w[i] / std::max(0.1, bars[i] * fit.bar - fit.breath)) +
                                                           " sílabas por segundo. Pártela en dos o pide la canción más lenta.", {}, fix};
            if (std::none_of(notices.begin(), notices.end(), [&](const Notice& q) { return q.kind == note.kind && q.source == note.source; })) notices.push_back(std::move(note));
        }
        // Las estrofas acaban en frase de cuatro compases, si no cuesta más de dos.
        if (l.stanzaEnd || last) {
            const double to = at <= 2 && !last ? 2 : whole, gap = std::ceil(at / to - 1e-9) * to - at;
            if (last || gap <= 2) roundUp(to);
        }
    }
    total = std::max(int(whole), int(at));
    return out;
}

bool wants(const std::vector<SectionKind>& v, SectionKind k) { return std::find(v.begin(), v.end(), k) != v.end(); }

}  // namespace

std::vector<FormPart> planSong(const SongRequest& r, const Lyrics& l, const FlowDef& f, double bpm, int num, int den, std::vector<Notice>& notices) {
    const double bar = 60.0 / bpm * 4.0 * num / den;
    const bool waltz = num == 3;
    std::vector<FormPart> out;
    const auto silent = [&](SectionKind k, int bars, const char* name) {
        FormPart p;
        p.kind = k;
        p.bars = bars;
        p.name = name;
        return p;
    };
    // Unos diez segundos de entrada; en house, más larga para mezclar.
    const int edge = f.genre == Genre::House ? 8 : 4 * bar < 6.0 ? 8 : 4;
    for (size_t i = 0; i < l.sections.size(); ++i) {
        const LyricSection& s = l.sections[i];
        FormPart p;
        p.kind = s.kind;
        p.name = s.title;
        p.lyric = int(i);
        if (s.instrumental || s.lines.empty()) {
            p.lyric = -1;
            p.bars = s.kind == SectionKind::Intro || s.kind == SectionKind::Outro ? edge : 8 * bar > 20 ? 4 : 8;
            out.push_back(std::move(p));
            continue;
        }
        const Delivery d = deliveryOf(r, f, s.kind, s.delivery);
        Fit fit{rateOf(r, f, s.kind, d), double(f.rateMax) * (1 + 0.05 * r.pace), idealFill(d, f, s.kind), bar, d == Delivery::Sung ? 0.42 : 0.30};
        p.lines = planLines(s, fit, waltz, p.bars, notices);
        // La letra que se repite dura lo mismo.
        out.push_back(std::move(p));
    }
    // El estribillo vuelve al final si la letra solo lo trae una vez y la canción se queda corta.
    int choruses = 0, only = -1, sung = 0;
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i].kind == SectionKind::Chorus && out[i].lyric >= 0) ++choruses, only = int(i);
        sung += out[i].bars;
    }
    const bool lastIs = only == int(out.size()) - 1;
    const bool again = r.repeatChorus == 1 ? choruses > 0 : r.repeatChorus != 0 && choruses == 1 && out.size() > 1 && (!lastIs || sung * bar < 75);
    if (again) {
        FormPart p = out[size_t(only)];
        auto at = out.end();
        if (out.back().kind == SectionKind::Outro) --at;
        const bool adjacent = at != out.begin() && (at - 1)->kind == SectionKind::Chorus;
        out.insert(at, std::move(p));
        if (r.repeatChorus != 1)
            notices.push_back({NoticeKind::Form, 0, adjacent ? "El estribillo solo venía una vez: lo canto dos seguidas para que se quede." : "El estribillo solo venía una vez: lo repito al final.", {}, {}});
    }
    // Interludios del género: el requinto del corrido, la bajada del house.
    if (f.fillBars > 0) {
        int put = 0;
        for (size_t i = 0; i + 1 < out.size() && put < 2; ++i) {
            if (out[i].kind != SectionKind::Chorus || out[i].lyric < 0 || out[i + 1].kind != SectionKind::Verse) continue;
            const bool house = f.genre == Genre::House;
            out.insert(out.begin() + long(i) + 1, silent(house ? SectionKind::Chorus : SectionKind::Bridge, 8, house ? "Drop" : "Requinto"));
            ++put;
            ++i;
        }
    }
    if (wants(r.beat.addSections, SectionKind::Bridge) && std::none_of(out.begin(), out.end(), [](const FormPart& p) { return p.kind == SectionKind::Bridge; })) {
        auto at = out.end();
        for (auto it = out.begin(); it != out.end(); ++it)
            if (it->kind == SectionKind::Chorus) at = it;
        out.insert(at, silent(SectionKind::Bridge, 8 * bar > 20 ? 4 : 8, "Puente"));
    }
    const bool noIntro = wants(r.beat.dropSections, SectionKind::Intro) || r.beat.startWithChorus;
    if (!noIntro && out.front().kind != SectionKind::Intro) out.insert(out.begin(), silent(SectionKind::Intro, edge, "Intro"));
    if (!wants(r.beat.dropSections, SectionKind::Outro) && (out.back().kind != SectionKind::Outro || out.back().lyric >= 0)) out.push_back(silent(SectionKind::Outro, waltz ? 8 : f.genre == Genre::House ? 8 : 4, "Final"));
    return out;
}

}  // namespace surge::song
