// Voice Lab (v0.6): entrenamiento local de modelos de voz.
//
// Flujo: crear entrenamiento (nombre, frecuencia y declaracion de permiso)
// -> anadir audio (clips del proyecto o archivos; se copian a fuentes/ en
// WAV, los originales no se tocan) -> preparar dataset (limpieza, cortes,
// informe de minutos utiles) -> entrenar con progreso real, pausa y
// reanudacion -> exportar .surgevoice a "Modelos de voz".
// Todo corre en este equipo; nada se envia a ningun servidor.
#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <system_error>
#include <thread>

#include "engine/audio/media_decoder.h"
#include "json.hpp"
#include "services/export/wav_writer.h"
#include "services/projects/project_io.h"
#include "services/settings/settings.h"
#include "services/util/paths.h"
#include "services/util/sysinfo.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"
#include "ui/voice_lab/voice_ui.h"
#include "surge_version.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;
using json = nlohmann::json;

static const char* kRates[] = {"40k", "48k", "32k"};

static fs::path trainRoot() { return trainingsDirectory(); }

static voice::ProcessRunner trainRunner() {
    return [](const std::vector<std::string>& args, const std::function<void(const std::string&)>& onLine,
              const std::atomic<bool>* cancel, int& exitCode, int timeoutMs) {
        return platform::runProcessStreaming(args, onLine, cancel, exitCode, timeoutMs);
    };
}

static void loadParams(App& app) {
    auto& vt = app.vt_;
    const json pr = vt.cur.meta.value("params", json::object());
    vt.params.epochs = pr.value("epochs", 100);
    vt.params.batchSize = pr.value("batch_size", 4);
    vt.params.saveEvery = pr.value("save_every", 5);
    vt.params.natural = pr.value("natural", true);
    vt.params.automatic = pr.value("automatic", true);
}

static void saveMeta(App& app) {
    std::string err;
    if (!voice::saveTraining(app.vt_.cur, err)) app.toast("No se pudo guardar el entrenamiento: " + err, kRed, 8);
}

void App::voiceTrainRefresh() {
    vt_.list = voice::listTrainings(std::vector<fs::path>{trainRoot(), voice::trainingsRoot(defaultDocumentsDirectory())});  // hasta la 1.13 iban a Documentos
    vt_.listed = true;
    if (vt_.hasCur) return;
    for (const auto& t : vt_.list)
        if (!voice::isGuided(t)) return voiceTrainSelect(pathToUtf8(t.dir));
}

void App::voiceTrainSelect(const std::string& dirUtf8) {
    if (!vt_.busy.empty()) return;
    voice::Training t;
    std::string err;
    if (!voice::loadTraining(pathFromUtf8(dirUtf8), t, err)) {
        toast("No se pudo abrir el entrenamiento: " + err, kRed, 8);
        return;
    }
    vt_.cur = std::move(t);
    vt_.hasCur = true;
    vt_.lastError.clear();
    vt_.prog.reset();
    loadParams(*this);
}

void App::voiceTrainCreate() {
    if (vt_.newConsent < 0 || !vt_.newConfirm) return;
    json consent = {{"own_voice", vt_.newConsent == 0},
                    {"authorized", vt_.newConsent == 1},
                    {"statement", vt_.newConsent == 0
                                      ? "Declaro que la voz del dataset es la mía."
                                      : "Declaro que tengo autorización expresa de la persona dueña de la voz."},
                    {"confirmed_at", timestampIso()}};
    voice::Training t;
    std::string err;
    if (!voice::createTraining(trainRoot(), vt_.newName, vt_.newCreator, kRates[std::clamp(vt_.newRate, 0, 2)], consent, t,
                               err)) {
        toast("No se pudo crear el entrenamiento: " + err, kRed, 8);
        return;
    }
    vt_.newForm = false;
    vt_.newConfirm = false;
    vt_.newConsent = -1;
    vt_.listed = false;
    voiceTrainSelect(pathToUtf8(t.dir));
    toast("Entrenamiento creado. Añade el audio de la voz (clips del proyecto o archivos).", kGreen, 7);
}

// Fuente pendiente de copiar a fuentes/.
struct TrainSource {
    std::string label;
    fs::path file;                 // archivo a decodificar ("" si es un clip)
    std::shared_ptr<const AudioBuffer> buffer;  // audio del clip
    int64_t offset = 0, length = 0;
    int rate = 0;
};

// El trabajo se ha roto a medias: la ventana vuelve a estar libre y dice por que.
static void broken(App& app, const std::string& why) {
    app.vt_.busy.clear();
    app.vt_.prog.reset();
    app.vt_.lastError = why;
}

static void startAddSources(App& app, std::vector<TrainSource> sources) {
    auto& vt = app.vt_;
    if (sources.empty() || !vt.busy.empty() || !vt.hasCur) return;
    vt.busy = "sources";
    vt.lastError.clear();
    vt.prog = std::make_shared<App::VoiceTrainProgress>();
    auto prog = vt.prog;
    const voice::Training t = vt.cur;
    app.jobs_.submit("Añadiendo audio al entrenamiento", [&app, prog, t, sources](Job& job) -> std::function<void()> {
        json added = json::array();
        std::vector<std::string> errors;
        std::error_code ec;
        fs::create_directories(voice::sourcesDir(t), ec);
        for (size_t i = 0; i < sources.size() && !job.cancel.load(); ++i) {
            const TrainSource& s = sources[i];
            {
                std::lock_guard<std::mutex> lk(prog->m);
                prog->stage = "Copiando " + s.label;
                prog->frac = double(i) / double(sources.size());
            }
            job.progress.store(double(i) / double(sources.size()));
            std::string err;
            AudioBuffer region;
            std::shared_ptr<AudioBuffer> decoded;
            const AudioBuffer* src = nullptr;
            if (!s.file.empty()) {
                decoded = decodeMedia(s.file, 0, err);
                if (!decoded) {
                    errors.push_back(s.label + ": " + err);
                    continue;
                }
                src = decoded.get();
            } else {
                const int64_t len = std::min<int64_t>(s.length, s.buffer->frames - s.offset);
                if (len <= 0) continue;
                region.allocate(int(s.buffer->channels.size()), len, s.rate);
                for (size_t c = 0; c < s.buffer->channels.size(); ++c)
                    std::copy(s.buffer->channels[c].begin() + s.offset, s.buffer->channels[c].begin() + s.offset + len,
                              region.channels[c].begin());
                src = &region;
            }
            const fs::path out = voice::sourceTarget(t, s.label);
            WavWriteOptions wo;
            wo.format = WavFormat::Float32;
            if (!writeWav(out, *src, wo, err)) {
                errors.push_back(s.label + ": " + err);
                continue;
            }
            added.push_back({{"file", pathToUtf8(out.filename())},
                             {"label", s.label},
                             {"from", s.file.empty() ? "clip" : "file"},
                             {"seconds", double(src->frames) / std::max(1, src->sampleRate)}});
        }
        job.progress.store(1.0);
        const bool cancelled = job.cancel.load();
        return [&app, added, errors, cancelled]() {
            auto& vt = app.vt_;
            vt.busy.clear();
            vt.prog.reset();
            if (!vt.hasCur) return;
            json& src = vt.cur.meta["sources"];
            if (!src.is_array()) src = json::array();
            for (auto& a : added) src.push_back(a);
            if (!added.empty() && vt.cur.meta.value("report", json()).is_object()) vt.cur.meta["dataset_stale"] = true;
            saveMeta(app);
            if (!errors.empty()) {
                vt.lastError = "No se pudieron añadir " + std::to_string(errors.size()) + " archivos. " + errors.front();
                app.toast(vt.lastError, kYellow, 10);
            } else if (!cancelled) {
                app.toast(added.size() == 1 ? std::string("1 audio añadido al entrenamiento")
                                            : std::to_string(added.size()) + " audios añadidos al entrenamiento",
                          kGreen, 5);
            }
        };
    }, [&app](const std::string& why) { broken(app, why); });
}

void App::voiceTrainAddClips(bool wholeTrack) {
    std::vector<TrainSource> list;
    auto addClip = [&](const Clip& c) {
        auto item = pool_.get(c.mediaId);
        if (!item || !item->buffer || c.length <= 0) return;
        TrainSource s;
        s.label = c.name.empty() ? "clip" : c.name;
        s.buffer = item->buffer;
        s.offset = c.offset;
        s.length = c.length;
        s.rate = project_.sampleRate;
        list.push_back(std::move(s));
    };
    if (wholeTrack) {
        const Track* tr = project_.findTrack(selectedTrack_);
        if (!tr) {
            toast("Selecciona una pista de voz en la Playlist", kYellow, 5);
            return;
        }
        for (auto& c : tr->clips)
            if (!c.muted) addClip(c);
    } else if (const Clip* c = project_.findClip(selectedClip_)) {
        addClip(*c);
    }
    if (list.empty()) {
        toast(wholeTrack ? "Esa pista no tiene clips con audio cargado" : "Selecciona un clip con audio en la Playlist",
              kYellow, 5);
        return;
    }
    startAddSources(*this, std::move(list));
}

void App::voiceTrainAddFiles(const std::vector<std::string>& files) {
    std::vector<TrainSource> list;
    for (auto& f : files) {
        const fs::path p = pathFromUtf8(f);
        std::error_code ec;
        if (fs::is_directory(p, ec)) {
            for (auto it = fs::recursive_directory_iterator(p, fs::directory_options::skip_permission_denied, ec);
                 it != fs::recursive_directory_iterator() && list.size() < 2000; it.increment(ec)) {
                if (ec) break;
                if (it->is_regular_file(ec) && isSupportedAudioExtension(it->path())) {
                    TrainSource s;
                    s.label = pathToUtf8(it->path().filename());
                    s.file = it->path();
                    list.push_back(std::move(s));
                }
            }
        } else if (isSupportedAudioExtension(p)) {
            TrainSource s;
            s.label = pathToUtf8(p.filename());
            s.file = p;
            list.push_back(std::move(s));
        }
    }
    if (list.empty()) {
        toast("No se encontró audio compatible (WAV, FLAC, MP3, OGG...)", kYellow, 6);
        return;
    }
    std::sort(list.begin(), list.end(), [](const TrainSource& a, const TrainSource& b) { return a.file < b.file; });
    startAddSources(*this, std::move(list));
}

void App::voiceTrainRemoveSource(const std::string& pathUtf8) {
    if (!vt_.busy.empty() || !vt_.hasCur) return;
    const fs::path p = pathFromUtf8(pathUtf8);
    // Solo copias dentro de fuentes/ de este entrenamiento.
    if (p.parent_path() != voice::sourcesDir(vt_.cur)) return;
    std::error_code ec;
    fs::remove(p, ec);
    if (ec) {
        toast("No se pudo quitar: " + ec.message(), kRed, 6);
        return;
    }
    json& src = vt_.cur.meta["sources"];
    if (src.is_array()) {
        const std::string name = pathToUtf8(p.filename());
        json keep = json::array();
        for (auto& s : src)
            if (s.value("file", std::string()) != name) keep.push_back(s);
        src = keep;
    }
    if (vt_.cur.meta.value("report", json()).is_object()) vt_.cur.meta["dataset_stale"] = true;
    saveMeta(*this);
}

void App::voiceTrainDataset() {
    voiceEnsurePaths();
    if (!vt_.busy.empty() || va_.run != VoiceAuto::Run::None || !vt_.hasCur || vl_.converting || vl_.installing) return;
    if (voice::listSources(vt_.cur).empty()) {
        toast("Añade primero audio de la voz", kYellow, 5);
        return;
    }
    vt_.busy = "dataset";
    vt_.lastError.clear();
    vt_.prog = std::make_shared<VoiceTrainProgress>();
    vt_.cancel = std::make_shared<std::atomic<bool>>(false);
    auto prog = vt_.prog;
    auto cancel = vt_.cancel;
    const voice::Paths paths = vl_.paths;
    const voice::Training t = vt_.cur;
    json dreq = voice::makeDatasetRequest(paths, t);
    voice::applyCompute(dreq, voiceCompute(), false);
    jobs_.submit("Preparando el dataset de voz", [this, prog, cancel, paths, dreq](Job& job) -> std::function<void()> {
        auto r = voice::runWorker(paths, trainRunner(), "dataset", dreq,
                                  [&](const voice::WorkerEvent& ev) {
                                      if (ev.event == "notice") postNotice(ev.message);
                                      if (ev.event != "progress") return;
                                      std::lock_guard<std::mutex> lk(prog->m);
                                      prog->stage = ev.stage;
                                      prog->frac = ev.value;
                                      job.progress.store(ev.value);
                                      if (job.cancel.load()) cancel->store(true);
                                  },
                                  cancel.get());
        job.progress.store(1.0);
        return [this, r]() {
            vt_.busy.clear();
            vt_.prog.reset();
            if (!vt_.hasCur) return;
            if (!r.ok) {
                vt_.lastError = r.cancelled ? "" : r.error;
                toast(r.cancelled ? "Preparación cancelada" : "No se pudo preparar el dataset: " + r.error,
                      r.cancelled ? kText2 : kRed, 8);
                return;
            }
            vt_.cur.meta["report"] = r.result;
            vt_.cur.meta["dataset_stale"] = false;
            vt_.cur.meta["history"] = json::array();
            vt_.cur.meta["status"] = "dataset";
            saveMeta(*this);
            const double kept = r.result.value("kept_seconds", 0.0);
            toast("Dataset listo: " + voice::formatDuration(kept) + " de voz útil.",
                  kept < voice::kRecommendedDatasetSeconds ? kYellow : kGreen, 8);
        };
    }, [this](const std::string& why) { broken(*this, why); });
}

void App::voiceTrainDrainEpochs() {
    auto prog = vt_.prog;
    if (!prog || !vt_.hasCur) return;
    std::vector<json> eps;
    {
        std::lock_guard<std::mutex> lk(prog->m);
        eps.swap(prog->newEpochs);
    }
    if (eps.empty()) return;
    json& h = vt_.cur.meta["history"];
    if (!h.is_array()) h = json::array();
    for (auto& e : eps) {
        // Al reanudar desde un punto de control anterior, las epocas que se
        // repiten sustituyen a las que se perdieron.
        const int ep = e.value("epoch", 0);
        json keep = json::array();
        for (auto& x : h)
            if (x.value("epoch", 0) < ep) keep.push_back(x);
        keep.push_back(e);
        h = keep;
    }
    saveMeta(*this);
}

void App::voiceTrainStart(bool resume) {
    voiceEnsurePaths();
    if (!vt_.busy.empty() || va_.run != VoiceAuto::Run::None || !vt_.hasCur || vl_.converting || vl_.installing) return;
    if (!vt_.cur.meta.value("report", json()).is_object()) {
        toast("Prepara primero el dataset", kYellow, 5);
        return;
    }
    if (!resume) {
        std::error_code ec;
        fs::remove(vt_.cur.dir / "checkpoints" / "latest.pt", ec);
        vt_.cur.meta["history"] = json::array();
    }
    std::error_code ec;
    fs::remove(voice::pauseFile(vt_.cur), ec);
    vt_.cur.meta["params"] = {{"epochs", vt_.params.epochs}, {"batch_size", vt_.params.batchSize},
                              {"save_every", vt_.params.saveEvery}, {"natural", vt_.params.natural}, {"automatic", vt_.params.automatic}};
    vt_.cur.meta["status"] = "training";
    saveMeta(*this);
    vt_.busy = "train";
    vt_.pauseRequested = false;
    vt_.lastError.clear();
    vt_.prog = std::make_shared<VoiceTrainProgress>();
    vt_.cancel = std::make_shared<std::atomic<bool>>(false);
    vt_.running = std::make_shared<std::atomic<bool>>(true);
    auto prog = vt_.prog;
    auto cancel = vt_.cancel;
    auto running = vt_.running;
    const voice::Paths paths = vl_.paths;
    voice::TrainParams tp = vt_.params;
    tp.resume = resume;
    json req = voice::makeTrainRequest(paths, vt_.cur, tp);
    voice::applyCompute(req, voiceCompute(), true);
    jobs_.submit("Entrenando voz", [this, prog, cancel, running, paths, req](Job& job) -> std::function<void()> {
        auto r = voice::runWorker(paths, trainRunner(), "train", req,
                                  [&](const voice::WorkerEvent& ev) {
                                      std::lock_guard<std::mutex> lk(prog->m);
                                      voice::TrainStep st;
                                      if (ev.event == "notice") {
                                          postNotice(ev.message);
                                      } else if (ev.event == "progress") {
                                          prog->stage = ev.stage;
                                          prog->frac = ev.value;
                                          if (ev.data.contains("device") && ev.data["device"].is_string())
                                              prog->device = ev.data["device"].get<std::string>();
                                      } else if (voice::parseTrainStep(ev, st)) {
                                          prog->step = st;
                                          prog->hasStep = true;
                                          prog->stage.clear();
                                          prog->stepMel.push_back(float(st.lossMel));
                                          if (prog->stepMel.size() > 400)
                                              prog->stepMel.erase(prog->stepMel.begin(), prog->stepMel.begin() + 100);
                                          const double total = double(st.epochs) * st.steps;
                                          job.progress.store(total > 0 ? ((st.epoch - 1) * double(st.steps) + st.step) / total : 0);
                                      } else if (voice::isEpochEvent(ev)) {
                                          json e = ev.data;
                                          e.erase("event");
                                          prog->newEpochs.push_back(e);
                                      }
                                      if (job.cancel.load()) cancel->store(true);
                                  },
                                  cancel.get());
        running->store(false);
        job.progress.store(1.0);
        voice::TrainStep last;
        bool hasLast;
        {
            std::lock_guard<std::mutex> lk(prog->m);
            last = prog->step;
            hasLast = prog->hasStep;
        }
        return [this, r, last, hasLast]() {
            voiceTrainDrainEpochs();
            if (vt_.hasCur && hasLast)
                vt_.cur.meta["last_step"] = {{"epoch", last.epoch}, {"step", last.step}, {"steps", last.steps}};
            vt_.busy.clear();
            vt_.pauseRequested = false;
            if (!vt_.hasCur) return;
            std::string status;
            if (r.ok) {
                status = r.result.value("status", std::string()) == "paused" ? "paused" : "trained";
                toast(status == "paused" ? "Entrenamiento en pausa. Puedes reanudarlo cuando quieras."
                                         : "Entrenamiento terminado. Exporta el modelo para usarlo.",
                      kGreen, 8);
            } else {
                status = "stopped";
                vt_.lastError = r.cancelled ? "" : r.error;
                toast(r.cancelled ? "Entrenamiento detenido. Se conserva el último punto de control."
                                  : "El entrenamiento fallo: " + r.error,
                      r.cancelled ? kText2 : kRed, 10);
            }
            vt_.cur.meta["status"] = status;
            saveMeta(*this);
            std::error_code ec;
            fs::remove(voice::pauseFile(vt_.cur), ec);
        };
    }, [this, running](const std::string& why) {
        running->store(false);
        vt_.pauseRequested = false;
        vt_.cur.meta["status"] = "stopped";
        saveMeta(*this);
        broken(*this, why);
    });
}

void App::voiceTrainPause() {
    if (vt_.busy != "train" || !vt_.hasCur) return;
    std::string err;
    if (writeFileAtomic(voice::pauseFile(vt_.cur), "pausa", err)) {
        vt_.pauseRequested = true;
    } else {
        toast("No se pudo pedir la pausa: " + err, kRed, 6);
    }
}

void App::voiceTrainShutdown() {
    if (vt_.busy != "train" || !vt_.running || !vt_.running->load() || !vt_.hasCur) return;
    // Al cerrar la aplicacion: pausa limpia (termina el paso y guarda).
    std::string err;
    writeFileAtomic(voice::pauseFile(vt_.cur), "pausa", err);
    SDL_SetWindowTitle(window_, "Guardando el entrenamiento para poder seguir otro día...");
    for (int i = 0; i < 1200 && vt_.running->load(); ++i) {
        SDL_PumpEvents();   // si no, Windows la da por colgada y ofrece matarla
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    voiceTrainDrainEpochs();
    if (auto prog = vt_.prog) {
        std::lock_guard<std::mutex> lk(prog->m);
        if (prog->hasStep)
            vt_.cur.meta["last_step"] = {{"epoch", prog->step.epoch}, {"step", prog->step.step}, {"steps", prog->step.steps}};
    }
    vt_.cur.meta["status"] = "paused";
    saveMeta(*this);
}

void App::voiceTrainExport() {
    voiceEnsurePaths();
    if (!vt_.busy.empty() || !vt_.hasCur) return;
    if (!voice::hasCheckpoint(vt_.cur)) {
        toast("Todavía no hay un punto de control que exportar", kYellow, 5);
        return;
    }
    const fs::path dir = defaultDocumentsDirectory() / "Modelos de voz";
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        toast("No se pudo crear " + pathToUtf8(dir) + ": " + ec.message(), kRed, 8);
        return;
    }
    const fs::path out = uniquePath(dir / pathFromUtf8(sanitizeFileName(vt_.cur.name()) + ".surgevoice"));
    vt_.busy = "export";
    vt_.lastError.clear();
    vt_.prog = std::make_shared<VoiceTrainProgress>();
    vt_.cancel = std::make_shared<std::atomic<bool>>(false);
    auto prog = vt_.prog;
    auto cancel = vt_.cancel;
    const voice::Paths paths = vl_.paths;
    const json req = voice::makeExportRequest(vt_.cur, out, SURGE_VERSION_STRING);
    jobs_.submit("Exportando modelo de voz", [this, prog, cancel, paths, req, out](Job& job) -> std::function<void()> {
        auto r = voice::runWorker(paths, trainRunner(), "export", req,
                                  [&](const voice::WorkerEvent& ev) {
                                      if (ev.event != "progress") return;
                                      std::lock_guard<std::mutex> lk(prog->m);
                                      prog->stage = ev.stage;
                                      prog->frac = ev.value;
                                      job.progress.store(ev.value);
                                      if (job.cancel.load()) cancel->store(true);
                                  },
                                  cancel.get());
        job.progress.store(1.0);
        return [this, r, out]() {
            vt_.busy.clear();
            vt_.prog.reset();
            if (!r.ok) {
                vt_.lastError = r.cancelled ? "" : r.error;
                toast(r.cancelled ? "Exportación cancelada" : "No se pudo exportar: " + r.error, r.cancelled ? kText2 : kRed, 8);
                return;
            }
            const std::string o = pathToUtf8(out);
            if (vt_.hasCur) {
                json& ex = vt_.cur.meta["exports"];
                if (!ex.is_array()) ex = json::array();
                ex.push_back({{"file", o}, {"epochs", r.result.value("epochs", 0)}, {"at", timestampIso()}});
                saveMeta(*this);
            }
            if (vt_.hasCur) voiceKeep(out, vt_.cur, voice::rightsFromConsent(vt_.cur.meta.value("consent", json())), voice::previewFile(vt_.cur));
            toast("Voz lista: " + pathToUtf8(out.stem()) + ". Ya está elegida en Convertir.", kGreen, 10);
        };
    }, [this](const std::string& why) { broken(*this, why); });
}

// ---------------------------------------------------------------------------
// Dibujo
// ---------------------------------------------------------------------------

static void title(const char* t) {
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted(t);
    ImGui::PopFont();
}

static void warnText(unsigned color, const std::string& t) {
    ImGui::PushStyleColor(ImGuiCol_Text, vec(color));
    ImGui::TextWrapped("%s", t.c_str());
    ImGui::PopStyleColor();
}

static void progressOf(App& app, const char* fallback) {
    auto prog = app.vt_.prog;
    if (!prog) return;
    std::string stage;
    double frac;
    {
        std::lock_guard<std::mutex> lk(prog->m);
        stage = prog->stage;
        frac = prog->frac;
    }
    ImGui::ProgressBar(float(frac), ImVec2(-1, 0), "");
    ImGui::TextWrapped("%s", stage.empty() ? fallback : stage.c_str());
}

static void newTrainingForm(App& app) {
    auto& vt = app.vt_;
    const float s = app.uiScale();
    title("Nuevo entrenamiento");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##tname", "Nombre de la voz", vt.newName, sizeof vt.newName);
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##tcreator", "Creador (opcional; queda en el modelo)", vt.newCreator, sizeof vt.newCreator);
    ImGui::SetNextItemWidth(-1);
    const char* rates[] = {"40 kHz (recomendado)", "48 kHz", "32 kHz"};
    ui::combo("##trate", &vt.newRate, rates, 3);
    ImGui::SetItemTooltip("Frecuencia del modelo. 40 kHz es la opción equilibrada; 48 kHz da algo más de brillo y\n"
                          "entrena un poco más lento.");
    ImGui::Spacing();
    ImGui::TextWrapped("Solo se puede entrenar con una voz propia o con autorización expresa de su dueño. Esta "
                       "declaración se guarda dentro del modelo exportado.");
    ui::radio("Es mi propia voz", &vt.newConsent, 0);
    ui::radio("Tengo autorización expresa de la persona dueña de la voz", &vt.newConsent, 1);
    ui::checkbox("Confirmo que lo anterior es cierto", &vt.newConfirm);
    const bool ok = vt.newConsent >= 0 && vt.newConfirm && vt.newName[0] != 0;
    ImGui::BeginDisabled(!ok);
    if (ImGui::Button("Crear", ImVec2(110 * s, 0))) app.voiceTrainCreate();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancelar", ImVec2(110 * s, 0))) vt.newForm = false;
}

// Duracion de un WAV de fuentes/ (cabecera; se guarda por ruta y tamano).
static double cachedSeconds(const fs::path& f) {
    static std::map<std::string, std::pair<uintmax_t, double>> cache;
    std::error_code ec;
    const uintmax_t size = fs::file_size(f, ec);
    const std::string key = pathToUtf8(f);
    auto it = cache.find(key);
    if (it != cache.end() && it->second.first == size) return it->second.second;
    const MediaInfo mi = probeMedia(f);
    const double secs = mi.sampleRate > 0 ? double(mi.frames) / mi.sampleRate : -1;
    cache[key] = {size, secs};
    return secs;
}

static void sourcesBlock(App& app) {
    auto& vt = app.vt_;
    title("1. Audio de la voz");
    ImGui::TextWrapped("Voz sola (sin música ni coros), seca y sin saturar. Lo ideal son 10 a 30 minutos. Se guarda una "
                       "copia en la carpeta del entrenamiento; tus grabaciones originales no se tocan.");
    const bool idle = vt.busy.empty();
    ImGui::BeginDisabled(!idle);
    if (ImGui::Button("Añadir clip seleccionado")) app.voiceTrainAddClips(false);
    ImGui::SameLine();
    if (ImGui::Button("Añadir pista seleccionada")) app.voiceTrainAddClips(true);
    ImGui::SetItemTooltip("Añade todos los clips (no silenciados) de la pista seleccionada en la Playlist.");
    if (!app.narrowScreen()) ImGui::SameLine();
    if (ImGui::Button("Añadir archivos...")) {
        auto r = platform::openAudioFiles("Audio para entrenar", true);
        if (r.accepted) app.voiceTrainAddFiles(r.paths);
        if (!r.available) app.toast("No hay diálogo de archivos en este sistema: arrastra una carpeta al campo de abajo", kYellow, 6);
    }
    ImGui::SameLine();
    if (ImGui::Button("Añadir carpeta...")) {
        auto r = platform::pickFolder("Carpeta con audio para entrenar", "");
        if (r.accepted && !r.paths.empty()) app.voiceTrainAddFiles(r.paths);
        if (!r.available) app.toast("No hay diálogo de carpetas en este sistema", kYellow, 6);
    }
    ImGui::EndDisabled();
    if (vt.busy == "sources") progressOf(app, "Copiando audio");
    const auto files = voice::listSources(vt.cur);
    double total = 0;
    const json src = vt.cur.meta.value("sources", json::array());
    if (files.empty()) {
        ImGui::TextDisabled("Todavía no hay audio.");
        return;
    }
    const float h = std::min(float(files.size()) * ImGui::GetFrameHeightWithSpacing() + 6, 170 * app.uiScale());
    ImGui::BeginChild("##sources", ImVec2(-1, h), ImGuiChildFlags_Borders);
    std::string remove;
    for (auto& f : files) {
        const std::string name = pathToUtf8(f.filename());
        double secs = -1;
        std::string label = name;
        for (auto& sj : src)
            if (sj.value("file", std::string()) == name) {
                secs = sj.value("seconds", -1.0);
                label = sj.value("label", name);
            }
        if (secs <= 0) secs = cachedSeconds(f);  // copiado a mano a fuentes/
        if (secs > 0) total += secs;
        ImGui::PushID(name.c_str());
        ImGui::BeginDisabled(!idle);
        if (ui::smallButton("Quitar")) remove = pathToUtf8(f);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextUnformatted(label.c_str());
        if (secs > 0) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", formatTime(secs).c_str());
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    if (!remove.empty()) app.voiceTrainRemoveSource(remove);
    ImGui::TextDisabled("%zu %s, %s en total (con silencios).", files.size(), files.size() == 1 ? "audio" : "audios",
                        voice::formatDuration(total).c_str());
}

static void datasetBlock(App& app) {
    auto& vt = app.vt_;
    title("2. Dataset");
    const json rep = vt.cur.meta.value("report", json());
    const bool stale = vt.cur.meta.value("dataset_stale", false);
    const bool engineOk = app.vl_.install.installed && !app.vl_.install.outdated;
    if (vt.busy == "dataset") {
        progressOf(app, "Preparando");
        if (ImGui::Button("Cancelar")) vt.cancel->store(true);
        return;
    }
    if (rep.is_object()) {
        const double kept = rep.value("kept_seconds", 0.0), input = rep.value("input_seconds", 0.0);
        ImGui::Text("Voz útil: %s de %s  -  %d trozos (%d para entrenar, %d para validar)",
                    voice::formatDuration(kept).c_str(), voice::formatDuration(input).c_str(), rep.value("pieces", 0),
                    rep.value("train_pieces", 0), rep.value("val_pieces", 0));
        const int clipped = rep.value("clipped_pieces", 0);
        if (clipped > 0)
            warnText(kYellow, std::to_string(clipped) + " trozos descartados por saturación (" +
                                  voice::formatDuration(rep.value("clipped_seconds", 0.0)) + ").");
        if (rep.value("silent_files", 0) > 0)
            warnText(kYellow, std::to_string(rep.value("silent_files", 0)) + " audios sin voz (solo silencio).");
        if (rep.contains("unreadable") && rep["unreadable"].is_array() && !rep["unreadable"].empty())
            warnText(kYellow, std::to_string(rep["unreadable"].size()) + " audios no se pudieron leer.");
        if (kept < voice::kMinDatasetSeconds)
            warnText(kRed, "Muy poca voz para entrenar (mínimo 1 minuto). Añade más audio.");
        else if (kept < voice::kRecommendedDatasetSeconds)
            warnText(kYellow, "Menos de 10 minutos: el modelo puede sonar inestable. Se recomiendan 10 a 30 minutos.");
        if (stale) warnText(kYellow, "Has cambiado el audio: vuelve a preparar el dataset.");
    } else {
        ImGui::TextWrapped("Limpia el audio (filtro de graves, cortes en los silencios, descarta lo saturado), lo divide "
                           "en trozos y analiza la entonación y el contenido.");
    }
    const char* why = nullptr;
    if (!engineOk)
        why = "Instala primero el motor de voz (arriba)";
    else if (voice::listSources(vt.cur).empty())
        why = "Añade audio primero";
    else if (!vt.busy.empty())
        why = "Espera a que termine la tarea en curso";
    ImGui::BeginDisabled(why != nullptr);
    if (ImGui::Button(rep.is_object() ? "Volver a preparar el dataset" : "Preparar dataset")) {
        if (voice::hasCheckpoint(vt.cur))
            vt.confirmRestart = true;
        else
            app.voiceTrainDataset();
    }
    ImGui::EndDisabled();
    if (why) {
        if (!app.narrowScreen()) ImGui::SameLine();
        ImGui::TextDisabled("%s", why);
    }
}

static void plot(const char* id, const std::vector<float>& v, const char* overlay, float h) {
    if (v.size() < 2) return;
    ImGui::PlotLines(id, v.data(), int(v.size()), 0, overlay, FLT_MAX, FLT_MAX, ImVec2(-1, h));
}

static void trainBlock(App& app) {
    auto& vt = app.vt_;
    const float s = app.uiScale();
    title("3. Entrenamiento");
    const json rep = vt.cur.meta.value("report", json());
    const bool hasData = rep.is_object() && rep.value("kept_seconds", 0.0) >= voice::kMinDatasetSeconds &&
                         !vt.cur.meta.value("dataset_stale", false);
    const bool ck = voice::hasCheckpoint(vt.cur);
    const bool training = vt.busy == "train";
    const json hist = vt.cur.meta.value("history", json::array());
    const int doneEpochs = hist.empty() ? 0 : hist.back().value("epoch", 0);
    const float lw = app.narrowScreen() ? 0.0f : 170.0f;
    auto label = [&](const char* t) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(t);
        if (lw > 0) ImGui::SameLine(lw * s);
        ImGui::SetNextItemWidth(-1);
    };
    ImGui::BeginDisabled(training);
    label("Épocas");
    ui::sliderInt("##ep", &vt.params.epochs, std::max(1, doneEpochs), 1000);
    ImGui::SetItemTooltip("Pasadas completas por el dataset. 10 minutos de voz: 100-300 suele bastar.\n"
                          "Más no siempre es mejor: escucha las exportaciones intermedias.");
    ImGui::BeginDisabled(ck);
    label("Tamaño de lote");
    ui::sliderInt("##bs", &vt.params.batchSize, 1, 16);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(ck ? "No se puede cambiar al reanudar (empieza de cero para cambiarlo)."
                             : "Trozos por paso. Más grande = más memoria. 4 va bien en CPU; 8-12 con GPU de 8 GB.");
    label("Guardar cada");
    ui::sliderInt("##se", &vt.params.saveEvery, 1, 50, vt.params.saveEvery == 1 ? "cada época" : "cada %d épocas");
    ImGui::SetItemTooltip("Cada cuántas épocas se guarda el punto de control (también al pausar y al terminar).");
    ImGui::EndDisabled();
    if (rep.is_object()) {
        const int pieces = rep.value("train_pieces", 0);
        const int steps = (pieces + std::max(1, vt.params.batchSize) - 1) / std::max(1, vt.params.batchSize);
        dimText("%d pasos por época. La primera vez se descargan los modelos preentrenados (unos 215 MB).", steps);
    }
    dimText("En CPU es lento (horas); con una GPU NVIDIA es mucho más rápido. Puedes pausar y seguir otro día.");
    if (training) {
        auto prog = vt.prog;
        voice::TrainStep st;
        bool has;
        std::string stage, device;
        double frac;
        std::vector<float> mels;
        {
            std::lock_guard<std::mutex> lk(prog->m);
            st = prog->step;
            has = prog->hasStep;
            stage = prog->stage;
            device = prog->device;
            frac = prog->frac;
            mels = prog->stepMel;
        }
        app.voiceTrainDrainEpochs();
        if (!has) {
            ImGui::ProgressBar(float(frac), ImVec2(-1, 0), "");
            ImGui::TextWrapped("%s", stage.empty() ? "Iniciando" : stage.c_str());
        } else {
            const double total = double(st.epochs) * st.steps;
            const double f = total > 0 ? ((st.epoch - 1) * double(st.steps) + st.step) / total : 0;
            char over[64];
            std::snprintf(over, sizeof over, "Época %d de %d", st.epoch, st.epochs);
            ImGui::ProgressBar(float(f), ImVec2(-1, 0), over);
            ImGui::Text("Paso %d de %d  -  %.2f s por paso  -  quedan unos %s", st.step, st.steps, st.secPerStep,
                        voice::formatDuration(voice::etaSeconds(st)).c_str());
            ImGui::TextDisabled("Perdidas: mel %.2f  KL %.2f  rasgos %.2f  gen %.2f  disc %.2f  (%s)", st.lossMel, st.lossKl,
                                st.lossFm, st.lossGen, st.lossDisc, device == "cuda" ? "GPU" : device.empty() ? "-" : device.c_str());
        }
        if (vt.pauseRequested) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("Pausando: termina el paso en curso y guarda...");
        } else {
            if (ImGui::Button("Pausar", ImVec2(110 * s, 0))) app.voiceTrainPause();
            ImGui::SetItemTooltip("Termina el paso en curso, guarda el punto de control y para. Se reanuda después.");
            ImGui::SameLine();
            if (ImGui::Button("Detener", ImVec2(110 * s, 0))) vt.confirmStop = true;
            ImGui::SetItemTooltip("Para de inmediato. Se pierde lo hecho desde el último punto de control.");
        }
        if (has) plot("##stepmel", mels, "Pérdida mel por paso", 50 * s);
    } else {
        const char* why = nullptr;
        if (!(app.vl_.install.installed && !app.vl_.install.outdated))
            why = "Instala primero el motor de voz";
        else if (!hasData)
            why = rep.is_object() ? "El dataset no es válido o está desactualizado" : "Prepara primero el dataset";
        else if (!vt.busy.empty())
            why = "Espera a que termine la tarea en curso";
        ImGui::BeginDisabled(why != nullptr);
        if (ck) {
            ImGui::BeginDisabled(doneEpochs >= vt.params.epochs);
            if (ImGui::Button("Reanudar", ImVec2(150 * s, 0))) app.voiceTrainStart(true);
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Empezar de cero", ImVec2(150 * s, 0))) app.voiceTrainStart(false);
        } else if (ImGui::Button("Entrenar", ImVec2(150 * s, 0))) {
            app.voiceTrainStart(false);
        }
        ImGui::EndDisabled();
        const json ls = vt.cur.meta.value("last_step", json());
        if (ck && ls.is_object() && vt.cur.meta.value("status", std::string()) == "paused")
            ImGui::TextDisabled("En pausa en la época %d (paso %d de %d).", ls.value("epoch", 0), ls.value("step", 0),
                                ls.value("steps", 0));
        if (ck && doneEpochs >= vt.params.epochs && !why)
            dimText("Terminado. Para seguir entrenando, sube el número de épocas.");
        if (why) ImGui::TextDisabled("%s", why);
    }
    if (hist.size() >= 1) {
        std::vector<float> mel, val;
        for (auto& e : hist) {
            mel.push_back(float(e.value("loss_mel", 0.0)));
            if (e.contains("val_mel") && e["val_mel"].is_number()) val.push_back(float(e["val_mel"].get<double>()));
        }
        const json& last = hist.back();
        ImGui::Text("Épocas hechas: %d  -  última: mel %.2f%s", doneEpochs, last.value("loss_mel", 0.0),
                    last.contains("val_mel") && last["val_mel"].is_number()
                        ? ("  -  validación " + std::to_string(last["val_mel"].get<double>()).substr(0, 6)).c_str()
                        : "");
        plot("##epmel", mel, "Pérdida mel por época (entrenamiento)", 50 * s);
        plot("##valmel", val, "Distancia mel en validación (menor = mejor)", 50 * s);
    }
}

static void exportBlock(App& app) {
    auto& vt = app.vt_;
    title("4. Exportar");
    ImGui::TextWrapped("Crea un archivo .surgevoice (pesos, índice y datos del entrenamiento con la declaración de "
                       "permiso) en la carpeta Modelos de voz, y una copia .pth + .index en la carpeta export del "
                       "entrenamiento para programas compatibles con RVC.");
    if (vt.busy == "export") {
        progressOf(app, "Exportando");
        return;
    }
    const bool ck = voice::hasCheckpoint(vt.cur);
    ImGui::BeginDisabled(!ck || !vt.busy.empty());
    if (ImGui::Button("Exportar modelo")) app.voiceTrainExport();
    ImGui::EndDisabled();
    if (!ck) {
        ImGui::SameLine();
        dimText("Entrena al menos una época (o pausa) para tener algo que exportar.");
    } else if (vt.busy == "train") {
        ImGui::SameLine();
        ImGui::TextDisabled("Pausa el entrenamiento para exportar.");
    }
    const json ex = vt.cur.meta.value("exports", json::array());
    for (auto& e : ex)
        ImGui::TextDisabled("%s  (%d épocas)", pathToUtf8(pathFromUtf8(e.value("file", std::string())).filename()).c_str(),
                            e.value("epochs", 0));
}

static void trainDialogs(App& app) {
    auto& vt = app.vt_;
    const float s = app.uiScale();
    if (vt.confirmRestart) {
        ImGui::OpenPopup("Preparar de nuevo el dataset");
        vt.confirmRestart = false;
    }
    if (ImGui::BeginPopupModal("Preparar de nuevo el dataset", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Se borrará el punto de control actual (el entrenamiento empezará de cero).");
        ImGui::TextUnformatted("Los modelos ya exportados no se tocan.");
        if (ImGui::Button("Continuar", ImVec2(120 * s, 0))) {
            app.voiceTrainDataset();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancelar", ImVec2(120 * s, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (vt.confirmStop) {
        ImGui::OpenPopup("Detener el entrenamiento");
        vt.confirmStop = false;
    }
    if (ImGui::BeginPopupModal("Detener el entrenamiento", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Se perderá lo entrenado desde el último punto de control.");
        ImGui::TextUnformatted("Para no perder nada, usa Pausar.");
        if (ImGui::Button("Detener", ImVec2(120 * s, 0))) {
            if (vt.cancel) vt.cancel->store(true);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Seguir", ImVec2(120 * s, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void drawVoiceTrain(App& app) {
    auto& vt = app.vt_;
    if (!vt.listed) app.voiceTrainRefresh();
    // Selector de entrenamiento.
    const std::string cur = vt.hasCur ? vt.cur.name() : std::string("Ninguno");
    ImGui::BeginDisabled(!vt.busy.empty());
    ImGui::SetNextItemWidth(std::max(120.0f, ImGui::GetContentRegionAvail().x - 190 * app.uiScale()));
    if (ui::beginCombo("##trainings", ("Entrenamiento: " + cur).c_str())) {
        for (auto& t : vt.list) {
            if (voice::isGuided(t)) continue;  // esos se siguen en el modo guiado
            const std::string d = pathToUtf8(t.dir);
            const std::string label = t.name() + "  -  " + voice::trainingStatusText(t) + "##" + d;
            if (ImGui::Selectable(label.c_str(), vt.hasCur && vt.cur.dir == t.dir)) app.voiceTrainSelect(d);
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button("Nuevo...")) vt.newForm = true;
    ImGui::SameLine();
    if (ImGui::Button("Guiado")) app.va_.manual = false;
    ImGui::SetItemTooltip("Un solo botón: escucha, limpia, elige y entrena sin que tengas que ajustar nada.");
    ImGui::EndDisabled();
    if (vt.hasCur) {
        if (ui::smallButton("Abrir carpeta del entrenamiento")) platform::revealInFileManager(pathToUtf8(vt.cur.dir));
        const json c = vt.cur.meta.value("consent", json::object());
        ImGui::SameLine();
        ImGui::TextDisabled("%s  -  %s", vt.cur.meta.value("sample_rate", std::string("40k")).c_str(),
                            c.value("own_voice", false) ? "voz propia" : c.value("authorized", false) ? "voz autorizada" : "sin declaración");
    }
    ImGui::Separator();
    if (vt.newForm || !vt.hasCur) {
        if (!vt.newForm) {
            ImGui::TextWrapped("Entrena un modelo con tu voz (o con una voz que te hayan autorizado) para usarlo en "
                               "Convertir. Todo se hace en este equipo.");
            if (ImGui::Button("Nuevo entrenamiento...")) vt.newForm = true;
        } else {
            newTrainingForm(app);
        }
        trainDialogs(app);
        return;
    }
    sourcesBlock(app);
    ImGui::Separator();
    datasetBlock(app);
    ImGui::Separator();
    trainBlock(app);
    ImGui::Separator();
    exportBlock(app);
    if (!vt.lastError.empty() && vt.busy.empty()) warnText(kRed, vt.lastError);
    trainDialogs(app);
}

}  // namespace surge
