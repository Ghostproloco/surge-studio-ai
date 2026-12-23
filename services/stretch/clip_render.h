#pragma once
// Calcula el audio de un clip estirado, con otro tono o del reves (engine/timeline/clip_stretch.h dice que datos lleva).

#include <functional>
#include <memory>

#include "engine/audio/audio_buffer.h"
#include "engine/timeline/project.h"

namespace surge::stretch {

// El medio entero, con los mismos canales y frecuencia. nullptr si se cancela (progress devuelve false) o no hay audio.
std::shared_ptr<AudioBuffer> renderClip(const AudioBuffer& source, const ClipStretch& s,
                                        const std::function<bool(float)>& progress = nullptr);

// Que modo le va mejor a un audio: voz si es una voz o una melodia de una nota a la vez; ritmo para lo demas.
// Se decide por el tipo de pista, que es lo que sabe quien la creo.
int modeForRole(TrackRole role);

// Todo el audio de la cancion dura 'factor' veces mas: el tempo ha cambiado con el (edit::scaleTempo mueve lo demas). Devuelve cuantos clips no dan mas de
// si; esos siguen igual.
int scaleAudio(Project& p, const MediaPool& pool, double factor);

}  // namespace surge::stretch
