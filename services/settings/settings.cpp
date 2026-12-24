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

// La copia automatica no es un proyecto de la persona: "Recovery/autosave.surge", "Recovery-2/pendiente/autosave.surge"...
static bool ownCopy(const std::string& path) {
    const fs::path p = pathFromUtf8(path);
    if (p.filename() != "autosave.surge") return false;
    const fs::path dir = p.parent_path();
    return pathToUtf8((dir.filename() == "pendiente" ? dir.parent_path() : dir).filename()).rfind("Recovery", 0) == 0;
}

void Settings::addRecent(std::string path) {
    if (path.empty() || ownCopy(path)) return;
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

static fs::path engineDirectory(const char* windows, const char* other) {
#ifdef _WIN32
    fs::path base = knownFolder(FOLDERID_LocalAppData);
    if (base.empty()) base = fs::temp_directory_path();
    (void)other;
    return base / "SURGERAPS" / "SurgeStudioAI" / windows;
#else
    (void)windows;
    const char* xdg = std::getenv("XDG_DATA_HOME");
    if (xdg && *xdg) return fs::path(xdg) / "surge-studio-ai" / other;
    const char* home = std::getenv("HOME");
    return fs::path(home ? home : "/tmp") / ".local" / "share" / "surge-studio-ai" / other;
#endif
}
fs::path voiceEngineDirectory() { return engineDirectory("VoiceEngine", "voice-engine"); }
fs::path musicEngineDirectory() { return engineDirectory("MusicEngine", "music-engine"); }

fs::path trainingsDirectory() {
#ifdef _WIN32
    return engineDirectory("Entrenamientos de voz", "");
#else
    return defaultDocumentsDirectory() / "Entrenamientos de voz";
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
        s.inputEnabled = j.value("inputEnabled", s.inputEnabled);
        s.inputDevice = j.value("inputDevice", s.inputDevice);
        s.inputMode = std::clamp(j.value("inputMode", s.inputMode), 0, 2);
        s.monitorInput = j.value("monitorInput", s.monitorInput);
        s.monitorGainDb = std::clamp(j.value("monitorGainDb", s.monitorGainDb), -60.0f, 12.0f);
        s.metronome = j.value("metronome", s.metronome);
        s.metronomeGainDb = std::clamp(j.value("metronomeGainDb", s.metronomeGainDb), -40.0f, 6.0f);
        s.countInBars = std::clamp(j.value("countInBars", s.countInBars), 0, 2);
        s.preRollBars = std::clamp(j.value("preRollBars", s.preRollBars), 0, 2);
        s.measuredLatency = std::clamp<int64_t>(j.value("measuredLatency", s.measuredLatency), -1, 192000);
        s.measuredLatencyKey = j.value("measuredLatencyKey", s.measuredLatencyKey);
        s.cleanMic = j.value("cleanMic", s.cleanMic);
        s.compensateLatency = j.value("compensateLatency", s.compensateLatency);
        s.recentProjects = j.value("recentProjects", s.recentProjects);
        std::erase_if(s.recentProjects, ownCopy);  // las listas de antes lo llevaban
        s.lastBrowseDir = j.value("lastBrowseDir", s.lastBrowseDir);
        s.libraryFolders = j.value("libraryFolders", s.libraryFolders);
        s.vst3Folders = j.value("vst3Folders", s.vst3Folders);
        s.projectsDir = j.value("projectsDir", s.projectsDir);
        s.firstRunDone = j.value("firstRunDone", s.firstRunDone);
        s.copyMediaIntoProject = j.value("copyMediaIntoProject", s.copyMediaIntoProject);
        s.autosaveMinutes = std::clamp(j.value("autosaveMinutes", s.autosaveMinutes), 0, 120);
        s.allowExternalAi = j.value("allowExternalAi", false);
        s.theme = j.value("theme", s.theme);
        s.accent = j.value("accent", s.accent);
        s.contrast = std::clamp(j.value("contrast", s.contrast), 0.0f, 1.0f);
        s.rgbMode = std::clamp(j.value("rgbMode", s.rgbMode), 0, 4);
        s.rgbIntensity = std::clamp(j.value("rgbIntensity", s.rgbIntensity), 0.0f, 1.0f);
        s.rgbColor = j.value("rgbColor", s.rgbColor) & 0xFFFFFFu;
        s.clickFx = std::clamp(j.value("clickFx", s.clickFx), 0, 2);
        s.tempoMode = std::clamp(j.value("tempoMode", s.tempoMode), 0, 2);
        s.reduceMotion = std::clamp(j.value("reduceMotion", s.reduceMotion), -1, 1);
        s.voiceDevice = j.value("voiceDevice", s.voiceDevice);
        if (s.voiceDevice != "cpu" && s.voiceDevice != "cuda") s.voiceDevice = "auto";
        s.voicePrecision = j.value("voicePrecision", s.voicePrecision);
        if (s.voicePrecision != "fp32" && s.voicePrecision != "fp16" && s.voicePrecision != "bf16") s.voicePrecision = "auto";
        if (j.value("voiceSeparator", s.voiceSeparator) == "light") s.voiceSeparator = "light";
        s.voiceVramPercent = std::clamp(j.value("voiceVramPercent", s.voiceVramPercent), 10, 100);
        s.musicDevice = j.value("musicDevice", s.musicDevice);
        if (s.musicDevice != "cpu" && s.musicDevice != "cuda") s.musicDevice = "auto";
        s.musicModel = j.value("musicModel", s.musicModel);
        if (s.musicModel != "normal" && s.musicModel != "large") s.musicModel = "auto";
        s.musicCount = std::clamp(j.value("musicCount", s.musicCount), 1, 4);
        s.musicFreedom = std::clamp(j.value("musicWay", s.musicFreedom), 0, 3);   // "musicFreedom" (hasta la 1.16) no conocia la inventada
        s.musicStems = j.value("musicStems", s.musicStems);
        s.musicAuto = std::clamp(j.value("musicAlone", s.musicAuto), -1, 1);
        if (!j.contains("musicAlone") && j.contains("musicAuto") && j["musicAuto"].is_boolean() && j["musicAuto"].get<bool>()) s.musicAuto = 1;   // hasta la 1.16 era una casilla: quien la marcó la quiere sola
        s.musicPerSecond = std::clamp(j.value("musicPerSecond", s.musicPerSecond), 0.0, 100.0);
        s.polishVoice = j.value("polishVoice", s.polishVoice);
        s.polishPerSecond = std::clamp(j.value("polishPerSecond", s.polishPerSecond), 0.0, 100.0);
        s.linksFolder = j.value("linksFolder", s.linksFolder);
        s.linksMp3 = j.value("linksMp3", s.linksMp3);
        s.linksMaxMinutes = std::clamp(j.value("linksMaxMinutes", s.linksMaxMinutes), 1, 600);
        s.producerEngine = std::clamp(j.value("producerEngine", 0), 0, 1);
        s.producerConfirm = j.value("producerConfirm", s.producerConfirm);
        s.llmUrl = j.value("llmUrl", s.llmUrl).substr(0, 200);
        s.llmModel = j.value("llmModel", s.llmModel).substr(0, 120);
        s.telemetry = false;  // desactivada en esta version
        s.updateCheck = j.value("updateCheck", false);
        s.updateIncludeBeta = j.value("updateIncludeBeta", false);
        s.updateLastCheck = j.value("updateLastCheck", int64_t(0));
    } catch (const std::exception& e) {
        error = std::string("Preferencias dañadas, se usan valores por defecto: ") + e.what();
        return false;
    }
    return true;
}

std::string settingsText(const Settings& s) {
    json j;
    j["language"] = s.language;
    j["outputDevice"] = s.outputDevice;
    j["sampleRate"] = s.sampleRate;
    j["bufferFrames"] = s.bufferFrames;
    j["uiScale"] = s.uiScale;
    j["inputEnabled"] = s.inputEnabled;
    j["inputDevice"] = s.inputDevice;
    j["inputMode"] = s.inputMode;
    j["monitorInput"] = s.monitorInput;
    j["monitorGainDb"] = s.monitorGainDb;
    j["metronome"] = s.metronome;
    j["metronomeGainDb"] = s.metronomeGainDb;
    j["countInBars"] = s.countInBars;
    j["preRollBars"] = s.preRollBars;
    j["measuredLatency"] = s.measuredLatency;
    j["measuredLatencyKey"] = s.measuredLatencyKey;
    j["cleanMic"] = s.cleanMic;
    j["compensateLatency"] = s.compensateLatency;
    j["recentProjects"] = s.recentProjects;
    j["lastBrowseDir"] = s.lastBrowseDir;
    j["libraryFolders"] = s.libraryFolders;
    j["vst3Folders"] = s.vst3Folders;
    j["projectsDir"] = s.projectsDir;
    j["firstRunDone"] = s.firstRunDone;
    j["copyMediaIntoProject"] = s.copyMediaIntoProject;
    j["autosaveMinutes"] = s.autosaveMinutes;
    j["allowExternalAi"] = s.allowExternalAi;
    j["theme"] = s.theme;
    j["accent"] = s.accent;
    j["contrast"] = s.contrast;
    j["rgbMode"] = s.rgbMode;
    j["rgbIntensity"] = s.rgbIntensity;
    j["rgbColor"] = s.rgbColor;
    j["clickFx"] = s.clickFx;
    j["tempoMode"] = s.tempoMode;
    j["reduceMotion"] = s.reduceMotion;
    j["voiceDevice"] = s.voiceDevice;
    j["voicePrecision"] = s.voicePrecision;
    j["voiceVramPercent"] = s.voiceVramPercent;
    j["voiceSeparator"] = s.voiceSeparator;
    j["musicDevice"] = s.musicDevice;
    j["musicModel"] = s.musicModel;
    j["musicCount"] = s.musicCount;
    j["musicWay"] = s.musicFreedom;
    j["musicStems"] = s.musicStems;
    j["musicAlone"] = s.musicAuto;
    j["musicPerSecond"] = s.musicPerSecond;
    j["polishVoice"] = s.polishVoice;
    j["polishPerSecond"] = s.polishPerSecond;
    j["linksFolder"] = s.linksFolder;
    j["linksMp3"] = s.linksMp3;
    j["linksMaxMinutes"] = s.linksMaxMinutes;
    j["producerEngine"] = s.producerEngine;
    j["producerConfirm"] = s.producerConfirm;
    j["llmUrl"] = s.llmUrl;
    j["llmModel"] = s.llmModel;
    j["updateCheck"] = s.updateCheck;
    j["updateIncludeBeta"] = s.updateIncludeBeta;
    j["updateLastCheck"] = s.updateLastCheck;
    j["telemetry"] = false;
    return j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
}

bool saveSettings(const Settings& s, std::string& error) {
    const fs::path dir = configDirectory();
    std::error_code ec;
    fs::create_directories(dir, ec);
    return writeFileAtomic(dir / "settings.json", settingsText(s), error);
}

}  // namespace surge
