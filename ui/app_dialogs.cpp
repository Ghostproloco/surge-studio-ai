// Dialogos: audio, exportacion, monitor, comandos, historial, recuperacion.
#include <cfloat>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "services/projects/fx_presets.h"
#include "dsp/analysis/loudness.h"
#include "services/projects/project_io.h"
#include "services/util/sysinfo.h"
#include "services/projects/templates.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"
#include "json.hpp"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;

void App::drawDialogs() {
    drawNewProjectDialog();
    drawFirstRun();
    drawAudioSettings();
    drawExportDialog();
    drawCommandPalette();
    drawAbout();
    drawQuitConfirm();
    drawPathPrompt();
    drawProjectList();
    drawSaveWorkspace();

    // Recuperacion tras cierre inesperado.
    if (!recoveryCandidate_.empty() && !showFirstRun_) ImGui::OpenPopup("Recuperar trabajo");
    if (ImGui::BeginPopupModal("Recuperar trabajo", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("La sesion anterior no se cerro correctamente.");
        ImGui::TextUnformatted("Hay un autoguardado de recuperacion disponible.");
        if (!recoveryOriginal_.empty()) ImGui::TextDisabled("Proyecto original: %s", recoveryOriginal_.c_str());
        ImGui::TextDisabled("El archivo original no se ha modificado.");
        ImGui::Separator();
        if (ImGui::Button("Recuperar")) {
            std::string orig = recoveryOriginal_;
            if (openProject(recoveryCandidate_)) {
                projectFile_ = orig;  // al guardar se escribe en el proyecto original
                dirty_ = true;
                toast("Trabajo recuperado. Revisa y guarda (Ctrl+S).", kGreen, 8);
            }
            recoveryCandidate_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Descartar")) {
            std::error_code ec;
            fs::rename(pathFromUtf8(recoveryCandidate_),
                       configDirectory() / "Recovery" / pathFromUtf8("descartado_" + timestampForFilename() + ".surge"), ec);
            recoveryCandidate_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

// ---------------------------------------------------------------------------

void App::drawAudioSettings() {
    static bool wasOpen = false;
    if (!showAudioSettings_) {
        if (wasOpen) {  // al cerrar se guardan monitorizacion, metronomo, etc.
            std::string err;
            saveSettings(settings_, err);
            platform::persistStorage();
        }
        wasOpen = false;
        return;
    }
    wasOpen = true;
    const float s = uiScale();
    const ImGuiViewport* vp0 = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(dialogWidth(600), std::min(760 * s, vp0->WorkSize.y - 16 * s)), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::Begin("Audio y dispositivos", &showAudioSettings_, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse)) {
        static std::vector<std::string> outs;
        if (ImGui::IsWindowAppearing() || ImGui::Button("Volver a detectar dispositivos")) outs = engine_.outputDevices();
        ImGui::Separator();
        ImGui::TextUnformatted("Salida");
        labelGap(170);
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##out", settings_.outputDevice.empty() ? "Predeterminada del sistema"
                                                                      : settings_.outputDevice.c_str())) {
            if (ImGui::Selectable("Predeterminada del sistema", settings_.outputDevice.empty()))
                settings_.outputDevice.clear();
            for (auto& o : outs)
                if (ImGui::Selectable(o.c_str(), o == settings_.outputDevice)) settings_.outputDevice = o;
            ImGui::EndCombo();
        }
        ImGui::TextUnformatted("Bufer");
        labelGap(170);
        static const int sizes[] = {32, 64, 128, 256, 512, 1024};
        ImGui::SetNextItemWidth(160 * s);
        if (ImGui::BeginCombo("##buf", (std::to_string(settings_.bufferFrames) + " muestras").c_str())) {
            for (int b : sizes)
                if (ImGui::Selectable((std::to_string(b) + " muestras").c_str(), b == settings_.bufferFrames))
                    settings_.bufferFrames = b;
            ImGui::EndCombo();
        }
        ImGui::TextUnformatted("Frecuencia");
        labelGap(170);
        if (hasProject_) {
            ImGui::Text("%d Hz (la del proyecto)", project_.sampleRate);
            ImGui::SameLine();
            helpMarker("El dispositivo se abre a la frecuencia del proyecto. Si el hardware usa otra, el sistema "
                       "convierte automaticamente.");
        } else {
            int r = settings_.sampleRate == 44100 ? 0 : 1;
            if (ImGui::RadioButton("44,1 kHz", &r, 0)) settings_.sampleRate = 44100;
            ImGui::SameLine();
            if (ImGui::RadioButton("48 kHz", &r, 1)) settings_.sampleRate = 48000;
        }
        if (ImGui::Button("Aplicar", ImVec2(120 * s, 0))) applyAudioSettings();
        ImGui::SameLine();
        ImGui::TextDisabled("El cambio reinicia el dispositivo sin perder la posicion.");

        ImGui::Separator();
        auto st = engine_.stats();
        ImGui::PushFont(fonts().semibold);
        ImGui::TextUnformatted("Estado real del motor");
        ImGui::PopFont();
        if (ImGui::BeginTable("##st", 2, ImGuiTableFlags_RowBg)) {
            auto row = [&](const char* k, const std::string& v) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextDisabled("%s", k);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(v.c_str());
            };
            char b[128];
            row("Sistema de audio", st.running ? st.backend : "detenido");
            row("Dispositivo", st.running ? st.deviceName : "-");
            row("Frecuencia", st.running ? std::to_string(st.sampleRate) + " Hz" : "-");
            std::snprintf(b, sizeof b, "%d muestras x %d periodos", st.bufferFrames, std::max(1, st.periods));
            row("Bufer concedido", st.running ? b : "-");
            std::snprintf(b, sizeof b, "%.2f ms (estimacion por bufer, no medicion fisica)", st.reportedOutputLatencyMs);
            row("Latencia de salida", st.running ? b : "-");
            row("Entrada", st.inputRunning ? st.inputDeviceName : (settings_.inputEnabled ? "no disponible" : "desactivada"));
            row("Latencia de efectos", "0 muestras (los efectos SURGE no anaden retardo)");
            std::snprintf(b, sizeof b, "%.1f %% (pico %.1f %%)", st.cpuLoad * 100, st.cpuLoadPeak * 100);
            row("Carga del callback", b);
            row("Sobrecargas (>90 %)", std::to_string(st.overloads));
            row("Callbacks", std::to_string(st.callbacks));
            ImGui::EndTable();
        }
        ImGui::Spacing();
        ImGui::Separator();
        drawRecordingSection();
        ImGui::Spacing();
        pendingBadge(platform::kIsWeb ? "Elegir microfono: en la web, el del sistema."
                                      : "ASIO: pendiente (se usa WASAPI en Windows).");
        if (st.nullBackend)
            ImGui::TextColored(vec(kYellow), "No se encontro ningun dispositivo de salida. El reloj del motor avanza, "
                                             "pero no suena nada.");
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------

void App::drawExportDialog() {
    if (!showExport_) return;
    const float s = uiScale();
    ImGui::SetNextWindowSizeConstraints(ImVec2(dialogWidth(600), 0), ImVec2(dialogWidth(600), ImGui::GetMainViewport()->WorkSize.y));
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::Begin("Exportar###exportwin", &showExport_,
                     ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize)) {
        {
            // Si el informe hace crecer la ventana, se sube para que no salga de la pantalla.
            const ImGuiViewport* vp = ImGui::GetMainViewport();
            const ImVec2 wp = ImGui::GetWindowPos(), wsz = ImGui::GetWindowSize();
            const float maxY = vp->WorkPos.y + vp->WorkSize.y - wsz.y;
            if (wp.y > maxY) ImGui::SetWindowPos(ImVec2(wp.x, std::max(vp->WorkPos.y, maxY)));
        }
        if (!hasProject_) {
            ImGui::TextDisabled("Abre un proyecto para exportar.");
            ImGui::End();
            return;
        }
        if (ImGui::IsWindowAppearing() && !export_.fileName[0])
            std::snprintf(export_.fileName, sizeof export_.fileName, "%s", project_.name.c_str());
        ImGui::BeginDisabled(export_.running);
        ImGui::TextUnformatted("Rango");
        labelGap(160);
        const bool hasLoop = project_.loopEnd > project_.loopStart;
        const bool hasClip = project_.findClip(selectedClip_) != nullptr;
        if ((export_.range == 1 && !hasLoop) || (export_.range == 2 && !hasClip)) export_.range = 0;
        ImGui::RadioButton("Proyecto completo", &export_.range, 0);
        if (hasLoop) {
            ImGui::SameLine();
            ImGui::RadioButton("Loop", &export_.range, 1);
        }
        if (hasClip) {
            ImGui::SameLine();
            ImGui::RadioButton("Clip seleccionado", &export_.range, 2);
        }
        if (export_.range == 0) {
            // Misma estimacion que el grafo de render (cola hasta -60 dB de reverb y delay).
            auto chainTail = [&](const std::vector<Effect>& c) {
                double t = 0;
                for (const Effect& e : c)
                    if (e.enabled) t += fxTailSeconds(e.type, e.params, project_.bpm);
                return t;
            };
            double tt = 0, bt = 0;
            for (const Track& t : project_.tracks) tt = std::max(tt, chainTail(t.inserts));
            for (const Bus& b : project_.buses) bt = std::max(bt, chainTail(b.inserts));
            const double tail = std::min(60.0, tt + bt + chainTail(project_.masterInserts));
            if (tail > 0.0) {
                ImGui::Dummy(ImVec2(1, 0));
                labelGap(160);
                ImGui::TextDisabled("Incluye %.1f s de cola de reverb/delay tras el ultimo clip", tail);
            }
        }
        ImGui::TextUnformatted("Formato");
        labelGap(160);
        static const char* fmts[] = {"WAV PCM 16 bits",      "WAV PCM 24 bits",          "WAV 32 bits flotante",
                                     "FLAC 16 bits",         "FLAC 24 bits",             "MP3 320 kb/s (CBR)",
                                     "MP3 V0 (VBR, ~245 kb/s)", "MP3 192 kb/s (CBR)"};
        // En la web no hay codificador MP3 (la biblioteca LAME se carga solo en la app de escritorio).
        const int nFmts = platform::kIsWeb ? 5 : 8;
        if (export_.format >= nFmts) export_.format = 1;
        const bool isMp3 = export_.format >= 5;
        ImGui::SetNextItemWidth(220 * s);
        ImGui::Combo("##fmt", &export_.format, fmts, nFmts);
        ImGui::SameLine();
        ImGui::BeginDisabled(export_.format == 2 || isMp3);
        ImGui::Checkbox("Dither TPDF", &export_.dither);
        ImGui::EndDisabled();
        if (platform::kIsWeb) {
            ImGui::Dummy(ImVec2(1, 0));
            labelGap(160);
            pendingBadge("MP3: solo en la app de PC.");
        } else if (isMp3) {
            std::string why;
            ImGui::Dummy(ImVec2(1, 0));
            labelGap(160);
            if (mp3Available(&why))
                ImGui::TextDisabled("%s (LGPL, biblioteca aparte). Con perdida.",
                                    mp3EncoderVersion().c_str());
            else
                ImGui::TextColored(vec(kRed), "%s", why.c_str());
        }
        ImGui::TextUnformatted("Frecuencia");
        labelGap(160);
        if (isMp3 && mp3OutputRate(project_.sampleRate) != project_.sampleRate)
            ImGui::Text("%d Hz (el MP3 se convierte desde %d Hz)", mp3OutputRate(project_.sampleRate), project_.sampleRate);
        else
            ImGui::Text("%d Hz (la del proyecto)", project_.sampleRate);
        if (project_.mastering.active) {
            ImGui::TextUnformatted("Mastering");
            labelGap(160);
            const auto& m = project_.mastering;
            if (masteringBypassed())
                ImGui::TextColored(vec(kYellow), "Desactivado (A/B en la ventana Mastering): se exportara sin mastering");
            else
                ImGui::TextDisabled("Activo: objetivo %.0f LUFS, techo %.1f dBTP", m.targetLufs, m.ceilingDb);
            if (export_.normalize && !masteringBypassed()) {
                ImGui::Dummy(ImVec2(1, 0));
                labelGap(160);
                ImGui::TextColored(vec(kYellow), "Normalizar cambia el nivel y el techo que fijo el mastering");
            }
            if (isMp3 && m.ceilingDb > -1.0f && !masteringBypassed()) {
                ImGui::Dummy(ImVec2(1, 0));
                labelGap(160);
                ImGui::TextColored(vec(kYellow), "Con MP3 conviene un techo de -1 dBTP o menos: la codificacion sube los picos");
            }
        }
        ImGui::TextUnformatted("Normalizar");
        labelGap(160);
        ImGui::Checkbox("##norm", &export_.normalize);
        ImGui::SameLine();
        ImGui::BeginDisabled(!export_.normalize);
        ImGui::SetNextItemWidth(120 * s);
        ImGui::SliderFloat("##normdb", &export_.normalizeDb, -12.0f, 0.0f, "pico %.1f dBFS");
        ImGui::EndDisabled();
        ImGui::TextUnformatted("Pistas por separado");
        labelGap(160);
        ImGui::Checkbox("Exportar cada pista como archivo (stems)", &export_.stems);
        ImGui::TextUnformatted("Nombre");
        labelGap(160);
        ImGui::SetNextItemWidth(-1);
        ImGui::InputText("##fname", export_.fileName, sizeof export_.fileName);
        std::string dir = projectFile_.empty() ? settings_.projectsDir + "/Exports" : projectDir() + "/Exports";
        if (platform::kIsWeb)
            ImGui::TextDisabled("Destino: se descarga en tu dispositivo (carpeta de descargas del navegador).");
        else
            ImGui::TextDisabled("Destino: %s", dir.c_str());
        ImGui::EndDisabled();
        ImGui::Separator();
        if (!export_.running) {
            if (ImGui::Button("Exportar", ImVec2(140 * s, 0))) startExport();
        } else {
            ImGui::ProgressBar(float(export_.progress ? export_.progress->fraction.load() : 0.0), ImVec2(-110 * s, 0));
            ImGui::SameLine();
            if (ImGui::Button("Cancelar", ImVec2(-1, 0)) && export_.progress) export_.progress->cancel.store(true);
        }

        // Informe con altura maxima: con muchas pistas se desplaza en lugar de salirse de la pantalla.
        if (!export_.results.empty()) {
            ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(FLT_MAX, 300 * s));
            ImGui::BeginChild("##exportresults", ImVec2(0, 0), ImGuiChildFlags_AutoResizeY);
        }
        for (size_t i = 0; i < export_.results.size(); ++i) {
            const ExportResult& r = export_.results[i];
            ImGui::PushID(int(i));
            ImGui::Separator();
            if (!r.ok) {
                ImGui::TextColored(vec(kRed), "Error: %s", r.error.c_str());
                ImGui::PopID();
                continue;
            }
            ImGui::TextColored(vec(r.verify.allOk() ? kGreen : kRed), "%s  %s",
                               r.verify.allOk() ? "Verificado" : "Problemas en la verificacion",
                               pathToUtf8(r.path.filename()).c_str());
            ImGui::TextDisabled("Mezcla: pico %.2f dBFS  |  True Peak %.2f dBTP (4x)  |  %.1f LUFS integrados  |  RMS %.1f dBFS",
                                r.levels.samplePeakDb, r.levels.truePeakDb, r.levels.integratedLufs, r.levels.rmsDb);
            ImGui::TextDisabled("Archivo releido: pico %.2f dBFS", r.verify.peakReadDb);
            auto chk = [&](bool ok, const char* label) {
                drawIcon(ImGui::GetWindowDrawList(), ok ? Icon::Check : Icon::Cross,
                         ImVec2(ImGui::GetCursorScreenPos().x + 7 * s, ImGui::GetCursorScreenPos().y + ImGui::GetTextLineHeight() / 2),
                         12 * s, col(ok ? kGreen : kRed));
                ImGui::Dummy(ImVec2(16 * s, ImGui::GetTextLineHeight()));
                ImGui::SameLine();
                ImGui::TextUnformatted(label);
                ImGui::SameLine();
            };
            chk(r.verify.reopened, "Reabierto");
            chk(r.verify.durationOk, "Duracion");
            chk(r.verify.channelsOk, "Canales");
            chk(r.verify.sampleRateOk, "Frecuencia");
            chk(r.verify.peakOk, "Nivel");
            chk(r.verify.notEmpty, "No vacio");
            ImGui::NewLine();
            ImGui::TextDisabled("%s  |  calculado en %.2f s", formatTime(double(r.verify.framesWritten) / project_.sampleRate).c_str(),
                                r.renderSeconds);
            if (!r.verify.detail.empty()) ImGui::TextColored(vec(kYellow), "%s", r.verify.detail.c_str());
            if (r.levels.samplePeakDb > 0.0 && r.verify.peakReadDb < r.levels.samplePeakDb - 0.1)
                ImGui::TextColored(vec(kRed),
                                   "La mezcla supera 0 dBFS en %.2f dB y el archivo PCM queda recortado (saturacion digital).\n"
                                   "Baja el volumen del master o activa Normalizar.",
                                   r.levels.samplePeakDb);
            else if (r.levels.truePeakDb > 0.0)
                ImGui::TextColored(vec(kYellow), "Aviso: hay picos entre muestras por encima de 0 dBTP (posible saturacion al convertir).");
            if (!platform::kIsWeb && ImGui::SmallButton("Abrir carpeta"))
                platform::revealInFileManager(pathToUtf8(r.path.parent_path()));
            ImGui::PopID();
        }
        if (!export_.results.empty()) ImGui::EndChild();
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------

void App::drawMonitor() {
    if (ImGui::Begin("Monitor del sistema###monitor", &showMonitor_)) {
        auto st = engine_.stats();
        static SystemInfo si = querySystemInfo();
        static float hist[120] = {};
        static int hi = 0;
        static double last = 0;
        if (ImGui::GetTime() - last > 0.1) {
            hist[hi] = st.cpuLoad * 100;
            hi = (hi + 1) % 120;
            last = ImGui::GetTime();
        }
        ImGui::TextDisabled("Carga del callback de audio (%%)");
        ImGui::PlotLines("##cpu", hist, 120, hi, nullptr, 0.0f, 100.0f, ImVec2(-1, 60 * uiScale()));
        if (ImGui::BeginTable("##mon", 2, ImGuiTableFlags_RowBg)) {
            auto row = [&](const char* k, const std::string& v) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextDisabled("%s", k);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(v.c_str());
            };
            char b[128];
            row("Motor", st.running ? (st.backend + (st.nullBackend ? " (sin hardware)" : "")) : "detenido");
            row("Dispositivo", st.deviceName);
            std::snprintf(b, sizeof b, "%d Hz / %d muestras", st.sampleRate, st.bufferFrames);
            row("Formato", b);
            std::snprintf(b, sizeof b, "%.1f %% (pico %.1f %%)", st.cpuLoad * 100, st.cpuLoadPeak * 100);
            row("DSP", b);
            row("Sobrecargas", std::to_string(st.overloads));
            row("Memoria del proceso", formatBytes(processMemoryBytes()));
            row("RAM total", formatBytes(si.totalRamBytes));
            row("Hilos de CPU", std::to_string(si.cpuThreads));
            row("Sistema", si.os);
            row("GPU (interfaz)", glRenderer_);
            row("Trabajos activos", std::to_string(jobs_.active().size()));
            row("Medios cargados", std::to_string(pool_.items().size()));
            ImGui::EndTable();
        }
        if (ImGui::Button("Exportar diagnostico")) {
            nlohmann::json j;
            j["app"] = SURGE_VERSION_STRING;
            j["os"] = si.os;
            j["cpuThreads"] = si.cpuThreads;
            j["ramBytes"] = si.totalRamBytes;
            j["gpu"] = glRenderer_;
            j["audio"] = {{"backend", st.backend}, {"sampleRate", st.sampleRate}, {"buffer", st.bufferFrames},
                          {"cpuLoad", st.cpuLoad}, {"overloads", st.overloads}, {"nullBackend", st.nullBackend}};
            j["note"] = "Sin rutas personales, audio ni claves.";
            std::string err;
            fs::path f = configDirectory() / pathFromUtf8("diagnostico_" + timestampForFilename() + ".json");
            if (writeFileAtomic(f, j.dump(2), err))
                toast("Diagnostico guardado en la carpeta de configuracion", kGreen);
            else
                toast(err, kRed);
        }
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------
// Comandos internos
// ---------------------------------------------------------------------------

static bool parseFloat(const std::string& s, float& out) {
    try {
        size_t idx = 0;
        out = std::stof(s, &idx);
        return idx > 0 && std::isfinite(out);
    } catch (...) {
        return false;
    }
}

void App::registerCommands() {
    auto needProject = [this](std::string& r) {
        if (!hasProject_) r = "No hay ningun proyecto abierto";
        return hasProject_;
    };
    auto needTrack = [this, needProject](std::string& r) -> Track* {
        if (!needProject(r)) return nullptr;
        Track* t = project_.findTrack(selectedTrack_);
        if (!t) r = "Selecciona una pista primero";
        return t;
    };
    auto needClip = [this, needProject](std::string& r) -> Clip* {
        if (!needProject(r)) return nullptr;
        Clip* c = project_.findClip(selectedClip_);
        if (!c) r = "Selecciona un clip primero";
        return c;
    };
    commands_ = {
        {"project.save", "Guardar el proyecto", "", [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             bool ok = saveProject();
             r = ok ? "Guardado en " + projectFile_ : "No se pudo guardar";
             return ok;
         }},
        {"project.create_snapshot", "Guardar revision (REVnn)", "descripcion",
         [this, needProject](const std::string& a, std::string& r) {
             if (!needProject(r)) return false;
             std::string err;
             std::string tag = createRevision(a, err);
             r = tag.empty() ? err : "Revision " + tag + " guardada";
             return !tag.empty();
         }},
        {"project.set_tempo", "Cambiar tempo", "bpm", [this, needProject](const std::string& a, std::string& r) {
             float v;
             if (!needProject(r)) return false;
             if (!parseFloat(a, v) || v < 20 || v > 999) {
                 r = "Indica un tempo entre 20 y 999";
                 return false;
             }
             beginEdit("Tempo");
             project_.bpm = v;
             endEdit();
             r = "Tempo: " + a + " BPM";
             return true;
         }},
        {"project.set_key", "Declarar tonalidad", "p. ej. C#m", [this, needProject](const std::string& a, std::string& r) {
             if (!needProject(r)) return false;
             beginEdit("Tonalidad");
             project_.key = a.substr(0, 8);
             endEdit();
             r = "Tonalidad: " + project_.key;
             return true;
         }},
        {"track.create", "Crear pista de audio", "nombre", [this, needProject](const std::string& a, std::string& r) {
             if (!needProject(r)) return false;
             addTrack(TrackRole::Other, a);
             r = "Pista creada";
             return true;
         }},
        {"track.create_synth", "Crear pista de instrumento SURGE Synth", "", [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             addInstrumentTrack(InstrumentType::Synth);
             r = "Pista SURGE Synth creada";
             return true;
         }},
        {"track.create_sampler", "Crear pista de instrumento Sampler", "", [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             addInstrumentTrack(InstrumentType::Sampler);
             r = "Pista Sampler creada";
             return true;
         }},
        {"track.create_drums", "Crear pista de bateria SURGE Drums (mapa General MIDI)", "",
         [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             addInstrumentTrack(InstrumentType::Drums);
             r = "Pista SURGE Drums creada";
             return true;
         }},
        {"midi.import", "Importar un archivo MIDI (.mid)", "", [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             importMidiDialog();
             r = "Importar MIDI";
             return true;
         }},
        {"midi.export", "Exportar las notas del proyecto como archivo MIDI (.mid)", "",
         [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             exportMidi("");
             r = "Exportar MIDI";
             return true;
         }},
        {"view.pianoroll", "Mostrar el piano roll del clip MIDI seleccionado", "", [this](const std::string&, std::string& r) {
             const Clip* c = project_.findClip(selectedClip_);
             if (c && c->midi) pianoOpen(c->id);
             else showPianoRoll_ = true;
             r = "Piano roll";
             return true;
         }},
        {"track.create_vocal", "Crear pista vocal", "nombre", [this, needProject](const std::string& a, std::string& r) {
             if (!needProject(r)) return false;
             addTrack(TrackRole::LeadVocal, a.empty() ? "Voz principal" : a);
             r = "Pista vocal creada";
             return true;
         }},
        {"track.rename", "Renombrar pista seleccionada", "nombre", [this, needTrack](const std::string& a, std::string& r) {
             Track* t = needTrack(r);
             if (!t) return false;
             if (a.empty()) {
                 r = "Escribe el nombre nuevo";
                 return false;
             }
             beginEdit("Renombrar pista");
             t->name = a;
             endEdit();
             r = "Pista renombrada";
             return true;
         }},
        {"track.mute", "Silenciar/activar pista", "", [this, needTrack](const std::string&, std::string& r) {
             Track* t = needTrack(r);
             if (!t) return false;
             beginEdit("Mute");
             t->mute = !t->mute;
             endEdit();
             r = t->mute ? "Pista silenciada" : "Pista activa";
             return true;
         }},
        {"track.solo", "Solo de pista", "", [this, needTrack](const std::string&, std::string& r) {
             Track* t = needTrack(r);
             if (!t) return false;
             beginEdit("Solo");
             t->solo = !t->solo;
             endEdit();
             r = t->solo ? "Solo activado" : "Solo desactivado";
             return true;
         }},
        {"track.set_volume", "Volumen de pista (dB)", "dB", [this, needTrack](const std::string& a, std::string& r) {
             Track* t = needTrack(r);
             float v;
             if (!t) return false;
             if (!parseFloat(a, v) || v > 6 || v < -120) {
                 r = "Indica un valor entre -120 y +6 dB";
                 return false;
             }
             beginEdit("Volumen");
             t->volumeDb = v;
             endEdit();
             r = "Volumen: " + formatDb(v) + " dB";
             return true;
         }},
        {"track.set_pan", "Panorama de pista (-100..100)", "valor", [this, needTrack](const std::string& a, std::string& r) {
             Track* t = needTrack(r);
             float v;
             if (!t) return false;
             if (!parseFloat(a, v) || v < -100 || v > 100) {
                 r = "Indica un valor entre -100 (izquierda) y 100 (derecha)";
                 return false;
             }
             beginEdit("Panorama");
             t->pan = v / 100.0f;
             endEdit();
             r = "Panorama aplicado";
             return true;
         }},
        {"track.duplicate", "Duplicar pista", "", [this, needTrack](const std::string&, std::string& r) {
             if (!needTrack(r)) return false;
             selectedClip_.clear();
             duplicateSelection();
             r = "Pista duplicada";
             return true;
         }},
        {"track.delete", "Eliminar pista (reversible)", "", [this, needTrack](const std::string&, std::string& r) {
             if (!needTrack(r)) return false;
             selectedClip_.clear();
             deleteSelection();
             r = "Pista eliminada (Ctrl+Z la recupera)";
             return true;
         }},
        {"clip.split", "Dividir clip en el cursor", "", [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             size_t before = 0;
             for (auto& t : project_.tracks) before += t.clips.size();
             splitAtPlayhead();
             size_t after = 0;
             for (auto& t : project_.tracks) after += t.clips.size();
             r = after > before ? "Clip dividido" : "No hay clip seleccionado bajo el cursor";
             return after > before;
         }},
        {"clip.duplicate", "Duplicar clip", "", [this, needClip](const std::string&, std::string& r) {
             if (!needClip(r)) return false;
             duplicateSelection();
             r = "Clip duplicado";
             return true;
         }},
        {"clip.set_gain", "Ganancia del clip (dB)", "dB", [this, needClip](const std::string& a, std::string& r) {
             Clip* c = needClip(r);
             float v;
             if (!c) return false;
             if (!parseFloat(a, v) || v < -60 || v > 24) {
                 r = "Indica un valor entre -60 y +24 dB";
                 return false;
             }
             beginEdit("Ganancia de clip");
             c->gainDb = v;
             endEdit();
             r = "Ganancia: " + formatDb(v) + " dB";
             return true;
         }},
        {"clip.fade", "Fundidos del clip (ms entrada, ms salida)", "ms ms",
         [this, needClip](const std::string& a, std::string& r) {
             Clip* c = needClip(r);
             if (!c) return false;
             float fi = 0, fo = 0;
             if (std::sscanf(a.c_str(), "%f %f", &fi, &fo) < 1 || fi < 0 || fo < 0) {
                 r = "Indica milisegundos: entrada [salida]";
                 return false;
             }
             beginEdit("Fundidos");
             c->fadeIn = std::min<int64_t>(c->length, int64_t(fi / 1000.0 * project_.sampleRate));
             c->fadeOut = std::min<int64_t>(c->length - c->fadeIn, int64_t(fo / 1000.0 * project_.sampleRate));
             endEdit();
             r = "Fundidos aplicados";
             return true;
         }},
        {"audio.analyze", "Analizar audio del clip (pico, True Peak, LUFS)", "",
         [this, needClip](const std::string&, std::string& r) {
             Clip* c = needClip(r);
             if (!c) return false;
             auto m = pool_.get(c->mediaId);
             if (!m || !m->buffer) {
                 r = "El audio del clip no esta cargado";
                 return false;
             }
             // Analiza solo la region usada por el clip.
             AudioBuffer seg;
             seg.allocate(m->buffer->numChannels(), std::min<int64_t>(c->length, m->buffer->frames - c->offset),
                          m->buffer->sampleRate);
             for (int ch = 0; ch < seg.numChannels(); ++ch)
                 std::copy_n(m->buffer->channel(ch) + c->offset, seg.frames, seg.channels[size_t(ch)].data());
             LevelReport lr = measureLevels(seg);
             char b[256];
             std::snprintf(b, sizeof b, "Pico %.2f dBFS | True Peak %.2f dBTP | %.1f LUFS | RMS %.1f dBFS%s",
                           lr.samplePeakDb, lr.truePeakDb, lr.integratedLufs, lr.rmsDb,
                           lr.samplePeakDb >= -0.01 ? " | posible saturacion" : "");
             r = b;
             return true;
         }},
        {"transport.play", "Reproducir", "", [this](const std::string&, std::string& r) {
             play();
             r = "Reproduciendo";
             return true;
         }},
        {"transport.stop", "Detener", "", [this](const std::string&, std::string& r) {
             stopTransport();
             r = "Detenido";
             return true;
         }},
        {"transport.seek", "Ir a un tiempo (m:ss o segundos)", "m:ss", [this, needProject](const std::string& a, std::string& r) {
             if (!needProject(r)) return false;
             int m = 0;
             float sec = 0;
             double t = 0;
             if (std::sscanf(a.c_str(), "%d:%f", &m, &sec) == 2)
                 t = m * 60.0 + sec;
             else if (!parseFloat(a, sec)) {
                 r = "Formato: 1:19 o 79.5";
                 return false;
             } else
                 t = sec;
             seek(int64_t(t * project_.sampleRate));
             r = "Cursor en " + formatTime(t);
             return true;
         }},
        {"record.toggle", "Grabar / detener grabacion", "", [this](const std::string&, std::string& r) {
             const bool was = rec_.active;
             toggleRecord();
             r = was ? "Grabacion detenida" : (rec_.active ? "Grabando" : "No se pudo empezar a grabar");
             return was || rec_.active;
         }},
        {"record.arm", "Armar la pista seleccionada para grabar", "", [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             if (!project_.findTrack(selectedTrack_)) {
                 r = "Selecciona una pista";
                 return false;
             }
             armTrack(selectedTrack_, true);
             r = "Pista armada";
             return true;
         }},
        {"punch.toggle", "Activar/desactivar el pinchazo automatico", "", [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             if (project_.punchOut <= project_.punchIn) {
                 r = "Marca antes la region (Alt + arrastrar en la regla o punch.set 5-9)";
                 return false;
             }
             beginEdit("Pinchazo");
             project_.punchEnabled = !project_.punchEnabled;
             endEdit();
             r = project_.punchEnabled ? "Pinchazo activado" : "Pinchazo desactivado";
             return true;
         }},
        {"punch.from_loop", "Region de pinchazo = region de loop", "", [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             if (project_.loopEnd <= project_.loopStart) {
                 r = "No hay region de loop";
                 return false;
             }
             setPunchRange(project_.loopStart, project_.loopEnd, true);
             r = "Pinchazo en " + formatBarsBeats(project_.punchIn) + " - " + formatBarsBeats(project_.punchOut);
             return project_.punchEnabled;
         }},
        {"punch.set", "Region de pinchazo en compases (inicio-fin, el fin no se incluye)", "5-9",
         [this, needProject](const std::string& a, std::string& r) {
             if (!needProject(r)) return false;
             double b0 = 0, b1 = 0;
             if (std::sscanf(a.c_str(), "%lf-%lf", &b0, &b1) != 2 || b0 < 1 || b1 <= b0) {
                 r = "Formato: 5-9 (del compas 5 al 9)";
                 return false;
             }
             const double bar = project_.samplesPerBar();
             setPunchRange(int64_t(std::llround((b0 - 1) * bar)), int64_t(std::llround((b1 - 1) * bar)), true);
             r = "Pinchazo en " + formatBarsBeats(project_.punchIn) + " - " + formatBarsBeats(project_.punchOut);
             return project_.punchEnabled;
         }},
        {"record.metronome", "Activar/desactivar metronomo", "", [this](const std::string&, std::string& r) {
             settings_.metronome = !settings_.metronome;
             r = settings_.metronome ? "Metronomo activado" : "Metronomo desactivado";
             return true;
         }},
        {"record.measure_latency", "Medir latencia de ida y vuelta", "", [this](const std::string&, std::string& r) {
             startLatencyMeasurement();
             r = lat_.running ? "Midiendo (unos 3 s)..." : "No se pudo medir: revisa la entrada";
             return lat_.running;
         }},
        {"fx.add", "Anadir un efecto SURGE a la pista seleccionada", "eq|compressor|deesser|gate|reverb|delay|saturation|limiter|tune",
         [this, needProject](const std::string& arg, std::string& r) {
             if (!needProject(r)) return false;
             Track* t = project_.findTrack(selectedTrack_);
             FxType type;
             if (!t) {
                 r = "Selecciona una pista";
                 return false;
             }
             if (!fxTypeFromKey(arg, type)) {
                 r = "Efecto desconocido. Usa: eq, compressor, deesser, gate, reverb, delay, saturation, limiter o tune";
                 return false;
             }
             beginEdit(std::string("Anadir ") + fxInfo(type).name);
             const std::string id = edit::addEffect(t->inserts, type);
             endEdit();
             if (id.empty()) {
                 r = "La cadena de la pista esta llena";
                 return false;
             }
             selectedFx_ = id;
             showFxEditor_ = focusFxEditor_ = true;
             r = std::string(fxInfo(type).name) + " anadido a " + t->name;
             return true;
         }},
        {"fx.vocal_chain", "Anadir la cadena de voz basica a la pista seleccionada", "",
         [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             Track* t = project_.findTrack(selectedTrack_);
             if (!t) {
                 r = "Selecciona una pista";
                 return false;
             }
             beginEdit("Cadena de voz basica");
             const bool ok = edit::addVocalChain(t->inserts);
             endEdit();
             r = ok ? "Cadena de voz anadida a " + t->name : "No caben 4 efectos mas en la cadena";
             return ok;
         }},
        {"fx.master_limiter", "Anadir un limitador al master", "", [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             beginEdit("Limitador en el master");
             const std::string id = edit::addEffect(project_.masterInserts, FxType::Limiter);
             endEdit();
             if (id.empty()) {
                 r = "La cadena del master esta llena";
                 return false;
             }
             selectedFx_ = id;
             showFxEditor_ = focusFxEditor_ = true;
             r = "Limitador anadido al master";
             return true;
         }},
        {"bus.create", "Crear un bus", "vacio|reverb|delay", [this, needProject](const std::string& arg, std::string& r) {
             if (!needProject(r)) return false;
             const int kind = arg == "reverb" ? 1 : arg == "delay" ? 2 : 0;
             beginEdit("Crear bus");
             const std::string id = createFxBus(*this, kind);
             endEdit();
             r = id.empty() ? "No caben mas buses" : "Bus creado: " + project_.findBus(id)->name;
             return !id.empty();
         }},
        {"bus.output", "Salida de un bus: al master o a otro bus", "Coros > Voces",
         [this, needProject](const std::string& arg, std::string& r) {
             if (!needProject(r)) return false;
             const size_t gt = arg.find('>');
             auto trim = [](std::string x) {
                 while (!x.empty() && x.front() == ' ') x.erase(x.begin());
                 while (!x.empty() && x.back() == ' ') x.pop_back();
                 return x;
             };
             if (gt == std::string::npos) {
                 r = "Formato: Coros > Voces (o Coros > master)";
                 return false;
             }
             auto find = [&](const std::string& n) -> Bus* {
                 for (auto& b : project_.buses)
                     if (b.name == n || b.id == n) return &b;
                 return nullptr;
             };
             Bus* src = find(trim(arg.substr(0, gt)));
             const std::string dn = trim(arg.substr(gt + 1));
             Bus* dst = (dn == "master" || dn == "Master") ? nullptr : find(dn);
             if (!src || (!dst && dn != "master" && dn != "Master")) {
                 r = "No hay ningun bus con ese nombre";
                 return false;
             }
             const std::string sid = src->id, did = dst ? dst->id : std::string(), sname = src->name;
             const std::string dname = dst ? dst->name : std::string("Master");
             Project probe = project_;
             if (!edit::setBusOutput(probe, sid, did)) {
                 r = "No se puede: " + dname + " ya sale a " + sname + " (seria un ciclo)";
                 return false;
             }
             beginEdit("Salida de bus");
             edit::setBusOutput(project_, sid, did);
             endEdit();
             r = sname + " sale a " + dname;
             return true;
         }},
        {"track.output", "Salida de la pista seleccionada: master o un bus", "Voces",
         [this, needTrack](const std::string& arg, std::string& r) {
             Track* t = needTrack(r);
             if (!t) return false;
             std::string bid;
             if (arg != "master" && arg != "Master") {
                 for (auto& b : project_.buses)
                     if (b.name == arg || b.id == arg) bid = b.id;
                 if (bid.empty()) {
                     r = "No hay ningun bus '" + arg + "'";
                     return false;
                 }
             }
             beginEdit("Salida de pista");
             edit::setTrackOutput(project_, t->id, bid);
             endEdit();
             r = t->name + " sale a " + (bid.empty() ? std::string("Master") : project_.findBus(bid)->name);
             return true;
         }},
        {"fx.sidechain", "Sidechain del compresor o puerta seleccionado: otra pista lo controla", "Bombo|ninguna",
         [this, needProject](const std::string& arg, std::string& r) {
             if (!needProject(r)) return false;
             Effect* e = edit::findEffect(project_, selectedFx_);
             if (!e || !edit::fxSupportsSidechain(e->type)) {
                 r = "Selecciona un compresor o una puerta (pulsa su nombre en la cadena)";
                 return false;
             }
             std::string src;
             if (arg != "ninguna" && !arg.empty()) {
                 for (auto& t : project_.tracks)
                     if (t.name == arg || t.id == arg) src = t.id;
                 if (src.empty()) {
                     r = "No hay ninguna pista '" + arg + "'";
                     return false;
                 }
             }
             Project probe = project_;
             if (!edit::setSidechain(probe, selectedFx_, src)) {
                 r = "No se puede: es la misma pista o haria un ciclo";
                 return false;
             }
             beginEdit("Sidechain");
             edit::setSidechain(project_, selectedFx_, src);
             endEdit();
             r = src.empty() ? "Sidechain quitado" : "Sidechain: " + project_.findTrack(src)->name;
             return true;
         }},
        {"preset.save_fx", "Guardar el efecto seleccionado como preajuste", "Nombre",
         [this, needProject](const std::string& arg, std::string& r) {
             if (!needProject(r)) return false;
             const Effect* e = edit::findEffect(project_, selectedFx_);
             if (!e) {
                 r = "Selecciona un efecto (pulsa su nombre en la cadena)";
                 return false;
             }
             if (!saveEffectPreset(presetsDirectory(), arg, *e, r)) return false;
             r = "Preajuste guardado: " + arg;
             return true;
         }},
        {"preset.load_fx", "Cargar un preajuste en el efecto seleccionado", "Nombre",
         [this, needProject](const std::string& arg, std::string& r) {
             if (!needProject(r)) return false;
             Effect* e = edit::findEffect(project_, selectedFx_);
             if (!e) {
                 r = "Selecciona un efecto (pulsa su nombre en la cadena)";
                 return false;
             }
             for (const PresetEntry& pe : listPresets(presetsDirectory())) {
                 if (pe.chain || pe.name != arg || pe.type != e->type) continue;
                 PresetEntry info;
                 std::vector<Effect> fx;
                 if (!loadPreset(pe.path, info, fx, r)) return false;
                 beginEdit("Preajuste " + info.name);
                 const bool ok = applyEffectPreset(*e, fx[0]);
                 endEdit();
                 r = ok ? "Preajuste aplicado: " + info.name : "Ese preajuste es de otro plugin";
                 return ok;
             }
             r = "No hay ningun preajuste '" + arg + "' de este efecto";
             return false;
         }},
        {"preset.save_chain", "Guardar la cadena de la pista seleccionada como preajuste", "Nombre",
         [this, needTrack](const std::string& arg, std::string& r) {
             Track* t = needTrack(r);
             if (!t) return false;
             if (!saveChainPreset(presetsDirectory(), arg, t->inserts, r)) return false;
             r = "Cadena guardada: " + arg + " (" + std::to_string(t->inserts.size()) + " efectos)";
             return true;
         }},
        {"preset.load_chain", "Anadir una cadena guardada a la pista seleccionada", "Nombre",
         [this, needTrack](const std::string& arg, std::string& r) {
             Track* t = needTrack(r);
             if (!t) return false;
             for (const PresetEntry& pe : listPresets(presetsDirectory())) {
                 if (!pe.chain || pe.name != arg) continue;
                 PresetEntry info;
                 std::vector<Effect> fx;
                 if (!loadPreset(pe.path, info, fx, r)) return false;
                 if (int(t->inserts.size() + fx.size()) > kMaxInserts) {
                     r = "No caben los " + std::to_string(fx.size()) + " efectos en la cadena";
                     return false;
                 }
                 beginEdit("Cargar cadena " + info.name);
                 t->inserts.insert(t->inserts.end(), fx.begin(), fx.end());
                 endEdit();
                 r = "Cadena anadida a " + t->name + ": " + info.name;
                 return true;
             }
             r = "No hay ninguna cadena guardada '" + arg + "'";
             return false;
         }},
        {"auto.target", "Parametro del carril de automatizacion de la pista seleccionada", "volumen|panorama|Compresor · Umbral",
         [this, needTrack](const std::string& arg, std::string& r) {
             Track* t = needTrack(r);
             if (!t) return false;
             auto low = [](std::string x) {
                 for (char& c : x) c = char(std::tolower((unsigned char)c));
                 return x;
             };
             const std::string want = low(arg);
             for (const AutoTargetInfo& ti : automationTargets(*t)) {
                 if (low(ti.label) == want || ti.target == arg || (want == "pan" && ti.target == "pan") ||
                     (want == "volumen" && ti.target.empty())) {
                     autoTarget_[t->id] = ti.target;
                     autoLanes_.insert(t->id);
                     r = "Automatizacion de " + t->name + ": " + ti.label;
                     return true;
                 }
             }
             r = "Parametros de " + t->name + ":";
             for (const AutoTargetInfo& ti : automationTargets(*t)) r += " " + ti.label + ";";
             return false;
         }},
        {"view.fx_editor", "Mostrar el editor de efectos", "", [this](const std::string&, std::string& r) {
             showFxEditor_ = focusFxEditor_ = true;
             r = "Editor de efectos";
             return true;
         }},
        {"view.tune", "Mostrar SURGE TUNE (afinacion nota a nota) con el clip seleccionado", "",
         [this](const std::string&, std::string& r) {
             showTune_ = true;
             if (!selectedClip_.empty()) tuneOpen(selectedClip_);
             r = "SURGE TUNE";
             return true;
         }},
        {"view.restore", "Mostrar Restaurar audio (ruido, clics, zumbido, saturacion) con el clip seleccionado", "",
         [this](const std::string&, std::string& r) {
             showRestore_ = true;
             if (!selectedClip_.empty()) restoreOpen(selectedClip_);
             r = "Restaurar audio";
             return true;
         }},
        {"view.stems", "Mostrar Separar pistas (voz, bateria, bajo y otros con IA local) con el clip seleccionado", "",
         [this](const std::string&, std::string& r) {
             stemsOpen(selectedClip_);
             r = "Separar pistas";
             return true;
         }},
        {"view.master", "Mostrar la ventana Mastering (mastering automatico)", "",
         [this](const std::string&, std::string& r) {
             showMaster_ = true;
             r = "Mastering";
             return true;
         }},
        {"master.auto", "Masterizar la cancion: streaming, apple, loud o podcast (por defecto streaming)", "streaming",
         [this](const std::string& a, std::string& r) {
             std::string key = a.empty() ? "streaming" : a;
             showMaster_ = true;
             if (!masteringStart(key, r)) return false;
             r = "Masterizando (" + key + ")...";
             return true;
         }},
        {"view.compose", "Mostrar Composicion (acordes, bajo, bateria y melodia por reglas)", "",
         [this](const std::string&, std::string& r) {
             showCompose_ = true;
             r = "Composicion";
             return true;
         }},
        {"compose.chords", "Crear acordes en el cursor: progresion (I V vi IV, Am F C G...) y, si quieres, @ritmo "
                           "(sostenidos, blancas, negras, corcheas, arpegio, tresillo)",
         "progresion",
         [this](const std::string& a, std::string& r) {
             std::string prog = a, rhythm;
             if (const size_t at = a.find('@'); at != std::string::npos) {
                 prog = a.substr(0, at);
                 rhythm = a.substr(at + 1);
             }
             while (!prog.empty() && prog.back() == ' ') prog.pop_back();
             while (!rhythm.empty() && rhythm.front() == ' ') rhythm.erase(rhythm.begin());
             if (!rhythm.empty() && !compose::chordRhythmFromKey(rhythm, compose_.s.chordRhythm)) {
                 r = "Ritmo desconocido: " + rhythm;
                 return false;
             }
             composeSync();
             if (!prog.empty()) {
                 std::vector<compose::Chord> c;
                 if (!compose::parseProgression(prog, compose_.s.key, compose_.s.scale, c, r)) return false;
                 std::snprintf(compose_.prog, sizeof compose_.prog, "%s", prog.c_str());
                 compose_.preset = -1;
             }
             if (!composePart(compose::PartKind::Chords, r)) return false;
             r = std::string("Acordes creados: ") + compose_.prog;
             return true;
         }},
        {"compose.bass", "Crear el bajo de la progresion en el cursor (fundamental, corcheas, octavas, tresillo)", "estilo",
         [this](const std::string& a, std::string& r) {
             if (!a.empty() && !compose::bassStyleFromKey(a, compose_.s.bassStyle)) {
                 r = "Estilo de bajo desconocido: " + a;
                 return false;
             }
             if (!composePart(compose::PartKind::Bass, r)) return false;
             r = "Bajo creado";
             return true;
         }},
        {"compose.drums", "Crear un patron de bateria en el cursor: reggaeton, trap, boombap, pop, house o rock", "estilo",
         [this](const std::string& a, std::string& r) {
             if (!a.empty() && !compose::drumStyleFromKey(a, compose_.s.drumStyle)) {
                 r = "Estilo de bateria desconocido: " + a;
                 return false;
             }
             if (!composePart(compose::PartKind::Drums, r)) return false;
             r = std::string("Bateria creada: ") + compose::drumStyleName(compose_.s.drumStyle);
             return true;
         }},
        {"compose.melody", "Crear una melodia sobre la progresion en el cursor (pocas, normal o muchas notas; otra = otra variacion)",
         "notas",
         [this](const std::string& a, std::string& r) {
             if (a == "pocas") compose_.s.melody.density = 0.15f;
             else if (a == "normal") compose_.s.melody.density = 0.5f;
             else if (a == "muchas") compose_.s.melody.density = 0.85f;
             else if (a == "otra") compose_.s.melody.seed = compose_.s.melody.seed % 99999 + 1;
             else if (!a.empty()) {
                 r = "Usa pocas, normal, muchas u otra";
                 return false;
             }
             if (!composePart(compose::PartKind::Melody, r)) return false;
             r = "Melodia creada";
             return true;
         }},
        {"compose.all", "Crear acordes, bajo, bateria y melodia en el cursor (estilo de bateria opcional)", "estilo",
         [this](const std::string& a, std::string& r) {
             if (!a.empty() && !compose::drumStyleFromKey(a, compose_.s.drumStyle)) {
                 r = "Estilo de bateria desconocido: " + a;
                 return false;
             }
             for (bool& b : compose_.part) b = true;
             if (!composeAll(r)) return false;
             r = "Acordes, bajo, bateria y melodia creados";
             return true;
         }},
        {"project.template", "Empezar con una plantilla: voz | beat | stems | podcast (en un proyecto vacio)", "plantilla",
         [this](const std::string& a, std::string& r) {
             templates::Kind k;
             if (!templates::fromKey(a, k)) {
                 r = "Plantillas: voz, beat, stems o podcast";
                 return false;
             }
             if (!startFromTemplate(int(k), r)) return false;
             r = std::string("Plantilla: ") + templates::info(k).name;
             return true;
         }},
        {"view.smartedit", "Mostrar Edicion inteligente (silencios, respiraciones, golpes, alinear dobles)", "",
         [this](const std::string&, std::string& r) {
             showSmartEdit_ = true;
             r = "Edicion inteligente";
             return true;
         }},
        {"edit.strip_silence", "Quitar los silencios de los clips seleccionados o de la pista seleccionada (umbral en dBFS opcional)",
         "dB",
         [this](const std::string& a, std::string& r) {
             const bool oldAuto = smart_.silAuto;
             const float oldDb = smart_.silDb;
             if (!a.empty() && a != "auto") {
                 char* end = nullptr;
                 const double v = std::strtod(a.c_str(), &end);
                 if (end == a.c_str() || v > -10 || v < -90) {
                     r = "Umbral entre -90 y -10 dBFS (o 'auto')";
                     return false;
                 }
                 smart_.silAuto = false;
                 smart_.silDb = float(v);
             }
             smart_.fromCommand = true;
             std::string e, d;
             const bool ok = smartStripSilence(e, d);
             smart_.fromCommand = false;
             smart_.silAuto = oldAuto;
             smart_.silDb = oldDb;
             r = ok ? d : e;
             return ok;
         }},
        {"edit.breaths", "Bajar las respiraciones (dB negativos, por defecto -10) o quitarlas ('quitar')", "dB|quitar",
         [this](const std::string& a, std::string& r) {
             bool remove = a == "quitar" || a == "quita" || a == "borrar";
             float db = -10.0f;
             if (!remove && !a.empty()) {
                 char* end = nullptr;
                 const double v = std::strtod(a.c_str(), &end);
                 if (end == a.c_str() || std::fabs(v) < 1 || std::fabs(v) > 40) {
                     r = "Escribe los dB que bajar (de -1 a -40) o 'quitar'";
                     return false;
                 }
                 db = -float(std::fabs(v));
             }
             smart_.fromCommand = true;
             const bool queued = smart_.running;
             const bool ok = smartBreaths(db, remove, r);
             smart_.fromCommand = false;
             if (ok) r = queued ? "Respiraciones: en cola (se hace al terminar lo anterior)" : "Buscando las respiraciones...";
             return ok;
         }},
        {"edit.split_transients", "Dividir en cada golpe (transitorio); 'cuantizar' los pone en la rejilla", "cuantizar",
         [this](const std::string& a, std::string& r) {
             if (!a.empty() && a != "cuantizar") {
                 r = "Argumento desconocido: " + a + " (solo 'cuantizar')";
                 return false;
             }
             smart_.fromCommand = true;
             std::string e, d;
             const bool ok = smartSplit(a == "cuantizar", e, d);
             smart_.fromCommand = false;
             r = ok ? d : e;
             return ok;
         }},
        {"edit.trim_start", "Recortar el principio de los clips hasta su primer golpe", "",
         [this](const std::string&, std::string& r) {
             smart_.fromCommand = true;
             std::string e, d;
             const bool ok = smartTrimStart(e, d);
             smart_.fromCommand = false;
             r = ok ? d : e;
             return ok;
         }},
        {"edit.align", "Alinear los clips (dobles) con una pista guia, sin cambiar el tono", "pista guia",
         [this](const std::string& a, std::string& r) {
             std::string gid;
             if (a.empty()) {
                 for (const auto& t : project_.tracks)
                     if (t.role == TrackRole::LeadVocal && !t.isInstrument() && t.id != selectedTrack_) {
                         gid = t.id;
                         break;
                     }
             } else {
                 for (const auto& t : project_.tracks)
                     if (t.id == a || producerNormalize(t.name) == producerNormalize(a)) gid = t.id;
             }
             if (gid.empty()) {
                 r = a.empty() ? "Di la pista guia (la voz principal)" : "No hay ninguna pista llamada '" + a + "'";
                 return false;
             }
             smart_.fromCommand = true;
             const bool queued = smart_.running;
             const bool ok = smartAlign(gid, r);
             smart_.fromCommand = false;
             if (ok) r = queued ? "Alinear: en cola (se hace al terminar lo anterior)" : "Alineando...";
             return ok;
         }},
        {"view.vocal", "Mostrar Voz inteligente (analisis de la toma y cadena de voz por estilo)", "",
         [this](const std::string&, std::string& r) {
             showVocal_ = true;
             r = "Voz inteligente";
             return true;
         }},
        {"vocal.analyze", "Analizar la toma de la pista seleccionada (nivel, ruido, eses, respiraciones, tono)", "",
         [this](const std::string&, std::string& r) {
             vocal_.fromCommand = true;
             if (!vocalStart(selectedTrack_, true, false, r)) {
                 vocal_.fromCommand = false;
                 return false;
             }
             const Track* t = project_.findTrack(selectedTrack_);
             r = "Analizando la voz de '" + (t ? t->name : std::string()) + "'...";
             return true;
         }},
        {"vocal.chain", "Cadena de voz ajustada a la toma: urbano, pop, rnb, rap o podcast (+ afinar)", "pop",
         [this](const std::string& a, std::string& r) {
             vocal::Style st = vocal::Style::Pop;
             if (!a.empty() && !vocal::styleFromText(a, st)) {
                 r = "Estilo desconocido: " + a + " (urbano, pop, rnb, rap o podcast)";
                 return false;
             }
             vocal_.style = int(st);
             vocal_.autotune = a.find("afin") != std::string::npos || a.find("tune") != std::string::npos;
             vocal_.replace = true;
             vocal_.fromCommand = true;
             if (!vocalStart(selectedTrack_, true, true, r)) {
                 vocal_.fromCommand = false;
                 return false;
             }
             const Track* t = project_.findTrack(selectedTrack_);
             r = std::string("Analizando '") + (t ? t->name : std::string()) + "' para la cadena " + vocal::styleName(st) +
                 "...";
             return true;
         }},
        {"vocal.parts", "Dobles y armonias de la voz seleccionada: dobles, tercera, tercera-abajo, quinta, octava-abajo",
         "dobles tercera", [this](const std::string& a, std::string& r) {
             std::vector<vocal::PartKind> kinds;
             if (!vocal::parsePartList(a.empty() ? std::string("dobles tercera") : a, kinds, r)) return false;
             vocal_.partsFromCommand = true;
             if (!vocalPartsStart(selectedTrack_, kinds, r)) {
                 vocal_.partsFromCommand = false;
                 return false;
             }
             const Track* t = project_.findTrack(selectedTrack_);
             r = "Creando " + (kinds.size() == 1 ? std::string("1 voz") : std::to_string(kinds.size()) + " voces") +
                 " a partir de '" + (t ? t->name : std::string()) +
                 "'...";
             return true;
         }},
        {"master.remove", "Quitar el mastering automatico del master", "", [this](const std::string&, std::string& r) {
             if (!project_.mastering.active) {
                 r = "No hay mastering aplicado";
                 return false;
             }
             masteringRemove();
             r = "Mastering quitado";
             return true;
         }},
        {"view.lyrics", "Mostrar las letras (escribir, sincronizar, importar y exportar .lrc)", "",
         [this](const std::string&, std::string& r) {
             showLyrics_ = true;
             r = "Letras";
             return true;
         }},
        {"view.prompter", "Mostrar el apuntador (letra grande que sigue la cancion)", "",
         [this](const std::string&, std::string& r) {
             showPrompter_ = true;
             r = "Apuntador";
             return true;
         }},
        {"view.voice_lab", "Mostrar Voice Lab (conversion de voz)", "", [this](const std::string&, std::string& r) {
             showVoiceLab_ = true;
             r = "Voice Lab";
             return true;
         }},
        {"voice.convert", "Convertir el clip seleccionado con el modelo de voz elegido en Voice Lab", "",
         [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             showVoiceLab_ = true;
             if (platform::kIsWeb) {
                 r = "La conversion de voz solo funciona en la version para Windows";
                 return false;
             }
             voiceRefreshInstall();
             if (!vl_.install.installed || vl_.install.outdated) {
                 r = "Instala primero el motor de voz en Voice Lab";
                 return false;
             }
             if (vl_.model.empty() || !vl_.consent.count(vl_.model)) {
                 r = "Elige el modelo en Voice Lab y confirma que tienes permiso para usar esa voz";
                 return false;
             }
             if (!project_.findClip(selectedClip_)) {
                 r = "Selecciona antes un clip de voz";
                 return false;
             }
             voiceStartConvert();
             r = vl_.converting ? "Convirtiendo la voz..." : "No se pudo empezar la conversion";
             return vl_.converting;
         }},
        {"voice.ab", "Comparar A/B la voz original y la convertida", "", [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             if (!project_.findTrack(vl_.abOriginal) || !project_.findTrack(vl_.abConverted)) {
                 r = "Convierte primero un clip";
                 return false;
             }
             voiceToggleAB();
             r = "A/B cambiado";
             return true;
         }},
        {"transport.loop", "Activar/desactivar loop", "", [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             toggleLoop();
             r = project_.loopEnabled ? "Loop activado" : "Loop desactivado";
             return true;
         }},
        {"mixer.master_volume", "Volumen master (dB)", "dB", [this, needProject](const std::string& a, std::string& r) {
             float v;
             if (!needProject(r)) return false;
             if (!parseFloat(a, v) || v > 6 || v < -120) {
                 r = "Indica un valor entre -120 y +6 dB";
                 return false;
             }
             beginEdit("Volumen master");
             project_.masterVolumeDb = v;
             endEdit();
             r = "Master: " + formatDb(v) + " dB";
             return true;
         }},
        {"history.undo", "Deshacer", "", [this](const std::string&, std::string& r) {
             bool can = history_.canUndo();
             undo();
             r = can ? "Deshecho" : "Nada que deshacer";
             return can;
         }},
        {"history.redo", "Rehacer", "", [this](const std::string&, std::string& r) {
             bool can = history_.canRedo();
             redo();
             r = can ? "Rehecho" : "Nada que rehacer";
             return can;
         }},
        {"render.export", "Abrir exportacion", "[wav|flac|mp3|mp3v0|mp3192]", [this](const std::string& a, std::string& r) {
             static const std::pair<const char*, int> fm[] = {{"wav", 1}, {"wav16", 0}, {"wav32", 2}, {"flac", 4},
                                                              {"flac16", 3}, {"mp3", 5}, {"mp3v0", 6}, {"mp3192", 7}};
             if (!a.empty()) {
                 int f = -1;
                 for (const auto& [k, v] : fm)
                     if (a == k) f = v;
                 if (f < 0 || (platform::kIsWeb && f >= 5)) {
                     r = f < 0 ? "Formato desconocido: " + a : "MP3: solo en la app de PC";
                     return false;
                 }
                 export_.format = f;
             }
             showExport_ = true;
             r = "Dialogo de exportacion abierto";
             return true;
         }},
        {"track.select", "Seleccionar una pista (nombre o id; @ultima = la ultima)", "nombre",
         [this, needProject](const std::string& a, std::string& r) {
             if (!needProject(r)) return false;
             const Track* found = nullptr;
             if (a == "@ultima" && !project_.tracks.empty()) found = &project_.tracks.back();
             for (const Track& t : project_.tracks)
                 if (!found && (t.id == a || t.name == a)) found = &t;
             if (!found) {
                 r = "No hay ninguna pista '" + a + "'";
                 return false;
             }
             selectedTrack_ = found->id;
             r = "Pista seleccionada: " + found->name;
             return true;
         }},
        {"track.input", "Entrada que graba la pista seleccionada: 3, 3-4 (estereo) o auto", "1",
         [this, needTrack](const std::string& a, std::string& r) {
             Track* t = needTrack(r);
             if (!t) return false;
             if (rec_.active) {
                 r = "No se puede cambiar mientras se graba";
                 return false;
             }
             int c0 = 0, c1 = 0;
             int ch = -1;
             bool st = false;
             if (a == "auto" || a.empty()) {
             } else if (std::sscanf(a.c_str(), "%d-%d", &c0, &c1) == 2 && c1 == c0 + 1 && c0 >= 1 && c0 <= 63) {
                 ch = c0 - 1;
                 st = true;
             } else if (std::sscanf(a.c_str(), "%d", &c0) == 1 && c0 >= 1 && c0 <= 64 && a.find('-') == std::string::npos) {
                 ch = c0 - 1;
             } else {
                 r = "Formato: 3 (entrada 3), 3-4 (estereo) o auto";
                 return false;
             }
             beginEdit("Entrada de la pista");
             t->inputChannel = ch;
             t->inputStereo = st;
             endEdit();
             int f = 0, n = 1;
             trackInputRoute(*t, settings_.inputMode, std::max(1, engine_.inputChannels()), f, n);
             r = t->name + ": " + (ch < 0 ? "segun Ajustes, " : "") + inputRouteName(f, n);
             return true;
         }},
        {"takes.lanes", "Mostrar u ocultar los carriles de tomas (comping) de la pista seleccionada", "",
         [this, needTrack](const std::string&, std::string& r) {
             Track* t = needTrack(r);
             if (!t) return false;
             if (edit::trackTakeNumbers(*t).empty()) {
                 r = "La pista no tiene tomas grabadas";
                 return false;
             }
             const bool on = takeLanes_.count(t->id) > 0;
             if (on)
                 takeLanes_.erase(t->id);
             else
                 takeLanes_.insert(t->id);
             r = on ? "Carriles de tomas ocultos" : "Carriles de tomas: arrastra sobre una toma para elegirla en ese tramo";
             return true;
         }},
        {"takes.comp", "Comping: en la pista seleccionada suena la toma N en un tramo (segundos)", "2 1.5-3",
         [this, needTrack](const std::string& a, std::string& r) {
             Track* t = needTrack(r);
             if (!t) return false;
             int n = 0;
             double s0 = 0, s1 = 0;
             if (std::sscanf(a.c_str(), "%d %lf-%lf", &n, &s0, &s1) != 3 || s1 <= s0 || s0 < 0) {
                 r = "Formato: 2 1.5-3 (toma 2 de 1,5 s a 3 s)";
                 return false;
             }
             const std::string tid = t->id;
             beginEdit("Comping: toma " + std::to_string(n));
             auto ids = edit::compRange(project_, tid, n, int64_t(s0 * project_.sampleRate),
                                        int64_t(s1 * project_.sampleRate), project_.sampleRate / 100);
             endEdit();
             r = ids.empty() ? "La toma " + std::to_string(n) + " no tiene audio en ese tramo"
                             : "Toma " + std::to_string(n) + " en " + formatTime(s0) + " - " + formatTime(s1);
             return !ids.empty();
         }},
        {"track.send_reverb", "Enviar la pista seleccionada al bus de reverb (lo crea si no hay)", "dB",
         [this, needTrack](const std::string& a, std::string& r) {
             Track* t = needTrack(r);
             if (!t) return false;
             float lv = -14.0f;
             if (!a.empty() && (!parseFloat(a, lv) || lv < -60 || lv > 6)) {
                 r = "Nivel del envio entre -60 y +6 dB";
                 return false;
             }
             const std::string tid = t->id, tname = t->name;
             beginEdit("Envio a reverb");
             std::string busId;
             for (const Bus& b : project_.buses)
                 for (const Effect& e : b.inserts)
                     if (e.type == FxType::Reverb && busId.empty()) busId = b.id;
             if (busId.empty()) busId = createFxBus(*this, 1);
             const bool ok = !busId.empty() && edit::setSend(project_, tid, busId, lv, false);
             endEdit();
             r = ok ? tname + " -> " + project_.findBus(busId)->name + " (" + formatDb(lv) + " dB)"
                    : "No se pudo crear el envio (sin buses o envios libres)";
             return ok;
         }},
        {"render.run", "Exportar ya con los ajustes del dialogo de exportacion", "", [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             showExport_ = true;
             startExport();
             if (!export_.running) {
                 r = "No se pudo empezar la exportacion (mira el aviso)";
                 return false;
             }
             r = "Exportando y verificando el archivo...";
             return true;
         }},
        {"producer.auto", "Mezcla automatica y mastering: streaming, apple, loud, podcast o none", "streaming",
         [this](const std::string& a, std::string& r) {
             std::string err;
             if (!producerAutoStart(a.empty() ? "streaming" : a, err)) {
                 r = err;
                 return false;
             }
             r = "Midiendo cada pista para la mezcla automatica...";
             return true;
         }},
        {"diag.export", "Diagnostico del sistema (crea SURGE_WINDOWS_DIAGNOSTICS.txt sin datos privados)", "",
         [this](const std::string&, std::string& r) {
             if (platform::kIsWeb) {
                 r = "El diagnostico es de la app de PC";
                 return false;
             }
             if (diagRunning_) {
                 r = "Ya se esta creando el diagnostico";
                 return false;
             }
             exportDiagnostics();
             r = "Creando el informe de diagnostico...";
             return true;
         }},
        {"view.producer", "Mostrar SURGE PRODUCER (asistente: pidelo con palabras)", "", [this](const std::string&, std::string& r) {
             showProducer_ = true;
             producer_.focusInput = true;
             r = "SURGE PRODUCER";
             return true;
         }},
        {"clip.import", "Importar audio", "", [this](const std::string&, std::string& r) {
             requestImportDialog();
             r = "Selecciona los archivos";
             return true;
         }},
    };
}

bool App::runCommand(const std::string& line, std::string& result) {
    std::string name = line, arg;
    size_t sp = line.find(' ');
    if (sp != std::string::npos) {
        name = line.substr(0, sp);
        arg = line.substr(sp + 1);
        while (!arg.empty() && arg.front() == ' ') arg.erase(0, 1);
    }
    for (auto& c : commands_)
        if (c.name == name) return c.run(arg, result);
    result = "Comando desconocido: " + name;
    return false;
}

void App::drawCommandPalette() {
    if (showCommandPalette_) {
        ImGui::OpenPopup("##palette");
        showCommandPalette_ = false;
        paletteQuery_[0] = 0;
    }
    const float s = uiScale();
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x / 2, vp->WorkPos.y + 60 * s), ImGuiCond_Always,
                            ImVec2(0.5f, 0));
    ImGui::SetNextWindowSize(ImVec2(dialogWidth(620), 0));
    if (ImGui::BeginPopup("##palette")) {
        ImGui::PushFont(fonts().semibold);
        ImGui::TextUnformatted("Comandos de SURGE");
        ImGui::PopFont();
        ImGui::SameLine();
        ImGui::TextDisabled("Escribe el comando y su valor, p. ej.  track.set_volume -3");
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-1);
        bool enter = ImGui::InputTextWithHint("##q", "Buscar o escribir un comando...", paletteQuery_, sizeof paletteQuery_,
                                              ImGuiInputTextFlags_EnterReturnsTrue);
        std::string q = paletteQuery_;
        std::string qlow = q;
        std::transform(qlow.begin(), qlow.end(), qlow.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        std::string head = qlow.substr(0, qlow.find(' '));
        std::vector<const Command*> matches;
        for (auto& c : commands_) {
            std::string lbl = c.label;
            std::transform(lbl.begin(), lbl.end(), lbl.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
            if (head.empty() || c.name.find(head) != std::string::npos || lbl.find(qlow) != std::string::npos)
                matches.push_back(&c);
        }
        if (enter) {
            std::string line = q;
            bool exact = std::any_of(commands_.begin(), commands_.end(), [&](const Command& c) { return c.name == head; });
            if (!exact && matches.size() >= 1) line = matches.front()->name;
            bool ok = runCommand(line, paletteResult_);
            toast(paletteResult_, ok ? kGreen : kYellow, 4);
            if (ok) ImGui::CloseCurrentPopup();
        }
        ImGui::BeginChild("##list", ImVec2(0, std::min<float>(320 * s, 26 * s * float(matches.size()) + 8)));
        for (auto* c : matches) {
            ImGui::PushID(c->name.c_str());
            if (ImGui::Selectable("##sel", false, 0, ImVec2(0, ImGui::GetTextLineHeight()))) {
                if (c->argHint.empty()) {
                    bool ok = runCommand(c->name, paletteResult_);
                    toast(paletteResult_, ok ? kGreen : kYellow, 4);
                    ImGui::CloseCurrentPopup();
                } else {
                    std::snprintf(paletteQuery_, sizeof paletteQuery_, "%s ", c->name.c_str());
                }
            }
            ImGui::SameLine(8 * s);
            ImGui::PushFont(fonts().mono);
            ImGui::TextColored(vec(kVioletHi), "%s", c->name.c_str());
            ImGui::PopFont();
            ImGui::SameLine(260 * s);
            ImGui::TextUnformatted(c->label.c_str());
            if (!c->argHint.empty()) {
                ImGui::SameLine();
                ImGui::TextDisabled("<%s>", c->argHint.c_str());
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::Separator();
        ImGui::TextDisabled("Ultimo resultado: %s", paletteResult_.empty() ? "-" : paletteResult_.c_str());
        ImGui::TextDisabled("Tambien puedes pedirlo con palabras en SURGE PRODUCER (view.producer).");
        ImGui::EndPopup();
    }
}

// ---------------------------------------------------------------------------

void App::drawHistoryPanel() {
    if (ImGui::Begin("Historial###history", &showHistory_)) {
        ImGui::PushFont(fonts().semibold);
        ImGui::TextUnformatted("Revisiones");
        ImGui::PopFont();
        static char label[96] = "";
        ImGui::SetNextItemWidth(-130 * uiScale());
        ImGui::InputTextWithHint("##revlbl", "descripcion (opcional)", label, sizeof label);
        ImGui::SameLine();
        if (ImGui::Button("Guardar revision", ImVec2(-1, 0))) {
            std::string err;
            std::string tag = createRevision(label, err);
            if (tag.empty())
                toast(err, kYellow);
            else {
                toast("Revision " + tag + " guardada en Revisions/", kGreen);
                label[0] = 0;
            }
        }
        auto revs = listRevisions();
        if (revs.empty()) ImGui::TextDisabled(projectFile_.empty() ? "Guarda el proyecto para crear revisiones."
                                                                    : "Aun no hay revisiones.");
        for (auto it = revs.rbegin(); it != revs.rend(); ++it) {
            ImGui::PushID(it->c_str());
            ImGui::TextUnformatted(pathToUtf8(pathFromUtf8(*it).stem()).c_str());
            ImGui::SameLine(ImGui::GetContentRegionAvail().x - 70 * uiScale() + ImGui::GetCursorPosX() -
                            ImGui::GetCursorPosX());
            if (ImGui::SmallButton("Restaurar")) {
                std::string err;
                if (restoreRevision(*it, err))
                    toast("Revision restaurada (Ctrl+Z vuelve al estado anterior)", kGreen);
                else
                    toast(err, kRed, 8);
            }
            ImGui::PopID();
        }
        ImGui::Separator();
        ImGui::PushFont(fonts().semibold);
        ImGui::TextUnformatted("Acciones");
        ImGui::PopFont();
        auto labels = history_.labels();
        if (labels.empty()) ImGui::TextDisabled("Sin cambios en esta sesion.");
        int i = 0;
        for (auto it = labels.rbegin(); it != labels.rend() && i < 200; ++it, ++i)
            ImGui::TextColored(vec(i == 0 ? kText : kText2), "%s", it->c_str());
    }
    ImGui::End();
}

void App::drawAbout() {
    if (showAbout_) {
        ImGui::OpenPopup("Acerca de");
        showAbout_ = false;
    }
    if (ImGui::BeginPopupModal("Acerca de", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PushFont(fonts().title);
        ImGui::TextUnformatted("SURGE STUDIO AI");
        ImGui::PopFont();
        ImGui::Text("Version %s  -  SURGERAPS", SURGE_VERSION_STRING);
        ImGui::Separator();
        ImGui::TextUnformatted("Componentes de terceros (ver carpeta licenses/):");
        ImGui::BulletText("Dear ImGui - MIT");
        ImGui::BulletText("SDL2 - zlib");
        ImGui::BulletText("miniaudio - dominio publico / MIT-0");
        ImGui::BulletText("nlohmann/json - MIT");
        ImGui::BulletText("Inter y JetBrains Mono - SIL Open Font License 1.1");
        if (ImGui::Button("Cerrar")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void App::drawQuitConfirm() {
    if (quitRequested_) {
        ImGui::OpenPopup("Cambios sin guardar");
        quitRequested_ = false;
    }
    if (ImGui::BeginPopupModal("Cambios sin guardar", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("El proyecto \"%s\" tiene cambios sin guardar.", project_.name.c_str());
        if (vt_.busy == "train") ImGui::TextDisabled("El entrenamiento de voz en curso se pausara y se guardara.");
        ImGui::Separator();
        if (ImGui::Button("Guardar y salir")) {
            if (saveProject()) quitConfirmed_ = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Salir sin guardar")) {
            quitConfirmed_ = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancelar")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void App::drawPathPrompt() {
    if (showPathPrompt_) {
        ImGui::OpenPopup("Ruta");
        showPathPrompt_ = false;
    }
    ImGui::SetNextWindowSize(ImVec2(dialogWidth(640), 0));
    if (ImGui::BeginPopupModal("Ruta", nullptr, ImGuiWindowFlags_NoResize)) {
        ImGui::TextWrapped("%s", pathPromptTitle_.c_str());
        ImGui::TextDisabled("No hay dialogo de archivos del sistema disponible. Tambien puedes usar el Navegador.");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        bool enter = ImGui::InputText("##p", pathPromptBuf_, sizeof pathPromptBuf_, ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::Button("Aceptar") || enter) {
            if (pathPromptCallback_) pathPromptCallback_(pathPromptBuf_);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancelar")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void App::drawSaveWorkspace() {
    if (showSaveWorkspace_) {
        ImGui::OpenPopup("Guardar espacio de trabajo");
        showSaveWorkspace_ = false;
    }
    if (ImGui::BeginPopupModal("Guardar espacio de trabajo", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Guarda la disposicion actual de paneles con un nombre.");
        ImGui::InputText("##ws", workspaceName_, sizeof workspaceName_);
        if (ImGui::Button("Guardar")) {
            size_t n = 0;
            const char* ini = ImGui::SaveIniSettingsToMemory(&n);
            std::string err;
            if (writeFileAtomic(configDirectory() / "workspaces" / pathFromUtf8(sanitizeFileName(workspaceName_) + ".ini"),
                                std::string(ini, n), err))
                toast("Espacio de trabajo guardado", kGreen);
            else
                toast(err, kRed);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancelar")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

}  // namespace surge

namespace surge {

// Lista de proyectos de la carpeta de proyectos (web, o escritorio sin dialogo nativo).
void App::drawProjectList() {
    if (showProjectList_) {
        ImGui::OpenPopup("Mis proyectos");
        showProjectList_ = false;
    }
    const float s = uiScale();
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(560 * s, vp->WorkSize.x - 16), 0), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("Mis proyectos", nullptr, ImGuiWindowFlags_NoSavedSettings)) return;
    ImGui::TextDisabled("%s", platform::kIsWeb ? "Proyectos guardados en este navegador" : settings_.projectsDir.c_str());
    struct Entry {
        std::string name, file;
        fs::file_time_type time;
    };
    std::vector<Entry> list;
    std::error_code ec;
    for (auto& d : fs::directory_iterator(pathFromUtf8(settings_.projectsDir), ec)) {
        if (!d.is_directory(ec)) continue;
        for (auto& f : fs::directory_iterator(d.path(), ec))
            if (f.path().extension() == ".surge") {
                std::error_code e2;
                list.push_back({pathToUtf8(f.path().stem()), pathToUtf8(f.path()), fs::last_write_time(f.path(), e2)});
            }
    }
    std::sort(list.begin(), list.end(), [](const Entry& a, const Entry& b) { return a.time > b.time; });
    ImGui::BeginChild("##plist", ImVec2(0, std::min(320 * s, 40 * s + 34 * s * float(list.size()))));
    if (list.empty()) ImGui::TextDisabled("Todavia no hay proyectos guardados.");
    for (auto& e : list) {
        ImGui::PushID(e.file.c_str());
        if (ImGui::Selectable(e.name.c_str(), false, 0, ImVec2(0, 28 * s))) {
            if (dirty_) {
                toast("Guarda el proyecto actual antes de abrir otro", kYellow, 6);
            } else {
                openProject(e.file);
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    if (ImGui::Button("Cerrar", ImVec2(120 * s, 0))) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

}  // namespace surge
