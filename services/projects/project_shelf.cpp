#include "services/projects/project_shelf.h"

#include <algorithm>

#include "engine/audio/media_decoder.h"
#include "json.hpp"
#include "services/projects/recovery.h"

namespace surge {

using nlohmann::json;

static std::string norm(const fs::path& p) { return pathToUtf8(p.lexically_normal()); }

// Los audios que nombra un .surge. Las rutas relativas parten de la carpeta del proyecto, tambien en las revisiones y las copias.
// Falso si no se ha podido leer: entonces no se sabe cuales son.
static bool audiosOf(const fs::path& file, const fs::path& dir, std::set<std::string>& out) {
    std::string text, error;
    if (!readFileToString(file, text, error)) return false;
    const json j = json::parse(text, nullptr, false);
    if (!j.is_object()) return false;
    if (!j.contains("media") || !j["media"].is_array()) return true;
    for (const json& m : j["media"]) {
        for (const char* key : {"path", "absolutePath"}) {
            if (!m.is_object() || !m.contains(key) || !m[key].is_string()) continue;
            const std::string p = m[key];
            if (!p.empty()) out.insert(norm(key[0] == 'p' ? dir / pathFromUtf8(p) : pathFromUtf8(p)));
        }
    }
    return true;
}

static bool inside(const std::string& path, const fs::path& dir) { return path.rfind(norm(dir) + "/", 0) == 0 || path.rfind(norm(dir) + "\\", 0) == 0; }

void ProjectShelf::read(const fs::path& projects, const std::vector<fs::path>& common, const fs::path& everywhere) {
    items_.clear();
    audios_.clear();
    next_ = 0;
    std::error_code ec, e2;
    std::vector<fs::path> look = common;
    roots_ = common;
    roots_.push_back(projects);
    if (!everywhere.empty()) roots_.push_back(everywhere);
    std::set<std::string> seen, homes;  // las canciones ya apuntadas, y las carpetas que tienen alguna
    const auto songs = [&](const fs::path& dir) {
        std::error_code e;
        size_t n = 0;
        for (const auto& f : fs::directory_iterator(dir, e)) {
            if (f.path().extension() != ".surge" || !f.is_regular_file(e2)) continue;
            homes.insert(norm(dir));
            if (!seen.insert(norm(f.path())).second) continue;
            Item it;
            it.name = pathToUtf8(f.path().stem());
            it.file = pathToUtf8(f.path());
            it.saved = recovery::dateOf(f.path());
            items_.push_back(std::move(it));
            ++n;
        }
        return n;
    };
    for (const auto& d : fs::directory_iterator(projects, ec)) {
        if (!d.is_directory(e2)) continue;
        songs(d.path());
        if (!common.empty()) look.push_back(d.path());  // tambien las que se han quedado sin cancion
    }
    if (!everywhere.empty()) {
        songs(everywhere);
        ec.clear();
        for (auto it = fs::recursive_directory_iterator(everywhere, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (!it->is_directory(e2)) continue;
            const std::string name = pathToUtf8(it->path().filename());
            const bool copies = (name == "Backups" || name == "Revisions") && homes.count(norm(it->path().parent_path()));  // las de una cancion, no una carpeta que se llame asi
            if (name[0] == '.' || copies) it.disable_recursion_pending();
            else if (songs(it->path())) look.push_back(it->path());
        }
    }
    std::sort(items_.begin(), items_.end(), [](const Item& a, const Item& b) { return a.saved != b.saved ? a.saved > b.saved : a.name < b.name; });
    for (const fs::path& c : look) {
        ec.clear();
        for (const auto& f : fs::recursive_directory_iterator(c, ec))
            if (f.is_regular_file(e2) && isSupportedAudioExtension(f.path())) audios_[norm(f.path())] = uint64_t(f.file_size(e2));
    }
}

bool ProjectShelf::measureNext() {
    if (ready()) return false;
    Item& it = items_[next_++];
    const fs::path dir = pathFromUtf8(it.file).parent_path();
    std::error_code ec, e2;
    bool known = true;
    for (const auto& f : fs::recursive_directory_iterator(dir, ec)) {
        if (!f.is_regular_file(e2)) continue;
        it.bytes += uint64_t(f.file_size(e2));
        if (f.path().extension() == ".surge") known = audiosOf(f.path(), dir, it.uses) && known;
    }
    for (const auto& [path, bytes] : audios_) {
        if (inside(path, dir)) {
            if (!known) it.uses.insert(path);  // con un .surge danado, todo lo de su carpeta puede ser suyo
        } else if (it.uses.count(path)) {
            it.bytes += bytes;
        }
    }
    it.measured = true;
    return !ready();
}

bool ProjectShelf::shares(size_t i) const {
    for (size_t j = 0; j < items_.size(); ++j)
        if (j != i && (dirOf(j) == dirOf(i) || inside(items_[j].file, dirOf(i)))) return true;
    return std::any_of(roots_.begin(), roots_.end(), [&](const fs::path& r) { return norm(r) == norm(dirOf(i)) || inside(norm(r), dirOf(i)); });
}

std::set<std::string> ProjectShelf::wanted(int without, const std::set<std::string>& keep) const {
    std::set<std::string> all;
    for (const std::string& k : keep) all.insert(norm(pathFromUtf8(k)));
    for (size_t j = 0; j < items_.size(); ++j)
        if (int(j) != without) all.insert(items_[j].uses.begin(), items_[j].uses.end());
    return all;
}

uint64_t ProjectShelf::frees(size_t i, const std::set<std::string>& keep) const {
    std::error_code ec;
    if (shares(i)) return uint64_t(fs::file_size(pathFromUtf8(items_[i].file), ec));
    const auto others = wanted(int(i), keep);
    uint64_t n = items_[i].bytes;
    for (const auto& [path, bytes] : audios_)
        if (others.count(path) && (items_[i].uses.count(path) || inside(path, dirOf(i)))) n -= std::min(n, bytes);
    return n;
}

bool ProjectShelf::remove(size_t i, const std::set<std::string>& keep, std::string& error) {
    if (!ready() || i >= items_.size()) return false;  // sin saber que usan los demas no se borra nada
    const fs::path dir = dirOf(i);
    std::error_code ec;
    if (shares(i)) {  // la version recuperada de una cancion vive en su misma carpeta: se va solo este archivo
        fs::remove(pathFromUtf8(items_[i].file), ec);
    } else {
        const auto others = wanted(int(i), keep);
        // El audio de aqui que usa otra cancion se queda donde esta; con la carpeta ya sin proyecto, cuenta como uno comun.
        std::vector<fs::path> files, dirs{dir};
        for (const auto& f : fs::recursive_directory_iterator(dir, ec)) (f.is_directory() ? dirs : files).push_back(f.path());
        for (const fs::path& f : files) {
            const std::string p = norm(f);
            if (others.count(p)) continue;
            fs::remove(f, ec);
            if (ec) break;
            audios_.erase(p);
        }
        std::error_code e2;
        for (size_t k = dirs.size(); !ec && k-- > 0;) fs::remove(dirs[k], e2);  // las que se han quedado vacias
        for (const std::string& p : items_[i].uses)
            if (!ec && !others.count(p) && audios_.count(p) && std::none_of(items_.begin(), items_.end(), [&](const Item& x) { return inside(p, pathFromUtf8(x.file).parent_path()); })) {
                fs::remove(pathFromUtf8(p), e2);
                audios_.erase(p);
            }
    }
    if (ec) {
        error = "No se ha podido borrar: " + ec.message();
        return false;
    }
    items_.erase(items_.begin() + long(i));
    next_ = items_.size();
    return true;
}

uint64_t ProjectShelf::looseBytes(const std::set<std::string>& keep, size_t* count) const {
    if (count) *count = 0;
    if (!ready()) return 0;
    const auto used = wanted(-1, keep);
    uint64_t n = 0;
    for (const auto& [path, bytes] : audios_)
        if (!used.count(path)) {
            n += bytes;
            if (count) ++*count;
        }
    return n;
}

void ProjectShelf::removeLoose(const std::set<std::string>& keep) {
    if (!ready()) return;
    const auto used = wanted(-1, keep);
    std::erase_if(audios_, [&](const auto& a) {
        if (used.count(a.first)) return false;
        const fs::path file = pathFromUtf8(a.first);
        std::error_code ec;
        fs::remove(file, ec);
        for (Item& it : items_)
            if (inside(a.first, pathFromUtf8(it.file).parent_path())) it.bytes -= std::min(it.bytes, a.second);
        return true;
    });
}

}  // namespace surge
