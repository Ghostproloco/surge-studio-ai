// Armonia: tonalidad, progresion, disposiciones y las partes que la tocan (acordes, colchon y arpegio).
#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "services/beat/beat_internal.h"

namespace surge::beat {

using compose::Quality;

namespace {

int pcOf(int p) { return ((p % 12) + 12) % 12; }

// ---- Tonalidad y progresion ----
bool majorFor(const BeatRequest& r, const GenreDef& g, Rng& rng) {
    if (r.mode == 1) return true;
    if (r.mode == 2) return false;
    auto is = [&](Mood m) { return moodIs(r, m); };
    if (is(Mood::Dark) || is(Mood::Sad) || is(Mood::Aggressive)) return false;
    if (is(Mood::Happy)) return true;
    if (g.major) return true;
    if (is(Mood::Romantic) || is(Mood::Dreamy)) return (g.genre == Genre::RnB || g.genre == Genre::Afrobeat || g.genre == Genre::Corrido) && rng.below(2) == 0;
    // Afrobeat y corrido van tanto en mayor como en menor.
    return (g.genre == Genre::Afrobeat || g.genre == Genre::Corrido) && rng.below(5) < 3;
}

int keyFor(const Ctx& c, Rng& rng) {
    // Las guitarras suenan mejor en tonos con cuerdas al aire; el 808, donde la fundamental queda entre Mi y La.
    auto guitar = [](const char* s) { return s && (std::strstr(s, "guitarra") || std::strstr(s, "requinto") || std::strstr(s, "docerola")); };
    if (guitar(c.pal.arp) || guitar(c.pal.chords) || c.g.genre == Genre::Corrido) {
        static const int k[] = {4, 9, 2, 11, 7, 0};
        return k[rng.below(6)];
    }
    static const int k[] = {5, 6, 7, 3, 1, 8, 0, 2, 10};
    return k[rng.below(9)];
}

int barsPerChord(const Ctx& c, size_t chords) {
    // Los generos escritos a doble tempo (trap, drill) y los de tres por cuatro necesitan el doble de compases por
    // acorde para que la armonia respire igual.
    const Genre g = c.g.genre;
    if (g == Genre::Trap || g == Genre::Drill || g == Genre::Corrido) return chords <= 2 ? 4 : (chords > 4 ? 1 : 2);
    if (g == Genre::House || g == Genre::Dembow) return chords <= 2 ? 2 : (c.plan.bpm >= 116 && g == Genre::House ? 2 : 1);
    return chords <= 2 ? 2 : 1;
}

}  // namespace

void pickHarmony(Ctx& c) {
    BeatPlan& p = c.plan;
    const BeatRequest& r = c.r;
    Rng modeRng(mixSeed(r.seeds.idea, 0x301)), keyRng(mixSeed(r.seeds.idea, 0x302)), rng(mixSeed(r.seeds.harmony, 0x303));
    const bool major = majorFor(r, c.g, modeRng);
    p.scale = major ? pitch::Scale::Major : pitch::Scale::Minor;
    p.key = r.key >= 0 ? r.key % 12 : keyFor(c, keyRng);
    c.mask = pitch::scaleMask(p.scale, p.key);
    std::string text = r.progression, error;
    if (text.empty() || !compose::parseProgression(text, p.key, p.scale, p.chords, error)) {
        const auto& v = major ? c.g.majorProgs : c.g.minorProgs;
        text = v[size_t(rng.below(int(v.size())))];
        compose::parseProgression(text, p.key, p.scale, p.chords, error);
    }
    if (p.chords.empty()) p.chords.push_back(Chord{p.key, major ? Quality::Major : Quality::Minor, -1});
    int each = barsPerChord(c, p.chords.size());
    // En una pieza corta (un bucle de cuatro compases) la vuelta tiene que caber entera.
    while (each > 1 && int(p.chords.size()) * each > p.bars()) each /= 2;
    p.chordTicks.assign(p.chords.size(), each * c.bar);
    c.voicings = compose::voiceLead(p.chords, 4, 52, 74);
}

namespace {

// ---- Disposiciones ----
// Notas de acorde seguidas desde cerca de 'base' hacia arriba.
std::vector<int> stack(const Chord& ch, int base, int count, int hi) {
    std::vector<int> out;
    for (int p = base; int(out.size()) < count && p <= hi; ++p)
        if (chordHas(ch, p)) out.push_back(p);
    return out;
}

// Acorde sin fundamental y con novena, como lo toca un teclista cuando hay bajo: tercera, quinta, septima, novena.
std::vector<int> rootless(const Ctx& c, const Chord& ch, int center) {
    const std::vector<int> iv = compose::chordIntervals(ch.quality);
    std::vector<int> pcs;
    for (size_t k = 1; k < iv.size(); ++k) pcs.push_back(pcOf(ch.root + iv[k]));
    const int ninth = pcOf(ch.root + 14);
    if (((c.mask >> ninth) & 1u) && iv.size() >= 4) pcs.push_back(ninth);
    if (pcs.size() < 3) pcs.push_back(pcOf(ch.root));
    // La inversion mas cercana al centro.
    std::vector<int> best;
    int bestCost = 100000;
    for (size_t rot = 0; rot < pcs.size(); ++rot)
        for (int base = center - 14; base <= center; ++base) {
            if (pcOf(base) != pcs[rot]) continue;
            std::vector<int> v{base};
            for (size_t k = 1; k < pcs.size(); ++k) {
                int p = v.back() + 1;
                while (pcOf(p) != pcs[(rot + k) % pcs.size()]) ++p;
                v.push_back(p);
            }
            int sum = 0;
            for (int p : v) sum += p;
            int cost = std::abs(sum / int(v.size()) - center) * 4;
            for (size_t k = 1; k < v.size(); ++k)
                if (v[k] - v[k - 1] < 2) cost += 6;  // segundas menores pegadas: ensucian
            if (cost < bestCost) {
                bestCost = cost;
                best = v;
            }
        }
    return best;
}

// Postura de guitarra: con cejilla en sexta o en quinta cuerda, la que quede mas abajo en el mastil.
std::vector<int> guitarShape(const Chord& ch, int lowString) {
    const std::vector<int> iv = compose::chordIntervals(ch.quality);
    const int third = iv.size() > 1 ? iv[1] : 7, fifth = iv.size() > 2 ? iv[2] : 7, seventh = iv.size() > 3 ? iv[3] : 12;
    int root = lowString;
    while (pcOf(root) != pcOf(ch.root)) ++root;
    if (root - lowString <= 6) return {root, root + fifth, root + (seventh == 14 ? 12 : seventh), root + 12 + third, root + 12 + fifth, root + 24};
    return {root, root + fifth, root + (seventh == 14 ? 12 : seventh), root + 12 + third, root + 12 + fifth};
}

struct Player {
    Ctx& c;
    std::vector<Note>& out;
    size_t section;
    Part part;
    float gain;      // fuerza de la parte en esta seccion
    Rng rng;

    int vel(int base) { return int(float(base) * gain) + rng.below(7) - 3; }
    const SectionPlan& s() const { return c.plan.sections[section]; }
    int end() const { return s().bars * c.bar; }
    bool on(int tick) const { return tick < end() && plays(c, part, section, tick / c.bar); }
    // Acorde rasgueado: 'spread' ms entre cuerdas; arriba (up) empieza por las agudas y no toca las graves.
    void strum(const std::vector<int>& v, int at, int len, int velocity, double spread, bool up) {
        const int d = std::max(1, msTicks(c, spread));
        const int n = int(v.size()), from = up ? std::max(0, n - 4) : 0;
        for (int k = from; k < n; ++k) {
            const int order = up ? n - 1 - k : k - from;
            const int accent = up ? (k == n - 1 ? 0 : -10) : (k == from ? 4 : -order);
            addNote(out, at + order * d, std::max(c.step / 2, len - order * d), v[size_t(k)], velocity + accent);
        }
    }
    void block(const std::vector<int>& v, int at, int len, int velocity) {
        for (size_t k = 0; k < v.size(); ++k) addNote(out, at, len, v[k], velocity - (k + 1 == v.size() ? 0 : 5));
    }
};

// Recorre los tramos de cada acorde dentro de la seccion.
template <class F>
void eachChord(const Ctx& c, const SectionPlan& s, F f) {
    const int end = s.bars * c.bar;
    for (int t = 0; t < end;) {
        const int i = c.chordIndexAt(t);
        int left = c.chordStart(i) + c.plan.chordTicks[size_t(i)] - t % c.loopTicks();
        left = std::min(left, end - t);
        f(t, left, i);
        t += left;
    }
}

// ---- Colchon ----
void padPart(Ctx& c, Player& pl, const SoundRange& rg) {
    const SectionPlan& s = pl.s();
    const int lo = std::max(rg.lo + 4, 48), hi = std::min(rg.hi, 76);
    static thread_local std::vector<std::vector<int>> v;
    v = compose::voiceLead(c.plan.chords, 4, lo, hi);
    const bool wide = s.kind == SectionKind::Chorus && s.nth > 0;
    struct Held {
        int pitch, start, vel;
    };
    std::vector<Held> held;
    auto drop = [&](int pitch, int at) {
        for (size_t k = 0; k < held.size(); ++k)
            if (held[k].pitch == pitch) {
                addNote(pl.out, held[k].start, at - held[k].start, pitch, held[k].vel);
                held.erase(held.begin() + long(k));
                return;
            }
    };
    // Las notas comunes entre acordes se quedan puestas: es lo que hace que un colchon suene a cuerda y no a organillo.
    int lastEnd = 0;
    eachChord(c, s, [&](int t, int len, int i) {
        std::vector<int> want;
        if (pl.on(t)) want = v[size_t(i)];
        if (wide && !want.empty() && want.back() + 12 <= rg.hi) want.push_back(want.back() + 12 - (chordHas(c.plan.chords[size_t(i)], want.back() + 12) ? 0 : 12));
        std::sort(want.begin(), want.end());
        want.erase(std::unique(want.begin(), want.end()), want.end());
        std::vector<int> gone;
        for (const Held& h : held)
            if (std::find(want.begin(), want.end(), h.pitch) == want.end()) gone.push_back(h.pitch);
        for (int p : gone) drop(p, t);
        for (int p : want)
            if (std::none_of(held.begin(), held.end(), [&](const Held& h) { return h.pitch == p; })) held.push_back({p, t, pl.vel(78)});
        lastEnd = t + len;
    });
    while (!held.empty()) drop(held.back().pitch, lastEnd);
}

// ---- Acordes y arpegios ----
const char* pickOf(const std::vector<const char*>& v, Rng& r) { return v[size_t(r.below(int(v.size())))]; }

// Escribe acordes con un ritmo de 'x' (ataca) y '-' (mantiene) que se repite cada dos compases.
template <class Voicing>
void rhythmChords(Ctx& c, Player& pl, const std::string& pat, Voicing voicing, double spread, int base) {
    const int total = pl.s().bars * c.steps, n = int(pat.size());
    int prevChord = -1;
    std::vector<int> v;
    for (int k = 0; k < total; ++k) {
        const int tick = k * c.step;
        const char w = pat[size_t(k % n)];
        if (!pl.on(tick)) {
            prevChord = -1;
            continue;
        }
        // Un ataque en la ultima corchea se adelanta al acorde siguiente (anticipacion).
        const bool push = w == 'p';
        const int ci = c.chordIndexAt(push ? tick + 2 * c.step : tick);
        const bool change = ci != prevChord && k % c.steps == 0 && w != 'x' && w != 'p' && w != '.';
        if (w != 'x' && w != 'p' && !change) continue;
        if (ci != prevChord || v.empty()) v = voicing(ci);
        prevChord = ci;
        int len = 1;
        while (k + len < total && pat[size_t((k + len) % n)] == '-' && pl.on((k + len) * c.step)) ++len;
        const int gate = len * c.step - (len > 1 ? c.step / 4 : c.step / 5);
        const int vel = pl.vel(k % c.steps == 0 ? base : base - 9);
        if (spread > 0) pl.strum(v, tick, gate, vel, spread, false);
        else pl.block(v, tick, gate, vel);
    }
}

void strumPart(Ctx& c, Player& pl, int lowString) {
    const bool three = c.steps == 12, chorus = pl.s().kind == SectionKind::Chorus;
    // 'D' abajo, 'U' arriba, 'd' abajo suave, 'x' apagado.
    static const std::vector<const char*> four = {"D...D.U...U.D.U.", "D...d.U.D.U.d.U.", "D.....D.U.U.D.U.", "D..U..D...U.D.U."};
    static const std::vector<const char*> wal = {"D...D.U.D.U.", "D...d...D.U.", "D.....D.U.D.", "D...U.D.U.D."};
    const char* a = pickOf(three ? wal : four, pl.rng);
    const char* b = pickOf(three ? wal : four, pl.rng);
    for (int bar = 0; bar < pl.s().bars; ++bar) {
        if (!pl.on(bar * c.bar)) continue;
        const char* p = bar % 4 == 3 ? b : a;
        for (int k = 0; k < c.steps; ++k) {
            const char w = p[k];
            if (w == '.') continue;
            const int tick = bar * c.bar + k * c.step;
            const std::vector<int> v = guitarShape(c.chordAt(tick), lowString);
            int len = c.step;
            for (int q = k + 1; q < c.steps && p[q] == '.'; ++q) len += c.step;
            const int base = w == 'D' ? (k == 0 ? 96 : 88) : (w == 'd' ? 74 : 78);
            pl.strum(v, tick, len, pl.vel(chorus ? base + 6 : base), w == 'U' ? 6.0 : 9.0, w == 'U');
        }
    }
}

// Punteado: el pulgar lleva el bajo (fundamental y quinta) y los dedos reparten el acorde.
void fingerPart(Ctx& c, Player& pl, int lowString) {
    const bool three = c.steps == 12;
    // p pulgar, q pulgar en la quinta, 1..4 cuerdas de abajo arriba, . nada
    static const std::vector<const char*> four = {"p.1.2.3.q.2.3.2.", "p.2.3.4.q.2.3.4.", "p.1.3.2.q.1.3.4.", "p..2..3.q..2.34."};
    static const std::vector<const char*> wal = {"p.1.2.3.2.1.", "p.2.3.4.3.2.", "p.1.3.2.4.3."};
    const char* a = pickOf(three ? wal : four, pl.rng);
    const char* b = pickOf(three ? wal : four, pl.rng);
    const bool slow = c.plan.bpm >= 120 && !three;  // en trap, el mismo dibujo a corcheas ocupa dos compases
    for (int bar = 0; bar < pl.s().bars; ++bar) {
        if (!pl.on(bar * c.bar)) continue;
        const char* p = (slow ? bar / 2 : bar) % 4 == 3 ? b : a;
        for (int k = 0; k < c.steps; ++k) {
            const int idx = slow ? k / 2 + (bar % 2) * (c.steps / 2) : k;
            if (slow && k % 2) continue;
            const char w = p[idx];
            if (w == '.') continue;
            const int tick = bar * c.bar + k * c.step;
            const std::vector<int> v = guitarShape(c.chordAt(tick), lowString);
            const bool thumb = w == 'p' || w == 'q';
            const size_t string = w == 'p' ? 0 : (w == 'q' ? 1 : std::min(v.size() - 1, size_t(w - '0') + 1));
            const int len = thumb ? c.bar / 2 : std::min(c.bar - k * c.step, c.step * 6);
            addNote(pl.out, tick, len, v[string], pl.vel(thumb ? 92 : (k % 4 == 0 ? 84 : 76)));
        }
    }
}

// Piano de balada: la izquierda lleva bajo-quinta-octava y la derecha el acorde.
void balladPiano(Ctx& c, Player& pl) {
    const SectionPlan& s = pl.s();
    const bool chorus = s.kind == SectionKind::Chorus, calm = s.kind == SectionKind::Intro || s.kind == SectionKind::Outro || (s.kind == SectionKind::Verse && s.nth == 0);
    const int pattern = pl.rng.below(3);
    const int span = c.r.only && c.plan.bpm >= 110 && c.steps == 16 ? 2 : 1;   // a tempo de trap, el mismo dibujo ocupa dos compases
    const int whole = c.bar * span, step = c.step * span, quarter = kTicksPerBeat * span;
    for (int bar = 0; bar < s.bars; bar += span) {
        if (!pl.on(bar * c.bar)) continue;
        const int at = bar * c.bar;
        for (int half = 0; half < 2; ++half) {
            const int t = at + half * whole / 2;
            const int ci = c.chordIndexAt(t);
            const Chord& ch = c.plan.chords[size_t(ci)];
            int root = 36;
            while (pcOf(root) != pcOf(ch.bass >= 0 ? ch.bass : ch.root)) ++root;
            if (root > 45) root -= 12;
            if (root < 33) root += 12;
            const std::vector<int> iv = compose::chordIntervals(ch.quality);
            const int fifth = root + (iv.size() > 2 ? iv[2] : 7), tenth = root + 12 + (iv.size() > 1 ? iv[1] : 7);
            const std::vector<int>& v = c.voicings[size_t(ci)];
            const bool moves = span > 1 && half == 1 && ci != c.chordIndexAt(at);   // a dos compases por dibujo, el acorde puede cambiar en medio
            if (half == 0 || chorus || moves) addNote(pl.out, t, whole / 2, root, pl.vel(half ? 74 : 86));
            if (chorus && half == 0) addNote(pl.out, t, whole / 2, root + 12, pl.vel(76));
            if (!chorus) {  // la izquierda ondula a corcheas
                addNote(pl.out, t + step * 2, whole / 2 - step * 2, fifth, pl.vel(66));
                addNote(pl.out, t + step * 4, whole / 2 - step * 4, half == 1 && pattern == 1 ? tenth : root + 12, pl.vel(68));
                if (pattern != 2) addNote(pl.out, t + step * 6, step * 2, fifth, pl.vel(60));
            }
            if (calm) {
                if (half == 0 || moves) pl.strum(v, t, whole / (span > 1 ? 2 : 1) - step, pl.vel(72), 14.0, false);
            } else if (!chorus) {
                pl.strum(v, t + (half && pattern == 0 ? step * 2 : 0), whole / 2 - step * 2, pl.vel(half ? 70 : 78), 8.0, false);
            } else {
                for (int q = 0; q < 2; ++q) {
                    pl.block(v, t + q * quarter, quarter - step / 2, pl.vel(q ? 82 : 90));
                    if (pattern == 0) pl.block({v.back()}, t + q * quarter + step * 2, step * 2, pl.vel(72));
                }
            }
        }
    }
}

// Arpegio: una fila de notas del acorde recorrida con un dibujo y un ritmo.
void arpPart(Ctx& c, Player& pl, const SoundRange& rg, ChordStyle style) {
    static const std::vector<std::vector<int>> shapes = {{0, 2, 1, 3, 2, 1, 3, 2}, {0, 1, 2, 3, 2, 1, 2, 1}, {0, 2, 3, 2, 1, 2, 3, 2},
                                                         {0, 3, 2, 1, 3, 2, 1, 2}, {3, 2, 1, 0, 2, 1, 3, 1}, {0, 2, 4, 2, 3, 1, 2, 1}};
    static const std::vector<const char*> r8 = {"x.x.x.x.x.x.x.x.", "x.x.x...x.x.x.x.", "x...x.x.x...x.x.", "x.x...x.x.x...x."};
    static const std::vector<const char*> r16 = {"x.xxx.xxx.xxx.xx", "xxx.xxx.xxx.xxx.", "x..xx.x.x..xx.x.", "x.xx.xx.x.xx.xx."};
    static const std::vector<const char*> dem = {"x..x..x.x..x..x.", "...x..x....x..x.", "x..x..x.x..x.xx.", "x..xx.x.x..xx.x."};
    const std::vector<const char*>& pool = style == ChordStyle::Broken16 ? r16 : (style == ChordStyle::Dembow ? dem : r8);
    const char* rhythm = pickOf(pool, pl.rng);
    const char* turn = pickOf(pool, pl.rng);
    const std::vector<int>& shape = shapes[size_t(pl.rng.below(int(shapes.size())))];
    const SectionPlan& s = pl.s();
    // La fila ocupa algo mas de una octava desde 'base'. Va una octava por debajo de la melodia; si el instrumento no
    // llega tan abajo, se pone por encima de ella, como un brillo.
    const bool under = pl.part == Part::Arp && hasPart(c.plan, Part::Lead);
    int base = std::clamp(under ? c.leadCenter - 16 : (rg.leadLo + rg.lo) / 2 + 4, std::max(rg.lo, 50), 66);
    if (under && c.leadCenter - (base + 7) < 7 && c.leadCenter + 4 + 14 <= rg.hi) base = c.leadCenter + 4;
    // Cada acorde empieza en la nota mas cercana a donde empezo el anterior.
    std::vector<std::vector<int>> rows;
    int prev = base;
    for (const Chord& ch : c.plan.chords) {
        const int from = nearestChordTone(ch, prev, std::max(rg.lo, base - 4), base + 8);
        rows.push_back(stack(ch, from, 5, std::min(rg.hi, 96)));
        prev = from;
    }
    int k = 0;
    for (int bar = 0; bar < s.bars; ++bar) {
        const char* p = bar % 4 == 3 ? turn : rhythm;
        if (bar % 2 == 0) k = 0;
        for (int st = 0; st < c.steps; ++st) {
            const int tick = bar * c.bar + st * c.step;
            if (!pl.on(tick) || p[st] != 'x') continue;
            const std::vector<int>& row = rows[size_t(c.chordIndexAt(tick))];
            if (row.empty()) continue;
            const int note = row[std::min(row.size() - 1, size_t(shape[size_t(k) % shape.size()]))];
            ++k;
            const int len = style == ChordStyle::Broken8 ? c.step * 3 : c.step * 3 / 2;
            const bool strong = st % 4 == 0;
            addNote(pl.out, tick, len, note, pl.vel(strong ? 88 : 74));
        }
    }
}

void chordStyle(Ctx& c, Player& pl, const PartPlan& part, ChordStyle style) {
    const SoundRange& rg = rangeOf(part.preset);
    const SectionPlan& s = pl.s();
    const bool chorus = s.kind == SectionKind::Chorus;
    const int lowString = std::max(rg.lo, part.preset == "bajo_sexto" ? 38 : 40);
    const auto close = [&](int i) { return c.voicings[size_t(i)]; };
    const auto jazz = [&](int i) { return rootless(c, c.plan.chords[size_t(i)], std::clamp((rg.leadLo + 60) / 2, 58, 64)); };
    switch (style) {
        case ChordStyle::Lazy: {
            // Un acorde largo en el uno y otro que cae tarde o se adelanta.
            static const std::vector<const char*> v = {"x---------x-----x---------x---p-", "x-----x---------x-----x-------p-", "x--------x------x---------x-----",
                                                       "x-------x--x----x-------------p-", "x---..x-----x---x---..x---------"};
            const bool three = c.steps == 12;
            rhythmChords(c, pl, three ? "x-------x---" : pickOf(v, pl.rng), jazz, 11.0, 80);
            break;
        }
        case ChordStyle::Stabs: {
            static const std::vector<const char*> v = {"..x...x---......x..x....x---....", "x..x............x..x..x---......", "....x-....x-........x-....x-x-.."};
            rhythmChords(c, pl, pickOf(v, pl.rng), jazz, 0.0, 86);
            break;
        }
        case ChordStyle::Offbeat: {
            static const std::vector<const char*> v = {"x..x..x...x.x...x..x..x...x..x..", "..x-..x-..x-..x-..x-..x-..x-..x-", "x..x..x..x..x.x.x..x..x..x..x.x.", "x.x..x..x.x..x..x.x..x..x.x..x-."};
            const char* p = pickOf(v, pl.rng);
            rhythmChords(c, pl, chorus || s.kind == SectionKind::PreChorus ? p : "x-------..x-----x-------..x-x---", close, 0.0, chorus ? 94 : 82);
            break;
        }
        case ChordStyle::Chop: {
            static const std::vector<const char*> v = {"..x..x....x..x....x..x....x.x...", "...x..x...x.x......x..x...x..x..", "..x...x..x..x.....x...x..x..x-..", "x..x..x...x.x...x..x..x...x..x.."};
            rhythmChords(c, pl, pickOf(v, pl.rng), close, 0.0, 84);
            break;
        }
        case ChordStyle::Pulse8: {
            if (chorus || s.kind == SectionKind::PreChorus) {
                static const std::vector<const char*> v = {"x.x.x.x.x.x.x.x.x.x.x.x.x.x.x.x.", "x..x..x.x..x..x.x..x..x.x..x..x.", "x---x---x---x---x---x---x---x---"};
                rhythmChords(c, pl, pickOf(v, pl.rng), close, 0.0, 90);
            } else {
                rhythmChords(c, pl, "x---------------x---------------", close, 12.0, 76);
            }
            break;
        }
        case ChordStyle::Charcheta: {
            // La charcheta y el bajo sexto contestan al bajo: en el dos y en el tres, o partidos.
            static const std::vector<const char*> v = {"....x...x.......x...x...", "....x.x.x.......x...x.x.", "....x...x.....x.x...x...", "..x...x...x...x...x...x."};
            const auto low = [&](int i) { return stack(c.plan.chords[size_t(i)], std::max(rg.lo + 6, 50), 3, rg.hi); };
            rhythmChords(c, pl, pickOf(v, pl.rng), low, part.type == InstrumentType::Plucked ? 7.0 : 0.0, chorus ? 90 : 80);
            break;
        }
        case ChordStyle::Strum: strumPart(c, pl, lowString); break;
        case ChordStyle::Fingerpick: fingerPart(c, pl, lowString); break;
        case ChordStyle::Ballad: balladPiano(c, pl); break;
        case ChordStyle::Broken8:
        case ChordStyle::Broken16:
        case ChordStyle::Dembow: arpPart(c, pl, rg, style); break;
        case ChordStyle::Sustain:
        case ChordStyle::Whole: padPart(c, pl, rg); break;
        default: break;
    }
}

}  // namespace

void composeHarmony(Ctx& c) {
    BeatPlan& p = c.plan;
    if (c.r.noMelody) return;
    struct Job {
        Part part;
        ChordStyle style;
    };
    for (const Job j : {Job{Part::Chords, c.pal.chordStyle}, Job{Part::Pad, ChordStyle::Whole}, Job{Part::Arp, c.pal.arpStyle}}) {
        if (!hasPart(p, j.part) || j.style == ChordStyle::None) continue;
        PartPlan& part = partOf(p, j.part);
        for (size_t i = 0; i < p.sections.size(); ++i) {
            const SectionPlan& s = p.sections[i];
            const float gain = s.kind == SectionKind::Chorus ? 1.0f : (s.kind == SectionKind::Verse ? 0.90f : 0.84f);
            // La misma mano en todos los versos y en todos los estribillos.
            const uint32_t seed = mixSeed(mixSeed(c.r.seeds.harmony, c.r.seeds.idea), uint32_t(j.part) * 41u + (s.kind == SectionKind::Chorus ? 3u : 1u));
            Player pl{c, part.notes[i], i, j.part, gain, Rng(seed)};
            chordStyle(c, pl, part, j.style);
        }
    }
}

// ---- De un tono a otro ----
int turnStep(int above, int chordAbove, bool toMajor) {
    const int n = pcOf(above), root = pcOf(chordAbove);
    if (toMajor) {   // suben la tercera, la sexta y la séptima. El acorde de séptima grado se queda: en mayor también se usa, y el otro suena a error
        if (root == 1) return 0;
        return n == 3 || n == 8 || (n == 10 && root != 10) ? 1 : 0;
    }
    if (n == 4) return -1;
    if (n == 9) return root == 2 ? 0 : -1;   // el segundo grado, sin la quinta disminuida
    return n == 11 && root != 7 ? -1 : 0;    // y el quinto sigue llevando a casa
}

int semitonesTo(int from, int to) {
    const int up = pcOf(to - from);
    return up > 6 ? up - 12 : up;
}

BeatRequest inKey(const BeatRequest& r, int key, int mode) {
    const BeatPlan was = compose(r);
    const bool major = was.scale == pitch::Scale::Major, turn = mode != 0 && (mode == 1) != major;
    BeatRequest n = r;
    n.key = pcOf(key);
    n.mode = turn ? mode : major ? 1 : 2;
    if (!turn) {
        n.progression = transposed(r.progression, was.key, n.key, was.scale);
        return n;
    }
    std::vector<Chord> chords = was.chords;
    for (Chord& c : chords) {
        const int root = c.root - was.key;
        std::vector<int> tones;   // sobre la tónica
        for (int iv : compose::chordIntervals(c.quality)) tones.push_back(root + iv + turnStep(root + iv, root, mode == 1));
        const int home = tones[0];
        Quality best = tones.size() > 1 && tones[1] - home <= 3 ? Quality::Minor : Quality::Major;
        for (int q = 0; q < int(Quality::Count); ++q) {
            const std::vector<int> iv = compose::chordIntervals(Quality(q));
            if (std::equal(iv.begin(), iv.end(), tones.begin(), tones.end(), [&](int a, int b) { return a == b - home; })) best = Quality(q);
        }
        if (c.bass >= 0) c.bass = pcOf(c.bass + turnStep(c.bass - was.key, root, mode == 1));
        c.root = pcOf(was.key + home);
        c.quality = best;
    }
    n.progression = chordNames(chords, n.key - was.key);
    return n;
}

}  // namespace surge::beat
