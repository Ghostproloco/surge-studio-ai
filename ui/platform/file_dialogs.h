#pragma once
// Dialogos nativos del sistema.
// Windows: cuadros de dialogo comunes (GetOpenFileNameW / IFileDialog).
// Linux: zenity si esta instalado. Si no hay dialogo disponible, las
// funciones devuelven 'false' con available=false y la interfaz ofrece
// escribir la ruta o usar el navegador interno.

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace surge { struct AudioBuffer; }

namespace surge::platform {

// Un cuadro del sistema abierto tiene parado el programa: esto se llama mientras tanto, en el mismo hilo que lo abrio (el de la
// interfaz), para no perder lo que se este grabando.
extern std::function<void()> onWait;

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
// Un proyecto de otro ordenador: su ZIP, o un .surge suelto.
void webPickProject();
// Ofrece un archivo del sistema de archivos virtual como descarga.
void webDownloadFile(const std::string& path, const std::string& name);
// Aqui deja la pagina lo que se importa. Es una carpeta de paso: no se guarda en el navegador.
constexpr const char* kArrivals = "/home/web_user/.llegada/";
// Todo lo de la persona, en el navegador. Con la 1.0 se podia guardar una cancion en cualquier carpeta de aqui.
constexpr const char* kWebHome = "/home/web_user";
// Guarda en IndexedDB los cambios del sistema de archivos virtual. No espera: devuelve el numero de este guardado, y storage()
// dice cuando esta hecho. 'again': intentar otra vez tambien lo que no cupo.
int persistStorage(bool again = false);

// Un trabajador del navegador (web/obrero.js) para un calculo largo. Lo usa ui/heavy.
int workStart(const std::string& kind, const std::string& text, int rate);  // 0 = este navegador no puede
bool workFeed(int id, const float* l, const float* r, int frames);          // el audio del encargo, por trozos; 'r' nulo = mono. Falso: no cabe
void workGo(int id);                                                        // ya lo tiene todo
int workState(int id, double& progress, std::string& why);                  // 0 en marcha, 1 hecho, -1 ha fallado, -2 no ha arrancado
void workTake(int id, std::string& text, std::shared_ptr<const AudioBuffer>& audio);  // recoge el resultado y lo despide
void workStop(int id);
struct Storage {
    int done = 0;      // hasta que guardado ha contestado el navegador
    int code = 0;      // el ultimo: 0 bien, 1 no queda sitio, 2 otro fallo
    std::string what;  // el archivo que no se ha podido guardar, o el motivo
};
const Storage& storage();
void webStorageSpace(uint64_t& used, uint64_t& quota);  // lo que ocupa y lo que deja el navegador (0 = no se sabe todavia)
bool webTouch();          // esta pantalla se maneja con el dedo
// Lo copiado en otra app. En la web hay que pedirlo dentro de la pulsacion y llega despues (o vacio, si no se puede).
void askClipboard(std::function<void(const std::string&)> then);
void webPasted(const std::string& text);
// Ponerla en la pantalla de inicio: si se puede y aun no lo esta, y la explicacion de como.
bool webCanInstall();
void webInstall();
void webOfferInstall();  // una sola vez en la vida, al guardar a mano una canción
void webMicCleanup(bool on);  // que el navegador quite ruido y eco al grabar
void webMicDrop();            // cierra el microfono sin tocar lo que suena
bool webStorageAtRisk();  // Safari borra lo guardado tras una semana sin entrar, si no esta en la pantalla de inicio
void storageDone(int ticket, int code, const std::string& what);  // lo llama la pagina
// El portapapeles del ordenador y el del estudio, el mismo.
void webShareClipboard();
void webSetClipboard(const std::string& text);

}  // namespace surge::platform
