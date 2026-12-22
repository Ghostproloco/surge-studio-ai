#pragma once
// Lo que le falta a una cancion para sonar entera. Un clip sin su audio no da error: suena en silencio, y asi saldria al exportar.

#include <string>
#include <vector>

#include "engine/timeline/project.h"

namespace surge {

struct Unready {
    std::vector<std::string> coming;  // se estan cargando o calculando
    std::vector<std::string> gone;    // no se encuentran
    bool empty() const { return coming.empty() && gone.empty(); }
};

// Entre dos puntos, y solo lo que suena: ni pistas ni clips en silencio.
Unready unready(const Project& p, const MediaPool& pool, int64_t start, int64_t end);

}  // namespace surge
