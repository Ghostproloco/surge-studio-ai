// Mastering automatico (fase 10): ventana "Mastering".
//
// Renderiza la mezcla sin la cadena de mastering anterior (y con el fader del master a 0 dB),
// calcula el plan en segundo plano (services/mastering) y lo pone al final del master con
// deshacer. Lo que mide el plan es lo que sale al exportar: mismos procesadores.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

#include "dsp/effects/fx_processor.h"
#include "services/export/exporter.h"
#include "services/mastering/mastering.h"
#include "services/producer/language.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/mobile/phone.h"
#include "ui/heavy.h"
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
        error = "No hay ningún proyecto abierto";
        return false;
    }
    if (master_.running) {
        error = "Ya se está masterizando";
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
    heavy::master(*this, "Masterizando", graph, end, ms, bpm, cancel, prog, [this, ms, key, projectId](std::shared_ptr<MasterPlan> plan) {
        master_.running = false;
        const bool tell = std::exchange(master_.tell, false);
        if (!hasProject_ || project_.id != projectId) return;
        if (!plan) {
            master_.error = "Cancelado";
            producerMissed();
            return;
        }
        if (!plan->ok) {
            master_.error = plan->error;
            producerMissed();
            tell ? producerSay("No he podido masterizar. " + plan->error, kYellow) : toast("Mastering: " + plan->error, kYellow, 6);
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
        if (!tell) {
            std::snprintf(b, sizeof b, "Masterizado: %.1f LUFS, %.1f dBTP", plan->lufsAfter, plan->truePeakAfter);
            return toast(b, kGreen, 6);
        }
        std::snprintf(b, sizeof b, ": de %.1f a %.1f LUFS, sin pasar de %.1f dB.", plan->before.lufs, plan->lufsAfter, ms.ceilingDb);
        std::string text = b;
        std::replace(text.begin(), text.end() - 1, '.', ',');
        producerSay("Masterizada para " + lang::presetText(key) + text, kGreen);
        producer_.log.back().options = {{"Ver los detalles", "abre el mastering"}};
    }, [this](const std::string& why) { master_.running = master_.tell = false, master_.error = why, producerMissed(); });
    return true;
}

void drawMastering(App& app) {
    auto& M = app.master_;
    const float s = app.uiScale();
    if (!ui::beginTool("Mastering###mastering", &app.showMaster_, ImVec2(560 * s, 520 * s), ui::Icon::Monitor)) {
        ImGui::End();
        return;
    }
    if (!phone::on()) ImGui::TextColored(ImColor(col(kVioletHi)), "Mastering automático");
    ImGui::TextWrapped(
        "Prepara la canción para publicarla: limpia los subgraves, corrige el equilibrio tonal si se aleja mucho de "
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
    // El nombre va detras del campo: que quede sitio para el, tambien con las letras grandes.
    const auto field = [&](float want, const char* label) { ImGui::SetNextItemWidth(phone::on() ? want : std::clamp(ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(label).x - ImGui::GetStyle().ItemInnerSpacing.x, 60 * s, want)); };
    field(320 * s, "Objetivo");
    if (ui::beginCombo("Objetivo", presets[size_t(M.preset)].name)) {
        for (int i = 0; i < int(presets.size()); ++i) {
            char lbl[160];
            std::snprintf(lbl, sizeof lbl, "%s  (%.0f LUFS)", presets[size_t(i)].name, presets[size_t(i)].lufs);
            if (ImGui::Selectable(lbl, i == M.preset)) M.preset = i;
        }
        ImGui::EndCombo();
    }
    dimText("%s", presets[size_t(M.preset)].note);
    field(200 * s, "Techo true peak");
    ui::sliderFloat("Techo true peak", &M.ceilingDb, -3.0f, -0.1f, "%.1f dBTP");
    ImGui::SetItemTooltip("-1 dBTP deja margen para que la conversión a MP3/AAC de las plataformas no sature.");
    ui::checkbox("Corrección tonal suave (como mucho 2 dB)", &M.tonal);
    ui::checkbox("Compresor de pegamento (1,5:1)", &M.glue);

    if (M.running) {
        ImGui::ProgressBar(float(M.progress ? M.progress->load() : 0.0), ImVec2(-1, 0), "Analizando y calculando...");
        if (ImGui::Button("Cancelar") && M.cancel) M.cancel->store(true);
    } else {
        if (primaryButton(app.project_.mastering.active ? "Volver a masterizar" : "Masterizar", ImVec2(phone::on() ? -1.0f : 0.0f, 0))) {
            std::string err;
            if (!app.masteringStart(presets[size_t(M.preset)].key, err)) app.toast(err, kYellow, 5);
        }
        ImGui::SetItemTooltip("Se analiza la mezcla entera; tarda unos segundos por minuto de canción.");
    }
    const auto wrapped = [](unsigned color, const std::string& text) {
        ImGui::PushStyleColor(ImGuiCol_Text, vec(color));
        ImGui::TextWrapped("%s", text.c_str());
        ImGui::PopStyleColor();
    };
    if (!M.error.empty() && !M.running) wrapped(kYellow, M.error);

    const MasteringInfo& I = app.project_.mastering;
    if (I.active) {
        ImGui::Separator();
        const MasterPreset* pr = findMasterPreset(I.preset);
        wrapped(kGreen, std::string("Mastering aplicado: ") + (pr ? pr->name : I.preset.c_str()));
        ImGui::PushTextWrapPos(-1.0f);  // las columnas se miden por su texto
        if (ImGui::BeginTable("##mres", 3, ImGuiTableFlags_SizingFixedFit)) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("Antes");
            ImGui::TableNextColumn();
            ImGui::TextDisabled("Después");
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
            row("Pico real (4x)", I.tpBefore, I.tpAfter, "dBTP");
            ImGui::EndTable();
        }
        ImGui::PopTextWrapPos();
        for (const std::string& n : I.notes) ImGui::Bullet(), ImGui::TextWrapped("%s", n.c_str());
        bool bypass = app.masteringBypassed();
        if (ui::checkbox("Escuchar sin mastering (A/B)", &bypass)) app.masteringSetBypass(bypass);
        ImGui::SetItemTooltip("Sin mastering suena %.1f dB más bajo: compara el carácter, no el volumen.",
                              I.lufsAfter - I.lufsBefore);
        ui::sameLineIfFits(ui::buttonWidth("Quitar mastering"));
        if (ImGui::Button("Quitar mastering")) app.masteringRemove();
        if (std::fabs(app.project_.masterVolumeDb) > 0.05f)
            wrapped(kYellow, "El fader del master (" + formatDb(app.project_.masterVolumeDb) + " dB) va después del mastering: el resultado ya no es el medido.");
        dimText("Si cambias la mezcla, vuelve a masterizar para que la sonoridad siga en el objetivo.");
    }
    ImGui::End();
}

}  // namespace surge
