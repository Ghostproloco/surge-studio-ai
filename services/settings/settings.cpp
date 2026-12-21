#include "services/settings/settings.h"

#include <algorithm>
#include <cstdlib>

#include "json.hpp"

#ifdef _WIN32
#include <shlobj.h>
#include <windows.h>
#endif

namespace surge {

using nlohmann::json;

void Settings::addRecent(const std::string& path) {
    recentProjects.erase(std::remove(recentProjects.begin(), recentProjects.end(), path), recentProjects.end());
    recentProjects.insert(recentProjects.begin(), path);
    if (recentProjects.size() > 12) recentProjects.resize(12);
}

#ifdef _WIN32
static fs::path knownFolder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    fs::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) out = fs::path(p);
    if (p) CoTaskMemFree(p);
    return out;
}
#endif

fs::path configDirectory() {
#ifdef _WIN32
    fs::path base = knownFolder(FOLDERID_RoamingAppData);
    if (base.empty()) base = fs::temp_directory_path();
    return base / "SURGERAPS" / "SurgeStudioAI";
#else
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) return fs::path(xdg) / "surge-studio-ai";
    const char* home = std::getenv("HOME");
    return fs::path(home ? home : "/tmp") / ".config" / "surge-studio-ai";
#endif
}

fs::path defaultDocumentsDirectory() {
#ifdef _WIN32
    fs::path d = knownFolder(FOLDERID_Documents);
    if (d.empty()) d = fs::temp_directory_path();
    return d / "SURGE STUDIO AI";
#else
    const char* home = std::getenv("HOME");
    return fs::path(home ? home : "/tmp") / "SURGE STUDIO AI";
#endif
}

bool loadSettings(Settings& s, std::string& error) {
    fs::path f = configDirectory() / "settings.json";
    std::error_code ec;
    if (!fs::exists(f, ec)) return true;
    std::string text;
    if (!readFileToString(f, text, error)) return false;
    try {
        json j = json::parse(text);
        s.language = j.value("language", s.language);
        s.outputDevice = j.value("outputDevice", s.outputDevice);
        s.sampleRate = j.value("sampleRate", s.sampleRate);
        if (s.sampleRate != 44100 && s.sampleRate != 48000 && s.sampleRate != 88200 && s.sampleRate != 96000)
            s.sampleRate = 48000;
        s.bufferFrames = std::clamp(j.value("bufferFrames", s.bufferFrames), 32, 4096);
        s.uiScale = std::clamp(j.value("uiScale", s.uiScale), 0.75f, 2.5f);
        s.recentProjects = j.value("recentProjects", s.recentProjects);
        s.lastBrowseDir = j.value("lastBrowseDir", s.lastBrowseDir);
        s.libraryFolders = j.value("libraryFolders", s.libraryFolders);
        s.projectsDir = j.value("projectsDir", s.projectsDir);
        s.firstRunDone = j.value("firstRunDone", s.firstRunDone);
        s.copyMediaIntoProject = j.value("copyMediaIntoProject", s.copyMediaIntoProject);
        s.autosaveMinutes = std::clamp(j.value("autosaveMinutes", s.autosaveMinutes), 0, 120);
        s.allowExternalAi = j.value("allowExternalAi", false);
        s.telemetry = false;  // desactivada en esta version
    } catch (const std::exception& e) {
        error = std::string("Preferencias danadas, se usan valores por defecto: ") + e.what();
        return false;
    }
    return true;
}

bool saveSettings(const Settings& s, std::string& error) {
    fs::path dir = configDirectory();
    std::error_code ec;
    fs::create_directories(dir, ec);
    json j;
    j["language"] = s.language;
    j["outputDevice"] = s.outputDevice;
    j["sampleRate"] = s.sampleRate;
    j["bufferFrames"] = s.bufferFrames;
    j["uiScale"] = s.uiScale;
    j["recentProjects"] = s.recentProjects;
    j["lastBrowseDir"] = s.lastBrowseDir;
    j["libraryFolders"] = s.libraryFolders;
    j["projectsDir"] = s.projectsDir;
    j["firstRunDone"] = s.firstRunDone;
    j["copyMediaIntoProject"] = s.copyMediaIntoProject;
    j["autosaveMinutes"] = s.autosaveMinutes;
    j["allowExternalAi"] = s.allowExternalAi;
    j["telemetry"] = false;
    return writeFileAtomic(dir / "settings.json", j.dump(2), error);
}

}  // namespace surge
