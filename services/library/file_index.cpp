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
        if (!p.empty() && fs::is_directory(p, ec)) r.push_back({label, pathToUtf8(p), true, 0});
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
