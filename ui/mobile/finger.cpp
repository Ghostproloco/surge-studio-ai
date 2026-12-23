#include "ui/mobile/finger.h"

#include <SDL.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#include <cfloat>
#include <cmath>

#include "imgui_internal.h"
#include "ui/mobile/phone.h"

namespace surge::finger {

namespace {

struct Area {
    ImGuiWindow* window = nullptr;
    ImRect rect;
    Under how = Under::Page;
    ImGuiID id = 0;
    ImVec2 from;
    bool jumps = true;   // sin 'from'
    bool typed = false;  // tocándolo se puede escribir el número
};

struct State {
    touch::Fingers fingers;
    std::vector<Area> drawn, areas;  // los de este fotograma y los del anterior
    Area on;                         // donde se apoyó el dedo
    ImGuiWindow* window = nullptr;   // la ventana de debajo, y la que se está desplazando
    ImGuiWindow* rolling = nullptr;
    ImVec2 shift, rest;              // del dedo a lo cogido; lo que falta por desplazar para llegar a un píxel entero
    ImVec2 at{-FLT_MAX, -FLT_MAX};   // dónde se le ha dicho a ImGui que está
    Move move;
    bool held = false;
    int show = 0;  // fotogramas que faltan para enseñar el campo: la ventana cambia antes de medida
    float deaf0 = 0, deaf1 = 0;  // la franja en la que no se atiende, y hasta cuándo
    double deafUntil = 0;
};
State& S() {
    static State s;
    return s;
}

double seconds() { return double(SDL_GetTicks()) / 1000; }

// Con un menú abierto, lo de detrás no se toca: el primer toque lo cierra.
bool behindPopup(const ImGuiWindow* w) {
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    if (g.OpenPopupStack.Size == 0) return false;
    for (const ImGuiPopupData& p : g.OpenPopupStack)
        if (p.Window && w && w->RootWindow == p.Window->RootWindow) return false;
    return true;
}

Under look(float x, float y) {
    State& s = S();
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    const ImVec2 p(x, y);
    s.on = {};
    s.rolling = nullptr;
    s.window = g.HoveredWindow;
    if (!s.window || behindPopup(s.window)) return s.window = nullptr, Under::Page;
    if (g.MouseCursor == ImGuiMouseCursor_TextInput) return Under::Page;  // un cuadro de texto se toca para escribir, y se desplaza
    for (size_t i = s.areas.size(); i-- > 0;) {
        const Area& a = s.areas[i];
        if (a.window->RootWindow != s.window->RootWindow || !a.rect.Contains(p)) continue;
        s.on = a;
        return a.how;
    }
    return Under::Page;
}

bool canRoll(const ImGuiWindow* w, float dx, float dy) {
    if (std::fabs(dy) >= std::fabs(dx)) return w->ScrollMax.y > 0 && (dy > 0 ? w->Scroll.y > 0 : w->Scroll.y < w->ScrollMax.y);
    return w->ScrollMax.x > 0 && (dx > 0 ? w->Scroll.x > 0 : w->Scroll.x < w->ScrollMax.x);
}

// La ventana de debajo que se pueda mover hacia ahí, de dentro afuera. Una vez elegida, es esa hasta soltar.
void roll(float dx, float dy) {
    State& s = S();
    if (!s.rolling)
        for (ImGuiWindow* w = s.window; w && !s.rolling; w = w->ParentWindow)
            if (canRoll(w, dx, dy)) s.rolling = w;
    if (!s.rolling || !s.rolling->WasActive) return;
    s.rest.x += dx, s.rest.y += dy;
    const ImVec2 whole(std::trunc(s.rest.x), std::trunc(s.rest.y));
    s.rest.x -= whole.x, s.rest.y -= whole.y;
    ImGuiWindow* const w = s.rolling;
    if (whole.y != 0 && w->ScrollMax.y > 0) ImGui::SetScrollY(w, (w->ScrollTarget.y < FLT_MAX ? w->ScrollTarget.y : w->Scroll.y) - whole.y);
    if (whole.x != 0 && w->ScrollMax.x > 0) ImGui::SetScrollX(w, (w->ScrollTarget.x < FLT_MAX ? w->ScrollTarget.x : w->Scroll.x) - whole.x);
}

}  // namespace

void area(ImVec2 a, ImVec2 b, Under how, ImGuiID id, const ImVec2* from) {
    ImGuiWindow* const w = ImGui::GetCurrentContext()->CurrentWindow;
    ImRect r(a, b);
    r.ClipWithFull(w->ClipRect);
    if (r.GetWidth() <= 0 || r.GetHeight() <= 0) return;
    S().drawn.push_back({w, r, how, id, from ? *from : ImVec2(), !from, false});
}

void item(Under how, const ImVec2* from) {
    const ImGuiLastItemData& d = ImGui::GetCurrentContext()->LastItemData;
    if (d.ItemFlags & ImGuiItemFlags_Disabled) return;
    const bool typed = !S().drawn.empty() && S().drawn.back().id == d.ID && S().drawn.back().typed;
    const ImVec2 more = ImGui::GetStyle().TouchExtraPadding;  // el mismo que da ImGui a lo que se pulsa
    area(ImVec2(d.Rect.Min.x - more.x, d.Rect.Min.y - more.y), ImVec2(d.Rect.Max.x + more.x, d.Rect.Max.y + more.y), how, d.ID, from);
    if (!S().drawn.empty()) S().drawn.back().typed = typed;
}

void field() {
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    const ImGuiLastItemData& d = g.LastItemData;
    if (d.ItemFlags & ImGuiItemFlags_Disabled) return;
    const ImRect& r = d.NavRect;
    area(r.Min, r.Max, Under::SlideX, d.ID);
    if (!S().drawn.empty() && S().drawn.back().id == d.ID) S().drawn.back().typed = true;
    if (d.ID == g.ActiveId && S().show > 0 && --S().show == 0) ImGui::ScrollToRectEx(g.CurrentWindow, r, ImGuiScrollFlags_KeepVisibleEdgeY);
}
void showField() { S().show = 3; }

Move canvas(ImGuiID id) { return S().on.id == id && S().on.how == Under::Canvas ? S().move : Move(); }
bool held() { return S().held; }
bool down() { return S().fingers.count() == 1 && S().fingers.waiting(); }
const std::vector<touch::Key>& keys(ImGuiID id) {
    static const std::vector<touch::Key> none;
    return S().on.id == id && S().on.how == Under::Keys ? S().fingers.keys() : none;
}

void feed(const SDL_Event& ev, SDL_Window* window) {
    int w = 1, h = 1;
    SDL_GetWindowSize(window, &w, &h);
    const double t = seconds();
    if (ev.type == SDL_FINGERDOWN && t < S().deafUntil && ev.tfinger.y * float(h) >= S().deaf0 && ev.tfinger.y * float(h) < S().deaf1) return;
    if (ev.type == SDL_FINGERDOWN) S().fingers.down(ev.tfinger.fingerId, ev.tfinger.x * float(w), ev.tfinger.y * float(h), t);
    if (ev.type == SDL_FINGERMOTION) S().fingers.move(ev.tfinger.fingerId, ev.tfinger.x * float(w), ev.tfinger.y * float(h), t);
    if (ev.type == SDL_FINGERUP) S().fingers.up(ev.tfinger.fingerId, t);
}

void lost() { S().fingers.lost(seconds()); }
void ignore(float y0, float y1, double s) { S().deaf0 = y0, S().deaf1 = y1, S().deafUntil = seconds() + s; }
bool idle() { return S().fingers.idle(); }

void step() {
    State& s = S();
    s.areas.swap(s.drawn);
    s.drawn.clear();
    s.move = {};
    if (s.fingers.idle()) return;
    ImGuiIO& io = ImGui::GetIO();
    using K = touch::Act;
    const auto point = [&](float x, float y) {
        s.at = ImVec2(x, y);
        io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
        io.AddMousePosEvent(x, y);
    };
    point(s.at.x, s.at.y);  // en el ordenador, SDL dice en cada fotograma dónde está el ratón: manda el dedo
    for (const touch::Act& a : s.fingers.step(seconds(), look)) {
        switch (a.kind) {
            case K::Point:
                s.held = false;
                point(a.x, a.y);
                break;
            case K::Press:
                s.shift = s.on.jumps ? ImVec2() : ImVec2(s.on.from.x - a.x, s.on.from.y - a.y);
                point(a.x + s.shift.x, a.y + s.shift.y);
                io.AddMouseButtonEvent(0, true);
                break;
            case K::Drag: point(a.x + s.shift.x, a.y + s.shift.y); break;
            case K::Release: io.AddMouseButtonEvent(0, false); break;
            case K::Tap:
                if (!phone::touch()) {  // un portátil táctil: un clic de siempre
                    io.AddMouseButtonEvent(0, true);
                    io.AddMouseButtonEvent(0, false);
                } else if (s.on.typed) {  // como Ctrl y clic: escribir el número
                    const ImGuiKey ctrl = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
                    io.AddKeyEvent(ctrl, true);
                    io.AddMouseButtonEvent(0, true);
                    io.AddMouseButtonEvent(0, false);
                    io.AddKeyEvent(ctrl, false);
                } else {  // no se escribe: sus opciones
                    io.AddMouseButtonEvent(1, true);
                    io.AddMouseButtonEvent(1, false);
                }
                break;
            case K::Hold:
                s.held = s.on.how != Under::Page;
#ifdef __EMSCRIPTEN__
                EM_ASM({ if (navigator.vibrate) navigator.vibrate(12); });  // se nota que se ha cogido (en el iPhone no se puede)
#endif
                if (s.held) break;
                io.AddMouseButtonEvent(1, true);
                io.AddMouseButtonEvent(1, false);
                break;
            case K::Pan:
                if (s.on.how == Under::Canvas) s.move.dx += a.dx, s.move.dy += a.dy;
                else roll(a.dx, a.dy);
                break;
            case K::Zoom: s.move.zoom *= a.dx, s.move.x = a.x, s.move.y = a.y; break;
            case K::Leave:
                s.held = false;
                point(-FLT_MAX, -FLT_MAX);
                break;
        }
    }
}

}  // namespace surge::finger
