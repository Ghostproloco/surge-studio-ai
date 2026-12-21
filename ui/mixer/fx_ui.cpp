// Efectos SURGE en la interfaz: listas de inserciones, envios y salidas, y el
// editor de parametros. Todo lo que se ve aqui actua sobre el proyecto real y
// se escucha (el grafo se vuelve a publicar en cada cambio).
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <string>

#include "dsp/pitch/pitch.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/theme/theme.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;

namespace {

std::string escapePct(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '%') o += '%';
        o += c;
    }
    return o;
}

std::string ownerName(const Project& p, const std::string& effectId) {
    for (const Track& t : p.tracks)
        for (const Effect& e : t.inserts)
            if (e.id == effectId) return "Pista \"" + t.name + "\"";
    for (const Bus& b : p.buses)
        for (const Effect& e : b.inserts)
            if (e.id == effectId) return "Bus \"" + b.name + "\"";
    return "Master";
}

}  // namespace

// Crea un bus (vacio, con reverb o con delay al 100 %). Llamar entre beginEdit/endEdit.
std::string createFxBus(App& app, int kind) {
    Project& P = app.project_;
    const char* names[] = {"", "Reverb", "Delay"};
    std::string id = edit::addBus(P, kind > 0 ? names[kind] : "");
    Bus* b = P.findBus(id);
    if (!b) return {};
    if (kind == 1) {
        edit::addEffect(b->inserts, FxType::Reverb);
        b->inserts.back().params[fxp::RevMix] = 100;
        b->color = 0x2EC4B6;
    } else if (kind == 2) {
        edit::addEffect(b->inserts, FxType::Delay);
        b->inserts.back().params[fxp::DlyMix] = 100;
        b->color = 0xF28C38;
    }
    return id;
}

void drawFxChain(App& app, std::vector<Effect>& chain, const char* id, bool compact, bool allowVocal) {
    const float s = app.uiScale();
    const float width = ImGui::GetContentRegionAvail().x;
    const float rowH = (compact ? 17.0f : 22.0f) * s;
    ImGui::PushID(id);
    enum { None, Toggle, Up, Down, Remove } act = None;
    size_t actIdx = 0;
    for (size_t i = 0; i < chain.size(); ++i) {
        Effect& e = chain[i];
        const FxInfo& fi = fxInfo(e.type);
        ImGui::PushID(e.id.c_str());
        const ImVec2 tb(rowH * 0.75f, rowH);
        if (chipButton("##on", e.enabled, kGreen, tb, e.enabled ? "Activo (clic: puentear)" : "Puenteado (clic: activar)")) {
            act = Toggle;
            actIdx = i;
        }
        ImGui::SameLine(0, 3 * s);
        const bool sel = app.selectedFx_ == e.id;
        ImGui::PushStyleColor(ImGuiCol_Button, sel ? vec(kViolet, 0.55f) : vec(kPanelHi));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, vec(kViolet, 0.4f));
        ImGui::PushStyleColor(ImGuiCol_Text, e.enabled ? vec(kText) : vec(kTextOff));
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4 * s, 1));
        const ImVec2 nb(std::max(10.0f, width - tb.x - 3 * s), rowH);
        const bool isPlugin = e.type == FxType::Plugin;
        const char* shown = isPlugin ? e.plugin.name.c_str() : (compact ? fi.shortName : fi.name);
        if (ImGui::Button(shown, nb)) {
            app.selectedFx_ = e.id;
            app.showFxEditor_ = true;
            app.focusFxEditor_ = true;
        }
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(3);
        // Reduccion de ganancia en vivo (efectos de dinamica).
        if (fi.dynamics) {
            auto it = app.grHold_.find(e.id);
            const float gr = it == app.grHold_.end() ? 0.0f : it->second;
            if (gr < -0.1f) {
                const ImVec2 mx = ImGui::GetItemRectMax(), mn = ImGui::GetItemRectMin();
                const float w = std::min(1.0f, -gr / 24.0f) * (mx.x - mn.x);
                ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(mx.x - w, mx.y - 3 * s), mx, col(kRed, 0.85f));
            }
        }
        if (isPlugin)
            ImGui::SetItemTooltip("Plugin VST3: %s\n%s\nClic: editar. Clic derecho o pulsacion larga: mas opciones.",
                                  e.plugin.name.c_str(), e.plugin.vendor.c_str());
        else
            ImGui::SetItemTooltip("%s: %s\nClic: editar. Clic derecho o pulsacion larga: mas opciones.", fi.name,
                                  fi.description);
        if (ImGui::BeginPopupContextItem("ctx")) {
            if (ImGui::MenuItem("Editar")) {
                app.selectedFx_ = e.id;
                app.showFxEditor_ = true;
                app.focusFxEditor_ = true;
            }
            if (ImGui::MenuItem(e.enabled ? "Puentear" : "Activar")) {
                act = Toggle;
                actIdx = i;
            }
            if (ImGui::MenuItem("Subir", nullptr, false, i > 0)) {
                act = Up;
                actIdx = i;
            }
            if (ImGui::MenuItem("Bajar", nullptr, false, i + 1 < chain.size())) {
                act = Down;
                actIdx = i;
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Quitar")) {
                act = Remove;
                actIdx = i;
            }
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    if (act != None) {
        Effect& e = chain[actIdx];
        const std::string eid = e.id;
        switch (act) {
            case Toggle:
                app.beginEdit(e.enabled ? "Puentear efecto" : "Activar efecto");
                e.enabled = !e.enabled;
                app.endEdit();
                break;
            case Up:
            case Down:
                app.beginEdit("Mover efecto");
                edit::moveEffect(app.project_, eid, act == Up ? -1 : 1);
                app.endEdit();
                break;
            case Remove:
                app.beginEdit("Quitar efecto");
                edit::removeEffect(app.project_, eid);
                if (app.selectedFx_ == eid) app.selectedFx_.clear();
                app.endEdit();
                break;
            default: break;
        }
        ImGui::PopID();
        return;  // la cadena ha cambiado
    }
    if (int(chain.size()) < kMaxInserts) {
        ImGui::PushStyleColor(ImGuiCol_Text, vec(kText2));
        if (ImGui::Button(compact ? "+ FX" : "+ Anadir efecto", ImVec2(width, rowH))) ImGui::OpenPopup("add");
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip("Anadir un efecto SURGE al final de la cadena");
        if (ImGui::BeginPopup("add")) {
            for (int t = 0; t < int(FxType::Count); ++t) {
                const FxInfo& fi = fxInfo(FxType(t));
                if (ImGui::MenuItem(fi.name)) {
                    app.beginEdit(std::string("Anadir ") + fi.name);
                    const std::string nid = edit::addEffect(chain, FxType(t));
                    app.selectedFx_ = nid;
                    app.showFxEditor_ = true;
                    app.focusFxEditor_ = true;
                    app.endEdit();
                }
                ImGui::SetItemTooltip("%s", fi.description);
            }
            ImGui::Separator();
            drawPluginMenu(app, chain);
            if (allowVocal) {
                ImGui::Separator();
                if (ImGui::MenuItem("Cadena de voz basica", nullptr, false, int(chain.size()) + 4 <= kMaxInserts)) {
                    app.beginEdit("Cadena de voz basica");
                    edit::addVocalChain(chain);
                    app.endEdit();
                }
                ImGui::SetItemTooltip("EQ de limpieza, de-esser, compresor y EQ de presencia, con ajustes de partida");
            }
            ImGui::EndPopup();
        }
    } else {
        ImGui::TextDisabled("Cadena llena (%d)", kMaxInserts);
    }
    ImGui::PopID();
}

void drawTrackRouting(App& app, Track& t, bool compact) {
    Project& P = app.project_;
    const float s = app.uiScale();
    const float width = ImGui::GetContentRegionAvail().x;
    const float rowH = (compact ? 17.0f : 22.0f) * s;
    ImGui::PushID("routing");
    // Salida.
    const Bus* ob = P.findBus(t.outputBus);
    std::string outName = ob ? ob->name : "Master";
    ImGui::SetNextItemWidth(width);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4 * s, (rowH - ImGui::GetFontSize()) * 0.5f));
    if (ImGui::BeginCombo("##out", ((compact ? "> " : "Salida: ") + outName).c_str(), ImGuiComboFlags_HeightLarge)) {
        if (ImGui::Selectable("Master", !ob)) {
            app.beginEdit("Salida de pista");
            edit::setTrackOutput(P, t.id, "");
            app.endEdit();
        }
        for (const Bus& b : P.buses) {
            ImGui::PushID(b.id.c_str());
            if (ImGui::Selectable(b.name.c_str(), ob == &b)) {
                app.beginEdit("Salida de pista");
                edit::setTrackOutput(P, t.id, b.id);
                app.endEdit();
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::PopStyleVar();
    ImGui::SetItemTooltip("Salida de la pista: el master o un bus");

    // Envios.
    std::string removeBus;
    for (size_t i = 0; i < t.sends.size(); ++i) {
        Send& sd = t.sends[i];
        const Bus* b = P.findBus(sd.busId);
        if (!b) continue;
        ImGui::PushID(int(i));
        std::string fmt = escapePct(b->name) + (sd.preFader ? " pre" : "") +
                          (sd.levelDb <= kAutoMinDb ? " -inf" : (compact ? " %.0f" : " %.0f dB"));
        float v = sd.levelDb;
        ImGui::SetNextItemWidth(width);
        ImGui::PushStyleColor(ImGuiCol_SliderGrab, vec(b->color));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4 * s, (rowH - ImGui::GetFontSize()) * 0.5f));
        const bool changed = ImGui::SliderFloat("##send", &v, kAutoMinDb, kAutoMaxDb, fmt.c_str(), ImGuiSliderFlags_NoInput);
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        if (ImGui::IsItemActivated()) app.beginEdit("Nivel de envio");
        if (changed) {
            sd.levelDb = std::clamp(v, kAutoMinDb, kAutoMaxDb);
            app.endEdit();
        }
        ImGui::SetItemTooltip("Envio al bus \"%s\" (%s del fader). Clic derecho o pulsacion larga: opciones.", b->name.c_str(),
                              sd.preFader ? "antes" : "despues");
        if (ImGui::BeginPopupContextItem("sendctx")) {
            if (ImGui::MenuItem("Antes del fader", nullptr, sd.preFader)) {
                app.beginEdit("Envio antes/despues del fader");
                sd.preFader = !sd.preFader;
                app.endEdit();
            }
            if (ImGui::MenuItem("0 dB")) {
                app.beginEdit("Nivel de envio");
                sd.levelDb = 0;
                app.endEdit();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Quitar envio")) removeBus = sd.busId;
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    if (!removeBus.empty()) {
        app.beginEdit("Quitar envio");
        edit::removeSend(P, t.id, removeBus);
        app.endEdit();
        ImGui::PopID();
        return;
    }
    if (int(t.sends.size()) < kMaxSends) {
        ImGui::PushStyleColor(ImGuiCol_Text, vec(kText2));
        if (ImGui::Button(compact ? "+ Envio" : "+ Anadir envio", ImVec2(width, rowH))) ImGui::OpenPopup("addsend");
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip("Enviar una parte de la pista a un bus (reverb, delay...)");
        if (ImGui::BeginPopup("addsend")) {
            bool any = false;
            for (const Bus& b : P.buses) {
                const bool already = std::any_of(t.sends.begin(), t.sends.end(),
                                                  [&](const Send& x) { return x.busId == b.id; });
                if (already || b.id == t.outputBus) continue;
                any = true;
                ImGui::PushID(b.id.c_str());
                if (ImGui::MenuItem(b.name.c_str())) {
                    app.beginEdit("Anadir envio");
                    edit::setSend(P, t.id, b.id, -12.0f, false);
                    app.endEdit();
                }
                ImGui::PopID();
            }
            if (any) ImGui::Separator();
            const char* kinds[] = {"Nuevo bus vacio", "Nuevo bus con reverb", "Nuevo bus con delay"};
            for (int k = 0; k < 3; ++k) {
                if (ImGui::MenuItem(kinds[k], nullptr, false, int(P.buses.size()) < kMaxBuses)) {
                    app.beginEdit("Anadir envio a bus nuevo");
                    const std::string bid = createFxBus(app, k);
                    if (!bid.empty()) edit::setSend(P, t.id, bid, -12.0f, false);
                    app.endEdit();
                }
            }
            ImGui::EndPopup();
        }
    }
    ImGui::PopID();
}

// Curva del EQ (misma formula que el procesado).
static void eqCurve(App& app, const Effect& e, float height) {
    const float s = app.uiScale();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, h = height;
    dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), col(kBg), 4 * s);
    const double sr = app.project_.sampleRate;
    const double fMax = std::min(20000.0, sr * 0.49);
    auto xOf = [&](double f) { return p0.x + float(std::log(f / 20.0) / std::log(fMax / 20.0)) * w; };
    auto yOf = [&](double db) {
        db = std::clamp(db, -24.0, 24.0);
        return p0.y + h * 0.5f - float(db / 24.0) * (h * 0.5f - 4 * s);
    };
    ImGui::PushFont(fonts().mono);
    const double grid[] = {50, 100, 200, 500, 1000, 2000, 5000, 10000};
    const char* gl[] = {"50", "100", "200", "500", "1k", "2k", "5k", "10k"};
    for (int i = 0; i < 8; ++i) {
        if (grid[i] > fMax) continue;
        const float x = xOf(grid[i]);
        dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p0.y + h), col(kBorder, 0.6f));
        dl->AddText(ImVec2(x + 2 * s, p0.y + h - ImGui::GetFontSize() - 1), col(kTextOff), gl[i]);
    }
    for (int db : {-12, 0, 12}) {
        const float y = yOf(db);
        dl->AddLine(ImVec2(p0.x, y), ImVec2(p0.x + w, y), col(db == 0 ? kText2 : kBorder, db == 0 ? 0.35f : 0.6f));
        dl->AddText(ImVec2(p0.x + 3 * s, y - ImGui::GetFontSize()), col(kTextOff), (db > 0 ? "+" + std::to_string(db) : std::to_string(db)).c_str());
    }
    ImGui::PopFont();
    EqDesign d;
    d.design(e.params.data(), sr);
    const int N = 180;
    ImVec2 pts[N];
    for (int i = 0; i < N; ++i) {
        const double f = 20.0 * std::pow(fMax / 20.0, double(i) / (N - 1));
        pts[i] = ImVec2(xOf(f), yOf(d.magnitudeDb(f, sr)));
    }
    dl->AddPolyline(pts, N, col(e.enabled ? kVioletHi : kTextOff), 0, 2.0f * s);
    ImGui::Dummy(ImVec2(w, h));
    ImGui::SetItemTooltip("Respuesta en frecuencia calculada con los coeficientes del filtro (de 20 Hz a %.0f kHz, +-24 dB)",
                          fMax / 1000.0);
}

void drawFxEditor(App& app) {
    const float s = app.uiScale();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(380 * s, 560 * s), ImGuiCond_FirstUseEver);
    // Nunca mas grande que la pantalla (en movil la ventana se salia por la derecha).
    ImGui::SetNextWindowSizeConstraints(ImVec2(240 * s, 160 * s), vp->WorkSize);
    if (app.focusFxEditor_) {
        ImGui::SetNextWindowFocus();
        if (app.narrowScreen()) {
            // Pantalla estrecha: ocupa el ancho disponible y la parte de arriba.
            const float m = 4 * s;
            ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + m, vp->WorkPos.y + m));
            ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x - 2 * m, std::min(560 * s, vp->WorkSize.y * 0.7f)));
        }
        app.focusFxEditor_ = false;
    }
    if (!ImGui::Begin("Efecto###fxeditor", &app.showFxEditor_)) {
        ImGui::End();
        return;
    }
    std::vector<Effect>* chain = nullptr;
    Effect* e = app.project_.findEffect(app.selectedFx_, &chain);
    if (!e) {
        ImGui::TextDisabled("Ningun efecto seleccionado.");
        ImGui::TextWrapped("Anade efectos con \"+ FX\" en las tiras del Mezclador o en el Inspector de una pista, "
                           "y pulsa sobre su nombre para editarlo aqui.");
        ImGui::End();
        return;
    }
    const FxInfo& fi = fxInfo(e->type);
    const std::string eid = e->id;
    const bool isPlugin = e->type == FxType::Plugin;
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted(isPlugin ? e->plugin.name.c_str() : fi.name);
    ImGui::PopFont();
    ImGui::SameLine();
    ImGui::TextDisabled("en %s", ownerName(app.project_, eid).c_str());
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", isPlugin ? "Plugin VST3 de otro fabricante" : fi.description);
    ImGui::PopStyleColor();

    bool en = e->enabled;
    if (ImGui::Checkbox("Activo", &en)) {
        app.beginEdit(en ? "Activar efecto" : "Puentear efecto");
        e->enabled = en;
        app.endEdit();
    }
    ImGui::SameLine();
    if (ImGui::Button("Restablecer")) {
        if (isPlugin) {
            resetPluginParams(app, *e);
        } else {
            app.beginEdit(std::string("Restablecer ") + fi.name);
            e->params = fxDefaults(e->type);
            app.endEdit();
        }
    }
    ImGui::SetItemTooltip("Volver a los valores por defecto");
    const int idx = int(e - chain->data());
    ImGui::SameLine();
    ImGui::BeginDisabled(idx == 0);
    if (ImGui::ArrowButton("##up", ImGuiDir_Up)) {
        app.beginEdit("Mover efecto");
        edit::moveEffect(app.project_, eid, -1);
        app.endEdit();
        ImGui::EndDisabled();
        ImGui::End();
        return;
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Antes en la cadena");
    ImGui::SameLine();
    ImGui::BeginDisabled(idx + 1 >= int(chain->size()));
    if (ImGui::ArrowButton("##down", ImGuiDir_Down)) {
        app.beginEdit("Mover efecto");
        edit::moveEffect(app.project_, eid, 1);
        app.endEdit();
        ImGui::EndDisabled();
        ImGui::End();
        return;
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Despues en la cadena");
    ImGui::SameLine();
    if (ImGui::Button("Quitar")) {
        app.beginEdit("Quitar efecto");
        edit::removeEffect(app.project_, eid);
        app.selectedFx_.clear();
        app.endEdit();
        ImGui::End();
        return;
    }
    ImGui::TextDisabled("Posicion %d de %zu en la cadena", idx + 1, chain->size());

    if (fi.dynamics) {
        auto it = app.grHold_.find(eid);
        const float gr = it == app.grHold_.end() ? 0.0f : it->second;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x, h = 14 * s;
        dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), col(kBg), 3 * s);
        const float fw = std::min(1.0f, -gr / 24.0f) * w;
        if (fw > 0.5f) dl->AddRectFilled(ImVec2(p0.x + w - fw, p0.y), ImVec2(p0.x + w, p0.y + h), col(kRed, 0.85f), 3 * s);
        for (int db : {3, 6, 12, 18}) {
            const float x = p0.x + w - w * db / 24.0f;
            dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p0.y + h), col(kBorder));
        }
        ImGui::Dummy(ImVec2(w, h));
        ImGui::PushFont(fonts().mono);
        ImGui::Text("Reduccion de ganancia: %s dB", gr > -0.05f ? "0,0" : formatDb(gr).c_str());
        ImGui::PopFont();
        if (!app.engine_.isPlaying()) ImGui::TextDisabled("(se mide durante la reproduccion)");
    }
    if (e->type == FxType::Eq) eqCurve(app, *e, 140 * s);
    ImGui::Separator();
    if (isPlugin) {
        drawPluginParams(app, *e);
        ImGui::End();
        return;
    }

    const float labelW = std::min(170 * s, ImGui::GetContentRegionAvail().x * 0.45f);
    for (int k = 0; k < fi.numParams; ++k) {
        const FxParamInfo& pi = fi.params[k];
        // Parametros que no aplican: el tiempo libre del delay cuando esta sincronizado.
        const bool inactive = e->type == FxType::Delay && k == fxp::DlyTime && e->params[fxp::DlySync] >= 0.5f;
        ImGui::PushID(k);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(pi.name);
        ImGui::SameLine(labelW);
        ImGui::SetNextItemWidth(-1);
        float v = e->params[size_t(k)];
        const std::string label = std::string("Efecto: ") + pi.name;
        ImGui::BeginDisabled(inactive);
        if (pi.scale == FxScale::Choice) {
            int c = int(std::lround(v));
            if (ImGui::BeginCombo("##c", fxFormatParam(e->type, k, v).c_str())) {
                for (int o = 0; o <= int(pi.max); ++o)
                    if (ImGui::Selectable(pi.choices[o], o == c)) {
                        app.beginEdit(label);
                        e->params[size_t(k)] = float(o);
                        app.endEdit();
                    }
                ImGui::EndCombo();
            }
        } else if (pi.scale == FxScale::Toggle) {
            bool b = v >= 0.5f;
            if (ImGui::Checkbox("##t", &b)) {
                app.beginEdit(label);
                e->params[size_t(k)] = b ? 1.0f : 0.0f;
                app.endEdit();
            }
        } else {
            const std::string disp = escapePct(fxFormatParam(e->type, k, v));
            ImGuiSliderFlags fl = ImGuiSliderFlags_NoInput;
            if (pi.scale == FxScale::Log) fl |= ImGuiSliderFlags_Logarithmic;
            const bool changed = ImGui::SliderFloat("##v", &v, pi.min, pi.max, disp.c_str(), fl);
            if (ImGui::IsItemActivated()) app.beginEdit(label);
            if (changed) {
                e->params[size_t(k)] = fxClampParam(e->type, k, v);
                app.endEdit();
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && e->params[size_t(k)] != pi.def) {
                app.beginEdit(label);
                e->params[size_t(k)] = pi.def;
                app.endEdit();
            }
            ImGui::SetItemTooltip("Arrastra para cambiar. Clic derecho o pulsacion larga: valor por defecto (%s).",
                                  fxFormatParam(e->type, k, pi.def).c_str());
        }
        ImGui::EndDisabled();
        if (inactive) ImGui::SetItemTooltip("Sin efecto: el delay esta sincronizado al tempo");
        ImGui::PopID();
    }
    if (e->type == FxType::Limiter)
        ImGui::TextDisabled("Techo de pico de muestra; no es una medida de true peak.");
    if (e->type == FxType::Saturation)
        ImGui::TextDisabled("Sin sobremuestreo: con mucha saturacion puede haber aliasing.");
    if (e->type == FxType::Tune) {
        ImGui::Separator();
        float det = 0.0f, tgt = 0.0f;
        FxProcessor* pr = app.fxReg_.find(eid);
        if (pr && tuneMonitor(pr, det, tgt) && det > 0.0f && app.engine_.isPlaying()) {
            ImGui::PushFont(fonts().mono);
            ImGui::Text("Entra %s (%+.0f cents)  ->  sale %s", pitch::noteName(det).c_str(),
                        100.0 * (det - std::round(det)), pitch::noteName(tgt).c_str());
            ImGui::PopFont();
        } else {
            ImGui::TextDisabled(app.engine_.isPlaying() ? "Sin tono ahora (silencio, consonantes o ruido)"
                                                        : "La nota detectada se ve durante la reproduccion.");
        }
        const double ms = 1000.0 * fxLatency(FxType::Tune, app.project_.sampleRate) / app.project_.sampleRate;
        char lat[200];
        std::snprintf(lat, sizeof lat,
                      "Latencia %.0f ms, compensada al reproducir y exportar. La monitorizacion de la entrada al "
                      "grabar no pasa por los efectos.",
                      ms);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", lat);
        ImGui::TextWrapped("Velocidad 0 ms = salto inmediato (efecto robotico); 50-200 ms suena mas natural.");
        ImGui::TextWrapped("Para corregir nota a nota usa SURGE TUNE (clic derecho en el clip o menu Ventanas).");
        ImGui::PopStyleColor();
    }
    ImGui::End();
}

}  // namespace surge
