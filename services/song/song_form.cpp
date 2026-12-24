// La forma: cuántos compases pide cada línea a este tempo y qué partes sin voz hacen falta alrededor.
//
// Una línea ocupa el hueco (medio compás, uno, dos o cuatro) en el que se canta a la velocidad cómoda del género y queda
// aire para respirar; si se sabe el ritmo de quien la canta, el que le suele durar a ella un verso así de largo. Todas las
// de una parte usan el mismo hueco, salvo las que se salen mucho, y cada estrofa se completa hasta un múltiplo de cuatro
// compases: ese sobrante es donde respira la voz y contestan los adornos o la melodía de la instrumental.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>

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
    const OwnFlow* own = nullptr;               // y cuánto le duran a quien canta sus propios versos
    Delivery how = Delivery::Sung;
    double tick = 0;                            // segundos de un pulso
    mutable std::map<double, double> hers = {};   // por número de sílabas, en segundos: cuesta de calcular
    // Lo mal que va una línea de 'n' sílabas en 'bars' compases: por el género y, si se sabe ('mine'), por cómo los diría ella, sin salirse de lo que el género admite.
    double cost(double n, double bars, bool mine = true) const {
        const double t = bars * bar, fill = n / rate / t;
        double x = std::log2(fill / ideal);
        if (mine && own && own->known()) {
            const auto [it, fresh] = hers.try_emplace(n);
            if (fresh) it->second = spanFor(*own, how, n) * tick;
            x += own->weight * (std::clamp(std::log2(it->second / t), x - 1.0, x + 1.0) - x);
        }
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

// La línea en dos, para proponerlo. Se parte tal como está escrita: lo que lleve entre paréntesis y el nombre de la parte
// («Verso: ...») se quedan donde estaban.
std::string cutText(const std::string& lyrics, const Line& l, int at) {
    if (at <= 0) return {};
    const auto space = [](char c) { return c == ' ' || c == '\t'; };
    std::vector<std::string> mine(1);
    for (char c : l.text) {
        if (space(c)) mine.emplace_back();
        else mine.back() += c;
    }
    std::erase_if(mine, [](const std::string& t) { return t.empty(); });
    // Una cifra son varias palabras al cantarla: solo se corta el texto si casan una a una.
    if (mine.size() != l.words.size()) return {};
    const size_t word = size_t(l.syllables[size_t(at)].word);
    std::string row = lyricLine(lyrics, l.source);
    const int times = takeRepeat(row);   // «(x2)»: las dos mitades, las veces que diga
    size_t k = 0;
    int depth = 0;
    for (size_t i = 0, j = 0; i < row.size(); i = j) {
        if (space(row[j = i])) {
            ++j;
            continue;
        }
        bool aside = depth > 0 && !l.background;
        for (; j < row.size() && !space(row[j]); ++j) {
            if (row[j] == '(' || row[j] == '[') ++depth, aside = aside || !l.background;
            else if (row[j] == ')' || row[j] == ']') depth = std::max(0, depth - 1);
        }
        if (aside || k >= mine.size() || plainText(row.substr(i, j - i)) != plainText(mine[k])) continue;
        if (k++ < word || word == 0) continue;
        size_t end = i;
        while (end > 0 && space(row[end - 1])) --end;
        // Una que cantan los coros entera sigue siendo suya en las dos mitades.
        const std::string both = row.substr(0, end) + (l.background ? ")\n(" : "\n") + row.substr(i);
        std::string out = both;
        for (int t = 1; t < times; ++t) out += "\n" + both;
        return out;
    }
    return {};
}

// ---- Lo que se conserva ----
// Una parte, solo para compararla con otra.
struct Verse {
    SectionKind kind = SectionKind::Verse;
    std::vector<std::string> lines;   // sin tildes ni signos
};
// Lo que se parecen dos líneas: mucho si dicen lo mismo; algo, si comparten palabras; y un poco solo por estar en su sitio.
double likeness(const std::string& a, const std::string& b) {
    if (a == b) return 8;
    const auto wordsOf = [](const std::string& t) {
        std::set<std::string> w;
        std::string x;
        for (char c : t + " ") {
            if (c != ' ') x += c;
            else if (!x.empty()) w.insert(x), x.clear();
        }
        return w;
    };
    const std::set<std::string> p = wordsOf(a), q = wordsOf(b);
    size_t both = 0;
    for (const std::string& w : p) both += q.count(w);
    return 1 + 3.0 * double(both) / double(std::max<size_t>(1, std::max(p.size(), q.size())));
}
// Parejas en orden entre dos listas, las que más suman (de cada una de 'n', cuál de 'm'; -1: ninguna). A igualdad, las primeras.
template <class Like> std::vector<int> pairUp(size_t n, size_t m, const Like& like, double* sum = nullptr) {
    std::vector<std::vector<double>> best(n + 1, std::vector<double>(m + 1, 0)), one(n, std::vector<double>(m, 0));
    for (size_t i = n; i-- > 0;)
        for (size_t j = m; j-- > 0;) {
            one[i][j] = like(i, j);
            best[i][j] = std::max({best[i + 1][j], best[i][j + 1], one[i][j] > 0 ? one[i][j] + best[i + 1][j + 1] : 0.0});
        }
    std::vector<int> out(n, -1);
    for (size_t i = 0, j = 0; i < n && j < m;) {
        if (one[i][j] > 0 && one[i][j] + best[i + 1][j + 1] >= best[i][j] - 1e-9) out[i++] = int(j++);
        else if (best[i][j + 1] >= best[i + 1][j]) ++j;
        else ++i;
    }
    if (sum) *sum = best[0][0];
    return out;
}
std::vector<int> pairLines(const Verse& a, const Verse& b, double* sum = nullptr) {
    return pairUp(a.lines.size(), b.lines.size(), [&](size_t i, size_t j) { return likeness(a.lines[i], b.lines[j]); }, sum);
}
std::vector<int> pairVerses(const std::vector<Verse>& a, const std::vector<Verse>& b) {
    return pairUp(a.size(), b.size(), [&](size_t i, size_t j) {
        if (a[i].kind != b[j].kind) return 0.0;
        double sum = 0;
        pairLines(a[i], b[j], &sum);
        return 1 + sum;
    });
}
// Las partes de una canción, con todas sus líneas (también las que cantan los coros).
std::vector<Verse> versesOf(const Song& s) {
    std::vector<Verse> out;
    for (const SongSection& x : s.sections) out.push_back({x.kind, {}});
    for (const VoicePart& p : s.parts) {
        if (p.id != "principal" && p.id != "coros") continue;
        for (const SungLine& l : p.lines) {
            std::vector<std::string>& v = out[size_t(l.section)].lines;
            const size_t i = lineNumber(l.id);
            if (v.size() <= i) v.resize(i + 1);
            v[i] = plainText(l.line.text);
        }
    }
    return out;
}
const SungLine* lineAt(const Song& s, int section, size_t number) {
    for (const VoicePart& p : s.parts)
        if (p.id == "principal" || p.id == "coros")
            for (const SungLine& l : p.lines)
                if (l.section == section && lineNumber(l.id) == number) return &l;
    return nullptr;
}

// Compases de cada línea de una parte. 'held': los que ya tenía, y 'lasted' los de la parte entera; se respetan mientras la
// letra nueva quepa bien en ellos.
std::vector<LineSlot> planLines(const LyricSection& s, const Fit& fit, bool waltz, const std::vector<HeldLine>& held, int lasted, const std::string& lyrics, int& total, std::vector<Notice>& notices) {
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
    const double whole = lasted > 0 ? (lasted % 4 ? 2 : 4) : !waltz && fit.bar > 2.4 && s.kind == SectionKind::PreChorus ? 2 : 4;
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
    std::vector<double> bars = barsFor(base);
    const std::vector<double> asNew = bars;
    const double baseNew = base;
    if (held.size() == n && std::any_of(held.begin(), held.end(), [](const HeldLine& h) { return h.bars > 0; })) {
        std::map<double, int> often;
        for (const HeldLine& h : held)
            if (h.bars > 0) ++often[h.bars];
        base = std::max_element(often.begin(), often.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first;
        // Con otras líneas que se quedan, una más corta se canta con más aire antes que mover a las demás.
        const bool company = std::any_of(held.begin(), held.end(), [](const HeldLine& h) { return h.same; });
        for (size_t i = 0; i < n; ++i) {
            const double was = held[i].bars > 0 ? held[i].bars : base;
            bars[i] = was;
            // Al acelerar, lo que ya se cantaba puede ir un poco más apretado de lo que se escribiría de nuevas.
            if (held[i].firm || (held[i].same ? fit.fits(w[i] / 1.1, was) : fit.fits(w[i], was) && fit.cost(w[i], was) < (company ? 6.0 : 1.2))) continue;
            for (double b : {was / 2, was * 2})
                if (b >= (waltz ? 2 : 1) && b <= 4 && fit.cost(w[i], b) < fit.cost(w[i], bars[i])) bars[i] = b;
        }
        // Las de medio compás van de dos en dos.
        for (size_t i = 0; i < n; ++i) {
            if (bars[i] >= 1) continue;
            if (i + 1 < n && bars[i + 1] < 1) ++i;
            else bars[i] = 1;
        }
        if (fit.own && fit.own->known() && bars == asNew) base = baseNew;   // queda como recién hecha: también lo que se avisa
    }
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
        if (bars[i] > base && fit.cost(w[i], base, false) > 1.2 && (bars[i] >= 4 || !fit.fits(w[i], base))) {
            const std::string fix = cutText(lyrics, l, splitPoint(l));
            Notice note{NoticeKind::TooLong, l.source, "La línea «" + l.text + "» es larga para este tempo: " + std::to_string(l.syllables.size()) + " sílabas no caben con calma en " +
                                                           seconds(base * fit.bar) + " s. Le he dado el doble de compases.", {}, fix};
            if (!fix.empty()) note.text += " Quedará mejor si la partes en dos.";
            if (std::none_of(notices.begin(), notices.end(), [&](const Notice& q) { return q.kind == note.kind && q.source == note.source; })) notices.push_back(std::move(note));
        } else if (!fit.fits(w[i], bars[i])) {
            const std::string fix = cutText(lyrics, l, splitPoint(l));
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

std::map<std::string, const SungLine*> twinsOf(const Song& now, const Song& was) {
    std::map<std::string, const SungLine*> out;
    const std::vector<Verse> a = versesOf(now), b = versesOf(was);
    const std::vector<int> parts = pairVerses(a, b);
    for (size_t i = 0; i < a.size(); ++i) {
        if (parts[i] < 0) continue;
        const std::vector<int> lines = pairLines(a[i], b[size_t(parts[i])]);
        for (size_t k = 0; k < lines.size(); ++k) {
            const SungLine *x = lineAt(now, int(i), k), *o = lines[k] < 0 ? nullptr : lineAt(was, parts[i], size_t(lines[k]));
            if (x && o) out[x->id] = o;
        }
    }
    return out;
}

HeldForm heldForm(const SongRequest& r, const Lyrics& l, const FlowDef& f, const Song& was, double bpm) {
    // La letra de antes: cada parte escrita, una vez aunque la canción la repita.
    const std::vector<Verse> all = versesOf(was);
    std::vector<Verse> now, old;
    std::vector<int> from;
    for (const LyricSection& s : l.sections) {
        now.push_back({s.kind, {}});
        for (const Line& x : s.lines) now.back().lines.push_back(plainText(x.text));
    }
    for (size_t i = 0; i < all.size(); ++i) {
        const int lyric = was.sections[i].lyric;
        if (lyric < 0 || std::any_of(from.begin(), from.end(), [&](int k) { return was.sections[size_t(k)].lyric == lyric; })) continue;
        from.push_back(int(i));
        old.push_back(all[i]);
    }
    const std::vector<int> parts = pairVerses(now, old);
    const double bar = std::max(1, was.barTicks());
    const bool steady = std::abs(bpm - was.bpm) < 0.01;
    HeldForm out;
    out.lines.resize(now.size());
    out.bars.resize(now.size());
    for (size_t i = 0; i < now.size(); ++i) {
        if (parts[i] < 0) continue;
        const Verse& o = old[size_t(parts[i])];
        const std::vector<int> lines = pairLines(now[i], o);
        const Delivery how = deliveryOf(r, f, l.sections[i].kind, l.sections[i].delivery);
        out.lines[i].resize(lines.size());
        out.bars[i] = was.sections[size_t(from[size_t(parts[i])])].bars;
        for (size_t k = 0; k < lines.size(); ++k) {
            const SungLine* x = lines[k] < 0 ? nullptr : lineAt(was, from[size_t(parts[i])], size_t(lines[k]));
            if (!x) continue;
            // Lo que antes se cantaba y ahora se rapea pide otros compases.
            if (x->delivery != how) {
                out.lines[i].clear();
                out.bars[i] = 0;
                break;
            }
            const bool same = now[i].lines[k] == o.lines[size_t(lines[k])];
            out.lines[i][k] = {double(x->to - x->from) / bar, same, same && steady};
        }
    }
    // Y la que vuelve después de haberse quitado, con los compases que tenía.
    for (size_t i = 0; i < now.size(); ++i)
        for (const GoneVerse& g : was.gone) {
            if (parts[i] >= 0 || g.kind != now[i].kind || g.lines.size() != now[i].lines.size() || out.bars[i] > 0) continue;
            std::vector<HeldLine> held(g.lines.size());
            for (size_t k = 0; k < held.size(); ++k)
                for (const SungLine& x : g.lines)
                    if (lineNumber(x.id) == k && plainText(x.line.text) == now[i].lines[k]) held[k] = {double(x.to - x.from) / bar, true, steady};
            if (std::all_of(held.begin(), held.end(), [](const HeldLine& h) { return h.same; })) out.lines[i] = std::move(held), out.bars[i] = g.bars;
        }
    for (const SongSection& x : was.sections)
        if (x.lyric < 0) out.silent.emplace(x.kind, x.bars);
    // Cuántos estribillos distintos traía la letra, y si alguno sonaba dos veces.
    std::map<int, int> choruses;
    for (const SongSection& x : was.sections)
        if (x.kind == SectionKind::Chorus && x.lyric >= 0) ++choruses[x.lyric];
    if (choruses.size() == 1) out.again = choruses.begin()->second > 1 ? 1 : 0;
    return out;
}

std::vector<FormPart> planSong(const SongRequest& r, const Lyrics& l, const FlowDef& f, double bpm, int num, int den, const HeldForm& held, std::vector<Notice>& notices) {
    const double bar = 60.0 / bpm * 4.0 * num / den;
    const bool waltz = num == 3;
    const OwnFlow own = r.ownFlow ? ownFlow(r.singer.flow, bpm, num) : OwnFlow{};
    std::vector<FormPart> out;
    const auto lasted = [&](SectionKind k, int bars) {
        const auto it = held.silent.find(k);
        return it != held.silent.end() ? it->second : bars;
    };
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
            p.bars = lasted(s.kind, s.kind == SectionKind::Intro || s.kind == SectionKind::Outro ? edge : 8 * bar > 20 ? 4 : 8);
            out.push_back(std::move(p));
            continue;
        }
        const Delivery d = deliveryOf(r, f, s.kind, s.delivery);
        Fit fit{rateOf(r, f, s.kind, d), double(f.rateMax) * (1 + 0.05 * r.pace), idealFill(d, f, s.kind), bar, d == Delivery::Sung ? 0.42 : 0.30, &own, d, 60.0 / bpm / beat::kTicksPerBeat / (1 + 0.13 * r.pace)};
        p.lines = planLines(s, fit, waltz, i < held.lines.size() ? held.lines[i] : std::vector<HeldLine>{}, i < held.bars.size() ? held.bars[i] : 0, r.lyrics, p.bars, notices);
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
    const bool again = r.repeatChorus == 1 ? choruses > 0 : r.repeatChorus != 0 && choruses == 1 && out.size() > 1 && (held.again >= 0 ? held.again == 1 : !lastIs || sung * bar < 75);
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
        out.insert(at, silent(SectionKind::Bridge, lasted(SectionKind::Bridge, 8 * bar > 20 ? 4 : 8), "Puente"));
    }
    const bool noIntro = wants(r.beat.dropSections, SectionKind::Intro) || r.beat.startWithChorus;
    if (!noIntro && out.front().kind != SectionKind::Intro) out.insert(out.begin(), silent(SectionKind::Intro, lasted(SectionKind::Intro, edge), "Intro"));
    if (!wants(r.beat.dropSections, SectionKind::Outro) && (out.back().kind != SectionKind::Outro || out.back().lyric >= 0)) out.push_back(silent(SectionKind::Outro, waltz ? 8 : f.genre == Genre::House ? 8 : 4, "Final"));
    return out;
}

}  // namespace surge::song
