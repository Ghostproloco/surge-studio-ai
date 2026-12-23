#pragma once
#include "imgui_internal.h"

namespace surge::fx {
extern void (*onItemAdd)(ImGuiContext*, ImGuiID, const ImRect&, const ImGuiLastItemData*);
extern void (*onItemInfo)(ImGuiContext*, ImGuiID, ImGuiItemStatusFlags);
// Al abrir y al cerrar cada ventana (parche propio de imgui.cpp). Los usa ui/mobile.
extern void (*beforeWindow)(const char* name, ImGuiWindowFlags);
extern void (*afterWindow)(ImGuiWindow*);
extern void (*endingWindow)(ImGuiWindow*);
}  // namespace surge::fx
