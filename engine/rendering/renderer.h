#pragma once
// Renderizador de mezcla. Es el MISMO codigo para la reproduccion en
// tiempo real y para la exportacion offline, de modo que el archivo
// exportado refleja exactamente lo que se escucha.
//
// Reglas de tiempo real: render() no reserva memoria, no bloquea, no
// escribe a disco ni registra mensajes. Todo el estado esta preasignado.

#include <atomic>
#include <cstdint>

#include "engine/rendering/render_graph.h"

namespace surge {

struct Meters {
    // Picos lineales acumulados desde la ultima lectura (la interfaz los
    // lee con exchange(0)).
    std::atomic<float> trackPeak[kMaxTracks][2];
    std::atomic<float> masterPeak[2];
    std::atomic<float> masterSumSq[2];
    std::atomic<int> masterSamples{0};
    std::atomic<int> masterClipCount{0};  // muestras > 0 dBFS
    Meters();
    void resetAll();
};

class Renderer {
public:
    static constexpr int kMaxBlock = 2048;

    Renderer();
    // El siguiente bloque arranca sin rampa (ganancias directamente al objetivo).
    void reset();
    void setSampleRate(int sr);

    // Escribe 'frames' muestras (sobrescribe outL/outR) empezando en 'pos'.
    void render(const RenderGraph& g, int64_t pos, int frames, float* outL, float* outR, Meters* meters);

private:
    void renderChunk(const RenderGraph& g, int64_t pos, int n, float* outL, float* outR, Meters* meters);

    float mono_[kMaxBlock];
    float stL_[kMaxBlock];
    float stR_[kMaxBlock];
    float autoGain_[kMaxBlock];
    struct SlotState {
        float c[4] = {0, 0, 0, 0};  // monoL, monoR, stereoL, stereoR
        bool init = false;
    };
    SlotState slots_[kMaxTracks];
    float master_ = 1.0f;
    bool masterInit_ = false;
    float smoothK_ = 0.004f;
};

}  // namespace surge
