// Barra superior (transporte, tempo, posicion, estado) y barra de estado.
#include <algorithm>
#include <cmath>

#include "imgui_internal.h"
#include "dsp/pitch/pitch.h"
#include "services/util/sysinfo.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/key_move.h"
#include "ui/mobile/phone.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"
#include "ui/fx/fx.h"
#include "ui/timeline/clip_tools.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;

static void vsep() {
    ImGui::SameLine();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = ImGui::GetFrameHeight();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x + 3, p.y + 3), ImVec2(p.x + 3, p.y + h - 3), col(kBorder));
    ImGui::Dummy(ImVec2(7, h));
    ImGui::SameLine();
}

static bool drawLogo(float s, bool withText = true) {  // true: se ha pulsado
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetFrameHeight();
    // Marca: onda en zigzag dentro de un rombo violeta.
    ImVec2 c(p.x + h * 0.5f, p.y + h * 0.5f);
    const float r = h * 0.46f;
    ImVec2 dia[4] = {ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y)};
    {
        // Rombo con degradado de luz y halo; con la musica, el golpe de graves lo agranda.
        const auto& L = fx::light();
        const float br = L.brightness();
        if (br > 0) {
            fx::additive(dl);
            fx::glowDot(dl, c, r * (1.9f + 0.6f * L.pulse()), col(L.colorAt(0.0f), 0.45f * br));
            fx::normal(dl);
        }
        const unsigned k0 = L.off() ? kVioletHi : L.colorAt(0.0f), k1 = L.off() ? kViolet : L.colorAt(0.10f), k2 = L.off() ? kViolet : L.colorAt(0.22f);
        const ImU32 k[4] = {col(k0), col(k1), col(k2), col(k1)};
        const ImVec2 w = ImGui::GetIO().Fonts->TexUvWhitePixel;
        dl->PrimReserve(6, 4);
        const ImDrawIdx b0 = ImDrawIdx(dl->_VtxCurrentIdx);
        for (int i : {0, 1, 2, 0, 2, 3}) dl->PrimWriteIdx(ImDrawIdx(b0 + i));
        for (int i = 0; i < 4; ++i) dl->PrimWriteVtx(dia[i], w, k[i]);
        dl->AddPolyline(dia, 4, col(mix(k1, 0xFFFFFF, 0.35f), 0.85f), ImDrawFlags_Closed, 1.0f);
    }
    ImVec2 z[5] = {ImVec2(c.x - r * 0.5f, c.y + r * 0.05f), ImVec2(c.x - r * 0.2f, c.y - r * 0.35f),
                   ImVec2(c.x + r * 0.05f, c.y + r * 0.35f), ImVec2(c.x + r * 0.3f, c.y - r * 0.2f),
                   ImVec2(c.x + r * 0.5f, c.y + r * 0.05f)};
    dl->AddPolyline(z, 5, col(0xFFFFFF), 0, std::max(1.5f, 1.8f * s));
    const bool hit = ImGui::InvisibleButton("##logo", ImVec2(h, h));
    ImGui::SetItemTooltip("Apariencia y luces");
    if (!withText) return hit;
    ImGui::SameLine();
    ImGui::PushFont(fonts().semibold);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("SURGE");
    ImGui::PopFont();
    return hit;
}

// Qué pasa con los clips al cambiar el tempo, y las otras formas de ponerlo: con golpes o el de un clip.
void App::tempoMenu() {
    ImGui::TextDisabled("Al cambiar el tempo");
    static const char* const kModes[] = {"Cambiar solo la cuadrícula", "Mover los clips; los bucles lo siguen", "Mover los clips y estirar todo el audio"};
    for (int m : {1, 2, 0})
        if (ImGui::MenuItem(kModes[m], nullptr, settings_.tempoMode == m)) {
            settings_.tempoMode = m;
            std::string err;
            saveSettings(settings_, err);
        }
    ImGui::Separator();
    // Marcar el tempo: la media de los ultimos golpes.
    static std::vector<double> taps;
    const double t = ImGui::GetTime();
    if (!taps.empty() && t - taps.back() > 2.5) taps.clear();
    char tap[48];
    const double beat = taps.size() > 1 ? (taps.back() - taps.front()) / double(taps.size() - 1) : 0;
    std::snprintf(tap, sizeof tap, beat > 0 ? "Sigue... %.1f BPM###tap" : "Marcar con golpes###tap", beat > 0 ? 60 / beat : 0.0);
    if (ImGui::Button(tap, ImVec2(ImGui::GetContentRegionAvail().x, 0))) {
        taps.push_back(t);
        if (taps.size() > 9) taps.erase(taps.begin());
        if (taps.size() > 3) setTempo(std::round(600 * double(taps.size() - 1) / (taps.back() - taps.front())) / 10);
    }
    ImGui::SetItemTooltip("Púlsalo al ritmo de la música, cuatro veces o más");
    const Clip* c = project_.findClip(selectedClip_);
    if (ImGui::MenuItem("Coger el tempo del clip elegido", nullptr, false, c && !c->midi)) clips::adoptTempo(*this);
}

void App::drawTempoControls(bool vertical) {
    const float s = uiScale();
    if (vertical) ImGui::PushItemWidth(150 * s);
    if (vertical) ImGui::TextDisabled("Tempo");
    ImGui::SetNextItemWidth((vertical ? 170.0f : 70.0f) * s);
    // El tempo se aplica al soltar: mueve la cancion entera, y con el audio estirado hay que calcularlo.
    static float bpm = 0;
    static bool held = false;
    if (!held) bpm = float(project_.bpm);
    ImGui::PushFont(fonts().mono);
    ImGui::DragFloat("##bpm", &bpm, 0.05f, 20.0f, 999.0f, "%.2f BPM", ImGuiSliderFlags_AlwaysClamp);
    held = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit()) setTempo(std::round(double(bpm) * 100) / 100);
    ImGui::PopFont();
    ImGui::SetItemTooltip("Tempo de la canción: arrastra, o doble clic para escribir.\nClic derecho: qué pasa con los clips, y marcarlo con golpes.");
    ImGui::OpenPopupOnItemClick("##tempoctx", ImGuiPopupFlags_MouseButtonRight);
    if (ImGui::BeginPopup("##tempoctx")) {
        tempoMenu();
        ImGui::EndPopup();
    }
    if (!vertical) ImGui::SameLine();
    if (vertical) ImGui::TextDisabled("Compás");
    ImGui::SetNextItemWidth((vertical ? 170.0f : 54.0f) * s);
    signatureCombo();
    if (!vertical) ImGui::SameLine();
    if (vertical) ImGui::TextDisabled("Tonalidad");
    ImGui::SetNextItemWidth((vertical ? 170.0f : 64.0f) * s);
    keyCombo();
    if (vertical) {
        drawSnapControl();
        ImGui::PopItemWidth();
    }
}

void App::signatureCombo() {
    static const char* sigs[] = {"4/4", "3/4", "6/8", "2/4", "5/4", "7/8", "12/8"};
    static const int sigN[] = {4, 3, 6, 2, 5, 7, 12}, sigD[] = {4, 4, 8, 4, 4, 8, 8};
    int cur = 0;
    for (int i = 0; i < 7; ++i)
        if (project_.timeSigNum == sigN[i] && project_.timeSigDen == sigD[i]) cur = i;
    if (ui::combo("##ts", &cur, sigs, 7)) {
        beginEdit("Compás");
        project_.timeSigNum = sigN[cur];
        project_.timeSigDen = sigD[cur];
        endEdit();
    }
    ImGui::SetItemTooltip("Compás");
}

void App::keyCombo() {
    static const char* keys[] = {"-",  "C",  "C#", "D",  "Eb", "E",   "F",   "G",   "F#", "Ab", "A",
                                 "Bb", "B",  "Cm", "C#m", "Dm", "Ebm", "Em", "Fm", "F#m", "Gm", "G#m",
                                 "Am", "Bbm", "Bm"};
    int kc = 0;
    for (int i = 0; i < IM_ARRAYSIZE(keys); ++i)
        if (project_.key == keys[i]) kc = i;
    if (ui::combo("##key", &kc, keys, IM_ARRAYSIZE(keys))) setKey(kc == 0 ? "" : keys[kc]);
    ImGui::SetItemTooltip("Tonalidad de la canción. Se pone sola al importar o al crear una instrumental, y aquí la cambias.\nCambiarla no mueve las notas: después puedes pasar la música a ese tono con un botón.");
}

void App::setKey(const std::string& key) {
    const auto last = musicKey_.find(history_.topId());
    const std::string was = last == musicKey_.end() ? project_.key : last->second;
    beginEdit("Tonalidad");
    project_.key = key;
    endEdit();
    if (producer_.stepping) return;  // el asistente ya dice lo que hace
    musicKey_[history_.topId()] = was;
    offerKey(was);
}

void App::offerKey(const std::string& was) {
    const ui::KeyMove m = ui::keyMove(project_, was);
    if (!m.any()) return;
    const bool guess = m.heard && !m.notes;   // lo que habia puesto el programa al oir el audio: se dice sin dar por hecho que quiera moverlo
    const bool music = (m.notes || (m.audio && m.moves())) && m.from >= 0 && (m.semitones || !m.sameMode());
    const std::string now = pitch::keyName(m.to, m.now), there = pitch::keyName(m.to, m.from < 0 ? m.now : m.old);  // al moverla conserva su modo
    const uint64_t step = history_.topId();
    std::vector<std::pair<std::string, std::function<void()>>> what;
    // La orden de siempre parte del tono en el que está la música y deja puesto el nuevo. Va en el mismo paso que la etiqueta: deshacer lo devuelve todo.
    if (m.moves()) what.push_back({(guess ? "Que el audio pase a " : "Pasar la música a ") + there, [this, was, n = m.semitones, step, title = "Pasar la música a " + there] {
        const std::string label = project_.key;
        if (history_.topId() != step) beginEdit(title);
        ++editGroup_;
        project_.key = was;
        std::string r;
        const bool ok = runCommand("project.transpose " + std::to_string(n), r);
        if (!ok) project_.key = label;
        else musicKey_.erase(step);
        --editGroup_;
        endEdit();
        toast(r, ok ? kGreen : kYellow, 5);
    }});
    if (m.tune) what.push_back({music ? "Solo el autotune" : "Poner el autotune en " + now, [this, m, now, step] {
        if (history_.topId() != step) beginEdit("Tono del autotune");
        for (Track& t : project_.tracks)
            for (Effect& e : t.inserts)
                if (e.type == FxType::Tune) e.params[size_t(fxp::TuneKey)] = float(m.to), e.params[size_t(fxp::TuneScale)] = float(int(m.now));
        endEdit();
        toast("Autotune en " + now, kGreen, 4);
    }});
    if ((!m.notes || guess) && what.size() > 1) std::swap(what[0], what[1]);  // con una base grabada, lo que casi siempre falta es el autotune
    std::string text = "La tonalidad dice ahora " + now + ", pero " + (music ? "la música sigue en " + pitch::keyName(m.from, m.old) : "el autotune sigue en " + pitch::keyName(m.tuneKey, m.tuneScale)) + ".";
    if (guess && !m.tune) text = "Tonalidad: " + now + ". El audio suena igual que antes; si lo que quieres es que cambie de tono, pásalo.";
    if (music && !m.sameMode()) text += std::string(" De ") + (m.old == pitch::Scale::Major ? "mayor a menor" : "menor a mayor") + " no se puede pasar sola.";
    offer(text, std::move(what), kYellow, 25);
    toasts_.back().tag = "deshacer";
}

void App::drawSnapControl() {
    const float s = uiScale();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Ajuste");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(108 * s);
    snapCombo();
}

void App::snapCombo() {
    if (ui::beginCombo("##snap", snapModeName(snap_))) {
        for (int i = 0; i < int(SnapMode::Count); ++i)
            if (ImGui::Selectable(snapModeName(SnapMode(i)), int(snap_) == i)) snap_ = SnapMode(i);
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Ajuste a cuadrícula (manten Alt para moverte libremente)");
}

// Fondo de la barra y tira de luz de su borde inferior. En "con la musica" la tira ES el espectro real de la
// salida: graves en el centro y agudos hacia los lados; en silencio queda una linea fina.
static void drawLightStrip(ImDrawList* dl, ImVec2 a, ImVec2 b, float s) {
    const unsigned top = mix(kBg, kPanelHi, 0.60f);
    dl->AddRectFilledMultiColor(a, b, col(top), col(top), col(kBg), col(kBg));
    const auto& L = fx::light();
    const float br = L.brightness();
    if (br <= 0) {
        dl->AddRectFilled(ImVec2(a.x, b.y - 1), b, col(kBorder));
        return;
    }
    const float cx = (a.x + b.x) * 0.5f, half = (b.x - a.x) * 0.5f;
    fx::additive(dl);
    const bool music = L.cfg.mode == fx::RgbMode::Music && !L.cfg.reduceMotion;
    const int n = music ? 96 : 24;
    auto tone = [&](float x) { return L.colorAt((x - a.x) / (1500.0f * s)); };
    for (int i = 0; i < n; ++i) {
        const float x0 = a.x + 2 * half * float(i) / float(n), x1 = a.x + 2 * half * float(i + 1) / float(n);
        const unsigned c0 = tone(x0), c1 = tone(x1);
        if (music) {
            const float e = L.band(std::fabs((x0 + x1) * 0.5f - cx) / half);
            const float al = br * (0.30f + 0.70f * e), h = (2.0f + 15.0f * e * e) * s, g = (8.0f + 26.0f * e) * s;
            dl->AddRectFilledMultiColor(ImVec2(x0, b.y - g), ImVec2(x1, b.y), col(c0, 0), col(c1, 0), col(c1, 0.40f * al), col(c0, 0.40f * al));
            dl->AddRectFilled(ImVec2(x0 + 0.75f * s, b.y - h), ImVec2(x1 - 0.75f * s, b.y), col(c0, al));
        } else {
            auto al = [&](float x) { const float d = std::fabs(x - cx) / half; return br * (1.0f - 0.45f * d * d); };
            const float g = 22 * s;
            dl->AddRectFilledMultiColor(ImVec2(x0, b.y - g), ImVec2(x1, b.y - 2 * s), col(c0, 0), col(c1, 0), col(c1, 0.30f * al(x1)), col(c0, 0.30f * al(x0)));
            dl->AddRectFilledMultiColor(ImVec2(x0, b.y - 2 * s), ImVec2(x1, b.y), col(c0, al(x0)), col(c1, al(x1)), col(c1, al(x1)), col(c0, al(x0)));
        }
    }
    fx::normal(dl);
}

void App::askSaveAs() {
    // Primero el nombre, que es lo que casi siempre se quiere cambiar, y despues donde.
    pathPromptTitle_ = platform::kIsWeb ? "La copia se guarda en este navegador y la canción de antes se queda como estaba. ¿Cómo se llama?"
                                        : "La canción de antes se queda como estaba. ¿Cómo se llama la nueva? Después eliges la carpeta.";
    pathPromptName_ = true;
    std::snprintf(pathPromptBuf_, sizeof pathPromptBuf_, "%s", project_.name.c_str());
    pathPromptCallback_ = [this](const std::string& name) {
        const std::string dir = settings_.projectsDir;
        const auto r = platform::pickFolder("Carpeta donde guardar «" + name + "»", dir);
        if (r.available && (!r.accepted || r.paths.empty())) return;
        saveProjectAs(r.available ? r.paths[0] : dir, name);
    };
    showPathPrompt_ = true;
}

void App::fileMenu() {
    const bool hp = hasProject_;
    if (ImGui::MenuItem("Nuevo proyecto...", platform::kIsWeb ? nullptr : ui::keys("Ctrl+N"))) showNewProject_ = true;  // en el navegador abre otra ventana
    if (ImGui::MenuItem("Abrir proyecto...", ui::keys("Ctrl+O"))) requestOpenProject();
    if (ImGui::MenuItem("Guardar", ui::keys("Ctrl+S"), false, hp)) saveProject();
    if (ImGui::MenuItem("Guardar como...", nullptr, false, hp)) askSaveAs();
    if (ImGui::MenuItem(platform::kIsWeb ? "Descargar el proyecto (.zip)..." : "Guardar una copia en ZIP...", nullptr, false, hp && !zipping_)) downloadProject();
    ImGui::Separator();
    if (ImGui::MenuItem("Importar audio...", ui::keys("Ctrl+I"))) requestImportDialog();
    if (!platform::kIsWeb && ImGui::MenuItem("Audio desde enlaces...")) openWindow(&showLinks_);
    if (ImGui::MenuItem("Importar MIDI (.mid)...", nullptr, false, hp)) importMidiDialog();
    ImGui::Separator();
    if (ImGui::MenuItem("Exportar la canción...", ui::keys("Ctrl+E"), false, hp)) showExport_ = true;
    if (ImGui::MenuItem("Exportar MIDI de todo el proyecto (.mid)...", nullptr, false, hp)) exportMidi("");
    ImGui::Separator();
    if (!platform::kIsWeb && ImGui::MenuItem("Abrir carpeta del proyecto", nullptr, false, !projectFile_.empty())) platform::revealInFileManager(projectDir());
    if (ImGui::MenuItem("Cerrar proyecto", nullptr, false, hp)) leaveProject([this] { closeProject(); });
}

void App::windowsMenu() {
    const char* const pc = platform::kIsWeb ? "Solo en la app de PC" : nullptr;
    const struct {
        const char* label;
        bool* open;
        const char* note = nullptr;
    } items[] = {{"Playlist", &showPlaylist_, platform::kIsWeb ? nullptr : ui::keys("F5")},
                 {"Mezclador", &showMixer_, ui::keys("F9")},
                 {"Piano roll", &showPianoRoll_, ui::keys("F7")},
                 {"Navegador", &showBrowser_},
                 {"Inspector", &showInspector_},
                 {"Editor de efectos", &showFxEditor_},
                 {"Historial y revisiones", &showHistory_},
                 {"Voces (RVC): Voice Lab", &showVoiceLab_, pc},
                 {"Audio desde enlaces", &showLinks_, pc},
                 {"Canción desde la letra", &showSong_},
                 {"Crear una instrumental", &showBeat_},
                 {"IA de música", &showMusicAi_, pc},
                 {"SURGE TUNE (afinación)", &showTune_},
                 {"Restaurar audio", &showRestore_},
                 {"Separar pistas", &showStems_, pc},
                 {"Mastering", &showMaster_},
                 {"Voz inteligente", &showVocal_},
                 {"SURGE PRODUCER (asistente)", &showProducer_},
                 {"Composición (acordes, batería, melodía)", &showCompose_},
                 {"Edición inteligente (silencios, respiraciones, golpes, dobles)", &showSmartEdit_},
                 {"Letras", &showLyrics_},
                 {"Apuntador (letra grande)", &showPrompter_},
                 {"Monitor del sistema", &showMonitor_}};
    for (const auto& w : items)
        if (ImGui::MenuItem(w.label, w.note, *w.open)) w.open == &showPianoRoll_ ? togglePianoRoll() : toggleWindow(w.open);
}

void App::drawTopBar() {
    const float s = uiScale();
    const bool touch = phone::touch();  // una tableta: botones de 44, y en la barra, menos cosas
    const float h = (touch ? 58.0f : 44.0f) * s;
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::PushStyleColor(ImGuiCol_WindowBg, vec(kBg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10 * s, 6 * s));
    if (ImGui::BeginViewportSideBar("##TopBar", vp, ImGuiDir_Up, h,
                                    ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNavInputs)) {
        const float btn = ImGui::GetFrameHeight() + 2 * s;
        {
            ImDrawList* bl = ImGui::GetWindowDrawList();
            const ImVec2 b(vp->Pos.x + vp->Size.x, vp->Pos.y + h);
            bl->PushClipRect(vp->Pos, b, false);
            drawLightStrip(bl, vp->Pos, b, s);
            bl->PopClipRect();
        }
        // Pantallas estrechas (movil): solo transporte y acciones; el resto pasa al menu.
        const bool compact = vp->Size.x < (touch ? 1500 : 1100) * s, roomy = touch && vp->Size.x > 1000 * s;
        const bool medium = !compact && vp->Size.x < 1640 * s;  // sin estadisticas ni botones pendientes
        const bool tiny = vp->Size.x < 520 * s, tight = medium && vp->Size.x < 1500 * s;
        // Con sitio: un menu «Archivo» con su nombre y los botones de las tres ventanas grandes. Si no, todo detras del engranaje.
        const bool named = !touch && vp->Size.x > 860 * s, views = named && (compact || vp->Size.x > 1240 * s);
        // Lo de la derecha (guardar, exportar y el menu) tiene que verse siempre. Lo que no quepa a la izquierda se encoge por este
        // orden: el nombre, el estado y el ajuste, que tambien esta en el menu.
        const float sp = ImGui::GetStyle().ItemSpacing.x;
        const float rightW = (views ? (btn + sp) * 3 + 7 + sp : 0) + (compact ? (btn + sp) * (tiny ? 3 : 5) : (medium ? 0 : 238 * s + sp) + (btn + sp) * 4);
        static float rest = 0, snapW = 0;  // lo que ocuparon los demas en el fotograma anterior
        const char* const state = !hasProject_ ? "" : isDirty() ? (projectFile_.empty() ? "sin guardar" : "cambios sin guardar") : saveTicket_ ? "guardando..." : projectFile_.empty() ? "sin guardar" : "guardado";
        const float stateRoom = ImGui::CalcTextSize("cambios sin guardar").x;  // siempre el mismo sitio: al guardar no se mueve ningun boton
        const unsigned stateCol = isDirty() ? kYellow : saveTicket_ || projectFile_.empty() ? kText2 : kGreen;
        float nameMax = (medium ? 200 : 320) * s;
        bool dot = false, snap = true;
        if (hasProject_ && !compact) {
            const float most = nameMax, enough = std::min(130 * s, ImGui::CalcTextSize(project_.name.c_str()).x);
            const float room = vp->Size.x - 2 * ImGui::GetStyle().WindowPadding.x - rightW - 14 * s - rest;
            for (int k = 0; k < 3; ++k) {
                dot = k > 0, snap = k < 2;
                const float left = room - (dot ? 10 * s : stateRoom) - (snap ? snapW : 0);
                nameMax = std::clamp(left, 80 * s, most);
                if (left >= enough) break;
            }
        }
        float nameW = 0, stateW = 0, snapNow = 0;
        ImGui::SetCursorPosY((h - btn) * 0.5f);
        if (drawLogo(s, !tiny && !tight)) showAppearance_ = !showAppearance_;
        if (named) {
            ImGui::SameLine();
            if (ImGui::Button("Archivo", ImVec2(0, btn))) ImGui::OpenPopup("##archivo");
            ImGui::SetItemTooltip("Nuevo, abrir, guardar, importar y exportar");
            ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 4 * s));
            if (ImGui::BeginPopup("##archivo")) {
                fileMenu();
                if (!platform::kIsWeb && ImGui::MenuItem("Salir") && requestQuit()) quitConfirmed_ = true;
                ImGui::EndPopup();
            }
        }
        vsep();

        // Proyecto y estado de guardado.
        ImGui::AlignTextToFramePadding();
        if (compact) {
            // Solo un punto de estado: verde guardado, amarillo cambios.
            ImVec2 p = ImGui::GetCursorScreenPos();
            float hh = ImGui::GetFrameHeight();
            ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + 5 * s, p.y + hh / 2), 4 * s,
                                                        col(!hasProject_ || saveTicket_ || (!isDirty() && projectFile_.empty()) ? kText2 : isDirty() ? kYellow : kGreen));
            ImGui::Dummy(ImVec2(10 * s, hh));
            ImGui::SetItemTooltip("%s", !hasProject_ ? "Sin proyecto" : isDirty() || projectFile_.empty() ? "Cambios sin guardar" : saveTicket_ ? "Guardando..." : "Guardado");
        } else if (hasProject_) {
            const std::string name = fitText(project_.name.c_str(), nameMax);
            ImGui::TextUnformatted(name.c_str());
            nameW = ImGui::GetItemRectSize().x;
            if (name != project_.name) ImGui::SetItemTooltip("%s", project_.name.c_str());
            ImGui::SameLine();
            if (dot) {
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const float hh = ImGui::GetFrameHeight();
                ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + 5 * s, p.y + hh * 0.5f), 4 * s, col(stateCol));
                ImGui::Dummy(ImVec2(10 * s, hh));
                ImGui::SetItemTooltip("%s", state);
            } else {
                ImGui::TextColored(vec(stateCol), "%s", state);
            }
            stateW = ImGui::GetItemRectSize().x;
            if (!dot && stateW < stateRoom) {
                ImGui::SameLine(0, 0);
                ImGui::Dummy(ImVec2(stateRoom - stateW, 1));
                stateW = stateRoom;
            }
        } else {
            ImGui::TextDisabled("Sin proyecto");
        }
        vsep();

        const bool hp = hasProject_;
        if (!compact || roomy) {
        if (iconButton("undo", Icon::Undo, btn, false, !hp || !history_.canUndo(),
                       history_.canUndo() ? ("Deshacer: " + history_.undoLabel() + "  (Ctrl+Z; escribiendo: Ctrl+Alt+Z)").c_str() : "Deshacer"))
            undo();
        ImGui::SameLine();
        if (iconButton("redo", Icon::Redo, btn, false, !hp || !history_.canRedo(),
                       history_.canRedo() ? ("Rehacer: " + history_.redoLabel() + "  (Ctrl+Y; escribiendo: Ctrl+Alt+Y)").c_str() : "Rehacer"))
            redo();
        vsep();
        }

        // Transporte.
        const bool playing = engine_.playRequested();
        // En un telefono estrecho no cabe todo: al inicio se va tambien pulsando Detener dos veces.
        const bool slim = vp->Size.x < 420 * s;
        if (!slim && iconButton("start", Icon::ToStart, btn, false, !hp, "Ir al inicio (Inicio)")) seek(0);
        if (!tiny && (!touch || roomy)) {
        ImGui::SameLine();
        if (iconButton("back", Icon::Back, btn, false, !hp, "Retroceder un compás")) {
            double bar = project_.samplesPerBar();
            int64_t cur = engine_.position();
            seek(int64_t(std::max(0.0, std::ceil(double(cur) / bar - 1.0001) * bar)));
        }
        }
        if (!slim) ImGui::SameLine();
        if (iconButton("play", playing ? Icon::Pause : Icon::Play, btn, playing, !hp,
                       playing ? "Pausa" : "Reproducir (Espacio)", kGreen)) {
            if (playing)
                pause();
            else
                play();
        }
        ImGui::SameLine();
        if (iconButton("stop", Icon::Stop, btn, false, !hp, "Detener (vuelve a donde empezó; otra vez: al inicio)"))
            stopTransport();
        {
            ImGui::SameLine();
            const bool recOn = rec_.active;
            const bool blink = recOn && std::fmod(ImGui::GetTime(), 1.0) < 0.5;
            std::string tip = recOn ? "Detener la grabación (Ctrl+R)"
                                    : "Grabar en la pista armada (Ctrl+R). Sin pista armada: en la seleccionada.";
            if (engine_.inCountIn()) tip = "Cuenta previa...";
            if (iconButton("rec", Icon::Record, btn, recOn && !blink, lat_.running, tip.c_str(), kRed)) toggleRecord();
        }
        if (!tiny) {
            ImGui::SameLine();
            if (iconButton("loop", Icon::Loop, btn, hp && project_.loopEnabled, !hp, "Bucle (L)", kCyan)) toggleLoop();
        }
        if (!compact || roomy) {
            ImGui::SameLine();
            if (iconButton("metro", Icon::Metronome, btn, settings_.metronome, false,
                           "Metrónomo (clic derecho o pulsación larga: volumen y cuenta previa)", kCyan)) {
                settings_.metronome = !settings_.metronome;
                std::string err;
                saveSettings(settings_, err);
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup("##metropop");
            if (ImGui::BeginPopup("##metropop")) {
                ui::checkbox("Metrónomo al reproducir y grabar", &settings_.metronome);
                ImGui::SetNextItemWidth(180 * s);
                ui::sliderFloat("Volumen", &settings_.metronomeGainDb, -40.0f, 6.0f, "%.0f dB");
                ImGui::TextUnformatted("Cuenta previa al grabar");
                ui::radio("Ninguna", &settings_.countInBars, 0);
                ImGui::SameLine();
                ui::radio("1 compás", &settings_.countInBars, 1);
                ImGui::SameLine();
                ui::radio("2", &settings_.countInBars, 2);
                if (ImGui::Button("Audio y grabación...")) {
                    showAudioSettings_ = true;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
        }
        vsep();

        if (hp && compact) {
            // Posicion reducida (solo tiempo).
            const int64_t pos = engine_.position();
            ImGui::PushFont(fonts().mono);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(vec(playing ? kGreen : kText), "%s", formatTime(double(pos) / project_.sampleRate).c_str());
            ImGui::PopFont();
            ImGui::SetItemTooltip("%s", formatBarsBeats(pos).c_str());
        }

        // Tempo / compas / tonalidad.
        if (hp && !compact) {
            drawTempoControls(false);
            vsep();

            // Posicion.
            const int64_t pos = engine_.position();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            ImVec2 p0 = ImGui::GetCursorScreenPos();
            ImGui::PushFont(fonts().monoLarge);
            std::string t = formatTime(double(pos) / project_.sampleRate);
            std::string bb = formatBarsBeats(pos);
            ImVec2 ts = ImGui::CalcTextSize("00:00.000");
            ImGui::PopFont();
            ImGui::PushFont(fonts().mono);
            ImVec2 bs = ImGui::CalcTextSize("000.0.000");
            ImGui::PopFont();
            float bw = ts.x + bs.x + 34 * s;
            float bh = btn;
            dl->AddRectFilled(p0, ImVec2(p0.x + bw, p0.y + bh), col(displayBg()), 6.0f * s);
            dl->AddRect(p0, ImVec2(p0.x + bw, p0.y + bh), col(playing ? mix(kBorder, kGreen, 0.45f) : kBorder), 6.0f * s);
            ImGui::PushFont(fonts().monoLarge);
            dl->AddText(ImVec2(p0.x + 10 * s, p0.y + (bh - ts.y) * 0.5f), col(playing ? kGreen : kText), t.c_str());
            ImGui::PopFont();
            ImGui::PushFont(fonts().mono);
            dl->AddText(ImVec2(p0.x + ts.x + 24 * s, p0.y + (bh - bs.y) * 0.5f), col(kVioletHi), bb.c_str());
            ImGui::PopFont();
            ImGui::InvisibleButton("##pos", ImVec2(bw, bh));
            ImGui::SetItemTooltip("Posición: tiempo (min:seg.ms) y musical (compas.tiempo.milesimas)");
            if (snap) {
                const float before = ImGui::GetItemRectMax().x;
                vsep();
                if (tight) ImGui::SetNextItemWidth(108 * s), snapCombo();  // sin su nombre: lo dice al pasar por encima
                else drawSnapControl();
                snapW = snapNow = ImGui::GetItemRectMax().x - before;
            }
        }

        // Lado derecho: estado y acciones.
        float avail = (ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x);
        // Tras el ultimo elemento (no GetCursorPosX, que ya apunta a la linea siguiente).
        const float afterLast = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x;
        rest = afterLast - ImGui::GetStyle().WindowPadding.x - nameW - stateW - snapNow;
        ImGui::SameLine(std::max(afterLast + 14 * s, avail - rightW));
        auto st = engine_.stats();
        if (!compact && !medium) {  // en una ventana mas estrecha, lo del audio se lee abajo, en la barra de estado
        ImGui::PushFont(fonts().mono);
        ImGui::AlignTextToFramePadding();
        unsigned cpuCol = st.cpuLoad > 0.8f ? kRed : (st.cpuLoad > 0.5f ? kYellow : kText2);
        ImGui::TextColored(vec(cpuCol), "DSP %3.0f%%", st.cpuLoad * 100);
        ImGui::SetItemTooltip("Carga del callback de audio respecto al tiempo disponible.\nPico: %.0f%%  Sobrecargas: %llu",
                              st.cpuLoadPeak * 100, (unsigned long long)st.overloads);
        ImGui::SameLine();
        static double memT = -10;
        static uint64_t mem = 0;
        if (ImGui::GetTime() - memT > 1.0) {
            mem = processMemoryBytes();
            memT = ImGui::GetTime();
        }
        ImGui::TextColored(vec(kText2), "%s", formatBytes(mem).c_str());
        ImGui::SetItemTooltip("Memoria usada por SURGE STUDIO AI");
        ImGui::SameLine();
        if (st.running)
            ImGui::TextColored(vec(st.nullBackend ? kYellow : kText2), "%.1f ms", st.reportedOutputLatencyMs);
        else
            ImGui::TextColored(vec(kRed), "-- ms");
        ImGui::SetItemTooltip("Latencia de salida ESTIMADA a partir del búfer del controlador.\nNo es una medición "
                              "física de ida y vuelta.");
        ImGui::PopFont();
        ImGui::SameLine();
        {
            ImVec2 p = ImGui::GetCursorScreenPos();
            float hh = ImGui::GetFrameHeight();
            unsigned dc = !st.running ? kRed : (st.nullBackend ? kYellow : kGreen);
            ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + 5 * s, p.y + hh / 2), 4.5f * s, col(dc));
            ImGui::Dummy(ImVec2(12 * s, hh));
            ImGui::SetItemTooltip("%s", !st.running ? "Motor de audio detenido"
                                        : st.nullBackend ? "Sin dispositivo de salida (modo silencioso)"
                                                         : ("Motor activo: " + st.backend + " - " + deviceLabel(st.deviceName)).c_str());
            if (ImGui::IsItemClicked()) showAudioSettings_ = true;
        }
        ImGui::SameLine();
        }
        if (views) {
            if (iconButton("playlist", Icon::Playlist, btn, hp && showPlaylist_, !hp, platform::kIsWeb ? "Playlist: la lista de pistas" : "Playlist: la lista de pistas (F5)")) toggleWindow(&showPlaylist_);
            ImGui::SameLine();
            if (iconButton("pianoroll", Icon::Keys, btn, hp && showPianoRoll_, !hp, "Piano roll: las notas (F7)")) togglePianoRoll();
            ImGui::SameLine();
            if (iconButton("mixer", Icon::Mixer, btn, hp && showMixer_, !hp, "Mezclador (F9)")) toggleWindow(&showMixer_);
            vsep();
        }
        if (compact) {
            if (iconButton("import", Icon::Plus, btn, false, false, "Importar audio")) requestImportDialog();
            ImGui::SameLine();
        }
        if (!tiny) {
            if (iconButton("save", Icon::Save, btn, false, !hp, "Guardar (Ctrl+S)")) saveProject();
            ImGui::SameLine();
        }
        if (iconButton("export", Icon::Export, btn, false, !hp, "Exportar (Ctrl+E)")) showExport_ = true;
        ImGui::SameLine();
        if (!tiny) {
            if (iconButton("ai", Icon::Spark, btn, showProducer_, false,
                           "SURGE PRODUCER: pídeselo con tus palabras.\n«Sube la voz», «hazme un trap triste», «déjala lista para Spotify»...",
                           kVioletHi)) {
                toggleWindow(&showProducer_);
                producer_.focusInput = showProducer_ && mayFocus();
            }
            ImGui::SameLine();
        }
        if (iconButton("menu", Icon::Gear, btn, false, false, named ? "Más: crear, ventanas, grabación, audio y apariencia" : "Menú")) ImGui::OpenPopup("##mainmenu");
        if (ImGui::BeginPopup("##mainmenu")) {
            if (ImGui::MenuItem("Buscar una orden...", ui::keys("Ctrl+K"))) showCommandPalette_ = true;
            ImGui::Separator();
            if (compact && hp) {
                if (ImGui::MenuItem("Deshacer", nullptr, false, history_.canUndo())) undo();
                if (ImGui::MenuItem("Rehacer", nullptr, false, history_.canRedo())) redo();
                if (beginSubmenu("Tempo, compás y ajuste")) {
                    drawTempoControls(true);
                    endSubmenu();
                }
                if (ImGui::MenuItem("Bucle", nullptr, project_.loopEnabled)) toggleLoop();
                ImGui::Separator();
            } else if (hp && !snap && beginSubmenu("Tempo, compás y ajuste")) {
                drawTempoControls(true);
                endSubmenu();
            }
            if (hp && beginSubmenu("Edición de clips")) {
                const bool sel = !selectedClipIds().empty();
                if (ImGui::MenuItem("Copiar", ui::keys("Ctrl+C"), false, sel)) copySelection(false);
                if (ImGui::MenuItem("Cortar", ui::keys("Ctrl+X"), false, sel)) copySelection(true);
                if (ImGui::MenuItem("Pegar en el cursor", ui::keys("Ctrl+V"), false, hasClipboard())) pasteClipboard();
                if (ImGui::MenuItem("Duplicar", ui::keys("Ctrl+D"), false, sel)) duplicateSelection();
                if (ImGui::MenuItem("Dividir en el cursor", ui::keys("S"), false, sel)) splitAtPlayhead();
                if (ImGui::MenuItem("Eliminar", ui::keys("Supr"), false, sel)) deleteSelection();
                ImGui::Separator();
                if (ImGui::MenuItem("Empujar a la izquierda", ui::keys("Izquierda"), false, sel)) nudgeSelection(-1, false);
                if (ImGui::MenuItem("Empujar a la derecha", ui::keys("Derecha"), false, sel)) nudgeSelection(1, false);
                ImGui::Separator();
                if (ImGui::MenuItem("Seleccionar todos los clips", ui::keys("Ctrl+A"))) selectAllClips();
                if (ImGui::MenuItem("Crossfades automáticos al solapar", nullptr, project_.autoCrossfades)) {
                    beginEdit(project_.autoCrossfades ? "Desactivar crossfades" : "Activar crossfades");
                    project_.autoCrossfades = !project_.autoCrossfades;
                    endEdit();
                }
                if (ImGui::MenuItem("Quitar selección", ui::keys("Esc"), false, sel)) clearClipSelection();
                endSubmenu();
            }
            if (!named) fileMenu(), ImGui::Separator();
            if (ImGui::MenuItem("Canción desde la letra...")) openSong();
            if (ImGui::MenuItem("Crear una instrumental...")) openBeat();
            if (hp && beginSubmenu("Nueva pista de instrumento")) {
                instrumentMenu();
                endSubmenu();
            }
            ImGui::Separator();
            if (beginSubmenu("Ventanas")) {
                windowsMenu();
                endSubmenu();
            }
            if (beginSubmenu("Espacio de trabajo")) {
                // Lo que se guarda en los ajustes es el primero, sin tilde desde la 0.1.
                constexpr std::pair<const char*, const char*> kSpaces[] = {{"Produccion", "Producción"}, {"Edicion", "Edición"}, {"Mezcla", "Mezcla"}, {"Voice Lab", "Voice Lab"}, {"Movil", "Móvil"}};
                for (const auto& [ws, label] : kSpaces)
                    if (ImGui::MenuItem(label, nullptr, lastWorkspace_ == ws)) pendingWorkspace_ = ws;
                auto mine = listWorkspaces();
                if (!mine.empty()) ImGui::Separator();
                for (auto& w : mine)
                    if (ImGui::MenuItem(w.c_str())) {
                        std::string err;
                        if (!readFileToString(configDirectory() / "workspaces" / pathFromUtf8(w + ".ini"), pendingIni_,
                                              err))
                            toast(err, kRed);
                        lastWorkspace_ = w;
                    }
                ImGui::Separator();
                if (ImGui::MenuItem("Guardar espacio actual...")) showSaveWorkspace_ = true;
                endSubmenu();
            }
            ImGui::Separator();
            if (beginSubmenu("Grabación")) {
                if (ImGui::MenuItem(rec_.active ? "Detener grabación" : "Grabar", ui::keys("Ctrl+R"), false, !lat_.running))
                    toggleRecord();
                const Track* sel = project_.findTrack(selectedTrack_);
                if (ImGui::MenuItem("Armar pista seleccionada", nullptr, sel && sel->armed, sel && !rec_.active))
                    armTrack(selectedTrack_, !sel->armed);
                ImGui::Separator();
                const bool hasPunch = project_.punchOut > project_.punchIn;
                if (ImGui::MenuItem("Pinchazo automático", nullptr, project_.punchEnabled && hasPunch,
                                    hasPunch && !rec_.active)) {
                    beginEdit("Pinchazo");
                    project_.punchEnabled = !project_.punchEnabled;
                    endEdit();
                }
                if (ImGui::MenuItem("Región de pinchazo = zona de bucle", nullptr, false,
                                    project_.loopEnd > project_.loopStart && !rec_.active))
                    setPunchRange(project_.loopStart, project_.loopEnd, true);
                ImGui::TextDisabled("Alt + arrastrar en la regla marca la región");
                if (ImGui::MenuItem("Preroll: ninguno", nullptr, settings_.preRollBars == 0)) settings_.preRollBars = 0;
                if (ImGui::MenuItem("Preroll: 1 compás", nullptr, settings_.preRollBars == 1)) settings_.preRollBars = 1;
                if (ImGui::MenuItem("Preroll: 2 compases", nullptr, settings_.preRollBars == 2)) settings_.preRollBars = 2;
                ImGui::Separator();
                ImGui::MenuItem("Metrónomo", nullptr, &settings_.metronome);
                if (ImGui::MenuItem("Cuenta previa: ninguna", nullptr, settings_.countInBars == 0)) settings_.countInBars = 0;
                if (ImGui::MenuItem("Cuenta previa: 1 compás", nullptr, settings_.countInBars == 1)) settings_.countInBars = 1;
                if (ImGui::MenuItem("Cuenta previa: 2 compases", nullptr, settings_.countInBars == 2)) settings_.countInBars = 2;
                ImGui::MenuItem("Monitorizar la entrada", nullptr, &settings_.monitorInput);
                if (ImGui::MenuItem("Entrada y latencia...")) showAudioSettings_ = true;
                endSubmenu();
            }
            if (ImGui::MenuItem("Audio y dispositivos...")) showAudioSettings_ = true;
            if (beginSubmenu("Tamaño de la interfaz")) {
                for (float sc : {0.85f, 1.0f, 1.15f, 1.25f, 1.5f, 1.75f, 2.0f}) {
                    char lbl[16];
                    std::snprintf(lbl, sizeof lbl, "%d %%", int(sc * 100 + 0.5f));
                    if (ImGui::MenuItem(lbl, nullptr, std::fabs(settings_.uiScale - sc) < 0.01f)) {
                        settings_.uiScale = sc;
                        fontRebuild_ = true;
                    }
                }
                endSubmenu();
            }
            if (ImGui::MenuItem("Apariencia y luces...")) showAppearance_ = true;
            ImGui::MenuItem("Seguir el cursor al reproducir", nullptr, &followPlayhead_);
            ImGui::MenuItem("Copiar audio importado al proyecto al guardar", nullptr, &settings_.copyMediaIntoProject);
            ImGui::Separator();
            if (!platform::kIsWeb && ImGui::MenuItem("Diagnóstico del sistema...", nullptr, false, !diagRunning_))
                exportDiagnostics();
            drawUpdateMenu();
            if (ImGui::MenuItem("Acerca de SURGE STUDIO AI")) showAbout_ = true;
            if (platform::kIsWeb) {
                if (ImGui::MenuItem("Descargar versión completa para Windows")) platform::openUrl(kWindowsDownloadUrl);
            } else if (!named && ImGui::MenuItem("Salir")) {
                if (requestQuit()) quitConfirmed_ = true;
            }
            ImGui::EndPopup();
        }
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void App::drawStatusBar() {
    const float s = uiScale();
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::PushStyleColor(ImGuiCol_WindowBg, vec(kBg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10 * s, 3 * s));
    if (ImGui::BeginViewportSideBar("##StatusBar", vp, ImGuiDir_Down, ImGui::GetFrameHeight() + 2 * s,
                                    ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNavInputs)) {
        auto st = engine_.stats();
        ImGui::AlignTextToFramePadding();
        if (narrowScreen()) {
            // Movil: una sola linea corta (el ultimo aviso o el estado del audio).
            if (!statusLine_.empty())
                ImGui::TextDisabled("%s", statusLine_.c_str());
            else if (st.running)
                ImGui::TextColored(vec(kText2), "%s  |  %.1f kHz", st.backend.c_str(), st.sampleRate / 1000.0);
            else
                ImGui::TextColored(vec(kRed), "Motor de audio detenido");
            if (ImGui::IsItemClicked()) showAudioSettings_ = true;
        } else {
        if (st.running) {
            if (st.nullBackend)
                ImGui::TextColored(vec(kYellow), "Sin salida de audio (modo silencioso)");
            else
                ImGui::TextColored(vec(kText2), "%s  |  %s  |  %.1f kHz  |  búfer %d x %d", st.backend.c_str(),
                                   deviceLabel(st.deviceName), st.sampleRate / 1000.0, st.bufferFrames, std::max(1, st.periods));
        } else {
            ImGui::TextColored(vec(kRed), "Motor de audio detenido");
        }
        if (ImGui::IsItemClicked()) showAudioSettings_ = true;
        ImGui::SameLine();
        ImGui::TextDisabled(" | ");
        ImGui::SameLine();
        if (hasProject_)
            ImGui::TextColored(vec(kText2), "%d Hz  |  %zu %s  |  %s", project_.sampleRate, project_.tracks.size(), project_.tracks.size() == 1 ? "pista" : "pistas",
                               formatTime(double(project_.contentEnd()) / project_.sampleRate).c_str());
        auto jobs = jobs_.active();
        // Lo que el asistente hace por tramos (escuchar la canción y luego cada toma) lleva una sola barra, como en su ventana.
        const std::string whole = producer_.autoRunning ? producer_.whole : "";
        for (auto& j : jobs) {
            const bool part = !whole.empty() && j.label.rfind(whole.substr(0, whole.find(' ')), 0) == 0;
            ImGui::SameLine();
            ImGui::TextDisabled(" | ");
            ImGui::SameLine();
            ImGui::TextUnformatted(part ? whole.c_str() : j.label.c_str());
            ImGui::SameLine();
            ImGui::ProgressBar(float(part ? producer_.from + producer_.part * j.progress : double(j.progress)), ImVec2(110 * s, ImGui::GetTextLineHeight()));
        }
        if (!statusLine_.empty()) {
            ImGui::SameLine(0, 20 * s);
            const float room = ImGui::GetContentRegionAvail().x;
            const std::string line = fitText(statusLine_.c_str(), room);
            if (room > 80 * s) {
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + room - ImGui::CalcTextSize(line.c_str()).x);
                ImGui::TextDisabled("%s", line.c_str());
            }
        }
        }
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

}  // namespace surge
