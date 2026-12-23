#pragma once
// Reglas de los atajos globales cuando hay (o no) un campo de texto con el foco.
// Sin dependencias de ImGui para poder probarlas.
//
// - Ctrl+Z / Ctrl+Y / Ctrl+Mayus+Z: si se esta escribiendo, son del campo de texto (deshacer el texto);
//   si no, deshacen/rehacen el proyecto.
// - Ctrl+Alt+Z (deshacer) y Ctrl+Alt+Y / Ctrl+Alt+Mayus+Z (rehacer): SIEMPRE son del proyecto, tambien
//   con un campo de texto activo. Es la forma inequivoca de deshacer una operacion musical (por ejemplo,
//   el plan de SURGE PRODUCER) sin salir del cuadro de texto.
// - Ctrl+S guarda siempre (ningun campo de texto usa ese atajo).

namespace surge::ui {

enum class HistoryAction { None, Undo, Redo };

struct KeyState {
    bool textInput = false;  // un campo de texto tiene el foco
    bool ctrl = false, shift = false, alt = false;
    bool z = false, y = false;  // tecla pulsada en este fotograma
};

inline HistoryAction historyShortcut(const KeyState& k) {
    if (!k.ctrl) return HistoryAction::None;
    const bool undoKeys = k.z && !k.shift;
    const bool redoKeys = k.y || (k.z && k.shift);
    if (k.alt) {  // proyecto siempre
        if (undoKeys) return HistoryAction::Undo;
        if (redoKeys) return HistoryAction::Redo;
        return HistoryAction::None;
    }
    if (k.textInput) return HistoryAction::None;  // es del texto
    if (undoKeys) return HistoryAction::Undo;
    if (redoKeys) return HistoryAction::Redo;
    return HistoryAction::None;
}

// Ctrl+S: guardar el proyecto (permitido tambien escribiendo).
inline bool saveShortcut(bool ctrl, bool shift, bool alt, bool s) { return ctrl && !shift && !alt && s; }

// Quien tiene delante el teclado. Una S corta clips y una M los calla: con algo por encima de la cancion no se veria, y nadie
// sabria que ha pasado.
struct KeyFocus {
    bool typing = false;    // un campo de texto, o la conversacion con el asistente
    bool question = false;  // una pregunta que hay que contestar
    bool search = false;    // el buscador de ordenes
    bool menu = false;      // un menu o una lista desplegada
    bool tool = false;      // una ventana suelta: Exportar, Mastering, la cancion desde la letra...
    bool after = false;     // ha dado a Intro en un campo y sigue escribiendo
};
// Las que cambian la cancion: S, M, L, F, Supr, las flechas, Ctrl+A, C, X, V y D.
inline bool songGetsKeys(const KeyFocus& f) { return !f.typing && !f.question && !f.search && !f.menu && !f.tool && !f.after; }
// Reproducir y parar no cambia nada: vale con casi cualquier cosa delante, menos donde se escribe.
inline bool songGetsSpace(const KeyFocus& f) { return !f.typing && !f.search; }

// Se escribe un nombre, se da a Intro y se sigue escribiendo, creyendo que el campo sigue ahi. Mientras no se pare o se pulse el raton, eso no son atajos.
struct AfterEnter {
    double until = 0;
    // 'typed': letras, borrar o suprimir en este fotograma. Verdadero si aun son del texto.
    bool step(double now, bool field, bool enter, bool typed, bool leave) {
        if (leave) return until = 0, false;
        if (field) return until = enter ? now + 1.2 : 0, false;
        if (!typed || now >= until) return false;
        until = now + 1;
        return true;
    }
};

}  // namespace surge::ui
