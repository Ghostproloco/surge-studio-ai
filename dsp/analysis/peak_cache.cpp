#include "dsp/analysis/peak_cache.h"

#include <algorithm>
#include <limits>

namespace surge {

PeakCache::PeakCache(AudioBufferPtr source) : src_(std::move(source)) {
    if (!src_ || src_->frames == 0) return;
    const int nch = src_->numChannels();
    // Nivel 0 desde las muestras.
    Level l0;
    l0.binSize = kBaseBin;
    int64_t nbins = (src_->frames + kBaseBin - 1) / kBaseBin;
    l0.mins.assign(static_cast<size_t>(nch), std::vector<float>(static_cast<size_t>(nbins)));
    l0.maxs.assign(static_cast<size_t>(nch), std::vector<float>(static_cast<size_t>(nbins)));
    for (int c = 0; c < nch; ++c) {
        const float* s = src_->channel(c);
        for (int64_t b = 0; b < nbins; ++b) {
            int64_t a = b * kBaseBin, e = std::min(src_->frames, a + kBaseBin);
            float mn = s[a], mx = s[a];
            for (int64_t i = a + 1; i < e; ++i) {
                mn = std::min(mn, s[i]);
                mx = std::max(mx, s[i]);
            }
            l0.mins[size_t(c)][size_t(b)] = mn;
            l0.maxs[size_t(c)][size_t(b)] = mx;
        }
    }
    levels_.push_back(std::move(l0));
    // Niveles superiores.
    while (levels_.back().mins[0].size() > 64) {
        const Level& prev = levels_.back();
        Level l;
        l.binSize = prev.binSize * kFactor;
        size_t pb = prev.mins[0].size();
        size_t nb = (pb + kFactor - 1) / kFactor;
        l.mins.assign(size_t(nch), std::vector<float>(nb));
        l.maxs.assign(size_t(nch), std::vector<float>(nb));
        for (int c = 0; c < nch; ++c) {
            for (size_t b = 0; b < nb; ++b) {
                size_t a = b * kFactor, e = std::min(pb, a + kFactor);
                float mn = prev.mins[size_t(c)][a], mx = prev.maxs[size_t(c)][a];
                for (size_t i = a + 1; i < e; ++i) {
                    mn = std::min(mn, prev.mins[size_t(c)][i]);
                    mx = std::max(mx, prev.maxs[size_t(c)][i]);
                }
                l.mins[size_t(c)][b] = mn;
                l.maxs[size_t(c)][b] = mx;
            }
        }
        levels_.push_back(std::move(l));
    }
}

void PeakCache::range(int ch, int64_t start, int64_t end, float& outMin, float& outMax) const {
    outMin = 0.0f;
    outMax = 0.0f;
    if (!src_ || src_->frames == 0) return;
    ch = std::clamp(ch, 0, src_->numChannels() - 1);
    start = std::clamp<int64_t>(start, 0, src_->frames);
    end = std::clamp<int64_t>(end, 0, src_->frames);
    if (end <= start) {
        if (start < src_->frames) outMin = outMax = src_->channel(ch)[start];
        return;
    }
    const int64_t span = end - start;
    // Elegir el nivel mas grueso cuyo bin quepa al menos 2 veces en el intervalo.
    int lvl = -1;
    for (int i = int(levels_.size()) - 1; i >= 0; --i) {
        if (levels_[size_t(i)].binSize * 2 <= span) {
            lvl = i;
            break;
        }
    }
    float mn = std::numeric_limits<float>::max(), mx = -std::numeric_limits<float>::max();
    if (lvl < 0) {
        const float* s = src_->channel(ch);
        for (int64_t i = start; i < end; ++i) {
            mn = std::min(mn, s[i]);
            mx = std::max(mx, s[i]);
        }
    } else {
        const Level& L = levels_[size_t(lvl)];
        int64_t b0 = start / L.binSize, b1 = (end + L.binSize - 1) / L.binSize;
        b1 = std::min<int64_t>(b1, int64_t(L.mins[0].size()));
        for (int64_t b = b0; b < b1; ++b) {
            mn = std::min(mn, L.mins[size_t(ch)][size_t(b)]);
            mx = std::max(mx, L.maxs[size_t(ch)][size_t(b)]);
        }
    }
    outMin = mn;
    outMax = mx;
}

}  // namespace surge
