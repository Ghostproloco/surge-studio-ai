#pragma once
// SURGE TUNE: analisis y calculo de la version afinada de un clip (sin interfaz).
// La region afinada es [sourceOffset, sourceOffset + length) del medio original.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "dsp/pitch/pitch.h"
#include "engine/audio/audio_buffer.h"
#include "engine/timeline/project.h"

namespace surge::tune {

// Mezcla mono de una region (la parte fuera del audio cuenta como silencio).
std::vector<float> monoRegion(const AudioBuffer& src, int64_t offset, int64_t length);

struct Analysis {
    pitch::Track track;
    std::vector<pitch::Note> notes;
    pitch::KeyGuess key;
};
// Detecta la altura y las notas de la region. false si se cancela.
bool analyzeRegion(const AudioBuffer& src, int64_t offset, int64_t length, Analysis& out,
                   const std::function<bool(float)>& progress = nullptr);

std::vector<TuneNote> toTuneNotes(const std::vector<pitch::Note>& notes);
std::vector<pitch::Note> toPitchNotes(const std::vector<TuneNote>& notes);

// Desplazamiento (semitonos por analisis) que piden los datos de afinacion.
std::vector<float> shiftCurve(const pitch::Track& track, const ClipTune& tu);

// Id del medio afinado que corresponde a estos datos: depende solo de lo que cambia el
// sonido (original, region, cantidad, aplanado, transicion y notas), no de la tonalidad.
// Dos clips con los mismos datos comparten audio; deshacer vuelve a un id ya calculado.
std::string tuneMediaId(const ClipTune& tu);

// Calcula el audio afinado de la region (mismos canales y frecuencia que el original).
// 'track' es el analisis de esa misma region; si es nullptr se vuelve a analizar.
// nullptr si se cancela o si la region esta vacia.
std::shared_ptr<AudioBuffer> renderTuned(const AudioBuffer& src, const ClipTune& tu,
                                         const pitch::Track* track = nullptr,
                                         const std::function<bool(float)>& progress = nullptr);

}  // namespace surge::tune
