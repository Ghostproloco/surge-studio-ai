// Pantalla de inicio, asistente de primera ejecucion y dialogo de proyecto nuevo.
#include <algorithm>
#include <chrono>
#include <cstring>

#include "services/projects/project_io.h"
#include "services/projects/templates.h"
#include "services/util/sysinfo.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;

// Tarjeta de accion de la pantalla de inicio. 'pending' = funcion de una
// fase posterior: se muestra atenuada, no ejecuta nada y lo explica.
static bool actionCard(const char* id, Icon icon, const char* title, const char* subtitle, ImVec2 size, unsigned accent,
                       const char* pending = nullptr) {
    ImGui::PushID(id);
    ImVec2 p = ImGui::GetCursorScreenPos();
    bool pressed = ImGui::InvisibleButton("##card", size);
    bool hov = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    unsigned bg = pending ? kPanel : (hov ? mix(kPanelHi, accent, 0.12f) : kPanelHi);
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), col(bg), 6.0f);
    dl->AddRect(p, ImVec2(p.x + size.x, p.y + size.y), col(hov && !pending ? accent : kBorder, hov ? 0.9f : 1.0f), 6.0f);
    const float pad = size.y * 0.2f;
    const float ic = size.y - pad * 2;
    dl->AddRectFilled(ImVec2(p.x + pad, p.y + pad), ImVec2(p.x + pad + ic, p.y + pad + ic),
                      col(pending ? kBorder : accent, pending ? 0.5f : 0.18f), 6.0f);
    drawIcon(dl, icon, ImVec2(p.x + pad + ic / 2, p.y + pad + ic / 2), ic * 0.55f, col(pending ? kTextOff : accent));
    ImGui::PushFont(fonts().semibold);
    dl->AddText(ImVec2(p.x + pad * 2 + ic, p.y + pad), col(pending ? kTextOff : kText), title);
    ImGui::PopFont();
    dl->AddText(ImVec2(p.x + pad * 2 + ic, p.y + pad + ImGui::GetTextLineHeight() + 4), col(kText2), subtitle);
    if (pending) {
        ImVec2 ts = ImGui::CalcTextSize(pending);
        dl->AddText(ImVec2(p.x + size.x - ts.x - pad, p.y + pad), col(kYellow, 0.85f), pending);
    }
    ImGui::PopID();
    return pressed && !pending;
}

bool App::startFromTemplate(int k, std::string& error) {
    if (k < 0 || k >= int(templates::Kind::Count)) {
        error = "Esa plantilla no existe";
        return false;
    }
    if (hasProject_ && !project_.tracks.empty()) {
        error = "La plantilla se usa en un proyecto vacio: crea uno nuevo (Archivo > Nuevo) y vuelve a pedirla";
        return false;
    }
    if (!hasProject_) newUntitledProject();
    const auto info = templates::info(templates::Kind(k));
    beginEdit(std::string("Plantilla: ") + info.name);
    const std::string sel = templates::apply(project_, templates::Kind(k));
    endEdit();
    if (!sel.empty()) selectedTrack_ = sel;
    selectedClip_.clear();
    switch (templates::Kind(k)) {
        case templates::Kind::BeatFromScratch:
            // Composicion pone cada parte en la pista de la plantilla con su nombre (no crea otras).
            for (int part = 0; part < int(compose::PartKind::Count); ++part)
                for (const Track& t : project_.tracks)
                    if (t.isInstrument() && t.name == compose::partKindName(compose::PartKind(part)))
                        compose_.trackId[part] = t.id;
            showCompose_ = true;
            toast("Plantilla lista. Composicion: elige estilo y tonalidad y pulsa \"Crear las partes marcadas\"", kViolet, 8);
            break;
        case templates::Kind::VocalOverBeat:
            toast("Plantilla lista. Arrastra el beat a su pista y graba la voz (pista Voz seleccionada)", kViolet, 8);
            break;
        case templates::Kind::StemsMix:
            toast("Plantilla lista. Arrastra cada stem a su pista (voz, bateria, bajo y otros)", kViolet, 8);
            break;
        default:
            toast("Plantilla lista. Arma la pista Voz 1 y graba (Ctrl+R)", kViolet, 8);
            break;
    }
    return true;
}

void App::drawHome() {
    const float s = uiScale();
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, vec(kBg));
    ImGui::Begin("##home", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    // Fondo: degradado sutil y una onda decorativa generada (no es un dato).
    dl->AddRectFilledMultiColor(wp, ImVec2(wp.x + ws.x, wp.y + ws.y * 0.55f), col(mix(kBg, kViolet, 0.09f)), col(mix(kBg, kBlue, 0.06f)), col(kBg),
                                col(kBg));
    const bool narrow = ws.x < 700 * s;  // movil: una columna
    const float contentW = narrow ? ws.x - 28 * s : std::min(ws.x - 80 * s, 1080 * s);
    const float x0 = (ws.x - contentW) * 0.5f;

    ImGui::SetCursorPos(ImVec2(x0, (narrow ? 18 : 46) * s));
    ImGui::PushFont(fonts().title);
    ImGui::TextUnformatted("SURGE STUDIO AI");
    ImGui::PopFont();
    ImGui::SetCursorPosX(x0);
    ImGui::TextColored(vec(kVioletHi), "Tu estudio. Tu voz. Tu sonido.");
    ImGui::SetCursorPosX(x0);
    ImGui::PushTextWrapPos(x0 + contentW);
    ImGui::TextDisabled("Version %s  -  RICJURAM STUDIOS. Lo que aun no esta disponible aparece marcado como pendiente.",
                        SURGE_VERSION_STRING);
    if (platform::kIsWeb) {
        ImGui::SetCursorPosX(x0);
        ImGui::TextDisabled("Version web: tus proyectos y audios se guardan solo en este navegador. Nada se sube a "
                            "ningun servidor.");
    }
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0, 18 * s));

    const float gap = 12 * s;
    const int cols = narrow ? 1 : 2;
    const float colW = narrow ? contentW : (contentW - gap) / 2;
    const ImVec2 card(colW, 62 * s);

    // Continuar con el ultimo proyecto (si sigue en el disco).
    auto ageOf = [](const fs::path& p) -> std::string {
        std::error_code ec;
        const auto t = fs::last_write_time(p, ec);
        if (ec) return {};
        const auto d = fs::file_time_type::clock::now() - t;
        return templates::relativeAge(int64_t(std::chrono::duration_cast<std::chrono::seconds>(d).count()));
    };
    if (!settings_.recentProjects.empty()) {
        const std::string& last = settings_.recentProjects.front();
        std::error_code ec;
        const fs::path lp = pathFromUtf8(last);
        if (fs::exists(lp, ec)) {
            ImGui::SetCursorPosX(x0);
            const std::string title = "Continuar con \"" + pathToUtf8(lp.stem()) + "\"";
            const std::string sub = "Ultimo proyecto, guardado " + ageOf(lp) + "  -  " + pathToUtf8(lp.parent_path().filename());
            if (actionCard("continue", Icon::Play, title.c_str(), sub.c_str(), ImVec2(contentW, 56 * s), kGreen))
                openProject(last);
            ImGui::SetItemTooltip("%s", last.c_str());
            ImGui::Dummy(ImVec2(0, 2 * s));
        }
    }
    const float y0 = ImGui::GetCursorPosY();

    struct Card {
        const char* id;
        Icon icon;
        const char* t;
        const char* st;
        unsigned c;
        const char* pending;
    };
    const Card cards[] = {
        {"new", Icon::Plus, "Nuevo proyecto", "Crea la carpeta del proyecto y empieza a producir", kViolet, nullptr},
        {"open", Icon::Folder, "Abrir proyecto", "Abre un archivo .surge", kBlue, nullptr},
        {"import", Icon::Wave, "Importar audio", "Instrumental, voces o stems (WAV, FLAC, MP3)", kGreen, nullptr},
        {"rec", Icon::Mic, "Grabar mi voz", "Pista armada, metronomo, monitorizacion y tomas", kRed, nullptr},
        {"train", Icon::Spark, "Entrenar mi voz", "Voice Lab: dataset, entrenamiento y validacion", kVioletHi,
         platform::kIsWeb ? "Solo en la app de PC" : nullptr},
        {"conv", Icon::Copy, "Convertir una voz", "Voice Lab: tu toma con otro modelo de voz autorizado", kCyan,
         platform::kIsWeb ? "Solo en la app de PC" : nullptr},
        {"split", Icon::Scissors, "Separar una cancion", "Voz, bateria, bajo y otros", kYellow,
         platform::kIsWeb ? "Solo en la app de PC" : nullptr},
        {"auto", Icon::Mixer, "Producir automaticamente", "SURGE PRODUCER: mezcla y mastering", 0xF28C38, nullptr},
    };
    for (int i = 0; i < 8; ++i) {
        ImGui::SetCursorPos(ImVec2(x0 + (i % cols) * (colW + gap), y0 + (i / cols) * (card.y + gap)));
        if (actionCard(cards[i].id, cards[i].icon, cards[i].t, cards[i].st, card, cards[i].c, cards[i].pending)) {
            if (i == 0) showNewProject_ = true;
            if (i == 1) requestOpenProject();
            if (i == 2) {
                newUntitledProject();
                requestImportDialog();
            }
            if (i == 4) {
                if (!hasProject_) newUntitledProject();
                pendingWorkspace_ = "Voice Lab";  // Voice Lab al frente, Playlist debajo
                vt_.selectTab = true;
                toast(platform::kIsWeb ? "El entrenamiento de voz funciona en la version para Windows"
                                       : "Voice Lab > Entrenar: crea un entrenamiento, anade tu voz y prepara el dataset",
                      kVioletHi, 8);
            }
            if (i == 5) {
                if (!hasProject_) newUntitledProject();
                pendingWorkspace_ = "Voice Lab";  // Voice Lab al frente, Playlist debajo
                toast(platform::kIsWeb ? "La conversion de voz funciona en la version para Windows"
                                       : "Voice Lab: instala el motor, elige un modelo y selecciona el clip de voz",
                      kCyan, 8);
            }
            if (i == 6) {
                if (platform::kIsWeb) {
                    toast("Separar pistas funciona en la version para Windows", kYellow, 8);
                } else {
                    if (!hasProject_) newUntitledProject();
                    requestImportDialog();
                    toast("Importa la cancion y despues haz clic derecho en su clip > Separar pistas", kYellow, 10);
                }
            }
            if (i == 7) {
                showProducer_ = true;
                producer_.focusInput = true;
                if (hasProject_) {
                    producerAsk("produce la cancion");
                } else {
                    toast("Abre o crea un proyecto con audio y pide \"produce la cancion\" en SURGE PRODUCER", 0xF28C38, 8);
                }
            }
            if (i == 3) {
                newUntitledProject();
                beginEdit("Nueva pista de voz");
                std::string tid = edit::addTrack(project_, "Voz", TrackRole::LeadVocal).id;
                endEdit();
                dirty_ = false;  // proyecto recien creado sin contenido: no pedir guardar aun
                selectedTrack_ = tid;
                armTrack(tid, true);
                if (ensureInput()) {
                    showAudioSettings_ = true;
                    toast(std::string("Pista \"Voz\" armada. Comprueba el nivel de entrada y pulsa el boton rojo de grabar (Ctrl+R).") +
                              (platform::kIsWeb ? " El navegador pedira permiso para el microfono." : ""),
                          kGreen, 8);
                }
            }
        }
    }
    ImGui::SetCursorPos(ImVec2(x0, y0 + (8 / cols) * (card.y + gap) + 4 * s));

    // Plantillas.
    {
        ImGui::SetCursorPosX(x0);
        ImGui::PushFont(fonts().semibold);
        ImGui::TextUnformatted("Empezar con una plantilla");
        ImGui::PopFont();
        ImGui::SameLine();
        ImGui::TextDisabled("pistas, cadenas de voz, buses y envios ya preparados (sin audio)");
        const int tc = narrow ? 2 : 4;
        const float tw = (contentW - gap * float(tc - 1)) / float(tc);
        const float ty = ImGui::GetCursorPosY() + 4 * s;
        struct T {
            Icon icon;
            const char* sub;
            unsigned c;
        };
        const T looks[] = {{Icon::Mic, "Beat, voz, dobles, adlibs", kViolet},
                           {Icon::Keys, "Bateria, bajo, acordes", kYellow},
                           {Icon::Mixer, "Voz, bateria, bajo, otros", kCyan},
                           {Icon::Wave, "Dos voces y musica", kGreen}};
        for (int i = 0; i < int(templates::Kind::Count); ++i) {
            const auto inf = templates::info(templates::Kind(i));
            ImGui::SetCursorPos(ImVec2(x0 + float(i % tc) * (tw + gap), ty + float(i / tc) * (54 * s + gap)));
            if (actionCard(inf.key, looks[i].icon, inf.name, looks[i].sub, ImVec2(tw, 54 * s), looks[i].c)) {
                if (hasProject_ && !project_.tracks.empty()) newUntitledProject();
                std::string err;
                if (!startFromTemplate(i, err)) toast(err, kRed, 8);
            }
            ImGui::SetItemTooltip("%s", inf.description);
        }
        ImGui::SetCursorPos(ImVec2(x0, ty + float((int(templates::Kind::Count) + tc - 1) / tc) * (54 * s + gap) + 4 * s));
    }

    // Recientes + estado del sistema.
    const float y1 = ImGui::GetCursorPosY();
    ImGui::SetCursorPosX(x0);
    ImGui::BeginChild("##recent", ImVec2(colW, 230 * s), ImGuiChildFlags_Borders);
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted("Proyectos recientes");
    ImGui::PopFont();
    ImGui::Separator();
    int shown = 0;
    std::string removeRecent;
    for (auto& r : settings_.recentProjects) {
        std::error_code ec;
        fs::path p = pathFromUtf8(r);
        bool exists = fs::exists(p, ec);
        ImGui::PushID(r.c_str());
        if (ImGui::Selectable(pathToUtf8(p.stem()).c_str(), false, exists ? 0 : ImGuiSelectableFlags_Disabled))
            openProject(r);
        ImGui::SetItemTooltip("%s\nClic derecho: quitar de la lista (no borra nada)", r.c_str());
        if (ImGui::BeginPopupContextItem("recentctx")) {
            if (ImGui::MenuItem("Quitar de la lista")) removeRecent = r;
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%s", exists ? pathToUtf8(p.parent_path().filename()).c_str() : "(no encontrado)");
        if (exists) {
            const std::string age = ageOf(p);
            const float aw = ImGui::CalcTextSize(age.c_str()).x;
            ImGui::SameLine();
            ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX() + 8 * s, ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - aw));
            ImGui::TextDisabled("%s", age.c_str());
        }
        ImGui::PopID();
        ++shown;
    }
    if (!shown) ImGui::TextDisabled("Todavia no hay proyectos recientes.");
    if (!removeRecent.empty()) {
        auto& rp = settings_.recentProjects;
        rp.erase(std::remove(rp.begin(), rp.end(), removeRecent), rp.end());
        std::string err;
        saveSettings(settings_, err);
    }
    ImGui::EndChild();

    if (narrow)
        ImGui::SetCursorPos(ImVec2(x0, y1 + 230 * s + gap));
    else
        ImGui::SetCursorPos(ImVec2(x0 + colW + gap, y1));
    ImGui::BeginChild("##status", ImVec2(colW, 230 * s), ImGuiChildFlags_Borders);
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted("Estado del sistema");
    ImGui::PopFont();
    ImGui::Separator();
    auto st = engine_.stats();
    auto row = [&](const char* k, const std::string& v, unsigned c) {
        ImGui::TextDisabled("%s", k);
        ImGui::SameLine(140 * s);
        ImGui::TextColored(vec(c), "%s", v.c_str());
    };
    row("Motor de audio", st.running ? (st.nullBackend ? "Activo sin hardware (silencioso)" : "Activo - " + st.backend)
                                     : "Detenido",
        st.running ? (st.nullBackend ? kYellow : kGreen) : kRed);
    row("Salida", st.running ? st.deviceName : "-", kText);
    if (st.running) {
        char b[96];
        std::snprintf(b, sizeof b, "%d Hz, bufer %d (%.1f ms estimado)", st.sampleRate, st.bufferFrames,
                      st.reportedOutputLatencyMs);
        row("Formato", b, kText2);
    }
    if (st.inputRunning)
        row("Entrada", st.inputDeviceName, kGreen);
    else if (settings_.inputEnabled)
        row("Entrada", st.inputError.empty() ? "No disponible" : st.inputError, kYellow);
    else
        row("Entrada", "Desactivada (se activa al grabar)", kText2);
    row("GPU (interfaz)", glRenderer_.empty() ? "-" : glRenderer_, kText2);
    if (!platform::kIsWeb) {
        // Tarjetas que declara el sistema (DXGI en Windows). Para la IA cuenta lo que diga PyTorch (Voice Lab).
        if (!gpusListed_) {
            gpus_ = listGpuAdapters();
            gpusListed_ = true;
        }
        std::string g;
        for (auto& a : gpus_) {
            if (a.software) continue;
            if (!g.empty()) g += " + ";
            g += a.name;
            if (a.dedicatedVramBytes) g += " (" + formatBytes(a.dedicatedVramBytes) + ")";
        }
        bool nvidia = false;
        for (auto& a : gpus_) nvidia = nvidia || isNvidia(a);
        row("Tarjetas graficas", g.empty() ? "Ninguna detectada: la IA usara la CPU" : g, nvidia ? kGreen : kText2);
        const SystemInfo si = querySystemInfo();
        row("CPU y RAM", std::to_string(si.cpuThreads) + " hilos, " + formatBytes(si.totalRamBytes), kText2);
        if (vl_.installRead && vl_.install.installed)
            row("Motor de IA", std::string(vl_.install.flavor == "cuda" ? "GPU (CUDA)" : "CPU") + ", PyTorch " + vl_.install.torch,
                kText2);
        else
            row("Motor de IA", "No instalado (Voice Lab lo instala; necesita Python 3.12-3.14)", kText2);
    }
    {
        std::error_code ec;
        fs::path models = defaultDocumentsDirectory() / "Modelos de voz";
        int n = 0;
        for (auto& e : fs::directory_iterator(models, ec)) {
            auto ext = e.path().extension();
            if (ext == ".pth" || ext == ".onnx" || ext == ".surgevoice" || ext == ".safetensors") ++n;
        }
        if (!platform::kIsWeb) row("Modelos de voz", std::to_string(n) + " en " + pathToUtf8(models.filename()), kText2);
    }
    {
        fs::path probe = pathFromUtf8(settings_.projectsDir);
        std::error_code ec;
        while (!probe.empty() && !fs::exists(probe, ec)) probe = probe.parent_path();
        if (!platform::kIsWeb) row("Espacio libre", formatBytes(freeDiskBytes(probe.empty() ? fs::current_path(ec) : probe)), kText2);
    }
    ImGui::EndChild();

    ImGui::SetCursorPosX(x0);
    ImGui::Dummy(ImVec2(0, 6 * s));
    ImGui::SetCursorPosX(x0);
    ImGui::PushTextWrapPos(x0 + contentW);
    if (narrow)
        ImGui::TextDisabled("Con dos dedos: desliza para moverte y pellizca para acercar la playlist.");
    else
        ImGui::TextDisabled("Arrastra archivos de audio a esta ventana para crear un proyecto con ellos.   Ctrl+K: comandos.");
    if (platform::kIsWeb) {
        ImGui::SetCursorPosX(x0);
        ImGui::TextDisabled("La version completa para Windows (con Voice Lab y mas rendimiento) se descarga desde el "
                            "menu o en legendcourt.com/surge.");
    }
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0, 20 * s));
    ImGui::End();
    ImGui::PopStyleColor();
}

void App::drawNewProjectDialog() {
    if (showNewProject_) {
        ImGui::OpenPopup("Nuevo proyecto");
        showNewProject_ = false;
        if (!newProjDir_[0]) std::snprintf(newProjDir_, sizeof newProjDir_, "%s", settings_.projectsDir.c_str());
        newProjRate_ = settings_.sampleRate == 44100 ? 0 : 1;
    }
    const float s = uiScale();
    ImGui::SetNextWindowSize(ImVec2(dialogWidth(560), 0));
    if (ImGui::BeginPopupModal("Nuevo proyecto", nullptr, ImGuiWindowFlags_NoResize)) {
        ImGui::TextUnformatted("Nombre");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::InputText("##name", newProjName_, sizeof newProjName_);
        ImGui::TextUnformatted("Carpeta donde se creara");
        ImGui::SetNextItemWidth(-90 * s);
        ImGui::InputText("##dir", newProjDir_, sizeof newProjDir_);
        ImGui::SameLine();
        if (ImGui::Button("Elegir...", ImVec2(-1, 0))) {
            auto r = platform::pickFolder("Carpeta de proyectos", newProjDir_);
            if (r.accepted && !r.paths.empty()) std::snprintf(newProjDir_, sizeof newProjDir_, "%s", r.paths[0].c_str());
            if (!r.available) toast("No hay dialogo de carpetas en este sistema: escribe la ruta", kText2);
        }
        ImGui::Spacing();
        ImGui::TextUnformatted("Frecuencia de muestreo");
        labelGap(200);
        ImGui::RadioButton("44,1 kHz", &newProjRate_, 0);
        ImGui::SameLine();
        ImGui::RadioButton("48 kHz", &newProjRate_, 1);
        ImGui::TextUnformatted("Tempo");
        labelGap(200);
        ImGui::SetNextItemWidth(120 * s);
        ImGui::InputFloat("BPM##bpm", &newProjBpm_, 1.0f, 10.0f, "%.2f");
        newProjBpm_ = std::clamp(newProjBpm_, 20.0f, 999.0f);
        ImGui::TextUnformatted("Compas");
        labelGap(200);
        ImGui::SetNextItemWidth(120 * s);
        ImGui::InputInt2("##ts", newProjTs_);
        newProjTs_[0] = std::clamp(newProjTs_[0], 1, 32);
        newProjTs_[1] = newProjTs_[1] == 8 ? 8 : (newProjTs_[1] == 2 ? 2 : (newProjTs_[1] == 16 ? 16 : 4));
        ImGui::Spacing();
        std::string safe = sanitizeFileName(newProjName_);
        ImGui::TextDisabled("Se creara: %s/%s/%s.surge", newProjDir_, safe.c_str(), safe.c_str());
        ImGui::Separator();
        bool ok = newProjName_[0] && newProjDir_[0];
        if (!ok) ImGui::BeginDisabled();
        if (ImGui::Button("Crear proyecto", ImVec2(160 * s, 0)) ||
            (ok && ImGui::IsKeyPressed(ImGuiKey_Enter) && !ImGui::IsItemActive())) {
            if (dirty_ && hasProject_ && !saveProject()) {
                toast("No se pudo guardar el proyecto actual; no se crea el nuevo", kRed);
            } else {
                newProject(newProjName_, newProjDir_, newProjRate_ == 0 ? 44100 : 48000, newProjBpm_, newProjTs_[0],
                           newProjTs_[1]);
                settings_.projectsDir = newProjDir_;
            }
            ImGui::CloseCurrentPopup();
        }
        if (!ok) ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancelar", ImVec2(110 * s, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void App::drawFirstRun() {
    if (showFirstRun_) {
        ImGui::OpenPopup("Bienvenido a SURGE STUDIO AI");
        showFirstRun_ = false;
    }
    const float s = uiScale();
    ImGui::SetNextWindowSize(ImVec2(dialogWidth(620), 0));
    if (ImGui::BeginPopupModal("Bienvenido a SURGE STUDIO AI", nullptr, ImGuiWindowFlags_NoResize)) {
        ImGui::TextWrapped("Configuracion inicial. Puedes cambiar todo despues en el menu (icono de engranaje).");
        ImGui::Separator();
        ImGui::TextUnformatted("Idioma");
        labelGap(200);
        ImGui::TextUnformatted("Espanol");
        if (!narrowScreen()) ImGui::SameLine();
        ImGui::TextDisabled("(ingles: preparado, traduccion pendiente)");

        if (!platform::kIsWeb) {  // en el navegador no hay carpetas ni dispositivos que elegir
        ImGui::TextUnformatted("Carpeta de proyectos");
        labelGap(200);
        static char dir[1024] = "";
        if (ImGui::IsWindowAppearing()) std::snprintf(dir, sizeof dir, "%s", settings_.projectsDir.c_str());
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputText("##pdir", dir, sizeof dir)) settings_.projectsDir = dir;

        ImGui::TextUnformatted("Salida de audio");
        labelGap(200);
        static std::vector<std::string> outs;
        if (ImGui::IsWindowAppearing()) outs = engine_.outputDevices();
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##out", settings_.outputDevice.empty() ? "Predeterminada del sistema"
                                                                      : settings_.outputDevice.c_str())) {
            if (ImGui::Selectable("Predeterminada del sistema", settings_.outputDevice.empty()))
                settings_.outputDevice.clear();
            for (auto& o : outs)
                if (ImGui::Selectable(o.c_str(), o == settings_.outputDevice)) settings_.outputDevice = o;
            ImGui::EndCombo();
        }
        }
        ImGui::TextUnformatted("Frecuencia");
        labelGap(200);
        int r = settings_.sampleRate == 44100 ? 0 : 1;
        if (ImGui::RadioButton("44,1 kHz", &r, 0)) settings_.sampleRate = 44100;
        ImGui::SameLine();
        if (ImGui::RadioButton("48 kHz", &r, 1)) settings_.sampleRate = 48000;
        if (!platform::kIsWeb) {
        ImGui::TextUnformatted("Bufer");
        labelGap(200);
        static const int sizes[] = {64, 128, 256, 512, 1024};
        ImGui::SetNextItemWidth(140 * s);
        if (ImGui::BeginCombo("##buf", (std::to_string(settings_.bufferFrames) + " muestras").c_str())) {
            for (int b : sizes)
                if (ImGui::Selectable((std::to_string(b) + " muestras").c_str(), b == settings_.bufferFrames))
                    settings_.bufferFrames = b;
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        helpMarker("Bufer pequeno = menos latencia pero mas carga. 256 es un buen punto de partida.");
        }
        ImGui::Separator();
        ImGui::PushStyleColor(ImGuiCol_Text, vec(kText2));
        ImGui::TextWrapped(
            "Privacidad: SURGE STUDIO AI funciona en local. No envia audio, grabaciones, modelos de voz ni "
            "estadisticas a ningun servidor. La telemetria esta desactivada. Los proveedores externos de IA solo se "
            "usaran si los activas expresamente en una version futura.");
        ImGui::PopStyleColor();
        ImGui::Spacing();
        if (ImGui::Button("Empezar", ImVec2(150 * s, 0))) {
            settings_.firstRunDone = true;
            std::string err;
            if (!saveSettings(settings_, err)) toast(err, kRed);
            platform::persistStorage();
            applyAudioSettings();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

}  // namespace surge
