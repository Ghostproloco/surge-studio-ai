// El teléfono: una cosa a la vez. Abajo, lo principal y el transporte; arriba, la canción; en medio, una pestaña o una
// herramienta a pantalla completa. Las ventanas son las de siempre: aquí se decide cuál se ve y se dibuja lo que las rodea.
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <utility>

#include "imgui_internal.h"
#include "services/util/paths.h"
#include "ui/app.h"
#include "ui/beat/beat_ui.h"
#include "ui/components/widgets.h"
#include "ui/fx/fx.h"
#include "ui/import/import_panel.h"
#include "ui/links/links_ui.h"
#include "ui/mobile/finger.h"
#include "ui/mobile/phone.h"
#include "ui/platform/file_dialogs.h"
#include "ui/song/song_ui.h"
#include "ui/theme/theme.h"
#include "ui/timeline/clip_tools.h"
#include "ui/timeline/sections_band.h"
#include "ui/voice_lab/voice_ui.h"

namespace surge {

using namespace theme;
using namespace ui;
using phone::Box;
using phone::Menu;
using phone::Tab;

namespace {

using Act = std::function<void()>;

// Las herramientas que cambian la canción: llevan deshacer en su barra.
constexpr bool App::* kEdits[] = {&App::showSong_, &App::showBeat_, &App::showCompose_, &App::showVocal_, &App::showSmartEdit_, &App::showMaster_, &App::showFxEditor_, &App::showTune_,
                                  &App::showRestore_, &App::showPianoRoll_, &App::showLyrics_, &App::showInspector_, &App::showProducer_};

void small(ImDrawList* dl, ImFont* f, float size, ImVec2 at, unsigned c, const std::string& text) { dl->AddText(f, ImGui::GetFontSize() * size, at, col(c), text.c_str()); }

}  // namespace

// ---- Qué se ve ----------------------------------------------------------------------------------------------------------

bool* App::phoneTool() {
    auto& open = phone::state().open;
    std::erase_if(open, [](const bool* b) { return !*b; });
    for (bool* b : {&showProducer_, &showSong_, &showBeat_, &showCompose_, &showVocal_, &showSmartEdit_, &showMaster_, &showFxEditor_, &showTune_, &showRestore_, &showStems_, &showPianoRoll_, &showLyrics_,
                    &showPrompter_, &showInspector_, &showBrowser_, &showHistory_, &showMonitor_, &showVoiceLab_, &showLinks_, &showMusicAi_, &showAppearance_, &showAudioSettings_, &showExport_})
        if (*b && std::find(open.begin(), open.end(), b) == open.end()) open.push_back(b);
    return open.empty() ? nullptr : open.back();
}

void App::phoneShow(bool* tool) {
    std::erase(phone::state().open, tool);
    *tool = true;  // la última que se abre es la que se ve
}

void App::phoneCloseTools() {
    phoneTool();
    for (bool* b : phone::state().open) *b = false;
    phone::state().open.clear();
}

void App::drawPhone() {
    auto& P = phone::state();
    if (lastNarrow_ != 1) {  // recién abierto, o se viene de una pantalla grande: los paneles que hubiera no son herramientas abiertas
        lastNarrow_ = 1;     // y al volver a la grande se le pone su distribución
        for (const auto& panel : panels()) *panel.second = panel.second == &showPlaylist_ || panel.second == &showMixer_;
        P.open.clear();
    }
    if (piano_.focusWin && showPianoRoll_) phoneShow(&showPianoRoll_);
    if (focusFxEditor_ && showFxEditor_) phoneShow(&showFxEditor_), focusFxEditor_ = false;
    if (sg_->front && showSong_) phoneShow(&showSong_), sg_->front = false;
    P.bars = hasProject_;
    if (!hasProject_) P.tab = Tab::Tracks;
    const bool blank = !hasProject_ || project_.contentEnd() == 0;
    if (std::exchange(P.blank, blank) && !blank) fitPending_ = true;  // lo primero que entra se ve entero

    bool* const tool = phoneTool();
    const struct {
        bool* open;
        Act draw;
    } tools[] = {{&showProducer_, [this] { drawProducer(*this); }},       {&showSong_, [this] { songui::window(*this); }},      {&showBeat_, [this] { beatui::window(*this); }},
                 {&showCompose_, [this] { drawCompose(*this); }},         {&showVocal_, [this] { drawVocal(*this); }},          {&showSmartEdit_, [this] { drawSmartEdit(*this); }},
                 {&showMaster_, [this] { drawMastering(*this); }},        {&showFxEditor_, [this] { drawFxEditor(*this); }},    {&showTune_, [this] { drawTune(*this); }},
                 {&showRestore_, [this] { drawRestore(*this); }},         {&showStems_, [this] { drawStems(*this); }},          {&showPianoRoll_, [this] { drawPianoRoll(*this); }},
                 {&showLyrics_, [this] { drawLyrics(*this); }},           {&showPrompter_, [this] { drawPrompter(*this); }},    {&showInspector_, [this] { drawInspector(*this); }},
                 {&showBrowser_, [this] { drawBrowser(*this); }},         {&showHistory_, [this] { drawHistoryPanel(); }},      {&showMonitor_, [this] { drawMonitor(); }},
                 {&showVoiceLab_, [this] { drawVoiceLab(*this); }},       {&showLinks_, [this] { linksui::window(*this); }},    {&showMusicAi_, [this] { beatui::ai::window(*this); }},    {&showAppearance_, [this] { drawAppearance(); }},
                 {&showAudioSettings_, [this] { drawAudioSettings(); }},  {&showExport_, [this] { drawExportDialog(); }}};
    if (tool != &showAudioSettings_ && !showAudioSettings_) drawAudioSettings();  // al cerrarla guarda lo cambiado
    if (tool != &showTune_) tuneFocused_ = false;
    if (tool != &showPianoRoll_) pianoFocused_ = false;

    const bool importing = importui::open();
    if (importing) {
        importui::window(*this);
    } else if (tool) {
        // Las que cambian la canción llevan deshacer a mano. Y tumbado, donde el transporte va arriba, oír, grabar y parar no se pierden nunca.
        const bool edits = std::any_of(std::begin(kEdits), std::end(kEdits), [&](const auto& m) { return tool == &(this->*m); });
        if (hasProject_) P.tools = [this, edits](const Box& r, float right) {
            const float s = uiScale(), b = 44 * s;
            if (edits) {
                if (phone::barButton("rehacer", Icon::Redo, nullptr, ImVec2(right - b, r.y0), ImVec2(b, r.h()), false, !history_.canRedo())) redo();
                if (phone::barButton("deshacer", Icon::Undo, nullptr, ImVec2(right - 2 * b, r.y0), ImVec2(b, r.h()), false, !history_.canUndo())) undo();
                right -= 2 * b;
            }
            if (phone::state().at.land) {
                const float w = std::min(right - r.x0 - 180 * s, 372 * s);
                right -= w;
                phoneTransport(ImVec2(right, r.y0), ImVec2(w, r.h()), true);
            }
            return right;
        };
        for (const auto& t : tools)
            if (t.open == tool) t.draw();
        P.tools = nullptr;
    } else if (!hasProject_) {
        drawPhoneHome();
    } else {
        phoneTopBar();
        P.bare = true;
        if (P.tab != Tab::Tracks) P.strip = 0;
        if (P.tab == Tab::Tracks) drawPlaylist(*this), phoneStrip(P.at.body);
        else if (P.tab == Tab::Mix) drawMixer(*this);
        else if (P.tab == Tab::Create) phoneStart();
        else phoneMore();
        P.bare = false;
    }
    voiceui::rightsWindow(*this);
    phoneBars();
    // Las hojas que se abren desde las barras, en su propia ventana: al escribir en ellas, el teclado esconde las barras.
    phone::beginBar("##hojas", {0, 0, 1, 1}, kBg, true);
    if (P.sheet) ImGui::OpenPopup(std::exchange(P.sheet, nullptr));
    if (hasProject_) phoneSong();
    if (hasProject_) phoneTempo();  // la de antes puede haber cerrado la canción
    ImGui::End();
}

// ---- Arriba: la canción ---------------------------------------------------------------------------------------------------

void App::phoneTopBar() {
    auto& P = phone::state();
    const Box& r = P.at.top;
    if (r.h() < 1) return;
    const float s = uiScale(), b = 46 * s;
    phone::beginBar("##arriba", r, kBg);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float right = r.x1 - 2 * s;
    const auto button = [&](const char* id, Icon icon, bool off, unsigned color = 0) {
        right -= b;
        return phone::barButton(id, icon, nullptr, ImVec2(right, r.y0), ImVec2(b, r.h()), false, off, color);
    };
    if (button("sacar", Icon::Share, false, kCyan)) showExport_ = true;
    if (button("guardar", Icon::Save, false, kGreen)) saveProject();
    if (button("rehacer", Icon::Redo, !history_.canRedo())) redo();
    if (button("deshacer", Icon::Undo, !history_.canUndo())) undo();
    float left = r.x0 + 6 * s;
    if (P.at.land) {
        const float w = std::min(right - left - 100 * s, 372 * s);
        phoneTransport(ImVec2(left, r.y0), ImVec2(w, r.h()), true);
        left += w + 6 * s;
    }
    // El nombre y cómo está guardada. Al tocarlo, lo que se puede hacer con la canción entera.
    ImGui::SetCursorScreenPos(ImVec2(left, r.y0));
    if (ImGui::InvisibleButton("cancion", ImVec2(std::max(1.0f, right - left - 4 * s), r.h()))) P.sheet = "##cancion";
    const float pr = fx::pressOf(ImGui::GetItemID()), lh = ImGui::GetTextLineHeight(), y = r.y0 + (r.h() - lh * 1.86f) * 0.5f;
    if (pr > 0) dl->AddRectFilled(ImVec2(left, r.y0 + 4 * s), ImVec2(right - 4 * s, r.y1 - 4 * s), col(kPanelHi, pr), 10 * s);
    const float x = left + 8 * s, room = right - x - 26 * s;
    ImGui::PushFont(fonts().semibold);
    const std::string name = fitText(project_.name.c_str(), room);
    dl->AddText(ImVec2(x, y), col(kText), name.c_str());
    const float nw = ImGui::CalcTextSize(name.c_str()).x;
    ImGui::PopFont();
    const ImVec2 m(x + nw + 11 * s, y + lh * 0.55f);
    const ImVec2 v[3] = {ImVec2(m.x - 4 * s, m.y - 2 * s), ImVec2(m.x, m.y + 2 * s), ImVec2(m.x + 4 * s, m.y - 2 * s)};
    dl->AddPolyline(v, 3, col(kText2), 0, 1.6f * s);
    std::string text;
    unsigned color = kText2;
    if (const auto jobs = jobs_.active(); !jobs.empty()) {  // lo que se está haciendo; en el ordenador va en la barra de estado
        text = jobs.front().label;
        if (jobs.front().progress > 0.005) text += "  " + std::to_string(int(jobs.front().progress * 100)) + " %";
        color = kVioletHi;
        dl->AddRectFilled(ImVec2(r.x0, r.y1 - 2 * s), ImVec2(r.x0 + r.w() * float(std::clamp(jobs.front().progress, 0.02, 1.0)), r.y1), col(kViolet));
    } else if (rec_.active) {
        text = "Grabando", color = kRed;
    } else if (isDirty()) {
        text = projectFile_.empty() ? "Sin guardar" : "Cambios sin guardar", color = kYellow;
    } else if (saveTicket_) {
        text = "Guardando...";
    } else {
        text = projectFile_.empty() ? "Sin guardar" : "Guardada", color = projectFile_.empty() ? kText2 : kGreen;
    }
    small(dl, fonts().regular, 0.82f, ImVec2(x, y + lh * 1.08f), color, fitText(text.c_str(), (room + 20 * s) / 0.82f));
    if (jobs_.active().empty()) dl->AddRectFilled(ImVec2(r.x0, r.y1 - 1), ImVec2(r.x1, r.y1), col(kBorder));
    ImGui::End();
}

// ---- El transporte y la barra de abajo --------------------------------------------------------------------------------------

namespace {
// Un botón redondo. 'big': el de reproducir, con luz.
bool roundButton(const char* id, Icon icon, ImVec2 c, float d, unsigned color, bool full, bool off, float area = 0) {
    const float a = std::max(area, d);
    ImGui::SetCursorScreenPos(ImVec2(c.x - a * 0.5f, c.y - a * 0.5f));
    ImGui::BeginDisabled(off);
    const bool hit = ImGui::InvisibleButton(id, ImVec2(a, a));
    ImGui::EndDisabled();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float pr = fx::pressOf(ImGui::GetItemID()), r = d * 0.5f * (1 - 0.06f * pr);
    fx::tintItem(color);
    if (full && !off) {
        fx::additive(dl);
        fx::glowDot(dl, c, r * 1.75f, col(color, 0.35f + 0.25f * pr));
        fx::normal(dl);
        fx::gradientV(dl, ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), mix(color, 0xFFFFFF, 0.18f), mix(color, 0x000000, 0.10f), r);
    } else {
        dl->AddCircleFilled(c, r, col(mix(kPanelHi, color, 0.35f * pr), off ? 0.5f : 1.0f), 48);
        dl->AddCircle(c, r, col(kBorder), 48);
    }
    drawIcon(dl, icon, c, d * 0.44f, col(off ? kTextOff : full ? 0x0B0D12 : color));
    return hit;
}
}  // namespace

void App::phoneTransport(ImVec2 at, ImVec2 size, bool slim) {
    const float s = uiScale(), cy = at.y + size.y * 0.5f, big = (slim ? 42 : 58) * s, mid = (slim ? 38 : 46) * s, side = 44 * s;
    const bool playing = engine_.playRequested(), rec = rec_.active, tight = size.x < 380 * s;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // A la izquierda, el tiempo y el tempo: al tocarlos, el compás, el tono y el metrónomo.
    const int64_t pos = engine_.position();
    const float tw = (slim ? 98 : tight ? 92 : 104) * s;
    ImGui::SetCursorScreenPos(at);
    if (ImGui::InvisibleButton("tiempo", ImVec2(tw, size.y))) phone::state().sheet = "##tempo";
    const float pr = fx::pressOf(ImGui::GetItemID());
    if (pr > 0) dl->AddRectFilled(ImVec2(at.x + 3 * s, at.y + 5 * s), ImVec2(at.x + tw, at.y + size.y - 5 * s), col(kPanelHi, pr), 10 * s);
    char t[24], b[24];
    const double sec = double(pos) / project_.sampleRate;
    std::snprintf(t, sizeof t, "%d:%04.1f", int(sec) / 60, std::fmod(sec, 60.0));
    std::snprintf(b, sizeof b, "%.0f BPM", project_.bpm);
    small(dl, fonts().mono, slim ? 1.15f : 1.3f, ImVec2(at.x + 10 * s, cy - (slim ? 18 : 21) * s), engine_.inCountIn() ? kYellow : rec ? kRed : playing ? kGreen : kText, t);
    small(dl, fonts().regular, 0.85f, ImVec2(at.x + 10 * s, cy + 3 * s), kText2, fitText((std::string(b) + (project_.key.empty() ? "" : " · " + project_.key)).c_str(), (tw - 8 * s) / 0.85f));
    // En medio, lo grande.
    const bool extras = size.x > 320 * s;  // en lo más estrecho, sin el bucle ni el metrónomo: están en el tempo
    const float left = at.x + tw, right = at.x + size.x - (extras ? 2 * side + 2 * s : 0), gap = std::min(12 * s, (right - left - big - 2 * mid) * 0.25f);
    const float x = (left + right) * 0.5f;
    if (roundButton("inicio", Icon::ToStart, ImVec2(x - big * 0.5f - gap - mid * 0.5f, cy), mid, kText, false, rec, side)) {
        if (engine_.playRequested()) stopTransport();
        stopTransport();
    }
    if (roundButton("oir", playing ? Icon::Pause : Icon::Play, ImVec2(x, cy), big, kGreen, true, rec)) playing ? pause() : play();
    const bool blink = rec && std::fmod(ImGui::GetTime(), 1.0) < 0.5;
    if (roundButton("grabar", rec ? Icon::Stop : Icon::Record, ImVec2(x + big * 0.5f + gap + mid * 0.5f, cy), mid, kRed, rec && !blink, lat_.running, side)) toggleRecord();
    if (extras && phone::barButton("bucle", Icon::Loop, nullptr, ImVec2(right, at.y), ImVec2(side, size.y), project_.loopEnabled, false, kCyan)) toggleLoop();
    if (extras && phone::barButton("metronomo", Icon::Metronome, nullptr, ImVec2(right + side, at.y), ImVec2(side, size.y), settings_.metronome, false, kCyan)) settings_.metronome = !settings_.metronome;
    if (!rec) return;
    // Lo que entra por el micrófono, a todo lo ancho.
    const float db = std::max(inputMeter_.db[0], inputMeter_.db[1]), n = std::clamp((db + 60) / 60, 0.0f, 1.0f);
    dl->AddRectFilled(ImVec2(at.x, at.y), ImVec2(at.x + size.x, at.y + 4 * s), col(kBg2));
    dl->AddRectFilled(ImVec2(at.x, at.y), ImVec2(at.x + size.x * n, at.y + 4 * s), col(db > -0.5f ? kRed : db > -6 ? kYellow : kGreen));
}

void App::phoneBars() {
    auto& P = phone::state();
    const float s = uiScale();
    const Box& n = P.at.nav;
    if (hasProject_ && P.at.play.h() > 1) {
        phone::beginBar("##transporte", P.at.play, kBg);
        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(P.at.play.x0, P.at.play.y0), ImVec2(P.at.play.x1, P.at.play.y0 + 1), col(kBorder));
        phoneTransport(ImVec2(P.at.play.x0, P.at.play.y0), ImVec2(P.at.play.w(), P.at.play.h()), false);
        ImGui::End();
    }
    if (n.h() < 1 || !hasProject_) return;
    phone::beginBar("##abajo", n, kBg);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const struct {
        const char* label;
        Icon icon;
        Tab tab;
    } items[] = {{"Pistas", Icon::Playlist, Tab::Tracks}, {"Mezcla", Icon::Mixer, Tab::Mix}, {"Asistente", Icon::Spark, Tab::Tracks}, {"Crear", Icon::Plus, Tab::Create}, {"Más", Icon::Gear, Tab::More}};
    const bool land = P.at.land;
    const bool* const tool = phoneTool();
    const ImVec2 each(land ? n.w() : n.w() / 5, land ? n.h() / 5 : n.h());
    for (int i = 0; i < 5; ++i) {
        const auto& it = items[i];
        const bool assistant = i == 2, on = assistant ? tool == &showProducer_ : !tool && P.tab == it.tab;
        const ImVec2 a(n.x0 + (land ? 0 : each.x * float(i)), n.y0 + (land ? each.y * float(i) : 0));
        if (assistant) {  // siempre a un toque, y con su luz
            fx::additive(dl);
            fx::glowDot(dl, ImVec2(a.x + each.x * 0.5f, a.y + each.y * 0.5f - 8 * s), 27 * s, col(fx::light().off() ? kViolet : fx::light().colorAt(0), 0.45f));
            fx::normal(dl);
        }
        if (!phone::barButton(it.label, it.icon, it.label, a, each, on, false, assistant ? kVioletHi : 0)) continue;
        if (assistant && !on) {
            phoneShow(&showProducer_);
        } else {
            phoneCloseTools();
            if (!assistant) P.tab = it.tab;
        }
    }
    dl->AddRectFilled(land ? ImVec2(n.x1 - 1, n.y0) : ImVec2(n.x0, n.y0), land ? ImVec2(n.x1, n.y1) : ImVec2(n.x1, n.y0 + 1), col(kBorder));
    ImGui::End();
}

// ---- Lo que se puede hacer con lo elegido ---------------------------------------------------------------------------------------

void App::phoneStrip(const Box& r) {
    auto& P = phone::state();
    const float s = uiScale(), h = 60 * s, y = phone::on() ? r.y1 - h : r.y1;
    struct Item {
        const char* label;
        Icon icon;
        Act go;
        bool on = false, off = false;
        unsigned color = 0;
    };
    std::vector<Item> items;
    Track* owner = nullptr;
    const Clip* const c = project_.findClip(selectedClip_, &owner);
    const Track* const t = project_.findTrack(selectedTrack_);
    const auto blocks = sections::list(project_);
    const auto part = std::find_if(blocks.begin(), blocks.end(), [&](const sections::Block& b) { return b.id == P.section; });
    const auto more = [&](Menu m) { return Item{"Más", Icon::Gear, [&P, m] { P.menu = m; }}; };
    if (part == blocks.end()) P.section.clear();
    if (c) {
        const size_t n = selectedClipIds().size();
        if (c->midi && n == 1) items.push_back({"Notas", Icon::Keys, [this, id = c->id] { pianoOpen(id); }, false, false, kCyan});
        items.push_back({"Dividir", Icon::Scissors, [this] { splitAtPlayhead(); }});
        items.push_back({"Duplicar", Icon::Repeat, [this] { duplicateSelection(); }});
        items.push_back({"Copiar", Icon::Copy, [this] { copySelection(false); }});
        if (n > 1) items.push_back({"Unir", Icon::Stretch, [this] { clips::consolidate(*this); }});
        else if (!c->midi) items.push_back({"Afinar", Icon::Wave, [this, id = c->id] { tuneOpen(id); }, false, false, kCyan});
        items.push_back({"Borrar", Icon::Trash, [this] { deleteSelection(); }, false, false, kRed});
        items.push_back({"Ajustes", Icon::Mixer, [this] { showInspector_ = true; }});
        items.push_back(more(Menu::Clip));
    } else if (!P.section.empty()) {
        items.push_back({"Bucle", Icon::Loop, [this, b = *part] {
            beginEdit("Zona de bucle");
            project_.loopStart = b.from, project_.loopEnd = b.to, project_.loopEnabled = true;
            endEdit();
        }, project_.loopEnabled && project_.loopStart == part->from && project_.loopEnd == part->to, false, kCyan});
        items.push_back(more(Menu::Section));
    } else if (t) {
        const bool lane = autoLanes_.count(t->id) > 0;
        items.push_back({"Ajustes", Icon::Mixer, [this] { showInspector_ = true; }});
        items.push_back({"Grabar", Icon::Record, [this, id = t->id, on = !t->armed] { armTrack(id, on); }, t->armed, t->isInstrument(), kRed});
        items.push_back({"Volumen", Icon::Wave, [this, id = t->id, lane] { lane ? void(autoLanes_.erase(id)) : void(autoLanes_.insert(id)); }, lane, false, kYellow});
        items.push_back({"Pegar", Icon::Copy, [this] { pasteClipboard(); }, false, !hasClipboard()});
        if (lane) items.push_back({"Curva", Icon::Gear, [&P] { P.menu = Menu::Lane; }});
        items.push_back(more(Menu::Track));
    }
    const float before = std::exchange(P.strip, items.empty() ? 0 : h);
    if (before != P.strip) animating_ = true;
    if (items.empty() || (!phone::on() && before <= 0)) return;
    if (phone::on()) phone::beginBar("##tira", {r.x0, y, r.x1, y + h}, kPanel);
    ImDrawList* const dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(r.x0, y), ImVec2(r.x1, y + h), col(kPanel));
    dl->AddRectFilled(ImVec2(r.x0, y), ImVec2(r.x1, y + 1), col(kBorder));
    const float w = std::min(r.w() / float(items.size()), 96 * s), x = r.x0 + (r.w() - w * float(items.size())) * 0.5f;
    Act go;
    for (size_t i = 0; i < items.size(); ++i) {
        const Item& it = items[i];
        ImGui::PushID(int(i));
        if (phone::barButton("##b", it.icon, it.label, ImVec2(x + w * float(i), y), ImVec2(w, h), it.on, it.off, it.color)) go = it.go;
        ImGui::PopID();
    }
    if (phone::on()) ImGui::End();
    if (go) go();
}

// ---- «Crear» y «Más» ------------------------------------------------------------------------------------------------------------

void App::phoneStart() {
    if (!phone::begin("Crear###crear", nullptr, Icon::Plus)) return ImGui::End();
    const float s = uiScale(), gap = 10 * s, W = ImGui::GetContentRegionAvail().x;
    const int cols = W > 560 * s ? 3 : 2;
    const ImVec2 size((W - gap * float(cols - 1)) / float(cols), 112 * s);
    const struct {
        Icon icon;
        unsigned color;
        const char *title, *text;
        Act go;
    } cards[] = {
        {Icon::Mic, kPink, "Canción desde la letra", "Tu letra, con su música y su melodía", [this] { openSong(); }},
        {Icon::Keys, kViolet, "Una instrumental", "Di cómo la quieres, óyela y elige", [this] { openBeat(); }},
        {Icon::Record, kRed, "Grabar mi voz", "En una pista nueva, encima de lo que hay", [this] {
            phone::state().tab = Tab::Tracks;
            if (voiceReady()) toast("La pista «Voz» está lista. Pulsa el botón rojo cuando quieras empezar.", kGreen, 8);
        }},
        {Icon::Wave, kGreen, "Importar audio", "Canciones, bucles, vídeos o un ZIP", [this] { requestImportDialog(); }},
        {Icon::Keys, kCyan, "Acordes y batería", "Partes sueltas, hechas por reglas", [this] { showCompose_ = true; }},
        {Icon::File, kYellow, "La letra", "Escribirla y que siga a la canción", [this] { showLyrics_ = true; }},
    };
    int i = 0;
    Act go;
    for (const auto& c : cards) {
        if (i % cols) ImGui::SameLine(0, gap);
        ImGui::PushID(i++);
        if (phone::card("##c", c.icon, c.color, c.title, c.text, size)) go = c.go;
        ImGui::PopID();
    }
    phone::heading("Añadir a la canción");
    if (phone::row("##audio", Icon::Wave, kGreen, "Pista de audio", "Vacía, para grabar o importar en ella", 0)) go = [this] { addTrack(TrackRole::Other), phone::state().tab = Tab::Tracks; };
    if (phone::row("##inst", Icon::Keys, kCyan, "Pista de instrumento", "Piano, 808, batería, guitarra...", 1)) ImGui::OpenPopup("##instrumentos");
    if (ImGui::BeginPopup("##instrumentos")) {
        const size_t before = project_.tracks.size();
        instrumentMenu();
        if (project_.tracks.size() != before) phone::state().tab = Tab::Tracks;
        ImGui::EndPopup();
    }
    if (phone::row("##parte", Icon::Playlist, kPink, "Parte de la canción", "Intro, verso, estribillo... desde donde está el cursor", 1)) go = [this] {
        phone::state().tab = Tab::Tracks;
        sections::ask(*this, engine_.position());
    };
    if (phone::row("##midi", Icon::File, kYellow, "Notas de un archivo MIDI", nullptr, 0)) go = [this] { importMidiDialog(); };
    ImGui::End();
    if (go) go();
}

void App::phoneMore() {
    if (!phone::begin("Más###mas", nullptr, Icon::Gear)) return ImGui::End();
    Act go;
    const auto open = [&](const char* id, Icon icon, unsigned c, const char* title, const char* text, bool* show) {
        if (phone::row(id, icon, c, title, text, 1)) go = [show] { *show = true; };
    };
    const auto toggle = [&](const char* id, Icon icon, unsigned c, const char* title, const char* text, bool on) { return phone::row(id, icon, c, title, text, on ? 3 : 2); };
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * uiScale(), 6 * uiScale()));

    phone::heading("La canción");
    if (phone::row("##mias", Icon::Folder, kBlue, "Mis canciones", "Abrir otra, o borrar para hacer sitio", 1)) go = [this] { requestOpenProject(); };
    if (phone::row("##nueva", Icon::Plus, kViolet, "Canción nueva", nullptr, 1)) go = [this] { showNewProject_ = true; };
    if (phone::row("##como", Icon::Copy, kGreen, "Guardar con otro nombre", nullptr, 1)) go = [this] { askSaveAs(); };
    if (phone::row("##zip", Icon::Download, kCyan, "Sacar el proyecto entero", "Con todas sus pistas, para seguir en otro aparato", 0, zipping_)) go = [this] { downloadProject(); };
    open("##historial", Icon::Undo, kText2, "Historial y revisiones", "Lo que has hecho, y volver a como estaba", &showHistory_);
    if (phone::row("##midi", Icon::File, kYellow, "Sacar las notas en MIDI", nullptr, 0)) go = [this] { exportMidi(""); };
    if (phone::row("##cerrar", Icon::Cross, kText2, "Cerrar la canción", nullptr, 0)) go = [this] { leaveProject([this] { closeProject(); }); };

    phone::heading("Herramientas");
    open("##voz", Icon::Mic, kPink, "Voz inteligente", "Analiza tu toma, la mezcla y le hace dobles", &showVocal_);
    open("##edicion", Icon::Scissors, kYellow, "Edición inteligente", "Quitar silencios y respiraciones, alinear dobles", &showSmartEdit_);
    open("##tune", Icon::Wave, kViolet, "SURGE TUNE", "Afinar una voz nota a nota", &showTune_);
    open("##restaurar", Icon::Spark, kCyan, "Restaurar audio", "Ruido, clics, zumbidos y saturación", &showRestore_);
    open("##master", Icon::Monitor, kGreen, "Mastering", "Dejarla lista para publicar", &showMaster_);
    open("##notas", Icon::Keys, kBlue, "Piano roll", "Las notas de un instrumento, una a una", &showPianoRoll_);
    open("##apuntador", Icon::File, kYellow, "Apuntador", "La letra en grande mientras grabas", &showPrompter_);
    open("##archivos", Icon::Folder, kBlue, "Navegador", "Los audios que tienes guardados aquí", &showBrowser_);
    if (phone::row("##buscar", Icon::Search, kVioletHi, "Buscar una orden", "Escribe lo que quieres hacer", 1)) go = [this] { showCommandPalette_ = true; };

    phone::heading("Grabar");
    if (phone::row("##entrada", Icon::Mic, kRed, "Micrófono y retardo", "Entrada, nivel, cuenta previa y compensación", 1)) go = [this] { showAudioSettings_ = true, audioAtMic_ = 3; };
    const bool region = project_.punchOut > project_.punchIn;
    if (toggle("##pinchazo", Icon::Record, kRed, "Pinchazo automático", region ? "Graba solo dentro de la región roja" : "Primero marca la región: usa la zona de bucle", project_.punchEnabled && region) && region && !rec_.active) {
        beginEdit("Pinchazo");
        project_.punchEnabled = !project_.punchEnabled;
        endEdit();
    }
    if (project_.loopEnd > project_.loopStart && phone::row("##region", Icon::Loop, kRed, "Pinchar en la zona de bucle", nullptr, 0, rec_.active)) setPunchRange(project_.loopStart, project_.loopEnd, true);
    if (toggle("##oirme", Icon::Wave, kGreen, "Oírme mientras grabo", "Solo con auriculares: si no, se acopla", settings_.monitorInput)) settings_.monitorInput = !settings_.monitorInput;
    if (platform::kIsWeb && toggle("##limpiar", Icon::Spark, kCyan, "Quitar ruido y eco al grabar", "En sitios ruidosos. La voz entra filtrada y suena peor", settings_.cleanMic)) {
        settings_.cleanMic = !settings_.cleanMic;
        platform::webMicCleanup(settings_.cleanMic);
        if (settings_.inputEnabled) applyAudioSettings();
    }

    phone::heading("El programa");
    if (platform::webCanInstall() && phone::row("##instalar", Icon::Download, kViolet, "Ponerla en la pantalla de inicio", "Se abre como una app y no se borra nada", 1)) platform::webInstall();
    if (phone::row("##audio", Icon::Gear, kText2, "Audio", "Salida, búfer y estado del motor", 1)) go = [this] { showAudioSettings_ = true; };
    open("##luces", Icon::Spark, kPink, "Apariencia y luces", "Tema, colores, tamaño y movimiento", &showAppearance_);
    if (toggle("##seguir", Icon::Forward, kCyan, "Seguir el cursor al reproducir", nullptr, followPlayhead_)) followPlayhead_ = !followPlayhead_;
    if (toggle("##cruces", Icon::Stretch, kCyan, "Fundidos al solapar clips", nullptr, project_.autoCrossfades)) {
        beginEdit(project_.autoCrossfades ? "Desactivar crossfades" : "Activar crossfades");
        project_.autoCrossfades = !project_.autoCrossfades;
        endEdit();
    }
    if (toggle("##copiar", Icon::Copy, kText2, "Copiar lo importado al guardar", "Cada canción se queda con sus propios audios", settings_.copyMediaIntoProject)) settings_.copyMediaIntoProject = !settings_.copyMediaIntoProject;
    open("##monitor", Icon::Monitor, kText2, "Monitor del sistema", nullptr, &showMonitor_);
    if (phone::row("##acerca", Icon::Spark, kText2, "Acerca de SURGE STUDIO AI", nullptr, 1)) go = [this] { showAbout_ = true; };
    if (platform::kIsWeb) {
        phone::heading("En el programa para Windows");
        ImGui::PushTextWrapPos(0);
        dimText("Entrenar tu voz y que cante, cambiar la voz de una toma, separar una canción en pistas, audio desde enlaces y plugins VST3.");
        ImGui::PopTextWrapPos();
        if (phone::row("##windows", Icon::Download, kViolet, "Descargarlo", nullptr, 1)) platform::openUrl(kWindowsDownloadUrl);
    } else {
        open("##voces", Icon::Spark, kVioletHi, "Voice Lab", nullptr, &showVoiceLab_);
        open("##enlaces", Icon::Download, kCyan, "Audio desde enlaces", nullptr, &showLinks_);
        open("##separar", Icon::Scissors, kYellow, "Separar pistas", nullptr, &showStems_);
    }
    ImGui::PopStyleVar();
    ImGui::Dummy(ImVec2(0, 8 * uiScale()));
    ImGui::End();
    if (go) go();
}

// ---- Las hojas: lo que se hace con la canción entera, y su tempo ------------------------------------------------------------------

void App::phoneSong() {
    if (!ImGui::BeginPopup("##cancion")) return;
    static std::string name;
    if (ImGui::IsWindowAppearing()) name = project_.name;
    ImGui::SetNextItemWidth(-1);
    inputText("##nombre", &name, "Nombre de la canción");
    if (ImGui::IsItemDeactivatedAfterEdit() && !name.empty() && name != project_.name) {
        beginEdit("Renombrar proyecto");
        project_.name = name;
        endEdit();
    }
    if (ImGui::MenuItem(projectFile_.empty() ? "Guardar en este teléfono" : "Guardar")) saveProject();
    if (ImGui::MenuItem("Sacarla en MP3 o WAV, o mandarla")) showExport_ = true;
    if (ImGui::MenuItem("Sacar el proyecto entero (.zip)", nullptr, false, !zipping_)) downloadProject();
    if (ImGui::MenuItem("Guardar con otro nombre")) askSaveAs();
    if (ImGui::MenuItem("Historial y revisiones")) showHistory_ = true;
    ImGui::Separator();
    if (ImGui::MenuItem("Mis canciones")) requestOpenProject();
    if (ImGui::MenuItem("Canción nueva")) showNewProject_ = true;
    if (ImGui::MenuItem("Cerrarla")) leaveProject([this] { closeProject(); });
    ImGui::EndPopup();
}

void App::phoneTempo() {
    if (!ImGui::BeginPopup("##tempo")) return;
    const float s = uiScale(), w = ImGui::GetContentRegionAvail().x, b = 56 * s, gap = ImGui::GetStyle().ItemSpacing.x;
    const int64_t pos = engine_.position();
    ImGui::PushFont(fonts().monoLarge);
    ImGui::TextUnformatted(formatTime(double(pos) / project_.sampleRate).c_str());
    ImGui::PopFont();
    ImGui::SameLine(0, 16 * s);
    ImGui::PushFont(fonts().mono);
    ImGui::TextColored(vec(kVioletHi), "compás %s", formatBarsBeats(pos).c_str());
    ImGui::PopFont();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, 10 * s));
    // El tempo se aplica al soltar: mueve la canción entera.
    static float bpm = 0;
    static bool held = false;
    if (!held) bpm = float(project_.bpm);
    const auto step = [&](const char* id, double by) {
        if (ImGui::Button(id, ImVec2(b, 52 * s))) setTempo(std::clamp(std::round(project_.bpm + by), 20.0, 999.0));
    };
    step("\u2212##tempo", -1);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(w - 2 * (b + gap));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8 * s, (52 * s - ImGui::GetTextLineHeight()) * 0.5f));
    ImGui::DragFloat("##bpm", &bpm, 0.1f, 20.0f, 999.0f, "%.2f BPM", ImGuiSliderFlags_AlwaysClamp);
    ImGui::PopStyleVar();
    held = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit()) setTempo(std::round(double(bpm) * 100) / 100);
    ImGui::SameLine();
    step("+##tempo", 1);
    const float half = (w - gap) * 0.5f;
    dimText("Compás");
    ImGui::SameLine(half + gap);
    dimText("Tonalidad");
    ImGui::SetNextItemWidth(half);
    signatureCombo();
    ImGui::SameLine();
    ImGui::SetNextItemWidth(half);
    keyCombo();
    dimText("Imán: a dónde se ajustan los clips");
    ImGui::SetNextItemWidth(w);
    snapCombo();
    ui::checkbox("Metrónomo al reproducir y grabar", &settings_.metronome);
    ImGui::SetNextItemWidth(w);
    ui::sliderFloat("##metronomo", &settings_.metronomeGainDb, -40.0f, 6.0f, "Volumen %.0f dB");
    static const char* const kCount[] = {"Sin cuenta", "1 compás", "2 compases"};
    dimText("Cuenta previa al grabar");
    ui::segmented("##cuenta", &settings_.countInBars, kCount, 3);
    ImGui::PopStyleVar();
    ImGui::Separator();
    tempoMenu();
    ImGui::EndPopup();
}

// ---- Los avisos: abajo, en su sitio ------------------------------------------------------------------------------------------------

void App::phoneToasts() {
    auto& P = phone::state();
    const double now = ImGui::GetTime();
    const float s = uiScale();
    bool alone = false;  // se va sin que nadie lo cierre
    std::erase_if(toasts_, [&](const Toast& t) {
        alone |= t.until < now && t.until > 0;
        return t.until < now;
    });
    const float before = P.notice;
    // Al salir o irse un aviso, lo de encima se mueve: un toque que ya iba de camino no puede caer en otro botón.
    const auto resize = [&](float h) {
        P.notice = h;
        if (std::fabs(h - before) < 1) return;
        animating_ = true;
        if (alone || h > before) finger::ignore(P.at.notice.y1 - std::max(h, before) - P.strip, P.at.notice.y1, 0.35);
    };
    if (toasts_.empty()) return resize(0);
    const Box& r = P.at.notice;
    std::function<void()> chosen;
    ImGui::SetNextWindowSize(ImVec2(r.w(), std::max(1.0f, r.h())));
    phone::beginBar("##avisos", {r.x0, r.y0, r.x1, std::max(r.y1, r.y0 + 1)}, kBg);
    if (!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float y = r.y0 + 4 * s;
    // Los dos últimos: con más no quedaría sitio para lo que se está haciendo.
    for (size_t i = toasts_.size() > 2 ? toasts_.size() - 2 : 0; i < toasts_.size(); ++i) {
        Toast& t = toasts_[i];
        ImGui::PushID(int(i));
        const float cross = 44 * s, room = r.w() - 26 * s - cross, th = ImGui::CalcTextSize(t.text.c_str(), nullptr, false, room).y;
        // Uno al lado de otro si caben con su texto entero; si no, uno debajo de otro.
        const float inner = r.w() - 40 * s, one = 44 * s;
        float wide = -8 * s;
        for (const auto& [name, act] : t.actions) wide += buttonWidth(name.c_str()) + 8 * s;
        const bool stack = wide > inner;
        const float rows = stack ? float(t.actions.size()) : t.actions.empty() ? 0.0f : 1.0f, bh = rows * one + std::max(0.0f, rows - 1) * 6 * s;
        const float h = std::max(44 * s, th + 18 * s) + (bh > 0 ? bh + 10 * s : 0);
        const ImVec2 a(r.x0 + 6 * s, y), b(r.x1 - 6 * s, y + h);
        dl->AddRectFilled(a, b, col(kPanelHi), 11 * s);
        dl->AddRect(a, b, col(mix(kBorder, t.color, 0.4f)), 11 * s);
        dl->AddRectFilled(ImVec2(a.x + 5 * s, a.y + 9 * s), ImVec2(a.x + 8 * s, b.y - 9 * s), col(t.color), 2 * s);
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(a.x + 16 * s, y + (std::max(44 * s, th + 18 * s) - th) * 0.5f), col(kText), t.text.c_str(), nullptr, room);
        if (phone::barButton("cerrar", Icon::Cross, nullptr, ImVec2(b.x - cross, y), ImVec2(cross, 44 * s))) t.until = 0;
        float bx = a.x + 14 * s, by = b.y - bh - 8 * s;
        for (size_t k = 0; k < t.actions.size(); ++k) {
            const char* const name = t.actions[k].first.c_str();
            const float w = stack ? inner : std::min(buttonWidth(name), inner);
            ImGui::SetCursorScreenPos(ImVec2(bx, by));
            if (k == 0 ? primaryButton(name, ImVec2(w, one)) : sideButton(name, w)) chosen = t.actions[k].second, t.until = 0;
            stack ? by += one + 6 * s : bx += w + 8 * s;
        }
        y += h + 4 * s;
        ImGui::PopID();
    }
    ImGui::End();
    resize(y - r.y0 + 2 * s);
    if (chosen) chosen();
}

}  // namespace surge
