#include "engine/timeline/project.h"

#include <algorithm>
#include <cmath>
#include <climits>
#include <cstdint>

#include "engine/timeline/clip_stretch.h"
#include "services/util/paths.h"

namespace surge {

const char* trackRoleName(TrackRole r) {
    switch (r) {
        case TrackRole::LeadVocal: return "Voz principal";
        case TrackRole::SecondVocal: return "Segunda voz";
        case TrackRole::Doubles: return "Dobles";
        case TrackRole::Harmonies: return "Armonías";
        case TrackRole::Adlibs: return "Adlibs";
        case TrackRole::Instrumental: return "Instrumental";
        case TrackRole::Drums: return "Batería";
        case TrackRole::Bass: return "Bajo";
        case TrackRole::Ambience: return "Ambientes";
        default: return "Otra";
    }
}

bool isVocalRole(TrackRole r) {
    return r == TrackRole::LeadVocal || r == TrackRole::SecondVocal || r == TrackRole::Doubles || r == TrackRole::Harmonies || r == TrackRole::Adlibs;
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

Bus* Project::findBus(const std::string& bid) {
    for (auto& b : buses)
        if (b.id == bid) return &b;
    return nullptr;
}

const Bus* Project::findBus(const std::string& bid) const {
    for (auto& b : buses)
        if (b.id == bid) return &b;
    return nullptr;
}

int Project::busIndex(const std::string& bid) const {
    for (size_t i = 0; i < buses.size(); ++i)
        if (buses[i].id == bid) return int(i);
    return -1;
}

Effect* Project::findEffect(const std::string& eid, std::vector<Effect>** chain) {
    auto look = [&](std::vector<Effect>& c) -> Effect* {
        for (auto& e : c)
            if (e.id == eid) {
                if (chain) *chain = &c;
                return &e;
            }
        return nullptr;
    };
    for (auto& t : tracks)
        if (Effect* e = look(t.inserts)) return e;
    for (auto& b : buses)
        if (Effect* e = look(b.inserts)) return e;
    return look(masterInserts);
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

float automationDbAt(const std::vector<AutoPoint>& pts, int64_t pos) {
    if (pts.empty()) return 0.0f;
    if (pos <= pts.front().pos) return pts.front().db;
    if (pos >= pts.back().pos) return pts.back().db;
    auto it = std::upper_bound(pts.begin(), pts.end(), pos, [](int64_t v, const AutoPoint& a) { return v < a.pos; });
    const AutoPoint& b = *it;
    const AutoPoint& a = *(it - 1);
    const double f = double(pos - a.pos) / double(b.pos - a.pos);
    return float(a.db + (b.db - a.db) * f);
}

float automationValueAt(const std::vector<AutoPoint>& pts, int64_t pos, float def) {
    return pts.empty() ? def : automationDbAt(pts, pos);
}

float autoNormOf(const AutoTargetInfo& ti, float v) {
    if (ti.target.empty()) return v <= kAutoMinDb ? 0.0f : std::clamp((v - kAutoMinDb) / (kAutoMaxDb - kAutoMinDb), 0.0f, 1.0f);
    if (ti.log && ti.min > 0.0f) return std::clamp(std::log(std::max(v, ti.min) / ti.min) / std::log(ti.max / ti.min), 0.0f, 1.0f);
    return ti.max > ti.min ? std::clamp((v - ti.min) / (ti.max - ti.min), 0.0f, 1.0f) : 0.0f;
}

float autoValueOfNorm(const AutoTargetInfo& ti, float n) {
    n = std::clamp(n, 0.0f, 1.0f);
    if (ti.target.empty()) return n <= 0.001f ? kAutoMinDb : kAutoMinDb + n * (kAutoMaxDb - kAutoMinDb);
    if (ti.log && ti.min > 0.0f) return ti.min * std::pow(ti.max / ti.min, n);
    return ti.min + n * (ti.max - ti.min);
}

std::vector<AutoTargetInfo> automationTargets(const Track& t) {
    std::vector<AutoTargetInfo> out;
    AutoTargetInfo v;
    v.label = "Volumen";
    v.unit = "dB";
    v.min = kAutoMinDb;
    v.max = kAutoMaxDb;
    out.push_back(v);
    AutoTargetInfo p;
    p.target = "pan";
    p.label = "Panorama";
    p.min = -1.0f;
    p.max = 1.0f;
    p.def = t.pan;
    out.push_back(p);
    for (const Effect& e : t.inserts) {
        if (e.type == FxType::Plugin) continue;
        const FxInfo& fi = fxInfo(e.type);
        for (int i = 0; i < fi.numParams; ++i) {
            const FxParamInfo& pi = fi.params[i];
            if (pi.scale == FxScale::Choice || pi.scale == FxScale::Toggle) continue;
            AutoTargetInfo a;
            a.target = "fx/" + e.id + "/" + pi.key;
            a.label = std::string(fi.name) + " · " + pi.name;
            a.unit = pi.unit;
            a.min = pi.min;
            a.max = pi.max;
            a.def = e.params[size_t(i)];
            a.log = pi.scale == FxScale::Log;
            out.push_back(a);
        }
    }
    return out;
}

bool automationTargetInfo(const Track& t, const std::string& target, AutoTargetInfo& out) {
    for (auto& a : automationTargets(t))
        if (a.target == target) {
            out = a;
            return true;
        }
    return false;
}

std::vector<AutoPoint>* automationPoints(Track& t, const std::string& target, bool create) {
    if (target.empty()) return &t.volumeAuto;
    for (auto& l : t.paramAuto)
        if (l.target == target) return &l.points;
    if (!create) return nullptr;
    AutoTargetInfo ti;
    if (!automationTargetInfo(t, target, ti)) return nullptr;
    t.paramAuto.push_back(ParamLane{target, {}});
    return &t.paramAuto.back().points;
}

const std::vector<AutoPoint>* automationPoints(const Track& t, const std::string& target) {
    return automationPoints(const_cast<Track&>(t), target, false);
}

float automationGain(float db) { return db <= kAutoMinDb ? 0.0f : std::pow(10.0f, db / 20.0f); }

void trackInputRoute(const Track& t, int globalMode, int available, int& first, int& count) {
    available = std::max(1, available);
    if (t.inputChannel < 0) {
        first = globalMode == 2 ? 1 : 0;
        count = globalMode == 0 ? 2 : 1;
    } else {
        first = t.inputChannel;
        count = t.inputStereo ? 2 : 1;
    }
    if (available == 1) {
        first = 0;
        count = 1;
        return;
    }
    count = std::min(count, available);
    first = std::clamp(first, 0, available - count);
}

std::string inputRouteName(int first, int count) {
    if (count >= 2) return "Entradas " + std::to_string(first + 1) + "-" + std::to_string(first + 2) + " (estereo)";
    return "Entrada " + std::to_string(first + 1);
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
    // Los efectos que escuchaban esta pista por sidechain vuelven a su propia senal.
    auto clearSc = [&](std::vector<Effect>& chain) {
        for (auto& e : chain)
            if (e.sidechain == trackId) e.sidechain.clear();
    };
    for (auto& t : p.tracks) clearSc(t.inserts);
    for (auto& b : p.buses) clearSc(b.inserts);
    clearSc(p.masterInserts);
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
    copy.inserts = cloneChain(copy.inserts);
    size_t idx = size_t(it - p.tracks.begin()) + 1;
    p.tracks.insert(p.tracks.begin() + long(idx), std::move(copy));
    return p.tracks[idx].id;
}

ConvertedPlacement addConvertedVoice(Project& p, const std::string& clipId, const MediaItem& media,
                                     const std::string& trackName, bool muteOriginal, const std::string& intoTrack) {
    ConvertedPlacement out;
    const int ti = trackIndexOfClip(p, clipId);
    if (ti < 0 || !media.buffer || media.buffer->frames <= 0) return out;
    const Track& src = p.tracks[size_t(ti)];
    const Clip* sc = nullptr;
    for (auto& c : src.clips)
        if (c.id == clipId) sc = &c;
    if (!sc) return out;
    Clip c;
    c.id = newId();
    c.mediaId = media.id;
    c.name = media.name;
    c.start = sc->start;
    c.offset = 0;
    c.length = std::min<int64_t>(sc->length, media.buffer->frames);
    c.gainDb = sc->gainDb;
    c.fadeIn = std::min(sc->fadeIn, c.length);
    c.fadeOut = std::min(sc->fadeOut, c.length);
    if (!intoTrack.empty()) {
        Track* into = p.findTrack(intoTrack);
        if (!into || into->id == src.id) return out;
        c.muted = sc->muted;
        out = {into->id, c.id};
        into->clips.push_back(c);
        return out;
    }
    Track t;
    t.id = newId();
    t.name = trackName;
    t.role = src.role;
    t.color = src.color;
    t.volumeDb = src.volumeDb;
    t.pan = src.pan;
    t.polarityInvert = src.polarityInvert;
    t.height = src.height;
    t.inserts = cloneChain(src.inserts);
    t.sends = src.sends;
    t.outputBus = src.outputBus;
    t.volumeAuto = src.volumeAuto;
    t.clips.push_back(c);
    out.trackId = t.id;
    out.clipId = c.id;
    p.tracks.insert(p.tracks.begin() + long(ti) + 1, std::move(t));
    if (muteOriginal) p.tracks[size_t(ti)].mute = true;
    return out;
}

ConvertedPlacement addVocalPart(Project& p, const std::string& srcTrackId, const std::string& afterTrackId,
                                const MediaItem& media, int64_t start, const std::string& trackName, TrackRole role,
                                float volumeOffsetDb, float pan) {
    ConvertedPlacement out;
    const Track* src = p.findTrack(srcTrackId);
    if (!src || src->isInstrument() || !media.buffer || media.buffer->frames <= 0) return out;
    int after = -1;
    for (size_t i = 0; i < p.tracks.size(); ++i)
        if (p.tracks[i].id == afterTrackId) after = int(i);
    if (after < 0) return out;
    Track t;
    t.id = newId();
    t.name = trackName;
    t.role = role;
    t.color = trackRoleColor(role);
    t.volumeDb = std::clamp(src->volumeDb + volumeOffsetDb, -60.0f, 6.0f);
    t.pan = std::clamp(pan, -1.0f, 1.0f);
    t.height = src->height;
    t.inserts = cloneChain(src->inserts);
    t.sends = src->sends;
    t.outputBus = src->outputBus;
    t.volumeAuto = src->volumeAuto;
    Clip c;
    c.id = newId();
    c.mediaId = media.id;
    c.name = trackName;
    c.start = std::max<int64_t>(0, start);
    c.offset = 0;
    c.length = media.buffer->frames;
    t.clips.push_back(c);
    out.trackId = t.id;
    out.clipId = c.id;
    p.tracks.insert(p.tracks.begin() + long(after) + 1, std::move(t));
    return out;
}

std::vector<ConvertedPlacement> addSeparatedStems(Project& p, const std::string& clipId,
                                                  const std::vector<StemToPlace>& stems, bool muteOriginalClip) {
    std::vector<ConvertedPlacement> out;
    const int ti = trackIndexOfClip(p, clipId);
    if (ti < 0 || stems.empty()) return out;
    for (auto& s : stems)
        if (!s.media || !s.media->buffer || s.media->buffer->frames <= 0) return out;
    Clip* sc = nullptr;
    for (auto& c : p.tracks[size_t(ti)].clips)
        if (c.id == clipId) sc = &c;
    if (!sc) return out;
    const Clip srcClip = *sc;
    const std::string bus = p.tracks[size_t(ti)].outputBus;
    const float height = p.tracks[size_t(ti)].height;
    if (muteOriginalClip) sc->muted = true;
    std::vector<Track> added;
    for (auto& s : stems) {
        Track t;
        t.id = newId();
        t.name = s.trackName;
        t.role = s.role;
        t.color = trackRoleColor(s.role);
        t.outputBus = bus;
        t.height = height;
        Clip c;
        c.id = newId();
        c.mediaId = s.media->id;
        c.name = s.media->name;
        c.start = srcClip.start;
        c.offset = 0;
        c.length = std::min<int64_t>(srcClip.length, s.media->buffer->frames);
        c.gainDb = srcClip.gainDb;
        c.fadeIn = std::min(srcClip.fadeIn, c.length);
        c.fadeOut = std::min(srcClip.fadeOut, c.length);
        t.clips.push_back(c);
        out.push_back({t.id, c.id});
        added.push_back(std::move(t));
    }
    p.tracks.insert(p.tracks.begin() + long(ti) + 1, std::make_move_iterator(added.begin()),
                    std::make_move_iterator(added.end()));
    return out;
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

Track& addInstrumentTrack(Project& p, const std::string& name, InstrumentType type) {
    Track& t = addTrack(p, name, TrackRole::Instrumental);
    t.kind = TrackKind::Instrument;
    t.instrument.type = type;
    t.instrument.params = instrumentDefaults(type);
    t.color = type == InstrumentType::Sampler ? 0xF2A93B : isDrumMap(type) ? 0xF87171 : 0x34D399;
    if (isDrumMap(type)) t.role = TrackRole::Drums;
    return t;
}

std::string addMidiClip(Project& p, const std::string& trackId, int64_t start, int64_t length,
                        const std::string& name) {
    Track* t = p.findTrack(trackId);
    if (!t || !t->isInstrument() || length <= 0) return {};
    Clip c;
    c.id = newId();
    c.name = name;
    c.midi = true;
    c.start = std::max<int64_t>(0, start);
    c.length = length;
    t->clips.push_back(c);
    sortClips(*t);
    return c.id;
}

bool clipFitsTrack(const Clip& c, const Track& t) { return c.midi == t.isInstrument(); }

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
    if (!c || !to || !clipFitsTrack(*c, *to)) return false;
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

int64_t clipSourceOffset(const Clip& c) {
    if (c.tune.empty() || !c.tune.active) return c.offset;
    return c.offset + c.tune.sourceOffset;
}

bool applyClipTune(Project& p, const std::string& clipId, const std::string& tunedMediaId, ClipTune data) {
    Clip* c = p.findClip(clipId);
    if (!c || tunedMediaId.empty() || data.length <= 0) return false;
    std::string source = c->tune.empty() ? c->mediaId : c->tune.sourceMediaId;
    int64_t srcOff = clipSourceOffset(*c);
    if (srcOff < data.sourceOffset || srcOff + c->length > data.sourceOffset + data.length) return false;
    data.sourceMediaId = source;
    data.tunedMediaId = tunedMediaId;
    data.active = true;
    c->tune = std::move(data);
    c->mediaId = tunedMediaId;
    c->offset = srcOff - c->tune.sourceOffset;
    return true;
}

bool setClipTuneActive(Project& p, const std::string& clipId, bool active) {
    Clip* c = p.findClip(clipId);
    if (!c || c->tune.empty()) return false;
    if (c->tune.active == active) return true;
    if (!active) {
        c->offset = clipSourceOffset(*c);
        c->mediaId = c->tune.sourceMediaId;
        c->tune.active = false;
        return true;
    }
    // El clip pudo recortarse sobre el original mas alla de la region afinada: se ajusta a ella.
    int64_t a = std::max(c->offset, c->tune.sourceOffset);
    int64_t b = std::min(c->offset + c->length, c->tune.sourceOffset + c->tune.length);
    if (b <= a) return false;
    c->start += a - c->offset;
    c->length = b - a;
    c->fadeIn = std::min(c->fadeIn, c->length);
    c->fadeOut = std::min(c->fadeOut, c->length - c->fadeIn);
    c->offset = a - c->tune.sourceOffset;
    c->mediaId = c->tune.tunedMediaId;
    c->tune.active = true;
    return true;
}

bool removeClipTune(Project& p, const std::string& clipId) {
    Clip* c = p.findClip(clipId);
    if (!c || c->tune.empty()) return false;
    c->offset = clipSourceOffset(*c);
    c->mediaId = c->tune.sourceMediaId;
    c->tune = ClipTune{};
    return true;
}

bool applyClipRestore(Project& p, const std::string& clipId, ClipRestore data) {
    Clip* c = p.findClip(clipId);
    if (!c || !c->tune.empty() || data.restoredMediaId.empty()) return false;
    data.sourceMediaId = c->restore.empty() ? stretchSource(*c) : c->restore.sourceMediaId;
    c->restore = std::move(data);
    setBaseMedia(*c, c->restore.active ? c->restore.restoredMediaId : c->restore.sourceMediaId);
    return true;
}

bool setClipRestoreActive(Project& p, const std::string& clipId, bool active) {
    Clip* c = p.findClip(clipId);
    if (!c || c->restore.empty() || !c->tune.empty()) return false;
    c->restore.active = active;
    setBaseMedia(*c, active ? c->restore.restoredMediaId : c->restore.sourceMediaId);
    return true;
}

bool removeClipRestore(Project& p, const std::string& clipId) {
    Clip* c = p.findClip(clipId);
    if (!c || c->restore.empty() || !c->tune.empty()) return false;
    setBaseMedia(*c, c->restore.sourceMediaId);
    c->restore = ClipRestore{};
    return true;
}

int trackIndexOfClip(const Project& p, const std::string& clipId) {
    for (size_t i = 0; i < p.tracks.size(); ++i)
        for (auto& c : p.tracks[i].clips)
            if (c.id == clipId) return int(i);
    return -1;
}

int setAutoPoint(Track& t, int64_t pos, float db) {
    pos = std::max<int64_t>(0, pos);
    db = std::clamp(db, kAutoMinDb, kAutoMaxDb);
    auto it = std::lower_bound(t.volumeAuto.begin(), t.volumeAuto.end(), pos,
                               [](const AutoPoint& a, int64_t v) { return a.pos < v; });
    if (it != t.volumeAuto.end() && it->pos == pos) {
        it->db = db;
    } else {
        it = t.volumeAuto.insert(it, AutoPoint{pos, db});
    }
    return int(it - t.volumeAuto.begin());
}

int setLanePoint(Track& t, const std::string& target, int64_t pos, float value) {
    if (target.empty()) return setAutoPoint(t, pos, value);
    AutoTargetInfo ti;
    if (!automationTargetInfo(t, target, ti)) return -1;
    auto* pts = automationPoints(t, target, true);
    if (!pts) return -1;
    pos = std::max<int64_t>(0, pos);
    value = std::clamp(value, ti.min, ti.max);
    auto it = std::lower_bound(pts->begin(), pts->end(), pos, [](const AutoPoint& a, int64_t v) { return a.pos < v; });
    if (it != pts->end() && it->pos == pos)
        it->db = value;
    else
        it = pts->insert(it, AutoPoint{pos, value});
    return int(it - pts->begin());
}

bool removeLanePoint(Track& t, const std::string& target, int index) {
    if (target.empty()) return removeAutoPoint(t, index);
    auto* pts = automationPoints(t, target, false);
    if (!pts || index < 0 || index >= int(pts->size())) return false;
    pts->erase(pts->begin() + index);
    if (pts->empty())
        t.paramAuto.erase(std::remove_if(t.paramAuto.begin(), t.paramAuto.end(),
                                         [&](const ParamLane& l) { return l.target == target; }),
                          t.paramAuto.end());
    return true;
}

bool clearLane(Track& t, const std::string& target) {
    if (target.empty()) {
        const bool any = !t.volumeAuto.empty();
        t.volumeAuto.clear();
        return any;
    }
    const size_t before = t.paramAuto.size();
    t.paramAuto.erase(std::remove_if(t.paramAuto.begin(), t.paramAuto.end(),
                                     [&](const ParamLane& l) { return l.target == target; }),
                      t.paramAuto.end());
    return t.paramAuto.size() != before;
}

bool removeAutoPoint(Track& t, int index) {
    if (index < 0 || index >= int(t.volumeAuto.size())) return false;
    t.volumeAuto.erase(t.volumeAuto.begin() + index);
    return true;
}

bool moveClips(Project& p, const std::vector<std::string>& clipIds, int64_t delta, int trackDelta) {
    struct Ref {
        std::string id;
        int track;
        int64_t start;
    };
    std::vector<Ref> refs;
    for (auto& id : clipIds) {
        if (std::any_of(refs.begin(), refs.end(), [&](const Ref& r) { return r.id == id; })) continue;
        int ti = trackIndexOfClip(p, id);
        if (ti < 0) continue;
        refs.push_back({id, ti, p.findClip(id)->start});
    }
    if (refs.empty()) return false;
    int64_t minStart = refs[0].start;
    int minTrack = refs[0].track, maxTrack = refs[0].track;
    for (auto& r : refs) {
        minStart = std::min(minStart, r.start);
        minTrack = std::min(minTrack, r.track);
        maxTrack = std::max(maxTrack, r.track);
    }
    delta = std::max(delta, -minStart);
    trackDelta = std::clamp(trackDelta, -minTrack, int(p.tracks.size()) - 1 - maxTrack);
    // Un clip MIDI no cae en una pista de audio ni al reves: entonces solo se mueve en el tiempo.
    for (auto& r : refs)
        if (trackDelta != 0 && !clipFitsTrack(*p.findClip(r.id), p.tracks[size_t(r.track + trackDelta)])) trackDelta = 0;
    if (delta == 0 && trackDelta == 0) return false;
    // Se sacan todos y se vuelven a poner: asi un clip nunca "pisa" a otro del grupo a medio mover.
    std::vector<std::pair<int, Clip>> moved;
    for (auto& r : refs) {
        Clip c = *p.findClip(r.id);
        c.start += delta;
        moved.push_back({r.track + trackDelta, c});
        removeClip(p, r.id);
    }
    for (auto& [ti, c] : moved) p.tracks[size_t(ti)].clips.push_back(c);
    for (auto& tr : p.tracks) sortClips(tr);
    return true;
}

ClipClipboard copyClips(const Project& p, const std::vector<std::string>& clipIds) {
    ClipClipboard cb;
    int64_t origin = INT64_MAX;
    int topTrack = INT32_MAX;
    for (auto& id : clipIds) {
        int ti = trackIndexOfClip(p, id);
        if (ti < 0) continue;
        if (std::any_of(cb.items.begin(), cb.items.end(), [&](const ClipClipboard::Item& it) { return it.clip.id == id; }))
            continue;
        const Clip* c = p.findClip(id);
        cb.items.push_back({*c, ti});
        origin = std::min(origin, c->start);
        topTrack = std::min(topTrack, ti);
    }
    for (auto& it : cb.items) {
        it.clip.start -= origin;
        it.trackOffset -= topTrack;
    }
    std::sort(cb.items.begin(), cb.items.end(), [](const ClipClipboard::Item& a, const ClipClipboard::Item& b) {
        return a.trackOffset != b.trackOffset ? a.trackOffset < b.trackOffset : a.clip.start < b.clip.start;
    });
    return cb;
}

ClipClipboard notesAtRate(ClipClipboard cb, int from, int to) {
    if (from <= 0 || to <= 0 || from == to) return cb;
    const auto move = [&](int64_t& v) { v = std::llround(double(v) * to / from); };
    for (auto& it : cb.items) {
        if (!it.clip.midi) continue;
        for (int64_t* v : {&it.clip.start, &it.clip.offset, &it.clip.length, &it.clip.fadeIn, &it.clip.fadeOut}) move(*v);
        for (MidiNote& n : it.clip.notes) move(n.start), move(n.length);
    }
    return cb;
}

std::vector<std::string> pasteClips(Project& p, const ClipClipboard& cb, int firstTrackIndex, int64_t at) {
    std::vector<std::string> ids;
    if (cb.empty()) return ids;
    firstTrackIndex = std::max(0, firstTrackIndex);
    at = std::max<int64_t>(0, at);
    // Las pistas que falten se crean del tipo del primer clip que va en ellas.
    for (auto& it : cb.items) {
        const int ti = firstTrackIndex + it.trackOffset;
        while (int(p.tracks.size()) <= ti) {
            const std::string name = "Pista " + std::to_string(p.tracks.size() + 1);
            if (int(p.tracks.size()) == ti && it.clip.midi)
                addInstrumentTrack(p, name, InstrumentType::Synth);
            else
                addTrack(p, name, TrackRole::Other);
        }
    }
    for (auto& it : cb.items) {
        // Un clip MIDI no se pega en una pista de audio ni al reves.
        if (!clipFitsTrack(it.clip, p.tracks[size_t(firstTrackIndex + it.trackOffset)])) continue;
        Clip c = it.clip;
        c.id = newId();
        c.start = at + it.clip.start;
        Track& tr = p.tracks[size_t(firstTrackIndex + it.trackOffset)];
        tr.clips.push_back(c);
        sortClips(tr);
        ids.push_back(c.id);
    }
    return ids;
}

// ---------------------------------------------------------------------------
// Grabacion y tomas
// ---------------------------------------------------------------------------

std::vector<TakeSegment> recordSegments(int64_t startPos, int64_t latency, int64_t captured, bool loop,
                                        int64_t ls, int64_t le, int64_t minLength) {
    std::vector<TakeSegment> out;
    latency = std::max<int64_t>(0, latency);
    const int64_t usable = captured - latency;
    if (usable <= 0) return out;
    auto push = [&](int64_t start, int64_t from, int64_t len) {
        if (len >= std::max<int64_t>(1, minLength)) out.push_back({start, latency + from, len});
    };
    if (!loop || le <= ls || startPos >= le) {
        push(startPos, 0, usable);
        return out;
    }
    const int64_t first = le - startPos;
    push(startPos, 0, std::min(first, usable));
    const int64_t loopLen = le - ls;
    for (int64_t from = first; from < usable; from += loopLen) push(ls, from, std::min(loopLen, usable - from));
    return out;
}

std::vector<std::string> addRecordedTakes(Project& p, const std::string& trackId, const MediaItem& media,
                                          const std::vector<TakeSegment>& segs, const std::string& baseName) {
    std::vector<std::string> ids;
    Track* t = p.findTrack(trackId);
    if (!t || !media.buffer || segs.empty()) return ids;
    const std::string group = newId();
    // Toma activa: la ultima vuelta completa, es decir, la ultima que llega al final (la primera puede ser
    // mas larga si se empezo a grabar antes del loop; la ultima puede quedar a medias).
    int64_t lastEnd = 0;
    for (auto& s : segs) lastEnd = std::max(lastEnd, s.start + s.length);
    size_t active = segs.size() - 1;
    for (size_t i = segs.size(); i-- > 0;)
        if (segs[i].start + segs[i].length == lastEnd) {
            active = i;
            break;
        }
    const int64_t a0 = segs[active].start, a1 = segs[active].start + segs[active].length;
    // Como en una cinta: donde se graba suena lo nuevo. Lo anterior que sobresale se corta y sigue sonando; si no llega a medio
    // segundo (un respiro, el final de una palabra), se calla entero.
    const int64_t seam = std::max<int64_t>(1, p.sampleRate / 100), scrap = p.sampleRate / 2;
    const auto beneath = [&, voice = isVocalRole(t->role)](const Clip& c) {
        return !c.midi && !c.muted && (voice || !c.takeGroup.empty()) && std::min(c.end(), a1) - std::max(c.start, a0) > seam;
    };
    std::vector<std::string> crossed;
    for (const Clip& c : t->clips)
        if (beneath(c)) crossed.push_back(c.id);
    std::vector<std::pair<std::string, std::string>> before, after;  // lo que se queda fuera por delante y por detras, y su toma
    for (const std::string& id : crossed) {
        if (p.findClip(id)->end() - a1 > scrap)
            if (const std::string r = splitClip(p, id, a1); !r.empty()) after.push_back({r, id});
        if (a0 - p.findClip(id)->start > scrap)
            if (const std::string r = splitClip(p, id, a0); !r.empty()) {
                before.push_back({id, r});
                if (!after.empty() && after.back().second == id) after.back().second = r;
            }
    }
    // Clips previos tapados por la toma activa.
    int prevMax = 0;
    std::vector<std::string> oldGroups;
    for (auto& c : t->clips) {
        if ((c.start >= a0 && c.end() <= a1) || (beneath(c) && c.start >= a0 - scrap && c.end() <= a1 + scrap)) {
            c.muted = true;
            if (!c.takeGroup.empty()) oldGroups.push_back(c.takeGroup);
            c.takeGroup = group;
        }
    }
    for (auto& c : t->clips) {
        if (!c.takeGroup.empty() && std::find(oldGroups.begin(), oldGroups.end(), c.takeGroup) != oldGroups.end())
            c.takeGroup = group;
        if (c.takeGroup == group) prevMax = std::max(prevMax, c.takeNo);
    }
    for (auto& c : t->clips)
        if (c.takeGroup == group && c.takeNo <= 0) c.takeNo = ++prevMax;
    for (size_t i = 0; i < segs.size(); ++i) {
        const auto& s = segs[i];
        Clip c;
        c.id = newId();
        c.mediaId = media.id;
        c.takeGroup = group;
        c.takeNo = prevMax + int(i) + 1;
        c.name = baseName + " - toma " + std::to_string(c.takeNo);
        c.start = std::max<int64_t>(0, s.start);
        c.offset = std::clamp<int64_t>(s.offset, 0, media.buffer->frames);
        c.length = std::min<int64_t>(s.length, media.buffer->frames - c.offset);
        c.muted = i != active;
        if (c.length <= 0) continue;
        t->clips.push_back(c);
        ids.push_back(c.id);
    }
    // Lo que sigue sonando es de la misma toma que su trozo tapado, y se junta con lo nuevo con un fundido cruzado.
    for (const auto* side : {&before, &after})
        for (const auto& [id, twin] : *side) {
            Clip* const c = p.findClip(id);
            const Clip* const o = p.findClip(twin);
            c->takeGroup = o->takeGroup, c->takeNo = o->takeNo;
            c->length += seam;
            if (side == &after) c->start -= seam, c->offset -= seam;
        }
    sortClips(*t);
    return ids;
}

std::vector<TakeSegment> punchSegments(const std::vector<TakeSegment>& segs, int64_t in, int64_t out, int64_t xfade,
                                       int64_t minLength) {
    std::vector<TakeSegment> r;
    if (out <= in) return r;
    xfade = std::max<int64_t>(0, xfade);
    for (const auto& s : segs) {
        const int64_t se = s.start + s.length;
        // Dentro de la region tiene que haber al menos minLength.
        if (std::min(se, out) - std::max(s.start, in) < std::max<int64_t>(1, minLength)) continue;
        const int64_t a = std::max(s.start, in - xfade), b = std::min(se, out + xfade);
        r.push_back({a, s.offset + (a - s.start), b - a});
    }
    return r;
}

std::vector<std::string> addPunchTakes(Project& p, const std::string& trackId, const MediaItem& media,
                                       const std::vector<TakeSegment>& segs, const std::string& baseName, int64_t in,
                                       int64_t out) {
    Track* t = p.findTrack(trackId);
    if (!t || segs.empty() || out <= in) return {};
    const int64_t seam = p.sampleRate / 100;   // lo que sobresale para el fundido no es otra toma: se queda con la suya
    for (int64_t cut : {in, out}) {
        std::vector<std::string> cross;
        for (const Clip& c : t->clips)
            if (!c.midi && cut - c.start > seam && c.end() - cut > seam) cross.push_back(c.id);
        for (auto& id : cross) splitClip(p, id, cut);
    }
    return addRecordedTakes(p, trackId, media, segs, baseName);
}

std::vector<std::string> takeAlternatives(const Project& p, const std::string& clipId) {
    std::vector<std::string> out;
    for (auto& t : p.tracks)
        for (auto& c : t.clips) {
            if (c.id != clipId) continue;
            if (c.takeGroup.empty()) return out;
            std::vector<const Clip*> v;
            for (auto& o : t.clips)
                // Alternativas: las que comparten al menos la mitad del mas corto (no los solapes de un
                // fundido cruzado del comping).
                if (o.takeGroup == c.takeGroup && std::min(o.end(), c.end()) - std::max(o.start, c.start) >
                                                      std::min(o.length, c.length) / 2)
                    v.push_back(&o);
            std::stable_sort(v.begin(), v.end(), [](const Clip* a, const Clip* b) { return a->takeNo < b->takeNo; });
            for (auto* o : v) out.push_back(o->id);
            return out;
        }
    return out;
}

std::vector<int> trackTakeNumbers(const Track& t) {
    std::vector<int> v;
    for (auto& c : t.clips)
        if (!c.takeGroup.empty() && c.takeNo > 0 && std::find(v.begin(), v.end(), c.takeNo) == v.end())
            v.push_back(c.takeNo);
    std::sort(v.begin(), v.end());
    return v;
}

// Uniones entre tomas de un grupo: 'undo' quita los solapes cortos (<= xfade) que dejo un comping anterior;
// si no, la toma de la derecha empieza 'xfade' antes para el fundido cruzado automatico.
static void compSeams(Track& t, const std::string& group, int64_t xfade, bool undo) {
    std::vector<Clip*> v;
    for (auto& c : t.clips)
        if (c.takeGroup == group && !c.muted && c.length > 0) v.push_back(&c);
    std::sort(v.begin(), v.end(), [](const Clip* a, const Clip* b) { return a->start < b->start; });
    for (size_t i = 1; i < v.size(); ++i) {
        Clip& a = *v[i - 1];
        Clip& b = *v[i];
        if (undo) {
            const int64_t ov = a.end() - b.start;
            if (ov > 0 && ov <= xfade && b.length > ov) {
                b.start += ov;
                b.offset += ov;
                b.length -= ov;
            }
        } else if (b.start == a.end() && (b.mediaId != a.mediaId || a.offset + a.length != b.offset) &&
                   b.offset >= xfade && a.length > 2 * xfade) {
            b.start -= xfade;
            b.offset -= xfade;
            b.length += xfade;
        }
    }
}

std::vector<std::string> compRange(Project& p, const std::string& trackId, int takeNo, int64_t from, int64_t to,
                                   int64_t xfade) {
    std::vector<std::string> out;
    Track* t = p.findTrack(trackId);
    if (!t || to <= from) return out;
    xfade = std::max<int64_t>(0, xfade);
    std::vector<std::string> groups;
    for (auto& c : t->clips)
        if (!c.takeGroup.empty() && c.takeNo == takeNo && c.start < to && from < c.end() &&
            std::find(groups.begin(), groups.end(), c.takeGroup) == groups.end())
            groups.push_back(c.takeGroup);
    if (groups.empty()) return out;
    auto inGroups = [&](const Clip& c) { return std::find(groups.begin(), groups.end(), c.takeGroup) != groups.end(); };
    for (auto& g : groups) compSeams(*t, g, xfade, true);
    // Cortes en los bordes del tramo.
    for (int64_t cut : {from, to}) {
        std::vector<std::string> cross;
        for (auto& c : t->clips)
            if (inGroups(c) && c.start < cut && cut < c.end()) cross.push_back(c.id);
        for (auto& id : cross) splitClip(p, id, cut);
    }
    for (auto& c : t->clips)
        if (inGroups(c) && c.start >= from && c.end() <= to) {
            c.muted = c.takeNo != takeNo;
            if (!c.muted) out.push_back(c.id);
        }
    for (auto& g : groups) compSeams(*t, g, xfade, false);
    return out;
}

bool chooseTake(Project& p, const std::string& clipId) {
    auto alts = takeAlternatives(p, clipId);
    if (alts.empty()) return false;
    for (auto& t : p.tracks)
        for (auto& c : t.clips)
            if (std::find(alts.begin(), alts.end(), c.id) != alts.end()) c.muted = c.id != clipId;
    return true;
}

// ---- Efectos, envios y buses ----

std::string addEffect(std::vector<Effect>& chain, FxType type) {
    if (int(chain.size()) >= kMaxInserts || int(type) < 0 || type >= FxType::Count) return {};
    Effect e;
    e.id = newId();
    e.type = type;
    e.params = fxDefaults(type);
    chain.push_back(e);
    return e.id;
}

std::string addPluginEffect(std::vector<Effect>& chain, const PluginRef& ref) {
    if (int(chain.size()) >= kMaxInserts || ref.path.empty()) return {};
    Effect e;
    e.id = newId();
    e.type = FxType::Plugin;
    e.plugin = ref;
    chain.push_back(e);
    return e.id;
}

bool removeEffect(Project& p, const std::string& effectId) {
    std::vector<Effect>* chain = nullptr;
    if (!p.findEffect(effectId, &chain)) return false;
    chain->erase(std::remove_if(chain->begin(), chain->end(), [&](const Effect& e) { return e.id == effectId; }),
                 chain->end());
    // Su automatizacion se va con el.
    const std::string prefix = "fx/" + effectId + "/";
    for (Track& t : p.tracks)
        t.paramAuto.erase(std::remove_if(t.paramAuto.begin(), t.paramAuto.end(),
                                         [&](const ParamLane& l) { return l.target.rfind(prefix, 0) == 0; }),
                          t.paramAuto.end());
    return true;
}

bool moveEffect(Project& p, const std::string& effectId, int delta) {
    std::vector<Effect>* chain = nullptr;
    Effect* e = p.findEffect(effectId, &chain);
    if (!e) return false;
    const int from = int(e - chain->data());
    const int to = std::clamp(from + delta, 0, int(chain->size()) - 1);
    if (to == from) return false;
    Effect moved = (*chain)[size_t(from)];
    chain->erase(chain->begin() + from);
    chain->insert(chain->begin() + to, moved);
    return true;
}

std::vector<Effect> cloneChain(const std::vector<Effect>& chain) {
    std::vector<Effect> out = chain;
    for (auto& e : out) e.id = newId();
    return out;
}

bool addVocalChain(std::vector<Effect>& chain) {
    if (int(chain.size()) + 4 > kMaxInserts) return false;
    using namespace fxp;
    Effect* e = nullptr;
    auto add = [&](FxType t) {
        addEffect(chain, t);
        e = &chain.back();
    };
    add(FxType::Eq);  // limpieza: corte de graves y algo menos de barro
    e->params[EqHpf] = 90;
    e->params[EqP1F] = 300;
    e->params[EqP1G] = -2;
    e->params[EqP1Q] = 1.2f;
    add(FxType::DeEsser);
    add(FxType::Compressor);
    e->params[CompThr] = -20;
    e->params[CompRatio] = 3;
    e->params[CompAtk] = 8;
    e->params[CompRel] = 100;
    e->params[CompMakeup] = 3;
    add(FxType::Eq);  // presencia y aire
    e->params[EqP3F] = 4000;
    e->params[EqP3G] = 2;
    e->params[EqP3Q] = 0.8f;
    e->params[EqHsF] = 10000;
    e->params[EqHsG] = 2;
    return true;
}

std::string addBus(Project& p, const std::string& name) {
    if (int(p.buses.size()) >= kMaxBuses) return {};
    Bus b;
    b.id = newId();
    b.name = name.empty() ? "Bus " + std::to_string(p.buses.size() + 1) : name;
    p.buses.push_back(b);
    return b.id;
}

bool removeBus(Project& p, const std::string& busId) {
    const int idx = p.busIndex(busId);
    if (idx < 0) return false;
    p.buses.erase(p.buses.begin() + idx);
    for (auto& t : p.tracks) {
        t.sends.erase(std::remove_if(t.sends.begin(), t.sends.end(), [&](const Send& s) { return s.busId == busId; }),
                      t.sends.end());
        if (t.outputBus == busId) t.outputBus.clear();
    }
    for (auto& b : p.buses)
        if (b.outputBus == busId) b.outputBus.clear();
    return true;
}

bool setBusOutput(Project& p, const std::string& busId, const std::string& targetBusId) {
    Bus* b = p.findBus(busId);
    if (!b) return false;
    if (!targetBusId.empty()) {
        if (targetBusId == busId || !p.findBus(targetBusId)) return false;
        // Siguiendo las salidas desde el destino no se puede volver a este bus.
        std::string cur = targetBusId;
        for (size_t hops = 0; !cur.empty() && hops <= p.buses.size(); ++hops) {
            if (cur == busId) return false;
            const Bus* c = p.findBus(cur);
            cur = c ? c->outputBus : std::string();
        }
    }
    b->outputBus = targetBusId;
    return true;
}

bool fxSupportsSidechain(FxType t) { return t == FxType::Compressor || t == FxType::Gate; }

Effect* findEffect(Project& p, const std::string& effectId, std::string* owner) {
    for (auto& t : p.tracks)
        for (auto& e : t.inserts)
            if (e.id == effectId) {
                if (owner) *owner = t.id;
                return &e;
            }
    for (auto& b : p.buses)
        for (auto& e : b.inserts)
            if (e.id == effectId) {
                if (owner) *owner = b.id;
                return &e;
            }
    for (auto& e : p.masterInserts)
        if (e.id == effectId) {
            if (owner) owner->clear();
            return &e;
        }
    return nullptr;
}

// Pistas de las que depende 'trackId' por sidechain (directa o indirectamente) contiene 'target'.
static bool sidechainReaches(const Project& p, const std::string& from, const std::string& target, int depth) {
    if (from == target) return true;
    if (depth > int(p.tracks.size())) return true;  // por seguridad: se trata como ciclo
    const Track* t = p.findTrack(from);
    if (!t) return false;
    for (const Effect& e : t->inserts)
        if (!e.sidechain.empty() && sidechainReaches(p, e.sidechain, target, depth + 1)) return true;
    return false;
}

bool setSidechain(Project& p, const std::string& effectId, const std::string& sourceTrackId) {
    std::string owner;
    Effect* e = findEffect(p, effectId, &owner);
    if (!e || !fxSupportsSidechain(e->type)) return false;
    if (!sourceTrackId.empty()) {
        if (!p.findTrack(sourceTrackId) || sourceTrackId == owner) return false;
        // En una pista: la fuente no puede depender (por su propio sidechain) de esta pista.
        if (p.findTrack(owner) && sidechainReaches(p, sourceTrackId, owner, 0)) return false;
    }
    e->sidechain = sourceTrackId;
    return true;
}

bool setSend(Project& p, const std::string& trackId, const std::string& busId, float levelDb, bool preFader) {
    Track* t = p.findTrack(trackId);
    if (!t || !p.findBus(busId)) return false;
    levelDb = std::clamp(levelDb, kAutoMinDb, kAutoMaxDb);
    for (auto& s : t->sends)
        if (s.busId == busId) {
            s.levelDb = levelDb;
            s.preFader = preFader;
            return true;
        }
    if (int(t->sends.size()) >= kMaxSends) return false;
    t->sends.push_back({busId, levelDb, preFader});
    return true;
}

bool removeSend(Project& p, const std::string& trackId, const std::string& busId) {
    Track* t = p.findTrack(trackId);
    if (!t) return false;
    const size_t before = t->sends.size();
    t->sends.erase(std::remove_if(t->sends.begin(), t->sends.end(), [&](const Send& s) { return s.busId == busId; }),
                   t->sends.end());
    return t->sends.size() != before;
}

bool setTrackOutput(Project& p, const std::string& trackId, const std::string& busId) {
    Track* t = p.findTrack(trackId);
    if (!t || (!busId.empty() && !p.findBus(busId))) return false;
    t->outputBus = busId;
    return true;
}

}  // namespace edit

}  // namespace surge
