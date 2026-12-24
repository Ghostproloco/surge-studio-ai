// La canción en el proyecto: la pista de la melodía con su letra, los cambios hechos a mano en el piano roll y las pistas
// de las voces cuando ya están cantadas.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <set>

#include "engine/rendering/render_graph.h"
#include "engine/timeline/midi_edit.h"
#include "services/export/exporter.h"
#include "services/jobs/job_manager.h"
#include "services/song/song_internal.h"
#include "services/util/paths.h"

namespace surge::song {

std::string labelOf(const Syllable& s) { return s.wordEnd || s.joined ? s.text : s.text + "-"; }

static double ticksToSamples(const Project& p) { return p.samplesPerBeat() / beat::kTicksPerBeat; }
double ticksToSamples(const Project& p, double bpm) { return double(p.sampleRate) * 60.0 / bpm / beat::kTicksPerBeat; }

std::string shortText(const Line& l) {
    Text t = toText32(l.text);
    if (t.size() > 28) t = t.substr(0, 27) + U"…";
    return toUtf8(t);
}

namespace {

constexpr const char* kGuideSound = "lead_flauta";   // se distingue bien encima de cualquier instrumental y no suena a voz
constexpr const char* kChoirSound = "voces_suaves";

// Un clip por parte de la canción. Si la primera frase empieza antes del compás (anacrusa), el clip la incluye.
std::vector<Clip> melodyClips(const Project& p, const Song& s, int64_t start, const std::vector<SungLine>& lines) {
    const double k = ticksToSamples(p);
    const auto at = [&](int tick) { return start + int64_t(std::llround(double(tick) * k)); };
    std::vector<int> cut;
    for (const SongSection& x : s.sections) cut.push_back(x.firstBar * s.barTicks());
    cut.push_back(s.ticks());
    const int grid = beat::kTicksPerBeat / 4;
    for (const SungLine& l : lines)
        if (!l.empty()) cut[size_t(l.section)] = std::min(cut[size_t(l.section)], std::max(0, l.start() / grid * grid));
    std::vector<Clip> out;
    for (size_t i = 0; i < s.sections.size(); ++i) {
        if (std::none_of(lines.begin(), lines.end(), [&](const SungLine& l) { return l.section == int(i) && !l.empty(); })) continue;
        Clip c;
        c.midi = true;
        c.name = s.sections[i].name;
        c.start = std::max<int64_t>(0, at(cut[i]));
        c.length = std::max<int64_t>(1, at(cut[i + 1]) - c.start);
        for (const SungLine& l : lines) {
            if (l.section != int(i)) continue;
            for (size_t n = 0; n < l.notes.size(); ++n)
                for (size_t j = 0; j < l.notes[n].size(); ++j) {
                    const SungNote& q = l.notes[n][j];
                    MidiNote m;
                    m.start = std::max<int64_t>(0, at(q.start) - c.start);
                    m.length = std::max<int64_t>(midi::kMinNoteLength, at(q.end()) - c.start - m.start);
                    m.pitch = q.pitch;
                    m.velocity = std::clamp(q.velocity, 1, 127);
                    m.text = j ? "-" : labelOf(l.line.syllables[n]);
                    c.length = std::max(c.length, m.start + m.length);   // la última nota puede entrar en la parte siguiente: que no se corte
                    c.notes.push_back(std::move(m));
                }
        }
        out.push_back(std::move(c));
    }
    return out;
}

// ---- Leer lo que ha tocado la persona ----
struct Found {
    SungNote note;
    std::string text;
};

// Notas de la pista de la melodía, en muestras de la línea temporal.
std::vector<midi::AbsNote> trackNotes(const Project& p) {
    std::vector<midi::AbsNote> all;
    if (const Track* t = p.findTrack(p.song.melodyId))
        for (const Clip& c : t->clips)
            if (c.midi && !c.muted) {
                const std::vector<midi::AbsNote> v = midi::audibleNotes(c);
                all.insert(all.end(), v.begin(), v.end());
            }
    std::stable_sort(all.begin(), all.end(), [](const midi::AbsNote& a, const midi::AbsNote& b) { return a.start < b.start; });
    return all;
}

// Dónde empieza la canción y a qué tempo va ahora su melodía. La persona puede haber movido la pista entera, o haber
// cambiado el tempo del proyecto: según sus ajustes, la canción se mueve con él o solo cambia la rejilla. Mandan las notas.
struct Place {
    int64_t start = 0;
    double bpm = 120;
    size_t votes = 0;   // cuántas notas están donde dice la canción
};

Place placeAt(const Project& p, const Song& s, const std::vector<midi::AbsNote>& have, double bpm) {
    std::vector<int64_t> want;
    const double k = ticksToSamples(p, bpm);
    for (const SungLine& l : s.parts[0].lines)
        for (const auto& v : l.notes)
            for (const SungNote& n : v) want.push_back(p.song.start + int64_t(std::llround(double(n.start) * k)));
    std::sort(want.begin(), want.end());
    if (have.empty() || want.empty()) return {p.song.start, bpm, 0};
    // El desplazamiento que más se repite, emparejando desde el principio y desde el final (puede haber notas de más).
    std::vector<int64_t> off;
    const size_t n = std::min(have.size(), want.size());
    for (size_t i = 0; i < n; ++i) off.push_back(have[i].start - want[i]), off.push_back(have[have.size() - 1 - i].start - want[want.size() - 1 - i]);
    std::sort(off.begin(), off.end());
    size_t from = 0, most = 0, at = 0;
    for (size_t i = 0; i < off.size(); ++i) {
        while (off[i] - off[from] > 8) ++from;
        if (i - from + 1 > most) most = i - from + 1, at = (i + from) / 2;
    }
    const bool moved = std::llabs(off[at]) > p.sampleRate / 50 && most > n;
    return {moved ? p.song.start + off[at] : p.song.start, bpm, most};   // sin su intro, la canción empieza antes del compás 1
}

Place placeOf(const Project& p, const Song& s) {
    const std::vector<midi::AbsNote> have = trackNotes(p);
    const Place own = placeAt(p, s, have, s.bpm);
    if (std::fabs(p.bpm - s.bpm) < 1e-6) return own;
    const Place moved = placeAt(p, s, have, p.bpm);
    return moved.votes >= own.votes ? moved : own;
}

// Qué nota es de qué sílaba: las que llevan su texto mandan; una nota nueva sin texto alarga la sílaba anterior o tapa el
// hueco de una que se ha quedado sin nota. Programación dinámica: es una línea, son pocas.
std::vector<int> matchNotes(const std::vector<Found>& notes, const std::vector<std::string>& labels) {
    const size_t n = notes.size(), m = labels.size();
    const double kMissing = 2.0, big = 1e9;
    // cost[i][j]: las primeras i notas colocadas y la última sílaba empezada es la j (1..m; 0: ninguna).
    std::vector<std::vector<double>> cost(n + 1, std::vector<double>(m + 1, big));
    std::vector<std::vector<int>> from(n + 1, std::vector<int>(m + 1, -1));   // sílaba anterior; m + 1: sigue en la misma
    cost[0][0] = 0;
    for (size_t i = 0; i < n; ++i)
        for (size_t j = 0; j <= m; ++j) {
            if (cost[i][j] >= big) continue;
            const std::string& t = notes[i].text;
            if (j > 0) {
                const double c = cost[i][j] + (t == "-" ? 0.0 : t.empty() ? 0.5 : 1.5);
                if (c < cost[i + 1][j]) cost[i + 1][j] = c, from[i + 1][j] = int(m) + 1;
            }
            for (size_t k = j + 1; k <= m; ++k) {
                const double c = cost[i][j] + kMissing * double(k - j - 1) + (t == labels[k - 1] ? 0.0 : t.empty() ? 0.6 : t == "-" ? 1.0 : 1.2);
                if (c < cost[i + 1][k]) cost[i + 1][k] = c, from[i + 1][k] = int(j);
            }
        }
    size_t last = 0;
    double best = big;
    for (size_t j = 1; j <= m; ++j)
        if (const double c = cost[n][j] + kMissing * double(m - j); c < best) best = c, last = j;
    std::vector<int> of(n, -1);
    for (size_t i = n, j = last; i > 0 && j > 0; --i) {
        of[i - 1] = int(j) - 1;
        if (from[i][j] <= int(m)) j = size_t(from[i][j]);
    }
    return of;
}

// ---- Las voces ----
TrackRole roleOf(VoiceRole r) {
    switch (r) {
        case VoiceRole::Lead: return TrackRole::LeadVocal;
        case VoiceRole::Double: return TrackRole::Doubles;
        case VoiceRole::Harmony: return TrackRole::Harmonies;
        default: return TrackRole::Adlibs;
    }
}

Effect effect(FxType t, std::initializer_list<std::pair<int, float>> values) {
    Effect e;
    e.id = newId();
    e.type = t;
    e.params = fxDefaults(t);
    for (const auto& [i, v] : values) e.params[size_t(i)] = fxClampParam(t, i, v);
    return e;
}

// Tramo de una línea dentro de su voz: desde que ha acabado la anterior hasta que empieza la siguiente, sin pisar las
// consonantes, que van antes de la nota.
std::pair<int, int> windowOf(const Song& s, const std::vector<SungLine>& lines, size_t i) {
    const int bar = s.barTicks();
    int a = std::max(0, lines[i].start() - bar), b = std::min(s.ticks(), lines[i].end() + bar);
    for (size_t j = 0; j < lines.size(); ++j) {
        if (j == i || lines[j].empty()) continue;
        if (lines[j].start() < lines[i].start()) a = std::max(a, lines[j].end() + (lines[i].start() - lines[j].end()) * 35 / 100);
        else b = std::min(b, lines[i].end() + (lines[j].start() - lines[i].end()) * 35 / 100);
    }
    return {std::min(a, lines[i].start()), std::max(b, lines[i].end())};
}

int trackIndexOf(const Project& p, const std::string& id) {
    for (size_t i = 0; i < p.tracks.size(); ++i)
        if (p.tracks[i].id == id) return int(i);
    return 0;
}

// Lo que ha cantado el programa. En los proyectos de antes no consta: se da todo por suyo.
bool sungByUs(const SongInfo& song, const Clip& c) {
    const auto known = [&](const std::string& id) { return !id.empty() && std::find(song.media.begin(), song.media.end(), id) != song.media.end(); };
    return song.media.empty() || known(c.mediaId) || known(c.tune.sourceMediaId) || known(c.restore.sourceMediaId) || known(c.stretch.sourceMediaId);
}

// Parte los clips de audio que pasen por ahí. 'sung': solo los que ha cantado el programa.
void cutAt(Project& p, const std::string& trackId, int64_t cut, bool sung = false) {
    std::vector<std::string> cross;
    for (const Clip& c : p.findTrack(trackId)->clips)
        if (!c.midi && c.start < cut && c.end() > cut && (!sung || sungByUs(p.song, c))) cross.push_back(c.id);
    for (const std::string& id : cross) edit::splitClip(p, id, cut);
}

// Calla lo que suene de esa pista entre dos posiciones, sin borrarlo. Con 'only', nada más esos audios.
void silence(Project& p, const std::string& trackId, int64_t a, int64_t b, const std::set<std::string>* only = nullptr) {
    if (b <= a) return;
    for (int64_t cut : {a, b}) cutAt(p, trackId, cut);
    const int64_t soft = p.sampleRate / 100;   // lo que queda a los lados, sin chasquido
    for (Clip& c : p.findTrack(trackId)->clips) {
        if (only && !only->count(c.mediaId)) continue;
        if (c.start >= a && c.end() <= b) c.muted = true;
        else if (c.end() == a) c.fadeOut = std::max(c.fadeOut, std::min(soft, c.length / 2));
        else if (c.start == b) c.fadeIn = std::max(c.fadeIn, std::min(soft, c.length / 2));
    }
}

// Una línea está cantada si su voz suena en su sitio. Si se ha borrado la pista, o el clip, vuelve a faltar. 'moved': las que ya no están donde
// dice la canción, porque se han metido o quitado compases; de esas no se puede decir, y se quedan como estaban.
void forgetLost(const Project& p, Song& s, const std::set<std::string>& moved) {
    const double k = ticksToSamples(p, s.bpm);
    const int64_t start = placeOf(p, s).start;
    std::set<std::string> done;
    bool any = false;
    for (const char* part : {"principal", "coros"}) {
        const auto v = std::find_if(s.parts.begin(), s.parts.end(), [&](const VoicePart& x) { return x.id == part; });
        if (v == s.parts.end()) continue;
        const auto at = std::find_if(p.song.tracks.begin(), p.song.tracks.end(), [&](const auto& x) { return x.first == part && p.findTrack(x.second); });   // puede quedar apuntada una que se borró
        const Track* const t = at == p.song.tracks.end() ? nullptr : p.findTrack(at->second);
        for (SungLine& l : v->lines) {
            if (l.empty() || l.sung.empty() || !done.insert(l.id).second) continue;   // los coros solo responden de las que cantan ellos solos
            if (moved.count(l.id)) {
                any = true;
                continue;
            }
            const int64_t a = start + int64_t(std::llround(double(l.start()) * k)), b = start + int64_t(std::llround(double(l.end()) * k));
            int64_t heard = 0;
            if (t)
                for (const Clip& c : t->clips)
                    if (!c.muted && !c.midi) heard += std::max<int64_t>(0, std::min(b, c.end()) - std::max(a, c.start));
            if (2 * heard >= b - a) {
                any = true;
                continue;
            }
            for (VoicePart& x : s.parts)
                for (SungLine& y : x.lines)
                    if (y.id == l.id && y.sung.size() > 16) y.sung.replace(0, 16, 16, '-');   // se sigue sabiendo qué voces la tenían
        }
    }
    if (!any) s.sungBy.clear();
}

// Baja todo lo que no son las voces de la canción.
void lowerMusic(Project& p, float db) {
    for (Track& t : p.tracks)
        if (t.id != p.song.melodyId && std::none_of(p.song.tracks.begin(), p.song.tracks.end(), [&](const auto& x) { return x.second == t.id; })) t.volumeDb = std::max(-60.0f, t.volumeDb + db);
}

std::vector<std::string> readEdits(const Project& p, Song& s, std::vector<std::string>* warnings, std::set<std::string>& moved);

}  // namespace

bool apply(Project& p, const Song& s, const ApplyOptions& o, ApplyResult& out, std::string& error) {
    out = ApplyResult{};
    if (!s.ok || s.parts.empty()) {
        error = s.error.empty() ? "La canción no está terminada. Vuelve a crearla." : s.error;
        return false;
    }
    if (std::all_of(s.parts[0].lines.begin(), s.parts[0].lines.end(), [](const SungLine& l) { return l.empty(); })) {
        error = "Esta letra no tiene ninguna línea que se pueda cantar.";
        return false;
    }
    Track* old = p.song.melodyId.empty() ? nullptr : p.findTrack(p.song.melodyId);
    if (old && !old->isInstrument()) old = nullptr;
    if (!old && p.tracks.size() >= size_t(kMaxTracks)) {
        error = "No caben más pistas en el proyecto. Quita alguna que no uses y vuelve a intentarlo.";
        return false;
    }
    int64_t start = o.at;
    if (start < 0) {
        Song was;
        start = old && songFromText(p.song.recipe, was) ? placeOf(p, was).start : !p.beat.empty() ? p.beat.start : 0;
    }
    if (std::fabs(p.bpm - s.bpm) > 0.01 || p.timeSigNum * s.den != s.num * p.timeSigDen) {
        const bool other = std::any_of(p.tracks.begin(), p.tracks.end(), [](const Track& t) { return !t.clips.empty(); });
        if (other) out.notes.push_back("El tempo del proyecto pasa a " + std::to_string(int(std::lround(s.bpm))) + " BPM, el de la canción.");
        p.bpm = s.bpm;
        p.timeSigNum = s.num;
        p.timeSigDen = s.den;
    }
    std::string id;
    if (old) id = old->id;
    else {
        Track& t = edit::addInstrumentTrack(p, "Melodía de la voz", InstrumentType::Lead);
        if (const InstrumentPreset* sound = findInstrumentPreset(kGuideSound)) t.instrument.params = sound->params, t.instrument.type = sound->type;
        t.role = TrackRole::LeadVocal;
        t.color = trackRoleColor(TrackRole::LeadVocal);
        t.volumeDb = -9.0f;
        id = t.id;
        edit::moveTrack(p, id, 0);
    }
    Track& t = *p.findTrack(id);
    std::vector<Clip> clips = melodyClips(p, s, start, s.parts[0].lines);
    // Si hay los mismos clips, conservan su identidad: el piano roll abierto sigue enseñando el suyo.
    const bool same = t.clips.size() == clips.size();
    for (size_t i = 0; i < clips.size(); ++i) clips[i].id = same ? t.clips[i].id : newId();
    t.clips = std::move(clips);
    if (o.setLyrics) {
        p.lyrics.clear();
        const double k = ticksToSamples(p);
        for (const SungLine& l : s.parts[0].lines)
            if (!l.empty()) p.lyrics.push_back({start + int64_t(std::llround(double(l.start()) * k)), l.line.text});
    }
    // Los coros, en otra pista y callada: suenan a la vez que la voz y despistan. Los dobles no hacen falta, que son la misma melodía.
    std::vector<SungLine> backing;
    for (size_t i = 1; i < s.parts.size(); ++i)
        if (s.parts[i].role != VoiceRole::Double) backing.insert(backing.end(), s.parts[i].lines.begin(), s.parts[i].lines.end());
    std::erase_if(backing, [](const SungLine& l) { return l.empty(); });
    if (p.findTrack(p.song.choirId) && backing.empty()) edit::removeTrack(p, p.song.choirId), p.song.choirId.clear();
    if (o.choirs && !backing.empty() && !p.findTrack(p.song.choirId) && p.tracks.size() < size_t(kMaxTracks)) {
        const InstrumentPreset* const sound = findInstrumentPreset(kChoirSound);
        Track& c = edit::addInstrumentTrack(p, "Melodía de los coros", sound ? sound->type : InstrumentType::Synth);
        if (sound) c.instrument.params = sound->params;
        c.role = TrackRole::Harmonies;
        c.color = trackRoleColor(TrackRole::Harmonies);
        c.volumeDb = -12.0f;
        c.mute = true;
        p.song.choirId = c.id;
        edit::moveTrack(p, p.song.choirId, trackIndexOf(p, id) + 1);
    }
    if (Track* const c = p.findTrack(p.song.choirId)) {
        c->clips = melodyClips(p, s, start, backing);
        for (Clip& x : c->clips) x.id = newId();
    }
    p.song.recipe = songToText(s);
    p.song.start = start;
    p.song.melodyId = id;
    std::erase_if(p.song.tracks, [&](const auto& x) { return !p.findTrack(x.second); });
    out.trackId = id;
    return true;
}

int moveSung(Project& p, const Song& was, Song& now) {
    if (p.song.empty() || !was.ok || !now.ok || was.bpm != now.bpm || was.barTicks() != now.barTicks()) return 0;
    // Las que ya estaban cantadas y suenan igual, y cuánto se ha movido cada una.
    struct Moved {
        std::string from;   // cómo se llamaba
        int shift = 0;
    };
    std::map<std::string, Moved> moved;
    const std::vector<std::string> owed = pendingLines(was);
    bool any = false;
    const std::map<std::string, const SungLine*> twins = twinsOf(now, was);
    // Un verso que se ha quitado no puede seguir sonando.
    for (const VoicePart& v : was.parts)
        if (v.id == "principal" || v.id == "coros")
            for (const SungLine& l : v.lines)
                any = any || (!l.empty() && !l.sung.empty() && std::none_of(twins.begin(), twins.end(), [&](const auto& x) { return x.second->id == l.id; }));
    for (const auto& [id, o] : twins) {
        int shift = 0;
        if (std::find(owed.begin(), owed.end(), o->id) != owed.end() || !sungAlike(was, o->id, now, id, shift)) continue;
        moved[id] = {o->id, shift};
        any = any || shift != 0 || id != o->id;
    }
    if (!any) return 0;
    const double k = ticksToSamples(p, was.bpm);
    const int64_t start = placeOf(p, was).start, soft = p.sampleRate / 200;
    const auto at = [&](int tick) { return start + int64_t(std::llround(double(tick) * k)); };
    for (const auto& [partId, trackId] : p.song.tracks) {
        const Track* t = p.findTrack(trackId);
        if (!t || t->isInstrument() || t->clips.empty()) continue;
        const auto partOf = [&](const Song& s) -> const VoicePart* {
            const auto x = std::find_if(s.parts.begin(), s.parts.end(), [&, name = partId](const VoicePart& v) { return v.id == name; });
            return x == s.parts.end() ? nullptr : &*x;
        };
        const VoicePart *before = partOf(was), *after = partOf(now);
        if (!before) continue;
        // Tramos del audio de antes que se quedan, con lo que se mueve cada uno. Los de líneas seguidas van juntos.
        struct Run {
            int64_t a = 0, b = 0, shift = 0;
            size_t last = 0, lastNow = 0;
        };
        std::vector<Run> runs;
        // Lo que haya puesto la persona entre medias, donde no canta nadie: también se va con la canción.
        std::set<std::string> own;
        for (const Clip& c : t->clips) {
            bool sings = false;
            for (size_t i = 0; i < before->lines.size() && !sings; ++i) {
                if (before->lines[i].empty()) continue;
                const auto [a, b] = windowOf(was, before->lines, i);
                sings = c.start < at(b) && c.end() > at(a);
            }
            if (!sings) own.insert(c.id);
        }
        const auto lastOf = [](const VoicePart& v) {
            size_t last = 0;
            for (size_t i = 0; i < v.lines.size(); ++i)
                if (!v.lines[i].empty()) last = i;
            return last;
        };
        for (size_t j = 0; after && j < after->lines.size(); ++j) {
            const auto m = after->lines[j].empty() ? moved.end() : moved.find(after->lines[j].id);
            if (m == moved.end()) continue;
            // Un verso puede llevar dos adornos, con el mismo nombre: el primero con el primero y el segundo con el segundo.
            auto nth = std::count_if(after->lines.begin(), after->lines.begin() + long(j), [&](const SungLine& l) { return l.id == after->lines[j].id && !l.empty(); });
            const auto o = std::find_if(before->lines.begin(), before->lines.end(), [&](const SungLine& l) { return l.id == m->second.from && !l.empty() && nth-- == 0; });
            if (o == before->lines.end()) continue;
            const size_t i = size_t(o - before->lines.begin());
            const auto [a, b] = windowOf(was, before->lines, i);
            const auto [c, d] = windowOf(now, after->lines, j);
            const int shift = m->second.shift;
            Run r{at(std::max(a, c - shift)), at(std::min(b, d - shift)), at(shift) - at(0), i, j};
            if (i == lastOf(*before) && j == lastOf(*after)) r.b = INT64_MAX;
            if (!runs.empty() && runs.back().shift == r.shift && runs.back().last + 1 == i && runs.back().lastNow + 1 == j) {
                runs.back().b = r.b;
                runs.back().last = i;
                runs.back().lastNow = j;
            } else {
                runs.push_back(r);
            }
        }
        for (const Run& r : runs) {
            cutAt(p, trackId, r.a, true);
            if (r.b != INT64_MAX) cutAt(p, trackId, r.b, true);
        }
        std::vector<Clip> keep;
        for (Clip c : p.findTrack(trackId)->clips) {
            if (!sungByUs(p.song, c)) {   // de la persona: lo mueve followSong
                keep.push_back(std::move(c));
                continue;
            }
            if (own.count(c.id)) {
                int64_t shift = 0;
                for (const Run& x : runs)
                    if (x.a <= c.start) shift = x.shift;
                c.start = std::max<int64_t>(0, c.start + shift);
                keep.push_back(std::move(c));
                continue;
            }
            const auto r = std::find_if(runs.begin(), runs.end(), [&](const Run& x) { return c.start >= x.a && c.start < x.b; });
            if (r == runs.end()) continue;
            // Un corte puede caer en mitad de una respiración: que no haga clic.
            if (c.start == r->a) c.fadeIn = std::max(c.fadeIn, std::min(soft, c.length / 2));
            if (c.end() == r->b) c.fadeOut = std::max(c.fadeOut, std::min(soft, c.length / 2));
            c.start += r->shift;
            keep.push_back(std::move(c));
        }
        std::stable_sort(keep.begin(), keep.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
        p.findTrack(trackId)->clips = std::move(keep);
    }
    std::vector<std::string> same;
    for (const auto& [id, m] : moved) same.push_back(id);
    markSung(now, same);
    return int(moved.size());
}

void store(Project& p, const Song& s) {
    if (!p.song.empty()) p.song.recipe = songToText(s);
}

int64_t songStart(const Project& p, const Song& s) { return p.song.empty() || s.parts.empty() ? p.song.start : placeOf(p, s).start; }

bool currentSong(const Project& p, Song& out, std::vector<std::string>* warnings) {
    if (p.song.empty() || !songFromText(p.song.recipe, out)) return false;
    std::set<std::string> moved;
    readEdits(p, out, warnings, moved);
    if (!out.parts.empty()) forgetLost(p, out, moved);
    return true;
}

std::vector<std::string> readEdits(const Project& p, Song& s, std::vector<std::string>* warnings) {
    std::set<std::string> moved;
    return readEdits(p, s, warnings, moved);
}

std::vector<std::string> handNotes(const Project& p, bool self) {
    std::vector<std::string> all;
    std::set<std::string> moved;
    Song s;
    if (p.song.empty() || !songFromText(p.song.recipe, s)) return all;
    readEdits(p, s, &all, moved);
    if (!self) return all;
    // Quien canta no necesita saber cómo se leen las notas: solo por qué la lista no va en el orden en que suena.
    return moved.empty() ? std::vector<std::string>() : std::vector<std::string>{"Has movido partes de la canción: aquí se ven en el orden de la letra."};
}

std::set<std::string> astray(const Project& p) {
    std::set<std::string> moved;
    if (Song s; !p.song.empty() && songFromText(p.song.recipe, s)) readEdits(p, s, nullptr, moved);
    return moved;
}

std::vector<SungSpan> phrasesNow(const Project& p, const Song& s) {
    std::vector<SungSpan> out;
    if (p.song.empty() || !s.ok || s.parts.empty()) return out;
    const double k = ticksToSamples(p, s.bpm);
    const auto samples = [&](int ticks) { return int64_t(std::llround(double(ticks) * k)); };
    if (astray(p).empty()) {
        const int64_t start = placeOf(p, s).start;
        for (const VoicePart& v : s.parts)
            if (&v == &s.parts[0] || v.id == "coros")
                for (const SungLine& l : v.lines)
                    if (!l.empty()) out.push_back({{l.id}, start + samples(l.start()), start + samples(l.end())});
    } else {
        // Cada verso está donde sus sílabas caen a la distancia que les toca: lo votan todas, que alguna se puede haber cambiado a mano. La altura desempata
        // entre dos que dicen lo mismo con otra melodía.
        std::multimap<std::string, std::pair<int64_t, int>> notes;
        for (const midi::AbsNote& n : trackNotes(p))
            if (!n.text.empty() && n.text != "-") notes.emplace(n.text, std::pair{n.start, n.pitch});
        const int64_t near = p.sampleRate / 50;
        struct Seen {
            SungSpan phrase;
            double share = 0;
        };
        std::vector<Seen> seen;
        for (const SungLine& l : s.parts[0].lines) {
            std::vector<std::pair<int64_t, bool>> votes;
            size_t all = 0;
            for (size_t i = 0; i < l.notes.size(); ++i) {
                if (l.notes[i].empty()) continue;
                ++all;
                const auto [a, b] = notes.equal_range(labelOf(l.line.syllables[i]));
                for (auto it = a; it != b; ++it) votes.push_back({it->second.first - samples(l.notes[i][0].start - l.start()), it->second.second == l.notes[i][0].pitch});
            }
            std::sort(votes.begin(), votes.end());
            for (size_t i = 0, j = 0; i < votes.size(); i = j) {
                while (j < votes.size() && votes[j].first - votes[i].first <= near) ++j;
                if (3 * (j - i) < 2 * all) continue;
                const int64_t from = votes[(i + j) / 2].first;
                const auto same = std::count_if(votes.begin() + long(i), votes.begin() + long(j), [](const auto& v) { return v.second; });
                seen.push_back({{{l.id}, from, from + samples(l.end() - l.start())}, (double(j - i) + 0.5 * double(same)) / double(all)});
            }
        }
        std::stable_sort(seen.begin(), seen.end(), [](const Seen& a, const Seen& b) { return a.share > b.share; });
        std::vector<double> best;   // lo bien que casa el primero de cada sitio: los demás que valen casan igual
        for (const Seen& x : seen) {
            const SungSpan& f = x.phrase;
            // Dos frases se pueden pisar un poco, si se han juntado partes; más de la mitad, es la misma leída de otra manera.
            const auto over = std::find_if(out.begin(), out.end(), [&](const SungSpan& o) { return 2 * (std::min(o.to, f.to) - std::max(o.from, f.from)) > std::min(o.to - o.from, f.to - f.from); });
            if (over == out.end()) out.push_back(f), best.push_back(x.share);
            else if (std::llabs(over->from - f.from) <= near && x.share > best[size_t(over - out.begin())] - 0.05) over->lines.push_back(f.lines[0]);
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const SungSpan& a, const SungSpan& b) { return a.from < b.from; });
    return out;
}

bool sungHere(const Project& p, const Track& t, const Clip& c) {
    return !c.midi && std::any_of(p.song.tracks.begin(), p.song.tracks.end(), [&](const auto& x) { return x.second == t.id; }) && sungByUs(p.song, c);
}

void cutByParts(Project& p, const std::vector<int64_t>& at, const MediaPool* pool) {
    Song s;
    if (p.song.empty() || !songFromText(p.song.recipe, s)) return;
    cutOwnVoice(p, at, pool);
    if (p.song.tracks.empty()) return;
    std::set<std::string> moved;
    readEdits(p, s, nullptr, moved);
    if (!moved.empty()) return;   // ya se han movido partes: entonces se partió
    const double k = ticksToSamples(p, s.bpm);
    const int64_t start = placeOf(p, s).start;
    const auto ticks = [&](double seconds) { return int(std::lround(seconds * s.bpm / 60.0 * beat::kTicksPerBeat)); };
    for (const auto& [part, id] : p.song.tracks) {
        const auto v = std::find_if(s.parts.begin(), s.parts.end(), [&](const VoicePart& x) { return x.id == part; });
        if (v == s.parts.end() || !p.findTrack(id)) continue;
        for (size_t i = 1; i < s.sections.size(); ++i) {
            int before = 0, after = s.ticks();   // donde acaba la última frase de antes y donde empieza la primera de después
            for (const SungLine& l : v->lines)
                if (!l.empty()) (l.section < int(i) ? before = std::max(before, l.end()) : after = std::min(after, l.start()));
            const int lo = before + ticks(0.2), hi = after - ticks(0.25), bar = s.sections[i].firstBar * s.barTicks();   // que suelte la última nota, y que coja aire
            cutAt(p, id, start + int64_t(std::llround(double(lo <= hi ? std::clamp(bar, lo, hi) : before + (after - before) * 35 / 100) * k)), true);
        }
    }
}

size_t clearSung(Project& p) {
    size_t n = 0;
    for (const auto& [part, id] : p.song.tracks)
        if (Track* const t = p.findTrack(id)) n += std::erase_if(t->clips, [&](const Clip& c) { return sungByUs(p.song, c); });
    return n;
}

namespace {

std::vector<std::string> readEdits(const Project& p, Song& s, std::vector<std::string>* warnings, std::set<std::string>& moved) {
    std::vector<std::string> changed;
    if (!p.findTrack(p.song.melodyId) || s.parts.empty()) return changed;
    const Place place = placeOf(p, s);
    if (place.bpm != s.bpm) s.bpm = s.beat.bpm = s.request.beat.bpm = place.bpm;
    const double k = ticksToSamples(p, s.bpm);
    const int64_t start = place.start;
    std::vector<Found> all;
    for (const midi::AbsNote& n : trackNotes(p)) {
        const int a = int(std::llround(double(n.start - start) / k)), b = int(std::llround(double(n.end - start) / k));
        if (b > 0) all.push_back({{std::max(0, a), std::max(1, b - std::max(0, a)), n.pitch, n.velocity}, n.text});
    }
    std::vector<SungLine>& lines = s.parts[0].lines;
    std::vector<size_t> order;
    for (size_t i = 0; i < lines.size(); ++i)
        if (!lines[i].empty()) order.push_back(i);
    // Las sílabas de cada línea: una nota que lleva la de otra no es suya, aunque haya quedado en su hueco al mover partes.
    std::vector<std::vector<std::string>> says(lines.size());
    std::set<std::string> any;
    for (const size_t i : order)
        for (const Syllable& y : lines[i].line.syllables) says[i].push_back(labelOf(y)), any.insert(says[i].back());
    // Fronteras entre líneas: en mitad del silencio que las separa.
    size_t next = 0;
    std::vector<std::pair<size_t, std::vector<std::vector<SungNote>>>> edits;
    std::vector<std::string> elsewhere;   // líneas que ya no están donde iban
    std::vector<size_t> loose;            // cambios de una línea que no tiene sus sílabas donde estaban
    for (size_t o = 0; o < order.size(); ++o) {
        SungLine& l = lines[order[o]];
        const int limit = o + 1 < order.size() ? (l.end() + lines[order[o + 1]].start()) / 2 : 1 << 30;
        std::vector<Found> mine;
        while (next < all.size() && all[next].note.start < limit) mine.push_back(all[next++]);
        std::vector<SungNote> was;
        for (const auto& v : l.notes) was.insert(was.end(), v.begin(), v.end());
        const auto near = [](int a, int b) { return std::abs(a - b) <= 2; };   // redondeo de pulsos a muestras
        const auto same = [&] {
            return was.size() == mine.size() && std::equal(was.begin(), was.end(), mine.begin(), [&](const SungNote& a, const Found& b) {
                       return near(a.start, b.note.start) && near(a.length, b.note.length) && a.pitch == b.note.pitch && a.velocity == b.note.velocity;
                   });
        };
        if (same()) continue;
        const std::string name = shortText(l.line);
        const std::vector<std::string>& labels = says[order[o]];
        // Las de otra frase. Si son casi todas, nadie ha retocado esta: se han movido partes enteras de la canción. Si son unas pocas, están de paso.
        const auto theirs = [&](const std::string& w) { return !w.empty() && w != "-" && any.count(w) && std::find(labels.begin(), labels.end(), w) == labels.end(); };
        const auto others = size_t(std::count_if(mine.begin(), mine.end(), [&](const Found& f) { return theirs(f.text); })), hers = size_t(std::count_if(mine.begin(), mine.end(), [&](const Found& f) { return !theirs(f.text) && !f.text.empty() && f.text != "-"; }));
        // Con alguna de paso, la línea sigue ahí si sus sílabas están donde las dejó.
        const auto stands = [&] {
            size_t all = 0, there = 0;
            for (size_t i = 0; i < l.notes.size(); ++i) {
                if (l.notes[i].empty()) continue;
                ++all;
                there += std::any_of(mine.begin(), mine.end(), [&](const Found& f) { return std::abs(f.note.start - l.notes[i][0].start) < 30 && (f.text.empty() || f.text == labels[i]); });
            }
            return 3 * there >= 2 * all;
        };
        if (o + 1 == order.size() && stands()) {   // detrás de la última puede haber una copia de su parte
            std::erase_if(mine, [&](const Found& f) { return f.note.start >= std::max(l.to, l.end()); });
            if (same()) continue;
        }
        if (others > hers || (others > 0 && !stands())) {
            moved.insert(l.id);
            elsewhere.push_back(name);
            continue;
        }
        if (others > 0) {
            bool out = false;   // con ellas se va lo que alargan
            std::erase_if(mine, [&](const Found& f) { return out = theirs(f.text) || (out && f.text == "-"); });
            if (same()) continue;
        }
        // Dos notas a la vez: la voz canta la que lleva la sílaba o, si no lo dice ninguna, la más larga.
        const size_t all0 = mine.size();
        for (size_t i = 0; i + 1 < mine.size();) {
            const Found &a = mine[i], &b = mine[i + 1];
            if (b.note.start - a.note.start >= 30) {
                ++i;
                continue;
            }
            const bool first = a.text.empty() == b.text.empty() ? a.note.length >= b.note.length : b.text.empty();
            mine.erase(mine.begin() + long(i + (first ? 1 : 0)));
        }
        if (mine.size() < all0) {
            if (warnings) warnings->push_back("En «" + name + "» hay dos notas a la vez y una voz solo canta una: se canta la que lleva la sílaba.");
            if (same()) continue;
        }
        if (mine.empty()) {
            // Sin notas no se puede cantar; se respeta: la línea se queda como estaba y se avisa.
            moved.insert(l.id);
            if (warnings) warnings->push_back("«" + name + "» se ha quedado sin notas en la pista de la melodía. Deshaz el borrado o quita la línea de la letra.");
            continue;
        }
        {
            const std::vector<int> of = matchNotes(mine, labels);
            // Lo mismo si las palabras coinciden pero no el orden. Y una con otra sílaba, detrás de la que ya la lleva, es de la frase que viene, que ha quedado
            // pegada.
            size_t right = 0, wrong = 0;
            std::vector<char> own(labels.size(), 0), passing(mine.size(), 0);
            for (size_t i = 0; i < mine.size(); ++i) {
                const size_t at = size_t(std::max(0, of[i]));
                const std::string& w = mine[i].text;
                if (w.empty()) continue;
                if (w == "-") {
                    passing[i] = i > 0 && passing[i - 1];
                } else if (of[i] >= 0 && w == labels[at]) {
                    ++right, own[at] = 1;
                } else {
                    ++wrong, passing[i] = own[at];
                }
            }
            if (wrong > right || (std::count(passing.begin(), passing.end(), 1) > 0 && !stands())) {
                moved.insert(l.id);
                elsewhere.push_back(name);
                continue;
            }
            size_t i = 0;
            if (std::erase_if(mine, [&](const Found&) { return passing[i++] != 0; }) > 0 && same()) continue;
        }
        // Una voz solo canta una nota a la vez.
        for (size_t i = 0; i + 1 < mine.size(); ++i)
            mine[i].note.length = std::min(mine[i].note.length, std::max(30, mine[i + 1].note.start - mine[i].note.start));
        const std::vector<int> of = matchNotes(mine, labels);
        std::vector<std::vector<SungNote>> notes(labels.size());
        for (size_t i = 0; i < mine.size(); ++i) notes[size_t(std::max(0, of[i]))].push_back(mine[i].note);
        // Una sílaba sin nota se canta con la de al lado: se reparten su última nota.
        for (size_t i = 0; i < notes.size(); ++i) {
            if (!notes[i].empty()) continue;
            const bool before = i > 0 && !notes[i - 1].empty();
            size_t after = i + 1;
            while (after < notes.size() && notes[after].empty()) ++after;
            if (before) {
                SungNote& q = notes[i - 1].back();
                SungNote half = q;
                half.start = q.start + q.length / 2;
                half.length = q.end() - half.start;
                q.length /= 2;
                notes[i].push_back(half);
            } else if (after < notes.size()) {
                SungNote& q = notes[after].front();
                SungNote half = q;
                half.length = q.length / 2;
                q.start += half.length;
                q.length -= half.length;
                notes[i].push_back(half);
            }
            if (warnings) warnings->push_back("La sílaba «" + l.line.syllables[i].text + "» de «" + name + "» no tiene nota: se canta junto a la de al lado.");
        }
        if (!stands()) loose.push_back(edits.size());
        edits.emplace_back(order[o], std::move(notes));
    }
    // Si se han movido partes, esas llevan debajo otra que dice lo mismo, y no un retoque.
    for (size_t i = loose.size(); i-- > 0 && !moved.empty();) {
        const SungLine& l = lines[edits[loose[i]].first];
        moved.insert(l.id);
        elsewhere.push_back(shortText(l.line));
        edits.erase(edits.begin() + long(loose[i]));
    }
    if (warnings && elsewhere.size() == 1)
        warnings->push_back("Donde iba «" + elsewhere[0] + "» hay ahora notas de otra frase, así que esa línea se queda como estaba. Si has movido partes de la canción, deshazlo antes de volver a cantarla.");
    else if (warnings && !elsewhere.empty())   // un aviso, y no veinte iguales
        warnings->push_back("Has movido partes de la canción: " + std::to_string(elsewhere.size()) + " líneas, desde «" + elsewhere[0] + "», tienen ahora debajo notas de otra frase. Se quedan como estaban. Para volver a cantarlas, deshaz antes ese cambio.");
    if (edits.empty()) return changed;
    const Song was = s;
    for (auto& [i, notes] : edits) {
        lines[i].notes = std::move(notes);
        lines[i].edited = true;
        lines[i].tune = -1;
        changed.push_back(lines[i].id);
    }
    refreshBackings(s, was);
    return changed;
}


// La música baja un par de dB mientras se canta y vuelve en cuanto calla: la letra se entiende sin tener que subir la voz.
// 'peakDb' es el pico habitual de la voz donde escucha el compresor (tras sus efectos, antes del fader).
void duckMusic(Project& p, const std::string& voiceTrack, double peakDb) {
    std::string id;
    for (const auto& [part, track] : p.beat.tracks)
        for (beat::Part x : {beat::Part::Chords, beat::Part::Pad, beat::Part::Arp, beat::Part::Lead})
            if (const Track* t = p.findTrack(track); id.empty() && t && part == beat::partKey(x)) id = t->outputBus;
    Bus* b = p.findBus(id);
    if (!b || peakDb < -70) return;
    using namespace fxp;
    // 6 dB por encima del umbral a 1,5:1 son 2 dB menos de música.
    Effect e = effect(FxType::Compressor, {{CompThr, float(peakDb) - 6.0f}, {CompRatio, 1.5f}, {CompAtk, 12.0f}, {CompRel, 180.0f}, {CompKnee, 6.0f}});
    e.sidechain = voiceTrack;
    // Si ya estaba (canta otra voz), o si la persona borró la pista de voz y se quedó sin nadie a quien escuchar, es el mismo.
    const auto put = [&](std::vector<Effect>& chain) {
        for (Effect& old : chain)
            if (old.type == e.type && (old.sidechain.empty() || old.sidechain == voiceTrack) && old.params[CompRatio] == e.params[CompRatio] && old.params[CompRel] == e.params[CompRel]) {
                old.params = e.params;
                old.sidechain = voiceTrack;
                return;
            }
        if (int(chain.size()) < kMaxInserts) chain.push_back(e), chain.back().id = newId();
    };
    put(b->inserts);
    for (const auto& [part, track] : p.beat.tracks)   // y la que ha tocado la IA, que no pasa por ese bus
        if (Track* const t = beat::isWholeAi(part) || part == "ia_musica" ? p.findTrack(track) : nullptr) put(t->inserts);
}

// Huella de cómo está mezclada una pista. Si no ha cambiado desde que la puso el programa, la puede volver a ajustar; si la
// persona ha tocado algo, manda lo suyo.
std::string mixPrint(const Track& t) {
    uint64_t h = 1469598103934665603ull;
    const auto add = [&](double v) {
        const int64_t n = std::llround(v * 1000.0);
        for (int i = 0; i < 8; ++i) h = (h ^ uint64_t((n >> (8 * i)) & 0xFF)) * 1099511628211ull;
    };
    add(t.volumeDb), add(t.pan), add(double(t.inserts.size()));
    for (const Effect& e : t.inserts) {
        add(int(e.type)), add(e.enabled ? 1 : 0), add(e.sidechain.empty() ? 0 : 1);
        for (float v : e.params) add(v);
    }
    for (const Send& x : t.sends) add(x.levelDb), add(x.preFader ? 1 : 0);
    add(double(t.volumeAuto.size())), add(double(t.paramAuto.size()));
    char text[24];
    std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(h));
    return text;
}

}  // namespace

bool placeVoices(Project& dst, Song& s, const SingJob& job, const std::vector<SungFile>& files, const std::vector<VoiceMix>& mix, PlaceResult& out, std::string& error) {
    out = PlaceResult{};
    if (dst.song.empty() || !s.ok) {
        error = "Esta canción ya no está en el proyecto. Vuelve a crearla desde la letra.";
        return false;
    }
    std::vector<const SungFile*> good;
    for (const SungFile& f : files)
        if (f.media && f.media->buffer && f.media->buffer->frames > 0) good.push_back(&f);
    if (good.empty()) {
        error = "El cantante no ha devuelto ningún audio. Vuelve a intentarlo.";
        return false;
    }
    Project p = dst;   // se trabaja en una copia: si algo no cabe, el proyecto se queda como estaba
    p.song.start = placeOf(p, s).start;
    std::erase_if(p.song.tracks, [&](const auto& x) { return !p.findTrack(x.second); });
    std::map<std::string, std::string> have;
    for (const auto& [part, id] : p.song.tracks)
        if (const Track* t = p.findTrack(id); t && !t->isInstrument()) {
            have[part] = id;
            if (dst.song.media.empty())   // un proyecto de antes: lo que hay ahí se da por cantado
                for (const Clip& c : t->clips) p.song.media.push_back(c.mediaId);
        }
    std::set<std::string> asked(job.lines.begin(), job.lines.end());
    const bool whole = job.origin <= 0 && std::all_of(s.parts[0].lines.begin(), s.parts[0].lines.end(), [&](const SungLine& l) { return l.empty() || asked.count(l.id); });
    size_t fresh = 0;
    for (const SungFile* f : good) fresh += have.count(f->part) ? 0 : 1;
    if (p.tracks.size() + fresh > size_t(kMaxTracks)) {
        error = "No caben más pistas en el proyecto. Quita alguna que no uses y vuelve a intentarlo.";
        return false;
    }
    // ---- Buses de las voces ----
    const auto busWith = [&](FxType t) -> std::string {
        for (const std::string& id : p.song.busIds)
            if (const Bus* b = p.findBus(id))
                for (const Effect& e : b->inserts)
                    if (e.type == t) return id;
        return {};
    };
    std::string reverb = busWith(FxType::Reverb), echo = busWith(FxType::Delay), group;
    for (const std::string& id : p.song.busIds)
        if (const Bus* b = p.findBus(id); b && id != reverb && id != echo) group = id;
    if (fresh > 0) {
        using namespace fxp;
        const auto make = [&](const char* name, uint32_t color, std::vector<Effect> chain) -> std::string {
            if (p.buses.size() >= size_t(kMaxBuses)) return {};
            const std::string id = edit::addBus(p, name);
            if (Bus* b = p.findBus(id)) b->color = color, b->inserts = std::move(chain);
            if (!id.empty()) p.song.busIds.push_back(id);
            return id;
        };
        const bool slow = s.bpm < 85;
        if (group.empty()) group = make("Voces", 0xF472B6, {});
        if (reverb.empty())
            reverb = make("Reverb de voz", 0x3FB8FF, {effect(FxType::Reverb, {{RevSize, slow ? 68.0f : 48.0f}, {RevDamp, 45.0f}, {RevPre, 38.0f}, {RevWidth, 100.0f}, {RevLowCut, 280.0f}, {RevHighCut, 8500.0f}, {RevMix, 100.0f}})});
        if (echo.empty()) {
            // Una corchea con puntillo a los tempos lentos y una negra a los rápidos: rellena sin embarullar.
            int sync = 0;
            for (int i = 1; i < 32; ++i)
                if (std::fabs(delaySyncBeats(i) - (slow ? 0.75 : 1.0)) < 1e-6) sync = i;
            echo = make("Eco de voz", 0x8965FF, {effect(FxType::Delay, {{DlySync, float(sync)}, {DlyFb, 26.0f}, {DlyPing, 1.0f}, {DlyLowCut, 380.0f}, {DlyHighCut, 3800.0f}, {DlyMix, 100.0f}})});
        }
        if (reverb.empty() || echo.empty() || group.empty()) out.notes.push_back("No quedan buses libres: las voces van sin parte de su reverb y su eco. Quita algún bus que no uses.");
    }
    // ---- Pistas ----
    const double k = ticksToSamples(p, s.bpm);
    const auto at = [&](int tick) { return p.song.start + int64_t(std::llround(double(tick) * k)); };
    const int64_t base = p.song.start + int64_t(std::llround(job.origin * p.sampleRate));
    const int64_t fade = p.sampleRate / 100;   // 10 ms en cada unión
    // Lo que hubiera de una línea en esa pista calla, menos entre 'in' y 'to'. La de antes podía ser más larga, o empezar antes: calla
    // en todo el hueco que hay entre sus vecinas. Lo que haya puesto la persona por su cuenta en ese hueco no se toca.
    const auto quiet = [&](const std::string& id, const std::vector<SungLine>& lines, const SungLine& l, int64_t in, int64_t to, bool any = false) {
        std::set<std::string> old;
        for (const Clip& c : p.findTrack(id)->clips)
            if (!c.midi && c.start < at(l.end()) && c.end() > at(l.start())) old.insert(c.mediaId);
        const auto ticks = [&](double seconds) { return int(std::lround(seconds * s.bpm / 60.0 * beat::kTicksPerBeat)); };
        int64_t from = 0, until = INT64_MAX;
        for (const SungLine& o : lines) {
            if (o.id == l.id || o.empty()) continue;
            if (o.start() < l.start()) from = std::max(from, at(o.end() + ticks(0.2)));       // la vecina acaba de soltar su última nota
            else until = std::min(until, at(std::max(0, o.start() - ticks(0.25))));            // y coge aire antes de la primera
        }
        silence(p, id, std::min(from, in), in, any ? nullptr : &old);
        silence(p, id, to, std::max(until, to), any ? nullptr : &old);
    };
    // Cadena, nivel y envíos de una voz.
    const auto dress = [&](const std::string& id, const VoicePart& part, const VoiceMix& m) {
        Track& t = *p.findTrack(id);
        t.inserts = edit::cloneChain(m.chain);
        t.volumeDb = m.volumeDb;
        t.pan = m.pan;
        const auto send = [&](const std::string& bus, float level) {
            if (bus.empty()) return;
            if (level > -60) edit::setSend(p, id, bus, level, false);
            else edit::removeSend(p, id, bus);
        };
        send(reverb, m.reverbDb);
        send(echo, m.delayDb);
        if (part.role == VoiceRole::Lead) duckMusic(p, id, m.peakDb);
        for (const std::string& n : m.notes) out.notes.push_back(part.name + ": " + n);
        if (m.musicDb > -0.05f) return;
        lowerMusic(p, m.musicDb);
        // De la que hace el programa no hay nada que contar: es su mezcla.
        const auto ours = [](const std::vector<std::pair<std::string, std::string>>& v, const std::string& id) { return std::any_of(v.begin(), v.end(), [&](const auto& x) { return x.second == id; }); };
        if (std::none_of(p.tracks.begin(), p.tracks.end(), [&](const Track& t) { return !t.clips.empty() && t.id != p.song.melodyId && t.id != p.song.choirId && !ours(p.song.tracks, t.id) && !ours(p.beat.tracks, t.id); })) return;
        char say[160];
        std::snprintf(say, sizeof say, "La música estaba muy fuerte para esta voz: la he bajado %.0f dB. El volumen final lo pone el máster.", double(-m.musicDb));
        out.tell.push_back(say);
    };
    int place = 0;
    for (VoicePart& part : s.parts) {
        const auto f = std::find_if(good.begin(), good.end(), [&](const SungFile* x) { return x->part == part.id; });
        const auto known = have.find(part.id);
        if (f == good.end()) {
            if (known != have.end()) place = trackIndexOf(p, known->second) + 1;
            continue;
        }
        const MediaItem& media = *(*f)->media;
        const bool isNew = known == have.end();
        // Si esa voz acompañaba a otros versos y su pista ya no está, la persona no la quiere: no vuelve por cantar uno solo.
        if (isNew && !whole && part.role != VoiceRole::Lead &&
            std::any_of(s.parts[0].lines.begin(), s.parts[0].lines.end(), [&](const SungLine& l) { return !asked.count(l.id) && l.sung.find("," + part.id + ",") != std::string::npos; }))
            continue;
        p.song.media.push_back(media.id);
        const auto own = std::find_if(mix.begin(), mix.end(), [&](const VoiceMix& m) { return m.part == part.id; });
        std::string id;
        if (isNew) {
            Track& t = edit::addTrack(p, part.name, roleOf(part.role));
            id = t.id;
            t.color = trackRoleColor(t.role);
            t.outputBus = group;
            t.volumeDb = std::clamp(part.volumeDb, -60.0f, 6.0f);
            t.pan = part.pan;
            if (own != mix.end()) dress(id, part, *own);
            else if (!reverb.empty()) edit::setSend(p, id, reverb, -16.0f, false);
            edit::moveTrack(p, id, place);
            p.song.tracks.emplace_back(part.id, id);
            part.mix = mixPrint(*p.findTrack(id));
        } else {
            id = known->second;
            // Cantada entera otra vez (otra voz, otro tono): su mezcla se vuelve a ajustar, si nadie la ha tocado.
            if (whole && own != mix.end() && !part.mix.empty()) {
                if (part.mix == mixPrint(*p.findTrack(id))) {
                    dress(id, part, *own);
                    part.mix = mixPrint(*p.findTrack(id));
                } else {
                    out.tell.push_back("«" + part.name + "»: has cambiado su mezcla a mano, así que se queda como la tienes.");
                }
            }
        }
        place = trackIndexOf(p, id) + 1;
        Track& t = *p.findTrack(id);
        if (isNew || whole || t.clips.empty()) {
            // Entera: un solo clip que ocupa la canción. Lo que la persona haya grabado en esa pista se queda: sonando si cae entre versos, y callado
            // si lo tapa alguno.
            std::erase_if(t.clips, [&](const Clip& c) { return sungByUs(p.song, c); });
            std::vector<std::pair<int64_t, int64_t>> free;
            bool hidden = false;
            for (Clip& c : t.clips) {
                if (c.muted) continue;
                const bool over = std::any_of(part.lines.begin(), part.lines.end(), [&](const SungLine& l) { return !l.empty() && c.start < at(l.end()) && c.end() > at(l.start()); });
                if (over) c.muted = hidden = true;
                else free.push_back({c.start, c.end()});
            }
            const std::string cid = edit::addClip(p, id, media, std::max<int64_t>(0, base));
            if (Clip* c = p.findClip(cid)) {
                c->name = part.name;
                if (base < 0) c->offset = -base, c->length = std::max<int64_t>(1, media.buffer->frames + base);   // la canción ya no tiene su intro
            }
            const std::set<std::string> only{media.id};
            for (const auto& [a, b] : free) silence(p, id, a, b, &only);
            if (hidden) out.tell.push_back("En «" + part.name + "» habías grabado encima de la letra: lo he dejado callado en su pista, sin borrarlo.");
        } else {
            for (size_t i = 0; i < part.lines.size(); ++i) {
                const SungLine& l = part.lines[i];
                if (l.empty() || !asked.count(l.id)) continue;
                const auto [a, b] = windowOf(s, part.lines, i);
                // El audio de unas líneas sueltas puede empezar después que su hueco.
                const int64_t in = std::max({at(a), base, int64_t(0)}), to = std::min(at(b), base + media.buffer->frames);
                if (to <= in) continue;
                quiet(id, part.lines, l, in, to);
                const edit::TakeSegment seg{base, 0, media.buffer->frames};
                const auto segs = edit::punchSegments({seg}, in, to, fade, p.sampleRate / 20);
                edit::addPunchTakes(p, id, media, segs, shortText(l.line), in, to);
            }
        }
        out.trackIds.push_back(id);
    }
    // Voces que ya no acompañan a una línea cantada de nuevo (un eco que ha desaparecido): su trozo viejo calla.
    for (const auto& [partId, id] : have) {
        const auto part = std::find_if(s.parts.begin(), s.parts.end(), [&](const VoicePart& x) { return x.id == partId; });
        for (const SungLine& l : s.parts[0].lines) {
            if (l.empty() || !asked.count(l.id) || l.sung.find("," + partId + ",") == std::string::npos) continue;
            if (part != s.parts.end() && std::any_of(part->lines.begin(), part->lines.end(), [&](const SungLine& x) { return x.id == l.id && !x.empty(); })) continue;
            // Entre las líneas que esa voz sigue teniendo: lo demás que haya ahí es de antes.
            int64_t from = 0, until = INT64_MAX;
            const auto wall = [&](const SungLine& o, bool own) {
                if (o.empty() || o.id == l.id) return;
                if (o.start() < l.start()) from = std::max(from, own ? at(o.end()) + p.sampleRate / 5 : at(l.start()) - p.sampleRate / 10);
                else until = std::min(until, at(o.start()) - (own ? p.sampleRate / 10 : 0));
            };
            if (part != s.parts.end()) for (const SungLine& o : part->lines) wall(o, true);
            for (const SungLine& o : s.parts[0].lines) if (!asked.count(o.id) && o.sung.find("," + partId + ",") != std::string::npos) wall(o, false);
            std::set<std::string> ours;
            for (const Clip& c : p.findTrack(id)->clips)
                if (sungByUs(p.song, c)) ours.insert(c.mediaId);
            silence(p, id, from, until, &ours);
        }
    }
    // Ya hay una voz de verdad: la melodía MIDI se queda para retocarla, callada.
    if (Track* m = p.findTrack(p.song.melodyId)) m->mute = true;
    markSung(s, job.lines, job.voice, job.own);
    p.song.recipe = songToText(s);
    dst = std::move(p);
    return true;
}

namespace {

// El máster es de la app si está vacío o si todo lo que tiene lo puso el mastering automático.
bool masterIsOurs(const Project& p) {
    const std::vector<std::string>& ids = p.mastering.fxIds;
    return std::all_of(p.masterInserts.begin(), p.masterInserts.end(), [&](const Effect& e) { return p.mastering.active && std::find(ids.begin(), ids.end(), e.id) != ids.end(); });
}

}  // namespace

Mixdown musicMix(Project p, const MediaPool& pool) {
    Mixdown m;
    Song s;
    const bool known = songFromText(p.song.recipe, s) && !s.parts.empty();
    const int64_t start = known ? placeOf(p, s).start : 0;
    m.from = std::max<int64_t>(0, start), m.to = known ? start + int64_t(s.seconds() * p.sampleRate) : p.contentEnd();
    const auto sung = [&](const std::string& id) { return id == p.song.melodyId || std::any_of(p.song.tracks.begin(), p.song.tracks.end(), [&](const auto& x) { return x.second == id; }); };
    for (Track& t : p.tracks) {
        t.solo = false;
        t.mute = t.mute || sung(t.id);
    }
    // Lo que la música baja mientras se canta tampoco cuenta.
    for (Bus& b : p.buses)
        for (Effect& e : b.inserts)
            if (!e.sidechain.empty() && sung(e.sidechain)) e.enabled = false;
    p.masterInserts.clear();
    p.masterVolumeDb = 0;
    TrackSlots slots;
    m.graph = buildRenderGraph(p, pool, slots);
    return m;
}

double musicLoudness(const Mixdown& m, const std::atomic<bool>* cancel, std::atomic<double>* progress) {
    ExportProgress ep;
    const ProgressMirror mirror([&] {
        if (cancel && cancel->load()) ep.cancel.store(true);
        if (progress) progress->store(std::min(1.0, ep.fraction.load() / 0.8));
    });
    const auto mix = m.graph && m.to > m.from ? renderOffline(*m.graph, m.from, m.to, &ep) : nullptr;
    const double lufs = mix ? measureLevels(*mix).integratedLufs : -200.0;
    return lufs > -60 ? lufs : -20.0;   // a capela: lo normal de una instrumental
}

Mixdown songMix(Project p, const MediaPool& pool) {
    Mixdown m;
    if (!masterIsOurs(p)) {
        m.error = "El máster tiene efectos puestos a mano y no se toca. Si la canción suena demasiado fuerte o floja, ajústalo tú o vuelve a masterizar.";
        return m;
    }
    if (p.mastering.active) m.master = {p.mastering.targetLufs, p.mastering.ceilingDb, p.mastering.tonal, p.mastering.glue};
    else m.master.tonal = false;   // el color de cada género ya está en su mezcla
    p.masterInserts.clear();
    p.masterVolumeDb = 0;
    for (Track& t : p.tracks) t.solo = false;   // si se estaba escuchando una sola pista, se mide la canción entera igual
    TrackSlots slots;
    m.graph = buildRenderGraph(p, pool, slots);
    m.to = p.contentEnd() + m.graph->tailFrames;
    m.bpm = p.bpm;
    return m;
}

MasterPlan planSongMaster(const Mixdown& m, const std::atomic<bool>* cancel, std::atomic<double>* progress) {
    MasterPlan out;
    out.error = m.error;
    if (!m.graph) return out;
    ExportProgress ep;
    std::atomic<double> after{0};
    const ProgressMirror mirror([&] {
        if (cancel && cancel->load()) ep.cancel.store(true);
        if (progress) progress->store(0.5 * std::min(1.0, ep.fraction.load() / 0.8) + 0.5 * after.load());
    });
    const auto mix = renderOffline(*m.graph, m.from, m.to, &ep);
    if (!mix || (cancel && cancel->load())) {
        out.error = "Máster cancelado.";
        return out;
    }
    return planMaster(*mix, m.master, m.bpm, cancel, &after);
}

bool setSongMaster(Project& p, const MasterPlan& plan) {
    if (!plan.ok || !masterIsOurs(p)) return false;
    MasteringInfo info = p.mastering;
    if (!info.active) info.preset = "streaming", info.tonal = false;
    info.active = true;
    info.fxIds.clear();
    p.masterInserts.clear();
    p.masterVolumeDb = 0;
    for (Effect e : plan.chain) {
        e.id = newId();
        info.fxIds.push_back(e.id);
        p.masterInserts.push_back(std::move(e));
    }
    info.lufsBefore = plan.before.lufs, info.tpBefore = plan.before.truePeakDb;
    info.lufsAfter = plan.lufsAfter, info.tpAfter = plan.truePeakAfter;
    info.maxGrDb = plan.maxGrDb;
    info.notes = plan.notes;
    p.mastering = std::move(info);
    return true;
}

}  // namespace surge::song
