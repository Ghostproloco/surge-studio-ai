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

}  // namespace surge::ui
