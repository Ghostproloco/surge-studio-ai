// Mezclador: un canal por pista, buses y master, con efectos, envios, faders,
// panorama y medidores reales.
#include <algorithm>
#include <cmath>
#include <cstring>

#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/theme/theme.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;

// Lectura del fader en dB (solo informativa; el valor se cambia con el fader).
static void dbReadout(float db, float width) {
    ImGui::PushFont(fonts().mono);
    std::string txt = formatDb(db) + " dB";
    ImVec2 ts = ImGui::CalcTextSize(txt.c_str());
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float h = ImGui::GetFrameHeight();
    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + h), col(kBg), 3.0f);
    dl->AddText(ImVec2(p.x + (width - ts.x) / 2, p.y + (h - ts.y) / 2), col(db > 0.05f ? kYellow : kText), txt.c_str());
    ImGui::Dummy(ImVec2(width, h));
    ImGui::PopFont();
    ImGui::SetItemTooltip("Doble clic en el fader: 0 dB. Mayus: ajuste fino. Rueda: +-0,5 dB");
}

void drawMixer(App& app) {
    const float s = app.uiScale();
    if (!ImGui::Begin("Mezclador###mixer", &app.showMixer_, ImGuiWindowFlags_HorizontalScrollbar)) {
        ImGui::End();
        return;
    }
    Project& P = app.project_;
    const float stripW = 86 * s;
    const float availH = ImGui::GetContentRegionAvail().y - ImGui::GetStyle().ScrollbarSize;
    const float stripH = std::max(220 * s, availH);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    std::string removeBusId;
    auto strip = [&](const char* id, const std::string& name, unsigned color, float* volDb, float* pan, bool* mute,
                     bool* solo, bool* invert, const MeterState& meter, bool selected, bool isMaster,
                     const std::string& trackId, std::vector<Effect>* chain, Track* track, Bus* bus) {
        ImGui::PushID(id);
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImGui::BeginGroup();
        dl->AddRectFilled(p0, ImVec2(p0.x + stripW, p0.y + stripH), col(selected ? kPanelHi : kPanel), 4.0f);
        dl->AddRectFilled(p0, ImVec2(p0.x + stripW, p0.y + 4 * s), col(color), 4.0f, ImDrawFlags_RoundCornersTop);
        if (selected) dl->AddRect(p0, ImVec2(p0.x + stripW, p0.y + stripH), col(kViolet, 0.7f), 4.0f);
        ImGui::Dummy(ImVec2(stripW, 6 * s));
        // Nombre.
        ImGui::SetCursorScreenPos(ImVec2(p0.x + 6 * s, p0.y + 8 * s));
        // Boton invisible del ancho de la tira: un nombre largo no ensancha el canal.
        ImGui::PushFont(fonts().semibold);
        ImGui::InvisibleButton("##name", ImVec2(stripW - 12 * s, ImGui::GetTextLineHeight()));
        dl->PushClipRect(p0, ImVec2(p0.x + stripW - 4 * s, p0.y + stripH), true);
        dl->AddText(ImVec2(p0.x + 6 * s, p0.y + 8 * s), col(kText), name.c_str());
        dl->PopClipRect();
        ImGui::PopFont();
        if (track && ImGui::IsItemClicked()) {
            app.selectedTrack_ = trackId;
            app.selectedClip_.clear();
        }
        ImGui::SetItemTooltip(bus ? "%s\nClic derecho: renombrar o quitar el bus" : "%s", name.c_str());
        if (bus && ImGui::BeginPopupContextItem("busctx")) {
            static char buf[96];
            if (ImGui::IsWindowAppearing()) std::snprintf(buf, sizeof buf, "%s", bus->name.c_str());
            ImGui::TextDisabled("Nombre del bus");
            ImGui::SetNextItemWidth(180 * s);
            if (ImGui::InputText("##busname", buf, sizeof buf, ImGuiInputTextFlags_EnterReturnsTrue) && buf[0]) {
                app.beginEdit("Renombrar bus");
                bus->name = buf;
                app.endEdit();
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::MenuItem("Quitar bus")) removeBusId = bus->id;
            ImGui::SetItemTooltip("Las pistas que salian por el bus vuelven al master y sus envios se quitan");
            ImGui::EndPopup();
        }

        // Panorama.
        float y = p0.y + 8 * s + ImGui::GetTextLineHeight() + 6 * s;
        if (pan) {
            const float kd = 34 * s;
            ImGui::SetCursorScreenPos(ImVec2(p0.x + (stripW - kd) / 2, y));
            float v = *pan;
            bool started = false;
            if (panKnob("pan", &v, kd, &started)) {
                if (started) app.beginEdit("Panorama");
                *pan = v;
                app.endEdit();
            } else if (started) {
                app.beginEdit("Panorama");
            }
            y += kd + 4 * s;
        } else {
            y += 38 * s;
        }

        // Botones.
        ImGui::SetCursorScreenPos(ImVec2(p0.x + 6 * s, y));
        const ImVec2 bs((stripW - 12 * s - 8 * s) / 3, 18 * s);
        if (mute && !solo) {
            if (chipButton("M", *mute, kYellow, bs, "Silenciar el bus")) {
                app.beginEdit("Mute");
                *mute = !*mute;
                app.endEdit();
            }
        } else if (mute) {
            if (chipButton("M", *mute, kYellow, bs, "Silenciar")) {
                app.beginEdit("Mute");
                *mute = !*mute;
                app.endEdit();
            }
            ImGui::SameLine(0, 4 * s);
            if (chipButton("S", *solo, kGreen, bs, "Solo")) {
                app.beginEdit("Solo");
                *solo = !*solo;
                app.endEdit();
            }
            ImGui::SameLine(0, 4 * s);
            if (chipButton("Ø", *invert, kCyan, bs, "Invertir polaridad")) {
                app.beginEdit("Polaridad");
                *invert = !*invert;
                app.endEdit();
            }
        } else {
            ImGui::Dummy(bs);
        }
        y += bs.y + 6 * s;

        // Efectos (inserciones), salida y envios.
        if (chain) {
            const float rowH = 17 * s + ImGui::GetStyle().ItemSpacing.y * 0.5f;
            int rows = int(chain->size()) + (int(chain->size()) < kMaxInserts ? 1 : 0);
            if (track) rows += 1 + int(track->sends.size()) + (int(track->sends.size()) < kMaxSends ? 1 : 0);
            if (bus) rows += 1;
            // El fader conserva al menos 100 px; si no cabe todo, la lista se desplaza con la rueda.
            const float faderRoom = p0.y + stripH - (ImGui::GetFrameHeight() + 12 * s) - y - 6 * s;
            const float areaH = std::min(rows * (rowH + 2 * s) + 4 * s, std::max(36 * s, faderRoom - 100 * s));
            ImGui::SetCursorScreenPos(ImVec2(p0.x + 4 * s, y));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2 * s, 2 * s));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
            ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 5 * s);
            ImGui::BeginChild("fx", ImVec2(stripW - 8 * s, areaH), ImGuiChildFlags_None);
            drawFxChain(app, *chain, "ins", true, track != nullptr);
            if (track) {
                ImGui::Dummy(ImVec2(1, 2 * s));
                drawTrackRouting(app, *track, true);
            }
            if (bus) {
                ImGui::Dummy(ImVec2(1, 2 * s));
                drawBusRouting(app, *bus, true);
            }
            ImGui::EndChild();
            ImGui::PopStyleVar(3);
            y += areaH + 6 * s;
        }

        // Fader + medidor.
        const float readH = ImGui::GetFrameHeight() + 8 * s;
        const float fh = p0.y + stripH - readH - y - 4 * s;
        ImGui::SetCursorScreenPos(ImVec2(p0.x + 6 * s, y));
        float v = *volDb;
        bool started = false;
        bool changed = faderDb("fader", &v, ImVec2(stripW * 0.48f, fh), &started);
        if (started) app.beginEdit(isMaster ? "Volumen master" : "Volumen");
        if (changed) {
            *volDb = v;
            app.endEdit();
        }
        ImGui::SetCursorScreenPos(ImVec2(p0.x + stripW * 0.58f, y + 2 * s));
        levelMeter(ImVec2(stripW * 0.30f, fh - 4 * s), meter.db[0], meter.db[1], meter.hold[0], meter.hold[1],
                   isMaster ? app.masterClip_ : (meter.hold[0] > 0 || meter.hold[1] > 0));
        if (isMaster && ImGui::IsItemClicked()) app.masterClip_ = false;
        if (isMaster) ImGui::SetItemTooltip("Clic: borrar indicador de saturacion");
        ImGui::SetCursorScreenPos(ImVec2(p0.x + 6 * s, p0.y + stripH - readH));
        dbReadout(*volDb, stripW - 12 * s);
        ImGui::EndGroup();
        ImGui::SetCursorScreenPos(ImVec2(p0.x + stripW + 6 * s, p0.y));
        ImGui::PopID();
    };

    for (Track& t : P.tracks) {
        int slot = app.slots_.find(t.id);
        MeterState ms = slot >= 0 ? app.trackMeters_[slot] : MeterState();
        strip(t.id.c_str(), t.name, t.color, &t.volumeDb, &t.pan, &t.mute, &t.solo, &t.polarityInvert, ms,
              app.selectedTrack_ == t.id, false, t.id, &t.inserts, &t, nullptr);
        ImGui::SameLine(0, 0);
    }
    // Buses.
    if (!P.buses.empty()) {
        ImVec2 bp = ImGui::GetCursorScreenPos();
        dl->AddLine(ImVec2(bp.x + 4 * s, bp.y), ImVec2(bp.x + 4 * s, bp.y + stripH), col(kBorder), 2.0f);
        ImGui::Dummy(ImVec2(12 * s, stripH));
        ImGui::SameLine(0, 0);
    }
    for (Bus& b : P.buses) {
        int slot = app.slots_.find(b.id);
        MeterState ms = slot >= 0 ? app.trackMeters_[slot] : MeterState();
        strip(b.id.c_str(), b.name, b.color, &b.volumeDb, &b.pan, &b.mute, nullptr, nullptr, ms, false, false, "",
              &b.inserts, nullptr, &b);
        ImGui::SameLine(0, 0);
    }
    if (!removeBusId.empty()) {
        app.beginEdit("Quitar bus");
        edit::removeBus(P, removeBusId);
        app.endEdit();
    }
    // Nuevo bus.
    {
        ImGui::BeginGroup();
        ImGui::PushStyleColor(ImGuiCol_Text, vec(kText2));
        if (ImGui::Button("+ Bus", ImVec2(52 * s, 26 * s))) ImGui::OpenPopup("addbus");
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip("Crear un bus: suma de pistas (por su salida) o retorno de efectos (por envios)");
        if (ImGui::BeginPopup("addbus")) {
            const char* kinds[] = {"Bus vacio", "Bus con reverb", "Bus con delay"};
            for (int k = 0; k < 3; ++k)
                if (ImGui::MenuItem(kinds[k], nullptr, false, int(P.buses.size()) < kMaxBuses)) {
                    app.beginEdit("Crear bus");
                    createFxBus(app, k);
                    app.endEdit();
                }
            ImGui::EndPopup();
        }
        ImGui::Dummy(ImVec2(52 * s, stripH - 26 * s - ImGui::GetStyle().ItemSpacing.y));
        ImGui::EndGroup();
        ImGui::SameLine(0, 0);
    }
    if (P.tracks.empty()) {
        ImGui::BeginGroup();
        ImGui::TextDisabled("Sin pistas.");
        ImGui::TextDisabled("Importa audio para ver aqui sus canales.");
        ImGui::EndGroup();
        ImGui::SameLine(0, 20 * s);
    }
    // Separador y master.
    ImVec2 sp = ImGui::GetCursorScreenPos();
    dl->AddLine(ImVec2(sp.x + 4 * s, sp.y), ImVec2(sp.x + 4 * s, sp.y + stripH), col(kBorder), 2.0f);
    ImGui::Dummy(ImVec2(12 * s, stripH));
    ImGui::SameLine(0, 0);
    strip("master", "MASTER", kViolet, &P.masterVolumeDb, nullptr, nullptr, nullptr, nullptr, app.masterMeter_, false,
          true, "", &P.masterInserts, nullptr, nullptr);
    ImGui::SameLine(0, 0);
    // Lectura de nivel del master.
    ImGui::BeginGroup();
    ImGui::PushFont(fonts().mono);
    float pk = std::max(app.masterMeter_.hold[0], app.masterMeter_.hold[1]);
    ImGui::TextColored(vec(pk > 0 ? kRed : kText2), "Pico %s", pk <= -119 ? "-inf" : formatDb(pk).c_str());
    ImGui::TextColored(vec(kText2), "RMS  %s", app.masterRmsDb_ <= -119 ? "-inf" : formatDb(float(app.masterRmsDb_)).c_str());
    ImGui::PopFont();
    ImGui::TextDisabled("dBFS de muestra.");
    ImGui::TextDisabled("LUFS/True Peak: en la exportacion.");
    ImGui::EndGroup();
    ImGui::End();
}

}  // namespace surge
