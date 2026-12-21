#include "engine/rendering/render_graph.h"

#include <algorithm>
#include <cmath>

#include "engine/timeline/midi_edit.h"
#include "services/plugins/plugin_fx.h"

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
        if (!p.findTrack(it->first) && !p.findBus(it->first))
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

std::shared_ptr<FxProcessor> FxRegistry::get(const std::string& id, FxType type, int sr) {
    auto it = map_.find(id);
    if (it != map_.end() && it->second && it->second->type() == type && it->second->sampleRate() == sr)
        return it->second;
    std::shared_ptr<FxProcessor> p = createFxProcessor(type, sr);
    map_[id] = p;
    return p;
}

namespace {
// Cola (segundos) de un efecto activo. Un plugin declara la suya (infinita: 30 s).
double effectTail(const Effect& e, FxProcessor* proc) {
    if (e.type != FxType::Plugin) return 0.0;
    PluginFx* pf = asPluginFx(proc);
    if (!pf || !pf->plugin()) return 0.0;
    const int64_t t = pf->plugin()->tailSamples();
    return t < 0 ? 30.0 : std::min(30.0, double(t) / double(std::max(1, proc->sampleRate())));
}
}  // namespace

std::shared_ptr<FxProcessor> FxRegistry::get(const std::string& key, const Effect& e, int sr) {
    if (e.type != FxType::Plugin) return get(key, e.type, sr);
    auto it = map_.find(key);
    if (it != map_.end() && it->second && it->second->sampleRate() == sr) {
        if (PluginFx* pf = asPluginFx(it->second.get()); pf && pf->sameIdentity(e.plugin)) {
            pf->syncState(e.plugin.state);
            return it->second;
        }
    }
    std::shared_ptr<FxProcessor> p = std::make_shared<PluginFx>(e.plugin, sr);
    map_[key] = p;
    return p;
}

void FxRegistry::retainOnly(const std::vector<std::string>& ids) {
    for (auto it = map_.begin(); it != map_.end();) {
        if (std::find(ids.begin(), ids.end(), it->first) == ids.end())
            it = map_.erase(it);
        else
            ++it;
    }
}

FxProcessor* FxRegistry::find(const std::string& id) const {
    auto it = map_.find(id);
    return it == map_.end() ? nullptr : it->second.get();
}

std::shared_ptr<InstrumentProcessor> InstrumentRegistry::get(const std::string& id, InstrumentType type, int sr) {
    auto it = map_.find(id);
    if (it != map_.end() && it->second && it->second->type() == type && it->second->sampleRate() == sr)
        return it->second;
    auto p = std::make_shared<InstrumentProcessor>(type, sr);
    map_[id] = p;
    return p;
}

void InstrumentRegistry::retainOnly(const std::vector<std::string>& ids) {
    for (auto it = map_.begin(); it != map_.end();) {
        if (std::find(ids.begin(), ids.end(), it->first) == ids.end())
            it = map_.erase(it);
        else
            ++it;
    }
}

InstrumentProcessor* InstrumentRegistry::find(const std::string& id) const {
    auto it = map_.find(id);
    return it == map_.end() ? nullptr : it->second.get();
}

std::unique_ptr<RenderGraph> buildRenderGraph(const Project& project, const MediaPool& pool, TrackSlots& slots,
                                              FxRegistry* fxReg, InstrumentRegistry* instReg) {
    auto g = std::make_unique<RenderGraph>();
    g->sampleRate = project.sampleRate;
    g->bpm = project.bpm;
    g->masterVolume = dbToLin(project.masterVolumeDb);
    g->contentEnd = project.contentEnd();
    slots.sync(project);

    FxRegistry local;
    FxRegistry& reg = fxReg ? *fxReg : local;
    InstrumentRegistry localInst;
    InstrumentRegistry& ireg = instReg ? *instReg : localInst;
    std::vector<std::string> usedInst;
    std::vector<std::string> usedFx;
    // Convierte una cadena del proyecto; devuelve la cola (segundos) de sus efectos activos.
    auto chain = [&](const std::vector<Effect>& src, std::vector<GFx>& dst) {
        double tail = 0.0;
        for (const Effect& e : src) {
            if (int(dst.size()) >= kMaxInserts) break;
            // Un id repetido (no deberia ocurrir) no comparte procesador.
            std::string key = e.id;
            while (std::find(usedFx.begin(), usedFx.end(), key) != usedFx.end()) key += "#";
            usedFx.push_back(key);
            auto proc = reg.get(key, e, project.sampleRate);
            if (!proc) continue;
            GFx f;
            f.proc = proc.get();
            f.enabled = e.enabled;
            for (int i = 0; i < kFxMaxParams; ++i) f.params[size_t(i)] = fxClampParam(e.type, i, e.params[size_t(i)]);
            dst.push_back(f);
            g->keepAliveFx.push_back(std::move(proc));
            if (e.enabled) tail += e.type == FxType::Plugin ? effectTail(e, f.proc) : fxTailSeconds(e.type, f.params, project.bpm);
        }
        return tail;
    };
    auto chainLatency = [&](const std::vector<Effect>& src) {
        int lat = 0, count = 0;
        for (const Effect& e : src) {
            if (count++ >= kMaxInserts) break;
            // Activo o no: siempre se procesa. La de un plugin la dice el propio plugin.
            lat += e.type == FxType::Plugin ? reg.get(e.id, e, project.sampleRate)->latency()
                                            : fxLatency(e.type, project.sampleRate);
        }
        return lat;
    };
    const int masterLat = chainLatency(project.masterInserts);
    std::vector<int> busLat;
    for (size_t bi = 0; bi < project.buses.size() && int(bi) < kMaxBuses; ++bi)
        busLat.push_back(chainLatency(project.buses[bi].inserts));
    {
        int maxBus = 0;
        for (int l : busLat) maxBus = std::max(maxBus, l);
        g->prerollFrames = masterLat + maxBus;
    }
    double busTail = 0.0, trackTail = 0.0;
    for (size_t bi = 0; bi < project.buses.size() && int(bi) < kMaxBuses; ++bi) {
        const Bus& b = project.buses[bi];
        GBus gb;
        gb.slot = slots.slotFor(b.id);
        gb.volume = dbToLin(b.volumeDb);
        gb.pan = b.pan;
        gb.audible = !b.mute;
        busTail = std::max(busTail, chain(b.inserts, gb.fx));
        g->buses.push_back(std::move(gb));
    }
    auto busIdx = [&](const std::string& id) {
        const int i = project.busIndex(id);
        return (i >= 0 && i < int(g->buses.size()) && g->buses[size_t(i)].slot >= 0) ? i : -1;
    };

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
        gt.outBus = t.outputBus.empty() ? -1 : busIdx(t.outputBus);
        for (const Send& sd : t.sends) {
            const int bi = busIdx(sd.busId);
            if (bi < 0 || int(gt.sends.size()) >= kMaxSends) continue;
            gt.sends.push_back({bi, sd.levelDb <= kAutoMinDb ? 0.0f : dbToLin(sd.levelDb), sd.preFader});
        }
        trackTail = std::max(trackTail, chain(t.inserts, gt.fx));
        gt.chainLatency = chainLatency(t.inserts);
        gt.readAhead = gt.chainLatency + (gt.outBus >= 0 ? busLat[size_t(gt.outBus)] : 0) + masterLat;
        if (t.isInstrument()) {
            auto proc = ireg.get(t.id, t.instrument.type, project.sampleRate);
            usedInst.push_back(t.id);
            gt.inst = proc.get();
            for (int i = 0; i < kInstMaxParams; ++i)
                gt.instParams[size_t(i)] = instrumentClampParam(t.instrument.type, i, t.instrument.params[size_t(i)]);
            gt.monoSource = false;
            double tail = instrumentTailSeconds(t.instrument.type, gt.instParams);
            if (t.instrument.type == InstrumentType::Sampler && !t.instrument.sampleMediaId.empty()) {
                auto m = pool.get(t.instrument.sampleMediaId);
                if (m && m->buffer && m->buffer->frames > 1) {
                    const AudioBuffer& b = *m->buffer;
                    gt.sample.channels = std::min(2, b.numChannels());
                    gt.sample.ch[0] = b.channel(0);
                    gt.sample.ch[1] = gt.sample.channels > 1 ? b.channel(1) : nullptr;
                    gt.sample.frames = b.frames;
                    g->keepAlive.push_back(m->buffer);
                    // Sonar entera: la cola puede durar toda la muestra (a la altura mas grave posible).
                    if (gt.instParams[size_t(instp::SaOneShot)] >= 0.5f)
                        tail += std::min(30.0, double(b.frames) / project.sampleRate * 4.0);
                }
            }
            trackTail = std::max(trackTail, tail);
            for (const Clip& c : t.clips) {
                if (c.muted || !c.midi || c.length <= 0) continue;
                const float cg = dbToLin(c.gainDb);
                for (const auto& n : midi::audibleNotes(c)) {
                    InstNote in;
                    in.start = n.start;
                    in.end = n.end;
                    in.pitch = uint8_t(std::clamp(n.pitch, 0, 127));
                    in.velocity = std::clamp(float(n.velocity) / 127.0f * cg, 0.0f, 1.0f);
                    gt.notes.push_back(in);
                }
            }
            std::stable_sort(gt.notes.begin(), gt.notes.end(),
                             [](const InstNote& a, const InstNote& b) { return a.start < b.start; });
            g->keepAliveInst.push_back(std::move(proc));
            g->tracks.push_back(std::move(gt));
            continue;
        }
        for (const Clip& c : t.clips) {
            if (c.muted || c.length <= 0) continue;
            auto m = pool.get(c.mediaId);
            if (!m || !m->buffer || m->buffer->frames == 0) continue;  // medio ausente: silencio
            const AudioBuffer& b = *m->buffer;
            GClip gc;
            gc.srcChannels = std::min(2, b.numChannels());
            if (gc.srcChannels == 2) gt.monoSource = false;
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
    // Buses sin slot (mas de kMaxTracks entre pistas y buses): no suenan.
    for (auto& gb : g->buses)
        if (gb.slot < 0) gb.audible = false;
    const double masterTail = chain(project.masterInserts, g->masterFx);
    g->tailFrames = int64_t(std::min(60.0, trackTail + busTail + masterTail) * project.sampleRate);
    if (fxReg) fxReg->retainOnly(usedFx);
    if (instReg) instReg->retainOnly(usedInst);
    return g;
}

}  // namespace surge
