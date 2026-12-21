#pragma once
// Dobles y armonias automaticas (1.2): a partir de una toma de voz crea otras voces.
//
// - Armonia: cada nota se mueve N grados de la escala (tercera = 2 grados, quinta = 4) con el
//   PSOLA de SURGE TUNE. Se conserva el vibrato y la expresion de la toma: solo se suma un
//   desplazamiento entero por nota, con transiciones suaves.
// - Doble: retardo variable lento (12 a 22 ms) con dos semillas distintas para izquierda y derecha.
//   Imita un segundo intento (ADT); no es una voz nueva cantada por otra persona.
// Todo es DSP propio, sin modelos. Nada sale del ordenador.

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "dsp/pitch/pitch.h"
#include "engine/audio/audio_buffer.h"
#include "engine/timeline/project.h"

namespace surge::vocal {

enum class PartKind { DoubleLeft, DoubleRight, ThirdUp, ThirdDown, FifthUp, OctaveDown, Count };
const char* partKey(PartKind k);   // "doble-izq", "tercera", ...
const char* partName(PartKind k);  // "Doble izquierda", "Armonia tercera arriba", ...
bool isHarmony(PartKind k);
// Grados de la escala que se mueve cada nota (0 en los dobles; la octava abajo es siempre -12 semitonos).
int partSteps(PartKind k);

// Nota de la escala que esta 'steps' grados por encima (o por debajo si es negativo) de 'midi'
// redondeado a la escala. Devuelve el desplazamiento en semitonos (entero).
int scaleStepShift(float midi, int key, pitch::Scale s, int steps);

// Desplazamiento por analisis (semitonos) para una armonia de 'steps' grados.
// Rampas de 'rampMs' en los cambios de nota.
std::vector<float> harmonyCurve(const pitch::Track& t, const std::vector<pitch::Note>& notes, int key,
                                pitch::Scale s, int steps, double rampMs = 25.0);

// Voz mono a partir del render de la pista (estereo con la ley de panorama al centro).
// Si 'monoSource' (los clips eran mono) se deshace la ley de panorama (+3 dB) para que la
// pista nueva suene igual de fuerte con el mismo fader.
std::shared_ptr<AudioBuffer> consolidateMono(const AudioBuffer& rendered, bool monoSource);

struct PartOptions {
    int key = 0;
    pitch::Scale scale = pitch::Scale::Minor;
    bool keyKnown = false;  // false: se detecta en la toma
};

struct PartResult {
    PartKind kind = PartKind::DoubleLeft;
    bool ok = false;
    std::string error;
    std::shared_ptr<AudioBuffer> audio;  // mono, misma duracion que la toma
    std::string note;                    // que se ha hecho (para el usuario)
    float volumeDb = 0.0f;               // volumen sugerido respecto a la voz principal
    float pan = 0.0f;
    TrackRole role = TrackRole::Doubles;
};

struct PartsResult {
    bool ok = false;
    std::string error;
    int key = 0;
    pitch::Scale scale = pitch::Scale::Minor;
    std::string keyText;
    std::vector<PartResult> parts;
};

// Crea las voces pedidas a partir de una toma mono. 'progress' 0..1; 'cancel' detiene.
PartsResult makeParts(const AudioBuffer& mono, const std::vector<PartKind>& kinds, const PartOptions& o,
                      const std::atomic<bool>* cancel = nullptr, std::atomic<double>* progress = nullptr);

// Lee una lista de voces: "doble", "dobles", "tercera", "tercera-abajo", "quinta", "octava"...
// separadas por espacios o comas. false si alguna no se entiende (error dice cual).
bool parsePartList(const std::string& text, std::vector<PartKind>& out, std::string& error);

}  // namespace surge::vocal
