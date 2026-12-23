#pragma once
// Edicion del TIEMPO de toda la cancion a la vez (todas las pistas): insertar y borrar tiempo, copiar, duplicar y mover
// un tramo con todo lo que tiene dentro, y cambiar el tempo moviendo la cancion con el. Es la base de las secciones, de
// "borrar cerrando el hueco" y de "el tempo mueve la cancion".
//
// Que viaja con el tramo: clips (audio y MIDI, con sus tomas, afinacion y restauracion), automatizacion de volumen,
// panorama y efectos, marcadores, letra, region de loop y de pinchazo. Son funciones puras sobre Project, sin audio ni
// hilos; el paso de deshacer lo pone quien llama (App::beginEdit / endEdit).

#include <functional>
#include <string>
#include <vector>

#include "engine/timeline/project.h"

namespace surge::edit {

constexpr double kSeamXfadeSec = 0.010;  // cruce en las uniones nuevas (el mismo de App para el comping)
constexpr double kAutoStepSec = 0.005;   // un salto de automatizacion se escribe como una rampa de 5 ms
constexpr double kSpillBeats = 2.0;      // una frase que se sale menos que esto de su tramo no se corta

// Divide en 'at' los clips de todas las pistas que lo cruzan. No divide una frase que solo se sale un poco (hasta
// kSpillBeats y hasta la cuarta parte de su duracion): esa va entera con el tramo donde esta casi toda. Devuelve
// cuantos divide.
int splitAllAt(Project& p, int64_t at);

// Se llama antes de insertar, quitar, copiar o mover tiempo, con los sitios por donde se va a cortar. Lo pone el programa al abrirse: una voz es un solo clip
// que ocupa la cancion, y aqui se parte entre frase y frase (song::cutByParts) para que cada una se vaya entera con su parte, tambien si entra antes de su
// compas.
extern std::function<void(Project&, const std::vector<int64_t>& at)> beforeTimeEdit;
// Y despues, con las uniones que han quedado: ahi se pueden montar el final de una frase y el principio de otra (song::joinByParts).
extern std::function<void(Project&, const std::vector<int64_t>& at)> afterTimeEdit;
// Y antes de quitar un trozo (al mover no, que solo cambia de sitio): los clips que se van con el, y de que pista son. Ahi se guarda lo que haya grabado la
// persona (song::keepCut).
extern std::function<void(Project&, const std::vector<std::pair<std::string, Clip>>& gone)> beforeTimeDelete;
// La pista donde queda, callada, la voz de los versos que ya no estan. Si no cabe todo en una, otra: «Versos quitados 2». No es de ninguna parte.
constexpr const char* kAsideTrack = "Versos quitados";
bool setAside(const Project& p, const Track& t);
// Lo que se adelanta a 'at' lo que ya es de despues: una voz que coge carrerilla. 0 si nada.
int64_t leadIn(const Project& p, int64_t at);

// Abre un hueco de 'len' muestras en 'at'.
bool insertTime(Project& p, int64_t at, int64_t len);
// Quita [from, to) y acerca todo lo de despues. Donde quedan pegados dos trozos de audio que no eran seguidos hay un
// cruce de kSeamXfadeSec (si el proyecto tiene los crossfades automaticos activados). Igual al duplicar y al mover.
bool deleteTime(Project& p, int64_t from, int64_t to);

// Copia de un tramo; las posiciones son relativas a su principio.
struct TimeRange {
    struct Lane {
        std::string target;  // "" = volumen; si no, ParamLane::target
        std::vector<AutoPoint> points;
    };
    struct Content {
        std::string trackId;
        std::vector<Clip> clips;
        std::vector<Lane> lanes;
    };
    int64_t length = 0;
    std::vector<Content> tracks;
    std::vector<Marker> markers;
    std::vector<LyricLine> lyrics;
};
TimeRange copyTime(const Project& p, int64_t from, int64_t to);
// Pega el tramo en 'at'; el hueco ya tiene que existir (insertTime). 'newIds': ids nuevos para clips, marcadores y
// grupos de tomas (al duplicar); falso al mover. Devuelve los ids de los clips pegados.
std::vector<std::string> pasteTime(Project& p, const TimeRange& r, int64_t at, bool newIds);

// Copia [from, to) en 'at' y desplaza lo que habia. Devuelve los clips nuevos (vacio si no se pudo).
std::vector<std::string> duplicateTime(Project& p, int64_t from, int64_t to, int64_t at);
// Lleva [from, to) a 'dest' (posicion en la cancion ANTES de mover). false si 'dest' cae dentro del propio tramo.
bool moveTime(Project& p, int64_t from, int64_t to, int64_t dest);

// Cambia el tempo y mueve con el todo lo que esta en la linea de tiempo: inicio de los clips de audio (su duracion no
// cambia), clips MIDI con sus notas, automatizacion, marcadores, letra, loop, pinchazo y donde empiezan la instrumental y
// la cancion hechas en SURGE. Cada posicion se calcula desde la que tenia, redondeada una sola vez. false si el tempo no
// cambia o no es valido.
bool scaleTempo(Project& p, double newBpm);

}  // namespace surge::edit
