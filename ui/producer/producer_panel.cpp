// SURGE PRODUCER (fase 10): ventana del asistente de produccion.
//
// La persona escribe lo que quiere ("sube la voz 2 dB y masteriza para Spotify"). El interprete
// local (services/producer) lo convierte en un plan de comandos internos; aqui se muestra y, al
// confirmar, se ejecuta paso a paso con los mismos comandos de la paleta Ctrl+K. Los pasos que
// lanzan un trabajo en segundo plano (mezcla automatica, mastering, exportacion) se esperan antes
// de seguir. Todo el plan es un solo paso de deshacer.
//
// Motores (1.6): las reglas (por defecto, services/producer/producer.cpp) o un modelo de lenguaje que la persona
// tenga en SU ordenador (services/producer/local_llm.h, solo 127.0.0.1). El modelo solo propone llamadas a la lista
// blanca de herramientas (tool_api.h); se validan, se ensenan como plan y siempre se confirman. No usa internet ni
// ningun proveedor externo: no sale nada del ordenador, y nunca audio.

#include <algorithm>
#include <cstdio>
#include <map>

#include "dsp/analysis/loudness.h"
#include "services/export/exporter.h"
#include "services/mastering/mastering.h"
#include "services/producer/local_llm.h"
#include "services/producer/tool_api.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;

ProducerContext App::producerContext() const {
    ProducerContext c;
    c.hasProject = hasProject_;
    c.web = platform::kIsWeb;
    if (!hasProject_) return c;
    c.selectedTrack = selectedTrack_;
    c.bpm = project_.bpm;
    c.masterVolumeDb = project_.masterVolumeDb;
    c.masteringActive = project_.mastering.active;
    c.key = project_.key;
    for (const Bus& b : project_.buses) c.buses.push_back(b.name);
    for (const Track& t : project_.tracks) {
        ProducerTrack pt;
        pt.id = t.id;
        pt.name = t.name;
        pt.role = t.role == TrackRole::Other ? guessRoleFromName(t.name) : t.role;
        pt.instrument = t.isInstrument();
        pt.hasClips = !t.clips.empty();
        pt.mute = t.mute;
        pt.solo = t.solo;
        pt.volumeDb = t.volumeDb;
        pt.pan = t.pan;
        c.tracks.push_back(pt);
    }
    return c;
}

void App::producerSay(const std::string& text, unsigned color, std::vector<std::string> lines) {
    ProducerMsg m;
    m.text = text;
    m.color = color;
    m.lines = std::move(lines);
    producer_.log.push_back(std::move(m));
    if (producer_.log.size() > 200) producer_.log.erase(producer_.log.begin());
    producer_.scrollDown = true;
}

void App::producerAsk(const std::string& request) {
    if (request.empty()) return;
    ProducerMsg u;
    u.user = true;
    u.text = request;
    producer_.log.push_back(u);
    producer_.scrollDown = true;
    if (!producer_.queue.empty()) {
        producerSay("Espera a que termine el plan en marcha.", kYellow);
        return;
    }
    if (producer_.thinking) {
        producerSay("Espera a que conteste el modelo (o cancelalo).", kYellow);
        return;
    }
    if (settings_.producerEngine == 1 && !platform::kIsWeb)
        producerAskModel(request);
    else
        producerAskRules(request);
}

void App::producerAskRules(const std::string& request) {
    producerShowPlan(producerInterpret(request, producerContext()), request, false);
}

void App::producerAskModel(const std::string& request) {
    LocalLlmConfig cfg;
    cfg.url = settings_.llmUrl;
    cfg.model = settings_.llmModel;
    LoopbackUrl u;
    std::string err;
    if (!parseLoopbackUrl(cfg.url, u, err)) {
        producerSay("Modelo local: " + err + ". Lo hago con las reglas:", kYellow);
        producerAskRules(request);
        return;
    }
    // Lo unico que sale hacia el servidor local: instrucciones + estado del proyecto (sin audio) + la frase.
    const ProducerContext ctx = producerContext();
    const std::string system = producerSystemPrompt(ctx);
    cfg.responseSchema = toolResponseSchema(ctx);
    producer_.thinking = true;
    producer_.thinkingSince = ImGui::GetTime();
    producer_.llmCancel = std::make_shared<std::atomic<bool>>(false);
    auto cancel = producer_.llmCancel;
    jobs_.submit("SURGE PRODUCER: modelo local", [this, cfg, system, request, cancel](Job& job) -> std::function<void()> {
        std::string reply, error;
        bool ok;
        {
            ProgressMirror mirror([&] {
                if (job.cancel.load()) cancel->store(true);
            });
            ok = localLlmChat(cfg, system, request, reply, error, cancel.get());
        }
        return [this, ok, reply, error, request, cancel] {
            producer_.thinking = false;
            if (cancel->load()) {
                producerSay("Peticion al modelo cancelada.", kText2);
                return;
            }
            const double secs = ImGui::GetTime() - producer_.thinkingSince;
            if (!ok) {
                producerSay("El modelo local no ha contestado (" + error + "). Lo hago con las reglas:", kYellow);
                producerAskRules(request);
                return;
            }
            char t[64];
            std::snprintf(t, sizeof t, "Modelo local (%.1f s):", secs);
            producerSay(t, kTextOff);
            // Se valida contra el proyecto tal como esta AHORA (pudo cambiar mientras pensaba).
            producerShowPlan(planFromModelText(reply, producerContext()), request, true);
        };
    });
}

void App::producerTestModel() {
    LocalLlmConfig cfg;
    cfg.url = settings_.llmUrl;
    producer_.testing = true;
    producer_.llmStatus = "Probando " + cfg.url + "...";
    producer_.llmStatusColor = kText2;
    jobs_.submit("SURGE PRODUCER: probar modelo local", [this, cfg](Job&) -> std::function<void()> {
        std::vector<std::string> models;
        std::string error;
        const bool ok = localLlmModels(cfg, models, error);
        return [this, ok, models, error] {
            producer_.testing = false;
            if (!ok) {
                producer_.llmStatus = error;
                producer_.llmStatusColor = kRed;
                return;
            }
            producer_.models = models;
            producer_.llmStatus = models.empty() ? std::string("Conectado (el servidor no lista modelos)")
                                                 : "Conectado: " + std::to_string(models.size()) + " modelo(s)";
            producer_.llmStatusColor = kGreen;
            if (settings_.llmModel.empty() && !models.empty()) {
                settings_.llmModel = models[0];
                std::snprintf(producer_.model, sizeof producer_.model, "%s", models[0].c_str());
                std::string e;
                saveSettings(settings_, e);
            }
        };
    });
}

void App::producerShowPlan(const ProducerPlan& plan, const std::string& request, bool fromModel) {
    if (!plan.reply.empty()) producerSay(plan.reply, kText2);
    if (!plan.problems.empty())
        producerSay(plan.steps.empty() ? "No puedo hacerlo:" : (fromModel ? "Pasos rechazados (no se haran):" : "Ojo:"), kYellow,
                    plan.problems);
    if (plan.steps.empty()) {
        producer_.hasPending = false;
        if (fromModel && plan.reply.empty() && plan.problems.empty()) producerSay("El modelo no ha propuesto ninguna accion.", kText2);
        return;
    }
    std::vector<std::string> lines;
    for (size_t i = 0; i < plan.steps.size(); ++i) lines.push_back(std::to_string(i + 1) + ". " + plan.steps[i].text);
    producer_.pending = plan;
    producer_.pendingRequest = request;
    producer_.hasPending = true;
    producer_.pendingFromModel = fromModel;
    if (!producer_.confirm && !fromModel) {
        producerSay("Plan:", kVioletHi, lines);
        producerExecute();
    } else {
        producerSay("Este es el plan. Pulsa Ejecutar para hacerlo (todo se puede deshacer de una vez):", kVioletHi, lines);
    }
}

void App::producerExecute() {
    if (!producer_.hasPending) return;
    producer_.hasPending = false;
    producer_.queue = producer_.pending.steps;
    // Un solo paso de deshacer para todo el plan (salvo si el propio plan deshace o rehace).
    const bool touchesHistory = std::any_of(producer_.queue.begin(), producer_.queue.end(), [](const ProducerStep& s) {
        return s.command.rfind("history.", 0) == 0;
    });
    // Si el plan solo mira (ventanas, reproducir, exportar...), no abre ningun paso de deshacer.
    const bool changes = std::any_of(producer_.queue.begin(), producer_.queue.end(), [](const ProducerStep& s) {
        static const char* readOnly[] = {"view.", "transport.", "render.", "audio.analyze", "project.save", "record.metronome",
                                         "midi.export", "clip.import", "midi.import", "voice.ab", "vocal.analyze"};
        for (const char* r : readOnly)
            if (s.command.rfind(r, 0) == 0) return false;
        return true;
    });
    producer_.grouped = hasProject_ && !touchesHistory && changes;
    if (producer_.grouped) {
        std::string label = "SURGE PRODUCER: " + producer_.pendingRequest;
        if (label.size() > 70) label = label.substr(0, 67) + "...";
        beginEdit(label);
        ++editGroup_;
    }
    producerTick();
}

void App::producerTick() {
    if (producer_.queue.empty() && !producer_.grouped) return;
    // Los pasos que dependen de un trabajo en segundo plano esperan a que termine.
    auto busy = [&] { return producer_.autoRunning || master_.running || export_.running || vocal_.running || vocal_.partsRunning; };
    while (!producer_.queue.empty() && !busy()) {
        const ProducerStep st = producer_.queue.front();
        producer_.queue.erase(producer_.queue.begin());
        std::string result;
        const std::string line = st.arg.empty() ? st.command : st.command + " " + st.arg;
        const bool ok = runCommand(line, result);
        if (!ok) {
            producerSay("Paro en \"" + st.text + "\": " + result, kRed);
            if (!producer_.queue.empty())
                producerSay(std::to_string(producer_.queue.size()) + " paso(s) sin hacer.", kYellow);
            producer_.queue.clear();
            break;
        }
        producerSay(result.empty() ? st.text : result, kGreen);
    }
    if (producer_.queue.empty() && !busy() && producer_.grouped) {
        // Todo hecho (o parado por un error): se cierra el paso de deshacer.
        producer_.grouped = false;
        editGroup_ = std::max(0, editGroup_ - 1);
        endEdit();
        producerSay("Listo. \"Deshacer\" quita todo el plan de una vez (Ctrl+Alt+Z, tambien mientras escribes aqui).", kText2);
    }
}

bool App::producerAutoStart(const std::string& preset, std::string& error) {
    if (!hasProject_) {
        error = "No hay ningun proyecto abierto";
        return false;
    }
    if (producer_.autoRunning) {
        error = "Ya se esta mezclando";
        return false;
    }
    if (preset != "none" && !findMasterPreset(preset)) {
        error = "Objetivo de mastering desconocido: " + preset;
        return false;
    }
    syncPluginStates(*this);
    auto prep = std::make_shared<AutoMixPrep>(prepareAutoMix(project_));
    if (!prep->ok) {
        error = prep->error;
        return false;
    }
    // Una renderizacion por pista (sola, con sus efectos, fader a 0 dB): se miden sus LUFS.
    struct Item {
        std::string id;
        std::shared_ptr<RenderGraph> graph;
        int64_t end;
    };
    auto items = std::make_shared<std::vector<Item>>();
    for (const std::string& id : prep->measure) {
        Project solo = autoMixSoloProject(prep->planned, id);
        TrackSlots tmp;
        std::shared_ptr<RenderGraph> g = buildRenderGraph(solo, pool_, tmp);
        items->push_back({id, g, solo.contentEnd() + g->tailFrames});
    }
    producer_.autoRunning = true;
    producer_.progress = std::make_shared<std::atomic<double>>(0.0);
    producer_.cancel = std::make_shared<std::atomic<bool>>(false);
    auto prog = producer_.progress;
    auto cancel = producer_.cancel;
    const std::string projectId = project_.id;
    jobs_.submit("Mezclando", [this, items, prep, prog, cancel, preset, projectId](Job& job) -> std::function<void()> {
        auto lufs = std::make_shared<std::map<std::string, double>>();
        for (size_t i = 0; i < items->size(); ++i) {
            if (job.cancel.load()) cancel->store(true);
            if (cancel->load()) break;
            ExportProgress ep;
            std::shared_ptr<AudioBuffer> out;
            {
                ProgressMirror mirror([&] {
                    if (job.cancel.load() || cancel->load()) ep.cancel.store(true);
                    const double f = (double(i) + ep.fraction.load()) / double(items->size());
                    prog->store(f);
                    job.progress.store(f);
                });
                out = renderOffline(*(*items)[i].graph, 0, (*items)[i].end, &ep);
            }
            if (out) (*lufs)[(*items)[i].id] = measureLevels(*out).integratedLufs;
        }
        return [this, prep, lufs, cancel, preset, projectId]() {
            producer_.autoRunning = false;
            if (!hasProject_ || project_.id != projectId || cancel->load()) {
                producerSay("Mezcla automatica cancelada.", kYellow);
                producer_.queue.clear();
                return;
            }
            finishAutoMix(*prep, *lufs);
            beginEdit("Mezcla automatica");
            applyAutoMix(project_, prep->planned);
            endEdit();
            producerSay("Mezcla automatica hecha:", kGreen, prep->notes);
            if (preset != "none") {
                std::string err;
                if (masteringStart(preset, err)) {
                    producerSay("Masterizando... el resultado aparece tambien en la ventana Mastering.", kText2);
                    showMaster_ = true;
                } else {
                    producerSay("Mastering: " + err, kRed);
                }
            }
        };
    });
    return true;
}

void drawProducer(App& app) {
    auto& P = app.producer_;
    const float s = app.uiScale();
    ImGui::SetNextWindowSize(ImVec2(560 * s, 560 * s), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("SURGE PRODUCER###producer", &app.showProducer_)) {
        ImGui::End();
        return;
    }
    ImGui::PushFont(fonts().semibold);
    ImGui::TextColored(vec(kYellow), "SURGE PRODUCER");
    ImGui::PopFont();
    ImGui::TextWrapped(
        "Pidelo con palabras. Entiende ordenes de produccion en espanol y las convierte en acciones reales del "
        "programa: te ensena el plan y no hace nada hasta que lo confirmas. Funciona en tu ordenador, sin internet.");
    const bool local = !platform::kIsWeb;
    if (local) {
        if (!P.fieldsLoaded) {
            std::snprintf(P.url, sizeof P.url, "%s", app.settings_.llmUrl.c_str());
            std::snprintf(P.model, sizeof P.model, "%s", app.settings_.llmModel.c_str());
            P.fieldsLoaded = true;
        }
        auto save = [&] {
            std::string e;
            saveSettings(app.settings_, e);
        };
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Motor:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(270 * s);
        static const char* engines[] = {"Reglas (sin modelo de lenguaje)", "Modelo local en este ordenador"};
        int eng = std::clamp(app.settings_.producerEngine, 0, 1);
        if (ImGui::Combo("##engine", &eng, engines, 2)) {
            app.settings_.producerEngine = eng;
            save();
        }
        ImGui::SameLine();
        ImGui::TextDisabled("(?)");
        ImGui::SetItemTooltip(
            "Reglas: interprete propio, al instante y sin nada que instalar.\n"
            "Modelo local: un servidor de modelos que tengas en ESTE ordenador (Ollama, llama.cpp server, LM Studio...)\n"
            "con la API compatible con OpenAI. Solo se conecta a 127.0.0.1 / localhost: nada sale a internet.\n"
            "Se le envia tu frase y el estado del proyecto (nombres de pistas, volumenes, tempo). Nunca audio ni rutas.\n"
            "El modelo solo puede elegir herramientas de una lista cerrada; todo se valida y siempre te pide confirmacion.\n"
            "Si el modelo no contesta, se usan las reglas.\n"
            "Proveedor externo por internet: desactivado (no esta implementado).");
        if (eng == 1) {
            ImGui::SetNextItemWidth(230 * s);
            if (ImGui::InputTextWithHint("##llmurl", "http://127.0.0.1:11434", P.url, sizeof P.url)) {
                app.settings_.llmUrl = P.url;
                P.llmStatus.clear();
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) save();
            ImGui::SetItemTooltip("Direccion del servidor en este ordenador.\nOllama: http://127.0.0.1:11434\n"
                                  "llama.cpp server: http://127.0.0.1:8080\nLM Studio: http://127.0.0.1:1234");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(170 * s);
            if (ImGui::InputTextWithHint("##llmmodel", "modelo", P.model, sizeof P.model)) app.settings_.llmModel = P.model;
            if (ImGui::IsItemDeactivatedAfterEdit()) save();
            ImGui::SetItemTooltip("Nombre del modelo (Ollama lo exige, p. ej. qwen2.5:3b). Pulsa Probar para ver la lista.");
            if (!P.models.empty()) {
                ImGui::SameLine();
                if (ImGui::ArrowButton("##models", ImGuiDir_Down)) ImGui::OpenPopup("##modellist");
                if (ImGui::BeginPopup("##modellist")) {
                    for (const auto& m : P.models)
                        if (ImGui::Selectable(m.c_str(), m == app.settings_.llmModel)) {
                            app.settings_.llmModel = m;
                            std::snprintf(P.model, sizeof P.model, "%s", m.c_str());
                            save();
                        }
                    ImGui::EndPopup();
                }
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(P.testing);
            if (ImGui::Button("Probar")) app.producerTestModel();
            ImGui::EndDisabled();
            if (!P.llmStatus.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, vec(P.llmStatusColor ? P.llmStatusColor : kText2));
                ImGui::TextWrapped("%s", P.llmStatus.c_str());
                ImGui::PopStyleColor();
            }
        }
    }
    ImGui::Separator();

    // Conversacion.
    const float inputH = ImGui::GetFrameHeightWithSpacing() * 2.6f + (P.hasPending ? 34 * s : 0) +
                         ((P.autoRunning || P.thinking) ? ImGui::GetFrameHeightWithSpacing() : 0);
    ImGui::BeginChild("##plog", ImVec2(0, -inputH), ImGuiChildFlags_Borders);
    if (P.log.empty()) {
        ImGui::TextDisabled("Ejemplos:");
        static const char* ex[] = {"produce la cancion", "masteriza para Spotify", "sube la voz 2 dB y ponle reverb",
                                   "crea una pista de voz llamada Coro", "exporta en mp3", "haz una bateria de reggaeton", "que puedes hacer"};
        for (const char* e : ex) {
            ImGui::PushID(e);
            if (ImGui::SmallButton(e)) app.producerAsk(e);
            ImGui::PopID();
        }
    }
    for (const auto& m : P.log) {
        if (m.user) {
            ImGui::Spacing();
            ImGui::PushFont(fonts().semibold);
            ImGui::TextColored(vec(kVioletHi), "Tu:");
            ImGui::PopFont();
            ImGui::SameLine();
            ImGui::TextWrapped("%s", m.text.c_str());
        } else {
            ImGui::PushStyleColor(ImGuiCol_Text, vec(m.color ? m.color : kText));
            ImGui::TextWrapped("%s", m.text.c_str());
            ImGui::PopStyleColor();
            for (const auto& l : m.lines) {
                ImGui::Indent(14 * s);
                ImGui::TextWrapped("%s", l.c_str());
                ImGui::Unindent(14 * s);
            }
        }
    }
    if (P.scrollDown) {
        ImGui::SetScrollHereY(1.0f);
        P.scrollDown = false;
    }
    ImGui::EndChild();

    if (P.hasPending) {
        if (ImGui::Button("Ejecutar", ImVec2(130 * s, 0))) app.producerExecute();
        ImGui::SameLine();
        if (ImGui::Button("Descartar", ImVec2(110 * s, 0))) {
            P.hasPending = false;
            app.producerSay("Plan descartado.", kText2);
        }
        if (P.pendingFromModel) {
            ImGui::SameLine();
            ImGui::TextDisabled("Propuesto por el modelo local: revisalo antes.");
        }
    }
    if (P.thinking) {
        char t[96];
        std::snprintf(t, sizeof t, "Pensando con el modelo local... %.0f s", ImGui::GetTime() - P.thinkingSince);
        ImGui::ProgressBar(float(-ImGui::GetTime()), ImVec2(-110 * s, 0), t);
        ImGui::SameLine();
        if (ImGui::Button("Cancelar##llm", ImVec2(-1, 0)) && P.llmCancel) P.llmCancel->store(true);
    }
    if (P.autoRunning) {
        ImGui::ProgressBar(float(P.progress ? P.progress->load() : 0.0), ImVec2(-110 * s, 0), "Midiendo cada pista...");
        ImGui::SameLine();
        if (ImGui::Button("Cancelar", ImVec2(-1, 0)) && P.cancel) P.cancel->store(true);
    } else if (!P.queue.empty()) {
        ImGui::TextDisabled("Esperando a que termine el paso anterior (%d pendiente/s)...", int(P.queue.size()));
    }

    // Entrada.
    if (P.focusInput) {
        ImGui::SetKeyboardFocusHere();
        P.focusInput = false;
    }
    ImGui::SetNextItemWidth(-100 * s);
    const bool enter = ImGui::InputTextWithHint("##pin", "Escribe que quieres hacer...", P.input, sizeof P.input,
                                                ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if ((ImGui::Button("Enviar", ImVec2(-1, 0)) || enter) && P.input[0]) {
        const std::string req = P.input;
        P.input[0] = 0;
        app.producerAsk(req);
        P.focusInput = true;
    }
    ImGui::Checkbox("Pedir confirmacion antes de ejecutar", &P.confirm);
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    ImGui::SetItemTooltip(
        "Los planes que propone el modelo local se confirman siempre, aunque desmarques esta casilla.\n"
        "Nada sale a internet. Un proveedor externo (con tu propia clave y sin audio) esta desactivado: no implementado.");
    ImGui::End();
}

}  // namespace surge
