// Piano roll, pistas de instrumento y MIDI (fase 9).
//
// El piano roll edita las notas de un clip MIDI. Toda edicion pasa por el historial
// (deshacer) y por las funciones puras de engine/timeline/midi_edit.h. Las notas que se
// oyen al editar o al tocar con el teclado del ordenador van al instrumento de la pista
// por su cola en vivo (sin bloqueos), asi suenan aunque el transporte este parado.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <set>
#include <utility>

#include "engine/timeline/midi_edit.h"
#include "services/midi/smf.h"
#include "services/producer/mix_moves.h"
#include "services/projects/project_io.h"
#include "services/settings/settings.h"
#include "services/util/paths.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/mobile/finger.h"
#include "ui/mobile/phone.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"
#include "ui/fx/fx.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;

namespace {

std::string escapePct(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '%') o += '%';
        o += c;
    }
    return o;
}

struct Grid {
    const char* name;
    double beats;  // 0 = libre
};
const Grid kGrids[] = {{"1/4", 1.0},          {"1/8", 0.5},          {"1/16", 0.25},          {"1/32", 0.125},
                       {"1/4 tresillo", 2.0 / 3}, {"1/8 tresillo", 1.0 / 3}, {"1/16 tresillo", 1.0 / 6}, {"Libre", 0.0}};
constexpr int kNumGrids = int(sizeof kGrids / sizeof kGrids[0]);

// Teclado del ordenador: fila Z..M = una octava (con las negras en la fila de arriba) y
// fila Q..I = la siguiente. 'semi' = semitonos desde el Do de la octava elegida.
struct KeyMap {
    ImGuiKey key;
    int semi;
};
const KeyMap kKeys[] = {
    {ImGuiKey_Z, 0},  {ImGuiKey_S, 1},  {ImGuiKey_X, 2},  {ImGuiKey_D, 3},     {ImGuiKey_C, 4},  {ImGuiKey_V, 5},
    {ImGuiKey_G, 6},  {ImGuiKey_B, 7},  {ImGuiKey_H, 8},  {ImGuiKey_N, 9},     {ImGuiKey_J, 10}, {ImGuiKey_M, 11},
    {ImGuiKey_Comma, 12},
    {ImGuiKey_Q, 12}, {ImGuiKey_2, 13}, {ImGuiKey_W, 14}, {ImGuiKey_3, 15},    {ImGuiKey_E, 16}, {ImGuiKey_R, 17},
    {ImGuiKey_5, 18}, {ImGuiKey_T, 19}, {ImGuiKey_6, 20}, {ImGuiKey_Y, 21},    {ImGuiKey_7, 22}, {ImGuiKey_U, 23},
    {ImGuiKey_I, 24},
};

bool isBlack(int pitch) {
    const int k = pitch % 12;
    return k == 1 || k == 3 || k == 6 || k == 8 || k == 10;
}

enum class Drag { None, Move, Resize, Marquee, Erase, Velocity, Keys, Scroll, Seek };

struct DragState {
    Drag kind = Drag::None;
    Project before;
    std::vector<MidiNote> orig;  // notas del clip al empezar
    int anchor = -1;             // nota agarrada
    float mx0 = 0, my0 = 0;
    int64_t t0 = 0;              // posicion relativa al origen del clip al pulsar
    int p0 = 0;
    bool moved = false;
    bool historyPushed = false;
    int sounding = -1;           // nota que suena mientras se arrastra
    std::vector<int> selBefore;
    double viewStart0 = 0;
    float scrollY0 = 0;
    int64_t lastT = 0;           // velocidad: por donde iba el raton en el fotograma anterior
    float lastV = 0;
};
DragState g;

// Con el dedo, un toque dura un instante: la nota suena un poco mas para que se oiga.
struct Ring {
    std::string track;
    int pitch = -1;
    double until = 0;
} g_ring;
double g_soundAt = 0;

int64_t gridSamples(const App& app) {
    const double b = kGrids[std::clamp(app.piano_.grid, 0, kNumGrids - 1)].beats;
    return b <= 0 ? 0 : std::max<int64_t>(1, int64_t(std::llround(b * app.project_.samplesPerBeat())));
}

// Punto de rejilla (absoluto) en o antes de 'abs'.
int64_t floorGrid(int64_t abs, int64_t grid) {
    if (grid <= 0) return abs;
    return int64_t(std::floor(double(abs) / double(grid))) * grid;
}
int64_t roundGrid(int64_t abs, int64_t grid) {
    if (grid <= 0) return abs;
    return int64_t(std::floor(double(abs) / double(grid) + 0.5)) * grid;
}

}  // namespace

// ---------------------------------------------------------------------------
// Operaciones de la aplicacion
// ---------------------------------------------------------------------------

void App::liveNote(const std::string& trackId, bool on, int pitch, float velocity) {
    InstrumentProcessor* ip = instReg_.find(trackId);
    if (!ip) {
        republish();
        ip = instReg_.find(trackId);
    }
    if (ip) ip->pushLive(on, std::clamp(pitch, 0, 127), std::clamp(velocity, 0.01f, 1.0f));
}

void App::pianoOpen(const std::string& clipId) {
    const Clip* c = project_.findClip(clipId);
    if (!c || !c->midi) return;
    showPianoRoll_ = true;
    piano_.focusWin = true;
    if (piano_.clipId != clipId) {
        piano_.clipId = clipId;
        piano_.sel.clear();
        piano_.spp = 0;       // ajustar la vista al abrir
        piano_.scrollY = -1;
    }
}

void App::togglePianoRoll() {
    if (const Clip* const c = project_.findClip(selectedClip_); !(c && c->midi) && !project_.findClip(piano_.clipId)) {
        const Track* t = project_.findTrack(selectedTrack_);
        const auto notes = [](const Clip& x) { return x.midi; };
        if (!t || std::none_of(t->clips.begin(), t->clips.end(), notes)) {
            const auto it = std::find_if(project_.tracks.begin(), project_.tracks.end(), [&](const Track& x) { return std::any_of(x.clips.begin(), x.clips.end(), notes); });
            t = it == project_.tracks.end() ? nullptr : &*it;
        }
        if (t) piano_.clipId = std::find_if(t->clips.begin(), t->clips.end(), notes)->id, piano_.sel.clear(), piano_.spp = 0, piano_.scrollY = -1;
    }
    toggleWindow(&showPianoRoll_);
}

std::string App::addInstrumentTrack(InstrumentType type, const InstrumentPreset* sound) {
    beginEdit("Crear pista de instrumento");
    const std::string name = sound ? sound->name : std::string(instrumentInfo(type).name) + " " + std::to_string(project_.tracks.size() + 1);
    Track& made = edit::addInstrumentTrack(project_, name, type);
    if (sound) made.instrument.params = sound->params;
    const std::string id = made.id;
    selectedTrack_ = revealTrack_ = id;
    selectedClip_.clear();
    endEdit();
    if (type == InstrumentType::Sampler)
        toast(phone::touch() ? "Sampler creado. Ponle un sonido en «Ajustes», con «Cargar muestra»." : "Sampler creado: arrastra un audio sobre su pista o usa \"Cargar muestra\" en el Inspector", kCyan, 7);
    return id;
}

void App::instrumentMenu() {
    for (int k = 0; k < int(InstrumentType::Count); ++k) {
        const InstrumentInfo& in = instrumentInfo(InstrumentType(k));
        const std::vector<InstrumentPreset>& sounds = instrumentPresets(in.type);
        if (sounds.empty()) {
            if (ImGui::MenuItem(in.name)) addInstrumentTrack(in.type);
            ImGui::SetItemTooltip("%s", in.description);
        } else if (beginSubmenu(in.name)) {
            for (const InstrumentPreset& q : sounds)
                if (ImGui::MenuItem(q.name)) addInstrumentTrack(in.type, &q);
            endSubmenu();
        }
    }
}

std::string App::newMidiClip(const std::string& trackId, int64_t pos) {
    Track* t = project_.findTrack(trackId);
    if (!t || !t->isInstrument()) return {};
    const double bar = project_.samplesPerBar();
    const int64_t start = int64_t(std::floor(double(std::max<int64_t>(0, pos)) / bar) * bar);
    beginEdit("Nuevo clip MIDI");
    std::string cid = edit::addMidiClip(project_, trackId, start, int64_t(std::llround(bar)), "MIDI");
    selectedTrack_ = trackId;
    selectClip(cid, false);
    endEdit();
    pianoOpen(cid);
    return cid;
}

void App::importMidiDialog() {
    if (!hasProject_) return;
    if (platform::kIsWeb) {
        platform::webPickMidiFile();  // llega despues por onDropFiles
        return;
    }
    auto r = platform::openMidiFile();
    if (!r.available) {
        pathPromptTitle_ = "Importar MIDI: escribe la ruta completa del archivo .mid";
        pathPromptCallback_ = [this](const std::string& p) { importMidiFile(p); };
        showPathPrompt_ = true;
        return;
    }
    if (r.accepted && !r.paths.empty()) importMidiFile(r.paths.front());
}

void App::importMidiFile(const std::string& path) {
    smf::File f;
    std::string err;
    if (!smf::readFile(path, f, err)) {
        toast("No se pudo importar el MIDI: " + err, kRed, 8);
        return;
    }
    importMidi(f, pathToUtf8(pathFromUtf8(path).stem()));
}

void App::importMidi(const smf::File& f, const std::string& base, int64_t where) {
    size_t notes = 0;
    for (auto& t : f.tracks) notes += t.notes.size();
    if (notes == 0) {
        toast("El archivo MIDI no tiene notas", kYellow, 6);
        return;
    }
    beginEdit("Importar MIDI");
    // En un proyecto vacio se adopta el tempo y el compas del archivo.
    const bool empty = project_.contentEnd() == 0;
    if (empty) {
        project_.bpm = std::clamp(f.firstBpm(), 20.0, 999.0);
        project_.timeSigNum = f.tsNum;
        project_.timeSigDen = f.tsDen;
    }
    const double bar = project_.samplesPerBar();
    const int64_t at = empty ? 0 : int64_t(std::floor(double(where < 0 ? engine_.position() : where) / bar) * bar);
    auto ids = smf::importToProject(f, project_, at, base);
    if (!ids.empty()) {
        selectedTrack_ = ids.front();
        const Track* t = project_.findTrack(ids.front());
        if (t && !t->clips.empty()) selectClip(t->clips.front().id, false);
    }
    endEdit();
    char msg[256];
    std::snprintf(msg, sizeof msg, "MIDI importado: %zu %s en %zu %s%s", notes, notes == 1 ? "nota" : "notas", ids.size(),
                  ids.size() == 1 ? "pista" : "pistas", empty ? "" : ", al tempo de la canción");
    std::string m = msg;
    if (f.tempos.size() > 1) m += ". El archivo cambia de tempo: se usa uno solo";
    toast(m, kGreen, 8);
    if (!ids.empty() && !selectedClip_.empty()) pianoOpen(selectedClip_);
}

void App::exportMidi(const std::string& clipId, const std::string& trackId) {
    const Clip* c = clipId.empty() ? nullptr : project_.findClip(clipId);
    const Track* t = (!c && !trackId.empty()) ? project_.findTrack(trackId) : nullptr;
    smf::File f = c ? smf::exportClip(project_, clipId)
                    : smf::exportFromProject(project_, t ? std::vector<std::string>{t->id} : std::vector<std::string>{});
    size_t notes = 0;
    for (auto& t : f.tracks) notes += t.notes.size();
    if (notes == 0) {
        toast("No hay notas que exportar", kYellow, 5);
        return;
    }
    std::string name = sanitizeFileName(c ? c->name : (t ? t->name : project_.name)) + ".mid";
    fs::path file;
    if (platform::kIsWeb) {
        file = fs::path("/tmp") / pathFromUtf8(name);
    } else {
        auto r = platform::saveFile("Exportar MIDI", name, "Archivo MIDI", "mid");
        if (r.available) {
            if (!r.accepted || r.paths.empty()) return;
            file = pathFromUtf8(r.paths.front());
        } else {
            fs::path dir = projectDir().empty() ? (settings_.projectsDir.empty() ? defaultDocumentsDirectory()
                                                                                 : pathFromUtf8(settings_.projectsDir))
                                                : pathFromUtf8(projectDir());
            file = dir / pathFromUtf8(name);
        }
    }
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    std::string err;
    if (!smf::writeFile(pathToUtf8(file), f, err)) {
        toast(err, kRed, 6);
        return;
    }
    if (platform::kIsWeb)
        platform::webDownloadFile(pathToUtf8(file), name);
    else
        toast("MIDI exportado (" + std::to_string(notes) + " notas): " + pathToUtf8(file), kGreen, 8);
}

void App::loadSamplerSample(const std::string& trackId) {
    if (platform::kIsWeb) {
        pendingSampleTrack_ = trackId;
        platform::webPickAudioFiles();
        return;
    }
    auto r = platform::openAudioFiles("Muestra del Sampler", false);
    if (!r.available) {
        pathPromptTitle_ = "Muestra del Sampler: escribe la ruta completa del audio";
        pathPromptCallback_ = [this, trackId](const std::string& p) { importFiles({p}, trackId, 0); };
        showPathPrompt_ = true;
        return;
    }
    if (r.accepted && !r.paths.empty()) importFiles({r.paths.front()}, trackId, 0);
}

// ---------------------------------------------------------------------------
// Editor del instrumento (Inspector)
// ---------------------------------------------------------------------------

void drawInstrumentEditor(App& app, Track& t) {
    const float s = app.uiScale();
    const std::string tid = t.id;
    Instrument& in = t.instrument;
    const InstrumentInfo& ii = instrumentInfo(in.type);
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted("Instrumento");
    ImGui::PopFont();
    ImGui::SameLine();
    ImGui::SetNextItemWidth(std::min(160 * s, ImGui::GetContentRegionAvail().x));
    if (ui::beginCombo("##insttype", ii.name)) {
        for (int k = 0; k < int(InstrumentType::Count); ++k) {
            const InstrumentInfo& o = instrumentInfo(InstrumentType(k));
            if (ImGui::Selectable(o.name, o.type == in.type) && o.type != in.type) {
                app.beginEdit("Cambiar instrumento");
                in.type = o.type;
                in.params = instrumentDefaults(o.type);
                const char* sound = o.name;   // el que trae de salida, si tiene nombre
                for (const InstrumentPreset& q : instrumentPresets(o.type))
                    if (q.params == in.params) sound = q.name;
                if (Track* const mine = app.project_.findTrack(tid)) mine->name = moves::nameWithSound(mine->name, sound);
                app.endEdit();
            }
        }
        ImGui::EndCombo();
    }
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", instrumentInfo(in.type).description);
    ImGui::PopStyleColor();
    const InstrumentInfo& info = instrumentInfo(in.type);
    if (in.type == InstrumentType::Sampler) {
        auto m = app.pool_.get(in.sampleMediaId);
        if (m && m->buffer)
            ImGui::Text("Muestra: %s (%.2f s)", m->name.c_str(), m->buffer->durationSeconds());
        else if (m)
            ImGui::TextColored(vec(m->missing ? kRed : kText2), "Muestra: %s%s", m->name.c_str(),
                               m->missing ? " (no encontrada)" : " (cargando...)");
        else
            ImGui::TextColored(vec(kYellow), "Sin muestra: no suena hasta que cargues un audio.");
        if (ImGui::Button("Cargar muestra...")) app.loadSamplerSample(tid);
        ImGui::SetItemTooltip("También puedes arrastrar un audio sobre la pista del Sampler");
        if (!in.sampleMediaId.empty()) {
            sameLineIfFits(buttonWidth("Quitar muestra"));
            if (ImGui::Button("Quitar muestra")) {
                app.beginEdit("Quitar muestra");
                in.sampleMediaId.clear();
                app.endEdit();
            }
        }
    }
    const std::vector<InstrumentPreset>& presets = instrumentPresets(in.type);
    if (!presets.empty()) {
        // Marcado, el que coincide con los parametros; si se han retocado, ninguno.
        const InstrumentPreset* now = nullptr;
        for (const InstrumentPreset& q : presets)
            if (q.params == in.params) now = &q;
        ImGui::SetNextItemWidth(-1);
        if (ui::beginCombo("##instpreset", now ? now->name : "Elegir un sonido...")) {
            for (const InstrumentPreset& q : presets)
                if (ImGui::Selectable(q.name, &q == now)) {
                    app.beginEdit("Cambiar sonido");
                    in.params = q.params;
                    if (Track* const mine = app.project_.findTrack(tid)) mine->name = moves::nameWithSound(mine->name, q.name);
                    app.endEdit();
                }
            ImGui::EndCombo();
        }
    }
    if (ImGui::Button("Restablecer sonido")) {
        app.beginEdit("Restablecer instrumento");
        in.params = instrumentDefaults(in.type);
        app.endEdit();
    }
    // Los nombres mandan en el ancho mientras quede sitio para el valor; el que aun asi no cabe se lee entero al pasar por encima.
    float labelW = 0;
    for (int k = 0; k < info.numParams; ++k) labelW = std::max(labelW, ImGui::CalcTextSize(info.params[k].name).x + 10 * s);
    labelW = std::min(labelW, ImGui::GetContentRegionAvail().x * 0.58f);
    for (int k = 0; k < info.numParams; ++k) {
        const FxParamInfo& pi = info.params[k];
        ImGui::PushID(k);
        ImGui::AlignTextToFramePadding();
        const std::string shown = fitText(pi.name, labelW - 6 * s);
        ImGui::TextUnformatted(shown.c_str());
        if (shown != pi.name) ImGui::SetItemTooltip("%s", pi.name);
        ImGui::SameLine(labelW);
        ImGui::SetNextItemWidth(-1);
        float v = in.params[size_t(k)];
        const std::string label = std::string("Instrumento: ") + pi.name;
        if (pi.scale == FxScale::Choice) {
            const int c = int(std::lround(v));
            if (ui::beginCombo("##c", instrumentFormatParam(in.type, k, v).c_str())) {
                for (int o = 0; o <= int(pi.max); ++o)
                    if (ImGui::Selectable(pi.choices[o], o == c)) {
                        app.beginEdit(label);
                        in.params[size_t(k)] = float(o);
                        app.endEdit();
                    }
                ImGui::EndCombo();
            }
        } else if (pi.scale == FxScale::Toggle) {
            bool b = v >= 0.5f;
            if (ui::checkbox("##t", &b)) {
                app.beginEdit(label);
                in.params[size_t(k)] = b ? 1.0f : 0.0f;
                app.endEdit();
            }
        } else {
            const std::string disp = escapePct(instrumentFormatParam(in.type, k, v));
            ImGuiSliderFlags fl = ImGuiSliderFlags_NoInput;
            if (pi.scale == FxScale::Log) fl |= ImGuiSliderFlags_Logarithmic;
            const bool changed = ui::sliderFloat("##v", &v, pi.min, pi.max, disp.c_str(), fl);
            if (ImGui::IsItemActivated()) app.beginEdit(label);
            if (changed) {
                in.params[size_t(k)] = instrumentClampParam(in.type, k, v);
                app.endEdit();
            }
            ImGui::SetItemTooltip("Arrastra para cambiar. Clic derecho: valor por defecto (%s).",
                                  instrumentFormatParam(in.type, k, pi.def).c_str());
            if (fineTune(&v, pi.min, pi.max, pi.def, pi.scale == FxScale::Log, std::string(pi.name) + "  " + instrumentFormatParam(in.type, k, v))) {
                app.beginEdit(label);
                in.params[size_t(k)] = instrumentClampParam(in.type, k, v);
                app.endEdit();
            }
        }
        ImGui::PopID();
    }
    ImGui::Spacing();
    const Clip* first = nullptr;
    for (const Clip& c : t.clips)
        if (c.midi) {
            first = &c;
            break;
        }
    if (first) {
        const std::string cid = first->id;
        if (ImGui::Button("Abrir piano roll")) app.pianoOpen(cid);
        sameLineIfFits(buttonWidth("Nuevo clip en el cursor"));
    }
    if (ImGui::Button("Nuevo clip en el cursor")) app.newMidiClip(tid, app.engine_.position());
}

// ---------------------------------------------------------------------------
// Ventana del piano roll
// ---------------------------------------------------------------------------

// Las teclas (o los golpes de una batería) para tocar con varios dedos. Devuelve lo que hay pulsado ahora.
static std::set<int> touchKeys(App& app, ImVec2 a, ImVec2 size, bool drums, InstrumentType kind) {
    auto& U = app.piano_;
    const float s = app.uiScale(), gap = 4 * s;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    std::set<int> down;
    a.y += gap, size.y -= gap;
    const ImGuiID id = ImGui::GetID("##teclas");
    if (drums) {
        std::vector<int> pieces;
        for (int p = 0; p < 128; ++p)
            if (*instrumentNoteName(kind, p)) pieces.push_back(p);
        if (pieces.empty()) return down;
        // Primero lo que más se toca: bombo, caja, palmas y charles.
        constexpr int kFirst[] = {gm::Kick, gm::Snare, gm::Clap, gm::HatClosed, gm::HatOpen, gm::Rim, gm::TomLow, gm::TomLowMid, gm::Crash, gm::Ride};
        const auto turn = [&](int p) { return std::find(std::begin(kFirst), std::end(kFirst), p); };
        std::stable_sort(pieces.begin(), pieces.end(), [&](int x, int y) { return turn(x) < turn(y); });
        const int rows = size.y > 120 * s ? 2 : 1, cols = std::max(1, std::min(int((pieces.size() + size_t(rows) - 1) / size_t(rows)), int(size.x / (64 * s))));
        const ImVec2 each(size.x / float(cols), size.y / float(rows));
        finger::area(a, ImVec2(a.x + size.x, a.y + size.y), finger::Under::Keys, id);
        for (int i = 0; i < std::min(int(pieces.size()), rows * cols); ++i) {
            const ImVec2 p(a.x + each.x * float(i % cols), a.y + each.y * float(i / cols)), q(p.x + each.x - gap, p.y + each.y - gap);
            bool on = false;
            for (const touch::Key& k : finger::keys(id)) on |= k.x >= p.x && k.x < q.x && k.y >= p.y && k.y < q.y;
            if (on) down.insert(pieces[size_t(i)]);
            const unsigned c = fx::huePalette(float(i) / float(pieces.size()), currentPalette().light);
            dl->AddRectFilled(p, q, col(mix(kPanelHi, c, on ? 0.85f : 0.22f)), 10 * s);
            dl->AddRect(p, q, col(mix(kBorder, c, 0.6f)), 10 * s);
            constexpr float kSmall = 0.88f;
            const float room = (each.x - 10 * s) / kSmall, lh = ImGui::GetTextLineHeight() * kSmall;
            std::string name = instrumentNoteName(kind, pieces[size_t(i)]), more;  // los largos, en dos líneas
            if (const size_t cut = name.rfind(' '); cut != std::string::npos && ImGui::CalcTextSize(name.c_str()).x > room) more = name.substr(cut + 1), name.resize(cut);
            float y = (p.y + q.y - lh * (more.empty() ? 1 : 2)) * 0.5f;
            for (const std::string& t : {name, more}) {
                const std::string line = fitText(t.c_str(), room);
                dl->AddText(ImGui::GetFont(), ImGui::GetFontSize() * kSmall, ImVec2((p.x + q.x - ImGui::CalcTextSize(line.c_str()).x * kSmall) * 0.5f, y), col(kText), line.c_str());
                y += lh;
            }
        }
        return down;
    }
    // La octava, a los lados; en medio, tantas teclas blancas como quepan a un dedo de ancho.
    const float side = 44 * s;
    if (phone::barButton("##menos", Icon::Back, nullptr, a, ImVec2(side, size.y))) U.octave = std::max(0, U.octave - 1);
    if (phone::barButton("##mas", Icon::Forward, nullptr, ImVec2(a.x + size.x - side, a.y), ImVec2(side, size.y))) U.octave = std::min(8, U.octave + 1);
    a.x += side, size.x -= 2 * side;
    const int whites = std::max(7, int(size.x / (46 * s)));
    const float w = size.x / float(whites), blackH = size.y * 0.58f, blackW = w * 0.62f;
    constexpr int semis[] = {0, 2, 4, 5, 7, 9, 11};
    const int base = 12 * (U.octave + 1);
    const auto whitePitch = [&](int i) { return base + 12 * (i / 7) + semis[i % 7]; };
    finger::area(a, ImVec2(a.x + size.x, a.y + size.y), finger::Under::Keys, id);
    for (const touch::Key& k : finger::keys(id)) {
        if (k.x < a.x || k.x >= a.x + size.x || k.y < a.y - 30 * s || k.y > a.y + size.y + 30 * s) continue;
        const int i = std::clamp(int((k.x - a.x) / w), 0, whites - 1);
        int pitch = whitePitch(i);
        if (k.y < a.y + blackH) {  // arriba, las negras que haya a un lado o a otro
            const float in = (k.x - a.x) / w - float(i);
            if (in > 1 - blackW / w * 0.5f && isBlack(pitch + 1) && i + 1 < whites) ++pitch;
            else if (in < blackW / w * 0.5f && isBlack(pitch - 1) && i > 0) --pitch;
        }
        if (pitch >= 0 && pitch < 128) down.insert(pitch);
    }
    for (int i = 0; i < whites; ++i) {
        const int pitch = whitePitch(i);
        if (pitch > 127) break;
        const ImVec2 p(a.x + w * float(i), a.y), q(p.x + w - 1.5f * s, a.y + size.y);
        dl->AddRectFilled(p, q, col(down.count(pitch) ? kViolet : 0xE6E9F1), 5 * s, ImDrawFlags_RoundCornersBottom);
        if (i % 7 == 0) dl->AddText(ImVec2(p.x + 6 * s, q.y - 20 * s), col(0x3B4252), midiNoteName(pitch).c_str());
    }
    for (int i = 0; i + 1 < whites; ++i) {
        const int pitch = whitePitch(i) + 1;
        if (pitch > 127 || !isBlack(pitch)) continue;
        const float x = a.x + w * float(i + 1);
        dl->AddRectFilled(ImVec2(x - blackW * 0.5f, a.y), ImVec2(x + blackW * 0.5f, a.y + blackH), col(down.count(pitch) ? kViolet : 0x1D222C), 4 * s, ImDrawFlags_RoundCornersBottom);
    }
    return down;
}

void drawPianoRoll(App& app) {
    auto& U = app.piano_;
    const float s = app.uiScale();
    app.pianoFocused_ = false;
    ImGui::SetNextWindowSize(ImVec2(900 * s, 460 * s), ImGuiCond_FirstUseEver);
    if (U.focusWin) {
        ImGui::SetNextWindowFocus();
        U.focusWin = false;
    }
    Project& P = app.project_;
    const bool touch = phone::touch();
    const Clip* const named = phone::on() && app.hasProject_ ? P.findClip(U.clipId) : nullptr;
    const bool open = ui::beginPanel(((named ? printable(named->name) : "Piano roll") + "###pianoroll").c_str(), &app.showPianoRoll_, ui::Icon::Keys,
                                     touch ? ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse : 0);
    Track* owner = nullptr;
    Clip* clip = app.hasProject_ ? P.findClip(U.clipId, &owner) : nullptr;
    auto releaseAll = [&]() {
        if (owner)
            for (auto& [p, pos] : U.held) app.liveNote(owner->id, false, p, 0);
        U.held.clear();
        if (U.mouseNote >= 0 && owner) app.liveNote(owner->id, false, U.mouseNote, 0);
        U.mouseNote = -1;
        if (g.sounding >= 0 && owner) app.liveNote(owner->id, false, g.sounding, 0);
        g.sounding = -1;
    };
    if (!open) {
        releaseAll();
        ImGui::End();
        return;
    }
    // Sigue al clip MIDI elegido en la Playlist.
    if (app.hasProject_ && g.kind == Drag::None && !app.selectedClip_.empty() && app.selectedClip_ != U.clipId) {
        const Clip* sc = P.findClip(app.selectedClip_);
        if (sc && sc->midi) {
            releaseAll();
            U.clipId = app.selectedClip_;
            U.sel.clear();
            U.spp = 0;
            U.scrollY = -1;
            clip = P.findClip(U.clipId, &owner);
        }
    }
    // Sin notas que tocar, las teclas siguen siendo de la cancion.
    app.pianoFocused_ = clip && clip->midi && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (!clip || !clip->midi || !owner) {
        g = DragState();
        ImGui::TextDisabled("No hay ningún clip de notas abierto.");
        if (touch) ImGui::TextWrapped("Toca dos veces en una pista de instrumento para crear uno, y otras dos en él para abrirlo aquí.");
        else ImGui::TextWrapped("Haz doble clic en el carril de una pista de instrumento para crear uno, y otro doble clic en el clip para escribir aquí. "
                           "También puedes importar un archivo .mid.");
        if (app.hasProject_) {
            if (ImGui::Button("Nueva pista de instrumento...")) ImGui::OpenPopup("##instrumentos");
            if (ImGui::BeginPopup("##instrumentos")) {
                app.instrumentMenu();
                ImGui::EndPopup();
            }
            sameLineIfFits(buttonWidth("Crear una instrumental..."));
            if (ImGui::Button("Crear una instrumental...")) app.openBeat();
            sameLineIfFits(buttonWidth("Importar MIDI..."));
            if (ImGui::Button("Importar MIDI...")) app.importMidiDialog();
        }
        ImGui::End();
        return;
    }
    const std::string cid = clip->id, tid = owner->id;
    const unsigned color = owner->color;
    // Baterias y transiciones: cada nota es una pieza (36 bombo, 38 caja...) y se ensena su nombre.
    const InstrumentType kind = owner->instrument.type;
    const bool drumKit = isDrumMap(kind) || kind == InstrumentType::Fx;
    auto noteLabel = [drumKit, kind](int pitch) {
        const char* piece = drumKit ? instrumentNoteName(kind, pitch) : "";
        return *piece ? std::string(piece) : midiNoteName(pitch);
    };
    const int64_t origin = midi::clipOrigin(*clip);
    const int64_t grid = gridSamples(app);
    const double spb = P.samplesPerBeat();
    const int64_t cellLen = grid > 0 ? grid : int64_t(std::llround(spb / 4));
    U.sel.erase(std::remove_if(U.sel.begin(), U.sel.end(), [&](int i) { return i < 0 || i >= int(clip->notes.size()); }),
                U.sel.end());
    const float vel01 = float(U.lastVel) / 127.0f;

    // ---- Lo que se hace con las notas elegidas: lo piden las teclas y, con el dedo, los botones de abajo ----
    auto edit1 = [&](const char* label, auto fn) {
        app.beginEdit(label);
        fn(*app.project_.findClip(cid));
        app.endEdit();
        clip = P.findClip(cid, &owner);
    };
    auto doQuantize = [&](bool ends) {
        const auto idx = U.sel.empty() ? midi::allNotes(*clip) : U.sel;
        if (grid <= 0 || idx.empty()) return;
        app.beginEdit("Cuantizar notas");
        const int n = midi::quantizeNotes(*app.project_.findClip(cid), idx, grid, 1.0f, ends);
        app.endEdit();
        app.toast(std::to_string(n) + " notas cuantizadas", kText2, 2);
    };
    auto removeSel = [&] {
        edit1("Borrar notas", [&](Clip& x) { midi::deleteNotes(x, U.sel); });
        U.sel.clear();
    };
    auto shift = [&](int64_t dt, int dp) { edit1(dt ? "Mover notas" : "Transponer", [&](Clip& x) { midi::moveNotes(x, U.sel, dt, dp); }); };
    auto copySel = [&] {
        U.clipboard.clear();
        int64_t first = INT64_MAX;
        for (int i : U.sel) first = std::min(first, clip->notes[size_t(i)].start);
        for (int i : U.sel) {
            MidiNote n = clip->notes[size_t(i)];
            n.start -= first;
            U.clipboard.push_back(n);
        }
    };
    auto pasteNotes = [&] {  // en el cursor
        const int64_t at = std::max<int64_t>(0, floorGrid(app.engine_.position(), grid) - origin);
        std::vector<int> added;
        edit1("Pegar notas", [&](Clip& x) {
            for (MidiNote n : U.clipboard) {
                n.start += at;
                added.push_back(midi::addNote(x, n));
            }
            midi::fitClipToNotes(x, x.length);
        });
        U.sel = added;
    };
    auto duplicateSel = [&] {  // detras de la seleccion
        int64_t first = INT64_MAX, last = 0;
        for (int i : U.sel) {
            first = std::min(first, clip->notes[size_t(i)].start);
            last = std::max(last, clip->notes[size_t(i)].start + clip->notes[size_t(i)].length);
        }
        int64_t span = last - first;
        if (grid > 0) span = std::max(grid, int64_t(std::ceil(double(span) / double(grid))) * grid);
        std::vector<int> added;
        const auto src = U.sel;
        edit1("Duplicar notas", [&](Clip& x) {
            for (int i : src) {
                MidiNote n = x.notes[size_t(i)];
                n.start += span;
                added.push_back(midi::addNote(x, n));
            }
            midi::fitClipToNotes(x, x.length);
        });
        U.sel = added;
    };

    // ---- Barra de herramientas ----
    const float keysH = touch && U.touchKeys ? (phone::state().at.land ? 104 : 168) * s : 0, stripH = touch && !U.sel.empty() ? 56 * s : 0;
    if (touch) {
        // Una sola fila: la rejilla, tocar y lo demás, detras de los tres puntos.
        const float dots = 40 * s, each = (ImGui::GetContentRegionAvail().x - dots - 2 * ImGui::GetStyle().ItemSpacing.x) / 2;
        ImGui::SetNextItemWidth(each);
        if (ui::beginCombo("##rejilla", (std::string("Rejilla ") + kGrids[U.grid].name).c_str())) {
            for (int k = 0; k < kNumGrids; ++k)
                if (ImGui::Selectable(kGrids[k].name, k == U.grid)) U.grid = k;
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (chipButton(drumKit ? "Tocar la batería" : "Tocar el teclado", U.touchKeys, kViolet, ImVec2(each, ImGui::GetFrameHeight()))) U.touchKeys = !U.touchKeys;
        ImGui::SameLine();
        if (moreButton("##mas")) ImGui::OpenPopup("##masnotas");
        if (ImGui::BeginPopup("##masnotas")) {
            const bool any = !clip->notes.empty();
            if (ImGui::MenuItem("Elegir todas", nullptr, false, any)) U.sel = midi::allNotes(*clip);
            if (ImGui::MenuItem("Pegar en el cursor", nullptr, false, !U.clipboard.empty())) pasteNotes();
            if (ImGui::MenuItem(U.sel.empty() ? "Ajustar todas a la rejilla" : "Ajustar las elegidas a la rejilla", nullptr, false, any && grid > 0)) doQuantize(false);
            if (ImGui::MenuItem("Y también su final", nullptr, false, any && grid > 0)) doQuantize(true);
            ImGui::MenuItem("Grabar lo que toco mientras suena", nullptr, &U.recordNotes);
            ImGui::MenuItem("Ver la fuerza de cada nota", nullptr, &U.touchLane);
            if (ImGui::MenuItem("Ver el clip entero")) U.spp = 0, U.scrollY = -1;
            if (ImGui::MenuItem("Sacar sus notas en MIDI")) app.exportMidi(cid);
            ImGui::SetNextItemWidth(-1);
            ui::sliderFloat("##alto", &U.touchKeyH, 18, 40, "Alto de las teclas %.0f");
            ImGui::SetNextItemWidth(-1);
            ui::sliderInt("##fuerza", &U.lastVel, 1, 127, "Fuerza de las notas nuevas %d");
            ImGui::EndPopup();
        }
        clip = P.findClip(cid, &owner);
        if (!clip || !owner) return ImGui::End();
    } else {
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted(clip->name.c_str());
    ImGui::PopFont();
    ImGui::SameLine();
    ImGui::TextDisabled("%s · %s · %zu notas", owner->name.c_str(), instrumentInfo(owner->instrument.type).name,
                        clip->notes.size());
    if (!U.sel.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("| %zu seleccionadas", U.sel.size());
    }
    ImGui::SameLine();
    if (ui::smallButton("Exportar .mid")) app.exportMidi(cid);
    auto textW = [&](const char* t) { return ImGui::CalcTextSize(t).x + ImGui::GetStyle().FramePadding.x * 2 + 30 * s; };
    ImGui::SetNextItemWidth(120 * s);
    if (ui::beginCombo("Rejilla", kGrids[U.grid].name)) {
        for (int k = 0; k < kNumGrids; ++k)
            if (ImGui::Selectable(kGrids[k].name, k == U.grid)) U.grid = k;
        ImGui::EndCombo();
    }
    sameLineIfFits(110 * s + textW("Velocidad"));
    ImGui::SetNextItemWidth(110 * s);
    ui::sliderInt("Velocidad", &U.lastVel, 1, 127);
    ImGui::SetItemTooltip("Velocidad de las notas nuevas y de las que tocas con el teclado");
    sameLineIfFits(textW("Cuantizar") + textW("Cuantizar con final"));
    ImGui::BeginDisabled(grid <= 0 || clip->notes.empty());
    if (ImGui::Button("Cuantizar")) doQuantize(false);
    ImGui::SetItemTooltip("Lleva el inicio de las notas (las seleccionadas o todas) a la rejilla. Mayus+Q");
    ImGui::SameLine();
    if (ImGui::Button("Cuantizar con final")) doQuantize(true);
    ImGui::EndDisabled();
    sameLineIfFits(textW("Teclado del ordenador") + textW("- Octava 8 +") + 20 * s);
    if (ui::checkbox("Teclado del ordenador", &U.keyboard) && !U.keyboard) releaseAll();
    ImGui::SetItemTooltip("Z S X D C V G B H N J M = una octava; Q 2 W 3 E R 5 T 6 Y 7 U I = la siguiente.\n"
                          "Re Pag / Av Pag: cambiar de octava.");
    ImGui::SameLine();
    if (ui::smallButton("-")) U.octave = std::max(0, U.octave - 1);
    ImGui::SameLine();
    ImGui::Text("Octava %d", U.octave);
    ImGui::SameLine();
    if (ui::smallButton("+")) U.octave = std::min(8, U.octave + 1);
    sameLineIfFits(textW("Grabar notas"));
    ui::checkbox("Grabar notas", &U.recordNotes);
    ImGui::SetItemTooltip("Con la reproducción en marcha, lo que tocas con el teclado se añade al clip.\n"
                          "El momento de cada nota se toma al dibujar la pantalla (precisión de unos 16 ms, más la "
                          "latencia de salida): cuantiza después si hace falta.");
    }

    // ---- Lienzo ----
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin0 = ImGui::GetCursorScreenPos();
    ImVec2 avail = ImGui::GetContentRegionAvail();
    avail.x = std::max(avail.x, 200 * s);
    avail.y = std::max(avail.y - keysH - stripH, (touch ? 60 : 160) * s);
    const float kw = (drumKit ? touch ? 92 : 120 : touch ? 48 : 56) * s, rh = (touch ? 30 : 18) * s, vh = touch && !U.touchLane ? -4 * s : std::min((touch ? 88 : 70) * s, avail.y * (touch ? 0.3f : 0.22f));
    const float gx0 = origin0.x + kw, gx1 = origin0.x + avail.x;
    const float gy0 = origin0.y + rh, gy1 = origin0.y + avail.y - vh - 4 * s;
    const float vy0 = gy1 + 4 * s, vy1 = origin0.y + avail.y;
    const float gw = gx1 - gx0, gh = gy1 - gy0;
    ImGui::InvisibleButton("##canvas", avail,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered();
    const ImGuiID canvasId = ImGui::GetItemID();
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;

    // Vista inicial: el clip entero a lo ancho y centrado en sus notas. Con letra, más cerca si hace falta para leer las
    // sílabas (casi todas: una muy corta no obliga a perder de vista el resto).
    if (U.spp <= 0) {
        U.spp = std::max(1.0, double(clip->length) / std::max(100.0f, gw) * 1.05);
        std::vector<double> legible;
        for (auto& n : clip->notes)
            if (!n.text.empty()) legible.push_back(double(n.length) / (ImGui::CalcTextSize(n.text.c_str()).x + 7 * s));
        if (!legible.empty()) {
            const auto at = legible.begin() + long(legible.size() / 8);
            std::nth_element(legible.begin(), at, legible.end());
            U.spp = std::clamp(*at, U.spp / 4, U.spp);
        }
        U.viewStart = std::max<double>(0.0, double(clip->start) - U.spp * 8);
    }
    const float keyH = std::clamp(touch ? U.touchKeyH : U.keyH, 6.0f, 40.0f) * s;
    if (const finger::Move m = finger::canvas(canvasId); m.any()) {  // desplazar con un dedo y acercar con dos
        if (m.zoom != 1) {
            const double at = U.viewStart + double(m.x - gx0) * U.spp;
            U.spp = std::clamp(U.spp / double(m.zoom), 2.0, 20000.0);
            U.viewStart = at - double(m.x - gx0) * U.spp;
        }
        U.viewStart = std::max(0.0, U.viewStart - double(m.dx) * U.spp);
        if (U.scrollY >= 0) U.scrollY = std::max(0.0f, U.scrollY - m.dy);
    }
    if (U.scrollY < 0) {
        double mean = 60;
        if (!clip->notes.empty()) {
            mean = 0;
            for (auto& n : clip->notes) mean += n.pitch;
            mean /= double(clip->notes.size());
        }
        U.scrollY = float((127.0 - mean) * keyH - gh / 2);
    }
    U.scrollY = std::clamp(U.scrollY, 0.0f, std::max(0.0f, 128 * keyH - gh));
    auto xOf = [&](double abs) { return gx0 + float((abs - U.viewStart) / U.spp); };
    auto absAt = [&](float x) { return U.viewStart + double(x - gx0) * U.spp; };
    auto yOf = [&](int pitch) { return gy0 + (127 - pitch) * keyH - U.scrollY; };
    auto pitchAt = [&](float y) { return std::clamp(127 - int(std::floor((y - gy0 + U.scrollY) / keyH)), 0, 127); };

    // Fondo: filas de teclas.
    dl->AddRectFilled(ImVec2(origin0.x, origin0.y), ImVec2(gx1, vy1), col(kBg));
    dl->PushClipRect(ImVec2(origin0.x, gy0), ImVec2(gx1, gy1), true);
    const int pTop = pitchAt(gy0), pBot = pitchAt(gy1);
    for (int p = pBot; p <= pTop; ++p) {
        const float y = yOf(p);
        dl->AddRectFilled(ImVec2(gx0, y), ImVec2(gx1, y + keyH), col(isBlack(p) ? kBg : kBg2));
        if (p % 12 == 0) dl->AddLine(ImVec2(gx0, y + keyH), ImVec2(gx1, y + keyH), col(kBorder));
    }
    // Lineas verticales: rejilla, pulsos y compases.
    const double bar = P.samplesPerBar();
    const double a0 = absAt(gx0), a1 = absAt(gx1);
    auto vlines = [&](double step, unsigned c, float alpha) {
        if (step <= 0 || step / U.spp < 6) return;
        for (double a = std::floor(a0 / step) * step; a <= a1; a += step)
            dl->AddLine(ImVec2(xOf(a), gy0), ImVec2(xOf(a), gy1), col(c, alpha));
    };
    if (grid > 0) vlines(double(grid), kBorder, 0.35f);
    vlines(spb, kBorder, 0.8f);
    vlines(bar, kText2, 0.35f);
    // Fuera del clip, oscurecido.
    const float cx0 = xOf(double(clip->start)), cx1 = xOf(double(clip->end()));
    if (cx0 > gx0) dl->AddRectFilled(ImVec2(gx0, gy0), ImVec2(std::min(cx0, gx1), gy1), col(currentPalette().light ? kText2 : 0x000000, currentPalette().light ? 0.22f : 0.45f));
    if (cx1 < gx1) dl->AddRectFilled(ImVec2(std::max(cx1, gx0), gy0), ImVec2(gx1, gy1), col(currentPalette().light ? kText2 : 0x000000, currentPalette().light ? 0.22f : 0.45f));
    dl->AddLine(ImVec2(cx0, gy0), ImVec2(cx0, gy1), col(color, 0.9f), 1.5f);
    dl->AddLine(ImVec2(cx1, gy0), ImVec2(cx1, gy1), col(color, 0.9f), 1.5f);

    // Notas.
    auto inSel = [&](int i) { return std::find(U.sel.begin(), U.sel.end(), i) != U.sel.end(); };
    for (int i = 0; i < int(clip->notes.size()); ++i) {
        const MidiNote& n = clip->notes[size_t(i)];
        const int64_t a = origin + n.start;
        const float x0 = xOf(double(a)), x1 = std::max(x0 + 3.0f, xOf(double(a + n.length)));
        if (x1 < gx0 || x0 > gx1) continue;
        const float y = yOf(n.pitch);
        if (y + keyH < gy0 || y > gy1) continue;
        const bool audible = a >= clip->start && a < clip->end();
        const float v = float(n.velocity) / 127.0f;
        const bool lt = currentPalette().light;
        // Mas fuerza = mas viva (oscuro) o mas intensa (claro).
        const unsigned c = lt ? mix(mix(color, 0xFFFFFF, 0.45f), mix(color, 0x000000, 0.12f), v) : mix(mix(color, kBg2, 0.35f), mix(color, 0xFFFFFF, 0.35f), v);
        const bool sl = inSel(i);
        const ImVec2 na(x0, y + 1), nb(x1, y + keyH - 1);
        // La nota que suena se enciende: la posicion real del cursor esta dentro de ella.
        const int64_t now = app.engine_.position();
        const bool ring = app.engine_.isPlaying() && audible && now >= a && now < a + n.length;
        if ((ring || sl) && fx::light().brightness() > 0) {
            fx::additive(dl);
            fx::glow(dl, na, nb, (ring ? 11 : 7) * s, col(ring ? mix(color, 0xFFFFFF, 0.25f) : color, ring ? 0.75f : 0.45f), 3 * s);
            fx::normal(dl);
        }
        const unsigned cc = ring ? mix(c, 0xFFFFFF, 0.45f) : c;
        fx::gradientV(dl, na, nb, mix(cc, 0xFFFFFF, lt ? 0.18f : 0.14f), mix(cc, 0x000000, lt ? 0.02f : 0.12f), 3.0f * s, audible ? 1.0f : 0.35f);
        dl->AddRect(na, nb, col(sl ? kText : mix(c, lt ? 0x000000 : kBg, lt ? 0.30f : 0.5f), sl ? 1.0f : 0.9f), 3.0f * s, 0, sl ? 2.0f : 1.0f);
        // Con letra se lee la silaba (lo que canta la nota); la altura ya la dice el teclado y sale al pasar por encima.
        // Si no cabe por poco, se escribe algo más pequeña.
        const float room = n.text.empty() ? (x1 - x0 > 34 * s ? 1.0f : 0.0f) : (x1 - x0 - 5 * s) / ImGui::CalcTextSize(n.text.c_str()).x;
        if (room > 0.7f && keyH >= 12 * s) {
            const float size = ImGui::GetFontSize() * std::min(1.0f, room);
            dl->AddText(ImGui::GetFont(), size, ImVec2(x0 + (n.text.empty() ? 4 : 3) * s, y + (keyH - size) * 0.5f), col(fx::relativeLuminance(cc) > 0.30f ? 0x0B0D12 : 0xFFFFFF, 0.92f),
                        (n.text.empty() ? noteLabel(n.pitch) : n.text).c_str());
        }
    }
    // Cursor de reproduccion.
    const float px = xOf(double(app.engine_.position()));
    if (px >= gx0 && px <= gx1) dl->AddLine(ImVec2(px, gy0), ImVec2(px, gy1), col(kText, 0.85f), 1.5f);
    // Con el dedo, las notas elegidas se cogen sin mantener pulsado, y la elegida lleva un asa al final para su duración.
    ImVec2 handle(-1, -1);
    if (touch) {
        using finger::Under;
        finger::area(ImVec2(gx0, gy0), ImVec2(gx1, gy1), Under::Canvas, canvasId);
        for (int i : U.sel) {
            const MidiNote& n = clip->notes[size_t(i)];
            const float x0 = xOf(double(origin + n.start)), x1 = xOf(double(origin + n.start + n.length)), y = yOf(n.pitch);
            finger::area(ImVec2(x0 - 6 * s, y - 6 * s), ImVec2(std::max(x1, x0 + 30 * s), y + keyH + 6 * s), Under::Grab, canvasId);
            if (U.sel.size() > 1) continue;
            handle = ImVec2(std::max(x1, x0 + 30 * s) + 14 * s, y + keyH * 0.5f);
            if (handle.x > gx1) continue;
            dl->AddLine(ImVec2(x1, handle.y), handle, col(kText, 0.7f), 2 * s);
            dl->AddCircleFilled(handle, 9 * s, col(kText), 24);
            dl->AddCircle(handle, 9 * s, col(kBg, 0.7f), 24, 1.5f * s);
            finger::area(ImVec2(handle.x - 14 * s, handle.y - 22 * s), ImVec2(handle.x + 26 * s, handle.y + 22 * s), Under::Grab, canvasId);
        }
    }
    dl->PopClipRect();
    if (touch) {
        finger::area(ImVec2(gx0, origin0.y), ImVec2(gx1, gy0), finger::Under::Ruler, canvasId);
        finger::area(ImVec2(origin0.x, gy0), ImVec2(gx0, gy1), finger::Under::Grab, canvasId);
        if (U.touchLane) finger::area(ImVec2(gx0, vy0), ImVec2(gx1, vy1), finger::Under::Grab, canvasId);
    }

    // Teclado de la izquierda.
    dl->PushClipRect(ImVec2(origin0.x, gy0), ImVec2(gx0, gy1), true);
    for (int p = pBot; p <= pTop; ++p) {
        const float y = yOf(p);
        const bool down = U.held.count(p) || U.mouseNote == p;
        const unsigned kc = down ? kViolet : (isBlack(p) ? 0x2B303B : 0xD8DCE6);
        const float right = isBlack(p) && !drumKit ? gx0 - kw * 0.35f : gx0;   // en una batería lleva el nombre: entera, que quepa
        dl->AddRectFilled(ImVec2(origin0.x, y), ImVec2(right, y + keyH), col(kc));
        dl->AddLine(ImVec2(origin0.x, y + keyH), ImVec2(gx0, y + keyH), col(kBorder));
        if (drumKit && *instrumentNoteName(kind, p) && keyH >= 11 * s) {
            dl->PushClipRect(ImVec2(origin0.x, y), ImVec2(gx0, y + keyH), true);
            dl->AddText(ImVec2(origin0.x + 3 * s, y + (keyH - ImGui::GetTextLineHeight()) * 0.5f),
                        col(isBlack(p) || down ? 0xF3F6FC : 0x14171F), instrumentNoteName(kind, p));   // las teclas son iguales en todos los temas
            dl->PopClipRect();
        } else if (p % 12 == 0 && keyH >= 9 * s && !drumKit) {
            dl->AddText(ImVec2(origin0.x + 3 * s, y + (keyH - ImGui::GetTextLineHeight()) * 0.5f), col(down ? 0xF3F6FC : 0x14171F),
                        midiNoteName(p).c_str());
        }
    }
    dl->PopClipRect();

    // Regla.
    dl->AddRectFilled(ImVec2(gx0, origin0.y), ImVec2(gx1, gy0), col(kPanel));
    dl->PushClipRect(ImVec2(gx0, origin0.y), ImVec2(gx1, gy0), true);
    {
        const double step = bar / U.spp < 40 ? bar * 4 : bar;
        for (double a = std::floor(a0 / step) * step; a <= a1; a += step) {
            const float x = xOf(a);
            dl->AddLine(ImVec2(x, origin0.y + rh * 0.4f), ImVec2(x, gy0), col(kText2));
            char b[16];
            std::snprintf(b, sizeof b, "%d", int(std::llround(a / bar)) + 1);
            dl->AddText(ImVec2(x + 3 * s, origin0.y + 1 * s), col(kText2), b);
        }
        if (px >= gx0 && px <= gx1) dl->AddTriangleFilled(ImVec2(px - 5 * s, origin0.y), ImVec2(px + 5 * s, origin0.y),
                                                          ImVec2(px, origin0.y + 7 * s), col(kText));
    }
    dl->PopClipRect();

    // Carril de velocidad.
    if (vh > 0) dl->AddRectFilled(ImVec2(origin0.x, vy0), ImVec2(gx1, vy1), col(kPanel)), dl->AddText(ImVec2(origin0.x + 3 * s, vy0 + 2 * s), col(kText2), touch ? "Fuerza" : "Velocidad");
    dl->PushClipRect(ImVec2(gx0, vy0), ImVec2(gx1, vy1), true);
    for (int i = 0; vh > 0 && i < int(clip->notes.size()); ++i) {
        const MidiNote& n = clip->notes[size_t(i)];
        const float x = xOf(double(origin + n.start));
        if (x < gx0 - 4 || x > gx1 + 4) continue;
        const float h = (vy1 - vy0 - 6 * s) * float(n.velocity) / 127.0f;
        const unsigned c = inSel(i) ? kText : color;
        dl->AddLine(ImVec2(x, vy1 - 2 * s), ImVec2(x, vy1 - 2 * s - h), col(c), 2.0f);
        dl->AddCircleFilled(ImVec2(x, vy1 - 2 * s - h), (touch ? 5 : 3) * s, col(c));
    }
    dl->PopClipRect();

    // ---- Raton ----
    const bool inGrid = mouse.x >= gx0 && mouse.x < gx1 && mouse.y >= gy0 && mouse.y < gy1;
    const bool inKeys = mouse.x >= origin0.x && mouse.x < gx0 && mouse.y >= gy0 && mouse.y < gy1;
    const bool inVel = mouse.x >= gx0 && mouse.x < gx1 && mouse.y >= vy0 && mouse.y < vy1;
    const bool inRuler = mouse.x >= gx0 && mouse.x < gx1 && mouse.y >= origin0.y && mouse.y < gy0;
    const int64_t mRel = int64_t(std::llround(absAt(mouse.x))) - origin;
    const int mPitch = pitchAt(mouse.y);
    int hoverNote = -1;
    bool hoverEdge = false;
    if (hovered && inGrid) {
        hoverNote = midi::noteAt(*clip, mRel, mPitch);
        if (hoverNote >= 0) {
            const MidiNote& n = clip->notes[size_t(hoverNote)];
            const float x0 = xOf(double(origin + n.start)), x1 = xOf(double(origin + n.start + n.length));
            hoverEdge = !touch && x1 - mouse.x < 6 * s && x1 - x0 > 12 * s;
        }
        if (touch && handle.x >= 0 && mouse.x > handle.x - 14 * s && mouse.x < handle.x + 26 * s && std::fabs(mouse.y - handle.y) < 22 * s) {
            hoverNote = U.sel.front(), hoverEdge = true;
        } else if (touch && hoverNote < 0) {
            // Una nota corta es más fina que un dedo: vale la que esté al lado.
            float best = 9 * s;
            for (int i = 0; i < int(clip->notes.size()); ++i) {
                const MidiNote& n = clip->notes[size_t(i)];
                const float x0 = xOf(double(origin + n.start)), x1 = xOf(double(origin + n.start + n.length)), y = yOf(n.pitch);
                const float d = std::max({x0 - mouse.x, mouse.x - x1, 0.0f}) + 2 * std::max({y - mouse.y, mouse.y - y - keyH, 0.0f});
                if (d < best) best = d, hoverNote = i;
            }
        }
    }
    if (hoverEdge || g.kind == Drag::Resize) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    else if (g.kind == Drag::Move) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    if (hovered && hoverNote >= 0 && g.kind == Drag::None && !touch) {
        const MidiNote& n = clip->notes[size_t(hoverNote)];
        ImGui::SetTooltip("%s%s%s  vel %d  %s", n.text.c_str(), n.text.empty() ? "" : "  ", noteLabel(n.pitch).c_str(), n.velocity,
                          app.formatBarsBeats(origin + n.start).c_str());
    }
    auto sound = [&](int pitch) {
        if (g.sounding == pitch) return;
        const double now = ImGui::GetTime();
        if (g_ring.pitch >= 0) app.liveNote(g_ring.track, false, std::exchange(g_ring.pitch, -1), 0);
        if (g.sounding >= 0 && pitch < 0 && touch && now - g_soundAt < 0.22) g_ring = {tid, g.sounding, g_soundAt + 0.22};
        else if (g.sounding >= 0) app.liveNote(tid, false, g.sounding, 0);
        g.sounding = pitch;
        g_soundAt = now;
        if (pitch >= 0) app.liveNote(tid, true, pitch, vel01);
    };
    if (g_ring.pitch >= 0) {
        app.animating_ = true;
        if (ImGui::GetTime() >= g_ring.until) app.liveNote(g_ring.track, false, std::exchange(g_ring.pitch, -1), 0);
    }
    auto pushHistory = [&](const char* label) {
        if (!g.historyPushed) {
            app.history_.push(g.before, label);
            g.historyPushed = true;
        }
    };

    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        g = DragState();
        g.before = P;
        g.orig = clip->notes;
        g.mx0 = mouse.x;
        g.my0 = mouse.y;
        g.t0 = mRel;
        g.p0 = mPitch;
        const bool held = finger::held();
        if (inRuler) {
            app.seek(std::max<int64_t>(0, int64_t(absAt(mouse.x))));
            if (touch) g.kind = Drag::Seek;
        } else if (inKeys) {
            g.kind = Drag::Keys;
            U.mouseNote = mPitch;
            app.liveNote(tid, true, mPitch, vel01);
        } else if (inVel) {
            g.kind = Drag::Velocity;
        } else if (inGrid && hoverNote >= 0) {
            const bool additive = io.KeyCtrl || io.KeyShift;
            if (additive) {
                if (inSel(hoverNote))
                    U.sel.erase(std::find(U.sel.begin(), U.sel.end(), hoverNote));
                else
                    U.sel.push_back(hoverNote);
            } else if (!inSel(hoverNote)) {
                U.sel = {hoverNote};
            }
            if (inSel(hoverNote)) {
                g.kind = hoverEdge ? Drag::Resize : Drag::Move;
                g.anchor = hoverNote;
                const MidiNote& n = clip->notes[size_t(hoverNote)];
                U.noteLen = n.length;
                U.lastVel = n.velocity;
                sound(n.pitch);
            }
        } else if (inGrid && (io.KeyCtrl || io.KeyShift || held)) {
            g.kind = Drag::Marquee;
            g.selBefore = U.sel;
        } else if (inGrid) {
            // Nota nueva en la celda (y se puede arrastrar en el mismo gesto).
            U.sel.clear();
            MidiNote n;
            n.start = std::max<int64_t>(0, floorGrid(origin + mRel, grid) - origin);
            n.length = U.noteLen > 0 ? U.noteLen : cellLen;
            n.pitch = mPitch;
            n.velocity = U.lastVel;
            pushHistory("Añadir nota");
            const int idx = midi::addNote(*clip, n);
            // Una nota que pasa del final del clip lo alarga.
            if (origin + n.start + n.length > clip->end()) midi::fitClipToNotes(*clip, clip->length);
            app.endEdit();
            U.sel = {idx};
            g.orig = clip->notes;
            g.kind = Drag::Move;
            g.anchor = idx;
            sound(n.pitch);
        }
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && inGrid) {
        g = DragState();
        g.before = P;
        g.kind = Drag::Erase;
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
        g = DragState();
        g.kind = Drag::Scroll;
        g.mx0 = mouse.x;
        g.my0 = mouse.y;
        g.viewStart0 = U.viewStart;
        g.scrollY0 = U.scrollY;
    }

    const bool leftDown = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    switch (g.kind) {
        case Drag::Move:
        case Drag::Resize: {
            if (!leftDown) break;
            const float dx = mouse.x - g.mx0, still = touch ? 6 * s : 3;
            if (!g.moved && std::fabs(dx) < still && std::fabs(mouse.y - g.my0) < still) break;
            g.moved = true;
            if (g.anchor < 0 || g.anchor >= int(g.orig.size())) break;
            Clip* c = P.findClip(cid);
            if (!c) break;
            const MidiNote& a = g.orig[size_t(g.anchor)];
            const int64_t dSmp = int64_t(std::llround(double(dx) * U.spp));
            c->notes = g.orig;
            if (g.kind == Drag::Move) {
                const int64_t newAbs = io.KeyAlt ? origin + a.start + dSmp : roundGrid(origin + a.start + dSmp, grid);
                const int dp = mPitch - g.p0;
                pushHistory("Mover notas");
                midi::moveNotes(*c, U.sel, newAbs - (origin + a.start), dp);
                sound(c->notes[size_t(g.anchor)].pitch);
            } else {
                const int64_t endAbs = origin + a.start + a.length + dSmp;
                const int64_t snapped = io.KeyAlt ? endAbs : roundGrid(endAbs, grid);
                pushHistory("Cambiar duración");
                midi::resizeNotes(*c, U.sel, std::max<int64_t>(midi::kMinNoteLength, snapped - (origin + a.start)) - a.length);
                U.noteLen = c->notes[size_t(g.anchor)].length;
            }
            // Notas que pasan del final: el clip se alarga.
            int64_t maxEnd = 0;
            for (const MidiNote& n : c->notes) maxEnd = std::max(maxEnd, origin + n.start + n.length);
            if (maxEnd > c->end()) midi::fitClipToNotes(*c, c->length);
            app.endEdit();
            break;
        }
        case Drag::Marquee: {
            if (!leftDown) break;
            const float x0 = std::min(g.mx0, mouse.x), x1 = std::max(g.mx0, mouse.x);
            const float y0 = std::min(g.my0, mouse.y), y1 = std::max(g.my0, mouse.y);
            dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), col(kViolet, 0.15f));
            dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), col(kVioletHi));
            auto ids = midi::notesInRect(*clip, int64_t(absAt(x0)) - origin, int64_t(absAt(x1)) - origin, pitchAt(y1),
                                         pitchAt(y0));
            U.sel = g.selBefore;
            for (int i : ids)
                if (!inSel(i)) U.sel.push_back(i);
            break;
        }
        case Drag::Erase: {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Right)) break;
            if (!inGrid) break;
            const int i = midi::noteAt(*clip, mRel, mPitch);
            if (i >= 0) {
                pushHistory("Borrar notas");
                midi::deleteNotes(*clip, {i});
                U.sel.clear();
                app.endEdit();
            }
            break;
        }
        case Drag::Velocity: {
            if (!leftDown) break;
            const float v = std::clamp((vy1 - 2 * s - mouse.y) / (vy1 - vy0 - 6 * s) * 127.0f, 1.0f, 127.0f);
            if (!g.moved) g.moved = true, g.lastT = mRel, g.lastV = v;
            // Todas las notas por las que ha pasado desde el fotograma anterior: deprisa, el raton se salta varias. Una nota recien puesta queda elegida
            // sin que nadie la elija, asi que solo cuentan las elegidas si son varias.
            Clip next = *clip;
            if (midi::paintVelocity(next, U.sel.size() > 1 ? U.sel : std::vector<int>{}, g.lastT, g.lastV, mRel, v, std::llround(double((touch ? 12 : 4) * s) * U.spp))) {
                pushHistory("Velocidad");
                *clip = std::move(next);
                app.endEdit();
            }
            g.lastT = mRel, g.lastV = v;
            ImGui::SetTooltip("Velocidad %d", int(std::lround(v)));
            break;
        }
        case Drag::Keys: {
            if (!leftDown) break;
            if (inKeys && mPitch != U.mouseNote) {  // glissando
                app.liveNote(tid, false, U.mouseNote, 0);
                U.mouseNote = mPitch;
                app.liveNote(tid, true, mPitch, vel01);
            }
            break;
        }
        case Drag::Seek:
            if (leftDown) app.seek(std::max<int64_t>(0, int64_t(absAt(std::clamp(mouse.x, gx0, gx1)))));
            break;
        case Drag::Scroll: {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Middle)) break;
            U.viewStart = std::max(0.0, g.viewStart0 - double(mouse.x - g.mx0) * U.spp);
            U.scrollY = g.scrollY0 - (mouse.y - g.my0);
            break;
        }
        default: break;
    }
    const bool anyReleased = ImGui::IsMouseReleased(ImGuiMouseButton_Left) ||
                             ImGui::IsMouseReleased(ImGuiMouseButton_Right) ||
                             ImGui::IsMouseReleased(ImGuiMouseButton_Middle);
    if (anyReleased && g.kind != Drag::None) {
        if (g.kind == Drag::Keys && U.mouseNote >= 0) {
            app.liveNote(tid, false, U.mouseNote, 0);
            U.mouseNote = -1;
        }
        sound(-1);
        g.kind = Drag::None;
    }

    // Rueda: arriba/abajo = notas; Ctrl = zoom horizontal; Mayus = desplazar en el tiempo; Alt = alto de las teclas.
    if (hovered && io.MouseWheel != 0.0f) {
        const float w = io.MouseWheel;
        if (io.KeyCtrl) {
            const double at = absAt(mouse.x);
            U.spp = std::clamp(U.spp * std::pow(0.85, double(w)), 2.0, 20000.0);
            U.viewStart = std::max(0.0, at - double(mouse.x - gx0) * U.spp);
        } else if (io.KeyShift) {
            U.viewStart = std::max(0.0, U.viewStart - double(w) * 60.0 * s * U.spp);
        } else if (io.KeyAlt) {
            U.keyH = std::clamp(U.keyH * std::pow(1.12f, w), 6.0f, 40.0f);
        } else {
            U.scrollY -= w * keyH * 3;
        }
    }
    if (hovered && io.MouseWheelH != 0.0f) U.viewStart = std::max(0.0, U.viewStart - double(io.MouseWheelH) * 60.0 * s * U.spp);

    // ---- Teclado ----
    if (app.pianoFocused_ && !io.WantTextInput && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) {  // con una lista desplegada se esta eligiendo
        auto pressed = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, false); };
        auto repeat = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, true); };
        Clip* c = P.findClip(cid);
        if (c) {
            const auto all = midi::allNotes(*c);
            if (!U.sel.empty() && (pressed(ImGuiKey_Delete) || pressed(ImGuiKey_Backspace))) removeSel();
            if (io.KeyCtrl && pressed(ImGuiKey_A)) U.sel = all;
            if (!io.KeyCtrl && pressed(ImGuiKey_Escape)) U.sel.clear();
            if (!U.sel.empty() && !io.KeyCtrl) {
                if (repeat(ImGuiKey_UpArrow)) shift(0, io.KeyShift ? 12 : 1);
                if (repeat(ImGuiKey_DownArrow)) shift(0, io.KeyShift ? -12 : -1);
                if (repeat(ImGuiKey_RightArrow)) shift(cellLen, 0);
                if (repeat(ImGuiKey_LeftArrow)) shift(-cellLen, 0);
            }
            if (io.KeyShift && !io.KeyCtrl && pressed(ImGuiKey_Q)) doQuantize(false);
            // Copiar, cortar, pegar (en el cursor) y duplicar (detras de la seleccion).
            if (io.KeyCtrl && !U.sel.empty() && pressed(ImGuiKey_C)) copySel();
            if (io.KeyCtrl && !U.sel.empty() && pressed(ImGuiKey_X)) {
                copySel();
                edit1("Cortar notas", [&](Clip& x) { midi::deleteNotes(x, U.sel); });
                U.sel.clear();
            }
            if (io.KeyCtrl && !U.clipboard.empty() && pressed(ImGuiKey_V)) pasteNotes();
            if (io.KeyCtrl && !U.sel.empty() && pressed(ImGuiKey_D)) duplicateSel();
        }
        // Teclado del ordenador como piano.
        if (U.keyboard && !io.KeyCtrl && !io.KeyAlt) {
            if (pressed(ImGuiKey_PageUp)) U.octave = std::min(8, U.octave + 1);
            if (pressed(ImGuiKey_PageDown)) U.octave = std::max(0, U.octave - 1);
            for (const KeyMap& k : kKeys) {
                const int pitch = std::clamp(12 * (U.octave + 1) + k.semi, 0, 127);
                if (io.KeyShift && k.key == ImGuiKey_Q) continue;  // Mayus+Q = cuantizar
                if (ImGui::IsKeyPressed(k.key, false) && !U.held.count(pitch)) {
                    U.held[pitch] = app.engine_.isPlaying() ? app.engine_.position() : -1;
                    app.liveNote(tid, true, pitch, vel01);
                }
            }
        }
    }
    // Con el dedo: los botones de lo elegido y, debajo, las teclas para tocar.
    std::set<int> fingers;
    if (touch) {
        if (stripH > 0) {
            const struct {
                const char* label;
                Icon icon;
                unsigned color;
                std::function<void()> go;
            } items[] = {{"Borrar", Icon::Trash, kRed, [&] { removeSel(); }},
                         {"Duplicar", Icon::Repeat, 0, [&] { duplicateSel(); }},
                         {"Copiar", Icon::Copy, 0, [&] { copySel(), app.toast("Copiadas. Pon el cursor donde quieras y pégalas desde los tres puntos.", kGreen, 3); }},
                         {"Subir", Icon::Up, 0, [&] { shift(0, 1); }},
                         {"Bajar", Icon::Down, 0, [&] { shift(0, -1); }},
                         {"Más", Icon::Gear, 0, [&] { ImGui::OpenPopup("##masnota"); }}};
            const float w = std::min(avail.x / float(IM_ARRAYSIZE(items)), 96 * s);
            for (int i = 0; i < IM_ARRAYSIZE(items); ++i)
                if (phone::barButton(items[i].label, items[i].icon, items[i].label, ImVec2(origin0.x + (avail.x - w * float(IM_ARRAYSIZE(items))) * 0.5f + w * float(i), vy1), ImVec2(w, stripH), false, false, items[i].color)) items[i].go();
            if (ImGui::BeginPopup("##masnota")) {
                int v = U.sel.empty() ? U.lastVel : clip->notes[size_t(U.sel.front())].velocity;
                ImGui::SetNextItemWidth(-1);
                const bool changed = ui::sliderInt("##v", &v, 1, 127, "Fuerza %d");
                if (ImGui::IsItemActivated()) app.beginEdit("Velocidad");
                if (changed && midi::setVelocity(*clip, U.sel, v)) app.endEdit();
                if (ImGui::MenuItem("Una octava arriba")) shift(0, 12);
                if (ImGui::MenuItem("Una octava abajo")) shift(0, -12);
                if (ImGui::MenuItem("Un paso antes")) shift(-cellLen, 0);
                if (ImGui::MenuItem("Un paso después")) shift(cellLen, 0);
                if (ImGui::MenuItem("El doble de larga")) edit1("Cambiar duración", [&](Clip& x) { for (int i : U.sel) x.notes[size_t(i)].length *= 2; midi::fitClipToNotes(x, x.length); });
                if (ImGui::MenuItem("La mitad de larga")) edit1("Cambiar duración", [&](Clip& x) { for (int i : U.sel) x.notes[size_t(i)].length = std::max<int64_t>(midi::kMinNoteLength, x.notes[size_t(i)].length / 2); });
                if (ImGui::MenuItem("Dejar de elegirlas")) U.sel.clear();
                ImGui::EndPopup();
            }
        }
        if (keysH > 0) fingers = touchKeys(app, ImVec2(origin0.x, vy1 + stripH), ImVec2(avail.x, keysH), drumKit, kind);
        for (int pitch : fingers)
            if (!U.held.count(pitch)) {
                U.held[pitch] = app.engine_.isPlaying() ? app.engine_.position() : -1;
                app.liveNote(tid, true, pitch, vel01);
            }
    }
    // Soltar teclas (aunque la ventana haya perdido el foco).
    for (auto it = U.held.begin(); it != U.held.end();) {
        const int pitch = it->first;
        bool stillDown = fingers.count(pitch) > 0;
        if (app.pianoFocused_ && U.keyboard)
            for (const KeyMap& k : kKeys)
                if (std::clamp(12 * (U.octave + 1) + k.semi, 0, 127) == pitch && ImGui::IsKeyDown(k.key)) stillDown = true;
        if (stillDown) {
            ++it;
            continue;
        }
        app.liveNote(tid, false, pitch, 0);
        // Grabacion: la nota se anade al soltarla (si se toco con el transporte en marcha).
        const int64_t from = it->second;
        const int64_t to = app.engine_.isPlaying() ? app.engine_.position() : -1;
        if (U.recordNotes && from >= 0 && to >= 0) {
            MidiNote n;
            n.start = from - origin;
            n.length = to > from ? to - from : cellLen;  // la vuelta del loop: una celda
            n.pitch = pitch;
            n.velocity = U.lastVel;
            if (n.start >= 0) {
                app.beginEdit("Grabar nota");
                Clip* c = app.project_.findClip(cid);
                const int idx = midi::addNote(*c, n);
                midi::fitClipToNotes(*c, c->length);
                app.endEdit();
                U.sel = {idx};
            }
        }
        it = U.held.erase(it);
    }
    ImGui::End();
}

}  // namespace surge
