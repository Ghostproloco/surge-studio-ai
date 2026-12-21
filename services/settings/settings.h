#pragma once
// Preferencias del usuario (JSON en la carpeta de configuracion del sistema).
// Windows: %APPDATA%\SURGERAPS\SurgeStudioAI\settings.json
// Linux:   $XDG_CONFIG_HOME/surge-studio-ai/settings.json (o ~/.config/...)

#include <string>
#include <vector>

#include "services/util/paths.h"

namespace surge {

struct Settings {
    std::string language = "es";
    std::string outputDevice;          // vacio = predeterminado
    int sampleRate = 48000;            // para proyectos nuevos y dispositivo
#ifdef __EMSCRIPTEN__
    int bufferFrames = 2048;  // en la web el audio comparte hilo con la interfaz
#else
    int bufferFrames = 256;
#endif
    float uiScale = 1.0f;              // escala adicional a la del sistema
    std::vector<std::string> recentProjects;
    std::string lastBrowseDir;
    std::vector<std::string> libraryFolders;
    std::string projectsDir;           // carpeta por defecto para proyectos nuevos
    bool firstRunDone = false;
#ifdef __EMSCRIPTEN__
    bool copyMediaIntoProject = false;  // web: el audio importado ya se guarda en el navegador; no duplicarlo
#else
    bool copyMediaIntoProject = true;
#endif
    int autosaveMinutes = 1;           // recuperacion (solo JSON, sin audio); 0 = desactivado
    // Privacidad: nunca se envia nada fuera del equipo en esta version.
    bool allowExternalAi = false;
    bool telemetry = false;

    void addRecent(const std::string& path);
};

fs::path configDirectory();
fs::path defaultDocumentsDirectory();
bool loadSettings(Settings& s, std::string& error);
bool saveSettings(const Settings& s, std::string& error);

}  // namespace surge
