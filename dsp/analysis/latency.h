// Medicion de latencia de ida y vuelta (salida -> entrada) con rafagas de ruido.
//
// Se reproducen varias rafagas de ruido distintas y separadas, se graba la entrada desde la
// misma muestra en que empieza la salida y se busca cada rafaga en la captura por correlacion
// cruzada normalizada. El resultado solo se da por medido si todas las rafagas se encuentran
// con correlacion suficiente y con el mismo retardo (+-2 muestras).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "engine/audio/audio_buffer.h"

namespace surge {

struct LatencyTestSignal {
    AudioBuffer signal;               // mono
    std::vector<int64_t> burstStart;  // muestra donde empieza cada rafaga
    int burstLength = 0;
    int64_t maxLatency = 0;           // retardo maximo buscado (muestras)
    int sampleRate = 0;
};

// bursts rafagas de ~10 ms a unos -12 dBFS, separadas 0,5 s. Busca hasta 400 ms de retardo.
LatencyTestSignal makeLatencyTestSignal(int sampleRate, int bursts = 5);

struct LatencyResult {
    bool valid = false;               // medido y estable
    int64_t frames = 0;               // latencia de ida y vuelta (mediana de las rafagas)
    double ms = 0.0;
    double minCorrelation = 0.0;      // peor correlacion normalizada (0..1)
    int64_t spread = 0;               // diferencia entre el mayor y el menor retardo encontrado
    bool inverted = false;            // la senal vuelve con la polaridad invertida
    int burstsFound = 0, burstsTotal = 0;
    std::vector<int64_t> perBurst;
    std::string message;              // explicacion en castellano
};

// 'captured' es la entrada mono (o un canal) grabada desde la primera muestra de la senal.
LatencyResult measureLatency(const LatencyTestSignal& test, const std::vector<float>& captured);

// Elige el canal con mas energia de una captura estereo intercalada.
// Canal con mas energia de una captura intercalada de "channels" canales.
std::vector<float> strongestChannel(const std::vector<float>& interleaved, int channels = 2);

}  // namespace surge
