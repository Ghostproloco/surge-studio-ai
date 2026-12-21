#pragma once
// Restauracion de un clip (fase 8): calcula la version limpia de todo su medio original
// (sin interfaz). Orden: saturacion, clics, zumbido y ruido.

#include <functional>
#include <memory>
#include <string>

#include "engine/audio/audio_buffer.h"
#include "engine/timeline/project.h"

namespace surge::restore {

// Id del medio restaurado: depende solo del original y de los ajustes que cambian el sonido.
std::string restoreMediaId(const ClipRestore& r);

struct Report {
    int clicks = 0;     // clics reparados (suma de canales)
    int clipRuns = 0;   // tramos recortados reconstruidos
    int64_t clipSamples = 0;
};

// Calcula el audio restaurado (mismos canales, frecuencia y duracion que el original).
// nullptr si se cancela o el original esta vacio.
std::shared_ptr<AudioBuffer> renderRestored(const AudioBuffer& src, const ClipRestore& r, Report* report = nullptr,
                                            const std::function<bool(float)>& progress = nullptr);

// Zumbido de red que se oye en el medio (0, 50 o 60), sobre la mezcla mono.
int detectHumIn(const AudioBuffer& src);

}  // namespace surge::restore
