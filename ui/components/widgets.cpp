#include "ui/components/widgets.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <utility>

#include "imgui_internal.h"
#include "ui/fx/fx.h"
#include "ui/mobile/finger.h"
#include "ui/mobile/phone.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"

namespace surge::ui {

using namespace surge::theme;

static ImVec2 operator+(ImVec2 a, ImVec2 b) { return ImVec2(a.x + b.x, a.y + b.y); }

float tap(float px) { return phone::touch() ? std::max(px, 44 * ImGui::GetFontSize() / 15.0f) : px; }

void drawIcon(ImDrawList* dl, Icon icon, ImVec2 c, float s, ImU32 color) {
    const float h = s * 0.5f;
    const float t = std::max(1.0f, s * 0.11f);  // grosor de trazo
    switch (icon) {
        case Icon::Play:
            dl->AddTriangleFilled(c + ImVec2(-h * 0.55f, -h * 0.7f), c + ImVec2(-h * 0.55f, h * 0.7f),
                                  c + ImVec2(h * 0.75f, 0), color);
            break;
        case Icon::Pause:
            dl->AddRectFilled(c + ImVec2(-h * 0.6f, -h * 0.65f), c + ImVec2(-h * 0.15f, h * 0.65f), color, 1.0f);
            dl->AddRectFilled(c + ImVec2(h * 0.15f, -h * 0.65f), c + ImVec2(h * 0.6f, h * 0.65f), color, 1.0f);
            break;
        case Icon::Stop:
            dl->AddRectFilled(c + ImVec2(-h * 0.58f, -h * 0.58f), c + ImVec2(h * 0.58f, h * 0.58f), color, 1.5f);
            break;
        case Icon::Record:
            dl->AddCircleFilled(c, h * 0.62f, color, 24);
            break;
        case Icon::ToStart:
            dl->AddRectFilled(c + ImVec2(-h * 0.7f, -h * 0.6f), c + ImVec2(-h * 0.45f, h * 0.6f), color);
            dl->AddTriangleFilled(c + ImVec2(h * 0.65f, -h * 0.6f), c + ImVec2(h * 0.65f, h * 0.6f),
                                  c + ImVec2(-h * 0.4f, 0), color);
            break;
        case Icon::Back:
            dl->AddTriangleFilled(c + ImVec2(0, -h * 0.55f), c + ImVec2(0, h * 0.55f), c + ImVec2(-h * 0.75f, 0), color);
            dl->AddTriangleFilled(c + ImVec2(h * 0.75f, -h * 0.55f), c + ImVec2(h * 0.75f, h * 0.55f), c + ImVec2(0, 0),
                                  color);
            break;
        case Icon::Forward:
            dl->AddTriangleFilled(c + ImVec2(0, -h * 0.55f), c + ImVec2(0, h * 0.55f), c + ImVec2(h * 0.75f, 0), color);
            dl->AddTriangleFilled(c + ImVec2(-h * 0.75f, -h * 0.55f), c + ImVec2(-h * 0.75f, h * 0.55f), c, color);
            break;
        case Icon::Loop: {
            const float r = h * 0.55f;
            dl->PathArcTo(c, r, 3.14159f * 0.15f, 3.14159f * 0.95f, 12);
            dl->PathStroke(color, 0, t);
            dl->PathArcTo(c, r, 3.14159f * 1.15f, 3.14159f * 1.95f, 12);
            dl->PathStroke(color, 0, t);
            ImVec2 a1 = c + ImVec2(-r, 0), a2 = c + ImVec2(r, 0);
            dl->AddTriangleFilled(a1 + ImVec2(-h * 0.22f, -h * 0.1f), a1 + ImVec2(h * 0.22f, -h * 0.1f),
                                  a1 + ImVec2(0, h * 0.25f), color);
            dl->AddTriangleFilled(a2 + ImVec2(-h * 0.22f, h * 0.1f), a2 + ImVec2(h * 0.22f, h * 0.1f),
                                  a2 + ImVec2(0, -h * 0.25f), color);
            break;
        }
        case Icon::Metronome:
            dl->AddTriangle(c + ImVec2(-h * 0.5f, h * 0.65f), c + ImVec2(h * 0.5f, h * 0.65f), c + ImVec2(0, -h * 0.7f),
                            color, t);
            dl->AddLine(c + ImVec2(0, h * 0.4f), c + ImVec2(h * 0.45f, -h * 0.45f), color, t);
            break;
        case Icon::Undo:
        case Icon::Redo: {
            const float dir = icon == Icon::Undo ? 1.0f : -1.0f;
            const float r = h * 0.5f;
            ImVec2 cc = c + ImVec2(0, h * 0.1f);
            if (icon == Icon::Undo)
                dl->PathArcTo(cc, r, -3.14159f * 0.9f, 3.14159f * 0.5f, 14);
            else
                dl->PathArcTo(cc, r, 3.14159f * 0.5f, 3.14159f * 1.9f, 14);
            dl->PathStroke(color, 0, t);
            ImVec2 tip = cc + ImVec2(-r * 0.95f * dir, -r * 0.3f);
            dl->AddTriangleFilled(tip + ImVec2(-h * 0.25f * dir, 0), tip + ImVec2(h * 0.25f * dir, -h * 0.05f),
                                  tip + ImVec2(0, -h * 0.4f), color);
            break;
        }
        case Icon::Save:
            dl->AddRect(c + ImVec2(-h * 0.6f, -h * 0.6f), c + ImVec2(h * 0.6f, h * 0.6f), color, 1.5f, 0, t);
            dl->AddRectFilled(c + ImVec2(-h * 0.32f, -h * 0.6f), c + ImVec2(h * 0.32f, -h * 0.15f), color);
            dl->AddRectFilled(c + ImVec2(-h * 0.35f, h * 0.15f), c + ImVec2(h * 0.35f, h * 0.45f), color);
            break;
        case Icon::Export:
            dl->AddLine(c + ImVec2(0, h * 0.3f), c + ImVec2(0, -h * 0.65f), color, t);
            dl->AddTriangleFilled(c + ImVec2(-h * 0.35f, -h * 0.3f), c + ImVec2(h * 0.35f, -h * 0.3f),
                                  c + ImVec2(0, -h * 0.75f), color);
            dl->AddLine(c + ImVec2(-h * 0.6f, h * 0.1f), c + ImVec2(-h * 0.6f, h * 0.6f), color, t);
            dl->AddLine(c + ImVec2(-h * 0.6f, h * 0.6f), c + ImVec2(h * 0.6f, h * 0.6f), color, t);
            dl->AddLine(c + ImVec2(h * 0.6f, h * 0.6f), c + ImVec2(h * 0.6f, h * 0.1f), color, t);
            break;
        case Icon::Folder:
            dl->AddRectFilled(c + ImVec2(-h * 0.7f, -h * 0.5f), c + ImVec2(-h * 0.1f, -h * 0.25f), color, 1.0f);
            dl->AddRectFilled(c + ImVec2(-h * 0.7f, -h * 0.3f), c + ImVec2(h * 0.7f, h * 0.55f), color, 1.5f);
            break;
        case Icon::File:
            dl->AddRect(c + ImVec2(-h * 0.5f, -h * 0.65f), c + ImVec2(h * 0.5f, h * 0.65f), color, 1.0f, 0, t);
            for (int i = 0; i < 3; ++i) {
                const float x = (i - 1) * h * 0.24f, y = (i == 1 ? 0.36f : 0.2f) * h;
                dl->AddLine(c + ImVec2(x, -y), c + ImVec2(x, y), color, std::max(1.0f, t * 0.8f));
            }
            break;
        case Icon::Wave: {
            const float hs[] = {0.22f, 0.5f, 0.75f, 0.4f, 0.24f}, w = std::max(0.9f, h * 0.085f);
            for (int i = 0; i < 5; ++i) {
                const float x = (i - 2) * h * 0.33f, y = hs[i] * h;
                dl->AddRectFilled(c + ImVec2(x - w, -y), c + ImVec2(x + w, y), color, w);
            }
            break;
        }
        case Icon::Download:
            dl->AddLine(c + ImVec2(0, -h * 0.68f), c + ImVec2(0, h * 0.05f), color, t * 1.2f);
            dl->AddTriangleFilled(c + ImVec2(-h * 0.38f, -h * 0.08f), c + ImVec2(h * 0.38f, -h * 0.08f), c + ImVec2(0, h * 0.36f), color);
            dl->AddLine(c + ImVec2(-h * 0.6f, h * 0.62f), c + ImVec2(h * 0.6f, h * 0.62f), color, t * 1.2f);
            break;
        case Icon::Plus:
            dl->AddLine(c + ImVec2(-h * 0.55f, 0), c + ImVec2(h * 0.55f, 0), color, t * 1.2f);
            dl->AddLine(c + ImVec2(0, -h * 0.55f), c + ImVec2(0, h * 0.55f), color, t * 1.2f);
            break;
        case Icon::Mic:
            dl->AddRectFilled(c + ImVec2(-h * 0.22f, -h * 0.7f), c + ImVec2(h * 0.22f, h * 0.15f), color, h * 0.22f);
            dl->PathArcTo(c + ImVec2(0, -h * 0.05f), h * 0.42f, 0.0f, 3.14159f, 12);
            dl->PathStroke(color, 0, t);
            dl->AddLine(c + ImVec2(0, h * 0.38f), c + ImVec2(0, h * 0.7f), color, t);
            break;
        case Icon::Spark: {
            const float r1 = h * 0.75f, r2 = h * 0.2f;
            ImVec2 pts[8];
            for (int i = 0; i < 8; ++i) {
                float a = i * 3.14159f / 4.0f - 3.14159f / 2.0f;
                float r = (i % 2 == 0) ? r1 : r2;
                pts[i] = c + ImVec2(std::cos(a) * r, std::sin(a) * r);
            }
            dl->AddConvexPolyFilled(pts, 8, color);
            break;
        }
        case Icon::Search:
            dl->AddCircle(c + ImVec2(-h * 0.12f, -h * 0.12f), h * 0.42f, color, 16, t);
            dl->AddLine(c + ImVec2(h * 0.2f, h * 0.2f), c + ImVec2(h * 0.62f, h * 0.62f), color, t * 1.3f);
            break;
        case Icon::Gear:
            dl->AddCircle(c, h * 0.35f, color, 16, t);
            for (int i = 0; i < 8; ++i) {
                float a = i * 3.14159f / 4.0f;
                dl->AddLine(c + ImVec2(std::cos(a) * h * 0.45f, std::sin(a) * h * 0.45f),
                            c + ImVec2(std::cos(a) * h * 0.68f, std::sin(a) * h * 0.68f), color, t * 1.4f);
            }
            break;
        case Icon::Up:
            dl->AddTriangleFilled(c + ImVec2(-h * 0.55f, h * 0.3f), c + ImVec2(h * 0.55f, h * 0.3f),
                                  c + ImVec2(0, -h * 0.45f), color);
            break;
        case Icon::Down:
            dl->AddTriangleFilled(c + ImVec2(-h * 0.55f, -h * 0.3f), c + ImVec2(0, h * 0.45f), c + ImVec2(h * 0.55f, -h * 0.3f), color);
            break;
        case Icon::Pencil:
            dl->AddQuadFilled(c + ImVec2(h * 0.30f, -h * 0.66f), c + ImVec2(h * 0.66f, -h * 0.30f), c + ImVec2(-h * 0.24f, h * 0.60f), c + ImVec2(-h * 0.60f, h * 0.24f), color);
            dl->AddTriangleFilled(c + ImVec2(-h * 0.66f, h * 0.34f), c + ImVec2(-h * 0.34f, h * 0.66f), c + ImVec2(-h * 0.76f, h * 0.76f), color);
            break;
        case Icon::Share:
            dl->AddLine(c + ImVec2(0, -h * 0.72f), c + ImVec2(0, h * 0.22f), color, t * 1.2f);
            dl->AddLine(c + ImVec2(-h * 0.32f, -h * 0.40f), c + ImVec2(0, -h * 0.74f), color, t * 1.2f);
            dl->AddLine(c + ImVec2(h * 0.32f, -h * 0.40f), c + ImVec2(0, -h * 0.74f), color, t * 1.2f);
            dl->AddLine(c + ImVec2(-h * 0.24f, -h * 0.14f), c + ImVec2(-h * 0.52f, -h * 0.14f), color, t * 1.2f);
            dl->AddLine(c + ImVec2(-h * 0.52f, -h * 0.18f), c + ImVec2(-h * 0.52f, h * 0.70f), color, t * 1.2f);
            dl->AddLine(c + ImVec2(-h * 0.56f, h * 0.70f), c + ImVec2(h * 0.56f, h * 0.70f), color, t * 1.2f);
            dl->AddLine(c + ImVec2(h * 0.52f, h * 0.70f), c + ImVec2(h * 0.52f, -h * 0.18f), color, t * 1.2f);
            dl->AddLine(c + ImVec2(h * 0.24f, -h * 0.14f), c + ImVec2(h * 0.52f, -h * 0.14f), color, t * 1.2f);
            break;
        case Icon::Trash:
            dl->AddRect(c + ImVec2(-h * 0.42f, -h * 0.4f), c + ImVec2(h * 0.42f, h * 0.65f), color, 1.0f, 0, t);
            dl->AddLine(c + ImVec2(-h * 0.6f, -h * 0.45f), c + ImVec2(h * 0.6f, -h * 0.45f), color, t);
            dl->AddLine(c + ImVec2(-h * 0.18f, -h * 0.62f), c + ImVec2(h * 0.18f, -h * 0.62f), color, t);
            break;
        case Icon::Scissors:
            dl->AddCircle(c + ImVec2(-h * 0.35f, h * 0.42f), h * 0.2f, color, 12, t);
            dl->AddCircle(c + ImVec2(h * 0.35f, h * 0.42f), h * 0.2f, color, 12, t);
            dl->AddLine(c + ImVec2(-h * 0.22f, h * 0.27f), c + ImVec2(h * 0.4f, -h * 0.65f), color, t);
            dl->AddLine(c + ImVec2(h * 0.22f, h * 0.27f), c + ImVec2(-h * 0.4f, -h * 0.65f), color, t);
            break;
        case Icon::Stretch:  // dos bordes y una flecha que los separa
            for (float d : {-1.0f, 1.0f}) {
                dl->AddLine(c + ImVec2(d * h * 0.78f, -h * 0.55f), c + ImVec2(d * h * 0.78f, h * 0.55f), color, t * 1.2f);
                dl->AddTriangleFilled(c + ImVec2(d * h * 0.58f, 0), c + ImVec2(d * h * 0.22f, -h * 0.3f), c + ImVec2(d * h * 0.22f, h * 0.3f), color);
            }
            dl->AddLine(c + ImVec2(-h * 0.3f, 0), c + ImVec2(h * 0.3f, 0), color, t * 1.2f);
            break;
        case Icon::Repeat:  // un clip y su copia detras, con la flecha hacia ella
            dl->AddLine(c + ImVec2(-h * 0.75f, -h * 0.6f), c + ImVec2(-h * 0.75f, h * 0.6f), color, t * 1.3f);
            dl->AddLine(c + ImVec2(-h * 0.5f, 0), c + ImVec2(h * 0.25f, 0), color, t * 1.3f);
            dl->AddTriangleFilled(c + ImVec2(h * 0.8f, 0), c + ImVec2(h * 0.15f, -h * 0.5f), c + ImVec2(h * 0.15f, h * 0.5f), color);
            break;
        case Icon::Copy:
            dl->AddRect(c + ImVec2(-h * 0.6f, -h * 0.6f), c + ImVec2(h * 0.25f, h * 0.25f), color, 1.0f, 0, t);
            dl->AddRect(c + ImVec2(-h * 0.25f, -h * 0.25f), c + ImVec2(h * 0.6f, h * 0.6f), color, 1.0f, 0, t);
            break;
        case Icon::Mixer:
            for (int i = 0; i < 3; ++i) {
                float x = -h * 0.45f + i * h * 0.45f;
                dl->AddLine(c + ImVec2(x, -h * 0.65f), c + ImVec2(x, h * 0.65f), color, t);
                float y = (i == 0 ? 0.2f : (i == 1 ? -0.3f : 0.4f)) * h;
                dl->AddRectFilled(c + ImVec2(x - h * 0.15f, y - h * 0.1f), c + ImVec2(x + h * 0.15f, y + h * 0.1f), color);
            }
            break;
        case Icon::Keys: {
            // Teclado de piano: cuatro teclas blancas y tres negras.
            const ImVec2 a = c + ImVec2(-h * 0.8f, -h * 0.6f), b = c + ImVec2(h * 0.8f, h * 0.6f);
            dl->AddRect(a, b, color, 1.0f, 0, t);
            for (int i = 1; i < 4; ++i) {
                const float x = a.x + (b.x - a.x) * i / 4.0f;
                dl->AddLine(ImVec2(x, a.y), ImVec2(x, b.y), color, t);
                dl->AddRectFilled(ImVec2(x - h * 0.12f, a.y), ImVec2(x + h * 0.12f, a.y + h * 0.7f), color);
            }
            break;
        }
        case Icon::Playlist:
            for (int i = 0; i < 3; ++i) {
                float y = -h * 0.45f + i * h * 0.45f;
                dl->AddRectFilled(c + ImVec2(-h * 0.65f + i * h * 0.2f, y - h * 0.13f),
                                  c + ImVec2(h * 0.2f + i * h * 0.2f, y + h * 0.13f), color, 1.0f);
            }
            break;
        case Icon::Monitor:
            dl->AddRect(c + ImVec2(-h * 0.65f, -h * 0.5f), c + ImVec2(h * 0.65f, h * 0.35f), color, 1.0f, 0, t);
            dl->AddLine(c + ImVec2(-h * 0.45f, h * 0.05f), c + ImVec2(-h * 0.15f, -h * 0.2f), color, t);
            dl->AddLine(c + ImVec2(-h * 0.15f, -h * 0.2f), c + ImVec2(h * 0.1f, h * 0.0f), color, t);
            dl->AddLine(c + ImVec2(h * 0.1f, h * 0.0f), c + ImVec2(h * 0.45f, -h * 0.3f), color, t);
            dl->AddLine(c + ImVec2(-h * 0.3f, h * 0.62f), c + ImVec2(h * 0.3f, h * 0.62f), color, t);
            break;
        case Icon::Warning:
            dl->AddTriangle(c + ImVec2(0, -h * 0.7f), c + ImVec2(h * 0.7f, h * 0.6f), c + ImVec2(-h * 0.7f, h * 0.6f),
                            color, t);
            dl->AddLine(c + ImVec2(0, -h * 0.25f), c + ImVec2(0, h * 0.15f), color, t);
            dl->AddCircleFilled(c + ImVec2(0, h * 0.38f), t * 0.7f, color);
            break;
        case Icon::Check:
            dl->AddLine(c + ImVec2(-h * 0.55f, 0), c + ImVec2(-h * 0.15f, h * 0.45f), color, t * 1.3f);
            dl->AddLine(c + ImVec2(-h * 0.15f, h * 0.45f), c + ImVec2(h * 0.6f, -h * 0.5f), color, t * 1.3f);
            break;
        case Icon::Cross:
            dl->AddLine(c + ImVec2(-h * 0.45f, -h * 0.45f), c + ImVec2(h * 0.45f, h * 0.45f), color, t * 1.3f);
            dl->AddLine(c + ImVec2(-h * 0.45f, h * 0.45f), c + ImVec2(h * 0.45f, -h * 0.45f), color, t * 1.3f);
            break;
    }
}

bool iconButton(const char* id, Icon icon, float size, bool active, bool disabled, const char* tooltip,
                unsigned activeColor) {
    ImGui::PushID(id);
    ImVec2 pos = ImGui::GetCursorScreenPos();
    ImVec2 sz(size, size);
    if (disabled) ImGui::BeginDisabled();
    bool pressed = ImGui::InvisibleButton("##ib", sz);
    bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
    bool held = ImGui::IsItemActive();
    if (disabled) ImGui::EndDisabled();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    (void)held;
    if (activeColor == 0) activeColor = kViolet;  // sigue el acento elegido
    const ImGuiID iid = ImGui::GetItemID();
    const float hv = fx::hoverOf(iid), pr = fx::pressOf(iid);
    const bool lt = currentPalette().light;
    const float u = size / 26.0f, rnd = 7.0f * u, k = 1.0f - 0.05f * pr;  // se hunde un 5 %
    const ImVec2 cc(pos.x + size * 0.5f, pos.y + size * 0.5f + 0.6f * pr);
    const float hs = size * 0.5f * k;
    const ImVec2 a(cc.x - hs, cc.y - hs), b(cc.x + hs, cc.y + hs);
    if (active && !disabled && fx::light().brightness() > 0) {
        fx::additive(dl);
        fx::glow(dl, a, b, 9.0f * u, col(activeColor, lt ? 0.35f : 0.45f), 7.0f * u);
        fx::normal(dl);
    }
    unsigned bg = active ? mix(kPanelHi, activeColor, 0.30f) : kPanelHi;
    if (disabled) {
        dl->AddRectFilled(a, b, col(mix(kBg, kPanelHi, 0.55f)), rnd);
    } else {
        // Degradado de arriba abajo, canto claro y borde fino: volumen sin adornos.
        fx::gradientV(dl, a, b, mix(bg, 0xFFFFFF, lt ? 0.60f : 0.07f + 0.04f * hv), mix(bg, 0x000000, lt ? 0.02f : 0.12f), rnd);
        dl->AddRect(a, b, col(active ? activeColor : mix(kBorder, kBorderHi, 0.35f + 0.4f * hv), active ? 0.95f : 0.80f), rnd);
    }
    const unsigned fg = disabled ? kTextOff : (active ? mix(activeColor, lt ? 0x000000 : 0xFFFFFF, 0.32f) : kText);
    drawIcon(dl, icon, cc, size * 0.62f * k * (1.0f + 0.05f * hv), col(fg, disabled ? 0.55f : 1.0f));
    if (activeColor != kViolet) fx::tintItem(activeColor);
    if (tooltip && hovered) ImGui::SetItemTooltip("%s", tooltip);
    ImGui::PopID();
    return pressed && !disabled;
}

bool chipButton(const char* label, bool active, unsigned activeColor, ImVec2 size, const char* tooltip) {
    ImGui::PushStyleColor(ImGuiCol_Button, active ? vec(activeColor, 0.9f) : vec(kPanelHi));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? vec(mix(activeColor, 0xFFFFFF, 0.12f)) : vec(mix(kPanelHi, activeColor, 0.18f)));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, active ? vec(activeColor) : vec(mix(kPanelHi, activeColor, 0.35f)));
    ImGui::PushStyleColor(ImGuiCol_Text, active ? vec(textOnAccent()) : vec(kText2));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2, 1));
    bool r = ImGui::Button(label, size);
    fx::tintItem(activeColor);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(4);
    if (tooltip) ImGui::SetItemTooltip("%s", tooltip);
    return r;
}

float faderPosFromDb(float db) {
    if (db <= -120.0f) return 0.0f;
    return std::clamp(std::pow(10.0f, (db - 6.0f) / 40.0f), 0.0f, 1.0f);
}

float faderDbFromPos(float pos) {
    if (pos <= 0.0015f) return -120.0f;  // -inf
    return std::clamp(40.0f * std::log10(pos) + 6.0f, -120.0f, 6.0f);
}

bool faderDb(const char* id, float* db, ImVec2 size, bool* started) {
    ImGui::PushID(id);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##f", size);
    finger::item(finger::Under::SlideY);
    bool changed = false;
    if (started) *started = ImGui::IsItemActivated();
    const float trackTop = p.y + 6, trackBot = p.y + size.y - 6, trackH = trackBot - trackTop;
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
        float pos = faderPosFromDb(*db);
        float speed = ImGui::GetIO().KeyShift ? 0.1f : 1.0f;  // ajuste fino con Mayus
        pos = std::clamp(pos - ImGui::GetIO().MouseDelta.y / trackH * speed, 0.0f, 1.0f);
        *db = faderDbFromPos(pos);
        changed = true;
    }
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        *db = 0.0f;
        changed = true;
        if (started) *started = true;
    }
    if (ImGui::IsItemHovered() && ImGui::GetIO().MouseWheel != 0.0f) {
        if (started) *started = true;
        *db = std::clamp((*db <= -120 ? -60.0f : *db) + ImGui::GetIO().MouseWheel * 0.5f, -120.0f, 6.0f);
        changed = true;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float cx = p.x + size.x * 0.5f;
    const float fs = size.x / 40.0f;
    const bool lt = currentPalette().light;
    dl->AddRectFilled(ImVec2(cx - 3 * fs, trackTop), ImVec2(cx + 3 * fs, trackBot), col(lt ? kPanelHi : displayBg()), 3.0f * fs);
    dl->AddRect(ImVec2(cx - 3 * fs, trackTop), ImVec2(cx + 3 * fs, trackBot), col(kBorder, 0.7f), 3.0f * fs);
    // Marcas de escala.
    for (float m : {6.0f, 0.0f, -6.0f, -12.0f, -24.0f, -48.0f}) {
        float y = trackBot - faderPosFromDb(m) * trackH;
        dl->AddLine(ImVec2(p.x + 2, y), ImVec2(p.x + 7, y), col(m == 0.0f ? kText2 : kBorder));
    }
    float y = trackBot - faderPosFromDb(*db) * trackH;
    const auto& L = fx::light();
    const float br = L.brightness(), turn = p.x / (1400.0f * fs);
    const unsigned lc = br > 0 ? L.colorAt(turn) : kViolet, lc2 = br > 0 ? L.colorAt(turn + 0.14f) : kViolet;
    dl->AddRectFilledMultiColor(ImVec2(cx - 1.6f * fs, y), ImVec2(cx + 1.6f * fs, trackBot - 2), col(lc), col(lc), col(lc2, 0.45f), col(lc2, 0.45f));
    const float hv = fx::hoverOf(ImGui::GetItemID()), pr = ImGui::IsItemActive() ? 1.0f : 0.0f;
    if (br > 0) {
        fx::additive(dl);
        fx::glowDot(dl, ImVec2(cx, y), (18 + 9 * hv + 6 * pr) * fs, col(lc, (0.22f + 0.25f * hv + 0.2f * pr) * br));
        fx::normal(dl);
    }
    // Tapa: sombra, dos caras (luz arriba) y raya de luz.
    const float capH = 21.0f * fs, capW = size.x * 0.64f;
    const ImVec2 ca(cx - capW / 2, y - capH / 2), cb(cx + capW / 2, y + capH / 2);
    dl->AddRectFilled(ImVec2(ca.x, ca.y + 3 * fs), ImVec2(cb.x, cb.y + 3.5f * fs), col(0x000000, lt ? 0.16f : 0.45f), 4.0f * fs);
    const unsigned c0 = lt ? 0xFFFFFF : mix(kPanelHi, kText, 0.22f + 0.08f * hv), c1 = lt ? mix(kPanelHi, kBorder, 0.6f) : mix(kPanelHi, kText, 0.05f + 0.05f * hv);
    fx::gradientV(dl, ca, cb, c0, c1, 4.0f * fs);
    dl->AddRect(ca, cb, col(mix(kBorderHi, kText, 0.20f * hv), 0.9f), 4.0f * fs);
    dl->AddRectFilled(ImVec2(ca.x + 3 * fs, y - 1.2f * fs), ImVec2(cb.x - 3 * fs, y + 1.2f * fs), col(br > 0 ? mix(lc, lt ? 0x000000 : 0xFFFFFF, 0.22f) : kText), 1.2f * fs);
    ImGui::PopID();
    return changed;
}

bool panKnob(const char* id, float* pan, float d, bool* started) {
    ImGui::PushID(id);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##k", ImVec2(d, d));
    finger::item(finger::Under::Grab);
    bool changed = false;
    if (started) *started = ImGui::IsItemActivated();
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
        float speed = ImGui::GetIO().KeyShift ? 0.002f : 0.01f;
        *pan = std::clamp(*pan + (ImGui::GetIO().MouseDelta.x - ImGui::GetIO().MouseDelta.y) * speed, -1.0f, 1.0f);
        changed = true;
    }
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        *pan = 0.0f;
        changed = true;
        if (started) *started = true;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 c(p.x + d / 2, p.y + d / 2);
    const float r = d * 0.42f;
    const float a0 = 3.14159f * 0.75f, a1 = 3.14159f * 2.25f;
    dl->PathArcTo(c, r, a0, a1, 24);
    dl->PathStroke(col(kBorder), 0, 2.5f);
    const float mid = (a0 + a1) / 2, av = mid + *pan * (a1 - a0) / 2;
    dl->PathArcTo(c, r, std::min(mid, av), std::max(mid, av), 16);
    dl->PathStroke(col(fx::light().off() ? kCyan : fx::light().colorAt(p.x / 1400.0f)), 0, 2.5f);
    {
        const float hv = fx::hoverOf(ImGui::GetItemID());
        const bool lt = currentPalette().light;
        dl->AddCircleFilled(ImVec2(c.x, c.y + 1.5f), r * 0.66f, col(0x000000, lt ? 0.14f : 0.40f), 24);
        fx::gradientV(dl, ImVec2(c.x - r * 0.64f, c.y - r * 0.64f), ImVec2(c.x + r * 0.64f, c.y + r * 0.64f), lt ? 0xFFFFFF : mix(kPanelHi, kText, 0.20f + 0.08f * hv),
                      lt ? mix(kPanelHi, kBorder, 0.5f) : mix(kPanelHi, kText, 0.03f), r * 0.64f);
    }
    dl->AddLine(c, ImVec2(c.x + std::cos(av) * r * 0.62f, c.y + std::sin(av) * r * 0.62f), col(kText), 2.0f);
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
        int v = int(std::lround(*pan * 100));
        if (v == 0)
            ImGui::SetTooltip("Panorama: centro");
        else
            ImGui::SetTooltip("Panorama: %d %s", std::abs(v), v < 0 ? "I" : "D");
    }
    ImGui::PopID();
    return changed;
}

void levelBar(ImVec2 size, float dbL, float dbR, float holdL, float holdR) {
    const float s = ImGui::GetFontSize() / 15.0f, gap = 2 * s, h = (size.y - gap) * 0.5f;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(size);
    ImDrawList* const dl = ImGui::GetWindowDrawList();
    const auto at = [&](float db) { return p.x + size.x * std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f); };
    const float db[2] = {dbL, dbR}, hold[2] = {holdL, holdR};
    const struct {
        float from, to;
        unsigned color;
    } zones[] = {{-60, -12, kGreen}, {-12, -3, kYellow}, {-3, 0, kRed}};
    for (int c = 0; c < 2; ++c) {
        const float y = p.y + float(c) * (h + gap);
        dl->AddRectFilled(ImVec2(p.x, y), ImVec2(p.x + size.x, y + h), col(currentPalette().light ? mix(kPanelHi, kBorder, 0.35f) : displayBg()), 2 * s);
        for (const auto& z : zones)
            if (db[c] > z.from) dl->AddRectFilled(ImVec2(at(z.from), y), ImVec2(at(std::min(db[c], z.to)), y + h), col(z.color));
        if (hold[c] > -60) dl->AddRectFilled(ImVec2(at(hold[c]) - 2 * s, y), ImVec2(at(hold[c]), y + h), col(hold[c] > -3 ? kRed : kText));
    }
}

void levelMeter(ImVec2 size, float dbL, float dbR, float holdL, float holdR, bool clip) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float clipH = 5.0f;
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + clipH), col(clip ? kRed : kPanelHi), 1.0f);
    const float top = p.y + clipH + 2, bot = p.y + size.y, h = bot - top;
    const float bw = (size.x - 1) / 2;
    auto toY = [&](float db) {
        float n = std::clamp((db + 60.0f) / 66.0f, 0.0f, 1.0f);  // -60..+6
        return bot - n * h;
    };
    float vals[2] = {dbL, dbR}, holds[2] = {holdL, holdR};
    for (int ch = 0; ch < 2; ++ch) {
        float x0 = p.x + ch * (bw + 1), x1 = x0 + bw;
        const unsigned mbg = currentPalette().light ? mix(kPanelHi, kBorder, 0.35f) : displayBg();
        dl->AddRectFilled(ImVec2(x0, top), ImVec2(x1, bot), col(mbg), 2.0f);
        float y = toY(vals[ch]);
        if (y < bot - 1) {
            // Degradado continuo por nivel: turquesa, verde, ambar desde -6 y rojo desde 0 dB (mismo significado).
            struct Stop {
                float db;
                unsigned c;
            };
            const Stop st[] = {{-60, mix(kCyan, kGreen, 0.35f)}, {-24, kGreen}, {-9, mix(kGreen, kYellow, 0.35f)}, {-5, kYellow},
                               {-0.5f, mix(kYellow, kRed, 0.55f)}, {0.0f, kRed}, {6, kRed}};
            auto at = [&](float yy) {
                const float db = (bot - yy) / h * 66.0f - 60.0f;
                for (int i = 0; i < 6; ++i)
                    if (db <= st[i + 1].db) return mix(st[i].c, st[i + 1].c, std::clamp((db - st[i].db) / (st[i + 1].db - st[i].db), 0.0f, 1.0f));
                return st[6].c;
            };
            float ya = bot;
            for (int i = 1; i < 7 && ya > y; ++i) {
                const float yb = std::max(y, toY(st[i].db));
                if (yb >= ya) continue;
                const ImU32 lo = col(at(ya)), hi = col(at(yb + 0.01f));
                dl->AddRectFilledMultiColor(ImVec2(x0, yb), ImVec2(x1, ya), hi, hi, lo, lo);
                ya = yb;
            }
            const float br = fx::light().brightness();
            if (br > 0) {
                fx::additive(dl);
                fx::glowDot(dl, ImVec2((x0 + x1) * 0.5f, y), bw * 1.7f, col(at(y), 0.50f * br));
                fx::normal(dl);
            }
            // Segmentos: una raya del fondo cada 3 px sobre la parte encendida.
            for (float yy = bot - 3; yy > y; yy -= 3.0f) dl->AddRectFilled(ImVec2(x0, yy), ImVec2(x1, yy + 1), col(mbg, 0.55f));
            dl->AddRectFilled(ImVec2(x0, y), ImVec2(x1, y + 1.5f), col(mix(at(y), 0xFFFFFF, 0.55f)));
        }
        if (holds[ch] > -60.0f) {
            float hy = toY(holds[ch]);
            dl->AddLine(ImVec2(x0, hy), ImVec2(x1, hy), col(holds[ch] > 0 ? kRed : kText), 1.0f);
        }
    }
}

bool primaryButton(const char* label, ImVec2 size) {
    const float s = ImGui::GetFontSize() / 15.0f;
    const ImVec2 ts = ImGui::CalcTextSize(label, nullptr, true);
    if (size.x == 0) size.x = ts.x + 34 * s;
    if (size.y == 0) size.y = 32 * s;
    size = ImGui::CalcItemSize(size, 0, 0);
    size.y = tap(size.y);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool hit = ImGui::InvisibleButton(label, size);
    const bool off = (ImGui::GetItemFlags() & ImGuiItemFlags_Disabled) != 0;
    const float hv = fx::hoverOf(ImGui::GetItemID()), pr = fx::pressOf(ImGui::GetItemID()), k = 1 - 0.03f * pr;
    const ImVec2 c(p.x + size.x * 0.5f, p.y + size.y * 0.5f + 0.6f * pr), hf(size.x * 0.5f * k, size.y * 0.5f * k);
    const ImVec2 a(c.x - hf.x, c.y - hf.y), b(c.x + hf.x, c.y + hf.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float r = 8 * s;
    if (!off && !fx::light().cfg.highContrast) {
        fx::additive(dl);
        fx::glow(dl, ImVec2(a.x, a.y + 1 * s), ImVec2(b.x, b.y), (11 + 6 * hv) * s, col(kViolet, 0.30f + 0.22f * hv), r);
        fx::normal(dl);
    }
    // Apagado dice por qué no se puede («Falta la letra»): se tiene que leer.
    if (off) fx::gradientV(dl, a, b, mix(kPanelHi, kViolet, 0.16f), mix(kPanelHi, kViolet, 0.10f), r);
    else fx::gradientV(dl, a, b, mix(kViolet, 0xFFFFFF, 0.14f + 0.08f * hv), mix(kViolet, 0x000000, 0.10f), r);
    dl->AddRect(a, b, col(off ? mix(kBorder, kViolet, 0.35f) : mix(kViolet, 0xFFFFFF, 0.38f), 0.65f), r);
    ImGui::PushFont(fonts().semibold);
    const ImVec2 t2 = ImGui::CalcTextSize(label, nullptr, true);
    dl->AddText(ImVec2(c.x - t2.x * 0.5f, c.y - t2.y * 0.5f), col(off ? mix(kText2, kText, 0.35f) : textOnAccent()), label, ImGui::FindRenderedTextEnd(label));
    ImGui::PopFont();
    return hit;
}

bool sideButton(const char* label, float width) { return ImGui::Button(label, ImVec2(width, tap(32 * ImGui::GetFontSize() / 15.0f))); }

// Una marca (cuadrada o redonda) con su texto al lado. Se pulsa toda la fila.
static bool mark(const char* label, bool on, bool round) {
    const float s = ImGui::GetFontSize() / 15.0f, d = 24 * s, gap = 10 * s;
    const char* const end = ImGui::FindRenderedTextEnd(label);
    const float room = std::max(40 * s, ImGui::GetContentRegionAvail().x - d - gap);
    const ImVec2 ts = end == label ? ImVec2(0, 0) : ImGui::CalcTextSize(label, end, false, room);
    const ImVec2 size(d + (ts.x > 0 ? gap + ts.x : 0) + 2 * s, std::max(tap(0), ts.y + 8 * s)), p = ImGui::GetCursorScreenPos();
    const bool hit = ImGui::InvisibleButton(label, size);
    const bool off = (ImGui::GetItemFlags() & ImGuiItemFlags_Disabled) != 0;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a(p.x, p.y + (size.y - d) * 0.5f), b(a.x + d, a.y + d), c(a.x + d * 0.5f, a.y + d * 0.5f);
    const float r = round ? d * 0.5f : 7 * s, al = off ? 0.45f : 1.0f;
    if (on && !round) fx::gradientV(dl, a, b, mix(kViolet, 0xFFFFFF, 0.14f), mix(kViolet, 0x000000, 0.10f), r, al);
    else dl->AddRectFilled(a, b, col(currentPalette().light ? kPanelHi : kBg, al), r), dl->AddRect(a, b, col(on ? kViolet : kBorderHi, al), r, 0, on ? 2 * s : 1.3f * s);
    if (on && round) dl->AddCircleFilled(c, d * 0.27f, col(kViolet, al));
    else if (on) drawIcon(dl, Icon::Check, c, 16 * s, col(textOnAccent(), al));
    if (ts.x > 0) dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(b.x + gap, p.y + (size.y - ts.y) * 0.5f), col(kText, al), label, end, room);
    return hit;
}
bool checkbox(const char* label, bool* v) {
    if (!phone::touch()) return ImGui::Checkbox(label, v);
    if (!mark(label, *v, false)) return false;
    *v = !*v;
    return true;
}
bool radio(const char* label, bool on) { return phone::touch() ? mark(label, on, true) : ImGui::RadioButton(label, on); }
bool radio(const char* label, int* v, int value) {
    if (!phone::touch()) return ImGui::RadioButton(label, v, value);
    if (!mark(label, *v == value, true) || *v == value) return false;
    *v = value;
    return true;
}
bool smallButton(const char* label) {
    if (!phone::touch()) return ImGui::SmallButton(label);
    const float s = ImGui::GetFontSize() / 15.0f;  // se ve de 36 y se pulsa en 44
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(11 * s, 10.5f * s));
    const bool hit = ImGui::Button(label);
    ImGui::PopStyleVar();
    return hit;
}

float buttonWidth(const char* label) { return ImGui::CalcTextSize(label, nullptr, true).x + 2 * ImGui::GetStyle().FramePadding.x; }
float markWidth(const char* label) {
    const float s = ImGui::GetFontSize() / 15.0f, w = ImGui::CalcTextSize(label, nullptr, true).x;
    return phone::touch() ? 36 * s + w : ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + w;
}
void alignLabel() {
    if (phone::touch()) ImGui::AlignTextToFramePadding();
}
bool fineTune(float* v, float lo, float hi, float def, bool log, const std::string& text) {
    const bool asked = ImGui::IsItemClicked(ImGuiMouseButton_Right);
    if (!phone::touch()) {
        if (!asked || *v == def) return false;
        *v = def;
        return true;
    }
    if (asked) ImGui::OpenPopup("##fino");
    if (!ImGui::BeginPopup("##fino")) return false;
    bool hit = false;
    const float s = ImGui::GetFontSize() / 15.0f, gap = ImGui::GetStyle().ItemSpacing.x, w = phone::on() ? (ImGui::GetContentRegionAvail().x - 3 * gap) / 4 : 64 * s;
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopFont();
    constexpr struct {
        const char* label;
        float by;  // de todo su recorrido
    } steps[] = {{"\u2212\u2212", -0.1f}, {"\u2212", -0.01f}, {"+", 0.01f}, {"++", 0.1f}};
    for (const auto& st : steps) {
        if (&st != steps) ImGui::SameLine();
        if (!ImGui::Button(st.label, ImVec2(w, 52 * s))) continue;
        *v = std::clamp(log && lo > 0 ? *v * std::pow(hi / lo, st.by) : *v + (hi - lo) * st.by, std::min(lo, hi), std::max(lo, hi));
        hit = true;
    }
    if (ImGui::MenuItem("Como venía", nullptr, false, *v != def)) *v = def, hit = true;
    ImGui::EndPopup();
    return hit;
}
bool colorSquare(const char* label, unsigned* rgb) {
    if (!phone::touch()) {
        float c[3] = {float((*rgb >> 16) & 0xFF) / 255.0f, float((*rgb >> 8) & 0xFF) / 255.0f, float(*rgb & 0xFF) / 255.0f};
        if (!ImGui::ColorEdit3(label, c, ImGuiColorEditFlags_NoInputs)) return false;
        *rgb = (unsigned(c[0] * 255 + 0.5f) << 16) | (unsigned(c[1] * 255 + 0.5f) << 8) | unsigned(c[2] * 255 + 0.5f);
        return true;
    }
    const float s = ImGui::GetFontSize() / 15.0f, d = tap(0);
    const auto square = [&](const char* id, unsigned c, bool on) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const bool hit = ImGui::InvisibleButton(id, ImVec2(d, d));
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(ImVec2(p.x + 3 * s, p.y + 3 * s), ImVec2(p.x + d - 3 * s, p.y + d - 3 * s), col(c), 9 * s);
        if (on) dl->AddRect(p, ImVec2(p.x + d, p.y + d), col(kText), 11 * s, 0, 2 * s);
        return hit;
    };
    ImGui::PushID(label);
    if (square("##color", *rgb, false)) ImGui::OpenPopup("##colores");
    if (*label != '#') {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label, ImGui::FindRenderedTextEnd(label));
    }
    bool changed = false;
    if (ImGui::BeginPopup("##colores")) {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6 * s, 6 * s));
        const int cols = phone::on() ? std::max(1, int((ImGui::GetContentRegionAvail().x + 6 * s) / (d + 6 * s))) : 6;
        for (int i = 0; i < 24; ++i) {
            if (i % cols) ImGui::SameLine();
            ImGui::PushID(i);
            const unsigned c = fx::huePalette(float(i) / 24, currentPalette().light);
            if (square("##c", c, c == *rgb)) *rgb = c, changed = true, ImGui::CloseCurrentPopup();
            ImGui::PopID();
        }
        ImGui::PopStyleVar();
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}
TallRows::TallRows() {
    const float y = ImGui::GetStyle().ItemSpacing.y;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, phone::touch() ? std::max(y, tap(0) - ImGui::GetTextLineHeight()) : y));
}
TallRows::~TallRows() { ImGui::PopStyleVar(); }
std::string noKeys(std::string t) {
    if (!phone::touch()) return t;
    for (size_t a; (a = t.find(" (Ctrl+")) != std::string::npos;) {
        const size_t b = t.find(')', a);
        t.erase(a, b == std::string::npos ? b : b + 1 - a);
    }
    // Lo que en el ordenador se arrastra. Lo dicen también partes del programa que no saben que es un teléfono.
    static const std::pair<std::string_view, std::string_view> kSwaps[] = {{"descomprímelo y arrastra la carpeta", "descomprímelo en «Archivos» y elige los audios que lleva dentro"}};
    for (const auto& [mouse, finger] : kSwaps)
        if (const size_t a = t.find(mouse); a != std::string::npos) t.replace(a, mouse.size(), finger);
    return t;
}
const char* keys(const char* shortcut) { return phone::touch() ? nullptr : shortcut; }

MenuStyle::MenuStyle() {
    const float s = ImGui::GetFontSize() / 15.0f;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8 * s, 8 * s));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6 * s, 5 * s));
}
MenuStyle::~MenuStyle() { ImGui::PopStyleVar(2); }

bool mayFocus() { return ImGui::GetIO().MouseSource != ImGuiMouseSource_TouchScreen; }

void dimText(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    ImGui::PushStyleColor(ImGuiCol_Text, vec(kText2));
    ImGui::TextWrappedV(fmt, args);
    ImGui::PopStyleColor();
    va_end(args);
}

void menuTooltip(const char* text) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) return;
    const float s = ImGui::GetFontSize() / 15.0f, gap = 6 * s, w = ImGui::CalcTextSize(text).x + 16 * s;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float left = ImGui::GetWindowPos().x, right = left + ImGui::GetWindowSize().x;
    const bool fits = right + gap + w < vp->WorkPos.x + vp->WorkSize.x;
    ImGui::SetNextWindowPos(ImVec2(fits ? right + gap : left - gap, ImGui::GetItemRectMin().y - 4 * s), ImGuiCond_Always, ImVec2(fits ? 0 : 1, 0));
    ImGui::SetTooltip("%s", text);
}

void sameLineIfFits(float width) {
    ImGui::SameLine();
    if (ImGui::GetContentRegionAvail().x < width) ImGui::NewLine();
}

// Una ventana recordada de un monitor o de una ventana del programa más grandes vuelve a caber entera: al abrirla y cuando
// cambia el tamaño del programa. El resto del tiempo se puede dejar medio fuera arrastrándola.
static void keepInside(const char* name, const ImGuiWindow* w, bool appearing, float s) {
    const ImGuiViewport* const vp = ImGui::GetMainViewport();
    static ImVec2 area;
    static int changed = 0;
    if (area.x != vp->WorkSize.x || area.y != vp->WorkSize.y) area = vp->WorkSize, changed = ImGui::GetFrameCount();
    if (!appearing && changed != ImGui::GetFrameCount()) return;
    ImVec2 pos, size;
    if (w) {
        if (w->DockNode || w->DockId) return;
        pos = w->Pos, size = w->SizeFull;
    } else if (const ImGuiWindowSettings* const st = ImGui::FindWindowSettingsByID(ImHashStr(name)); st && !st->DockId && st->Size.x > 0) {
        pos = ImVec2(vp->Pos.x + st->Pos.x, vp->Pos.y + st->Pos.y), size = ImVec2(st->Size.x, st->Size.y);
    } else {
        return;
    }
    // Si se encogió por falta de sitio y nadie la ha tocado, al haber más sitio recupera su tamaño.
    struct Shrunk {
        ImVec2 was, now;
    };
    static std::map<std::string, Shrunk> shrunk;
    const auto it = shrunk.find(name);
    const ImVec2 real = size;
    if (it != shrunk.end()) {
        if (it->second.now.x == size.x && it->second.now.y == size.y) size = it->second.was;
        else shrunk.erase(it);
    }
    const float m = 6 * s;
    const ImVec2 lo(vp->WorkPos.x + m, vp->WorkPos.y + m), hi(vp->WorkPos.x + vp->WorkSize.x - m, vp->WorkPos.y + vp->WorkSize.y - m);
    const ImVec2 fit = ImFloor(ImVec2(std::min(size.x, hi.x - lo.x), std::min(size.y, hi.y - lo.y)));
    if (fit.x < ImFloor(size.x) || fit.y < ImFloor(size.y)) shrunk[name] = {size, fit};
    const ImVec2 at(std::clamp(pos.x, lo.x, std::max(lo.x, hi.x - fit.x)), std::clamp(pos.y, lo.y, std::max(lo.y, hi.y - fit.y)));
    if (fit.x != real.x || fit.y != real.y) ImGui::SetNextWindowSize(fit);
    if (at.x != pos.x || at.y != pos.y) ImGui::SetNextWindowPos(ImFloor(at));
}

bool moreButton(const char* id) {
    const float s = ImGui::GetFontSize() / 15.0f, h = std::max(ImGui::GetFrameHeight(), tap(0)), w = 36 * s;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool hit = ImGui::InvisibleButton(id, ImVec2(w, h));
    for (int i = -1; i <= 1; ++i) ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + w * 0.5f + float(i) * 6 * s, p.y + h * 0.5f), 2 * s, col(kText2), 12);
    return hit;
}

static int g_toolFrame = -10;
static bool g_busy = false;
bool toolHasKeys() { return ImGui::GetFrameCount() - g_toolFrame <= 1; }
void keysTick() { g_busy = ImGui::IsAnyItemActive() || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup); }
bool keysBusy() { return g_busy; }

static void floats(bool* open) {
    if (ImGui::IsWindowDocked() || !ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) return;
    g_toolFrame = ImGui::GetFrameCount();
    if (open && !g_busy && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) *open = false;
}

// Las pestañas de las ventanas acopladas. Si no caben con su nombre, la de delante lo conserva y las demás se quedan con su icono; el nombre sale al
// pasar por encima. Va delante de Begin, y al destruirse lo dibuja: la barra de pestañas ya está hecha cuando empieza la ventana.
namespace {
class Tab {
public:
    Tab(const char* name, Icon icon) : label(name), icon_(icon) {
        const char* const id = std::strstr(name, "###");
        if (!id) return;
        const ImGuiWindow* const w = ImGui::FindWindowByName(name);
        name_ = names()[ImHashStr(name)] = std::string(name, id);
        if (!w || !w->DockIsActive || !w->DockNode || !w->DockNode->TabBar) return;
        bare_ = w->Name[0] == ' ';  // así está dibujada en este fotograma
        if (!w->DockTabIsVisible && crowded(*w->DockNode->TabBar)) label = std::string("   ") + id;
    }
    bool* open(bool* o) const { return label[0] == ' ' ? nullptr : o; }  // la que lleva solo el icono, sin su aspa: así queda sitio para el nombre de la de delante
    void draw() const {
        const ImGuiWindow* const w = ImGui::GetCurrentWindow();
        if (!bare_ || !w->DockIsActive || !w->DockNode || !w->DockNode->TabBar || !w->DockNode->HostWindow) return;
        ImGuiTabBar& bar = *w->DockNode->TabBar;
        const ImGuiTabItem* const t = ImGui::TabBarFindTabByID(&bar, w->TabId);
        if (!t || t->Width < 6) return;
        const float s = ImGui::GetFontSize() / 15.0f, x = bar.BarRect.Min.x + std::floor(t->Offset - bar.ScrollingAnim);
        const ImVec2 a(x, bar.BarRect.Min.y), b(x + t->Width, bar.BarRect.Max.y);
        const bool over = ImGui::GetHoveredID() == t->ID;
        ImDrawList* const dl = w->DockNode->HostWindow->DrawList;
        dl->PushClipRect(a, b, false);
        drawIcon(dl, icon_, ImVec2(a.x + std::min(t->Width * 0.5f, bar.FramePadding.x + 9 * s), (a.y + b.y) * 0.5f), 14 * s, col(over ? kText : kText2));
        dl->PopClipRect();
        if (over && ImGui::GetCurrentContext()->HoveredIdTimer > 0.15f) ImGui::SetTooltip("%s", name_.c_str());
    }
    std::string label;

private:
    static std::map<ImGuiID, std::string>& names() {
        static std::map<ImGuiID, std::string> all;
        return all;
    }
    static bool crowded(const ImGuiTabBar& bar) {  // con los nombres enteros, se vean o no: si no, parpadearía
        float all = 0;
        for (const ImGuiTabItem& t : bar.Tabs) {
            const auto it = names().find(t.Window ? t.Window->ID : 0);
            all += ImGui::TabItemCalcSize(it != names().end() ? it->second.c_str() : t.Window ? t.Window->Name : "", true).x + ImGui::GetStyle().ItemInnerSpacing.x;
        }
        return all > bar.BarRect.GetWidth();
    }
    std::string name_;
    Icon icon_;
    bool bare_ = false;
};
}  // namespace

bool beginPanel(const char* name, bool* open, Icon icon, ImGuiWindowFlags flags) {
    if (phone::on()) return phone::begin(name, open, icon, flags);
    const Tab tab(name, icon);
    const bool vis = ImGui::Begin(tab.label.c_str(), tab.open(open), flags);
    tab.draw();
    if (flags & ImGuiWindowFlags_NoDocking) floats(open);
    return vis;
}

bool beginTool(const char* name, bool* open, ImVec2 size, Icon icon, ImGuiWindowFlags flags) {
    if (phone::on()) return phone::begin(name, open, icon, flags);
    const float s = ImGui::GetFontSize() / 15.0f;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    // Hueco de trabajo: el nodo central del acoplamiento (la playlist); si no hay, toda la ventana.
    ImVec2 lo = vp->WorkPos, sz = vp->WorkSize;
    if (const ImGuiWindow* pl = ImGui::FindWindowByName("Playlist###playlist"); pl && pl->DockNode && pl->Active) lo = pl->DockNode->Pos, sz = ImVec2(pl->DockNode->Size.x, vp->WorkPos.y + vp->WorkSize.y - pl->DockNode->Pos.y);
    static int cascade = 0;
    const ImGuiWindow* const now = ImGui::FindWindowByName(name);
    const bool appearing = !now || !now->WasActive;
    if (appearing) ++cascade;
    size = ImVec2(std::min(size.x, vp->WorkSize.x - 24 * s), std::min(size.y, vp->WorkSize.y - 24 * s));
    const float off = float(cascade % 5 - 2) * 26 * s;
    ImVec2 pos(lo.x + (sz.x - size.x) * 0.5f + off, lo.y + (sz.y - size.y) * 0.45f + off);
    pos.x = std::clamp(pos.x, vp->WorkPos.x + 12 * s, vp->WorkPos.x + vp->WorkSize.x - size.x - 12 * s);
    pos.y = std::clamp(pos.y, vp->WorkPos.y + 12 * s, vp->WorkPos.y + vp->WorkSize.y - size.y - 12 * s);
    ImGui::SetNextWindowPos(ImFloor(pos), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(size, ImGuiCond_FirstUseEver);
    keepInside(name, now, appearing, s);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowTitleAlign, ImVec2(0.5f, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10 * s, 8 * s));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12 * s);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14 * s, 12 * s));
    const Tab tab(name, icon);
    ImGui::PushFont(fonts().semibold);
    const bool vis = ImGui::Begin(tab.label.c_str(), tab.open(open), flags | ImGuiWindowFlags_NoCollapse);  // plegada no hay nada que diga como abrirla
    ImGui::PopFont();
    tab.draw();
    ImGui::PopStyleVar(4);
    floats(open);
    if (!vis || ImGui::IsWindowDocked()) return vis;
    const ImGuiWindow* w = ImGui::GetCurrentWindow();
    const ImRect tb = w->TitleBarRect();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(tb.Min, tb.Max, false);
    const float ic = 22 * s;
    const ImVec2 q(tb.Min.x + 9 * s, tb.GetCenter().y - ic * 0.5f);
    const auto& L = fx::light();
    const unsigned c = L.off() ? kViolet : L.colorAt(0.05f);
    fx::gradientV(dl, q, ImVec2(q.x + ic, q.y + ic), mix(c, 0xFFFFFF, 0.12f), mix(c, 0x000000, 0.18f), 6 * s);
    drawIcon(dl, icon, ImVec2(q.x + ic * 0.5f, q.y + ic * 0.5f), ic * 0.58f, col(textOnAccent()));
    dl->PopClipRect();
    return vis;
}

static int growText(ImGuiInputTextCallbackData* d) {
    if (d->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* t = static_cast<std::string*>(d->UserData);
        t->resize(size_t(d->BufTextLen));
        d->Buf = t->data();
    }
    return 0;
}

bool inputText(const char* id, std::string* text, const char* hint) {
    return ImGui::InputTextWithHint(id, hint ? hint : "", text->data(), text->capacity() + 1, ImGuiInputTextFlags_CallbackResize, growText, text);
}

static constexpr ImGuiInputTextFlags kLines = ImGuiInputTextFlags_Multiline;  // aqui la pista gris se ve tambien en las de varias lineas

// Con Escape, ImGui deja el texto como estaba al entrar en el cuadro. En un nombre está bien; con una letra se perdía entera. En las de varias líneas
// solo suelta el teclado.
static bool leftByEscape() { return ImGui::IsItemDeactivated() && ImGui::IsKeyPressed(ImGuiKey_Escape, false); }

bool inputMultiline(const char* id, std::string* text, ImVec2 size, const char* hint) {
    const std::string was = *text;
    const bool changed = ImGui::InputTextEx(id, hint, text->data(), int(text->capacity()) + 1, size, kLines | ImGuiInputTextFlags_CallbackResize, growText, text);
    if (!leftByEscape()) return changed;
    *text = was;
    return false;
}

// Dear ImGui (esta version) no parte lineas en las cajas de texto. Se hace cambiando espacios por saltos: son los mismos
// bytes, asi que ni el cursor ni la seleccion se mueven, y al leer el texto se deshace.
static void wrapPhrase(char* s, int n, float width, float height, float bar) {
    const float lh = ImGui::GetTextLineHeight();
    for (int pass = 0; pass < 2; ++pass) {
        std::replace(s, s + n, '\n', ' ');
        int line = 0, space = -1, lines = 1;
        for (int i = 0; i <= n; ++i) {
            if (i < n && s[i] != ' ') continue;
            if (space >= line && i > space + 1 && ImGui::CalcTextSize(s + line, s + i).x > width) {
                s[space] = '\n';
                line = space + 1;
                ++lines;
            }
            space = i;
        }
        if (float(lines) * lh <= height) return;
        width -= bar;  // no cabe: sale la barra de desplazamiento y quita sitio
    }
}

static bool g_phraseEnd = false;
void phraseEnd() { g_phraseEnd = true; }

bool inputPhrase(const char* id, std::string* text, ImVec2 size, const char* hint, bool* space, bool bars) {
    const ImGuiStyle& st = ImGui::GetStyle();
    const ImVec2 pad = st.FramePadding, box = ImGui::CalcItemSize(size, ImGui::CalcItemWidth(), ImGui::GetTextLineHeight() * 3);
    struct Data {
        std::string text;
        float w, h, bar;
        bool* space;
    } d{*text, box.x - pad.x * 2 - 2, box.y - pad.y * 2, st.ScrollbarSize, space};
    wrapPhrase(d.text.data(), int(d.text.size()), d.w, d.h, d.bar);
    const auto keep = [](ImGuiInputTextCallbackData* e) {
        auto* x = static_cast<Data*>(e->UserData);
        if (e->EventFlag == ImGuiInputTextFlags_CallbackCharFilter) {
            if (e->EventChar == '\n') e->EventChar = '\x01';   // un salto pegado: se marca, y abajo se escribe " / "
        } else if (e->EventFlag == ImGuiInputTextFlags_CallbackResize) {
            x->text.resize(size_t(e->BufTextLen));
            e->Buf = x->text.data();
        } else {
            if (std::exchange(g_phraseEnd, false)) e->CursorPos = e->SelectionStart = e->SelectionEnd = e->BufTextLen;
            if (x->space && e->BufTextLen > 0 && e->Buf[0] == ' ') {
                if (e->BufTextLen == 1) *x->space = true;
                e->DeleteChars(0, 1);
            }
            for (int i = 0; i < e->BufTextLen; ++i)
                if (e->Buf[i] == '\x01') {   // una línea en blanco separa estrofas: " // "
                    const std::string before(e->Buf, size_t(i));
                    const bool blank = before.ends_with(" / "), none = before.empty() || before.ends_with(" // ");
                    e->DeleteChars(i, 1);
                    if (blank) e->InsertChars(i - 1, "/");
                    else if (!none) e->InsertChars(i, " / ");
                    i += blank ? 0 : none ? -1 : 2;
                }
            wrapPhrase(e->Buf, e->BufTextLen, x->w, x->h, x->bar);
        }
        return 0;
    };
    const bool enter = ImGui::InputTextEx(id, hint, d.text.data(), int(d.text.capacity()) + 1, box,
                                          kLines | ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_CallbackAlways |
                                              ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CtrlEnterForNewLine | ImGuiInputTextFlags_NoHorizontalScroll | (bars ? ImGuiInputTextFlags_CallbackCharFilter : 0),
                                          keep, &d);
    if (leftByEscape()) return false;
    if (enter && space && mayFocus()) ImGui::SetKeyboardFocusHere(-1);
    std::replace(d.text.begin(), d.text.end(), '\n', ' ');
    *text = d.text;
    return enter;
}

void progressRing(ImDrawList* dl, ImVec2 c, float r, float w, double value) {
    const float v = float(std::clamp(value, 0.0, 1.0)), from = -1.5707963f, turn = 6.2831853f;
    dl->AddCircle(c, r, col(kText, 0.08f), 64, w);
    if (value < 0) {  // aun no se sabe cuanto falta: un arco que da vueltas (quieto si se pidio menos movimiento)
        const float at = fx::light().cfg.reduceMotion ? 0.0f : float(std::fmod(ImGui::GetTime() * 2.2, double(turn)));
        for (int i = 0; i < 18; ++i) {
            dl->PathArcTo(c, r, at + i * 0.09f, at + (i + 1.35f) * 0.09f, 3);
            dl->PathStroke(col(mix(kViolet, kCyan, i / 17.0f), 0.25f + 0.75f * i / 17.0f), 0, w);
        }
        return;
    }
    // De violeta a turquesa segun avanza, en tramos cortos que se pisan un poco para que no se vean las uniones.
    const int n = std::max(1, int(std::ceil(v * 72)));
    for (int i = 0; i < n && v > 0; ++i) {
        const float t0 = float(i) / n, t1 = std::min(1.0f, (i + 1.35f) / n);
        dl->PathArcTo(c, r, from + turn * v * t0, from + turn * v * t1, 3);
        dl->PathStroke(col(mix(kViolet, kCyan, t0)), 0, w);
    }
    const ImVec2 tip(c.x + std::cos(from + turn * v) * r, c.y + std::sin(from + turn * v) * r);
    if (v > 0) {
        dl->AddCircleFilled(tip, w * 0.5f, col(mix(kViolet, kCyan, 1)));
        fx::additive(dl);
        fx::glowDot(dl, tip, w * 2.2f, col(kCyan, 0.55f));
        fx::normal(dl);
    }
    char t[16];
    std::snprintf(t, sizeof t, "%d %%", int(std::floor(v * 100 + 1e-6)));
    // El numero cabe siempre dentro del anillo, tambien con "100 %".
    ImFont* const font = fonts().semibold;
    const float size = r * 0.62f;
    const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0, t);
    dl->AddText(font, size, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), col(kText), t);
}

std::string printable(const std::string& text) {
    std::string out;
    ImFont* font = ImGui::GetFont();
    for (const char *p = text.data(), *end = p + text.size(); p < end;) {
        unsigned c = 0;
        const int n = ImTextCharFromUtf8(&c, p, end);
        if (n <= 0) break;
        // El tono de la piel y las uniones de un emoji tampoco se ven: se van con el.
        if (c >= 32 && c < 0x10000 && font->FindGlyphNoFallback(ImWchar(c)) && !(c == ' ' && (out.empty() || out.back() == ' '))) out.append(p, size_t(n));
        p += n;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out.empty() ? text : out;
}

std::string fitText(const char* text, float width) {
    if (ImGui::CalcTextSize(text).x <= width) return text;
    std::string t(text);
    while (!t.empty() && ImGui::CalcTextSize((t + "...").c_str()).x > width) {
        size_t n = t.size() - 1;
        while (n > 0 && (static_cast<unsigned char>(t[n]) & 0xC0) == 0x80) --n;  // letras de varios bytes enteras
        t.resize(n);
    }
    while (!t.empty() && t.back() == ' ') t.pop_back();
    return t + "...";
}

std::string fitPath(const std::string& full, float width) {
#ifdef __EMSCRIPTEN__
    // En el navegador no hay carpetas de verdad: el principio no le dice nada a nadie.
    static const std::string kHome = "/home/web_user/";
    const std::string path = full.rfind(kHome, 0) == 0 ? full.substr(kHome.size()) : full;
#else
    const std::string& path = full;
#endif
    if (ImGui::CalcTextSize(path.c_str()).x <= width) return path;
    for (size_t at = path.find_first_of("/\\", 1); at != std::string::npos; at = path.find_first_of("/\\", at + 1)) {
        const std::string t = "..." + path.substr(at);
        if (ImGui::CalcTextSize(t.c_str()).x <= width) return t;
    }
    const size_t last = path.find_last_of("/\\");
    return fitText(("..." + (last == std::string::npos ? path : path.substr(last))).c_str(), width);
}

// En el teléfono no hay sitio para el nombre de un campo a su derecha: va encima, y el campo ocupa lo que se le pide o todo el ancho.
static bool named(const char* label) { return phone::on() && ImGui::FindRenderedTextEnd(label) != label; }
static float askedWidth() {
    const float room = ImGui::GetContentRegionAvail().x;
    return GImGui->NextItemData.HasFlags & ImGuiNextItemDataFlags_HasWidth ? std::min(ImGui::CalcItemWidth(), room) : room;
}
// Escribe el nombre y deja el cursor debajo. Lo que vaya al lado queda a la altura del campo; y si es otro campo, los nombres quedan iguales.
static void nameAbove(const char* label) {
    static struct {
        ImGuiID window = 0;
        int frame = 0;
        float name = 0, field = 0, end = 0;
    } last;
    const float s = ImGui::GetFontSize() / 15.0f;
    ImGuiWindow* const w = ImGui::GetCurrentWindow();
    ImVec2 at = ImGui::GetCursorScreenPos();
    if (w->DC.IsSameLine && last.window == w->ID && last.frame == ImGui::GetFrameCount() && std::fabs(at.y - last.field) < 1) at = ImVec2(std::max(at.x, last.end + 10 * s), last.name);
    ImGui::SetCursorScreenPos(at);
    w->DC.CurrLineTextBaseOffset = 0;
    ImGui::PushStyleColor(ImGuiCol_Text, vec(kText2));
    ImGui::TextUnformatted(label, ImGui::FindRenderedTextEnd(label));
    ImGui::PopStyleColor();
    last = {w->ID, ImGui::GetFrameCount(), at.y, ImGui::GetItemRectMax().y + 3 * s, ImGui::GetItemRectMax().x};
    ImGui::SetCursorScreenPos(ImVec2(at.x, last.field));
}

const char* titled(const char* label) {
    if (!named(label)) return label;
    static std::string hidden;
    hidden = std::string("##") + label;
    const float w = askedWidth();
    nameAbove(label);
    ImGui::SetNextItemWidth(w);
    return hidden.c_str();
}

bool beginCombo(const char* label, const char* preview, ImGuiComboFlags flags) {
    const ImGuiWindow* win = ImGui::GetCurrentWindow();
    if (named(label) && !win->SkipItems) {
        const float w = askedWidth(), h = ImGui::GetFrameHeight(), s = ImGui::GetFontSize() / 15.0f;
        nameAbove(label);
        const ImVec2 p = win->DC.CursorPos, q(p.x + w, p.y + h);
        const bool hit = ImGui::InvisibleButton(label, ImVec2(w, h));
        const ImGuiID popup = ImHashStr("##combo", 0, ImGui::GetItemID());
        const ImGuiStyle& st = ImGui::GetStyle();
        win->DrawList->AddRectFilled(p, q, ImGui::GetColorU32(ImGuiCol_FrameBg), st.FrameRounding);
        win->DrawList->AddRect(p, q, ImGui::GetColorU32(ImGuiCol_Border), st.FrameRounding);
        win->DrawList->AddText(ImVec2(p.x + st.FramePadding.x, p.y + st.FramePadding.y), ImGui::GetColorU32(ImGuiCol_Text), fitText(preview ? preview : "", w - 2 * st.FramePadding.x - 16 * s).c_str());
        const ImVec2 m(q.x - 16 * s, p.y + h * 0.5f);
        const ImVec2 v[3] = {ImVec2(m.x - 4 * s, m.y - 2 * s), ImVec2(m.x, m.y + 2 * s), ImVec2(m.x + 4 * s, m.y - 2 * s)};
        win->DrawList->AddPolyline(v, 3, ImGui::GetColorU32(vec(kText2)), 0, 1.6f * s);
        if (hit) ImGui::OpenPopupEx(popup);
        if (!ImGui::BeginPopupEx(popup, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings)) return false;
        ++GImGui->BeginComboDepth;  // lo cierra EndCombo, como a los demás
        return true;
    }
    const ImVec2 p = win->DC.CursorPos;
    const float w = ImGui::CalcItemWidth(), h = ImGui::GetFrameHeight(), s = ImGui::GetFontSize() / 15.0f, room = std::min(h, 22 * s);
    ImDrawList* dl = win->DrawList;
    const std::string shown = fitText(preview ? preview : "", w - ImGui::GetStyle().FramePadding.x - room);
    const ImU32 c = ImGui::GetColorU32(vec(kText2));
    const bool open = ImGui::BeginCombo(label, shown.c_str(), flags | ImGuiComboFlags_NoArrowButton);
    if (win->SkipItems) return open;
    const ImVec2 m(p.x + w - room * 0.55f, p.y + h * 0.5f);
    const float r = 3.4f * s;
    const ImVec2 v[3] = {ImVec2(m.x - r, m.y - r * 0.5f), ImVec2(m.x, m.y + r * 0.5f), ImVec2(m.x + r, m.y - r * 0.5f)};
    dl->AddPolyline(v, 3, c, 0, 1.6f * s);
    return open;
}

bool combo(const char* label, int* value, const char* const items[], int count) {
    bool changed = false;
    if (!beginCombo(label, *value >= 0 && *value < count ? items[*value] : "")) return false;
    for (int i = 0; i < count; ++i) {
        ImGui::PushID(i);
        const bool cur = i == *value;
        if (ImGui::Selectable(items[i], cur) && !cur) {
            *value = i;
            changed = true;
        }
        if (cur) ImGui::SetItemDefaultFocus();
        ImGui::PopID();
    }
    ImGui::EndCombo();
    return changed;
}

bool segmented(const char* id, int* value, const char* const items[], int count, float width) {
    const float s = ImGui::GetFontSize() / 15.0f;
    if (width <= 0) width = ImGui::GetContentRegionAvail().x + width;
    const float h = tap(30 * s), r = 8 * s, air = 12 * s;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // Partes iguales si caben los textos; si no, a cada uno lo suyo; y si tampoco, en varias filas. Cortados no se sabe que se elige.
    std::vector<float> need(static_cast<size_t>(count));
    ImGui::PushFont(fonts().semibold);
    float sum = 0, most = 0;
    for (int i = 0; i < count; ++i) sum += need[size_t(i)] = ImGui::CalcTextSize(items[i]).x + air, most = std::max(most, need[size_t(i)]);
    ImGui::PopFont();
    const int cols = most <= width / float(count) || sum <= width ? count : std::clamp(int(width / most), 1, count);
    const bool even = cols < count || most <= width / float(count);
    const int rows = (count + cols - 1) / cols;
    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + h * float(rows)), col(kText, 0.06f), r);
    bool changed = false;
    ImGui::PushID(id);
    const bool off = (GImGui->CurrentItemFlags & ImGuiItemFlags_Disabled) != 0;
    float x = p.x;
    for (int i = 0; i < count; ++i) {
        ImGui::PushID(i);
        if (i % cols == 0) x = p.x;
        const float w = even ? width / float(cols) : need[size_t(i)] + (width - sum) / float(count);
        const ImVec2 a(x, p.y + h * float(i / cols)), b(a.x + w, a.y + h);
        x += w;
        ImGui::SetCursorScreenPos(a);
        if (ImGui::InvisibleButton("##s", ImVec2(w, h)) && *value != i) {
            *value = i;
            changed = true;
        }
        const bool on = *value == i;
        const float hv = fx::hoverOf(ImGui::GetItemID()), in = 2.5f * s;
        const ImVec2 a2(a.x + in, a.y + in), b2(b.x - in, b.y - in);
        if (on)
            fx::gradientV(dl, a2, b2, mix(kViolet, 0xFFFFFF, 0.12f), mix(kViolet, 0x000000, 0.10f), r - in, off ? 0.45f : 1.0f);
        else if (hv > 0)
            dl->AddRectFilled(a2, b2, col(kText, 0.06f * hv), r - in);
        ImGui::PushFont(on ? fonts().semibold : fonts().regular);
        const std::string t = fitText(items[i], w - 10 * s);
        const ImVec2 ts = ImGui::CalcTextSize(t.c_str());
        dl->AddText(ImVec2(a.x + (w - ts.x) * 0.5f, a.y + (h - ts.y) * 0.5f), on ? col(textOnAccent()) : col(mix(kText2, kText, hv), off ? 0.5f : 1.0f),
                    t.c_str());
        ImGui::PopFont();
        ImGui::PopID();
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(width, h * float(rows)));
    return changed;
}

bool optionTile(const char* id, Icon icon, const char* title, const char* text, bool selected, ImVec2 size) {
    const float s = ImGui::GetFontSize() / 15.0f, r = 11 * s;
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + size.x, a.y + size.y);
    const bool hit = ImGui::InvisibleButton(id, size);
    const float hv = fx::hoverOf(ImGui::GetItemID()), pr = fx::pressOf(ImGui::GetItemID());
    ImDrawList* dl = ImGui::GetWindowDrawList();
    fx::gradientV(dl, a, b, mix(kPanelHi, kViolet, selected ? 0.26f : 0.05f + 0.06f * hv), mix(kPanel, kViolet, selected ? 0.12f : 0.03f * hv), r);
    if (selected)
        fx::rgbBorder(dl, a, b, r, 1.6f * s, 4 * s, 7 * s, 0.95f);
    else
        dl->AddRect(a, b, col(mix(kBorder, kBorderHi, hv)), r);
    const float x = a.x + 12 * s, y = a.y + 12 * s + pr;
    drawIcon(dl, icon, ImVec2(x + 9 * s, y + 8 * s), 17 * s, col(selected ? kVioletHi : mix(kText2, kText, hv)));
    ImGui::PushFont(fonts().semibold);
    dl->AddText(ImVec2(x + 26 * s, y), col(kText), fitText(title, size.x - 50 * s).c_str());
    ImGui::PopFont();
    const ImVec4 clip(a.x, a.y, b.x - 8 * s, b.y - 6 * s);
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize() * 0.92f, ImVec2(x, y + 24 * s), col(kText2), text, nullptr, size.x - 24 * s, &clip);
    return hit;
}

void tag(const char* text, unsigned color) {
    const float s = ImGui::GetFontSize() / 15.0f;
    if (color == 0) color = kText2;
    const ImVec2 ts = ImGui::CalcTextSize(text), p = ImGui::GetCursorScreenPos(), size(ts.x + 14 * s, ts.y + 4 * s);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), col(color, 0.13f), size.y * 0.5f);
    dl->AddText(ImVec2(p.x + 7 * s, p.y + 2 * s), col(mix(color, kText, 0.25f)), text);
    ImGui::Dummy(size);
}

// Dónde está el tirador de un deslizador de ImGui: su mismo recorrido, con un margen de 2 px y medio tirador a cada lado.
static float grabAt(float x0, float x1, double v, double l, double h, bool whole, ImGuiSliderFlags flags) {
    const float usable = x1 - x0 - 4.0f, least = ImGui::GetStyle().GrabMinSize;
    const float grab = std::min(whole ? std::max(usable / float(std::abs(h - l) + 1), least) : least, usable);
    const float a = x0 + 2 + grab * 0.5f, b = x1 - 2 - grab * 0.5f;
    if (h == l) return a;
    const double t = (flags & ImGuiSliderFlags_Logarithmic) && l > 0 ? std::log(v / l) / std::log(h / l) : (v - l) / (h - l);
    return a + (b - a) * float(t);
}

bool barSlider(const char* label, float* value, float lo, float hi, float rest, const char* format, ImGuiSliderFlags flags) {
    const float s = ImGui::GetFontSize() / 15.0f, w = ImGui::CalcItemWidth(), h = ImGui::GetFrameHeight(), r = ImGui::GetStyle().FrameRounding;
    const ImVec2 p = ImGui::GetCursorScreenPos(), e(p.x + w, p.y + h);
    auto at = [&](float v) {
        v = std::clamp(v, lo, hi);
        const float t = (flags & ImGuiSliderFlags_Logarithmic) && lo > 0 ? std::log(v / lo) / std::log(hi / lo) : (v - lo) / (hi - lo);
        return p.x + 3 * s + t * (w - 6 * s);
    };
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImGuiID id = ImGui::GetID(label);
    const bool on = GImGui->ActiveId == id, hover = GImGui->HoveredIdPreviousFrame == id;
    // El fondo y la barra van debajo; la casilla de ImGui se dibuja encima sin fondo ni tirador, solo con su texto.
    dl->AddRectFilled(p, e, ImGui::GetColorU32(on ? ImGuiCol_FrameBgActive : hover ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg), r);
    const float x = at(*value), x0 = at(rest);
    if (std::fabs(x - x0) > 0.5f * s) dl->AddRectFilled(ImVec2(std::min(x, x0), p.y + 3 * s), ImVec2(std::max(x, x0), e.y - 3 * s), ImGui::GetColorU32(vec(kViolet, on ? 0.60f : 0.42f)), 3 * s);
    dl->AddRectFilled(ImVec2(x - 1 * s, e.y - 7 * s), ImVec2(x + 1 * s, e.y - 2 * s), ImGui::GetColorU32(vec(kVioletHi)), 1 * s);
    dl->AddRectFilled(ImVec2(x - 1 * s, p.y + 2 * s), ImVec2(x + 1 * s, p.y + 7 * s), ImGui::GetColorU32(vec(kVioletHi)), 1 * s);
    for (ImGuiCol c : {ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive}) ImGui::PushStyleColor(c, 0);
    const bool changed = ImGui::SliderFloat(label, value, lo, hi, format, flags);
    ImGui::PopStyleColor(5);
    const ImVec2 grip(grabAt(p.x, e.x, std::clamp(double(*value), double(lo), double(hi)), lo, hi, false, flags), (p.y + e.y) * 0.5f);
    finger::item(finger::Under::SlideX, &grip);
    return changed;
}

// ImGui hace todo el trabajo (arrastre, Ctrl+clic para escribir, redondeo, teclado) y escribe el valor en la capa 1;
// aqui se dibuja debajo, en la capa 0, el fondo, el tramo recorrido y la marca.
static bool slider(const char* label, ImGuiDataType type, void* v, const void* lo, const void* hi, const char* fmt, ImGuiSliderFlags flags) {
    ImGuiWindow* win = ImGui::GetCurrentWindow();
    if (win->SkipItems) return false;
    if (named(label)) {
        const float w = askedWidth();
        nameAbove(label);
        ImGui::SetNextItemWidth(w);
        return slider((std::string("##") + label).c_str(), type, v, lo, hi, fmt, flags);
    }
    const ImGuiStyle& st = ImGui::GetStyle();
    const ImGuiID id = win->GetID(label);
    const ImVec2 a = win->DC.CursorPos, b(a.x + ImGui::CalcItemWidth(), a.y + ImGui::GetFrameHeight());
    ImDrawList* dl = win->DrawList;
    static ImDrawListSplitter layers;
    layers.Split(dl, 2);
    layers.SetCurrentChannel(dl, 1);
    const ImGuiCol hidden[] = {ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive};
    for (ImGuiCol c : hidden) ImGui::PushStyleColor(c, ImVec4(0, 0, 0, 0));
    fx::nextIsField();
    const bool changed = ImGui::SliderScalar(label, type, v, lo, hi, fmt, flags);
    ImGui::PopStyleColor(IM_ARRAYSIZE(hidden));
    layers.SetCurrentChannel(dl, 0);

    const bool active = ImGui::IsItemActive();
    dl->AddRectFilled(a, b, ImGui::GetColorU32(active ? ImGuiCol_FrameBgActive : ImGui::IsItemHovered() ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg), st.FrameRounding);
    if (!ImGui::TempInputIsActive(id)) {
        const bool whole = type == ImGuiDataType_S32;
        auto num = [&](const void* p) { return whole ? double(*static_cast<const int*>(p)) : double(*static_cast<const float*>(p)); };
        const double l = num(lo), h = num(hi), x = std::clamp(num(v), std::min(l, h), std::max(l, h));
        auto at = [&](double q) { return grabAt(a.x, b.x, q, l, h, whole, flags); };
        const float s = ImGui::GetFontSize() / 15.0f, px = at(x);
        const ImVec2 grip(px, (a.y + b.y) * 0.5f);
        finger::item(finger::Under::SlideX, &grip);
        const bool centred = l < 0 && h > 0 && std::min(-l, h) > 0.5 * std::max(-l, h);  // +-24 dB: desde el cero
        const float from = centred ? at(0) : a.x + 2, y0 = a.y + 2, y1 = b.y - 2;
        const bool lt = theme::currentPalette().light, off = (ImGui::GetItemFlags() & ImGuiItemFlags_Disabled) != 0;
        const float k = off ? 0.4f : 1.0f;
        const float f0 = std::min(from, px), f1 = std::max(from, px), r = std::max(0.0f, st.FrameRounding - 2);
        if (f1 - f0 > (centred ? 1.0f : r)) {
            const int i0 = dl->VtxBuffer.Size;
            dl->AddRectFilled(ImVec2(f0, y0), ImVec2(f1, y1), IM_COL32_WHITE, centred ? 0.0f : r, ImDrawFlags_RoundCornersLeft);
            for (int i = i0; i < dl->VtxBuffer.Size; ++i) {  // mas luz cuanto mas cerca de la marca
                ImDrawVert& q = dl->VtxBuffer[i];
                const float near = std::clamp(1.0f - std::abs(px - q.pos.x) / (f1 - f0), 0.0f, 1.0f);
                const float edge = float((q.col >> IM_COL32_A_SHIFT) & 0xFF) / 255.0f;  // conserva el borde suave
                q.col = col(kViolet, edge * k * (lt ? 0.14f + 0.20f * near : 0.22f + 0.36f * near));
            }
        }
        if (centred) dl->AddLine(ImVec2(from, y0 + 1), ImVec2(from, y1 - 1), col(kText2, 0.45f * k), 1.0f);
        char text[64];
        ImGui::DataTypeFormatString(text, IM_ARRAYSIZE(text), type, v, fmt);
        const float half = ImGui::CalcTextSize(text).x * 0.5f + 4 * s, mid = (a.x + b.x) * 0.5f, m = 1.25f * s;
        const ImU32 mark = col(lt ? kViolet : kVioletHi, k);
        if (active && !lt) fx::glowDot(dl, ImVec2(px, (y0 + y1) * 0.5f), 12 * s, col(kVioletHi, 0.55f));
        if (std::abs(px - mid) < half) {  // sobre el valor: dos muescas, para no taparlo
            dl->AddRectFilled(ImVec2(px - m, y0), ImVec2(px + m, y0 + 3.5f * s), mark, 1.0f);
            dl->AddRectFilled(ImVec2(px - m, y1 - 3.5f * s), ImVec2(px + m, y1), mark, 1.0f);
        } else {
            dl->AddRectFilled(ImVec2(px - m, y0), ImVec2(px + m, y1), mark, 1.0f);
        }
    }
    layers.Merge(dl);
    return changed;
}

bool sliderFloat(const char* label, float* v, float lo, float hi, const char* fmt, ImGuiSliderFlags flags) {
    return slider(label, ImGuiDataType_Float, v, &lo, &hi, fmt, flags);
}

bool sliderInt(const char* label, int* v, int lo, int hi, const char* fmt, ImGuiSliderFlags flags) {
    return slider(label, ImGuiDataType_S32, v, &lo, &hi, fmt, flags);
}

void helpMarker(const char* text) {
    if (!phone::touch()) {
        ImGui::TextDisabled("(?)");
        ImGui::SetItemTooltip("%s", text);
        return;
    }
    const float s = ImGui::GetFontSize() / 15.0f, d = 30 * s;
    ImGui::PushID(text);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##ayuda", ImVec2(d, tap(0)))) ImGui::OpenPopup("ayuda");
    const ImVec2 c(p.x + d * 0.5f, p.y + tap(0) * 0.5f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddCircle(c, 10 * s, col(kText2), 0, 1.4f * s);
    dl->AddText(ImVec2(c.x - ImGui::CalcTextSize("?").x * 0.5f, c.y - ImGui::GetTextLineHeight() * 0.5f), col(kText2), "?");
    if (ImGui::BeginPopup("ayuda")) {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * s, 6 * s));
        ImGui::PushTextWrapPos(phone::on() ? 0.0f : 340 * s);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::PopStyleVar();
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

void pendingBadge(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, vec(kYellow, 0.85f));
    ImGui::TextUnformatted("PENDIENTE");
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", text);
    ImGui::PopTextWrapPos();
}

std::string formatDb(float db) {
    if (db <= -120.0f) return "-inf";
    char buf[16];
    std::snprintf(buf, sizeof buf, "%+.1f", db);
    return buf;
}

}  // namespace surge::ui
#include <utility>
