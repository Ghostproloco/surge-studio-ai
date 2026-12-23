// Efectos SURGE en la interfaz: listas de inserciones, envios y salidas, y el
// editor de parametros. Todo lo que se ve aqui actua sobre el proyecto real y
// se escucha (el grafo se vuelve a publicar en cada cambio).
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <string>

#include "dsp/pitch/pitch.h"
#include "services/producer/mix_moves.h"
#include "services/projects/fx_presets.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/mobile/phone.h"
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

// Preajustes del usuario: lista leida del disco (se vuelve a leer al abrir cada menu).
static std::vector<PresetEntry>& presetCache() {
    static std::vector<PresetEntry> c;
    return c;
}
static void refreshPresets() { presetCache() = listPresets(presetsDirectory()); }

static void chainPresetMenu(App& app, std::vector<Effect>& chain) {
    static char name[96] = "";
    if (app.beginSubmenu("Cadenas guardadas")) {
        bool any = false;
        for (const PresetEntry& pe : presetCache()) {
            if (!pe.chain) continue;
            any = true;
            ImGui::PushID(pe.path.string().c_str());
            if (ImGui::MenuItem(pe.name.c_str())) {
                PresetEntry info;
                std::vector<Effect> fx;
                std::string err;
                if (!loadPreset(pe.path, info, fx, err)) {
                    app.toast(err, kRed);
                } else if (int(chain.size() + fx.size()) > kMaxInserts) {
                    app.toast("No caben los " + std::to_string(fx.size()) + " efectos de la cadena", kRed);
                } else {
                    app.beginEdit("Cargar cadena " + info.name);
                    chain.insert(chain.end(), fx.begin(), fx.end());
                    app.endEdit();
                    app.toast("Cadena \"" + info.name + "\" añadida");
                }
            }
            ImGui::PopID();
        }
        if (!any) ImGui::TextDisabled("Todavía no hay cadenas guardadas");
        app.endSubmenu();
    }
    if (!chain.empty() && app.beginSubmenu("Guardar esta cadena")) {
        ImGui::SetNextItemWidth(180 * app.uiScale());
        const bool enter = ImGui::InputTextWithHint("##chainname", "Nombre", name, sizeof(name),
                                                    ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        if ((ImGui::Button("Guardar") || enter) && name[0]) {
            std::string err;
            if (saveChainPreset(presetsDirectory(), name, chain, err)) {
                app.toast(std::string("Cadena guardada: ") + name);
                name[0] = 0;
                refreshPresets();
                ImGui::CloseCurrentPopup();
            } else {
                app.toast(err, kRed);
            }
        }
        app.endSubmenu();
    }
}

static void effectPresetPopup(App& app, const std::string& eid) {
    static char name[96] = "";
    Effect* e = app.project_.findEffect(eid);
    if (!e) return;
    bool any = false;
    const std::string uid = e->type == FxType::Plugin ? e->plugin.uid : std::string();
    for (const PresetEntry& pe : presetCache()) {
        if (pe.chain || pe.type != e->type || pe.pluginUid != uid) continue;
        any = true;
        ImGui::PushID(pe.path.string().c_str());
        if (ImGui::Selectable(pe.name.c_str(), false, ImGuiSelectableFlags_None, ImVec2(ImGui::GetContentRegionAvail().x - (phone::touch() ? 84 : 60) * app.uiScale(), 0))) {
            PresetEntry info;
            std::vector<Effect> fx;
            std::string err;
            if (!loadPreset(pe.path, info, fx, err)) {
                app.toast(err, kRed);
            } else {
                app.beginEdit("Preajuste " + info.name);
                applyEffectPreset(*e, fx[0]);
                app.endEdit();
            }
        }
        ImGui::SameLine();
        if (ui::smallButton("Borrar")) {
            std::string err;
            if (deletePreset(pe.path, err)) app.toast("Preajuste borrado: " + pe.name);
            else app.toast(err, kRed);
            ImGui::PopID();
            refreshPresets();
            return;
        }
        ImGui::PopID();
    }
    if (!any) ImGui::TextDisabled("Sin preajustes guardados de este efecto");
    ImGui::Separator();
    ImGui::SetNextItemWidth(180 * app.uiScale());
    const bool enter = ImGui::InputTextWithHint("##fxname", "Nombre del preajuste", name, sizeof(name),
                                                ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if ((ImGui::Button("Guardar") || enter) && name[0]) {
        std::string err;
        if (saveEffectPreset(presetsDirectory(), name, *e, err)) {
            app.toast(std::string("Preajuste guardado: ") + name);
            name[0] = 0;
            refreshPresets();
        } else {
            app.toast(err, kRed);
        }
    }
}

static void addSendButton(App& app, Track& t, bool compact, ImVec2 size);

void drawFxChain(App& app, std::vector<Effect>& chain, const char* id, bool compact, bool allowVocal, Track* sendsOf) {
    const float s = app.uiScale();
    const float width = ImGui::GetContentRegionAvail().x;
    const float rowH = tap((compact ? 17.0f : 22.0f) * s), dots = phone::touch() && !compact ? 38 * s : 0;  // con el dedo, su menú a la vista
    ImGui::PushID(id);
    enum { None, Toggle, Up, Down, Remove } act = None;
    size_t actIdx = 0;
    for (size_t i = 0; i < chain.size(); ++i) {
        Effect& e = chain[i];
        const FxInfo& fi = fxInfo(e.type);
        ImGui::PushID(e.id.c_str());
        const ImVec2 tb(rowH * (phone::touch() && !compact ? 1.0f : 0.75f), rowH);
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
        const ImVec2 nb(std::max(10.0f, width - tb.x - 3 * s - dots), rowH);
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
            ImGui::SetItemTooltip("Plugin VST3: %s\n%s\nClic: editar. Clic derecho o pulsación larga: más opciones.",
                                  e.plugin.name.c_str(), e.plugin.vendor.c_str());
        else
            ImGui::SetItemTooltip("%s: %s\nClic: editar. Clic derecho o pulsación larga: más opciones.", fi.name,
                                  fi.description);
        const MenuStyle roomy;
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
        if (dots > 0) {
            ImGui::SameLine(0, 2 * s);
            if (moreButton("##mas")) ImGui::OpenPopup("ctx");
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
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4 * s, 1));  // en 17 px el relleno normal corta el texto
        ImGui::PushStyleColor(ImGuiCol_Text, vec(kText2));
        const bool share = sendsOf && int(sendsOf->sends.size()) < kMaxSends;
        if (ImGui::Button(compact ? "+ FX" : "+ Añadir efecto", ImVec2(share ? std::floor(width * 0.4f) : width, rowH))) {
            refreshPresets();
            ImGui::OpenPopup("add");
        }
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        ImGui::SetItemTooltip("Añadir un efecto SURGE al final de la cadena");
        const MenuStyle roomy;
        if (ImGui::BeginPopup("add")) {
            for (int t = 0; t < int(FxType::Count); ++t) {
                const FxInfo& fi = fxInfo(FxType(t));
                if (ImGui::MenuItem(fi.name)) {
                    app.beginEdit(std::string("Añadir ") + fi.name);
                    const std::string nid = edit::addEffect(chain, FxType(t));
                    if (!nid.empty() && FxType(t) == FxType::Tune) moves::tuneToSong(app.project_, chain.back());
                    app.selectedFx_ = nid;
                    app.showFxEditor_ = true;
                    app.focusFxEditor_ = true;
                    app.endEdit();
                }
                menuTooltip(fi.description);
            }
            ImGui::Separator();
            drawPluginMenu(app, chain);
            ImGui::Separator();
            chainPresetMenu(app, chain);
            if (allowVocal) {
                ImGui::Separator();
                if (ImGui::MenuItem("Cadena de voz básica", nullptr, false, int(chain.size()) + 4 <= kMaxInserts)) {
                    app.beginEdit("Cadena de voz básica");
                    edit::addVocalChain(chain);
                    app.endEdit();
                }
                ImGui::SetItemTooltip("EQ de limpieza, de-esser, compresor y EQ de presencia, con ajustes de partida");
            }
            ImGui::EndPopup();
        }
        if (share) {
            ImGui::SameLine(0, 2 * s);
            addSendButton(app, *sendsOf, true, ImVec2(ImGui::GetContentRegionAvail().x, rowH));
        }
    } else {
        ImGui::TextDisabled("Cadena llena (%d)", kMaxInserts);
        if (sendsOf) addSendButton(app, *sendsOf, true, ImVec2(width, rowH));
    }
    ImGui::PopID();
}

static ImVec2 rowPadding(float rowH, float s) { return ImVec2((phone::on() ? 12 : 4) * s, (rowH - ImGui::GetFontSize()) * 0.5f); }

void drawBusRouting(App& app, Bus& b, bool compact) {
    Project& P = app.project_;
    const float s = app.uiScale();
    const float rowH = tap((compact ? 17.0f : 22.0f) * s);
    ImGui::PushID("busrouting");
    const Bus* ob = P.findBus(b.outputBus);
    const std::string outName = ob ? ob->name : "Master";
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, rowPadding(rowH, s));
    if (ui::beginCombo("##bout", ((compact ? "> " : "Salida: ") + outName).c_str(), ImGuiComboFlags_HeightLarge)) {
        if (ImGui::Selectable("Master", !ob)) {
            app.beginEdit("Salida de bus");
            edit::setBusOutput(P, b.id, "");
            app.endEdit();
        }
        for (const Bus& o : P.buses) {
            if (o.id == b.id) continue;
            ImGui::PushID(o.id.c_str());
            // Los buses que harian un ciclo (que ya salen, directa o indirectamente, a este) no se ofrecen.
            Project probe = P;
            const bool ok = edit::setBusOutput(probe, b.id, o.id);
            ImGui::BeginDisabled(!ok);
            if (ImGui::Selectable(o.name.c_str(), ob == &o)) {
                app.beginEdit("Salida de bus");
                edit::setBusOutput(P, b.id, o.id);
                app.endEdit();
            }
            ImGui::EndDisabled();
            if (!ok) ImGui::SetItemTooltip("Haría un ciclo: ese bus ya sale a este");
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::PopStyleVar();
    ImGui::SetItemTooltip("Salida del bus: el master u otro bus (por ejemplo, Voces y Coros a un bus de Grupo vocal)");
    ImGui::PopID();
}

static void addSendButton(App& app, Track& t, bool compact, ImVec2 size) {
    if (int(t.sends.size()) >= kMaxSends) return;
    Project& P = app.project_;
    const float s = app.uiScale();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2 * s, 1));  // en 17 px el relleno normal corta el texto
    ImGui::PushStyleColor(ImGuiCol_Text, vec(kText2));
    if (ImGui::Button(compact ? "+ Envío" : "+ Añadir envío", size)) ImGui::OpenPopup("addsend");
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    ImGui::SetItemTooltip("Enviar una parte de la pista a un bus (reverb, delay...)");
    const MenuStyle roomy;
    if (!ImGui::BeginPopup("addsend")) return;
    bool any = false;
    for (const Bus& b : P.buses) {
        const bool already = std::any_of(t.sends.begin(), t.sends.end(), [&](const Send& x) { return x.busId == b.id; });
        if (already || b.id == t.outputBus) continue;
        any = true;
        ImGui::PushID(b.id.c_str());
        if (ImGui::MenuItem(b.name.c_str())) {
            app.beginEdit("Añadir envío");
            edit::setSend(P, t.id, b.id, -12.0f, false);
            app.endEdit();
        }
        ImGui::PopID();
    }
    if (any) ImGui::Separator();
    const char* kinds[] = {"Nuevo bus vacío", "Nuevo bus con reverb", "Nuevo bus con delay"};
    for (int k = 0; k < 3; ++k) {
        if (ImGui::MenuItem(kinds[k], nullptr, false, int(P.buses.size()) < kMaxBuses)) {
            app.beginEdit("Añadir envío a bus nuevo");
            const std::string bid = createFxBus(app, k);
            if (!bid.empty()) edit::setSend(P, t.id, bid, -12.0f, false);
            app.endEdit();
        }
    }
    ImGui::EndPopup();
}

void drawTrackRouting(App& app, Track& t, bool compact) {
    Project& P = app.project_;
    const float s = app.uiScale();
    const float width = ImGui::GetContentRegionAvail().x;
    const float rowH = tap((compact ? 17.0f : 22.0f) * s), dots = phone::touch() && !compact ? 38 * s : 0;
    ImGui::PushID("routing");
    // Salida.
    const Bus* ob = P.findBus(t.outputBus);
    std::string outName = ob ? ob->name : "Master";
    ImGui::SetNextItemWidth(width);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, rowPadding(rowH, s));
    if (ui::beginCombo("##out", ((compact ? "> " : "Salida: ") + outName).c_str(), ImGuiComboFlags_HeightLarge)) {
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
        ImGui::SetNextItemWidth(width - dots);
        ImGui::PushStyleColor(ImGuiCol_SliderGrab, vec(b->color));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, rowPadding(rowH, s));
        const bool changed = ui::sliderFloat("##send", &v, kAutoMinDb, kAutoMaxDb, fmt.c_str(), ImGuiSliderFlags_NoInput);
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        if (ImGui::IsItemActivated()) app.beginEdit("Nivel de envío");
        if (changed) {
            sd.levelDb = std::clamp(v, kAutoMinDb, kAutoMaxDb);
            app.endEdit();
        }
        ImGui::SetItemTooltip("Envío al bus \"%s\" (%s del fader). Clic derecho o pulsación larga: opciones.", b->name.c_str(),
                              sd.preFader ? "antes" : "despues");
        const MenuStyle roomy;
        if (ImGui::BeginPopupContextItem("sendctx")) {
            if (ImGui::MenuItem("Antes del fader", nullptr, sd.preFader)) {
                app.beginEdit("Envío antes/después del fader");
                sd.preFader = !sd.preFader;
                app.endEdit();
            }
            if (ImGui::MenuItem("0 dB")) {
                app.beginEdit("Nivel de envío");
                sd.levelDb = 0;
                app.endEdit();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Quitar envío")) removeBus = sd.busId;
            ImGui::EndPopup();
        }
        if (dots > 0) {
            ImGui::SameLine(0, 2 * s);
            if (moreButton("##mas")) ImGui::OpenPopup("sendctx");
        }
        ImGui::PopID();
    }
    if (!removeBus.empty()) {
        app.beginEdit("Quitar envío");
        edit::removeSend(P, t.id, removeBus);
        app.endEdit();
        ImGui::PopID();
        return;
    }
    if (!compact) addSendButton(app, t, false, ImVec2(width, rowH));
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
    if (!beginTool("Efecto###fxeditor", &app.showFxEditor_, ImVec2(400 * s, 580 * s), Icon::Mixer)) {
        ImGui::End();
        return;
    }
    std::vector<Effect>* chain = nullptr;
    Effect* e = app.project_.findEffect(app.selectedFx_, &chain);
    if (!e) {
        ImGui::TextDisabled("Ningún efecto seleccionado.");
        ImGui::TextWrapped("%s", phone::on() ? "En «Mezcla», despliega un canal, añádele un efecto y toca su nombre."
                                             : "Añade efectos con \"+ FX\" en las tiras del Mezclador o en el Inspector de una pista, "
                                               "y pulsa sobre su nombre para editarlo aquí.");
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
    if (ui::checkbox("Activo", &en)) {
        app.beginEdit(en ? "Activar efecto" : "Puentear efecto");
        e->enabled = en;
        app.endEdit();
    }
    sameLineIfFits(buttonWidth("Restablecer"));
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
    sameLineIfFits(buttonWidth("Preajustes"));
    if (ImGui::Button("Preajustes")) {
        refreshPresets();
        ImGui::OpenPopup("presets");
    }
    ImGui::SetItemTooltip("Guardar estos ajustes con un nombre o cargar uno guardado (en este ordenador)");
    if (ImGui::BeginPopup("presets")) {
        effectPresetPopup(app, eid);
        ImGui::EndPopup();
    }
    e = app.project_.findEffect(eid, &chain);
    if (!e) {
        ImGui::End();
        return;
    }
    const int idx = int(e - chain->data());
    sameLineIfFits(2 * ImGui::GetFrameHeight() + 2 * ImGui::GetStyle().ItemSpacing.x + buttonWidth("Quitar"));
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
    ImGui::SetItemTooltip("Después en la cadena");
    ImGui::SameLine();
    if (ImGui::Button("Quitar")) {
        app.beginEdit("Quitar efecto");
        edit::removeEffect(app.project_, eid);
        app.selectedFx_.clear();
        app.endEdit();
        ImGui::End();
        return;
    }
    ImGui::TextDisabled("Posición %d de %zu en la cadena", idx + 1, chain->size());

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
        ImGui::Text("Reducción de ganancia: %s dB", gr > -0.05f ? "0,0" : formatDb(gr).c_str());
        ImGui::PopFont();
        if (!app.engine_.isPlaying()) ImGui::TextDisabled("(se mide durante la reproducción)");
    }
    if (edit::fxSupportsSidechain(e->type) && std::none_of(app.project_.masterInserts.begin(), app.project_.masterInserts.end(), [&](const Effect& x) { return x.id == eid; })) {   // en el máster ya va todo junto
        // Sidechain: otra pista controla el detector (bombo que baja el bajo, voz que baja la base...).
        const Track* src = app.project_.findTrack(e->sidechain);
        std::string owner;
        edit::findEffect(app.project_, eid, &owner);
        alignLabel();
        ImGui::TextUnformatted("Sidechain");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1);
        if (ui::beginCombo("##sc", src ? src->name.c_str() : "Su propia señal")) {
            if (ImGui::Selectable("Su propia señal", !src)) {
                app.beginEdit("Sidechain");
                edit::setSidechain(app.project_, eid, "");
                app.endEdit();
            }
            for (const Track& t : app.project_.tracks) {
                if (t.id == owner) continue;
                ImGui::PushID(t.id.c_str());
                Project probe = app.project_;
                const bool ok = edit::setSidechain(probe, eid, t.id);
                ImGui::BeginDisabled(!ok);
                if (ImGui::Selectable(t.name.c_str(), src == &t)) {
                    app.beginEdit("Sidechain");
                    edit::setSidechain(app.project_, eid, t.id);
                    app.endEdit();
                }
                ImGui::EndDisabled();
                if (!ok) ImGui::SetItemTooltip("Haría un ciclo: esa pista ya escucha a esta");
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("La señal de esa pista, tras sus efectos y antes de su fader, decide cuánto se reduce. "
                              "Aunque la silencies sigue mandando.");
        // El efecto puede haber cambiado de sitio al deshacer: se vuelve a buscar.
        e = app.project_.findEffect(eid, &chain);
        if (!e) {
            ImGui::End();
            return;
        }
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
            if (ui::beginCombo("##c", fxFormatParam(e->type, k, v).c_str())) {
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
            if (ui::checkbox("##t", &b)) {
                app.beginEdit(label);
                e->params[size_t(k)] = b ? 1.0f : 0.0f;
                app.endEdit();
            }
        } else {
            const std::string disp = escapePct(fxFormatParam(e->type, k, v));
            ImGuiSliderFlags fl = ImGuiSliderFlags_NoInput;
            if (pi.scale == FxScale::Log) fl |= ImGuiSliderFlags_Logarithmic;
            const bool changed = ui::sliderFloat("##v", &v, pi.min, pi.max, disp.c_str(), fl);
            if (ImGui::IsItemActivated()) app.beginEdit(label);
            if (changed) {
                e->params[size_t(k)] = fxClampParam(e->type, k, v);
                app.endEdit();
            }
            if (!phone::touch()) ImGui::SetItemTooltip("Arrastra para cambiar. Clic derecho o pulsación larga: valor por defecto (%s).", fxFormatParam(e->type, k, pi.def).c_str());
            if (fineTune(&v, pi.min, pi.max, pi.def, pi.scale == FxScale::Log, std::string(pi.name) + "  " + fxFormatParam(e->type, k, v))) {
                app.beginEdit(label);
                e->params[size_t(k)] = fxClampParam(e->type, k, v);
                app.endEdit();
            }
        }
        ImGui::EndDisabled();
        if (inactive) ImGui::SetItemTooltip("Sin efecto: el delay está sincronizado al tempo");
        ImGui::PopID();
    }
    if (e->type == FxType::Limiter)
        dimText("Techo de pico de muestra; no es una medida de true peak.");
    if (e->type == FxType::Saturation)
        dimText("Con el sobremuestreo quitado y mucha saturación pueden salir tonos falsos.");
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
                                                        : "La nota detectada se ve durante la reproducción.");
        }
        const double ms = 1000.0 * fxLatency(FxType::Tune, app.project_.sampleRate) / app.project_.sampleRate;
        char lat[200];
        std::snprintf(lat, sizeof lat,
                      "Latencia %.0f ms, compensada al reproducir y exportar. La monitorización de la entrada al "
                      "grabar no pasa por los efectos.",
                      ms);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", lat);
        ImGui::TextWrapped("Velocidad 0 ms = salto inmediato (efecto robótico); 50-200 ms suena más natural.");
        ImGui::TextWrapped("%s", phone::touch() ? "Para corregir nota a nota, toca el clip y pulsa «Afinar»." : "Para corregir nota a nota usa SURGE TUNE (clic derecho en el clip o menú Ventanas).");
        ImGui::PopStyleColor();
    }
    ImGui::End();
}

}  // namespace surge
