#include "engine/rendering/renderer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace surge {

Meters::Meters() { resetAll(); }

void Meters::resetAll() {
    for (auto& t : trackPeak) {
        t[0].store(0.0f);
        t[1].store(0.0f);
    }
    for (int c = 0; c < 2; ++c) {
        masterPeak[c].store(0.0f);
        masterSumSq[c].store(0.0f);
    }
    masterSamples.store(0);
    masterClipCount.store(0);
    lufsMomentary.store(-200.0f);
    lufsShortTerm.store(-200.0f);
    lufsIntegrated.store(-200.0f);
    truePeakMaxDb.store(-200.0f);
    samplePeakMaxDb.store(-200.0f);
}

static inline void atomicMax(std::atomic<float>& a, float v) {
    float cur = a.load(std::memory_order_relaxed);
    if (v > cur) a.store(v, std::memory_order_relaxed);
}

Renderer::Renderer()
    : busBuf_(size_t(kMaxBuses) * 2 * kMaxBlock, 0.0f), scBuf_(size_t(kMaxSidechains) * 2 * kMaxBlock, 0.0f) {
    std::memset(mono_, 0, sizeof mono_);
    std::memset(stL_, 0, sizeof stL_);
    std::memset(stR_, 0, sizeof stR_);
    std::memset(preL_, 0, sizeof preL_);
    std::memset(preR_, 0, sizeof preR_);
    std::memset(dryL_, 0, sizeof dryL_);
    std::memset(dryR_, 0, sizeof dryR_);
    reset();
}

void Renderer::reset() {
    for (auto& s : slots_) s.init = s.primed = false;
    masterInit_ = false;
    cold_ = true;
    // Un número que no ha usado ningún otro renderizador: si se calcula dos veces la misma mezcla, la segunda tampoco empieza
    // con las colas de la primera.
    static std::atomic<uint32_t> last{0};
    do epoch_ = last.fetch_add(1, std::memory_order_relaxed) + 1;
    while (epoch_ == 0);
    if (whole_) whole_->reset();
}

void Renderer::setSampleRate(int sr) {
    sampleRate_ = std::max(8000, sr);
    // Constante de tiempo de ~5 ms para el suavizado de ganancias.
    smoothK_ = 1.0f - std::exp(-1.0f / (0.005f * float(std::max(8000, sr))));
    live_.setSampleRate(sampleRate_);
}

void Renderer::render(const RenderGraph& g, int64_t pos, int frames, float* outL, float* outR, Meters* meters,
                      bool timeline) {
    // Al arrancar, los buses y el master con latencia se llenan con lo que precede, como al exportar: si no, al
    // dar al play se perderian los primeros milisegundos (el golpe del primer bombo).
    if (timeline && cold_) {
        cold_ = false;
        const int pre = std::min(g.prerollFrames, kMaxBlock);
        if (pre > 0) renderChunk(g, pos - pre, pre, skipL_, skipR_, nullptr, true);
    }
    int done = 0;
    while (done < frames) {
        int n = std::min(kMaxBlock, frames - done);
        renderChunk(g, pos + done, n, outL + done, outR + done, meters, timeline);
        done += n;
    }
}

// Curva de fundido en S (coseno elevado): sin discontinuidad de pendiente.
static inline float fadeCurve(float x) {
    if (x <= 0.0f) return 0.0f;
    if (x >= 1.0f) return 1.0f;
    return 0.5f - 0.5f * std::cos(x * 3.14159265358979f);
}

// Fundido cruzado de potencia constante: in^2 + out^2 = 1 en todo el solape.
static inline float xfadeCurve(float x) {
    if (x <= 0.0f) return 0.0f;
    if (x >= 1.0f) return 1.0f;
    return std::sin(x * 1.57079632679490f);
}

// Panorama: ganancias objetivo de las ley mono y de balance (con el volumen ya aplicado).
static inline void panTargets(float pan, float v, float* target) {
    float pl, pr, sl, sr;
    panGainsMono(pan, pl, pr);
    panGainsStereo(pan, sl, sr);
    target[0] = pl * v;
    target[1] = pr * v;
    target[2] = sl * v;
    target[3] = sr * v;
}

// Un efecto; con automatizacion, en los tramos de control del propio efecto con el valor de cada tramo (el
// procesador suaviza los cambios en 30 ms, asi que no hay escalones audibles).
void Renderer::processFx(const GFx& f, float* L, float* R, int n, const FxContext& ctx, int64_t autoPos) {
    if (f.autos.empty() || autoPos < 0) {
        f.proc->process(L, R, n, f.params, ctx);
        return;
    }
    for (int off = 0; off < n;) {
        const int m = std::min(f.proc->untilControl(), n - off);
        FxParams local = f.params;
        for (const GFx::Auto& a : f.autos) local[size_t(a.param)] = automationDbAt(a.pts, autoPos + off);
        FxContext c = ctx;
        if (c.scL) {
            c.scL += off;
            c.scR += off;
        }
        f.proc->process(L + off, R + off, m, local, c);
        off += m;
    }
}

void Renderer::runChain(const std::vector<GFx>& fx, float* L, float* R, int n, const FxContext& ctx, int64_t autoPos, int bus) {
    if (fx.empty()) return;
    // Activar o puentear un efecto funde en 10 ms (sin clics).
    const float step = 1.0f / (0.010f * float(sampleRate_));
    for (const GFx& f : fx) {
        FxProcessor& p = *f.proc;
        const float target = f.enabled ? 1.0f : 0.0f;
        FxContext fctx = ctx;
        const size_t at = size_t(&f - fx.data());
        if (bus >= 0 && at < size_t(kMaxInserts) && !taps_.empty()) {
            std::memcpy(tap(bus, at, 0), L, sizeof(float) * size_t(n));
            std::memcpy(tap(bus, at, 1), R, sizeof(float) * size_t(n));
        }
        if (f.sidechain >= 0 && f.sidechain < kMaxSidechains) {
            fctx.scL = scL(f.sidechain);
            fctx.scR = scR(f.sidechain);
        } else if (bus >= 0 && at < size_t(kMaxInserts) && whole_) {
            fctx.scL = whole_->tap(bus, at, 0);
            fctx.scR = whole_->tap(bus, at, 1);
        }
        if (p.epoch != epoch_) {
            p.reset();
            p.epoch = epoch_;
            p.bypassMix = target;
        }
        if (p.latency() > 0) {
            // Con latencia: se procesa siempre (la compensacion cuenta con ella) y el puenteo
            // mezcla con la entrada retrasada lo mismo.
            processFx(f, L, R, n, fctx, autoPos);
            if (p.bypassMix >= 1.0f && target == 1.0f) continue;
            p.delayedInput(dryL_, dryR_, n);
            float m = p.bypassMix;
            for (int i = 0; i < n; ++i) {
                m = target > m ? std::min(1.0f, m + step) : std::max(0.0f, m - step);
                L[i] = dryL_[i] + (L[i] - dryL_[i]) * m;
                R[i] = dryR_[i] + (R[i] - dryR_[i]) * m;
            }
            p.bypassMix = m;
            continue;
        }
        if (p.bypassMix <= 0.0f && target == 0.0f) continue;
        if (p.bypassMix >= 1.0f && target == 1.0f) {
            processFx(f, L, R, n, fctx, autoPos);
            continue;
        }
        if (p.bypassMix <= 0.0f) p.reset();  // se activa: sin colas antiguas
        std::memcpy(dryL_, L, sizeof(float) * size_t(n));
        std::memcpy(dryR_, R, sizeof(float) * size_t(n));
        processFx(f, L, R, n, fctx, autoPos);
        float m = p.bypassMix;
        for (int i = 0; i < n; ++i) {
            m = target > m ? std::min(1.0f, m + step) : std::max(0.0f, m - step);
            L[i] = dryL_[i] + (L[i] - dryL_[i]) * m;
            R[i] = dryR_[i] + (R[i] - dryR_[i]) * m;
        }
        p.bypassMix = m;
    }
    // Un NaN o infinito no puede quedarse circulando en una realimentacion.
    bool bad = false;
    for (int i = 0; i < n; ++i)
        if (!std::isfinite(L[i]) || !std::isfinite(R[i])) {
            bad = true;
            break;
        }
    if (bad) {
        for (const GFx& f : fx) f.proc->reset();
        std::fill(L, L + n, 0.0f);
        std::fill(R, R + n, 0.0f);
    }
}

static inline void smoothTo(float& c, float target, float k) {
    const float d = target - c;
    c = std::fabs(d) < 1e-6f ? target : c + d * k;
}

void Renderer::renderTrackFx(const RenderGraph& g, const GTrack& t, int64_t pos, int n, bool anyMono, bool anyStereo,
                             bool automated, float* dstL, float* dstR, Meters* meters) {
    SlotState& st = slots_[t.slot];
    const float k = smoothK_;
    // Suma estereo antes del fader: las fuentes mono entran por los dos canales.
    for (int i = 0; i < n; ++i) {
        float l = 0.0f, r = 0.0f;
        if (anyMono) l = r = mono_[i];
        if (anyStereo) {
            l += stL_[i];
            r += stR_[i];
        }
        preL_[i] = l;
        preR_[i] = r;
    }
    // Polaridad a la entrada de la cadena.
    const float polT = t.invert ? -1.0f : 1.0f;
    if (st.pol != polT || polT < 0.0f)
        for (int i = 0; i < n; ++i) {
            smoothTo(st.pol, polT, k);
            preL_[i] *= st.pol;
            preR_[i] *= st.pol;
        }
    runChain(t.fx, preL_, preR_, n, FxContext{g.bpm}, pos + t.readAhead);
    // Fuente de sidechain: su senal tras los efectos y antes del fader (aunque este silenciada).
    if (t.scOut >= 0 && t.scOut < kMaxSidechains) {
        std::memcpy(scL(t.scOut), preL_, sizeof(float) * size_t(n));
        std::memcpy(scR(t.scOut), preR_, sizeof(float) * size_t(n));
    }

    // Fader y panorama (ley mono si todas las fuentes son mono; si no, balance).
    float target[4];
    const float v = t.audible ? t.volume : 0.0f;
    const bool panAuto = !t.panAuto.empty();
    panTargets(t.pan, v, target);
    const int base = t.monoSource ? 0 : 2;
    const float audT = t.audible ? 1.0f : 0.0f;
    float peakL = 0.0f, peakR = 0.0f;
    for (int i = 0; i < n; ++i) {
        if (panAuto && (i & 31) == 0) panTargets(automationDbAt(t.panAuto, pos + i), v, target);
        for (int j = 0; j < 4; ++j) smoothTo(st.c[j], target[j], k);
        smoothTo(st.aud, audT, k);
        mono_[i] = st.aud;  // reutilizado: mute/solo por muestra para los envios previos al fader
        const float a = automated ? autoGain_[i] : 1.0f;
        const float l = preL_[i] * st.c[base] * a, r = preR_[i] * st.c[base + 1] * a;
        dryL_[i] = l;
        dryR_[i] = r;
        dstL[i] += l;
        dstR[i] += r;
        peakL = std::max(peakL, std::fabs(l));
        peakR = std::max(peakR, std::fabs(r));
    }
    if (meters) {
        atomicMax(meters->trackPeak[t.slot][0], peakL);
        atomicMax(meters->trackPeak[t.slot][1], peakR);
    }
    // Envios.
    for (size_t si = 0; si < t.sends.size() && si < size_t(kMaxSends); ++si) {
        const GSend& sd = t.sends[si];
        float& gs = st.send[si];
        float* bl = busL(sd.bus);
        float* br = busR(sd.bus);
        if (sd.preFader) {
            for (int i = 0; i < n; ++i) {
                smoothTo(gs, sd.gain, k);
                bl[i] += preL_[i] * gs * mono_[i];
                br[i] += preR_[i] * gs * mono_[i];
            }
        } else {
            for (int i = 0; i < n; ++i) {
                smoothTo(gs, sd.gain, k);
                bl[i] += dryL_[i] * gs;
                br[i] += dryR_[i] * gs;
            }
        }
    }
}

void Renderer::accumulateClips(const GTrack& t, int64_t rpos, int n, bool& anyMono, bool& anyStereo) {
    const int64_t rEnd = rpos + n;
    for (const GClip& c : t.clips) {
        if (c.start >= rEnd) break;
        const int64_t cEnd = c.start + c.length;
        if (cEnd <= rpos) continue;
        if (!anyMono && c.srcChannels == 1) {
            std::fill(mono_, mono_ + n, 0.0f);
            anyMono = true;
        }
        if (!anyStereo && c.srcChannels == 2) {
            std::fill(stL_, stL_ + n, 0.0f);
            std::fill(stR_, stR_ + n, 0.0f);
            anyStereo = true;
        }
        const int64_t i0 = std::max(rpos, c.start) - rpos;
        const int64_t i1 = std::min(rEnd, cEnd) - rpos;
        const bool fades = c.fadeIn > 0 || c.fadeOut > 0 || c.xfadeIn > 0 || c.xfadeOut > 0;
        for (int64_t i = i0; i < i1; ++i) {
            const int64_t rel = rpos + i - c.start;
            const int64_t si = c.offset + rel;
            if (si < 0 || si >= c.srcFrames) continue;
            float env = c.gain;
            if (fades) {
                if (rel < c.fadeIn) env *= fadeCurve(float(rel) / float(c.fadeIn));
                const int64_t fromEnd = c.length - rel;
                if (fromEnd <= c.fadeOut) env *= fadeCurve(float(fromEnd) / float(c.fadeOut));
                if (rel < c.xfadeIn) env *= xfadeCurve((float(rel) + 0.5f) / float(c.xfadeIn));
                if (fromEnd <= c.xfadeOut) env *= xfadeCurve((float(fromEnd) - 0.5f) / float(c.xfadeOut));
            }
            if (c.srcChannels == 1) {
                mono_[i] += c.src[0][si] * env;
            } else {
                stL_[i] += c.src[0][si] * env;
                stR_[i] += c.src[1][si] * env;
            }
        }
    }
}

void Renderer::primeTrack(const GTrack& t, int64_t from, int64_t len, const FxContext& ctx) {
    for (int64_t q = 0; q < len;) {
        const int m = int(std::min<int64_t>(kMaxBlock, len - q));
        bool aM = false, aS = false;
        accumulateClips(t, from + q, m, aM, aS);
        const float pol = t.invert ? -1.0f : 1.0f;
        for (int i = 0; i < m; ++i) {
            float l = 0.0f, r = 0.0f;
            if (aM) l = r = mono_[i];
            if (aS) {
                l += stL_[i];
                r += stR_[i];
            }
            preL_[i] = l * pol;
            preR_[i] = r * pol;
        }
        runChain(t.fx, preL_, preR_, m, ctx, from + q);
        q += m;
    }
}

void Renderer::renderChunk(const RenderGraph& g, int64_t pos, int n, float* outL, float* outR, Meters* meters,
                           bool timeline) {
    std::fill(outL, outL + n, 0.0f);
    std::fill(outR, outR + n, 0.0f);
    if (!g.whole) {
        whole_.reset();
    } else {
        if (!whole_) {
            whole_ = std::make_unique<Renderer>();
            whole_->setSampleRate(sampleRate_);
            whole_->taps_.assign(size_t(kMaxBuses) * kMaxInserts * 2 * kMaxBlock, 0.0f);
        }
        whole_->renderChunk(*g.whole, pos, n, whole_->skipL_, whole_->skipR_, nullptr, timeline);
    }
    const float k = smoothK_;
    const int numBuses = std::min<int>(int(g.buses.size()), kMaxBuses);
    for (int b = 0; b < numBuses; ++b) {
        std::fill(busL(b), busL(b) + n, 0.0f);
        std::fill(busR(b), busR(b) + n, 0.0f);
    }
    for (const GTrack& t : g.tracks)
        if (t.scOut >= 0 && t.scOut < kMaxSidechains) {
            std::fill(scL(t.scOut), scL(t.scOut) + n, 0.0f);
            std::fill(scR(t.scOut), scR(t.scOut) + n, 0.0f);
        }

    for (const GTrack& t : g.tracks) {
        // Parado: solo las pistas de instrumento que estan sonando.
        if (!timeline && (!t.inst || !t.inst->active())) continue;
        SlotState& st = slots_[t.slot];
        float* dstL = (t.outBus >= 0 && t.outBus < numBuses) ? busL(t.outBus) : outL;
        float* dstR = (t.outBus >= 0 && t.outBus < numBuses) ? busR(t.outBus) : outR;
        float target[4];
        const bool fxPath = !t.fx.empty() || !t.sends.empty() || t.scOut >= 0;
        // En la ruta con efectos la polaridad se aplica a la entrada de la cadena.
        const float v = t.audible ? t.volume * ((t.invert && !fxPath) ? -1.0f : 1.0f) : 0.0f;
        const bool panAuto = !t.panAuto.empty();
        panTargets(panAuto ? automationDbAt(t.panAuto, pos) : t.pan, v, target);
        if (!st.init) {
            for (int i = 0; i < 4; ++i) st.c[i] = target[i];
            st.pol = t.invert ? -1.0f : 1.0f;
            st.aud = t.audible ? 1.0f : 0.0f;
            for (size_t si = 0; si < t.sends.size() && si < size_t(kMaxSends); ++si) st.send[si] = t.sends[si].gain;
            st.init = true;
        }

        // Tras un salto, una cadena con latencia se ceba con la entrada que le precede.
        const int64_t rpos = pos + t.readAhead;
        if (!st.primed) {
            st.primed = true;
            if (t.chainLatency > 0 && !t.fx.empty()) primeTrack(t, rpos - t.chainLatency, t.chainLatency, FxContext{g.bpm});
        }
        // Acumular clips en los buses internos de la pista (leidos por delante si hay latencia).
        bool anyMono = false, anyStereo = false;
        if (timeline) accumulateClips(t, rpos, n, anyMono, anyStereo);
        if (t.inst) {
            if (t.inst->epoch != epoch_) {
                t.inst->resetTimeline();
                t.inst->epoch = epoch_;
            }
            std::fill(stL_, stL_ + n, 0.0f);
            std::fill(stR_, stR_ + n, 0.0f);
            anyStereo = true;
            t.inst->render(t.notes.data(), t.notes.size(), rpos, n, timeline, t.instParams, t.sample, stL_, stR_);
        }

        if (!anyMono && !anyStereo && t.fx.empty()) {
            // Nada suena en este bloque (y no hay colas de efectos): las ganancias saltan al objetivo.
            for (int i = 0; i < 4; ++i) st.c[i] = target[i];
            st.pol = t.invert ? -1.0f : 1.0f;
            st.aud = t.audible ? 1.0f : 0.0f;
            for (size_t si = 0; si < t.sends.size() && si < size_t(kMaxSends); ++si) st.send[si] = t.sends[si].gain;
            continue;
        }
        // Automatizacion de volumen: ganancia por muestra (sin reservar memoria).
        const bool automated = !t.volumeAuto.empty();
        if (automated) {
            const auto& pts = t.volumeAuto;
            size_t seg = size_t(std::upper_bound(pts.begin(), pts.end(), pos,
                                                 [](int64_t v, const AutoPoint& a) { return v < a.pos; }) -
                                pts.begin());
            for (int i = 0; i < n; ++i) {
                const int64_t p = pos + i;
                while (seg < pts.size() && pts[seg].pos <= p) ++seg;
                float db;
                if (seg == 0)
                    db = pts.front().db;
                else if (seg >= pts.size())
                    db = pts.back().db;
                else {
                    const AutoPoint& a = pts[seg - 1];
                    const AutoPoint& b = pts[seg];
                    db = a.db + (b.db - a.db) * float(double(p - a.pos) / double(b.pos - a.pos));
                }
                autoGain_[i] = automationGain(db);
            }
        }
        if (fxPath) {
            renderTrackFx(g, t, pos, n, anyMono, anyStereo, automated, dstL, dstR, meters);
            continue;
        }
        float peakL = 0.0f, peakR = 0.0f;
        for (int i = 0; i < n; ++i) {
            if (panAuto && (i & 31) == 0) panTargets(automationDbAt(t.panAuto, pos + i), v, target);
            for (int j = 0; j < 4; ++j) {
                float d = target[j] - st.c[j];
                st.c[j] = std::fabs(d) < 1e-6f ? target[j] : st.c[j] + d * k;
            }
            float l = 0.0f, r = 0.0f;
            if (anyMono) {
                l += mono_[i] * st.c[0];
                r += mono_[i] * st.c[1];
            }
            if (anyStereo) {
                l += stL_[i] * st.c[2];
                r += stR_[i] * st.c[3];
            }
            if (automated) {
                l *= autoGain_[i];
                r *= autoGain_[i];
            }
            dstL[i] += l;
            dstR[i] += r;
            peakL = std::max(peakL, std::fabs(l));
            peakR = std::max(peakR, std::fabs(r));
        }
        if (meters) {
            atomicMax(meters->trackPeak[t.slot][0], peakL);
            atomicMax(meters->trackPeak[t.slot][1], peakR);
        }
    }

    // Buses: inserciones, fader y panorama (balance), y suma al master o al bus de salida. Primero los
    // que salen a otro bus (busOrder), para que ese bus ya tenga su suma completa.
    const FxContext ctx{g.bpm};
    for (int oi = 0; oi < numBuses; ++oi) {
        const int b = oi < int(g.busOrder.size()) ? g.busOrder[size_t(oi)] : oi;
        if (b < 0 || b >= numBuses) continue;
        const GBus& gb = g.buses[size_t(b)];
        const bool toBus = gb.outBus >= 0 && gb.outBus < numBuses && gb.outBus != b;
        float* oL = toBus ? busL(gb.outBus) : outL;
        float* oR = toBus ? busR(gb.outBus) : outR;
        if (gb.slot < 0 || gb.slot >= kMaxTracks) continue;
        float* bl = busL(b);
        float* br = busR(b);
        runChain(gb.fx, bl, br, n, ctx, -1, b);
        SlotState& st = slots_[gb.slot];
        float sl, sr;
        panGainsStereo(gb.pan, sl, sr);
        const float v = gb.audible ? gb.volume : 0.0f;
        if (!st.init) {
            st.c[2] = sl * v;
            st.c[3] = sr * v;
            st.init = true;
        }
        float peakL = 0.0f, peakR = 0.0f;
        for (int i = 0; i < n; ++i) {
            smoothTo(st.c[2], sl * v, k);
            smoothTo(st.c[3], sr * v, k);
            const float l = bl[i] * st.c[2], r = br[i] * st.c[3];
            oL[i] += l;
            oR[i] += r;
            peakL = std::max(peakL, std::fabs(l));
            peakR = std::max(peakR, std::fabs(r));
        }
        if (meters) {
            atomicMax(meters->trackPeak[gb.slot][0], peakL);
            atomicMax(meters->trackPeak[gb.slot][1], peakR);
        }
    }

    // Inserciones del master (antes de su fader).
    runChain(g.masterFx, outL, outR, n, ctx);

    // Bus master.
    if (!masterInit_) {
        master_ = g.masterVolume;
        masterInit_ = true;
    }
    float mpL = 0.0f, mpR = 0.0f, ssL = 0.0f, ssR = 0.0f;
    int clips = 0;
    for (int i = 0; i < n; ++i) {
        float d = g.masterVolume - master_;
        master_ = std::fabs(d) < 1e-6f ? g.masterVolume : master_ + d * k;
        float l = outL[i] * master_, r = outR[i] * master_;
        // Proteccion: un NaN o infinito nunca llega a la salida.
        if (!std::isfinite(l)) l = 0.0f;
        if (!std::isfinite(r)) r = 0.0f;
        outL[i] = l;
        outR[i] = r;
        float al = std::fabs(l), ar = std::fabs(r);
        mpL = std::max(mpL, al);
        mpR = std::max(mpR, ar);
        ssL += l * l;
        ssR += r * r;
        if (al > 1.0f || ar > 1.0f) ++clips;
    }
    if (meters) {
        atomicMax(meters->masterPeak[0], mpL);
        atomicMax(meters->masterPeak[1], mpR);
        meters->masterSumSq[0].store(meters->masterSumSq[0].load(std::memory_order_relaxed) + ssL,
                                     std::memory_order_relaxed);
        meters->masterSumSq[1].store(meters->masterSumSq[1].load(std::memory_order_relaxed) + ssR,
                                     std::memory_order_relaxed);
        meters->masterSamples.fetch_add(n, std::memory_order_relaxed);
        if (clips) meters->masterClipCount.fetch_add(clips, std::memory_order_relaxed);
        if (meters->loudnessReset.exchange(false, std::memory_order_relaxed)) live_.resetIntegrated();
        live_.process(outL, outR, n);
        constexpr auto rl = std::memory_order_relaxed;
        meters->lufsMomentary.store(float(live_.momentary()), rl);
        meters->lufsShortTerm.store(float(live_.shortTerm()), rl);
        meters->lufsIntegrated.store(float(live_.integrated()), rl);
        meters->truePeakMaxDb.store(float(live_.truePeakDb()), rl);
        meters->samplePeakMaxDb.store(float(live_.samplePeakDb()), rl);
    }
}

}  // namespace surge
