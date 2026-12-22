// Mastering automatico (fase 10): ventana "Mastering".
//
// Renderiza la mezcla sin la cadena de mastering anterior (y con el fader del master a 0 dB),
// calcula el plan en segundo plano (services/mastering) y lo pone al final del master con
// deshacer. Lo que mide el plan es lo que sale al exportar: mismos procesadores.

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "dsp/effects/fx_processor.h"
#include "services/export/exporter.h"
#include "services/mastering/mastering.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/theme/theme.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;

namespace {

void removeMasteringFx(Project& p) {
    const auto& ids = p.mastering.fxIds;
    std::erase_if(p.masterInserts, [&](const Effect& e) { return std::find(ids.begin(), ids.end(), e.id) != ids.end(); });
}

}  // namespace

bool App::masteringBypassed() const {
    if (!project_.mastering.active) return false;
    for (const Effect& e : project_.masterInserts)
        if (std::find(project_.mastering.fxIds.begin(), project_.mastering.fxIds.end(), e.id) !=
                project_.mastering.fxIds.end() &&
            e.enabled)
            return false;
    return true;
}

void App::masteringSetBypass(bool bypass) {
    if (!project_.mastering.active) return;
    for (Effect& e : project_.masterInserts)
        if (std::find(project_.mastering.fxIds.begin(), project_.mastering.fxIds.end(), e.id) !=
            project_.mastering.fxIds.end())
            e.enabled = !bypass;
    dirty_ = true;
    republish();  // escucha A/B: no entra en el historial
}

void App::masteringRemove() {
    if (!project_.mastering.active) return;
    beginEdit("Quitar mastering");
    removeMasteringFx(project_);
    project_.mastering = MasteringInfo();
    endEdit();
    toast("Mastering quitado", kText2, 4);
}

bool App::masteringStart(const std::string& presetKey, std::string& error) {
    if (!hasProject_) {
        error = "No hay ningun proyecto abierto";
        return false;
    }
    if (master_.running) {
        error = "Ya se esta masterizando";
        return false;
    }
    if (project_.contentEnd() <= 0) {
        error = "El proyecto no tiene audio";
        return false;
    }
    const MasterPreset* pr = findMasterPreset(presetKey);
    if (!pr) {
        error = "Objetivo desconocido: " + presetKey;
        return false;
    }
    Project src = project_;
    removeMasteringFx(src);
    if (int(src.masterInserts.size()) + 3 > kMaxInserts) {
        error = "El master ya tiene demasiados efectos (el mastering necesita 3 huecos de 8)";
        return false;
    }
    syncPluginStates(*this);
    src = project_;
    removeMasteringFx(src);
    src.mastering = MasteringInfo();
    src.masterVolumeDb = 0.0f;  // el plan supone el fader a 0 dB (va despues de la cadena)
    TrackSlots tmp;
    std::shared_ptr<RenderGraph> graph = buildRenderGraph(src, pool_, tmp);
    const int64_t end = src.contentEnd() + graph->tailFrames;
    MasterSettings ms;
    ms.targetLufs = pr->lufs;
    ms.ceilingDb = master_.ceilingDb;
    ms.tonal = master_.tonal;
    ms.glue = master_.glue;
    const std::string key = pr->key, projectId = project_.id;
    const double bpm = project_.bpm;
    master_.running = true;
    master_.error.clear();
    master_.progress = std::make_shared<std::atomic<double>>(0.0);
    master_.cancel = std::make_shared<std::atomic<bool>>(false);
    auto prog = master_.progress;
    auto cancel = master_.cancel;
    jobs_.submit("Masterizando", [this, graph, end, ms, key, projectId, bpm, prog, cancel](Job& job) -> std::function<void()> {
        ExportProgress ep;
        std::shared_ptr<MasterPlan> plan;
        {
            ProgressMirror mirror([&] {
                if (job.cancel.load()) cancel->store(true);
                if (cancel->load()) ep.cancel.store(true);
                const double f = 0.3 * ep.fraction.load() / 0.8 + 0.7 * prog->load();
                job.progress.store(f);
            });
            auto mix = renderOffline(*graph, 0, end, &ep);
            if (mix && !cancel->load()) {
                plan = std::make_shared<MasterPlan>(planMaster(*mix, ms, bpm, cancel.get(), prog.get()));
            }
        }
        return [this, plan, ms, key, projectId]() {
            master_.running = false;
            if (!hasProject_ || project_.id != projectId) return;
            if (!plan) {
                master_.error = "Cancelado";
                return;
            }
            if (!plan->ok) {
                master_.error = plan->error;
                toast("Mastering: " + plan->error, kYellow, 6);
                return;
            }
            beginEdit("Masterizar");
            removeMasteringFx(project_);
            MasteringInfo info;
            info.active = true;
            info.preset = key;
            info.targetLufs = ms.targetLufs;
            info.ceilingDb = ms.ceilingDb;
            info.tonal = ms.tonal;
            info.glue = ms.glue;
            for (Effect e : plan->chain) {
                if (int(project_.masterInserts.size()) >= kMaxInserts) break;
                e.id = newId();
                info.fxIds.push_back(e.id);
                project_.masterInserts.push_back(e);
            }
            info.lufsBefore = plan->before.lufs;
            info.lufsAfter = plan->lufsAfter;
            info.tpBefore = plan->before.truePeakDb;
            info.tpAfter = plan->truePeakAfter;
            info.maxGrDb = plan->maxGrDb;
            info.notes = plan->notes;
            project_.mastering = info;
            project_.masterVolumeDb = 0.0f;
            endEdit();
            char b[160];
            std::snprintf(b, sizeof b, "Masterizado: %.1f LUFS, %.1f dBTP", plan->lufsAfter, plan->truePeakAfter);
            toast(b, kGreen, 6);
        };
    }, [this](const std::string& why) { master_.running = false, master_.error = why; });
    return true;
}

void drawMastering(App& app) {
    auto& M = app.master_;
    const float s = app.uiScale();
    if (!ui::beginTool("Mastering###mastering", &app.showMaster_, ImVec2(560 * s, 520 * s), ui::Icon::Monitor)) {
        ImGui::End();
        return;
    }
    ImGui::TextColored(ImColor(col(kVioletHi)), "Mastering automatico");
    ImGui::TextWrapped(
        "Prepara la cancion para publicarla: limpia los subgraves, corrige el equilibrio tonal si se aleja mucho de "
        "lo normal, une la mezcla con un compresor suave y la sube hasta la sonoridad del objetivo con un limitador "
        "true peak (picos entre muestras medidos con sobremuestreo 4x). Todo queda al final del master, con deshacer.");
    if (!app.hasProject_) {
        ImGui::TextDisabled("Abre o crea un proyecto.");
        ImGui::End();
        return;
    }
    ImGui::Separator();
    const auto& presets = masterPresets();
    M.preset = std::clamp(M.preset, 0, int(presets.size()) - 1);
    ImGui::SetNextItemWidth(320 * s);
    if (ui::beginCombo("Objetivo", presets[size_t(M.preset)].name)) {
        for (int i = 0; i < int(presets.size()); ++i) {
            char lbl[160];
            std::snprintf(lbl, sizeof lbl, "%s  (%.0f LUFS)", presets[size_t(i)].name, presets[size_t(i)].lufs);
            if (ImGui::Selectable(lbl, i == M.preset)) M.preset = i;
        }
        ImGui::EndCombo();
    }
    ImGui::TextDisabled("%s", presets[size_t(M.preset)].note);
    ImGui::SetNextItemWidth(200 * s);
    ImGui::SliderFloat("Techo true peak", &M.ceilingDb, -3.0f, -0.1f, "%.1f dBTP");
    ImGui::SetItemTooltip("-1 dBTP deja margen para que la conversion a MP3/AAC de las plataformas no sature.");
    ImGui::Checkbox("Correccion tonal suave (como mucho 2 dB)", &M.tonal);
    ImGui::Checkbox("Compresor de pegamento (1,5:1)", &M.glue);

    if (M.running) {
        ImGui::ProgressBar(float(M.progress ? M.progress->load() : 0.0), ImVec2(-1, 0), "Analizando y calculando...");
        if (ImGui::Button("Cancelar") && M.cancel) M.cancel->store(true);
    } else {
        if (primaryButton(app.project_.mastering.active ? "Volver a masterizar" : "Masterizar")) {
            std::string err;
            if (!app.masteringStart(presets[size_t(M.preset)].key, err)) app.toast(err, kYellow, 5);
        }
        ImGui::SetItemTooltip("Se analiza la mezcla entera; tarda unos segundos por minuto de cancion.");
    }
    if (!M.error.empty() && !M.running) ImGui::TextColored(ImColor(col(kYellow)), "%s", M.error.c_str());

    const MasteringInfo& I = app.project_.mastering;
    if (I.active) {
        ImGui::Separator();
        const MasterPreset* pr = findMasterPreset(I.preset);
        ImGui::TextColored(ImColor(col(kGreen)), "Mastering aplicado: %s", pr ? pr->name : I.preset.c_str());
        if (ImGui::BeginTable("##mres", 3, ImGuiTableFlags_SizingFixedFit)) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("Antes");
            ImGui::TableNextColumn();
            ImGui::TextDisabled("Despues");
            auto row = [](const char* name, double a, double b, const char* unit) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(name);
                char t[64];
                ImGui::TableNextColumn();
                std::snprintf(t, sizeof t, "%.1f %s", a, unit);
                for (char& ch : t)
                    if (ch == '.') ch = ',';
                ImGui::TextUnformatted(t);
                ImGui::TableNextColumn();
                std::snprintf(t, sizeof t, "%.1f %s", b, unit);
                for (char& ch : t)
                    if (ch == '.') ch = ',';
                ImGui::TextUnformatted(t);
            };
            row("Sonoridad integrada", I.lufsBefore, I.lufsAfter, "LUFS");
            row("True peak (4x)", I.tpBefore, I.tpAfter, "dBTP");
            ImGui::EndTable();
        }
        for (const std::string& n : I.notes) ImGui::BulletText("%s", n.c_str());
        bool bypass = app.masteringBypassed();
        if (ImGui::Checkbox("Escuchar sin mastering (A/B)", &bypass)) app.masteringSetBypass(bypass);
        ImGui::SetItemTooltip("Sin mastering suena %.1f dB mas bajo: compara el caracter, no el volumen.",
                              I.lufsAfter - I.lufsBefore);
        ImGui::SameLine();
        if (ImGui::Button("Quitar mastering")) app.masteringRemove();
        if (std::fabs(app.project_.masterVolumeDb) > 0.05f)
            ImGui::TextColored(ImColor(col(kYellow)),
                               "El fader del master (%.1f dB) va despues del mastering: el resultado ya no es el medido.",
                               app.project_.masterVolumeDb);
        ImGui::TextDisabled("Si cambias la mezcla, vuelve a masterizar para que la sonoridad siga en el objetivo.");
    }
    ImGui::End();
}

}  // namespace surge
