#pragma once
// Medicion de nivel: pico de muestra, RMS, True Peak aproximado por
// sobremuestreo 4x (interpolacion sinc con ventana) y sonoridad integrada
// segun ITU-R BS.1770-4 (ponderacion K, bloques de 400 ms con solape del
// 75 %, compuerta absoluta -70 LUFS y relativa -10 LU).

#include <cmath>
#include <vector>

#include "engine/audio/audio_buffer.h"

namespace surge {

struct LevelReport {
    double samplePeakDb = -200.0;   // dBFS del pico de muestra
    double truePeakDb = -200.0;     // dBTP, sobremuestreo 4x
    double rmsDb = -200.0;          // dBFS RMS (suma de todos los canales)
    double integratedLufs = -200.0; // LUFS; -200 si todo esta bajo la compuerta
    bool hasNonFinite = false;
    bool silent = true;             // ningun valor por encima de -120 dBFS
};

LevelReport measureLevels(const AudioBuffer& buf);

// Funciones separadas para pruebas.
double integratedLoudness(const AudioBuffer& buf);
double truePeak4x(const AudioBuffer& buf);

// Interpolador del true peak 4x: coeficientes de las fases 1..3 (posiciones i+1/4, i+2/4, i+3/4).
// El valor en i + p/4 es sum_k c[p-1][k] * x[i + k - (kTpHalf - 1)], k = 0..2*kTpHalf-1.
// Lo usan el medidor y el limitador true peak (mismo filtro en los dos).
constexpr int kTpHalf = 12;
void truePeakCoeffs(double c[3][2 * kTpHalf]);

inline double linToDb(double v) { return v > 1e-10 ? 20.0 * std::log10(v) : -200.0; }

}  // namespace surge
