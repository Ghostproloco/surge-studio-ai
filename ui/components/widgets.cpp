#include "ui/components/widgets.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "imgui_internal.h"
#include "ui/theme/theme.h"

namespace surge::ui {

using namespace surge::theme;

static ImVec2 operator+(ImVec2 a, ImVec2 b) { return ImVec2(a.x + b.x, a.y + b.y); }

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
        case Icon::Wave: {
            if (icon == Icon::File)
                dl->AddRect(c + ImVec2(-h * 0.5f, -h * 0.65f), c + ImVec2(h * 0.5f, h * 0.65f), color, 1.0f, 0, t);
            const float hs[] = {0.2f, 0.5f, 0.35f, 0.6f, 0.25f};
            for (int i = 0; i < 5; ++i) {
                float x = -h * 0.32f + i * h * 0.16f;
                float y = hs[i] * h * (icon == Icon::File ? 0.7f : 1.2f);
                dl->AddLine(c + ImVec2(x, -y), c + ImVec2(x, y), color, std::max(1.0f, t * 0.8f));
            }
            break;
        }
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
    unsigned bg = active ? mix(kPanelHi, activeColor, 0.30f) : kPanelHi;
    if (!disabled && hovered) bg = mix(bg, activeColor, 0.20f);
    if (!disabled && held) bg = mix(bg, activeColor, 0.35f);
    dl->AddRectFilled(pos, ImVec2(pos.x + size, pos.y + size), col(bg), 4.0f);
    if (active) dl->AddRect(pos, ImVec2(pos.x + size, pos.y + size), col(activeColor, 0.8f), 4.0f);
    unsigned fg = disabled ? kTextOff : (active ? mix(activeColor, kText, 0.25f) : kText);
    drawIcon(dl, icon, ImVec2(pos.x + size * 0.5f, pos.y + size * 0.5f), size * 0.62f, col(fg));
    if (tooltip && hovered) ImGui::SetItemTooltip("%s", tooltip);
    ImGui::PopID();
    return pressed && !disabled;
}

bool chipButton(const char* label, bool active, unsigned activeColor, ImVec2 size, const char* tooltip) {
    ImGui::PushStyleColor(ImGuiCol_Button, active ? vec(activeColor, 0.9f) : vec(kPanelHi));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? vec(activeColor) : vec(mix(kPanelHi, activeColor, 0.3f)));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, vec(activeColor));
    ImGui::PushStyleColor(ImGuiCol_Text, active ? vec(textOnAccent()) : vec(kText2));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2, 1));
    bool r = ImGui::Button(label, size);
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
    dl->AddRectFilled(ImVec2(cx - 2, trackTop), ImVec2(cx + 2, trackBot), col(kBg), 2.0f);
    // Marcas de escala.
    for (float m : {6.0f, 0.0f, -6.0f, -12.0f, -24.0f, -48.0f}) {
        float y = trackBot - faderPosFromDb(m) * trackH;
        dl->AddLine(ImVec2(p.x + 2, y), ImVec2(p.x + 7, y), col(m == 0.0f ? kText2 : kBorder));
    }
    float y = trackBot - faderPosFromDb(*db) * trackH;
    dl->AddRectFilled(ImVec2(cx - 2, y), ImVec2(cx + 2, trackBot), col(kViolet, 0.55f), 2.0f);
    const float capH = 18.0f * (size.x / 40.0f), capW = size.x * 0.62f;
    bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
    dl->AddRectFilled(ImVec2(cx - capW / 2, y - capH / 2), ImVec2(cx + capW / 2, y + capH / 2),
                      col(hot ? mix(kPanelHi, kText, 0.16f) : mix(kPanelHi, kText, 0.08f)), 3.0f);
    dl->AddLine(ImVec2(cx - capW / 2 + 3, y), ImVec2(cx + capW / 2 - 3, y), col(kText), 1.5f);
    ImGui::PopID();
    return changed;
}

bool panKnob(const char* id, float* pan, float d, bool* started) {
    ImGui::PushID(id);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##k", ImVec2(d, d));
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
    dl->PathStroke(col(kCyan), 0, 2.5f);
    dl->AddCircleFilled(c, r * 0.62f, col(ImGui::IsItemHovered() ? mix(kPanelHi, kText, 0.14f) : mix(kPanelHi, kText, 0.05f)), 20);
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
        dl->AddRectFilled(ImVec2(x0, top), ImVec2(x1, bot), col(kBg));
        float y = toY(vals[ch]);
        float yWarn = toY(-6.0f), yHot = toY(0.0f);
        if (y < bot) {
            dl->AddRectFilledMultiColor(ImVec2(x0, std::max(y, yWarn)), ImVec2(x1, bot), col(kGreen), col(kGreen),
                                        col(mix(kGreen, 0x000000, 0.2f)), col(mix(kGreen, 0x000000, 0.2f)));
            if (y < yWarn) dl->AddRectFilled(ImVec2(x0, std::max(y, yHot)), ImVec2(x1, yWarn), col(kYellow));
            if (y < yHot) dl->AddRectFilled(ImVec2(x0, y), ImVec2(x1, yHot), col(kRed));
        }
        if (holds[ch] > -60.0f) {
            float hy = toY(holds[ch]);
            dl->AddLine(ImVec2(x0, hy), ImVec2(x1, hy), col(holds[ch] > 0 ? kRed : kText), 1.0f);
        }
    }
}

void helpMarker(const char* text) {
    ImGui::TextDisabled("(?)");
    ImGui::SetItemTooltip("%s", text);
}

void pendingBadge(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, vec(kYellow, 0.85f));
    ImGui::TextUnformatted("PENDIENTE");
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::TextDisabled("%s", text);
}

std::string formatDb(float db) {
    if (db <= -120.0f) return "-inf";
    char buf[16];
    std::snprintf(buf, sizeof buf, "%+.1f", db);
    return buf;
}

}  // namespace surge::ui
