#pragma once
#include "imgui_internal.h"

namespace surge::fx {
extern void (*onItemAdd)(ImGuiContext*, ImGuiID, const ImRect&, const ImGuiLastItemData*);
extern void (*onItemInfo)(ImGuiContext*, ImGuiID, ImGuiItemStatusFlags);
}  // namespace surge::fx
