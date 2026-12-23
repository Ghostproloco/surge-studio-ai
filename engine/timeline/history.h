#pragma once
// Historial de deshacer/rehacer basado en instantaneas del modelo.
// El modelo no contiene audio, por lo que cada instantanea ocupa poco.
// Limite configurable (por defecto 500 pasos).

#include <deque>
#include <string>

#include "engine/timeline/project.h"

namespace surge {

class History {
public:
    explicit History(size_t limit = 500) : limit_(limit) {}

    // Guardar el estado ANTERIOR a una modificacion.
    void push(const Project& before, const std::string& label);
    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }
    // Devuelve false si no hay nada; 'current' pasa a ser el estado restaurado.
    bool undo(Project& current, std::string* label = nullptr);
    bool redo(Project& current, std::string* label = nullptr);
    // Anula el ultimo push (una edicion que fallo a medias): vuelve al estado guardado sin dejar rehacer.
    bool cancelLast(Project& current);
    void clear();
    void setName(const std::string& name);  // la cancion se llama asi desde ahora: deshacer no le devuelve el nombre de otra
    const std::string& undoLabel() const;
    const std::string& redoLabel() const;
    size_t undoCount() const { return undo_.size(); }
    // Cada paso tiene su numero, que no se repite: el del ultimo (0: ninguno), y si uno sigue hecho.
    uint64_t topId() const { return undo_.empty() ? 0 : undo_.back().id; }
    bool has(uint64_t id) const;
    // Lista de etiquetas (la mas reciente al final) para el panel Historial.
    std::deque<std::string> labels() const;

private:
    struct Entry {
        Project state;
        std::string label;
        uint64_t id = 0;
    };
    uint64_t last_ = 0;
    std::deque<Entry> undo_, redo_;
    size_t limit_;
};

}  // namespace surge
