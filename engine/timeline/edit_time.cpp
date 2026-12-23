#include "engine/timeline/edit_time.h"

#include <algorithm>
#include <cmath>
#include <map>

#include "services/util/paths.h"

namespace surge::edit {

namespace {

using Points = std::vector<AutoPoint>;

int64_t secondsToSamples(const Project& p, double s) {
    return std::llround(s * p.sampleRate);
}

// Todas las curvas de automatizacion de una pista: f(objetivo, puntos).
template <class F>
void eachLane(Track& t, F f) {
    f(std::string(), t.volumeAuto);
    for (ParamLane& l : t.paramAuto) f(l.target, l.points);
}

Points::iterator lowerPoint(Points& v, int64_t pos) {
    return std::lower_bound(v.begin(), v.end(), pos, [](const AutoPoint& a, int64_t q) { return a.pos < q; });
}

float valueAt(const Points& v, int64_t pos) {
    return v.empty() ? 0.0f : automationValueAt(v, pos, v.front().db);
}

void putPoint(Points& v, int64_t pos, float value) {
    auto it = lowerPoint(v, pos);
    if (it != v.end() && it->pos == pos)
        it->db = value;
    else
        v.insert(it, {pos, value});
}

// Valor con el que la curva LLEGA a 'at'. Un escalon son dos puntos muy juntos: si hay uno a menos de 'step' por la
// izquierda, vale el suyo (interpolar daria un valor a mitad de la rampa). 'atStep' dice si ha pasado eso.
float arrivingValue(Points& v, int64_t at, int64_t step, bool* atStep = nullptr) {
    auto it = lowerPoint(v, at);
    const bool near = it != v.begin() && std::prev(it)->pos >= at - step;
    if (atStep) *atStep = near;
    return near ? std::prev(it)->db : valueAt(v, at);
}

// Lo que un clip se puede salir de su tramo sin que se corte.
int64_t spillOf(const Project& p, const Clip& c) {
    return std::min<int64_t>(std::llround(p.samplesPerBeat() * kSpillBeats), c.length / 4);
}

// De que lado de 'at' cae un clip que no se ha dividido ahi.
bool isAfter(const Project& p, const Clip& c, int64_t at) {
    if (c.start >= at) return true;
    if (c.end() <= at) return false;
    return at - c.start <= spillOf(p, c) && at - c.start < c.end() - at;
}

void sortClips(Track& t) {
    std::stable_sort(t.clips.begin(), t.clips.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
}

// Donde dos trozos de audio quedan pegados en 'at' y en el original no eran seguidos, el de la derecha entra 10 ms
// antes y el motor los cruza (la misma union que el comping). Si eran seguidos no se toca: suena exactamente igual.
void joinSeams(Project& p, int64_t at) {
    const int64_t xfade = secondsToSamples(p, kSeamXfadeSec);
    if (!p.autoCrossfades || at < xfade) return;
    for (Track& t : p.tracks) {
        for (Clip& c : t.clips) {
            if (c.start != at || c.midi || c.muted || c.fadeIn > 0 || c.offset < xfade || c.length <= xfade) continue;
            const bool joins = std::any_of(t.clips.begin(), t.clips.end(), [&](const Clip& l) {
                const bool contiguous = l.mediaId == c.mediaId && l.offset + l.length == c.offset;
                return !l.midi && !l.muted && l.end() == at && l.fadeOut == 0 && l.length > xfade && !contiguous;
            });
            if (!joins) continue;
            c.start -= xfade;
            c.offset -= xfade;
            c.length += xfade;
        }
        sortClips(t);
    }
}

// Pegado al principio de la cancion, lo que no cabe se recorta.
void keepInside(Clip& c) {
    if (c.start >= 0) return;
    c.offset -= c.start;
    c.length += c.start;
    c.start = 0;
}

}  // namespace

std::function<void(Project&, const std::vector<int64_t>& at)> beforeTimeEdit, afterTimeEdit;
std::function<void(Project&, const std::vector<std::pair<std::string, Clip>>& gone)> beforeTimeDelete;

// Al quitar o mover una parte no se toca.
bool setAside(const Project& p, const Track& t) {
    if (p.song.asideId.empty() || t.id.empty()) return false;
    return t.id == p.song.asideId || (t.mute && t.name.rfind(std::string(kAsideTrack) + " ", 0) == 0);
}

int64_t leadIn(const Project& p, int64_t at) {
    int64_t most = 0;
    for (const Track& t : p.tracks)
        for (const Clip& c : t.clips)
            if (!c.muted && c.start < at && isAfter(p, c, at)) most = std::max(most, at - c.start);
    return most;
}

int splitAllAt(Project& p, int64_t at) {
    std::vector<std::string> ids;
    for (const Track& t : p.tracks)
        for (const Clip& c : t.clips) {
            const int64_t spill = spillOf(p, c);
            if (at - c.start > spill && c.end() - at > spill && !setAside(p, t)) ids.push_back(c.id);
        }
    for (const std::string& id : ids) splitClip(p, id, at);
    return int(ids.size());
}

bool insertTime(Project& p, int64_t at, int64_t len) {
    if (len <= 0 || at < 0) return false;
    if (beforeTimeEdit) beforeTimeEdit(p, {at});
    const int64_t step = secondsToSamples(p, kAutoStepSec);
    splitAllAt(p, at);
    for (Track& t : p.tracks) {
        if (setAside(p, t)) continue;
        for (Clip& c : t.clips)
            if (isAfter(p, c, at)) c.start += len;
        eachLane(t, [&](const std::string&, Points& v) {
            // Una curva que cruza el corte se queda quieta durante el hueco y sigue igual despues.
            const bool crosses = !v.empty() && v.front().pos < at && v.back().pos >= at;
            const float before = crosses ? arrivingValue(v, at, step) : 0.0f, after = crosses ? valueAt(v, at) : 0.0f;
            for (AutoPoint& q : v)
                if (q.pos >= at) q.pos += len;
            if (crosses) {
                putPoint(v, at, before);
                putPoint(v, at + len, after);
            }
        });
        sortClips(t);
    }
    for (Marker& m : p.markers)
        if (m.position >= at) m.position += len;
    for (LyricLine& l : p.lyrics)
        if (l.time >= at) l.time += len;
    auto shift = [&](int64_t& a, int64_t& b) {
        if (b <= a) return;  // sin region
        if (a >= at) a += len;
        if (b > at) b += len;
    };
    shift(p.loopStart, p.loopEnd);
    shift(p.punchIn, p.punchOut);
    return true;
}

// 'keep': lo que se va no se pierde, porque se va a poner en otro sitio.
static bool takeOut(Project& p, int64_t from, int64_t to, bool keep) {
    if (to <= from || from < 0) return false;
    if (beforeTimeEdit) beforeTimeEdit(p, {from, to});
    const int64_t len = to - from, step = secondsToSamples(p, kAutoStepSec);
    splitAllAt(p, from);
    splitAllAt(p, to);
    if (!keep && beforeTimeDelete) {
        std::vector<std::pair<std::string, Clip>> gone;
        for (const Track& t : p.tracks)
            for (const Clip& c : t.clips)
                if (!c.midi && !setAside(p, t) && isAfter(p, c, from) && !isAfter(p, c, to)) gone.emplace_back(t.id, c);
        if (!gone.empty()) beforeTimeDelete(p, gone);
    }
    for (Track& t : p.tracks) {
        if (setAside(p, t)) continue;
        std::erase_if(t.clips, [&](const Clip& c) { return isAfter(p, c, from) && !isAfter(p, c, to); });
        for (Clip& c : t.clips)
            if (isAfter(p, c, to)) c.start -= len, keepInside(c);
        std::erase_if(t.clips, [](const Clip& c) { return c.length <= 0; });
        eachLane(t, [&](const std::string&, Points& v) {
            if (v.empty()) return;
            const float before = arrivingValue(v, from, step), after = valueAt(v, to + step);
            const bool touched = v.back().pos >= from && v.front().pos < to, more = v.back().pos >= to;
            std::erase_if(v, [&](const AutoPoint& q) { return q.pos >= from && q.pos < to; });
            for (AutoPoint& q : v)
                if (q.pos >= to) q.pos -= len;
            if (!touched) return;
            putPoint(v, from, before);
            if (more || std::fabs(before - after) > 0.1f) putPoint(v, from + step, after);
        });
        sortClips(t);
    }
    std::erase_if(p.markers, [&](const Marker& m) { return m.position >= from && m.position < to; });
    for (Marker& m : p.markers)
        if (m.position >= to) m.position -= len;
    std::erase_if(p.lyrics, [&](const LyricLine& l) { return l.time >= from && l.time < to; });
    for (LyricLine& l : p.lyrics)
        if (l.time >= to) l.time -= len;
    auto pull = [&](int64_t& x) {
        if (x >= to)
            x -= len;
        else if (x > from)
            x = from;
    };
    for (int64_t* x : {&p.loopStart, &p.loopEnd, &p.punchIn, &p.punchOut}) pull(*x);
    if (p.loopEnd <= p.loopStart) p.loopEnabled = false;
    if (p.punchOut <= p.punchIn) p.punchEnabled = false;
    joinSeams(p, from);
    if (!keep && afterTimeEdit) afterTimeEdit(p, {from});
    return true;
}

bool deleteTime(Project& p, int64_t from, int64_t to) { return takeOut(p, from, to, false); }

TimeRange copyTime(const Project& src, int64_t from, int64_t to) {
    TimeRange r;
    if (to <= from || from < 0) return r;
    Project p = src;  // el original no se divide
    const int64_t step = secondsToSamples(p, kAutoStepSec);
    splitAllAt(p, from);
    splitAllAt(p, to);
    r.length = to - from;
    for (Track& t : p.tracks) {
        if (setAside(p, t)) continue;
        TimeRange::Content x;
        x.trackId = t.id;
        for (const Clip& c : t.clips)
            if (isAfter(p, c, from) && !isAfter(p, c, to)) {
                x.clips.push_back(c);
                x.clips.back().start -= from;  // puede ser negativo: una anacrusa que va con su tramo
            }
        eachLane(t, [&](const std::string& target, Points& v) {
            if (v.empty()) return;
            TimeRange::Lane l{target, {}};
            l.points.push_back({0, valueAt(v, from)});
            for (const AutoPoint& q : v)
                if (q.pos > from && q.pos < to) l.points.push_back({q.pos - from, q.db});
            bool atStep = false;
            const float end = arrivingValue(v, to, step, &atStep);
            l.points.push_back({r.length - step, atStep ? end : valueAt(v, to - step)});
            x.lanes.push_back(std::move(l));
        });
        r.tracks.push_back(std::move(x));
    }
    for (const Marker& m : p.markers)
        if (m.position >= from && m.position < to) r.markers.push_back({m.id, m.name, m.position - from});
    for (const LyricLine& l : p.lyrics)
        if (l.time >= from && l.time < to) r.lyrics.push_back({l.time - from, l.text});
    return r;
}

std::vector<std::string> pasteTime(Project& p, const TimeRange& r, int64_t at, bool newIds) {
    std::vector<std::string> ids;
    if (r.length <= 0 || at < 0) return ids;
    const int64_t step = secondsToSamples(p, kAutoStepSec);
    std::map<std::string, std::string> takeGroups;  // las tomas copiadas forman un grupo nuevo entre ellas
    for (const TimeRange::Content& x : r.tracks) {
        Track* t = p.findTrack(x.trackId);
        if (!t) continue;
        for (Clip c : x.clips) {
            if (newIds) {
                c.id = newId();
                if (!c.takeGroup.empty()) {
                    std::string& g = takeGroups[c.takeGroup];
                    if (g.empty()) g = newId();
                    c.takeGroup = g;
                }
            }
            c.start += at;
            keepInside(c);
            if (c.length <= 0) continue;
            ids.push_back(c.id);
            t->clips.push_back(std::move(c));
        }
        sortClips(*t);
        for (const TimeRange::Lane& l : x.lanes) {
            Points* v = automationPoints(*t, l.target, true);
            if (!v || l.points.empty()) continue;
            const bool had = !v->empty();
            bool atStep = false;
            // Se miran antes de meter los puntos nuevos.
            const float before = had ? arrivingValue(*v, at, step, &atStep) : 0.0f;
            const float approach = had ? valueAt(*v, at - step) : 0.0f, after = had ? valueAt(*v, at + r.length) : 0.0f;
            for (const AutoPoint& q : l.points)
                putPoint(*v, at + std::clamp<int64_t>(q.pos, 0, std::max<int64_t>(0, r.length - step)), q.db);
            if (!had) continue;
            if (at >= step && !atStep && std::fabs(before - l.points.front().db) > 0.1f)
                putPoint(*v, at - step, approach);
            putPoint(*v, at + r.length, after);
        }
    }
    for (const Marker& m : r.markers) p.markers.push_back({newIds ? newId() : m.id, m.name, m.position + at});
    std::stable_sort(p.markers.begin(), p.markers.end(),
                     [](const Marker& a, const Marker& b) { return a.position < b.position; });
    for (const LyricLine& l : r.lyrics) {
        const int64_t time = l.time + at;
        auto it = std::find_if(p.lyrics.begin(), p.lyrics.end(), [&](const LyricLine& q) { return q.time > time; });
        p.lyrics.insert(it, {time, l.text});
    }
    joinSeams(p, at);
    joinSeams(p, at + r.length);
    return ids;
}

std::vector<std::string> duplicateTime(Project& p, int64_t from, int64_t to, int64_t at) {
    if (beforeTimeEdit) beforeTimeEdit(p, {from, to, at});
    const TimeRange r = copyTime(p, from, to);
    if (r.length <= 0 || !insertTime(p, at, r.length)) return {};
    const std::vector<std::string> ids = pasteTime(p, r, at, true);
    if (afterTimeEdit) afterTimeEdit(p, {at, at + r.length});
    return ids;
}

bool moveTime(Project& p, int64_t from, int64_t to, int64_t dest) {
    if (to <= from || from < 0 || dest < 0 || (dest >= from && dest <= to)) return false;
    if (beforeTimeEdit) beforeTimeEdit(p, {from, to, dest});
    const TimeRange r = copyTime(p, from, to);
    takeOut(p, from, to, true);
    const int64_t at = dest > from ? dest - r.length : dest;
    insertTime(p, at, r.length);
    pasteTime(p, r, at, false);
    if (afterTimeEdit) afterTimeEdit(p, {at, at + r.length, at <= from ? from + r.length : from});   // donde se ha puesto, y de donde se ha quitado
    return true;
}

bool scaleTempo(Project& p, double newBpm) {
    if (!(newBpm >= 20.0 && newBpm <= 999.0) || std::fabs(newBpm - p.bpm) < 1e-9) return false;
    const double k = p.bpm / newBpm;
    auto scaled = [&](int64_t v) { return int64_t(std::llround(double(v) * k)); };
    for (Track& t : p.tracks) {
        for (Clip& c : t.clips) {
            if (!c.midi) {
                c.start = scaled(c.start);
                continue;
            }
            // MIDI: el origen de las notas, sus bordes y cada nota, desde su posicion en la cancion.
            const int64_t origin = c.start - c.offset, end = scaled(c.end()), newOrigin = scaled(origin);
            c.start = scaled(c.start);
            c.offset = c.start - newOrigin;
            c.length = std::max<int64_t>(1, end - c.start);
            c.fadeIn = scaled(c.fadeIn);
            c.fadeOut = scaled(c.fadeOut);
            for (MidiNote& n : c.notes) {
                const int64_t a = scaled(origin + n.start), b = scaled(origin + n.start + n.length);
                n.start = a - newOrigin;
                n.length = std::max<int64_t>(1, b - a);
            }
        }
        sortClips(t);
        eachLane(t, [&](const std::string&, Points& v) {
            for (AutoPoint& q : v) q.pos = scaled(q.pos);
        });
    }
    for (Marker& m : p.markers) m.position = scaled(m.position);
    for (LyricLine& l : p.lyrics)
        if (l.time >= 0) l.time = scaled(l.time);
    for (int64_t* x : {&p.loopStart, &p.loopEnd, &p.punchIn, &p.punchOut, &p.beat.start, &p.song.start}) *x = scaled(*x);
    p.bpm = newBpm;
    return true;
}

}  // namespace surge::edit
