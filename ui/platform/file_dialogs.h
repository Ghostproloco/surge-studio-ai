#pragma once
// Dialogos nativos del sistema.
// Windows: cuadros de dialogo comunes (GetOpenFileNameW / IFileDialog).
// Linux: zenity si esta instalado. Si no hay dialogo disponible, las
// funciones devuelven 'false' con available=false y la interfaz ofrece
// escribir la ruta o usar el navegador interno.

#include <string>
#include <vector>

namespace surge::platform {

struct DialogResult {
    bool available = true;   // false: no hay dialogo nativo en este sistema
    bool accepted = false;
    std::vector<std::string> paths;  // UTF-8
};

DialogResult openAudioFiles(const std::string& title, bool multiple);
DialogResult openProjectFile();
DialogResult saveFile(const std::string& title, const std::string& defaultName, const std::string& filterName,
                      const std::string& extension);
DialogResult pickFolder(const std::string& title, const std::string& initialDir);

// Abre una carpeta en el explorador del sistema.
void revealInFileManager(const std::string& path);

// Ejecuta un proceso sin ventana de consola y captura su salida estandar.
// Devuelve false si no se pudo lanzar.
bool runProcessCapture(const std::vector<std::string>& args, std::string& output, int& exitCode, int timeoutMs);

// Abre una direccion web en el navegador del sistema.
void openUrl(const std::string& url);

// ---- Solo version web (en escritorio no hacen nada) ----
#ifdef __EMSCRIPTEN__
constexpr bool kIsWeb = true;
#else
constexpr bool kIsWeb = false;
#endif
// Abre el selector de archivos del navegador. Los archivos elegidos se copian
// al almacenamiento local y llegan despues a App::onDropFiles.
void webPickAudioFiles();
// Ofrece un archivo del sistema de archivos virtual como descarga.
void webDownloadFile(const std::string& path, const std::string& name);
// Guarda en IndexedDB los cambios del sistema de archivos virtual.
void persistStorage();

}  // namespace surge::platform
