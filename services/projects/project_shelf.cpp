#include "services/projects/project_shelf.h"

#include <algorithm>

#include "json.hpp"
#include "services/projects/recovery.h"

namespace surge {

using nlohmann::json;

static std::string norm(const fs::path& p) { return pathToUtf8(p.lexically_normal()); }

// Los audios que nombra un .surge. Las rutas relativas parten de la carpeta del proyecto, tambien en las revisiones y las copias.
static void audiosOf(const fs::path& file, const fs::path& dir, std::set<std::string>& out) {
    std::string text, error;
    if (!readFileToString(file, text, error)) return;
    const json j = json::parse(text, nullptr, false);
    if (!j.is_object() || !j.contains("media") || !j["media"].is_array()) return;
    for (const json& m : j["media"]) {
        for (const char* key : {"path", "absolutePath"}) {
            if (!m.is_object() || !m.contains(key) || !m[key].is_string()) continue;
            const std::string p = m[key];
            if (!p.empty()) out.insert(norm(key[0] == 'p' ? dir / pathFromUtf8(p) : pathFromUtf8(p)));
        }
    }
}

void ProjectShelf::read(const fs::path& projects, const std::vector<fs::path>& common) {
    items_.clear();
    audios_.clear();
    next_ = 0;
    std::error_code ec, e2;
    for (const auto& d : fs::directory_iterator(projects, ec)) {
        if (!d.is_directory(e2)) continue;
        for (const auto& f : fs::directory_iterator(d.path(), e2)) {
            if (f.path().extension() != ".surge") continue;
            Item it;
            it.name = pathToUtf8(f.path().stem());
            it.file = pathToUtf8(f.path());
            it.saved = recovery::dateOf(f.path());
            items_.push_back(std::move(it));
        }
    }
    std::sort(items_.begin(), items_.end(), [](const Item& a, const Item& b) { return a.saved != b.saved ? a.saved > b.saved : a.name < b.name; });
    for (const fs::path& c : common) {
        ec.clear();
        for (const auto& f : fs::recursive_directory_iterator(c, ec))
            if (f.is_regular_file(e2)) audios_.push_back({norm(f.path()), uint64_t(f.file_size(e2))});
    }
}

bool ProjectShelf::measureNext() {
    if (ready()) return false;
    Item& it = items_[next_++];
    const fs::path dir = pathFromUtf8(it.file).parent_path();
    std::set<std::string> named;
    std::error_code ec, e2;
    for (const auto& f : fs::recursive_directory_iterator(dir, ec)) {
        if (!f.is_regular_file(e2)) continue;
        it.bytes += uint64_t(f.file_size(e2));
        if (f.path().extension() == ".surge") audiosOf(f.path(), dir, named);
    }
    for (const Audio& a : audios_)
        if (named.count(a.path)) {
            it.uses.insert(a.path);
            it.bytes += a.bytes;
        }
    it.measured = true;
    return !ready();
}

std::set<std::string> ProjectShelf::onlyIn(size_t i, const std::set<std::string>& keep) const {
    std::set<std::string> mine = items_[i].uses;
    for (const std::string& k : keep) mine.erase(norm(pathFromUtf8(k)));
    for (size_t j = 0; j < items_.size(); ++j)
        if (j != i)
            for (const std::string& p : items_[j].uses) mine.erase(p);
    return mine;
}

uint64_t ProjectShelf::frees(size_t i, const std::set<std::string>& keep) const {
    const auto mine = onlyIn(i, keep);
    uint64_t n = items_[i].bytes;
    for (const Audio& a : audios_)
        if (items_[i].uses.count(a.path) && !mine.count(a.path)) n -= std::min(n, a.bytes);
    return n;
}

bool ProjectShelf::remove(size_t i, const std::set<std::string>& keep, std::string& error) {
    if (!ready() || i >= items_.size()) return false;  // sin saber que usan los demas no se borra nada
    const auto mine = onlyIn(i, keep);
    const fs::path dir = pathFromUtf8(items_[i].file).parent_path();
    std::error_code ec;
    fs::remove_all(dir, ec);
    if (ec) {
        error = "No se ha podido borrar: " + ec.message();
        return false;
    }
    for (const std::string& p : mine) fs::remove(pathFromUtf8(p), ec);
    std::erase_if(audios_, [&](const Audio& a) { return mine.count(a.path) > 0; });
    // Dos .surge en la misma carpeta: se han ido los dos.
    std::erase_if(items_, [&](const Item& it) { return pathFromUtf8(it.file).parent_path() == dir; });
    next_ = items_.size();
    return true;
}

uint64_t ProjectShelf::looseBytes(const std::set<std::string>& keep, size_t* count) const {
    std::set<std::string> used;
    for (const std::string& k : keep) used.insert(norm(pathFromUtf8(k)));
    for (const Item& it : items_) used.insert(it.uses.begin(), it.uses.end());
    uint64_t n = 0;
    if (count) *count = 0;
    if (!ready()) return 0;
    for (const Audio& a : audios_)
        if (!used.count(a.path)) {
            n += a.bytes;
            if (count) ++*count;
        }
    return n;
}

void ProjectShelf::removeLoose(const std::set<std::string>& keep) {
    if (!ready()) return;
    std::set<std::string> used;
    for (const std::string& k : keep) used.insert(norm(pathFromUtf8(k)));
    for (const Item& it : items_) used.insert(it.uses.begin(), it.uses.end());
    std::erase_if(audios_, [&](const Audio& a) {
        if (used.count(a.path)) return false;
        std::error_code ec;
        fs::remove(pathFromUtf8(a.path), ec);
        return true;
    });
}

}  // namespace surge
