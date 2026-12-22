#pragma once
// Medidor de sonoridad en directo para el master (1.4, mezclador 2.0), segun ITU-R BS.1770-4 / EBU R128:
//  - Momentanea: media de los ultimos 400 ms (ponderacion K, suma de L y R).
//  - Corto plazo: media de los ultimos 3 s.
//  - Integrada: bloques de 400 ms cada 100 ms con compuerta absoluta (-70 LUFS) y relativa (-10 LU),
//    desde el ultimo reinicio. Sin memoria dinamica: los bloques se guardan en un histograma de 0,05 LU
//    con la suma exacta de su energia (la compuerta relativa decide con la resolucion del histograma,
//    la media es exacta).
//  - True peak: sobremuestreo 4x con el mismo interpolador que la exportacion y el limitador
//    (truePeakCoeffs), maximo desde el ultimo reinicio. Tambien el pico de muestra, por separado.
// Es seguro para el hilo de audio: process() no reserva memoria ni bloquea.

#include <array>
#include <cstdint>

#include "dsp/analysis/loudness.h"

namespace surge {

class LiveLoudness {
public:
    LiveLoudness();
    void setSampleRate(int sr);  // tambien reinicia
    // Reinicia la integrada y los picos maximos (la momentanea y el corto plazo siguen con su ventana).
    void resetIntegrated();
    void process(const float* L, const float* R, int n);

    // LUFS; -200 si no hay datos suficientes o todo esta bajo la compuerta.
    double momentary() const;
    double shortTerm() const;
    double integrated() const;
    double truePeakDb() const { return linToDb(tpMax_); }      // dBTP desde el reinicio
    double samplePeakDb() const { return linToDb(spMax_); }    // dBFS desde el reinicio
    int64_t blocksGated() const { return blocks_; }            // bloques de 400 ms medidos

private:
    static constexpr int kSub = 30;      // subbloques de 100 ms que se recuerdan (3 s)
    static constexpr int kBins = 1600;   // -70 .. +10 LUFS en pasos de 0,05 LU
    double meanOf(int subs) const;
    void closeSub();

    int sr_ = 48000;
    int hop_ = 4800;
    KBiquad shelf_[2], hp_[2];
    double acc_ = 0;  // energia ponderada del subbloque en curso
    int accN_ = 0;
    std::array<double, kSub> sub_{};  // energia media de cada subbloque (anillo)
    int subPos_ = 0, subCount_ = 0;
    // Integrada.
    std::array<double, kBins> binSum_{};
    std::array<int64_t, kBins> binCount_{};
    int64_t blocks_ = 0;
    // True peak: anillo doble (escritura en i e i + 24) para leer 24 muestras seguidas sin modulo.
    double tpc_[3][2 * kTpHalf];
    double hist_[2][4 * kTpHalf];
    int hpos_ = 0;
    double tpMax_ = 0, spMax_ = 0;
};

}  // namespace surge
