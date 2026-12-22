// Las voces que acompañan: dobles en el estribillo, coros por terceras, ecos de la última palabra, los «ey» del género y lo
// que la letra trae entre paréntesis. La regla es no pasarse: nunca tapan una frase y no contestan a todas.
#include <algorithm>
#include <map>
#include <cmath>

#include "services/song/song_internal.h"

namespace surge::song {

namespace {

int levelOf(int asked, int usual) { return asked >= 0 ? std::min(asked, 2) : usual; }

// Solo unas sílabas de una línea (la última palabra).
SungLine cutLine(const SungLine& l, size_t from) {
    SungLine o = l;
    o.line.syllables.assign(l.line.syllables.begin() + long(from), l.line.syllables.end());
    o.notes.assign(l.notes.begin() + long(from), l.notes.end());
    o.line.asides.clear();
    const int first = o.line.syllables[0].word;
    o.line.words.assign(l.line.words.begin() + std::min(first, int(l.line.words.size())), l.line.words.end());
    for (Syllable& s : o.line.syllables) s.word -= first;
    o.line.text.clear();
    for (const std::string& w : o.line.words) o.line.text += (o.line.text.empty() ? "" : " ") + w;
    return o;
}

size_t lastWordAt(const Line& l) {
    size_t i = l.syllables.size() - 1;
    while (i > 0 && !l.syllables[i - 1].wordEnd) --i;
    // «Mi amor»: si la última palabra es una sílaba átona o va unida a otra, se coge también la de antes.
    if (i > 0 && l.syllables.size() - i == 1 && !l.syllables[i].stress) {
        --i;
        while (i > 0 && !l.syllables[i - 1].wordEnd) --i;
    }
    return i;
}

// ---- Coros ----
// La línea a una tercera (o a la nota del acorde más cercana), por encima si la voz llega o por debajo si no.
SungLine harmonize(const Stage& st, const SungLine& l, bool above) {
    SungLine o = l;
    const int from = st.sectionStart(l.section);
    for (auto& v : o.notes)
        for (SungNote& q : v) {
            const int index = st.h.indexFor(q.start - from, q.length);
            const Chord& c = st.h.chords[size_t(index)];
            const uint32_t mask = st.h.maskOver(index);
            const int dir = above ? 1 : -1;
            int best = beat::maskStep(mask, q.pitch, 2 * dir);
            // En las notas que se oyen, del acorde: a tercera o cuarta de distancia.
            if (beat::chordHas(c, q.pitch) || q.length >= beat::kTicksPerBeat)
                for (int d = 3; d <= 6; ++d)
                    if (beat::chordHas(c, q.pitch + d * dir)) {
                        best = q.pitch + d * dir;
                        break;
                    }
            q.pitch = best;
            q.velocity = std::max(40, q.velocity - 10);
        }
    o.line.asides.clear();
    return o;
}

// ---- Adornos ----
struct Filler {
    const Stage& st;
    int grid() const { return beat::kTicksPerBeat / 4; }
    // Pone 'syl' a partir de 'at' sin pasar de 'to'. Vacío si no cabe con claridad.
    std::vector<std::vector<SungNote>> put(int section, const std::vector<Syllable>& syl, int at, int to, int pitch, int velocity) const {
        const int n = int(syl.size());
        if (n == 0) return {};
        const int start = ((at + grid() - 1) / grid()) * grid();
        // Paso cómodo: corcheas o semicorcheas, lo que quede cerca de una quinta parte de segundo.
        int step = grid();
        while (st.secondsOf(step) < 0.15) step += grid();
        while (step > grid() && start + n * step > to) step -= grid();
        if (start + n * step > to || st.secondsOf(step) < kShortest) return {};
        std::vector<std::vector<SungNote>> out(syl.size());
        const Chord& c = st.chordAt(section, start);
        const int p = beat::nearestChordTone(c, pitch, st.s.low, st.s.high + 2);
        for (int i = 0; i < n; ++i) {
            SungNote q;
            q.start = start + i * step;
            q.length = i + 1 < n ? step : std::min(to - q.start, st.ticksOf(0.42));
            q.pitch = p;
            q.velocity = velocity - (syl[size_t(i)].stress ? 0 : 12);
            out[size_t(i)].push_back(q);
        }
        return out;
    }
};

Line wordLine(const std::string& w, Accent a) { return readLine(w, a); }

void swingAll(const Stage& st, std::vector<std::vector<SungNote>>& v) {
    for (auto& s : v)
        for (SungNote& q : s) {
            const int a = st.swung(q.start), b = st.swung(q.end());
            q.start = a;
            q.length = std::max(30, b - a);
        }
}

}  // namespace

Adlibs holdAdlibs(const Song& was, const std::map<std::string, const SungLine*>& same, int shift) {
    Adlibs out;
    for (const auto& [id, o] : same) {
        HeldAdlibs h;
        h.from = o->from;
        h.next = was.ticks();
        for (const SungLine& x : was.parts[0].lines)
            if (!x.empty() && x.start() > o->start()) h.next = std::min(h.next, x.start());
        for (const VoicePart& p : was.parts)
            if (p.id == "adornos")
                for (const SungLine& x : p.lines)
                    if (x.id == o->id) {
                        h.lines.push_back(x);
                        for (auto& v : h.lines.back().notes)
                            for (SungNote& q : v) q.pitch += shift;
                    }
        out[id] = std::move(h);
    }
    return out;
}

void refreshBackings(Song& s, const Song& was) {
    std::map<std::string, const SungLine*> same;
    if (!was.parts.empty() && was.request.adlibs == s.request.adlibs && was.request.accent == s.request.accent)
        for (const SungLine& l : s.parts[0].lines)
            if (const SungLine* o = was.find(l.id); o && !l.empty() && o->notes == l.notes && o->line == l.line && o->from == l.from) same[l.id] = o;
    writeBackings(s, holdAdlibs(was, same));
}

void writeBackings(Song& s, const Adlibs& held) {
    if (s.parts.empty()) return;
    // Se conservan la principal y las líneas que la letra da a los coros; lo demás se escribe de nuevo.
    std::vector<VoicePart> keep;
    std::map<std::string, std::string> mixes;
    for (VoicePart& p : s.parts) {
        if (p.id == "principal" || p.id == "coros") keep.push_back(std::move(p));
        else mixes[p.id] = p.mix;
    }
    s.parts = std::move(keep);
    const Stage st(s);
    const FlowDef& f = st.f;
    const VoicePart lead = s.parts[0];
    const int doubles = levelOf(s.request.doubles, f.doubles), harmonies = levelOf(s.request.harmonies, f.harmonies), adlibs = levelOf(s.request.adlibs, f.adlibs);
    const auto kindOf = [&](const SungLine& l) { return s.sections[size_t(l.section)].kind; };
    // Qué estribillo es cada uno (0 el primero) y cuántas líneas tiene su parte.
    std::vector<int> nth(s.sections.size(), 0);
    {
        int k = 0;
        for (size_t i = 0; i < s.sections.size(); ++i)
            if (s.sections[i].kind == SectionKind::Chorus && s.sections[i].lyric >= 0) nth[i] = k++;
    }
    std::vector<size_t> place(lead.lines.size()), count(s.sections.size(), 0);
    for (size_t i = 0; i < lead.lines.size(); ++i) place[i] = count[size_t(lead.lines[i].section)]++;

    VoicePart left{"doble-izq", "Doble izquierdo", VoiceRole::Double, -10.0f, -0.55f, {}}, right{"doble-der", "Doble derecho", VoiceRole::Double, -10.0f, 0.55f, {}};
    VoicePart high{"coro-alto", "Coro alto", VoiceRole::Harmony, -8.5f, 0.30f, {}}, low{"coro-bajo", "Coro bajo", VoiceRole::Harmony, -9.5f, -0.30f, {}};
    VoicePart extra{"adornos", "Adornos", VoiceRole::Adlib, -7.0f, 0.20f, {}};
    for (size_t i = 0; i < lead.lines.size(); ++i) {
        const SungLine& l = lead.lines[i];
        if (l.empty()) continue;
        const SectionKind k = kindOf(l);
        const bool chorus = k == SectionKind::Chorus;
        SungLine plain = l;
        plain.line.asides.clear();
        if (doubles > 0 && chorus) {
            left.lines.push_back(plain);
            right.lines.push_back(plain);
        } else if (doubles > 1 && k == SectionKind::Verse && l.delivery != Delivery::Sung && place[i] % 2 == 1) {
            // En los versos solo se remata la última palabra de las líneas que cierran.
            const SungLine cut = cutLine(l, lastWordAt(l.line));
            left.lines.push_back(cut);
            right.lines.push_back(cut);
        }
        if (harmonies > 0 && l.delivery != Delivery::Spoken) {
            const size_t total = count[size_t(l.section)];
            const bool late = place[i] * 2 >= total;
            const bool closingPre = k == SectionKind::PreChorus && place[i] + 1 == total;
            // El primer estribillo se guarda algo: los coros entran en la segunda mitad.
            const bool here = (chorus && (nth[size_t(l.section)] > 0 || late || harmonies > 1)) || closingPre || (harmonies > 1 && k == SectionKind::Bridge && late);
            if (here) {
                int top = 0, bottom = 127;
                for (const auto& v : l.notes)
                    for (const SungNote& q : v) top = std::max(top, q.pitch), bottom = std::min(bottom, q.pitch);
                const bool up = top + 4 <= s.high + 4, down = bottom - 4 >= s.low - 2;
                if (up) high.lines.push_back(harmonize(st, l, true));
                else if (down) low.lines.push_back(harmonize(st, l, false));
                if (up && down && harmonies > 1 && chorus) low.lines.push_back(harmonize(st, l, false));
            }
        }
    }
    // ---- Lo que va entre frases ----
    const Filler fill{st};
    std::vector<std::string> shouts(1);
    for (const char* c = f.adlibWords; *c; ++c) {
        if (*c == '|') shouts.emplace_back();
        else shouts.back() += *c;
    }
    const Accent accent = s.request.accent;
    int quiet = 2;   // las primeras frases van solas
    for (size_t i = 0; i < lead.lines.size(); ++i) {
        const SungLine& l = lead.lines[i];
        if (l.empty()) continue;
        const int air = st.ticksOf(0.10), end = l.end() + air;
        const int next = i + 1 < lead.lines.size() && !lead.lines[i + 1].empty() ? lead.lines[i + 1].start() : s.ticks();
        const int room = std::min(next - air, end + 2 * s.barTicks());
        Rng rng(mixSeed(s.request.seeds.parts, 0x40u + uint32_t(i)));
        const int near = l.notes.back().empty() ? (s.low + s.high) / 2 : l.notes.back().back().pitch;
        if (const auto was = held.find(l.id); was != held.end()) {
            // La línea es la de antes: lo que la acompaña también, si la siguiente no se le ha echado encima.
            const int shift = l.from - was->second.from;
            const bool roomy = next >= was->second.next + shift;
            const auto fits = [&](const SungLine& o) { return roomy || o.end() + shift <= next - air; };
            if (std::all_of(was->second.lines.begin(), was->second.lines.end(), fits)) {
                bool tail = false;
                for (const SungLine& o : was->second.lines) {
                    SungLine x = o;
                    x.id = l.id;
                    x.section = l.section;
                    x.from = l.from;
                    x.to = l.to;
                    for (auto& v : x.notes)
                        for (SungNote& q : v) q.start += shift;
                    tail = tail || x.start() >= l.end();
                    extra.lines.push_back(std::move(x));
                }
                if (!tail && quiet > 0) --quiet;
                continue;
            }
        }
        bool used = false;
        for (const Aside& a : l.line.asides) {
            SungLine o;
            o.id = l.id;
            o.section = l.section;
            o.delivery = l.delivery;
            o.line.text = a.text;
            o.line.syllables = a.syllables;
            o.from = l.from;
            o.to = l.to;
            const int n = int(a.syllables.size()), beat = beat::kTicksPerBeat;
            const bool tail = a.after + 1 >= int(l.line.syllables.size());
            if (tail) {
                o.notes = fill.put(l.section, a.syllables, end, room, near + 3, 92);
                // Si no cabe detrás, entra encima del final de la línea antes que pisar la siguiente.
                const std::vector<SungNote>& last = l.notes.back();
                if (o.notes.empty() && !last.empty()) o.notes = fill.put(l.section, a.syllables, last[0].start + st.ticksOf(0.12), room, near + 3, 90);
                if (o.notes.empty()) o.notes = fill.put(l.section, a.syllables, end, end + n * 240 + 240, near + 3, 90);
            }
            else if (a.after < 0) {
                const int before = i > 0 ? lead.lines[i - 1].end() + air : 0, need = n * std::max(240, beat / 2);
                o.notes = fill.put(l.section, a.syllables, std::max(before, l.start() - need - air), l.start(), near + 3, 90);
            }
            if (o.notes.empty() && !l.notes[size_t(std::clamp(a.after, 0, int(l.notes.size()) - 1))].empty()) {
                const SungNote& q = l.notes[size_t(std::clamp(a.after, 0, int(l.notes.size()) - 1))][0];
                const int at = a.after < 0 ? std::max(0, l.start() - n * 240) : q.start + std::min(q.length, beat / 2);
                o.notes = fill.put(l.section, a.syllables, at, at + n * beat + beat, near + 4, 88);
            }
            if (o.notes.empty()) continue;
            swingAll(st, o.notes);
            extra.lines.push_back(std::move(o));
            used = used || tail;
        }
        if (used || adlibs == 0) continue;
        if (quiet > 0) {
            --quiet;
            continue;
        }
        const double gap = st.secondsOf(room - end);
        if (gap < 0.45) continue;
        const SectionKind k = kindOf(l);
        const bool chorus = k == SectionKind::Chorus || k == SectionKind::Outro, closes = place[i] % 2 == 1 || place[i] + 1 == count[size_t(l.section)];
        // Muchos: contesta en las líneas que cierran. Pocos: cada cuatro, o al acabar la parte.
        const bool turn = adlibs > 1 ? closes : place[i] % 4 == 3 || place[i] + 1 == count[size_t(l.section)];
        if (!turn) continue;
        SungLine o;
        o.id = l.id;
        o.section = l.section;
        o.delivery = l.delivery;
        o.from = l.from;
        o.to = l.to;
        const size_t cut = lastWordAt(l.line);
        const int tailSyl = int(l.line.syllables.size() - cut);
        const bool echo = (chorus || l.delivery == Delivery::Sung ? rng.below(100) < 65 : rng.below(100) < 30) && tailSyl <= 4 && gap > 0.3 + 0.17 * tailSyl;
        if (echo) {
            const SungLine word = cutLine(l, cut);
            o.line = word.line;
            o.notes = fill.put(l.section, word.line.syllables, end, room, near, 84);
        } else {
            o.line = wordLine(shouts[size_t(rng.below(int(shouts.size())))], accent);
            o.notes = fill.put(l.section, o.line.syllables, end, room, near + (rng.below(2) ? 4 : 0), 88);
        }
        if (o.notes.empty()) continue;
        o.line.asides.clear();
        swingAll(st, o.notes);
        extra.lines.push_back(std::move(o));
    }
    for (VoicePart* p : {&left, &right, &high, &low, &extra})
        if (!p->lines.empty()) {
            for (SungLine& l : p->lines) l.edited = false, l.seed = 0, l.sung.clear();
            p->mix = mixes[p->id];
            s.parts.push_back(std::move(*p));
        }

    // ---- Dónde se canta, para que la melodía de la instrumental calle ahí ----
    std::vector<std::pair<int, int>> spans;
    for (const VoicePart& p : s.parts)
        if (p.role == VoiceRole::Lead || p.role == VoiceRole::Adlib || p.id == "coros")
            for (const SungLine& l : p.lines)
                if (!l.empty()) spans.push_back({std::max(0, l.start() - st.ticksOf(0.08)), l.end()});
    std::sort(spans.begin(), spans.end());
    std::vector<int> sung;
    const int least = st.ticksOf(0.9);   // en menos no da tiempo a contestar
    for (const auto& [a, b] : spans) {
        if (!sung.empty() && a - sung.back() < least) sung.back() = std::max(sung.back(), b);
        else sung.push_back(a), sung.push_back(b);
    }
    s.beat.sung = std::move(sung);
}

}  // namespace surge::song
