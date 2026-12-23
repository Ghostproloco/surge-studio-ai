#pragma once
// Renderizador de mezcla. Es el MISMO codigo para la reproduccion en
// tiempo real y para la exportacion offline, de modo que el archivo
// exportado refleja exactamente lo que se escucha.
//
// Reglas de tiempo real: render() no reserva memoria, no bloquea, no
// escribe a disco ni registra mensajes. Todo el estado esta preasignado.

#include <atomic>
#include <memory>
#include <cstdint>
#include <vector>

#include "dsp/analysis/live_loudness.h"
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
    // Sonoridad en directo del master (1.4): la escribe el hilo de audio tras cada bloque.
    std::atomic<float> lufsMomentary{-200.0f}, lufsShortTerm{-200.0f}, lufsIntegrated{-200.0f};
    std::atomic<float> truePeakMaxDb{-200.0f};    // dBTP (4x) desde el ultimo reinicio
    std::atomic<float> samplePeakMaxDb{-200.0f};  // dBFS desde el ultimo reinicio
    std::atomic<bool> loudnessReset{false};       // la interfaz lo pone a true para reiniciar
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
    // 'timeline' = false (transporte parado): solo suenan los instrumentos con notas en vivo o
    // colas, por sus pistas, buses y master; no se leen clips ni notas.
    void render(const RenderGraph& g, int64_t pos, int frames, float* outL, float* outR, Meters* meters,
                bool timeline = true);

private:
    void renderChunk(const RenderGraph& g, int64_t pos, int n, float* outL, float* outR, Meters* meters,
                     bool timeline);
    // Pista con efectos o envios: suma estereo antes del fader, inserciones, fader/panorama.
    void renderTrackFx(const RenderGraph& g, const GTrack& t, int64_t pos, int n, bool anyMono, bool anyStereo,
                       bool automated, float* outL, float* outR, Meters* meters);
    // autoPos: posicion en la linea de tiempo de la primera muestra (para la automatizacion; -1 = sin ella).
    void runChain(const std::vector<GFx>& fx, float* L, float* R, int n, const FxContext& ctx, int64_t autoPos = -1, int bus = -1);
    void processFx(const GFx& f, float* L, float* R, int n, const FxContext& ctx, int64_t autoPos);
    // Suma los clips de la pista leidos desde 'rpos' en mono_ / stL_, stR_.
    void accumulateClips(const GTrack& t, int64_t rpos, int n, bool& anyMono, bool& anyStereo);
    // Tras un salto: pasa por la cadena de la pista la entrada de [from, from + len) y descarta la
    // salida, para que la cadena con latencia arranque llena (sin hueco al principio).
    void primeTrack(const GTrack& t, int64_t from, int64_t len, const FxContext& ctx);
    float* busL(int b) { return busBuf_.data() + size_t(b) * 2 * kMaxBlock; }
    float* busR(int b) { return busBuf_.data() + (size_t(b) * 2 + 1) * kMaxBlock; }

    std::unique_ptr<Renderer> whole_;  // el de RenderGraph::whole
    std::vector<float> taps_;          // en ese, lo que entra en cada efecto de cada bus; vacio en los demas
    float* tap(int bus, size_t fx, int ch) { return taps_.data() + ((size_t(bus) * kMaxInserts + fx) * 2 + size_t(ch)) * kMaxBlock; }

    LiveLoudness live_;  // solo con medidores (reproduccion); la exportacion mide aparte
    float mono_[kMaxBlock];
    float stL_[kMaxBlock];
    float stR_[kMaxBlock];
    float autoGain_[kMaxBlock];
    float preL_[kMaxBlock];
    float preR_[kMaxBlock];
    float dryL_[kMaxBlock];
    float dryR_[kMaxBlock];
    float skipL_[kMaxBlock];  // salida que se descarta al cebar buses y master
    float skipR_[kMaxBlock];
    std::vector<float> busBuf_;  // kMaxBuses x 2 x kMaxBlock (en el monton)
    std::vector<float> scBuf_;   // kMaxSidechains x 2 x kMaxBlock
    float* scL(int i) { return scBuf_.data() + size_t(i) * 2 * kMaxBlock; }
    float* scR(int i) { return scBuf_.data() + (size_t(i) * 2 + 1) * kMaxBlock; }
    struct SlotState {
        float c[4] = {0, 0, 0, 0};  // monoL, monoR, stereoL, stereoR
        float pol = 1.0f;           // polaridad suavizada (pistas con efectos)
        float aud = 1.0f;           // mute/solo suavizado (envios antes del fader)
        float send[kMaxSends] = {};
        bool init = false;
        bool primed = false;  // cadena con latencia cebada tras el ultimo reset
    };
    SlotState slots_[kMaxTracks];
    float master_ = 1.0f;
    bool masterInit_ = false;
    bool cold_ = true;  // tras un reset(): faltan por cebar los buses y el master con latencia
    float smoothK_ = 0.004f;
    int sampleRate_ = 48000;
    uint32_t epoch_ = 0;  // reset() lo cambia: los efectos vacian su estado al verlo distinto
};

}  // namespace surge
