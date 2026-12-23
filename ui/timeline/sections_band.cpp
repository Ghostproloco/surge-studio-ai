#include "ui/timeline/sections_band.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

#include "engine/timeline/edit_time.h"
#include "services/util/paths.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/fx/fx.h"
#include "ui/mobile/finger.h"
#include "ui/mobile/phone.h"
#include "ui/theme/theme.h"

namespace surge::sections {

using namespace surge::theme;
using namespace surge::ui;

namespace {

struct Kind {
    const char* word;       // trozo de la palabra, en minusculas
    const char* shortName;  // cuando no cabe el nombre
    unsigned color;
};
// "Pre-estribillo" antes que "estribillo": se mira en este orden.
constexpr Kind kKinds[] = {{"intro", "In", 0x5B8CFF},  {"pre", "Pre", 0x22D3EE},   {"estrib", "E", 0xFF4FA3}, {"coro", "C", 0xFF4FA3}, {"hook", "E", 0xFF4FA3},
                           {"verso", "V", 0x8965FF},   {"estrofa", "V", 0x8965FF}, {"puente", "Pu", 0xF0883E}, {"drop", "Dr", 0xFF5C5C}, {"instrumental", "Ins", 0xE3B341},
                           {"final", "Fin", 0x3DDA92}, {"outro", "Fin", 0x3DDA92}};
constexpr const char* kNames[] = {"Intro", "Verso", "Pre-estribillo", "Estribillo", "Puente", "Drop", "Instrumental", "Final"};
constexpr unsigned kOther = 0x8B93A7;

const Kind* kindOf(const std::string& name) {
    std::string low;
    for (char c : name) low += char(std::tolower(static_cast<unsigned char>(c)));
    for (const Kind& k : kKinds)
        if (low.find(k.word) != std::string::npos) return &k;
    return nullptr;
}

// "Verso 2" -> "V2"; si no es de un tipo conocido, sus primeras letras.
std::string shortName(const std::string& name) {
    const Kind* k = kindOf(name);
    std::string out = k ? k->shortName : name.substr(0, 3);
    if (k)
        for (char c : name)
            if (c >= '0' && c <= '9') out += c;
    return out;
}

struct Drag {
    bool active = false, moved = false, held = false;  // 'held': con el dedo, se ha mantenido pulsada
    std::string id;
    float mouseX0 = 0, grab = 0;
    int64_t target = -1;
};
Drag g_drag;
std::string g_menu;       // parte del menu abierto (vacio: un sitio libre)
int64_t g_at = 0;         // donde se pone la nueva
std::string g_text;       // nombre que se esta escribiendo
bool g_openName = false;

// Los clips que suenan de verdad dentro (no los que solo asoman por el borde).
std::vector<std::string> clipsInside(const Project& p, int64_t from, int64_t to) {
    const int64_t slack = p.sampleRate / 20;
    std::vector<std::string> ids;
    for (const Track& t : p.tracks)
        for (const Clip& c : t.clips)
            if (c.start < to - slack && c.end() > from + slack) ids.push_back(c.id);
    return ids;
}

int64_t barAt(const App& app, double pos) {
    const double bar = app.project_.samplesPerBar();
    return std::max<int64_t>(0, std::llround(std::floor(pos / bar + 0.25) * bar));
}

void askName(int64_t at, const std::string& id, const std::string& name) {
    g_menu = id;
    g_at = at;
    g_text = name;
    g_openName = true;
}

void rename(App& app, const std::string& id, const std::string& name) {
    for (Marker& m : app.project_.markers)
        if (m.id == id && m.name != name) {
            app.beginEdit("Nombre de la parte");
            m.name = name;
            app.endEdit();
            return;
        }
}

void namePopup(App& app) {
    if (g_openName) {
        g_openName = false;
        ImGui::OpenPopup("##parte");
    }
    if (!ImGui::BeginPopup("##parte")) return;
    const float s = app.uiScale(), w = phone::on() ? (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f : 128 * s;
    if (phone::touch()) ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 10 * s));
    ImGui::TextDisabled(g_menu.empty() ? "Nueva parte en el compás %.0f" : "Nombre de la parte", double(g_at) / app.project_.samplesPerBar() + 1);
    std::string pick;
    for (int i = 0; i < IM_ARRAYSIZE(kNames); ++i) {
        if (i % 2) ImGui::SameLine();
        ImGui::PushID(i);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        if (ImGui::Button(kNames[i], ImVec2(w, 0))) pick = kNames[i];
        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(p.x + 4 * s, p.y + 5 * s), ImVec2(p.x + 7 * s, p.y + ImGui::GetFrameHeight() - 5 * s), col(kindOf(kNames[i])->color), 2 * s);
        ImGui::PopID();
    }
    ImGui::SetNextItemWidth(2 * w + ImGui::GetStyle().ItemSpacing.x);
    if (ImGui::IsWindowAppearing() && !g_menu.empty() && mayFocus()) ImGui::SetKeyboardFocusHere();
    inputText("##otro", &g_text, "Otro nombre...");
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();  // de una vez, tambien si se esta escribiendo
    if (ImGui::IsItemDeactivated() && (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) && !g_text.empty()) pick = g_text.substr(0, 40);
    if (phone::touch()) {
        ImGui::BeginDisabled(g_text.empty());
        if (primaryButton("Ponerle ese nombre", ImVec2(-1, 0))) pick = g_text.substr(0, 40);
        ImGui::EndDisabled();
        ImGui::PopStyleVar();
    }
    if (!pick.empty()) {
        if (g_menu.empty())
            create(app, g_at, pick);
        else
            rename(app, g_menu, pick);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void contextMenu(App& app, const std::vector<Block>& blocks) {
    if (!ImGui::BeginPopup("##partectx")) return;
    Project& P = app.project_;
    const double bar = P.samplesPerBar();
    const auto it = std::find_if(blocks.begin(), blocks.end(), [](const Block& b) { return b.id == g_menu; });
    if (it == blocks.end()) {
        ImGui::TextDisabled("Compás %.0f", double(g_at) / bar + 1);
        ImGui::Separator();
        if (ImGui::MenuItem("Empezar una parte aquí...")) askName(g_at, "", "");
        if (ImGui::MenuItem("Insertar 4 compases vacíos")) {
            app.beginEdit("Insertar 4 compases");
            edit::insertTime(P, g_at, std::llround(4 * bar));
            app.endEdit();
        }
        ImGui::EndPopup();
        return;
    }
    const Block b = *it;
    auto item = [&](const char* text, const std::string& undoLabel, auto change) {
        if (!ImGui::MenuItem(text)) return;
        app.beginEdit(undoLabel);
        change();
        app.endEdit();
    };
    ImGui::TextDisabled("%s  (compases %.0f a %.0f)", b.name.c_str(), double(b.from) / bar + 1, double(b.to) / bar);
    ImGui::Separator();
    if (g_at > b.from && g_at < b.to) {
        char text[64];
        std::snprintf(text, sizeof text, "Empezar otra parte en el compás %.0f...", double(g_at) / bar + 1);
        if (ImGui::MenuItem(text)) askName(g_at, "", "");
        ImGui::Separator();
    }
    item("Duplicar a continuación", "Duplicar: " + b.name, [&] { app.setClipSelection(edit::duplicateTime(P, b.from, b.to, b.to)); });
    item("Insertar 4 compases antes", "Insertar 4 compases", [&] { edit::insertTime(P, b.from, std::llround(4 * bar)); });
    item("Borrar y cerrar el hueco", "Borrar: " + b.name, [&] { app.toast(remove(P, b) + ".", kText2, 5); });
    ImGui::Separator();
    item("Repetir en bucle", "Zona de bucle", [&] {
        P.loopStart = b.from;
        P.loopEnd = b.to;
        P.loopEnabled = true;
    });
    if (ImGui::MenuItem("Seleccionar sus clips")) app.setClipSelection(clipsInside(P, b.from, b.to));
    ImGui::Separator();
    if (ImGui::MenuItem("Cambiar el nombre...")) askName(b.from, b.id, b.name);
    item("Quitar solo el nombre", "Quitar la parte", [&] { std::erase_if(P.markers, [&](const Marker& m) { return m.id == b.id; }); });
    ImGui::EndPopup();
}

}  // namespace

std::vector<Block> list(const Project& p) {
    std::vector<Marker> marks = p.markers;
    std::stable_sort(marks.begin(), marks.end(), [](const Marker& a, const Marker& b) { return a.position < b.position; });
    const double bar = p.samplesPerBar();
    std::vector<Block> out;
    for (size_t i = 0; i < marks.size(); ++i) {
        const Marker& m = marks[i];
        // La ultima acaba en el compas mas cercano al final, sin contar la cola de un efecto o de un golpe.
        const int64_t to = i + 1 < marks.size() ? marks[i + 1].position
                                                : std::max<int64_t>(m.position + std::llround(bar), std::llround(std::floor(double(p.contentEnd()) / bar + 0.25) * bar));
        const Kind* k = kindOf(m.name);
        out.push_back({m.id, m.name, m.position, to, k ? k->color : kOther});
    }
    return out;
}

std::string remove(Project& p, const Block& b) {
    if (edit::beforeTimeEdit) edit::beforeTimeEdit(p, {b.from, b.to});
    const int64_t bar = std::llround(p.samplesPerBar());
    const bool room = edit::leadIn(p, b.to) > b.from && b.to - b.from > bar;
    edit::deleteTime(p, b.from, room ? b.to - bar : b.to);
    if (!room) return b.name + " quitada";
    p.markers.insert(p.markers.begin(), {b.id, b.name, b.from});
    std::stable_sort(p.markers.begin(), p.markers.end(), [](const Marker& x, const Marker& y) { return x.position < y.position; });
    return b.name + " quitada. Dejo un compás delante, porque la voz entra un poco antes";
}

int64_t makeRoom(Project& p, const Block& b) {
    if (edit::beforeTimeEdit) edit::beforeTimeEdit(p, {b.from, b.to});
    if (edit::leadIn(p, b.from) <= 0) return 0;
    const int64_t bar = std::llround(p.samplesPerBar());
    return edit::insertTime(p, 0, bar) ? bar : 0;
}

void create(App& app, int64_t pos, const std::string& name) {
    Project& P = app.project_;
    const int64_t near = P.sampleRate / 50;
    for (const Marker& m : P.markers)
        if (std::llabs(m.position - pos) < near) return rename(app, m.id, name);
    int same = 0;
    for (const Marker& m : P.markers)
        if (m.name == name || m.name.rfind(name + " ", 0) == 0) ++same;
    app.beginEdit("Parte: " + name);
    P.markers.push_back({newId(), same ? name + " " + std::to_string(same + 1) : name, pos});
    std::stable_sort(P.markers.begin(), P.markers.end(), [](const Marker& a, const Marker& b) { return a.position < b.position; });
    app.endEdit();
}

void ask(App& app, int64_t pos) { askName(barAt(app, double(pos)), "", ""); }

void draw(App& app, ImDrawList* dl, const View& v) {
    Project& P = app.project_;
    ImGuiIO& io = ImGui::GetIO();
    const float s = app.uiScale(), textY = v.y0 + (v.y1 - v.y0 - ImGui::GetTextLineHeight()) * 0.5f;
    const ImVec2 mouse = io.MousePos;
    const double bar = P.samplesPerBar();
    const bool lt = currentPalette().light;
    auto xOf = [&](double smp) { return float(v.laneX0 + (smp - v.viewStart) / v.spp); };
    auto smpAt = [&](float x) { return std::max(0.0, v.viewStart + double(x - v.laneX0) * v.spp); };
    const auto blocks = list(P);
    const bool inBand = v.hovered && mouse.y >= v.y0 && mouse.y < v.y1 && mouse.x >= v.laneX0;
    const int64_t playPos = app.engine_.position();

    dl->AddRectFilled(ImVec2(v.headX, v.y0), ImVec2(v.laneX1, v.y1), col(kBg2));
    if (!phone::on()) dl->AddText(ImVec2(v.headX + 10 * s, textY), col(kText2), "Partes");
    dl->PushClipRect(ImVec2(v.laneX0, v.y0), ImVec2(v.laneX1, v.bottom), true);
    const Block* over = nullptr;
    bool onName = false;  // el raton esta sobre el nombre de la parte, y no mas alla
    for (const Block& b : blocks) {
        const float x0 = xOf(double(b.from)), x1 = xOf(double(b.to)), left = std::max(x0, v.laneX0);
        if (x1 < v.laneX0 || x0 > v.laneX1) continue;
        const bool hover = inBand && mouse.x >= left && mouse.x < x1;
        if (hover) over = &b;
        const bool playing = playPos >= b.from && playPos < b.to;
        const bool leaving = g_drag.active && g_drag.moved && g_drag.id == b.id && !io.KeyCtrl;
        const float a = leaving ? 0.14f : hover ? 0.62f : playing ? 0.52f : 0.34f;
        const ImVec2 p0(x0 + 1, v.y0 + 2 * s), p1(std::max(x1 - 1, x0 + 2), v.y1 - 2 * s);
        dl->AddRectFilled(p0, p1, col(b.color, lt ? a * 0.8f : a), 4 * s);
        dl->AddRectFilled(p0, ImVec2(std::min(x0 + 4 * s, p1.x), p1.y), col(b.color), 4 * s, ImDrawFlags_RoundCornersLeft);
        if (hover || playing) dl->AddRect(p0, p1, col(b.color), 4 * s, 0, 1.5f * s);
        if (b.id == phone::state().section) dl->AddRect(p0, p1, col(kText), 4 * s, 0, 2 * s);
        dl->AddLine(ImVec2(x0, v.y1), ImVec2(x0, v.bottom), col(b.color, 0.28f));
        ImGui::PushFont(fonts().semibold);
        const float room = x1 - left - 12 * s;
        const std::string name = printable(b.name);
        const bool fits = ImGui::CalcTextSize(name.c_str()).x <= room;
        const std::string label = fits ? name : shortName(name);
        const float labelW = ImGui::CalcTextSize(label.c_str()).x;
        if (hover) onName = mouse.x < left + labelW + 16 * s || barAt(app, smpAt(mouse.x)) <= b.from || barAt(app, smpAt(mouse.x)) >= b.to;
        dl->PushClipRect(ImVec2(left, v.y0), ImVec2(x1 - 2 * s, v.y1), true);
        dl->AddText(ImVec2(left + 8 * s, textY), col(kText), label.c_str());
        dl->PopClipRect();
        ImGui::PopFont();
        char n[24];
        std::snprintf(n, sizeof n, "%.0f c", double(b.to - b.from) / bar);
        const float nw = ImGui::CalcTextSize(n).x;
        if (fits && room > labelW + nw + 12 * s) dl->AddText(ImVec2(x1 - nw - 8 * s, textY), col(kText, 0.65f), n);
    }
    if (blocks.empty())
        dl->AddText(ImVec2(v.laneX0 + 8 * s, textY), col(kText2, 0.8f), phone::touch() ? "Toca para poner intro, verso..." : inBand ? "Doble clic: poner aquí una intro, un verso, un estribillo..." : "Doble clic para marcar las partes de la canción");
    dl->PopClipRect();

    if (inBand && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        g_drag = Drag();
        const bool touch = phone::touch();
        g_drag.held = finger::held();
        if (touch && !over) {
            askName(barAt(app, smpAt(mouse.x)), "", "");
        } else if (!touch && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            if (over && onName)
                askName(over->from, over->id, over->name);
            else
                askName(barAt(app, smpAt(mouse.x)), "", "");
        } else if (over) {
            g_drag.active = true;
            g_drag.id = over->id;
            g_drag.mouseX0 = mouse.x;
            g_drag.grab = mouse.x - xOf(double(over->from));
        } else {
            app.seek(app.snapPosition(int64_t(smpAt(mouse.x))));
        }
    }
    if (inBand && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        g_menu = over ? over->id : "";
        g_at = barAt(app, smpAt(mouse.x));
        ImGui::OpenPopup("##partectx");
    }

    // Arrastrar: la parte va al borde de parte mas cercano, con todo lo que tiene dentro. Con Ctrl se copia.
    const auto held = std::find_if(blocks.begin(), blocks.end(), [](const Block& b) { return b.id == g_drag.id; });
    if (g_drag.active && held == blocks.end()) g_drag = Drag();
    if (g_drag.active) {
        const Block b = *held;
        const bool copy = io.KeyCtrl;
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            g_drag = Drag();
        } else if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (std::fabs(mouse.x - g_drag.mouseX0) > 5 * s) g_drag.moved = true;
            if (g_drag.moved) {
                g_drag.target = blocks.back().to;
                for (const Block& o : blocks)
                    if (std::fabs(xOf(double(o.from)) - mouse.x) < std::fabs(xOf(double(g_drag.target)) - mouse.x)) g_drag.target = o.from;
                const bool stays = !copy && g_drag.target >= b.from && g_drag.target <= b.to;
                const float x = mouse.x - g_drag.grab, w = xOf(double(b.to)) - xOf(double(b.from));
                ImDrawList* fg = ImGui::GetForegroundDrawList();
                fg->PushClipRect(ImVec2(v.laneX0, v.y0), ImVec2(v.laneX1, v.bottom), true);
                fg->AddRectFilled(ImVec2(x, v.y0 + 1), ImVec2(x + w, v.bottom), col(b.color, 0.10f), 4 * s);
                fg->AddRectFilled(ImVec2(x, v.y0 + 1), ImVec2(x + w, v.y1), col(b.color, 0.85f), 4 * s);
                fg->AddText(ImVec2(x + 9 * s, textY), col(kText), ((copy ? "+ " : "") + printable(b.name)).c_str());
                if (!stays) {
                    const float ix = xOf(double(g_drag.target));
                    fg->AddLine(ImVec2(ix, v.y0), ImVec2(ix, v.bottom), col(kText), 2.5f * s);
                    fg->AddCircleFilled(ImVec2(ix, (v.y0 + v.y1) / 2), 5 * s, col(kText));
                }
                fg->PopClipRect();
                if (stays)
                    ImGui::SetTooltip("Suéltala en otro sitio");
                else
                    ImGui::SetTooltip(copy ? "Copiar en el compás %.0f" : "Mover al compás %.0f", double(g_drag.target) / bar + 1);
            }
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        } else {
            const int64_t to = g_drag.target;
            const bool moved = g_drag.moved, still = g_drag.held && !moved;
            g_drag = Drag();
            if (phone::touch() && !moved) {  // con el dedo se elige: lo que se le puede hacer sale abajo
                app.clearClipSelection();
                app.selectedTrack_.clear();
                phone::state().section = b.id;
            }
            if (still) {
                g_menu = b.id;
                g_at = b.from;
                ImGui::OpenPopup("##partectx");
            } else if (!moved) {
                app.seek(b.from);
            } else if (copy || to < b.from || to > b.to) {
                app.beginEdit((copy ? "Copiar: " : "Mover: ") + b.name);
                std::vector<std::string> ids;
                const int64_t room = to == 0 ? makeRoom(P, b) : 0;   // si la voz entra antes de su compás, que quepa
                if (copy)
                    ids = edit::duplicateTime(P, b.from + room, b.to + room, to + room);
                else
                    edit::moveTime(P, b.from + room, b.to + room, to + room);
                app.endEdit();
                if (copy) app.setClipSelection(ids);
                app.toast((copy ? "Copiada: " : "Movida: ") + printable(b.name), kGreen, 3);
            }
        }
    } else if (over && !phone::touch() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        const std::string twice = onName ? "cambiar el nombre" : "empezar otra parte en el compás " + std::to_string(std::llround(double(barAt(app, smpAt(mouse.x))) / bar) + 1);
        ImGui::SetTooltip("%s\nArrastrar: moverla con todo lo que tiene dentro. Con Ctrl: copiarla.\nDoble clic: %s. Clic derecho: más.", printable(over->name).c_str(), twice.c_str());
    }
    if (phone::state().menu == phone::Menu::Section) {  // lo pide la tira de abajo del telefono
        phone::state().menu = phone::Menu::None;
        g_menu = phone::state().section;
        g_at = 0;
        ImGui::OpenPopup("##partectx");
    }
    contextMenu(app, blocks);
    namePopup(app);
}

}  // namespace surge::sections
