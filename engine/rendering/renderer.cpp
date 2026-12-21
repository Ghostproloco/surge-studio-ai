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
}

static inline void atomicMax(std::atomic<float>& a, float v) {
    float cur = a.load(std::memory_order_relaxed);
    if (v > cur) a.store(v, std::memory_order_relaxed);
}

Renderer::Renderer() {
    std::memset(mono_, 0, sizeof mono_);
    std::memset(stL_, 0, sizeof stL_);
    std::memset(stR_, 0, sizeof stR_);
}

void Renderer::reset() {
    for (auto& s : slots_) s.init = false;
    masterInit_ = false;
}

void Renderer::setSampleRate(int sr) {
    // Constante de tiempo de ~5 ms para el suavizado de ganancias.
    smoothK_ = 1.0f - std::exp(-1.0f / (0.005f * float(std::max(8000, sr))));
}

void Renderer::render(const RenderGraph& g, int64_t pos, int frames, float* outL, float* outR, Meters* meters) {
    int done = 0;
    while (done < frames) {
        int n = std::min(kMaxBlock, frames - done);
        renderChunk(g, pos + done, n, outL + done, outR + done, meters);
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

void Renderer::renderChunk(const RenderGraph& g, int64_t pos, int n, float* outL, float* outR, Meters* meters) {
    std::fill(outL, outL + n, 0.0f);
    std::fill(outR, outR + n, 0.0f);
    const int64_t blockEnd = pos + n;
    const float k = smoothK_;

    for (const GTrack& t : g.tracks) {
        SlotState& st = slots_[t.slot];
        float target[4];
        float pl, pr, sl, sr;
        panGainsMono(t.pan, pl, pr);
        panGainsStereo(t.pan, sl, sr);
        const float v = t.audible ? t.volume * (t.invert ? -1.0f : 1.0f) : 0.0f;
        target[0] = pl * v;
        target[1] = pr * v;
        target[2] = sl * v;
        target[3] = sr * v;
        if (!st.init) {
            for (int i = 0; i < 4; ++i) st.c[i] = target[i];
            st.init = true;
        }

        // Acumular clips en los buses internos de la pista.
        bool anyMono = false, anyStereo = false;
        for (const GClip& c : t.clips) {
            if (c.start >= blockEnd) break;
            const int64_t cEnd = c.start + c.length;
            if (cEnd <= pos) continue;
            if (!anyMono && c.srcChannels == 1) {
                std::fill(mono_, mono_ + n, 0.0f);
                anyMono = true;
            }
            if (!anyStereo && c.srcChannels == 2) {
                std::fill(stL_, stL_ + n, 0.0f);
                std::fill(stR_, stR_ + n, 0.0f);
                anyStereo = true;
            }
            const int64_t i0 = std::max(pos, c.start) - pos;
            const int64_t i1 = std::min(blockEnd, cEnd) - pos;
            const bool fades = c.fadeIn > 0 || c.fadeOut > 0 || c.xfadeIn > 0 || c.xfadeOut > 0;
            for (int64_t i = i0; i < i1; ++i) {
                const int64_t rel = pos + i - c.start;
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

        if (!anyMono && !anyStereo) {
            // Nada suena en este bloque: las ganancias pueden saltar al objetivo.
            for (int i = 0; i < 4; ++i) st.c[i] = target[i];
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
        float peakL = 0.0f, peakR = 0.0f;
        for (int i = 0; i < n; ++i) {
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
            outL[i] += l;
            outR[i] += r;
            peakL = std::max(peakL, std::fabs(l));
            peakR = std::max(peakR, std::fabs(r));
        }
        if (meters) {
            atomicMax(meters->trackPeak[t.slot][0], peakL);
            atomicMax(meters->trackPeak[t.slot][1], peakR);
        }
    }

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
    }
}

}  // namespace surge
