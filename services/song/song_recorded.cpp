// La voz de la persona encima de la canción: la que ha grabado o traído, no la que canta el programa.
//
// La melodía de guía dice dónde empieza y acaba cada verso. Con eso se sabe qué tiene cantado y, cuando la canción cambia (otro tempo, una estrofa menos, de
// vuelta a la forma de la letra), cada frase se va con su verso. La voz se parte entre frase y frase, por donde calla, y nunca dentro de una. Lo que se dice
// donde no hay letra (la intro, el final) es de esa parte. Nada se borra: lo de los versos que ya no están queda aparte, en una pista callada, y si el verso
// vuelve, vuelve con él. Y lo que se recorta porque dos frases se montan se devuelve en cuanto cabe.
#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <tuple>

#include "engine/rendering/render_graph.h"
#include "dsp/analysis/tempo_key.h"
#include "dsp/pitch/pitch.h"
#include "engine/timeline/clip_stretch.h"
#include "engine/timeline/edit_time.h"
#include "services/compose/compose.h"
#include "services/producer/producer.h"
#include "services/song/song_internal.h"
#include "services/stretch/clip_render.h"
#include "services/util/paths.h"

namespace surge::song {

namespace {

TrackRole roleOf(const Track& t) { return t.role == TrackRole::Other ? guessRoleFromName(t.name) : t.role; }
// De la persona: ni la instrumental, ni la melodía de guía, ni lo que ya se apartó.
bool own(const Project& p, const Track& t) {
    return t.id != p.song.melodyId && t.id != p.song.choirId && !edit::setAside(p, t) && std::none_of(p.beat.tracks.begin(), p.beat.tracks.end(), [&](const auto& x) { return x.second == t.id; });
}
// Una voz, o algo que no se sabe qué es: se parte entre frases. Lo demás (una guitarra, unas palmas), por compases.
bool byPhrases(const Track& t) {
    const TrackRole r = roleOf(t);
    return !t.isInstrument() && (isVocalRole(r) || r == TrackRole::Other);
}

// Lo fuerte que suena esa pista en cada centésima, de 'from' a 'to' (potencia media). Vacío si falta algún audio.
std::vector<double> powerOf(const Project& p, const MediaPool& pool, const Track& t, int64_t from, int64_t to) {
    const int64_t step = std::max(1, p.sampleRate / 100);
    std::vector<double> v(size_t(std::max<int64_t>(0, to - from) / step + 1), 0.0);
    for (const Clip& c : t.clips) {
        if (c.muted || c.midi || c.end() <= from || c.start >= to || sungHere(p, t, c)) continue;
        const auto m = pool.get(edit::stretchSource(c));
        if (!m || !m->buffer) return {};
        for (size_t i = 0; i < v.size(); ++i) {
            const int64_t a = std::max(from + int64_t(i) * step, c.start), b = std::min(from + int64_t(i + 1) * step, c.end());
            if (b <= a) continue;
            const edit::SourceRange r = edit::sourceRange(c, a, b);
            double sum = 0;
            int n = 0;
            for (const auto& ch : m->buffer->channels)
                for (int64_t q = r.start; q < std::min(r.start + r.length, m->buffer->frames); q += 4, ++n) sum += double(ch[size_t(q)]) * double(ch[size_t(q)]);
            if (n) v[i] += sum / n;
        }
    }
    return v;
}

// Dónde cortar entre la frase que acaba en 'end' y la que empieza en 'next'. En 'bar' si cae en el hueco, dejando que la de antes suelte su última nota y que la
// de después coja aire. Y si se puede oír, donde de verdad calla: nadie canta clavado a la guía.
int64_t restAt(const Project& p, const MediaPool* pool, const Track& t, int64_t end, int64_t next, int64_t bar) {
    const int64_t rate = p.sampleRate, lo = end + rate / 5, hi = next - rate / 4;
    const int64_t want = lo <= hi ? std::clamp(bar, lo, hi) : end + (next - end) * 35 / 100;
    if (!pool) return want;
    const bool tight = next - end < rate / 5;
    const int64_t from = std::max<int64_t>(0, std::min(end, want) - (tight ? rate / 12 : 0)), to = std::max(next - rate / 25, want) + (tight ? rate / 25 : 0), step = std::max<int64_t>(1, rate / 100);
    const std::vector<double> v = powerOf(p, *pool, t, from, to);
    if (v.size() < 3) return want;
    const auto around = [&](size_t i) { return (v[i > 0 ? i - 1 : 0] + v[i] + v[std::min(i + 1, v.size() - 1)]) / 3; };
    size_t best = std::min(size_t(std::max<int64_t>(0, want - from) / step), v.size() - 1);
    double low = around(best);
    if (low < 1e-7) return want;
    for (size_t i = 0; i < v.size(); ++i)
        if (around(i) < 0.25 * low) low = around(i), best = i;
    for (size_t i = 0; i < v.size(); ++i)   // de los que callan igual, el más cercano
        if (around(i) <= 2 * low && std::llabs(from + int64_t(i) * step - want) < std::llabs(from + int64_t(best) * step - want)) best = i;
    const int64_t found = from + int64_t(best) * step + step / 2;
    return std::llabs(found - want) <= step ? want : found;
}

const SungLine* lineOf(const Song& s, const std::string& id) {
    for (const VoicePart& v : s.parts)
        if (&v == &s.parts[0] || v.id == "coros")
            for (const SungLine& l : v.lines)
                if (l.id == id && !l.empty()) return &l;
    return nullptr;
}
std::vector<const SungLine*> versesOf(const Song& s) {
    std::vector<const SungLine*> out;
    for (const VoicePart& v : s.parts)
        if (&v == &s.parts[0] || v.id == "coros")
            for (const SungLine& l : v.lines)
                if (!l.empty()) out.push_back(&l);
    std::stable_sort(out.begin(), out.end(), [](const SungLine* a, const SungLine* b) { return a->start() < b->start(); });
    return out;
}

// "Verso 1", "Estribillo 2": las que se repiten llevan su número, como en la regla.
std::string partName(const Song& s, int section) {
    const SongSection& x = s.sections[size_t(section)];
    int all = 0, nth = 0;
    for (size_t i = 0; i < s.sections.size(); ++i)
        if (s.sections[i].name == x.name) ++all, nth += int(i) <= section;
    return all > 1 ? x.name + " " + std::to_string(nth) : x.name;
}
std::string withThe(const std::string& part) { return (part.rfind("Intro", 0) == 0 ? "la " : "el ") + part; }
// "…dormirme": el final de un verso.
std::string tailOf(const Line& l) { return "…" + (l.words.empty() ? l.text : l.words.back()); }

// Un punto de la línea de tiempo en el audio de ese clip, y al revés: no cambia aunque el clip se estire, se mueva o se parta.
int64_t sourceAt(const Clip& c, int64_t pos) { return edit::sourceRange(c, pos, pos + 1).start; }
int64_t placeOfSource(const Clip& c, int64_t at) {
    const edit::SourceRange r = edit::sourceRange(c, c.start, c.end());
    const double k = double(c.length) / double(std::max<int64_t>(1, r.length));
    const int64_t by = std::llround(double(at - r.start) * k);
    return c.stretch.reverse ? c.end() - by : c.start + by;
}

// Las partes sin letra (la intro, el final, un solo), donde están ahora. Con las partes movidas, lo dicen las marcas.
struct Bare {
    int64_t from = 0, to = 0;
    std::string part;
};
std::vector<Bare> bareParts(const Project& p, const Song& s, const std::vector<SungSpan>& have) {
    std::vector<Bare> out;
    const double k = ticksToSamples(p, s.bpm);
    const int64_t start = songStart(p, s);
    const auto sings = [&](int64_t a, int64_t b) { return std::any_of(have.begin(), have.end(), [&](const SungSpan& f) { return f.from + f.to >= 2 * a && f.from + f.to < 2 * b; }); };
    if (reshaped(p) && !p.markers.empty()) {
        std::vector<Marker> marks = p.markers;
        std::stable_sort(marks.begin(), marks.end(), [](const Marker& a, const Marker& b) { return a.position < b.position; });
        for (size_t i = 0; i < marks.size(); ++i) {
            const int64_t a = i ? marks[i].position : 0, b = i + 1 < marks.size() ? marks[i + 1].position : INT64_MAX / 4;
            if (!sings(a, b)) out.push_back({a, b, marks[i].name});
        }
        // Si falta una marca, lo de antes de la primera frase sigue siendo de la entrada, y lo de después de la última, del final.
        if (have.empty()) return out;
        const auto silent = [&](size_t i) { return std::none_of(s.parts[0].lines.begin(), s.parts[0].lines.end(), [&](const SungLine& l) { return !l.empty() && l.section == int(i); }); };
        if (silent(0) && (out.empty() || out.front().from > have.front().from)) out.insert(out.begin(), {0, INT64_MAX / 4, partName(s, 0)});
        if (const size_t last = s.sections.size() - 1; last > 0 && silent(last) && (out.empty() || out.back().from < have.back().from)) out.push_back({have.back().to, INT64_MAX / 4, partName(s, int(last))});
        return out;
    }
    for (size_t i = 0; i < s.sections.size(); ++i) {
        const SongSection& x = s.sections[i];
        const int64_t a = i ? start + std::llround(double(x.firstBar * s.barTicks()) * k) : 0, b = i + 1 < s.sections.size() ? start + std::llround(double((x.firstBar + x.bars) * s.barTicks()) * k) : INT64_MAX / 4;
        if (!sings(a, b)) out.push_back({a, b, partName(s, int(i))});
    }
    return out;
}
// Cuál es en la canción de ahora: la que se llama igual o, si no, la que la abre o la cierra. -1: ya no está.
int bareIn(const Song& s, const std::string& part, bool first, bool last) {
    const auto silent = [&](size_t i) { return std::none_of(s.parts.begin(), s.parts.end(), [&](const VoicePart& v) { return std::any_of(v.lines.begin(), v.lines.end(), [&](const SungLine& l) { return !l.empty() && l.section == int(i); }); }); };
    const size_t n = s.sections.size();
    for (size_t i = 0; i < n; ++i)
        if (silent(i) && (partName(s, int(i)) == part || part.rfind(s.sections[i].name, 0) == 0)) return int(i);
    if (first && n && silent(0)) return 0;
    return last && n && silent(n - 1) ? int(n) - 1 : -1;
}

bool sameWords(const SungLine& a, const SungLine& b) { return plainText(a.line.text) == plainText(b.line.text); }
// ¿Vale la misma grabación? Las mismas sílabas en el mismo sitio del compás y, si se cantan, con las mismas notas, contando con que todas hayan subido o
// bajado igual ('up', en semitonos). Al que rapea no le importa el tono.
bool sameTune(const SungLine& a, const SungLine& b, int& up) {
    constexpr int kSwing = 60;   // lo que mueve el balanceo de un género
    if (a.notes.size() != b.notes.size()) return false;
    bool first = true;
    for (size_t i = 0; i < a.notes.size(); ++i) {
        if (a.notes[i].empty() != b.notes[i].empty()) return false;
        if (a.notes[i].empty()) continue;
        const SungNote &x = a.notes[i][0], &y = b.notes[i][0];
        if (std::abs((x.start - a.from) - (y.start - b.from)) > kSwing) return false;
        if (std::exchange(first, false)) up = y.pitch - x.pitch;
        if (a.delivery != Delivery::Spoken && y.pitch - x.pitch != up) return false;
    }
    return true;
}
int folded(int semitones) { return ((semitones % 12) + 18) % 12 - 6; }   // la voz no cambia de octava: basta con que case

// Qué frases tiene cantadas esa pista. Con 'pool' se oyen: tiene que sonar al menos un tercio de cada una.
std::vector<char> coveredBy(const Project& p, const Track& t, const std::vector<SungSpan>& have, const MediaPool* pool) {
    std::vector<char> out(have.size(), 0);
    std::vector<std::vector<double>> power(have.size());
    double top = 0;
    for (size_t i = 0; i < have.size(); ++i) {
        int64_t on = 0;
        for (const Clip& c : t.clips)
            if (!c.muted && !c.midi && !sungHere(p, t, c)) on += std::max<int64_t>(0, std::min(c.end(), have[i].to) - std::max(c.start, have[i].from));
        out[i] = 2 * on > have[i].to - have[i].from;
        if (!out[i] || !pool) continue;
        power[i] = powerOf(p, *pool, t, have[i].from, have[i].to);
        for (const double x : power[i]) top = std::max(top, x);
    }
    const double least = std::max(top * 1e-3, 1e-8);
    for (size_t i = 0; i < have.size(); ++i)
        if (out[i] && !power[i].empty()) out[i] = 3 * std::count_if(power[i].begin(), power[i].end(), [&](double x) { return x > least; }) > std::ptrdiff_t(power[i].size());
    return out;
}

// ---- Llevar cada frase con su verso ----

// Una frase y su sitio nuevo.
struct Move {
    int64_t from = 0, to = 0, bar = 0;   // 'bar': donde empieza su hueco, que cae en un compás
    int64_t shift = 0;
    bool gone = false;                   // ya no está
    bool quiet = false;                  // está, pero lo grabado ya no vale
    std::string text;
    const SungLine* line = nullptr;      // el verso; ninguno: lo que se dice en una parte sin letra
};
// Un tramo de la línea de tiempo que se mueve entero.
struct Piece {
    int64_t from = 0, to = INT64_MAX, shift = 0;
    bool gone = false, quiet = false;
    int64_t first = 0, last = 0;         // donde empieza y acaba lo que se canta en él
    int64_t wasFrom = 0, wasTo = INT64_MAX;   // hasta dónde llegaba, si se ha recortado porque se monta con el de al lado
};

// De qué grabación es cada frase: la primera que suena con ese mismo trozo de audio (ella misma, si no es una copia). -1: no se cantó.
std::vector<int> originOf(const Project& p, const std::vector<SungSpan>& have, const std::vector<char>& sung) {
    struct Print {
        std::string track, media;
        int64_t at = 0;
    };
    std::vector<std::vector<Print>> of(have.size());
    for (size_t i = 0; i < have.size(); ++i)
        for (const Track& t : p.tracks) {
            if (t.isInstrument() || !own(p, t) || !isVocalRole(roleOf(t))) continue;
            const int64_t mid = (have[i].from + have[i].to) / 2;
            for (const Clip& c : t.clips)
                if (!c.muted && !c.midi && c.start <= mid && c.end() > mid && !sungHere(p, t, c)) of[i].push_back({t.id, edit::stretchSource(c), sourceAt(c, mid)});
        }
    std::vector<int> out(have.size(), -1);
    for (size_t i = 0; i < have.size(); ++i) {
        if (!sung[i]) continue;
        const auto same = [&](size_t j) {
            return sung[j] && !of[i].empty() && of[i].size() == of[j].size() &&
                   std::equal(of[i].begin(), of[i].end(), of[j].begin(), [&](const Print& a, const Print& b) { return a.track == b.track && a.media == b.media && std::llabs(a.at - b.at) < p.sampleRate / 50; });
        };
        out[i] = int(i);
        for (size_t j = 0; j < i && out[i] == int(i); ++j)
            if (same(j)) out[i] = int(j);
    }
    return out;
}

// A qué verso de ahora va cada frase (-1: a ninguno): el que la letra da por el mismo, en su orden y moviendo lo menos posible. De una parte repetida a mano, una
// de las veces sobra; una que se había cambiado de sitio vuelve al suyo. De una grabación
// repetida ('origin', de originOf) sobran las copias, y no la que se cantó aparte.
std::vector<int> placesFor(const std::vector<SungSpan>& have, const std::vector<int>& origin, const std::vector<const SungLine*>& lines, const std::map<std::string, const SungLine*>& twins, const std::function<int64_t(size_t, size_t)>& shift, int64_t near) {
    struct Pair {
        size_t i, j;
        int64_t by;
        int best = 0, from = -1;
    };
    std::vector<Pair> v;
    std::vector<int> worth;   // más la que se cantó que la que no, y menos una copia
    for (size_t i = 0; i < origin.size(); ++i) worth.push_back(origin[i] < 0 ? 8 : origin[i] == int(i) ? 10 : 5);
    for (size_t i = 0; i < have.size(); ++i)
        for (size_t j = 0; j < lines.size(); ++j)
            if (const auto o = twins.find(lines[j]->id); o != twins.end() && std::find(have[i].lines.begin(), have[i].lines.end(), o->second->id) != have[i].lines.end()) v.push_back({i, j, shift(i, j), worth[i]});
    int last = -1;
    for (size_t b = 0; b < v.size(); ++b) {
        for (size_t a = 0; a < b; ++a)
            if (v[a].i < v[b].i && v[a].j < v[b].j)
                if (const int n = v[a].best + worth[v[b].i] - (std::llabs(v[a].by - v[b].by) <= near ? 0 : lines[v[a].j]->section == lines[v[b].j]->section ? 3 : 1); n > v[b].best) v[b].best = n, v[b].from = int(a);   // una parte, de una pieza
        if (last < 0 || v[b].best > v[size_t(last)].best) last = int(b);
    }
    std::vector<int> out(have.size(), -1);
    std::vector<char> used(lines.size(), 0);
    for (int x = last; x >= 0; x = v[size_t(x)].from) out[v[size_t(x)].i] = int(v[size_t(x)].j), used[v[size_t(x)].j] = 1;
    for (const Pair& x : v)
        if (out[x.i] < 0 && !used[x.j]) out[x.i] = int(x.j), used[x.j] = 1;
    // Si una grabación se ha quedado con dos sitios y otra que canta lo mismo con ninguno, uno es para esta: el último, si suena después; si no, el primero.
    const auto placed = [&](int of) { return std::count_if(out.begin(), out.end(), [&, i = size_t(0)](int j) mutable { return origin[i++] == of && j >= 0; }); };
    for (size_t u = 0; u < have.size(); ++u) {
        if (origin[u] != int(u) || placed(int(u)) > 0) continue;
        int from = -1;
        for (const Pair& x : v) {
            const auto c = std::find(out.begin(), out.end(), int(x.j));
            if (x.i != u || c == out.end()) continue;
            const int k = int(c - out.begin());
            if (origin[size_t(k)] < 0 || placed(origin[size_t(k)]) < 2) continue;
            const bool later = u > size_t(k);
            if (from < 0 || (later ? out[size_t(k)] > out[size_t(from)] : out[size_t(k)] < out[size_t(from)])) from = k;
        }
        if (from >= 0) out[u] = std::exchange(out[size_t(from)], -1);
    }
    return out;
}

std::vector<Piece> piecesOf(const Project& p, const MediaPool& pool, const Track& t, const std::vector<Move>& moves, bool phrases) {
    std::vector<Piece> out;
    for (const Move& m : moves) {
        const Piece x{0, INT64_MAX, m.gone ? 0 : m.shift, m.gone, m.quiet && phrases, m.from, m.to, 0, INT64_MAX};
        if (out.empty()) {
            out.push_back(x);
            continue;
        }
        Piece& l = out.back();
        if (l.shift == x.shift && l.gone == x.gone && l.quiet == x.quiet) {
            l.last = std::max(l.last, m.to);
            continue;
        }
        int64_t cut = phrases ? restAt(p, &pool, t, l.last, m.from, m.bar) : m.bar;
        if (phrases) {   // si ya está partida entre las dos frases, por ahí: un final recortado tiene que seguir siendo el de su clip
            const int64_t slack = m.from - l.last < p.sampleRate / 5 ? p.sampleRate * 35 / 100 : 0, lo = std::min(l.last, m.from) - slack, hi = std::max(l.last, m.from) + slack;
            int64_t best = -1;
            for (const Clip& c : t.clips)
                if (!c.midi && !c.muted && c.start > l.first && c.start >= lo && c.start <= hi && (best < 0 || std::llabs(c.start - cut) < std::llabs(best - cut))) best = c.start;
            if (best >= 0) cut = best;
        }
        if (cut <= l.from) continue;
        l.to = cut;
        out.push_back(x);
        out.back().from = cut;
    }
    for (Piece& x : out) x.wasFrom = x.from, x.wasTo = x.to;
    // Al juntarse, dos trozos pueden montarse con el aire que llevan: cada uno llega hasta el hueco que hay ahora entre las dos frases.
    std::vector<Piece*> now;
    for (Piece& x : out)
        if (!x.gone) now.push_back(&x);
    std::stable_sort(now.begin(), now.end(), [](const Piece* a, const Piece* b) { return a->first + a->shift < b->first + b->shift; });
    for (size_t i = 0; i + 1 < now.size(); ++i) {
        Piece &l = *now[i], &r = *now[i + 1];
        const int64_t le = l.to == INT64_MAX ? INT64_MAX : l.to + l.shift, rs = r.from + r.shift;
        if (le <= rs) continue;
        const int64_t e = l.last + l.shift, n = r.first + r.shift;
        const int64_t cut = std::clamp(!phrases ? rs : e < n ? e + (n - e) * 35 / 100 : n, rs, le);
        l.to = std::max(l.from, cut - l.shift);
        r.from = cut - r.shift;
    }
    return out;
}

// El trozo [a, b) de un clip, donde está.
Clip partOf(const Project& p, const Clip& c, int64_t a, int64_t b) {
    const int64_t soft = c.midi ? 0 : p.sampleRate / 200;   // que el corte no haga clic
    Clip x = c;
    x.start = a;
    x.offset += a - c.start;
    x.length = b - a;
    x.fadeIn = std::min(a == c.start ? c.fadeIn : soft, x.length / 2);
    x.fadeOut = std::min(b == c.end() ? c.fadeOut : soft, x.length / 2);
    return x;
}

void moveCurve(std::vector<AutoPoint>& points, const std::vector<Piece>& pieces, int64_t step) {
    if (points.empty()) return;
    const std::vector<AutoPoint> was = std::move(points);
    points.clear();
    const auto at = [&](int64_t pos) { return automationValueAt(was, pos, was.front().db); };
    for (const Piece& x : pieces) {
        if (x.gone) continue;
        const int64_t first = std::max(x.from, -x.shift);   // lo que caería antes del principio
        if (first > 0) points.push_back({first + x.shift, at(first)});
        for (const AutoPoint& q : was)
            if (q.pos > first && (x.to == INT64_MAX || q.pos < x.to - step)) points.push_back({q.pos + x.shift, q.db});
        if (x.to != INT64_MAX && x.to - step > first) points.push_back({x.to - step + x.shift, at(x.to - step)});
    }
    std::stable_sort(points.begin(), points.end(), [](const AutoPoint& a, const AutoPoint& b) { return a.pos < b.pos; });
    points.erase(std::unique(points.begin(), points.end(), [](const AutoPoint& a, const AutoPoint& b) { return a.pos == b.pos; }), points.end());
}

// Las pistas de lo que ya no está. La primera es la que consta; hay más si no ha cabido todo sin ponerlo uno encima de otro.
std::vector<std::string> asideTracks(const Project& p) {
    std::vector<std::string> out;
    for (const Track& t : p.tracks)
        if (edit::setAside(p, t)) out.insert(t.id == p.song.asideId ? out.begin() : out.end(), t.id);
    return out;
}
// Otra, debajo de la de su voz. Vacía si no cabe.
std::string addAside(Project& p, const Track& like) {
    if (p.tracks.size() >= size_t(kMaxTracks)) return {};
    if (!p.findTrack(p.song.asideId)) p.song.asideId.clear();
    const std::string near = p.song.asideId.empty() ? like.id : p.song.asideId, name = p.song.asideId.empty() ? edit::kAsideTrack : std::string(edit::kAsideTrack) + " " + std::to_string(asideTracks(p).size() + 1);
    Track& t = edit::addTrack(p, name, like.role);
    const std::string id = t.id;
    t.mute = true;
    if (p.song.asideId.empty()) p.song.asideId = id;
    size_t at = 0;
    for (size_t i = 0; i < p.tracks.size(); ++i)
        if (p.tracks[i].id == near) at = i + 1;
    edit::moveTrack(p, id, int(at));
    return id;
}
void tidyAside(Project& p) {   // vacías no pintan nada
    if (!p.song.asideId.empty() && !p.findTrack(p.song.asideId)) {   // se ha borrado a mano la primera
        const std::vector<std::string> rest = asideTracks(p);
        p.song.asideId = rest.empty() ? std::string() : rest[0];
        if (!rest.empty()) p.findTrack(rest[0])->name = edit::kAsideTrack;
    }
    for (const std::string& id : asideTracks(p))
        if (id != p.song.asideId && p.findTrack(id)->clips.empty()) edit::removeTrack(p, id);
    const std::vector<std::string> left = asideTracks(p);
    if (left.empty() || !p.findTrack(p.song.asideId)->clips.empty()) return;
    const std::string gone = p.song.asideId;
    p.song.asideId = left.size() > 1 ? left[1] : std::string();
    if (left.size() > 1) p.findTrack(p.song.asideId)->name = edit::kAsideTrack;
    edit::removeTrack(p, gone);
}

// ¿Se oye algo en ese trozo?
bool sounds(const Project& p, const MediaPool& pool, const Clip& c) {
    Track t;
    t.clips.push_back(c);
    t.clips.back().muted = false;
    const std::vector<double> v = powerOf(p, pool, t, c.start, c.end());
    return v.empty() || std::count_if(v.begin(), v.end(), [](double x) { return x > 1e-6; }) >= std::clamp<std::ptrdiff_t>(std::ptrdiff_t(v.size()) / 2, 3, 10);   // una décima de segundo por encima de -60 dB
}

// ---- Guardar lo que se queda sin sitio ----

// Con qué melodía se cantó: dónde empieza cada sílaba y su nota, sin contar lo que suba el clip.
std::vector<int> tuneOf(const SungLine& l, const Clip& c) {
    std::vector<int> out;
    const int up = int(std::lround(edit::stretchSettings(c).semitones));
    for (const auto& n : l.notes)
        if (!n.empty()) out.push_back(n[0].start - l.start()), out.push_back(n[0].pitch - up);
    return out;
}

struct Loose {
    std::string track;
    Clip clip;
    std::vector<KeptVoice> says;   // de qué versos es
    std::string name;              // cómo se llama, si no es como empieza
};

// ¿Sigue ese mismo trozo de audio en su pista? 'but': clips que se van.
bool stillThere(const Project& p, const Loose& g, const std::set<std::string>& but = {}) {
    const Track* const t = p.findTrack(g.track);
    if (!t) return false;
    const int64_t near = p.sampleRate / 50;
    int64_t a = sourceAt(g.clip, g.clip.start), b = sourceAt(g.clip, g.clip.end());
    if (!g.says.empty()) a = std::max(a, g.says.front().from), b = std::min(b, g.says.back().to);
    if (a > b) std::swap(a, b);
    return std::any_of(t->clips.begin(), t->clips.end(), [&](const Clip& x) {
        if (x.midi || but.count(x.id) || (x.muted && !g.clip.muted) || edit::stretchSource(x) != edit::stretchSource(g.clip)) return false;
        const edit::SourceRange r = edit::sourceRange(x, x.start, x.end());
        return r.start <= a + near && r.start + r.length >= b - near;
    });
}

// Pasa esos trozos a «Versos quitados», cada uno donde no haya otro, y apunta en 's' de qué verso es cada uno. Las tomas del mismo sitio siguen juntas, calladas
// y con su número. 'end': donde acaba la canción, que no se alarga por esto.
void keepAside(Project& p, Song& s, std::vector<Loose> v, int64_t end) {
    std::map<std::string, std::vector<Loose>> units;   // por grupo de tomas
    int single = 0;
    for (Loose& g : v) {
        const std::string key = g.track + (g.clip.takeGroup.empty() ? "/" + std::to_string(single++) : "|" + g.clip.takeGroup);
        std::vector<Loose>& u = units[key];
        // De un grupo pueden irse varios versos sueltos: cada sitio, por su lado.
        if (!u.empty() && std::none_of(u.begin(), u.end(), [&](const Loose& x) { return x.clip.start < g.clip.end() && x.clip.end() > g.clip.start; })) units[key + "/" + std::to_string(single++)].push_back(std::move(g));
        else u.push_back(std::move(g));
    }
    for (auto& [key, u] : units) {
        int64_t from = INT64_MAX, to = 0;
        for (const Loose& g : u) from = std::min(from, g.clip.start), to = std::max(to, g.clip.end());
        const int64_t len = to - from;
        const auto freeAt = [&](const Track& t) {
            std::vector<int64_t> tries{std::max<int64_t>(0, std::min(from, end - len)), 0};
            for (const Clip& c : t.clips) tries.push_back(c.end());
            int64_t best = -1;
            for (const int64_t x : tries)
                if ((x + len <= end || x == 0) && std::none_of(t.clips.begin(), t.clips.end(), [&](const Clip& c) { return c.start < x + len && c.end() > x; }) && (best < 0 || std::llabs(x - from) < std::llabs(best - from))) best = x;
            return best;
        };
        std::string id;
        int64_t at = -1;
        for (const std::string& x : asideTracks(p))
            if (at < 0)
                if (at = freeAt(*p.findTrack(x)); at >= 0) id = x;
        if (id.empty()) id = addAside(p, *p.findTrack(u[0].track)), at = std::max<int64_t>(0, std::min(from, end - len));
        const std::string group = u.size() > 1 ? newId() : std::string();
        const bool heard = std::any_of(u.begin(), u.end(), [](const Loose& g) { return !g.clip.muted; });
        for (Loose& g : u) {
            Clip c = std::move(g.clip);
            c.id = newId();
            if (!g.name.empty()) c.name = g.name;
            c.takeGroup = group;
            if (group.empty() && heard) c.takeNo = 0;
            if (id.empty()) c.muted = true;   // no cabe otra pista: callado, donde estaba
            else c.start += at - from;
            p.findTrack(id.empty() ? g.track : id)->clips.push_back(std::move(c));
            for (KeptVoice& k : g.says) {
                std::erase(s.kept, k);
                s.kept.push_back(std::move(k));
            }
        }
        if (!id.empty()) {
            std::vector<Clip>& clips = p.findTrack(id)->clips;
            std::stable_sort(clips.begin(), clips.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
        }
    }
    if (s.kept.size() > 400) s.kept.erase(s.kept.begin(), s.kept.end() - 400);
}

// ---- Donde dos frases se montan ----

// Lo recortado antes, otra vez entero: 'touched' recibe los clips que han crecido. Si cabe o no se mira después.
void giveBack(Project& p, Song& s, std::set<std::string>& touched) {
    const int64_t near = 64;
    std::vector<VoiceCut> left;
    for (const VoiceCut& x : s.cuts) {
        bool back = false;
        for (Track& t : p.tracks) {
            if (!own(p, t) || !byPhrases(t)) continue;
            for (Clip& c : t.clips) {
                if (c.midi || c.stretch.reverse || edit::stretchSource(c) != x.media || sungHere(p, t, c)) continue;
                const bool tail = x.to > x.at;
                if (std::llabs(sourceAt(c, tail ? c.end() : c.start) - x.at) > near) continue;
                int64_t to = placeOfSource(c, x.to);
                if (!c.tune.empty()) {   // lo afinado llega hasta donde llega
                    const int64_t origin = c.start - edit::clipSourceOffset(c) + c.tune.sourceOffset;
                    to = std::clamp(to, origin, origin + c.tune.length);
                }
                for (const Clip& o : t.clips) {   // encima de otra grabación entera, no
                    if (o.id == c.id || o.muted || c.muted) continue;
                    if (tail && o.start >= c.end() - near && o.end() <= to) to = std::min(to, o.start);
                    if (!tail && o.end() <= c.start + near && o.start >= to) to = std::max(to, o.end());
                }
                to = std::max<int64_t>(0, to);
                if (tail ? to <= c.end() : to >= c.start) continue;
                if (tail) c.length = to - c.start;
                else c.offset -= c.start - to, c.length += c.start - to, c.start = to;
                touched.insert(c.id);
                back = true;
            }
        }
        if (!back) {
            left.push_back(x);
            continue;
        }
        const int64_t a = std::min(x.at, x.to) - near, b = std::max(x.at, x.to) + near;   // su copia, ya no hace falta
        for (const std::string& id : asideTracks(p))
            std::erase_if(p.findTrack(id)->clips, [&](const Clip& c) { return !c.midi && edit::stretchSource(c) == x.media && sourceAt(c, c.start) >= a && sourceAt(c, c.end()) <= b; });
    }
    s.cuts = std::move(left);
}

// Apunta lo que se le ha quitado a un clip ('was': cómo era) y, si es algo más que un roce y se oía, lo guarda aparte. Devuelve si lo ha guardado.
bool noteCut(Project& p, Song& s, const std::string& track, const Clip& was, const Clip& now, bool tail, const std::string& name, const MediaPool* pool, std::vector<Loose>& aside) {
    const int64_t a = tail ? now.end() : was.start, b = tail ? was.end() : now.start;
    if (b - a < p.sampleRate / 500 || was.midi || was.stretch.reverse) return false;
    s.cuts.push_back(tail ? VoiceCut{edit::stretchSource(was), sourceAt(now, now.end()), sourceAt(was, was.end())} : VoiceCut{edit::stretchSource(was), sourceAt(now, now.start), sourceAt(was, was.start)});
    if (was.muted || b - a < p.sampleRate * 6 / 100) return false;
    Clip x = was;
    x.start = a, x.offset += a - was.start, x.length = b - a;
    x.fadeIn = x.fadeOut = std::min<int64_t>(p.sampleRate / 200, x.length / 4);
    if (pool && !sounds(p, *pool, x)) return false;
    x.takeGroup.clear(), x.takeNo = 0;
    aside.push_back({track, std::move(x), {}, name});
    return true;
}

// Cómo se cuenta: qué frase pierde su final (o su principio), y con cuál se monta.
std::string overlapText(const Song& s, const SungLine* cut, const SungLine* with, bool tail) {
    std::string t = std::string(tail ? "El final de " : "El principio de ") + (cut ? "«" + (tail ? tailOf(cut->line) : shortText(cut->line)) + "»" : std::string("lo que cantas")) + " se monta con ";
    if (!with) return t + "lo de al lado";
    return t + (cut && cut->section == with->section ? "«" + shortText(with->line) + "»" : withThe(partName(s, with->section)));
}

// Las parejas de clips de esa pista que se montan: cada uno llega hasta el hueco que hay entre las dos frases. 'here': en qué parejas se mira.
template <class Here>
void partOverlaps(Project& p, Song& s, const Song& cur, const std::string& track, const std::vector<SungSpan>& have, const Here& here, const std::vector<VoiceCut>& known, const MediaPool* pool, std::vector<std::string>& told) {
    const int64_t rate = p.sampleRate, half = rate / 200;
    std::vector<Loose> aside;
    Track& t = *p.findTrack(track);
    for (size_t i = 0; i < t.clips.size(); ++i)
        for (size_t j = 0; j < t.clips.size(); ++j) {
            Clip &l = t.clips[i], &r = t.clips[j];
            // La de la izquierda acaba en la unión y la de la derecha empieza en ella.
            if (i == j || l.midi || r.midi || l.muted || r.muted || r.start <= l.start || l.end() - r.start <= 4 * half || r.end() <= l.end() || sungHere(p, t, l) || sungHere(p, t, r) || !here(l, r)) continue;
            const int64_t from = r.start, to = l.end();
            int64_t end = from, next = to;
            const SungSpan *first = nullptr, *second = nullptr;
            for (const SungSpan& f : have) {
                if (f.from < from) {
                    end = std::max(end, std::min(f.to, to));
                    if (f.to > l.start) first = &f;
                } else {
                    next = std::min(next, f.from);
                    if (!second) second = &f;
                }
            }
            // Si las dos cantan a la vez, la que entra va entera: se nota más una primera sílaba cortada que un final.
            int64_t cut = std::clamp(end < next ? end + (next - end) * 35 / 100 : next - rate / 50, from, to);
            if (pool) {   // donde menos se pierde de las dos, que nadie canta clavado a la guía
                const auto alone = [&](const Clip& c) {
                    Track x;
                    x.clips.push_back(c);
                    return powerOf(p, *pool, x, from, to);
                };
                const std::vector<double> a = alone(l), b = alone(r);
                if (!a.empty() && !b.empty()) {
                    const int64_t step = std::max<int64_t>(1, rate / 100);
                    double lost = 0;
                    for (const double x : a) lost += x;   // cortando nada más empezar se pierde toda la de la izquierda
                    std::vector<double> cost{lost};
                    for (size_t k = 0; k < a.size(); ++k) cost.push_back(lost += 4 * b[k] - a[k]);
                    const double least = *std::min_element(cost.begin(), cost.end()) + 1e-6;
                    int64_t best = INT64_MAX;
                    for (size_t k = 0; k < cost.size(); ++k)
                        if (const int64_t x = std::min(from + int64_t(k) * step, to); cost[k] <= least && std::llabs(x - cut) < std::llabs(best - cut)) best = x;
                    if (best != INT64_MAX) cut = best;
                }
            }
            const Clip l0 = l, r0 = r;
            l.length = std::min(l.length, cut + half - l.start);
            l.fadeOut = std::min(l.fadeOut, l.length);
            const int64_t skip = std::max<int64_t>(0, cut - half - r.start);
            r.start += skip, r.offset += skip, r.length -= skip;
            r.fadeIn = std::min(r.fadeIn, r.length);
            // Lo que se pierde queda apuntado, guardado y dicho.
            const SungLine *const x = first ? lineOf(cur, first->lines[0]) : nullptr, *const y = second ? lineOf(cur, second->lines[0]) : nullptr;
            const auto isNew = [&] { return std::none_of(known.begin(), known.end(), [&](const VoiceCut& k) { return k.media == s.cuts.back().media && std::llabs(k.at - s.cuts.back().at) < rate / 50 && std::llabs(k.to - s.cuts.back().to) < rate / 50; }); };
            if (noteCut(p, s, track, l0, l, true, "Final de «" + (x ? tailOf(x->line) : l.name) + "»", pool, aside) && isNew()) told.push_back(overlapText(cur, x, y, true));
            if (noteCut(p, s, track, r0, r, false, "Principio de «" + (y ? shortText(y->line) : r.name) + "»", pool, aside) && isNew()) told.push_back(overlapText(cur, y, x, false));
        }
    std::stable_sort(t.clips.begin(), t.clips.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
    if (aside.empty()) return;
    int64_t last = 0;
    for (const Track& x : p.tracks)
        if (!edit::setAside(p, x))
            for (const Clip& c : x.clips) last = std::max(last, c.end());
    keepAside(p, s, std::move(aside), last);
}

// Todas las pistas de voz, después de un cambio: lo que se había recortado vuelve donde ya cabe, y donde dos frases se montan cede la de antes.
template <class Here>
std::vector<std::string> mendVoice(Project& p, Song& s, const Song& cur, const std::vector<SungSpan>& have, const Here& here, const MediaPool* pool) {
    const std::vector<VoiceCut> known = s.cuts;
    std::set<std::string> touched;
    giveBack(p, s, touched);
    std::vector<std::string> ids, told;
    for (const Track& t : p.tracks)
        if (own(p, t) && byPhrases(t)) ids.push_back(t.id);
    for (const std::string& id : ids) partOverlaps(p, s, cur, id, have, [&](const Clip& l, const Clip& r) { return touched.count(l.id) || touched.count(r.id) || here(l, r); }, known, pool, told);
    tidyAside(p);
    return told;
}

// Dónde suena algo suelto de 'lo' a 'hi': ni la cola de la frase que acaba en 'after' ni la carrerilla de la que empieza en 'before' (-1: no hay). 'loud': lo
// fuerte que suena cada centésima de la pista.
std::optional<std::pair<int64_t, int64_t>> aloneIn(const std::vector<double>& loud, int64_t step, int64_t lo, int64_t hi, int64_t after, int64_t before) {
    constexpr size_t kGap = 12;   // esto callado las separa
    double top = 0;
    for (const double x : loud) top = std::max(top, x);
    const double least = std::max(1e-6, top * 1e-3);
    const auto on = [&](size_t i) { return i < loud.size() && loud[i] > least; };
    size_t a = 0, b = loud.size();
    if (after >= 0) {
        size_t quiet = 0;
        for (a = size_t(after / step); a < b && quiet < kGap; ++a) quiet = on(a) ? 0 : quiet + 1;
        if (quiet < kGap) return {};
    }
    if (before >= 0) {
        size_t quiet = 0;
        for (b = std::min(b, size_t(before / step)); b > a && quiet < kGap; --b) quiet = on(b - 1) ? 0 : quiet + 1;
        if (quiet < kGap) return {};
    }
    size_t first = b, last = a, n = 0;
    for (size_t i = std::max(a, size_t(std::max<int64_t>(0, lo) / step)); i < std::min(b, size_t(hi / step)); ++i)
        if (on(i)) first = std::min(first, i), last = i + 1, ++n;
    if (n < 8) return {};
    while (first > a && on(first - 1)) --first;
    while (last < b && on(last)) ++last;
    return std::pair{int64_t(first) * step, int64_t(last) * step};
}

// Lo que había en el proyecto antes de tocar nada.
struct Before {
    std::vector<SungSpan> phrases;
    std::vector<char> sung;        // cuáles ha cantado la persona
    std::vector<int> origin;
    std::vector<Bare> bare;
};

// Los versos que vuelven a la canción, con la voz que se guardó de ellos: 'fresh', los de ahora que no estaban. Y lo que se decía en una parte sin letra, si la
// parte está y ahí no suena nada. Lo que hay que contar, en 'out'; los clips que vuelven, en 'came'.
void bringBack(Project& p, Song& s, const std::vector<const SungLine*>& lines, const std::vector<char>& fresh, const std::string& voice, const MediaPool& pool, std::set<std::string>& came, OwnChange& out) {
    const double k = ticksToSamples(p, s.bpm);
    const auto samples = [&](int ticks) { return int64_t(std::llround(double(ticks) * k)); };
    const int64_t near = p.sampleRate / 50;
    std::set<std::string> back;                       // partes que vuelven con algo
    std::set<std::tuple<std::string, size_t, int>> taken;   // de qué pista, verso y toma
    std::vector<KeptVoice> used;
    for (const std::string& id : asideTracks(p)) {
        const std::vector<Clip> clips = p.findTrack(id)->clips;
        std::vector<Clip> stay;
        std::map<std::string, std::string> groups;
        for (const Clip& c : clips) {
            struct Part {
                KeptVoice says;
                int64_t from = 0, to = 0, shift = 0;  // donde está ahora, y lo que se mueve
                bool goes = false;
                int up = 0;                           // semitonos que le faltan
                std::string part;
            };
            std::vector<Part> v;
            for (const KeptVoice& r : s.kept) {
                if (c.midi || r.media != edit::stretchSource(c)) continue;
                const edit::SourceRange have = edit::sourceRange(c, c.start, c.end());
                if ((r.from + r.to) / 2 < have.start || (r.from + r.to) / 2 >= have.start + have.length) continue;
                Part x{r, placeOfSource(c, r.from), placeOfSource(c, r.to), 0, false, 0, r.part};
                if (x.from > x.to) std::swap(x.from, x.to);
                const int take = c.muted ? 1000 + c.takeNo : 0;
                if (r.words.empty()) {
                    const int at = bareIn(s, r.part, false, false);
                    if (at < 0 || partName(s, at) != r.part) {
                        v.push_back(std::move(x));
                        continue;
                    }
                    x.shift = p.song.start + samples(s.sections[size_t(at)].firstBar * s.barTicks() + r.at) - x.from;
                    const Track* const t = p.findTrack(r.track);
                    const std::vector<double> there = t && !c.muted ? powerOf(p, pool, *t, x.from + x.shift, x.to + x.shift) : std::vector<double>();
                    x.goes = std::none_of(there.begin(), there.end(), [](double q) { return q > 1e-6; });
                } else {
                    int best = -1;
                    for (size_t j = 0; j < lines.size(); ++j)
                        if (fresh[j] && !taken.count({r.track, j, take}) && plainText(lines[j]->line.text) == r.words && (best < 0 || partName(s, lines[j]->section) == r.part)) {
                            best = int(j);
                            if (partName(s, lines[j]->section) == r.part) break;
                        }
                    if (best >= 0) {
                        // Con otra melodía no vale: se queda donde está.
                        const SungLine& l = *lines[size_t(best)];
                        const std::vector<int> tune = tuneOf(l, Clip());
                        bool same = tune.size() == r.tune.size();
                        const int up = same && !tune.empty() ? tune[1] - r.tune[1] : 0;
                        for (size_t i = 0; i < tune.size() && same; i += 2) same = std::abs(tune[i] - r.tune[i]) <= 60 && (l.delivery == Delivery::Spoken || tune[i + 1] - r.tune[i + 1] == up);
                        if (same) {
                            x.goes = true, x.part = partName(s, l.section);
                            x.shift = p.song.start + samples(l.start()) - x.from;
                            if (l.delivery != Delivery::Spoken) x.up = folded(up - int(std::lround(edit::stretchSettings(c).semitones)));
                            taken.insert({r.track, size_t(best), take});
                        }
                    }
                }
                v.push_back(std::move(x));
            }
            std::stable_sort(v.begin(), v.end(), [](const Part& a, const Part& b) { return a.from < b.from; });
            if (std::none_of(v.begin(), v.end(), [](const Part& x) { return x.goes; })) {
                stay.push_back(c);
                continue;
            }
            Track alone;   // para partir entre frase y frase
            alone.clips.push_back(c);
            alone.clips[0].muted = false;
            int64_t from = c.start;
            for (size_t i = 0; i < v.size();) {
                size_t j = i + 1;
                while (j < v.size() && v[j].goes == v[i].goes && (!v[i].goes || (std::llabs(v[j].shift - v[i].shift) <= near && v[j].says.track == v[i].says.track && v[j].up == v[i].up))) ++j;
                const int64_t to = j < v.size() ? std::clamp(restAt(p, &pool, alone, v[j - 1].to, v[j].from, (v[j - 1].to + v[j].from) / 2), from, c.end()) : c.end();
                if (to - from > near) {
                    Clip x = partOf(p, c, from, to);
                    if (from != c.start) x.id = newId();
                    const Track* const t = p.findTrack(v[i].says.track);
                    const std::string where = t && !t->isInstrument() && own(p, *t) ? t->id : voice;
                    if (v[i].goes && !where.empty()) {
                        if (!c.takeGroup.empty()) {
                            std::string& g = groups[c.takeGroup + "/" + std::to_string(v[i].shift / near)];
                            if (g.empty()) g = newId();
                            x.takeGroup = g;
                        }
                        x.start += v[i].shift;
                        if (x.start < 0) x.offset -= x.start, x.length += x.start, x.start = 0;
                        if (v[i].up != 0) {
                            edit::StretchSettings q = edit::stretchSettings(x);
                            if (x.stretch.empty()) q.mode = stretch::modeForRole(p.findTrack(where)->role);
                            q.semitones += v[i].up;
                            const auto m = pool.get(edit::stretchSource(x));
                            edit::stretchClip(x, q, m && m->buffer ? m->buffer->frames : 0, pitch::hopFor(p.sampleRate));
                        }
                        if (!x.muted)
                            for (size_t n = i; n < j; ++n)
                                if (back.insert(v[n].part).second) out.back.push_back(v[n].part);
                        for (size_t n = i; n < j; ++n) used.push_back(v[n].says);
                        if (const auto m = pool.get(v[i].says.media)) x.name = m->name;   // en su pista se llama como la grabación
                        came.insert(x.id);
                        std::vector<Clip>& there = p.findTrack(where)->clips;
                        there.push_back(std::move(x));
                        std::stable_sort(there.begin(), there.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
                    } else {
                        stay.push_back(std::move(x));
                    }
                }
                from = to;
                i = j;
            }
        }
        p.findTrack(id)->clips = std::move(stay);
    }
    for (const KeptVoice& x : used) std::erase(s.kept, x);
}

void followSong(Project& p, const Song& was, Song& now, const Before& before, const MediaPool& pool, const PutOptions& o, bool music, OwnChange& out) {
    const std::vector<SungSpan>& have = before.phrases;
    const std::vector<char>& sung = before.sung;
    const std::map<std::string, const SungLine*> twins = twinsOf(now, was);
    const Song shown = now;   // 'now' recibe lo que se guarda y lo que vuelve
    const std::vector<const SungLine*> lines = versesOf(shown);
    const double k = ticksToSamples(p, now.bpm);
    const auto samples = [&](int ticks) { return int64_t(std::llround(double(ticks) * k)); };
    const auto slotOf = [&](size_t i) {
        const SungLine& l = *lineOf(was, have[i].lines[0]);
        return have[i].from - samples(l.start() - l.from);
    };
    const int64_t near = p.sampleRate / 50, snap = p.sampleRate / 1000;
    const std::vector<int> to = placesFor(have, before.origin, lines, twins, [&](size_t i, size_t j) { return p.song.start + samples(lines[j]->from) - slotOf(i); }, near);
    std::vector<Move> moves;
    std::set<std::string> told;
    std::vector<char> fresh(lines.size(), 1);   // los versos que no estaban
    for (size_t i = 0; i < have.size(); ++i) {
        const SungLine& old = *lineOf(was, have[i].lines[0]);
        Move m{have[i].from, have[i].to, slotOf(i), 0, to[i] < 0, false, shortText(old.line), &old};
        if (to[i] >= 0) {
            const SungLine& l = *lines[size_t(to[i])];
            fresh[size_t(to[i])] = 0;
            m.shift = p.song.start + samples(l.from) - m.bar;
            if (std::llabs(m.shift) <= snap) m.shift = 0;   // el redondeo a muestras: no se parte la voz por eso
            if (!moves.empty() && !moves.back().gone && std::llabs(moves.back().shift - m.shift) <= snap) m.shift = moves.back().shift;
            int up = 0;
            const bool words = !sameWords(old, l), tune = !words && (!sameTune(old, l, up) || (old.delivery != Delivery::Spoken && folded(up) != folded(o.semitones)));
            if (sung[i] && (words || tune)) {
                m.quiet = o.silence;
                out.redo.push_back(l.id);
                if (told.insert(plainText(l.line.text)).second) (words ? out.words : out.tune).push_back(shortText(l.line));   // un estribillo se nombra una vez
            }
            out.moved = out.moved || (sung[i] && m.shift != 0);
        }
        moves.push_back(std::move(m));
    }
    // Con las partes movidas no se sabe dónde están los versos que solo cantan los coros: esos no vuelven, siguen.
    const auto inLead = [](const Song& s, const SungLine* l) { return l >= s.parts[0].lines.data() && l < s.parts[0].lines.data() + s.parts[0].lines.size(); };
    if (std::all_of(have.begin(), have.end(), [&](const SungSpan& f) { return inLead(was, lineOf(was, f.lines[0])); }) && was.parts.size() > 1)
        for (size_t j = 0; j < lines.size(); ++j)
            if (!inLead(shown, lines[j]) && twins.count(lines[j]->id)) fresh[j] = 0;
    // Y las partes sin letra: lo que se diga en ellas va con ellas.
    std::vector<Move> silent;
    std::set<int> met;
    for (size_t i = 0; i < before.bare.size(); ++i) {
        const Bare& x = before.bare[i];
        int at = bareIn(shown, x.part, i == 0 && x.from <= 0, i + 1 == before.bare.size() && !have.empty() && x.from >= have.back().from);
        if (at >= 0 && !met.insert(at).second) at = -1;   // repetida: sobra una
        Move m{x.from, x.to, x.from, 0, at < 0, false, x.part, nullptr};
        if (at >= 0) {
            const int64_t a = at ? p.song.start + samples(now.sections[size_t(at)].firstBar * now.barTicks()) : std::min<int64_t>(x.from, 0), b = p.song.start + samples((now.sections[size_t(at)].firstBar + now.sections[size_t(at)].bars) * now.barTicks());
            m.shift = at == 0 && x.to < INT64_MAX / 8 ? b - x.to : a - x.from;   // en la entrada cuenta lo que falta para cantar
            if (std::llabs(m.shift) <= snap) m.shift = 0;
        }
        silent.push_back(std::move(m));
    }
    const auto still = [](const Move& m) { return m.shift == 0 && !m.gone && !m.quiet; };
    const bool moving = !std::all_of(moves.begin(), moves.end(), still) || !std::all_of(silent.begin(), silent.end(), still);
    const int64_t least = p.sampleRate / 50, step = p.sampleRate / 200;
    std::vector<Loose> gone;
    std::vector<std::string> ids;
    std::string voice;   // la pista de su voz, por si vuelve algo de una que ya no está
    for (const Track& t : p.tracks) {
        if (own(p, t) && (byPhrases(t) || music)) ids.push_back(t.id);
        if (voice.empty() && own(p, t) && byPhrases(t) && isVocalRole(roleOf(t))) voice = t.id;
    }
    // Los movimientos de una pista: los de los versos y, donde diga algo en una parte sin letra, el suyo.
    const auto movesOf = [&](const Track& t, bool phrases) {
        std::vector<Move> v = moves;
        std::vector<double> loud;
        const int64_t tick = std::max(1, p.sampleRate / 100);
        if (phrases && std::any_of(t.clips.begin(), t.clips.end(), [&](const Clip& c) { return !sungHere(p, t, c); })) loud = powerOf(p, pool, t, 0, t.clips.empty() ? 0 : p.contentEnd());
        for (Move m : silent) {
            if (phrases) {
                int64_t after = -1, ahead = -1;
                for (const Move& x : moves)
                    if (x.from + x.to < 2 * m.from) after = std::max(after, x.to);
                    else if (ahead < 0 || x.from < ahead) ahead = x.from;
                const auto on = aloneIn(loud, tick, m.from, m.to, after, ahead);
                if (!on) continue;
                m.from = on->first, m.to = on->second;
            }
            v.push_back(std::move(m));
        }
        std::stable_sort(v.begin(), v.end(), [](const Move& a, const Move& b) { return a.from < b.from; });
        return v;
    };
    const std::vector<VoiceCut> known = std::exchange(now.cuts, {});
    std::vector<Loose> trims;
    std::set<std::string> came;
    for (const std::string& id : ids) {
        if (!moving) break;
        Track& t = *p.findTrack(id);
        const bool phrases = byPhrases(t), ours = std::any_of(t.clips.begin(), t.clips.end(), [&](const Clip& c) { return sungHere(p, t, c); });
        if (std::none_of(t.clips.begin(), t.clips.end(), [&](const Clip& c) { return !sungHere(p, t, c); })) continue;
        const std::vector<Move> mine = movesOf(t, phrases);
        const std::vector<Piece> pieces = piecesOf(p, pool, t, mine, phrases);
        // Qué se canta en un trozo de un clip, para poder devolverlo.
        const auto says = [&](const Clip& c) {
            std::vector<KeptVoice> v;
            for (const Move& m : mine) {
                if (m.from + m.to < 2 * c.start || m.from + m.to >= 2 * c.end()) continue;
                if (m.line) v.push_back({plainText(m.line->line.text), partName(was, m.line->section), id, edit::stretchSource(c), sourceAt(c, m.from), sourceAt(c, m.to), 0, tuneOf(*m.line, c)});
                else if (phrases) v.push_back({"", m.text, id, edit::stretchSource(c), sourceAt(c, m.from), sourceAt(c, m.to), int(std::lround(double(m.from - m.bar) / k)), {}});
            }
            return v;
        };
        std::vector<Clip> keep;
        const std::vector<Clip> all = t.clips;
        for (const Clip& c : all) {
            if (sungHere(p, t, c)) {
                keep.push_back(c);
                continue;
            }
            // Qué trozos suyos van con cada tramo. Un pedacito al otro lado de la raya no se separa: es de la misma frase.
            struct Span {
                const Piece* piece;
                int64_t a, b;
            };
            std::vector<Span> spans;
            for (const Piece& x : pieces) {
                const int64_t a = std::max({c.start, x.from, x.gone ? 0 : -x.shift}), b = std::min(c.end(), x.to);
                // Lo que caería antes del principio de la canción también se guarda.
                if (const int64_t z = std::min({c.end(), x.to, -x.shift}); phrases && !x.gone && !c.midi && z - std::max(c.start, x.from) >= least) gone.push_back({id, partOf(p, c, std::max(c.start, x.from), z), {}, {}});
                if (b > a) spans.push_back({&x, a, b});
            }
            for (size_t i = 0; phrases && spans.size() > 1 && i < spans.size();) {
                const auto size = [&](size_t j) { return spans[j].b - spans[j].a; };
                const bool left = i > 0 && spans[i - 1].b == spans[i].a, right = i + 1 < spans.size() && spans[i + 1].a == spans[i].b;
                if (size(i) >= p.sampleRate * 8 / 100 || (!left && !right)) {
                    ++i;
                    continue;
                }
                if (left && (!right || size(i - 1) >= size(i + 1))) spans[i - 1].b = spans[i].b;
                else spans[i + 1].a = spans[i].a;
                spans.erase(spans.begin() + long(i));
            }
            bool first = true;
            for (const auto& [piece, a, b] : spans) {
                const Piece& x = *piece;
                if (b - a < std::min(least, c.length)) continue;
                Clip n = partOf(p, c, a, b);
                if (x.gone) {
                    if (c.midi || roleOf(t) == TrackRole::Drums) continue;
                    std::vector<KeptVoice> v = says(n);
                    gone.push_back({id, std::move(n), std::move(v), {}});
                    continue;
                }
                // Lo que se recorta porque se monta con lo de al lado queda apuntado.
                if (phrases && !c.midi) {
                    const auto lineAt = [&](int64_t at, bool end) {
                        const SungLine* l = nullptr;
                        for (const Move& m : mine)
                            if (m.line && (end ? m.to : m.from) == at) l = m.line;
                        return l;
                    };
                    const auto beside = [&](bool after) {   // con quién se monta: el que ahora tiene al lado
                        const Piece* q = nullptr;
                        for (const Piece& y : pieces)
                            if (&y != &x && !y.gone && (after ? y.first + y.shift >= x.first + x.shift && (!q || y.first + y.shift < q->first + q->shift) : y.first + y.shift <= x.first + x.shift && (!q || y.first + y.shift > q->first + q->shift))) q = &y;
                        return q ? lineAt(after ? q->first : q->last, !after) : nullptr;
                    };
                    const auto note = [&](bool tail, int64_t from, int64_t till) {
                        if (till <= from) return;
                        const Clip whole = tail ? partOf(p, c, a, till) : partOf(p, c, from, b);
                        const SungLine* const l = lineAt(tail ? x.last : x.first, tail);
                        if (!noteCut(p, now, id, whole, n, tail, (tail ? "Final de «" + (l ? tailOf(l->line) : c.name) : "Principio de «" + (l ? shortText(l->line) : c.name)) + "»", &pool, trims)) return;
                        if (std::none_of(known.begin(), known.end(), [&](const VoiceCut& q) { return q == now.cuts.back(); })) out.trimmed.push_back(overlapText(was, l, beside(tail), tail));
                    };
                    if (b == x.to) note(true, b, std::min(c.end(), x.wasTo));
                    if (a == x.from) note(false, std::max(c.start, x.wasFrom), a);
                }
                n.start += x.shift;
                if (x.quiet) n.muted = true, out.silenced = true;
                if (!std::exchange(first, false)) n.id = newId();
                keep.push_back(std::move(n));
            }
        }
        std::stable_sort(keep.begin(), keep.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
        t.clips = std::move(keep);
        if (ours) continue;   // la curva de esa pista es de lo que canta el programa
        moveCurve(t.volumeAuto, pieces, step);
        for (ParamLane& l : t.paramAuto) moveCurve(l.points, pieces, step);
    }
    // Lo que ya no está. Si es una copia de algo que sigue sonando (un estribillo repetido a mano) no hay nada que guardar.
    int64_t end = 0;
    for (const Track& t : p.tracks)
        if (!edit::setAside(p, t))
            for (const Clip& c : t.clips) end = std::max(end, c.end());
    std::erase_if(gone, [&](const Loose& g) { return stillThere(p, g) || !sounds(p, pool, g.clip); });
    for (Loose& g : gone) {
        for (size_t i = 0; i < have.size(); ++i) {   // se llama como empieza
            if (!moves[i].gone || !sung[i] || moves[i].from >= g.clip.end() || moves[i].to <= g.clip.start) continue;
            if (g.name.empty()) g.name = moves[i].text;
            if (!g.clip.muted && std::find(out.aside.begin(), out.aside.end(), moves[i].text) == out.aside.end()) out.aside.push_back(moves[i].text);
        }
        for (const KeptVoice& x : g.says)
            if (x.words.empty() && !g.clip.muted && std::find(out.aside.begin(), out.aside.end(), x.part) == out.aside.end()) out.aside.push_back(x.part);
        if (g.name.empty() && !g.says.empty()) g.name = g.says[0].part;
    }
    // Primero vuelve lo que estaba guardado, y luego se guarda lo de ahora: así no se confunden.
    if (!now.kept.empty()) {
        bringBack(p, now, lines, fresh, voice, pool, came, out);
        tidyAside(p);
    }
    gone.insert(gone.end(), std::make_move_iterator(trims.begin()), std::make_move_iterator(trims.end()));
    keepAside(p, now, std::move(gone), end);
    // Las que vuelven calladas, si lo demás está cantado.
    const std::vector<SungSpan> after = phrasesNow(p, shown);
    if (2 * std::count(sung.begin(), sung.end(), 1) > std::ptrdiff_t(sung.size()) && std::any_of(fresh.begin(), fresh.end(), [](char x) { return x != 0; })) {
        const std::set<std::string> voiced = ownVoice(p, shown, &pool).lines;
        std::map<std::string, std::pair<int, int>> parts;   // versos que vuelven, y cuántos con voz
        for (size_t j = 0; j < lines.size(); ++j) {
            if (!fresh[j]) continue;
            const std::string words = plainText(lines[j]->line.text);
            const auto t = twins.find(lines[j]->id);
            const bool knew = (t != twins.end() && sameWords(*t->second, *lines[j])) || std::any_of(was.kept.begin(), was.kept.end(), [&](const KeptVoice& x) { return x.words == words; }) ||
                              std::any_of(was.gone.begin(), was.gone.end(), [&](const GoneVerse& g) { return std::any_of(g.lines.begin(), g.lines.end(), [&](const SungLine& l) { return plainText(l.line.text) == words; }); });
            if (!knew) continue;
            std::pair<int, int>& n = parts[partName(shown, lines[j]->section)];
            ++n.first, n.second += int(voiced.count(lines[j]->id));
        }
        for (const auto& [part, n] : parts)
            if (n.second == 0) out.bare.push_back(part);
    }
    const std::vector<VoiceCut> made = std::exchange(now.cuts, known);   // lo que se acaba de recortar no se devuelve
    const std::vector<std::string> cut = mendVoice(p, now, shown, after, [&](const Clip& l, const Clip& r) { return came.count(l.id) || came.count(r.id); }, &pool);
    now.cuts.insert(now.cuts.end(), made.begin(), made.end());
    out.trimmed.insert(out.trimmed.end(), cut.begin(), cut.end());
    // Las marcas que haya puesto la persona, con su compás.
    if (!music || !moving) return;
    std::vector<Move> bars = moves;
    bars.insert(bars.end(), silent.begin(), silent.end());
    std::stable_sort(bars.begin(), bars.end(), [](const Move& a, const Move& b) { return a.from < b.from; });
    for (Marker& m : p.markers) {
        if (std::find(p.beat.markerIds.begin(), p.beat.markerIds.end(), m.id) != p.beat.markerIds.end()) continue;
        for (const Piece& x : piecesOf(p, pool, Track(), bars, false))
            if (!x.gone && m.position >= x.from && m.position < x.to) {
                m.position = std::max<int64_t>(0, m.position + x.shift);
                break;
            }
    }
    std::stable_sort(p.markers.begin(), p.markers.end(), [](const Marker& a, const Marker& b) { return a.position < b.position; });
}

// Sube o baja lo que ha puesto la persona, menos la batería. El autotune va con la canción. Lo guardado aparte, también: puede volver.
void transpose(Project& p, const MediaPool& pool, int semitones, const std::function<bool(const Track&, const Clip&)>& which = nullptr) {
    for (Track& t : p.tracks) {
        if (!(own(p, t) || edit::setAside(p, t)) || roleOf(t) == TrackRole::Drums) continue;
        for (Clip& c : t.clips) {
            if (sungHere(p, t, c) || (which && !which(t, c))) continue;
            edit::StretchSettings s = c.midi ? edit::StretchSettings{} : edit::stretchSettings(c);
            if (!c.midi && c.stretch.empty()) s.mode = stretch::modeForRole(t.role);
            s.semitones += semitones;
            const auto m = pool.get(edit::stretchSource(c));
            edit::stretchClip(c, s, m && m->buffer ? m->buffer->frames : 0, pitch::hopFor(p.sampleRate));
        }
        if (which) continue;   // quien elige qué se mueve se ocupa también de esto
        for (Effect& e : t.inserts)
            if (e.type == FxType::Tune) e.params[fxp::TuneKey] = float(((int(std::lround(e.params[fxp::TuneKey])) + semitones) % 12 + 12) % 12);
    }
}

std::string named(const std::vector<std::string>& v) {
    std::string s = "«" + v[0] + "»";
    if (v.size() == 2) return s + " y «" + v[1] + "»";
    return v.size() > 2 ? s + " y " + std::to_string(v.size() - 1) + " versos más" : s;
}

}  // namespace

OwnVoice ownVoice(const Project& p, const Song& s, const MediaPool* pool) {
    OwnVoice out;
    const std::vector<SungSpan> have = phrasesNow(p, s);
    std::vector<std::pair<int, std::string>> by;
    for (const Track& t : p.tracks) {
        if (t.isInstrument() || !own(p, t) || !isVocalRole(roleOf(t))) continue;
        const std::vector<char> on = coveredBy(p, t, have, pool);
        int n = 0;
        for (size_t i = 0; i < have.size(); ++i) {
            if (!on[i]) continue;
            ++n;
            out.lines.insert(have[i].lines.begin(), have[i].lines.end());
            if (!t.mute) out.heard.insert(have[i].lines.begin(), have[i].lines.end());
        }
        if (n) by.push_back({-n, t.id});
    }
    std::stable_sort(by.begin(), by.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (auto& [n, id] : by) out.tracks.push_back(std::move(id));
    return out;
}

std::vector<std::pair<double, double>> guideOver(const Project& p, const MediaPool* pool) {
    std::vector<std::pair<double, double>> out;
    const Track* const t = p.song.empty() ? nullptr : p.findTrack(p.song.melodyId);
    Song s;
    if (!t || t->mute || t->volumeDb <= -40 || t->clips.empty() || !currentSong(p, s)) return out;
    const std::set<std::string> heard = ownVoice(p, s, pool).heard;
    for (const SungSpan& f : phrasesNow(p, s))
        if (lineOf(s, f.lines[0]) == s.find(f.lines[0]) && heard.count(f.lines[0])) out.push_back({double(f.from) / p.sampleRate, double(f.to) / p.sampleRate});
    return out;
}

void cutOwnVoice(Project& p, const std::vector<int64_t>& at, const MediaPool* pool) {
    Song s;
    const auto mine = [&](const Track& t) { return own(p, t) && byPhrases(t) && std::any_of(t.clips.begin(), t.clips.end(), [&](const Clip& c) { return !c.midi && !sungHere(p, t, c); }); };
    if (at.empty() || std::none_of(p.tracks.begin(), p.tracks.end(), mine) || !currentSong(p, s)) return;
    const std::vector<SungSpan> have = phrasesNow(p, s);
    const int64_t spill = std::llround(p.samplesPerBeat() * edit::kSpillBeats);
    for (const int64_t bar : at) {
        int64_t end = INT64_MIN, next = INT64_MAX;
        for (const SungSpan& f : have) {
            const bool after = f.from >= bar || (bar - f.from <= spill && f.to - bar > bar - f.from);   // coge carrerilla: ya es de la parte que empieza
            after ? next = std::min(next, f.from) : end = std::max(end, f.to);
        }
        if (next == INT64_MAX) next = std::max(bar, end) + 2 * p.sampleRate;
        const int64_t sung = end;
        if (end == INT64_MIN) end = std::min(bar, next) - p.sampleRate / 5;   // delante no canta nadie
        for (Track& t : p.tracks) {
            if (!mine(t)) continue;
            const int64_t cut = std::clamp(restAt(p, pool, t, std::min(end, next), next, bar), bar - spill, bar + spill);
            if (std::llabs(cut - bar) < p.sampleRate / 200) continue;   // en el compás no se parte nada
            std::vector<std::string> cross;
            for (const Clip& c : t.clips) {
                if (c.midi || c.start >= cut || c.end() <= cut || sungHere(p, t, c)) continue;
                // Si ya empieza (o acaba) en ese mismo hueco, va entero con su parte: partirlo dejaría un trocito suelto.
                const int64_t whole = std::min(spill, c.length / 4);
                if ((bar - c.start <= whole && c.start >= sung) || (c.end() - bar <= whole && c.end() <= next)) continue;
                cross.push_back(c.id);
            }
            for (const std::string& c : cross) edit::splitClip(p, c, cut);
        }
    }
}

std::string joinByParts(Project& p, const std::vector<int64_t>& at, const MediaPool* pool) {
    Song s;
    if (p.song.empty() || !songFromText(p.song.recipe, s)) return {};
    const int64_t near = std::llround(p.samplesPerBeat() * edit::kSpillBeats) + p.sampleRate, half = p.sampleRate / 200;
    const auto here = [&](const Clip& l, const Clip& r) { return std::any_of(at.begin(), at.end(), [&](int64_t x) { return std::llabs(r.start - x) < near && std::llabs(l.end() - x) < near; }); };
    // Leer dónde está cada frase cuesta: solo si hay algo que juntar, o que devolver.
    const bool any = !s.cuts.empty() || std::any_of(p.tracks.begin(), p.tracks.end(), [&](const Track& t) {
        return own(p, t) && byPhrases(t) && std::any_of(t.clips.begin(), t.clips.end(), [&](const Clip& l) {
                   return !l.muted && !l.midi && std::any_of(t.clips.begin(), t.clips.end(), [&](const Clip& r) { return !r.muted && !r.midi && r.start > l.start && l.end() - r.start > 4 * half && r.end() > l.end() && here(l, r); });
               });
    });
    Song cur;
    if (!any || !currentSong(p, cur)) return {};
    const std::vector<SungSpan> have = phrasesNow(p, cur);
    if (have.empty()) return {};
    const std::vector<VoiceCut> was = s.cuts;
    const std::vector<std::string> told = mendVoice(p, s, cur, have, here, pool);
    if (!(s.cuts == was)) store(p, s);
    std::string t;
    for (const std::string& x : told) t += (t.empty() ? "" : " ") + x + ".";
    return told.empty() ? t : t + " Lo que no cabe se queda callado en «" + std::string(edit::kAsideTrack) + "», y vuelve solo si las separas.";
}

std::string keepCut(Project& p, const std::vector<std::pair<std::string, Clip>>& gone, const MediaPool* pool) {
    Song cur, s;
    if (gone.empty() || !currentSong(p, cur) || !songFromText(p.song.recipe, s)) return {};
    const std::vector<SungSpan> have = phrasesNow(p, cur);
    const std::vector<Bare> bare = bareParts(p, cur, have);
    const double k = ticksToSamples(p, cur.bpm);
    std::set<std::string> ids;
    int64_t from = INT64_MAX, to = 0, end = 0;
    for (const auto& [id, c] : gone) ids.insert(c.id), from = std::min(from, c.start), to = std::max(to, c.end());
    std::vector<Loose> v;
    std::vector<std::string> parts;
    for (const auto& [id, c] : gone) {
        const Track* const t = p.findTrack(id);
        if (!t || t->isInstrument() || c.midi || !own(p, *t) || roleOf(*t) == TrackRole::Drums || sungHere(p, *t, c)) continue;
        Loose g{id, c, {}, {}};
        for (const SungSpan& f : have) {
            if (f.from + f.to < 2 * c.start || f.from + f.to >= 2 * c.end()) continue;
            const SungLine& l = *lineOf(cur, f.lines[0]);
            g.says.push_back({plainText(l.line.text), partName(cur, l.section), id, edit::stretchSource(c), sourceAt(c, f.from), sourceAt(c, f.to), 0, tuneOf(l, c)});
            if (g.name.empty()) g.name = shortText(l.line);
        }
        if (g.says.empty())
            for (const Bare& x : bare)
                if (c.start + c.length / 2 >= x.from && c.start + c.length / 2 < x.to) g.name = x.part, g.says.push_back({"", x.part, id, edit::stretchSource(c), sourceAt(c, c.start), sourceAt(c, c.end()), int(std::lround(double(c.start - x.from) / k)), {}});
        // Una copia de algo que sigue sonando no hace falta guardarla. Y sin poder oírla, solo lo que es de un verso.
        if (stillThere(p, g, ids) || (pool ? !sounds(p, *pool, c) : g.says.empty() || g.says[0].words.empty())) continue;
        if (!c.muted && !g.says.empty() && std::find(parts.begin(), parts.end(), g.says[0].part) == parts.end()) parts.push_back(g.says[0].part);
        v.push_back(std::move(g));
    }
    if (v.empty()) return {};
    for (const Track& t : p.tracks)
        if (!edit::setAside(p, t))
            for (const Clip& c : t.clips) end = std::max(end, c.end());
    keepAside(p, s, std::move(v), std::max<int64_t>(p.sampleRate, end - (to - from)));
    store(p, s);
    std::string what;
    for (size_t i = 0; i < parts.size(); ++i) what += (i == 0 ? " en " : i + 1 == parts.size() ? " y " : ", ") + withThe(parts[i]);
    const bool one = parts.size() < 2;
    return "Lo que habías grabado" + what + " no se borra: está callado en la pista «" + std::string(edit::kAsideTrack) + "». Si vuelves a poner " + (one ? "esa parte, vuelve con ella." : "esas partes, vuelve con ellas.");
}

Against against(const Song& before, const Song& after, const std::set<std::string>& recorded) {
    Against x;
    std::map<std::string, const SungLine*> now;
    for (const auto& [id, o] : twinsOf(after, before)) now[o->id] = lineOf(after, id);
    std::map<int, int> ups;
    for (const std::string& id : recorded) {
        const SungLine* const o = lineOf(before, id);
        if (!o) continue;
        ++x.recorded;
        const SungLine* const l = now.count(id) ? now[id] : nullptr;
        int up = 0;
        if (!l) ++x.lost;
        else if (!sameWords(*o, *l)) ++x.words;
        else if (!sameTune(*o, *l, up)) ++x.tune;
        else if (o->delivery != Delivery::Spoken) ++ups[folded(up)];
    }
    int most = 0;
    for (const auto& [up, n] : ups)
        if (n > most) most = n, x.semitones = up;
    return x;
}

bool holdMusic(const Song& s, const beat::ParsedRequest& asked, beat::BeatRequest& music) {
    if (asked.kind != beat::RequestKind::Change) return false;
    const beat::BeatRequest was = music, now = musicOf(s);
    if (!asked.tempo) music.bpm = s.bpm;
    const bool mood = music.mood != now.mood || music.mood2 != now.mood2;   // otro ambiente trae otros acordes sin que nadie los pida
    if (mood && music.genre == now.genre && (!music.fixedMode || music.mode == now.mode)) {
        music.mode = s.scale == pitch::Scale::Major ? 1 : 2;
        music.seeds.harmony = now.seeds.harmony;
        if (music.key < 0 || music.key == now.key) {
            music.progression.clear();
            for (const Chord& c : s.chords) music.progression += (music.progression.empty() ? "" : " ") + compose::chordName(c);
        }
    }
    return !(music == was);
}

// Las dos con todo lo que se da por sabido ya puesto, para compararlas. 'a' es la de la canción.
static void fill(const Song& s, SongRequest& a, SongRequest& b) {
    a.beat = musicOf(s);
    if (b.beat.bpm <= 0) b.beat.bpm = s.bpm;
    if (b.beat.key < 0) b.beat.key = a.beat.key;
    if (b.beat.mode == 0) b.beat.mode = a.beat.mode;
    if (b.beat.palette < 0) b.beat.palette = a.beat.palette;
    a.beat.text = b.beat.text;
    a.beat.sung.clear(), b.beat.sung.clear();
}

bool onlyTempo(const Song& s, const SongRequest& r, double& bpm) {
    SongRequest a = s.request, b = r;
    fill(s, a, b);
    bpm = b.beat.bpm;
    a.beat.bpm = bpm, a.beat.fixedBpm = b.beat.fixedBpm;
    return std::fabs(bpm - s.bpm) > 0.01 && a == b;
}

bool sameRequest(const Song& s, const SongRequest& r) {
    SongRequest a = s.request, b = r;
    fill(s, a, b);
    a.beat.fixedKey = b.beat.fixedKey, a.beat.fixedMode = b.beat.fixedMode;
    return std::fabs(a.beat.bpm - b.beat.bpm) < 0.01 && (a.beat.bpm = b.beat.bpm, a.beat.fixedBpm = b.beat.fixedBpm, a == b);
}

KeyMove otherKey(const Song& s, SongRequest& r, int by) {
    KeyMove k;
    const SongRequest& was = s.request;
    // Otro género, otra voz, otros acordes u otra idea es otra canción: esa se compone.
    if (!s.ok || r.beat.genre != was.beat.genre || !(r.seeds == was.seeds) || r.beat.seeds.harmony != was.beat.seeds.harmony || r.voice.low != was.voice.low || r.voice.mid != was.voice.mid || r.voice.high != was.voice.high) return k;
    const beat::BeatRequest now = musicOf(s);
    const auto mod = [](int v) { return ((v % 12) + 12) % 12; };
    const bool major = s.scale == pitch::Scale::Major;
    const int lift = r.transpose - was.transpose;
    k.named = r.beat.key >= 0 && r.beat.key != now.key;
    k.key = k.named ? r.beat.key : mod(s.key + lift);
    k.major = r.beat.mode == 0 ? major : r.beat.mode == 1;
    k.turn = k.major != major;
    const int way = mod(k.key - s.key);
    k.by = lift != 0 && mod(lift) == way ? lift : by != 0 && way != 0 && mod(by) == way ? by : beat::semitonesTo(s.key, k.key);
    if (!k.any()) return k;
    const std::string chords = beat::inKey(now, k.key, k.major ? 1 : 2).progression;
    if (r.beat.progression != chords && r.beat.progression != was.beat.progression) return {};
    // Lo demás, como si la canción ya estuviera en ese tono.
    r.beat.progression = chords;
    if (r.beat.key >= 0) r.beat.key = k.key;
    r.transpose = std::clamp(was.transpose + k.by, -SongRequest::kMaxTranspose, SongRequest::kMaxTranspose);
    return k;
}

namespace {

// Los acordes con el sitio de cada parte: qué grado suena debajo de una nota.
struct Ground {
    std::vector<int> from;               // donde empieza cada parte, en pulsos
    std::vector<Chord> chords;
    std::vector<int> ticks;
    int key = 0;
    int above(int tick) const {
        const int t = tick + 20;         // una nota adelantada va con el acorde que viene
        int at = 0, loop = 0;
        for (const int x : from)
            if (x <= t) at = std::max(at, x);
        for (const int x : ticks) loop += x;
        int left = loop > 0 ? std::max(0, t - at) % loop : 0;
        size_t k = 0;
        while (k + 1 < chords.size() && left >= ticks[k]) left -= ticks[k++];
        return chords.empty() ? 0 : chords[k].root - key;
    }
};
Ground groundOf(const Song& s) {
    Ground g{{}, s.chords, s.chordTicks, s.key};
    for (const SongSection& x : s.sections) g.from.push_back(x.firstBar * s.barTicks());
    return g;
}
int moved(int pitch, int tick, const KeyMove& k, const Ground& g) { return std::clamp(pitch + k.by + (k.turn ? beat::turnStep(pitch - g.key, g.above(tick), k.major) : 0), 0, 127); }

}  // namespace

Song inKey(const Song& s, const KeyMove& k) {
    Song n = s;
    if (!k.any()) return n;
    const Ground g = groundOf(s);
    for (VoicePart& v : n.parts)
        for (SungLine& l : v.lines)
            for (auto& x : l.notes)
                for (SungNote& q : x) q.pitch = moved(q.pitch, q.start, k, g);
    const int mode = k.major ? 1 : 2;
    beat::BeatRequest& b = n.request.beat;
    b.progression = beat::inKey(musicOf(s), k.key, mode).progression;
    if (b.key >= 0 || k.named) b.key = k.key;
    if (b.mode != 0 || k.turn) b.mode = mode;
    b.fixedKey = b.fixedKey || k.named, b.fixedMode = b.fixedMode || k.turn;
    n.request.transpose = std::clamp(s.request.transpose + k.by, -SongRequest::kMaxTranspose, SongRequest::kMaxTranspose);
    n.beat = beat::inKey(s.beat, k.key, mode);
    const beat::BeatPlan plan = beat::compose(n.beat);
    n.key = plan.key, n.scale = plan.scale, n.chords = plan.chords, n.chordTicks = plan.chordTicks;
    const int lift = n.request.transpose - s.request.transpose;   // el registro va con lo que se le ha pedido a la voz
    n.low = std::clamp(s.low + lift, 0, 127), n.high = std::clamp(s.high + lift, 0, 127);
    return n;
}

bool rekey(Project& p, const MediaPool& pool, const KeyMove& k, const KeyOptions& o, std::vector<std::string>* redo) {
    Song s;
    if (redo) redo->clear();
    if (!k.any() || !currentSong(p, s)) return false;
    const bool shaped = reshaped(p);
    const Ground g = groundOf(s);
    Song next = inKey(s, k);
    if (redo)
        for (const std::string& id : ownVoice(p, s, &pool).lines) {
            const SungLine *const a = lineOf(s, id), *const b = lineOf(next, id);
            int up = 0;
            if (a && b && a->delivery != Delivery::Spoken && (o.silence || !sameTune(*a, *b, up))) redo->push_back(id);
        }
    const double tick = ticksToSamples(p, s.bpm);
    const int64_t start = songStart(p, s);
    // La melodía. Con las partes movidas, el acorde de cada nota es el de su parte, donde esté ahora.
    Ground here = g;
    if (beat::BeatRequest q; shaped && k.turn && beat::currentRequest(p, q)) {
        const beat::BeatPlan plan = beat::compose(q);
        here = Ground{{}, plan.chords, plan.chordTicks, plan.key};
        for (const beat::SectionPlan& x : plan.sections) here.from.push_back(x.firstBar * plan.barTicks());
    }
    const auto turn = [&](Track& t) {
        for (Clip& c : t.clips)
            for (MidiNote& n : c.notes) n.pitch = moved(n.pitch, int(std::lround(double(c.start - c.offset + n.start - start) / tick)), k, here);
    };
    if (Track* const t = p.findTrack(p.song.melodyId)) turn(*t);
    // La música, con lo que tenga retocado, y con ella los coros y los instrumentos que haya puesto la persona. Sin instrumental, solo eso.
    if (!beat::rekey(p, k.key, k.major ? 1 : 2, k.by, &pool)) {
        for (Track& t : p.tracks)
            if (t.isInstrument() && t.id != p.song.melodyId && !isDrumMap(t.instrument.type) && t.role != TrackRole::Drums) turn(t);
        p.key = analysis::projectKeyName(k.key, !k.major);
    }
    // Lo grabado. La voz, lo que se haya dicho; lo demás que haya puesto la persona, con la canción.
    const auto voiced = [&](const Track& t) { return edit::setAside(p, t) || isVocalRole(roleOf(t)); };
    if (o.voice != 0) transpose(p, pool, o.voice, [&](const Track& t, const Clip& c) { return !c.midi && voiced(t); });
    if (const int by = std::abs(k.by) > 6 ? folded(k.by) : k.by; by != 0) transpose(p, pool, by, [&](const Track& t, const Clip& c) { return !c.midi && !voiced(t); });
    for (Track& t : p.tracks)   // el autotune, al tono nuevo también si se va a grabar otra vez
        for (Effect& e : t.inserts)
            if (e.type == FxType::Tune && !t.isInstrument()) {
                e.params[fxp::TuneKey] = float(((int(std::lround(e.params[fxp::TuneKey])) + k.by) % 12 + 12) % 12);
                if (k.turn && int(std::lround(e.params[fxp::TuneScale])) == int(s.scale)) e.params[fxp::TuneScale] = float(int(next.scale));
            }
    if (o.silence)
        for (Track& t : p.tracks)
            if (own(p, t) && !t.isInstrument() && isVocalRole(roleOf(t)))
                for (Clip& c : t.clips) c.muted = c.muted || !sungHere(p, t, c);
    // Lo que cantó el programa: si las partes están movidas no se puede volver a cantar, y va con la canción; si no, se canta otra vez.
    bool hear = o.silence;
    if (!s.sungBy.empty()) {
        if (shaped && !k.turn) {
            const int by = std::abs(k.by) > 6 ? folded(k.by) : k.by;
            for (Track& t : p.tracks)
                for (Clip& c : t.clips) {
                    if (!sungHere(p, t, c)) continue;
                    edit::StretchSettings q = edit::stretchSettings(c);
                    if (c.stretch.empty()) q.mode = stretch::modeForRole(t.role);
                    q.semitones += by;
                    const auto m = pool.get(edit::stretchSource(c));
                    edit::stretchClip(c, q, m && m->buffer ? m->buffer->frames : 0, pitch::hopFor(p.sampleRate));
                }
            const std::vector<std::string> owed = pendingLines(s);
            std::vector<std::string> done;
            for (const SungLine* l : versesOf(next))
                if (std::find(owed.begin(), owed.end(), l->id) == owed.end()) done.push_back(l->id);
            markSung(next, done);
        } else {
            hear = clearSung(p) > 0 || hear;
        }
    }
    if (Track* const t = p.findTrack(p.song.melodyId); t && hear) t->mute = false;
    store(p, next);
    return true;
}

bool retime(Project& p, const MediaPool& pool, double bpm, int* stuck) {
    Song s;
    if (stuck) *stuck = 0;
    if (!(bpm >= 40 && bpm <= 300) || !currentSong(p, s)) return false;
    const double k = s.bpm / bpm;
    const std::vector<std::string> owed = pendingLines(s);
    const std::string voice = s.sungBy;
    p.bpm = s.bpm;   // si la cuadrícula iba por su lado, vuelve con la canción
    if (!edit::scaleTempo(p, bpm)) return false;
    const int left = stretch::scaleAudio(p, pool, k);
    if (stuck) *stuck = left;
    s.bpm = s.beat.bpm = s.request.beat.bpm = bpm;
    if (!voice.empty()) {   // lo que cantó el programa va estirado con lo demás: sigue cantado
        std::vector<std::string> done;
        for (const SungLine* l : versesOf(s))
            if (std::find(owed.begin(), owed.end(), l->id) == owed.end()) done.push_back(l->id);
        markSung(s, done);
    }
    if (beat::BeatRequest r; beat::requestFromText(p.beat.recipe, r)) r.bpm = bpm, p.beat.recipe = beat::requestToText(r);
    store(p, s);
    return true;
}

bool reshaped(const Project& p) { return beat::formChanged(p) || !astray(p).empty(); }

std::string OwnChange::text() const {
    std::string t;
    const auto say = [&](const std::string& s) { t += (t.empty() ? "" : " ") + s; };
    if (moved && stretched) say("Tu voz va con el tempo nuevo, sin cambiar de tono, y cada frase se ha ido con su verso.");
    else if (moved) say("Cada frase que tenías grabada se ha ido con su verso.");
    else if (stretched) say("Tu voz va con el tempo nuevo, sin cambiar de tono.");
    const auto parts = [](const std::vector<std::string>& v) {
        std::string s;
        for (size_t i = 0; i < v.size(); ++i) s += (i == 0 ? "" : i + 1 == v.size() ? " y " : ", ") + withThe(v[i]);
        s[0] = s[0] == 'e' ? 'E' : 'L';
        return s;
    };
    if (!back.empty()) say(parts(back) + (back.size() == 1 ? " vuelve" : " vuelven") + " con tu voz.");
    if (!bare.empty()) say(parts(bare) + (bare.size() == 1 ? " vuelve" : " vuelven") + " sin tu voz: hay que grabar" + (bare.size() == 1 ? "lo." : "los."));
    if (!aside.empty()) say("Lo que cantabas en " + named(aside) + " ya no tiene sitio: está aparte, callado, en la pista «" + std::string(edit::kAsideTrack) + "». Si vuelves a poner esos versos, vuelve con ellos.");
    for (const std::string& x : trimmed) say(x + ".");
    if (!trimmed.empty()) say("Lo que no cabe está callado en «" + std::string(edit::kAsideTrack) + "».");
    const auto again = [](size_t n) { return std::string(n == 1 ? "hay que volver a grabarlo." : "hay que volver a grabarlos."); };
    if (!words.empty()) say(named(words) + (words.size() == 1 ? " dice" : " dicen") + " otra cosa: " + again(words.size()));
    if (!tune.empty()) say("Ha cambiado la melodía o la altura de " + named(tune) + ": " + again(tune.size()));
    if (silenced) say("Lo de antes se queda callado en su pista, sin borrarse.");
    if (stuck > 0) say(std::to_string(stuck) + (stuck == 1 ? " clip no se puede" : " clips no se pueden") + " estirar tanto y se queda a su velocidad.");
    return t;
}

bool putSong(Project& dst, Song& s, const beat::BeatBuild* music, const MediaPool& pool, const PutOptions& asked, PutResult& out, std::string& error) {
    out = PutResult{};
    PutOptions o = asked;
    Project p = dst;   // si algo no cabe, el proyecto se queda como estaba
    if (o.key.any() && !o.fresh) {   // primero lo que hay, al tono nuevo; lo demás se cambia sobre eso
        std::vector<std::string> again;
        rekey(p, pool, o.key, {o.semitones, o.silence}, &again);
        o.semitones = 0;
        out.own.silenced = o.silence && !again.empty();
        std::set<std::string> told;
        for (const std::string& id : again)
            if (const SungLine* const l = lineOf(s, id)) {
                out.own.redo.push_back(id);
                if (told.insert(plainText(l->line.text)).second) out.own.tune.push_back(shortText(l->line));
            }
    }
    Song was, noted;
    const bool known = currentSong(p, was), sang = songFromText(p.song.recipe, noted) && !noted.sungBy.empty();
    out.had = known && !o.fresh;
    if (out.had) out.was = was;
    // Dónde está ahora cada frase de la persona, antes de tocar nada.
    Before old;
    std::vector<SungSpan>& before = old.phrases;
    std::vector<char>& sung = old.sung;
    if (known) {
        before = phrasesNow(p, was);
        std::erase_if(before, [&](const SungSpan& f) { return !lineOf(was, f.lines[0]); });
        sung.assign(before.size(), 0);
        for (const Track& t : p.tracks) {
            if (t.isInstrument() || !own(p, t) || !isVocalRole(roleOf(t))) continue;
            const std::vector<char> on = coveredBy(p, t, before, &pool);
            for (size_t i = 0; i < on.size(); ++i) sung[i] = sung[i] || on[i];
        }
        old.origin = originOf(p, before, sung);
        old.bare = bareParts(p, was, before);
    }
    const bool mine = std::any_of(sung.begin(), sung.end(), [](char x) { return x != 0; });
    if (o.fresh) {   // la voz de la canción anterior no pinta nada en esta
        if (mine) {
            for (Track& t : p.tracks)
                if (!t.isInstrument() && own(p, t) && isVocalRole(roleOf(t)) && !t.clips.empty() && !t.mute) t.mute = true;
            out.notes.push_back("Tu voz era de la canción de antes: la he callado en su pista, sin borrarla.");
        }
        for (const auto& [part, id] : p.song.tracks) edit::removeTrack(p, id);
        p.song.tracks.clear();
        p.song.choirId.clear();
        p.song.asideId.clear();
    } else if (out.had && !o.back) {
        moveSung(p, was, s);   // si ahora hay más o menos compases, lo cantado se va con su verso
    }
    const bool faster = out.had && std::fabs(was.bpm - s.bpm) > 0.01;
    if (faster) {
        const double k = was.bpm / s.bpm;
        p.bpm = was.bpm;
        edit::scaleTempo(p, s.bpm);
        out.own.stuck = stretch::scaleAudio(p, pool, k);
        out.own.stretched = mine;
        for (SungSpan& f : before) f.from = std::llround(double(f.from) * k), f.to = std::llround(double(f.to) * k);
        for (Bare& x : old.bare) x.from = std::llround(double(x.from) * k), x.to = x.to > INT64_MAX / 8 ? x.to : std::llround(double(x.to) * k);
    }
    if (music) {
        beat::ApplyOptions b;
        // Si el tempo del proyecto ya no es el de la canción (se ha cambiado mientras tanto), su melodía va a cambiarlo: la música, también.
        b.setTempoAndKey = o.follow || std::fabs(p.bpm - s.bpm) > 0.01;
        b.only = o.only;
        beat::ApplyResult r;
        if (!beat::apply(p, *music, b, r, error)) return false;
        out.notes.insert(out.notes.end(), music->notes.begin(), music->notes.end());
        out.notes.insert(out.notes.end(), r.notes.begin(), r.notes.end());
    }
    ApplyResult r;
    ApplyOptions where;
    if (o.back) where.at = p.beat.empty() ? p.song.start : p.beat.start;
    where.choirs = o.choirs;
    if (!apply(p, s, where, r, error)) return false;
    out.notes.insert(out.notes.end(), r.notes.begin(), r.notes.end());
    if (out.had) {
        beat::BeatRequest q;
        followSong(p, was, s, old, pool, o, beat::currentRequest(p, q), out.own);
        store(p, s);
        if (o.semitones != 0) transpose(p, pool, o.semitones);
    }
    // Si no queda ninguna línea que case con lo que ya estaba cantado, esa voz va por otro lado: se quita de las pistas (con Ctrl+Z vuelve) y suena otra vez la
    // melodía de guía hasta que se cante. Si las notas son las mismas (más autotune, otro acento), la que hay sigue valiendo mientras tanto; y si se vuelve
    // atrás, no hay que cantarla otra vez. La guía que ha callado la persona, porque ya canta ella, no se enciende sola.
    const std::vector<const SungLine*> a = versesOf(was), b = versesOf(s);
    const bool same = out.had && was.bpm == s.bpm && std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const SungLine* x, const SungLine* y) { return x->line.text == y->line.text && x->notes == y->notes; });
    bool hear = o.fresh || out.own.silenced;
    if (o.back || (pendingLines(s).size() >= b.size() && !same)) hear = clearSung(p) > 0 || (sang && !mine) || hear;
    if (Track* const t = p.findTrack(p.song.melodyId); t && hear) t->mute = false;
    dst = std::move(p);
    return true;
}

}  // namespace surge::song
