#include "services/restore/clip_restore.h"

#include <algorithm>
#include <cstdio>
#include <vector>

#include "dsp/restore/restore.h"

namespace surge::restore {

std::string restoreMediaId(const ClipRestore& r) {
    uint64_t h = 1469598103934665603ull;  // FNV-1a de 64 bits
    auto mix = [&](const void* data, size_t n) {
        const auto* b = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
    };
    mix(r.sourceMediaId.data(), r.sourceMediaId.size());
    const unsigned char flags[4] = {r.noise, r.clicks, r.declip, 0};
    mix(flags, sizeof flags);
    if (r.noise) {
        mix(&r.noiseDb, sizeof r.noiseDb);
        mix(&r.noiseSensitivity, sizeof r.noiseSensitivity);
        mix(&r.profileStart, sizeof r.profileStart);
        mix(&r.profileLength, sizeof r.profileLength);
    }
    if (r.clicks) mix(&r.clickSensitivity, sizeof r.clickSensitivity);
    mix(&r.humHz, sizeof r.humHz);
    if (r.humHz > 0) mix(&r.humHarmonics, sizeof r.humHarmonics);
    char buf[32];
    std::snprintf(buf, sizeof buf, "rest-%016llx", static_cast<unsigned long long>(h));
    return buf;
}

std::shared_ptr<AudioBuffer> renderRestored(const AudioBuffer& src, const ClipRestore& r, Report* report,
                                            const std::function<bool(float)>& progress) {
    const int ch = src.numChannels();
    const int64_t n = src.frames;
    if (ch <= 0 || n <= 0) return nullptr;
    auto out = std::make_shared<AudioBuffer>();
    out->sampleRate = src.sampleRate;
    out->frames = n;
    out->channels = src.channels;
    Report rep;
    // Pesos de cada etapa para el progreso.
    const float wClip = r.declip ? 1.0f : 0.0f, wClick = r.clicks ? 2.0f : 0.0f, wHum = r.humHz > 0 ? 1.0f : 0.0f,
                wNoise = r.noise ? 3.0f : 0.0f;
    const float total = std::max(1.0f, (wClip + wClick + wHum + wNoise) * float(ch));
    float done = 0.0f;
    bool cancelled = false;
    auto stage = [&](float w) {
        const float base = done;
        done += w;
        return [&, base, w](float f) {
            if (progress && !progress((base + w * f) / total)) {
                cancelled = true;
                return false;
            }
            return true;
        };
    };
    std::vector<float> tmp;
    for (int c = 0; c < ch && !cancelled; ++c) {
        float* x = out->channels[size_t(c)].data();
        if (r.declip) {
            const ClipStats st = repairClipping(x, n, src.sampleRate, stage(wClip));
            if (st.runs < 0) break;
            rep.clipRuns += st.runs;
            rep.clipSamples += st.samples;
        }
        if (r.clicks && !cancelled) {
            ClickParams p;
            p.sensitivity = r.clickSensitivity;
            const int k = removeClicks(x, n, src.sampleRate, p, stage(wClick));
            if (k < 0) break;
            rep.clicks += k;
        }
        if (r.humHz > 0 && !cancelled) {
            HumParams p;
            p.baseHz = r.humHz;
            p.harmonics = r.humHarmonics;
            removeHum(x, x, n, src.sampleRate, p);
            stage(wHum)(1.0f);
        }
        if (r.noise && !cancelled) {
            std::vector<float> prof;
            if (r.profileLength > 0 && r.profileStart < n) {
                const int64_t a = r.profileStart, len = std::min(r.profileLength, n - a);
                prof = noiseProfile(x + a, len, src.sampleRate, false);
            } else {
                prof = noiseProfile(x, n, src.sampleRate, true);
            }
            NoiseParams p;
            p.reductionDb = r.noiseDb;
            p.sensitivity = r.noiseSensitivity;
            tmp.assign(x, x + n);
            if (!reduceNoise(tmp.data(), x, n, src.sampleRate, prof, p, stage(wNoise))) break;
        }
    }
    if (cancelled) return nullptr;
    if (report) *report = rep;
    if (progress) progress(1.0f);
    return out;
}

int detectHumIn(const AudioBuffer& src) {
    const int ch = src.numChannels();
    if (ch <= 0) return 0;
    std::vector<float> mono(static_cast<size_t>(src.frames), 0.0f);
    for (int c = 0; c < ch; ++c) {
        const float* x = src.channel(c);
        for (int64_t i = 0; i < src.frames; ++i) mono[size_t(i)] += x[i] / float(ch);
    }
    return detectHum(mono.data(), src.frames, src.sampleRate);
}

}  // namespace surge::restore
