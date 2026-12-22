#pragma once
// Edicion inteligente (1.8): silencios, respiraciones, transitorios y alineacion de dobles.
//
// Todo es DSP propio y local (sin modelos ni red):
//  - Silencios: nivel RMS en bloques de 10 ms frente a un umbral (fijo o automatico: ruido de fondo + 10 dB,
//    y como minimo el sonido fuerte - 45 dB). Los silencios mas cortos que el minimo se conservan; se deja un
//    margen antes y despues de cada trozo con sonido para no cortar consonantes ni colas.
//  - Respiraciones: el detector del analisis de voz (1.2): tramos sin tono de 120 a 900 ms, por encima del
//    ruido y bastante por debajo de la voz, que no son eses ni golpes de aire.
//  - Transitorios: subida de energia (bloques de 5 ms cada 2,5 ms) respecto a la de 7,5 a 15 ms antes, con
//    maximo local, umbral segun la sensibilidad y separacion minima; la posicion se afina a la muestra
//    donde la senal supera el 25 % del salto entre el nivel previo y el pico del golpe.
//  - Alinear dobles: alineamiento temporal dinamico (DTW, con banda de +-maxShift) entre los espectros por
//    bandas de la guia y del doble cada 10 ms; el camino se suaviza y se limita (pendiente 0,25 a 4) y el doble
//    se reconstruye con WSOLA siguiendo ese camino: cambia el tiempo, no el tono. El error residual esta
//    acotado por la tolerancia de WSOLA (5 ms).
// Las operaciones sobre el proyecto solo dividen, quitan, mueven o cambian la ganancia de clips (nada
// destructivo salvo la alineacion, que crea un audio nuevo y conserva el original en el disco).

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "engine/audio/audio_buffer.h"
#include "engine/timeline/project.h"

namespace surge::smartedit {

struct Range {
    int64_t start = 0, end = 0;  // muestras
    int64_t length() const { return end - start; }
};

// Mezcla a mono un tramo [from, from + n) de un bufer (fuera del bufer = 0).
std::vector<float> monoOf(const AudioBuffer& b, int64_t from, int64_t n);

// ---- Silencios ----
struct SilenceOptions {
    float thresholdDb = 0.0f;   // dBFS RMS (10 ms); 0 o positivo = automatico
    double minSilenceMs = 300;  // los silencios mas cortos se conservan
    double minSoundMs = 40;     // trozos con sonido mas cortos (y aislados) se quitan
    double preMs = 30;          // margen antes de cada trozo con sonido
    double postMs = 80;         // margen despues
};
float autoSilenceThreshold(const float* x, int64_t n, int sampleRate);
// Trozos con sonido, ordenados y sin solapes.
std::vector<Range> soundRegions(const float* x, int64_t n, int sampleRate, const SilenceOptions& o,
                                float* usedThresholdDb = nullptr);

// ---- Respiraciones ----
std::vector<Range> breaths(const float* x, int64_t n, int sampleRate, const std::atomic<bool>* cancel = nullptr);

// ---- Transitorios ----
struct TransientOptions {
    float sensitivity = 0.5f;  // 0..1 (mas = mas golpes)
    double minGapMs = 70;
};
std::vector<int64_t> transients(const float* x, int64_t n, int sampleRate, const TransientOptions& o);

// ---- Alinear dobles ----
struct AlignOptions {
    double maxShiftMs = 120;  // desfase maximo que se corrige
    float strength = 1.0f;    // 0..1: cuanto del desfase medido se corrige
};
struct AlignResult {
    bool ok = false;
    std::string error;
    std::shared_ptr<AudioBuffer> audio;  // mismos canales y duracion que la guia
    double beforeMs = 0, afterMs = 0;    // desfase medio medido (tramos con sonido), antes y despues
    double beforeMaxMs = 0;
};
// Desfase medio y maximo (ms) del 'dub' respecto a la 'guide' (mismo inicio), en los tramos con sonido.
bool measureOffset(const float* guide, const float* dub, int64_t n, int sampleRate, double maxShiftMs, double& meanMs,
                   double& maxMs);
// 'dub': audio del doble (cualquier numero de canales) con el mismo inicio y duracion que 'guide' (mono).
AlignResult align(const float* guide, int64_t n, const AudioBuffer& dub, const AlignOptions& o,
                  const std::atomic<bool>* cancel = nullptr, std::atomic<double>* progress = nullptr);

// ---- Operaciones sobre el proyecto (un paso de deshacer lo pone quien llama) ----
// Los rangos y posiciones son relativos al inicio del clip (muestras de la linea temporal).
// Deja solo los trozos con sonido; 'fade' en los bordes nuevos. Devuelve los ids de los trozos (vacio si nada).
std::vector<std::string> keepRegions(Project& p, const std::string& clipId, const std::vector<Range>& keep,
                                     int64_t fade);
// Baja 'db' los rangos (o los quita si 'remove'), con fundidos. Devuelve cuantos rangos se han tocado.
int attenuateRanges(Project& p, const std::string& clipId, const std::vector<Range>& ranges, float db, bool remove,
                    int64_t fade);
// Divide en cada transitorio, 'pre' muestras antes (para no cortar el ataque). Devuelve los trozos en orden.
std::vector<std::string> splitAt(Project& p, const std::string& clipId, const std::vector<int64_t>& positions,
                                 int64_t pre, int64_t fade);
// Mueve cada trozo para que su transitorio (inicio + pre) caiga en la rejilla ('strength' 0..1) y quita
// solapes y huecos entre trozos seguidos (alargando el anterior si su audio lo permite).
int quantizeSlices(Project& p, const std::vector<std::string>& ids, int64_t pre, double gridSamples, float strength,
                   const std::function<int64_t(const std::string& mediaId)>& mediaFrames, int64_t fade);

}  // namespace surge::smartedit
