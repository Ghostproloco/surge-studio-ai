// Voice Lab: ventana y motor local de voz.
//
// - Voces (voice_library_panel.cpp): una ficha por voz, con su permiso.
// - Convertir (voice_convert_panel.cpp): estilo, tono, prueba corta y conversion del clip o de la pista.
// - Entrenar (voice_train_panel.cpp).
// - Motor (aqui): entorno de Python aislado con paquetes fijados y modelos base verificados por SHA-256. Se
//   instala SOLO cuando la persona lo confirma. Los modelos se leen con carga segura (sin codigo).
#include <algorithm>
#include <utility>
#include <cmath>
#include <system_error>

#include "engine/audio/media_decoder.h"
#include "services/voice/own_python.h"
#include "json.hpp"
#include "services/export/wav_writer.h"
#include "services/projects/project_io.h"
#include "services/settings/settings.h"
#include "services/util/paths.h"
#include "services/util/sysinfo.h"
#include "ui/app.h"
#include "ui/beat/beat_ui.h"
#include "services/util/gpu_detect.h"
#include "ui/components/widgets.h"
#include "ui/mobile/phone.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"
#include "ui/voice_lab/voice_ui.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;
using json = nlohmann::json;

void App::voiceEnsurePaths() {
    if (vl_.pathsReady) return;
    vl_.paths = voice::makePaths(voiceEngineDirectory(), pathFromUtf8(baseDir_));
    vl_.pathsReady = true;
}

void App::voiceRefreshInstall() {
    voiceEnsurePaths();
    vl_.install = voice::readInstallState(vl_.paths);
    vl_.installRead = true;
#ifdef _WIN32   // en los demás hay un solo motor, que ya sabe usar la tarjeta
    const auto cards = listGpuAdapters();
    vl_.hasCard = voice::cudaFlavorAvailable(vl_.paths) && std::any_of(cards.begin(), cards.end(), [](const GpuAdapter& g) { return isNvidia(g) && !tooOldForCuda(g.name); });
#endif
}

bool App::voiceOnlyCpu() const { return vl_.hasCard && vl_.install.installed && vl_.install.flavor != "cuda" && !vl_.installing; }

void App::voiceAskCard() {
    vl_.installCuda = vl_.flavorChosen = true;
    if (voiceTrainingNow()) {
        vl_.cardAfterPause = true;
        voiceAutoPause();
        return void(toast("Se pausa, se instala el motor de tu tarjeta y sigue solo donde estaba. No tienes que hacer nada más.", kGreen, 10));
    }
    voiceAskInstall("entrenar");
}

voice::ComputePrefs App::voiceCompute() {
    beatui::ai::makeWay(*this);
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
        auto r = voice::runWorker(paths, voiceui::processRunner(), "hw", json::object(), nullptr, &job.cancel, 2 * 60 * 1000);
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
    }, [this](const std::string& why) {
        vl_.hw = {};
        vl_.hw.error = why;
        vl_.hwChecked = true;
        vl_.hwChecking = false;
    });
}

void App::voiceCheckPython() {
    if (vl_.pythonChecking || platform::kIsWeb) return;
    vl_.pythonChecking = true;
    jobs_.submit("Buscando Python", [this](Job& job) -> std::function<void()> {
        voice::PythonFound py = voice::findPython(voiceui::processRunner(), voiceEngineDirectory().parent_path());
        job.progress.store(1.0);
        return [this, py]() {
            vl_.python = py;
            vl_.pythonChecked = true;
            vl_.pythonChecking = false;
        };
    }, [this](const std::string&) { vl_.pythonChecked = true, vl_.pythonChecking = false; });
}

void App::voiceAskInstall(const char* after) {
    if (vl_.installing) return;
    vl_.wantInstall = true;
    vl_.afterInstall = after;
    if (!vl_.pythonChecked) voiceCheckPython();
}

void App::voiceStartInstall() {
    if (voiceTrainingNow()) return void(toast("Hay un entrenamiento en marcha: páusalo, instala el motor y dale a seguir. Lo hecho no se pierde.", kYellow, 9));
    if (vl_.converting) return void(toast("Espera a que termine la conversión.", kYellow, 6));
    if (lt_.installing || lt_.checking) return void(toast("Se están poniendo las herramientas de enlaces: espera un momento y vuelve a darle.", kYellow, 6));   // van en el mismo Python
    if (vl_.installing || !vl_.python.usable()) return;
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
        const ProgressMirror mirror([&] {   // al cerrar SURGE no se espera a que pip diga algo
            if (job.cancel.load()) cancel->store(true);
        });
        const bool ok = voice::installEngine(
            paths, py, voiceui::processRunner(),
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
        return [this, ok, err, flavor]() {
            vl_.installing = false;
            vl_.hwChecked = false;
            voiceRefreshInstall();
            const std::string after = std::exchange(vl_.afterInstall, {});
            const bool goOn = std::exchange(vl_.goOnAfter, false);   // se pausó un entrenamiento para esto: sigue solo, haya ido bien o no
            if (ok && flavor == "cuda" && vl_.install.device != "cuda") {
                toast("El motor está puesto, pero tu NVIDIA no se puede usar con el controlador que tienes: actualízalo en nvidia.com y reinicia. Mientras tanto irá con el procesador, mucho más despacio.", kYellow, 20);
                if (!after.empty()) vl_.wantTab = after;
            } else if (ok) {
                toast(after == "entrenar" ? "Motor de voz instalado. Ya puedes darle a «Entrenar la voz»." : "Motor de voz instalado. Elige un modelo y un clip para convertir.", kGreen, 8);
                if (!after.empty()) vl_.wantTab = after;
            } else {
                vl_.installError = err;
                toast(err == "Cancelado" ? "Instalación cancelada" : goOn && vl_.install.installed ? "No se pudo poner el motor de tu NVIDIA. Sigo con el de antes." : "No se pudo instalar el motor de voz", kYellow, 8);
            }
            voiceGoOn(goOn, err);
        };
    }, [this](const std::string& why) {
        vl_.installing = vl_.hwChecked = false;
        voiceRefreshInstall();
        vl_.installError = why;
        voiceGoOn(std::exchange(vl_.goOnAfter, false), why);
    });
}

void App::voiceSetSeparator(bool best) {
    settings_.voiceSeparator = best ? "best" : "light";
    std::string err;
    if (!saveSettings(settings_, err)) toast("No se pudieron guardar los ajustes: " + err, kYellow, 6);
}

// Un entrenamiento que se pausó para poner el motor de la tarjeta sigue solo. Si se ha quedado sin ninguno, hace falta la persona.
void App::voiceGoOn(bool goOn, const std::string& why) {
    if (!goOn || !va_.hasCur || va_.finished || va_.ask || va_.run != VoiceAuto::Run::None) return;
    if (vl_.install.installed) {
        voiceAutoStart(false);
        if (va_.run == VoiceAuto::Run::None && va_.startWhenKnown == VoiceAuto::Run::None) voiceCall("El motor de tu NVIDIA ya está, pero para seguir con la voz hay que mirar una cosa.", "Verla", kYellow);
        return;
    }
    voiceCall("No se pudo poner el motor de tu NVIDIA, y hay que instalar uno para seguir entrenando. " + why, "Verlo", kRed);
}

void App::voiceInspect(const std::string& model) {
    if (model.empty() || vl_.inspecting.count(model) || platform::kIsWeb) return;
    voiceEnsurePaths();
    if (!vl_.install.installed) return;
    vl_.inspecting.insert(model);
    const voice::Paths paths = vl_.paths;
    std::string index;
    for (const auto& c : vl_.voices)
        if (c.path == model) index = c.index;
    jobs_.submit("Leyendo modelo de voz", [this, paths, model, index](Job& job) -> std::function<void()> {
        const json req = {{"base_dir", pathToUtf8(paths.base)}, {"model", model}, {"index", index}};
        auto r = voice::runWorker(paths, voiceui::processRunner(), "inspect", req, nullptr, &job.cancel, 5 * 60 * 1000);
        job.progress.store(1.0);
        const json out = r.ok ? r.result : json{{"error", r.error}};
        return [this, model, out]() {
            vl_.inspecting.erase(model);
            for (const auto& c : vl_.voices) {
                if (c.path != model) continue;
                voice::VoiceCard next = c;
                next.info = out;
                voiceSaveCard(next);
                break;
            }
        };
    }, [this, model](const std::string&) { vl_.inspecting.erase(model); });
}

using voiceui::note;
using voiceui::status;
using voiceui::title;

// CPU o GPU, precision y reserva de VRAM. Los datos de la GPU son los que da PyTorch (comando "hw"); sin GPU
// utilizable se muestra CPU y no se inventa nada.
static void computeSection(App& app) {
    auto& vl = app.vl_;
    auto& st = app.settings_;
    const float s = app.uiScale();
    title("Procesador");
    if (!vl.hwChecked && !vl.hwChecking) app.voiceDetectHw();
    if (vl.hwChecking) {
        ImGui::TextDisabled("Mirando qué tiene este equipo...");
    } else if (vl.hwChecked) {
        status(vl.hw.gpu && vl.hw.supported, vl.hw.gpu ? kYellow : kText2, voice::describeHw(vl.hw));
        if (vl.hw.gpu && !vl.hw.driver.empty())
            ImGui::TextDisabled("Controlador NVIDIA %s, capacidad %s%s", vl.hw.driver.c_str(), vl.hw.capability.c_str(), vl.hw.bf16 ? ", bf16" : "");
        if (ui::smallButton("Volver a mirar")) vl.hwChecked = false;
    }
    bool changed = false;
    const float lw = app.narrowScreen() ? 0.0f : 190 * s;
    auto label = [&](const char* t) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(t);
        if (lw > 0) ImGui::SameLine(lw);
    };
    const char* devs[] = {"Automático", "CPU", "GPU NVIDIA"};
    const char* devKeys[] = {"auto", "cpu", "cuda"};
    int dev = st.voiceDevice == "cpu" ? 1 : (st.voiceDevice == "cuda" ? 2 : 0);
    label("Usar");
    if (segmented("vdev", &dev, devs, 3, std::min(ImGui::GetContentRegionAvail().x, 380 * s))) {
        st.voiceDevice = devKeys[dev];
        changed = true;
    }
    if (dev == 2 && vl.hwChecked && !vl.hw.gpu) note(kYellow, "No hay GPU utilizable: el motor avisará y no cambiará a CPU por su cuenta.");
    if (!vl.hwChecked || vl.hw.gpu || dev == 2) {  // lo que sigue solo sirve con una tarjeta gráfica
        const char* precs[] = {"Automática", "fp32 (exacta)", "fp16 (solo GPU)", "bf16"};
        const char* precKeys[] = {"auto", "fp32", "fp16", "bf16"};
        int prec = st.voicePrecision == "fp32" ? 1 : st.voicePrecision == "fp16" ? 2 : st.voicePrecision == "bf16" ? 3 : 0;
        label("Precisión al entrenar");
        ImGui::SetNextItemWidth(200 * s);
        if (ui::combo("##vprec", &prec, precs, 4)) {
            st.voicePrecision = precKeys[prec];
            changed = true;
        }
        ImGui::SetItemTooltip("Automática: la que mejor le va a cada tarjeta: bf16 en las RTX 30 y posteriores, fp16 en las RTX 20 y fp32 en las GTX 16 y en CPU.\n"
                              "La precisión mixta gasta menos memoria y suele ir más rápido.");
        if (dev != 1) {
            label("Memoria de la GPU");
            ImGui::SetNextItemWidth(200 * s);
            if (ui::sliderInt("##vvram", &st.voiceVramPercent, 10, 100, "%d %%")) changed = true;
            ImGui::SetItemTooltip("Parte de la memoria de la tarjeta que puede usar el motor. Si se queda corta al entrenar, divide el\n"
                                  "trabajo en trozos (hasta 3 reintentos) sin perder lo ya guardado.");
        }
    }
    const char* seps[] = {"La mejor", "La ligera"};
    int sep = st.voiceSeparator == "light" ? 1 : 0;
    label("Limpiar canciones");
    if (segmented("vsep", &sep, seps, 2, std::min(ImGui::GetContentRegionAvail().x, 260 * s))) {
        st.voiceSeparator = sep ? "light" : "best";
        changed = true;
    }
    ImGui::SetItemTooltip("Con qué se saca la voz de una canción para entrenar. La mejor (1,8 GB) quita también la reverb y los dobles;\n"
                          "la ligera (80 MB) va más rápida en un ordenador sin tarjeta, pero deja restos.");
    if (changed) {
        std::string err;
        saveSettings(st, err);
    }
#ifdef _WIN32
    if (vl.install.flavor != "cuda" && voice::cudaFlavorAvailable(vl.paths)) {
        bool nvidia = false;
        for (auto& g : listGpuAdapters()) nvidia = nvidia || (isNvidia(g) && !tooOldForCuda(g.name));
        if (nvidia) {
            ImGui::Spacing();
            ImGui::TextColored(vec(kVioletHi), "Este equipo tiene una GPU NVIDIA.");
            if (ImGui::Button("Instalar el motor para GPU...")) {
                vl.installCuda = true;
                if (vl.python.usable())
                    vl.confirmInstall = true;
                else
                    app.voiceCheckPython();
            }
            ImGui::SetItemTooltip("Reinstala el motor con PyTorch para CUDA 13.2 (descarga de unos 2,3 GB). Necesita una GTX 16, RTX 20 o posterior.");
        }
    }
#endif
}

static void engineTab(App& app) {
    auto& vl = app.vl_;
    title("Motor de voz");
    if (vl.installing) {
        std::string text, line;
        double frac = 0;
        int step = 0;
        if (vl.prog) {
            std::lock_guard<std::mutex> lk(vl.prog->m);
            text = vl.prog->text;
            line = vl.prog->line;
            frac = vl.prog->frac;
            step = vl.prog->step;
        }
        voiceui::progress((step > 0 ? "Paso " + std::to_string(step) + " de 4: " : std::string()) + (text.empty() ? "Instalando" : text), frac, line);
        if (ImGui::Button("Cancelar la instalación")) vl.cancel->store(true);
        return;
    }
    if (vl.install.installed && !vl.install.outdated) {
        const std::string dev = vl.install.device == "cuda" ? "GPU NVIDIA (CUDA)" : vl.install.device == "mps" ? "GPU Apple" : "CPU";
        status(true, kYellow, "Instalado y listo: PyTorch " + vl.install.torch + " en " + dev + ", Python " + vl.install.python +
                                  (vl.install.flavor == "cuda" ? " (motor GPU)." : " (motor CPU)."));
        dimText("Todo se hace en este equipo. Tu voz no se envía a ningún sitio.");
        if (ui::smallButton("Reparar")) {
            if (vl.python.usable())
                vl.confirmInstall = true;
            else
                app.voiceCheckPython();
        }
        ImGui::SetItemTooltip("Vuelve a comprobar el motor e instala lo que falte.");
        ImGui::SameLine();
        if (ui::smallButton("Desinstalar")) vl.confirmUninstall = true;
        ImGui::SameLine();
        if (ui::smallButton("Abrir la carpeta del motor")) platform::revealInFileManager(pathToUtf8(vl.paths.root));
        if (!vl.pythonChecked) app.voiceCheckPython();
        ImGui::Spacing();
        computeSection(app);
    } else {
        if (vl.install.outdated)
            status(false, kYellow, "El motor instalado es de otra versión de SURGE: hay que actualizarlo.");
        else
            ImGui::TextWrapped("Para convertir y entrenar voces hace falta el motor de IA. Se instala una vez, funciona sin internet y nunca "
                               "envía tu audio a ningún servidor.");
        ImGui::Spacing();
        if (!vl.pythonChecked) {
            app.voiceCheckPython();
            ImGui::TextDisabled("Buscando Python...");
        } else if (voiceui::needs(vl.python, vl.pythonChecked)) {
            if (vl.python.ok) status(true, kYellow, "Python " + vl.python.version + " encontrado.");
            if (primaryButton(vl.install.outdated ? "Actualizar el motor de voz..." : "Instalar el motor de voz...")) vl.confirmInstall = true;
        }
    }
    if (!vl.installError.empty()) note(kRed, vl.installError);
}

static void engineDialogs(App& app) {
    auto& vl = app.vl_;
    const float s = app.uiScale();
    if (vl.wantInstall && vl.pythonChecked) {
        vl.wantInstall = false;
        if (vl.python.usable() && voice::visualC() != voice::VisualC::Missing) vl.confirmInstall = true;
        else vl.wantTab = "motor";   // ahí se dice qué falta y cómo ponerlo
    }
    if (vl.confirmInstall) {
        // Con una tarjeta que sirva, el suyo: con el del procesador, entrenar una voz pasa de minutos a horas. El que ya hay se repara tal como es.
        if (!std::exchange(vl.flavorChosen, true)) {
            const auto cards = listGpuAdapters();
            vl.installCuda = vl.installCuda || (vl.install.installed ? vl.install.flavor == "cuda" : std::any_of(cards.begin(), cards.end(), [](const GpuAdapter& g) { return isNvidia(g) && !tooOldForCuda(g.name); }));
        }
        ImGui::OpenPopup("Instalar el motor de voz");
        vl.confirmInstall = false;
    }
    ImGui::SetNextWindowSize(ImVec2(app.dialogWidth(540), 0));
    if (ImGui::BeginPopupModal("Instalar el motor de voz", nullptr, ImGuiWindowFlags_NoSavedSettings)) {
        // Solo hay dos motores distintos donde existe una lista CUDA propia (Windows); en Linux PyPI ya trae CUDA.
        const bool twoFlavors = voice::cudaFlavorAvailable(vl.paths) &&
                                voice::requirementsFor(vl.paths, voice::Flavor::Cuda) != vl.paths.requirements;
        if (!twoFlavors) vl.installCuda = false;
        if (twoFlavors) {
            int kind = vl.installCuda ? 1 : 0;
            const char* kinds[] = {"CPU (cualquier equipo)", "GPU NVIDIA (mucho más rápido)"};
            if (segmented("tipo", &kind, kinds, 2)) vl.installCuda = kind == 1;
            if (vl.installCuda)
                note(kYellow, "Necesita una NVIDIA GTX 16, RTX 20 o posterior con un controlador compatible con CUDA 13.2. Descarga unos 2,3 GB.");
        }
        ImGui::TextWrapped("Se va a descargar e instalar en una carpeta propia de SURGE:");
        if (!vl.python.ok) {
            ImGui::Bullet();
            ImGui::TextWrapped("Python %s (15 MB), de su paquete oficial. No toca nada de Windows.", voice::ownPythonPackage().version.c_str());
        }
        ImGui::Bullet();
        ImGui::TextWrapped("%s", vl.installCuda
                                     ? "PyTorch para CUDA (de download.pytorch.org) con las bibliotecas de NVIDIA, NumPy, SciPy, faiss y einops, en versiones fijadas."
                                     : "PyTorch, NumPy, SciPy, faiss y einops, en versiones fijadas (de PyPI).");
        ImGui::Bullet();
        ImGui::TextWrapped("Los modelos base HuBERT y RMVPE (unos 360 MB, de Hugging Face, licencia MIT), con su huella comprobada.");
        ImGui::Bullet();
        ImGui::TextWrapped("Lo que saca la voz de una canción se baja la primera vez que lo uses: 1,8 GB el mejor, 80 MB el ligero.");
        ImGui::TextWrapped("Ocupará entre 1 y 6 GB según el sistema y puede tardar varios minutos. No se toca tu Python ni nada fuera de esta carpeta:");
        ImGui::PushStyleColor(ImGuiCol_Text, vec(kTextOff));
        ImGui::TextWrapped("%s", pathToUtf8(vl.paths.root).c_str());
        ImGui::PopStyleColor();
        ImGui::Spacing();
        if (primaryButton("Instalar", ImVec2(130 * s, 0))) {
            app.voiceStartInstall();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancelar", ImVec2(110 * s, 32 * s))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (vl.confirmUninstall) {
        ImGui::OpenPopup("Desinstalar el motor de voz");
        vl.confirmUninstall = false;
    }
    if (ImGui::BeginPopupModal("Desinstalar el motor de voz", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Se borra la carpeta del motor (Python propio y modelos base).");
        ImGui::TextUnformatted("Tus voces, proyectos y audios convertidos NO se tocan.");
        if (sideButton("Desinstalar", 120 * s)) {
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

void drawVoiceLab(App& app) {
    if (std::exchange(app.vl_.front, false)) ImGui::SetNextWindowFocus();
    if (!ui::beginPanel("Voice Lab###voicelab", &app.showVoiceLab_, ui::Icon::Spark)) {
        ImGui::End();
        return;
    }
    auto& vl = app.vl_;
    const float s = app.uiScale();
    if (platform::kIsWeb) {
        ImGui::PushFont(fonts().title);
        ImGui::TextUnformatted("Voice Lab");
        ImGui::PopFont();
        ImGui::TextWrapped("Convertir y entrenar voces necesita el motor de IA, que no cabe en un navegador. Está en SURGE para Windows; "
                           "los proyectos son los mismos en los dos sitios.");
        ImGui::End();
        return;
    }
    app.voiceEnsurePaths();
    if (!vl.installRead) app.voiceRefreshInstall();
    if (app.vt_.selectTab) vl.wantTab = "entrenar";
    app.vt_.selectTab = false;
    const bool ready = vl.install.installed && !vl.install.outdated;
    // Sin motor no hay nada que hacer en las otras pestañas: se dice arriba, con el botón que lo arregla.
    if (!ready && vl.wantTab.empty()) {
        const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + ImGui::GetContentRegionAvail().x, a.y + 46 * s);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(a, b, col(kYellow, 0.10f), 10 * s);
        dl->AddRect(a, b, col(kYellow, 0.35f), 10 * s);
        ImGui::SetCursorScreenPos(ImVec2(a.x + 12 * s, a.y + 8 * s));
        ImGui::BeginGroup();
        ImGui::AlignTextToFramePadding();
        std::string going = "Instalando el motor de voz";
        if (vl.installing && vl.prog) {
            const std::lock_guard<std::mutex> lk(vl.prog->m);
            going += ": " + std::to_string(int(vl.prog->frac * 100)) + " %";
        }
        const char* text = vl.installing ? going.c_str() : vl.install.outdated ? "Hay que actualizar el motor de voz." : "Falta instalar el motor de voz (una sola vez).";
        ImGui::TextUnformatted(fitText(text, b.x - a.x - 150 * s).c_str());
        ImGui::SameLine();
        ImGui::SetCursorScreenPos(ImVec2(b.x - 122 * s, a.y + 8 * s));
        if (ImGui::Button(vl.installing ? "Ver cómo va" : vl.install.outdated ? "Actualizar" : "Instalar", ImVec2(112 * s, 30 * s))) {
            if (vl.installing) vl.wantTab = "motor";
            else app.voiceAskInstall("");
        }
        ImGui::EndGroup();
        ImGui::SetCursorScreenPos(ImVec2(a.x, b.y + 8 * s));
        ImGui::Dummy(ImVec2(0, 0));
    }
    const std::string want = vl.wantTab;
    vl.wantTab.clear();
    if (ImGui::BeginTabBar("##vltabs")) {
        auto tab = [&](const char* label, const char* key) {
            return ImGui::BeginTabItem(label, nullptr, want == key ? ImGuiTabItemFlags_SetSelected : 0);
        };
        if (tab("Voces###voces", "voces")) {
            ImGui::BeginChild("##c");
            voiceui::libraryTab(app);
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (tab(vl.converting ? "Convertir (en marcha)###convertir" : "Convertir###convertir", "convertir")) {
            ImGui::BeginChild("##c");
            voiceui::convertTab(app);
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (tab(app.voiceTrainingNow() ? "Entrenar (en marcha)###entrenar" : app.va_.ask ? "Entrenar (te pregunta)###entrenar" : "Entrenar###entrenar", "entrenar")) {
            ImGui::BeginChild("##c");
            app.va_.manual || app.vt_.busy == "train" ? drawVoiceTrain(app) : voiceui::autoTab(app);
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (tab(vl.installing ? "Motor (instalando)###motor" : "Motor###motor", "motor")) {
            ImGui::BeginChild("##c");
            engineTab(app);
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    engineDialogs(app);
    ImGui::End();
}

}  // namespace surge
