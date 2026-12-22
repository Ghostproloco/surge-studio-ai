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

// Lo mismo por tramos, sin tener la cancion entera en memoria: TruePeakMeter y LevelMeter, mas abajo.

// Interpolador del true peak 4x: coeficientes de las fases 1..3 (posiciones i+1/4, i+2/4, i+3/4).
// El valor en i + p/4 es sum_k c[p-1][k] * x[i + k - (kTpHalf - 1)], k = 0..2*kTpHalf-1.
// Lo usan el medidor y el limitador true peak (mismo filtro en los dos).
constexpr int kTpHalf = 12;
void truePeakCoeffs(double c[3][2 * kTpHalf]);

// Filtros de la ponderacion K (BS.1770): estante de agudos y paso alto, para cualquier frecuencia de
// muestreo. Los usan la medida integrada y el medidor en directo (dsp/analysis/live_loudness.h).
struct KBiquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    double z1 = 0, z2 = 0;
    double process(double x) {
        double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};
void kWeighting(double fs, KBiquad& shelf, KBiquad& hp);

// Sonoridad integrada por tramos: la misma medida que integratedLoudness, sin guardar la cancion. Solo recuerda la energia
// ponderada de cada 100 ms.
class LoudnessIntegrator {
public:
    LoudnessIntegrator(int sampleRate, int channels);
    void process(const float* const* channels, int64_t frames);
    double integrated() const;

private:
    int64_t hop_ = 4800, filled_ = 0;
    double acc_ = 0;
    std::vector<double> hops_;
    std::vector<KBiquad> shelf_, hp_;
};

// Pico real por tramos: lo mismo que truePeak4x.
class TruePeakMeter {
public:
    explicit TruePeakMeter(int channels);
    void process(const float* const* channels, int64_t frames);
    double finish();  // dBTP, con lo que quedaba por mirar

private:
    void run(std::vector<float>& x);
    float c_[3][2 * kTpHalf];
    std::vector<std::vector<float>> x_;  // por canal: lo que aun hace falta
    float peak_ = 0;
};

// Todas las medidas por tramos: lo mismo que measureLevels.
class LevelMeter {
public:
    LevelMeter(int sampleRate, int channels);
    void process(const float* const* channels, int64_t frames);
    LevelReport finish();

private:
    LoudnessIntegrator loud_;
    TruePeakMeter tp_;
    int channels_;
    double peak_ = 0, sum_ = 0;
    int64_t count_ = 0;
    bool nonFinite_ = false;
};

inline double linToDb(double v) { return v > 1e-10 ? 20.0 * std::log10(v) : -200.0; }

}  // namespace surge
