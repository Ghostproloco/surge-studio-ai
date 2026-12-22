// Separacion de pistas (fase 8): voz, bateria, bajo y otros a partir de un clip.
//
// Usa el motor de IA local de Voice Lab (proceso de Python aparte) con el modelo
// HTDemucs (codigo MIT incluido en ai_worker). El modelo se baja la primera vez del
// servidor oficial y se comprueba su huella SHA-256 antes de cargarlo (sin codigo).
// El audio nunca sale del ordenador. Cada parte va a una pista nueva debajo de la del
// clip; el clip original se silencia (deshacer incluido) y no se modifica.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <system_error>

#include "dsp/analysis/peak_cache.h"
#include "engine/audio/media_decoder.h"
#include "json.hpp"
#include "services/export/wav_writer.h"
#include "services/projects/project_io.h"
#include "services/util/paths.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;
using json = nlohmann::json;

static voice::ProcessRunner stemsRunner() {
    return [](const std::vector<std::string>& args, const std::function<void(const std::string&)>& onLine,
              const std::atomic<bool>* cancel, int& exitCode, int timeoutMs) {
        return platform::runProcessStreaming(args, onLine, cancel, exitCode, timeoutMs);
    };
}

void App::stemsOpen(const std::string& clipId) {
    if (const Clip* c = project_.findClip(clipId); c && c->midi) {
        toast("Separar pistas es para audio; este es un clip MIDI", kYellow, 5);
        return;
    }
    showStems_ = true;
    if (!clipId.empty()) stems_.clipId = clipId;
}

void App::stemsStart() {
    if (platform::kIsWeb || stems_.running) return;
    voiceEnsurePaths();
    voiceRefreshInstall();
    if (!vl_.install.installed || vl_.install.outdated || vl_.installing) {
        toast("Hace falta el motor de IA de Voice Lab (instálalo o actualízalo desde Voice Lab)", kYellow, 8);
        showVoiceLab_ = true;
        return;
    }
    const Clip* clip = project_.findClip(stems_.clipId);
    if (!clip) {
        toast("Elige en la Playlist el clip que quieres separar", kYellow, 6);
        return;
    }
    auto item = pool_.get(clip->mediaId);
    if (!item || !item->buffer) {
        toast("El audio de ese clip no está cargado", kYellow, 6);
        return;
    }
    const int ti = edit::trackIndexOfClip(project_, clip->id);
    const std::string trackName = ti >= 0 ? project_.tracks[size_t(ti)].name : "Pista";
    fs::path dir = !projectDir().empty()
                       ? pathFromUtf8(projectDir()) / "Audio" / "Stems"
                       : (settings_.projectsDir.empty() ? defaultDocumentsDirectory() : pathFromUtf8(settings_.projectsDir)) /
                             "Pistas separadas";
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        toast("No se pudo crear la carpeta " + pathToUtf8(dir) + ": " + ec.message(), kRed, 10);
        return;
    }
    std::string base = pathToUtf8(pathFromUtf8(clip->name).stem());
    base = sanitizeFileName(base.empty() ? trackName : base);
    const fs::path in = vl_.paths.tmp / ("separar_" + newId() + ".wav");

    stems_.running = true;
    stems_.lastError.clear();
    stems_.runClip = clip->id;
    stems_.prog = std::make_shared<VoiceProgress>();
    stems_.cancel = std::make_shared<std::atomic<bool>>(false);
    auto prog = stems_.prog;
    auto cancel = stems_.cancel;
    const voice::Paths paths = vl_.paths;
    const int sr = project_.sampleRate;
    const auto src = item->buffer;
    const int64_t offset = std::clamp<int64_t>(clip->offset, 0, src->frames);
    const int64_t length = std::min<int64_t>(clip->length, src->frames - offset);
    const std::string clipId = clip->id;
    const bool two = stems_.twoStems;
    const std::string outDir = pathToUtf8(dir);

    const voice::ComputePrefs compute = voiceCompute();
    jobs_.submit("Separando pistas", [=, this](Job& job) -> std::function<void()> {
        auto fail = [&](const std::string& msg) -> std::function<void()> {
            std::error_code e2;
            fs::remove(in, e2);
            return [this, msg]() {
                stems_.running = false;
                stems_.lastError = msg == "Cancelado" ? "" : msg;
                toast(msg == "Cancelado" ? "Separación cancelada" : "Separación fallida: " + msg,
                      msg == "Cancelado" ? kText2 : kRed, 8);
            };
        };
        // 1. Tramo exacto del clip (sin ganancia ni fundidos).
        if (length <= 0) return fail("El clip está vacío");
        {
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
        }
        // 2. Separacion en el proceso de Python.
        auto onProg = [&](const voice::WorkerEvent& ev) {
            if (ev.event == "notice") postNotice(ev.message);
            if (ev.event != "progress") return;
            std::lock_guard<std::mutex> lk(prog->m);
            prog->text = ev.stage;
            prog->line = ev.message;
            prog->frac = ev.value * 0.95;
            job.progress.store(prog->frac);
            if (job.cancel.load()) cancel->store(true);
        };
        json sreq = voice::makeSeparateRequest(paths, pathToUtf8(in), outDir, base, two);
        voice::applyCompute(sreq, compute, false);
        auto r = voice::runWorker(paths, stemsRunner(), "separate", sreq, onProg, cancel.get());
        std::error_code e;
        fs::remove(in, e);
        if (!r.ok) return fail(r.cancelled ? "Cancelado" : r.error);
        std::vector<voice::StemFile> files;
        if (!voice::parseStemFiles(r.result, files)) return fail("El motor no devolvió las pistas separadas");
        // 3. Cargar las partes.
        {
            std::lock_guard<std::mutex> lk(prog->m);
            prog->text = "Cargando las pistas";
            prog->line.clear();
        }
        struct Loaded {
            voice::StemFile file;
            MediaInfo info;
            std::shared_ptr<AudioBuffer> buf;
        };
        std::vector<Loaded> loaded;
        for (auto& f : files) {
            Loaded l;
            l.file = f;
            std::string err;
            l.buf = decodeMedia(pathFromUtf8(f.path), sr, err, nullptr, &l.info);
            if (!l.buf) return fail("No se pudo leer " + f.path + ": " + err);
            loaded.push_back(std::move(l));
        }
        job.progress.store(1.0);
        const std::string device = r.result.value("device", std::string("cpu"));
        return [=, this]() {
            stems_.running = false;
            std::vector<std::shared_ptr<MediaItem>> media;
            double maxPeak = 0.0;
            for (auto& l : loaded) {
                auto m = std::make_shared<MediaItem>();
                m->id = newId();
                m->path = l.file.path;
                m->name = pathToUtf8(pathFromUtf8(l.file.path).filename());
                m->info = l.info;
                m->buffer = l.buf;
                m->peaks = std::make_shared<PeakCache>(l.buf);
                pool_.add(m);
                media.push_back(m);
                maxPeak = std::max(maxPeak, l.file.peak);
            }
            const Clip* still = project_.findClip(clipId);
            const int srcTi = still ? edit::trackIndexOfClip(project_, clipId) : -1;
            if (!still || srcTi < 0) {
                toast("El clip original ya no existe; las pistas separadas están en " + outDir, kYellow, 12);
                return;
            }
            const std::string srcTrackName = project_.tracks[size_t(srcTi)].name;
            std::vector<edit::StemToPlace> place;
            for (size_t i = 0; i < loaded.size(); ++i)
                place.push_back({media[i].get(), srcTrackName + " - " + loaded[i].file.label,
                                 trackRoleFromString(voice::stemRoleKey(loaded[i].file.stem))});
            beginEdit("Separar pistas");
            auto placed = edit::addSeparatedStems(project_, clipId, place, true);
            endEdit();
            platform::persistStorage();
            if (placed.empty()) {
                toast("No se pudieron colocar las pistas; están en " + outDir, kYellow, 12);
                return;
            }
            stems_.lastTracks.clear();
            for (auto& pl : placed) stems_.lastTracks.push_back(pl.trackId);
            stems_.lastSource = clipId;
            selectedTrack_ = placed.front().trackId;
            selectedClip_ = placed.front().clipId;
            multiSel_.clear();
            char b[200];
            std::snprintf(b, sizeof b, "%d pistas separadas (%s). El clip original queda en silencio.", int(placed.size()),
                          device == "cuda" ? "GPU" : device.c_str());
            toast(b, kGreen, 10);
            if (maxPeak > 1.0)
                toast("Alguna pista separada pasa de 0 dBFS (pico " + formatDb(float(20 * std::log10(maxPeak))) +
                          "): baja la ganancia del clip o el fader.",
                      kYellow, 10);
        };
    }, [this](const std::string& why) { stems_.running = false, stems_.lastError = why; });
}

void drawStems(App& app) {
    auto& S = app.stems_;
    const float s = app.uiScale();
    if (!ui::beginTool("Separar pistas###stems", &app.showStems_, ImVec2(480 * s, 360 * s), ui::Icon::Scissors)) {
        ImGui::End();
        return;
    }
    ImGui::TextColored(ImColor(col(kCyan)), "Separar pistas");
    ImGui::TextWrapped("Divide una canción mezclada en voz, batería, bajo y el resto (o voz y acompañamiento) con IA local. "
                       "Cada parte va a una pista nueva debajo; el clip original se silencia y no se modifica.");
    if (platform::kIsWeb) {
        ImGui::Spacing();
        ImGui::TextColored(ImColor(col(kYellow)), "Solo en la app de escritorio.");
        ImGui::TextWrapped("La separación usa el motor de IA local (PyTorch), que no funciona en el navegador.");
        ImGui::End();
        return;
    }
    ImGui::Separator();
    if (!S.running && app.hasProject_ && !app.selectedClip_.empty()) S.clipId = app.selectedClip_;
    const Clip* c = app.hasProject_ ? app.project_.findClip(S.running ? S.runClip : S.clipId) : nullptr;
    if (!c) {
        ImGui::TextWrapped("Elige un clip en la Playlist (o clic derecho en el clip > Separar pistas).");
    } else {
        ImGui::Text("Clip:");
        ImGui::SameLine();
        ImGui::TextColored(ImColor(col(kText)), "%s", c->name.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("(%.1f s)", double(c->length) / std::max(1, app.project_.sampleRate));
    }
    ImGui::Spacing();
    ImGui::BeginDisabled(S.running);
    if (ImGui::RadioButton("4 pistas: voz, batería, bajo y otros", !S.twoStems)) S.twoStems = false;
    if (ImGui::RadioButton("2 pistas: voz y acompañamiento", S.twoStems)) S.twoStems = true;
    ImGui::EndDisabled();
    ImGui::Spacing();

    auto& vl = app.vl_;
    if (!vl.installRead) app.voiceRefreshInstall();
    const bool engineOk = vl.install.installed && !vl.install.outdated && !vl.installing;
    if (!engineOk) {
        ImGui::PushStyleColor(ImGuiCol_Text, col(kYellow));
        ImGui::TextWrapped(vl.installing ? "El motor de IA se está instalando (Voice Lab)."
                           : vl.install.outdated
                               ? "El motor de IA instalado es de otra versión: actualízalo en Voice Lab (Reparar)."
                               : "Hace falta el motor de IA local de Voice Lab (se instala una vez).");
        ImGui::PopStyleColor();
        if (ImGui::Button("Abrir Voice Lab")) app.showVoiceLab_ = true;
    }
    if (S.running) {
        auto prog = S.prog;
        std::string text, line;
        double frac = 0;
        if (prog) {
            std::lock_guard<std::mutex> lk(prog->m);
            text = prog->text;
            line = prog->line;
            frac = prog->frac;
        }
        ImGui::ProgressBar(float(frac), ImVec2(-1, 0), "");
        ImGui::TextWrapped("%s", text.empty() ? "Preparando" : text.c_str());
        if (!line.empty() && line != text) ImGui::TextDisabled("%s", line.c_str());
        if (ImGui::Button("Cancelar") && S.cancel) S.cancel->store(true);
    } else {
        ImGui::BeginDisabled(!engineOk || !c);
        if (ui::primaryButton("Separar", ImVec2(160 * s, 0))) {
            if (voice::stemsModelPresent(vl.paths))
                app.stemsStart();
            else
                ImGui::OpenPopup("Descargar modelo de separación");
        }
        ImGui::EndDisabled();
        ImGui::SetNextWindowSize(ImVec2(520 * s, 0), ImGuiCond_Appearing);
        if (ImGui::BeginPopupModal("Descargar modelo de separación", nullptr, ImGuiWindowFlags_NoResize)) {
            ImGui::TextWrapped("Para separar pistas hace falta el modelo HTDemucs (unos 80 MB). SURGE STUDIO AI no lo incluye: "
                               "se descarga una vez del servidor oficial de Demucs (dl.fbaipublicfiles.com) y se comprueba "
                               "su huella SHA-256. Tu audio no se envía a ningún sitio.");
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, col(kYellow));
            ImGui::TextWrapped("Licencia del modelo: el código de Demucs es MIT, pero su autor indica que la licencia de los "
                               "pesos no está clara, porque parte de los datos de entrenamiento (MUSDB) solo se podían usar "
                               "para investigación. Antes de publicar o vender música hecha con pistas separadas, comprueba "
                               "que tienes derecho a usarlas.");
            ImGui::PopStyleColor();
            ImGui::Spacing();
            if (ImGui::Button("Descargar y separar", ImVec2(180 * s, 0))) {
                ImGui::CloseCurrentPopup();
                app.stemsStart();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancelar", ImVec2(120 * s, 0))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        if (!S.lastError.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, col(kRed));
            ImGui::TextWrapped("Último error: %s", S.lastError.c_str());
            ImGui::PopStyleColor();
        }
    }
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, col(kTextOff));
    ImGui::TextWrapped("La primera vez se descarga el modelo HTDemucs (unos 80 MB) del servidor oficial de Demucs y se "
                       "comprueba su huella. Tu audio nunca sale del ordenador. En CPU tarda aprox. lo que dura la "
                       "canción; con GPU NVIDIA, mucho menos. Licencia de los pesos del modelo: no está clara "
                       "(ver LICENSES.md).");
    ImGui::PopStyleColor();
    ImGui::End();
}

}  // namespace surge
