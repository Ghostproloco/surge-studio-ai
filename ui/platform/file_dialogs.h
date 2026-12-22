#pragma once
// Dialogos nativos del sistema.
// Windows: cuadros de dialogo comunes (GetOpenFileNameW / IFileDialog).
// Linux: zenity si esta instalado. Si no hay dialogo disponible, las
// funciones devuelven 'false' con available=false y la interfaz ofrece
// escribir la ruta o usar el navegador interno.

#include <atomic>
#include <functional>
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
DialogResult openLyricsFile();  // .lrc / .txt
DialogResult openMidiFile();    // .mid / .midi
// Un archivo cualquiera: 'extensions' sin punto ({"pdf", "jpg"}); vacio = todos.
DialogResult openAnyFile(const std::string& title, const std::string& filterName, const std::vector<std::string>& extensions,
                         bool multiple = false);
DialogResult saveFile(const std::string& title, const std::string& defaultName, const std::string& filterName,
                      const std::string& extension);
DialogResult pickFolder(const std::string& title, const std::string& initialDir);

// Abre una carpeta en el explorador del sistema.
void revealInFileManager(const std::string& path);

// Ejecuta un proceso sin ventana de consola y captura su salida estandar.
// Devuelve false si no se pudo lanzar.
bool runProcessCapture(const std::vector<std::string>& args, std::string& output, int& exitCode, int timeoutMs);

// Ejecuta un proceso sin ventana y entrega su salida (estandar y de error)
// linea a linea mientras corre. Si '*cancel' se pone a true, o pasa
// 'timeoutMs' (0 = sin limite), el proceso se termina. Devuelve false si no
// se pudo lanzar. exitCode = -1 si se termino a la fuerza.
bool runProcessStreaming(const std::vector<std::string>& args, const std::function<void(const std::string&)>& onLine,
                         const std::atomic<bool>* cancel, int& exitCode, int timeoutMs = 0);

// Que el ordenador no se suspenda solo mientras hay un trabajo largo (la pantalla si se puede apagar). En Linux no hace nada.
void keepAwake(bool on);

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
// Igual para un archivo de letra (.lrc / .txt).
void webPickLyricsFile();
// Igual para un archivo MIDI (.mid).
void webPickMidiFile();
// Ofrece un archivo del sistema de archivos virtual como descarga.
void webDownloadFile(const std::string& path, const std::string& name);
// Guarda en IndexedDB los cambios del sistema de archivos virtual.
void persistStorage();

}  // namespace surge::platform
