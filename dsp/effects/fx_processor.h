#pragma once
// Procesadores de los efectos SURGE.
//
// Reglas de tiempo real: el constructor reserva toda la memoria (lineas de
// retardo, etc.) en el hilo de interfaz. process() y reset() no reservan,
// no bloquean y no hacen E/S.
//
// Los parametros se suavizan en pasos de 32 muestras contados desde el
// ultimo reset(): el resultado no depende del tamano de bloque con que se
// llame a process() (la reproduccion y la exportacion suenan igual).

#include <atomic>
#include <memory>
#include <vector>

#include "dsp/effects/biquad.h"
#include "dsp/effects/fx_params.h"

namespace surge {

struct FxContext {
    double bpm = 120.0;
    // Sidechain (1.5): senal que controla el detector del compresor o la puerta (nullptr = la propia).
    // Al sacar una pista suelta es la del bus entero, y vale para todo lo que no es lineal: la pista lleva la ganancia que le toca al bus, y asi
    // las pistas sumadas dan lo mismo que el bus.
    const float* scL = nullptr;
    const float* scR = nullptr;
};

class FxProcessor {
public:
    FxProcessor(FxType t, int sampleRate);
    virtual ~FxProcessor() = default;
    FxProcessor(const FxProcessor&) = delete;
    FxProcessor& operator=(const FxProcessor&) = delete;

    FxType type() const { return type_; }
    int sampleRate() const { return sr_; }

    // Vacia colas y envolventes. Los parametros se aplican sin rampa en el siguiente bloque.
    void reset();
    // Procesa en el sitio (estereo).
    virtual void process(float* L, float* R, int n, const FxParams& p, const FxContext& ctx);

    // Latencia fija en muestras (0 en casi todos). Un efecto con latencia se procesa siempre
    // (tambien puenteado) y su puenteo mezcla con delayedInput(): la entrada retrasada igual.
    virtual int latency() const { return 0; }
    // Las ultimas 'n' (<= 4096) muestras de entrada del ultimo process(), retrasadas latency() muestras.
    virtual void delayedInput(float* L, float* R, int n) {}

    // Mayor reduccion de ganancia (dB, <= 0) desde la ultima lectura. Hilo de interfaz.
    float takeGainReductionDb() { return grPeak_.exchange(0.0f, std::memory_order_relaxed); }

    // Muestras hasta el siguiente tramo de control. Con automatizacion el valor se lee justo al empezar cada tramo, y
    // asi el resultado no depende de como parta el bloque la tarjeta de sonido.
    int untilControl() const { return kSub - phase_; }

    // Estado que gestiona el Renderer (solo el hilo que renderiza).
    uint32_t epoch = 0;      // reset pendiente si no coincide con el del Renderer
    float bypassMix = 0.0f;  // 0 = puenteado, 1 = activo (fundido al activar o desactivar)

protected:
    static constexpr int kSub = 32;
    virtual void onReset() = 0;
    // Recalcula coeficientes con los parametros ya suavizados.
    virtual void onParams(const float* v, const FxContext& ctx) = 0;
    virtual void run(float* L, float* R, int n) = 0;
    // Al principio de cada tramo de kSub muestras (para control que depende de la senal).
    virtual void onSubBlock() {}
    // Sidechain del tramo que se esta procesando en run() (nullptr = la propia senal).
    const float* scL_ = nullptr;
    const float* scR_ = nullptr;
    void reportGr(float db) {
        if (db < grPeak_.load(std::memory_order_relaxed)) grPeak_.store(db, std::memory_order_relaxed);
    }

    const FxType type_;
    const int sr_;
    const double fs_;

private:
    void controlTick(const FxParams& p, const FxContext& ctx);
    float sm_[kFxMaxParams] = {};
    bool first_ = true;
    int phase_ = 0;
    float a_ = 0.0f;
    double lastBpm_ = 0.0;
    std::atomic<float> grPeak_{0.0f};
};

// Latencia de un tipo de efecto a esa frecuencia de muestreo (para compensarla).
int fxLatency(FxType t, int sampleRate);

// Afinacion automatica: ultima nota detectada y nota de destino (MIDI; 0 = sin tono).
// Hilo de interfaz. Devuelve false si el procesador no es de afinacion.
bool tuneMonitor(FxProcessor* p, float& detected, float& target);

// Crea el procesador (reserva memoria: solo fuera del hilo de audio).
std::unique_ptr<FxProcessor> createFxProcessor(FxType t, int sampleRate);

// Curva del EQ a partir de sus parametros (misma formula que el procesado).
struct EqDesign {
    enum { Hp1, Hp2, Ls, P1, P2, P3, Hs, Lp, NumBands };
    Biquad band[NumBands];
    bool on[NumBands] = {};
    float outGain = 1.0f;
    void design(const float* v, double sampleRate);
    double magnitudeDb(double f, double sampleRate) const;
};

}  // namespace surge
