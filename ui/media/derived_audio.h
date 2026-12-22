#pragma once
// Audio calculado a partir de otro (afinado, restaurado, estirado). Cada version es un medio con un id que sale de su
// contenido: con los mismos ajustes, el mismo id. Se calcula en segundo plano y solo se escribe en disco al guardar;
// si falta (se deshizo, se borro el archivo) se vuelve a calcular desde el original.

#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>

namespace surge {

struct DerivedAudio {
    int session = 0;                       // cambia al cerrar el proyecto: los trabajos viejos se descartan
    std::set<std::string> rendering, failed;
    std::map<std::string, std::shared_ptr<std::atomic<float>>> progress;
    std::deque<std::string> order;         // calculados en esta sesion, del mas viejo al mas nuevo

    void reset() {
        const int next = session + 1;
        *this = DerivedAudio();
        session = next;
    }
    float progressOf(const std::string& id) const {
        const auto it = progress.find(id);
        return it != progress.end() ? it->second->load() : 0.0f;
    }
};

}  // namespace surge
