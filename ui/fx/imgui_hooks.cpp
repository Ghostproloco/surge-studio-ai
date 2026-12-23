// Puente entre ImGui y ui/fx. Dear ImGui, compilado con IMGUI_ENABLE_TEST_ENGINE, avisa de cada control
// (rectangulo y estado). Es el unico punto comun a todos los botones, pestanas, menus y campos. Vive en la
// biblioteca surge_imgui para que las pruebas enlacen aunque no usen la interfaz: sin destino no hace nada.
#include "imgui.h"
#include "imgui_internal.h"
#include "ui/fx/imgui_hooks.h"

namespace surge::fx {
void (*onItemAdd)(ImGuiContext*, ImGuiID, const ImRect&, const ImGuiLastItemData*) = nullptr;
void (*onItemInfo)(ImGuiContext*, ImGuiID, ImGuiItemStatusFlags) = nullptr;
void (*beforeWindow)(const char*, ImGuiWindowFlags) = nullptr;
void (*afterWindow)(ImGuiWindow*) = nullptr;
void (*endingWindow)(ImGuiWindow*) = nullptr;
}  // namespace surge::fx

void ImGuiTestEngineHook_ItemAdd(ImGuiContext* ctx, ImGuiID id, const ImRect& bb, const ImGuiLastItemData* data) {
    if (surge::fx::onItemAdd) surge::fx::onItemAdd(ctx, id, bb, data);
}
void ImGuiTestEngineHook_ItemInfo(ImGuiContext* ctx, ImGuiID id, const char*, ImGuiItemStatusFlags flags) {
    if (surge::fx::onItemInfo) surge::fx::onItemInfo(ctx, id, flags);
}
void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...) {}
const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext*, ImGuiID) { return nullptr; }

void ImGuiSurgeHook_BeforeBegin(const char* name, ImGuiWindowFlags flags) {
    if (surge::fx::beforeWindow) surge::fx::beforeWindow(name, flags);
}
void ImGuiSurgeHook_AfterBegin(ImGuiWindow* window) {
    if (surge::fx::afterWindow) surge::fx::afterWindow(window);
}
void ImGuiSurgeHook_BeforeEnd(ImGuiWindow* window) {
    if (surge::fx::endingWindow) surge::fx::endingWindow(window);
}
