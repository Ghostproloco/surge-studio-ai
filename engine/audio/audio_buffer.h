#pragma once
// Bufer de audio en memoria, planar y en coma flotante de 32 bits.
// Una vez creado y publicado al motor se trata como inmutable: el hilo de
// audio solo lee punteros crudos y nunca libera memoria.

#include <cstdint>
#include <memory>
#include <vector>

namespace surge {

struct AudioBuffer {
    int sampleRate = 48000;
    int64_t frames = 0;
    std::vector<std::vector<float>> channels;  // 1 (mono) o 2 (estereo)

    int numChannels() const { return static_cast<int>(channels.size()); }
    double durationSeconds() const { return sampleRate > 0 ? double(frames) / sampleRate : 0.0; }
    const float* channel(int c) const { return channels[static_cast<size_t>(c)].data(); }

    void allocate(int numCh, int64_t numFrames, int rate);
    // Pico absoluto en toda la duracion.
    float peakAbs() const;
    // true si contiene NaN o infinitos.
    bool hasNonFinite() const;
};

using AudioBufferPtr = std::shared_ptr<const AudioBuffer>;

}  // namespace surge
