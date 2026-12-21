#include "engine/timeline/project.h"

#include <algorithm>

#include "services/util/paths.h"

namespace surge {

const char* trackRoleName(TrackRole r) {
    switch (r) {
        case TrackRole::LeadVocal: return "Voz principal";
        case TrackRole::SecondVocal: return "Segunda voz";
        case TrackRole::Doubles: return "Dobles";
        case TrackRole::Harmonies: return "Armonias";
        case TrackRole::Adlibs: return "Adlibs";
        case TrackRole::Instrumental: return "Instrumental";
        case TrackRole::Drums: return "Bateria";
        case TrackRole::Bass: return "Bajo";
        case TrackRole::Ambience: return "Ambientes";
        default: return "Otra";
    }
}

const char* trackRoleKey(TrackRole r) {
    switch (r) {
        case TrackRole::LeadVocal: return "lead_vocal";
        case TrackRole::SecondVocal: return "second_vocal";
        case TrackRole::Doubles: return "doubles";
        case TrackRole::Harmonies: return "harmonies";
        case TrackRole::Adlibs: return "adlibs";
        case TrackRole::Instrumental: return "instrumental";
        case TrackRole::Drums: return "drums";
        case TrackRole::Bass: return "bass";
        case TrackRole::Ambience: return "ambience";
        default: return "other";
    }
}

TrackRole trackRoleFromString(const std::string& s) {
    for (int i = 0; i < int(TrackRole::Count); ++i)
        if (s == trackRoleKey(TrackRole(i))) return TrackRole(i);
    return TrackRole::Other;
}

uint32_t trackRoleColor(TrackRole r) {
    switch (r) {
        case TrackRole::LeadVocal: return 0x8965FF;    // violeta
        case TrackRole::SecondVocal: return 0x339DFF;  // azul
        case TrackRole::Doubles: return 0xB0466E;      // rosa oscuro
        case TrackRole::Harmonies: return 0x2EC4B6;    // turquesa
        case TrackRole::Adlibs: return 0xF28C38;       // naranja
        case TrackRole::Instrumental: return 0x3DDA92; // verde
        case TrackRole::Drums: return 0xE06A6A;        // rojo suave
        case TrackRole::Bass: return 0xF5BB4B;         // amarillo
        case TrackRole::Ambience: return 0x7C8AA5;     // azul grisaceo
        default: return 0x9CA5B8;
    }
}

Track* Project::findTrack(const std::string& tid) {
    for (auto& t : tracks)
        if (t.id == tid) return &t;
    return nullptr;
}

const Track* Project::findTrack(const std::string& tid) const {
    for (auto& t : tracks)
        if (t.id == tid) return &t;
    return nullptr;
}

Clip* Project::findClip(const std::string& cid, Track** owner) {
    for (auto& t : tracks)
        for (auto& c : t.clips)
            if (c.id == cid) {
                if (owner) *owner = &t;
                return &c;
            }
    return nullptr;
}

const Clip* Project::findClip(const std::string& cid) const {
    for (auto& t : tracks)
        for (auto& c : t.clips)
            if (c.id == cid) return &c;
    return nullptr;
}

int64_t Project::contentEnd() const {
    int64_t e = 0;
    for (auto& t : tracks)
        for (auto& c : t.clips) e = std::max(e, c.end());
    return e;
}

std::shared_ptr<MediaItem> MediaPool::findByPath(const std::string& path) const {
    for (auto& [id, m] : items_)
        if (m->path == path) return m;
    return nullptr;
}

namespace edit {

static void sortClips(Track& t) {
    std::stable_sort(t.clips.begin(), t.clips.end(),
                     [](const Clip& a, const Clip& b) { return a.start < b.start; });
}

Track& addTrack(Project& p, const std::string& name, TrackRole role) {
    Track t;
    t.id = newId();
    t.name = name;
    t.role = role;
    t.color = trackRoleColor(role);
    p.tracks.push_back(std::move(t));
    return p.tracks.back();
}

bool removeTrack(Project& p, const std::string& trackId) {
    auto it = std::find_if(p.tracks.begin(), p.tracks.end(), [&](const Track& t) { return t.id == trackId; });
    if (it == p.tracks.end()) return false;
    p.tracks.erase(it);
    return true;
}

bool moveTrack(Project& p, const std::string& trackId, int newIndex) {
    auto it = std::find_if(p.tracks.begin(), p.tracks.end(), [&](const Track& t) { return t.id == trackId; });
    if (it == p.tracks.end()) return false;
    newIndex = std::clamp(newIndex, 0, int(p.tracks.size()) - 1);
    Track t = std::move(*it);
    p.tracks.erase(it);
    p.tracks.insert(p.tracks.begin() + newIndex, std::move(t));
    return true;
}

std::string duplicateTrack(Project& p, const std::string& trackId) {
    auto it = std::find_if(p.tracks.begin(), p.tracks.end(), [&](const Track& t) { return t.id == trackId; });
    if (it == p.tracks.end()) return {};
    Track copy = *it;
    copy.id = newId();
    copy.name += " (copia)";
    copy.solo = false;
    copy.armed = false;
    for (auto& c : copy.clips) c.id = newId();
    size_t idx = size_t(it - p.tracks.begin()) + 1;
    p.tracks.insert(p.tracks.begin() + long(idx), std::move(copy));
    return p.tracks[idx].id;
}

std::string addClip(Project& p, const std::string& trackId, const MediaItem& media, int64_t start) {
    Track* t = p.findTrack(trackId);
    if (!t || !media.buffer) return {};
    Clip c;
    c.id = newId();
    c.mediaId = media.id;
    c.name = media.name;
    c.start = std::max<int64_t>(0, start);
    c.offset = 0;
    c.length = media.buffer->frames;
    t->clips.push_back(c);
    sortClips(*t);
    return c.id;
}

bool removeClip(Project& p, const std::string& clipId) {
    for (auto& t : p.tracks) {
        auto it = std::find_if(t.clips.begin(), t.clips.end(), [&](const Clip& c) { return c.id == clipId; });
        if (it != t.clips.end()) {
            t.clips.erase(it);
            return true;
        }
    }
    return false;
}

bool moveClip(Project& p, const std::string& clipId, const std::string& toTrackId, int64_t newStart) {
    Track* from = nullptr;
    Clip* c = p.findClip(clipId, &from);
    Track* to = p.findTrack(toTrackId);
    if (!c || !to) return false;
    Clip moved = *c;
    moved.start = std::max<int64_t>(0, newStart);
    if (from == to) {
        *c = moved;
        sortClips(*to);
        return true;
    }
    removeClip(p, clipId);
    to = p.findTrack(toTrackId);
    to->clips.push_back(moved);
    sortClips(*to);
    return true;
}

std::string splitClip(Project& p, const std::string& clipId, int64_t position) {
    Track* owner = nullptr;
    Clip* c = p.findClip(clipId, &owner);
    if (!c || position <= c->start || position >= c->end()) return {};
    Clip right = *c;
    int64_t leftLen = position - c->start;
    right.id = newId();
    right.start = position;
    right.offset = c->offset + leftLen;
    right.length = c->length - leftLen;
    right.fadeIn = 0;
    right.fadeOut = std::min(c->fadeOut, right.length);
    c->length = leftLen;
    c->fadeOut = 0;
    c->fadeIn = std::min(c->fadeIn, c->length);
    std::string rid = right.id;
    owner->clips.push_back(right);
    sortClips(*owner);
    return rid;
}

std::string duplicateClip(Project& p, const std::string& clipId) {
    Track* owner = nullptr;
    Clip* c = p.findClip(clipId, &owner);
    if (!c) return {};
    Clip copy = *c;
    copy.id = newId();
    copy.start = c->end();
    std::string id = copy.id;
    owner->clips.push_back(copy);
    sortClips(*owner);
    return id;
}

bool trimClipStart(Project& p, const std::string& clipId, int64_t newStart, int64_t mediaFrames) {
    Clip* c = p.findClip(clipId);
    if (!c) return false;
    int64_t end = c->end();
    // No se puede empezar antes del principio del medio ni despues del final del clip.
    int64_t minStart = c->start - c->offset;
    newStart = std::clamp(newStart, std::max<int64_t>(0, minStart), end - 1);
    int64_t delta = newStart - c->start;
    c->start = newStart;
    c->offset += delta;
    c->length = end - newStart;
    c->fadeIn = std::min(c->fadeIn, c->length);
    c->fadeOut = std::min(c->fadeOut, c->length - c->fadeIn);
    (void)mediaFrames;
    return true;
}

bool trimClipEnd(Project& p, const std::string& clipId, int64_t newEnd, int64_t mediaFrames) {
    Clip* c = p.findClip(clipId);
    if (!c) return false;
    int64_t maxEnd = c->start + (mediaFrames - c->offset);
    newEnd = std::clamp(newEnd, c->start + 1, maxEnd);
    c->length = newEnd - c->start;
    c->fadeOut = std::min(c->fadeOut, c->length);
    c->fadeIn = std::min(c->fadeIn, c->length - c->fadeOut);
    return true;
}

}  // namespace edit

}  // namespace surge
