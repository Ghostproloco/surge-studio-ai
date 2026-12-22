#pragma once
// Reglas musicales para mover y repetir clips con el raton o el teclado. Funciones puras, en muestras.

#include <cstdint>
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

// Cada cuanto se repite un clip de 'length' muestras (Ctrl+D, tirar del borde, "repetir N veces") para que la copia
// caiga a tempo. Casi un compas o mas: compases enteros; mas corto: pasos de 'grid'. La cola que se sale un poco (hasta
// un tiempo, sin pasar de la cuarta parte del clip) no cuenta: una frase de 8 compases y pico se repite cada 8.
int64_t repeatPeriod(int64_t length, double beat, double bar, double grid);

// Pone 'times' copias de esos clips, una detras de otra cada 'period' muestras. Devuelve los clips nuevos, en orden.
std::vector<std::string> repeatClips(Project& p, const std::vector<std::string>& ids, int times, int64_t period);

}  // namespace surge::edit
