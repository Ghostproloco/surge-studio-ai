#pragma once
// Tempo, primer tiempo fuerte y tonalidad de una mezcla (un beat importado). Codigo propio:
// - Tempo: golpes por flujo espectral en 32 bandas mel, autocorrelacion con peso a 1, 2, 3 y 4 tiempos y una
// preferencia
//   suave por los 108 BPM; despues se afina con la fase de los golpes a lo largo de todo el audio.
// - Primer tiempo: que semicorchea es el tiempo (graves) y que tiempo es el 1 (graves, cambio de acorde y donde empieza
//   a sonar).
// - Tonalidad: picos del espectro con la afinacion corregida, correlacion con los perfiles de Krumhansl-Kessler y la
//   nota del bajo al principio de cada compas, que es lo que separa una tonalidad de su relativa (Do mayor / La menor).
//
// Supone tempo constante y compases de 4 tiempos. Trabaja sobre un canal completo en memoria, sin estado global.

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace surge::analysis {

using Progress = std::function<bool(float)>;  // 0..1; false = cancelar

struct TempoResult {
    bool ok = false;                   // falso: audio corto (< 6 s), sin golpes o cancelado
    double bpm = 0;                    // redondeado si el audio entero cuadra con un tempo entero o con medio
    double bpmRaw = 0;                 // medido
    double firstDownbeat = 0;          // segundos desde el principio del audio
    float confidence = 0;              // 0..1
    std::vector<double> alternatives;  // mitad, doble, 2/3 y 3/2 (entre 50 y 210 BPM)
};
// Mira como mucho los primeros 150 s.
TempoResult detectTempo(const float* mono, int64_t frames, int sampleRate, const Progress& progress = nullptr);

struct MixKey {
    bool ok = false;
    int key = 0;  // 0 = Do
    bool minor = false;
    float confidence = 0;  // 0..1
    int secondKey = 0;     // la siguiente mas probable (muchas veces la relativa)
    bool secondMinor = false;
    float tuningCents = 0;  // afinacion de la mezcla respecto a La = 440 Hz
};
// Con el tempo ya medido distingue mucho mejor una tonalidad de su relativa. Mira como mucho los primeros 180 s.
MixKey detectMixKey(const float* mono, int64_t frames, int sampleRate, const TempoResult* tempo = nullptr,
                    const Progress& progress = nullptr);

// Como la escribe Project::key y la barra superior: "Am", "C#m", "Eb", "F#"...
std::string projectKeyName(int key, bool minor);

}  // namespace surge::analysis
