#pragma once
// Edicion de notas de un clip MIDI (piano roll). Funciones puras sobre el modelo:
// validan, limitan y no reservan nada fuera del propio clip.
//
// Las notas se identifican por su indice en clip.notes. Ninguna operacion salvo
// deleteNotes cambia el orden, asi la seleccion de la interfaz sigue siendo valida.

#include <cstdint>
#include <vector>

#include "engine/timeline/project.h"

namespace surge::midi {

constexpr int64_t kMinNoteLength = 16;  // muestras

// Posicion absoluta (linea temporal) del origen del clip, donde las notas valen 0.
inline int64_t clipOrigin(const Clip& c) { return c.start - c.offset; }

// Anade una nota (limitada a rangos validos). Devuelve su indice.
int addNote(Clip& c, MidiNote n);
// Borra las notas indicadas (indices repetidos o fuera de rango se ignoran).
int deleteNotes(Clip& c, std::vector<int> idx);
// Mueve las notas 'dt' muestras y 'dpitch' semitonos. El desplazamiento se limita para que
// todas sigan dentro del rango (inicio >= 0, nota 0..127) y se muevan igual.
bool moveNotes(Clip& c, const std::vector<int>& idx, int64_t dt, int dpitch);
// Cambia la duracion en 'dlen' muestras (minimo kMinNoteLength).
bool resizeNotes(Clip& c, const std::vector<int>& idx, int64_t dlen);
// Pone la velocidad (1..127) o la cambia en 'delta'.
bool setVelocity(Clip& c, const std::vector<int>& idx, int velocity);
bool addVelocity(Clip& c, const std::vector<int>& idx, int delta);
// Pinta la velocidad por la linea que va de (t0, v0) a (t1, v1): la coge cada nota que empieza en ese trozo, o a menos de 'near' muestras de el (para no
// exigir punteria). Si 'only' no esta vacia, solo esas. Las posiciones son relativas al origen.
bool paintVelocity(Clip& c, const std::vector<int>& only, int64_t t0, float v0, int64_t t1, float v1, int64_t near);
// Cuantiza el inicio a la rejilla 'grid' (muestras) de la linea temporal conservando la
// duracion; con 'ends' tambien el final (minimo una celda). 'strength' 0..1 acerca solo una parte. Devuelve cuantas notas cambiaron.
int quantizeNotes(Clip& c, const std::vector<int>& idx, int64_t grid, float strength = 1.0f, bool ends = false);
// Indices de las notas que tocan el rectangulo [t0,t1) x [p0,p1] (posiciones relativas al origen).
std::vector<int> notesInRect(const Clip& c, int64_t t0, int64_t t1, int p0, int p1);
// Nota bajo el punto (la de encima si se solapan; -1 si ninguna).
int noteAt(const Clip& c, int64_t t, int pitch);
// Todos los indices.
std::vector<int> allNotes(const Clip& c);
// Notas que suenan del clip, en posiciones absolutas, cortadas al final del clip.
struct AbsNote {
    int64_t start, end;
    int pitch, velocity;
    std::string text{};
};
std::vector<AbsNote> audibleNotes(const Clip& c);
// Ajusta la duracion del clip para que quepan todas sus notas (minimo 'minLength').
void fitClipToNotes(Clip& c, int64_t minLength);

}  // namespace surge::midi
