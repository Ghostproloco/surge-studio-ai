#pragma once
#include <utility>
#include "imgui.h"
#include "imgui_internal.h"
#include "ui/mobile/finger.h"
#include "ui/mobile/phone.h"

namespace surge::ui {

// Un cuadro de buscar. Con Intro no se sale de el y se puede seguir escribiendo: si no, la letra siguiente seria un atajo de la cancion. En el telefono, Intro
// esconde el teclado.
inline bool searchBox(const char* id, const char* hint, char* buf, size_t size) {
    ImGuiIO& io = ImGui::GetIO();
    const bool was = std::exchange(io.ConfigInputTextEnterKeepActive, !phone::touch());
    const bool edited = ImGui::InputTextWithHint(id, hint, buf, size);
    io.ConfigInputTextEnterKeepActive = was;
    if (ImGui::IsItemActive() && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)))
        if (ImGuiInputTextState* const st = ImGui::GetInputTextState(ImGui::GetItemID())) st->ClearSelection();   // lo deja todo elegido, y la letra siguiente lo borraria
    return edited;
}

}  // namespace surge::ui
