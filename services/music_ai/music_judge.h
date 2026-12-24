#pragma once
// Oye lo que devuelve la IA de musica y dice si vale: la red no siempre acierta, asi que se le piden varias versiones y se ensena primero la mejor.
//
// Todo son medidas contra la base que hizo SURGE, que es la que sabe el tempo, el tono y los acordes. No dicen si es bonita: eso lo decide quien la oye.
// Funcion pura; menos de un segundo por minuto de musica.
#include <memory>
#include <string>
#include <vector>

#include "engine/audio/audio_buffer.h"
#include "services/beat/beat.h"

namespace surge::musicai {

struct Verdict {
    double beat = 0;       // 0..1: los golpes caen en su sitio (1: tanto como en la base)
    double rhythm = 0;     // 0..1: los golpes son los mismos que los de la base
    double chords = 0;     // 0..1: suenan sus acordes
    double silence = 0;    // segundos seguidos callada donde la base suena
    double highsDb = 0;    // agudos respecto a la base
    double lateMs = 0;     // cuanto va por detras (+) o por delante (-) de la rejilla
    bool clipped = false;
    int score = 0;         // 0..100
    std::vector<std::string> notes;  // "A tempo", "Suena apagada"...
};
// 'base': la misma instrumental, hecha por SURGE, a la misma frecuencia y desde el mismo principio.
Verdict judge(const AudioBuffer& heard, const AudioBuffer& base, const beat::BeatPlan& plan);

// Para volver a tocarla parecida o distinta: cuanto ruido se le echa a la base (lo que pide la red), de 0 (como la base) a 1 (libre).
struct Freedom {
    const char *key, *name, *about;
    double strength;
};
const std::vector<Freedom>& freedoms();
constexpr int kInvented = 3;   // en freedoms(): no toca la de SURGE, se inventa otra con su tempo, su tono y sus partes (freeOrder)

// Lleva lo que devuelve la red al nivel de la base, sin pasarse de 'ceilingDb': asi se comparan las dos sin que gane la que suena mas fuerte.
void matchLevel(AudioBuffer& heard, const AudioBuffer& base, double ceilingDb = -1.0);

// Un bucle se le da dos veces seguidas: asi la red sabe como sigue al volver a empezar...
std::shared_ptr<AudioBuffer> loopTwice(const AudioBuffer& lap, int laps = 2);
void loopMiddle(AudioBuffer& laps, int64_t frames);   // de uno que ha compuesto ella: la segunda vuelta entera, enlazada con lo que sonaba antes de empezar
int lapsFor(double seconds);   // cuantas vueltas de un bucle hay que pedirle: dos, o mas si es tan corto que la red no llega a su minimo
// ...y de las dos vueltas que devuelve sale una de 'frames' muestras que no salta al repetirse: empieza donde acaba la primera y a la mitad pasa a ella, en 30 ms.
void loopOnce(AudioBuffer& laps, int64_t frames);

// Dónde queda en 'now' (0..1) lo que en 'was' iba por 'at'. La versión de la IA dura unos segundos más que la de SURGE: con la misma fracción, al
// cambiar de una a otra la canción saltaba, y más cuanto más adelante.
double samePlace(double at, const AudioBuffer& was, const AudioBuffer& now);

}  // namespace surge::musicai
