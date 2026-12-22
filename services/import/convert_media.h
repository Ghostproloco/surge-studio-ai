#pragma once
// Pasar a WAV lo que el programa no lee solo (M4A, AAC, WMA, OGG, el sonido de un video) con lo que trae el sistema.
// Windows: Media Foundation, que viene con Windows. En los demas no hay y se usan las herramientas de enlaces.

#include <atomic>
#include <string>

#include "services/util/paths.h"

namespace surge::import {

bool systemConverter();

// WAV a la frecuencia del original, en mono o estereo. 'out' no debe existir. Falso con el motivo en 'error' (una frase);
// si falla o se cancela no deja nada a medias. El original no se toca.
bool convertToWav(const fs::path& in, const fs::path& out, std::string& error, std::atomic<double>* progress = nullptr,
                  const std::atomic<bool>* cancel = nullptr);

}  // namespace surge::import
