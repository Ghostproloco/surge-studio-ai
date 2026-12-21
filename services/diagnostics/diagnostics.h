#pragma once
// Informe de diagnostico (1.0.1): SURGE_WINDOWS_DIAGNOSTICS.txt.
//
// Sirve para probar SURGE STUDIO AI en un Windows real y mandar el resultado sin datos privados:
// - Solo recoge datos tecnicos (sistema, audio, GPU, motor de voz, codificadores) y el resultado de unas
//   autopruebas reales (escribir y leer WAV/FLAC/MP3 en una carpeta con tildes y espacios, rutas largas).
// - Nunca incluye audio, nombres de proyectos ni de modelos, ni el historial. Las rutas se anonimizan
//   (la carpeta de usuario pasa a %USERPROFILE% o ~ y el nombre de usuario a <usuario>).

#include <cstdint>
#include <string>
#include <vector>

#include "services/util/gpu_detect.h"
#include "services/util/paths.h"

namespace surge {

struct SelfTest {
    std::string name;
    bool ok = false;
    bool skipped = false;
    std::string detail;
};

struct DiagnosticsInput {
    std::string appVersion, buildInfo;
    std::string os;
    int cpuThreads = 0;
    uint64_t ramBytes = 0, processRamBytes = 0, diskFreeBytes = 0;
    std::vector<GpuAdapter> gpus;
    std::string glRenderer;
    float uiScale = 1.0f, dpiScale = 1.0f;
    int windowW = 0, windowH = 0;
    // Audio
    bool audioRunning = false, audioNull = false;
    std::string audioBackend, outputDevice, inputDevice, inputError;
    int sampleRate = 0, bufferFrames = 0, requestedBuffer = 0;
    double outLatencyMs = 0, inLatencyMs = 0;
    int64_t measuredLatencyFrames = -1;
    uint64_t callbacks = 0, overloads = 0;
    float cpuLoadPeak = 0;
    // Voice Lab
    bool pythonChecked = false, pythonOk = false;
    std::string pythonVersion, pythonError;
    bool engineInstalled = false, engineOutdated = false;
    std::string engineTorch, engineDevice, engineFlavor;
    std::string hwJson;  // resultado del comando "hw" del motor, si se pidio (texto JSON)
    // Codificadores y plugins
    bool mp3 = false;
    std::string mp3Version, mp3Why;
    int vst3Folders = 0;
    bool longPathsEnabled = false, longPathsKnown = false;
    std::vector<SelfTest> tests;
    // Para anonimizar (no salen en el informe).
    std::string homeDir, userName;
};

// Sustituye la carpeta de usuario y el nombre de usuario de un texto.
std::string anonymizeText(const std::string& text, const std::string& homeDir, const std::string& userName);
std::string buildDiagnosticsReport(const DiagnosticsInput& in);
// SURGE_WINDOWS_DIAGNOSTICS.txt en Windows, SURGE_DIAGNOSTICS.txt en el resto.
const char* diagnosticsFileName();
// Autopruebas reales en 'workDir' (se crea y se borra lo que crean).
std::vector<SelfTest> runSelfTests(const fs::path& workDir);
// Carpeta de usuario y nombre de usuario del sistema (para anonimizar).
void currentUserInfo(std::string& homeDir, std::string& userName);
// Windows: valor de LongPathsEnabled en el registro. false/known=false en otros sistemas.
bool longPathsEnabled(bool& known);

}  // namespace surge
