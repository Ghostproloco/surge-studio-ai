#pragma once
// Estirar, cambiar el tono y dar la vuelta a un clip (1.10). El audio que suena es un medio calculado a partir del
// medio entero del clip; el original no se toca. Aqui solo esta la parte del proyecto: que datos lleva el clip y como
// cambian su sitio, sus fundidos y su afinacion. El calculo esta en services/stretch.
//
// Orden de los medios calculados de un clip: original -> restaurado -> estirado -> afinado.

#include <cstdint>
#include <string>

#include "engine/timeline/project.h"

namespace surge::edit {

constexpr double kStretchMin = 0.25, kStretchMax = 4.0;  // duracion nueva / original
constexpr double kPitchMax = 24.0;                       // semitonos arriba o abajo

// Muestras del medio estirado (las mismas que da stretch::Stretcher).
int64_t stretchedFrames(int64_t sourceFrames, double ratio);
// Id del medio que sale de estos datos: con los mismos datos, el mismo audio. Vacio si no cambian nada.
std::string stretchMediaId(const ClipStretch& s);

// Lo que se le puede pedir a un clip; el resto de ClipStretch lo rellena applyClipStretch.
struct StretchSettings {
    double ratio = 1.0;
    double semitones = 0.0;
    int mode = 0;  // stretch::Mode: 0 ritmo, 1 voz, 2 cinta
    bool reverse = false;
    bool operator==(const StretchSettings&) const = default;
};
StretchSettings stretchSettings(const Clip& c);

// Deja el clip con esos ajustes: el mismo trozo de audio, con su duracion nueva, sus fundidos en proporcion y, si estaba
// afinado, sus notas en su sitio. 'sourceFrames' es la duracion del medio de partida (solo hace falta la primera vez);
// 'analysisHop', pitch::hopFor() del proyecto. El principio del clip no se mueve.
// Un clip MIDI no guarda ajustes: se cambian sus notas (ratio y semitonos son respecto a como esta ahora).
// false si no hay cambio o no se puede.
bool stretchClip(Clip& c, const StretchSettings& next, int64_t sourceFrames, int analysisHop);
bool applyClipStretch(Project& p, const std::string& clipId, const StretchSettings& next, int64_t sourceFrames,
                      int analysisHop);
// El medio del que parte un clip sin contar la afinacion ni el estirado: ahi actua la restauracion.
const std::string& stretchSource(const Clip& c);
// Cambia ese medio (restauracion activada, cambiada o quitada) sin mover el clip.
void setBaseMedia(Clip& c, const std::string& mediaId);

// Que tramo del medio de partida (stretchSource) suena entre dos puntos de la linea temporal dentro del clip.
struct SourceRange {
    int64_t start = 0, length = 0;
};
SourceRange sourceRange(const Clip& c, int64_t from, int64_t to);

}  // namespace surge::edit
