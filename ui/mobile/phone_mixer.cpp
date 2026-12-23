// El mezclador del teléfono: un canal debajo de otro, con el volumen tumbado y a todo lo ancho. El de la mezcla, siempre a la vista.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "imgui_internal.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/fx/fx.h"
#include "ui/mobile/finger.h"
#include "ui/mobile/phone.h"
#include "ui/theme/theme.h"

namespace surge {

using namespace theme;
using namespace ui;

namespace {

std::string g_unfolded;  // el canal desplegado

// El volumen tumbado, con el nivel de verdad por dentro. Se mueve lo que se mueve el dedo; alejándolo de la barra, cuatro veces más
// despacio, para afinar.
bool volume(const char* id, float* db, ImVec2 size, unsigned color, const MeterState& m, bool* started) {
    const float s = ImGui::GetFontSize() / 15.0f;
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + size.x, a.y + size.y);
    ImGui::InvisibleButton(id, size);
    finger::item(finger::Under::SlideX);
    *started = ImGui::IsItemActivated();
    const float cy = (a.y + b.y) * 0.5f, x0 = a.x + 13 * s, x1 = b.x - 13 * s, h = 11 * s;
    bool changed = false, fine = false;
    if (ImGui::IsItemActive()) {
        const ImGuiIO& io = ImGui::GetIO();
        fine = std::fabs(io.MousePos.y - cy) > 70 * s;
        if (io.MouseDelta.x != 0 && !*started) {
            *db = faderDbFromPos(std::clamp(faderPosFromDb(*db) + io.MouseDelta.x / (x1 - x0) * (fine ? 0.25f : 1.0f), 0.0f, 1.0f));
            changed = true;
        }
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const auto at = [&](float v) { return x0 + (x1 - x0) * faderPosFromDb(v); };
    dl->AddRectFilled(ImVec2(a.x, cy - h), ImVec2(b.x, cy + h), col(kBg), h);
    const float lv = std::max(m.db[0], m.db[1]), x = at(*db);
    if (lv > -60) {
        const float end = x0 + (x1 - x0) * std::clamp((lv + 60) / 66, 0.0f, 1.0f);
        dl->AddRectFilled(ImVec2(a.x + 2 * s, cy - h + 2 * s), ImVec2(end, cy + h - 2 * s), col(lv > 0 ? kRed : lv > -6 ? kYellow : kGreen, 0.55f), h);
    }
    dl->AddRectFilled(ImVec2(a.x + 2 * s, cy + 3 * s), ImVec2(x, cy + h - 2 * s), col(color, 0.55f), 3 * s);
    dl->AddRect(ImVec2(a.x, cy - h), ImVec2(b.x, cy + h), col(kBorder), h);
    dl->AddLine(ImVec2(at(0), cy - h), ImVec2(at(0), cy + h), col(kText2, 0.6f), 1.5f * s);  // los 0 dB
    const float r = (ImGui::IsItemActive() ? 15 : 13) * s;
    if (ImGui::IsItemActive()) fx::glowDot(dl, ImVec2(x, cy), 30 * s, col(color, 0.55f));
    dl->AddCircleFilled(ImVec2(x, cy), r, col(currentPalette().light ? 0xFFFFFF : mix(kText, color, 0.12f)), 40);
    dl->AddCircle(ImVec2(x, cy), r, col(mix(color, 0x000000, 0.1f)), 40, 2.5f * s);
    if (fine) dl->AddText(ImVec2(x - ImGui::CalcTextSize("fino").x * 0.5f, cy - h - ImGui::GetTextLineHeight() - 6 * s), col(kText), "fino");
    return changed;
}

struct Channel {
    std::string id, name;
    const char* kind;
    unsigned color;
    float* volume;
    float* pan;
    bool *mute, *solo, *invert;
    std::vector<Effect>* chain;
    Track* track;
    Bus* bus;
};

void rename(App& app, Channel& c) {
    static std::string name;
    if (!ImGui::BeginPopup("##nombre")) return;
    if (ImGui::IsWindowAppearing()) name = c.name;
    ImGui::SetNextItemWidth(-1);
    inputText("##texto", &name, "Nombre");
    ImGui::BeginDisabled(name.empty());
    if (primaryButton("Ponerle ese nombre", ImVec2(-1, 0))) {
        app.beginEdit(c.bus ? "Renombrar bus" : "Renombrar pista");
        (c.bus ? c.bus->name : c.track->name) = name;
        app.endEdit();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::EndPopup();
}

// El valor justo, sin tener que acertar con el dedo.
void exact(App& app, Channel& c) {
    if (!ImGui::BeginPopup("##db")) return;
    const float s = app.uiScale(), gap = ImGui::GetStyle().ItemSpacing.x, w = (ImGui::GetContentRegionAvail().x - 4 * gap) / 5;
    ImGui::PushFont(fonts().monoLarge);
    ImGui::Text("%s dB", formatDb(*c.volume).c_str());
    ImGui::PopFont();
    ImGui::SameLine();
    dimText("%s", c.name.c_str());
    const auto set = [&](float db) {
        app.beginEdit("Volumen");
        *c.volume = std::clamp(db, -120.0f, 6.0f);
        app.endEdit();
    };
    int i = 0;
    for (const float by : {-1.0f, -0.5f, 0.0f, 0.5f, 1.0f}) {
        if (i++) ImGui::SameLine();
        char t[16];
        if (by == 0) std::snprintf(t, sizeof t, "0 dB");
        else std::snprintf(t, sizeof t, by == std::round(by) ? "%+.0f" : "%+.1f", by);
        if (ImGui::Button(t, ImVec2(w, 52 * s))) set(by == 0 ? 0.0f : std::max(*c.volume, -60.0f) + by);
    }
    ImGui::EndPopup();
}

void channel(App& app, Channel c, MeterState& m, std::string& removeBus) {
    const float s = app.uiScale(), W = ImGui::GetContentRegionAvail().x, h = 44 * s, b = 44 * s;
    const bool land = phone::state().at.land, unfolded = g_unfolded == c.id;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    static ImDrawListSplitter layers;
    layers.Split(dl, 2);
    layers.SetCurrentChannel(dl, 1);
    ImGui::PushID(c.id.c_str());
    ImGui::BeginGroup();
    const float dbW = 82 * s, right = a.x + W - 4 * s, buttons = (c.mute ? b : 0) + (c.solo ? b : 0) + b;
    // El nombre: al tocarlo se despliega.
    const float nameW = land ? std::min(190 * s, W * 0.26f) : W - buttons - dbW - 12 * s;
    ImGui::SetCursorScreenPos(a);
    if (ImGui::InvisibleButton("##nombre", ImVec2(nameW, land ? 52 * s : h))) {
        if (c.track) app.selectedTrack_ = c.id, app.selectedClip_.clear();
        g_unfolded = unfolded ? "" : c.id;
    }
    if (c.track || c.bus)
        if (ImGui::BeginPopupContextItem("##mas")) {
            if (ImGui::MenuItem(unfolded ? "Plegarlo" : "Desplegarlo")) g_unfolded = unfolded ? "" : c.id;
            ImGui::EndPopup();
        }
    const float lh = ImGui::GetTextLineHeight(), ty = a.y + (land ? 8 : 6) * s;
    ImGui::PushFont(fonts().semibold);
    dl->AddText(ImVec2(a.x + 14 * s, ty), col(c.mute && *c.mute ? kTextOff : kText), fitText(c.name.c_str(), nameW - 18 * s).c_str());
    ImGui::PopFont();
    std::string sub = c.kind;
    const float room = (nameW - 18 * s) / 0.85f;
    if (!c.chain->empty()) {
        const std::string fx = std::to_string(c.chain->size()) + (c.chain->size() == 1 ? " efecto" : " efectos");
        sub += " · " + fx;
        if (ImGui::CalcTextSize(sub.c_str()).x > room) sub = fx;
    }
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize() * 0.85f, ImVec2(a.x + 14 * s, ty + lh + 1 * s), col(kText2), fitText(sub.c_str(), room).c_str());

    const float cy = a.y + (land ? 4 * s : 0);
    const auto chip = [&](const char* t, bool on, unsigned color, float x) {
        ImGui::SetCursorScreenPos(ImVec2(x + 3 * s, cy + 4 * s));
        return chipButton(t, on, color, ImVec2(b - 6 * s, h - 8 * s));
    };
    float x = right - buttons;
    if (c.mute && chip("M", *c.mute, kYellow, x)) {
        app.beginEdit("Mute");
        *c.mute = !*c.mute;
        app.endEdit();
    }
    if (c.mute) x += b;
    if (c.solo && chip("S", *c.solo, kGreen, x)) {
        app.beginEdit("Solo");
        *c.solo = !*c.solo;
        app.endEdit();
    }
    if (c.solo) x += b;
    ImGui::SetCursorScreenPos(ImVec2(x, cy));
    if (ImGui::InvisibleButton("##desplegar", ImVec2(b, h))) g_unfolded = unfolded ? "" : c.id;
    {
        const ImVec2 q(x + b * 0.5f, cy + h * 0.5f);
        const float d = 5 * s, k = unfolded ? -1.0f : 1.0f;
        const ImVec2 v[3] = {ImVec2(q.x - d, q.y - d * 0.5f * k), ImVec2(q.x, q.y + d * 0.5f * k), ImVec2(q.x + d, q.y - d * 0.5f * k)};
        dl->AddPolyline(v, 3, col(kText2), 0, 2 * s);
    }
    // Los dB: al tocarlos se ponen justos.
    const float dbX = right - buttons - dbW;
    ImGui::SetCursorScreenPos(ImVec2(dbX, cy));
    if (ImGui::InvisibleButton("##db0", ImVec2(dbW, h))) ImGui::OpenPopup("##db");
    ImGui::PushFont(fonts().mono);
    const std::string db = formatDb(*c.volume) + " dB";
    dl->AddText(ImVec2(dbX + dbW - 8 * s - ImGui::CalcTextSize(db.c_str()).x, cy + (h - ImGui::GetTextLineHeight()) * 0.5f), col(*c.volume > 0.05f ? kYellow : kText), db.c_str());
    ImGui::PopFont();
    exact(app, c);

    ImGui::SetCursorScreenPos(land ? ImVec2(a.x + nameW + 6 * s, a.y + 4 * s) : ImVec2(a.x + 10 * s, a.y + h - 2 * s));
    bool started = false;
    if (volume("##vol", c.volume, ImVec2(land ? dbX - a.x - nameW - 12 * s : W - 20 * s, h), c.color, m, &started)) app.endEdit();
    if (started) app.beginEdit(c.track || c.bus ? "Volumen" : "Volumen master");

    if (unfolded) {
        ImGui::SetCursorScreenPos(ImVec2(a.x + 10 * s, a.y + (land ? 54 : 90) * s));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::BeginChild("##dentro", ImVec2(W - 20 * s, 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysAutoResize, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleVar();
        if (c.pan) {
            char t[32];
            const int p = int(std::lround(*c.pan * 100));
            if (p == 0) std::snprintf(t, sizeof t, "Centro");
            else std::snprintf(t, sizeof t, "%d %s", std::abs(p), p < 0 ? "a la izquierda" : "a la derecha");
            float v = *c.pan * 100;
            ImGui::SetNextItemWidth(-1);
            const bool changed = barSlider("##pan", &v, -100, 100, 0, t, ImGuiSliderFlags_NoInput);
            if (ImGui::IsItemActivated()) app.beginEdit("Panorama");
            if (changed) *c.pan = std::fabs(v) < 4 ? 0 : v / 100, app.endEdit();
        }
        dimText("Efectos, en el orden en que suenan");
        drawFxChain(app, *c.chain, "ins", false, c.track != nullptr);
        if (c.track) drawTrackRouting(app, *c.track, false);
        if (c.bus) drawBusRouting(app, *c.bus, false);
        if (!c.track && !c.bus) drawLoudness(app);
        if (m.peakMax > -119) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(vec(m.peakMax > 0 ? kRed : m.peakMax > -3 ? kYellow : kText2), "Pico más alto: %s dB", formatDb(m.peakMax).c_str());
            ImGui::SameLine();
            if (smallButton("Ponerlo a cero")) m.peakMax = -120;
        }
        if (c.invert) {
            bool inv = *c.invert;
            if (checkbox("Invertir la polaridad", &inv)) {
                app.beginEdit("Polaridad");
                *c.invert = inv;
                app.endEdit();
            }
        }
        if (c.track || c.bus) {
            if (smallButton("Cambiar el nombre")) ImGui::OpenPopup("##nombre");
            ImGui::SameLine();
            if (c.track && smallButton("Todos sus ajustes")) app.showInspector_ = true;
            if (c.bus && smallButton("Quitar el bus")) removeBus = c.id;
            rename(app, c);
        }
        ImGui::EndChild();
        ImGui::Dummy(ImVec2(0, 2 * s));
    }
    ImGui::EndGroup();
    const ImVec2 z(a.x + W, ImGui::GetItemRectMax().y + (unfolded ? 0 : 2 * s));
    ImGui::PopID();
    layers.SetCurrentChannel(dl, 0);
    const bool sel = c.track && app.selectedTrack_ == c.id;
    dl->AddRectFilled(a, z, col(mix(kPanel, c.color, sel || unfolded ? 0.10f : 0.04f)), 12 * s);
    dl->AddRectFilled(ImVec2(a.x, a.y + 10 * s), ImVec2(a.x + 4 * s, z.y - 10 * s), col(c.color), 2 * s);
    dl->AddRect(a, z, col(sel ? mix(kBorder, c.color, 0.6f) : kBorder), 12 * s);
    layers.Merge(dl);
    ImGui::SetCursorScreenPos(ImVec2(a.x, z.y));
    ImGui::Dummy(ImVec2(0, 0));
}

}  // namespace

void drawPhoneMixer(App& app) {
    Project& P = app.project_;
    const float s = app.uiScale();
    const bool land = phone::state().at.land, masterOpen = g_unfolded == "master";
    if (!phone::begin("Mezclador###mixer", &app.showMixer_, Icon::Mixer, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) return ImGui::End();
    MeterState none;
    const auto meter = [&](const std::string& id) -> MeterState& {
        const int slot = app.slots_.find(id);
        return slot >= 0 ? app.trackMeters_[slot] : none = {};
    };
    std::string removeBus;
    // Los canales se desplazan; el de la mezcla se queda abajo.
    const float masterH = masterOpen ? ImGui::GetContentRegionAvail().y * 0.72f : (land ? 60 : 98) * s;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * s, 7 * s));
    ImGui::BeginChild("##canales", ImVec2(0, -masterH));
    if (P.tracks.empty()) dimText("Aún no hay pistas. Añade una en «Pistas» o empieza por «Crear».");
    for (Track& t : P.tracks)
        channel(app, {t.id, t.name, t.isInstrument() ? "Instrumento" : trackRoleName(t.role), t.color, &t.volumeDb, &t.pan, &t.mute, &t.solo, &t.polarityInvert, &t.inserts, &t, nullptr}, meter(t.id), removeBus);
    if (!P.buses.empty()) phone::heading("Buses");
    for (Bus& b : P.buses) channel(app, {b.id, b.name, "Bus", b.color, &b.volumeDb, &b.pan, &b.mute, nullptr, nullptr, &b.inserts, nullptr, &b}, meter(b.id), removeBus);
    if (!P.tracks.empty()) {
        if (sideButton("Añadir un bus", -1)) ImGui::OpenPopup("##bus");
        if (ImGui::BeginPopup("##bus")) {
            const char* const kinds[] = {"Vacío, para agrupar pistas", "Con reverb", "Con delay"};
            for (int k = 0; k < 3; ++k)
                if (ImGui::MenuItem(kinds[k], nullptr, false, int(P.buses.size()) < kMaxBuses)) {
                    app.beginEdit("Crear bus");
                    createFxBus(app, k);
                    app.endEdit();
                }
            ImGui::EndPopup();
        }
    }
    const float bar = ImGui::GetCurrentWindow()->ScrollbarSizes.x;  // para que los dos queden igual de anchos
    ImGui::EndChild();
    ImGui::BeginChild("##mezcla", ImVec2(-bar, 0), 0, masterOpen ? 0 : ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    char loud[40];
    if (app.loud_.s > -199) std::snprintf(loud, sizeof loud, "%.1f LUFS ahora", double(app.loud_.s));
    channel(app, {"master", "Mezcla", app.loud_.s > -199 ? loud : "Todo junto", kViolet, &P.masterVolumeDb, nullptr, nullptr, nullptr, nullptr, &P.masterInserts, nullptr, nullptr}, app.masterMeter_, removeBus);
    ImGui::EndChild();
    ImGui::PopStyleVar();
    if (!removeBus.empty()) {
        app.beginEdit("Quitar bus");
        edit::removeBus(P, removeBus);
        app.endEdit();
    }
    ImGui::End();
}

}  // namespace surge
