// Plugins VST3 en la interfaz: menu para anadirlos a una cadena de efectos, editor
// generico de parametros y copia de su estado al proyecto (guardar, exportar, deshacer).
#include <algorithm>
#include <cstdio>
#include <string>

#include "services/plugins/plugin_fx.h"
#include "services/plugins/vst3_host.h"
#include "ui/app.h"
#include "ui/components/search_box.h"
#include "ui/components/widgets.h"
#include "ui/platform/file_dialogs.h"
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

// Dueno de una cadena: "t:<pista>", "b:<bus>" o "m" (master). Las cadenas se buscan de nuevo
// por su dueno porque una carga diferida (ruta escrita a mano) llega en otro fotograma.
std::string chainOwner(App& app, const std::vector<Effect>* chain) {
    for (Track& t : app.project_.tracks)
        if (&t.inserts == chain) return "t:" + t.id;
    for (Bus& b : app.project_.buses)
        if (&b.inserts == chain) return "b:" + b.id;
    return "m";
}

std::vector<Effect>* chainByOwner(App& app, const std::string& owner) {
    if (owner == "m") return &app.project_.masterInserts;
    if (owner.rfind("t:", 0) == 0) {
        Track* t = app.project_.findTrack(owner.substr(2));
        return t ? &t->inserts : nullptr;
    }
    if (owner.rfind("b:", 0) == 0) {
        Bus* b = app.project_.findBus(owner.substr(2));
        return b ? &b->inserts : nullptr;
    }
    return nullptr;
}

void rescan(App& app) {
    std::vector<std::string> folders = vst3::defaultFolders();
    for (const auto& f : app.settings_.vst3Folders) folders.push_back(f);
    app.vst3Bundles_ = vst3::scan(folders);
    app.vst3Classes_.clear();
    for (const auto& b : app.vst3Bundles_) app.vst3Classes_[b.path] = vst3::readModuleInfo(b.path);
    app.vst3Scanned_ = true;
}

}  // namespace

bool addPluginToChain(App& app, const std::string& owner, const std::string& path, const std::string& cls) {
    std::vector<Effect>* chain = chainByOwner(app, owner);
    if (!chain) return false;
    if (int(chain->size()) >= kMaxInserts) {
        app.toast("La cadena de efectos está llena", kYellow, 5);
        return false;
    }
    std::string err;
    auto plugin = vst3::Plugin::load(path, cls, app.project_.sampleRate, Renderer::kMaxBlock, err);
    if (!plugin) {
        app.toast("No se pudo cargar el plugin: " + err, kRed, 10);
        return false;
    }
    PluginRef ref;
    ref.path = path;
    ref.uid = plugin->info().uid;
    ref.name = plugin->info().name.empty() ? "Plugin VST3" : plugin->info().name;
    ref.vendor = plugin->info().vendor;
    plugin->getState(ref.state);
    app.beginEdit("Añadir " + ref.name);
    chain = chainByOwner(app, owner);  // beginEdit no mueve el proyecto, pero por si acaso
    const std::string eid = chain ? edit::addPluginEffect(*chain, ref) : std::string();
    if (eid.empty()) {
        app.endEdit();
        return false;
    }
    app.fxReg_.adopt(eid, std::make_shared<PluginFx>(std::move(plugin), ref, app.project_.sampleRate));
    app.selectedFx_ = eid;
    app.showFxEditor_ = true;
    app.focusFxEditor_ = true;
    app.endEdit();
    app.toast("Plugin añadido: " + ref.name, kText2, 3);
    return true;
}

void drawPluginMenu(App& app, std::vector<Effect>& chain) {
    if (!vst3::available()) {
        ImGui::MenuItem("Plugins VST3 (solo en escritorio)", nullptr, false, false);
        return;
    }
    if (!app.beginSubmenu("Plugin VST3")) return;
    if (!app.vst3Scanned_) rescan(app);
    const std::string owner = chainOwner(app, &chain);
    dimText("Cargar un plugin ejecuta su código dentro de SURGE.");
    ImGui::TextDisabled("Usa solo plugins de fuentes de confianza.");
    ImGui::Separator();
    if (app.vst3Bundles_.empty()) ImGui::TextDisabled("No hay plugins VST3 en las carpetas conocidas.");
    int shown = 0;
    for (const auto& b : app.vst3Bundles_) {
        if (++shown > 400) {
            ImGui::TextDisabled("(hay más: usa \"Cargar desde una ruta\")");
            break;
        }
        ImGui::PushID(b.path.c_str());
        const auto it = app.vst3Classes_.find(b.path);
        std::vector<const vst3::ClassInfo*> fx;
        if (it != app.vst3Classes_.end())
            for (const auto& c : it->second)
                if (!c.instrument) fx.push_back(&c);
        const bool onlyInstruments = it != app.vst3Classes_.end() && !it->second.empty() && fx.empty();
        if (fx.size() > 1) {
            if (app.beginSubmenu(b.name.c_str())) {
                for (const auto* c : fx)
                    if (ImGui::MenuItem(c->name.c_str())) addPluginToChain(app, owner, b.path, c->uid);
                app.endSubmenu();
            }
        } else {
            std::string label = fx.size() == 1 ? fx[0]->name : b.name;
            if (onlyInstruments) label += " (instrumento)";
            if (ImGui::MenuItem(label.c_str(), nullptr, false, !onlyInstruments))
                addPluginToChain(app, owner, b.path, fx.size() == 1 ? fx[0]->uid : std::string());
        }
        if (fx.size() == 1 && !fx[0]->vendor.empty())
            ImGui::SetItemTooltip("%s\n%s", fx[0]->vendor.c_str(), b.path.c_str());
        else
            ImGui::SetItemTooltip("%s", onlyInstruments ? "Los instrumentos VST3 aún no se pueden alojar (PENDIENTE)."
                                                        : b.path.c_str());
        ImGui::PopID();
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Cargar desde una ruta...")) {
        app.pathPromptTitle_ = "Plugin VST3: escribe la ruta completa del paquete .vst3";
        app.pathPromptCallback_ = [&app, owner](const std::string& p) { addPluginToChain(app, owner, p, ""); };
        app.showPathPrompt_ = true;
    }
    if (ImGui::MenuItem("Añadir carpeta de plugins...")) {
        auto r = platform::pickFolder("Carpeta de plugins VST3", "");
        auto add = [&app](const std::string& p) {
            if (p.empty()) return;
            if (std::find(app.settings_.vst3Folders.begin(), app.settings_.vst3Folders.end(), p) ==
                app.settings_.vst3Folders.end())
                app.settings_.vst3Folders.push_back(p);
            std::string err;
            saveSettings(app.settings_, err);
            rescan(app);
            app.toast(std::to_string(app.vst3Bundles_.size()) + " plugin(s) VST3 encontrados", kText2, 4);
        };
        if (!r.available) {
            app.pathPromptTitle_ = "Carpeta de plugins VST3: escribe su ruta completa";
            app.pathPromptCallback_ = add;
            app.showPathPrompt_ = true;
        } else if (r.accepted && !r.paths.empty()) {
            add(r.paths.front());
        }
    }
    if (ImGui::MenuItem("Volver a buscar plugins")) rescan(app);
    std::string where;
    for (const auto& f : vst3::defaultFolders()) where += "\n" + f;
    for (const auto& f : app.settings_.vst3Folders) where += "\n" + f;
    ImGui::SetItemTooltip("Busca archivos .vst3 sin cargarlos en:%s", where.c_str());
    app.endSubmenu();
}

void drawPluginParams(App& app, Effect& e) {
    const float s = app.uiScale();
    PluginFx* pf = asPluginFx(app.fxReg_.find(e.id));
    ImGui::TextDisabled("%s%s%s", e.plugin.vendor.c_str(), e.plugin.vendor.empty() ? "" : " - ", e.plugin.path.c_str());
    if (!pf || !pf->plugin()) {
        ImGui::PushStyleColor(ImGuiCol_Text, vec(kYellow));
        ImGui::TextWrapped("El plugin no está cargado: el audio pasa sin cambios. %s",
                           pf ? pf->error().c_str() : "");
        ImGui::PopStyleColor();
        ImGui::TextWrapped("Su estado guardado se conserva en el proyecto. Instala el plugin en la misma ruta y "
                           "vuelve a abrir el proyecto.");
        return;
    }
    vst3::Plugin& pl = *pf->plugin();
    if (!pf->error().empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, vec(kYellow));
        ImGui::TextWrapped("%s", pf->error().c_str());
        ImGui::PopStyleColor();
    }
    ImGui::TextDisabled("Latencia %d muestras (compensada). %d->%d canales.", pl.latency(), pl.inputChannels(),
                        pl.outputChannels());
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("PENDIENTE: la ventana propia del plugin. Aquí se editan sus parámetros de forma generica.");
    ImGui::PopStyleColor();
    if (pl.takeRestartRequest())
        app.republish();  // el plugin cambio algo (latencia...): el grafo lo vuelve a leer
    ImGui::Separator();

    static char filter[64] = "";
    ImGui::SetNextItemWidth(-1);
    searchBox("##filtro", "Buscar parámetro...", filter, sizeof filter);
    std::string f = filter;
    for (char& c : f) c = char(std::tolower(static_cast<unsigned char>(c)));

    const float labelW = std::min(170 * s, ImGui::GetContentRegionAvail().x * 0.45f);
    const std::string label = "Plugin: " + e.plugin.name;
    auto commit = [&]() {
        std::string st;
        if (pf->readState(st)) e.plugin.state = st;
        app.endEdit();
    };
    int shown = 0;
    for (const vst3::ParamInfo& p : pl.params()) {
        if (p.hidden || p.bypass) continue;  // el puenteo es el interruptor "Activo"
        if (!f.empty()) {
            std::string t = p.title;
            for (char& c : t) c = char(std::tolower(static_cast<unsigned char>(c)));
            if (t.find(f) == std::string::npos) continue;
        }
        if (++shown > 300) {
            ImGui::TextDisabled("(más parámetros: usa la búsqueda)");
            break;
        }
        ImGui::PushID(int(p.id));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(p.title.c_str());
        ImGui::SameLine(labelW);
        ImGui::SetNextItemWidth(-1);
        double v = pl.paramValue(p.id);
        ImGui::BeginDisabled(p.readOnly);
        if (p.stepCount == 1) {
            bool b = v >= 0.5;
            if (ui::checkbox("##t", &b)) {
                app.beginEdit(label);
                pl.setParam(p.id, b ? 1.0 : 0.0);
                commit();
            }
        } else if (p.stepCount > 1 && p.stepCount <= 64) {
            const int cur = int(std::lround(v * p.stepCount));
            if (ui::beginCombo("##c", pl.paramText(p.id, v).c_str())) {
                for (int k = 0; k <= p.stepCount; ++k) {
                    const double nv = double(k) / p.stepCount;
                    if (ImGui::Selectable(pl.paramText(p.id, nv).c_str(), k == cur)) {
                        app.beginEdit(label);
                        pl.setParam(p.id, nv);
                        commit();
                    }
                }
                ImGui::EndCombo();
            }
        } else {
            float fv = float(v);
            const std::string disp = escapePct(pl.paramText(p.id, v));
            const bool changed = ui::sliderFloat("##v", &fv, 0.0f, 1.0f, disp.c_str(), ImGuiSliderFlags_NoInput);
            if (ImGui::IsItemActivated()) app.beginEdit(label);
            if (changed) pl.setParam(p.id, fv);
            if (ImGui::IsItemDeactivated()) commit();
            ImGui::SetItemTooltip("Arrastra para cambiar. Clic derecho: valor por defecto (%s).",
                                  pl.paramText(p.id, p.defaultValue).c_str());
            if (fineTune(&fv, 0, 1, float(p.defaultValue), false, p.title + "  " + pl.paramText(p.id, v))) {
                app.beginEdit(label);
                pl.setParam(p.id, fv);
                commit();
            }
        }
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    if (shown == 0) ImGui::TextDisabled(pl.params().empty() ? "El plugin no publica parámetros." : "Ningún parámetro coincide.");
}

void resetPluginParams(App& app, Effect& e) {
    PluginFx* pf = asPluginFx(app.fxReg_.find(e.id));
    if (!pf || !pf->plugin()) return;
    app.beginEdit("Restablecer " + e.plugin.name);
    for (const vst3::ParamInfo& p : pf->plugin()->params())
        if (!p.readOnly && !p.bypass) pf->plugin()->setParam(p.id, p.defaultValue);
    std::string st;
    if (pf->readState(st)) e.plugin.state = st;
    app.endEdit();
}

void syncPluginStates(App& app) {
    auto sync = [&](std::vector<Effect>& chain) {
        for (Effect& e : chain) {
            if (e.type != FxType::Plugin) continue;
            PluginFx* pf = asPluginFx(app.fxReg_.find(e.id));
            std::string st;
            if (pf && pf->plugin() && pf->readState(st) && st != e.plugin.state) e.plugin.state = st;
        }
    };
    for (Track& t : app.project_.tracks) sync(t.inserts);
    for (Bus& b : app.project_.buses) sync(b.inserts);
    sync(app.project_.masterInserts);
}

}  // namespace surge
