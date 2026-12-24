#include "ui/app.h"
#include "services/update/update_check.h"
#include "ui/shortcut_policy.h"

#include <SDL.h>

#include <algorithm>
#include <ctime>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <utility>

#include "imgui_internal.h"
#include "engine/timeline/edit_time.h"
#include "services/export/ready.h"
#include "services/projects/project_io.h"
#include "services/projects/project_zip.h"
#include "services/util/failure.h"
#include "services/util/paths.h"
#include "services/util/sysinfo.h"
#include "services/util/zip_writer.h"
#include "ui/components/widgets.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"
#include "ui/fx/fx.h"
#include "ui/import/import_panel.h"
#include "ui/mobile/phone.h"
#include "ui/beat/beat_ui.h"
#include "ui/song/song_ui.h"
#include "ui/links/links_ui.h"
#include "ui/voice_lab/voice_ui.h"
#include "ui/timeline/clip_tools.h"
#include "json.hpp"
#include "surge_version.h"

namespace surge {

using namespace surge::theme;

const char* snapModeName(SnapMode m) {
    switch (m) {
        case SnapMode::Off: return "Libre";
        case SnapMode::Bar: return "Compás";
        case SnapMode::Beat: return "Negra";
        case SnapMode::Eighth: return "Corchea";
        case SnapMode::Sixteenth: return "Semicorchea";
        case SnapMode::ThirtySecond: return "Fusa";
        case SnapMode::EighthTriplet: return "Tresillo";
        case SnapMode::Second: return "Segundo";
        case SnapMode::TenMs: return "10 ms";
        case SnapMode::Sample: return "Muestra";
        default: return "";
    }
}

App::App(SDL_Window* window, std::string assetsDir, std::string baseDir)
    : window_(window), assetsDir_(std::move(assetsDir)), baseDir_(std::move(baseDir)), bt_(std::make_shared<BeatUi>()), sg_(std::make_shared<SongUi>()) {
    mp3SetSearchDir(baseDir_);  // libmp3lame-0.dll va junto al ejecutable
    // Al quitar, repetir o mover partes: la voz de la persona se parte entre frases, y lo que se quede sin sitio se guarda y se dice.
    const auto tell = [this](const std::string& text) {
        if (text.empty()) return;
        toast(text, kYellow, 14);
        if (producer_.stepping) producerSay(text, kYellow);
    };
    edit::beforeTimeEdit = [this](Project& p, const std::vector<int64_t>& at) { song::cutByParts(p, at, &pool_); };
    edit::afterTimeEdit = [this, tell](Project& p, const std::vector<int64_t>& at) { tell(song::joinByParts(p, at, &pool_)); };
    edit::beforeTimeDelete = [this, tell](Project& p, const std::vector<std::pair<std::string, Clip>>& gone) { tell(song::keepCut(p, gone, &pool_)); };
}

App::~App() {
    edit::beforeTimeEdit = edit::afterTimeEdit = nullptr;
    edit::beforeTimeDelete = nullptr;
}

// ---------------------------------------------------------------------------
// Ciclo de vida
// ---------------------------------------------------------------------------

std::array<std::pair<const char*, bool*>, 12> App::panels() {
    return {{{"playlist", &showPlaylist_}, {"browser", &showBrowser_}, {"inspector", &showInspector_}, {"mixer", &showMixer_},
             {"voicelab", &showVoiceLab_}, {"history", &showHistory_}, {"monitor", &showMonitor_}, {"tune", &showTune_},
             {"pianoroll", &showPianoRoll_}, {"restore", &showRestore_}, {"lyrics", &showLyrics_}, {"stems", &showStems_}}};
}

// El archivo de la distribución dice dónde va cada ventana, pero no si estaba abierta: al volver a abrir el programa (o un
// espacio guardado) quedaría el hueco de una y otra flotando encima. Aquí se apunta también eso.
void App::rememberPanels() {
    ImGuiSettingsHandler h;
    h.TypeName = "SURGE";
    h.TypeHash = ImHashStr(h.TypeName);
    h.UserData = this;
    h.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler* self, const char* name) -> void* {
        if (std::strcmp(name, "Ventanas") != 0) return nullptr;
        App& a = *static_cast<App*>(self->UserData);
        for (auto& [key, open] : a.panels()) *open = false;
        a.panelsKnown_ = true;
        return &a;
    };
    h.ReadLineFn = [](ImGuiContext*, ImGuiSettingsHandler*, void* entry, const char* line) {
        App& a = *static_cast<App*>(entry);
        if (std::strncmp(line, "Espacio=", 8) == 0) a.lastWorkspace_ = line + 8;
        for (auto& [key, open] : a.panels())
            if (line == std::string("Abierta=") + key) *open = true;
    };
    h.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* self, ImGuiTextBuffer* out) {
        App& a = *static_cast<App*>(self->UserData);
        std::string open;
        for (auto& [key, on] : a.panels())
            if (*on) open += std::string("Abierta=") + key + "\n";
        if (!open.empty()) out->appendf("[SURGE][Ventanas]\nEspacio=%s\n%s\n", a.lastWorkspace_.c_str(), open.c_str());
    };
    ImGui::AddSettingsHandler(&h);
}

// El hueco del centro. ImGui no lo sabe todavía cuando la distribución se acaba de leer del archivo.
static const ImGuiDockNode* centralOf(const ImGuiDockNode* n) {
    if (!n || n->IsCentralNode()) return n;
    const ImGuiDockNode* a = centralOf(n->ChildNodes[0]);
    return a ? a : centralOf(n->ChildNodes[1]);
}

// Los archivos de antes no dicen qué ventanas había abiertas: si ninguna de las que hay va en el centro, no sirven.
static bool centreIsEmpty(ImGuiID dock, App& app) {
    const ImGuiDockNode* centre = centralOf(ImGui::DockBuilderGetNode(dock));
    if (!centre) return true;
    for (auto& [key, open] : app.panels()) {
        const ImGuiWindowSettings* w = *open ? ImGui::FindWindowSettingsByID(ImHashStr((std::string("###") + key).c_str())) : nullptr;
        if (w && w->DockId == centre->ID) return false;
    }
    return true;
}

void App::init() {
    startTime_ = lastAutosave_ = std::chrono::steady_clock::now();
    std::string err;
    if (!loadSettings(settings_, err)) toast(err, kYellow);
    // El navegador solo conserva lo que hay en la carpeta de la persona: en cualquier otra, los proyectos se pierden al salir.
    if (platform::kIsWeb && !settings_.projectsDir.empty()) {
        const std::string rel = relativeGeneric(pathFromUtf8(settings_.projectsDir), defaultDocumentsDirectory().parent_path());
        if (rel.empty() || rel.rfind("..", 0) == 0) settings_.projectsDir.clear();
    }
    if (settings_.projectsDir.empty()) settings_.projectsDir = pathToUtf8(defaultDocumentsDirectory() / "Proyectos");

    std::error_code ec;
    fs::path cfg = configDirectory();
    fs::create_directories(cfg / "workspaces", ec);
    rememberPanels();
    iniPath_ = pathToUtf8(cfg / "layout.ini");
    ImGui::GetIO().IniFilename = iniPath_.c_str();
    resetLayout_ = !fs::exists(pathFromUtf8(iniPath_), ec);

    if (platform::webTouch()) {
        phone::state().touch = true;
        export_.format = 5;  // desde el móvil se manda a alguien: en MP3 pesa siete veces menos
        settings_.inputEnabled = false;  // el microfono se abre al ir a grabar: antes, solo quita calidad a lo que se oye
    }
    platform::webMicCleanup(settings_.cleanMic);
    rebuildFonts();
    fontRebuild_ = false;
    fx::install();
    phone::install();
    systemReducedMotion_ = fx::systemReducedMotion();

    // Al cerrar bien no queda nada: si hay una copia o una toma a medias, la vez anterior no se cerro bien.
    desk_.open(cfg);
    recovery_ = recovery::find(desk_.pending());
    lostTake_ = recovery::findTake(desk_.pending());
    if (lostTake_.away && lostTake_.lanes.empty() && !recovery_.ok)
        offer("La última vez se cerró mientras grababas en «" + lostTake_.song + "», y la grabación está en un disco que ahora no está conectado. Conéctalo y vuelve a abrir el programa para recuperarla.",
              {{"Olvidarla", [this] { recovery::clearTake(desk_.pending()); }}}, kYellow, 60);
    jobs_.onFailure = [this](const std::string& label, const std::string& why) {
        editGroup_ = 0;
        keepSpareMemory();
        republish();
        const std::string text = "«" + label + "» se ha quedado sin terminar. " + why;
        if (retry_) offer(text, {{"Volver a intentarlo", std::exchange(retry_, nullptr)}}, kRed, 20);
        else toast(text, kRed, 12);
    };

    browseDir_ = settings_.lastBrowseDir;
    if (browseDir_.empty() || !fs::is_directory(pathFromUtf8(browseDir_), ec)) {
        auto roots = suggestedRoots();
        browseDir_ = roots.empty() ? std::string() : roots.front().path;
    }
    browseTo(browseDir_);

    if (!engine_.initContext(err)) toast(err, kRed, 8);
    startAudio();
    registerCommands();
    if (platform::kIsWeb) beatui::loadDraft(*this);
    showFirstRun_ = !settings_.firstRunDone && !platform::webTouch();  // en el movil no hay nada que elegir ahi, y lo de la privacidad esta en el inicio
}

void App::beforeNewFrame() {
    if (!pendingIni_.empty()) {
        const std::string name = lastWorkspace_;  // el archivo trae el nombre del espacio desde el que se guardó
        layoutChecked_ = panelsKnown_ = false;
        ImGui::LoadIniSettingsFromMemory(pendingIni_.c_str(), pendingIni_.size());
        lastWorkspace_ = name;
        pendingIni_.clear();
    }
}

// Las medidas del tema: en el navegador, con un poco de holgura al pulsar; con el dedo, las suyas.
void App::restyle() {
    applyStyle(uiScale());
    if (platform::kIsWeb) ImGui::GetStyle().TouchExtraPadding = ImVec2(3 * uiScale(), 3 * uiScale());
    phone::style(uiScale());
    styleRebuild_ = false;
}

void App::rebuildFonts() {
    // Pantallas de alta densidad (movil, web): las letras se rasterizan a la
    // densidad real y se dibujan a escala logica, para que se vean nitidas.
    loadFonts(assetsDir_, uiScale() * fontRasterScale_);
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    fx::addSprites(atlas);  // la campana de luz viaja en la textura de las letras
    atlas->Build();
    fx::bakeSprites(atlas);
    ImGui::GetIO().FontGlobalScale = 1.0f / fontRasterScale_;
    settings_.theme = setPalette(settings_.theme, settings_.accent, settings_.contrast);
    restyle();
    fontRebuild_ = false;
}

void App::shutdown() {
    voiceTrainShutdown();  // pausa el entrenamiento (guarda) antes de cerrar
    voiceAutoShutdown();
    if (sg_) songui::cancel(*this), songui::saveDraft(*this);  // el cantante puede llevar medio minuto callado: no se le espera
    do {  // al acabar uno puede empezar otro: el de mezclar lo que se acababa de cantar, por ejemplo
        jobs_.cancelAll();
        jobs_.waitAll();
    } while (jobs_.busy());
    engine_.setPreview(nullptr);
    engine_.stopDevice();
    std::string err;
    if (!phone::on()) ImGui::SaveIniSettingsToDisk(iniPath_.c_str());
    saveSettings(settings_, err);
    platform::persistStorage();
    recovery::clear(desk_.dir(), !takeLeft_.lanes.empty());  // cierre limpio: la copia automatica ya no hace falta
}

// La cancion recuperada ya esta guardada, o copiada otra vez: lo que se aparto sobra.
void App::pendingSafe() {
    if (!fromPending_) return;
    fromPending_ = false;
    recovery::clear(desk_.pending(), takeAway_);
}

// ---------------------------------------------------------------------------
// Fallos inesperados
// ---------------------------------------------------------------------------

void App::closeWindows() {
    for (auto& [key, open] : panels())
        if (std::strcmp(key, "playlist") != 0) *open = false;
    for (bool* open : {&showLinks_, &showBeat_, &showMusicAi_, &showSong_, &showPrompter_, &showFxEditor_, &showMaster_, &showVocal_, &showProducer_, &showCompose_,
                       &showSmartEdit_, &showAppearance_, &showAudioSettings_, &showExport_, &showNewProject_, &showCommandPalette_, &showAbout_,
                       &showFirstRun_, &showSaveWorkspace_, &showPathPrompt_, &showProjectList_})
        *open = false;
    importui::reset();
    if (!ImGui::GetCurrentContext()->OpenPopupStack.empty()) ImGui::ClosePopupToLevel(0, false);
}

// El nombre con el que ImGui conoce cada una (lo que va detrás de ###).
static ImGuiID windowId(const App& a, const bool* open) {
    const std::pair<const bool*, const char*> all[] = {
        {&a.showPlaylist_, "###playlist"},    {&a.showBrowser_, "###browser"},   {&a.showInspector_, "###inspector"}, {&a.showMixer_, "###mixer"},         {&a.showVoiceLab_, "###voicelab"},
        {&a.showHistory_, "###history"},      {&a.showMonitor_, "###monitor"},   {&a.showTune_, "###tune"},           {&a.showPianoRoll_, "###pianoroll"}, {&a.showRestore_, "###restore"},
        {&a.showLyrics_, "###lyrics"},        {&a.showStems_, "###stems"},       {&a.showFxEditor_, "###fxeditor"},   {&a.showLinks_, "###enlaces"},       {&a.showMaster_, "###mastering"},
        {&a.showVocal_, "###vocal"},          {&a.showProducer_, "###producer"}, {&a.showCompose_, "###compose"},     {&a.showSmartEdit_, "###smartedit"}, {&a.showPrompter_, "###prompter"},
        {&a.showSong_, "Canción desde la letra"}, {&a.showBeat_, "Crear una instrumental"}, {&a.showMusicAi_, "IA de música"}, {&a.showAppearance_, "###appearance"}};
    for (const auto& [flag, name] : all)
        if (flag == open) return ImHashStr(name);
    return 0;
}

// Una acoplada se ve si su pestaña es la que está delante; una suelta, si no hay otra que la tape casi entera.
static bool inSight(ImGuiID id) {
    const ImGuiWindow* const w = ImGui::FindWindowByID(id);
    if (!w || !w->WasActive) return false;
    if (w->DockIsActive) return w->DockTabIsVisible;
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    for (int i = g.Windows.Size - 1; i >= 0 && g.Windows[i] != w; --i) {
        const ImGuiWindow* const o = g.Windows[i];
        if (!o->WasActive || o->Hidden || o->RootWindow != o || (o->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_NoInputs))) continue;
        ImRect over = o->Rect();
        over.ClipWithFull(w->Rect());
        if (over.GetArea() > 0.8f * w->Rect().GetArea()) return false;
    }
    return true;
}

void App::openWindow(bool* open) {
    *open = true;
    if (phone::on()) return phoneShow(open);
    front_ = open;
    frontFor_ = 2;  // recién abierta, hasta el fotograma siguiente no tiene su pestaña
}

void App::toggleWindow(bool* open) {
    if (*open && inSight(windowId(*this, open))) *open = false;
    else openWindow(open);
}

void App::showFront() {
    if (!front_ || --frontFor_ < 0 || !*front_) return void(front_ = nullptr);
    animating_ = true;
    ImGuiWindow* const w = ImGui::FindWindowByID(windowId(*this, front_));
    const ImGuiWindow* const now = ImGui::GetCurrentContext()->NavWindow;
    if (!w || !w->Active || (now && now->RootWindow == w->RootWindow && (!w->DockIsActive || w->DockTabIsVisible))) return;   // ya lo tiene: pedirlo otra vez se lo quita al cuadro que acaba de coger el teclado
    // Con una ventana suelta delante, la acoplada enseña su pestaña detrás, pero quien escribe sigue en la suelta.
    if (ui::toolHasKeys() && w->DockIsActive && w->DockNode && w->DockNode->TabBar) return void(w->DockNode->TabBar->NextSelectedTabId = w->TabId);
    ImGui::FocusWindow(w);
}

bool App::frameFailed(const std::string& why) {
    keepSpareMemory();
    // Lo que se quedo a medias: el paso de deshacer abierto y el sonido, que sigue con lo que hay en la cancion.
    editGroup_ = 0;
    submenuInline_.clear();
    attempt([this] { republish(); });
    // Con fotogramas buenos de por medio no es lo mismo fallando sin parar: es un boton que falla cada vez que se pulsa.
    if (goodFrames_ >= 3) failLevel_ = failures_ = 0;
    goodFrames_ = 0;
    animating_ = true;
    if (++failures_ >= 3) {
        failures_ = 0;
        if (++failLevel_ > 1) return false;
        closeWindows();
    }
    dropToasts("fallo");
    const std::string text = failLevel_ ? "Algo falla una y otra vez. " + why + " He cerrado las ventanas para que puedas seguir: guarda ahora."
                                        : "Algo ha fallado y se ha quedado a medias. " + why + " Lo demás sigue; guarda, por si acaso.";
    if (hasProject_ && dirty_) offer(text, {{"Guardar", [this] { saveProject(); }}}, kRed, 25);
    else toast(text, kRed, 12);
    toasts_.back().tag = "fallo";
    return true;
}

void App::drawLateToasts() {
    if (!toastsDrawn_) drawToasts();
}

void App::takeTyped() {
    if (typing()) std::exchange(typing_, {})();
    typing_ = {};
}

void App::settle() {
    if (rec_.active) {
        stopTransport();
        finishRecording();
    }
    takeTyped();
}

bool App::requestQuit() {
    settle();
    if ((export_.running || export_.waiting || zipping_ || songui::busy(*sg_) || beatui::ai::busy(*this)) && !exportQuit_) {
        askExportQuit_ = true;
        return false;
    }
    if (!dirty_ || !hasProject_) {
        quitConfirmed_ = true;
        return true;
    }
    leaveThen_ = {};
    quitRequested_ = true;
    return false;
}

void App::postNotice(const std::string& text) {
    std::lock_guard<std::mutex> lk(noticeM_);
    pendingNotices_.push_back(text);
}

void App::offer(const std::string& text, std::vector<std::pair<std::string, std::function<void()>>> actions, unsigned color, double seconds) {
    toast(text, color, seconds);
    toasts_.back().actions = std::move(actions);
}

void App::dropToasts(const std::string& tag) {
    std::erase_if(toasts_, [&](const Toast& t) { return t.tag == tag; });
}

void App::toast(const std::string& text, unsigned color, double seconds) {
    const std::string clean = ui::noKeys(text);
    std::erase_if(toasts_, [&](const Toast& t) { return t.text == clean; });  // el mismo aviso, una vez
    toasts_.push_back({clean, color, ImGui::GetTime() + seconds});
    while (toasts_.size() > 5) {  // antes los que solo informan que los que esperan una respuesta
        const auto plain = std::find_if(toasts_.begin(), toasts_.end(), [](const Toast& t) { return t.actions.empty() && t.tag.empty(); });
        toasts_.erase(plain != toasts_.end() && std::next(plain) != toasts_.end() ? plain : toasts_.begin());
    }
    statusLine_ = text;
}

// ---------------------------------------------------------------------------
// Audio
// ---------------------------------------------------------------------------

// Lo que se puede pedir. El navegador no baja de 256.
const std::vector<int>& App::bufferSizes() {
    static const std::vector<int> all = platform::kIsWeb ? std::vector<int>{256, 512, 1024, 2048, 4096} : std::vector<int>{32, 64, 128, 256, 512, 1024, 2048, 4096};
    return all;
}

void App::startAudio() {
    AudioDeviceConfig cfg;
    cfg.outputName = settings_.outputDevice;
    cfg.sampleRate = hasProject_ ? project_.sampleRate : settings_.sampleRate;
    cfg.bufferFrames = settings_.bufferFrames;
    cfg.inputEnabled = settings_.inputEnabled;
    cfg.inputName = settings_.inputDevice;
    std::string err;
    if (!engine_.start(cfg, err)) {
        toast("Audio: " + err, kRed, 10);
        return;
    }
    auto st = engine_.stats();
    if (st.nullBackend)
        toast("No hay dispositivo de salida: el motor funciona en modo silencioso (sin hardware).", kYellow, 10);
    else if (!settings_.outputDevice.empty() && st.deviceName != settings_.outputDevice)
        toast("El dispositivo elegido no está disponible; se usa: " + st.deviceName, kYellow, 10);
    if (settings_.inputEnabled && !st.inputRunning)
        toast("Entrada de audio: " + (st.inputError.empty() ? std::string("no disponible") : st.inputError), kYellow, 10);
    if (hasProject_) republish();
}

void App::applyAudioSettings() {
    const bool recording = rec_.active;
    if (recording) {  // reiniciar el dispositivo corta la toma: se cierra bien antes
        engine_.pause();
        finishRecording();
    }
    if (lat_.running) {
        engine_.startLatencyTest(nullptr, 0);
        lat_.running = false;
    }
    const bool wasPlaying = !recording && engine_.isPlaying();  // si se grababa, que siguiera sonando haria creer que se sigue grabando
    const int64_t pos = engine_.position();
    engine_.pause();
    startAudio();
    engine_.seek(pos);
    if (wasPlaying) engine_.play();
    std::string err;
    saveSettings(settings_, err);
    platform::persistStorage();
}

// ---------------------------------------------------------------------------
// Edicion y grafo
// ---------------------------------------------------------------------------

void App::republish() {
    if (platform::kIsWeb && phone::touch() && !memoryTold_) {
        // Con la canción abierta, cada audio ocupa su archivo y su sonido ya abierto. A partir de aquí un teléfono puede cerrar la página.
        uint64_t bytes = 0;
        for (const auto& [id, m] : pool_.items())
            if (m->buffer) bytes += uint64_t(m->buffer->frames) * uint64_t(m->buffer->numChannels()) * sizeof(float);
        if (bytes > 350'000'000) {
            memoryTold_ = true;
            offer("Esta canción ya lleva mucho audio para un teléfono. Si la página se cierra sola no pierdes lo guardado, pero conviene seguirla en un ordenador: «Más», «Sacar el proyecto entero».", {}, kYellow, 20);
        }
    }
    engine_.publish(buildRenderGraph(project_, pool_, slots_, &fxReg_, &instReg_));
    // Grabando, el bucle es el que habia al empezar: la toma se reparte con el. Al acabar se vuelve a pasar por aqui.
    if (!rec_.active) engine_.setLoop(project_.loopEnabled, project_.loopStart, project_.loopEnd);
}

void App::beginEdit(const std::string& label) { pushEdit(project_, label); }

// Un plan de SURGE PRODUCER es un solo paso de deshacer. Lo que haga la persona mientras tanto lleva el suyo, y lo que siga del plan, otro.
void App::pushEdit(const Project& before, const std::string& label) {
    auto& P = producer_;
    if (editGroup_ == 1 && P.grouped) {
        if (!P.stepping && !P.landing) {
            history_.push(before, label);
            P.undoBefore = history_.undoCount();
        } else if (history_.topId() != P.own) {
            history_.push(before, P.label);
            P.own = history_.topId();
        }
        return;
    }
    if (editGroup_ != 0) return;
    history_.push(before, label);
    if (P.running && !P.grouped && !P.stepping && !P.landing) P.undoBefore = history_.undoCount();   // esto lo ha hecho la persona: el «Deshacer» del asistente no se lo lleva
}

void App::endEdit() {
    dirty_ = true;
    lastEdit_ = std::chrono::steady_clock::now();
    dropToasts("deshacer");
    republish();
}

void App::endEdit(const Project& before, const std::string& label) {
    pushEdit(before, label);
    endEdit();
}

static void validateSelection(App& a) {
    if (!a.selectedClip_.empty() && !a.project_.findClip(a.selectedClip_)) a.selectedClip_.clear();
    a.multiSel_.erase(std::remove_if(a.multiSel_.begin(), a.multiSel_.end(),
                                     [&](const std::string& id) { return !a.project_.findClip(id); }),
                      a.multiSel_.end());
    if (!a.selectedTrack_.empty() && !a.project_.findTrack(a.selectedTrack_)) a.selectedTrack_.clear();
}

std::string App::undo() {
    producerBreak();
    std::string label;
    if (!history_.undo(project_, &label)) return {};
    validateSelection(*this);
    endEdit();
    producerHeardNow();
    toast("Deshecho: " + label, kText2, 2);
    return label;
}

void App::redo() {
    std::string label;
    if (history_.redo(project_, &label)) {
        validateSelection(*this);
        endEdit();
        producerHeardNow();
        toast("Rehecho: " + label, kText2, 2);
    }
}

std::string App::addTrack(TrackRole role, const std::string& name) {
    beginEdit("Crear pista");
    std::string n = name.empty() ? std::string(trackRoleName(role)) + " " + std::to_string(project_.tracks.size() + 1)
                                 : name;
    std::string id = edit::addTrack(project_, n, role).id;
    selectedTrack_ = revealTrack_ = id;
    selectedClip_.clear();
    endEdit();
    return id;
}

// ---- Seleccion de clips ----
std::vector<std::string> App::selectedClipIds() const {
    std::vector<std::string> out;
    if (selectedClip_.empty() || !project_.findClip(selectedClip_)) return out;
    if (std::find(multiSel_.begin(), multiSel_.end(), selectedClip_) == multiSel_.end()) return {selectedClip_};
    for (auto& id : multiSel_)
        if (project_.findClip(id) && std::find(out.begin(), out.end(), id) == out.end()) out.push_back(id);
    return out;
}

bool App::isClipSelected(const std::string& id) const {
    if (id.empty()) return false;
    if (id == selectedClip_) return true;
    if (std::find(multiSel_.begin(), multiSel_.end(), selectedClip_) == multiSel_.end()) return false;
    return std::find(multiSel_.begin(), multiSel_.end(), id) != multiSel_.end();
}

void App::setClipSelection(const std::vector<std::string>& ids) {
    multiSel_ = ids;
    selectedClip_ = ids.empty() ? std::string() : ids.front();
    if (!ids.empty()) {
        int ti = edit::trackIndexOfClip(project_, ids.front());
        if (ti >= 0) selectedTrack_ = project_.tracks[size_t(ti)].id;
    }
}

void App::selectClip(const std::string& id, bool additive) {
    if (!additive) {
        setClipSelection({id});
        return;
    }
    auto ids = selectedClipIds();
    auto it = std::find(ids.begin(), ids.end(), id);
    if (it != ids.end()) {
        ids.erase(it);  // ya estaba: se quita
        setClipSelection(ids);
    } else {
        ids.push_back(id);
        multiSel_ = ids;
        selectedClip_ = id;
        int ti = edit::trackIndexOfClip(project_, id);
        if (ti >= 0) selectedTrack_ = project_.tracks[size_t(ti)].id;
    }
}

void App::selectAllClips() {
    std::vector<std::string> ids;
    for (auto& tr : project_.tracks)
        for (auto& c : tr.clips) ids.push_back(c.id);
    setClipSelection(ids);
    if (!ids.empty()) toast(std::to_string(ids.size()) + " clips seleccionados", kText2, 2);
}

void App::clearClipSelection() {
    selectedClip_.clear();
    multiSel_.clear();
}

void App::copySelection(bool cut) {
    auto ids = selectedClipIds();
    if (ids.empty()) {
        toast("Selecciona uno o varios clips para " + std::string(cut ? "cortar" : "copiar"), kText2);
        return;
    }
    clipboard_ = edit::copyClips(project_, ids);
    clipMedia_.clear();
    clipRate_ = project_.sampleRate;
    {
        Project only;
        Track& t = only.tracks.emplace_back();
        for (const auto& i : clipboard_.items) t.clips.push_back(i.clip);
        for (const std::string& id : mediaInUse(only))
            if (const auto m = pool_.get(id)) clipMedia_.push_back(m);
    }
    if (cut) {
        beginEdit(ids.size() > 1 ? "Cortar clips" : "Cortar clip");
        for (auto& id : ids) edit::removeClip(project_, id);
        clearClipSelection();
        endEdit();
    }
    toast(std::to_string(clipboard_.items.size()) + (clipboard_.items.size() == 1 ? " clip " : " clips ") +
              (cut ? "cortado" : "copiado") + (clipboard_.items.size() == 1 ? "" : "s") + (phone::on() ? ". Pon el cursor donde quieras y pégalo." : ": se pega en el cursor (Ctrl+V o menú Edición de clips)"),
          phone::on() ? kGreen : kText2, 3);
}

bool App::beginSubmenu(const char* label, bool enabled) {
    const bool inlineMode = narrowScreen() || phone::touch() || ImGui::GetIO().MouseSource == ImGuiMouseSource_TouchScreen;
    if (!inlineMode) {
        if (!ImGui::BeginMenu(label, enabled)) return false;
        submenuInline_.push_back(false);
        return true;
    }
    ImGui::BeginDisabled(!enabled);
    bool open = ImGui::TreeNodeEx(label, ImGuiTreeNodeFlags_SpanAvailWidth);
    ImGui::EndDisabled();
    if (open && !enabled) {
        ImGui::TreePop();
        open = false;
    }
    if (open) submenuInline_.push_back(true);
    return open;
}

void App::endSubmenu() {
    if (submenuInline_.empty()) return;
    if (submenuInline_.back())
        ImGui::TreePop();
    else
        ImGui::EndMenu();
    submenuInline_.pop_back();
}

void App::pasteClipboard() {
    if (clipboard_.empty()) {
        toast("No hay clips copiados", kText2);
        return;
    }
    // Copiados en otra cancion: sus audios vienen con ellos.
    std::vector<std::shared_ptr<MediaItem>> fresh;
    for (const auto& m : clipMedia_)
        if (!pool_.get(m->id)) fresh.push_back(m);
    const bool audio = std::any_of(clipboard_.items.begin(), clipboard_.items.end(), [](const edit::ClipClipboard::Item& i) { return !i.clip.midi; });
    if ((audio || !fresh.empty()) && clipRate_ != project_.sampleRate) {
        toast("Esos clips son de una canción a " + std::to_string(clipRate_) + " Hz y esta va a " + std::to_string(project_.sampleRate) + ": importa su audio en vez de pegarlos.", kYellow, 9);
        return;
    }
    for (const auto& m : fresh) pool_.add(std::make_shared<MediaItem>(*m));
    int ti = 0;
    for (size_t i = 0; i < project_.tracks.size(); ++i)
        if (project_.tracks[i].id == selectedTrack_) ti = int(i);
    beginEdit(clipboard_.items.size() > 1 ? "Pegar clips" : "Pegar clip");
    auto ids = edit::pasteClips(project_, edit::notesAtRate(clipboard_, clipRate_, project_.sampleRate), ti, engine_.position());
    setClipSelection(ids);
    endEdit();
}

void App::nudgeSelection(int direction, bool bigStep) {
    auto ids = selectedClipIds();
    if (ids.empty() || direction == 0) return;
    int64_t step = bigStep ? int64_t(std::llround(project_.samplesPerBar())) : snapStep();
    if (step <= 0) step = std::max<int64_t>(1, project_.sampleRate / 100);  // sin ajuste: 10 ms
    Project before = project_;
    if (edit::moveClips(project_, ids, step * direction, 0)) {
        history_.push(before, "Empujar clips");
        endEdit();
    }
}

void App::deleteSelection() {
    if (auto ids = selectedClipIds(); !ids.empty()) {
        beginEdit(ids.size() > 1 ? "Eliminar clips" : "Eliminar clip");
        for (auto& id : ids) edit::removeClip(project_, id);
        clearClipSelection();
        endEdit();
    } else if (!selectedTrack_.empty()) {
        beginEdit("Eliminar pista");
        edit::removeTrack(project_, selectedTrack_);
        selectedTrack_.clear();
        endEdit();
        toast("Pista eliminada (Ctrl+Z para recuperarla)", kText2);
    }
}

void App::splitAtPlayhead() {
    const int64_t pos = engine_.position();
    std::vector<std::string> targets;
    for (auto& id : selectedClipIds())
        if (const Clip* c = project_.findClip(id); c && pos > c->start && pos < c->end()) targets.push_back(c->id);
    if (targets.empty() && !selectedTrack_.empty()) {
        if (const Track* t = project_.findTrack(selectedTrack_))
            for (auto& c : t->clips)
                if (pos > c.start && pos < c.end()) targets.push_back(c.id);
    }
    if (targets.empty()) {
        toast(phone::touch() ? "Toca otra vez el clip, justo donde quieras cortarlo, y pulsa «Dividir»." : "Coloca el cursor sobre un clip seleccionado para dividirlo", kText2);
        return;
    }
    // Tomas: se dividen todas las alternativas a la vez, para poder elegir una toma en cada parte.
    for (size_t i = 0, n = targets.size(); i < n; ++i)
        for (auto& alt : edit::takeAlternatives(project_, targets[i]))
            if (const Clip* c = project_.findClip(alt); c && pos > c->start && pos < c->end() &&
                                                         std::find(targets.begin(), targets.end(), alt) == targets.end())
                targets.push_back(alt);
    beginEdit(targets.size() > 1 ? "Dividir clips" : "Dividir clip");
    std::vector<std::string> rights, audible;
    for (auto& id : targets) {
        std::string right = edit::splitClip(project_, id, pos);
        if (right.empty()) continue;
        rights.push_back(right);
        if (const Clip* c = project_.findClip(right); c && !c->muted) audible.push_back(right);
    }
    setClipSelection(audible.empty() ? rights : audible);
    endEdit();
}

void App::duplicateSelection() {
    if (!selectedClipIds().empty()) {
        clips::repeat(*this, 1);  // la copia cae a tempo
    } else if (!selectedTrack_.empty()) {
        beginEdit("Duplicar pista");
        std::string id = edit::duplicateTrack(project_, selectedTrack_);
        if (!id.empty()) selectedTrack_ = id;
        endEdit();
    }
}

double App::snapGrid() const {
    const double beat = project_.samplesPerBeat() * (4.0 / std::max(1, project_.timeSigDen));
    switch (snap_) {
        case SnapMode::Bar: return project_.samplesPerBar();
        case SnapMode::Beat: return beat;
        case SnapMode::Eighth: return beat / 2;
        case SnapMode::Sixteenth: return beat / 4;
        case SnapMode::ThirtySecond: return beat / 8;
        case SnapMode::EighthTriplet: return beat / 3;
        case SnapMode::Second: return project_.sampleRate;
        case SnapMode::TenMs: return project_.sampleRate / 100.0;
        default: return 0;
    }
}

int64_t App::snapStep() const { return std::max<int64_t>(1, std::llround(snapGrid())); }

int64_t App::snapPosition(int64_t pos, bool altOff) const {
    const double grid = snapGrid();
    if (grid <= 1 || (altOff && ImGui::GetIO().KeyAlt)) return std::max<int64_t>(0, pos);
    return std::max<int64_t>(0, std::llround(std::round(double(pos) / grid) * grid));
}

void App::setTempo(double bpm, int mode) {
    if (mode < 0) mode = settings_.tempoMode;
    bpm = std::clamp(bpm, 20.0, 999.0);
    const double k = project_.bpm / bpm;  // cuanto se alarga la cancion
    if (std::fabs(k - 1) < 1e-9) return;
    if (rec_.active) {
        toast("Para la grabación antes de cambiar el tempo", kYellow, 4);
        return;
    }
    const auto last = owedStretch_.find(history_.topId());
    const double owed = k * (last == owedStretch_.end() ? 1 : last->second);
    const edit::Paces pace = mode == 1 ? clips::paces(*this) : edit::Paces{};  // con el tempo de antes, que es con el que iban
    if (mode == 1 && clips::correctsTempo(*this, bpm, pace)) {
        // «Iba a 70» y es 140: lo que estaba mal era la cuadrícula. Nada se mueve ni se estira, salvo que se pida.
        const double was = project_.bpm;
        std::vector<int64_t> starts;   // donde empezaba cada clip, por si lo que se queria era otra velocidad
        for (const Track& t : project_.tracks)
            for (const Clip& c : t.clips) starts.push_back(c.start);
        beginEdit("Tempo");
        project_.bpm = bpm;
        clips::alignAlone(*this);
        endEdit();
        char to[32];
        std::snprintf(to, sizeof to, "%.10g", std::round(bpm * 100) / 100);
        std::replace(to, to + std::strlen(to), '.', ',');
        offer("La canción va ahora a " + std::string(to) + " BPM. El audio suena igual que antes: solo he corregido la cuadrícula.", {{"Que el audio vaya a " + std::string(to), [this, was, bpm, k, starts, step = history_.topId()] {
            if (history_.topId() != step || std::fabs(project_.bpm - bpm) > 1e-9) return;   // en el mismo paso: deshacer lo devuelve todo
            project_.bpm = was;
            size_t i = 0;
            for (Track& t : project_.tracks)
                for (Clip& c : t.clips)
                    if (i < starts.size()) c.start = starts[i++];
            edit::scaleTempo(project_, bpm);
            clips::scaleAudio(*this, k);
            endEdit();
            seek(std::llround(double(engine_.position()) * k));
        }}}, kYellow, 25);
        toasts_.back().tag = "deshacer";
        return;
    }
    beginEdit("Tempo");
    if (mode == 0) {
        project_.bpm = bpm;
    } else {
        edit::scaleTempo(project_, bpm);
        if (mode == 2) clips::scaleAudio(*this, k);
        else clips::scaleAudio(*this, k, pace.follow);
    }
    endEdit();
    if (mode != 0) seek(std::llround(double(engine_.position()) * k));  // el cursor sigue en su compas
    if (pace.unknown.empty()) return;
    const uint64_t step = history_.topId();
    owedStretch_[step] = owed;
    const Clip* const c = project_.findClip(pace.unknown[0]);
    offer(pace.unknown.size() == 1 ? "«" + c->name + "» dura lo mismo que antes: no sé si iba al tempo de la canción."
                                   : std::to_string(pace.unknown.size()) + " audios duran lo mismo que antes: no sé si iban al tempo de la canción.",
          {{pace.unknown.size() == 1 ? "Estirar el audio" : "Estirar los audios", [this, step, owed, ids = pace.unknown] {
              if (!owedStretch_.erase(step)) return;
              if (history_.topId() != step) beginEdit("Estirar los audios");  // si no, en el mismo paso que el tempo: deshacer lo devuelve todo
              clips::scaleAudio(*this, owed, ids);
              endEdit();
          }}}, kYellow, 25);
    toasts_.back().tag = "deshacer";  // se quita solo en cuanto se haga otra cosa
}

std::string App::formatBarsBeats(int64_t pos) const {
    const double bar = project_.samplesPerBar();
    const double beat = project_.samplesPerBeat() * (4.0 / std::max(1, project_.timeSigDen));
    if (bar <= 0 || beat <= 0) return "1.1.000";
    const double at = double(pos) + 0.5;  // las posiciones se redondean a una muestra: que un clip del compás 17 no diga 16.4.999
    int64_t b = int64_t(std::floor(at / bar));
    double rem = at - double(b) * bar;
    int64_t bt = int64_t(std::floor(rem / beat));
    double frac = (rem - double(bt) * beat) / beat;
    char buf[48];
    std::snprintf(buf, sizeof buf, "%lld.%lld.%03d", (long long)(b + 1), (long long)(bt + 1), int(frac * 1000) % 1000);
    return buf;
}

// ---------------------------------------------------------------------------
// Transporte
// ---------------------------------------------------------------------------

void App::play() {
    if (previewPath_.rfind("idea:", 0) == 0) stopPreview();  // una idea de instrumental que se estaba oyendo
    // En un telefono, con el microfono abierto se oye peor, y con auriculares Bluetooth, mucho peor. Para escuchar, se suelta.
    if (platform::kIsWeb && phone::touch() && (settings_.inputEnabled || micDropped_) && !settings_.monitorInput && !rec_.active && !lat_.running) {
        settings_.inputEnabled = micDropped_ = false;
        applyAudioSettings();
    }
    if (!engine_.playRequested()) {
        playStartPos_ = engine_.position();
        engine_.play();
    }
}

void App::pause() { engine_.pause(); }

void App::stopTransport() {
    if (engine_.playRequested()) {
        engine_.pause();
        engine_.seek(playStartPos_);
    } else {
        engine_.seek(0);
        playStartPos_ = 0;
        viewStart_ = 0;
    }
}

void App::togglePlay() {
    if (engine_.playRequested())
        stopTransport();
    else
        play();
}

bool App::holdForRecording() {
    if (!rec_.active) return false;
    dropToasts("grabando");
    toast("Para la grabación antes de mover el cursor o el bucle: si no, la toma no quedaría en su sitio.", kYellow, 4);
    toasts_.back().tag = "grabando";
    return true;
}

void App::seek(int64_t pos) {
    if (holdForRecording()) return;
    pos = std::max<int64_t>(0, pos);
    engine_.seek(pos);
    if (!engine_.playRequested()) playStartPos_ = pos;
}

void App::toggleLoop() {
    if (holdForRecording()) return;
    beginEdit("Bucle");
    if (project_.loopEnd <= project_.loopStart) {
        if (const Clip* c = project_.findClip(selectedClip_)) {
            project_.loopStart = c->start;
            project_.loopEnd = c->end();
        } else {
            const double bar = project_.samplesPerBar();
            int64_t s = int64_t(std::floor(double(engine_.position()) / bar) * bar);
            project_.loopStart = s;
            project_.loopEnd = s + int64_t(bar * 4);
        }
    }
    project_.loopEnabled = !project_.loopEnabled;
    endEdit();
}

// ---------------------------------------------------------------------------
// Proyectos
// ---------------------------------------------------------------------------

std::string App::projectDir() const {
    if (projectFile_.empty()) return {};
    return pathToUtf8(pathFromUtf8(projectFile_).parent_path());
}

static void resetSession(App& a) {
    a.producerLeave();
    if (a.rec_.active) {  // la toma queda en disco aunque no llegue al proyecto
        a.engine_.setRecording(false);
        std::string err;
        for (auto& l : a.rec_.lanes)
            if (l.file) l.file->close(err);
        a.toast("Grabación detenida al cerrar el proyecto; el archivo de la toma se conserva", kYellow, 8);
        a.rec_ = App::RecordState();
    }
    a.engine_.pause();
    a.engine_.seek(0);
    a.engine_.setPreview(nullptr);
    a.pool_.clear();
    a.history_.clear();
    a.slots_ = TrackSlots();
    a.fxReg_ = FxRegistry();  // el grafo vivo mantiene los procesadores mientras los use
    a.selectedFx_.clear();
    a.grHold_.clear();
    a.selectedClip_.clear();
    a.selectedTrack_.clear();
    a.viewStart_ = 0;
    a.spp_ = 400;
    a.scrollY_ = 0;
    a.playStartPos_ = 0;
    a.owedStretch_.clear();
    a.musicKey_.clear();
    a.trackMeters_.clear();
    a.shortMedia_.clear();
    a.dirty_ = false;
    a.tuneReset();
    a.restoreReset();
    a.stretch_.reset();
    importui::reset();
    a.aims_.clear();
    ++a.songNo_;
    a.export_.fileName[0] = 0;  // el de la cancion que se abra
    a.export_.results.clear();
    a.export_.range = 0;
    a.export_.waiting = false;
    a.typing_ = {};
    a.afterSave_ = a.afterSaveFailed_ = {};
    a.lyr_.buf = a.lyr_.bufFrom = a.lyr_.put = {};  // la letra a medio escribir era de la otra
    a.lyr_.editing = false;
    a.lyr_.markIdx = 0;
    a.masterMeter_ = MeterState();
    a.loud_ = App::LiveLoud();
    a.resetLoudness();
    a.micWait_ = 0;
    a.punchBack_.reset();
}

// Parado, el motor no vuelve a medir: lo de antes se borra aqui y, si suena, el lo hace tambien.
void App::resetLoudness() {
    Meters& m = engine_.meters();
    m.loudnessReset.store(true);
    for (std::atomic<float>* v : {&m.lufsMomentary, &m.lufsShortTerm, &m.lufsIntegrated, &m.truePeakMaxDb, &m.samplePeakMaxDb}) v->store(-200.0f);
}

void App::openVoiceLab(const char* tab) {
    if (!hasProject_) {
        newUntitledProject();
        pendingWorkspace_ = "Voice Lab";
    }
    showVoiceLab_ = vl_.front = true;
    if (std::exchange(showSong_, false))  // es grande y va por encima: lo taparia casi entero
        offer("Aquí está Voice Lab. Cuando acabes, la canción sigue donde estaba.", {{"Volver a la canción", [this] { openSong(); }}}, kVioletHi, 60);
    if (*tab) vl_.wantTab = tab;
    va_.manual = false;
}

void App::newUntitledProject() {
    resetSession(*this);
    project_ = Project();
    project_.id = newId();
    project_.createdAt = timestampIso();
    project_.sampleRate = settings_.sampleRate;
    projectFile_.clear();
    hasProject_ = true;
    playlistFirst_ = 6;
    if (engine_.config().sampleRate != project_.sampleRate || !engine_.isRunning()) startAudio();
    republish();
}

void App::newProject(const std::string& name, const std::string& parentDir, int sampleRate, double bpm, int tsNum,
                     int tsDen) {
    std::string err;
    fs::path file = createProjectFolder(pathFromUtf8(parentDir), name, err);
    if (file.empty()) {
        toast(err, kRed, 8);
        return;
    }
    resetSession(*this);
    project_ = Project();
    project_.id = newId();
    project_.name = name;
    project_.createdAt = timestampIso();
    project_.sampleRate = sampleRate;
    project_.bpm = bpm;
    project_.timeSigNum = tsNum;
    project_.timeSigDen = tsDen;
    projectFile_ = pathToUtf8(file);
    hasProject_ = true;
    playlistFirst_ = 6;
    if (engine_.config().sampleRate != sampleRate || !engine_.isRunning()) startAudio();
    republish();
    if (saveProjectFile(file, project_, pool_, err)) {
        settings_.addRecent(projectFile_);
        saveSettings(settings_, err);
        platform::persistStorage();
        toast(platform::kIsWeb ? std::string("Proyecto creado") : "Proyecto creado en " + pathToUtf8(file.parent_path()), kGreen, 5);
    } else {
        toast("No se pudo guardar: " + err, kRed, 8);
    }
}

void App::switchProject(const std::string& file, std::function<void()> cancelled) {
    if (readableProject(file)) leaveProject([this, file] { openProject(file); }, std::move(cancelled));
}

bool App::readableProject(const std::string& file) {
    Project p;
    std::vector<MediaRef> refs;
    std::string err;
    const fs::path path = pathFromUtf8(file);
    bool damaged = false;
    if (loadProjectFile(path, p, refs, err, &damaged)) return true;
    const std::string text = "No se ha podido abrir «" + pathToUtf8(path.stem()) + "». " + err + ".";
    // Solo se pone una copia en lugar del que esta roto: el de una version mas nueva, o el que ahora no se deja leer, esta bien.
    const fs::path copy = damaged ? lastGoodBackup(path) : fs::path();
    if (copy.empty()) {
        toast(text, kRed, 12);
        return false;
    }
    // El archivo danado no se borra: la copia se abre en su sitio, con sus mismos audios.
    offer(text + " Queda su copia de seguridad anterior: " + recovery::when(recovery::dateOf(copy)) + ".", {{"Abrir la copia", [this, path, copy] {
        // Se queda con su nombre y el danado se aparta con otra extension: con dos .surge juntos, la carpeta ya no se reconoce como un proyecto.
        const fs::path aside = uniquePath(pathFromUtf8(pathToUtf8(path) + ".danado"));
        std::error_code ec;
        fs::rename(path, aside, ec);
        if (!ec) {
            fs::copy_file(copy, path, ec);
            if (std::error_code back; ec) fs::rename(aside, path, back);
        }
        platform::persistStorage();
        if (ec) toast("No se ha podido abrir la copia: " + ec.message(), kRed, 10);
        else switchProject(pathToUtf8(path));
    }}}, kRed, 60);
    return false;
}

void App::loadMedia(const std::shared_ptr<MediaItem>& item, int64_t frames, int rateThen) {
    jobs_.submit("Cargando " + item->name, [this, item, frames, rateThen, rate = project_.sampleRate](Job& job) -> std::function<void()> {
        DecodeProgress prog;
        std::string e;
        MediaInfo info;
        auto buf = decodeMedia(pathFromUtf8(item->path), rate, e, &prog, &info);
        job.progress.store(0.9);
        std::shared_ptr<PeakCache> peaks = buf ? std::make_shared<PeakCache>(buf) : nullptr;
        // Duraba más: no cupo entero en el navegador, o el archivo se ha cortado. Dura lo mismo en la canción, con el final en silencio.
        const double cut = buf && !item->derived && rateThen > 0 && rateThen == info.sampleRate ? double(frames - info.frames) / rateThen : 0;
        return [this, item, buf, peaks, info, e, cut]() {
            item->missing = !buf;
            item->error = e;
            if (!buf) {
                toast("No se pudo cargar " + item->name + ": " + e, kRed, 8);
            } else {
                if (cut > 0.5) {
                    shortMedia_.push_back({item->name, cut});
                    const double most = std::max_element(shortMedia_.begin(), shortMedia_.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->second;
                    const std::string secs = most < 1.5 ? "un segundo" : std::to_string(int(most + 0.5)) + " segundos";
                    dropToasts("cortados");
                    offer((shortMedia_.size() == 1 ? "A «" + shortMedia_[0].first + "» le faltan " + secs + " del final" : "A " + std::to_string(shortMedia_.size()) + " audios de esta canción les falta un trozo del final (al que más, " + secs + ")") +
                              ": ahí hay silencio. " + (platform::kIsWeb ? "Cuando se grabó no quedaba sitio en este navegador." : "El archivo está cortado en el disco."), {}, kYellow, 60);
                    toasts_.back().tag = "cortados";
                }
                item->buffer = buf;
                item->peaks = peaks;
                item->info = info;
                item->stamp = fileStamp(pathFromUtf8(item->path));
            }
            republish();
        };
    }, [item](const std::string& why) { item->missing = true, item->error = why; });
}

bool App::openProject(std::string file) {
    Project p;
    std::vector<MediaRef> refs;
    std::string err;
    if (!loadProjectFile(pathFromUtf8(file), p, refs, err)) {
        readableProject(file);  // lo explica y ofrece su copia
        return false;
    }
    resetSession(*this);
    project_ = std::move(p);
    projectFile_ = file;
    hasProject_ = true;
    playlistFirst_ = 6;
    // En el navegador, un .surge que acaba de llegar de fuera es una copia de paso: se guarda como un proyecto nuevo, y ella se quita. Solo lo que hay en la
    // carpeta de llegada: con la 1.0 se podian guardar canciones en otra carpeta, y borrar esas seria perderlas.
    const bool loose = platform::kIsWeb && file.rfind(platform::kArrivals, 0) == 0;
    if (loose) {
        projectFile_.clear();
        dirty_ = true;
        std::error_code ec;
        fs::remove(pathFromUtf8(file), ec);
    }
    fitPending_ = std::any_of(project_.tracks.begin(), project_.tracks.end(), [](const Track& t) { return !t.clips.empty(); });   // se abre viendo la cancion entera
    if (engine_.config().sampleRate != project_.sampleRate || !engine_.isRunning()) startAudio();
    if (!loose) settings_.addRecent(file);
    saveSettings(settings_, err);
    platform::persistStorage();

    // Versiones calculadas (afinadas, restauradas, estiradas): si faltan se vuelven a calcular desde el original.
    std::set<std::string> derived;
    for (const auto& t : project_.tracks)
        for (const auto& c : t.clips) {
            if (!c.tune.empty()) derived.insert(c.tune.tunedMediaId);
            if (!c.restore.empty()) derived.insert(c.restore.restoredMediaId);
            if (!c.stretch.empty()) derived.insert(c.stretch.stretchedMediaId);
        }

    // Decodificar medios en segundo plano.
    int missing = 0;
    for (auto& r : refs) {
        auto item = std::make_shared<MediaItem>();
        item->id = r.id;
        item->name = r.name;
        item->path = r.resolvedPath.empty() ? r.absolutePath : r.resolvedPath;
        item->derived = derived.count(r.id) > 0;
        if (r.resolvedPath.empty()) {
            item->missing = true;
            item->error = "Archivo no encontrado";
            pool_.add(item);
            if (!item->derived) ++missing;
            continue;
        }
        pool_.add(item);
        loadMedia(item, r.frames, r.sampleRate);
    }
    republish();
    if (missing) {
        offer((missing == 1 ? std::string("Falta un archivo de audio de esta canción.") : "Faltan " + std::to_string(missing) + " archivos de audio de esta canción.") +
                  (loose ? " Un .surge suelto no los lleva dentro: elígelos y vuelven a su sitio, o en el otro lado usa «Descargar el proyecto»."
                         : " Si los tienes, elígelos y vuelven a su sitio."),
              {{missing == 1 ? "Buscarlo..." : "Buscarlos...", [this] { requestImportDialog(); }}}, kYellow, 30);
        toasts_.back().tag = "faltan";
    } else toast("Proyecto abierto: " + project_.name, kGreen, 3);
    // La copia de emergencia que se descarga cuando el estudio se para trae tambien lo que se estaba grabando.
    if (const fs::path dir = pathFromUtf8(file).parent_path(); !loose && dir != desk_.dir() && dir != desk_.pending())
        if (const recovery::Take take = recovery::findTake(dir); !take.lanes.empty()) {
            recovery::clearTake(dir);
            rescueTake(take);
        }
    return true;
}

bool App::saveProject() {
    if (!hasProject_) return false;
    takeTyped();
    std::string err;
    if (projectFile_.empty()) return saveProjectAs(settings_.projectsDir, project_.name);
    fs::path file = pathFromUtf8(projectFile_);
    std::string why;
    const std::vector<std::string> homeless = bringMediaBack(pathToUtf8(file.parent_path()), why);
    if (settings_.copyMediaIntoProject) {
        int n = consolidateMedia(pool_, file.parent_path(), err);
        if (!err.empty()) toast(err, kYellow, 8);
        if (n > 0) toast(std::to_string(n) + " archivo(s) copiados a Audio/Originals", kText2, 4);
    }
    derivedFlushPending(pathToUtf8(file.parent_path()));
    syncPluginStates(*this);
    if (!saveProjectFile(file, project_, pool_, err)) {
        dirty_ = true;
        toast("ERROR al guardar: " + err + ". La versión anterior sigue intacta.", kRed, 12);
        return false;
    }
    if (!homeless.empty()) {  // decir «Guardado» seria mentira: ese audio se perderia al cerrar
        dirty_ = true;
        toast("La canción está guardada, pero le falta «" + homeless.front() + "»" + (homeless.size() > 1 ? " y " + std::to_string(homeless.size() - 1) + " más" : "") +
                  ", que solo está en la memoria. " + why + ". Haz sitio y guarda otra vez, o usa «Guardar como» en otra carpeta, antes de cerrar.", kRed, 30);
        return false;
    }
    dirty_ = false;
    dropToasts("fallo");
    // La copia automatica se queda vieja: el proyecto lo tiene todo, menos lo que se este grabando. Su nota sigue y se apunta otra vez.
    recovery::clear(desk_.dir(), rec_.active || !takeLeft_.lanes.empty());
    pendingSafe();
    rec_.noted = false;
    settings_.addRecent(projectFile_);
    saveSettings(settings_, err);  // la lista de recientes no debe depender de cerrar bien (web: no hay cierre)
    saveTicket_ = platform::persistStorage(true);  // en la web lo dice storageTick() cuando el navegador lo confirma
    if (!platform::kIsWeb) toast("Guardado", kGreen, 2);
    return true;
}

void App::storageTick() {
    const platform::Storage& st = platform::storage();
    if (st.done == storageSeen_) return;
    storageSeen_ = st.done;
    if (takeNoteTicket_ && st.done >= takeNoteTicket_) {
        takeNoteTicket_ = 0;
        if (st.code == 0 && !rec_.active && takeLeft_.lanes.empty()) {  // el audio ya esta a salvo: su nota sobra
            recovery::clearTake(desk_.dir());
            platform::persistStorage();
        }
    }
    const bool mine = saveTicket_ != 0 && st.done >= saveTicket_;
    std::function<void()> then, failed;
    if (mine) {
        saveTicket_ = 0;
        then = std::exchange(afterSave_, {});
        failed = std::exchange(afterSaveFailed_, {});
    }
    if (st.code == 0) {
        if (storageBad_) statusLine_ = "Ya está todo guardado en este navegador";
        storageBad_ = false;
        dropToasts("guardar");
        if (mine) toast("Guardado en este navegador", kGreen, 2), platform::webOfferInstall();
        if (then) isDirty() ? leaveProject(then, failed) : then();
        return;
    }
    if (failed) failed();
    if (mine) dirty_ = hasProject_;
    if (storageBad_ && !mine) return;  // ya esta dicho
    storageBad_ = true;
    dropToasts("guardar");
    std::vector<std::pair<std::string, std::function<void()>>> what;
    if (hasProject_) {
        what.push_back({"Descargar el proyecto", [this] { downloadProject(); }});
        what.push_back({"Volver a intentarlo", [this] { saveProject(); }});
    }
    if (st.code == 1) what.push_back({"Hacer sitio", [this] { showProjectList_ = true; }});
    offer(st.code == 1 ? "No queda sitio en este navegador. No se ha podido guardar " + st.what + "."
                       : "El navegador no ha podido guardar " + st.what + ".",
          std::move(what), kRed, 3600);
    toasts_.back().tag = "guardar";
}

bool App::saveProjectAs(const std::string& parentDir, const std::string& name) {
    std::string err;
    fs::path file = createProjectFolder(pathFromUtf8(parentDir), name, err);
    if (file.empty()) {
        toast(err, kRed, 8);
        return false;
    }
    // Si no se puede guardar ahi (un USB lleno), la cancion sigue siendo la que era, en su sitio y con su nombre.
    const std::string before = projectFile_, called = project_.name;
    struct Place {
        std::string path;
        bool pending;
        uint64_t stamp;
    };
    std::map<std::string, Place> places;
    for (const auto& [id, m] : pool_.items()) places[id] = {m->path, m->pendingWrite, m->stamp};
    projectFile_ = pathToUtf8(file);
    project_.name = name;
    const bool changed = dirty_, saved = saveProject();
    std::error_code ec;
    if (saved || fs::exists(file, ec)) {  // guardada esta; si le falta algo, ya se ha dicho
        history_.setName(name);
        return saved;
    }
    projectFile_ = before;
    project_.name = called;
    dirty_ = changed;
    for (const auto& [id, m] : pool_.items())
        if (const auto it = places.find(id); it != places.end()) m->path = it->second.path, m->pendingWrite = it->second.pending, m->stamp = it->second.stamp;
    fs::remove_all(file.parent_path(), ec);  // la acabamos de crear
    return false;
}

void App::leaveProject(std::function<void()> then, std::function<void()> cancelled) {
    settle();
    if (!hasProject_ || !dirty_) return then();
    leaveThen_ = std::move(then);
    leaveCancelled_ = std::move(cancelled);
    quitRequested_ = true;
}

void App::saveThen(std::function<void()> then, std::function<void()> failed) {
    if (!saveProject()) {
        if (failed) failed();
        return;
    }
    if (!saveTicket_) return then();
    afterSave_ = std::move(then);
    afterSaveFailed_ = std::move(failed);
}

void App::backupSoon() { lastAutosave_ = std::chrono::steady_clock::now() - std::chrono::hours(24); }

void App::closeProject() {
    recovery::clear(desk_.dir());
    resetSession(*this);
    project_ = Project();
    projectFile_.clear();
    hasProject_ = false;
    republish();
}

bool App::autosaveTick(bool force) {
    if (!isDirty()) return true;
    const auto now = std::chrono::steady_clock::now();
    // En un teléfono el sistema cierra la página sin avisar, aunque se esté mirando: la copia se hace a los pocos segundos de cada cambio.
    // Sonando se espera más, porque el sonido sale de este mismo hilo, y a medio escribir algo, también.
    using std::chrono::seconds;
    const bool soon = platform::kIsWeb && phone::touch() && lastEdit_ > lastAutosave_ && now - lastEdit_ > seconds(engine_.isPlaying() ? 20 : 4) && now - lastAutosave_ > seconds(12) && !ImGui::GetIO().WantTextInput;
    if (!force && (settings_.autosaveMinutes <= 0 || (!soon && now - lastAutosave_ < std::chrono::minutes(settings_.autosaveMinutes)))) return true;
    if (!typingDraft_) takeTyped();   // «Cambiar la letra entera» se cerraba sola a medio escribir, y rehacía la canción con lo que hubiera
    lastAutosave_ = now;
    const fs::path& dir = desk_.dir();
    std::string err;
    const bool ok = recovery::write(dir, serializeProject(project_, pool_, projectFile_.empty() ? dir : pathFromUtf8(projectDir())), projectFile_, project_.name, err);
    dropToasts("copia");
    if (ok) {
        pendingSafe();
        statusLine_ = "Copia automática hecha a las " + timestampIso().substr(11, 5);
    } else {
        toast("No se ha podido hacer la copia automática: " + err + ". Guarda la canción.", kYellow, 12);
        toasts_.back().tag = "copia";
    }
    platform::persistStorage();
    return ok;
}

// ---- El proyecto entero en un archivo ----

void App::downloadProject() {
    if (!hasProject_ || zipping_) return;
    takeTyped();
    const std::string name = sanitizeFileName(project_.name) + ".zip";
    fs::path zip;
    std::error_code ec;
    if (platform::kIsWeb) {
        fs::create_directories("/tmp/surge-exports", ec);
        zip = fs::path("/tmp/surge-exports") / pathFromUtf8(name);
    } else {
        const auto r = platform::saveFile("Guardar una copia del proyecto con sus audios", name, "Proyecto en ZIP", "zip");
        if (r.available && (!r.accepted || r.paths.empty())) return;
        fs::create_directories(pathFromUtf8(settings_.projectsDir), ec);
        zip = r.available ? pathFromUtf8(r.paths[0]) : uniquePath(pathFromUtf8(settings_.projectsDir) / pathFromUtf8(name));
    }
    syncPluginStates(*this);
    // El trabajo va aparte: se lleva una foto de la cancion y de la lista de audios.
    auto song = std::make_shared<Project>(project_);
    auto media = std::make_shared<MediaPool>();
    for (const auto& [id, m] : pool_.items()) media->add(std::make_shared<MediaItem>(*m));
    zipping_ = true;
    jobs_.submit("Preparando el ZIP de la canción", [this, song, media, zip](Job& job) -> std::function<void()> {
        auto r = std::make_shared<Packed>(packProject(*song, *media, zip, &job.cancel, &job.progress));
        return [this, r, zip] {
            zipping_ = false;
            if (!r->ok) {
                toast("No se ha podido hacer el ZIP: " + r->error, kRed, 10);
                return;
            }
            std::string text = (platform::kIsWeb ? "Proyecto descargado (" : "Copia guardada en " + pathToUtf8(zip) + " (") + formatBytes(r->bytes) + ").";
            if (platform::kIsWeb) text += phone::on() ? " Para abrirlo en otro sitio: «Más», «Mis canciones» y «Abrir un archivo»." : " Para abrirlo en otro sitio: menú, «Abrir proyecto...» y «Abrir un archivo...».";
            if (!r->missing.empty()) text += r->missing.size() == 1 ? " Falta dentro un audio que no se encuentra: " + r->missing[0] + "."
                                                                   : " Faltan dentro " + std::to_string(r->missing.size()) + " audios que no se encuentran.";
            if (platform::kIsWeb) platform::webDownloadFile(pathToUtf8(zip), pathToUtf8(zip.filename()));
            toast(text, r->missing.empty() ? kGreen : kYellow, 9);
        };
    }, [this](const std::string&) { zipping_ = false; });
}

void App::openProjectZip(const std::string& zip) {
    const std::string name = pathToUtf8(pathFromUtf8(zip).filename());
    const fs::path dir = pathFromUtf8(settings_.projectsDir);
    jobs_.submit("Abriendo " + name, [this, zip, name, dir](Job& job) -> std::function<void()> {
        auto err = std::make_shared<std::string>();
        std::vector<ZipEntry> entries;
        std::vector<std::string> songs;   // casi siempre una; varias si es la carpeta donde se guardan las canciones
        if (zipList(pathFromUtf8(zip), entries, *err))
            for (const ZipEntry* e : projectsInZip(entries)) songs.push_back(e->name);
        std::vector<fs::path> files;
        if (songs.empty() && err->empty()) *err = "Dentro no hay un proyecto de SURGE";
        for (size_t k = 0; k < songs.size() && !job.cancel; ++k) {
            std::string why;
            if (const fs::path f = unpackProject(pathFromUtf8(zip), dir, why, &job.cancel, songs.size() == 1 ? &job.progress : nullptr, songs[k]); !f.empty()) files.push_back(f);
            else if (err->empty()) *err = why;
            job.progress.store(double(k + 1) / double(songs.size()));
        }
        std::error_code ec;
        if (platform::kIsWeb) fs::remove(pathFromUtf8(zip), ec);  // es una copia nuestra
        return [this, files, name, err, count = songs.size(), cancelled = job.cancel.load()] {
            if (!files.empty()) switchProject(pathToUtf8(files[0]), [files] {  // no la quiere: lo que se acaba de descomprimir, fuera
                std::error_code e;
                for (const fs::path& f : files) fs::remove_all(f.parent_path(), e);
                platform::persistStorage();
            });
            const std::string where = platform::kIsWeb ? "«Mis canciones»" : "«Mis proyectos»";
            if (files.empty() && !cancelled) toast("No se ha podido abrir " + name + ". " + *err + ".", kRed, 10);
            else if (files.size() > 1) toast("En el ZIP había " + std::to_string(files.size()) + " canciones. Se abre la primera; las demás están en " + where + ".", kGreen, 10);
            if (!files.empty() && files.size() < count && !cancelled) toast("Del ZIP faltan " + std::to_string(count - files.size()) + " por sacar. " + *err + ".", kYellow, 10);
            platform::persistStorage();
        };
    });
}

// ---- Revisiones ----

std::vector<std::string> App::listRevisions() const {
    std::vector<std::string> out;
    if (projectFile_.empty()) return out;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(pathFromUtf8(projectDir()) / "Revisions", ec))
        if (e.path().extension() == ".surge") out.push_back(pathToUtf8(e.path()));
    std::sort(out.begin(), out.end());
    return out;
}

std::string App::createRevision(const std::string& label, std::string& error) {
    if (projectFile_.empty()) {
        error = "Guarda el proyecto antes de crear revisiones";
        return {};
    }
    int next = 1;
    for (auto& r : listRevisions()) {
        std::string n = pathToUtf8(pathFromUtf8(r).filename());
        if (n.size() > 5 && n.rfind("REV", 0) == 0) next = std::max(next, std::atoi(n.c_str() + 3) + 1);
    }
    char tag[16];
    std::snprintf(tag, sizeof tag, "REV%02d", next);
    std::string name = std::string(tag) + (label.empty() ? "" : " - " + sanitizeFileName(label)) + ".surge";
    fs::path dir = pathFromUtf8(projectDir());
    // Las rutas de los medios se guardan relativas a la carpeta del proyecto.
    std::string text = serializeProject(project_, pool_, dir);
    if (!writeFileAtomic(dir / "Revisions" / pathFromUtf8(name), text, error)) return {};
    return tag;
}

bool App::restoreRevision(const std::string& file, std::string& error) {
    std::string text;
    if (!readFileToString(pathFromUtf8(file), text, error)) return false;
    Project p;
    std::vector<MediaRef> refs;
    if (!deserializeProject(text, pathFromUtf8(projectDir()), p, refs, error)) return false;
    for (auto& r : refs)
        if (!pool_.get(r.id)) {
            error = "La revisión usa audio que ya no está cargado (" + r.name + "). Abre la revisión como proyecto.";
            return false;
        }
    if (p.sampleRate != project_.sampleRate) {
        error = "La revisión tiene otra frecuencia de muestreo";
        return false;
    }
    beginEdit("Restaurar revisión");
    p.id = project_.id;
    project_ = std::move(p);
    validateSelection(*this);
    endEdit();
    return true;
}

// ---------------------------------------------------------------------------
// Importacion
// ---------------------------------------------------------------------------

void App::importFiles(const std::vector<std::string>& files, const std::string& trackId, int64_t at, bool dropped) {
    importui::start(*this, files, trackId, at, dropped);
}

void App::requestOpenProject() {
    auto r = platform::openProjectFile();
    if (!r.available) {
        // Sin dialogo nativo (web o Linux sin zenity): lista de proyectos de la carpeta de proyectos.
        showProjectList_ = true;
        return;
    }
    if (r.accepted && !r.paths.empty()) switchProject(r.paths[0]);
}

void App::requestImportDialog(const std::string& trackId) {
    if (platform::kIsWeb) {
        // Selector del navegador; los archivos llegan despues por onPickedFiles.
        pendingSampleTrack_ = trackId;
        platform::webPickAudioFiles();
        return;
    }
    const int64_t at = hasProject_ ? snapPosition(engine_.position()) : 0;
    auto r = platform::openAudioFiles("Importar audio", true);
    if (!r.available) {
        pathPromptTitle_ = "Importar: escribe la ruta completa del archivo o de la carpeta";
        pathPromptCallback_ = [this, trackId, at](const std::string& p) { importFiles({p}, trackId, at); };
        showPathPrompt_ = true;
        return;
    }
    if (r.accepted) importFiles(r.paths, trackId, at);
}

void App::aimDrop(float x, float y, int drop) {
    ImGui::GetIO().AddMousePosEvent(x, y);
    if (aims_.size() > 7) aims_.erase(aims_.begin());
    DropAim& a = aims_.emplace_back();
    a.drop = drop;
    a.frames = 2;
}

void App::onDropFiles(const std::vector<std::string>& utf8Paths, int drop) {
    DropAim aim;
    if (const auto it = std::find_if(aims_.begin(), aims_.end(), [&](const DropAim& a) { return a.drop == drop; }); it != aims_.end()) {
        if (it->frames > 0) {
            it->files.insert(it->files.end(), utf8Paths.begin(), utf8Paths.end());
            return;
        }
        aim = std::move(*it);
        aims_.erase(it);
    }
    // Una voz entrenada va a «Mis voces», se suelte donde se suelte. Su índice la acompaña solo.
    const auto endsIn = [](const std::string& path, std::initializer_list<const char*> kinds) {
        std::string e = pathToUtf8(pathFromUtf8(path).extension());
        for (char& ch : e) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        return std::any_of(kinds.begin(), kinds.end(), [&](const char* k) { return e == k; });
    };
    if (std::any_of(utf8Paths.begin(), utf8Paths.end(), [&](const std::string& p) { return endsIn(p, {".pth", ".surgevoice"}); })) {
        std::vector<std::string> rest;
        if (platform::kIsWeb) toast("Las voces entrenadas se usan en la app de PC, no en el navegador.", kYellow, 7);
        else openVoiceLab("voces");
        for (const std::string& p : utf8Paths) {
            if (endsIn(p, {".pth", ".surgevoice"})) {
                if (!platform::kIsWeb) voiceAddFile(p);
            } else if (!endsIn(p, {".index"})) {
                rest.push_back(p);
            }
        }
        return rest.empty() ? void() : onDropFiles(rest, 0);
    }
    if (aim.voice && showVoiceLab_ && va_.run == VoiceAuto::Run::None) return voiceAutoDrop(utf8Paths);
    // Sobre la Playlist, a esa pista y en ese punto.
    const bool there = aim.known && hasProject_ && aim.at >= 0;
    importFiles(utf8Paths, there ? aim.track : std::string(), there ? aim.at : -1, there);
}

void App::onArrived(const std::vector<std::string>& utf8Paths, int drop, int song) {
    if (song == songNo_) return drop ? onDropFiles(utf8Paths, drop) : onPickedFiles(utf8Paths);
    // Se ha cambiado de cancion mientras el navegador los leia: no son para esta.
    importui::dropArrivals(utf8Paths);
    const std::string first = pathToUtf8(pathFromUtf8(utf8Paths.front()).filename());
    toast(utf8Paths.size() == 1 ? "Has cambiado de canción mientras se leía «" + first + "»: no se ha importado."
                                : "Has cambiado de canción mientras se leían los archivos: no se han importado.", kYellow, 9);
}

void App::onPickedFiles(const std::vector<std::string>& utf8Paths) {
    // A la pista desde la que se abrio el selector (la muestra de un Sampler); si no, donde esta el cursor.
    const std::string track = hasProject_ && project_.findTrack(pendingSampleTrack_) ? pendingSampleTrack_ : std::string();
    pendingSampleTrack_.clear();
    importFiles(utf8Paths, track, -1);
}

// ---------------------------------------------------------------------------
// Preescucha
// ---------------------------------------------------------------------------

void App::previewBuffer(AudioBufferPtr buffer, const std::string& tag, bool loop, double from) {
    if (!buffer) return;
    if (!engine_.isRunning()) startAudio();
    const int rate = engine_.isRunning() ? engine_.stats().sampleRate : buffer->sampleRate;
    buffer = atRate(buffer, rate);
    previewPath_ = tag;
    previewKeep_.push_back(buffer);
    engine_.setPreviewLoop(loop);
    engine_.setPreview(buffer.get());
    if (from > 0) engine_.seekPreview(from);
    while (previewKeep_.size() > 3) previewKeep_.erase(previewKeep_.begin());
}

void App::previewFile(const std::string& path) {
    previewPath_ = path;
    const int rate = engine_.isRunning() ? engine_.stats().sampleRate : project_.sampleRate;
    jobs_.submit("Preescucha", [this, path, rate](Job&) -> std::function<void()> {
        std::string err;
        auto buf = decodeMedia(pathFromUtf8(path), rate, err);
        return [this, buf, path, err]() {
            if (!buf) {
                toast("No se puede preescuchar: " + err, kRed);
                return;
            }
            if (previewPath_ != path) return;  // el usuario ya eligio otro
            previewKeep_.push_back(buf);
            engine_.setPreviewLoop(false);
            engine_.setPreview(buf.get());
            // Los buferes anteriores se liberan cuando ya no pueden estar en uso.
            while (previewKeep_.size() > 3) previewKeep_.erase(previewKeep_.begin());
        };
    });
}

void App::stopPreview() {
    engine_.setPreview(nullptr);
    previewPath_.clear();
}

// ---------------------------------------------------------------------------
// Navegador
// ---------------------------------------------------------------------------

void App::browseTo(const std::string& dir) {
    browseError_.clear();
    if (platform::kIsWeb) {  // las carpetas de aquí son del programa: se enseña lo que hay guardado, sin rutas
        browseEntries_ = findAudio(defaultDocumentsDirectory());
        browseDir_.clear();
        return;
    }
    browseEntries_ = listAudioDirectory(pathFromUtf8(dir), browseError_);
    browseDir_ = dir;
    settings_.lastBrowseDir = dir;
}

// ---------------------------------------------------------------------------
// Exportacion
// ---------------------------------------------------------------------------

void App::startExport() {
    if (export_.running) return;
    syncPluginStates(*this);  // la exportacion carga sus propias copias de los plugins
    int64_t start = 0, end = project_.contentEnd();
    const Clip* const clip = export_.range == 2 ? project_.findClip(selectedClip_) : nullptr;
    const bool stems = export_.stems && !clip;
    if (export_.range == 1) {
        start = project_.loopStart;
        end = project_.loopEnd;
    } else if (clip) {
        start = clip->start;
        end = clip->end();
    }
    if (end <= start) {
        export_.waiting = false;
        toast("No hay nada que exportar en el rango elegido", kYellow, 6);
        return;
    }
    const bool dry = stems && !export_.stemsMaster;  // las pistas, sin pasar por el master
    const Project mix = dry ? withoutMaster(project_) : project_;
    const auto alone = [&](const std::string& trackId, const Clip* only) { return onlyTrack(mix, trackId, only ? only->id : std::string()); };
    const auto holds = [&](const Track& t) { return clip ? std::any_of(t.clips.begin(), t.clips.end(), [&](const Clip& c) { return c.id == clip->id; }) : !t.clips.empty(); };
    // Un clip sin su audio sonaria en silencio, y la comprobacion lo daria por bueno. Se mira lo que se va a exportar: una pista en silencio tambien sale suelta.
    Unready lack;
    const auto look = [&](const Project& p) {
        const Unready u = unready(p, pool_, start, end);
        for (const auto& [from, to] : {std::pair{&u.coming, &lack.coming}, std::pair{&u.gone, &lack.gone}})
            for (const std::string& name : *from)
                if (std::find(to->begin(), to->end(), name) == to->end()) to->push_back(name);
    };
    if (clip || stems) {
        for (const Track& t : project_.tracks)
            if (holds(t)) look(alone(t.id, clip));
    } else look(project_);
    if (!lack.coming.empty() && jobs_.busy()) {
        if (!export_.waiting) toast("Falta por prepararse " + (lack.coming.size() == 1 ? "«" + lack.coming[0] + "»" : std::to_string(lack.coming.size()) + " audios") + ". La exportación empieza sola en cuanto esté.", kCyan, 8);
        export_.waiting = true;
        return;
    }
    export_.waiting = exportQuit_ = false;
    export_.lacks = lack.gone;
    export_.lacks.insert(export_.lacks.end(), lack.coming.begin(), lack.coming.end());
    // En la web lo exportado no se guarda en el navegador: se descarga.
    fs::path dir = platform::kIsWeb         ? fs::path("/tmp/surge-exports")
                   : projectFile_.empty() ? pathFromUtf8(settings_.projectsDir) / "Exports"
                                          : pathFromUtf8(projectDir()) / "Exports";
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::string base = export_.fileName[0] ? sanitizeFileName(export_.fileName) : sanitizeFileName(project_.name);
    if (clip && project_.name == export_.fileName) base += " - " + sanitizeFileName(clip->name);  // no ha puesto otro
    const bool mp3 = export_.format >= 5;
    const bool flac = export_.format >= 3 && !mp3;
    if (mp3) {
        std::string why;
        if (!mp3Available(&why)) {
            toast(why, kRed, 8);
            producerMissed();
            return;
        }
    }
    const std::string ext = mp3 ? ".mp3" : flac ? ".flac" : ".wav";

    struct Item {
        std::unique_ptr<RenderGraph> graph;
        fs::path path;
    };
    auto items = std::make_shared<std::vector<Item>>();
    // Los nombres se eligen antes de escribir ninguno: dos pistas «Voz» no pueden ir al mismo archivo.
    std::set<std::string> taken;
    const auto fileFor = [&](const std::string& name) {
        for (int k = 1;; ++k) {
            const fs::path p = uniquePath(dir / pathFromUtf8((k > 1 ? name + " (" + std::to_string(k) + ")" : name) + ext));
            std::string low = pathToUtf8(p);  // en Windows, «voz» y «Voz» son el mismo
            std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            if (taken.insert(low).second) return p;
        }
    };
    if (!clip && !stems) items->push_back({buildRenderGraph(project_, pool_, slots_), fileFor(base)});
    else {
        TrackSlots all;
        const std::shared_ptr<const RenderGraph> whole = dry && busesReact(mix) ? buildRenderGraph(mix, pool_, all) : nullptr;
        for (const Track& t : project_.tracks) {
            if (!holds(t)) continue;
            TrackSlots tmp;
            items->push_back({buildRenderGraph(alone(t.id, clip), pool_, tmp), fileFor(clip ? base : base + " - " + sanitizeFileName(t.name))});
            items->back().graph->whole = whole;
        }
    }
    if (items->empty()) {
        toast("Ninguna pista tiene nada que exportar", kYellow, 6);
        return;
    }
    // Proyecto completo: se incluye la cola de reverb y delay tras el ultimo clip.
    if (export_.range == 0) {
        int64_t tail = 0;
        for (const Item& it : *items) tail = std::max(tail, it.graph->tailFrames);
        end += tail;
    }
    ExportRequest req;
    req.start = start;
    req.end = end;
    if (export_.range == 0 && !stems) req.music = project_.contentEnd();  // las pistas sueltas, todas igual de largas
    req.flac = flac;
    req.mp3 = mp3;
    req.mp3opt.vbr = export_.format == 6;
    req.mp3opt.bitrateKbps = export_.format == 7 ? 192 : 320;
    req.mp3opt.title = project_.name;
    req.wav.format = (export_.format == 0 || export_.format == 3) ? WavFormat::Pcm16
                     : (export_.format == 1 || export_.format == 4) ? WavFormat::Pcm24
                                                                    : WavFormat::Float32;
    req.wav.dither = export_.dither;
    req.sampleRate = export_.rate == 1 ? 44100 : export_.rate == 2 ? 48000 : 0;
    req.normalize = export_.normalize;
    req.normalizeTargetDb = export_.normalizeDb;
    export_.running = true;
    export_.results.clear();
    export_.of = history_.topId();
    export_.progress = std::make_shared<ExportProgress>();

    struct Work {
        std::vector<Item> items;
        std::unique_ptr<MixExport> now;
        std::vector<ExportResult> results;
        bool cancelled = false;
        // En la web, varias pistas se bajan juntas: un navegador no deja bajar diez archivos seguidos sin preguntar.
        std::unique_ptr<ZipWriter> zip;
        fs::path zipFile;
    };
    auto w = std::make_shared<Work>();
    w->items = std::move(*items);
    if (platform::kIsWeb && stems) {
        w->zipFile = uniquePath(dir / pathFromUtf8(base + " - pistas.zip"));
        const double seconds = double(end - start) / project_.sampleRate, rate = req.sampleRate > 0 ? req.sampleRate : project_.sampleRate;
        const double bytes = req.wav.format == WavFormat::Pcm16 ? 2 : req.wav.format == WavFormat::Pcm24 ? 3 : 4;
        w->zip = std::make_unique<ZipWriter>(w->zipFile, uint64_t((seconds * rate * 2 * bytes + 4096) * double(w->items.size())));
    }
    jobs_.submitSteps("Exportando", [w, req, progress = export_.progress](Job& job) {
        if (job.cancel.load() || progress->cancel.load()) {
            w->cancelled = true;
            w->now.reset();
            return false;
        }
        Item& it = w->items[w->results.size()];
        if (!w->now) {
            ExportRequest r = req;
            r.path = it.path;
            w->now = std::make_unique<MixExport>(*it.graph, r);
        }
        const bool more = w->now->step();
        const double f = (double(w->results.size()) + w->now->fraction()) / double(w->items.size());
        progress->fraction.store(f);
        job.progress.store(f);
        if (more) return true;
        w->results.push_back(w->now->result());
        w->now.reset();
        it.graph.reset();
        ExportResult& r = w->results.back();
        if (w->zip && r.ok) {
            if (!w->zip->addFile(pathToUtf8(r.path.filename()), r.path)) r.ok = false, r.error = w->zip->error();
            std::error_code gone;
            fs::remove(r.path, gone);
        }
        return r.ok && w->results.size() < w->items.size();
    }, [this, w] {
        export_.running = false;
        if (w->cancelled) {
            std::error_code gone;  // las pistas que ya estaban: a medias no sirven, y la proxima vez mezclarian los nombres
            for (const ExportResult& r : w->results)
                if (r.ok) fs::remove(r.path, gone);
            toast("Exportación cancelada", kYellow, 4);
            producerMissed();
            return;
        }
        export_.results = w->results;
        const bool some = std::any_of(w->results.begin(), w->results.end(), [](const ExportResult& r) { return r.ok; });
        if (w->zip && some) {
            if (w->zip->finish()) platform::webDownloadFile(pathToUtf8(w->zipFile), pathToUtf8(w->zipFile.filename()));
            else toast("No se ha podido juntar las pistas en un ZIP: " + w->zip->error(), kRed, 10);
        } else if (platform::kIsWeb && some) {
            platform::webDownloadFile(pathToUtf8(w->results[0].path), pathToUtf8(w->results[0].path.filename()));
        }
        const bool fine = !w->results.empty() && std::all_of(w->results.begin(), w->results.end(), [](const ExportResult& r) { return r.ok && r.verify.allOk(); });
        if (fine && !export_.lacks.empty())
            toast("Exportada, pero sin «" + export_.lacks[0] + "»" + (export_.lacks.size() > 1 ? " y " + std::to_string(export_.lacks.size() - 1) + " más" : "") + ": su audio no se encuentra y va en silencio.", kYellow, 15);
        else if (double over = 0; fine) {
            // Lo que se pasa del tope queda recortado: el archivo está bien escrito, pero suena roto.
            for (const ExportResult& r : w->results)
                if (export_.format != 2 && r.levels.samplePeakDb > 0.05) over = std::max(over, r.levels.samplePeakDb);
            char db[32], down[32];
            const std::string as = export_.format >= 5 ? "mp3" : export_.format >= 3 ? "flac" : "wav";
            // El máster se hizo para un volumen: si no sale a ese, la mezcla ha cambiado después.
            const MasteringInfo& m = project_.mastering;
            const double lufs = w->results[0].levels.integratedLufs, wanted = m.targetLufs;
            const bool old = m.active && !masteringBypassed() && !export_.normalize && !export_.stems && export_.range == 0 && lufs > -70 && std::fabs(lufs - wanted) > 1.5;
            if (over <= 0 && export_.range == 0 && !export_.stems && songui::guideOver(*this)) {   // la melodía de guía de una canción desde la letra
                const std::string text = "Exportada, pero con la melodía de guía sonando encima de tu voz.";
                if (producer_.running) {
                    producerQuestion(text, {{"Callarla y exportarla otra vez", [this] {
                        songui::muteGuide(*this, true);
                        if (std::string why; !runCommand("render.run", why)) producerSay(why, kYellow);
                    }}, {"Dejarla como está", [] {}}});
                    producer_.waits = false;   // lo que se ha pedido, que era exportarla, ya está
                }
                offer(text + " Si no la querías, cállala y sácala otra vez.", {{"Callar la melodía", [this] { songui::muteGuide(*this, true); }}}, kYellow, 20);
            } else if (over <= 0 && old) {
                std::snprintf(db, sizeof db, "%.1f", lufs), std::snprintf(down, sizeof down, "%.0f", wanted);
                std::replace(db, db + std::strlen(db), '.', ',');
                const std::string text = "Exportada, pero a " + std::string(db) + " LUFS y el máster era para " + down + ": has cambiado la mezcla después.";
                toast(text + " Vuelve a masterizarla y sácala otra vez.", kYellow, 14);
                if (producer_.running) {
                    producerSay(text, kYellow);
                    producer_.log.back().options = {{"Masterizarla y exportarla otra vez", "masteriza la cancion y exportala en " + as}};
                }
            } else if (over <= 0) toast("Exportación terminada y verificada", kGreen, 5);
            else {
                std::snprintf(db, sizeof db, "%.1f", over), std::snprintf(down, sizeof down, "%.1f", std::ceil(over * 2) / 2 + 0.5);
                for (char* t : {db, down}) std::replace(t, t + std::strlen(t), '.', ',');
                const bool dry = export_.stems && export_.range != 2 && !export_.stemsMaster;  // el volumen general no les afecta
                const std::string text = dry ? "Exportadas, pero alguna pista se pasa " + std::string(db) + " dB del tope y sonará rota." : "Exportada, pero se pasa " + std::string(db) + " dB del tope: sonará rota.";
                toast(text + (dry ? " Baja su volumen, o sácalas en WAV de 32 bits, que no recorta." : " Baja el volumen general o masterízala, y vuelve a exportarla."), kYellow, 14);
                if (producer_.running && !export_.stems) {
                    producerSay(text, kYellow);
                    producer_.log.back().options = {{"Masterizarla y exportarla otra vez", "masteriza la cancion y exportala en " + as}, {"Solo bajarla y exportarla", "baja el volumen general " + std::string(down) + " dB y exportala en " + as}};
                }
            }
        }
        else
            toast("La exportación no ha salido bien. En la ventana «Exportar» pone por qué", kRed, 8), producerMissed();
    }, [this](const std::string&) { export_.running = false, producerMissed(); });
}

// ---------------------------------------------------------------------------
// Medidores
// ---------------------------------------------------------------------------

void App::updateMeters() {
    const double now = ImGui::GetTime();
    const float dt = ImGui::GetIO().DeltaTime;
    auto upd = [&](MeterState& m, int ch, float lin) {
        float db = lin > 1e-6f ? 20.0f * std::log10(lin) : -120.0f;
        m.db[ch] = std::max(db, m.db[ch] - 26.0f * dt);  // caida ~26 dB/s
        m.peakMax = std::max(m.peakMax, db);
        if (db >= m.hold[ch] || now - m.holdTime[ch] > 1.5) {
            m.hold[ch] = db;
            m.holdTime[ch] = now;
        }
    };
    Meters& mt = engine_.meters();
    for (const Track& t : project_.tracks) {
        int s = slots_.find(t.id);
        if (s < 0) continue;
        MeterState& m = trackMeters_[s];
        upd(m, 0, mt.trackPeak[s][0].exchange(0.0f));
        upd(m, 1, mt.trackPeak[s][1].exchange(0.0f));
    }
    for (const Bus& b : project_.buses) {
        int s = slots_.find(b.id);
        if (s < 0) continue;
        MeterState& m = trackMeters_[s];
        upd(m, 0, mt.trackPeak[s][0].exchange(0.0f));
        upd(m, 1, mt.trackPeak[s][1].exchange(0.0f));
    }
    // Reduccion de ganancia de los efectos de dinamica: pico con caida de 20 dB/s.
    {
        std::map<std::string, float> next;
        auto grOf = [&](const std::vector<Effect>& chain) {
            for (const Effect& e : chain) {
                if (!fxInfo(e.type).dynamics) continue;
                FxProcessor* pr = fxReg_.find(e.id);
                const float v = pr ? pr->takeGainReductionDb() : 0.0f;
                auto it = grHold_.find(e.id);
                const float prev = it == grHold_.end() ? 0.0f : it->second;
                next[e.id] = std::min(v, std::min(0.0f, prev + 20.0f * float(dt)));
            }
        };
        for (const Track& t : project_.tracks) grOf(t.inserts);
        for (const Bus& b : project_.buses) grOf(b.inserts);
        grOf(project_.masterInserts);
        grHold_.swap(next);
    }
    upd(masterMeter_, 0, mt.masterPeak[0].exchange(0.0f));
    upd(masterMeter_, 1, mt.masterPeak[1].exchange(0.0f));
    int n = mt.masterSamples.exchange(0);
    float ss = mt.masterSumSq[0].exchange(0.0f) + mt.masterSumSq[1].exchange(0.0f);
    if (n > 0) {
        double rms = std::sqrt(ss / (2.0 * n));
        double db = rms > 1e-6 ? 20 * std::log10(rms) : -120;
        masterRmsDb_ = masterRmsDb_ * 0.85 + db * 0.15;
    } else if (!engine_.isPlaying()) {
        masterRmsDb_ = std::max(-120.0, masterRmsDb_ - 30.0 * dt);
    }
    if (mt.masterClipCount.exchange(0) > 0) masterClip_ = true;
    loud_.m = mt.lufsMomentary.load(std::memory_order_relaxed);
    loud_.s = mt.lufsShortTerm.load(std::memory_order_relaxed);
    loud_.i = mt.lufsIntegrated.load(std::memory_order_relaxed);
    loud_.tp = mt.truePeakMaxDb.load(std::memory_order_relaxed);
    loud_.sp = mt.samplePeakMaxDb.load(std::memory_order_relaxed);
}

// ---------------------------------------------------------------------------
// Fotograma
// ---------------------------------------------------------------------------

// El espacio y las flechas son de la cancion. Sin esto, ImGui pulsa con el espacio el ultimo boton que se toco y con las flechas
// va cambiando de boton. Quien va con el teclado recorre los botones con Tab (y ahi las flechas ya son suyas) y los pulsa con Intro.
void App::claimKeys() {
    if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup) || ImGui::GetIO().WantTextInput) return;
    const ImGuiID me = ImHashStr("surge/teclas");
    ImGui::SetKeyOwner(ImGuiKey_Space, me);
    if (ImGui::GetIO().NavVisible) return;
    for (ImGuiKey k : {ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_Home, ImGuiKey_End}) ImGui::SetKeyOwner(k, me);
}

static ui::AfterEnter g_afterEnter;

void App::handleShortcuts() {
    ImGuiIO& io = ImGui::GetIO();
    // Con teclas enviadas de golpe (macros, mandos) o a pocos fotogramas, Ctrl puede soltarse en el mismo fotograma
    // en que se pulsa la letra: tambien cuenta.
    const bool ctrl = io.KeyCtrl || ImGui::IsKeyReleased(ImGuiKey_LeftCtrl) || ImGui::IsKeyReleased(ImGuiKey_RightCtrl);
    const bool shift = io.KeyShift;
    auto pressed = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, false); };
    const bool asked = ImGui::GetTopMostPopupModal() != nullptr;  // con una pregunta delante, la cancion de detras no se toca
    // Deshacer/rehacer y guardar: reglas comunes (ui/shortcut_policy.h). Con un campo de texto activo,
    // Ctrl+Z es del texto; Ctrl+Alt+Z deshace siempre el proyecto.
    if (hasProject_ && !asked) {
        ui::KeyState ks{io.WantTextInput || paletteOpen_, ctrl, shift, io.KeyAlt, pressed(ImGuiKey_Z), pressed(ImGuiKey_Y)};
        switch (ui::historyShortcut(ks)) {
            case ui::HistoryAction::Undo: undo(); break;
            case ui::HistoryAction::Redo: redo(); break;
            case ui::HistoryAction::None: break;
        }
        if (ui::saveShortcut(ctrl, shift, io.KeyAlt, pressed(ImGuiKey_S))) saveProject();
    }
    // Las de FL Studio. F5 en el navegador recarga la pagina: ahi no se toca.
    if (hasProject_ && !asked && !paletteOpen_ && !phone::on() && !io.WantTextInput) {
        if (!platform::kIsWeb && pressed(ImGuiKey_F5)) toggleWindow(&showPlaylist_);
        if (pressed(ImGuiKey_F7)) togglePianoRoll();
        if (pressed(ImGuiKey_F9)) toggleWindow(&showMixer_);
    }
    const bool menu = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup);
    const bool letters = !ctrl && !io.KeyAlt && (pressed(ImGuiKey_Backspace) || pressed(ImGuiKey_Delete) || std::any_of(io.InputQueueCharacters.begin(), io.InputQueueCharacters.end(), [](ImWchar c) { return c > 32; }));
    if (textUntil_ > 0) g_afterEnter.until = std::max(g_afterEnter.until, std::exchange(textUntil_, 0.0));
    const bool after = g_afterEnter.step(ImGui::GetTime(), io.WantTextInput, pressed(ImGuiKey_Enter) || pressed(ImGuiKey_KeypadEnter), letters,
                                        ImGui::IsMouseClicked(ImGuiMouseButton_Left) || pressed(ImGuiKey_Escape) || pressed(ImGuiKey_Tab));
    const ui::KeyFocus who{io.WantTextInput || producerTyped(), asked, paletteOpen_, menu, ui::toolHasKeys(), after};
    if (!asked && ctrl && pressed(ImGuiKey_K)) {   // también mientras se escribe en un campo: con Ctrl no es texto
        showCommandPalette_ = true;
        if (!paletteOpen_) {
            paletteFrom_ = io.WantTextInput ? ImGui::GetActiveID() : 0;
            if (const ImGuiInputTextState* const st = paletteFrom_ ? ImGui::GetInputTextState(paletteFrom_) : nullptr) textBack_.cursor = st->GetCursorPos();
        }
    }
    if (who.typing) return;
    if (!asked) {
        if (ctrl && pressed(ImGuiKey_O)) requestOpenProject();
        if (ctrl && pressed(ImGuiKey_N)) showNewProject_ = true;
        if (ctrl && pressed(ImGuiKey_I)) requestImportDialog();
    }
    // Con una idea de instrumental sonando, el espacio la para (y no arranca la cancion encima).
    const bool idea = previewPath_.rfind("idea:", 0) == 0 && engine_.previewActive();
    if (idea && pressed(ImGuiKey_Space)) return stopPreview();
    if (!hasProject_) return;
    if (pressed(ImGuiKey_Space) && ui::songGetsSpace(who) && !(io.NavVisible && menu)) togglePlay();
    if (asked) return;
    if (ctrl && pressed(ImGuiKey_E)) showExport_ = true;
    if (pianoFocused_) return;  // las letras, Supr, flechas y Ctrl+A/C/X/V/D son suyos (notas y teclado)
    if (ctrl && pressed(ImGuiKey_R)) toggleRecord();
    if (!ui::songGetsKeys(who)) return;
    if (ctrl && pressed(ImGuiKey_D)) duplicateSelection();
    // Con SURGE TUNE activo, Supr y las flechas son del editor (no borran ni mueven clips).
    if (!ctrl && !tuneFocused_ && (pressed(ImGuiKey_Delete) || pressed(ImGuiKey_Backspace))) deleteSelection();
    if (ctrl && pressed(ImGuiKey_A)) selectAllClips();
    if (ctrl && pressed(ImGuiKey_C)) copySelection(false);
    if (ctrl && pressed(ImGuiKey_X)) copySelection(true);
    if (ctrl && pressed(ImGuiKey_V)) pasteClipboard();
    // Con el boton del raton pulsado, Esc cancela lo que se esta arrastrando.
    if (!ctrl && pressed(ImGuiKey_Escape) && !ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ui::keysBusy()) clearClipSelection();
    if (!ctrl && !tuneFocused_ && !io.NavVisible && !selectedClipIds().empty()) {
        // Flechas: empujar la seleccion un paso de la cuadricula (Mayus: un compas). Con el recuadro del teclado a la vista son de los botones.
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true)) nudgeSelection(-1, shift);
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, true)) nudgeSelection(1, shift);
    }
    if (!ctrl && pressed(ImGuiKey_S)) splitAtPlayhead();
    if (!ctrl && pressed(ImGuiKey_L)) toggleLoop();
    if (!ctrl && pressed(ImGuiKey_Home)) seek(0);
    if (!ctrl && pressed(ImGuiKey_M)) {
        if (auto ids = selectedClipIds(); !ids.empty()) {
            beginEdit("Silenciar clip");
            const bool m = !project_.findClip(ids.front())->muted;
            for (auto& id : ids) project_.findClip(id)->muted = m;
            endEdit();
        } else if (Track* t = project_.findTrack(selectedTrack_)) {
            beginEdit("Silenciar pista");
            t->mute = !t->mute;
            endEdit();
        }
    }
    if (!ctrl && pressed(ImGuiKey_F)) fitPending_ = true;
}

void App::checkUpdates(bool manual) {
    if (platform::kIsWeb || upd_.running) return;
    upd_.running = true;
    upd_.status = "Comprobando...";
    const std::string current = SURGE_VERSION_STRING;
    const bool beta = settings_.updateIncludeBeta;
    jobs_.submit("Comprobar actualizaciones", [this, current, beta, manual](Job&) -> std::function<void()> {
        std::string body, err;
        update::Manifest m;
        update::Decision d;
        bool ok = update::fetch(update::kManifestUrl, body, err) && update::parseManifest(body, m, err);
        if (ok) d = update::decide(current, m, beta);
        return [this, ok, err, d, manual]() {
            upd_.running = false;
            settings_.updateLastCheck = int64_t(std::time(nullptr));
            std::string e;
            saveSettings(settings_, e);
            if (!ok) {
                upd_.status = "No se pudo comprobar: " + err;
                if (manual) toast(upd_.status, kYellow, 8);
                return;
            }
            upd_.newer = d.newer;
            upd_.page = d.page;
            upd_.version = d.version;
            upd_.status = d.message;
            if (d.newer || manual) toast(d.message, d.newer ? kViolet : kGreen, 10);
        };
    }, [this](const std::string& why) { upd_.running = false, upd_.status = why; });
}

void App::drawUpdateMenu() {
    if (platform::kIsWeb) return;
    if (!beginSubmenu("Actualizaciones")) return;
    if (ImGui::MenuItem("Avisar de versiones nuevas", nullptr, &settings_.updateCheck)) {
        std::string e;
        saveSettings(settings_, e);
    }
    ImGui::SetItemTooltip("Desactivado por defecto. Si lo activas, una vez al día se consulta un archivo pequeño en\n"
                          "legendcourt.com (sin enviar datos tuyos) y se avisa si hay una versión nueva.\n"
                          "Nunca se descarga ni se instala nada solo: tú decides.");
    if (ImGui::MenuItem("Incluir versiones de prueba (beta)", nullptr, &settings_.updateIncludeBeta)) {
        std::string e;
        saveSettings(settings_, e);
    }
    if (ImGui::MenuItem("Comprobar ahora", nullptr, false, !upd_.running)) checkUpdates(true);
    if (upd_.newer && ImGui::MenuItem(("Abrir la página de descarga (" + upd_.version + ")").c_str()) &&
        update::trustedUrl(upd_.page))
        platform::openUrl(upd_.page);
    if (!upd_.status.empty()) {
        ImGui::Separator();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 320 * uiScale());
        ImGui::TextDisabled("%s", upd_.status.c_str());
        ImGui::PopTextWrapPos();
    }
    endSubmenu();
}

void App::frame() {
    animating_ = toastsDrawn_ = false;
    drawFrame();
    ui::keysTick();
    if (textBack_.frames > 0) {   // al volver a un cuadro de texto, el cursor donde estaba
        --textBack_.frames, animating_ = true;
        if (ImGuiInputTextState* const st = ImGui::GetActiveID() == textBack_.id ? ImGui::GetInputTextState(textBack_.id) : nullptr) st->WantReloadUserBuf = true, st->ReloadSelectionStart = st->ReloadSelectionEnd = std::min(textBack_.cursor, st->TextLen), textBack_.frames = 0;
    }
    ++goodFrames_;
    if (typing_ && typingFrame_ != ImGui::GetFrameCount()) typingDraft_ ? void(typing_ = {}) : takeTyped();  // se ha cerrado el panel con el texto a medias
    // Lo que se ha soltado ya tiene debajo lo que toca: la Playlist y el Voice Lab acaban de decir si estaban ahi.
    for (size_t i = 0; i < aims_.size(); ++i) {
        DropAim& a = aims_[i];
        if (a.frames <= 0) continue;
        animating_ = true;
        if (--a.frames > 0) continue;
        if (i + 1 == aims_.size()) {  // el raton ya no esta donde se soltaron los otros
            a.known = true;
            a.voice = showVoiceLab_ && !va_.manual && va_.hoverAt >= 0 && ImGui::GetTime() - va_.hoverAt < 0.1;
            if (dropPos_ >= 0 && ImGui::GetTime() - dropTime_ < 0.1) a.track = dropTrack_, a.at = dropPos_;
        }
        if (a.files.empty()) continue;
        const std::vector<std::string> files = std::exchange(a.files, {});
        onDropFiles(files, a.drop);  // y lo quita de la lista
        break;
    }
}

void App::sizeJobs() {
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const double every = now - std::exchange(frameAt_, now), idle = every - frameWork_;
    // El sonido lo hace este mismo hilo: si esta sonando o grabando, no se le puede tener esperando mas de medio bufer.
    const bool sound = engine_.isPlaying() || engine_.previewActive() || rec_.active;
    if (every < 0.5) jobSlice_ = std::clamp(jobSlice_ + (every > 0.11 ? -0.01 : 0.5 * idle), sound ? 0.012 : 0.03, sound ? 0.02 : 0.08);
}

void App::songEndTick() {
    const auto now = std::chrono::steady_clock::now();
    const double dt = std::min(0.5, std::chrono::duration<double>(now - std::exchange(songEndAt_, now)).count());
    const Meters& m = engine_.meters();
    const float peak = std::max(m.masterPeak[0].load(std::memory_order_relaxed), m.masterPeak[1].load(std::memory_order_relaxed));
    ui::SongEnd::Now n;
    n.at = engine_.position();
    n.end = hasProject_ ? project_.contentEnd() : 0;
    n.playing = engine_.isPlaying() && engine_.playRequested();
    n.looping = project_.loopEnabled && n.at < project_.loopEnd;
    n.recording = rec_.active || engine_.inCountIn() || (showPianoRoll_ && (piano_.recordNotes || !piano_.held.empty()));
    n.peakDb = peak > 1e-6f ? 20 * std::log10(peak) : -120;
    n.dt = dt;
    if (songEnd_.step(n)) stopTransport();
}

void App::backstage() {
    recordTick();  // lo primero: la cola de lo que entra por el microfono no puede llenarse
    songEndTick();
    if (platform::kIsWeb && jobSlice_ < 0.1) sizeJobs();  // escondida lleva casi todo el tiempo (surge_web_tick)
    retry_ = nullptr;
    producer_.landing = true;
    jobs_.poll(jobSlice_);
    engine_.collectGarbage();
    importui::tick(*this);
    linksTick(lk_);
    voiceAutoTick();
    // Lo que se pidio detras de otra cosa: sigue aunque la ventana este minimizada.
    beatui::tick(*this);
    songui::tick(*this);
    producer_.landing = false;
    producerTick();
    // En este orden: lo estirado parte de lo restaurado y lo afinado, de lo estirado.
    restoreEnsureRendered();
    stretchEnsureRendered();
    tuneEnsureRendered();
    if (export_.waiting && !export_.running) startExport();
    autosaveTick();
    storageTick();
    settingsTick();
}

void App::settingsTick(bool now) {
    if (!platform::kIsWeb || (!now && std::chrono::steady_clock::now() - settingsAt_ < std::chrono::seconds(2))) return;
    settingsAt_ = std::chrono::steady_clock::now();
    const std::string text = settingsText(settings_);
    if (text == settingsSaved_) return;
    std::string err;
    if (!settingsSaved_.empty() && saveSettings(settings_, err)) platform::persistStorage();
    settingsSaved_ = text;
}

// Las ventanas del estudio solo se dibujan con una cancion delante. Si desde el inicio se pide una, se empieza una nueva.
void App::windowsNeedSong() {
    std::vector<bool*> all;
    for (auto& [key, open] : panels()) all.push_back(open);
    for (bool* open : {&showLinks_, &showBeat_, &showMusicAi_, &showSong_, &showPrompter_, &showMaster_, &showVocal_, &showCompose_, &showSmartEdit_, &showLyrics_}) all.push_back(open);   // SURGE PRODUCER no: tambien vive en el inicio
    std::string now;
    for (const bool* open : all) now += *open ? '1' : '0';
    std::vector<bool*> asked;
    for (size_t i = 0; i < std::min(now.size(), windowsWere_.size()); ++i)
        if (now[i] == '1' && windowsWere_[i] == '0') asked.push_back(all[i]);
    windowsWere_ = now;
    if (asked.empty() || hasProject_) return;
    newUntitledProject();
    wanted_ = asked;
}

void App::drawFrame() {
    backstage();
    if (styleRebuild_) {
        settings_.theme = setPalette(settings_.theme, settings_.accent, settings_.contrast);
        restyle();
    }
    {
        std::vector<std::string> n;
        {
            std::lock_guard<std::mutex> lk(noticeM_);
            n.swap(pendingNotices_);
        }
        for (auto& t : n) toast(t, kYellow, 10);
    }
    updateMeters();
    beginLights();
    if (!upd_.bootChecked) {
        upd_.bootChecked = true;
        // Solo si la persona lo activo, y como mucho una vez al dia.
        if (!platform::kIsWeb && settings_.updateCheck &&
            update::dueForCheck(settings_.updateLastCheck, int64_t(std::time(nullptr))))
            checkUpdates(false);
    }
    handleShortcuts();
    claimKeys();

    // Titulo de la ventana con estado de guardado.
    static std::string lastTitle;
    std::string title = hasProject_ ? (isDirty() ? "* " : "") + project_.name + " - SURGE STUDIO AI" : "SURGE STUDIO AI";
    if (title != lastTitle) {
        SDL_SetWindowTitle(window_, title.c_str());
        lastTitle = title;
    }

    phone::measure();
    if (!phone::on()) drawTopBar();
    windowsNeedSong();
    if (!phone::on()) drawStatusBar();
    if (!testFail_.empty()) {
        ImGui::Begin("prueba");
        ImGui::BeginChild("dentro", ImVec2(100, 100));
        ImGui::PushStyleColor(ImGuiCol_Text, vec(kRed));
        if (testFail_.back() != '*') throw std::runtime_error(std::exchange(testFail_, {}));
        throw std::runtime_error(testFail_);  // en todos los fotogramas
    }
    // Lo que se ve en un teléfono no es la distribución de los paneles: que no se guarde encima de la de la pantalla grande.
    ImGui::GetIO().IniFilename = phone::on() ? nullptr : iniPath_.c_str();
    if (phone::on()) {
        drawPhone();
    } else {
        if (hasProject_)
            drawDockspace();
        else
            drawHome();
        if (showProducer_) drawProducer(*this);
        if (showAppearance_) drawAppearance();
    }
    drawDialogs();
    showFront();
    drawToasts();
    fx::endFrame();  // lo ultimo: responde a los controles dibujados en este fotograma
}

void App::beginLights() {
    const ImGuiIO& io = ImGui::GetIO();
    LiveSpectrum& sp = engine_.spectrum();
    auto& lc = fx::light().cfg;
    fx::LightInput li;
    std::array<float, LiveSpectrum::kBands> bands{};
    lc.mode = fx::RgbMode(settings_.rgbMode);
    lc.intensity = settings_.rgbIntensity;
    lc.color = settings_.rgbColor;
    lc.reduceMotion = reducedMotion();
    const bool music = lc.mode == fx::RgbMode::Music || showAppearance_;
    if ((music || (showVoiceLab_ && engine_.previewActive())) && !lc.reduceMotion)  // solo se calcula si se va a ver
        sp.update(engine_.outputRate(), io.DeltaTime);
    if (music && !lc.reduceMotion) {
        for (int i = 0; i < LiveSpectrum::kBands; ++i) bands[size_t(i)] = sp.unit(i);
        li.bands = &bands;
        li.low = sp.energy(40.0f, 130.0f);
    }
    li.dt = io.DeltaTime;
    li.playing = engine_.isPlaying();
    li.recording = rec_.active;
    li.rmsDb = float(masterRmsDb_);
    li.input = io.MouseDelta.x != 0 || io.MouseDelta.y != 0 || io.MouseDown[0] || io.MouseWheel != 0 || io.InputQueueCharacters.Size > 0;
    li.visible = (SDL_GetWindowFlags(window_) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) == 0;
    fx::config().click = settings_.clickFx;
    fx::beginFrame(li, uiScale());
}

void App::drawToasts() {
    toastsDrawn_ = true;
    if (phone::on()) return phoneToasts();
    const double now = ImGui::GetTime();
    // Minimizada, o con la pestaña escondida, nadie los ve: ese rato no cuenta.
    if (const double away = now - toastsSeen_; away > 0.5)
        for (Toast& t : toasts_)
            if (t.until > toastsSeen_) t.until += away;
    toastsSeen_ = now;
    // Cada aviso caduca por su cuenta (uno largo no retiene a los demas).
    toasts_.erase(std::remove_if(toasts_.begin(), toasts_.end(), [&](const Toast& t) { return t.until < now; }),
                  toasts_.end());
    if (toasts_.empty()) return;
    ImGuiViewport* vp = ImGui::GetMainViewport();
    float y = vp->WorkPos.y + vp->WorkSize.y - 12 * uiScale();
    int i = 0;
    std::function<void()> chosen;  // se ejecuta al acabar: puede mostrar otro aviso
    for (auto it = toasts_.rbegin(); it != toasts_.rend(); ++it, ++i) {
        const bool buttons = !it->actions.empty();
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x - 16 * uiScale(), y), ImGuiCond_Always,
                                ImVec2(1, 1));
        ImGui::SetNextWindowBgAlpha(0.96f);
        ImGui::PushStyleColor(ImGuiCol_Border, vec(mix(kBorder, it->color, 0.35f)));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16 * uiScale(), 10 * uiScale()));
        // Se apaga en los ultimos 0,25 s en lugar de desaparecer de golpe.
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, std::clamp(float(it->until - now) / 0.25f, 0.05f, 1.0f));
        char name[32];
        std::snprintf(name, sizeof name, buttons ? "##aviso%d" : "##toast%d", i);
        ImGui::Begin(name, nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoDocking |
                         (buttons ? 0 : ImGuiWindowFlags_NoInputs));
        if (!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
        {
            const ImVec2 a = ImGui::GetWindowPos(), z = ImGui::GetWindowSize();
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(a.x + 6 * uiScale(), a.y + 9 * uiScale()), ImVec2(a.x + 9 * uiScale(), a.y + z.y - 9 * uiScale()), col(it->color), 2.0f);
        }
        const float gap = 8 * uiScale(), room = std::min(404 * uiScale(), vp->WorkSize.x - 56 * uiScale());
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + room);
        ImGui::TextUnformatted(it->text.c_str());
        ImGui::PopTextWrapPos();
        if (buttons) {
            ImGui::Spacing();
            float x = 0;  // en una pantalla estrecha, los botones que no quepan pasan a la fila de abajo
            const auto next = [&](float w) {
                if (x > 0 && x + gap + w <= room) ImGui::SameLine(0, gap), x += gap + w;
                else x = w;
            };
            for (size_t k = 0; k < it->actions.size(); ++k) {
                next(ui::buttonWidth(it->actions[k].first.c_str()));
                if (k == 0 ? ui::primaryButton(it->actions[k].first.c_str()) : ui::sideButton(it->actions[k].first.c_str())) {
                    chosen = it->actions[k].second;
                    it->until = 0;
                }
            }
            next(32 * uiScale());
            if (ui::iconButton("cerrar", ui::Icon::Cross, 32 * uiScale(), false, false, "Dejarlo como está")) it->until = 0;
            if (it->until > 0 && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem | ImGuiHoveredFlags_ChildWindows)) it->until = std::max(it->until, now + 3);
        }
        y -= ImGui::GetWindowHeight() + 6 * uiScale();
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();
    }
    if (chosen) chosen();
}

// ---------------------------------------------------------------------------
// Espacios de trabajo y acoplamiento
// ---------------------------------------------------------------------------

std::vector<std::string> App::listWorkspaces() const {
    std::vector<std::string> out;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(configDirectory() / "workspaces", ec))
        if (e.path().extension() == ".ini") out.push_back(pathToUtf8(e.path().stem()));
    std::sort(out.begin(), out.end());
    return out;
}

void App::buildDefaultLayout(unsigned dockId, const std::string& ws) {
    ImGui::DockBuilderRemoveNode(dockId);
    ImGui::DockBuilderAddNode(dockId, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockId, ImGui::GetMainViewport()->WorkSize);
    ImGuiID center = dockId, left = 0, right = 0, bottom = 0;
    // Cada espacio muestra solo sus paneles; los demas se ocultan (no quedan flotando).
    showPlaylist_ = showBrowser_ = showInspector_ = showMixer_ = showVoiceLab_ = showHistory_ = showMonitor_ = false;
    showTune_ = showRestore_ = showLyrics_ = showPrompter_ = showStems_ = showPianoRoll_ = false;
    if (ws == "Movil") {
        // Pantalla estrecha: playlist arriba y el resto en pestanas abajo.
        bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.42f, nullptr, &center);
        ImGui::DockBuilderDockWindow("###playlist", center);
        ImGui::DockBuilderDockWindow("###mixer", bottom);
        ImGui::DockBuilderDockWindow("###browser", bottom);
        ImGui::DockBuilderDockWindow("###inspector", bottom);
        ImGui::DockBuilderDockWindow("###history", bottom);
        ImGui::DockBuilderDockWindow("###voicelab", bottom);
        right = bottom;
        showPlaylist_ = showMixer_ = showBrowser_ = showInspector_ = true;
    } else if (ws == "Mezcla") {
        bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.58f, nullptr, &center);
        right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.24f, nullptr, &center);
        ImGui::DockBuilderDockWindow("###mixer", bottom);
        ImGui::DockBuilderDockWindow("###inspector", right);
        ImGui::DockBuilderDockWindow("###playlist", center);
        ImGui::DockBuilderDockWindow("###browser", right);
        showMixer_ = showInspector_ = showPlaylist_ = showBrowser_ = true;
    } else if (ws == "Edicion") {
        right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.24f, nullptr, &center);
        bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.22f, nullptr, &center);
        ImGui::DockBuilderDockWindow("###inspector", right);
        ImGui::DockBuilderDockWindow("###history", right);
        ImGui::DockBuilderDockWindow("###mixer", bottom);
        ImGui::DockBuilderDockWindow("###playlist", center);
        showHistory_ = showInspector_ = showMixer_ = showPlaylist_ = true;
    } else if (ws == "Voice Lab") {
        left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.22f, nullptr, &center);
        bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.35f, nullptr, &center);
        ImGui::DockBuilderDockWindow("###browser", left);
        ImGui::DockBuilderDockWindow("###voicelab", center);
        ImGui::DockBuilderDockWindow("###playlist", bottom);
        showVoiceLab_ = showBrowser_ = showPlaylist_ = true;
    } else if (phone::touch()) {  // una tableta: la cancion y el mezclador. Lo demas, a la derecha y bastante ancho, cuando se pide
        const bool wide = ImGui::GetMainViewport()->WorkSize.x > 1000 * uiScale();
        right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, wide ? 0.29f : 0.44f, nullptr, &center);
        bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, wide ? 0.46f : 0.40f, nullptr, &center);
        for (const char* w : {"###inspector", "###browser", "###history"}) ImGui::DockBuilderDockWindow(w, right);
        ImGui::DockBuilderDockWindow("###voicelab", center);
        ImGui::DockBuilderDockWindow("###mixer", bottom);
        ImGui::DockBuilderDockWindow("###playlist", center);
        showMixer_ = showPlaylist_ = true;
        showInspector_ = wide;
    } else {  // Produccion
        left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.19f, nullptr, &center);
        right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.21f, nullptr, &center);
        bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.43f, nullptr, &center);
        ImGui::DockBuilderDockWindow("###browser", left);
        ImGui::DockBuilderDockWindow("###inspector", right);
        ImGui::DockBuilderDockWindow("###history", right);
        ImGui::DockBuilderDockWindow("###voicelab", center);
        ImGui::DockBuilderDockWindow("###mixer", bottom);
        ImGui::DockBuilderDockWindow("###playlist", center);
        showBrowser_ = showInspector_ = showMixer_ = showPlaylist_ = true;
    }
    ImGui::DockBuilderDockWindow("###tune", bottom ? bottom : center);
    ImGui::DockBuilderDockWindow("###pianoroll", bottom ? bottom : center);
    ImGui::DockBuilderDockWindow("###restore", right ? right : center);
    ImGui::DockBuilderDockWindow("###lyrics", right ? right : center);
    ImGui::DockBuilderDockWindow("###stems", right ? right : center);
    ImGui::DockBuilderDockWindow("###monitor", right ? right : center);
    ImGui::DockBuilderFinish(dockId);
    lastWorkspace_ = ws;
}

// Los paneles laterales crecen y encogen con la ventana (si no, al maximizar se quedan estrechos y con los datos
// cortados). Se respeta la proporcion que tenga cada persona.
static void scaleSidePanels(ImGuiDockNode* node, float k, float least) {
    if (!node || !node->IsSplitNode()) return;
    for (ImGuiDockNode* child : node->ChildNodes) {
        if (!child) continue;
        if (node->SplitAxis == ImGuiAxis_X && !centralOf(child) && centralOf(node))
            child->SizeRef.x = std::max(least, child->SizeRef.x * k);
        scaleSidePanels(child, k, least);
    }
}

void App::drawDockspace() {
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGuiID dock = ImGui::GetID("SurgeDock");
    // Sin distribucion guardada (primer inicio, o el .ini solo tenia la
    // pantalla de inicio): se construye la de Produccion.
    ImGuiDockNode* node = ImGui::DockBuilderGetNode(dock);
    if (!node || (node->IsLeafNode() && node->Windows.Size == 0)) resetLayout_ = true;
    if (!layoutChecked_ && !panelsKnown_ && !resetLayout_ && pendingWorkspace_.empty()) resetLayout_ = centreIsEmpty(dock, *this);
    if (!layoutChecked_ || std::abs(vp->WorkSize.x - dockWidth_) > 1) dockLook_ = 4;
    layoutChecked_ = true;
    if (platform::kIsWeb) {
        // En el navegador la ventana es la pagina: al pasar de ancha a estrecha
        // (girar el movil, redimensionar) se cambia a la distribucion adecuada.
        const int narrow = vp->WorkSize.x < 760 * uiScale() ? 1 : 0;
        if (narrow != lastNarrow_) {
            if (lastNarrow_ != -1 || narrow) pendingWorkspace_ = narrow ? "Movil" : "Produccion";
            lastNarrow_ = narrow;
        }
    }
    // Una tableta que se gira: las medidas de antes no valen. Se reparte de nuevo, con los paneles que hubiera abiertos. De pie, el
    // Inspector se quita: tumbada sale solo, y aquí se llevaría media pantalla. Se abre con «Ajustes».
    if (phone::touch() && node) {
        const bool land = vp->WorkSize.x > vp->WorkSize.y, was = dockWidth_ > 0 ? dockLand_ : node->Size.x > node->Size.y;
        if (land != was && !resetLayout_ && pendingWorkspace_.empty()) {
            for (const auto& panel : panels())
                if (*panel.second && (land || panel.second != &showInspector_)) wanted_.push_back(panel.second);
            resetLayout_ = true;
        }
        dockLand_ = land;
    }
    if (resetLayout_ || !pendingWorkspace_.empty()) {
        buildDefaultLayout(dock, pendingWorkspace_.empty() ? "Produccion" : pendingWorkspace_);
        resetLayout_ = false;
        pendingWorkspace_.clear();
        for (bool* open : wanted_) *open = true;
        dockWidth_ = vp->WorkSize.x;
    }
    wanted_.clear();
    // Al arrancar se compara con el ancho que tenia la distribucion guardada.
    ImGuiDockNode* root = ImGui::DockBuilderGetNode(dock);
    const float before = dockWidth_ > 0 ? dockWidth_ : root ? root->Size.x : 0;
    if (root && before > 0 && (dockWidth_ <= 0 || std::abs(vp->WorkSize.x - before) > 1))
        scaleSidePanels(root, vp->WorkSize.x / before, (phone::touch() ? 310 : vp->WorkSize.x >= 1200 * uiScale() ? 252 : 170) * uiScale());
    dockWidth_ = vp->WorkSize.x;
    ImGui::DockSpaceOverViewport(dock, vp, ImGuiDockNodeFlags_None);
    // En una tableta, con una distribución hecha en el ordenador o al girarla, los paneles de los lados podían dejar la canción en nada.
    if (phone::touch() && dockLook_ > 0 && --dockLook_ == 0) {
        const ImGuiWindow* const w = ImGui::FindWindowByName("Playlist###playlist");
        if (w && w->DockNode && w->DockNode->Size.x < vp->WorkSize.x * 0.4f) resetLayout_ = true;
    }

    if (showPlaylist_) drawPlaylist(*this);
    if (playlistFirst_ > 0) {  // su pestaña delante, sin quitarle el teclado a la ventana que lo tenga
        --playlistFirst_;
        ImGuiWindow* const w = ImGui::FindWindowByName("Playlist###playlist");
        const ImGuiWindow* const nav = ImGui::GetCurrentContext()->NavWindow;
        if (w && w->DockNode && w->DockNode->TabBar) {
            if (nav && nav->RootWindow->DockNode == w->DockNode) ImGui::FocusWindow(w);  // lo tenía otra pestaña del mismo hueco
            else w->DockNode->TabBar->NextSelectedTabId = w->TabId;
        }
    }
    if (showBrowser_) drawBrowser(*this);
    if (showInspector_) drawInspector(*this);
    if (showMixer_) drawMixer(*this);
    if (showVoiceLab_) drawVoiceLab(*this);
    if (showLinks_) linksui::window(*this);
    if (showBeat_) beatui::window(*this);
    if (showMusicAi_) beatui::ai::window(*this);
    if (showSong_) songui::window(*this);
    voiceui::rightsWindow(*this);  // se puede pedir desde cualquiera de las de arriba
    importui::window(*this);
    if (showTune_) drawTune(*this);
    else tuneFocused_ = false;
    if (showRestore_) drawRestore(*this);
    if (showStems_) drawStems(*this);
    if (showPianoRoll_) drawPianoRoll(*this);
    else pianoFocused_ = false;
    if (showLyrics_) drawLyrics(*this);
    if (showPrompter_) drawPrompter(*this);
    if (showFxEditor_) drawFxEditor(*this);
    if (showMaster_) drawMastering(*this);
    if (showVocal_) drawVocal(*this);
    if (showCompose_) drawCompose(*this);
    if (showSmartEdit_) drawSmartEdit(*this);
    if (showHistory_) drawHistoryPanel();
    if (showMonitor_) drawMonitor();
    unsigned open = 0;
    for (size_t i = 0; i < panels().size(); ++i) open |= *panels()[i].second ? 1u << i : 0u;
    if (open != panelsOpen_) ImGui::MarkIniSettingsDirty();
    panelsOpen_ = open;
}

}  // namespace surge
