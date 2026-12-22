#include "services/projects/project_zip.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>

#include "json.hpp"
#include "services/export/wav_writer.h"
#include "services/projects/project_io.h"
#include "services/util/sysinfo.h"
#include "services/util/zip_writer.h"

namespace surge {

using nlohmann::json;

// En Windows, «Kick.wav», «kick.wav» o «ÑU.wav» y «ñu.wav» son el mismo archivo.
static std::string lowName(std::string s) {
    for (size_t i = 0; i < s.size(); ++i) {
        const auto c = static_cast<unsigned char>(s[i]);
        const bool latin = i > 0 && static_cast<unsigned char>(s[i - 1]) == 0xC3 && c >= 0x80 && c <= 0x9E && c != 0x97;
        s[i] = latin ? char(c + 0x20) : char(c < 0x80 ? std::tolower(c) : c);
    }
    return s;
}

Packed packProject(const Project& p, const MediaPool& pool, const fs::path& zip, const std::atomic<bool>* cancel, std::atomic<double>* progress) {
    Packed out;
    const std::string top = sanitizeFileName(p.name);
    struct Audio {
        std::string name;
        fs::path file;
        uint64_t bytes = 0;
    };
    std::vector<Audio> audios;
    std::set<std::string> taken;
    std::vector<fs::path> written;  // los que solo estaban en la memoria, mientras se hace el ZIP
    MediaPool copy;  // el mismo proyecto, con las rutas de dentro del ZIP
    uint64_t total = 1;
    for (const std::string& id : mediaInUse(p)) {
        const auto m = pool.get(id);
        if (!m) continue;
        auto c = std::make_shared<MediaItem>(*m);
        c->path.clear();
        std::error_code ec;
        fs::path file = pathFromUtf8(m->path);
        uint64_t bytes = m->path.empty() || m->pendingWrite ? 0 : fs::file_size(file, ec);
        std::string stem = sanitizeFileName(pathToUtf8(m->path.empty() ? pathFromUtf8(m->name).stem() : file.stem())), ext = pathToUtf8(file.extension());
        if ((bytes == 0 || ec) && m->buffer && !m->derived) {  // una toma que no cupo en el disco, o un USB que ya no esta: el audio sigue aqui
            file = zip.parent_path() / (newId() + ".wav");
            std::string why;
            if (writeWav(file, *m->buffer, WavWriteOptions{WavFormat::Float32, false}, why)) written.push_back(file), ext = ".wav", bytes = fs::file_size(file, ec);
            else fs::remove(file, ec), bytes = 0;
        }
        if (bytes > 0 && !ec) {
            std::string name = stem + ext;
            for (int n = 2; !taken.insert(lowName(name)).second; ++n) name = stem + " (" + std::to_string(n) + ")" + ext;
            c->path = "Audio/Originals/" + name;
            audios.push_back({top + "/" + c->path, file, bytes});
            total += bytes;
        } else if (!m->derived) {  // lo calculado se vuelve a calcular al abrir
            out.missing.push_back(m->name);
        }
        copy.add(c);
    }
    json j = json::parse(serializeProject(p, copy, {}));
    for (auto& m : j["media"]) {
        m["path"] = m["absolutePath"];
        m["absolutePath"] = "";
    }

    ZipWriter w(zip, total + 4096 + 512 * audios.size());
    std::atomic<uint64_t> done{0};
    bool ok = w.add(top + "/" + top + ".surge", j.dump(1, ' ', false, json::error_handler_t::replace));
    for (const Audio& a : audios) {
        ok = ok && w.addFile(a.name, a.file, cancel, &done, [&] {
            if (progress) progress->store(double(done.load()) / double(total));
        });
    }
    out.ok = ok && w.finish();
    out.error = w.error();
    std::error_code ec;
    if (out.ok) out.bytes = fs::file_size(zip, ec);
    for (const fs::path& f : written) fs::remove(f, ec);
    return out;
}

static std::vector<std::string> split(const std::string& path) {
    std::vector<std::string> v(1);
    for (char c : path) {
        if (c == '/' || c == '\\') v.emplace_back();
        else v.back() += c;
    }
    return v;
}

static bool junk(const std::string& name) { return name.rfind("__MACOSX/", 0) == 0 || name.find("/._") != std::string::npos || name.rfind("._", 0) == 0; }

const ZipEntry* projectInZip(const std::vector<ZipEntry>& entries) {
    // Las copias de seguridad y las revisiones van en carpetas de dentro: la cancion es la que esta mas afuera, venga en el orden que venga.
    const ZipEntry* best = nullptr;
    size_t depth = 0, same = 0;
    for (const ZipEntry& e : entries) {
        std::string low = e.name;
        std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        if (e.directory || junk(e.name) || low.size() < 7 || low.compare(low.size() - 6, 6, ".surge") != 0) continue;
        const size_t d = split(e.name).size();
        if (!best || d < depth) best = &e, depth = d, same = 1;
        else if (d == depth) ++same;
    }
    return same == 1 ? best : nullptr;  // varias canciones sueltas: no es la carpeta de un proyecto
}

fs::path unpackProject(const fs::path& zip, const fs::path& parentDir, std::string& error, const std::atomic<bool>* cancel, std::atomic<double>* progress) {
    std::vector<ZipEntry> entries;
    if (!zipList(zip, entries, error)) return {};
    const ZipEntry* song = projectInZip(entries);
    if (!song) {
        error = "Dentro no hay un proyecto de SURGE";
        return {};
    }
    const size_t slash = song->name.find_last_of("/\\");
    const std::string root = slash == std::string::npos ? std::string() : song->name.substr(0, slash + 1);
    uint64_t total = 0;
    for (const ZipEntry& e : entries) {
        if (e.encrypted) {
            error = "Tiene contraseña: descomprímelo antes";
            return {};
        }
        total += e.size;
    }
    std::error_code ec;
    fs::create_directories(parentDir, ec);
    const uint64_t room = freeDiskBytes(parentDir);
    if (room > 0 && total > room) {
        error = "No cabe: ocupa " + formatBytes(total) + " y quedan " + formatBytes(room);
        return {};
    }
    const std::string name = song->name.substr(root.size(), song->name.size() - root.size() - 6);
    const fs::path file = createProjectFolder(parentDir, name, error);
    if (file.empty()) return {};
    const fs::path dir = file.parent_path();
    uint64_t done = 0;
    std::set<std::string> put;                  // lo ya sacado, sin mayusculas
    std::map<std::string, std::string> moved;   // lo que ha tenido que cambiar de nombre
    for (const ZipEntry& e : entries) {
        if (e.name.compare(0, root.size(), root) != 0 || e.directory || junk(e.name)) continue;
        fs::path to = dir;
        bool safe = true;
        for (const std::string& part : split(e.name.substr(root.size()))) {
            if (part.empty() || part == "." || part == "..") safe = false;  // nada sale de la carpeta del proyecto
            else to /= pathFromUtf8(sanitizeFileName(part));
        }
        if (!safe) continue;
        if (&e == song) to = file;
        fs::create_directories(to.parent_path(), ec);
        const std::string inside = relativeGeneric(to, dir);
        if (!put.insert(lowName(inside)).second) {  // «Kick.wav» y «kick.wav»: en Windows serian el mismo, y un clip sonaria con el audio del otro
            to = uniquePath(to.parent_path() / pathFromUtf8(pathToUtf8(to.stem()) + " (2)" + pathToUtf8(to.extension())));
            moved[inside] = relativeGeneric(to, dir);
        } else if (fs::exists(to, ec)) {
            continue;
        }
        std::string why;
        if (!zipExtract(zip, e, to, why, cancel)) {
            error = pathToUtf8(to.filename()) + ": " + why;
            fs::remove_all(dir, ec);  // la acabamos de crear
            return {};
        }
        done += e.size;
        if (progress) progress->store(total ? double(done) / double(total) : 1.0);
    }
    std::string text;
    if (!moved.empty() && readFileToString(file, text, error)) {
        json j = json::parse(text, nullptr, false);
        if (j.is_object() && j.contains("media") && j["media"].is_array())
            for (json& m : j["media"])
                if (m.is_object() && m.contains("path") && m["path"].is_string())
                    if (const auto it = moved.find(m["path"].get<std::string>()); it != moved.end()) m["path"] = it->second;
        if (j.is_object()) writeFileAtomic(file, j.dump(1, ' ', false, json::error_handler_t::replace), error);
    }
    return file;
}

}  // namespace surge
