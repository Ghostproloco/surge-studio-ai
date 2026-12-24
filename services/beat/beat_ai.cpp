// La version de la IA de musica dentro del proyecto: ver «La version de la IA» en beat.h.
#include <algorithm>

#include "engine/rendering/render_graph.h"
#include "engine/timeline/clip_stretch.h"
#include "engine/timeline/project.h"
#include "services/beat/beat_internal.h"
#include "services/stretch/clip_render.h"
#include "services/util/paths.h"

namespace surge::beat {

namespace {

// Las partes de SURGE a las que sustituye cada pista de la IA.
bool covers(const std::string& ai, const std::string& part) {
    if (isWholeAi(ai)) return true;
    const auto is = [&](std::initializer_list<Part> l) { return std::any_of(l.begin(), l.end(), [&](Part q) { return part == partKey(q); }); };
    if (ai == "ia_bateria") return is({Part::Kick, Part::Snare, Part::Hats, Part::Perc});
    if (ai == "ia_bajo") return is({Part::Bass});
    return ai == "ia_musica" && is({Part::Chords, Part::Pad, Part::Arp, Part::Lead, Part::Counter});
}
template <class F>
void each(Project& p, bool ai, F f) {
    for (const auto& [part, id] : p.beat.tracks)
        if (isAiPart(part) == ai)
            if (Track* const t = p.findTrack(id)) f(part, *t);
}

}  // namespace

bool isWholeAi(const std::string& part) { return part == "ia"; }
bool isAiPart(const std::string& part) { return part.rfind("ia", 0) == 0 && (part.size() == 2 || part[2] == '_'); }

bool hasAi(const Project& p) {
    return std::any_of(p.beat.tracks.begin(), p.beat.tracks.end(), [&](const auto& x) { return isAiPart(x.first) && p.findTrack(x.second); });
}
bool aiSounds(const Project& p) {
    return std::any_of(p.beat.tracks.begin(), p.beat.tracks.end(), [&](const auto& x) {
        const Track* const t = isAiPart(x.first) ? p.findTrack(x.second) : nullptr;
        return t && !t->mute;
    });
}
bool aiOld(const Project& p) {
    if (!hasAi(p)) return false;
    // Los niveles apuntados en la receta no cambian lo que se toca.
    BeatRequest now, then;
    return !requestFromText(p.beat.recipe, now) || !requestFromText(p.beat.aiRecipe, then) || !(now == then);
}

void soundAi(Project& p, bool ai) {
    // El tono de la cancion es el de la que suena. Si la persona ha puesto otro por su cuenta, no se toca.
    if (BeatRequest r; !p.beat.aiKey.empty() && requestFromText(p.beat.recipe, r)) {
        const BeatPlan plan = compose(r);
        const std::string own = analysis::projectKeyName(plan.key, compose::isMinorScale(plan.scale));
        if (p.key == (ai ? own : p.beat.aiKey)) p.key = ai ? p.beat.aiKey : own;
    }
    std::vector<std::string> mine;
    each(p, true, [&](const std::string& part, Track& t) {
        t.mute = !ai;
        mine.push_back(part);
    });
    if (mine.empty()) return;
    if (!ai) {   // vuelven las que callo ella; las que ya habia callado la persona, no
        for (const std::string& id : p.beat.hushed)
            if (Track* const t = p.findTrack(id)) t->mute = false;
        p.beat.hushed.clear();
        return;
    }
    each(p, false, [&](const std::string& part, Track& t) {
        if (t.mute || std::none_of(mine.begin(), mine.end(), [&](const std::string& a) { return covers(a, part); })) return;
        t.mute = true;
        p.beat.hushed.push_back(t.id);
    });
}

bool moveAi(Project& p, const MediaPool& pool, int by) {
    std::vector<std::pair<std::string, Clip>> moved;
    bool ok = true;
    each(p, true, [&](const std::string&, Track& t) {
        if (t.role == TrackRole::Drums) return;
        for (const Clip& c : t.clips) {
            if (c.midi) continue;
            edit::StretchSettings s = edit::stretchSettings(c);
            if (c.stretch.empty()) s.mode = stretch::modeForRole(t.role);
            double to = s.semitones + by;
            while (to > 6) to -= 12;
            while (to < -6) to += 12;
            if (to == s.semitones) continue;
            s.semitones = to;
            const auto m = pool.get(edit::stretchSource(c));
            Clip n = c;
            if (!edit::stretchClip(n, s, m && m->buffer ? m->buffer->frames : 0, pitch::hopFor(p.sampleRate))) ok = false;
            else moved.emplace_back(c.id, std::move(n));
        }
    });
    if (!ok) return false;
    for (auto& [id, n] : moved)
        if (Clip* const c = p.findClip(id)) *c = std::move(n);
    return true;
}

void removeAi(Project& p) {
    soundAi(p, false);
    std::vector<std::string> gone;
    for (const auto& [part, id] : p.beat.tracks)
        if (isAiPart(part)) gone.push_back(id);
    for (const std::string& id : gone) edit::removeTrack(p, id);
    std::erase_if(p.beat.tracks, [](const auto& x) { return isAiPart(x.first); });
    p.beat.aiRecipe.clear();
    p.beat.aiKey.clear();
    p.beat.aiOwn = false;
}

void aiMoved(Project& p, int semitones) {
    p.beat.aiRecipe = p.beat.recipe;
    int key = 0;
    pitch::Scale scale = pitch::Scale::Minor;
    if (p.beat.aiKey.empty() || !pitch::parseKey(p.beat.aiKey, key, scale)) return;
    p.beat.aiKey = analysis::projectKeyName(((key + semitones) % 12 + 12) % 12, scale != pitch::Scale::Major);
}

bool putAi(Project& dst, const std::vector<AiAudio>& audio, std::string& error, const AiHow& how) {
    if (dst.beat.empty() || audio.empty()) {
        error = "No hay ninguna instrumental de SURGE en la canción a la que ponerle la versión de la IA.";
        return false;
    }
    Project p = dst;
    // Con otra en su sitio, lo que se le haya hecho a su pista (volumen, efectos) vale para la nueva.
    std::vector<std::pair<std::string, Track>> old;
    each(p, true, [&](const std::string& part, Track& t) { old.emplace_back(part, t); });
    removeAi(p);
    if (p.tracks.size() + audio.size() > size_t(kMaxTracks)) {
        error = "No caben más pistas en el proyecto. Quita alguna que no uses y vuelve a intentarlo.";
        return false;
    }
    size_t where = p.tracks.size();
    for (size_t k = 0; k < p.tracks.size() && where == p.tracks.size(); ++k)
        if (std::any_of(p.beat.tracks.begin(), p.beat.tracks.end(), [&](const auto& x) { return x.second == p.tracks[k].id; })) where = k;
    BeatRequest r;
    // Un bucle dura sus compases justos; una canción, además, lo que tarda en apagarse.
    const int64_t whole = requestFromText(p.beat.recipe, r) ? int64_t(double(compose(r).bars()) * p.samplesPerBar() + 0.5) + (r.loop ? 0 : int64_t(kAiTail * p.sampleRate)) : INT64_MAX;
    std::vector<std::pair<std::string, std::string>> mine;
    for (const AiAudio& a : audio) {
        const auto was = std::find_if(old.begin(), old.end(), [&](const auto& x) { return x.first == a.part; });
        Track t = was != old.end() ? was->second : Track();
        if (was == old.end()) {
            t.id = newId();
            t.name = a.name;
            t.role = a.part == "ia_bateria" ? TrackRole::Drums : a.part == "ia_bajo" ? TrackRole::Bass : TrackRole::Instrumental;
            t.color = 0x8A6BFF;
            // Si la musica de SURGE baja mientras alguien canta, esta tambien.
            const auto ours = [&](const std::string& id) { return std::any_of(p.beat.tracks.begin(), p.beat.tracks.end(), [&](const auto& x) { return x.second == id; }); };
            for (const Bus& b : p.buses)
                if ((isWholeAi(a.part) || a.part == "ia_musica") && std::find(p.beat.busIds.begin(), p.beat.busIds.end(), b.id) != p.beat.busIds.end())
                    for (const Effect& e : b.inserts)
                        if (!e.sidechain.empty() && !ours(e.sidechain) && p.findTrack(e.sidechain)) t.inserts.push_back(e), t.inserts.back().id = newId();
        }
        t.mute = false;
        t.solo = false;
        Clip c;
        c.id = newId();
        c.mediaId = a.mediaId;
        c.name = a.name;
        c.start = p.beat.start;
        c.length = std::min(a.frames, whole);
        t.clips = {c};
        mine.emplace_back(a.part, t.id);
        p.tracks.insert(p.tracks.begin() + long(where++), std::move(t));
    }
    p.beat.tracks.insert(p.beat.tracks.begin(), mine.begin(), mine.end());
    p.beat.aiRecipe = p.beat.recipe;
    p.beat.aiKey = how.key;
    p.beat.aiOwn = how.own;
    soundAi(p, true);
    dst = std::move(p);
    return true;
}

}  // namespace surge::beat
