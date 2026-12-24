// Voice Lab, pestaña "Voces": una tarjeta por voz con de quién es, su registro y una muestra para oírla.
// El permiso se guarda junto al modelo (services/voice/voice_library) y sin él la voz no se puede usar.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

#include "imgui.h"
#include "services/voice/own_python.h"
#include "imgui_internal.h"
#include "services/util/paths.h"
#include "services/util/sysinfo.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/fx/fx.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"
#include "ui/voice_lab/voice_ui.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;
using json = nlohmann::json;

// ---------------------------------------------------------------------------
// Datos
// ---------------------------------------------------------------------------

void App::voiceRefreshLibrary() {
    vl_.voices = voice::listVoices(voiceui::modelsDirectory());
    vl_.voicesListed = true;
    const bool still = std::any_of(vl_.voices.begin(), vl_.voices.end(), [&](const auto& c) { return c.path == vl_.model; });
    if (!still) vl_.model.clear();
}

void App::voiceKeep(const fs::path& out, const voice::Training& from, voice::VoiceRights rights, const fs::path& sample, bool choose) {
    std::error_code ec;
    if (!sample.empty() && fs::exists(sample, ec)) fs::copy_file(sample, voice::sampleFile(out), fs::copy_options::overwrite_existing, ec);
    voice::VoiceCard card = voice::loadCard(out);
    std::string err;
    // Lo que se declaró en «Voces» después de aquello manda: al volver a entrenarla no se repone el permiso antiguo.
    if (!card.rights.complete() || card.rights.date <= rights.date) {
        const std::string document = std::exchange(rights.document, card.rights.document);
        if (rights.note.empty() && rights.owner == card.rights.owner) rights.note = card.rights.note;
        card.rights = std::move(rights);
        if (document.empty()) card.rights.document.clear();
        else if (!voice::attachDocument(card, from.dir / pathFromUtf8(document), err)) toast(err, kRed, 8);
    }
    if (!voice::saveCard(card, err)) toast(err, kRed, 8);
    voiceRefreshLibrary();
    if (choose) voiceSelect(pathToUtf8(out));
    voiceInspect(pathToUtf8(out));
}

void App::voiceSelect(const std::string& model) {
    if (vl_.model == model) return;
    vl_.model = model;
    vl_.params.speaker = 0;
    vl_.lastError.clear();
}

bool App::voiceSaveCard(const voice::VoiceCard& card) {
    std::string err;
    const bool ok = voice::saveCard(card, err);
    if (!ok) toast(err, kRed, 8);
    for (auto& c : vl_.voices)
        if (c.path == card.path) c = card;
    return ok;
}

void App::voiceAddFile(const std::string& path) {
    const fs::path from = pathFromUtf8(path);
    jobs_.submit("Copiando la voz", [this, from](Job& job) -> std::function<void()> {
        fs::path out;
        std::string err;
        const bool ok = voice::addVoice(from, voiceui::modelsDirectory(), out, err);
        job.progress.store(1.0);
        return [this, ok, out, err]() {
            if (!ok) {
                toast(err, kRed, 8);
                return;
            }
            voiceRefreshLibrary();
            voiceSelect(pathToUtf8(out));
            vl_.wantTab = "voces";
            const voice::VoiceCard* c = voiceui::current(*this);
            if (c && !c->rights.complete()) voiceAskRights(c->path);
        };
    });
}

void App::voiceAskRights(const std::string& model, bool thenConvert) {
    auto& f = vl_.rights;
    // Con la ventana ya abierta para otra voz (se han soltado dos a la vez), esta espera: no se pisa lo que se está escribiendo.
    if (!f.path.empty()) {
        if (f.path != model && std::find(vl_.rightsNext.begin(), vl_.rightsNext.end(), model) == vl_.rightsNext.end()) vl_.rightsNext.push_back(model);
        return;
    }
    f = VoiceLab::RightsForm();
    for (const auto& c : vl_.voices) {
        if (c.path != model) continue;
        f.open = true;
        f.path = model;
        f.thenConvert = thenConvert;
        f.basis = c.rights.basis == "own" ? 0 : c.rights.basis == "written_permission" ? 1 : c.rights.basis == "open_license" ? 2 : -1;
        std::snprintf(f.owner, sizeof f.owner, "%s", c.rights.owner.c_str());
        std::snprintf(f.note, sizeof f.note, "%s", c.rights.note.c_str());
        f.confirmed = c.rights.confirmed;
    }
}

namespace voiceui {

fs::path modelsDirectory() { return defaultDocumentsDirectory() / "Modelos de voz"; }

voice::ProcessRunner processRunner() {
    return [](const std::vector<std::string>& args, const std::function<void(const std::string&)>& onLine,
              const std::atomic<bool>* cancel, int& exitCode, int timeoutMs) {
        return platform::runProcessStreaming(args, onLine, cancel, exitCode, timeoutMs);
    };
}

voice::VoiceCard* current(App& app) {
    for (auto& c : app.vl_.voices)
        if (c.path == app.vl_.model) return &c;
    return nullptr;
}

// ---------------------------------------------------------------------------
// Dibujo común
// ---------------------------------------------------------------------------

void title(const char* text) {
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
}

void note(unsigned color, const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, vec(color));
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

bool needs(const voice::PythonFound& py, bool& checked) {
    // Se mira cada poco: al volver de instalarlas, el aviso se va solo.
    static voice::VisualC visual = voice::VisualC::Fine;
    static double next = -1;
    if (ImGui::GetTime() >= next) visual = voice::visualC(), next = ImGui::GetTime() + 2;
    const float tall = 32 * ImGui::GetIO().FontGlobalScale;
    if (visual != voice::VisualC::Fine) {
        note(kYellow, visual == voice::VisualC::Missing ? "A este Windows le faltan las librerías de Visual C++, gratis y de Microsoft. Sin ellas el motor no arranca: instálalas antes de seguir."
                                                        : "Las librerías de Visual C++ de este Windows son antiguas. Lo mejor es actualizarlas antes: son gratis, de Microsoft.");
        if (ImGui::Button("Bajarlas de Microsoft", ImVec2(0, tall))) platform::openUrl(voice::kVisualCUrl);
        ImGui::Spacing();
    }
    if (!py.usable()) {
        status(false, kYellow, py.error);
        ImGui::TextWrapped("Instala Python 3.13 y vuelve a comprobar.");
        if (ImGui::Button("Abrir python.org", ImVec2(0, tall))) platform::openUrl("https://www.python.org/downloads/");
        ImGui::SameLine();
        if (ImGui::Button("Volver a comprobar", ImVec2(0, tall))) checked = false;
        return false;
    }
    return visual != voice::VisualC::Missing;
}

void status(bool good, unsigned badColor, const std::string& text) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetTextLineHeight(), base = ImGui::GetCurrentWindow()->DC.CurrLineTextBaseOffset;  // al lado de un botón, a su altura
    drawIcon(ImGui::GetWindowDrawList(), good ? Icon::Check : Icon::Warning, ImVec2(p.x + h * 0.5f, p.y + base + h * 0.5f), h * 0.85f,
             col(good ? kGreen : badColor));
    ImGui::SetCursorScreenPos(ImVec2(p.x + h * 1.4f, p.y));
    ImGui::PushTextWrapPos(0);
    ImGui::TextColored(vec(good ? kText : badColor), "%s", text.c_str());
    ImGui::PopTextWrapPos();
}

void progress(const std::string& label, double fraction, const std::string& line) {
    const float s = ImGui::GetFontSize() / 15.0f, w = ImGui::GetContentRegionAvail().x, h = 8 * s;
    char pct[16];
    std::snprintf(pct, sizeof pct, "%d %%", int(std::lround(100 * std::clamp(fraction, 0.0, 1.0))));
    const ImVec2 top = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddText(ImVec2(top.x + w - ImGui::CalcTextSize(pct).x, top.y), col(kText2), pct);
    ImGui::TextUnformatted(fitText(label.c_str(), w - 60 * s).c_str());
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, col(kText, 0.08f), h * 0.5f);
    const float x = a.x + std::max(h, w * float(std::clamp(fraction, 0.0, 1.0)));
    fx::additive(dl);
    fx::glow(dl, a, ImVec2(x, b.y), 8 * s, col(kViolet, 0.35f), h * 0.5f);
    fx::normal(dl);
    fx::gradientV(dl, a, ImVec2(x, b.y), kVioletHi, kViolet, h * 0.5f);
    ImGui::Dummy(ImVec2(w, h + 2 * s));
    if (!line.empty()) ImGui::TextDisabled("%s", fitText(line.c_str(), w).c_str());
}

static unsigned hashOf(const std::string& s) {
    unsigned h = 2166136261u;
    for (unsigned char c : s) h = (h ^ c) * 16777619u;
    return h ^ (h >> 15);
}

unsigned voiceColor(const std::string& name) {
    const unsigned k[] = {kViolet, kCyan, kPink, kBlue, kGreen, kYellow};
    return k[hashOf(name) % 6];
}

void emblem(ImDrawList* dl, ImVec2 c, float r, const std::string& name, float level, bool dim) {
    const unsigned color = voiceColor(name);
    const float al = dim ? 0.45f : 1.0f, t = float(ImGui::GetTime());
    unsigned h = hashOf(name);
    const int bars = 32;
    for (int i = 0; i < bars; ++i) {
        h = h * 1664525u + 1013904223u;
        const float base = 0.25f + 0.75f * float((h >> 20) & 255) / 255.0f;
        // Al sonar, las barras siguen el nivel real de la preescucha.
        const float k = base * (level > 0 ? 0.35f + 1.1f * level * (0.75f + 0.25f * std::sin(t * 9 + float(i) * 1.7f)) : 0.6f);
        const float a = 6.2831853f * float(i) / float(bars), r0 = r * 0.74f, r1 = r0 + r * 0.30f * std::min(1.0f, k);
        dl->AddLine(ImVec2(c.x + r0 * std::cos(a), c.y + r0 * std::sin(a)), ImVec2(c.x + r1 * std::cos(a), c.y + r1 * std::sin(a)),
                    col(color, (0.45f + 0.5f * base) * al), std::max(1.2f, r * 0.07f));
    }
    dl->AddCircleFilled(c, r * 0.64f, col(mix(kPanel, color, 0.30f), al));
    dl->AddCircle(c, r * 0.64f, col(color, 0.7f * al), 0, std::max(1.0f, r * 0.035f));
    // Primera letra (completa aunque lleve tilde).
    std::string letter;
    for (size_t i = 0; i < name.size() && letter.empty(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(name[i]);
        if (ch == ' ') continue;
        letter = name.substr(i, ch < 0x80 ? 1 : ch < 0xE0 ? 2 : ch < 0xF0 ? 3 : 4);
    }
    if (letter.size() == 1) letter[0] = char(std::toupper(static_cast<unsigned char>(letter[0])));
    ImFont* f = fonts().semibold ? fonts().semibold : ImGui::GetFont();
    const float size = r * 0.72f;
    const ImVec2 ts = f->CalcTextSizeA(size, FLT_MAX, 0, letter.c_str());
    dl->AddText(f, size, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), col(kText, al), letter.c_str());
}

// "Grave · 85-170 Hz"
static std::string rangeText(const voice::VoiceCard& c) {
    const voice::VoiceRange r = c.range();
    std::string reg = voice::registerOf(r);
    if (reg.empty()) return {};
    reg[0] = char(std::toupper(static_cast<unsigned char>(reg[0])));
    if (!c.rangeFromModel()) return reg;
    char b[64];
    std::snprintf(b, sizeof b, "%s  %d-%d Hz", reg.c_str(), int(std::lround(r.low)), int(std::lround(r.high)));
    return b;
}

static float playingLevel(App& app, const std::string& file) {
    if (file.empty() || app.previewPath_ != file || !app.engine_.previewActive()) return 0;
    if (app.reducedMotion()) return 0.4f;
    return std::clamp(app.engine_.spectrum().energy(100.0f, 6000.0f), 0.12f, 1.0f);
}

static void playButton(App& app, const std::string& file, float size) {
    const bool on = app.previewPath_ == file && app.engine_.previewActive();
    if (iconButton("oir", on ? Icon::Stop : Icon::Play, size, on, file.empty(),
                   file.empty() ? "Esta voz todavía no tiene muestra. Se guarda sola al entrenarla." : on ? "Parar" : "Oír la muestra")) {
        if (on)
            app.stopPreview();
        else
            app.previewFile(file);
    }
}

static void voiceCard(App& app, const voice::VoiceCard& c, ImVec2 size) {
    auto& vl = app.vl_;
    const float s = app.uiScale(), r = 13 * s;
    ImGui::PushID(c.path.c_str());
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + size.x, a.y + size.y);
    const bool selected = vl.model == c.path, bad = !c.error().empty(), ready = c.rights.complete() && !bad;
    ImGui::SetNextItemAllowOverlap();
    if (ImGui::InvisibleButton("##tarjeta", size)) {
        app.voiceSelect(c.path);
        if (!c.rights.complete()) app.voiceAskRights(c.path);
    }
    const float hv = fx::hoverOf(ImGui::GetItemID());
    if (ImGui::BeginPopupContextItem("##menu")) {
        app.voiceSelect(c.path);
        if (ImGui::MenuItem("De quién es y permiso...")) app.voiceAskRights(c.path);
        if (!c.rights.document.empty() && ImGui::MenuItem("Ver dónde está el permiso"))
            platform::revealInFileManager(pathToUtf8(pathFromUtf8(c.path).parent_path()));
        if (ImGui::MenuItem("Abrir la carpeta")) platform::revealInFileManager(pathToUtf8(pathFromUtf8(c.path).parent_path()));
        ImGui::Separator();
        if (ImGui::MenuItem("Quitar de la biblioteca...")) vl.forget = c.path;
        ImGui::EndPopup();
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const unsigned color = voiceColor(c.name);
    fx::gradientV(dl, a, b, mix(kPanelHi, color, selected ? 0.22f : 0.08f + 0.06f * hv), mix(kPanel, color, selected ? 0.08f : 0.02f), r);
    if (selected)
        fx::rgbBorder(dl, a, b, r, 1.7f * s, 5 * s, 9 * s, 1.0f);
    else
        dl->AddRect(a, b, col(mix(kBorder, color, 0.35f * hv)), r);
    const float er = 30 * s;
    emblem(dl, ImVec2(a.x + 14 * s + er, a.y + 14 * s + er), er, c.name, playingLevel(app, c.sample), !ready);
    const float x = a.x + 28 * s + 2 * er, w = b.x - x - 12 * s;
    ImGui::PushFont(fonts().semibold);
    dl->AddText(ImVec2(x, a.y + 14 * s), col(kText), fitText(c.name.c_str(), w).c_str());
    ImGui::PopFont();
    const std::string who = bad ? "No se puede usar" : voice::rightsLabel(c.rights);
    const float ly = a.y + 14 * s + ImGui::GetTextLineHeight() + 5 * s, lh = ImGui::GetTextLineHeight();
    drawIcon(dl, ready ? Icon::Check : Icon::Warning, ImVec2(x + 6 * s, ly + lh * 0.5f), 12 * s, col(ready ? kGreen : kYellow));
    dl->AddText(ImVec2(x + 17 * s, ly), col(ready ? kText2 : kYellow), fitText(who.c_str(), w - 17 * s).c_str());
    std::string facts = rangeText(c);
    if (c.info.is_object() && !bad) {
        const int sr = c.info.value("sample_rate", 0);
        if (sr > 0) facts += (facts.empty() ? "" : "   ") + std::to_string(sr / 1000) + " kHz";
    } else if (vl.inspecting.count(c.path)) {
        facts = "Leyendo...";
    }
    dl->AddText(ImVec2(x, ly + lh + 5 * s), col(kTextOff), fitText(facts.c_str(), w).c_str());
    if (!bad && c.hasManner()) dl->AddText(ImVec2(x, ly + 2 * (lh + 5 * s)), col(kText2), fitText(c.hasFlow() ? "A su manera y con su ritmo" : "A su manera", w).c_str());
    // Botones, abajo.
    const float bh = 28 * s;
    ImGui::SetCursorScreenPos(ImVec2(a.x + 12 * s, b.y - bh - 11 * s));
    playButton(app, c.sample, bh);
    ImGui::SameLine(0, 6 * s);
    if (bad) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(vec(kRed), "%s", fitText(c.error().c_str(), size.x - 64 * s).c_str());
        ImGui::SetItemTooltip("%s", c.error().c_str());
    } else if (!c.rights.complete()) {
        if (ImGui::Button("Decir de quién es", ImVec2(size.x - bh - 30 * s, bh))) {
            app.voiceSelect(c.path);
            app.voiceAskRights(c.path);
        }
    } else {
        const float half = (size.x - bh - 36 * s) * 0.5f;
        const std::string path = c.path;   // elegirla o abrir la canción puede rehacer la lista
        if (primaryButton("Que cante", ImVec2(half, bh))) app.singWith(path);
        ImGui::SetItemTooltip("Una canción entera desde la letra, cantada por esta voz");
        ImGui::SameLine(0, 6 * s);
        if (ImGui::Button("Convertir", ImVec2(half, bh))) app.voiceSelect(path), vl.wantTab = "convertir";
        ImGui::SetItemTooltip("Cambiar la voz de una toma: cantas tú y suena con esta voz");
    }
    ImGui::SetCursorScreenPos(a);
    ImGui::Dummy(size);
    ImGui::PopID();
}

// Tarjeta de borde discontinuo para añadir algo.
static bool addCard(const char* id, Icon icon, const char* name, const char* text, ImVec2 size, float s) {
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + size.x, a.y + size.y);
    const bool hit = ImGui::InvisibleButton(id, size);
    const float hv = fx::hoverOf(ImGui::GetItemID());
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, col(kViolet, 0.04f + 0.07f * hv), 13 * s);
    dl->AddRect(a, b, col(mix(kBorderHi, kViolet, 0.4f + 0.6f * hv), 0.8f), 13 * s);
    const ImVec2 c((a.x + b.x) * 0.5f, a.y + size.y * 0.32f);
    if (hv > 0) {
        fx::additive(dl);
        fx::glowDot(dl, c, 26 * s, col(kViolet, 0.5f * hv));
        fx::normal(dl);
    }
    drawIcon(dl, icon, c, (24 + 2 * hv) * s, col(mix(kText2, kVioletHi, hv)));
    ImGui::PushFont(fonts().semibold);
    ImVec2 ts = ImGui::CalcTextSize(name);
    dl->AddText(ImVec2(c.x - ts.x * 0.5f, a.y + size.y * 0.55f), col(kText), name);
    ImGui::PopFont();
    const std::string t = fitText(text, size.x - 16 * s);
    ts = ImGui::CalcTextSize(t.c_str());
    dl->AddText(ImVec2(c.x - ts.x * 0.5f, a.y + size.y * 0.55f + 21 * s), col(kText2), t.c_str());
    return hit;
}

void libraryTab(App& app) {
    auto& vl = app.vl_;
    const float s = app.uiScale();
    if (!vl.voicesListed) app.voiceRefreshLibrary();
    // Los modelos sin leer se leen de uno en uno: cada lectura abre el motor.
    if (vl.install.installed && !vl.install.outdated && vl.inspecting.empty() && !vl.converting && !vl.trying && app.vt_.busy.empty() && !app.voiceTrainingNow())
        for (const auto& c : vl.voices)
            if (c.info.is_null()) {
                app.voiceInspect(c.path);
                break;
            }
    const float gap = 10 * s, avail = ImGui::GetContentRegionAvail().x;
    const int cols = std::max(1, int((avail + gap) / (262 * s + gap)));
    const ImVec2 size((avail - gap * float(cols - 1)) / float(cols), 146 * s);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
    int i = 0;
    auto place = [&]() {
        if (i++ % cols) ImGui::SameLine();
    };
    for (const auto& c : vl.voices) {
        place();
        voiceCard(app, c, size);
    }
    place();
    if (addCard("##entrenar", Icon::Mic, "Entrenar una voz", "Desde vídeos, archivos o tu proyecto", size, s)) vl.wantTab = "entrenar";
    place();
    if (addCard("##traer", Icon::Folder, "Traer un modelo", ".surgevoice o .pth de RVC", size, s)) {
        auto r = platform::openAnyFile("Elige un modelo de voz", "Modelos de voz", {"surgevoice", "pth"});
        if (r.accepted && !r.paths.empty()) app.voiceAddFile(r.paths.front());
        if (!r.available) app.toast("Arrastra el archivo a la ventana de SURGE o cópialo en la carpeta de voces", kYellow, 7);
    }
    ImGui::PopStyleVar();
    ImGui::Spacing();
    if (ui::smallButton("Abrir la carpeta de voces")) {
        std::error_code ec;
        fs::create_directories(modelsDirectory(), ec);
        platform::revealInFileManager(pathToUtf8(modelsDirectory()));
    }
    ImGui::SameLine();
    if (ui::smallButton("Actualizar")) app.voiceRefreshLibrary();

    if (!vl.forget.empty()) ImGui::OpenPopup("Quitar la voz");
    ImGui::SetNextWindowSize(ImVec2(app.dialogWidth(460), 0));
    if (ImGui::BeginPopupModal("Quitar la voz", nullptr, ImGuiWindowFlags_NoSavedSettings)) {
        const fs::path model = pathFromUtf8(vl.forget);
        ImGui::TextWrapped("\"%s\" saldrá de la biblioteca. El archivo no se borra: se mueve a la carpeta \"Quitadas\", dentro de tu "
                           "carpeta de voces, por si lo quieres recuperar.", pathToUtf8(model.stem()).c_str());
        ImGui::Spacing();
        if (ImGui::Button("Quitar", ImVec2(120 * s, 0))) {
            const fs::path to = model.parent_path() / "Quitadas";
            std::error_code ec;
            fs::create_directories(to, ec);
            const std::string base = pathToUtf8(model.filename());
            std::vector<fs::path> files;
            for (auto& e : fs::directory_iterator(model.parent_path(), ec))
                if (pathToUtf8(e.path().filename()).rfind(base, 0) == 0) files.push_back(e.path());
            for (auto& f : files) fs::rename(f, uniquePath(to / f.filename()), ec);
            if (ec) app.toast("No se pudo mover: " + ec.message(), kRed, 8);
            vl.forget.clear();
            app.voiceRefreshLibrary();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancelar", ImVec2(120 * s, 0))) {
            vl.forget.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void voicePicker(App& app) {
    auto& vl = app.vl_;
    const float s = app.uiScale(), h = 58 * s, w = ImGui::GetContentRegionAvail().x;
    if (!vl.voicesListed) app.voiceRefreshLibrary();
    const voice::VoiceCard* c = current(app);
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    const bool hit = ImGui::InvisibleButton("##voz", ImVec2(w, h));
    const float hv = fx::hoverOf(ImGui::GetItemID());
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const unsigned color = c ? voiceColor(c->name) : kViolet;
    fx::gradientV(dl, a, b, mix(kPanelHi, color, 0.12f + 0.06f * hv), mix(kPanel, color, 0.04f), 12 * s);
    dl->AddRect(a, b, col(mix(kBorder, color, 0.35f + 0.4f * hv)), 12 * s);
    const float cy = a.y + h * 0.5f;
    const char* const none = vl.voices.empty() ? "Todavía no tienes voces" : "Elige una voz";
    const char* change = c ? "Cambiar" : vl.voices.empty() ? "Ver opciones" : "Elegir";
    if (!c && ImGui::CalcTextSize(none).x + ImGui::CalcTextSize(change).x > w - 130 * s) change = "";  // basta la flecha
    const ImVec2 ts = ImGui::CalcTextSize(change);
    if (c) {
        const float room = w - ts.x - 112 * s;
        emblem(dl, ImVec2(a.x + 34 * s, cy), 23 * s, c->name, 0, !c->rights.complete());
        ImGui::PushFont(fonts().semibold);
        dl->AddText(ImVec2(a.x + 70 * s, a.y + 11 * s), col(kText), fitText(c->name.c_str(), room).c_str());
        ImGui::PopFont();
        const std::string whose = voice::rightsLabel(c->rights), range = rangeText(*c);
        std::string sub = range.empty() ? whose : whose + "   " + range;
        if (ImGui::CalcTextSize(sub.c_str()).x > room && !range.empty()) sub = whose + "   " + range.substr(0, range.find("  "));  // sin las cifras
        dl->AddText(ImVec2(a.x + 70 * s, a.y + 32 * s), col(c->rights.complete() ? kText2 : kYellow), fitText(sub.c_str(), room).c_str());
    } else {
        drawIcon(dl, Icon::Mic, ImVec2(a.x + 34 * s, cy), 24 * s, col(kVioletHi));
        ImGui::PushFont(fonts().semibold);
        dl->AddText(ImVec2(a.x + 70 * s, cy - ImGui::GetTextLineHeight() * 0.5f), col(kText), none);
        ImGui::PopFont();
    }
    dl->AddText(ImVec2(b.x - ts.x - 30 * s, cy - ts.y * 0.5f), col(mix(kText2, kText, hv)), change);
    drawIcon(dl, Icon::Forward, ImVec2(b.x - 16 * s, cy), 11 * s, col(kText2));
    if (hit) {
        if (vl.voices.empty())
            app.openVoiceLab("voces");
        else
            ImGui::OpenPopup("##voces");
    }
    ImGui::SetNextWindowPos(ImVec2(a.x, b.y + 4 * s));
    ImGui::SetNextWindowSizeConstraints(ImVec2(w, 0), ImVec2(w, 320 * s));
    if (ImGui::BeginPopup("##voces")) {
        for (const auto& v : vl.voices) {
            ImGui::PushID(v.path.c_str());
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float rh = 40 * s;
            if (ImGui::Selectable("##v", v.path == vl.model, 0, ImVec2(0, rh))) {
                const std::string path = v.path;
                app.voiceSelect(path);
                if (!v.rights.complete()) app.voiceAskRights(path);
            }
            ImDrawList* pl = ImGui::GetWindowDrawList();
            emblem(pl, ImVec2(p.x + 20 * s, p.y + rh * 0.5f), 16 * s, v.name, 0, !v.rights.complete());
            pl->AddText(ImVec2(p.x + 46 * s, p.y + 4 * s), col(kText), v.name.c_str());
            pl->AddText(ImVec2(p.x + 46 * s, p.y + 21 * s), col(v.rights.complete() ? kText2 : kYellow), voice::rightsLabel(v.rights).c_str());
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }
}

// ---------------------------------------------------------------------------
// Permiso
// ---------------------------------------------------------------------------

void rightsWindow(App& app) {
    auto& vl = app.vl_;
    auto& f = vl.rights;
    const float s = app.uiScale();
    if (!f.open && !f.path.empty() && !ImGui::IsPopupOpen("De quién es esta voz")) f = App::VoiceLab::RightsForm();   // se ha cerrado por otro lado
    while (f.path.empty() && !vl.rightsNext.empty()) {
        const std::string next = vl.rightsNext.front();
        vl.rightsNext.erase(vl.rightsNext.begin());
        if (std::any_of(vl.voices.begin(), vl.voices.end(), [&](const auto& v) { return v.path == next && !v.rights.complete(); })) app.voiceAskRights(next);
    }
    if (f.open) {
        ImGui::OpenPopup("De quién es esta voz");
        f.open = false;
    }
    ImGui::SetNextWindowSize(ImVec2(app.dialogWidth(600), 0));  // el alto, siempre el justo: un aviso nuevo no se queda debajo
    if (!ImGui::BeginPopupModal("De quién es esta voz", nullptr, ImGuiWindowFlags_NoSavedSettings)) return;
    voice::VoiceCard* c = nullptr;
    for (auto& v : vl.voices)
        if (v.path == f.path) c = &v;
    if (!c) {
        f = App::VoiceLab::RightsForm();
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    title(c->name.c_str());
    ImGui::TextWrapped("Lo que digas aquí se guarda junto a la voz. La voz de otra persona solo se puede usar si te ha dado permiso.");
    ImGui::Spacing();
    const char* names[] = {"Es mi voz", "Tengo su permiso", "Licencia abierta"};
    const char* tips[] = {"La que suena soy yo.", "Por escrito: un mensaje vale.", "La persona la publicó para que se use."};
    const Icon icons[] = {Icon::Mic, Icon::File, Icon::Check};
    const bool narrow = app.narrowScreen();
    const float gap = 8 * s, tw = narrow ? ImGui::GetContentRegionAvail().x : (ImGui::GetContentRegionAvail().x - 2 * gap) / 3;
    for (int i = 0; i < 3; ++i) {
        if (i && !narrow) ImGui::SameLine(0, gap);
        ImGui::PushID(i);
        if (optionTile("##base", icons[i], names[i], tips[i], f.basis == i, ImVec2(tw, (narrow ? 58 : 82) * s)) && f.basis != i) f.basis = i, f.confirmed = false;
        ImGui::PopID();
    }
    ImGui::Spacing();
    if (f.basis == 1 || f.basis == 2) {
        ImGui::TextUnformatted("¿De quién es la voz?");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputTextWithHint("##dueno", "Nombre de la persona", f.owner, sizeof f.owner)) f.confirmed = false;   // lo que se confirma es de esa persona
        ImGui::TextUnformatted(f.basis == 1 ? "¿Para qué te dio permiso? (opcional)" : "Enlace o nombre de la licencia");
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##uso", f.basis == 1 ? "Por ejemplo: coros de mi próximo tema" : "Por ejemplo: CC BY 4.0, dirección de la página",
                                 f.note, sizeof f.note);
    }
    if (f.basis == 1) {
        const std::string doc = !f.document.empty() ? pathToUtf8(pathFromUtf8(f.document).filename()) : f.fresh ? std::string() : c->rights.document;
        ImGui::TextUnformatted("El permiso");
        if (doc.empty() && inputMultiline("##mensaje", &f.message, ImVec2(-1, 92 * s), "Pega aquí el mensaje o el correo entero:\nquién lo manda, cuándo y qué te deja hacer.")) f.error.clear();
        if (ImGui::Button(doc.empty() ? "Adjuntar un archivo..." : "Cambiar el documento...")) {
            auto r = platform::openAnyFile("Permiso por escrito", "Documentos y fotos", {"pdf", "jpg", "jpeg", "png", "heic", "docx", "txt", "eml"});
            if (r.accepted && !r.paths.empty()) f.document = r.paths.front(), f.message.clear();
            if (!r.available) f.error = "No hay ventana de archivos en este sistema: pega el mensaje en el recuadro.";
        }
        ImGui::SameLine();
        if (doc.empty()) {
            if (!c->rights.document.empty()) {
                if (ImGui::Button("Dejar el que había")) f.fresh = false, f.message.clear();
                ImGui::SameLine();
            }
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("O una captura, una foto o un PDF.");
        } else {
            if (ImGui::Button("Cambiar por un mensaje")) f.document.clear(), f.message.clear(), f.fresh = true;
            status(true, kYellow, doc);
        }
    }
    if (f.basis >= 0) ui::checkbox("Confirmo que es cierto", &f.confirmed);
    ImGui::Spacing();
    // Lo que falta se dice antes de pulsar, no después.
    voice::VoiceRights r = c->rights;
    r.basis = f.basis == 0 ? "own" : f.basis == 1 ? "written_permission" : f.basis == 2 ? "open_license" : "";
    r.owner = f.basis == 0 ? "" : f.owner;
    r.note = f.basis == 0 ? "" : f.note;
    r.confirmed = f.confirmed;
    if (f.basis != 1) r.document.clear();
    const bool pasted = f.basis == 1 && f.document.empty() && (f.fresh || c->rights.document.empty());
    if (f.basis == 1 && !f.document.empty()) r.document = f.document;
    if (pasted) r.document = voice::messageEnough(f.message) ? "mensaje" : "";
    const std::string missing = pasted ? voice::permissionHint(r.missing(), f.message) : r.missing();
    ImGui::BeginDisabled(!missing.empty());
    if (primaryButton("Guardar", ImVec2(130 * s, 0))) {
        voice::VoiceCard next = *c;
        std::string err;
        next.rights = r;
        next.rights.date = timestampIso();
        if (pasted ? !voice::attachMessage(next, f.message, err) : f.basis == 1 && !f.document.empty() && !voice::attachDocument(next, pathFromUtf8(f.document), err)) {
            f.error = err;
        } else if (app.voiceSaveCard(next)) {
            const bool go = f.thenConvert;
            f = App::VoiceLab::RightsForm();
            ImGui::CloseCurrentPopup();
            if (go) app.voiceStartConvert();
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Ahora no", ImVec2(110 * s, 32 * s))) {
        f = App::VoiceLab::RightsForm();
        ImGui::CloseCurrentPopup();
    }
    if (!missing.empty()) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", missing.c_str());
    }
    if (!f.error.empty()) note(kRed, f.error);
    ImGui::EndPopup();
}

}  // namespace voiceui
}  // namespace surge
