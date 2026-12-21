#include "engine/rendering/render_graph.h"

#include <algorithm>
#include <cmath>

namespace surge {

int TrackSlots::slotFor(const std::string& trackId) {
    auto it = map_.find(trackId);
    if (it != map_.end()) return it->second;
    std::vector<bool> used(kMaxTracks, false);
    for (auto& [id, s] : map_) used[size_t(s)] = true;
    for (int s = 0; s < kMaxTracks; ++s)
        if (!used[size_t(s)]) {
            map_[trackId] = s;
            return s;
        }
    return -1;  // sin espacio: la pista no se renderiza
}

void TrackSlots::release(const std::string& trackId) { map_.erase(trackId); }

int TrackSlots::find(const std::string& trackId) const {
    auto it = map_.find(trackId);
    return it == map_.end() ? -1 : it->second;
}

void TrackSlots::sync(const Project& p) {
    for (auto it = map_.begin(); it != map_.end();) {
        if (!p.findTrack(it->first))
            it = map_.erase(it);
        else
            ++it;
    }
}

void panGainsMono(float pan, float& l, float& r) {
    pan = std::clamp(pan, -1.0f, 1.0f);
    const float angle = (pan + 1.0f) * 0.25f * 3.14159265358979f;  // 0..pi/2
    l = std::cos(angle);
    r = std::sin(angle);
}

void panGainsStereo(float pan, float& l, float& r) {
    pan = std::clamp(pan, -1.0f, 1.0f);
    l = pan <= 0.0f ? 1.0f : 1.0f - pan;
    r = pan >= 0.0f ? 1.0f : 1.0f + pan;
}

void computeAutoCrossfades(std::vector<GClip>& clips) {
    for (size_t k = 0; k + 1 < clips.size(); ++k) {
        GClip& a = clips[k];
        GClip& b = clips[k + 1];
        const int64_t aEnd = a.start + a.length, bEnd = b.start + b.length;
        if (b.start >= aEnd || bEnd <= aEnd || b.start <= a.start) continue;  // sin solape parcial
        const int64_t ov = aEnd - b.start;
        a.xfadeOut = std::max(a.xfadeOut, ov);
        b.xfadeIn = std::max(b.xfadeIn, ov);
    }
}

std::unique_ptr<RenderGraph> buildRenderGraph(const Project& project, const MediaPool& pool, TrackSlots& slots) {
    auto g = std::make_unique<RenderGraph>();
    g->sampleRate = project.sampleRate;
    g->masterVolume = dbToLin(project.masterVolumeDb);
    g->contentEnd = project.contentEnd();
    slots.sync(project);

    bool anySolo = std::any_of(project.tracks.begin(), project.tracks.end(), [](const Track& t) { return t.solo; });
    for (const Track& t : project.tracks) {
        int slot = slots.slotFor(t.id);
        if (slot < 0) continue;
        GTrack gt;
        gt.slot = slot;
        gt.volume = dbToLin(t.volumeDb);
        gt.pan = t.pan;
        gt.invert = t.polarityInvert;
        gt.audible = !t.mute && (!anySolo || t.solo);
        gt.volumeAuto = t.volumeAuto;
        for (const Clip& c : t.clips) {
            if (c.muted || c.length <= 0) continue;
            auto m = pool.get(c.mediaId);
            if (!m || !m->buffer || m->buffer->frames == 0) continue;  // medio ausente: silencio
            const AudioBuffer& b = *m->buffer;
            GClip gc;
            gc.srcChannels = std::min(2, b.numChannels());
            gc.src[0] = b.channel(0);
            gc.src[1] = gc.srcChannels > 1 ? b.channel(1) : nullptr;
            gc.srcFrames = b.frames;
            gc.start = c.start;
            gc.length = c.length;
            gc.offset = c.offset;
            gc.gain = dbToLin(c.gainDb);
            gc.fadeIn = std::clamp<int64_t>(c.fadeIn, 0, c.length);
            gc.fadeOut = std::clamp<int64_t>(c.fadeOut, 0, c.length - gc.fadeIn);
            gt.clips.push_back(gc);
            g->keepAlive.push_back(m->buffer);
        }
        std::sort(gt.clips.begin(), gt.clips.end(), [](const GClip& a, const GClip& b) { return a.start < b.start; });
        if (project.autoCrossfades) computeAutoCrossfades(gt.clips);
        g->tracks.push_back(std::move(gt));
    }
    return g;
}

}  // namespace surge
