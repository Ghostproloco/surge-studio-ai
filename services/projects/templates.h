#pragma once
// Pantalla de inicio (1.4): plantillas de proyecto y formato de "hace cuanto" de los recientes.
// Las plantillas solo crean pistas, buses, envios y efectos SURGE: no traen audio ni muestras.

#include <cstdint>
#include <string>

#include "engine/timeline/project.h"

namespace surge::templates {

enum class Kind : int { VocalOverBeat, BeatFromScratch, StemsMix, Podcast, Count };

struct Info {
    const char* key;          // para comandos: "voz", "beat", "stems", "podcast"
    const char* name;
    const char* description;
};
Info info(Kind k);
// Por clave o nombre (sin mayusculas ni acentos). false si no existe.
bool fromKey(const std::string& key, Kind& out);

// Rellena el proyecto (se espera vacio; si no, anade). Devuelve el id de la pista que conviene
// seleccionar al empezar ("" si no se pudo crear nada).
std::string apply(Project& p, Kind k);

// "hace un momento", "hace 5 min", "hace 3 h", "ayer", "hace 4 dias", "hace 3 semanas", "hace 2 meses",
// "hace mas de un ano". Negativo (reloj adelantado) = "hace un momento".
std::string relativeAge(int64_t secondsAgo);

}  // namespace surge::templates
