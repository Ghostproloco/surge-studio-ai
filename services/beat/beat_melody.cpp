// Melodia: un motivo corto que se repite, se responde y se remata, elegido entre muchos candidatos con criterios de
// oficio (notas del acorde en los apoyos, pasos cortos con algun salto que se resuelve, un solo punto alto, final que
// vuelve al principio). Encima, la contramelodia entra solo donde la melodia deja hueco.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>

#include "services/beat/beat_internal.h"

namespace surge::beat {

using compose::Quality;

namespace {

int pcOf(int p) { return ((p % 12) + 12) % 12; }

struct Ev {
    int step = 0, len = 1;   // semicorcheas desde el principio del tema
    int pitch = 60;
};

// ---- Lo que distingue cada manera de cantar ----
struct StyleDef {
    std::vector<const char*> open;    // compas que empieza la frase
    std::vector<const char*> close;   // compas que la cierra (deja aire al final)
    float stepRatio;                  // cuantos movimientos son de grado
    int rangeLo, rangeHi;             // amplitud en semitonos
    int repeat;                       // notas iguales seguidas que se admiten
    bool colour;                      // novenas y oncenas en los apoyos
    double perBar;                    // notas por compas que le van
};
const StyleDef& styleDef(MelodyStyle s, bool wide, bool three) {
    static const StyleDef bells = {
        {"x-x-x---x-x-x---", "x---x-x-x---x---", "x-----x-x-----x-", "x-x---x-x---x-x-", "x---x---x-x-x-x-", "..x-x-x---x-x---", "x-x-x-x-x---x---"},
        {"x-------x-x-x---", "x-x-x-------....", "x---x-------....", "x-----x-x-------", "x-x-x-x-x-------", "x---------x-x-x-"},
        0.50f, 7, 14, 2, false, 5.0};
    static const StyleDef riffWide = {  // 140: a corcheas
        {"x-x-..x-x-..x-x-", "x---x-x-..x-x---", "x-x-x---..x-x-x-", "x-..x-x-..x-x-..", "x---..x-x---..x-", "x-x-x-..x---x-.."},
        {"x---x-------....", "x-x-..x-........", "x-..x-x-x---....", "x---..x-x-------", "x-x-x-x-........"},
        0.42f, 3, 9, 4, false, 4.6};
    static const StyleDef riff = {
        {"x..x..x.x..x..x.", "x.x..x.x..x.x...", "x..x..x.....x.x.", "..x..x..x.x.x...", "x.xx..x.x..x....", "x...x..x..x.x...", "x..x.xx...x.x.x.", "x.x.x..x..x..x.."},
        {"x..x..x...x.....", "x..x..x.x.......", "x.x..x..x.......", "..x..x..x.......", "x..x....x.x.x...", "x...x..x........"},
        0.42f, 3, 9, 4, false, 5.2};
    static const StyleDef vocal = {
        {"x-----x-x---x---", "..x-x-x---x-----", "x---x---x-----x-", "x---x-x-x---x-x-", "....x-x-x-x-x---", "x-x-x-----x-x---", "x-----x---x-x-x-"},
        {"x-------x---....", "x---x-------....", "x-x-x-------....", "x-----x-x-------", "..x-x-----......", "x---x-x---------"},
        0.62f, 7, 12, 3, false, 4.2};
    static const StyleDef sparse = {
        {"x---..x-x-------", "......x-x-x-----", "....x---x-x-....", "..x-x-----x-....", "x-x-x---......x-", "x-----x-x---...."},
        {"x-------........", "x-x-x---........", "..x-x-----......", "........x-x-x---", "x---x---........"},
        0.46f, 5, 14, 2, true, 3.4};
    static const StyleDef flowing = {
        {"x-------x---x---", "x-----x-x-------", "x---x---x-------", "x-----------x-x-", "....x---x---x---", "x-------x-----x-"},
        {"x-------x-------", "x-----------....", "x-----x-x-------", "x---x-----------"},
        0.60f, 8, 16, 2, true, 3.0};
    static const StyleDef requinto = {
        {"x-x-x-x-x-x-", "x-xxx-x-x-x-", "x-x-x-xxx-x-", "x---x-x-xxx-", "..x-x-xxx-x-", "xxx-x-x-x---", "x-x-x---x-x-"},
        {"x---x-------", "x-x-x-------", "x-xxx-------", "x-x-x-x-x---", "x---x---x---"},
        0.66f, 9, 19, 3, false, 5.4};
    if (three) return requinto;
    switch (s) {
        case MelodyStyle::Bells: return bells;
        case MelodyStyle::Riff: return wide ? riffWide : riff;
        case MelodyStyle::Sparse: return sparse;
        case MelodyStyle::Flowing: return flowing;
        default: return vocal;
    }
}

// Un motivo: ritmo y dibujo (grados desde su primera nota). Al repetirse sobre otro acorde se conserva el dibujo.
struct Motif {
    std::vector<int> step, len, deg;
    int steps = 32;
};

Motif makeMotif(Rng& r, const StyleDef& d, int bars, int barSteps, bool cadence, float lean) {
    Motif m;
    m.steps = bars * barSteps;
    std::string cells;
    for (int b = 0; b < bars; ++b) {
        const auto& pool = b + 1 == bars && (bars > 1 || cadence) ? d.close : d.open;
        cells += pool[size_t(r.below(int(pool.size())))];
    }
    for (int k = 0; k < int(cells.size()); ++k)
        if (cells[size_t(k)] == 'x') {
            int len = 1;
            while (k + len < int(cells.size()) && cells[size_t(k + len)] == '-') ++len;
            m.step.push_back(k);
            m.len.push_back(len);
        }
    // Dibujo: paseo con inercia. Tras un salto se vuelve en sentido contrario.
    int deg = 0, dir = r.unit() < 0.5f + lean ? 1 : -1, last = 0;
    for (size_t i = 0; i < m.step.size(); ++i) {
        if (i) {
            const int roll = r.below(100);
            int mv = roll < 16 ? 0 : (roll < 62 ? 1 : (roll < 84 ? 2 : (roll < 95 ? 3 : 4)));
            if (std::abs(last) >= 3) {
                dir = last > 0 ? -1 : 1;
                mv = std::min(mv, 2);
            } else if (r.below(100) < 34) {
                dir = -dir;
            }
            if (std::abs(deg + dir * mv) > 6) dir = -dir;
            last = dir * mv;
            deg += last;
        }
        m.deg.push_back(deg);
    }
    return m;
}

struct Theme {
    std::vector<Ev> notes;
    int steps = 128;            // lo que dura
    int slot = 32;              // lo que dura cada frase
    double score = -1e9;
};

struct Writer {
    const Ctx& c;
    const StyleDef& d;
    int lo, hi, center;
    bool colour;

    bool goodOnBeat(const Chord& ch, int p) const {
        if (chordHas(ch, p)) return true;
        if (!colour) return false;
        const int rel = pcOf(p - ch.root);
        return c.inScale(p) && (rel == 2 || rel == 9 || (rel == 5 && ch.quality != Quality::Major && ch.quality != Quality::Maj7));
    }
    // Escribe el motivo desde el paso 'at' del tema, con el punto de partida cerca de 'anchor'.
    void put(const Motif& m, int at, int anchor, std::vector<Ev>& out) const {
        if (m.step.empty()) return;
        const Chord& first = c.chordAt((at + m.step[0]) * c.step);
        const int start = nearestChordTone(first, anchor, lo, hi);
        for (size_t i = 0; i < m.step.size(); ++i) {
            const int st = at + m.step[i];
            const Chord& ch = c.chordAt(st * c.step);
            const uint32_t mask = localMask(c, ch);
            int p = maskStep(mask, maskSnap(mask, start), m.deg[i]);
            while (p > hi) p -= 12;
            while (p < lo) p += 12;
            const bool strong = st % 8 == 0 || m.len[i] >= 4 || (c.steps == 12 && st % 12 == 0);
            if (strong && !goodOnBeat(ch, p)) {
                const int q = nearestChordTone(ch, p, lo, hi);
                if (std::abs(q - p) <= 3) p = q;
            }
            out.push_back({st, m.len[i], p});
        }
    }
};

double scoreTheme(const Ctx& c, const Theme& t, const StyleDef& d, const Writer& w, int slots) {
    const std::vector<Ev>& v = t.notes;
    if (v.size() < 4) return -1e6;
    double s = 0;
    int steps = 0, moves = 0, run = 1, top = 0, bottom = 200, tops = 0;
    uint32_t classes = 0;
    for (size_t i = 0; i < v.size(); ++i) {
        const Chord& ch = c.chordAt(v[i].step * c.step);
        const int p = v[i].pitch;
        const double weight = v[i].step % 8 == 0 ? 2.0 : (v[i].step % 4 == 0 ? 1.0 : 0.35);
        const double dur = std::min(2.0, v[i].len / 4.0 + 0.25);
        s += (chordHas(ch, p) ? 1.0 : (w.goodOnBeat(ch, p) ? 0.5 : -1.0)) * weight * dur * 0.8;
        // Un semitono por encima de una nota del acorde, mantenido, muerde.
        if (!chordHas(ch, p) && chordHas(ch, p - 1) && v[i].len >= 4) s -= 2.5;
        classes |= 1u << pcOf(p);
        top = std::max(top, p);
        bottom = std::min(bottom, p);
        if (!i) continue;
        const int mv = p - v[i - 1].pitch, a = std::abs(mv);
        ++moves;
        if (a == 0) {
            if (++run > d.repeat) s -= 1.2;
        } else {
            run = 1;
        }
        if (a >= 1 && a <= 2) ++steps;
        if (a == 6) s -= 1.6;
        if (a > 7 && a != 12) s -= a >= 10 ? 3.0 : 1.0;
        if (a > 12) s -= 6.0;
        if (i + 1 < v.size() && a >= 5) {
            const int nx = v[i + 1].pitch - p;
            s += (nx == 0 || (nx > 0) != (mv > 0)) && std::abs(nx) <= 4 ? 0.5 : -0.9;
        }
    }
    for (const Ev& e : v)
        if (e.pitch == top) ++tops;
    const double ratio = moves ? double(steps) / moves : 0.0;
    s -= 9.0 * (ratio > d.stepRatio ? ratio - d.stepRatio : d.stepRatio - ratio);
    const int range = top - bottom;
    if (range < d.rangeLo) s -= 1.1 * (d.rangeLo - range);
    if (range > d.rangeHi) s -= 0.9 * (range - d.rangeHi);
    // En su sitio: ni metida entre los acordes ni colgada arriba del todo.
    double sum = 0;
    for (const Ev& e : v) sum += e.pitch;
    s -= 0.5 * std::max(0.0, std::fabs(sum / double(v.size()) - w.center) - 2.0);
    // Un punto alto claro: que no aparezca en todas partes.
    s += tops <= std::max(1, slots / 2) ? 2.0 : -0.4 * (tops - slots / 2);
    int distinct = 0;
    for (int k = 0; k < 12; ++k) distinct += int((classes >> k) & 1u);
    if (distinct < 3) s -= 3.0;
    if (distinct > 6) s -= 0.8 * (distinct - 6);
    // El final descansa y deja cerca el principio de la vuelta siguiente.
    const Chord& endCh = c.chordAt(v.back().step * c.step);
    s += pcOf(v.back().pitch) == pcOf(endCh.root) ? 1.5 : (chordHas(endCh, v.back().pitch) ? 1.0 : -2.0);
    if (std::abs(v.front().pitch - v.back().pitch) <= 5) s += 1.0;
    // El ambiente: lo triste y lo oscuro bajan; lo alegre y lo epico suben y abren.
    const int drift = v.back().pitch - v.front().pitch;
    const bool low = moodIs(c.r, Mood::Dark) || moodIs(c.r, Mood::Sad);
    const bool up = moodIs(c.r, Mood::Happy) || moodIs(c.r, Mood::Epic) || moodIs(c.r, Mood::Party);
    if (low && drift < 0) s += 1.2;
    if (up && drift > 0) s += 0.8;
    if (moodIs(c.r, Mood::Epic) && range >= 10) s += 1.2;
    if (moodIs(c.r, Mood::Aggressive) && range <= 8) s += 1.0;
    // La sexta bemol que cae a la quinta es el color de lo oscuro en menor.
    if (low && c.plan.scale == pitch::Scale::Minor)
        for (size_t i = 1; i < v.size(); ++i)
            if (pcOf(v[i - 1].pitch - c.plan.key) == 8 && pcOf(v[i].pitch - c.plan.key) == 7) s += 0.5;
    const double perBar = double(v.size()) * c.steps / t.steps;
    const double wanted = d.perBar + c.r.density * 1.1;
    s -= 0.7 * (perBar > wanted ? perBar - wanted : wanted - perBar);
    return s;
}

// Compone el tema (ocho compases o lo que pida la vuelta de acordes).
Theme makeTheme(const Ctx& c, const std::string& preset, MelodyStyle style, uint32_t seed) {
    const bool three = c.steps == 12, wide = c.plan.bpm >= 118 || three;
    const StyleDef& d = styleDef(style, wide, three);
    const SoundRange& rg = rangeOf(preset);
    const int loopBars = std::max(1, c.loopTicks() / c.bar);
    int bars = loopBars;
    while (bars < 8) bars += loopBars;
    const int motifBars = style == MelodyStyle::Riff && !wide ? 1 : (c.plan.bpm < 84 ? 1 : 2);
    const int slot = motifBars * c.steps, slots = std::max(1, bars / motifBars);
    const int center = c.leadCenter;
    const Writer w{c, d, std::max(rg.lo, center - 11), std::min(rg.hi, center + 11), center, d.colour || c.g.genre == Genre::RnB};
    Rng r(mixSeed(seed, 0x3E10D));
    const float lean = moodIs(c.r, Mood::Happy) || moodIs(c.r, Mood::Epic) ? 0.15f : (moodIs(c.r, Mood::Sad) || moodIs(c.r, Mood::Dark) ? -0.15f : 0.0f);
    // Letras: a motivo, A el mismo con otro final, b contraste, c cierre.
    static const char* const forms[] = {"aAab", "abac", "aabA", "aAbc", "aaAc"};
    const std::string form = forms[r.below(5)];
    Theme best;
    for (int k = 0; k < 180; ++k) {
        Theme t;
        t.steps = bars * c.steps;
        t.slot = slot;
        const Motif a = makeMotif(r, d, motifBars, c.steps, false, lean);
        Motif a2 = a;
        // A: el mismo motivo y la cola cambiada.
        for (size_t i = a2.deg.size() - std::min<size_t>(2, a2.deg.size()); i < a2.deg.size(); ++i) a2.deg[i] += r.below(2) ? 1 : -1;
        const Motif b = makeMotif(r, d, motifBars, c.steps, false, lean);
        const Motif z = makeMotif(r, d, motifBars, c.steps, true, -0.1f);
        const int anchor = center + r.below(9) - 4, anchorB = anchor + (r.below(2) ? 4 : -3);
        for (int sl = 0; sl < slots; ++sl) {
            const char f = form[size_t(sl % 4)];
            const Motif& m = f == 'a' ? a : (f == 'A' ? a2 : (f == 'b' ? b : z));
            // En una vuelta larga, la segunda mitad cierra distinto.
            w.put(slots > 4 && sl == slots - 1 ? z : m, sl * slot, f == 'b' ? anchorB : anchor, t.notes);
        }
        std::erase_if(t.notes, [&](const Ev& e) { return e.step >= t.steps; });
        t.score = scoreTheme(c, t, d, w, slots);
        if (t.score > best.score) best = std::move(t);
    }
    return best;
}

// ---- Del tema a cada seccion ----
struct LeadPlay {
    Ctx& c;
    const Theme& t;
    const PartPlan& part;
    bool holds;
    Rng rng;

    int velocity(int step, float gain) {
        const int base = step % 8 == 0 ? 100 : (step % 4 == 0 ? 93 : 84);
        return int(float(base) * gain) + rng.below(9) - 4;
    }
    // 'keep' decide que notas del tema suenan (paso dentro del tema, numero de frase).
    template <class Keep>
    void write(std::vector<Note>& out, size_t si, Part who, float gain, int transpose, Keep keep) {
        const SectionPlan& s = c.plan.sections[si];
        const int total = s.bars * c.steps;
        std::vector<Note> own;
        for (int base = 0; base < total; base += t.steps)
            for (const Ev& e : t.notes) {
                const int st = base + e.step;
                if (st >= total || !plays(c, who, si, st / c.steps) || !keep(st, e.step / t.slot, base / t.steps)) continue;
                const int len = std::min(e.len, total - st) * c.step;
                addNote(own, st * c.step, holds ? std::max(c.step / 2, len - c.step / 6) : len, e.pitch + transpose, velocity(st, gain));
            }
        // En los instrumentos que ligan (flauta, solista), los pasos cortos van sin separar.
        if (holds)
            for (size_t i = 0; i + 1 < own.size(); ++i) {
                const int next = own[i + 1].start, gap = next - (own[i].start + own[i].length);
                if (gap >= 0 && gap <= c.step / 2 && std::abs(own[i + 1].pitch - own[i].pitch) <= 2 && own[i + 1].pitch != own[i].pitch)
                    own[i].length = next - own[i].start + c.step / 8;
            }
        out.insert(out.end(), own.begin(), own.end());
    }
};

// Adornos: apoyatura cromatica muy corta antes de una nota larga (requinto, flauta, trompeta, acordeon).
void ornaments(Ctx& c, std::vector<Note>& v, Rng& rng, int chance) {
    const int g = msTicks(c, 55);
    std::vector<Note> extra;
    for (size_t i = 0; i < v.size(); ++i) {
        if (v[i].length < c.step * 3 || v[i].start < g * 2 || rng.below(100) >= chance) continue;
        const bool room = i == 0 || v[i - 1].start + g * 2 < v[i].start;
        if (!room) continue;
        const int at = v[i].start - g;
        if (i && v[i - 1].start + v[i - 1].length > at) v[i - 1].length = std::max(g, at - v[i - 1].start);
        const int p = v[i].pitch - 1;
        addNote(extra, at, g, p, v[i].velocity - 22, !c.allowed(p, c.chordAt(at)));
    }
    v.insert(v.end(), extra.begin(), extra.end());
}

// Segunda voz por terceras (o sextas) por debajo, como dos requintos o dos trompetas.
void secondVoice(Ctx& c, std::vector<Note>& v, int lo) {
    std::vector<Note> extra;
    for (const Note& n : v) {
        if (n.chromatic || n.length < c.step) continue;
        const Chord& ch = c.chordAt(n.start);
        const uint32_t m = localMask(c, ch);
        int p = maskStep(m, n.pitch, -2);
        if (n.pitch - p > 4 || (n.length >= c.step * 4 && !chordHas(ch, p) && chordHas(ch, n.pitch))) p = nearestChordTone(ch, n.pitch - 5, n.pitch - 9, n.pitch - 3);
        if (p < lo || p >= n.pitch) continue;
        addNote(extra, n.start, n.length, p, n.velocity - 14);
    }
    v.insert(v.end(), extra.begin(), extra.end());
}

void leadPart(Ctx& c, const Theme& t) {
    BeatPlan& p = c.plan;
    PartPlan& part = partOf(p, Part::Lead);
    const SoundRange& rg = rangeOf(part.preset);
    const Genre g = c.g.genre;
    for (size_t i = 0; i < p.sections.size(); ++i) {
        const SectionPlan& s = p.sections[i];
        LeadPlay lp{c, t, part, rg.holds, Rng(mixSeed(c.r.seeds.melody, uint32_t(s.kind) * 77u + uint32_t(s.nth)))};
        std::vector<Note>& out = part.notes[i];
        const auto all = [](int, int, int) { return true; };
        if (!c.r.sung.empty() && s.kind == SectionKind::Verse) {
            lp.write(out, i, Part::Lead, 0.84f, 0, all);   // con una voz de verdad, el hueco lo marca ella
        } else if (s.kind == SectionKind::Verse && g != Genre::Ballad) {
            // Pregunta de la melodia y hueco para la voz: solo las frases pares y con menos notas.
            const bool answer = g == Genre::Corrido;
            lp.write(out, i, Part::Lead, 0.84f, 0, [&](int st, int slot, int) {
                if (answer) return slot % 2 == 1;
                return slot % 2 == 0 && (st % 4 == 0 || c.r.density > 0 || t.notes.size() < 20);
            });
        } else if (s.kind == SectionKind::Outro) {
            lp.write(out, i, Part::Lead, 0.82f, 0, [&](int st, int, int) { return st < s.bars * c.steps - c.steps / 2; });
        } else {
            lp.write(out, i, Part::Lead, s.kind == SectionKind::Chorus ? 1.0f : 0.88f, 0, all);
        }
        Rng o(mixSeed(c.r.seeds.melody, 0x0F + uint32_t(i)));
        const bool sung = part.type == InstrumentType::Wind || part.preset == "requinto" || part.preset == "guitarra_romantica";
        if (sung) ornaments(c, out, o, g == Genre::Corrido ? 22 : 12);
        const bool big = s.kind == SectionKind::Chorus && (s.nth > 0 || g == Genre::Corrido);
        if (big && (part.preset == "requinto" || part.preset == "trompeta" || part.preset == "acordeon")) secondVoice(c, out, rg.lo);
        // El ultimo estribillo dobla a la octava los sonidos que se apagan solos.
        if (big && !rg.holds && part.preset != "requinto" && c.r.energy >= 0) {
            const size_t n = out.size();
            for (size_t k = 0; k < n; ++k) {
                const int q = out[k].pitch + 12 <= rg.hi ? out[k].pitch + 12 : out[k].pitch - 12;
                addNote(out, out[k].start, out[k].length, q, out[k].velocity - 26, out[k].chromatic);
            }
        }
        leaveRoom(c, out, i);
    }
}

// ---- Contramelodia ----
// Los instrumentos que mantienen llevan notas guia (terceras y septimas que se enlazan por grados); los que se apagan
// contestan en los huecos con el final de la frase anterior.
void counterPart(Ctx& c, const Theme& t, bool leadSounds) {
    BeatPlan& p = c.plan;
    PartPlan& part = partOf(p, Part::Counter);
    const SoundRange& rg = rangeOf(part.preset);
    const int leadCenter = [&] {
        int s = 0;
        for (const Ev& e : t.notes) s += e.pitch;
        return t.notes.empty() ? 72 : s / int(t.notes.size());
    }();
    // Por debajo de la melodia si es grave o por encima si es aguda: nunca encima de ella.
    int center = (rg.leadLo + rg.leadHi) / 2;
    if (std::abs(center - leadCenter) < 5) center = center + 7 <= rg.hi - 5 && center >= leadCenter ? leadCenter + 8 : leadCenter - 8;
    center = std::clamp(center, rg.lo + 4, rg.hi - 4);

    // Notas guia: una por acorde, la tercera o la septima mas cercana a la anterior.
    std::vector<int> guide;
    int prev = center;
    for (const Chord& ch : p.chords) {
        const std::vector<int> iv = compose::chordIntervals(ch.quality);
        int best = prev, cost = 1000;
        for (size_t k = 1; k < iv.size(); ++k) {
            for (int q = center - 9; q <= center + 9; ++q) {
                if (pcOf(q) != pcOf(ch.root + iv[k]) || q < rg.lo + 1 || q > rg.hi - 1) continue;
                const int co = std::abs(q - prev) * 3 + std::abs(q - center) + (k == 2 ? 3 : 0);
                if (co < cost) {
                    cost = co;
                    best = q;
                }
            }
        }
        guide.push_back(best);
        prev = best;
    }
    Rng rng(mixSeed(c.r.seeds.melody, 0xC0));
    const int late = rng.below(3);    // entra en el uno, en el dos o en el tres
    std::vector<bool> busy(size_t(t.steps) + 1, false);
    for (const Ev& e : t.notes)
        for (int k = 0; k < e.len && e.step + k < t.steps; ++k) busy[size_t(e.step + k)] = true;

    for (size_t si = 0; si < p.sections.size(); ++si) {
        const SectionPlan& s = p.sections[si];
        std::vector<Note>& out = part.notes[si];
        const float gain = s.kind == SectionKind::Chorus ? 1.0f : 0.86f;
        const int total = s.bars * c.steps;
        Rng r(mixSeed(c.r.seeds.melody, 0xC5 + uint32_t(s.kind) * 9u));
        if (rg.holds) {
            for (int bar = 0; bar < s.bars;) {
                const int tick = bar * c.bar, ci = c.chordIndexAt(tick);
                const int bars = std::max(1, p.chordTicks[size_t(ci)] / c.bar);
                if (!plays(c, Part::Counter, si, bar)) {
                    ++bar;
                    continue;
                }
                const int off = late * kTicksPerBeat;
                const int len = std::min(bars, s.bars - bar) * c.bar - off;
                const int here = guide[size_t(ci)], next = guide[(size_t(ci) + 1) % guide.size()];
                const uint32_t m = localMask(c, p.chords[size_t(ci)]);
                // Si el acorde dura, la segunda mitad se mueve hacia la nota que viene.
                const int tail = len >= c.bar && std::abs(next - here) >= 2 ? c.bar / 2 : 0;
                addNote(out, tick + off, len - tail - c.step / 4, here, int(84 * gain) + r.below(7) - 3);
                if (tail) {
                    int pass = maskStep(m, here, next > here ? 1 : -1);
                    if (pass < rg.lo || pass > rg.hi) pass = here;
                    addNote(out, tick + off + len - tail, tail - c.step / 4, pass, int(76 * gain) + r.below(7) - 3);
                }
                bar += bars;
            }
            continue;
        }
        // Ecos en los huecos de la melodia.
        const size_t before = out.size();
        for (int st = 0; st < total;) {
            const int k = st % t.steps;
            if (busy[size_t(k)] && leadSounds) {
                ++st;
                continue;
            }
            int len = 0;
            while (st + len < total && len < c.steps && (!busy[size_t((k + len) % t.steps)] || !leadSounds)) ++len;
            if (len >= 4 && plays(c, Part::Counter, si, st / c.steps) && (st / c.steps) % 2 == 1) {
                const int n = std::min(3, len / 2), gapStep = c.plan.bpm >= 118 ? 2 : 1;
                int q = guide[size_t(c.chordIndexAt(st * c.step))];
                const int dir = r.below(2) ? 1 : -1;
                const int from = st + len - n * gapStep - 1;
                for (int j = 0; j < n; ++j) {
                    const int at = (from + j * gapStep) * c.step;
                    const Chord& ch = c.chordAt(at);
                    q = j == 0 ? nearestChordTone(ch, q, rg.lo, rg.hi) : maskStep(localMask(c, ch), q, dir);
                    if (q < rg.lo || q > rg.hi) q = nearestChordTone(ch, q, rg.lo, rg.hi);
                    if (j + 1 == n) q = nearestChordTone(ch, q, rg.lo, rg.hi);
                    addNote(out, at, c.step * (j + 1 == n ? 4 : 2), q, int((82 - j * 5) * gain));
                }
            }
            st += std::max(1, len);
        }
        // Una melodia sin apenas huecos: la contramelodia dobla sus apoyos una octava por encima, como un brillo.
        if (out.size() - before < size_t(std::max(2, s.bars / 4))) {
            out.resize(before);
            for (int base = 0; base < total; base += t.steps)
                for (const Ev& e : t.notes) {
                    const int st = base + e.step;
                    if (st >= total || e.step % 8 != 0 || !plays(c, Part::Counter, si, st / c.steps)) continue;
                    int q = e.pitch + 12;
                    while (q > rg.hi) q -= 12;
                    while (q < rg.lo) q += 12;
                    addNote(out, st * c.step, std::max(e.len, 4) * c.step, q, int((st % (c.steps * 2) == 0 ? 84 : 72) * gain));
                }
        }
        leaveRoom(c, out, si);   // las notas guia de los instrumentos que mantienen si pueden ir debajo de la voz
    }
}

}  // namespace

// Sitio para la voz: donde se canta, la melodia calla; en los huecos que dejan sitio contesta.
void leaveRoom(const Ctx& c, std::vector<Note>& v, size_t section) {
    const std::vector<int>& sung = c.r.sung;
    if (sung.size() < 2) return;
    const int base = c.plan.sections[section].firstBar * c.bar, margin = c.step;
    std::map<size_t, std::vector<Note>> gaps;   // notas de cada hueco entre frases
    for (Note n : v) {
        const int at = base + n.start;
        size_t gap = 0;
        bool over = false;
        for (size_t i = 0; i + 1 < sung.size() && !over; i += 2) {
            const int from = sung[i] - margin;
            over = at >= from && at < sung[i + 1];
            if (at < from) n.length = std::min(n.length, from - at);
            if (at >= sung[i + 1]) gap = i / 2 + 1;
        }
        if (!over && n.length >= c.step / 2) gaps[gap].push_back(n);
    }
    v.clear();
    for (const auto& [gap, notes] : gaps) {
        // Una nota suelta entre dos frases no contesta: molesta.
        const bool between = gap > 0 && gap * 2 < sung.size();
        if (between && notes.size() < 2 && sung[gap * 2] - sung[gap * 2 - 1] < 2 * c.bar) continue;
        v.insert(v.end(), notes.begin(), notes.end());
    }
}

void placeLead(Ctx& c) {
    const bool lead = hasPart(c.plan, Part::Lead);
    if (!lead && !hasPart(c.plan, Part::Counter)) return;
    const SoundRange& rg = rangeOf(partOf(c.plan, lead ? Part::Lead : Part::Counter).preset);
    int center = (rg.leadLo + rg.leadHi) / 2 + (moodIs(c.r, Mood::Dark) ? -2 : 0) + (moodIs(c.r, Mood::Happy) ? 2 : 0);
    // La melodia va por encima de los acordes: si el instrumento tiene sitio, sube hasta separarse de ellos.
    if (hasPart(c.plan, Part::Chords) && c.pal.chordStyle != ChordStyle::Charcheta && !c.voicings.empty()) {
        int top = 0;
        for (const std::vector<int>& v : c.voicings) top += v.back();
        center = std::max(center, std::min(top / int(c.voicings.size()) + 4, rg.hi - 8));
    }
    c.leadCenter = center;
}

void composeMelody(Ctx& c) {
    BeatPlan& p = c.plan;
    if (c.r.noMelody) return;
    const bool lead = hasPart(p, Part::Lead), counter = hasPart(p, Part::Counter);
    if (!lead && !counter) return;
    const std::string preset = lead ? partOf(p, Part::Lead).preset : partOf(p, Part::Counter).preset;
    const Theme t = makeTheme(c, preset, c.pal.melody, c.r.seeds.melody);
    if (lead) leadPart(c, t);
    if (counter) counterPart(c, t, lead);
}

}  // namespace surge::beat
