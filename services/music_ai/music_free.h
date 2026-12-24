#pragma once
// Escuchar una instrumental que la IA ha inventado DESDE CERO, sin una base contra la que compararla, y dejarla lista para grabar encima.
//
// Va a un tempo constante, pero no siempre clavado al pedido (90,8 pidiendo 92). Aqui se mide con centesimas, se busca donde cae el uno, y se estira con el
// estirador del programa para que el primer compas empiece en la muestra cero y todo caiga en la rejilla del proyecto.
//
// Funciones puras; menos de un segundo por minuto de musica.
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "engine/audio/audio_buffer.h"

namespace surge::musicai {

struct Pulse {
    bool ok = false;
    double bpm = 0;        // el que lleva de verdad
    double clear = 0;      // cuanto sobresale ese tempo de los de alrededor (menos de 5: no se sabe)
    double driftMs = 0;    // lo que se adelanta y se atrasa contra un metronomo fijo a ese tempo, donde hay base
    double beat = 0;       // 0..1: que parte de la cancion lleva base
    double onGrid = 0;     // 0..1: los golpes caen en semicorcheas
    double one = 0;        // segundos hasta el primer uno (puede ser algo menos de cero)
    double oneSure = 0;    // cuanto gana a los otros tres tiempos (menos de 0,5: dudoso)
};
// 'asked': el tempo pedido; se busca a menos de 'within' de el.
// 'guided': se hizo con un esqueleto que empieza en la muestra cero, asi que el uno no se busca: es el golpe de rejilla mas cercano al principio.
Pulse pulse(const AudioBuffer& a, double asked, int beatsPerBar = 4, bool guided = false, double within = 0.08);

// Al tempo pedido y con el primer uno en la muestra cero. 'bars' > 0: justo esos compases y 'tail' segundos de cola. nullptr si se cancela.
std::shared_ptr<AudioBuffer> square(const AudioBuffer& a, const Pulse& p, double bpm, int beatsPerBar, int bars, double tail, const std::function<bool(float)>& progress = nullptr);

struct FreeVerdict {
    Pulse pulse;
    double inKey = 0;      // 0..1: cuanto de lo que suena es de la tonalidad pedida (en un trap con glides y ruido, poco: manda 'heard')
    int shift = 0;         // semitonos que hay que moverla para que lo sea (0: ya lo es)
    int heard = -1;        // la tonalidad que se oye, con el detector de siempre (dsp/analysis/tempo_key.h); -1: no se sabe
    bool heardMinor = false;
    double heardSure = 0;  // 0..1
    double follows = -1;   // 0..1: en que parte de los compases suena el acorde que se le dio; -1: no se sabe
    bool asAsked = true;   // es la pedida o su relativa, o no se puede decir que sea otra
    double silence = 0;    // segundos seguidos callada, sin contar la entrada y el final
    double highsDb = 0;    // energia de 4 a 16 kHz respecto al total
    double change = 0;     // dB que cambia de una parte a otra
    std::vector<std::string> chords;  // uno por compas: "F#m"
    bool usable = false;   // se puede cantar encima
    int score = 0;         // 0..100, para ordenar versiones
    std::vector<std::string> notes;
};
// Lo que se le dio, para saber si va en su tono. El detector solo no basta: tambien se confunde con la propia mezcla de SURGE (de «Rem Solm Rem La» dice que es re mayor, y de
// los dos acordes de un dembow, a veces el otro).
struct Asked {
    std::vector<std::vector<std::string>> chords;   // por compas, los que valen ("F#m"): los da chordsOf (music_engine.h)
    const AudioBuffer* mix = nullptr;               // la misma tocada por SURGE, desde la muestra cero y al tempo pedido
};
// 'key' 0 = Do; -1: no se pidio ninguno.
FreeVerdict judgeFree(const AudioBuffer& a, double bpm, int key, bool minor, int beatsPerBar = 4, bool guided = false, const Asked& asked = {});

// Los acordes que suenan de verdad, como los guarda el plan: un ciclo de 1, 2, 4 u 8 compases que vuelve a empezar en cada parte. La red puede cambiar los que se le dieron, y la
// melodia de la voz, el autotune y las armonias se componen con los del plan: antes de cantar encima hay que ponerle estos. 'agree': en que parte de los compases se cumple.
struct Harmony {
    std::vector<std::string> loop;
    double agree = 0;
};
Harmony harmonyOf(const std::vector<std::string>& chords, const std::vector<int>& sectionBars);

}  // namespace surge::musicai
