#include "services/projects/recovery.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <vector>

#include "engine/audio/media_decoder.h"
#include "json.hpp"
#include "services/util/crc32.h"

namespace surge::recovery {

using nlohmann::json;

static uint32_t crcOf(const std::string& s) { return ~crcUpdate(0xFFFFFFFFu, reinterpret_cast<const uint8_t*>(s.data()), s.size()); }

std::time_t dateOf(const fs::path& p) {
    std::error_code ec;
    const auto t = fs::last_write_time(p, ec);
    if (ec) return 0;
    return std::time(nullptr) + std::chrono::duration_cast<std::chrono::seconds>(t - fs::file_time_type::clock::now()).count();
}

static bool has(const fs::path& dir) {
    std::error_code ec;
    return fs::exists(dir / "autosave.surge", ec) || fs::exists(dir / "toma.json", ec);
}

void setAside(const fs::path& from, const fs::path& to) {
    if (!has(from)) return;
    std::error_code ec;
    fs::create_directories(to, ec);
    // Quedaba otra sin contestar: la nueva es la que importa, y aquella no se tira.
    if (fs::exists(from / "autosave.surge", ec) && fs::exists(to / "autosave.surge", ec)) discard(to);
    for (const char* name : {"autosave.surge", "recovery.json", "toma.json"})
        if (fs::exists(from / name, ec)) fs::rename(from / name, to / name, ec);
}

void Desk::open(const fs::path& config) {
    std::error_code ec;
    for (int k = 1; k <= 8; ++k) {
        const fs::path d = config / (k == 1 ? "Recovery" : "Recovery-" + std::to_string(k));
        if (!dir_.empty() && !has(d) && !has(d / "pendiente")) continue;
        fs::create_directories(d, ec);
        if (dir_.empty()) {
            if (!lock_.take(d / "abierto")) continue;  // la tiene otra ventana
            dir_ = d;
            setAside(d, pending());
        } else if (FileLock other; other.take(d / "abierto")) {  // de una ventana que ya no esta
            if (!has(pending())) setAside(has(d) ? d : d / "pendiente", pending());
        }
    }
    if (dir_.empty()) dir_ = config / ("Recovery-" + timestampForFilename());  // ni se puede escribir ni hay sitio: cada una a lo suyo
}

bool write(const fs::path& dir, const std::string& surge, const std::string& project, const std::string& name, std::string& error) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (!writeFileAtomic(dir / "autosave.surge", surge, error)) return false;
    // 'crc' ata los dos archivos: si el programa cae entre uno y otro, la copia nueva no se toma por la de otro proyecto.
    const json j = {{"projectFile", project}, {"name", name}, {"time", timestampIso()}, {"crc", crcOf(surge)}};
    return writeFileAtomic(dir / "recovery.json", j.dump(2, ' ', false, json::error_handler_t::replace), error);
}

Copy find(const fs::path& dir) {
    Copy c;
    std::error_code ec;
    const fs::path file = dir / "autosave.surge";
    if (!fs::exists(file, ec)) return c;
    c.file = pathToUtf8(file);
    c.made = dateOf(file);
    std::string text, error;
    if (readFileToString(dir / "recovery.json", text, error)) {
        const json j = json::parse(text, nullptr, false);
        std::string surge;
        // Las copias de antes de la 1.11 no llevan 'crc'.
        const bool ours = j.is_object() && (!j.contains("crc") || (readFileToString(file, surge, error) && j["crc"] == crcOf(surge)));
        if (ours && j.contains("projectFile") && j["projectFile"].is_string()) c.project = j["projectFile"];
        if (ours && j.contains("name") && j["name"].is_string()) c.name = j["name"];
    }
    if (!c.project.empty()) {
        const fs::path p = pathFromUtf8(c.project);
        if (c.name.empty()) c.name = pathToUtf8(p.stem());
        if (!fs::exists(p, ec)) {
            c.away = !fs::exists(p.parent_path(), ec);
            c.project.clear();
        } else {
            c.saved = dateOf(p);
            if (fs::last_write_time(p, ec) >= fs::last_write_time(file, ec)) {
                fs::remove(file, ec);
                fs::remove(dir / "recovery.json", ec);
                return {};
            }
        }
    }
    c.ok = true;
    return c;
}

void clear(const fs::path& dir, bool recording) {
    std::error_code ec;
    fs::remove(dir / "autosave.surge", ec);
    fs::remove(dir / "recovery.json", ec);
    if (!recording) clearTake(dir);
}

bool writeTake(const fs::path& dir, const Take& t, std::string& error) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    json lanes = json::array();
    for (const Take::Lane& l : t.lanes) lanes.push_back({{"track", l.track}, {"name", l.name}, {"file", l.file}});
    const json j = {{"lanes", lanes}, {"project", t.project}, {"song", t.song}, {"rate", t.sampleRate}, {"start", t.start}, {"latency", t.latency},
                    {"loop", t.loop}, {"loopStart", t.loopStart}, {"loopEnd", t.loopEnd}, {"punch", t.punch}, {"punchIn", t.punchIn}, {"punchOut", t.punchOut}};
    return writeFileAtomic(dir / "toma.json", j.dump(2, ' ', false, json::error_handler_t::replace), error);
}

Take findTake(const fs::path& dir) {
    std::string text, error;
    if (!readFileToString(dir / "toma.json", text, error)) return {};
    Take t;
    try {
        const json j = json::parse(text);
        t.project = j.at("project"), t.song = j.at("song"), t.sampleRate = j.at("rate");
        t.start = j.at("start"), t.latency = j.at("latency");
        t.loop = j.at("loop"), t.loopStart = j.at("loopStart"), t.loopEnd = j.at("loopEnd");
        t.punch = j.at("punch"), t.punchIn = j.at("punchIn"), t.punchOut = j.at("punchOut");
        for (const json& l : j.at("lanes")) {
            Take::Lane lane{l.at("track"), l.at("name"), l.at("file"), 0};
            if (const fs::path file = pathFromUtf8(lane.file); file.is_relative()) lane.file = pathToUtf8(dir / file);
            const fs::path wav = pathFromUtf8(lane.file);
            std::error_code ec;
            if (!fs::exists(wav.parent_path(), ec)) {
                t.away = true;
                continue;
            }
            const MediaInfo info = probeMedia(wav);
            if (!info.ok || info.frames < info.sampleRate / 10) continue;  // no llego a grabar nada
            lane.seconds = info.durationSeconds();
            t.made = std::max(t.made, dateOf(pathFromUtf8(lane.file)));
            t.lanes.push_back(std::move(lane));
        }
        if (t.start < 0 || t.sampleRate < 8000) t.lanes.clear();
    } catch (const std::exception&) {
        t.lanes.clear();
        t.away = false;
    }
    std::error_code ec;
    if (t.lanes.empty() && !t.away) clearTake(dir);
    else if (!t.project.empty() && !fs::exists(pathFromUtf8(t.project), ec)) t.project.clear();
    return t;
}

void clearTake(const fs::path& dir) {
    std::error_code ec;
    fs::remove(dir / "toma.json", ec);
}

void discard(const fs::path& dir) {
    std::error_code ec;
    fs::rename(dir / "autosave.surge", uniquePath(dir / pathFromUtf8("descartado_" + timestampForFilename() + ".surge")), ec);
    clear(dir);
    std::vector<fs::path> old;
    for (const auto& e : fs::directory_iterator(dir, ec))
        if (pathToUtf8(e.path().filename()).rfind("descartado_", 0) == 0) old.push_back(e.path());
    std::sort(old.begin(), old.end());  // la fecha va en el nombre
    for (size_t i = 0; i + 10 < old.size(); ++i) fs::remove(old[i], ec);
}

std::string when(std::time_t t, std::time_t now) {
    if (t <= 0) return {};
    if (now == 0) now = std::time(nullptr);
    const std::tm a = *std::localtime(&t);
    const std::tm today = *std::localtime(&now);
    std::tm y = today;
    y.tm_mday -= 1;
    y.tm_hour = 12;
    y.tm_isdst = -1;
    std::mktime(&y);
    auto same = [&](const std::tm& b) { return a.tm_year == b.tm_year && a.tm_yday == b.tm_yday; };
    char day[24], text[64];
    std::snprintf(day, sizeof day, "el %d/%d", a.tm_mday % 32, (a.tm_mon + 1) % 13);
    std::snprintf(text, sizeof text, "%s a las %d:%02d", same(today) ? "hoy" : same(y) ? "ayer" : day, a.tm_hour % 24, a.tm_min % 60);
    return text;
}

}  // namespace surge::recovery
