#include "services/export/join_clips.h"

#include <algorithm>

#include "services/export/exporter.h"
#include "services/util/paths.h"
#include "services/vocal/vocal_analysis.h"

namespace surge::join {

namespace {

constexpr float kCenterDb = 3.0102999566f;  // lo que baja una fuente mono con el panorama en el centro

// Un clip sin elegir que quedaria debajo del nuevo. Asomar por un borde si vale: el cruce con su vecino queda igual.
const Clip* inTheWay(const Track& t, const Part& part) {
    const Clip *first = &part.clips[0], *last = first;
    for (const Clip& c : part.clips) {
        if (c.start < first->start) first = &c;
        if (c.end() > last->end()) last = &c;
    }
    for (const Clip& u : t.clips) {
        if (u.midi || u.muted || u.end() <= part.start || u.start >= part.end) continue;
        if (std::any_of(part.clips.begin(), part.clips.end(), [&](const Clip& c) { return c.id == u.id; })) continue;
        const bool left = u.start < first->start && u.end() < first->end(), right = u.start > last->start && u.end() > last->end();
        if (!left && !right) return &u;
    }
    return nullptr;
}

}  // namespace

std::vector<Part> prepare(const Project& p, const MediaPool& pool, const std::vector<std::string>& ids, std::string& problem) {
    auto wanted = [&](const Clip& c) { return !c.midi && std::find(ids.begin(), ids.end(), c.id) != ids.end(); };
    std::vector<Part> parts;
    for (const Track& t : p.tracks) {
        Part part;
        for (const Clip& c : t.clips) {
            if (!wanted(c)) continue;
            const auto m = pool.get(c.mediaId);
            if (!m || !m->buffer) {
                problem = "\"" + c.name + "\" todavía no está listo: espera a que termine el cálculo";
                return {};
            }
            part.start = part.empty() ? c.start : std::min(part.start, c.start);
            part.end = std::max(part.end, c.end());
            if (part.empty()) part.name = c.name;
            part.mono = part.mono && m->buffer->numChannels() == 1;
            part.clips.push_back(c);
        }
        if (part.empty()) continue;
        if (const Clip* u = inTheWay(t, part)) {
            problem = "\"" + u->name + "\" está en medio de los elegidos: selecciónalo también o quítalo de ahí";
            return {};
        }
        // Con efectos en la pista, un clip mono entra en ellos sin bajar los 3 dB del centro si hay otros estereo.
        const bool fx = std::any_of(t.inserts.begin(), t.inserts.end(), [](const Effect& e) { return e.enabled; });
        Project solo = vocal::rawSoloProject(p, t.id);
        for (Track& s : solo.tracks) {
            std::erase_if(s.clips, [&](const Clip& c) { return s.id != t.id || !wanted(c); });
            if (fx && !part.mono)
                for (Clip& c : s.clips)
                    if (pool.get(c.mediaId)->buffer->numChannels() == 1) c.gainDb += kCenterDb;
        }
        part.trackId = t.id;
        TrackSlots slots;
        part.graph = buildRenderGraph(solo, pool, slots);
        parts.push_back(std::move(part));
    }
    return parts;
}

std::shared_ptr<AudioBuffer> render(const Part& part) {
    auto b = part.graph ? renderOffline(*part.graph, part.start, part.end) : nullptr;
    if (!b || b->numChannels() < 1) return nullptr;
    if (part.mono && b->numChannels() == 2) {
        // Lo mono suena 3 dB mas bajo en el centro y, al volver a la pista, bajaria otra vez: se quita aqui.
        float l = 1, r = 1;
        panGainsMono(0, l, r);
        b->channels.pop_back();
        for (float& x : b->channels[0]) x /= l;
    }
    return b;
}

std::string replace(Project& p, const Part& part, const MediaItem& media) {
    Track* t = p.findTrack(part.trackId);
    if (!t || !media.buffer) return {};
    for (const Clip& was : part.clips) {
        const Clip* c = p.findClip(was.id);
        if (!c || c->start != was.start || c->offset != was.offset || c->length != was.length || c->mediaId != was.mediaId ||
            c->gainDb != was.gainDb || c->fadeIn != was.fadeIn || c->fadeOut != was.fadeOut || c->muted != was.muted)
            return {};
    }
    Clip c;
    c.id = newId();
    c.mediaId = media.id;
    c.name = part.name;
    c.start = part.start;
    c.length = media.buffer->frames;
    std::erase_if(t->clips, [&](const Clip& x) { return std::any_of(part.clips.begin(), part.clips.end(), [&](const Clip& w) { return w.id == x.id; }); });
    const std::string id = c.id;
    t->clips.push_back(std::move(c));
    std::stable_sort(t->clips.begin(), t->clips.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
    return id;
}

}  // namespace surge::join
