// Navegador: archivos del disco (solo las carpetas que abre el usuario),
// medios del proyecto y favoritos. Preescucha y arrastrar a la Playlist.
#include <algorithm>
#include <cctype>
#include <cstring>

#include "services/util/sysinfo.h"
#include "ui/app.h"
#include "ui/components/search_box.h"
#include "ui/components/widgets.h"
#include "ui/mobile/phone.h"
#include "ui/platform/file_dialogs.h"
#include "ui/fx/fx.h"
#include "ui/theme/theme.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;

static std::string lowerStr(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

static void filesList(App& app);

static void filesTab(App& app) {
    const float b = ImGui::GetFrameHeight();
    if (platform::kIsWeb) {
        if (ImGui::IsWindowAppearing()) app.browseTo({});
        ImGui::SetNextItemWidth(-1);
        searchBox("##filter", "Buscar entre tus audios...", app.browseFilter_, sizeof app.browseFilter_);
        filesList(app);
        return;
    }
    if (iconButton("up", Icon::Up, b, false, app.browseDir_.empty(), "Carpeta superior")) {
        fs::path p = pathFromUtf8(app.browseDir_);
        if (p.has_parent_path() && p.parent_path() != p) app.browseTo(pathToUtf8(p.parent_path()));
    }
    ImGui::SameLine();
    if (ImGui::Button("Lugares", ImVec2(0, b))) ImGui::OpenPopup("##roots");
    if (ImGui::BeginPopup("##roots")) {
        for (auto& r : suggestedRoots())
            if (ImGui::MenuItem(r.name.c_str())) app.browseTo(r.path);
        if (!app.settings_.libraryFolders.empty()) {
            ImGui::Separator();
            ImGui::TextDisabled("Favoritos");
            for (auto& f : app.settings_.libraryFolders)
                if (ImGui::MenuItem(pathToUtf8(pathFromUtf8(f).filename()).c_str())) app.browseTo(f);
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    bool fav = std::find(app.settings_.libraryFolders.begin(), app.settings_.libraryFolders.end(), app.browseDir_) !=
               app.settings_.libraryFolders.end();
    if (chipButton(fav ? "Favorita" : "+ Favorita", fav, kYellow, ImVec2(phone::touch() ? buttonWidth("+ Favorita") : 0, b), "Añadir o quitar esta carpeta de favoritos")) {
        auto& v = app.settings_.libraryFolders;
        if (fav)
            v.erase(std::remove(v.begin(), v.end(), app.browseDir_), v.end());
        else
            v.push_back(app.browseDir_);
    }
    ImGui::SetNextItemWidth(-1);
    searchBox("##filter", "Buscar en esta carpeta...", app.browseFilter_, sizeof app.browseFilter_);
    ImGui::TextDisabled("%s", fitPath(app.browseDir_, ImGui::GetContentRegionAvail().x).c_str());
    ImGui::SetItemTooltip("%s", app.browseDir_.c_str());
    if (!app.browseError_.empty()) ImGui::TextColored(vec(kRed), "%s", app.browseError_.c_str());
    filesList(app);
}

static void filesList(App& app) {
    const float s = app.uiScale();
    std::string filt = lowerStr(app.browseFilter_);
    ImGui::BeginChild("##files", ImVec2(0, 0), ImGuiChildFlags_None);
    std::string navigateTo;
    // A la pista seleccionada, si desde el cursor esta libre; si no, a una nueva (y no encima de lo que hay).
    const auto put = [&](const std::string& path) {
        app.stopPreview();
        const int64_t at = app.snapPosition(app.engine_.position());
        const Track* t = app.project_.findTrack(app.selectedTrack_);
        const bool free = t && std::none_of(t->clips.begin(), t->clips.end(), [&](const Clip& c) { return c.end() > at; });
        app.importFiles({path}, free ? app.selectedTrack_ : std::string(), at);
    };
    if (phone::touch()) {  // tocar el nombre lo oye; el +, a la cancion
        for (auto& e : app.browseEntries_) {
            if (!filt.empty() && lowerStr(e.name).find(filt) == std::string::npos) continue;
            ImGui::PushID(e.path.c_str());
            const bool two = platform::kIsWeb;  // y debajo, de qué canción es
            const float w = ImGui::GetContentRegionAvail().x, h = (two ? 52 : 44) * s, add = e.isDir ? 0 : 48 * s;
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const bool playing = app.previewPath_ == e.path && app.engine_.previewActive();
            if (ImGui::InvisibleButton("##fila", ImVec2(w - add, h))) {
                if (e.isDir) navigateTo = e.path;
                else playing ? app.stopPreview() : app.previewFile(e.path);
            }
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), col(kText, 0.03f + 0.08f * fx::pressOf(ImGui::GetItemID())), 9 * s);
            drawIcon(dl, e.isDir ? Icon::Folder : playing ? Icon::Pause : Icon::Play, ImVec2(p.x + 20 * s, p.y + h * 0.5f), 15 * s, col(e.isDir ? kYellow : kCyan));
            const float ty = p.y + (h - ImGui::GetTextLineHeight() * (two ? 2 : 1)) * 0.5f;
            dl->AddText(ImVec2(p.x + 42 * s, ty), col(kText), fitText(e.name.c_str(), w - add - 50 * s).c_str());
            if (two) dl->AddText(ImVec2(p.x + 42 * s, ty + ImGui::GetTextLineHeight()), col(kText2), fitText((e.from.empty() ? formatBytes(e.size) : "«" + e.from + "»  ·  " + formatBytes(e.size)).c_str(), w - add - 50 * s).c_str());
            if (!e.isDir && phone::barButton("##poner", Icon::Plus, nullptr, ImVec2(p.x + w - add, p.y), ImVec2(add, h), false, false, kGreen)) put(e.path);
            ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h + 4 * s));
            ImGui::PopID();
        }
        ImGui::Dummy(ImVec2(0, 0));
    } else
    for (auto& e : app.browseEntries_) {
        if (!filt.empty() && lowerStr(e.name).find(filt) == std::string::npos) continue;
        ImGui::PushID(e.path.c_str());
        ImVec2 p = ImGui::GetCursorScreenPos();
        const float h = ImGui::GetTextLineHeight();
        drawIcon(ImGui::GetWindowDrawList(), e.isDir ? Icon::Folder : Icon::Wave, ImVec2(p.x + h * 0.5f, p.y + h * 0.5f),
                 h * 0.9f, col(e.isDir ? kYellow : kCyan, 0.85f));
        ImGui::SetCursorScreenPos(ImVec2(p.x + h * 1.4f, p.y));
        bool previewing = app.previewPath_ == e.path && app.engine_.previewActive();
        if (ImGui::Selectable(e.name.c_str(), previewing, ImGuiSelectableFlags_AllowDoubleClick)) {
            if (e.isDir) {
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) || true) navigateTo = e.path;
            } else if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                put(e.path);
            } else {
                if (previewing)
                    app.stopPreview();
                else
                    app.previewFile(e.path);
            }
        }
        if (!e.isDir) {
            if (ImGui::BeginDragDropSource()) {
                ImGui::SetDragDropPayload("SURGE_FILE", e.path.data(), e.path.size());
                ImGui::Text("Soltar en la Playlist: %s", e.name.c_str());
                ImGui::EndDragDropSource();
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
                auto it = app.probeCache_.find(e.path);
                if (it == app.probeCache_.end()) it = app.probeCache_.emplace(e.path, probeMedia(pathFromUtf8(e.path))).first;
                const MediaInfo& mi = it->second;
                ImGui::BeginTooltip();
                ImGui::TextUnformatted(e.name.c_str());
                if (mi.ok) {
                    ImGui::TextDisabled("%s  |  %s  |  %d Hz  |  %s", mi.format.c_str(), formatTime(mi.durationSeconds()).c_str(),
                                        mi.sampleRate, mi.channels == 1 ? "mono" : (mi.channels == 2 ? "estereo" : "multicanal"));
                } else {
                    ImGui::TextColored(vec(kRed), "%s", mi.error.c_str());
                }
                ImGui::TextDisabled("Clic: preescuchar  |  Doble clic: importar  |  Arrastrar: colocar");
                ImGui::EndTooltip();
            }
        }
        ImGui::PopID();
    }
    if (app.browseEntries_.empty() && app.browseError_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, vec(kText2));
        ImGui::TextWrapped("%s", platform::kIsWeb ? "Todavía no hay ninguno. Aquí salen tus grabaciones y lo que importes." : "No hay audio compatible (WAV, FLAC, MP3) en esta carpeta.");
        ImGui::PopStyleColor();
    }
    ImGui::EndChild();
    if (!navigateTo.empty()) app.browseTo(navigateTo);
    (void)s;
}

static void projectTab(App& app) {
    if (app.pool_.items().empty()) {
        ImGui::TextDisabled("El proyecto aún no tiene audio.");
        return;
    }
    if (phone::touch()) {  // el + lo pone otra vez en la cancion, donde esta el cursor
        const float s = app.uiScale();
        std::string add;
        for (auto& [id, m] : app.pool_.items()) {
            ImGui::PushID(id.c_str());
            const std::string about = m->missing ? "No se encuentra" : m->buffer ? formatTime(m->buffer->durationSeconds()) + "  ·  " + m->info.format : "Cargando...";
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x, h = 48 * s;
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), col(kText, 0.03f), 9 * s);
            dl->AddText(ImVec2(p.x + 12 * s, p.y + 6 * s), col(m->missing ? kRed : kText), fitText(m->name.c_str(), w - 66 * s).c_str());
            dl->AddText(ImVec2(p.x + 12 * s, p.y + 25 * s), col(kText2), about.c_str());
            if (phone::barButton("##poner", Icon::Plus, nullptr, ImVec2(p.x + w - 48 * s, p.y), ImVec2(48 * s, h), false, m->missing || !m->buffer, kGreen)) add = m->path;
            ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h + 4 * s));
            ImGui::PopID();
        }
        ImGui::Dummy(ImVec2(0, 0));
        if (!add.empty()) app.importFiles({add}, "", app.snapPosition(app.engine_.position()));
        return;
    }
    if (ImGui::BeginTable("##media", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Archivo", ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn("Duración", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn("Formato", ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::TableHeadersRow();
        for (auto& [id, m] : app.pool_.items()) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(id.c_str());
            if (m->missing)
                ImGui::TextColored(vec(kRed), "%s", m->name.c_str());
            else
                ImGui::TextUnformatted(m->name.c_str());
            ImGui::SetItemTooltip("%s%s", m->path.c_str(), m->missing ? "\nNO ENCONTRADO" : "");
            if (!m->missing && m->buffer && ImGui::BeginDragDropSource()) {
                ImGui::SetDragDropPayload("SURGE_FILE", m->path.data(), m->path.size());
                ImGui::Text("%s", m->name.c_str());
                ImGui::EndDragDropSource();
            }
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", m->buffer ? formatTime(m->buffer->durationSeconds()).c_str() : "-");
            ImGui::TableNextColumn();
            if (m->info.ok)
                ImGui::TextDisabled("%s %d Hz %s", m->info.format.c_str(), m->info.sampleRate, m->info.channels == 1 ? "mono" : "est.");
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
}

void drawBrowser(App& app) {
    if (!beginPanel("Navegador###browser", &app.showBrowser_, Icon::Folder)) {
        ImGui::End();
        return;
    }
    if (ImGui::BeginTabBar("##btabs")) {
        if (ImGui::BeginTabItem("Archivos")) {
            filesTab(app);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Proyecto")) {
            projectTab(app);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Recientes")) {
            std::string open;
            const TallRows tall;
            for (auto& r : app.settings_.recentProjects) {
                if (ImGui::Selectable(pathToUtf8(pathFromUtf8(r).stem()).c_str())) open = r;
                ImGui::SetItemTooltip("%s", r.c_str());
            }
            if (!open.empty()) app.switchProject(open);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

}  // namespace surge
