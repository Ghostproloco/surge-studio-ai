#pragma once
// Reglas musicales para mover y repetir clips con el raton o el teclado. Funciones puras, en muestras.

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "engine/timeline/project.h"

namespace surge::edit {

// Donde queda un clip que empieza en 'start' y se arrastra 'delta' muestras con el iman puesto (paso 'grid').
// Un clip que ya empieza en la cuadricula sigue en ella. Uno que no (una voz que entra un poco antes del compas)
// se mueve pasos enteros y conserva su sitio dentro del compas; solo se pega a una linea si el raton lo deja a menos de
// 'magnet' muestras de ella (0 = nunca). Alt o "sin iman": no se llama, vale start + delta.
int64_t snapMove(int64_t start, int64_t delta, double grid, double magnet);

// Donde poner un clip para que su musica vaya con la cuadricula. 'fileStart' es donde cae ahora el principio de su
// archivo y 'down' cuanto tarda en llegar su primer compas (ya a la velocidad del clip). Si el archivo empieza justo en
// un tiempo (un bucle), ese principio va al tiempo mas cercano: un bucle bien puesto no se mueve. Si trae entrada, su
// primer compas va al compas mas cercano. Devuelve lo que hay que sumar al clip, que nunca lo saca por la izquierda.
int64_t alignToGrid(int64_t clipStart, int64_t fileStart, double down, double beat, double bar, int sampleRate);

// Por cuanto hay que multiplicar la duracion de un audio a 'from' BPM para que vaya a 'to'. El mismo tempo escrito al
// doble o a la mitad suena igual, asi que se elige el que menos deforma el audio (entre 0,71 y 1,41).
double tempoRatio(double from, double to);

// Los audios que van con el tempo de la cancion y los que no se sabe. Se sabe si ya se estiraron para eso, si los ha cantado el programa, si su ritmo es el
// de la cancion o si su archivo entero mide compases justos, que es lo que hace un bucle. Un golpe suelto no tiene tempo: con moverlo basta, y no sale en
// ninguna de las dos. 'source' dice lo que dura el archivo de un clip y su ritmo (medido o escrito en su nombre; 0 = no se sabe).
struct Source {
    int64_t frames = 0;
    double bpm = 0;
    bool named = false;              // el ritmo lo dice su nombre: no es una medida
};
struct Paces {
    std::vector<std::string> follow, unknown;
};
Paces paces(const Project& p, const std::function<Source(const Clip&)>& source);
// Escribir otro tempo, ¿es pedir otra velocidad o corregir la medida? Es corregirla si no hay notas ni nada estirado y se pasa al doble o a la mitad (el audio
// cae en los mismos golpes), o si el tempo lo puso el programa al oir un solo audio que no lo confirma: ni lo lleva en el nombre ni mide compases justos.
bool correctsTempo(const Project& p, double bpm, const Paces& pace, const std::function<Source(const Clip&)>& source);

// Cada cuanto se repite un clip de 'length' muestras (Ctrl+D, tirar del borde, "repetir N veces") para que la copia
// caiga a tempo. Casi un compas o mas: compases enteros; mas corto: pasos de 'grid'. La cola que se sale un poco (hasta
// un tiempo, sin pasar de la cuarta parte del clip) no cuenta: una frase de 8 compases y pico se repite cada 8.
int64_t repeatPeriod(int64_t length, double beat, double bar, double grid);

// Pone 'times' copias de esos clips, una detras de otra cada 'period' muestras. Devuelve los clips nuevos, en orden.
std::vector<std::string> repeatClips(Project& p, const std::vector<std::string>& ids, int times, int64_t period);

}  // namespace surge::edit
