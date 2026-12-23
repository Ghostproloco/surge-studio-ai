#include "services/export/ready.h"

#include <algorithm>

#include "services/restore/clip_restore.h"
#include "services/tune/clip_tune.h"

namespace surge {

Unready unready(const Project& p, const MediaPool& pool, int64_t start, int64_t end) {
    Unready r;
    const auto add = [](std::vector<std::string>& to, const std::string& name) {
        if (std::find(to.begin(), to.end(), name) == to.end()) to.push_back(name);
    };
    // 'from': el audio del que sale, si es uno calculado (estirado, afinado, restaurado).
    const auto look = [&](const std::string& id, const std::string& from, const std::string& name) {
        if (id.empty()) return;
        const auto m = pool.get(id);
        if (m && m->buffer) return;
        const auto source = from.empty() ? nullptr : pool.get(from);
        const bool lost = from.empty() ? !m || m->missing : !source || (source->missing && !source->buffer);
        add(lost ? r.gone : r.coming, name);
    };
    const bool solo = std::any_of(p.tracks.begin(), p.tracks.end(), [](const Track& t) { return t.solo; });
    for (const Track& t : p.tracks) {
        if (t.mute || (solo && !t.solo)) continue;
        bool sounds = false;
        for (const Clip& c : t.clips) {
            if (c.muted || c.start >= end || c.end() <= start) continue;
            sounds = true;
            if (c.midi) continue;
            const std::string from = !c.stretch.empty() ? c.stretch.sourceMediaId : !c.tune.empty() ? c.tune.sourceMediaId : c.restore.sourceMediaId;
            look(c.mediaId, from, c.name);
            // Y lo que se esta calculando para el, aunque de momento suene como antes.
            if (!c.stretch.empty()) look(c.stretch.stretchedMediaId, c.stretch.sourceMediaId, c.name);
            if (!c.tune.empty()) look(tune::tuneMediaId(c.tune), c.tune.sourceMediaId, c.name);
            if (!c.restore.empty()) look(restore::restoreMediaId(c.restore), c.restore.sourceMediaId, c.name);
        }
        if (sounds && t.isInstrument() && t.instrument.type == InstrumentType::Sampler) look(t.instrument.sampleMediaId, "", t.name);
    }
    return r;
}

Project withoutMaster(Project p) {
    p.masterInserts.clear();
    p.masterVolumeDb = 0;
    p.mastering = {};
    return p;
}

Project onlyTrack(Project p, const std::string& trackId, const std::string& clipId) {
    std::vector<std::string> keep{trackId};
    const auto need = [&](const std::vector<Effect>& fx) {
        for (const Effect& e : fx)
            if (!e.sidechain.empty() && std::find(keep.begin(), keep.end(), e.sidechain) == keep.end()) keep.push_back(e.sidechain);
    };
    need(p.masterInserts);
    for (const Bus& b : p.buses) need(b.inserts);
    for (size_t i = 0; i < keep.size(); ++i)
        if (const Track* const t = p.findTrack(keep[i])) need(std::vector<Effect>(t->inserts));
    std::erase_if(p.tracks, [&](const Track& t) { return std::find(keep.begin(), keep.end(), t.id) == keep.end(); });
    for (Track& t : p.tracks) {
        t.solo = false;
        t.mute = t.id != trackId;
        if (clipId.empty() || t.mute) continue;
        std::erase_if(t.clips, [&](const Clip& c) { return c.id != clipId; });
        for (Clip& c : t.clips) c.muted = false;
    }
    return p;
}

bool busesReact(const Project& p) {
    const auto reacts = [](const Effect& e) {
        return e.enabled && (e.type == FxType::Compressor || e.type == FxType::Gate || e.type == FxType::DeEsser || e.type == FxType::Saturation || e.type == FxType::Limiter);
    };
    return std::any_of(p.buses.begin(), p.buses.end(), [&](const Bus& b) { return std::any_of(b.inserts.begin(), b.inserts.end(), reacts); });
}

}  // namespace surge
