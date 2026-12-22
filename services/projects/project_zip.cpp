#include "services/projects/project_zip.h"

#include <algorithm>
#include <set>

#include "json.hpp"
#include "services/projects/project_io.h"
#include "services/util/sysinfo.h"
#include "services/util/zip_writer.h"

namespace surge {

using nlohmann::json;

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
    MediaPool copy;  // el mismo proyecto, con las rutas de dentro del ZIP
    uint64_t total = 1;
    for (const std::string& id : mediaInUse(p)) {
        const auto m = pool.get(id);
        if (!m) continue;
        auto c = std::make_shared<MediaItem>(*m);
        c->path.clear();
        std::error_code ec;
        const fs::path file = pathFromUtf8(m->path);
        const uint64_t bytes = m->path.empty() || m->pendingWrite ? 0 : fs::file_size(file, ec);
        if (bytes > 0 && !ec) {
            const std::string stem = sanitizeFileName(pathToUtf8(file.stem())), ext = pathToUtf8(file.extension());
            std::string name = stem + ext;
            for (int n = 2; !taken.insert(name).second; ++n) name = stem + " (" + std::to_string(n) + ")" + ext;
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
    const ZipEntry* best = nullptr;
    size_t depth = 0;
    for (const ZipEntry& e : entries) {
        std::string low = e.name;
        std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        if (e.directory || junk(e.name) || low.size() < 7 || low.compare(low.size() - 6, 6, ".surge") != 0) continue;
        const size_t d = split(e.name).size();
        // Las copias de seguridad y las revisiones van en carpetas de dentro: la cancion es la que esta mas afuera.
        if (!best || d < depth) best = &e, depth = d;
        else if (d == depth) return nullptr;  // varias canciones sueltas: no es la carpeta de un proyecto
    }
    return best;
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
        if (fs::exists(to, ec)) continue;
        std::string why;
        if (!zipExtract(zip, e, to, why, cancel)) {
            error = pathToUtf8(to.filename()) + ": " + why;
            fs::remove_all(dir, ec);  // la acabamos de crear
            return {};
        }
        done += e.size;
        if (progress) progress->store(total ? double(done) / double(total) : 1.0);
    }
    return file;
}

}  // namespace surge
