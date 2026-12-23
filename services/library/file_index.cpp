#include "services/library/file_index.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

#include "engine/audio/media_decoder.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace surge {

static std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

std::vector<DirEntry> listAudioDirectory(const fs::path& dir, std::string& error) {
    std::vector<DirEntry> out;
    std::error_code ec;
    fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec);
    if (ec) {
        error = "No se puede abrir la carpeta: " + ec.message();
        return out;
    }
    for (; it != fs::directory_iterator(); it.increment(ec)) {
        if (ec) break;
        const fs::path& p = it->path();
        std::string name = pathToUtf8(p.filename());
        if (name.empty() || name[0] == '.' || name[0] == '$') continue;
        std::error_code e2;
        bool isDir = it->is_directory(e2);
        if (!isDir && !isSupportedAudioExtension(p)) continue;
        DirEntry d;
        d.name = name;
        d.path = pathToUtf8(p);
        d.isDir = isDir;
        if (!isDir) d.size = it->file_size(e2);
        out.push_back(std::move(d));
    }
    std::sort(out.begin(), out.end(), [](const DirEntry& a, const DirEntry& b) {
        if (a.isDir != b.isDir) return a.isDir;
        return lower(a.name) < lower(b.name);
    });
    return out;
}

std::vector<DirEntry> findAudio(const fs::path& root, size_t most) {
    struct Found {
        DirEntry entry;
        fs::file_time_type made;
    };
    std::vector<Found> all;
    std::error_code ec;
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        const fs::path& p = it->path();
        const std::string name = pathToUtf8(p.filename());
        std::error_code e;
        if (it->is_directory(e)) {
            if (name.empty() || name[0] == '.' || name == "Edited" || name == "Converted" || name == "Backups") it.disable_recursion_pending();
            continue;
        }
        if (name.empty() || name[0] == '.' || !isSupportedAudioExtension(p)) continue;
        Found f{{name, pathToUtf8(p), false, it->file_size(e), {}}, it->last_write_time(e)};
        for (fs::path up = p.parent_path(); up.has_filename() && up != root; up = up.parent_path())   // la carpeta de la canción es la que tiene dentro «Audio»
            if (up.filename() == "Audio" || up.filename() == "Exports") {
                f.entry.from = pathToUtf8(up.parent_path().filename());
                break;
            }
        all.push_back(std::move(f));
    }
    std::stable_sort(all.begin(), all.end(), [](const Found& a, const Found& b) { return a.made > b.made; });
    if (all.size() > most) all.resize(most);
    std::vector<DirEntry> out;
    for (Found& f : all) out.push_back(std::move(f.entry));
    return out;
}

std::vector<DirEntry> suggestedRoots() {
    std::vector<DirEntry> r;
    std::error_code ec;
#ifdef _WIN32
    const char* up = std::getenv("USERPROFILE");
    fs::path home = up ? pathFromUtf8(up) : fs::path();
#else
    const char* h = std::getenv("HOME");
    fs::path home = h ? fs::path(h) : fs::path("/");
#endif
    auto add = [&](const std::string& label, const fs::path& p) {
        if (!p.empty() && fs::is_directory(p, ec)) r.push_back({label, pathToUtf8(p), true, 0, {}});
    };
    add("Carpeta personal", home);
    add("Música", home / "Music");
    add("Escritorio", home / "Desktop");
    add("Descargas", home / "Downloads");
    add("Documentos", home / "Documents");
#ifdef _WIN32
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i)
        if (mask & (1u << i)) {
            std::string d = std::string(1, char('A' + i)) + ":\\";
            add("Unidad " + d, fs::path(d));
        }
#else
    add("Raíz /", fs::path("/"));
#endif
    return r;
}

}  // namespace surge
