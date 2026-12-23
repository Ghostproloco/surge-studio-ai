#include "ui/mobile/phone.h"

#include <algorithm>
#include <cfloat>
#include <cstring>

#include "imgui_internal.h"
#include "ui/fx/fx.h"
#include "ui/fx/imgui_hooks.h"
#include "ui/mobile/finger.h"
#include "ui/theme/theme.h"

namespace surge::phone {

using namespace theme;
using namespace ui;

State& state() {
    static State s;
    return s;
}

namespace {

float unit() { return ImGui::GetFontSize() / 15.0f; }

constexpr ImGuiWindowFlags kFixed = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                                    ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings;

// ---- Menús, globos y preguntas -----------------------------------------------------------------------------------------
// Un menú sale desde abajo, a todo lo ancho y al alcance del pulgar. Una pregunta, en el centro de lo que se ve. Un globo, por
// encima del dedo y sin salirse. Ninguna ventana tiene que saber nada de esto: se hace al abrirlas.

// Lo que se ve de la pantalla, encima del teclado si lo hay.
Box visible() {
    const State& S = state();
    const ImVec2 v = ImGui::GetMainViewport()->Size;
    return {S.in.left, S.in.top, v.x - S.in.right, v.y - std::max(S.in.keyboard, S.in.bottom)};
}

bool isMenu(ImGuiWindowFlags f) { return (f & ImGuiWindowFlags_Popup) && !(f & ImGuiWindowFlags_Modal); }

void beforeWindow(const char*, ImGuiWindowFlags f) {
    const State& S = state();
    if (!S.touch || !(f & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip))) return;
    const Box v = visible();
    const float s = unit();
    if (f & ImGuiWindowFlags_Tooltip) {
        const ImVec2 m = ImGui::GetIO().MousePos;
        if (!ImGui::IsMousePosValid(&m)) return;
        const bool below = m.y - v.y0 < 120 * s;
        const float x = std::clamp((m.x - v.x0) / std::max(1.0f, v.w()), 0.0f, 1.0f);  // cuanto más a un lado, más se aparta de él
        ImGui::SetNextWindowPos(ImVec2(v.x0 + 6 * s + x * (v.w() - 12 * s), m.y + (below ? 44 : -36) * s), ImGuiCond_Always, ImVec2(x, below ? 0.0f : 1.0f));
        return;
    }
    if (!S.on) return;
    if (isMenu(f)) {
        const float w = std::min(v.w(), 560 * s), more = 18 * s;  // las esquinas de abajo quedan fuera de la pantalla
        ImGui::SetNextWindowPos(ImVec2((v.x0 + v.x1) * 0.5f, (S.in.keyboard > 0 ? v.y1 : ImGui::GetMainViewport()->Size.y) + more), ImGuiCond_Always, ImVec2(0.5f, 1));
        ImGui::SetNextWindowSizeConstraints(ImVec2(w, 0), ImVec2(w, (v.y1 - v.y0) * (S.at.land ? 0.94f : 0.78f) + more));
    } else {
        const float w = std::min(v.w() - 16 * s, 520 * s);
        ImGui::SetNextWindowPos(ImVec2((v.x0 + v.x1) * 0.5f, (v.y0 + v.y1) * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSizeConstraints(ImVec2(w, 0), ImVec2(w, v.h() - 12 * s));
    }
}

// Lo que se le ha cambiado a una ventana al abrirla, para devolverlo al cerrarla. El espacio entre filas se pone a mano y no con
// PushStyleVar: muchas ventanas hacen PopStyleVar justo después de abrirse, y se llevarían este.
struct Changed {
    ImGuiWindow* window;
    ImVec2 was, now;  // iguales: no se ha tocado
};
std::vector<Changed> g_changed;

void restore(const Changed& c) {
    ImVec2& gap = ImGui::GetStyle().ItemSpacing;
    if (gap.x == c.now.x && gap.y == c.now.y) gap = c.was;
}

void afterWindow(ImGuiWindow* w) {
    const State& S = state();
    if (!S.touch) return;
    const float s = unit();
    const ImVec2 gap = ImGui::GetStyle().ItemSpacing;
    Changed p{w, gap, gap};
    if (!(w->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip))) {
        if (!S.on || (w->Flags & ImGuiWindowFlags_HorizontalScrollbar)) return;
        ImGui::PushTextWrapPos(0.0f);  // en una pantalla estrecha, ninguna frase se corta: baja de línea
        g_changed.push_back(p);
        return;
    }
    if (w->Flags & ImGuiWindowFlags_Tooltip) {
        ImGui::PushTextWrapPos(std::min(320 * s, visible().w() - 40 * s));
    } else {
        if (isMenu(w->Flags)) ImGui::GetStyle().ItemSpacing = p.now = ImVec2(12 * s, 44 * s - ImGui::GetTextLineHeight());  // filas de 44 px
        ImGui::PushTextWrapPos(S.on ? 0.0f : -1.0f);
        if (S.on && isMenu(w->Flags) && !(w->Flags & ImGuiWindowFlags_ChildWindow)) {
            // Lo de detrás se oscurece: se ve que tocar fuera lo cierra.
            const ImVec2 v = ImGui::GetMainViewport()->Size;
            ImDrawList* dl = w->DrawList;
            dl->PushClipRect(ImVec2(0, 0), v, false);
            const ImU32 dim = col(0x000000, currentPalette().light ? 0.28f : 0.45f);
            const ImRect r = w->Rect();
            dl->AddRectFilled(ImVec2(0, 0), ImVec2(v.x, r.Min.y), dim);
            if (r.Min.x > 1) dl->AddRectFilled(ImVec2(0, r.Min.y), ImVec2(r.Min.x, v.y), dim), dl->AddRectFilled(ImVec2(r.Max.x, r.Min.y), v, dim);
            const float mid = (r.Min.x + r.Max.x) * 0.5f;
            dl->AddRectFilled(ImVec2(mid - 18 * s, r.Min.y + 5 * s), ImVec2(mid + 18 * s, r.Min.y + 9 * s), col(kText2, 0.5f), 2 * s);
            dl->PopClipRect();
            ImGui::Dummy(ImVec2(0, 1));
        }
    }
    g_changed.push_back(p);
}

void endingWindow(ImGuiWindow* w) {
    if (g_changed.empty() || g_changed.back().window != w) return;
    const Changed p = g_changed.back();
    g_changed.pop_back();
    if (state().on && isMenu(w->Flags) && !(w->Flags & ImGuiWindowFlags_ChildWindow)) ImGui::Dummy(ImVec2(0, state().in.keyboard > 0 ? 0 : state().in.bottom));
    ImGui::PopTextWrapPos();
    restore(p);
}

void frame(ImDrawList* dl, ImVec2 a, ImVec2 b, unsigned color, float hv, float r) {
    const bool lt = currentPalette().light;
    const unsigned bg = mix(kPanelHi, color, 0.05f + 0.14f * hv);
    fx::gradientV(dl, a, b, mix(bg, 0xFFFFFF, lt ? 0.7f : 0.04f), mix(bg, kBg, lt ? 0.04f : 0.28f), r);
    dl->AddRect(a, b, col(mix(kBorder, color, 0.18f + 0.7f * hv)), r);
}

void badge(ImDrawList* dl, ImVec2 c, float half, Icon icon, unsigned color, bool off) {
    const ImVec2 a(c.x - half, c.y - half), b(c.x + half, c.y + half);
    const float r = half * 0.5f;
    if (off) {
        dl->AddRectFilled(a, b, col(kBorder, 0.5f), r);
    } else {
        fx::gradientV(dl, a, b, mix(color, 0xFFFFFF, 0.16f), mix(color, 0x000000, 0.22f), r);
        dl->AddRect(a, b, col(0xFFFFFF, 0.20f), r);
    }
    drawIcon(dl, icon, c, half * 1.15f, col(off ? kTextOff : fx::relativeLuminance(color) > 0.36f ? 0x0B0D12 : 0xFFFFFF));
}

}  // namespace

void install() {
    fx::beforeWindow = beforeWindow;
    fx::afterWindow = afterWindow;
    fx::endingWindow = endingWindow;
}

void measure() {
    State& S = state();
    const ImVec2 v = ImGui::GetMainViewport()->Size;
    S.on = S.touch && fits(v.x, v.y);
    if (S.on) S.at = layout(v.x, v.y, S.in, unit(), S.bars, S.notice);
    static float keyboard = 0;
    if (S.in.keyboard > keyboard) finger::showField();
    keyboard = S.in.keyboard;
    for (; !g_changed.empty(); g_changed.pop_back()) restore(g_changed.back());  // por si el fotograma anterior se cortó a medias
}

void style(float s) {
    if (!state().touch) return;
    ImGui::GetIO().MouseDoubleClickMaxDist = 26 * s;  // el segundo toque nunca cae donde el primero
    ImGuiStyle& st = ImGui::GetStyle();
    st.FramePadding = ImVec2(12 * s, 14.5f * s);  // con letra de 15, controles de 44
    st.ItemSpacing = ImVec2(8 * s, 8 * s);
    st.ItemInnerSpacing = ImVec2(8 * s, 6 * s);
    st.WindowPadding = ImVec2(12 * s, 12 * s);
    st.FrameRounding = 9 * s;
    st.GrabRounding = 7 * s;
    st.PopupRounding = 18 * s;
    st.GrabMinSize = 24 * s;
    st.ScrollbarSize = 5 * s;  // solo para ver por dónde se va: se desplaza con el dedo
    st.TouchExtraPadding = ImVec2(4 * s, 4 * s);
}

void beginBar(const char* name, const Box& at, unsigned color, bool scrolls) {
    ImGui::SetNextWindowPos(ImVec2(at.x0, at.y0));
    ImGui::SetNextWindowSize(ImVec2(at.w(), at.h()));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, vec(color));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, scrolls ? ImVec2(14 * unit(), 14 * unit()) : ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    // Al volver de escribir reaparecen: si se quedaran con el foco, cerrarían la hoja que estuviera abierta.
    ImGui::Begin(name, nullptr, kFixed | ImGuiWindowFlags_NoNavInputs | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoFocusOnAppearing | (scrolls ? ImGuiWindowFlags_NoBackground : ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse));
    ImGui::PopStyleVar(4);
    ImGui::PopStyleColor();
}

bool begin(const char* name, bool* open, Icon icon, ImGuiWindowFlags flags) {
    State& S = state();
    const float s = unit();
    Box at = S.at.body;
    ImGui::GetCurrentContext()->NextWindowData.ClearFlags();  // la medida y el sitio que se le daban eran para el ordenador
    if (!S.bare) {
        // El título, con el mismo alto que la barra a la que tapa.
        const Box& top = S.at.top;
        if (top.h() > 1) {
            beginBar("##titulo", top, kBg);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float cy = (top.y0 + top.y1) * 0.5f, x = top.x0 + 12 * s, cross = 48 * s;
            const auto& L = fx::light();
            const unsigned c = L.off() ? kViolet : L.colorAt(0.05f);
            fx::gradientV(dl, ImVec2(x, cy - 14 * s), ImVec2(x + 28 * s, cy + 14 * s), mix(c, 0xFFFFFF, 0.12f), mix(c, 0x000000, 0.18f), 8 * s);
            drawIcon(dl, icon, ImVec2(x + 14 * s, cy), 17 * s, col(textOnAccent()));
            const char* end = std::strstr(name, "##");
            const std::string title(name, end ? end : name + std::strlen(name));
            if (open && barButton("cerrar", Icon::Cross, nullptr, ImVec2(top.x1 - cross, top.y0), ImVec2(cross, top.h()))) *open = false;
            const float right = open && S.tools ? S.tools(top, top.x1 - cross) : top.x1 - cross;
            ImGui::PushFont(fonts().semibold);
            const float size = ImGui::GetFontSize() * 1.15f, room = right - x - 44 * s;
            dl->AddText(ImGui::GetFont(), size, ImVec2(x + 38 * s, cy - size * 0.5f), col(kText), fitText(title.c_str(), room / 1.15f).c_str());
            ImGui::PopFont();
            dl->AddRectFilled(ImVec2(top.x0, top.y1 - 1), ImVec2(top.x1, top.y1), col(kBorder));
            ImGui::End();
        }
    } else {
        at.y1 -= S.strip;
    }
    ImGui::SetNextWindowDockID(0, ImGuiCond_Always);
    ImGui::SetNextWindowPos(ImVec2(at.x0, at.y0));
    ImGui::SetNextWindowSize(ImVec2(at.w(), at.h()));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
    const bool visible = ImGui::Begin(name, nullptr, (flags & ~ImGuiWindowFlags_AlwaysAutoResize) | kFixed | (S.bare ? ImGuiWindowFlags_NoBringToFrontOnFocus : 0));
    ImGui::PopStyleVar(3);
    return visible;
}

bool barButton(const char* id, Icon icon, const char* label, ImVec2 at, ImVec2 size, bool on, bool disabled, unsigned color) {
    const float s = unit();
    if (color == 0) color = kViolet;
    ImGui::SetCursorScreenPos(at);
    ImGui::BeginDisabled(disabled);
    const bool hit = ImGui::InvisibleButton(id, size);
    ImGui::EndDisabled();
    fx::tintItem(color);
    const float pr = fx::pressOf(ImGui::GetItemID());
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 c(at.x + size.x * 0.5f, at.y + (label ? size.y * 0.5f - 8 * s : size.y * 0.5f));
    const unsigned fg = disabled ? kTextOff : on ? mix(color, kText, 0.25f) : mix(kText2, kText, label ? 0.35f : 0.75f);
    if (on || pr > 0.01f) {
        const ImVec2 h(std::min(size.x * 0.46f, 27 * s), 15 * s);
        dl->AddRectFilled(ImVec2(c.x - h.x, c.y - h.y), ImVec2(c.x + h.x, c.y + h.y), col(color, on ? 0.24f + 0.2f * pr : 0.3f * pr), h.y);
    }
    drawIcon(dl, icon, c, 21 * s * (1 - 0.06f * pr), col(fg, disabled ? 0.6f : 1.0f));
    if (label) {
        ImFont* const f = on ? fonts().semibold : fonts().regular;
        float fs = ImGui::GetFontSize() * 0.78f;
        float w = f->CalcTextSizeA(fs, FLT_MAX, 0, label).x;
        if (w > size.x - 2 * s) fs *= (size.x - 2 * s) / w, w = size.x - 2 * s;
        dl->AddText(f, fs, ImVec2(at.x + (size.x - w) * 0.5f, c.y + 15 * s), col(fg, disabled ? 0.6f : 1.0f), label);
    }
    return hit;
}

bool row(const char* id, Icon icon, unsigned color, const char* title, const char* text, int mark, bool disabled) {
    const float s = unit(), w = ImGui::GetContentRegionAvail().x, lh = ImGui::GetTextLineHeight();
    const float room = w - (mark ? 104 : 66) * s, th = text ? ImGui::CalcTextSize(text, nullptr, false, room).y : 0;
    const float h = std::max(50 * s, text ? lh + th + 21 * s : 0);
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    ImGui::BeginDisabled(disabled);
    const bool hit = ImGui::InvisibleButton(id, ImVec2(w, h));
    ImGui::EndDisabled();
    fx::tintItem(color);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float pr = fx::pressOf(ImGui::GetItemID());
    dl->AddRectFilled(a, b, col(mix(kPanel, color, 0.20f * pr)), 12 * s);
    badge(dl, ImVec2(a.x + 28 * s, (a.y + b.y) * 0.5f), 16 * s, icon, color, disabled);
    const float x = a.x + 56 * s, y = text ? (a.y + b.y - lh - th - 3 * s) * 0.5f : (a.y + b.y - lh) * 0.5f;
    dl->AddText(fonts().semibold, ImGui::GetFontSize(), ImVec2(x, y), col(disabled ? kTextOff : kText), title);
    if (text) dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(x, y + lh + 3 * s), col(kText2, disabled ? 0.75f : 1.0f), text, nullptr, room);
    const float cy = (a.y + b.y) * 0.5f;
    if (mark == 1) {
        const float q = 4.5f * s, mx = b.x - 18 * s;
        const ImVec2 v[3] = {ImVec2(mx - q * 0.5f, cy - q), ImVec2(mx + q * 0.5f, cy), ImVec2(mx - q * 0.5f, cy + q)};
        dl->AddPolyline(v, 3, col(kText2), 0, 1.8f * s);
    } else if (mark >= 2) {
        const bool yes = mark == 3;
        const ImVec2 p(b.x - 58 * s, cy - 13 * s), q(b.x - 14 * s, cy + 13 * s);
        dl->AddRectFilled(p, q, col(yes ? kGreen : kBorder), 13 * s);
        dl->AddCircleFilled(ImVec2(yes ? q.x - 13 * s : p.x + 13 * s, cy), 10.5f * s, col(0xFFFFFF), 32);
    }
    return hit;
}

bool card(const char* id, Icon icon, unsigned color, const char* title, const char* text, ImVec2 size, bool disabled) {
    const float s = unit(), lh = ImGui::GetTextLineHeight();
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + size.x, a.y + size.y);
    ImGui::BeginDisabled(disabled);
    const bool hit = ImGui::InvisibleButton(id, size);
    ImGui::EndDisabled();
    fx::tintItem(color);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    frame(dl, a, b, disabled ? kBorder : color, fx::pressOf(ImGui::GetItemID()), 14 * s);
    badge(dl, ImVec2(a.x + 30 * s, a.y + 29 * s), 17 * s, icon, color, disabled);
    ImGui::PushFont(fonts().semibold);
    dl->AddText(ImVec2(a.x + 13 * s, a.y + 53 * s), col(disabled ? kTextOff : kText), fitText(title, size.x - 20 * s).c_str());
    ImGui::PopFont();
    const ImVec4 clip(a.x, a.y, b.x - 6 * s, b.y - 4 * s);
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize() * 0.9f, ImVec2(a.x + 13 * s, a.y + 55 * s + lh), col(kText2), text, nullptr, size.x - 22 * s, &clip);
    return hit;
}

void heading(const char* text) {
    ImGui::Dummy(ImVec2(0, 3 * unit()));
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
}

}  // namespace surge::phone
