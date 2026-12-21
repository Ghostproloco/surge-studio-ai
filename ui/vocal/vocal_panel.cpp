// Voz inteligente (1.2): ventana "Voz inteligente", comandos vocal.* y pasos de SURGE PRODUCER.
//
// Renderiza la pista sola y sin efectos (la toma tal cual) en segundo plano, la analiza
// (services/vocal) y propone una cadena SURGE ajustada a lo medido y al estilo. La cadena se
// comprueba aplicandola al mismo audio con los mismos procesadores que la exportacion, y se pone en
// la pista con deshacer. Nada sale del ordenador.

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "dsp/effects/fx_params.h"
#include "dsp/pitch/pitch.h"
#include "engine/rendering/render_graph.h"
#include "services/export/exporter.h"
#include "services/jobs/job_manager.h"
#include "services/producer/producer.h"
#include "services/util/paths.h"
#include "services/vocal/vocal_analysis.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/theme/theme.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;

namespace {

std::string comma(std::string s) {
    for (char& c : s)
        if (c == '.') c = ',';
    return s;
}

std::string num(const char* f, double v) {
    char b[64];
    std::snprintf(b, sizeof b, f, v);
    return comma(b);
}

std::string clock(double s) {
    char b[32];
    const int m = int(s / 60);
    std::snprintf(b, sizeof b, "%d:%04.1f", m, s - 60.0 * m);
    return comma(b);
}

unsigned severityColor(vocal::Severity s) {
    return s == vocal::Severity::Problem ? kRed : s == vocal::Severity::Warning ? kYellow : kText2;
}

// Inicio de la toma en la linea temporal (muestras): primer clip sin silenciar.
bool trackSpan(const Track& t, int64_t& a, int64_t& b) {
    a = INT64_MAX;
    b = 0;
    for (const Clip& c : t.clips) {
        if (c.muted || c.length <= 0) continue;
        a = std::min(a, c.start);
        b = std::max(b, c.start + c.length);
    }
    return b > a;
}

}  // namespace

bool App::vocalStart(const std::string& trackId, bool withPlan, bool apply, std::string& error) {
    if (!hasProject_) {
        error = "No hay ningun proyecto abierto";
        return false;
    }
    if (vocal_.running) {
        error = "Ya se esta analizando una voz";
        return false;
    }
    const Track* t = project_.findTrack(trackId);
    if (!t) {
        error = "Elige una pista con la voz";
        return false;
    }
    if (t->isInstrument()) {
        error = "'" + t->name + "' es una pista de instrumento: el analisis es para tomas de voz grabadas";
        return false;
    }
    int64_t a = 0, b = 0;
    if (!trackSpan(*t, a, b)) {
        error = "'" + t->name + "' no tiene audio";
        return false;
    }
    syncPluginStates(*this);
    Project solo = vocal::rawSoloProject(project_, trackId);
    TrackSlots tmp;
    std::shared_ptr<RenderGraph> graph = buildRenderGraph(solo, pool_, tmp);
    vocal_.running = true;
    vocal_.error.clear();
    vocal_.trackId = trackId;
    vocal_.applyWhenReady = apply;
    vocal_.progress = std::make_shared<std::atomic<double>>(0.0);
    vocal_.cancel = std::make_shared<std::atomic<bool>>(false);
    auto prog = vocal_.progress;
    auto cancel = vocal_.cancel;
    vocal::ChainOptions opt;
    opt.style = vocal::Style(std::clamp(vocal_.style, 0, int(vocal::Style::Count) - 1));
    opt.autotune = vocal_.autotune;
    opt.gate = vocal_.gate;
    const std::string projectId = project_.id;
    const double bpm = project_.bpm;
    jobs_.submit("Analizando la voz", [this, graph, a, b, withPlan, opt, prog, cancel, projectId, trackId,
                                       bpm](Job& job) -> std::function<void()> {
        ExportProgress ep;
        std::shared_ptr<AudioBuffer> raw;
        auto report = std::make_shared<vocal::Report>();
        std::shared_ptr<vocal::ChainPlan> plan;
        {
            ProgressMirror mirror([&] {
                if (job.cancel.load()) cancel->store(true);
                if (cancel->load()) ep.cancel.store(true);
                const double f = 0.25 * ep.fraction.load() + 0.55 * prog->load();
                job.progress.store(f);
            });
            raw = renderOffline(*graph, a, b, &ep);
            if (raw && !cancel->load()) *report = vocal::analyze(*raw, cancel.get(), prog.get());
            if (withPlan && report->ok && !cancel->load()) {
                plan = std::make_shared<vocal::ChainPlan>(vocal::planChain(*report, opt));
                vocal::simulate(*raw, *report, bpm, *plan, cancel.get());
            }
        }
        return [this, raw, report, plan, cancel, projectId, trackId, a]() {
            vocal_.running = false;
            const bool fromCmd = vocal_.fromCommand;
            vocal_.fromCommand = false;
            if (!hasProject_ || project_.id != projectId || cancel->load() || !raw) {
                vocal_.error = "Cancelado";
                if (fromCmd) producerSay("Analisis de voz cancelado.", kYellow);
                return;
            }
            // Los tiempos del informe pasan a la linea temporal del proyecto.
            const double off = double(a) / double(project_.sampleRate);
            auto shift = [&](std::vector<vocal::TimeRange>& v) {
                for (auto& r : v) {
                    r.start += off;
                    r.end += off;
                }
            };
            shift(report->breathRanges);
            shift(report->plosiveTimes);
            shift(report->clipTimes);
            shift(report->sibilantRanges);
            for (auto& i : report->issues) shift(i.where);
            vocal_.report = report;
            vocal_.raw = raw;
            vocal_.analyzedTrack = trackId;
            vocal_.plan = plan;
            const Track* t = project_.findTrack(trackId);
            const std::string name = t ? t->name : "la pista";
            if (!report->ok) {
                vocal_.error = report->error;
                if (fromCmd) producerSay("No pude analizar '" + name + "': " + report->error, kRed);
                return;
            }
            if (fromCmd) producerSay("Analisis de la voz de '" + name + "':", kGreen, vocal::describe(*report));
            if (vocal_.applyWhenReady) {
                vocal_.applyWhenReady = false;
                std::string err;
                if (!vocalApply(err)) {
                    vocal_.error = err;
                    if (fromCmd) producerSay("No pude poner la cadena: " + err, kRed);
                } else if (fromCmd && vocal_.plan) {
                    std::vector<std::string> lines = vocal_.plan->notes;
                    if (vocal_.plan->simulated)
                        lines.push_back("Comprobado: " + num("%.1f LUFS", report->lufs) + " -> " +
                                        num("%.1f LUFS", vocal_.plan->lufsAfter) + ", dinamica " +
                                        num("%.0f dB", report->dynamicsDb) + " -> " +
                                        num("%.0f dB.", vocal_.plan->dynamicsAfter));
                    producerSay("Cadena puesta en '" + name + "':", kGreen, lines);
                }
            }
        };
    });
    return true;
}

bool App::vocalReplan(std::string& error) {
    if (!vocal_.report || !vocal_.report->ok || !vocal_.raw) {
        error = "Analiza la toma primero";
        return false;
    }
    if (vocal_.running) {
        error = "Espera a que termine el analisis";
        return false;
    }
    vocal::ChainOptions opt;
    opt.style = vocal::Style(std::clamp(vocal_.style, 0, int(vocal::Style::Count) - 1));
    opt.autotune = vocal_.autotune;
    opt.gate = vocal_.gate;
    auto report = vocal_.report;
    auto raw = vocal_.raw;
    auto cancel = vocal_.cancel = std::make_shared<std::atomic<bool>>(false);
    vocal_.progress = std::make_shared<std::atomic<double>>(0.5);
    vocal_.running = true;
    const double bpm = project_.bpm;
    jobs_.submit("Proponiendo la cadena de voz", [this, report, raw, opt, cancel, bpm](Job& job) -> std::function<void()> {
        auto plan = std::make_shared<vocal::ChainPlan>(vocal::planChain(*report, opt));
        job.progress.store(0.3);
        vocal::simulate(*raw, *report, bpm, *plan, cancel.get());
        return [this, plan, cancel]() {
            vocal_.running = false;
            if (!cancel->load()) vocal_.plan = plan;
        };
    });
    return true;
}

bool App::vocalApply(std::string& error) {
    if (!vocal_.plan || !vocal_.plan->ok) {
        error = vocal_.plan ? vocal_.plan->error : "Primero propone una cadena";
        return false;
    }
    Track* t = project_.findTrack(vocal_.analyzedTrack);
    if (!t) {
        error = "La pista analizada ya no existe";
        return false;
    }
    const auto& chain = vocal_.plan->chain;
    std::vector<Effect> kept;
    if (vocal_.replace) {
        for (const Effect& e : t->inserts)
            if (e.type == FxType::Plugin) kept.push_back(e);  // los plugins VST3 no se quitan
    } else {
        kept = t->inserts;
    }
    if (kept.size() + chain.size() > size_t(kMaxInserts)) {
        error = "No caben " + std::to_string(chain.size()) + " efectos mas en '" + t->name + "' (maximo " +
                std::to_string(kMaxInserts) + "). Marca \"Sustituir los efectos de la pista\".";
        return false;
    }
    const vocal::Style st = vocal::Style(std::clamp(vocal_.style, 0, int(vocal::Style::Count) - 1));
    beginEdit(std::string("Cadena de voz ") + vocal::styleName(st));
    t = project_.findTrack(vocal_.analyzedTrack);
    std::vector<Effect> out;
    vocal_.appliedIds.clear();
    for (Effect e : chain) {
        e.id = newId();
        vocal_.appliedIds.push_back(e.id);
        out.push_back(e);
    }
    // La cadena va antes de lo que ya habia (si se conserva): primero se limpia la toma.
    out.insert(out.end(), kept.begin(), kept.end());
    t->inserts = out;
    vocal_.appliedTrack = t->id;
    endEdit();
    toast("Cadena de voz puesta en '" + t->name + "'", kGreen, 4);
    return true;
}

bool App::vocalBypassed() const {
    const Track* t = project_.findTrack(vocal_.appliedTrack);
    if (!t || vocal_.appliedIds.empty()) return false;
    for (const Effect& e : t->inserts)
        if (std::find(vocal_.appliedIds.begin(), vocal_.appliedIds.end(), e.id) != vocal_.appliedIds.end() && e.enabled)
            return false;
    return true;
}

void App::vocalSetBypass(bool bypass) {
    Track* t = project_.findTrack(vocal_.appliedTrack);
    if (!t) return;
    for (Effect& e : t->inserts)
        if (std::find(vocal_.appliedIds.begin(), vocal_.appliedIds.end(), e.id) != vocal_.appliedIds.end())
            e.enabled = !bypass;
    dirty_ = true;
    republish();  // escucha A/B: no entra en el historial
}

void drawVocal(App& app) {
    auto& V = app.vocal_;
    const float s = app.uiScale();
    ImGui::SetNextWindowSize(ImVec2(620 * s, 640 * s), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Voz inteligente###vocal", &app.showVocal_)) {
        ImGui::End();
        return;
    }
    ImGui::TextColored(vec(kPink), "Produccion vocal inteligente");
    ImGui::TextWrapped("Analiza la toma tal cual (sin efectos): nivel, recortes, ruido de fondo, eses, respiraciones, "
                       "golpes de aire, tono y tonalidad. Despues propone una cadena SURGE ajustada a lo medido y al "
                       "estilo, la comprueba sobre tu toma y la pone en la pista con deshacer. Todo se hace en tu "
                       "ordenador.");
    if (!app.hasProject_) {
        ImGui::TextDisabled("Abre o crea un proyecto con una voz grabada.");
        ImGui::End();
        return;
    }
    ImGui::Separator();
    // Pista
    if (V.trackId.empty() || !app.project_.findTrack(V.trackId)) {
        V.trackId.clear();
        if (const Track* sel = app.project_.findTrack(app.selectedTrack_); sel && !sel->isInstrument())
            V.trackId = sel->id;
        else
            for (const Track& t : app.project_.tracks)
                if (isVocalRole(t.role) && !t.isInstrument()) {
                    V.trackId = t.id;
                    break;
                }
    }
    const Track* cur = app.project_.findTrack(V.trackId);
    ImGui::SetNextItemWidth(280 * s);
    if (ImGui::BeginCombo("Pista", cur ? cur->name.c_str() : "(elige la pista de la voz)")) {
        for (const Track& t : app.project_.tracks) {
            if (t.isInstrument()) continue;
            if (ImGui::Selectable(t.name.c_str(), t.id == V.trackId)) V.trackId = t.id;
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (V.running) {
        ImGui::ProgressBar(float(V.progress ? V.progress->load() : 0.0), ImVec2(-1, 0), "Analizando...");
        if (ImGui::Button("Cancelar") && V.cancel) V.cancel->store(true);
    } else if (ImGui::Button("Analizar toma")) {
        std::string err;
        if (!app.vocalStart(V.trackId, true, false, err)) app.toast(err, kYellow, 5);
    }
    if (!V.error.empty() && !V.running) ImGui::TextColored(vec(kYellow), "%s", V.error.c_str());

    const vocal::Report* R = V.report.get();
    const bool fresh = R && R->ok && V.analyzedTrack == V.trackId;
    if (fresh) {
        ImGui::Separator();
        // Resumen en dos columnas.
        if (ImGui::BeginTable("##vres", 4, ImGuiTableFlags_SizingStretchSame)) {
            auto cell = [](const char* k, const std::string& v, unsigned c = 0) {
                ImGui::TableNextColumn();
                ImGui::TextDisabled("%s", k);
                ImGui::TableNextColumn();
                if (c)
                    ImGui::TextColored(vec(c), "%s", v.c_str());
                else
                    ImGui::TextUnformatted(v.c_str());
            };
            cell("Sonoridad", num("%.1f LUFS", R->lufs));
            cell("True peak", num("%.1f dBTP", R->truePeakDb), R->truePeakDb > -1.0 ? kYellow : 0);
            cell("Voz", num("%.0f dBFS", R->activeDb), R->activeDb < -40 ? kYellow : 0);
            cell("Ruido de fondo", num("%.0f dBFS", R->floorDb), R->snrDb < 30 ? kYellow : 0);
            cell("Dinamica", num("%.0f dB", R->dynamicsDb));
            cell("Recortes", std::to_string(R->clipEvents), R->clipEvents ? kRed : kGreen);
            cell("Eses", std::to_string(R->sibilantEvents) + num(" (%.1f kHz)", R->sibFreqHz / 1000.0),
                 R->sibilanceDb > -6 ? kYellow : 0);
            cell("Respiraciones", std::to_string(R->breaths));
            cell("Golpes de aire", std::to_string(R->plosives), R->plosives > 5 ? kYellow : 0);
            if (R->pitchOk) {
                cell("Rango", pitch::noteName(R->lowMidi) + " - " + pitch::noteName(R->highMidi));
                cell("Tonalidad", R->keyOk ? R->keyText : std::string("no clara"));
                cell("Desafinacion", num("%.0f cents", R->meanDetuneCents), R->meanDetuneCents > 25 ? kYellow : 0);
            } else {
                cell("Tono", "sin tono suficiente");
            }
            ImGui::EndTable();
        }
        // Balance tonal
        ImGui::TextDisabled("Balance de las partes cantadas (energia de cada banda respecto al total)");
        for (int b = 0; b < vocal::kBands; ++b) {
            const double db = std::max(-60.0, R->bandDb[b]);
            char lbl[64];
            std::snprintf(lbl, sizeof lbl, "%.0f dB", db);
            ImGui::TextUnformatted(vocal::bandName(b));
            ImGui::SameLine(190 * s);
            ImGui::ProgressBar(float((db + 60.0) / 60.0), ImVec2(260 * s, 0), "");
            ImGui::SameLine();
            ImGui::TextUnformatted(lbl);
        }
        // Problemas con tiempos que llevan el cursor alli.
        if (!R->issues.empty()) {
            ImGui::Separator();
            for (size_t i = 0; i < R->issues.size(); ++i) {
                const auto& is = R->issues[i];
                ImGui::PushID(int(i));
                ImGui::PushStyleColor(ImGuiCol_Text, vec(severityColor(is.severity)));
                ImGui::TextWrapped("%s %s", is.severity == vocal::Severity::Problem ? "PROBLEMA:" :
                                            is.severity == vocal::Severity::Warning ? "AVISO:" : "-",
                                   is.text.c_str());
                ImGui::PopStyleColor();
                ImGui::Indent();
                ImGui::PushStyleColor(ImGuiCol_Text, vec(kTextOff));
                ImGui::TextWrapped("%s", is.suggestion.c_str());
                ImGui::PopStyleColor();
                for (size_t k = 0; k < is.where.size() && k < 8; ++k) {
                    if (k) ImGui::SameLine();
                    ImGui::PushID(int(k));
                    if (ImGui::SmallButton(clock(is.where[k].start).c_str()))
                        app.seek(int64_t(is.where[k].start * app.project_.sampleRate));
                    ImGui::PopID();
                }
                if (!is.where.empty()) ImGui::SetItemTooltip("Lleva el cursor a ese momento");
                ImGui::Unindent();
                ImGui::PopID();
            }
        }
        // Cadena
        ImGui::Separator();
        ImGui::TextColored(vec(kVioletHi), "Cadena propuesta");
        ImGui::SetNextItemWidth(260 * s);
        int st = std::clamp(V.style, 0, int(vocal::Style::Count) - 1);
        bool changed = false;
        if (ImGui::BeginCombo("Estilo", vocal::styleName(vocal::Style(st)))) {
            for (int i = 0; i < int(vocal::Style::Count); ++i)
                if (ImGui::Selectable(vocal::styleName(vocal::Style(i)), i == st)) {
                    V.style = i;
                    if (vocal::Style(i) == vocal::Style::Urban) V.autotune = true;
                    changed = true;
                }
            ImGui::EndCombo();
        }
        changed |= ImGui::Checkbox("Afinacion automatica", &V.autotune);
        ImGui::SameLine();
        changed |= ImGui::Checkbox("Puerta si hay ruido", &V.gate);
        if (changed && !V.running) {
            std::string err;
            if (!app.vocalReplan(err)) app.toast(err, kYellow, 4);
        }
        const vocal::ChainPlan* P = V.plan.get();
        if (P && P->ok) {
            for (size_t i = 0; i < P->chain.size(); ++i)
                ImGui::BulletText("%zu. %s", i + 1, fxInfo(P->chain[i].type).name);
            ImGui::PushStyleColor(ImGuiCol_Text, vec(kTextOff));
            for (const std::string& n : P->notes) ImGui::TextWrapped("%s", n.c_str());
            ImGui::PopStyleColor();
            if (P->simulated) {
                ImGui::TextColored(vec(kGreen), "Comprobado sobre tu toma:");
                ImGui::BulletText("Sonoridad %s -> %s", num("%.1f LUFS", R->lufs).c_str(), num("%.1f LUFS", P->lufsAfter).c_str());
                ImGui::BulletText("Dinamica %s -> %s", num("%.0f dB", R->dynamicsDb).c_str(),
                                  num("%.0f dB", P->dynamicsAfter).c_str());
                if (R->sibilantEvents > 0)
                    ImGui::BulletText("Eses %s -> %s (respecto a la voz)", num("%.1f dB", R->sibilanceDb).c_str(),
                                      num("%.1f dB", P->sibilanceAfter).c_str());
                ImGui::BulletText("True peak %s", num("%.1f dBTP", P->truePeakAfter).c_str());
            }
            ImGui::Checkbox("Sustituir los efectos de la pista (los plugins VST3 se quedan)", &V.replace);
            if (!V.running && ImGui::Button("Poner la cadena en la pista")) {
                std::string err;
                if (!app.vocalApply(err)) app.toast(err, kYellow, 6);
            }
        } else if (P && !P->ok) {
            ImGui::TextColored(vec(kYellow), "%s", P->error.c_str());
        }
        if (!V.appliedIds.empty() && app.project_.findTrack(V.appliedTrack)) {
            bool by = app.vocalBypassed();
            if (ImGui::Checkbox("Escuchar sin la cadena (A/B)", &by)) app.vocalSetBypass(by);
        }
        ImGui::TextDisabled("Son reglas propias sobre medidas reales, no un modelo entrenado: escucha y ajusta.");
    } else if (R && !R->ok && V.analyzedTrack == V.trackId) {
        ImGui::TextColored(vec(kYellow), "%s", R->error.c_str());
    }
    ImGui::End();
}

}  // namespace surge
