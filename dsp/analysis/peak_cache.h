#pragma once
// Cache de picos multinivel para dibujar formas de onda reales.
// Nivel 0: min/max cada 32 muestras; cada nivel siguiente agrupa 4 bins.
// Para zooms por debajo de 32 muestras por pixel se lee el audio original,
// lo que permite llegar hasta el nivel de muestra individual.

#include <cstdint>
#include <memory>
#include <vector>

#include "engine/audio/audio_buffer.h"

namespace surge {

class PeakCache {
public:
    static constexpr int kBaseBin = 32;
    static constexpr int kFactor = 4;

    explicit PeakCache(AudioBufferPtr source);

    // min/max del canal 'ch' en el intervalo [start, end) de muestras.
    void range(int ch, int64_t start, int64_t end, float& outMin, float& outMax) const;

    int numLevels() const { return static_cast<int>(levels_.size()); }
    const AudioBufferPtr& source() const { return src_; }

private:
    struct Level {
        int64_t binSize;
        // [canal][bin] -> (min, max)
        std::vector<std::vector<float>> mins, maxs;
    };
    AudioBufferPtr src_;
    std::vector<Level> levels_;
};

using PeakCachePtr = std::shared_ptr<const PeakCache>;

}  // namespace surge
