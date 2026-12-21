#include "engine/audio/audio_buffer.h"

#include <cmath>

namespace surge {

void AudioBuffer::allocate(int numCh, int64_t numFrames, int rate) {
    sampleRate = rate;
    frames = numFrames;
    channels.assign(static_cast<size_t>(numCh), std::vector<float>(static_cast<size_t>(numFrames), 0.0f));
}

float AudioBuffer::peakAbs() const {
    float p = 0.0f;
    for (const auto& ch : channels)
        for (float v : ch) p = std::max(p, std::fabs(v));
    return p;
}

bool AudioBuffer::hasNonFinite() const {
    for (const auto& ch : channels)
        for (float v : ch)
            if (!std::isfinite(v)) return true;
    return false;
}

}  // namespace surge
