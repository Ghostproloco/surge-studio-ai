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
#include "services/export/wav_writer.h"
#include "services/projects/project_io.h"
#include "services/jobs/job_manager.h"
#include "services/producer/producer.h"
#include "services/util/paths.h"
#include "services/vocal/vocal_analysis.h"
#include "ui/app.h"
#include "ui/heavy.h"
#include "ui/components/widgets.h"
#include "ui/mobile/phone.h"
#include "ui/platform/file_dialogs.h"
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

// Lo que hace una cadena, dicho para quien no sabe de efectos.
std::string plainly(const std::vector<Effect>& chain) {
    std::vector<std::string> v;
    bool eq = false;
    for (const Effect& e : chain) {
        const char* t = nullptr;
        switch (e.type) {
            case FxType::Eq: t = eq ? "le doy claridad" : "le quito los graves que sobran", eq = true; break;
            case FxType::Compressor: t = "igualo lo fuerte y lo flojo"; break;
            case FxType::DeEsser: t = "suavizo las eses"; break;
            case FxType::Gate: t = "callo el ruido entre frases"; break;
            case FxType::Saturation: t = "le doy calor"; break;
            case FxType::Tune: t = "la afino"; break;
            case FxType::Reverb: case FxType::Delay: t = "le pongo espacio"; break;
            default: break;
        }
        if (t && std::find(v.begin(), v.end(), t) == v.end()) v.push_back(t);
    }
    std::string s;
    for (size_t i = 0; i < v.size(); ++i) s += (i == 0 ? "" : i + 1 == v.size() ? " y " : ", ") + v[i];
    return s.empty() ? "no necesitaba nada" : s;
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
        error = "No hay ningún proyecto abierto";
        return false;
    }
    if (vocal_.running) {
        error = "Ya se está analizando una voz";
        return false;
    }
    const Track* t = project_.findTrack(trackId);
    if (!t) {
        error = "Elige una pista con la voz";
        return false;
    }
    if (t->isInstrument()) {
        error = "'" + t->name + "' es una pista de instrumento: el análisis es para tomas de voz grabadas";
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
    remote::VoiceAsk ask;
    ask.plan = withPlan, ask.options = opt, ask.bpm = project_.bpm;
    heavy::voice(*this, "Analizando la voz", graph, a, b, nullptr, ask, cancel, prog, [this, cancel, projectId, trackId, a](std::shared_ptr<AudioBuffer> raw, std::shared_ptr<remote::VoiceHeard> heard) {
        vocal_.running = false;
        const bool fromCmd = vocal_.fromCommand;
        vocal_.fromCommand = false;
        if (!hasProject_ || project_.id != projectId || cancel->load() || !raw || !heard) {
            vocal_.error = "Cancelado";
            if (fromCmd) producerSay("Análisis de voz cancelado.", kYellow), producerMissed();
            return;
        }
        const auto report = std::make_shared<vocal::Report>(std::move(heard->report));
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
        vocal_.plan = heard->planned ? std::make_shared<vocal::ChainPlan>(std::move(heard->plan)) : nullptr;
        const Track* t = project_.findTrack(trackId);
        const std::string name = t ? t->name : "la pista";
        if (!report->ok) {
            vocal_.error = report->error;
            if (fromCmd) producerSay("No pude analizar '" + name + "': " + report->error, kRed), producerMissed();
            return;
        }
        if (fromCmd && !vocal_.applyWhenReady) producerSay("Así está «" + name + "»:", kGreen, vocal::describe(*report));
        if (std::string e; std::exchange(vocal_.replan, false) && !vocal_.applyWhenReady) vocalReplan(e);   // se han cambiado las opciones mientras tanto
        if (!std::exchange(vocal_.applyWhenReady, false)) return;
        std::string err;
        if (!vocalApply(err)) {
            vocal_.error = err;
            if (fromCmd) producerSay("No pude poner la cadena: " + err, kRed), producerMissed();
        } else if (fromCmd && vocal_.plan) {
            producerSay("A «" + name + "»: " + plainly(vocal_.plan->chain) + ". Todo a su medida.", kGreen);
            producer_.log.back().options = {{"Ver los detalles", "abre voz inteligente"}};
        }
    }, [this](const std::string& why) { vocal_.running = false, vocal_.error = why, producerMissed(); });
    return true;
}

bool App::vocalPartsStart(const std::string& trackId, const std::vector<vocal::PartKind>& kinds, std::string& error) {
    if (!hasProject_) {
        error = "No hay ningún proyecto abierto";
        return false;
    }
    if (vocal_.partsRunning) {
        error = "Ya se están creando voces";
        return false;
    }
    if (kinds.empty()) {
        error = "Elige al menos un doble o una armonía";
        return false;
    }
    const Track* t = project_.findTrack(trackId);
    if (!t) {
        error = "Elige una pista con la voz";
        return false;
    }
    if (t->isInstrument()) {
        error = "'" + t->name + "' es una pista de instrumento: los dobles y armonías son para tomas de voz";
        return false;
    }
    int64_t a = 0, b = 0;
    if (!trackSpan(*t, a, b)) {
        error = "'" + t->name + "' no tiene audio";
        return false;
    }
    // Clips mono: el render al centro lleva la ley de panorama, que se deshace al consolidar.
    bool monoSource = true;
    for (const Clip& c : t->clips) {
        auto m = pool_.get(c.mediaId);
        if (!c.muted && m && m->buffer && m->buffer->numChannels() > 1) monoSource = false;
    }
    // Carpeta de los audios creados (como las grabaciones).
    fs::path dir;
    if (!projectDir().empty())
        dir = pathFromUtf8(projectDir()) / "Audio" / "Voces";
    else
        dir = (settings_.projectsDir.empty() ? defaultDocumentsDirectory() : pathFromUtf8(settings_.projectsDir)) /
              "Grabaciones";
    syncPluginStates(*this);
    Project solo = vocal::rawSoloProject(project_, trackId);
    TrackSlots tmp;
    std::shared_ptr<RenderGraph> graph = buildRenderGraph(solo, pool_, tmp);
    vocal::PartOptions opt;
    if (vocal_.partsKey >= 0) {
        opt.keyKnown = true;
        opt.key = std::clamp(vocal_.partsKey, 0, 11);
        opt.scale = vocal_.partsMinor ? pitch::Scale::Minor : pitch::Scale::Major;
    }
    vocal_.partsRunning = true;
    vocal_.partsError.clear();
    vocal_.partsNotes.clear();
    vocal_.partsProgress = std::make_shared<std::atomic<double>>(0.0);
    vocal_.partsCancel = std::make_shared<std::atomic<bool>>(false);
    auto prog = vocal_.partsProgress;
    auto cancel = vocal_.partsCancel;
    const std::string projectId = project_.id, baseName = sanitizeFileName(t->name.empty() ? "Voz" : t->name),
                      stamp = timestampForFilename();
    const auto paths = std::make_shared<std::vector<std::string>>();
    const auto save = [=](vocal::PartsResult& res) {
        std::error_code ec;
        fs::create_directories(dir, ec);
        for (auto& p : res.parts) {
            const fs::path f = dir / pathFromUtf8(sanitizeFileName(baseName + " - " + vocal::partName(p.kind) + "_" + stamp) + ".wav");
            std::string err;
            if (!writeWav(f, *p.audio, WavWriteOptions{WavFormat::Float32, false}, err)) {
                res.ok = false;
                res.error = "No se pudo guardar " + pathToUtf8(f) + ": " + err;
                return;
            }
            paths->push_back(pathToUtf8(f));
        }
    };
    heavy::parts(*this, "Creando dobles y armonías", graph, a, b, monoSource, kinds, opt, cancel, prog, save, [this, paths, cancel, projectId, trackId, a](std::shared_ptr<vocal::PartsResult> res) {
        vocal_.partsRunning = false;
        const bool fromCmd = vocal_.partsFromCommand;
        vocal_.partsFromCommand = false;
        auto fail = [&](const std::string& e) {
            vocal_.partsError = e;
            if (fromCmd) producerSay("No pude crear las voces: " + e, kRed), producerMissed();
        };
        if (!hasProject_ || project_.id != projectId || cancel->load()) return fail("Cancelado");
        if (!res->ok) return fail(res->error.empty() ? "Cancelado" : res->error);
        const Track* src = project_.findTrack(trackId);
        if (!src) return fail("La pista de la voz ya no existe");
        const std::string srcName = src->name;
        beginEdit("Dobles y armonías");
        // Debajo de la voz y de las voces que ya se hayan creado de ella.
        std::string after = trackId;
        for (size_t i = 0; i + 1 < project_.tracks.size(); ++i)
            if (project_.tracks[i].id == after && project_.tracks[i + 1].name.rfind(srcName + " - ", 0) == 0) after = project_.tracks[i + 1].id;
        vocal_.partsTracks.clear();
        for (size_t i = 0; i < res->parts.size() && i < paths->size(); ++i) {
            const auto& p = res->parts[i];
            auto m = std::make_shared<MediaItem>();
            m->id = newId();
            m->path = (*paths)[i];
            m->name = pathToUtf8(pathFromUtf8(m->path).filename());
            m->info.ok = true;
            m->info.sampleRate = p.audio->sampleRate;
            m->info.channels = 1;
            m->info.frames = p.audio->frames;
            m->info.format = "wav";
            m->buffer = p.audio;
            m->peaks = std::make_shared<PeakCache>(m->buffer);
            pool_.add(m);
            auto pl = edit::addVocalPart(project_, trackId, after, *m, a, srcName + " - " + vocal::partName(p.kind), p.role, p.volumeDb, p.pan);
            if (pl.trackId.empty()) continue;
            after = pl.trackId;
            vocal_.partsTracks.push_back(pl.trackId);
        }
        endEdit();
        platform::persistStorage();
        vocal_.partsNotes.clear();
        for (auto& p : res->parts) vocal_.partsNotes.push_back(p.note);
        if (!res->keyText.empty()) vocal_.partsNotes.push_back("Tonalidad usada: " + res->keyText + ".");
        const size_t nNew = vocal_.partsTracks.size();
        const std::string msg = (nNew == 1 ? std::string("1 voz nueva") : std::to_string(nNew) + " voces nuevas") + " debajo de '" + srcName + "'";
        toast(msg, kGreen, 6);
        if (fromCmd) producerSay(msg + ":", kGreen, vocal_.partsNotes);
    }, [this](const std::string& why) { vocal_.partsRunning = false, vocal_.partsError = why, producerMissed(); });
    return true;
}

bool App::vocalReplan(std::string& error) {
    if (!vocal_.report || !vocal_.report->ok || !vocal_.raw) {
        error = "Analiza la toma primero";
        return false;
    }
    if (vocal_.running) {
        error = "Espera a que termine el análisis";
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
    vocal_.running = vocal_.replanning = true;
    remote::VoiceAsk ask;
    ask.plan = true, ask.options = opt, ask.bpm = project_.bpm, ask.known = report;
    heavy::voice(*this, "Proponiendo la cadena de voz", nullptr, 0, 0, raw, ask, cancel, vocal_.progress, [this, cancel](std::shared_ptr<AudioBuffer>, std::shared_ptr<remote::VoiceHeard> heard) {
        vocal_.running = false;
        if (!cancel->load() && heard && heard->planned) vocal_.plan = std::make_shared<vocal::ChainPlan>(std::move(heard->plan));
        vocal_.replanning = false;
        if (std::string e; std::exchange(vocal_.replan, false)) vocalReplan(e);   // se han cambiado las opciones mientras tanto
    }, [this](const std::string& why) { vocal_.running = vocal_.replanning = vocal_.replan = false, vocal_.error = why; });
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
        error = "No caben " + std::to_string(chain.size()) + " efectos más en '" + t->name + "' (máximo " +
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
    if (!ui::beginTool("Voz inteligente###vocal", &app.showVocal_, ImVec2(620 * s, 640 * s), ui::Icon::Mic)) {
        ImGui::End();
        return;
    }
    if (!phone::on()) ImGui::TextColored(vec(kPink), "Producción vocal inteligente");
    if (phone::on()) ImGui::TextWrapped("Analiza la toma tal cual, sin efectos, y propone una cadena ajustada a ella y al estilo. La pones en la pista con un toque, y se deshace con otro.");
    else ImGui::TextWrapped("Analiza la toma tal cual (sin efectos): nivel, recortes, ruido de fondo, eses, respiraciones, "
                       "golpes de aire, tono y tonalidad. Después propone una cadena SURGE ajustada a lo medido y al "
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
    if (ui::beginCombo("Pista", cur ? cur->name.c_str() : "(elige la pista de la voz)")) {
        for (const Track& t : app.project_.tracks) {
            if (t.isInstrument()) continue;
            if (ImGui::Selectable(t.name.c_str(), t.id == V.trackId)) V.trackId = t.id;
        }
        ImGui::EndCombo();
    }
    sameLineIfFits(buttonWidth("Analizar toma") + 20 * s);
    if (V.running) {
        ImGui::ProgressBar(float(V.progress ? V.progress->load() : 0.0), ImVec2(-1, 0), "Analizando...");
        if (ImGui::Button("Cancelar") && V.cancel) V.cancel->store(true);
    } else if (ui::primaryButton("Analizar toma")) {
        std::string err;
        if (!app.vocalStart(V.trackId, true, false, err)) app.toast(err, kYellow, 5);
    }
    if (!V.error.empty() && !V.running) ImGui::TextColored(vec(kYellow), "%s", V.error.c_str());

    const vocal::Report* R = V.report.get();
    const bool fresh = R && R->ok && V.analyzedTrack == V.trackId;
    if (fresh) {
        ImGui::Separator();
        // Resumen en dos columnas.
        if (ImGui::BeginTable("##vres", phone::on() && !phone::state().at.land ? 2 : 4, ImGuiTableFlags_SizingStretchSame)) {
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
            cell("Pico real", num("%.1f dBTP", R->truePeakDb), R->truePeakDb > -1.0 ? kYellow : 0);
            cell("Voz", num("%.0f dBFS", R->activeDb), R->activeDb < -40 ? kYellow : 0);
            cell("Ruido de fondo", num("%.0f dBFS", R->floorDb), R->snrDb < 30 ? kYellow : 0);
            cell("Dinámica", num("%.0f dB", R->dynamicsDb));
            cell("Recortes", std::to_string(R->clipEvents), R->clipEvents ? kRed : kGreen);
            cell("Eses", std::to_string(R->sibilantEvents) + num(" (%.1f kHz)", R->sibFreqHz / 1000.0),
                 R->sibilanceDb > -6 ? kYellow : 0);
            cell("Respiraciones", std::to_string(R->breaths));
            cell("Golpes de aire", std::to_string(R->plosives), R->plosives > 5 ? kYellow : 0);
            if (R->pitchOk) {
                cell("Rango", pitch::noteName(R->lowMidi) + " - " + pitch::noteName(R->highMidi));
                cell("Tonalidad", R->keyOk ? R->keyText : std::string("no clara"));
                cell("Desafinación", num("%.0f cents", R->meanDetuneCents), R->meanDetuneCents > 25 ? kYellow : 0);
            } else {
                cell("Tono", "sin tono suficiente");
            }
            ImGui::EndTable();
        }
        // Balance tonal
        dimText("Balance de las partes cantadas (energía de cada banda respecto al total)");
        for (int b = 0; b < vocal::kBands; ++b) {
            const double db = std::max(-60.0, R->bandDb[b]);
            char lbl[64];
            std::snprintf(lbl, sizeof lbl, "%.0f dB", db);
            ImGui::TextUnformatted(vocal::bandName(b));
            ImGui::SameLine((phone::on() ? 150 : 190) * s);
            ImGui::ProgressBar(float((db + 60.0) / 60.0), ImVec2(phone::on() ? -62 * s : 260 * s, phone::touch() ? 18 * s : 0), "");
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
                    if (k) sameLineIfFits(buttonWidth("00:00"));
                    ImGui::PushID(int(k));
                    if (ui::smallButton(clock(is.where[k].start).c_str()))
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
        if (ui::beginCombo("Estilo", vocal::styleName(vocal::Style(st)))) {
            for (int i = 0; i < int(vocal::Style::Count); ++i)
                if (ImGui::Selectable(vocal::styleName(vocal::Style(i)), i == st)) {
                    V.style = i;
                    if (vocal::Style(i) == vocal::Style::Urban) V.autotune = true;
                    changed = true;
                }
            ImGui::EndCombo();
        }
        changed |= ui::checkbox("Afinación automática", &V.autotune);
        sameLineIfFits(markWidth("Puerta si hay ruido"));
        changed |= ui::checkbox("Puerta si hay ruido", &V.gate);
        if (changed && V.running) {
            V.replan = true;
            if (V.replanning && V.cancel) V.cancel->store(true);
        } else if (changed) {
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
                ImGui::BulletText("Dinámica %s -> %s", num("%.0f dB", R->dynamicsDb).c_str(),
                                  num("%.0f dB", P->dynamicsAfter).c_str());
                if (R->sibilantEvents > 0)
                    ImGui::BulletText("Eses %s -> %s (respecto a la voz)", num("%.1f dB", R->sibilanceDb).c_str(),
                                      num("%.1f dB", P->sibilanceAfter).c_str());
                ImGui::BulletText("Pico real %s", num("%.1f dBTP", P->truePeakAfter).c_str());
            }
            ui::checkbox("Sustituir los efectos de la pista (los plugins VST3 se quedan)", &V.replace);
            if (!V.running && ImGui::Button("Poner la cadena en la pista")) {
                std::string err;
                if (!app.vocalApply(err)) app.toast(err, kYellow, 6);
            }
        } else if (P && !P->ok) {
            ImGui::TextColored(vec(kYellow), "%s", P->error.c_str());
        }
        if (!V.appliedIds.empty() && app.project_.findTrack(V.appliedTrack)) {
            bool by = app.vocalBypassed();
            if (ui::checkbox("Escuchar sin la cadena (A/B)", &by)) app.vocalSetBypass(by);
        }
        dimText("Son reglas propias sobre medidas reales, no un modelo entrenado: escucha y ajusta.");
    } else if (R && !R->ok && V.analyzedTrack == V.trackId) {
        ImGui::TextColored(vec(kYellow), "%s", R->error.c_str());
    }
    // ---- Dobles y armonias ----
    if (cur) {
        ImGui::Separator();
        ImGui::TextColored(vec(kVioletHi), "Dobles y armonías");
        ImGui::TextWrapped("Crea voces nuevas a partir de esta toma, cada una en su pista debajo (mismos efectos, "
                           "volumen más bajo y abiertas a los lados). Se pueden deshacer.");
        for (int i = 0; i < int(vocal::PartKind::Count); ++i) {
            const int cols = phone::on() && !phone::state().at.land ? 2 : 3;
            if (i % cols) ImGui::SameLine(float(i % cols) * (cols == 2 ? 184.0f : 200.0f) * s);
            ui::checkbox(vocal::partName(vocal::PartKind(i)), &V.partOn[i]);
        }
        // Tonalidad de las armonias: la detectada o una elegida.
        std::string keyLbl = "Detectar en la toma";
        if (V.partsKey >= 0) keyLbl = pitch::keyName(V.partsKey, V.partsMinor ? pitch::Scale::Minor : pitch::Scale::Major);
        else if (fresh && R->keyOk) keyLbl = "Detectar (" + R->keyText + ")";
        ImGui::SetNextItemWidth(260 * s);
        if (ui::beginCombo("Tonalidad de las armonías", keyLbl.c_str())) {
            if (ImGui::Selectable("Detectar en la toma", V.partsKey < 0)) V.partsKey = -1;
            for (int minor = 0; minor < 2; ++minor)
                for (int k = 0; k < 12; ++k) {
                    const std::string n = pitch::keyName(k, minor ? pitch::Scale::Minor : pitch::Scale::Major);
                    if (ImGui::Selectable(n.c_str(), V.partsKey == k && V.partsMinor == minor)) {
                        V.partsKey = k;
                        V.partsMinor = minor;
                    }
                }
            ImGui::EndCombo();
        }
        if (V.partsRunning) {
            ImGui::ProgressBar(float(V.partsProgress ? V.partsProgress->load() : 0.0), ImVec2(260 * s, 0),
                               "Creando voces...");
            ImGui::SameLine();
            if (ImGui::Button("Cancelar##parts") && V.partsCancel) V.partsCancel->store(true);
        } else if (ui::primaryButton("Crear las voces")) {
            std::vector<vocal::PartKind> kinds;
            for (int i = 0; i < int(vocal::PartKind::Count); ++i)
                if (V.partOn[i]) kinds.push_back(vocal::PartKind(i));
            std::string err;
            if (!app.vocalPartsStart(V.trackId, kinds, err)) app.toast(err, kYellow, 5);
        }
        if (!V.partsError.empty() && !V.partsRunning) ImGui::TextColored(vec(kYellow), "%s", V.partsError.c_str());
        if (!V.partsNotes.empty() && !V.partsRunning) {
            ImGui::PushStyleColor(ImGuiCol_Text, vec(kTextOff));
            for (const std::string& n : V.partsNotes) ImGui::TextWrapped("%s", n.c_str());
            ImGui::PopStyleColor();
        }
        dimText("Los dobles imitan un segundo intento (retardo que cambia); no son otra persona cantando.");
    }
    ImGui::End();
}

}  // namespace surge
