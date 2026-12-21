#pragma once
// Cambio de tono que conserva la duracion: TD-PSOLA (Moulines y Charpentier, 1990),
// implementacion propia en flujo continuo con latencia fija.
//
// Funcionamiento:
// - Marcas de entrada separadas por el periodo detectado (en los tramos sin tono, cada ~4 ms).
// - Marcas de salida separadas por periodo / razon. Cada una copia el grano (ventana de Hann
//   de dos periodos; al subir, de dos periodos de salida) de la ultima marca de entrada anterior; sin tono, la salida coincide con
//   la entrada (reconstruccion exacta).
// - La salida se normaliza por la suma de ventanas (sin amplificar huecos).
//
// La latencia es 2 periodos maximos + un salto de analisis: el analisis de la muestra t tiene
// que estar disponible (pushAnalysis) antes de procesar la muestra t + latency() - maxPeriod.
// Con el analisis hecho con pitch::Detector cada hopFor() muestras y entregado justo despues
// de procesar cada salto, se cumple siempre.
//
// process() y pushAnalysis() no reservan memoria (validos en el hilo de audio).

#include <cstdint>
#include <functional>
#include <vector>

#include "dsp/pitch/pitch.h"

namespace surge::pitch {

class PsolaShifter {
public:
    PsolaShifter(int sampleRate, int channels);
    static int latencyFor(int sampleRate);
    int latency() const { return latency_; }
    int channels() const { return ch_; }
    void reset();
    // Analisis en 'time' (muestra de entrada contada desde reset): periodo de entrada en
    // muestras (0 = sin tono) y razon de frecuencias (>1 sube; se limita a 0,5..2).
    // Los tiempos deben ser crecientes.
    void pushAnalysis(int64_t time, float period, float ratio);
    // in/out: un puntero por canal. Se permite procesar en el sitio (out == in).
    void process(const float* const* in, float* const* out, int n);
    // Muestras de entrada consumidas desde reset().
    int64_t inputTime() const { return now_; }

private:
    struct A {
        int64_t t;
        float period, ratio;
    };
    struct M {
        double t;
        float period;
        bool voiced;
    };
    void lookup(double time, float& period, float& ratio) const;
    void genInputMarks(double upTo);
    void placeGrains(double limit);
    void addGrain(const M& m, double o, double outPeriod);
    float readIn(int c, double pos) const;
    void step(const float* const* in, float* const* out, int off, int n);

    int sr_, ch_, maxP_, hop_, latency_, puv_;
    int ringMask_;
    std::vector<float> in_[2], acc_[2], wsum_;
    std::vector<A> an_;   // anillo de analisis
    int64_t anCount_ = 0;
    std::vector<M> marks_;  // anillo de marcas de entrada
    int64_t markCount_ = 0;
    double nextMark_ = 0.0;
    double candOut_ = 0.0;
    int64_t now_ = 0;
};

// Sin conexion (editor): aplica 'shift' (semitonos por analisis de 'track', del mismo audio)
// a un audio completo. La salida tiene la misma duracion y queda alineada con la entrada.
// 'progress' (0..1) puede devolver false para cancelar (devuelve false).
bool renderShift(const float* const* in, int channels, int64_t frames, int sampleRate, const Track& track,
                 const std::vector<float>& shift, float* const* out,
                 const std::function<bool(float)>& progress = nullptr);

}  // namespace surge::pitch
