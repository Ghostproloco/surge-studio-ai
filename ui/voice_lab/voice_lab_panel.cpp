// Voice Lab (v0.5): motor local de conversion de voz.
//
// - Motor: entorno de Python aislado con paquetes fijados y modelos base
//   verificados por SHA-256. Se instala SOLO cuando la persona lo confirma.
// - Biblioteca: modelos de voz (.surgevoice propios, .pth tipo RVC) e
//   indices (.index) de la carpeta "Modelos de voz". Se leen con carga
//   segura (sin codigo).
// - Conversion: el clip seleccionado se convierte en un proceso aparte con
//   progreso real y cancelacion; el resultado va a una pista nueva debajo de
//   la original (que se silencia) y se puede comparar A/B.
// - Entrenamiento (fase 6): pestana "Entrenar" (voice_train_panel.cpp).
#include <algorithm>
#include <cmath>
#include <system_error>

#include "engine/audio/media_decoder.h"
#include "json.hpp"
#include "services/export/wav_writer.h"
#include "services/projects/project_io.h"
#include "services/settings/settings.h"
#include "services/util/paths.h"
#include "services/util/sysinfo.h"
#include "ui/app.h"
#include "services/util/gpu_detect.h"
#include "ui/components/widgets.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;
using json = nlohmann::json;

static fs::path modelsDirectory() { return defaultDocumentsDirectory() / "Modelos de voz"; }

static voice::ProcessRunner processRunner() {
    return [](const std::vector<std::string>& args, const std::function<void(const std::string&)>& onLine,
              const std::atomic<bool>* cancel, int& exitCode, int timeoutMs) {
        return platform::runProcessStreaming(args, onLine, cancel, exitCode, timeoutMs);
    };
}

static std::string lowerExt(const fs::path& p) {
    std::string e = pathToUtf8(p.extension());
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return e;
}

void App::voiceEnsurePaths() {
    if (vl_.pathsReady) return;
    vl_.paths = voice::makePaths(voiceEngineDirectory(), pathFromUtf8(baseDir_));
    vl_.pathsReady = true;
}

void App::voiceRefreshInstall() {
    voiceEnsurePaths();
    vl_.install = voice::readInstallState(vl_.paths);
    vl_.installRead = true;
}

voice::ComputePrefs App::voiceCompute() const {
    voice::ComputePrefs c;
    c.device = settings_.voiceDevice;
    c.precision = settings_.voicePrecision;
    c.vramPercent = settings_.voiceVramPercent;
    return c;
}

void App::voiceDetectHw() {
    if (vl_.hwChecking || platform::kIsWeb) return;
    voiceEnsurePaths();
    if (!vl_.install.installed) return;
    vl_.hwChecking = true;
    const voice::Paths paths = vl_.paths;
    jobs_.submit("Detectando hardware para la IA", [this, paths](Job& job) -> std::function<void()> {
        auto r = voice::runWorker(paths, processRunner(), "hw", json::object(), nullptr, &job.cancel, 2 * 60 * 1000);
        job.progress.store(1.0);
        voice::HwInfo h;
        if (r.ok)
            voice::parseHwResult(r.result, h);
        else
            h.error = r.error;
        return [this, h]() {
            vl_.hw = h;
            vl_.hwChecked = true;
            vl_.hwChecking = false;
        };
    });
}

void App::voiceCheckPython() {
    if (vl_.pythonChecking || platform::kIsWeb) return;
    vl_.pythonChecking = true;
    jobs_.submit("Buscando Python", [this](Job& job) -> std::function<void()> {
        voice::PythonFound py = voice::findSystemPython(processRunner());
        job.progress.store(1.0);
        return [this, py]() {
            vl_.python = py;
            vl_.pythonChecked = true;
            vl_.pythonChecking = false;
        };
    });
}

void App::voiceStartInstall() {
    if (vl_.installing || vl_.converting || !vl_.python.ok) return;
    voiceEnsurePaths();
    vl_.installing = true;
    vl_.installError.clear();
    vl_.prog = std::make_shared<VoiceProgress>();
    vl_.cancel = std::make_shared<std::atomic<bool>>(false);
    auto prog = vl_.prog;
    auto cancel = vl_.cancel;
    const voice::Paths paths = vl_.paths;
    const voice::PythonFound py = vl_.python;
    const std::string flavor = vl_.installCuda ? "cuda" : "cpu";
    jobs_.submit("Instalando el motor de voz", [this, prog, cancel, paths, py, flavor](Job& job) -> std::function<void()> {
        std::string err;
        const bool ok = voice::installEngine(
            paths, py, processRunner(),
            [&](int step, const std::string& text, double frac, const std::string& line) {
                std::lock_guard<std::mutex> lk(prog->m);
                prog->step = step;
                if (!text.empty()) prog->text = text;
                prog->line = line;
                prog->frac = frac;
                job.progress.store(frac);
                if (job.cancel.load()) cancel->store(true);
            },
            cancel.get(), err, flavor);
        job.progress.store(1.0);
        return [this, ok, err]() {
            vl_.installing = false;
            vl_.hwChecked = false;
            voiceRefreshInstall();
            if (ok) {
                toast("Motor de voz instalado. Elige un modelo y un clip para convertir.", kGreen, 8);
            } else {
                vl_.installError = err;
                toast(err == "Cancelado" ? "Instalacion cancelada" : "No se pudo instalar el motor de voz", kYellow, 6);
            }
        };
    });
}

void App::voiceInspect(const std::string& model) {
    if (model.empty() || vl_.inspecting.count(model) || platform::kIsWeb) return;
    voiceEnsurePaths();
    if (!vl_.install.installed) return;
    vl_.inspecting.insert(model);
    const voice::Paths paths = vl_.paths;
    jobs_.submit("Leyendo modelo de voz", [this, paths, model](Job& job) -> std::function<void()> {
        json req = {{"base_dir", pathToUtf8(paths.base)}, {"model", model}, {"index", voice::guessIndexFor(pathFromUtf8(model))}};
        auto r = voice::runWorker(paths, processRunner(), "inspect", req, nullptr, &job.cancel, 5 * 60 * 1000);
        job.progress.store(1.0);
        json out = r.ok ? r.result : json{{"error", r.error}};
        return [this, model, out]() {
            vl_.inspecting.erase(model);
            vl_.inspect[model] = out;
        };
    });
}

void App::voiceStartConvert() {
    voiceEnsurePaths();
    if (vl_.converting || vl_.installing) return;
    const Clip* clip = project_.findClip(selectedClip_);
    if (!clip || clip->midi) {
        toast("Selecciona en la Playlist el clip de voz que quieres convertir", kYellow, 6);
        return;
    }
    auto item = pool_.get(clip->mediaId);
    if (!item || !item->buffer) {
        toast("El audio de ese clip no esta cargado", kYellow, 6);
        return;
    }
    if (vl_.model.empty()) {
        toast("Elige un modelo de voz", kYellow, 5);
        return;
    }
    const int ti = edit::trackIndexOfClip(project_, clip->id);
    const std::string trackName = ti >= 0 ? project_.tracks[size_t(ti)].name : "Voz";
    const std::string modelName = pathToUtf8(pathFromUtf8(vl_.model).stem());

    fs::path dir = !projectDir().empty()
                       ? pathFromUtf8(projectDir()) / "Audio" / "Converted"
                       : (settings_.projectsDir.empty() ? defaultDocumentsDirectory() : pathFromUtf8(settings_.projectsDir)) /
                             "Conversiones";
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        toast("No se pudo crear la carpeta " + pathToUtf8(dir) + ": " + ec.message(), kRed, 10);
        return;
    }
    const fs::path out = uniquePath(dir / pathFromUtf8(sanitizeFileName(
                                              voice::convertedFileName(clip->name, modelName, vl_.params.transpose))));
    const fs::path in = vl_.paths.tmp / ("entrada_" + newId() + ".wav");

    vl_.converting = true;
    vl_.lastError.clear();
    vl_.convClip = clip->id;
    vl_.prog = std::make_shared<VoiceProgress>();
    vl_.cancel = std::make_shared<std::atomic<bool>>(false);
    auto prog = vl_.prog;
    auto cancel = vl_.cancel;
    const voice::Paths paths = vl_.paths;
    voice::ConvertParams params = vl_.params;
    params.model = vl_.model;
    params.index = vl_.index;
    const int sr = project_.sampleRate;
    const auto src = item->buffer;
    const int64_t offset = clip->offset, length = std::min<int64_t>(clip->length, src->frames - clip->offset);
    const std::string clipId = clip->id;
    const std::string newTrackName = trackName + " (" + modelName + ")";
    const voice::ComputePrefs compute = voiceCompute();

    jobs_.submit("Convirtiendo voz", [=, this](Job& job) -> std::function<void()> {
        auto fail = [&](const std::string& msg) -> std::function<void()> {
            std::error_code e2;
            fs::remove(in, e2);
            return [this, msg]() {
                vl_.converting = false;
                vl_.lastError = msg == "Cancelado" ? "" : msg;
                toast(msg == "Cancelado" ? "Conversion cancelada" : "Conversion fallida: " + msg,
                      msg == "Cancelado" ? kText2 : kRed, 8);
            };
        };
        // 1. Audio del clip (tramo exacto del medio, sin ganancia ni fundidos).
        if (length <= 0) return fail("El clip esta vacio");
        AudioBuffer region;
        region.allocate(int(src->channels.size()), length, sr);
        for (size_t c = 0; c < src->channels.size(); ++c)
            std::copy(src->channels[c].begin() + offset, src->channels[c].begin() + offset + length,
                      region.channels[c].begin());
        std::error_code e;
        fs::create_directories(paths.tmp, e);
        std::string err;
        WavWriteOptions wo;
        wo.format = WavFormat::Float32;
        if (!writeWav(in, region, wo, err)) return fail("No se pudo preparar el audio: " + err);
        region = AudioBuffer();
        // 2. Conversion en el proceso de Python.
        auto onProg = [&](const voice::WorkerEvent& ev) {
            if (ev.event == "notice") postNotice(ev.message);
            if (ev.event != "progress") return;
            std::lock_guard<std::mutex> lk(prog->m);
            prog->text = ev.stage;
            prog->frac = ev.value * 0.97;
            job.progress.store(prog->frac);
            if (job.cancel.load()) cancel->store(true);
        };
        json creq = voice::makeConvertRequest(paths, params, pathToUtf8(in), pathToUtf8(out), sr);
        voice::applyCompute(creq, compute, false);
        auto r = voice::runWorker(paths, processRunner(), "convert", creq, onProg, cancel.get());
        fs::remove(in, e);
        if (!r.ok) return fail(r.cancelled ? "Cancelado" : r.error);
        // 3. Cargar el resultado.
        {
            std::lock_guard<std::mutex> lk(prog->m);
            prog->text = "Cargando el resultado";
        }
        MediaInfo info;
        auto buf = decodeMedia(out, sr, err, nullptr, &info);
        if (!buf) return fail("No se pudo leer el archivo convertido: " + err);
        job.progress.store(1.0);
        const json res = r.result;
        return [=, this]() {
            vl_.converting = false;
            auto media = std::make_shared<MediaItem>();
            media->id = newId();
            media->path = pathToUtf8(out);
            media->name = pathToUtf8(out.filename());
            media->info = info;
            media->buffer = buf;
            media->peaks = std::make_shared<PeakCache>(buf);
            pool_.add(media);
            const Clip* still = project_.findClip(clipId);
            const int srcTi = still ? edit::trackIndexOfClip(project_, clipId) : -1;
            if (!still || srcTi < 0) {
                toast("El clip original ya no existe; la voz convertida esta en " + media->path, kYellow, 12);
                return;
            }
            const std::string srcTrack = project_.tracks[size_t(srcTi)].id;
            beginEdit("Convertir voz");
            auto placed = edit::addConvertedVoice(project_, clipId, *media, newTrackName, true);
            endEdit();
            platform::persistStorage();
            if (placed.trackId.empty()) {
                toast("No se pudo colocar la voz convertida; el archivo esta en " + media->path, kYellow, 12);
                return;
            }
            vl_.abOriginal = srcTrack;
            vl_.abConverted = placed.trackId;
            selectedTrack_ = placed.trackId;
            selectedClip_ = placed.clipId;
            multiSel_.clear();
            char b[220];
            const double secs = res.value("seconds", 0.0), inSecs = res.value("input_seconds", 0.0);
            std::snprintf(b, sizeof b,
                          "Voz convertida: %.1f s de audio en %.1f s (%s). La pista original queda en silencio: usa "
                          "A/B para comparar.",
                          inSecs, secs, res.value("device", std::string("cpu")).c_str());
            toast(b, kGreen, 10);
            const double peak = res.value("peak", 0.0);
            if (peak > 1.0)
                toast("La voz convertida pasa de 0 dBFS (pico " + formatDb(float(20 * std::log10(peak))) +
                          "): baja la ganancia del clip o el fader.",
                      kYellow, 10);
        };
    });
}

void App::voiceToggleAB() {
    if (!project_.findTrack(vl_.abOriginal) || !project_.findTrack(vl_.abConverted)) {
        toast("Convierte primero un clip para comparar", kText2, 4);
        return;
    }
    beginEdit("Comparar A/B");
    Track* a = project_.findTrack(vl_.abOriginal);
    Track* b = project_.findTrack(vl_.abConverted);
    const bool hearOriginal = a->mute;
    a->mute = !hearOriginal;
    b->mute = hearOriginal;
    endEdit();
    toast(hearOriginal ? "A/B: suena la voz ORIGINAL" : "A/B: suena la voz CONVERTIDA", kCyan, 3);
}

// ---------------------------------------------------------------------------
// Dibujo
// ---------------------------------------------------------------------------

static void sectionTitle(const char* t) {
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted(t);
    ImGui::PopFont();
}

static void statusLine(bool good, unsigned badColor, const std::string& text) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetTextLineHeight();
    drawIcon(ImGui::GetWindowDrawList(), good ? Icon::Check : Icon::Cross, ImVec2(p.x + h * 0.5f, p.y + h * 0.5f), h * 0.8f,
             col(good ? kGreen : badColor));
    ImGui::SetCursorScreenPos(ImVec2(p.x + h * 1.4f, p.y));
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(vec(good ? kText : badColor), "%s", text.c_str());
    ImGui::PopTextWrapPos();
}

static void progressBlock(App& app, const char* fallback) {
    auto prog = app.vl_.prog;
    if (!prog) return;
    std::string text, line;
    double frac;
    int step;
    {
        std::lock_guard<std::mutex> lk(prog->m);
        text = prog->text;
        line = prog->line;
        frac = prog->frac;
        step = prog->step;
    }
    std::string label = text.empty() ? fallback : text;
    if (step > 0 && app.vl_.installing) label = "Paso " + std::to_string(step) + " de 4: " + label;
    ImGui::ProgressBar(float(frac), ImVec2(-1, 0), "");
    ImGui::TextWrapped("%s", label.c_str());
    if (!line.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, vec(kTextOff));
        ImGui::TextWrapped("%s", line.c_str());
        ImGui::PopStyleColor();
    }
}

// Voice Lab 1.1: CPU o GPU, precision y reserva de VRAM. Los datos de la GPU son los que da PyTorch (comando
// "hw"); sin GPU utilizable se muestra CPU y no se inventa nada.
static void computeSection(App& app) {
    auto& vl = app.vl_;
    auto& st = app.settings_;
    const float s = app.uiScale();
    ImGui::Spacing();
    ImGui::TextDisabled("Procesamiento");
    if (!vl.hwChecked && !vl.hwChecking) app.voiceDetectHw();
    if (vl.hwChecking) {
        ImGui::TextDisabled("Detectando hardware...");
    } else if (vl.hwChecked) {
        ImGui::PushStyleColor(ImGuiCol_Text, vec(vl.hw.gpu && vl.hw.supported ? kGreen : (vl.hw.gpu ? kYellow : kText2)));
        ImGui::TextWrapped("%s", voice::describeHw(vl.hw).c_str());
        ImGui::PopStyleColor();
        if (vl.hw.gpu && !vl.hw.driver.empty()) ImGui::TextDisabled("Driver NVIDIA %s, capacidad %s%s", vl.hw.driver.c_str(),
                                                                    vl.hw.capability.c_str(), vl.hw.bf16 ? ", bf16" : "");
        ImGui::SameLine();
        if (ImGui::SmallButton("Volver a detectar")) vl.hwChecked = false;
    }
    bool changed = false;
    const char* devs[] = {"Automatico", "CPU", "GPU NVIDIA"};
    const char* devKeys[] = {"auto", "cpu", "cuda"};
    int dev = st.voiceDevice == "cpu" ? 1 : (st.voiceDevice == "cuda" ? 2 : 0);
    ImGui::SetNextItemWidth(170 * s);
    if (ImGui::Combo("Dispositivo##vdev", &dev, devs, 3)) {
        st.voiceDevice = devKeys[dev];
        changed = true;
    }
    ImGui::SetItemTooltip("Automatico usa la GPU si PyTorch la encuentra y si no la CPU. Si eliges GPU y no hay, el "
                          "motor te avisa en lugar de cambiar a CPU sin decirlo.");
    if (dev == 2 && vl.hwChecked && !vl.hw.gpu) {
        ImGui::SameLine();
        ImGui::TextColored(vec(kYellow), "No hay GPU utilizable");
    }
    const char* precs[] = {"Automatica", "fp32 (exacta)", "fp16 (solo GPU)", "bf16"};
    const char* precKeys[] = {"auto", "fp32", "fp16", "bf16"};
    int prec = st.voicePrecision == "fp32" ? 1 : st.voicePrecision == "fp16" ? 2 : st.voicePrecision == "bf16" ? 3 : 0;
    ImGui::SetNextItemWidth(170 * s);
    if (ImGui::Combo("Precision al entrenar##vprec", &prec, precs, 4)) {
        st.voicePrecision = precKeys[prec];
        changed = true;
    }
    ImGui::SetItemTooltip("Automatica: precision mixta en GPU (bf16 si la tarjeta la admite, si no fp16) y fp32 en CPU. "
                          "La precision mixta gasta menos memoria y suele ir mas rapido.");
    if (dev != 1) {
        ImGui::SetNextItemWidth(170 * s);
        if (ImGui::SliderInt("VRAM maxima##vvram", &st.voiceVramPercent, 10, 100, "%d %%")) changed = true;
        ImGui::SetItemTooltip("Parte de la memoria de la GPU que puede usar el motor. Deja margen para la interfaz y "
                              "otros programas. Si se queda sin memoria al entrenar, divide el lote en trozos (hasta "
                              "3 reintentos) sin perder el ultimo punto de control.");
    }
    if (changed) {
        std::string err;
        saveSettings(st, err);
    }
#ifdef _WIN32
    if (vl.install.flavor != "cuda" && voice::cudaFlavorAvailable(vl.paths)) {
        bool nvidia = false;
        for (auto& g : listGpuAdapters()) nvidia = nvidia || isNvidia(g);
        if (nvidia) {
            ImGui::TextColored(vec(kViolet), "Este equipo tiene una GPU NVIDIA.");
            ImGui::SameLine();
            if (ImGui::SmallButton("Instalar motor GPU...")) {
                vl.installCuda = true;
                if (vl.python.ok)
                    vl.confirmInstall = true;
                else
                    app.voiceCheckPython();
            }
            ImGui::SetItemTooltip("Reinstala el motor con PyTorch para CUDA 13.2 (descarga de unos 2,3 GB). Necesita una GTX 16, "
                                    "RTX 20 o posterior.");
        }
    }
#endif
}

static void engineSection(App& app) {
    auto& vl = app.vl_;
    sectionTitle("Motor de conversion");
    if (!vl.installRead) app.voiceRefreshInstall();
    if (vl.installing) {
        progressBlock(app, "Instalando");
        if (ImGui::Button("Cancelar instalacion")) vl.cancel->store(true);
        return;
    }
    if (vl.install.installed && !vl.install.outdated) {
        const std::string dev = vl.install.device == "cuda"  ? std::string("GPU NVIDIA (CUDA)")
                                : vl.install.device == "mps" ? std::string("GPU Apple")
                                                             : std::string("CPU");
        statusLine(true, kYellow, "Instalado: PyTorch " + vl.install.torch + " en " + dev + ", Python " + vl.install.python +
                                      (vl.install.flavor == "cuda" ? " (motor GPU)." : " (motor CPU)."));
        if (ImGui::SmallButton("Reparar")) {
            if (vl.python.ok)
                vl.confirmInstall = true;
            else
                app.voiceCheckPython();
        }
        ImGui::SetItemTooltip("Vuelve a comprobar e instalar lo que falte.");
        ImGui::SameLine();
        if (ImGui::SmallButton("Desinstalar")) vl.confirmUninstall = true;
        ImGui::SameLine();
        if (ImGui::SmallButton("Abrir carpeta del motor")) platform::revealInFileManager(pathToUtf8(vl.paths.root));
        if (!vl.pythonChecked) app.voiceCheckPython();
        computeSection(app);
    } else {
        if (vl.install.outdated)
            statusLine(false, kYellow, "El motor instalado es de otra version: hay que actualizarlo.");
        else
            ImGui::TextWrapped("Para convertir voces hace falta el motor de IA local (se instala una vez). Funciona sin "
                               "internet despues de instalarlo y nunca envia tu audio a ningun servidor.");
        if (!vl.pythonChecked) {
            app.voiceCheckPython();
            ImGui::TextDisabled("Buscando Python...");
        } else if (!vl.python.ok) {
            statusLine(false, kYellow, vl.python.error);
            ImGui::TextWrapped("Instala Python 3.13 desde python.org (gratis; marca \"Add python.exe to PATH\") y "
                               "vuelve a comprobar.");
            if (ImGui::Button("Abrir python.org")) platform::openUrl("https://www.python.org/downloads/");
            ImGui::SameLine();
            if (ImGui::Button("Volver a comprobar")) {
                vl.pythonChecked = false;
                app.voiceCheckPython();
            }
        } else {
            statusLine(true, kYellow, "Python " + vl.python.version + " encontrado.");
            if (ImGui::Button(vl.install.outdated ? "Actualizar motor de voz..." : "Instalar motor de voz..."))
                vl.confirmInstall = true;
        }
    }
    if (!vl.installError.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, vec(kRed));
        ImGui::TextWrapped("%s", vl.installError.c_str());
        ImGui::PopStyleColor();
    }
}

static void confirmDialogs(App& app) {
    auto& vl = app.vl_;
    const float s = app.uiScale();
    if (vl.confirmInstall) {
        ImGui::OpenPopup("Instalar motor de voz");
        vl.confirmInstall = false;
    }
    ImGui::SetNextWindowSize(ImVec2(app.dialogWidth(520), 0), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Instalar motor de voz", nullptr, ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextWrapped("Se va a descargar e instalar, en una carpeta propia de SURGE STUDIO AI:");
        // Solo hay dos motores distintos donde existe una lista CUDA propia (Windows); en Linux PyPI ya trae CUDA.
        const bool twoFlavors = voice::cudaFlavorAvailable(vl.paths) &&
                                voice::requirementsFor(vl.paths, voice::Flavor::Cuda) != vl.paths.requirements;
        if (!twoFlavors) vl.installCuda = false;
        if (twoFlavors) {
            ImGui::TextUnformatted("Tipo de motor:");
            ImGui::SameLine();
            if (ImGui::RadioButton("CPU (todos los equipos)", !vl.installCuda)) vl.installCuda = false;
            ImGui::SameLine();
            if (ImGui::RadioButton("GPU NVIDIA (CUDA)", vl.installCuda)) vl.installCuda = true;
            if (vl.installCuda)
                ImGui::TextColored(vec(kYellow), "El motor GPU necesita una NVIDIA GTX 16, RTX 20 o posterior (capacidad "
                                                 "CUDA 7.5+) con un driver compatible con CUDA 13.2. Descarga unos 2,3 GB.");
        }
        ImGui::Bullet();
        ImGui::TextWrapped("%s", vl.installCuda ? "PyTorch para CUDA (de download.pytorch.org) y las bibliotecas CUDA de NVIDIA, NumPy, SciPy, faiss y einops (versiones fijadas, desde PyPI). El modelo de separacion de pistas (HTDemucs, unos 80 MB) se baja aparte la primera vez que separes." : "PyTorch, NumPy, SciPy, faiss y einops (versiones fijadas, desde PyPI). El modelo de separacion de pistas (HTDemucs, unos 80 MB) se baja aparte la primera vez que separes.");
        ImGui::Bullet();
        ImGui::TextWrapped("Modelos base HuBERT y RMVPE (unos 360 MB, de Hugging Face, licencia MIT), con su huella "
                           "SHA-256 comprobada.");
        ImGui::TextWrapped("Ocupara entre 1 y 6 GB segun el sistema y puede tardar varios minutos. No se modifica tu "
                           "Python ni nada fuera de esta carpeta:");
        ImGui::PushStyleColor(ImGuiCol_Text, vec(kTextOff));
        ImGui::TextWrapped("%s", pathToUtf8(vl.paths.root).c_str());
        ImGui::PopStyleColor();
        ImGui::TextWrapped("Despues, la conversion funciona sin internet. Tu audio y tus modelos no salen de este equipo.");
        ImGui::Spacing();
        if (ImGui::Button("Instalar", ImVec2(120 * s, 0))) {
            app.voiceStartInstall();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancelar", ImVec2(120 * s, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (vl.confirmUninstall) {
        ImGui::OpenPopup("Desinstalar motor de voz");
        vl.confirmUninstall = false;
    }
    if (ImGui::BeginPopupModal("Desinstalar motor de voz", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Se borrara la carpeta del motor (entorno de Python y modelos base).");
        ImGui::TextUnformatted("Tus modelos de voz, proyectos y audios convertidos NO se tocan.");
        if (ImGui::Button("Desinstalar", ImVec2(120 * s, 0))) {
            std::string err;
            if (voice::uninstallEngine(vl.paths, err))
                app.toast("Motor de voz desinstalado", kText2, 5);
            else
                app.toast(err, kRed, 8);
            app.voiceRefreshInstall();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancelar", ImVec2(120 * s, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

static void modelsSection(App& app) {
    auto& vl = app.vl_;
    sectionTitle("Modelos de voz");
    fs::path dir = modelsDirectory();
    std::error_code ec;
    const bool exists = fs::exists(dir, ec);
    if (!exists) {
        if (ImGui::SmallButton("Crear carpeta de modelos")) {
            fs::create_directories(dir, ec);
            if (ec) app.toast("No se pudo crear la carpeta: " + ec.message(), kRed);
        }
    } else if (ImGui::SmallButton("Abrir carpeta")) {
        platform::revealInFileManager(pathToUtf8(dir));
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", pathToUtf8(dir).c_str());
    std::vector<fs::path> models, indexes;
    if (exists)
        for (auto& e : fs::directory_iterator(dir, ec)) {
            const std::string x = lowerExt(e.path());
            if (x == ".pth" || x == ".surgevoice") models.push_back(e.path());
            if (x == ".index") indexes.push_back(e.path());
        }
    std::sort(models.begin(), models.end());
    std::sort(indexes.begin(), indexes.end());
    if (models.empty()) {
        ImGui::TextWrapped("Entrena uno en la pestana Entrenar, o copia aqui tus modelos de voz (.surgevoice, o .pth de "
                           "RVC v1/v2 con sus indices .index). Solo voces propias o con permiso de su dueno.");
        return;
    }
    for (auto& m : models) {
        const std::string path = pathToUtf8(m);
        std::error_code e2;
        const auto size = fs::file_size(m, e2);
        if (ImGui::Selectable((pathToUtf8(m.filename()) + "##" + path).c_str(), vl.model == path)) {
            vl.model = path;
            vl.index = lowerExt(m) == ".surgevoice" ? std::string() : voice::guessIndexFor(m);
            if (!vl.inspect.count(path)) app.voiceInspect(path);
        }
        ImGui::SameLine(std::max(ImGui::GetContentRegionAvail().x - 60 * app.uiScale(), 10.0f));
        ImGui::TextDisabled("%s", formatBytes(e2 ? 0 : size).c_str());
    }
    if (vl.model.empty()) return;
    // Datos del modelo elegido (leido por el motor con carga segura).
    if (vl.inspecting.count(vl.model)) {
        ImGui::TextDisabled("Leyendo el modelo...");
    } else if (auto it = vl.inspect.find(vl.model); it != vl.inspect.end()) {
        const json& j = it->second;
        if (j.contains("error")) {
            statusLine(false, kRed, j.value("error", std::string()));
        } else {
            const int sr = j.value("sample_rate", 0);
            const std::string d = "RVC " + j.value("version", std::string("?")) + " - " + std::to_string(sr / 1000) +
                                  " kHz - " + (j.value("f0", false) ? "con entonacion" : "sin entonacion");
            statusLine(true, kYellow, d);
            const std::string info = j.value("info", std::string());
            if (!info.empty()) ImGui::TextDisabled("%s", info.c_str());
            if (j.contains("surgevoice") && j["surgevoice"].is_object()) {
                const json& sv = j["surgevoice"];
                const json c = sv.value("consent", json::object());
                const json tr = sv.value("training", json::object());
                std::string who = sv.value("creator", std::string());
                ImGui::TextDisabled("Creado por %s  -  %d epocas  -  %s", who.empty() ? "(sin nombre)" : who.c_str(),
                                    tr.value("epochs", 0),
                                    c.value("own_voice", false)    ? "declarada como voz propia"
                                    : c.value("authorized", false) ? "declarada con autorizacion de su dueno"
                                                                   : "sin declaracion de permiso");
            }
            if (j.contains("index") && j["index"].is_object() && j["index"].contains("compatible") &&
                !j["index"].value("compatible", true))
                statusLine(false, kYellow, "El indice que lo acompana no es de este tipo de modelo.");
        }
    } else if (vl.install.installed && !vl.install.outdated) {
        app.voiceInspect(vl.model);
    } else {
        ImGui::TextDisabled("Instala el motor para leer los datos del modelo.");
    }
    // Indice.
    if (lowerExt(pathFromUtf8(vl.model)) == ".surgevoice") {
        bool embedded = false;
        if (auto it = vl.inspect.find(vl.model); it != vl.inspect.end() && it->second.contains("index"))
            embedded = it->second["index"].is_object() && it->second["index"].value("embedded", false);
        ImGui::TextDisabled(embedded ? "Indice incluido en el modelo." : "Este modelo no trae indice.");
        return;
    }
    const std::string cur = vl.index.empty() ? "Sin indice" : pathToUtf8(pathFromUtf8(vl.index).filename());
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##index", ("Indice: " + cur).c_str())) {
        if (ImGui::Selectable("Sin indice", vl.index.empty())) vl.index.clear();
        for (auto& ix : indexes) {
            const std::string p = pathToUtf8(ix);
            if (ImGui::Selectable(pathToUtf8(ix.filename()).c_str(), vl.index == p)) vl.index = p;
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("El indice acerca el timbre al de las grabaciones de entrenamiento. Debe ser del mismo modelo.");
}

static void convertSection(App& app) {
    auto& vl = app.vl_;
    auto& pr = vl.params;
    const float s = app.uiScale();
    sectionTitle("Convertir un clip");
    const Clip* clip = app.project_.findClip(app.selectedClip_);
    if (clip) {
        const int ti = edit::trackIndexOfClip(app.project_, clip->id);
        ImGui::Text("Clip: %s", clip->name.c_str());
        ImGui::TextDisabled("Pista \"%s\" - %s", ti >= 0 ? app.project_.tracks[size_t(ti)].name.c_str() : "?",
                            formatTime(double(clip->length) / std::max(1, app.project_.sampleRate)).c_str());
    } else {
        ImGui::TextDisabled("Selecciona en la Playlist el clip de voz que quieres convertir.");
    }
    const float lw = app.narrowScreen() ? 0.0f : 170.0f;
    auto label = [&](const char* t) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(t);
        if (lw > 0) ImGui::SameLine(lw * s);
        ImGui::SetNextItemWidth(-1);
    };
    int st = int(std::lround(pr.transpose));
    label("Transposicion");
    if (ImGui::SliderInt("##tr", &st, -24, 24, st == 0 ? "0 semitonos" : "%+d semitonos")) pr.transpose = st;
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) pr.transpose = 0;
    ImGui::SetItemTooltip("Sube o baja la entonacion. +12 = una octava arriba (de voz grave a aguda suele ir entre +5 "
                          "y +12). Clic derecho: 0.");
    float ir = float(pr.indexRate);
    label("Fuerza del indice");
    pr.embeddedIndex = false;
    if (auto it = vl.inspect.find(vl.model); it != vl.inspect.end() && it->second.contains("index") &&
        it->second["index"].is_object())
        pr.embeddedIndex = it->second["index"].value("embedded", false);
    ImGui::BeginDisabled(vl.index.empty() && !pr.embeddedIndex);
    if (ImGui::SliderFloat("##ir", &ir, 0.0f, 1.0f, "%.2f")) pr.indexRate = ir;
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Mas alto = timbre mas parecido al entrenamiento (tambien marca mas los defectos del dataset).");
    float prot = float(pr.protect);
    label("Proteger consonantes");
    if (ImGui::SliderFloat("##pt", &prot, 0.0f, 0.5f, prot >= 0.5f ? "Apagado" : "%.2f")) pr.protect = prot;
    ImGui::SetItemTooltip("Conserva las consonantes y respiraciones originales (tramos sin entonacion). Mas bajo = mas "
                          "proteccion; 0,5 = apagado.");
    float rm = float(pr.rmsMix);
    label("Volumen del modelo");
    if (ImGui::SliderFloat("##rm", &rm, 0.0f, 1.0f, "%.2f")) pr.rmsMix = rm;
    ImGui::SetItemTooltip("0 = la conversion sigue la dinamica de tu toma; 1 = la dinamica que genere el modelo.");
    int speakers = 1;
    if (auto it = vl.inspect.find(vl.model); it != vl.inspect.end() && !it->second.contains("error"))
        speakers = it->second.value("speakers", 1);
    if (speakers > 1) {
        label("Voz del modelo (id)");
        ImGui::SliderInt("##sp", &pr.speaker, 0, speakers - 1);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("El archivo reserva hueco para %d voces. Los modelos entrenados con una sola persona\n"
                              "casi siempre usan solo la 0. Clic derecho: volver a 0.",
                              speakers);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) pr.speaker = 0;
    } else {
        pr.speaker = 0;
    }
    if (!vl.model.empty()) {
        bool ok = vl.consent.count(vl.model) > 0;
        if (ImGui::Checkbox("Es mi voz o tengo permiso de su dueno para usarla", &ok)) {
            if (ok)
                vl.consent.insert(vl.model);
            else
                vl.consent.erase(vl.model);
        }
    }
    ImGui::Spacing();
    if (vl.converting) {
        progressBlock(app, "Convirtiendo");
        if (ImGui::Button("Cancelar conversion")) vl.cancel->store(true);
    } else {
        const char* why = nullptr;
        bool modelBad = false;
        if (auto it = vl.inspect.find(vl.model); it != vl.inspect.end() && it->second.contains("error")) modelBad = true;
        if (!vl.install.installed || vl.install.outdated)
            why = "Instala primero el motor de conversion";
        else if (vl.installing)
            why = "Esperando a la instalacion";
        else if (vl.model.empty())
            why = "Elige un modelo de voz";
        else if (modelBad)
            why = "El modelo elegido no se puede usar";
        else if (!vl.consent.count(vl.model))
            why = "Confirma que tienes permiso para usar esa voz";
        else if (!clip)
            why = "Selecciona un clip en la Playlist";
        ImGui::BeginDisabled(why != nullptr);
        if (ImGui::Button("Convertir clip", ImVec2(160 * s, 0))) app.voiceStartConvert();
        ImGui::EndDisabled();
        if (why) {
            if (!app.narrowScreen()) ImGui::SameLine();
            ImGui::TextDisabled("%s", why);
        }
    }
    if (!vl.lastError.empty() && !vl.converting) {
        ImGui::PushStyleColor(ImGuiCol_Text, vec(kRed));
        ImGui::TextWrapped("%s", vl.lastError.c_str());
        ImGui::PopStyleColor();
    }
    const Track* a = app.project_.findTrack(vl.abOriginal);
    const Track* b = app.project_.findTrack(vl.abConverted);
    if (a && b) {
        ImGui::Spacing();
        const bool hearingOriginal = !a->mute && b->mute;
        if (ImGui::Button(hearingOriginal ? "A/B: escuchar la convertida" : "A/B: escuchar la original", ImVec2(220 * s, 0)))
            app.voiceToggleAB();
        ImGui::SetItemTooltip("Silencia una pista y activa la otra (se puede deshacer). Comando: voice.ab");
        ImGui::TextDisabled("\"%s\"  /  \"%s\"", a->name.c_str(), b->name.c_str());
    }
}

void drawVoiceLab(App& app) {
    if (!ImGui::Begin("Voice Lab###voicelab", &app.showVoiceLab_)) {
        ImGui::End();
        return;
    }
    ImGui::PushFont(fonts().title);
    ImGui::TextColored(vec(kVioletHi), "SURGE VOICE LAB");
    ImGui::PopFont();
    ImGui::TextDisabled("Convierte y entrena voces propias o autorizadas, siempre en local.");
    ImGui::Separator();
    if (platform::kIsWeb) {
        ImGui::TextWrapped("La conversion de voz necesita el motor de IA local (Python y PyTorch), que no puede "
                           "funcionar dentro del navegador. Usala en la version para Windows.");
        ImGui::Spacing();
        pendingBadge("Conversion de voz en el navegador");
        pendingBadge("Entrenamiento de modelos de voz en el navegador (en la app de PC si esta)");
        ImGui::End();
        return;
    }
    app.voiceEnsurePaths();
    engineSection(app);
    ImGui::Separator();
    if (ImGui::BeginTabBar("##vltabs")) {
        if (ImGui::BeginTabItem("Convertir")) {
            modelsSection(app);
            ImGui::Separator();
            convertSection(app);
            ImGui::EndTabItem();
        }
        ImGuiTabItemFlags trainFlags = app.vt_.selectTab ? ImGuiTabItemFlags_SetSelected : 0;
        app.vt_.selectTab = false;
        if (ImGui::BeginTabItem(app.vt_.busy == "train" ? "Entrenar (en curso)###entrenar" : "Entrenar###entrenar",
                                nullptr, trainFlags)) {
            drawVoiceTrain(app);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::Separator();
    sectionTitle("Pendiente");
    pendingBadge("Motor GPU NVIDIA: sin probar todavia en una GPU real");
    pendingBadge("Conversion en tiempo real mientras se graba");
    confirmDialogs(app);
    ImGui::End();
}

}  // namespace surge
