// Letras (fase 8): editor, sincronizacion con el cursor y apuntador grande para grabar.
//
// La letra vive en el proyecto (Project::lyrics) y cada cambio tiene deshacer. Formato de
// intercambio: .lrc (con tiempos) o .txt (solo texto).

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

#include "services/lyrics/lyrics.h"
#include "services/projects/project_io.h"
#include "services/settings/settings.h"
#include "services/song/song.h"
#include "services/util/paths.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/mobile/phone.h"
#include "ui/platform/file_dialogs.h"
#include "ui/song/song_ui.h"
#include "ui/theme/theme.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;

namespace {

int resizeCallback(ImGuiInputTextCallbackData* d) {
    if (d->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* s = static_cast<std::string*>(d->UserData);
        s->resize(size_t(d->BufTextLen));
        d->Buf = s->data();
    }
    return 0;
}

bool inputMultiline(const char* id, std::string& s, ImVec2 size) {
    if (s.capacity() < 64) s.reserve(64);
    return ImGui::InputTextMultiline(id, s.data(), s.capacity() + 1, size, ImGuiInputTextFlags_CallbackResize,
                                     resizeCallback, &s);
}

// Lo escrito pasa a la cancion.
void putLyrics(App& app) {
    auto& L = app.lyr_;
    L.put = L.buf;
    auto lines = lyrics::parse(L.buf, app.project_.sampleRate);
    if (lines == app.project_.lyrics) return;
    app.beginEdit("Editar letra");
    app.project_.lyrics = std::move(lines);
    app.endEdit();
}

std::string lyricsName(const App& app) {
    std::string n = app.project_.name.empty() ? "letra" : app.project_.name;
    return sanitizeFileName(n);
}

}  // namespace

void App::lyricsImportFile(const std::string& pathUtf8, bool here) {
    here = here || ImGui::GetTime() - std::exchange(lyr_.pickedAt, -1000) < 300;
    if (!here && songui::takeLyricsFile(*this, pathUtf8)) return;  // la ventana de canciones está abierta: es para ella
    std::ifstream f(pathFromUtf8(pathUtf8), std::ios::binary);
    if (!f) {
        toast("No se pudo abrir " + pathUtf8, kRed, 6);
        return;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    const std::string text = song::decodeLyricsFile(ss.str());  // tambien las del Bloc de notas antiguo
    if (text.size() > 2 * 1024 * 1024) {
        toast("El archivo de letra es demasiado grande", kRed, 6);
        return;
    }
    auto lines = lyrics::parse(text, project_.sampleRate);
    if (lines.empty()) {
        toast("El archivo no tiene texto", kYellow, 6);
        return;
    }
    const auto before = project_.lyrics;
    beginEdit("Importar letra");
    project_.lyrics = std::move(lines);
    endEdit();
    lyr_.markIdx = 0;
    showLyrics_ = true;
    int timed = 0;
    for (auto& l : project_.lyrics) timed += l.time >= 0;
    const std::string what = std::to_string(project_.lyrics.size()) + " líneas" + (timed ? ", " + std::to_string(timed) + " con tiempo" : " (sin tiempos: sincronízala)");
    if (before.empty() || before == project_.lyrics) return toast("Letra importada: " + what, kCyan, 6);
    offer("La letra es ahora la de «" + pathToUtf8(pathFromUtf8(pathUtf8).filename()) + "»: " + what + ".", {{"Volver a la que tenía", [this, before, no = songNo_] {
        if (no != songNo_) return;
        beginEdit("Volver a la letra de antes");
        project_.lyrics = before;
        endEdit();
    }}}, kYellow, 25);
}

void App::lyricsImport() {
    if (platform::kIsWeb) {
        platform::webPickLyricsFile();  // llega despues por onDropFiles
        lyr_.pickedAt = ImGui::GetTime();
        return;
    }
    auto r = platform::openLyricsFile();
    if (!r.available) {
        pathPromptTitle_ = "Importar letra: escribe la ruta completa del archivo .lrc o .txt";
        pathPromptCallback_ = [this](const std::string& p) { lyricsImportFile(p, true); };
        showPathPrompt_ = true;
        return;
    }
    if (r.accepted && !r.paths.empty()) lyricsImportFile(r.paths.front(), true);
}

void App::lyricsExport(bool lrc) {
    const std::string text = lrc ? lyrics::toLrc(project_.lyrics, project_.sampleRate, project_.name)
                                 : lyrics::toText(project_.lyrics);
    const std::string name = lyricsName(*this) + (lrc ? ".lrc" : ".txt");
    fs::path file;
    if (platform::kIsWeb) {
        file = fs::path("/tmp") / pathFromUtf8(name);
    } else {
        auto r = platform::saveFile(lrc ? "Exportar letra (.lrc)" : "Exportar letra (.txt)", name,
                                    lrc ? "Letra con tiempos" : "Texto", lrc ? "lrc" : "txt");
        if (r.available) {
            if (!r.accepted || r.paths.empty()) return;
            file = pathFromUtf8(r.paths.front());
        } else {
            // Sin dialogo: junto al proyecto (o en Documentos).
            fs::path dir = projectDir().empty() ? (settings_.projectsDir.empty() ? defaultDocumentsDirectory()
                                                                                 : pathFromUtf8(settings_.projectsDir))
                                                : pathFromUtf8(projectDir());
            file = dir / pathFromUtf8(name);
        }
    }
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    std::ofstream f(file, std::ios::binary | std::ios::trunc);
    if (!(f << text)) {
        toast("No se pudo escribir la letra", kRed, 6);
        return;
    }
    f.close();
    if (platform::kIsWeb) platform::webDownloadFile(pathToUtf8(file), name);
    else toast("Letra exportada: " + pathToUtf8(file), kGreen, 8);
}

// ---------------------------------------------------------------------------
// Ventana de letras
// ---------------------------------------------------------------------------

void drawLyrics(App& app) {
    auto& L = app.lyr_;
    const float s = app.uiScale();
    if (!ui::beginTool("Letras###lyrics", &app.showLyrics_, ImVec2(520 * s, 520 * s), ui::Icon::File)) {
        ImGui::End();
        return;
    }
    if (!app.hasProject_) {
        ImGui::TextWrapped("Abre o crea un proyecto para escribir la letra de la canción.");
        ImGui::End();
        return;
    }
    Project& P = app.project_;
    const int sr = P.sampleRate;
    const int64_t pos = app.engine_.position();
    const int cur = lyrics::lineAt(P.lyrics, pos);

    const bool typing = phone::on() && phone::state().in.keyboard > 0;  // con el teclado fuera, todo el sitio para la letra
    if (!typing) {
    if (phone::touch()) {
        if (ImGui::Button("Pegar"))
            platform::askClipboard([&app](const std::string& text) {
                if (text.empty()) return app.toast("No hay ninguna letra copiada. Cópiala en la otra app y vuelve.", kYellow, 6);
                auto& now = app.lyr_;
                now.buf += (now.buf.empty() ? "" : "\n") + text;
                putLyrics(app);
                now.bufFrom.clear();
            });
        ImGui::SameLine();
    }
    if (ImGui::Button("Importar .lrc / .txt")) app.lyricsImport();
    ImGui::BeginDisabled(P.lyrics.empty());
    sameLineIfFits(buttonWidth("Exportar .lrc"));
    if (ImGui::Button("Exportar .lrc")) app.lyricsExport(true);
    sameLineIfFits(buttonWidth("Exportar .txt"));
    if (ImGui::Button("Exportar .txt")) app.lyricsExport(false);
    ImGui::EndDisabled();
    const float prompterW = ImGui::CalcTextSize("Apuntador").x + 16 * s;
    sameLineIfFits(prompterW);
    if (chipButton("Apuntador", app.showPrompter_, kCyan, ImVec2(prompterW, ImGui::GetFrameHeight()),
                   "Letra grande que sigue la canción (para grabar)"))
        app.showPrompter_ = !app.showPrompter_;
    }

    if (ImGui::BeginTabBar("##lytabs")) {
        // ---- Escribir ----
        if (ImGui::BeginTabItem("Escribir")) {
            // El texto se rellena desde el proyecto mientras no se esta editando (deshacer,
            // importar...); al salir del cuadro con cambios se guarda en el proyecto.
            const std::string fromProject = lyrics::toLrc(P.lyrics, sr);
            if (!L.editing && L.bufFrom != fromProject) {
                L.buf = fromProject;
                L.bufFrom = fromProject;
                L.put = fromProject;
            }
            ImGui::PushStyleColor(ImGuiCol_Text, vec(kText2));
            ImGui::TextWrapped("Una línea por verso. Si quieres tiempos, van delante: [m:ss.cc]");
            ImGui::PopStyleColor();
            const float h = std::max(120 * s, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing());
            inputMultiline("##lytext", L.buf, ImVec2(-1, h));
            L.editing = ImGui::IsItemActive();
            if (ImGui::IsItemDeactivated()) app.typing({});
            if (L.editing && L.buf != L.put) app.typing([&app] { putLyrics(app); });
            if (ImGui::IsItemDeactivatedAfterEdit() || (!L.editing && L.buf != L.bufFrom)) {
                putLyrics(app);
                L.bufFrom.clear();  // vuelve a leerse (normalizado) del proyecto
            }
            if (P.lyrics.empty()) ImGui::TextDisabled("Escribe o pega aquí la letra.");
            ImGui::EndTabItem();
        }
        // ---- Sincronizar ----
        if (ImGui::BeginTabItem("Sincronizar")) {
            if (P.lyrics.empty()) {
                ImGui::TextWrapped("Primero escribe la letra en la pestaña Escribir (o importa un archivo).");
            } else {
                L.markIdx = std::clamp(L.markIdx, 0, int(P.lyrics.size()));
                ImGui::TextWrapped("%s", phone::touch() ? "Reproduce la canción y toca «Marcar» justo cuando empieza cada verso. Al tocar un tiempo, el cursor va ahí."
                                                        : "Reproduce la canción y pulsa \"Marcar\" (o Intro) justo cuando empieza cada verso. "
                                                          "Clic en un tiempo: el cursor va ahí.");
                const int next = lyrics::nextWithText(P.lyrics, L.markIdx);
                ImGui::BeginDisabled(next < 0);
                char lbl[64];
                std::snprintf(lbl, sizeof lbl, "Marcar verso %d", next + 1);
                bool mark = ImGui::Button(next >= 0 ? lbl : "Todo marcado", ImVec2(phone::on() ? -1 : std::min(200 * s, ImGui::GetContentRegionAvail().x), phone::touch() ? 64 * s : 34 * s));
                ImGui::EndDisabled();
                if (next >= 0 && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
                    !ImGui::GetIO().WantTextInput &&
                    (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)))
                    mark = true;
                if (mark && next >= 0) {
                    app.beginEdit("Sincronizar verso");
                    P.lyrics[size_t(next)].time = pos;
                    app.endEdit();
                    L.markIdx = next + 1;
                }
                if (!phone::on()) sameLineIfFits(buttonWidth("Desde el principio"));
                if (ImGui::Button("Desde el principio")) L.markIdx = 0;
                sameLineIfFits(buttonWidth("Quitar tiempos"));
                if (ImGui::Button("Quitar tiempos")) {
                    app.beginEdit("Quitar tiempos de la letra");
                    for (auto& l : P.lyrics) l.time = -1;
                    app.endEdit();
                    L.markIdx = 0;
                }
                ImGui::Separator();
                ImGui::BeginChild("##lylist", ImVec2(0, 0), false);
                for (int i = 0; i < int(P.lyrics.size()); ++i) {
                    const LyricLine& l = P.lyrics[size_t(i)];
                    ImGui::PushID(i);
                    const bool isCur = i == cur, isNext = i == next;
                    std::string t = l.time >= 0 ? lyrics::formatTime(l.time, sr) : std::string("[--:--.--]");
                    ImGui::PushFont(fonts().mono);
                    if (ui::smallButton(t.c_str()) && l.time >= 0) app.seek(l.time);
                    ImGui::PopFont();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip(l.time >= 0 ? "Ir a este verso" : "Sin tiempo");
                    ImGui::SameLine();
                    if (ui::smallButton(phone::touch() ? "Aquí" : "aqui")) {
                        app.beginEdit("Tiempo de verso");
                        P.lyrics[size_t(i)].time = pos;
                        app.endEdit();
                        L.markIdx = i + 1;
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Pone este verso en la posición del cursor");
                    ImGui::SameLine();
                    const ImU32 c = isCur ? col(kGreen) : isNext ? col(kCyan) : l.time >= 0 ? col(kText) : col(kText2);
                    ImGui::PushStyleColor(ImGuiCol_Text, c);
                    if (phone::on()) {  // entero, en las líneas que haga falta
                        ImGui::AlignTextToFramePadding();
                        ImGui::TextUnformatted(l.text.empty() ? "(pausa)" : l.text.c_str());
                        if (ImGui::IsItemClicked()) L.markIdx = i;
                    } else if (ImGui::Selectable(l.text.empty() ? "(pausa)" : l.text.c_str(), isCur)) {
                        L.markIdx = i;
                    }
                    ImGui::PopStyleColor();
                    if (isCur && app.engine_.isPlaying()) ImGui::SetScrollHereY(0.4f);
                    ImGui::PopID();
                }
                ImGui::EndChild();
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------
// Apuntador
// ---------------------------------------------------------------------------

void drawPrompter(App& app) {
    auto& L = app.lyr_;
    const float s = app.uiScale();
    if (!ui::beginTool("Apuntador###prompter", &app.showPrompter_, ImVec2(760 * s, 300 * s), ui::Icon::File)) {
        ImGui::End();
        return;
    }
    Project& P = app.project_;
    ImGui::SetNextItemWidth(140 * s);
    ui::sliderFloat("Tamaño", &L.promptScale, 1.0f, 3.0f, "%.1fx");
    if (!app.hasProject_ || P.lyrics.empty()) {
        ImGui::TextWrapped(phone::on() ? "Aún no hay letra. Escríbela en «Crear > La letra»." : "No hay letra. Escribela en Ventanas > Letras.");
        ImGui::End();
        return;
    }
    const int64_t pos = app.engine_.position();
    int cur = lyrics::lineAt(P.lyrics, pos);
    bool anyTime = false;
    for (auto& l : P.lyrics) anyTime = anyTime || l.time >= 0;
    if (!anyTime) {
        ImGui::TextDisabled("La letra no tiene tiempos: se muestra entera (sincronízala en Letras > Sincronizar).");
        ImGui::BeginChild("##plain");
        ImGui::PushFont(fonts().title);
        ImGui::SetWindowFontScale(L.promptScale * 0.6f);
        for (auto& l : P.lyrics) ImGui::TextWrapped("%s", l.text.c_str());
        ImGui::PopFont();
        ImGui::EndChild();
        ImGui::End();
        return;
    }
    // Anterior (tenue), actual (grande) y las dos siguientes.
    const int prev = cur > 0 ? cur - 1 : -1;
    ImGui::BeginChild("##prompt", ImVec2(0, 0), false, ImGuiWindowFlags_NoScrollbar);
    const float w = ImGui::GetContentRegionAvail().x;
    auto line = [&](int i, float scale, unsigned color) {
        if (i < 0 || i >= int(P.lyrics.size())) {
            ImGui::Dummy(ImVec2(w, ImGui::GetTextLineHeight() * scale));
            return;
        }
        const std::string& t = P.lyrics[size_t(i)].text;
        ImGui::SetWindowFontScale(scale);
        ImGui::PushStyleColor(ImGuiCol_Text, col(color));
        ImGui::PushTextWrapPos(w);
        ImGui::TextWrapped("%s", t.empty() ? "..." : t.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
    };
    ImGui::PushFont(fonts().title);
    line(prev, L.promptScale * 0.45f, kText2);
    ImGui::Spacing();
    if (cur < 0) {
        ImGui::SetWindowFontScale(L.promptScale * 0.45f);
        ImGui::TextColored(ImColor(col(kText2)), "Empieza en %s", lyrics::formatTime(P.lyrics.front().time, P.sampleRate).c_str());
        line(lyrics::nextWithText(P.lyrics, 0), L.promptScale * 0.8f, kCyan);
    } else {
        line(cur, L.promptScale * 0.8f, kText);
        ImGui::Spacing();
        line(cur + 1, L.promptScale * 0.5f, kCyan);
        line(cur + 2, L.promptScale * 0.45f, kText2);
    }
    ImGui::SetWindowFontScale(1.0f);
    ImGui::PopFont();
    ImGui::EndChild();
    ImGui::End();
}

}  // namespace surge
