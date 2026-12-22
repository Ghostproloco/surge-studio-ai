#pragma once
// Lo que hace falta para pedir un audio calculado a partir de otro (App::derivedReady).

#include <functional>
#include <string>

#include "services/jobs/remote_voice.h"

namespace surge {

struct DerivedRequest {
    std::string id, sourceId;
    std::string label;      // tarea en curso; detras va el nombre del audio
    std::string suffix;     // "_afinado": nombre del archivo nuevo
    std::string failed;     // aviso si no se puede; detras va el nombre
    size_t keepUnused = 0;  // versiones sin uso que se guardan en memoria para deshacer sin esperar
    remote::Recipe how;     // que hay que hacerle
    std::function<void(const restore::Report&)> done;  // en el hilo de interfaz, con el audio ya puesto (opcional)
};

}  // namespace surge
