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

}  // namespace surge
