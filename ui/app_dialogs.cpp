// Dialogos: audio, exportacion, monitor, comandos, historial, recuperacion.
#include <cfloat>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "imgui_internal.h"
#include "services/projects/fx_presets.h"
#include "dsp/analysis/loudness.h"
#include "engine/timeline/edit_time.h"
#include "services/producer/mix_moves.h"
#include "services/projects/project_io.h"
#include "services/projects/project_shelf.h"
#include "services/util/sysinfo.h"
#include "services/projects/templates.h"
#include "ui/app.h"
#include "ui/beat/beat_ui.h"
#include "ui/command_search.h"
#include "ui/components/widgets.h"
#include "ui/mobile/phone.h"
#include "ui/platform/file_dialogs.h"
#include "ui/song/song_ui.h"
#include "ui/theme/theme.h"
#include "ui/timeline/clip_tools.h"
#include "ui/timeline/sections_band.h"
#include "ui/voice_lab/voice_ui.h"
#include "json.hpp"
#include "surge_version.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;

void App::drawDialogs() {
    drawNewProjectDialog();
    drawFirstRun();
    if (!phone::on()) drawAudioSettings(), drawExportDialog();  // alli son herramientas a pantalla completa
    drawCommandPalette();
    drawAbout();
    drawQuitConfirm();
    drawPathPrompt();
    drawProjectList();
    drawSaveWorkspace();

    // Quedo algo sin guardar la vez anterior.
    if ((recovery_.ok || !lostTake_.lanes.empty()) && !showFirstRun_ && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) ImGui::OpenPopup("Quedó algo sin guardar");
    const float s = uiScale();
    centreNext(520);
    if (ImGui::BeginPopupModal("Quedó algo sin guardar", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
        const std::string song = recovery_.ok ? recovery_.name : lostTake_.song;
        const bool away = recovery_.away || lostTake_.away;
        ImGui::PushFont(fonts().semibold);
        ImGui::TextWrapped("%s", (song.empty() ? std::string("Una canción sin nombre") : "«" + song + "»").c_str());
        ImGui::PopFont();
        if (!lostTake_.lanes.empty()) {
            const auto& lanes = lostTake_.lanes;
            double longest = 0;
            for (const auto& l : lanes) longest = std::max(longest, l.seconds);
            const std::string what = lanes.size() == 1 ? "la pista «" + lanes[0].name + "»" : std::to_string(lanes.size()) + " pistas";
            const std::string end = recovery::when(lostTake_.made);
            ImGui::TextWrapped("Se cerró mientras grababas en %s. Hay %d:%02d grabados (%s) y vuelven a su sitio.", what.c_str(), int(longest) / 60, int(longest) % 60, end.c_str());
        }
        if (recovery_.ok) ImGui::TextWrapped("Última copia automática: %s.", recovery::when(recovery_.made).c_str());
        ImGui::PushStyleColor(ImGuiCol_Text, vec(kText2));
        if (recovery_.saved) ImGui::TextWrapped("Guardaste la canción por última vez %s. Ese archivo no cambia hasta que guardes.", recovery::when(recovery_.saved).c_str());
        else if (away) ImGui::TextWrapped("%s no están donde estaban. Si es un disco que no está conectado, pulsa «Luego», conéctalo y vuelve a abrir el programa.",
                                          recovery_.ok && recovery_.away ? "La canción y sus audios" : "El archivo de la canción y la grabación");
        else if (recovery_.ok ? recovery_.project.empty() : lostTake_.project.empty()) ImGui::TextWrapped("Esta canción no llegó a guardarse. Al recuperarla, guárdala.");
        ImGui::PopStyleColor();
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        // Con la interfaz grande en un teléfono no caben los dos en fila.
        const bool stack = ImGui::GetContentRegionAvail().x < 350 * s;
        if (primaryButton("Recuperarla", ImVec2(stack ? -1 : 180 * s, 0))) {
            const recovery::Copy copy = std::exchange(recovery_, {});
            const recovery::Take take = std::exchange(lostTake_, {});
            bool open = false;
            if (copy.ok) {
                open = openProject(copy.file);
                if (open) {
                    projectFile_ = copy.project;  // al guardar se escribe en su proyecto
                    dirty_ = true;
                    // Lo apartado se queda hasta que haya otra copia (o se guarde), y con la toma, hasta que este en su sitio.
                    fromPending_ = take.lanes.empty();
                    takeAway_ = take.away;
                    if (fromPending_) autosaveTick(true);
                    if (take.lanes.empty()) toast("Recuperada. Guárdala para que quede a salvo.", kGreen, 8);
                } else {
                    recovery::discard(desk_.pending());  // no se puede leer: se aparta y no se vuelve a ofrecer
                    platform::persistStorage();
                }
            }
            if (!open && !take.project.empty()) open = openProject(take.project);
            if (!take.lanes.empty()) {
                if (!open) {
                    newUntitledProject();
                    if (!take.song.empty()) project_.name = take.song;
                }
                rescueTake(take);
            }
            ImGui::CloseCurrentPopup();
        }
        if (!stack) ImGui::SameLine();
        if (sideButton("No la quiero", stack ? -1.0f : 140 * s)) {
            recovery::discard(desk_.pending());
            platform::persistStorage();
            recovery_ = {};
            lostTake_ = {};
            ImGui::CloseCurrentPopup();
        }
        if (away) {  // no se toca nada: la proxima vez se vuelve a ofrecer
            if (!stack) ImGui::SameLine();
            if (sideButton("Luego", stack ? -1.0f : 100 * s)) {
                recovery_ = {};
                lostTake_ = {};
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
    }
}

// Ventana de pregunta: ancho fijo y siempre en el centro, aunque cambie de alto o el movil gire.
void App::centreNext(float w) {
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(dialogWidth(w), 0));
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
    if (beginPanel("Audio y dispositivos", &showAudioSettings_, Icon::Gear, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse)) {
        static std::vector<std::string> outs;
        if (ImGui::IsWindowAppearing() || ImGui::Button("Volver a detectar dispositivos")) outs = engine_.outputDevices();
        ImGui::Separator();
        const auto label = [this](const char* text) {
            if (phone::touch() && !narrowScreen()) ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(text);
            labelGap(170);
        };
        label("Salida");
        ImGui::SetNextItemWidth(-1);
        if (ui::beginCombo("##out", settings_.outputDevice.empty() ? "Predeterminada del sistema"
                                                                      : settings_.outputDevice.c_str())) {
            if (ImGui::Selectable("Predeterminada del sistema", settings_.outputDevice.empty()))
                settings_.outputDevice.clear();
            for (auto& o : outs)
                if (ImGui::Selectable(o.c_str(), o == settings_.outputDevice)) settings_.outputDevice = o;
            ImGui::EndCombo();
        }
        label("Búfer");
        ImGui::SetNextItemWidth(160 * s);
        if (ui::beginCombo("##buf", (std::to_string(settings_.bufferFrames) + " muestras").c_str())) {
            for (int b : bufferSizes())
                if (ImGui::Selectable((std::to_string(b) + " muestras").c_str(), b == settings_.bufferFrames))
                    settings_.bufferFrames = b;
            ImGui::EndCombo();
        }
        label("Frecuencia");
        if (hasProject_) {
            alignLabel();
            ImGui::Text("%d Hz (la del proyecto)", project_.sampleRate);
            ImGui::SameLine();
            helpMarker("El dispositivo se abre a la frecuencia del proyecto. Si el hardware usa otra, el sistema "
                       "convierte automáticamente.");
        } else {
            int r = settings_.sampleRate == 44100 ? 0 : 1;
            if (ui::radio("44,1 kHz", &r, 0)) settings_.sampleRate = 44100;
            ImGui::SameLine();
            if (ui::radio("48 kHz", &r, 1)) settings_.sampleRate = 48000;
        }
        if (primaryButton("Aplicar", ImVec2(130 * s, 0))) applyAudioSettings();
        ImGui::SameLine();
        ImGui::TextDisabled("El cambio reinicia el dispositivo sin perder la posición.");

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
                ImGui::TextWrapped("%s", v.c_str());
            };
            char b[128];
            row("Sistema de audio", st.running ? st.backend : "detenido");
            row("Dispositivo", st.running ? deviceLabel(st.deviceName) : "-");
            row("Frecuencia", st.running ? std::to_string(st.sampleRate) + " Hz" : "-");
            std::snprintf(b, sizeof b, "%d muestras x %d periodos", st.bufferFrames, std::max(1, st.periods));
            row("Búfer concedido", st.running ? b : "-");
            std::snprintf(b, sizeof b, "%.2f ms (calculada por el búfer, no medida)", st.reportedOutputLatencyMs);
            row("Latencia de salida", st.running ? b : "-");
            row("Entrada", st.inputRunning ? deviceLabel(st.inputDeviceName) : (settings_.inputEnabled ? "no disponible" : "desactivada"));
            row("Latencia de efectos", "compensada: los que tardan se adelantan para salir a la vez");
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
        if (platform::kIsWeb) dimText("El micrófono lo elige el navegador: se cambia en los permisos de la página.");
        else if (!phone::touch()) pendingBadge("ASIO: pendiente (se usa WASAPI en Windows).");
        if (st.nullBackend)
            ImGui::TextColored(vec(kYellow), "No se encontró ningún dispositivo de salida. El reloj del motor avanza, "
                                             "pero no suena nada.");
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------

// «Ocupará unos 7 MB. », para lo que se ha elegido en Exportar.
std::string App::exportSize(double tail) const {
    const Clip* c = export_.range == 2 ? project_.findClip(selectedClip_) : nullptr;
    const double frames = export_.range == 1 ? double(project_.loopEnd - project_.loopStart) : c ? double(c->length) : double(project_.contentEnd());
    const double rate = export_.rate == 1 ? 44100 : export_.rate == 2 ? 48000 : project_.sampleRate;
    // Por segundo y en estéreo. Un FLAC se queda en algo más de la mitad de su WAV, y un V0, cerca de 245 kb/s.
    const double each[] = {rate * 4, rate * 6, rate * 8, rate * 2.4, rate * 3.9, 40000, 30600, 24000};
    double files = 1;
    if (export_.stems && !c) files = double(std::count_if(project_.tracks.begin(), project_.tracks.end(), [](const Track& t) { return !t.clips.empty(); }));
    const double mb = files * (frames / std::max(1, project_.sampleRate) + tail) * each[std::clamp(export_.format, 0, 7)] / 1e6;
    if (mb < 0.05) return {};
    char text[64];
    std::snprintf(text, sizeof text, mb < 3 ? "Ocupará unos %.1f MB. " : "Ocupará unos %.0f MB. ", mb);
    for (char* p = text; *p; ++p)
        if (*p == '.' && p[1] != ' ') *p = ',';
    return text;
}

void App::drawExportDialog() {
    if (!showExport_) return;
    const float s = uiScale();
    ImGui::SetNextWindowSizeConstraints(ImVec2(dialogWidth(600), 0), ImVec2(dialogWidth(600), ImGui::GetMainViewport()->WorkSize.y));
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (beginPanel("Exportar###exportwin", &showExport_, Icon::Export,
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
        // En el teléfono, el botón se queda abajo, y al acabar sale la hoja de compartir.
        const bool ph = phone::on();
        const auto go = [&] {
            if (export_.waiting) {
                dimText("Esperando a que terminen de prepararse los audios. Empieza sola.");
                if (sideButton("Cancelar", 110 * s)) export_.waiting = false;
            } else if (!export_.running) {
                if (primaryButton(ph ? "Sacar la canción" : "Exportar", ImVec2(ph ? -1 : 170 * s, 0))) startExport();
            } else {
                ImGui::ProgressBar(float(export_.progress ? export_.progress->fraction.load() : 0.0), ImVec2(-110 * s, tap(0)));
                ImGui::SameLine();
                if (ImGui::Button("Cancelar", ImVec2(-1, 0)) && export_.progress) export_.progress->cancel.store(true);
            }
        };
        if (ph) ImGui::BeginChild("##opciones", ImVec2(0, -(tap(0) + ImGui::GetStyle().ItemSpacing.y) - (export_.waiting ? 2 * ImGui::GetTextLineHeightWithSpacing() : 0)));
        static bool typing = false;  // el nombre se puede dejar vacio mientras se escribe otro
        if (!export_.fileName[0] && !typing) std::snprintf(export_.fileName, sizeof export_.fileName, "%s", project_.name.c_str());
        ImGui::BeginDisabled(export_.running);
        auto label = [&](const char* text) {
            if (!ph || !narrowScreen()) ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(text);
            labelGap(160);
        };
        label("Rango");
        const bool hasLoop = project_.loopEnd > project_.loopStart;
        const bool hasClip = project_.findClip(selectedClip_) != nullptr;
        if ((export_.range == 1 && !hasLoop) || (export_.range == 2 && !hasClip)) export_.range = 0;
        ui::radio("Proyecto completo", &export_.range, 0);
        if (hasLoop) {
            ui::sameLineIfFits(ui::markWidth("Zona de bucle"));
            ui::radio("Zona de bucle", &export_.range, 1);
        }
        if (hasClip) {
            ui::sameLineIfFits(ui::markWidth("Clip seleccionado"));
            ui::radio("Clip seleccionado", &export_.range, 2);
        }
        double tail = 0;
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
            tail = std::min(60.0, tt + bt + chainTail(project_.masterInserts));
            if (tail > 0.0) {
                ImGui::Dummy(ImVec2(1, 0));
                labelGap(160);
                ImGui::TextDisabled("%s", export_.stems ? "Todas duran lo mismo: al final queda sitio para los ecos" : "Acaba cuando se apaga lo último que suena");
            }
        }
        label("Formato");
        static const char* fmts[] = {"WAV PCM 16 bits",      "WAV PCM 24 bits",          "WAV 32 bits flotante",
                                     "FLAC 16 bits",         "FLAC 24 bits",             "MP3 320 kb/s (CBR)",
                                     "MP3 V0 (VBR, ~245 kb/s)", "MP3 192 kb/s (CBR)"};
        const bool isMp3 = export_.format >= 5;
        ImGui::SetNextItemWidth(220 * s);
        ui::combo("##fmt", &export_.format, fmts, IM_ARRAYSIZE(fmts));
        sameLineIfFits(markWidth("Suavizar (dither)"));
        ImGui::BeginDisabled(export_.format == 2 || isMp3);
        ui::checkbox("Suavizar (dither)", &export_.dither);
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Al pasar a 16 o 24 bits, un ruido que no se oye evita que los finales suaves suenen sucios (TPDF). Mejor dejarlo puesto.");
        {
            ImGui::Dummy(ImVec2(1, 0));
            labelGap(160);
            std::string why;
            if (isMp3 && !mp3Available(&why)) {
                ImGui::PushTextWrapPos(0);
                ImGui::TextColored(vec(why.rfind("Preparando", 0) == 0 ? kText2 : kRed), "%s", why.c_str());
                ImGui::PopTextWrapPos();
            } else {
                const char* use = isMp3 ? "Para mandarla y para el móvil." : export_.format == 2 ? "Para seguir mezclándola en otro programa." : "Sin perder nada: para subirla a las tiendas.";
                dimText("%s%s", exportSize(tail).c_str(), use);
            }
        }
        label("Frecuencia");
        {
            const int own = isMp3 ? mp3OutputRate(project_.sampleRate) : project_.sampleRate;
            char first[80];
            std::snprintf(first, sizeof first, own == project_.sampleRate ? "%g kHz (la de la canción)" : "%g kHz", own / 1000.0);
            for (char* c = first; *c; ++c)
                if (*c == '.') *c = ',';
            const char* rates[] = {first, "44,1 kHz (tiendas y CD)", "48 kHz (vídeo)"};
            ImGui::SetNextItemWidth(220 * s);
            ui::combo("##rate", &export_.rate, rates, IM_ARRAYSIZE(rates));
        }
        if (project_.mastering.active && (export_.range == 2 || !export_.stems || export_.stemsMaster)) {
            label("Mastering");
            const auto& m = project_.mastering;
            if (masteringBypassed())
                ImGui::TextColored(vec(kYellow), "Desactivado (A/B en la ventana Mastering): se exportará sin mastering");
            else
                ImGui::TextDisabled("Activo: objetivo %.0f LUFS, techo %.1f dBTP", m.targetLufs, m.ceilingDb);
            if (export_.normalize && !masteringBypassed()) {
                ImGui::Dummy(ImVec2(1, 0));
                labelGap(160);
                ImGui::TextColored(vec(kYellow), "Normalizar cambia el nivel y el techo que fijó el mastering");
            }
            if (isMp3 && m.ceilingDb > -1.0f && !masteringBypassed()) {
                ImGui::Dummy(ImVec2(1, 0));
                labelGap(160);
                ImGui::TextColored(vec(kYellow), "Con MP3 conviene un techo de -1 dBTP o menos: la codificación sube los picos");
            }
        }
        if (songui::guideOver(*this)) {   // en una canción desde la letra, el sinte que toca la melodía dobla la voz grabada
            label("Melodía de guía");
            ImGui::TextColored(vec(kYellow), "Suena encima de tu voz");
            sameLineIfFits(buttonWidth("Callarla"));
            if (ui::smallButton("Callarla")) songui::muteGuide(*this, true);
        }
        label("Normalizar");
        ui::checkbox("##norm", &export_.normalize);
        ImGui::SameLine();
        ImGui::BeginDisabled(!export_.normalize);
        ImGui::SetNextItemWidth(120 * s);
        ui::sliderFloat("##normdb", &export_.normalizeDb, -12.0f, 0.0f, "pico %.1f dBFS");
        ImGui::EndDisabled();
        if (export_.normalize && export_.stems && export_.range != 2) {
            ImGui::Dummy(ImVec2(1, 0));
            labelGap(160);
            ImGui::PushStyleColor(ImGuiCol_Text, vec(kYellow));
            ImGui::TextWrapped("Cada pista sube por su cuenta: juntas ya no suenan como la mezcla.");
            ImGui::PopStyleColor();
        }
        label("Pistas por separado");
        const bool oneClip = export_.range == 2;
        bool stems = export_.stems && !oneClip;
        ImGui::BeginDisabled(oneClip);
        if (ui::checkbox("Exportar cada pista como archivo (stems)", &stems)) export_.stems = stems;
        ImGui::EndDisabled();
        if (oneClip) dimText("Sale solo ese clip, con los efectos de su pista y los del master.");
        if (stems) {
            ImGui::Dummy(ImVec2(1, 0));
            labelGap(160);
            ImGui::BeginGroup();
            ui::checkbox("Pasarlas también por el máster", &export_.stemsMaster);
            dimText(export_.stemsMaster ? "Cada una sale ya comprimida y al volumen final. Juntas sonarían más fuerte que la canción: son para usarlas sueltas."
                                        : "Con sus efectos y su volumen, y sin los del máster: juntas suenan como tu mezcla antes de masterizar. Para mezclarlas en otro programa.");
            ImGui::EndGroup();
        }
        label("Nombre");
        ImGui::SetNextItemWidth(-1);
        ImGui::InputText("##fname", export_.fileName, sizeof export_.fileName);
        typing = ImGui::IsItemActive();
        std::string dir = projectFile_.empty() ? settings_.projectsDir + "/Exports" : projectDir() + "/Exports";
        if (platform::kIsWeb && phone::touch())
            dimText(stems ? "Al acabar puedes guardarlas o mandarlas, juntas en un ZIP." : "Al acabar puedes mandarla por WhatsApp o por donde quieras, o guardarla en este aparato.");
        else if (platform::kIsWeb)
            dimText(stems ? "Se descargan juntas en un ZIP, en la carpeta de descargas del navegador." : "Se descarga en la carpeta de descargas del navegador.");
        else {
            ImGui::TextDisabled("Destino: %s", fitPath(dir, ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize("Destino: ").x).c_str());
            ImGui::SetItemTooltip("%s", dir.c_str());
        }
        ImGui::EndDisabled();
        if (!ph) ImGui::Separator(), go();

        const bool old = !export_.results.empty() && export_.of != history_.topId();
        if (old) {
            ImGui::Separator();
            ImGui::TextDisabled("Lo último que exportaste es de antes de tus cambios: %s", pathToUtf8(export_.results.front().path.filename()).c_str());
        }
        // Informe con altura maxima: con muchas pistas se desplaza en lugar de salirse de la pantalla.
        const bool report = !export_.results.empty() && !old;
        if (report) {
            ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(FLT_MAX, (ph ? 9000 : 300) * s));
            ImGui::BeginChild("##exportresults", ImVec2(0, 0), ImGuiChildFlags_AutoResizeY);
        }
        for (size_t i = 0; report && i < export_.results.size(); ++i) {
            const ExportResult& r = export_.results[i];
            ImGui::PushID(int(i));
            ImGui::Separator();
            if (!r.ok) {
                ImGui::PushStyleColor(ImGuiCol_Text, vec(kRed));
                ImGui::TextWrapped("%s: %s", pathToUtf8(r.path.filename()).c_str(), r.error.c_str());
                ImGui::PopStyleColor();
                ImGui::PopID();
                continue;
            }
            ImGui::TextColored(vec(r.verify.allOk() ? kGreen : kRed), "%s  %s",
                               r.verify.allOk() ? "Verificado" : "Problemas en la verificación",
                               pathToUtf8(r.path.filename()).c_str());
            dimText("Mezcla: pico %.2f dBFS  |  True Peak %.2f dBTP (4x)  |  %.1f LUFS integrados  |  RMS %.1f dBFS",
                    r.levels.samplePeakDb, r.levels.truePeakDb, r.levels.integratedLufs, r.levels.rmsDb);
            dimText("Archivo leído de nuevo: pico %.2f dBFS", r.verify.peakReadDb);
            auto chk = [&](bool ok, const char* label) {
                drawIcon(ImGui::GetWindowDrawList(), ok ? Icon::Check : Icon::Cross,
                         ImVec2(ImGui::GetCursorScreenPos().x + 7 * s, ImGui::GetCursorScreenPos().y + ImGui::GetTextLineHeight() / 2),
                         12 * s, col(ok ? kGreen : kRed));
                ImGui::Dummy(ImVec2(16 * s, ImGui::GetTextLineHeight()));
                ImGui::SameLine();
                ImGui::TextUnformatted(label);
                sameLineIfFits(96 * s);
            };
            chk(r.verify.reopened, "Reabierto");
            chk(r.verify.durationOk, "Duración");
            chk(r.verify.channelsOk, "Canales");
            chk(r.verify.sampleRateOk, "Frecuencia");
            chk(r.verify.peakOk, "Nivel");
            chk(r.verify.notEmpty, "No está vacío");
            ImGui::NewLine();
            ImGui::TextDisabled("%s  |  calculado en %.2f s", formatTime(r.verify.seconds).c_str(),
                                r.renderSeconds);
            if (!r.verify.detail.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, vec(kYellow));
                ImGui::TextWrapped("%s", r.verify.detail.c_str());
                ImGui::PopStyleColor();
            }
            if (r.levels.samplePeakDb > 0.0 && r.verify.peakReadDb < r.levels.samplePeakDb - 0.1)
                ImGui::TextColored(vec(kRed),
                                   "La mezcla supera 0 dBFS en %.2f dB y el archivo PCM queda recortado (saturación digital).\n"
                                   "Baja el volumen del master o activa Normalizar.",
                                   r.levels.samplePeakDb);
            else if (r.levels.truePeakDb > 0.0)
                ImGui::TextColored(vec(kYellow), "Aviso: hay picos entre muestras por encima de 0 dBTP (posible saturación al convertir).");
            if (!platform::kIsWeb && ui::smallButton("Abrir carpeta"))
                platform::revealInFileManager(pathToUtf8(r.path.parent_path()));
            ImGui::PopID();
        }
        if (report) ImGui::EndChild();
        if (ph) ImGui::EndChild(), go();
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------

void App::drawMonitor() {
    if (beginPanel("Monitor del sistema###monitor", &showMonitor_, Icon::Monitor)) {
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
            row("Dispositivo", deviceLabel(st.deviceName));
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
        if (ImGui::Button("Exportar diagnóstico")) {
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
            const fs::path f = (platform::kIsWeb ? fs::path("/tmp") : configDirectory()) / pathFromUtf8("diagnostico_" + timestampForFilename() + ".json");
            if (!writeFileAtomic(f, j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace), err)) {
                toast(err, kRed);
            } else if (platform::kIsWeb) {
                platform::webDownloadFile(pathToUtf8(f), pathToUtf8(f.filename()));
                toast("Diagnóstico descargado", kGreen);
            } else {
                toast("Diagnóstico guardado en " + pathToUtf8(f), kGreen, 8);
            }
        }
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------
// Comandos internos
// ---------------------------------------------------------------------------

// Un numero como lo escribe cualquiera: "97,5", "-3 dB", "120 bpm". Con otra cosa detras no vale: seria hacer algo que no ha pedido.
static bool parseFloat(const std::string& text, float& out) {
    std::string s = text;
    std::replace(s.begin(), s.end(), ',', '.');
    char* end = nullptr;
    out = std::strtof(s.c_str(), &end);
    if (end == s.c_str() || !std::isfinite(out)) return false;
    return !std::any_of(end, end + std::strlen(end), [](unsigned char c) { return std::isdigit(c) != 0; });  // "3 veces" o "-2 dB" si; "97.5.3" no
}
static std::string plainNumber(float v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.2f", double(v));
    std::string s = b;
    while (s.back() == '0') s.pop_back();
    if (s.back() == '.') s.pop_back();
    std::replace(s.begin(), s.end(), '.', ',');
    return s;
}

void App::registerCommands() {
    auto needProject = [this](std::string& r) {
        if (!hasProject_) r = "No hay ningún proyecto abierto";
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
        {"project.new", "Nuevo proyecto", "", [this](const std::string&, std::string& r) {
             showNewProject_ = true;
             r = "Nuevo proyecto";
             return true;
         }},
        {"project.open", "Abrir un proyecto ('ultimo': el último que se guardó)", "[ultimo]", [this](const std::string& a, std::string& r) {
             r = "Abrir un proyecto";
             if (a != "ultimo") return requestOpenProject(), true;
             for (const std::string& file : settings_.recentProjects)
                 if (!hasProject_ || file != projectFile_) return switchProject(std::string(file)), true;
             r = "No hay ninguna canción guardada antes";
             return false;
         }},
        {"project.close", "Cerrar el proyecto", "", [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             leaveProject([this] { closeProject(); });
             r = "Cerrar la canción";
             return true;
         }},
        {"project.download", platform::kIsWeb ? "Descargar el proyecto con sus audios (.zip)" : "Guardar una copia del proyecto en ZIP, con sus audios", "",
         [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             downloadProject();
             r = "Preparando el ZIP";
             return true;
         }},
        {"audio.devices", "Audio y dispositivos: salida, búfer y micrófono", "", [this](const std::string&, std::string& r) {
             showAudioSettings_ = true;
             r = "Audio y dispositivos";
             return true;
         }},
        {"project.create_snapshot", "Guardar revisión (REVnn)", "descripción, opcional",
         [this, needProject](const std::string& a, std::string& r) {
             if (!needProject(r)) return false;
             std::string err;
             std::string tag = createRevision(a, err);
             r = tag.empty() ? err : "Revisión " + tag + " guardada";
             return !tag.empty();
         }},
        {"project.set_tempo", "Cambiar tempo", "bpm", [this, needProject](const std::string& a, std::string& r) {
             float v;
             if (!needProject(r)) return false;
             if (!parseFloat(a, v) || v < 20 || v > 999) {
                 r = "Indica un tempo entre 20 y 999";
                 return false;
             }
             setTempo(v);
             r = "Tempo: " + plainNumber(v) + " BPM";
             return true;
         }},
        {"project.set_key", "Declarar tonalidad", "p. ej. C#m", [this, needProject](const std::string& a, std::string& r) {
             if (!needProject(r)) return false;
             int key = 0;
             pitch::Scale scale = pitch::Scale::Minor;
             if (!a.empty() && !pitch::parseKey(a, key, scale)) {
                 r = "No entiendo «" + a + "». Prueba con «la menor», «Do#m» o «Bb»";
                 return false;
             }
             setKey(a.empty() ? "" : analysis::projectKeyName(key, scale != pitch::Scale::Major));  // el nombre corto de la barra de arriba
             r = "Tonalidad: " + project_.key;
             return true;
         }},
        {"track.create", "Crear pista de audio", "nombre, opcional", [this, needProject](const std::string& a, std::string& r) {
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
        {"track.create_instrument", "Crear pista de instrumento por su nombre", "piano, 808, flauta, campanas...", [this, needProject](const std::string& a, std::string& r) {
             if (!needProject(r)) return false;
             InstrumentType type = InstrumentType::Synth;
             const InstrumentPreset* sound = nullptr;
             if (!findInstrument(a, type, sound)) {
                 r = a.empty() ? "Di qué instrumento: piano, 808, flauta, campanas, guitarra, cuerdas..." : "No hay un instrumento que se llame «" + a + "»";
                 return false;
             }
             addInstrumentTrack(type, sound);
             r = std::string("Pista creada: ") + (sound ? sound->name : instrumentInfo(type).name);
             return true;
         }},
        {"track.create_drums", "Crear pista de batería SURGE Drums (mapa General MIDI)", "",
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
             else if (!showPianoRoll_) togglePianoRoll();  // con las notas de la pista elegida
             else openWindow(&showPianoRoll_);
             r = "Piano roll";
             return true;
         }},
        {"track.create_vocal", "Crear pista vocal", "nombre, opcional", [this, needProject](const std::string& a, std::string& r) {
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
        {"track.mute", "Silenciar o volver a oír la pista", "[on|off]", [this, needTrack](const std::string& a, std::string& r) {
             Track* t = needTrack(r);
             if (!t) return false;
             beginEdit("Mute");
             t->mute = a.empty() ? !t->mute : a == "on";
             endEdit();
             r = t->mute ? "Pista silenciada" : "Pista activa";
             return true;
         }},
        {"track.solo", "Solo de pista", "[on|off]", [this, needTrack](const std::string& a, std::string& r) {
             Track* t = needTrack(r);
             if (!t) return false;
             beginEdit("Solo");
             t->solo = a.empty() ? !t->solo : a == "on";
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
        {"track.delete", "Quitar la pista elegida, con todo lo que tiene", "", [this, needTrack](const std::string&, std::string& r) {
             if (!needTrack(r)) return false;
             selectedClip_.clear();
             deleteSelection();
             r = "Pista eliminada (Ctrl+Z para recuperarla)";
             return true;
         }},
        {"clip.delete", "Borrar los clips elegidos", "", [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             const size_t n = selectedClipIds().size();
             if (!n) {
                 r = "Elige primero el clip: un toque encima de él";
                 return false;
             }
             deleteSelection();
             r = n == 1 ? "Clip borrado (Ctrl+Z lo recupera)" : std::to_string(n) + " clips borrados (Ctrl+Z los recupera)";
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
        {"clip.stretch", "Velocidad del clip sin cambiar el tono (100 = normal)", "%", [this, needClip](const std::string& a, std::string& r) {
             float v;
             if (!needClip(r)) return false;
             if (!parseFloat(a, v) || v < 25 || v > 400) {
                 r = "Indica un porcentaje entre 25 y 400 (200 = el doble de rápido)";
                 return false;
             }
             const int n = clips::change(*this, "Velocidad del clip", [v](auto& s, bool midi) { s.ratio = midi ? s.ratio * 100.0 / v : 100.0 / v; });
             r = n ? "Velocidad: " + a + " %" : "Ya va a esa velocidad";
             return n > 0;
         }},
        {"clip.pitch", "Tono del clip (semitonos arriba o abajo del original)", "semitonos", [this, needClip](const std::string& a, std::string& r) {
             float v;
             if (!needClip(r)) return false;
             if (!parseFloat(a, v) || v < -24 || v > 24) {
                 r = "Indica semitonos entre -24 y +24";
                 return false;
             }
             const int n = clips::change(*this, "Tono del clip", [v](auto& s, bool) { s.semitones = v; });
             r = n ? "Tono: " + a + " semitonos" : "Ya está en ese tono";
             return n > 0;
         }},
        {"clip.reverse", "Poner el clip al revés", "", [this, needClip](const std::string&, std::string& r) {
             if (!needClip(r)) return false;
             const int n = clips::change(*this, "Al revés", [](auto& s, bool) { s.reverse = !s.reverse; });
             r = n ? "Al revés" : "No se puede dar la vuelta a ese clip";
             return n > 0;
         }},
        {"clip.fit_tempo", "Ajustar el clip al tempo de la canción (se mide solo, o escribe sus BPM)", "bpm, opcional", [this, needClip](const std::string& a, std::string& r) {
             float v = 0;
             if (!needClip(r)) return false;
             if (!a.empty() && (!parseFloat(a, v) || v < 20 || v > 400)) {
                 r = "Indica los BPM del audio, entre 20 y 400, o nada para medirlos";
                 return false;
             }
             clips::fitTempo(*this, v);
             r = v > 0 ? "Ajustando de " + a + " BPM" : "Midiendo el tempo del clip";
             return true;
         }},
        {"clip.adopt_tempo", "Poner la canción al tempo del clip", "", [this, needClip](const std::string&, std::string& r) {
             if (!needClip(r)) return false;
             clips::adoptTempo(*this);
             r = "Midiendo el tempo del clip";
             return true;
         }},
        {"clip.repeat", "Repetir el clip varias veces seguidas (por defecto 1)", "veces", [this, needClip](const std::string& a, std::string& r) {
             float v = 1;
             if (!needClip(r)) return false;
             if (!a.empty() && (!parseFloat(a, v) || v < 1 || v > 128)) {
                 r = "Indica cuántas copias, de 1 a 128";
                 return false;
             }
             clips::repeat(*this, int(v));
             r = v < 2 ? "Clip repetido" : "Clip repetido " + std::to_string(int(v)) + " veces";
             return true;
         }},
        {"clip.normalize", "Normalizar el clip: sube o baja hasta que su pico quede a ese nivel (por defecto -1)", "dB", [this, needClip](const std::string& a, std::string& r) {
             float v = -1;
             if (!needClip(r)) return false;
             if (!a.empty() && (!parseFloat(a, v) || v < -40 || v > 0)) {
                 r = "Indica un nivel entre -40 y 0 dB";
                 return false;
             }
             clips::normalize(*this, v);
             r = "Normalizado a " + formatDb(v) + " dB";
             return true;
         }},
        {"clip.consolidate", "Unir los clips elegidos en uno solo (uno por pista)", "", [this, needClip](const std::string&, std::string& r) {
             if (!needClip(r)) return false;
             clips::consolidate(*this);
             r = "Uniendo los clips";
             return true;
         }},
        {"section.create", "Empezar una parte de la canción en el cursor: intro, verso, estribillo...", "nombre", [this, needProject](const std::string& a, std::string& r) {
             if (!needProject(r)) return false;
             if (a.empty()) {
                 r = "Indica el nombre: Intro, Verso, Estribillo, Puente, Drop, Final...";
                 return false;
             }
             sections::create(*this, snapPosition(engine_.position(), false), a.substr(0, 40));
             r = "Empieza " + a;
             return true;
         }},
        {"section.duplicate", "Duplicar la parte de la canción en la que está el cursor, con todas sus pistas", "", [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             const int64_t at = engine_.position();
             for (const auto& b : sections::list(project_))
                 if (b.from <= at && at < b.to) {
                     beginEdit("Duplicar: " + b.name);
                     setClipSelection(edit::duplicateTime(project_, b.from, b.to, b.to));
                     endEdit();
                     r = "Duplicada: " + b.name;
                     return true;
                 }
             r = phone::touch() ? "El cursor no está en ninguna parte: tócala, o ponla tocando encima de la regla" : "El cursor no está en ninguna parte: márcalas con doble clic encima de la regla";
             return false;
         }},
        {"time.insert", "Insertar compases vacíos en el cursor, en todas las pistas", "compases", [this, needProject](const std::string& a, std::string& r) {
             float v = 0;
             if (!needProject(r)) return false;
             if (!parseFloat(a, v) || v < 1 || v > 256) {
                 r = "Indica cuántos compases, de 1 a 256";
                 return false;
             }
             beginEdit("Insertar compases");
             edit::insertTime(project_, snapPosition(engine_.position(), false), std::llround(std::floor(v) * project_.samplesPerBar()));
             endEdit();
             r = "Insertados " + std::to_string(int(v)) + " compases";
             return true;
         }},
        {"time.delete", "Quitar de la canción la zona de bucle, en todas las pistas, y cerrar el hueco", "", [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             if (project_.loopEnd <= project_.loopStart) {
                 r = "Marca antes la zona: Mayúsculas y arrastrar en la regla";
                 return false;
             }
             beginEdit("Borrar y cerrar el hueco");
             edit::deleteTime(project_, project_.loopStart, project_.loopEnd);
             endEdit();
             r = "Zona borrada (Ctrl+Z la recupera)";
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
             std::vector<float> ms;
             std::istringstream in(a);
             for (std::string w; in >> w;)
                 if (float v = 0; parseFloat(w, v)) ms.push_back(v);
             if (ms.empty() || ms.size() > 2 || *std::min_element(ms.begin(), ms.end()) < 0) {
                 r = "Indica milisegundos: entrada [salida]";
                 return false;
             }
             const float fi = ms[0], fo = ms.size() > 1 ? ms[1] : 0;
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
                 r = "El audio del clip no está cargado";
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
                           lr.samplePeakDb >= -0.01 ? " | posible saturación" : "");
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
        {"record.toggle", "Grabar / detener grabación", "", [this](const std::string&, std::string& r) {
             const bool was = rec_.active;
             toggleRecord();
             const bool asking = micWait_ > 0;  // el navegador esta preguntando si puede usar el microfono
             r = was ? "Grabación detenida" : rec_.active ? "Grabando" : asking ? "Permite el micrófono y empieza a grabar solo" : "No se pudo empezar a grabar";
             return was || rec_.active || asking;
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
        {"punch.toggle", "Activar/desactivar el pinchazo automático", "", [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             if (project_.punchOut <= project_.punchIn) {
                 r = "Marca antes la región (Alt + arrastrar en la regla o punch.set 5-9)";
                 return false;
             }
             beginEdit("Pinchazo");
             project_.punchEnabled = !project_.punchEnabled;
             endEdit();
             r = project_.punchEnabled ? "Pinchazo activado" : "Pinchazo desactivado";
             return true;
         }},
        {"punch.from_loop", "Región de pinchazo = zona de bucle", "", [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             if (project_.loopEnd <= project_.loopStart) {
                 r = "No hay zona de bucle";
                 return false;
             }
             setPunchRange(project_.loopStart, project_.loopEnd, true);
             r = "Pinchazo en " + formatBarsBeats(project_.punchIn) + " - " + formatBarsBeats(project_.punchOut);
             return project_.punchEnabled;
         }},
        {"punch.set", "Región de pinchazo en compases (inicio-fin, el fin no se incluye)", "5-9",
         [this, needProject](const std::string& a, std::string& r) {
             if (!needProject(r)) return false;
             double b0 = 0, b1 = 0;
             if (std::sscanf(a.c_str(), "%lf-%lf", &b0, &b1) != 2 || b0 < 1 || b1 <= b0) {
                 r = "Formato: 5-9 (del compás 5 al 9)";
                 return false;
             }
             const double bar = project_.samplesPerBar();
             setPunchRange(int64_t(std::llround((b0 - 1) * bar)), int64_t(std::llround((b1 - 1) * bar)), true);
             r = "Pinchazo en " + formatBarsBeats(project_.punchIn) + " - " + formatBarsBeats(project_.punchOut);
             return project_.punchEnabled;
         }},
        {"record.metronome", "Activar/desactivar metrónomo", "[on|off]", [this](const std::string& a, std::string& r) {
             settings_.metronome = a.empty() ? !settings_.metronome : a == "on";
             r = settings_.metronome ? "Metrónomo activado" : "Metrónomo desactivado";
             return true;
         }},
        {"record.measure_latency", "Medir latencia de ida y vuelta", "", [this](const std::string&, std::string& r) {
             startLatencyMeasurement();
             r = lat_.running ? "Midiendo (unos 3 s)..." : "No se pudo medir: revisa la entrada";
             return lat_.running;
         }},
        {"fx.add", "Añadir un efecto SURGE a la pista seleccionada", "eq|compressor|deesser|gate|reverb|delay|saturation|limiter|tune [-1: poco, 2: mucho; o sus ajustes: drive=12 mix=45]",
         [this, needProject](const std::string& full, std::string& r) {
             std::istringstream words(full);
             std::string arg;
             words >> arg;
             float much = 0;
             std::vector<std::pair<std::string, float>> knobs;
             for (std::string w; words >> w;) {
                 float v = 0;
                 const size_t k = w.find('=');
                 if (!parseFloat(w.substr(k == std::string::npos ? 0 : k + 1), v)) return r = "No entiendo «" + w + "»", false;
                 if (k == std::string::npos) much = v;
                 else knobs.push_back({w.substr(0, k), v});
             }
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
             beginEdit(std::string("Añadir ") + fxInfo(type).name);
             const std::string id = edit::addEffect(t->inserts, type);
             std::string how;
             if (!id.empty() && type == FxType::Tune && std::none_of(knobs.begin(), knobs.end(), [](const auto& k) { return k.first == "scale"; })) {
                 if (!moves::tuneToSong(project_, t->inserts.back())) how = "La canción no tiene puesta la tonalidad: el autotune corrige al semitono más cercano. Si me dices en qué tono va, lo afino a sus notas.";
             }
             if (!id.empty() && much != 0) moves::nudgeFx(project_, t->id, arg, std::clamp(much, -3.0f, 3.0f));
             if (!id.empty())
                 for (const auto& [knob, v] : knobs) moves::setFx(project_, t->id, arg, knob, v);
             endEdit();
             if (id.empty()) {
                 r = "La cadena de la pista está llena";
                 return false;
             }
             selectedFx_ = id;
             if (!producer_.stepping) showFxEditor_ = focusFxEditor_ = true;   // el asistente no le quita el sitio a la conversación
             r = std::string(fxInfo(type).name) + " añadido a " + t->name;
             if (!how.empty()) producer_.stepping ? producerSay(how, 0) : void(r += ". " + how);
             return true;
         }},
        {"fx.vocal_chain", "Añadir la cadena de voz básica a la pista seleccionada", "",
         [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             Track* t = project_.findTrack(selectedTrack_);
             if (!t) {
                 r = "Selecciona una pista";
                 return false;
             }
             beginEdit("Cadena de voz básica");
             const bool ok = edit::addVocalChain(t->inserts);
             endEdit();
             r = ok ? "Cadena de voz añadida a " + t->name : "No caben 4 efectos más en la cadena";
             return ok;
         }},
        {"fx.master_limiter", "Añadir un limitador al master", "", [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             beginEdit("Limitador en el master");
             const std::string id = edit::addEffect(project_.masterInserts, FxType::Limiter);
             endEdit();
             if (id.empty()) {
                 r = "La cadena del master está llena";
                 return false;
             }
             selectedFx_ = id;
             showFxEditor_ = focusFxEditor_ = true;
             r = "Limitador añadido al master";
             return true;
         }},
        {"bus.create", "Crear un bus", "vacio|reverb|delay", [this, needProject](const std::string& arg, std::string& r) {
             if (!needProject(r)) return false;
             const int kind = arg == "reverb" ? 1 : arg == "delay" ? 2 : 0;
             beginEdit("Crear bus");
             const std::string id = createFxBus(*this, kind);
             endEdit();
             r = id.empty() ? "No caben más buses" : "Bus creado: " + project_.findBus(id)->name;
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
                 r = "No hay ningún bus con ese nombre";
                 return false;
             }
             const std::string sid = src->id, did = dst ? dst->id : std::string(), sname = src->name;
             const std::string dname = dst ? dst->name : std::string("Master");
             Project probe = project_;
             if (!edit::setBusOutput(probe, sid, did)) {
                 r = "No se puede: " + dname + " ya sale a " + sname + " (sería un ciclo)";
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
                     r = "No hay ningún bus '" + arg + "'";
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
                 r = "No se puede: es la misma pista o haría un ciclo";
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
             r = "No hay ningún preajuste '" + arg + "' de este efecto";
             return false;
         }},
        {"preset.save_chain", "Guardar la cadena de la pista seleccionada como preajuste", "Nombre",
         [needTrack](const std::string& arg, std::string& r) {
             Track* t = needTrack(r);
             if (!t) return false;
             if (!saveChainPreset(presetsDirectory(), arg, t->inserts, r)) return false;
             r = "Cadena guardada: " + arg + " (" + std::to_string(t->inserts.size()) + " efectos)";
             return true;
         }},
        {"preset.load_chain", "Añadir una cadena guardada a la pista seleccionada", "Nombre",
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
                 r = "Cadena añadida a " + t->name + ": " + info.name;
                 return true;
             }
             r = "No hay ninguna cadena guardada '" + arg + "'";
             return false;
         }},
        {"auto.target", "Parámetro del carril de automatización de la pista seleccionada", "volumen|panorama|Compresor · Umbral",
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
                     r = "Automatización de " + t->name + ": " + ti.label;
                     return true;
                 }
             }
             r = "Parámetros de " + t->name + ":";
             for (const AutoTargetInfo& ti : automationTargets(*t)) r += " " + ti.label + ";";
             return false;
         }},
        {"view.appearance", "Mostrar Apariencia y luces: temas, colores, luces RGB y respuesta al clic", "",
         [this](const std::string&, std::string& r) {
             showAppearance_ = true;
             r = "Apariencia y luces";
             return true;
         }},
        {"view.lights", "Luces RGB: apagadas, suaves, espectro, música o un color", "apagadas|suaves|espectro|musica|rojo|azul|verde|violeta|rosa|ambar|cian|blanco",
         [this](const std::string& a, std::string& r) {
             static const char* const names[5] = {"apagadas", "suaves", "espectro", "musica", "color"};
             static const std::pair<const char*, unsigned> colors[] = {{"rojo", 0xFF3B4E}, {"azul", 0x3E94FF}, {"verde", 0x34D995}, {"violeta", 0x8A63FF}, {"rosa", 0xFF5CC8}, {"ambar", 0xFFA62B}, {"cian", 0x32D8E9}, {"blanco", 0xF2F4FF}};
             const std::string want = producerNormalize(a);
             for (int i = 0; i < 5; ++i)
                 if (want == names[i]) return settings_.rgbMode = i, r = std::string("Luces: ") + names[i], true;
             for (const auto& [name, color] : colors)
                 if (want == name) return settings_.rgbMode = 4, settings_.rgbColor = color, r = std::string("Luces de color ") + name, true;
             r = "Modos: apagadas, suaves, espectro, música o un color (rojo, azul, verde, violeta, rosa, ámbar, cian o blanco)";
             return false;
         }},
        {"view.fx_editor", "Mostrar el editor de efectos", "", [this](const std::string&, std::string& r) {
             showFxEditor_ = focusFxEditor_ = true;
             r = "Editor de efectos";
             return true;
         }},
        {"view.tune", "Mostrar SURGE TUNE (afinación nota a nota) con el clip seleccionado", "",
         [this](const std::string&, std::string& r) {
             openWindow(&showTune_);
             if (!selectedClip_.empty()) tuneOpen(selectedClip_);
             r = "SURGE TUNE";
             return true;
         }},
        {"view.restore", "Mostrar Restaurar audio (ruido, clics, zumbido, saturación) con el clip seleccionado", "",
         [this](const std::string&, std::string& r) {
             openWindow(&showRestore_);
             if (!selectedClip_.empty()) restoreOpen(selectedClip_);
             r = "Restaurar audio";
             return true;
         }},
        {"view.stems", "Mostrar Separar pistas (voz, batería, bajo y otros con IA local) con el clip seleccionado", "",
         [this](const std::string&, std::string& r) {
             stemsOpen(selectedClip_);
             r = "Separar pistas";
             return true;
         }},
        {"view.master", "Mostrar la ventana Mastering (mastering automático)", "",
         [this](const std::string&, std::string& r) {
             openWindow(&showMaster_);
             r = "Mastering";
             return true;
         }},
        {"master.auto", "Masterizar la canción: streaming, apple, loud o podcast (por defecto streaming)", "streaming|apple|loud|podcast",
         [this](const std::string& a, std::string& r) {
             std::string key = a.empty() ? "streaming" : a;
             if (!producer_.stepping) showMaster_ = true;
             if (!masteringStart(key, r)) return false;
             master_.tell = producer_.stepping;
             r = "Masterizando (" + key + ")...";
             return true;
         }},
        {"view.compose", "Mostrar Composición (acordes, bajo, batería y melodía por reglas)", "",
         [this](const std::string&, std::string& r) {
             openWindow(&showCompose_);
             r = "Composición";
             return true;
         }},
        {"compose.chords", "Crear acordes en el cursor: progresión (I V vi IV, Am F C G...) y, si quieres, @ritmo "
                           "(sostenidos, blancas, negras, corcheas, arpegio, tresillo)",
         "progresión, opcional",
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
        {"compose.bass", "Crear el bajo de la progresión en el cursor (estilo opcional)", "fundamental|corcheas|octavas|tresillo",
         [this](const std::string& a, std::string& r) {
             if (!a.empty() && !compose::bassStyleFromKey(a, compose_.s.bassStyle)) {
                 r = "Estilo de bajo desconocido: " + a;
                 return false;
             }
             if (!composePart(compose::PartKind::Bass, r)) return false;
             r = "Bajo creado";
             return true;
         }},
        {"compose.drums", "Crear un patrón de batería en el cursor (estilo opcional)", "reggaeton|trap|boombap|pop|house|rock",
         [this](const std::string& a, std::string& r) {
             if (!a.empty() && !compose::drumStyleFromKey(a, compose_.s.drumStyle)) {
                 r = "Estilo de batería desconocido: " + a;
                 return false;
             }
             if (!composePart(compose::PartKind::Drums, r)) return false;
             r = std::string("Batería creada: ") + compose::drumStyleName(compose_.s.drumStyle);
             return true;
         }},
        {"compose.melody", "Crear una melodía sobre la progresión en el cursor: pocas, normal o muchas notas (opcional), u otra variación",
         "pocas|normal|muchas|otra",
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
             r = "Melodía creada";
             return true;
         }},
        {"compose.all", "Crear acordes, bajo, batería y melodía en el cursor (estilo de batería opcional)", "reggaeton|trap|boombap|pop|house|rock",
         [this](const std::string& a, std::string& r) {
             if (!a.empty() && !compose::drumStyleFromKey(a, compose_.s.drumStyle)) {
                 r = "Estilo de batería desconocido: " + a;
                 return false;
             }
             for (bool& b : compose_.part) b = true;
             if (!composeAll(r)) return false;
             r = "Acordes, bajo, batería y melodía creados";
             return true;
         }},
        {"song.open", "Canción desde la letra: tu letra, el estilo y la voz entrenada que la canta", "[estilo] (y debajo, la letra)",
         [this](const std::string& a, std::string& r) {
             openSong();
             if (!a.empty()) {   // se rellena, y la persona la crea: decir que la letra es suya le toca a ella
                 songui::loadDraft(*this);
                 const size_t line = a.find('\n');
                 sg_->style = a.substr(0, line);
                 if (line != std::string::npos) sg_->lyrics = a.substr(line + 1), sg_->mine = false;
                 sg_->tab = 1;
             }
             r = "Canción desde la letra";
             return true;
         }},
        {"song.change", "Cambiar la canción que hay con una frase: más lenta, con piano, sin coros, rapeada...", "petición, opcional",
         [this](const std::string& a, std::string& r) {
             if (!hasProject_ || project_.song.empty()) {
                 r = "Este proyecto no tiene una canción hecha desde la letra";
                 return false;
             }
             songui::prepare(*this, producer_.stepping);
             if (!a.empty()) songui::request(*this, a);
             r = "Canción desde la letra";
             return true;
         }},
        {"song.sing", "Cantar con la voz entrenada los versos que falten de la canción", "",
         [this](const std::string&, std::string& r) {
             if (!hasProject_ || project_.song.empty()) {
                 r = "Este proyecto no tiene una canción hecha desde la letra";
                 return false;
             }
             songui::prepare(*this, producer_.stepping);
             if (const std::string why = songui::blocked(*this); !why.empty()) {
                 r = why;
                 return false;
             }
             if (songui::busy(*sg_)) {
                 r = "Todavía está con lo de antes";
                 return false;
             }
             songui::sing(*this);
             if (songui::busy(*sg_)) {
                 r = "Cantando";
                 return true;
             }
             const std::string why = songui::blocked(*this);
             r = !why.empty() ? why : !songui::singer(*this) ? "Elige una voz que pueda cantar" : "Esta voz ya la ha cantado entera";
             return false;
         }},
        {"beat.create", "Crear o cambiar una instrumental con una frase: trap oscuro a 140 con campanas, más triste, sin piano...", "petición, opcional",
         [this](const std::string& a, std::string& r) {
             if (a.empty()) {
                 openBeat();
                 r = "Crear una instrumental";
                 return true;
             }
             createBeat(a);
             r = "Instrumental en marcha";
             return true;
         }},
        {"project.template", "Empezar con una plantilla: voz, beat, stems o podcast (en un proyecto vacío)", "voz|beat|stems|podcast",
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
        {"view.smartedit", "Mostrar Edición inteligente (silencios, respiraciones, golpes, alinear dobles)", "",
         [this](const std::string&, std::string& r) {
             openWindow(&showSmartEdit_);
             r = "Edición inteligente";
             return true;
         }},
        {"edit.strip_silence", "Quitar los silencios de los clips seleccionados o de la pista seleccionada (umbral en dBFS opcional)",
         "dB",
         [this](const std::string& a, std::string& r) {
             const bool oldAuto = smart_.silAuto;
             const float oldDb = smart_.silDb;
             if (!a.empty() && a != "auto") {
                 float v = 0;
                 if (!parseFloat(a, v) || v > -10 || v < -90) {
                     r = "Umbral entre -90 y -10 dBFS (o 'auto')";
                     return false;
                 }
                 smart_.silAuto = false;
                 smart_.silDb = v;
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
                 float v = 0;
                 if (!parseFloat(a, v) || std::fabs(v) < 1 || std::fabs(v) > 40) {
                     r = "Escribe los dB que bajar (de -1 a -40) o 'quitar'";
                     return false;
                 }
                 db = -std::fabs(v);
             }
             smart_.fromCommand = true;
             const bool queued = smart_.running;
             const bool ok = smartBreaths(db, remove, r);
             smart_.fromCommand = false;
             if (ok) r = queued ? "Respiraciones: en cola (se hace al terminar lo anterior)" : "Buscando las respiraciones...";
             return ok;
         }},
        {"edit.split_transients", "Dividir en cada golpe (transitorio); 'cuantizar' los pone en la rejilla", "cuantizar, opcional",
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
        {"edit.align", "Alinear los clips (dobles) con una pista guía, sin cambiar el tono (por defecto la voz principal)", "pista guía",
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
                 r = a.empty() ? "Di la pista guía (la voz principal)" : "No hay ninguna pista llamada '" + a + "'";
                 return false;
             }
             smart_.fromCommand = true;
             const bool queued = smart_.running;
             const bool ok = smartAlign(gid, r);
             smart_.fromCommand = false;
             if (ok) r = queued ? "Alinear: en cola (se hace al terminar lo anterior)" : "Alineando...";
             return ok;
         }},
        {"view.vocal", "Mostrar Voz inteligente (análisis de la toma y cadena de voz por estilo)", "",
         [this](const std::string&, std::string& r) {
             openWindow(&showVocal_);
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
        {"vocal.chain", "Cadena de voz ajustada a la toma: pop, urbano, rnb, rap o podcast, y si quieres detrás «afinar» (por defecto pop)", "pop|urbano|rnb|rap|podcast",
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
        {"vocal.parts", "Dobles y armonías de la voz seleccionada: dobles, tercera, tercera-abajo, quinta, octava-abajo (por defecto dobles y tercera)",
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
        {"master.remove", "Quitar el mastering automático del master", "", [this](const std::string&, std::string& r) {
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
             openWindow(&showLyrics_);
             r = "Letras";
             return true;
         }},
        {"view.prompter", "Mostrar el apuntador (letra grande que sigue la canción)", "",
         [this](const std::string&, std::string& r) {
             openWindow(&showPrompter_);
             r = "Apuntador";
             return true;
         }},
        {"view.voice_lab", "Mostrar Voice Lab (conversión de voz)", "", [this](const std::string&, std::string& r) {
             openVoiceLab("");
             r = "Voice Lab";
             return true;
         }},
        {"voice.convert", "Convertir el clip elegido con la voz de Voice Lab", "", [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             showVoiceLab_ = true;
             if (platform::kIsWeb) {
                 r = "Convertir voces solo funciona en la versión para Windows";
                 return false;
             }
             voiceRefreshInstall();
             if (!vl_.voicesListed) voiceRefreshLibrary();
             vl_.scope = 0;
             if (const std::string why = voiceui::convertBlocked(*this); !why.empty()) {
                 r = why;
                 return false;
             }
             if (voiceTakes().empty()) {
                 r = "Selecciona antes un clip de voz";
                 return false;
             }
             voiceStartConvert();
             r = vl_.converting ? "Convirtiendo la voz..." : "No se pudo empezar la conversión";
             return vl_.converting;
         }},
        {"voice.library", "Mis voces (biblioteca de Voice Lab)", "", [this](const std::string&, std::string& r) {
             openVoiceLab("voces");
             r = "Biblioteca de voces";
             return true;
         }},
        {"voice.train", "Entrenar una voz con vídeos, archivos o clips", "[enlaces]", [this](const std::string& a, std::string& r) {
             openVoiceLab("entrenar");
             if (!a.empty() && va_.run == VoiceAuto::Run::None) {   // para una voz nueva: con otra a medias, los enlaces acababan en ella
                 if (va_.hasCur || va_.finished) voiceAutoNew();
                 va_.links.text = a, va_.pasting = true;
             }
             r = "Entrenar una voz";
             return true;
         }},
        {"voice.alone", "Entrenar una voz con audios que ya son la voz sola, sin instrumental", "[enlaces]", [this](const std::string& a, std::string& r) {
             openVoiceLab("entrenar");
             if (va_.run != VoiceAuto::Run::None) {
                 r = "Hay un entrenamiento en marcha: cuando lo pauses o acabe, marca «Mis audios ya son la voz sola»";
                 return true;
             }
             if (a.empty()) voiceui::openHalfDone(*this);   // antes de marcarla: al abrirse sola la que estaba a medias, la marca se perdía
             if (va_.finished || (!a.empty() && va_.hasCur)) voiceAutoNew();
             if (!a.empty()) va_.links.text = a, va_.pasting = true;
             va_.draft.alone = true;
             va_.times = voice::autoQualities();
             r = "Entrenar una voz, con la casilla de la voz sola marcada";
             return true;
         }},
        {"media.links", "Audio desde enlaces (YouTube y otros): bajar en WAV o MP3", "[enlaces]", [this](const std::string& a, std::string& r) {
             if (platform::kIsWeb) {
                 r = "Solo en la app de escritorio: el navegador no deja bajar audio de otras webs.";
                 return false;
             }
             if (!hasProject_) newUntitledProject();
             openWindow(&showLinks_);
             if (!a.empty()) lk_.text = a;
             r = "Audio desde enlaces";
             return true;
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
        {"transport.loop", "Activar/desactivar loop", "[on|off]", [this, needProject](const std::string& a, std::string& r) {
             if (!needProject(r)) return false;
             if (a.empty() || (a == "on") != project_.loopEnabled) toggleLoop();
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
        {"history.undo", "Deshacer", "[veces]", [this](const std::string& a, std::string& r) {
             bool can = history_.canUndo();
             std::string what;
             for (int n = std::clamp(std::atoi(a.c_str()), 1, 20); n > 0 && history_.canUndo(); --n) what += (what.empty() ? "" : ", ") + undo();
             r = can ? "Deshecho: " + what : "Nada que deshacer";
             return can;
         }},
        {"history.redo", "Rehacer", "", [this](const std::string&, std::string& r) {
             bool can = history_.canRedo();
             redo();
             r = can ? "Rehecho" : "Nada que rehacer";
             return can;
         }},
        {"render.export", "Exportar la canción (WAV, FLAC, MP3)", "[wav|flac|mp3|mp3v0|mp3192] [pistas|bucle]", [this](const std::string& full, std::string& r) {
             const std::string a = full.substr(0, full.find(' ')), what = a.size() < full.size() ? full.substr(a.size() + 1) : std::string();
             static const std::pair<const char*, int> fm[] = {{"wav", 1}, {"wav16", 0}, {"wav32", 2}, {"flac", 4},
                                                              {"flac16", 3}, {"mp3", 5}, {"mp3v0", 6}, {"mp3192", 7}};
             if (!a.empty()) {
                 int f = -1;
                 for (const auto& [k, v] : fm)
                     if (a == k) f = v;
                 if (f < 0) {
                     r = "Formato desconocido: " + a;
                     return false;
                 }
                 export_.format = f;
                 export_.stems = what == "pistas";
                 export_.range = what == "bucle" ? 1 : 0;
             }
             showExport_ = true;
             r = "Diálogo de exportación abierto";
             return true;
         }},
        {"track.select", "Seleccionar una pista (nombre o id; @ultima = la última)", "nombre",
         [this, needProject](const std::string& a, std::string& r) {
             if (!needProject(r)) return false;
             const Track* found = nullptr;
             if ((a == "@ultima" || a == "@última") && !project_.tracks.empty()) found = &project_.tracks.back();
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
        {"track.input", "Entrada que graba la pista seleccionada: 3, 3-4 (estéreo) o auto", "1",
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
                 r = "Formato: 3 (entrada 3), 3-4 (estéreo) o auto";
                 return false;
             }
             beginEdit("Entrada de la pista");
             t->inputChannel = ch;
             t->inputStereo = st;
             endEdit();
             int f = 0, n = 1;
             trackInputRoute(*t, settings_.inputMode, std::max(1, engine_.inputChannels()), f, n);
             r = t->name + ": " + (ch < 0 ? "según Ajustes, " : "") + inputRouteName(f, n);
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
        {"track.send_reverb", "Enviar la pista seleccionada al bus de reverb, que se crea si no hay (por defecto -14)", "dB",
         [this, needTrack](const std::string& a, std::string& r) {
             Track* t = needTrack(r);
             if (!t) return false;
             float lv = -14.0f;
             if (!a.empty() && (!parseFloat(a, lv) || lv < -60 || lv > 6)) {
                 r = "Nivel del envío entre -60 y +6 dB";
                 return false;
             }
             const std::string tid = t->id, tname = t->name;
             beginEdit("Envío a reverb");
             std::string busId;
             for (const Bus& b : project_.buses)
                 for (const Effect& e : b.inserts)
                     if (e.type == FxType::Reverb && busId.empty()) busId = b.id;
             if (busId.empty()) busId = createFxBus(*this, 1);
             const bool ok = !busId.empty() && edit::setSend(project_, tid, busId, lv, false);
             endEdit();
             r = ok ? tname + " -> " + project_.findBus(busId)->name + " (" + formatDb(lv) + " dB)"
                    : "No se pudo crear el envío (sin buses o envíos libres)";
             return ok;
         }},
        {"render.run", "Exportar ya con los ajustes del diálogo de exportación", "", [this, needProject](const std::string&, std::string& r) {
             if (!needProject(r)) return false;
             showExport_ = true;
             startExport();
             if (!export_.running && !export_.waiting) {
                 r = "No se pudo empezar la exportación (mira el aviso)";
                 return false;
             }
             r = export_.waiting ? "La exportación empieza en cuanto estén listos los audios" : "Exportando y verificando el archivo...";
             return true;
         }},
        {"producer.auto", "Mezcla automática y mastering: streaming, apple, loud, podcast o none, sin mastering (por defecto streaming)", "streaming|apple|loud|podcast|none",
         [this](const std::string& a, std::string& r) {
             std::string err;
             if (!producerAutoStart(a.empty() ? "streaming" : a, err)) {
                 r = err;
                 return false;
             }
             r = "Midiendo cada pista para la mezcla automática...";
             return true;
         }},
        {"diag.export", "Diagnóstico del sistema (crea SURGE_WINDOWS_DIAGNOSTICS.txt sin datos privados)", "",
         [this](const std::string&, std::string& r) {
             if (platform::kIsWeb) {
                 r = "El diagnóstico es de la app de PC";
                 return false;
             }
             if (diagRunning_) {
                 r = "Ya se está creando el diagnóstico";
                 return false;
             }
             exportDiagnostics();
             r = "Creando el informe de diagnóstico...";
             return true;
         }},
        {"view.producer", "Mostrar SURGE PRODUCER (asistente: pídelo con palabras)", "", [this](const std::string&, std::string& r) {
             openWindow(&showProducer_);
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
    producerCommands();
    // Para comprobar que un fallo no se lleva el trabajo por delante. Solo si se pide al arrancar.
    if (std::getenv("SURGE_UI_CHECK")) {
        const auto add = [this](const char* name, std::function<void()> run) {
            commands_.push_back({name, name, "", [run = std::move(run)](const std::string&, std::string& r) {
                r = "Prueba";
                run();
                return true;
            }});
        };
        add("test.fail", [this] { testFail_ = "Fallo de prueba"; });
        add("test.fail_always", [this] { testFail_ = "Fallo de prueba*"; });
        add("test.job", [this] { jobs_.submit("Trabajo de prueba", [](Job&) -> std::function<void()> { throw std::runtime_error("Trabajo roto"); }); });
        add("test.memory", [] {
            std::vector<std::vector<char>> all;
            if (platform::kIsWeb)
                for (;;) all.emplace_back(size_t(32) << 20, 1);  // de verdad: el navegador deja 2 GB
            throw std::bad_alloc();
        });
    }
}

bool App::runCommand(const std::string& line, std::string& result) {
    std::string name = line, arg;
    size_t sp = line.find(' ');
    if (sp != std::string::npos) {
        name = line.substr(0, sp);
        arg = line.substr(sp + 1);
        while (!arg.empty() && arg.front() == ' ') arg.erase(0, 1);
    }
    for (auto& c : commands_) {
        if (c.name != name) continue;
        // Las ventanas de trabajo viven dentro de una canción: desde el inicio se abre antes una nueva.
        const bool window = name.rfind("view.", 0) == 0 && name != "view.appearance" && name != "view.lights" && name != "view.voice_lab";
        if (window && !hasProject_) newUntitledProject();
        return c.run(arg, result);
    }
    result = "No existe la orden «" + name + "»";
    return false;
}

// Una fila del buscador: icono, frase, valor en gris y tecla a la derecha. Devuelve true al hacer clic.
static bool paletteRow(int id, Icon icon, const std::string& text, const std::string& value, const char* keys, bool selected,
                       bool scroll, bool& hovered, float s) {
    const float h = tap(ImGui::GetTextLineHeight() + 14.0f * s);
    const float w = ImGui::GetContentRegionAvail().x;
    ImGui::PushID(id);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton("##fila", ImVec2(w, h));
    hovered = ImGui::IsItemHovered();
    if (scroll && selected) ImGui::SetScrollHereY(0.5f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 b(a.x + w, a.y + h);
    if (selected) {
        dl->AddRectFilled(a, b, col(kViolet, 0.20f), 7.0f * s);
        dl->AddRectFilled(ImVec2(a.x, a.y + h * 0.25f), ImVec2(a.x + 3.0f * s, b.y - h * 0.25f), col(kViolet), 2.0f);
    }
    const float y = a.y + (h - ImGui::GetTextLineHeight()) * 0.5f, pad = 12.0f * s;
    drawIcon(dl, icon, ImVec2(a.x + pad + 8.0f * s, a.y + h * 0.5f), 15.0f * s,
             col(selected ? kVioletHi : kText2));
    float right = b.x - pad;
    if (keys && *keys && !phone::touch()) {
        const ImVec2 ks = ImGui::CalcTextSize(keys);
        const float kx = right - ks.x - 12.0f * s;
        dl->AddRectFilled(ImVec2(kx, a.y + h * 0.18f), ImVec2(right, b.y - h * 0.18f), col(kText, 0.07f), 5.0f * s);
        dl->AddText(ImVec2(kx + 6.0f * s, y), col(kText2), keys);
        right = kx - pad;
    }
    const float x = a.x + pad + 28.0f * s;
    const std::string shown = fitText(text.c_str(), std::max(40.0f, right - x));
    dl->AddText(ImVec2(x, y), col(kText, selected ? 1.0f : 0.92f), shown.c_str());
    const float after = x + ImGui::CalcTextSize(shown.c_str()).x + 10.0f * s;
    if (!value.empty() && after + 24.0f < right)
        dl->AddText(ImVec2(after, y), col(kText2), fitText(value.c_str(), right - after).c_str());
    ImGui::PopID();
    return clicked;
}

// Buscador de ordenes (Ctrl+K): se escribe lo que se quiere hacer, con el valor detras si lo lleva.
void App::drawCommandPalette() {
    if (showCommandPalette_) {
        ImGui::OpenPopup("##palette");
        showCommandPalette_ = false;
        paletteQuery_[0] = 0;
        paletteResult_.clear();
        paletteSel_ = 0;
        paletteAsk_ = -1;
        paletteFailed_ = false;
        paletteFocus_ = true;
    }
    const float s = uiScale();
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x / 2, vp->WorkPos.y + (narrowScreen() ? 8 : 70) * s), ImGuiCond_Always,
                            ImVec2(0.5f, 0));
    ImGui::SetNextWindowSize(ImVec2(dialogWidth(680), 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12 * s, 12 * s));
    const bool was = std::exchange(paletteOpen_, ImGui::BeginPopup("##palette"));
    ImGui::PopStyleVar();
    if (!paletteOpen_) {
        // Se ha cerrado sin hacer nada: quien estaba escribiendo sigue en su cuadro, y lo que teclee mientras tanto no son atajos.
        if (was && !std::exchange(paletteRan_, false) && paletteFrom_) {
            ImGuiContext& g = *ImGui::GetCurrentContext();
            ImGui::ActivateItemByID(paletteFrom_);
            g.NavNextActivateFlags = ImGuiActivateFlags_PreferInput | ImGuiActivateFlags_TryToPreserveState;
            textUntil_ = ImGui::GetTime() + 1.2;
            textBack_.id = paletteFrom_, textBack_.frames = 15;
            animating_ = true;
        }
        if (was) paletteFrom_ = 0;
        return;
    }

    // --- Caja de texto ---
    const bool asking = paletteAsk_ >= 0 && paletteAsk_ < int(commands_.size());
    const ImVec2 box = ImGui::GetCursorScreenPos();
    const float boxH = ImGui::GetTextLineHeight() + 24 * s;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(40 * s, 12 * s));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 9 * s);
    ImGui::SetNextItemWidth(-1);
    // El cuadro no suelta el teclado: con Intro o un clic a su lado se quedaba sin él, y lo que se escribía no salía en ninguna parte.
    const ImGuiID boxId = ImGui::GetID(asking ? "##valor" : "##orden");
    std::vector<ImWchar> early;  // lo que se teclea en el instante que tarda en cogerlo también es para él, y al activarse lo tiraría
    if (ImGui::GetActiveID() != boxId) early.assign(ImGui::GetIO().InputQueueCharacters.begin(), ImGui::GetIO().InputQueueCharacters.end());
    if (!ImGui::IsAnyItemActive() && mayFocus()) paletteFocus_ = true;
    if (paletteFocus_) ImGui::SetKeyboardFocusHere();
    struct Arrows {
        int move = 0;
        static int callback(ImGuiInputTextCallbackData* d) {
            if (d->EventFlag == ImGuiInputTextFlags_CallbackHistory)
                static_cast<Arrows*>(d->UserData)->move += d->EventKey == ImGuiKey_UpArrow ? -1 : 1;
            return 0;
        }
    } arrows;
    const std::string before = paletteQuery_;
    const CommandText asked = asking ? CommandText{commands_[size_t(paletteAsk_)].name, commands_[size_t(paletteAsk_)].label, commands_[size_t(paletteAsk_)].argHint} : CommandText{};
    const std::string ask = !asking ? "¿Qué quieres hacer?" : commandOptions(asked.argHint).empty() ? "Escribe el valor: " + asked.argHint : "Elige uno, o escríbelo";
    const bool enter = ImGui::InputTextWithHint(
        asking ? "##valor" : "##orden", ask.c_str(), paletteQuery_, sizeof paletteQuery_,
        ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory, Arrows::callback, &arrows);
    ImGui::PopStyleVar(2);
    drawIcon(dl, asking ? Icon::Forward : Icon::Search, ImVec2(box.x + 21 * s, box.y + boxH * 0.5f), 17 * s, col(kVioletHi));
    if (paletteFocus_ && ImGui::IsItemActive()) paletteFocus_ = false;
    for (const ImWchar ch : early) {
        const size_t used = std::strlen(paletteQuery_);
        if (ch < 32 || used + 5 > sizeof paletteQuery_) continue;
        ImTextCharToUtf8(paletteQuery_ + used, ch);
        paletteEnd_ = true;
    }
    if (paletteEnd_ && ImGui::IsItemActive())
        if (ImGuiInputTextState* const st = ImGui::GetInputTextState(boxId)) st->ReloadUserBufAndMoveToEnd(), paletteEnd_ = false;
    if (before != paletteQuery_) {
        paletteSel_ = 0;
        paletteFailed_ = false;
    }
    ImGui::SetCursorScreenPos(ImVec2(box.x, box.y + boxH + 8 * s));

    // --- Filas ---
    struct Row {
        Icon icon;
        std::string text, value, line;  // line: lo que se ejecuta
        const char* keys = "";
        int askFor = -1;                // falta el valor de esta orden
        bool producer = false;
    };
    std::vector<Row> rows;
    const std::string query = paletteQuery_;
    if (asking) {
        for (CommandValue& v : commandValues(asked, query)) rows.push_back({Icon::Check, std::move(v.text), std::move(v.note), std::move(v.line)});
    } else {
        std::vector<CommandText> all;
        all.reserve(commands_.size());
        for (const Command& c : commands_) all.push_back({c.name, c.label, c.argHint});
        for (const CommandHit& h : searchCommands(query, all, paletteRecent_)) {
            const Command& c = commands_[size_t(h.index)];
            const bool recent = query.empty() && h.score > 0;
            const bool list = !commandOptions(c.argHint).empty();  // «streaming|apple|loud» no se lee: al elegirla salen de una en una
            Row r{recent ? Icon::Undo : Icon::Forward, c.label, !h.value.empty() ? h.value : list ? std::string() : c.argHint,
                  h.value.empty() ? c.name : c.name + " " + h.value, commandShortcut(c.name)};
            if (h.value.empty() && !c.argHint.empty()) r.askFor = h.index;
            rows.push_back(std::move(r));
        }
        if (!query.empty() && hasProject_)
            rows.push_back({Icon::Spark, "Pedírselo a SURGE PRODUCER", "«" + query + "»", query, "", -1, true});
    }
    if (arrows.move != 0 && !rows.empty())
        paletteSel_ = (paletteSel_ + arrows.move + int(rows.size())) % int(rows.size());
    paletteSel_ = std::clamp(paletteSel_, 0, std::max(0, int(rows.size()) - 1));

    int chosen = enter && !rows.empty() ? paletteSel_ : -1;
    if (enter && rows.empty() && asking) paletteFailed_ = true, paletteResult_ = "Falta el valor: " + asked.argHint;
    if (asking) {
        ImGui::PushTextWrapPos(0);
        dimText("%s", asked.label.c_str());
        ImGui::PopTextWrapPos();
    }
    const float rowH = tap(ImGui::GetTextLineHeight() + 14.0f * s);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 2 * s));
    ImGui::BeginChild("##filas", ImVec2(0, std::min(float(rows.size()), narrowScreen() ? 6.0f : 9.0f) * (rowH + 2 * s) + 2));
    for (int i = 0; i < int(rows.size()); ++i) {
        const Row& r = rows[size_t(i)];
        bool hovered = false;
        if (paletteRow(i, r.icon, r.text, r.value, r.keys, i == paletteSel_, arrows.move != 0, hovered, s)) chosen = i;
        if (hovered && (ImGui::GetIO().MouseDelta.x != 0 || ImGui::GetIO().MouseDelta.y != 0)) paletteSel_ = i;
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    if (rows.empty() && !asking) ImGui::TextDisabled("No hay ninguna orden con esas palabras.");

    if (chosen >= 0) {
        const Row r = rows[size_t(chosen)];
        if (r.askFor >= 0 && !(commands_[size_t(r.askFor)].argHint.front() == '[' &&
                               commandOptions(commands_[size_t(r.askFor)].argHint).empty())) {
            paletteAsk_ = r.askFor;
            paletteQuery_[0] = 0;
            paletteSel_ = 0;
            paletteFailed_ = false;
            paletteFocus_ = true;
        } else if (r.producer) {
            openWindow(&showProducer_);
            producer_.focusInput = true;
            producerAsk(r.line);
            ImGui::CloseCurrentPopup();
        } else {
            const std::string last = toasts_.empty() ? std::string() : toasts_.back().text;
            const size_t told = toasts_.size();
            const bool* const tool = phone::on() ? phoneTool() : nullptr;
            const bool ok = runCommand(r.line, paletteResult_);
            const bool said = toasts_.size() != told || (told && toasts_.back().text != last);  // ya lo ha contado la propia orden
            paletteFailed_ = !ok;
            if (ok) {
                paletteRan_ = true;
                const std::string name = r.line.substr(0, r.line.find(' '));
                paletteRecent_.erase(std::remove(paletteRecent_.begin(), paletteRecent_.end(), name), paletteRecent_.end());
                paletteRecent_.insert(paletteRecent_.begin(), name);
                if (paletteRecent_.size() > 6) paletteRecent_.resize(6);
                const bool seen = phone::on() ? phoneTool() != tool : front_ || opensWindow(name);  // ha abierto una ventana, y se ve: no hace falta decirlo
                if (!said && !seen) toast(paletteResult_, kGreen, 4);
                ImGui::CloseCurrentPopup();
            } else {
                paletteFocus_ = true;
            }
        }
    }
    if (paletteFailed_ && !paletteResult_.empty()) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(vec(kYellow), "%s", paletteResult_.c_str());
        ImGui::PopTextWrapPos();
    }
    ImGui::Spacing();
    // Esc, a la primera: si pide un valor vuelve a la lista; si no, cierra.
    const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (!asking && escape) ImGui::CloseCurrentPopup();
    if (asking) {
        if (ui::smallButton("Volver") || escape) {
            paletteAsk_ = -1;
            paletteQuery_[0] = 0;
            paletteSel_ = 0;
            paletteFailed_ = false;
            paletteFocus_ = true;
        }
        ImGui::SameLine();
    }
    if (!narrowScreen())
        ImGui::TextDisabled(asking ? "Flechas: elegir     Intro: hacerlo     Esc: volver" : "Flechas: elegir     Intro: hacerlo     Esc: cerrar     El valor va detrás: «volumen de pista -3»");
    ImGui::EndPopup();
}

// ---------------------------------------------------------------------------

void App::drawHistoryPanel() {
    if (beginPanel("Historial###history", &showHistory_, Icon::Undo)) {
        ImGui::PushFont(fonts().semibold);
        ImGui::TextUnformatted("Revisiones");
        ImGui::PopFont();
        static char label[96] = "";
        ImGui::SetNextItemWidth((phone::touch() ? -156 : -130) * uiScale());
        ImGui::InputTextWithHint("##revlbl", "descripción (opcional)", label, sizeof label);
        ImGui::SameLine();
        if (ImGui::Button("Guardar revisión", ImVec2(-1, 0))) {
            std::string err;
            std::string tag = createRevision(label, err);
            if (tag.empty())
                toast(err, kYellow);
            else {
                toast("Revisión " + tag + " guardada en Revisions/", kGreen);
                label[0] = 0;
            }
        }
        auto revs = listRevisions();
        if (revs.empty()) ImGui::TextDisabled(projectFile_.empty() ? "Guarda el proyecto para crear revisiones."
                                                                    : "Aún no hay revisiones.");
        for (auto it = revs.rbegin(); it != revs.rend(); ++it) {
            ImGui::PushID(it->c_str());
            alignLabel();
            ImGui::TextUnformatted(pathToUtf8(pathFromUtf8(*it).stem()).c_str());
            ImGui::SameLine(ImGui::GetContentRegionAvail().x - (phone::touch() ? 92 : 70) * uiScale() + ImGui::GetCursorPosX() -
                            ImGui::GetCursorPosX());
            if (ui::smallButton("Restaurar")) {
                std::string err;
                if (restoreRevision(*it, err))
                    toast("Revisión restaurada (Ctrl+Z vuelve al estado anterior)", kGreen);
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
        if (labels.empty()) ImGui::TextDisabled("Sin cambios en esta sesión.");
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
        ImGui::Text("Versión %s  -  RICJURAM STUDIOS", SURGE_VERSION_STRING);
        ImGui::Separator();
        ImGui::TextUnformatted(platform::kIsWeb ? "Componentes de terceros:" : "Componentes de terceros (ver carpeta licenses/):");
        ImGui::BulletText("Dear ImGui - MIT");
        ImGui::BulletText("SDL2 - zlib");
        ImGui::BulletText("miniaudio - dominio público / MIT-0");
        ImGui::BulletText("nlohmann/json - MIT");
        ImGui::BulletText("LAME, para los MP3 - LGPL 2, biblioteca aparte (lame.sourceforge.io)");
        ImGui::BulletText("Inter y JetBrains Mono - SIL Open Font License 1.1");
        if (platform::kIsWeb && ImGui::Button("Ver las licencias")) platform::openUrl("licencias.html");
        if (platform::kIsWeb) ImGui::SameLine();
        if (ImGui::Button("Cerrar") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void App::drawQuitConfirm() {
    if (quitRequested_) {
        ImGui::OpenPopup("Cambios sin guardar");
        quitRequested_ = false;
    }
    const float s = uiScale();
    bool go = false;
    centreNext(520);
    if (ImGui::BeginPopupModal("Cambios sin guardar", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
        const bool quit = !leaveThen_;  // cerrar el programa, y no solo esta cancion
        // En un teléfono, uno debajo de otro: con los tres en fila, «Cancelar» quedaba fuera de la pantalla.
        const bool stack = ImGui::GetContentRegionAvail().x < 470 * s;
        const auto w = [&](float x) { return stack ? -1.0f : x * s; };
        ImGui::TextWrapped("«%s» tiene cambios sin guardar.", project_.name.c_str());
        if (quit && voiceTrainingNow()) ImGui::TextDisabled("El entrenamiento de voz en curso se pausará y se guardará.");
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        if (primaryButton(quit ? "Guardar y salir" : "Guardar y seguir", ImVec2(w(170), 0))) {
            if (quit) go = saveProject();
            else saveThen(std::exchange(leaveThen_, {}), std::exchange(leaveCancelled_, {}));
            ImGui::CloseCurrentPopup();
        }
        if (!stack) ImGui::SameLine();
        if (sideButton(quit ? "Salir sin guardar" : "Seguir sin guardar", w(170))) {
            recovery::clear(desk_.dir());  // ha dicho que no lo quiere: que no se le ofrezca luego
            pendingSafe();
            go = true;
            ImGui::CloseCurrentPopup();
        }
        if (!stack) ImGui::SameLine();
        if (sideButton("Cancelar", w(110)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            leaveThen_ = {};
            exportQuit_ = false;  // se queda: si vuelve a cerrar con algo a medias, se le pregunta otra vez
            if (const auto cancelled = std::exchange(leaveCancelled_, {})) cancelled();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    // Sin cambios que guardar, pero exportando: cerrar ahora la tira.
    if (std::exchange(askExportQuit_, false)) ImGui::OpenPopup("Todavía no ha acabado");
    centreNext(460);
    if (ImGui::BeginPopupModal("Todavía no ha acabado", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
        const bool singing = songui::busy(*sg_), music = beatui::ai::busy(*this), polishing = !singing && sg_->polish.making;
        ImGui::TextWrapped("%s", zipping_ ? "Se está haciendo el ZIP de la canción. Si sales ahora, no se termina." : export_.running ? "Se está exportando la canción. Si sales ahora, el archivo no se termina."
                                 : singing || !music ? "Está cantando la canción. Si sales ahora, lo que lleva cantado se pierde y habrá que pedírselo otra vez."
                                 : polishing ? "La IA está repasando la voz. Si sales ahora, habrá que pedírselo otra vez. Lo que ya está cantado no se pierde."
                                 : bt_->ai.installing ? "Se está instalando la IA de música. Si sales ahora, la próxima vez sigue por donde iba."
                                                      : "La IA de música está tocando. Si sales ahora, esa versión se pierde y habrá que pedírsela otra vez.");
        double f = export_.running && export_.progress ? export_.progress->fraction.load() : 0;
        if (!export_.running)
            for (const auto& j : jobs_.active()) f = std::max(j.progress, 0.0);
        ImGui::ProgressBar(float(f), ImVec2(-1, 0));
        ImGui::Spacing();
        if (primaryButton("Esperar", ImVec2(130 * s, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false) || (!export_.running && !zipping_ && !singing && !music)) ImGui::CloseCurrentPopup();
        ImGui::SameLine();
        if (sideButton("Salir sin esperar", 170 * s)) {
            exportQuit_ = true;
            ImGui::CloseCurrentPopup();
            requestQuit();
        }
        ImGui::EndPopup();
    }
    if (!go) return;
    leaveCancelled_ = {};
    if (const auto then = std::exchange(leaveThen_, {})) {
        dirty_ = false;
        then();
    } else {
        quitConfirmed_ = true;
    }
}

void App::drawPathPrompt() {
    const float s = uiScale();
    const char* const title = pathPromptName_ ? "Guardar como###ruta" : "Escribe la ruta###ruta";
    if (showPathPrompt_) {
        ImGui::OpenPopup(title);
        showPathPrompt_ = false;
    }
    centreNext(pathPromptName_ ? 440 : 640);
    if (ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextWrapped("%s", pathPromptTitle_.c_str());
        if (!pathPromptName_) dimText("No hay diálogo de archivos del sistema disponible. También puedes usar el Navegador.");
        ImGui::Spacing();
        ImGui::SetNextItemWidth(-1);
        if (ImGui::IsWindowAppearing() && mayFocus()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputText("##p", pathPromptBuf_, sizeof pathPromptBuf_, ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::Spacing();
        ImGui::BeginDisabled(!pathPromptBuf_[0]);
        const bool yes = primaryButton(pathPromptName_ ? "Guardar" : "Aceptar", ImVec2(130 * s, 0)) || (enter && pathPromptBuf_[0]);
        ImGui::EndDisabled();
        ImGui::SameLine();
        const bool no = sideButton("Cancelar", 110 * s) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        if (yes || no) {
            ImGui::CloseCurrentPopup();
            pathPromptName_ = false;
            if (yes && pathPromptCallback_) pathPromptCallback_(pathPromptBuf_);
        }
        ImGui::EndPopup();
    }
}

void App::drawSaveWorkspace() {
    if (showSaveWorkspace_) {
        ImGui::OpenPopup("Guardar espacio de trabajo");
        showSaveWorkspace_ = false;
    }
    if (ImGui::BeginPopupModal("Guardar espacio de trabajo", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Guarda la disposición actual de paneles con un nombre.");
        ImGui::InputText("##ws", workspaceName_, sizeof workspaceName_);
        if (ImGui::Button("Guardar")) {
            size_t n = 0;
            const char* ini = ImGui::SaveIniSettingsToMemory(&n);
            std::string err;
            if (writeFileAtomic(configDirectory() / "workspaces" / pathFromUtf8(sanitizeFileName(workspaceName_) + ".ini"),
                                std::string(ini, n), err)) {
                platform::persistStorage();
                toast("Espacio de trabajo guardado", kGreen);
            } else {
                toast(err, kRed);
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancelar") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

}  // namespace surge

namespace surge {

// Los proyectos de su carpeta (en la web, y en el escritorio si no hay dialogo del sistema). En la web tambien se borran desde
// aqui: el sitio del navegador es limitado y no hay otra forma de recuperarlo.
void App::drawProjectList() {
    static ProjectShelf shelf;
    static int asking = -1;       // el que se quiere borrar
    static bool loose = false;    // borrar los audios sueltos
    const auto read = [this] {
        const fs::path docs = defaultDocumentsDirectory(), dir = pathFromUtf8(settings_.projectsDir);
        // En el navegador, las canciones de cualquier carpeta: con la 1.0 se podia elegir otra, y sus audios parecerian de nadie.
        if (platform::kIsWeb) shelf.read(dir, {docs / "Importados", dir / "Grabaciones"}, pathFromUtf8(platform::kWebHome));
        else shelf.read(dir, {});
        asking = -1;
        loose = false;
    };
    if (showProjectList_) {
        ImGui::OpenPopup("###misproyectos");
        showProjectList_ = false;
        read();
    }
    const float s = uiScale();
    centreNext(640);
    if (!ImGui::BeginPopupModal(phone::on() ? "Mis canciones###misproyectos" : "Mis proyectos###misproyectos", nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize)) return;
    if (shelf.measureNext()) animating_ = true;
    if (platform::kIsWeb) {
        uint64_t used = 0, quota = 0;
        platform::webStorageSpace(used, quota);
        std::string text = "Guardados en este navegador.";
        if (quota > used) text += " Ocupan " + formatBytes(used) + " y quedan unos " + formatBytes(quota - used) + ".";
        ImGui::TextDisabled("%s", text.c_str());
        if (!shelf.items().empty() && platform::webStorageAtRisk()) {
            ImGui::PushStyleColor(ImGuiCol_Text, vec(kYellow));
            ImGui::TextWrapped("Safari borra lo guardado si pasas una semana sin entrar. Para que no ocurra, en el botón de compartir elige «Añadir a pantalla de inicio» y entra desde ahí, o descarga los proyectos.");
            ImGui::PopStyleColor();
        }
    } else {
        ImGui::TextDisabled("%s", fitPath(settings_.projectsDir, ImGui::GetContentRegionAvail().x).c_str());
    }
    // Los audios de la cancion abierta no se tocan, aunque ya no se vean: puede haber pasos que deshacer.
    std::set<std::string> keep;
    for (const auto& [id, m] : pool_.items()) keep.insert(m->path);
    for (const RecordLane& l : rec_.lanes)
        if (l.file) keep.insert(pathToUtf8(l.file->path()));  // y lo que se esta grabando

    std::string open;
    const auto& list = shelf.items();
    const float rowH = (phone::touch() ? 62 : 50) * s, small = tap(28 * s);
    // La pregunta de borrar, en un teléfono, con el nombre y la advertencia enteros y los botones debajo.
    const bool tall = phone::on() && asking >= 0 && asking < int(list.size());
    const std::string sure = tall ? "¿Borrar «" + list[size_t(asking)].name + "»? Se liberan " + formatBytes(shelf.frees(size_t(asking), keep)) + ". No se puede deshacer." : std::string();
    const float sureW = ImGui::GetContentRegionAvail().x - 34 * s, sureH = tall ? ImGui::CalcTextSize(sure.c_str(), nullptr, false, sureW).y + 74 * s : 0;
    const float most = std::max(rowH * 2, ImGui::GetMainViewport()->WorkSize.y - 250 * s);
    ImGui::BeginChild("##plist", ImVec2(0, std::clamp(rowH * float(list.size()) + (tall ? sureH - rowH : 0), 34 * s, std::min(400 * s, most))));
    if (list.empty()) ImGui::TextDisabled("Todavía no hay proyectos guardados.");
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (size_t i = 0; i < list.size(); ++i) {
        const ProjectShelf::Item& it = list[i];
        ImGui::PushID(it.file.c_str());
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x, lh = ImGui::GetTextLineHeight();
        const bool here = hasProject_ && it.file == projectFile_;
        const bool ask = asking == int(i);
        if (ask) {
            const float high = tall ? sureH : rowH, bw = tall ? (w - 26 * s) * 0.5f : 92 * s, left = w - bw * 2 - 26 * s;
            dl->AddRectFilled(p, ImVec2(p.x + w, p.y + high - 4 * s), col(kRed, 0.12f), 8 * s);
            ImFont* f = ImGui::GetFont();
            if (tall) {
                dl->AddText(f, ImGui::GetFontSize(), ImVec2(p.x + 10 * s, p.y + 8 * s), col(kText), sure.c_str(), nullptr, sureW);
            } else {
                dl->AddText(f, ImGui::GetFontSize(), ImVec2(p.x + 10 * s, p.y + 6 * s), col(kText), fitText(("¿Borrar «" + it.name + "»?").c_str(), left).c_str());
                dl->AddText(f, ImGui::GetFontSize() * 0.9f, ImVec2(p.x + 10 * s, p.y + 8 * s + lh), col(kText2),
                            fitText(("Se liberan " + formatBytes(shelf.frees(i, keep)) + ". No se puede deshacer.").c_str(), left).c_str());
            }
            ImGui::SetCursorScreenPos(tall ? ImVec2(p.x + 10 * s, p.y + high - 10 * s - ImGui::GetFrameHeight()) : ImVec2(p.x + w - bw * 2 - 14 * s, p.y + (rowH - 4 * s - ImGui::GetFrameHeight()) / 2));
            ImGui::PushStyleColor(ImGuiCol_Text, vec(kRed));
            const bool yes = ImGui::Button("Borrar", ImVec2(bw, 0));
            ImGui::PopStyleColor();
            ImGui::SameLine(0, 6 * s);
            const bool no = ImGui::Button("Dejarlo", ImVec2(bw, 0));
            if (yes) {
                std::string error, file = it.file;
                if (shelf.remove(i, keep, error)) {
                    std::erase(settings_.recentProjects, file);
                    saveSettings(settings_, error);
                    platform::persistStorage(true);
                } else {
                    toast(error, kRed, 8);
                }
            }
            if (yes || no) asking = -1;
            ImGui::PopID();
            if (yes) break;  // la lista ya no es la misma
        } else {
            ImGui::SetNextItemAllowOverlap();
            if (ImGui::Selectable("##abrir", here, 0, ImVec2(w, rowH - 4 * s)) && !here) open = it.file;
            const float room = w - (platform::kIsWeb ? small + 26 * s : 20 * s);
            std::string under = here ? "Es la que tienes abierta" : "Guardado " + recovery::when(it.saved);
            if (it.measured) under += "  ·  " + formatBytes(it.bytes);
            const fs::path shelfDir = pathFromUtf8(it.file).parent_path().parent_path();  // en otra carpeta: puede haber dos que se llamen igual
            if (platform::kIsWeb && shelfDir != pathFromUtf8(settings_.projectsDir) && shelfDir.has_filename()) under += "  ·  en «" + pathToUtf8(shelfDir.filename()) + "»";
            dl->AddText(fonts().semibold, ImGui::GetFontSize(), ImVec2(p.x + 10 * s, p.y + 5 * s), col(kText), fitText(it.name.c_str(), room).c_str());
            dl->AddText(ImGui::GetFont(), ImGui::GetFontSize() * 0.9f, ImVec2(p.x + 10 * s, p.y + 7 * s + lh), col(kText2), fitText(under.c_str(), room).c_str());
            if (platform::kIsWeb) {
                ImGui::SetCursorScreenPos(ImVec2(p.x + w - small - 8 * s, p.y + (rowH - 4 * s - small) / 2));
                if (iconButton("borrar", Icon::Trash, small, false, here || !shelf.ready(), here ? "Ciérrala antes de borrarla" : "Borrar este proyecto y sus audios")) asking = int(i);
            }
            ImGui::PopID();
        }
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + (ask && tall ? sureH : rowH)));
    }
    ImGui::Dummy(ImVec2(0, 0));
    ImGui::EndChild();
    if (storageBad_ && list.size() == 1 && hasProject_ && list[0].file == projectFile_)
        dimText("Solo tienes la canción abierta. Para hacer sitio, descárgala desde el menú y ciérrala antes de borrarla, o borra los datos de otras páginas en los ajustes del navegador.");

    size_t n = 0;
    const uint64_t bytes = platform::kIsWeb ? shelf.looseBytes(keep, &n) : 0;
    if (n > 0) {
        ImGui::Spacing();
        const std::string what = n == 1 ? "un audio que no usa ninguna canción (" : std::to_string(n) + " audios que no usa ninguna canción (";
        ImGui::PushStyleColor(ImGuiCol_Text, vec(kText2));
        ImGui::TextWrapped("%s", ((loose ? "Se borrarán " : "Hay ") + what + formatBytes(bytes) + ")." + (loose ? " No se puede deshacer." : "")).c_str());
        ImGui::PopStyleColor();
        if (!loose) {
            if (ImGui::Button("Borrarlos...")) loose = true;
        } else {
            ImGui::PushStyleColor(ImGuiCol_Text, vec(kRed));
            const bool yes = ImGui::Button("Sí, borrarlos");
            ImGui::PopStyleColor();
            ImGui::SameLine();
            const bool no = ImGui::Button("No");
            if (yes) {
                shelf.removeLoose(keep);
                platform::persistStorage(true);
            }
            if (yes || no) loose = false;
        }
    }
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    bool close = false;
    if (platform::kIsWeb) {
        if (primaryButton("Abrir un archivo...", ImVec2(190 * s, 0))) {
            platform::webPickProject();
            close = true;
        }
        ImGui::SetItemTooltip("Un proyecto descargado (.zip) o un .surge");
        ImGui::SameLine();
    }
    if (sideButton("Cerrar", 120 * s) || (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Escape, false))) close = true;
    if (!open.empty()) {
        switchProject(open);
        close = true;
    }
    if (close) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

}  // namespace surge
