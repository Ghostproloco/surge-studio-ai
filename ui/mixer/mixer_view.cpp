// Mezclador: un canal por pista, buses y master, con efectos, envios, faders,
// panorama y medidores reales.
#include <algorithm>
#include <cmath>
#include <cstring>

#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/theme/theme.h"
#include "ui/fx/fx.h"
#include "ui/mobile/phone.h"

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

// Sonoridad del master en directo (BS.1770 / EBU R128) y picos.
void drawLoudness(App& app) {
    const float s = app.uiScale();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    struct Target {
        const char* name;
        float lufs, tp;
    };
    static const Target kTargets[] = {{"Spotify / YouTube (-14 LUFS)", -14, -1}, {"Apple Music (-16 LUFS)", -16, -1},
                                      {"Club / más fuerte (-9 LUFS)", -9, -1}, {"Televisión EBU R128 (-23 LUFS)", -23, -1}};
    const Target& T = kTargets[std::clamp(app.loudTarget_, 0, 3)];
    auto L = app.loud_;
    auto fmt = [](float v, const char* unit) {
        if (v <= -199.0f) return std::string("--   ") + unit;
        char b[32];
        std::snprintf(b, sizeof b, "%6.1f %s", v, unit);
        return std::string(b);
    };
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted("Sonoridad");
    ImGui::PopFont();
    ImGui::SameLine();
    helpMarker("Medida en directo del master según ITU-R BS.1770 (ponderación K):\n"
               "Momentánea = últimos 400 ms. Corto plazo = últimos 3 s.\n"
               "Integrada = desde Reiniciar, con las compuertas de -70 LUFS y -10 LU.\n"
               "Pico real (true peak) = sobremuestreo 4x, el mismo filtro que el limitador y la exportación.");
    ImGui::PushFont(fonts().mono);
    auto row = [&](const char* k, float v, const char* unit, unsigned c) {
        ImGui::TextColored(vec(kText2), "%-12s", k);
        ImGui::SameLine(0, 4 * s);
        ImGui::TextColored(vec(c), "%s", fmt(v, unit).c_str());
    };
    auto lufsCol = [&](float v) {
        if (v <= -199.0f) return kText2;
        const float d = v - T.lufs;
        return d > 1.0f ? kYellow : (d < -3.0f ? kText : kGreen);
    };
    row("Momentánea", L.m, "LUFS", lufsCol(L.m));
    row("Corto plazo", L.s, "LUFS", lufsCol(L.s));
    row("Integrada", L.i, "LUFS", lufsCol(L.i));
    // Barra del corto plazo de -40 a 0 LUFS con la marca del objetivo.
    {
        const ImVec2 bp = ImGui::GetCursorScreenPos();
        const float bw = phone::on() ? ImGui::GetContentRegionAvail().x : 200 * s, bh = 8 * s;
        auto xOf = [&](float v) { return bp.x + bw * std::clamp((v + 40.0f) / 40.0f, 0.0f, 1.0f); };
        dl->AddRectFilled(bp, ImVec2(bp.x + bw, bp.y + bh), col(kBg), 2.0f);
        if (L.s > -199.0f) dl->AddRectFilled(bp, ImVec2(xOf(L.s), bp.y + bh), col(lufsCol(L.s), 0.85f), 2.0f);
        if (L.m > -199.0f) dl->AddLine(ImVec2(xOf(L.m), bp.y - 1), ImVec2(xOf(L.m), bp.y + bh + 1), col(kText), 1.5f);
        dl->AddLine(ImVec2(xOf(T.lufs), bp.y - 3 * s), ImVec2(xOf(T.lufs), bp.y + bh + 3 * s), col(kViolet), 2.0f);
        ImGui::Dummy(ImVec2(bw, bh + 4 * s));
        ImGui::SetItemTooltip("Barra: corto plazo. Línea blanca: momentánea. Línea violeta: objetivo.");
    }
    row("Pico real", L.tp, "dBTP", L.tp > 0.0f ? kRed : (L.tp > T.tp ? kYellow : kText));
    row("Pico muestra", L.sp, "dBFS", L.sp > 0.0f ? kRed : kText);
    ImGui::TextColored(vec(kText2), "%-12s", "RMS");
    ImGui::SameLine(0, 4 * s);
    ImGui::TextColored(vec(kText2), "%s",
                       fmt(app.masterRmsDb_ <= -119 ? -200.0f : float(app.masterRmsDb_), "dBFS").c_str());
    ImGui::PopFont();
    if (ui::smallButton("Reiniciar")) {
        app.resetLoudness();
        app.masterClip_ = false;
        app.masterMeter_.peakMax = -120;
    }
    ImGui::SetItemTooltip("Empieza de cero la integrada y los picos máximos (p. ej. antes de reproducir la canción entera)");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(phone::on() ? -1 : 150 * s);
    if (ui::beginCombo("##target", T.name, ImGuiComboFlags_HeightSmall)) {
        for (int k = 0; k < 4; ++k)
            if (ImGui::Selectable(kTargets[k].name, k == app.loudTarget_)) app.loudTarget_ = k;
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Objetivo de referencia: verde = cerca, amarillo = por encima. Solo colorea, no cambia el sonido.");
    if (L.i > -199.0f && L.i > T.lufs + 1.0f)
        ImGui::TextColored(vec(kYellow), "%.1f LU por encima:\nla plataforma lo bajará", L.i - T.lufs);
    else if (L.tp > T.tp && L.tp > -199.0f)
        ImGui::TextColored(vec(kYellow), "Pico real por encima de %.0f dBTP", T.tp);
}

void drawMixer(App& app) {
    const float s = app.uiScale();
    if (phone::on()) return drawPhoneMixer(app);
    if (!beginPanel("Mezclador###mixer", &app.showMixer_, Icon::Mixer, ImGuiWindowFlags_NoNavInputs | (ImGui::GetMainViewport()->WorkSize.x < 900 * s ? ImGuiWindowFlags_HorizontalScrollbar : ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))) {
        ImGui::End();
        return;
    }
    Project& P = app.project_;
    const bool touch = phone::touch();
    const float stripW = (touch ? 152 : 94) * s;  // caben «+ FX» y «+ Envío» en la misma fila
    const float availH = ImGui::GetContentRegionAvail().y - ImGui::GetStyle().ScrollbarSize;
    const float stripH = std::max((touch ? 300 : 220) * s, availH);
    const bool split = ImGui::GetContentRegionAvail().x > 640 * s;
    // En la tableta, la sonoridad va detrás de los canales y no fija a la derecha: así se ven el doble.
    if (split) ImGui::BeginChild("##tracks", ImVec2(-(stripW + 26 * s + (touch ? 0 : 236 * s)), 0), 0, ImGuiWindowFlags_HorizontalScrollbar);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // Todos los canales reservan las mismas filas de efectos y envios: los faders miden lo mismo y sus 0 dB
    // quedan a la misma altura.
    auto rowsOf = [](const std::vector<Effect>& fxs, const Track* t, bool bus) {
        int r = int(fxs.size()) + (int(fxs.size()) < kMaxInserts ? 1 : 0);
        if (t) r += 1 + int(t->sends.size()) + (int(t->sends.size()) < kMaxSends ? 1 : 0);
        return r + (bus ? 1 : 0);
    };
    int rowsMax = rowsOf(P.masterInserts, nullptr, false);
    for (const Track& t : P.tracks) rowsMax = std::max(rowsMax, rowsOf(t.inserts, &t, false));
    for (const Bus& b : P.buses) rowsMax = std::max(rowsMax, rowsOf(b.inserts, nullptr, true));

    std::string removeBusId;
    auto strip = [&](const char* id, const std::string& name, unsigned color, float* volDb, float* pan, bool* mute,
                     bool* solo, bool* invert, const MeterState& meter, bool selected, bool isMaster,
                     const std::string& trackId, std::vector<Effect>* chain, Track* track, Bus* bus) {
        ImGui::PushID(id);
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImGui::BeginGroup();
        const ImVec2 p1(p0.x + stripW, p0.y + stripH);
        const float rr = 8 * s, lv = std::clamp((std::max(meter.db[0], meter.db[1]) + 48.0f) / 48.0f, 0.0f, 1.0f);
        const unsigned base = selected ? kPanelHi : kPanel;
        fx::gradientV(dl, p0, p1, mix(base, 0xFFFFFF, currentPalette().light ? 0.4f : 0.035f), mix(base, kBg, 0.25f), rr);
        // Luz del color de la pista bajo su linea: crece con el nivel real del canal.
        const float k0 = (currentPalette().light ? 0.12f : 0.10f) + 0.20f * lv;
        dl->AddRectFilledMultiColor(ImVec2(p0.x + 1, p0.y + 4 * s), ImVec2(p1.x - 1, p0.y + 62 * s), col(color, k0), col(color, k0), col(color, 0), col(color, 0));
        dl->PushClipRect(p0, ImVec2(p1.x, p0.y + 4 * s), true);
        dl->AddRectFilled(p0, ImVec2(p1.x, p0.y + 2 * rr), col(color), rr);
        dl->PopClipRect();
        dl->AddRect(p0, p1, col(selected ? mix(color, currentPalette().light ? 0x000000 : 0xFFFFFF, 0.2f) : kBorder, selected ? 0.95f : 0.8f), rr, 0, selected ? 1.6f * s : 1.0f);
        ImGui::Dummy(ImVec2(stripW, 6 * s));
        // Nombre.
        ImGui::SetCursorScreenPos(ImVec2(p0.x + 6 * s, p0.y + 8 * s));
        // Boton invisible del ancho de la tira: un nombre largo no ensancha el canal.
        ImGui::PushFont(fonts().semibold);
        ImGui::InvisibleButton("##name", ImVec2(stripW - 12 * s, ImGui::GetTextLineHeight()));
        dl->PushClipRect(p0, ImVec2(p0.x + stripW - 4 * s, p0.y + stripH), true);
        dl->AddText(ImVec2(p0.x + 6 * s, p0.y + 8 * s), col(kText), fitText(name.c_str(), stripW - 11 * s).c_str());
        dl->PopClipRect();
        ImGui::PopFont();
        {
            // Tipo del canal (mezclador 2.0): rol de la pista, bus o salida.
            const char* sub = track ? (track->isInstrument() ? "Instrumento" : trackRoleName(track->role))
                                    : (bus ? "Bus" : "Salida");
            dl->PushClipRect(p0, ImVec2(p0.x + stripW - 4 * s, p0.y + stripH), true);
            dl->AddText(ImGui::GetFont(), ImGui::GetFontSize() * 0.85f,
                        ImVec2(p0.x + 6 * s, p0.y + 8 * s + ImGui::GetTextLineHeight() + 2 * s), col(kText2), sub);
            dl->PopClipRect();
        }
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
            const bool enter = ImGui::InputText("##busname", buf, sizeof buf, ImGuiInputTextFlags_EnterReturnsTrue);
            if ((enter || (ImGui::IsItemDeactivatedAfterEdit() && !ImGui::IsKeyPressed(ImGuiKey_Escape, false))) && buf[0] && bus->name != buf) {  // también con el «Listo» del móvil
                app.beginEdit("Renombrar bus");
                bus->name = buf;
                app.endEdit();
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::MenuItem("Quitar bus")) removeBusId = bus->id;
            ImGui::SetItemTooltip("Las pistas que salian por el bus vuelven al master y sus envíos se quitan");
            ImGui::EndPopup();
        }

        // Panorama. En la tableta, en la misma fila que los botones, y la polaridad solo en el Inspector: así queda fader.
        float y = p0.y + 8 * s + ImGui::GetTextLineHeight() + 6 * s + 13 * s;
        const float kd = (touch ? 44 : 34) * s;
        if (pan) {
            ImGui::SetCursorScreenPos(ImVec2(p0.x + (touch ? 5 * s : (stripW - kd) / 2), y));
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
        if (touch) y -= pan ? kd + 4 * s : 38 * s;

        // Botones.
        ImGui::SetCursorScreenPos(ImVec2(p0.x + (touch ? kd + 10 * s : 6 * s), y));
        const ImVec2 bs = touch ? ImVec2(kd, kd) : ImVec2((stripW - 12 * s - 8 * s) / 3, 18 * s);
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
            if (!touch && chipButton("Ø", *invert, kCyan, bs, "Invertir polaridad")) {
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
            const float rowH = tap(17 * s);
            // El fader conserva al menos 100 px; si no cabe todo, la lista se desplaza con la rueda.
            const float faderRoom = p0.y + stripH - (ImGui::GetFrameHeight() + 12 * s) - y - 6 * s;
            const float step = rowH + 2 * s;
            // Filas enteras (nada cortado por la mitad), las mismas en todos los canales.
            const int fit = std::max(touch ? 1 : 2, int((faderRoom - 120 * s - 4 * s) / step));
            const float areaH = float(std::min(rowsMax, fit)) * step + (rowsMax <= fit ? 4 * s : 2 * s);
            ImGui::SetCursorScreenPos(ImVec2(p0.x + 4 * s, y));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2 * s, 2 * s));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
            ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 5 * s);
            ImGui::BeginChild("fx", ImVec2(stripW - 8 * s, areaH), ImGuiChildFlags_None, ImGuiWindowFlags_NoNavInputs);
            ImGui::PopStyleVar(2);  // los menus que se abren dentro, con su margen de siempre
            drawFxChain(app, *chain, "ins", true, track != nullptr, track);
            if (track) {
                ImGui::Dummy(ImVec2(1, 2 * s));
                drawTrackRouting(app, *track, true);
            }
            if (bus) {
                ImGui::Dummy(ImVec2(1, 2 * s));
                drawBusRouting(app, *bus, true);
            }
            ImGui::EndChild();
            ImGui::PopStyleVar();
            y += areaH + 6 * s;
        }

        // Pico maximo (clic: reiniciar).
        {
            ImGui::PushFont(fonts().mono);
            const float pm = meter.peakMax;
            const std::string txt = pm <= -119.0f ? "-inf" : formatDb(pm);
            const ImVec2 ts = ImGui::CalcTextSize(txt.c_str());
            ImGui::SetCursorScreenPos(ImVec2(p0.x + stripW - 6 * s - ts.x, y));
            ImGui::TextColored(vec(pm > 0.0f ? kRed : (pm > -3.0f ? kYellow : kText2)), "%s", txt.c_str());
            ImGui::PopFont();
            if (ImGui::IsItemClicked()) {
                if (isMaster) {
                    app.masterMeter_.peakMax = -120;
                } else {
                    const int sl = app.slots_.find(track ? track->id : (bus ? bus->id : ""));
                    if (sl >= 0) app.trackMeters_[sl].peakMax = -120;
                }
            }
            ImGui::SetItemTooltip("Pico máximo de muestra (dBFS) desde el último clic. Clic: reiniciar");
            y += ImGui::GetTextLineHeight() + 2 * s;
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
        if (isMaster) ImGui::SetItemTooltip("Clic: borrar indicador de saturación");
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
        ImGui::SameLine(0, 6 * s);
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
        ImGui::SameLine(0, 6 * s);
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
        ImGui::SetItemTooltip("Crear un bus: suma de pistas (por su salida) o retorno de efectos (por envíos)");
        if (ImGui::BeginPopup("addbus")) {
            const char* kinds[] = {"Bus vacío", "Bus con reverb", "Bus con delay"};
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
        ImGui::SameLine(0, P.tracks.empty() ? 12 * s : 0);
    }
    if (P.tracks.empty()) {
        ImGui::BeginGroup();
        ImGui::TextDisabled("Sin pistas.");
        ImGui::TextDisabled("Importa audio para ver aquí sus canales.");
        ImGui::EndGroup();
        ImGui::SameLine(0, 20 * s);
    }
    const auto loudness = [&] {
        ImGui::BeginGroup();
        drawLoudness(app);
        ImGui::EndGroup();
    };
    if (split) {
        if (touch) ImGui::SameLine(0, 14 * s), loudness();
        ImGui::EndChild();
        ImGui::SameLine(0, 0);
        ImGui::BeginChild("##out", ImVec2(0, 0));
        dl = ImGui::GetWindowDrawList();
    }
    // Separador y master.
    ImVec2 sp = ImGui::GetCursorScreenPos();
    dl->AddLine(ImVec2(sp.x + 4 * s, sp.y), ImVec2(sp.x + 4 * s, sp.y + stripH), col(kBorder), 2.0f);
    ImGui::Dummy(ImVec2(12 * s, stripH));
    ImGui::SameLine(0, 0);
    strip("master", "MASTER", kViolet, &P.masterVolumeDb, nullptr, nullptr, nullptr, nullptr, app.masterMeter_, false,
          true, "", &P.masterInserts, nullptr, nullptr);
    if (!split || !touch) ImGui::SameLine(0, 14 * s), loudness();
    if (split) ImGui::EndChild();
    ImGui::End();
}

}  // namespace surge
