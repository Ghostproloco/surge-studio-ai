#pragma once
// Aplicacion de escritorio: estado de la sesion y vistas.
//
// Hilos:
//  - Interfaz (este objeto): unico propietario del Project, el historial y
//    el MediaPool. Publica grafos inmutables al motor.
//  - Audio (AudioEngine): solo lee grafos publicados.
//  - Trabajos (JobManager): importacion/exportacion; devuelven el resultado
//    al hilo de interfaz mediante continuaciones.

#include <algorithm>
#include <array>
#include <atomic>
#include <set>
#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "dsp/analysis/latency.h"
#include "dsp/pitch/pitch.h"
#include "engine/audio/audio_engine.h"
#include "engine/timeline/history.h"
#include "engine/timeline/project.h"
#include "services/export/exporter.h"
#include "services/compose/compose.h"
#include "services/smartedit/smart_edit.h"
#include "services/producer/ear.h"
#include "services/producer/language.h"
#include "services/producer/producer.h"
#include "services/export/wav_writer.h"
#include "services/jobs/job_manager.h"
#include "services/projects/recovery.h"
#include "services/plugins/vst3_host.h"
#include "services/library/file_index.h"
#include "services/media/links.h"
#include "services/restore/clip_restore.h"
#include "services/settings/settings.h"
#include "services/util/gpu_detect.h"
#include "services/vocal/vocal_analysis.h"
#include "services/vocal/vocal_parts.h"
#include "services/voice/voice_compute.h"
#include "services/voice/voice_engine.h"
#include "services/voice/voice_library.h"
#include "services/voice/voice_auto.h"
#include "services/voice/voice_training.h"
#include "ui/media/derived_audio.h"
#include "ui/mobile/phone_layout.h"
#include "ui/song_end.h"
#include "imgui.h"

struct SDL_Window;

namespace surge {

// Descarga de la version de escritorio (enlace desde la version web).
inline constexpr const char* kWindowsDownloadUrl = "/surge/#descargar";


enum class SnapMode { Off, Bar, Beat, Eighth, Sixteenth, ThirtySecond, EighthTriplet, Second, TenMs, Sample, Count };
const char* snapModeName(SnapMode m);

struct MeterState {
    float db[2] = {-120, -120};
    float hold[2] = {-120, -120};
    double holdTime[2] = {0, 0};
    float peakMax = -120;  // pico maximo desde el ultimo clic en su lectura (mezclador 2.0)
};

namespace smf {
struct File;
}
struct BeatUi;  // ventana «Crear una instrumental» (ui/beat/beat_ui.h)
struct SongUi;  // ventana «Canción desde la letra» (ui/song/song_ui.h)

struct Toast {
    std::string text;
    unsigned color;
    double until;
    // Botones del aviso ("Ajustar a 120 BPM"). Al pulsar uno, el aviso se cierra.
    std::vector<std::pair<std::string, std::function<void()>>> actions = {};
    std::string tag = {};  // de que va, para quitarlo cuando ya no toca
};

struct Command {
    std::string name;        // identificador estable, p. ej. "track.create"
    std::string label;       // texto en espanol
    std::string argHint;     // vacio si no admite argumento
    std::function<bool(const std::string& arg, std::string& result)> run;
};

class App {
public:
    App(SDL_Window* window, std::string assetsDir, std::string baseDir);
    ~App();

    void init();
    void beforeNewFrame();  // cambios de configuracion de ImGui entre fotogramas
    void frame();
    void shutdown();
    // Un fallo inesperado a mitad de un fotograma o de un gesto: deja el programa en orden y lo dice. Falso si ya falla una y otra
    // vez y no se puede seguir.
    bool frameFailed(const std::string& why);
    void drawLateToasts();  // los avisos, si el fotograma se corto antes de dibujarlos

    // Archivos soltados. aimDrop() dice donde y puede llegar mucho antes (el navegador copia los archivos primero).
    void aimDrop(float x, float y, int drop = 0);
    void onDropFiles(const std::vector<std::string>& utf8Paths, int drop = 0);
    void onPickedFiles(const std::vector<std::string>& utf8Paths);  // elegidos en el selector del navegador
    void onArrived(const std::vector<std::string>& utf8Paths, int drop, int song);  // los ha leido el navegador
    // Pide cerrar; devuelve true si se puede cerrar ya (sin cambios pendientes).
    bool requestQuit();
    bool quitConfirmed() const { return quitConfirmed_; }
    bool isDirty() const { return hasProject_ && (dirty_ || typing()); }
    // Lo que se escribe en un cuadro que solo pasa a la cancion al salir de el. El panel lo dice en cada fotograma mientras haya
    // algo a medias, y guardar, copiar o dejar la cancion lo meten antes: si no, "Guardado" seria mentira.
    // 'draft': meterlo rehace la cancion. Al guardar o al salir, si; la copia automatica y cerrar el panel lo dejan como esta, a medio escribir.
    void typing(std::function<void()> put, bool draft = false) {
        typing_ = std::move(put);
        typingFrame_ = ImGui::GetFrameCount();
        typingDraft_ = draft;
    }
    bool typing() const { return typing_ && ImGui::GetFrameCount() - typingFrame_ <= 1; }
    void takeTyped();
    void settle();  // eso, y la toma que se este grabando
    // Lo que no se ve y no puede pararse: los trabajos, lo que se graba, las descargas y la copia automatica. Con la ventana
    // minimizada no hay fotogramas, y esto tiene que seguir.
    void backstage();
    void settingsTick(bool now = false);  // en el navegador no hay cierre: los ajustes se guardan al cambiar
    std::chrono::steady_clock::time_point settingsAt_{};
    std::string settingsSaved_, windowsWere_;
    void windowsNeedSong();
    void openWindow(bool* open);    // la abre y la pone delante, también si estaba detrás de otra pestaña
    void toggleWindow(bool* open);  // si ya se ve, la cierra; si no, como la de arriba
    bool* front_ = nullptr;         // la que se acaba de pedir: se le da el teclado al acabar el fotograma
    int frontFor_ = 0;
    unsigned paletteFrom_ = 0;      // el cuadro de texto en el que se estaba al abrir el buscador: al cerrarlo se vuelve a el
    struct TextBack {               // y a la misma letra
        unsigned id = 0;
        int cursor = 0, frames = 0;
    } textBack_;
    bool paletteRan_ = false;       // se ha hecho algo: lo que se escriba despues va adonde eso diga
    double textUntil_ = 0;          // hasta cuando lo que se teclea aun puede ser texto (ui::AfterEnter)
    std::vector<bool*> wanted_;  // ventanas pedidas desde el inicio: la distribucion del proyecto nuevo no las esconde
    // Pantallas estrechas (movil): los dialogos ocupan el ancho y las etiquetas van encima del campo.
    bool narrowScreen() const { return ImGui::GetMainViewport()->WorkSize.x < 600 * uiScale(); }
    void labelGap(float x) const {
        if (!narrowScreen()) ImGui::SameLine(x * uiScale());
    }
    void centreNext(float w);  // la ventana de pregunta que viene: ese ancho y en el centro
    static const std::vector<int>& bufferSizes();
    float dialogWidth(float w) const {
        return std::min(w * uiScale(), ImGui::GetMainViewport()->WorkSize.x - 16 * uiScale());
    }
    bool needsFontRebuild() const { return fontRebuild_; }
    void rebuildFonts();
    void restyle();
    float uiScale() const { return dpiScale_ * settings_.uiScale; }

    // ---- Estado compartido con las vistas (acceso directo por simplicidad) ----
    SDL_Window* window_;
    std::string assetsDir_, baseDir_;
    float dpiScale_ = 1.0f;
    float fontRasterScale_ = 1.0f;  // densidad de pixeles para rasterizar letras (web/movil)
    Settings settings_;
    AudioEngine engine_;
    JobManager jobs_;
    Project project_;
    MediaPool pool_;
    History history_;
    TrackSlots slots_;
    FxRegistry fxReg_;          // procesadores de efectos de la reproduccion (estado entre grafos)
    InstrumentRegistry instReg_;  // instrumentos de la reproduccion (voces entre grafos, notas en vivo)
    std::string selectedFx_;    // efecto abierto en el editor
    bool showFxEditor_ = false, focusFxEditor_ = false;
    std::map<std::string, float> grHold_;  // reduccion de ganancia mostrada por efecto (dB)
    bool hasProject_ = false;
    std::string projectFile_;   // vacio si nunca se ha guardado
    bool dirty_ = false;
    std::function<void()> typing_;
    int typingFrame_ = -10;
    bool typingDraft_ = false;
    std::string selectedTrack_, selectedClip_;
    std::string revealTrack_;   // la que tiene que quedar a la vista
    bool memoryTold_ = false;   // en el telefono: ya se ha dicho que la cancion pesa mucho
    std::vector<std::pair<std::string, double>> shortMedia_;  // audios de esta cancion a los que les falta el final, y cuantos segundos
    std::chrono::steady_clock::time_point lastEdit_{};        // el ultimo cambio: en el telefono, la copia va detras
    std::vector<std::string> multiSel_;
    edit::ClipClipboard clipboard_;
    std::vector<std::shared_ptr<MediaItem>> clipMedia_;  // sus audios: se pueden pegar en otra cancion
    int clipRate_ = 0;
    // Submenu que funciona con el dedo: en pantallas estrechas o al usar tactil se
    // despliega dentro del mismo menu (los submenus flotantes no se abren bien al tocar).
    bool beginSubmenu(const char* label, bool enabled = true);
    void endSubmenu();
    std::vector<bool> submenuInline_;
    std::set<std::string> takeLanes_;  // pistas con los carriles de tomas abiertos (comping, solo interfaz)
    std::map<std::string, std::string> autoTarget_;  // parametro que muestra el carril de automatizacion ("" = volumen)
    std::string autoTargetOf(const std::string& trackId) const {
        auto it = autoTarget_.find(trackId);
        return it == autoTarget_.end() ? std::string() : it->second;
    }
    std::set<std::string> autoLanes_;  // pistas con la automatizacion de volumen visible (solo interfaz)
    std::string glRenderer_;

    // Vista de la Playlist.
    double viewStart_ = 0;      // muestra en el borde izquierdo
    double spp_ = 400;          // muestras por pixel
    float scrollY_ = 0;
    SnapMode snap_ = SnapMode::Beat;
    bool followPlayhead_ = true;
    int64_t playStartPos_ = 0;

    // Paneles.
    bool showBrowser_ = true, showInspector_ = true, showMixer_ = true, showPlaylist_ = true;
    bool showHistory_ = false, showVoiceLab_ = false, showMonitor_ = false, showAudioSettings_ = false, showAppearance_ = false;
    bool showExport_ = false, showNewProject_ = false, showCommandPalette_ = false, showAbout_ = false;
    bool showFirstRun_ = false, showSaveWorkspace_ = false, showPathPrompt_ = false;
    bool resetLayout_ = true;
    std::string pendingWorkspace_;
    // Las ventanas acoplables que se recuerdan de una vez para otra, con el nombre que llevan en el archivo.
    std::array<std::pair<const char*, bool*>, 12> panels();
    void rememberPanels();
    unsigned panelsOpen_ = 0;      // las que había en el fotograma anterior, un bit por ventana
    bool panelsKnown_ = false;     // el archivo leído las traía apuntadas
    bool layoutChecked_ = false;   // la distribución guardada ya se ha mirado (una vez por archivo leído)
    int playlistFirst_ = 0;  // fotogramas en los que se trae la Playlist delante (al crear o abrir un proyecto)
    float dockWidth_ = 0;  // ancho de la zona de paneles en el fotograma anterior
    int dockLook_ = 0;     // fotogramas hasta mirar si a la canción le queda sitio (tabletas)
    bool dockLand_ = false;  // la tableta estaba tumbada

    // Medidores mostrados.
    std::map<int, MeterState> trackMeters_;
    MeterState masterMeter_;
    double masterRmsDb_ = -120;
    // Sonoridad en directo del master (BS.1770) que publica el hilo de audio.
    struct LiveLoud {
        float m = -200, s = -200, i = -200, tp = -200, sp = -200;
    } loud_;
    int loudTarget_ = 0;  // indice en la lista de objetivos del mezclador
    bool masterClip_ = false;

    std::deque<Toast> toasts_;
    std::string statusLine_;

    // ---- Operaciones ----
    void toast(const std::string& text, unsigned color = 0x8965FF, double seconds = 4.0);
    // Aviso con botones: espera mas y no se va mientras el raton esta encima.
    void offer(const std::string& text, std::vector<std::pair<std::string, std::function<void()>>> actions, unsigned color = 0x8965FF,
               double seconds = 14.0);
    // Avisos desde hilos de trabajo (p. ej. "notice" del motor de voz): se muestran en el siguiente fotograma.
    void postNotice(const std::string& text);
    void dropToasts(const std::string& tag);
    std::function<void()> retry_;          // como repetir el trabajo que acaba de fallar: su aviso lleva el boton
    std::mutex noticeM_;
    std::vector<std::string> pendingNotices_;
    void republish();                      // reconstruye y publica el grafo
    void beginEdit(const std::string& label);  // guarda estado para deshacer
    void pushEdit(const Project& before, const std::string& label);
    void endEdit();                        // marca sucio y republica
    void endEdit(const Project& before, const std::string& label);  // lo mismo, si el paso solo se apunta cuando se sabe que algo ha cambiado
    std::string undo();   // lo que se ha deshecho
    void redo();

    void newProject(const std::string& name, const std::string& parentDir, int sampleRate, double bpm,
                    int tsNum, int tsDen);
    void newUntitledProject();
    // Voice Lab por la pestaña que toca ("" = la que estuviera). Desde el inicio abre antes una canción nueva.
    void openVoiceLab(const char* tab);
    void resetLoudness();
    bool openProject(std::string file);  // por copia: suele venir de la lista de recientes, que cambia al abrir
    // Cambia a otro proyecto, preguntando si hay cambios. Si no se puede leer, lo dice y no se toca el que hay abierto.
    void switchProject(const std::string& file, std::function<void()> cancelled = {});
    bool readableProject(const std::string& file);  // si no lo es, avisa y ofrece su ultima copia de seguridad
    bool saveProject();
    bool saveProjectAs(const std::string& parentDir, const std::string& name);
    void closeProject();
    // Hace 'then' (cerrar, abrir otra cancion). Con cambios sin guardar pregunta antes.
    // Deja la cancion abierta: mete en ella lo que falte, pregunta si hay cambios y sigue. 'cancelled': ha dicho que no.
    void leaveProject(std::function<void()> then, std::function<void()> cancelled = {});
    // Guarda y, cuando esta guardada de verdad, sigue. En el navegador eso se sabe un momento despues: si no ha cabido, la cancion
    // sigue abierta, que es donde se puede hacer algo.
    void saveThen(std::function<void()> then, std::function<void()> failed = {});
    void loadMedia(const std::shared_ptr<MediaItem>& item, int64_t frames = 0, int rateThen = 0);  // lee ese audio aparte y, cuando esta, suena; lo otro, lo que duraba al guardarlo
    void backupSoon();  // lo que acaba de entrar costaria repetirlo: la copia automatica, ya
    // La copia automatica, si toca. 'force': ahora mismo. Falso si no se ha podido hacer.
    bool autosaveTick(bool force = false);
    // La cancion con sus audios en un ZIP: en la web se descarga; en el PC, donde se elija.
    void downloadProject();
    void openProjectZip(const std::string& zip);
    // Web: lo guardado no lo esta hasta que el navegador lo confirma.
    void storageTick();
    bool storagePending() const { return saveTicket_ != 0 || storageBad_; }
    int saveTicket_ = 0, storageSeen_ = 0;
    std::function<void()> afterSave_, afterSaveFailed_;
    bool storageBad_ = false, zipping_ = false;

    // Importa archivos en segundo plano (ui/import). Uno solo va directo a la pista 'trackId' (vacia = una nueva), en la
    // muestra 'at'; varios, una carpeta o un ZIP abren la ventana «Importar».
    void importFiles(const std::vector<std::string>& files, const std::string& trackId, int64_t at, bool dropped = false);
    void requestImportDialog(const std::string& trackId = {});
    void requestOpenProject();
    bool showProjectList_ = false;

    void play();
    void pause();
    void stopTransport();
    void togglePlay();
    void seek(int64_t pos);
    void toggleLoop();
    bool holdForRecording();  // se esta grabando: no se mueve el cursor ni el bucle (y lo dice)

    void deleteSelection();
    void splitAtPlayhead();
    void duplicateSelection();
    // Seleccion de varios clips. 'selectedClip_' es el principal (el del Inspector);
    // 'multiSel_' solo cuenta si lo contiene.
    std::vector<std::string> selectedClipIds() const;
    bool isClipSelected(const std::string& id) const;
    void selectClip(const std::string& id, bool additive);
    void setClipSelection(const std::vector<std::string>& ids);
    void selectAllClips();
    void clearClipSelection();
    void copySelection(bool cut);
    void pasteClipboard();
    void nudgeSelection(int direction, bool bigStep);
    bool hasClipboard() const { return !clipboard_.empty(); }
    std::string addTrack(TrackRole role, const std::string& name = "");

    int64_t snapPosition(int64_t pos, bool altOff = true) const;  // altOff: con Alt pulsado no hay iman
    int64_t snapStep() const;
    double snapGrid() const;  // el paso exacto del iman, en muestras; 0 = sin iman
    // 0 solo la cuadricula; 1 mueve los clips y estira los audios que iban a tempo; 2 los estira todos; -1: lo que diga settings_.tempoMode
    void setTempo(double bpm, int mode = -1);
    void setKey(const std::string& key);  // solo la etiqueta: despues ofrece llevar la musica
    // Lo que cada cambio de tempo o de tonalidad dejo como estaba, por su paso de deshacer: cuanto les tocaria estirarse a los audios, y en que tono
    // sigue la musica. Si se cambia otra vez sin haber hecho nada en medio, se cuenta desde ahi.
    std::map<uint64_t, double> owedStretch_;
    std::map<uint64_t, std::string> musicKey_;
    bool stretchEdges_ = false;  // tirar de un borde de clip estira en vez de recortar (igual que con Alt)
    double sampleRate() const { return project_.sampleRate; }
    std::string formatBarsBeats(int64_t pos) const;

    void startAudio();
    void applyAudioSettings();

    // ---- Grabacion ----
    // Una pista que se graba (1.3: pueden ser varias a la vez, cada una con su entrada).
    struct RecordLane {
        std::string trackId, trackName;
        int first = 0, channels = 1;  // canales de la captura que van a esta pista
        std::vector<float> data;      // intercalados
        std::unique_ptr<WavStreamWriter> file;
        bool writeFailed = false;
    };
    struct RecordState {
        bool active = false;
        std::vector<RecordLane> lanes;
        int inCh = 2;                // canales de la captura del motor al empezar
        recovery::Take take;         // donde va: inicio, loop, pinchazo y latencia
        bool noted = false;          // 'take' ya esta apuntada en disco
        std::chrono::steady_clock::time_point kept{};  // web: la ultima vez que se mando guardar lo grabado
        int64_t stopAt = -1;         // parada automatica tras el pinchazo (-1 = no)
        bool latencyMeasured = false;
        std::string cut;             // por que se ha parado sola ("Se ha cortado el micrófono"): se dice al cerrar la toma
        std::vector<float> scratch;  // captura intercalada (inCh canales) aun sin repartir
    } rec_;
    int takeNoteTicket_ = 0;  // web: la nota de la toma se borra cuando el navegador confirma que su audio esta guardado
    recovery::Take takeLeft_;  // lo grabado que esta en el disco pero no ha cabido en la memoria: su nota no se borra
    bool isRecordingTrack(const std::string& id) const {
        if (!rec_.active) return false;
        for (auto& l : rec_.lanes)
            if (l.trackId == id) return true;
        return false;
    }
    float inputChDb_[16] = {-120, -120, -120, -120, -120, -120, -120, -120,
                            -120, -120, -120, -120, -120, -120, -120, -120};  // nivel por canal de entrada
    float trackInputDb(const Track& t) const;  // nivel de la entrada que graba esa pista
    void setPunchRange(int64_t in, int64_t out, bool enable);
    struct LatencyState {
        bool running = false, has = false;
        std::shared_ptr<LatencyTestSignal> sig, prevSig;  // vivos mientras el motor pueda leerlos
        std::vector<float> cap;
        LatencyResult result;
        std::string key;
        double startedAt = 0;
    } lat_;
    MeterState inputMeter_;
    std::string armedTrackId() const;
    void armTrack(const std::string& id, bool on);  // 1.3: se pueden armar varias
    bool voiceReady();               // una pista de voz nueva y armada, con el microfono abierto
    void toggleRecord();
    bool startRecording();
    void recordTick();               // cada fotograma: vacia la captura, medidores, fin de toma
    void captureTick();              // solo lo primero: tambien mientras un cuadro del sistema tiene parado el programa
    void finishRecording();
    void retryTake();                // «Volver a intentarlo»: solo en su cancion
    void describeTake();             // apunta en rec_.take el proyecto y las pistas de ahora
    // Pone en la cancion lo grabado: una pista de 'items' por cada una de 't.lanes' (nullptr = no hay).
    struct Placed {
        size_t tracks = 0, takes = 0;  // pistas con audio nuevo y tomas de la que mas tiene
        std::string over;              // pista en la que ha sustituido a otra toma
        bool missedPunch = false;
    };
    Placed placeTakes(const recovery::Take& t, const std::vector<std::shared_ptr<MediaItem>>& items, const std::string& label);
    void rescueTake(recovery::Take t);  // una que se quedo a medias al cerrarse el programa
    bool latencyTold_ = false;       // lo de medir la latencia se dice una vez, no en cada toma
    double micWait_ = 0;             // web: hasta cuando se espera el permiso del microfono para empezar a grabar
    struct Punch {
        int64_t in = 0, out = 0;
        bool on = false;
    };
    std::optional<Punch> punchBack_;  // «graba solo del 45 al 1:05»: la region que habia, para devolverla en cuanto empiece esa toma
    double micDrop_ = 0;             // en el telefono: cuando se suelta el microfono, un rato despues de grabar
    bool micDropped_ = false;        // y ya se ha soltado: al reproducir, el sonido se abre otra vez sin el
    void micLost();                  // web: se ha cortado (los auriculares, una llamada). Si se grababa, se cierra la toma y se dice
    void soundAgain();               // web: el sonido no ha vuelto solo despues de una llamada: se abre otra vez
    bool ensureInput();              // abre la entrada si hace falta; false si no hay
    std::string latencyKey() const;  // configuracion actual (la latencia medida solo vale para ella)
    int64_t latencyCompensation(bool& measured) const;
    void startLatencyMeasurement();
    std::string webMicState() const; // web: "", "pending", "ok" o "error: ..."
    void drawRecordingSection();
    int audioAtMic_ = 0;  // fotogramas que faltan para llevar la ventana de audio a la parte del micrófono
    void beginLights();              // color, nivel y golpe de este fotograma
    bool reducedMotion() const { return settings_.reduceMotion < 0 ? systemReducedMotion_ : settings_.reduceMotion == 1; }
    bool systemReducedMotion_ = false;
    bool toastsVisible() const { return !toasts_.empty(); }
    bool needsContinuousFrames() const {
        return rec_.active || lat_.running || (showAudioSettings_ && engine_.inputActive()) ||
               engine_.inCountIn() || animating_;
    }
    bool animating_ = false;  // algo se ha movido en este fotograma y pide otro enseguida
    // Sin hilos: segundos por fotograma para un trabajo largo que va a pasos. Se estira hasta llenar lo que sobra entre fotograma y
    // fotograma, sin que la pantalla baje de unos diez por segundo.
    double jobSlice_ = 0.03, frameAt_ = 0, frameWork_ = 0;
    void sizeJobs();
    void songEndTick();              // al acabar la cancion, para
    ui::SongEnd songEnd_;
    std::chrono::steady_clock::time_point songEndAt_{};

    // Comandos internos (paleta Ctrl+K y futura API del asistente).
    std::vector<Command> commands_;
    void registerCommands();
    void producerCommands();  // las de mezcla y partes que usa el asistente (ui/producer/producer_commands.cpp)
    bool runCommand(const std::string& line, std::string& result);

    // Exportacion.
    struct ExportUi {
        int range = 0;            // 0 proyecto, 1 loop, 2 clip seleccionado
        int format = 1;           // 0=16, 1=24, 2=float, 3/4=FLAC 16/24, 5=MP3 320, 6=MP3 V0, 7=MP3 192
        bool dither = true;
        int rate = 0;             // 0 = la del proyecto, 1 = 44,1 kHz, 2 = 48 kHz
        bool normalize = false;
        float normalizeDb = -1.0f;
        bool stems = false;
        bool stemsMaster = false; // las pistas por separado, pasadas por el máster
        char fileName[256] = "";
        bool running = false;
        bool waiting = false;            // falta audio por cargar o calcular: empieza sola en cuanto este
        std::vector<std::string> lacks;  // lo que no se encuentra y va en silencio
        std::shared_ptr<ExportProgress> progress;
        std::vector<ExportResult> results;
        uint64_t of = 0;                 // y el paso en el que estaba la canción: si ha cambiado, lo comprobado ya no es lo que hay
    } export_;
    bool askExportQuit_ = false, exportQuit_ = false;  // cerrar con una exportacion en marcha: preguntar; y ya ha dicho que si
    void startExport();
    std::string exportSize(double tail) const;

    // Preescucha del navegador.
    void previewFile(const std::string& path);
    void stopPreview();
    // La de un audio que ya esta en memoria. 'tag' es lo que queda en previewPath_; 'from' (0..1), por donde empieza.
    void previewBuffer(AudioBufferPtr buffer, const std::string& tag, bool loop, double from = 0);
    std::string previewPath_;

    // Destino de soltado (lo actualiza la Playlist mientras el raton esta encima).
    std::string dropTrack_;
    int64_t dropPos_ = -1;
    double dropTime_ = -10;
    // Donde se ha soltado algo: se mira que hay debajo dos fotogramas despues, con el raton ya en su sitio. Uno por cada vez que se
    // suelta: en el navegador los archivos pueden llegar despues de haber soltado otros.
    struct DropAim {
        int drop = 0, frames = 0;
        bool known = false, voice = false;
        std::string track;
        int64_t at = -1;
        std::vector<std::string> files;  // los que esperan
    };
    std::vector<DropAim> aims_;
    int songNo_ = 1;  // cambia con cada cancion que se abre, se crea o se cierra

    // De la vez anterior, si quedo algo sin guardar: la copia automatica y la toma que se estaba grabando.
    recovery::Desk desk_;
    recovery::Copy recovery_;
    recovery::Take lostTake_;
    bool fromPending_ = false;  // la cancion abierta es la recuperada: lo apartado se borra cuando este a salvo
    bool takeAway_ = false;     // menos la nota de una toma cuyo disco no esta puesto: esa espera
    void pendingSafe();
    std::string pendingIni_;
    std::string iniPath_;

    // Revisiones (REV01, REV02...) dentro de la carpeta del proyecto.
    std::string createRevision(const std::string& label, std::string& error);
    std::vector<std::string> listRevisions() const;
    bool restoreRevision(const std::string& file, std::string& error);
    std::string projectDir() const;

    // Paleta de comandos.
    char paletteQuery_[256] = "";
    std::string paletteResult_;
    // Buscador de ordenes: fila elegida, orden que espera un valor (-1 = ninguna) y las ultimas usadas.
    int paletteSel_ = 0, paletteAsk_ = -1;
    bool paletteFailed_ = false, paletteFocus_ = false;
    bool paletteOpen_ = false, paletteEnd_ = false;  // a la vista; y se ha escrito antes de que el cuadro tuviera el teclado
    std::vector<std::string> paletteRecent_;

    // Entrada de ruta manual (cuando no hay dialogo nativo).
    std::function<void(const std::string&)> pathPromptCallback_;
    bool pathPromptName_ = false;  // se pide un nombre y no una ruta
    std::string pathPromptTitle_;
    char pathPromptBuf_[1024] = "";

    // Navegador.
    std::string browseDir_;
    std::vector<DirEntry> browseEntries_;
    std::string browseError_;
    char browseFilter_[128] = "";
    std::map<std::string, MediaInfo> probeCache_;
    void browseTo(const std::string& dir);


    // Voice Lab: motor de conversion de voz (fase 5). El progreso lo escribe
    // el hilo del trabajo y lo lee la interfaz (protegido por 'm').
    struct VoiceProgress {
        std::mutex m;
        int step = 0;
        std::string text, line;
        double frac = 0.0;
    };
    struct VoiceLab {
        struct Manner {
            std::string model;       // la voz a la que se le está mirando cómo canta; vacío: a ninguna
            std::shared_ptr<std::atomic<double>> value = std::make_shared<std::atomic<double>>(0.0);
        } manner;
        voice::Paths paths;
        bool pathsReady = false;
        voice::InstallState install;
        bool front = false;        // ponerse delante: puede estar escondido detras de la pestaña de la Playlist
        bool installRead = false;
        bool pythonChecked = false, pythonChecking = false;
        voice::PythonFound python;
        bool installing = false, converting = false;
        std::shared_ptr<VoiceProgress> prog;
        std::shared_ptr<std::atomic<bool>> cancel;
        bool confirmInstall = false, confirmUninstall = false;
        bool hasCard = false;       // hay una NVIDIA que sirve (se mira al leer el motor instalado)
        bool cardAfterPause = false;  // en cuanto se pause el entrenamiento, poner el motor de la tarjeta
        bool goOnAfter = false;       // y al acabar, seguir entrenando solo
        bool wantInstall = false;   // se ha pedido desde otra pestaña: en cuanto se sepa si hay Python, se enseña qué se baja
        bool flavorChosen = false;  // ya se ha decidido si el de la tarjeta o el del procesador
        std::string afterInstall;   // pestaña a la que volver al acabar
        std::string installError;
        // Biblioteca: una ficha por voz (de quien es, permiso, registro y lo que ha leido el motor).
        std::vector<voice::VoiceCard> voices;
        bool voicesListed = false;
        std::string model;  // ruta UTF-8 de la voz elegida ("" = ninguna)
        std::set<std::string> inspecting;
        struct RightsForm {
            bool open = false, confirmed = false, thenConvert = false;
            std::string path, document, message, error;   // el permiso: un archivo, o el mensaje pegado
            bool fresh = false;                          // cambiar el que ya hay por un mensaje
            int basis = -1;  // 0 mi voz, 1 permiso por escrito, 2 licencia abierta
            char owner[96] = "", note[200] = "";
        } rights;
        std::vector<std::string> rightsNext;   // voces que esperan su turno para esa ventana
        std::string forget;  // voz que se quiere quitar de la biblioteca (pide confirmacion)
        voice::ConvertParams params;
        int scope = 0;       // 0 = el clip elegido, 1 = la pista entera
        bool fine = false;   // ajustes finos a la vista
        std::string lastError, wantTab;
        // Registro de la toma (comando "pitch"), para explicar el tono antes de convertir.
        voice::PitchReport pitch;
        std::string pitchFor;  // voz y clips a los que corresponde
        bool pitchBusy = false;
        // Prueba rapida: la misma frase con varios estilos.
        struct Trial {
            std::string label, file;
            voice::ConvertParams params;
            double transpose = 0;
            AudioBufferPtr audio;
        };
        std::vector<Trial> trials;  // el primero es la toma original
        std::string trialFor;
        int trialOn = -1;
        bool trying = false;
        std::string abOriginal, abConverted;  // pistas de la ultima conversion
        std::map<std::string, std::string> madeFrom;  // clip convertido -> su toma original
        // 1.1: hardware segun el motor (comando "hw") y tipo de motor elegido al instalar.
        voice::HwInfo hw;
        bool hwChecking = false, hwChecked = false;
        bool installCuda = false;
    } vl_;
    void voiceDetectHw();
    // 1.0.1: informe de diagnostico (SURGE_WINDOWS_DIAGNOSTICS.txt) con autopruebas reales.
    void exportDiagnostics();
    bool diagRunning_ = false;
    std::vector<GpuAdapter> gpus_;
    bool gpusListed_ = false;
    voice::ComputePrefs voiceCompute();   // lo pide cada trabajo de voz al empezar: si la IA de música tiene la tarjeta, la suelta y sigue luego
    void voiceEnsurePaths();
    void voiceRefreshInstall();
    void voiceCheckPython();
    void voiceStartInstall();
    void voiceInspect(const std::string& model);
    // Biblioteca de voces.
    void voiceRefreshLibrary();
    // Voz recién entrenada: guarda con ella una muestra, de quién es y su permiso, y la deja elegida.
    void voiceKeep(const fs::path& out, const voice::Training& from, voice::VoiceRights rights, const fs::path& sample, bool choose = true);
    void voiceSelect(const std::string& model);
    void voiceAddFile(const std::string& path);
    void voiceAskRights(const std::string& model, bool thenConvert = false);
    bool voiceSaveCard(const voice::VoiceCard& card);
    // Clips que se van a convertir (el elegido o los de su pista) con el audio tal como suena.
    struct VoiceTake {
        std::string clipId, name;
        AudioBufferPtr buffer;
        int64_t offset = 0, length = 0;
    };
    std::vector<VoiceTake> voiceTakes() const;
    voice::ConvertParams voiceParams() const;  // los de la ventana, completados con los datos de la voz
    void voiceReadPitch();
    void voiceTry();                    // prueba de unos segundos con cada estilo
    void voiceTryListen(int index);     // -1 = parar; cambia de version sin volver al principio
    void voiceStartConvert();
    void voiceToggleAB();

    // ---- Audio desde enlaces ----
    // Herramientas para bajar audio de enlaces: las mismas en todo el programa.
    struct LinksTools {
        links::Tools now;
        std::string error;
        bool checking = false, installing = false, askUpdate = false;
        std::shared_ptr<VoiceProgress> prog;  // instalación
    } lt_;
    // Una lista de enlaces: la de su ventana (lk_) y la de «Entrenar una voz» (va_.links).
    struct LinksUi {
        links::List list;
        links::Rights rights;
        std::string text;        // lo que se está pegando
        std::string error;
        int batch = 0, looking = 0;
        bool getting = false, wantMp3 = false;
        // Lo que cuenta el trabajador (hilo del trabajo) y aún no se ha pasado a la lista (hilo de la interfaz).
        struct Inbox {
            std::mutex m;
            std::vector<std::pair<std::string, nlohmann::json>> events;
        };
        std::shared_ptr<Inbox> inbox = std::make_shared<Inbox>();
        std::string stopFile;    // archivo con el que se pide parar
        double stopAt = -1;      // cuándo se pidió parar todo (-1 = no)
        float footH = 0;         // alto de lo que va bajo la lista
        std::shared_ptr<std::atomic<bool>> kill;
        std::set<std::string> toMp3;  // enlaces que se están pasando a MP3
        std::string take;        // cambio pendiente de la lista: "-id" quitar, "id" añadir los vídeos marcados
        std::set<std::string> gone;  // cancelados uno a uno: en cuanto paren, fuera de la lista (si no, volverían a bajarse al seguir)
    } lk_;
    bool showLinks_ = false;
    std::string linksFolder() const;
    void linksCheck(bool online = false);
    void linksInstall(bool update);
    void linksLook(LinksUi& lk);                       // mira los enlaces pegados
    void linksGet(LinksUi& lk, const std::vector<std::string>& ids);
    void linksCancel(LinksUi& lk, const std::string& id);  // "" = todo
    void linksToMp3(LinksUi& lk, const std::string& id);
    void linksTick(LinksUi& lk);                       // cada fotograma: lo que ha llegado del trabajador
    void linksTake(LinksUi& lk);                       // aplica el cambio pendiente de la lista

    // ---- Entrenar una voz de principio a fin (ui/voice_lab/voice_auto_panel.cpp) ----
    struct VoiceAuto {
        enum class Run { None, Links, Plan, Train };  // Links: antes se bajan los vídeos pendientes
        bool manual = false;     // se está usando el modo manual (voice_train_panel.cpp)
        voice::AutoDraft draft;
        LinksUi links;           // enlaces pegados que aún no se han bajado
        bool pasting = false;    // caja para pegar enlaces a la vista
        voice::Training cur;     // carpeta del entrenamiento, desde que se empieza
        bool hasCur = false;
        std::string document;    // permiso elegido que aún no se ha copiado
        std::string message;     // o el mensaje donde lo da, pegado
        std::string before;      // el que ya estaba guardado, por si al final se deja ese
        std::map<std::string, std::pair<AudioBufferPtr, std::pair<int64_t, int64_t>>> clips;  // clips aún sin escribir: audio, principio y largo
        std::vector<voice::AutoQuality> times = voice::autoQualities();
        Run run = Run::None, next = Run::None;  // next: lo que toca cuando acaben de bajar los vídeos
        voice::AutoStatus status;
        voice::AutoQuestion ask;
        nlohmann::json answer;   // respuesta para la próxima vez
        voice::AutoDone done;
        Run startWhenKnown = Run::None;  // se ha dado a empezar y falta saber si las herramientas de enlaces están puestas
        voice::AutoState disk;   // lo que hay hecho en su carpeta
        bool restart = false;    // la persona prefiere empezar otra vez, con lo añadido
        bool goBack = false;     // lo había pedido, y prefiere seguir la que estaba a medias
        bool offered = false;    // ya se ha abierto sola la que estaba a medias
        bool withoutLinks = false;  // ... o seguir sin los enlaces que no se pueden bajar ahora
        bool finished = false, paused = false, confirmNew = false;
        std::string error, statusWas;   // cómo estaba antes de lanzarlo
        double pauseAt = -1;     // cuándo se pidió la pausa (-1 = no)
        double hoverAt = -1;     // última vez que el ratón estuvo encima: lo que se suelte va aquí
        struct Inbox {
            std::mutex m;
            std::vector<nlohmann::json> events;
        };
        std::shared_ptr<Inbox> inbox = std::make_shared<Inbox>();
        std::shared_ptr<std::atomic<bool>> stop, alive;
    } va_;
    bool voiceTrainingNow() const { return vt_.busy == "train" || va_.run != VoiceAuto::Run::None; }
    bool voiceOnlyCpu() const;                         // hay una NVIDIA que sirve, y el motor puesto es el del procesador
    void voiceAskCard();                               // poner el suyo; si se está entrenando, se pausa antes
    bool voiceEngineMissing() const { return !vl_.installing && (!vl_.install.installed || vl_.install.outdated); }
    void voiceAskInstall(const char* after);           // instalar el motor desde cualquier pestaña, y volver a ella
    std::string voiceAutoBlocked() const;               // por qué no se puede empezar ahora, o vacío
    void voiceAutoNew();
    void voiceAutoOpen(const std::string& dirUtf8);
    void voiceAutoAddFiles(const std::vector<std::string>& files);
    void voiceAutoAddClips(bool wholeTrack);
    void voiceAutoDrop(const std::vector<std::string>& files);  // soltados encima: audio o el permiso
    void voiceAutoAddLinks(const std::vector<const links::Link*>& list);  // vídeos ya bajados, desde «Audio desde enlaces»
    void voiceAutoStart(bool planOnly);
    void voiceAutoAnswer(const nlohmann::json& answer);
    bool voiceCanLearnManner(const std::string& model);   // se entrenó aquí, y antes de que se mirara cómo canta la persona
    void voiceLearnManner(const std::string& model);   // mirárselo, sin entrenarla otra vez. No toca lo que haya abierto en «Entrenar»
    void voiceAutoPause();
    void voiceAutoTick();
    void voiceAutoShutdown();
    void voiceCall(const std::string& what, const char* button, unsigned color);   // aviso que espera, con el icono parpadeando
    void voiceGoOn(bool goOn, const std::string& why);
    bool voiceBestSeparator() const { return settings_.voiceSeparator != "light"; }
    bool voiceSeparatorReady() const { return voiceBestSeparator() ? voice::vocalsModelsPresent(vl_.paths) : voice::stemsModelPresent(vl_.paths); }
    void voiceSetSeparator(bool best);                  // y se recuerda para las demás voces
    void voiceAutoLook();                               // vuelve a mirar qué hay hecho en su carpeta
    bool voiceAutoSave();                               // apunta lo elegido en entrenamiento.json

    // Voice Lab: entrenamiento (fase 6). El hilo del trabajo escribe en
    // 'VoiceTrainProgress' (protegido por 'm') y la interfaz lo lee.
    struct VoiceTrainProgress {
        std::mutex m;
        std::string stage, device;
        double frac = 0.0;
        voice::TrainStep step;
        bool hasStep = false;
        std::vector<float> stepMel;              // perdida mel de los ultimos pasos
        std::vector<nlohmann::json> newEpochs;   // epocas terminadas que aun no se han guardado
    };
    struct VoiceTrain {
        bool listed = false;
        std::vector<voice::Training> list;
        voice::Training cur;
        bool hasCur = false;
        bool newForm = false;
        char newName[96] = "Mi voz";
        char newCreator[96] = "";
        int newRate = 0;      // 0 = 40k, 1 = 48k, 2 = 32k
        int newConsent = -1;  // 0 = mi voz, 1 = autorizacion expresa
        bool newConfirm = false;
        bool selectTab = false;  // abrir la pestana Entrenar en el siguiente fotograma
        std::string busy;     // "", "sources", "dataset", "train", "export"
        std::shared_ptr<VoiceTrainProgress> prog;
        std::shared_ptr<std::atomic<bool>> cancel, running;
        bool pauseRequested = false;
        voice::TrainParams params;
        std::string lastError;
        bool confirmRestart = false, confirmStop = false;
    } vt_;
    void voiceTrainRefresh();
    void voiceTrainSelect(const std::string& dirUtf8);
    void voiceTrainCreate();
    void voiceTrainAddClips(bool wholeTrack);
    void voiceTrainAddFiles(const std::vector<std::string>& files);
    void voiceTrainRemoveSource(const std::string& pathUtf8);
    void voiceTrainDataset();
    void voiceTrainStart(bool resume);
    void voiceTrainPause();
    void voiceTrainExport();
    void voiceTrainShutdown();
    void voiceTrainDrainEpochs();

    // SURGE TUNE (fase 7): editor de afinacion nota a nota de un clip. El audio afinado
    // se calcula en segundo plano a partir de los datos del clip (ver tuneEnsureRendered).
    struct TuneUi {
        int session = 0;                 // cambia al cerrar el proyecto (descarta trabajos viejos)
        std::string clipId;              // clip abierto en el editor
        // Analisis en cache: region [anOffset, anOffset + anLength) del medio anMedia.
        std::string anMedia;
        int64_t anOffset = 0, anLength = 0;
        std::shared_ptr<const pitch::Track> track;
        std::vector<pitch::Note> detected;
        pitch::KeyGuess keyGuess;
        bool analyzing = false;
        std::shared_ptr<std::atomic<float>> anProgress;
        std::string error;
        ClipTune draft;                  // datos de un clip aun sin afinar
        ClipTune work;                   // lo que muestra el editor (copia mientras se arrastra)
        bool interacting = false;
        std::set<int> sel;               // notas elegidas (indices)
        // Vista: segundos de la region y notas MIDI.
        double viewStart = 0, secPerPx = 0.01;
        float topMidi = 72, rowH = 14;
        bool fitPending = true;
        // Arrastre de notas.
        bool dragging = false;
        float dragStartY = 0;
        std::vector<float> dragOrig;
        // Curva corregida en cache.
        std::string curveKey;
        std::vector<float> curve;
        // Calculo de versiones afinadas.
        DerivedAudio audio;
    } tune_;
    bool showTune_ = false, tuneFocused_ = false;
    void tuneOpen(const std::string& clipId, bool show = true);
    void tuneAnalyze();
    void tuneEnsureRendered();        // cada fotograma
    void tuneReset();                 // al cerrar el proyecto
    // Aplica 'next' al clip abierto (deshacer incluido). 'label' para el historial.
    void tuneCommit(const ClipTune& next, const std::string& label);

    // Restauracion (fase 8): ruido, clics, zumbido y saturacion de un clip. Como TUNE, el
    // audio restaurado se calcula en segundo plano desde los ajustes guardados en el clip.
    struct RestoreUi {
        int session = 0;
        std::string clipId;
        ClipRestore draft;      // ajustes de la ventana (se aplican con el boton)
        bool detecting = false;
        DerivedAudio audio;
        std::map<std::string, restore::Report> reports;  // por medio restaurado
    } restore_;
    bool showRestore_ = false;
    void restoreSet(const std::string& clipId, ClipRestore d);   // estos ajustes, sin paso de deshacer
    bool restoring() const;                                      // queda alguno por calcular

    // Audio calculado (afinado, restaurado, estirado): ver ui/media/derived_audio.h.
    DerivedAudio stretch_;
    // true si el audio pedido ya esta; si no, lo pone a calcular (una vez) y devuelve false.
    bool derivedReady(DerivedAudio& d, struct DerivedRequest q);  // ui/media/derived_request.h
    // Al guardar: escribe en disco lo que aun esta solo en memoria (lo calculado que se usa y las tomas que no cupieron). Devuelve
    // las tomas que siguen sin caber.
    void derivedFlushPending(const std::string& projectDir);
    std::vector<std::string> bringMediaBack(const std::string& projectDir, std::string& why);  // lo que solo esta en la memoria; devuelve lo que no se ha podido escribir
    void stretchEnsureRendered();                             // cada fotograma

    // Letras (fase 8): editor, sincronizacion y apuntador.
    struct LyricsUi {
        std::string buf, bufFrom;  // texto del editor y de que version del proyecto salio
        std::string put;           // lo ultimo de 'buf' que ya esta en la cancion
        bool editing = false;
        int markIdx = 0;           // siguiente verso a marcar
        double pickedAt = -1000;   // web: el archivo que llegue ahora lo ha pedido este panel
        float promptScale = 1.6f;
    } lyr_;
    bool showLyrics_ = false, showPrompter_ = false;
    void lyricsImport();
    void lyricsImportFile(const std::string& pathUtf8, bool here = false);  // 'here': pedido desde el panel Letras
    void lyricsExport(bool lrc);
    // Separacion de pistas (fase 8): Demucs local en el motor de Voice Lab.
    struct StemsUi {
        std::string clipId, runClip, lastError, lastSource;
        bool twoStems = false, running = false;
        std::shared_ptr<VoiceProgress> prog;
        std::shared_ptr<std::atomic<bool>> cancel;
        std::vector<std::string> lastTracks;
    } stems_;
    bool showStems_ = false;
    void stemsOpen(const std::string& clipId);
    void stemsStart();
    void restoreOpen(const std::string& clipId, bool show = true);
    void restoreApply();
    void restoreEnsureRendered();  // cada fotograma
    void restoreReset();           // al cerrar el proyecto

private:
public:
    // ---- Instrumentos y piano roll (fase 9) ----
    struct PianoUi {
        std::string clipId;
        std::vector<int> sel;      // indices en clip.notes
        int grid = 2;              // indice de la rejilla (1/16)
        int64_t noteLen = 0;       // duracion de las notas nuevas (0 = una celda)
        int lastVel = 100;
        double viewStart = 0;      // muestra (linea temporal) en el borde izquierdo
        double spp = 0;            // muestras por pixel (0 = ajustar al abrir)
        float keyH = 14;           // pixeles logicos por semitono
        float scrollY = -1;        // -1 = centrar en las notas
        bool keyboard = true;      // el teclado del ordenador toca notas
        int octave = 3;            // octava de la fila Z..M (Do3 = 48); Q..U una mas
        bool recordNotes = false;  // grabar lo que se toca mientras se reproduce
        std::vector<MidiNote> clipboard;  // notas copiadas (inicio relativo a la primera)
        std::map<int, int64_t> held;      // nota tocada -> posicion de la linea temporal al pulsarla
        int mouseNote = -1;               // nota que suena al pulsar el teclado de la izquierda
        bool focusWin = false;
        // Con el dedo: las teclas en la pantalla, la fuerza de cada nota a la vista y el alto de las filas.
        bool touchKeys = false, touchLane = false;
        float touchKeyH = 26;
    } piano_;
    bool showPianoRoll_ = false, pianoFocused_ = false;
    std::string pendingSampleTrack_;  // web: el proximo archivo elegido va a esta pista (o a este Sampler)
    void pianoOpen(const std::string& clipId);
    void togglePianoRoll();  // con las notas de la pista elegida, si no hay ninguna abierta
    // Toca o suelta una nota en vivo en el instrumento de la pista.
    void liveNote(const std::string& trackId, bool on, int pitch, float velocity);
    std::string addInstrumentTrack(InstrumentType type, const InstrumentPreset* sound = nullptr);
    void instrumentMenu();  // las entradas del menu: cada instrumento con sus sonidos
    // Pantalla de inicio (1.4): proyecto nuevo sin titulo con una plantilla (services/projects/templates.h).
    // 'k' es templates::Kind. En un proyecto que ya tiene pistas no hace nada y devuelve false.
    bool startFromTemplate(int k, std::string& error);
    // Aviso de versiones nuevas (1.9): opcional, desactivado por defecto; nunca descarga ni instala.
    struct UpdateUi {
        bool running = false, newer = false, bootChecked = false;
        std::string status, page, version;
    } upd_;
    void checkUpdates(bool manual);
    void drawUpdateMenu();
    std::string newMidiClip(const std::string& trackId, int64_t pos);
    void importMidiDialog();
    void importMidiFile(const std::string& path);
    void importMidi(const smf::File& f, const std::string& name, int64_t at = -1);  // at < 0: en el compas del cursor
    // Un clip; si no, una pista; si tampoco, todas las pistas de instrumento.
    void exportMidi(const std::string& clipId, const std::string& trackId = "");
    void loadSamplerSample(const std::string& trackId);

    // ---- Mastering automatico (fase 10) ----
    struct MasterUi {
        int preset = 0;
        float ceilingDb = -1.0f;
        bool tonal = true, glue = true, running = false;
        bool tell = false;   // lo ha pedido el asistente: el resultado se cuenta en su conversación
        std::string error;
        std::shared_ptr<std::atomic<double>> progress;
        std::shared_ptr<std::atomic<bool>> cancel;
    } master_;
    bool showMaster_ = false;
    // ---- Voz inteligente (1.2): analisis de la toma y cadena propuesta (ui/vocal/vocal_panel.cpp) ----
    struct VocalUi {
        std::string trackId;   // pista elegida en la ventana
        int style = 1;         // vocal::Style (Pop)
        bool autotune = false, gate = true, replace = true;
        bool running = false;
        bool replanning = false, replan = false;  // solo se rehace la cadena; y hay que rehacerla otra vez: han cambiado las opciones
        bool fromCommand = false;  // el resultado se cuenta en SURGE PRODUCER
        bool applyWhenReady = false;
        std::string error;
        std::string analyzedTrack;
        std::shared_ptr<vocal::Report> report;
        std::shared_ptr<vocal::ChainPlan> plan;
        std::shared_ptr<AudioBuffer> raw;  // toma analizada (para simular otra cadena sin volver a renderizar)
        std::string appliedTrack;
        std::vector<std::string> appliedIds;  // efectos puestos por la ultima cadena (escucha A/B)
        std::shared_ptr<std::atomic<double>> progress;
        std::shared_ptr<std::atomic<bool>> cancel;
        // Dobles y armonias
        bool partOn[int(vocal::PartKind::Count)] = {true, true, true, false, false, false};
        int partsKey = -1;  // -1: detectar en la toma; 0..11 = Do..Si
        int partsMinor = 1;
        bool partsRunning = false, partsFromCommand = false;
        std::string partsError;
        std::vector<std::string> partsNotes, partsTracks;
        std::shared_ptr<std::atomic<double>> partsProgress;
        std::shared_ptr<std::atomic<bool>> partsCancel;
    } vocal_;
    bool showVocal_ = false;
    // Renderiza la toma (sin efectos) y la analiza; con plan, propone y comprueba la cadena; con apply, la pone.
    bool vocalStart(const std::string& trackId, bool withPlan, bool apply, std::string& error);
    // Solo vuelve a proponer la cadena (otro estilo) sobre la toma ya analizada.
    bool vocalReplan(std::string& error);
    // Dobles y armonias: renderiza la toma, crea las voces y las pone en pistas nuevas debajo (con deshacer).
    bool vocalPartsStart(const std::string& trackId, const std::vector<vocal::PartKind>& kinds, std::string& error);
    bool vocalApply(std::string& error);
    bool vocalBypassed() const;
    void vocalSetBypass(bool bypass);
    bool masteringStart(const std::string& presetKey, std::string& error);
    void masteringRemove();
    bool masteringBypassed() const;
    void masteringSetBypass(bool bypass);

    // ---- SURGE PRODUCER: el asistente (ui/producer) ----
    struct ProducerMsg {
        // Una propuesta: lo que va a hacer, haciéndose y hecha, en la misma tarjeta.
        enum class Card { None, Waiting, Running, Done, Stopped, Dropped };
        int id = 0;
        bool user = false;
        std::string text;
        std::vector<std::string> lines;     // en una tarjeta, un paso cada una
        int tone = 0;                       // de qué color va lo que dice: 0 normal; los demás, en producerSay
        std::string note;                   // en gris, debajo: "boz → voz"
        std::vector<std::string> warnings;  // lo que no se ha entendido o hay que mirar
        std::vector<lang::Option> options;  // botones: lo que se lee y lo que se pide al pulsarlos
        std::vector<std::function<void()>> acts;  // en una pregunta (producerQuestion), lo que hace cada uno
        Card card = Card::None;
        std::vector<char> ticks;            // cada paso: 0 por hacer, 1 hecho, 2 no se ha podido, 3 haciéndose
        uint64_t undoTop = 0;               // el último paso de deshacer que dejó; 0: nada que deshacer
        size_t undoSteps = 0;               // y cuántos son suyos: mezclar y masterizar son dos
        ear::Opinion opinion;               // lo que ha encontrado al escuchar la canción
        std::vector<uint64_t> fixed;        // de cada hallazgo, el paso de deshacer que lo arregló; 0: sin arreglar
        std::string project, topic;         // y de qué canción habla, y qué se había preguntado
        uint64_t heardTop = 0;              // el último paso de deshacer cuando la escuchó: si ahora es otro, la canción ha cambiado
        float width = 0, height = 0;        // lo que ocupó la última vez que se dibujó
    };
    struct ProducerUi {
        std::string input;
        std::vector<ProducerMsg> log;
        int lastId = 0;
        lang::Talk talk;                    // la conversación: «un poco más», «lo mismo en los coros»
        ProducerPlan pending;               // lo propuesto, a la espera de un sí
        std::string pendingRequest;
        bool hasPending = false;
        bool pendingFromModel = false;      // lo ha propuesto el modelo local: se pregunta siempre
        int card = 0;                       // la tarjeta de lo propuesto o de lo que se está haciendo
        std::vector<std::pair<ProducerStep, int>> queue;  // lo que queda por hacer, y su línea en la tarjeta
        bool running = false;               // haciendo lo que se ha pedido
        bool grouped = false;               // en un solo paso de deshacer
        std::string label;                  // cómo se llama ese paso
        uint64_t own = 0;                   // y cuál es: si el último es otro, lo ha puesto la persona mientras tanto
        bool landing = false;               // acaban los trabajos: lo que cambien es de quien los pidió
        bool failed = false;                // se ha parado: lo que quede no se hace
        bool missed = false;                // lo que se estaba esperando no ha salido
        int question = 0;                   // el mensaje que espera respuesta (producerQuestion); 0: ninguno
        bool waits = false;                 // el paso que se está haciendo ha preguntado algo: hasta que se conteste no hay nada hecho
        std::function<void()> choice;       // lo que ha contestado
        std::string whole;                  // un trabajo que va por tramos: su nombre...
        double from = 0, part = 1;          // ...y qué trozo de la barra es el de ahora
        int doing = -1;                     // la línea del paso que se está esperando
        bool inSong = false;                // si ya había una canción abierta: al abrirse una, sus ventanas se pondrían delante
        int front = 0;                      // fotogramas que le quedan para ponerse delante
        size_t undoBefore = 0;
        std::vector<std::string> later;     // lo pedido mientras tanto
        int heard = 0;                      // el mensaje de la última vez que la escuchó: solo ese se puede arreglar
        std::pair<int, int> fixing{0, 0};   // el mensaje y el hallazgo que se está arreglando (-1: todos)
        std::shared_ptr<ear::Opinion> before;  // cómo estaba antes de arreglarla, para decir qué ha cambiado
        bool stepping = false;              // ahora mismo se está haciendo uno de sus pasos
        bool autoRunning = false;           // midiendo pistas
        std::shared_ptr<std::atomic<bool>> cancel;
        bool focusInput = false;
        bool sendInput = false;             // Intro, sin estar dentro del cuadro
        bool hands = false;                 // se le está escribiendo: si abre otra ventana, lo que se teclee sigue siendo para él
        bool asked = false;                 // lo que hacía ha abierto la pregunta de los cambios sin guardar
        int scrollDown = 0;
        // Modelo de lenguaje en este ordenador (opcional)
        bool thinking = false;
        double thinkingSince = 0;
        std::shared_ptr<std::atomic<bool>> llmCancel;
        bool testing = false;
        std::string llmStatus;
        unsigned llmStatusColor = 0;
        std::vector<std::string> models;
    } producer_;
    bool showProducer_ = false;

    // ---- Composicion (1.7) ----
    struct ComposeUi {
        compose::Settings s;
        std::string projectKey;      // tonalidad del proyecto la ultima vez que se leyo
        char prog[160] = "I V vi IV";
        int preset = 0;              // -1 = escrita a mano
        bool part[int(compose::PartKind::Count)] = {true, true, true, true};
        bool replaceLast = false;    // sustituir las notas de lo ultimo generado en vez de anadir
        std::string trackId[int(compose::PartKind::Count)], lastClip[int(compose::PartKind::Count)];
        std::string error;
    } compose_;
    bool showCompose_ = false;
    // ---- Instrumentales a peticion (ui/beat/beat_panel.cpp) ----
    std::shared_ptr<BeatUi> bt_;
    bool showBeat_ = false;
    bool showMusicAi_ = false;       // «IA de música»: instalarla y elegir como toca
    void openBeat();  // abre la ventana, con un proyecto nuevo si no hay ninguno
    // ---- Canción desde la letra (lo demás, en ui/song) ----
    std::shared_ptr<SongUi> sg_;
    bool showSong_ = false;
    void openSong();
    void singWith(const std::string& model);   // y la canta esa voz
    void createBeat(const std::string& text);  // crea una, o cambia la que hay, con una frase
    bool fitPending_ = false;  // la Playlist debe ajustarse para que se vea la cancion entera
    void composeSync();  // tonalidad del proyecto -> ventana (si ha cambiado)
    // Una parte en la posicion del cursor (al principio de su compas), un paso de deshacer.
    bool composePart(compose::PartKind kind, std::string& error);
    // Las partes marcadas, todas en el mismo compas y en un solo paso de deshacer.
    bool composeAll(std::string& error);
    // ---- Edicion inteligente (1.8) ----
    struct SmartEditUi {
        bool silAuto = true;
        float silDb = -45.0f, silMinMs = 300.0f, silPreMs = 30.0f, silPostMs = 80.0f;
        float breathDb = -10.0f;
        float sens = 0.5f, minGapMs = 70.0f;
        float quantStrength = 1.0f;
        std::string guideTrack;
        float alignStrength = 1.0f, alignMaxMs = 120.0f;
        bool running = false, fromCommand = false;
        std::string runningWhat;
        std::shared_ptr<std::atomic<double>> progress;
        std::shared_ptr<std::atomic<bool>> cancel;
        std::string status;
        unsigned statusColor = 0;
        // Vista previa del clip principal
        std::string previewClip;
        int64_t previewLen = 0;
        std::vector<float> colMin, colMax;
        std::vector<smartedit::Range> sound, breaths;
        std::vector<int64_t> hits;
        float usedThr = 0.0f;
        bool breathsReady = false;
        // Acciones en segundo plano pedidas mientras otra seguia (un plan de PRODUCER): se hacen despues, en orden.
        std::vector<std::function<void()>> queue;
    } smart_;
    bool showSmartEdit_ = false;
    // Clips de audio a editar: los seleccionados (en ordenes de PRODUCER, solo los de la pista seleccionada) o
    // todos los de la pista seleccionada.
    std::vector<std::string> smartTargets(std::string& error) const;
    bool smartStripSilence(std::string& error, std::string& done);
    bool smartBreaths(float db, bool remove, std::string& error,
                      const std::vector<std::string>* ids = nullptr);  // en segundo plano
    bool smartSplit(bool quantize, std::string& error, std::string& done);
    bool smartTrimStart(std::string& error, std::string& done);
    bool smartAlign(const std::string& guideTrackId, std::string& error,
                    const std::vector<std::string>* ids = nullptr);  // en segundo plano
    void smartNext();  // siguiente accion de la cola
    void smartPreview(const std::string& clipId);
    int editGroup_ = 0;  // > 0: beginEdit no abre pasos nuevos (todo va al paso abierto)
    ProducerContext producerContext() const;
    void producerAsk(const std::string& request);
    void producerRules(const std::string& request);
    void producerAskModel(const std::string& request, const lang::Reply& rules);  // 'rules': lo que han entendido las reglas, por si no contesta
    void producerAnswer(const lang::Reply& r, const std::string& request, bool fromModel = false);
    void producerTestModel();
    // Una tarjeta con lo que va a hacer. 'now': sin preguntar.
    void producerPropose(const ProducerPlan& plan, const std::string& request, const std::string& text, std::vector<std::string> warnings, bool fromModel, bool now);
    void producerExecute();
    void producerDrop();   // no hacer lo propuesto
    void producerStop();
    void producerHalt();   // parar lo que está haciendo
    void producerMissed();       // un trabajo largo ha fallado o se ha cancelado: si era suyo, no sigue
    void producerCancelJobs();
    void producerLeave();        // se cambia de canción
    void producerLater();        // lo que se pidió mientras hacía otra cosa
    void producerBreak();        // se deshace con un plan a medias
    void producerTick();   // cada fotograma: sigue con lo que queda
    ProducerMsg* producerCard();
    void producerSay(const std::string& text, unsigned color, std::vector<std::string> lines = {});
    // Una pregunta con sus botones, en la conversación. Se contesta pulsando o escribiéndolo; el último botón es el de no hacer nada. Lo que
    // se estuviera haciendo se queda esperando.
    void producerQuestion(const std::string& text, std::vector<std::pair<std::string, std::function<void()>>> choices);
    bool producerAnswered(const std::string& said);   // si con eso contesta a la que hay
    void producerChoose(int id, int which);
    bool producerAutoStart(const std::string& preset, std::string& error);
    // Mide en segundo plano cada pista de 'planned' (sola, con sus efectos y el fader a 0 dB); un id vacío es la mezcla entera. 'done' recibe lo medido
    // en el hilo de la interfaz; si se cancela o se cambia de proyecto, no se le llama. false si no hay nada que medir.
    using Measured = std::map<std::string, LevelReport>;
    // Escuchar la canción y decir qué falla: "todo", "voz", "volumen", "recortes" o "movil". Y arreglarlo (ui/producer/producer_listen.cpp).
    bool producerListen(const std::string& topic, std::string& error);
    void producerFix(int id, int which, const std::vector<size_t>& only = {});
    void producerHeardNow();                             // al deshacer o rehacer, la lista que vale es la de como está ahora la canción
    bool producerTyped();                                // lo tecleado en este fotograma era para el asistente
    void producerFixed();
    bool producerDone(const ProducerMsg& m, size_t i) const;
    bool producerFixAsked(const std::string& request);   // «arréglalo», justo después de escucharla
    bool producerMeasure(const std::string& label, const Project& planned, const std::vector<std::string>& ids, std::function<void(const Measured&)> done);

    // Plugins VST3 encontrados (solo nombres y moduleinfo.json: nada se carga al buscar).
    std::vector<vst3::BundleInfo> vst3Bundles_;
    std::map<std::string, std::vector<vst3::ClassInfo>> vst3Classes_;
    bool vst3Scanned_ = false;

private:
    void drawDockspace();
    void drawTopBar();
    void fileMenu();
    void windowsMenu();
    void drawTempoControls(bool vertical);
    void tempoMenu();
    void signatureCombo();
    void keyCombo();
    void offerKey(const std::string& was);  // la tonalidad ha dejado de ser esa: ofrece llevar la musica a la nueva
    void snapCombo();
    void askSaveAs();
    int lastNarrow_ = -1;  // web: -1 sin decidir, 0 ancho, 1 estrecho
    // ---- El telefono (ui/mobile): una cosa a la vez ----
    void drawPhone();
    void drawPhoneHome();
    void phoneTopBar();
    void phoneTransport(ImVec2 at, ImVec2 size, bool slim);
    void phoneBars();                        // el transporte y la barra de abajo
    void phoneStart();                       // «Crear»
    void phoneMore();                        // «Más»
    void phoneSong();                        // la hoja del nombre: lo que se hace con la cancion entera
    void phoneTempo();                       // la del tiempo: tempo, compas, tono, iman y metronomo
    void phoneToasts();
public:
    void phoneStrip(const phone::Box& at);   // lo que se puede hacer con lo elegido en la Playlist. En una tableta, dentro de ella
private:
    bool* phoneTool();                       // la herramienta que se ve, o nada
    void phoneShow(bool* tool);              // abre esa, delante de las demas
    void phoneCloseTools();
    void drawSnapControl();
    void drawStatusBar();
    void drawHome();
    void drawToasts();
    void drawDialogs();
    void drawNewProjectDialog();
    void drawAudioSettings();
    void drawExportDialog();
    void drawMonitor();
    void drawAppearance();  // ui/fx/appearance_panel.cpp
    void drawCommandPalette();
    void drawHistoryPanel();
    void drawAbout();
    void drawFirstRun();
    void drawQuitConfirm();
    void drawPathPrompt();
    void drawProjectList();
    void drawSaveWorkspace();
    void handleShortcuts();
    void claimKeys();
    void updateMeters();
    void buildDefaultLayout(unsigned dockId, const std::string& workspace);
    std::vector<std::string> listWorkspaces() const;

    bool quitRequested_ = false, quitConfirmed_ = false;
    std::function<void()> leaveThen_;   // lo que espera a la respuesta de «Cambios sin guardar» (vacio: cerrar el programa)
    std::function<void()> leaveCancelled_;
    void drawFrame();
    void closeWindows();
    void showFront();
    bool toastsDrawn_ = false;
    double toastsSeen_ = 0;  // cuando se vieron por ultima vez
    int failures_ = 0, failLevel_ = 0, goodFrames_ = 0;  // fallos seguidos y lo que se ha hecho ya por ellos
    std::string testFail_;              // solo con SURGE_UI_CHECK: que fallo provocar en el fotograma siguiente
    bool fontRebuild_ = false;
    bool styleRebuild_ = false;  // tema/acento/contraste: solo colores (sin rehacer fuentes)
    std::chrono::steady_clock::time_point lastAutosave_;
    std::chrono::steady_clock::time_point startTime_;
    std::string lastWorkspace_ = "Produccion";
    char newProjName_[128] = "Nueva canción";
    char newProjDir_[1024] = "";
    int newProjRate_ = 1;      // 0=44100, 1=48000
    float newProjBpm_ = 120.0f;
    int newProjTs_[2] = {4, 4};
    char workspaceName_[64] = "Mi espacio";
    std::vector<AudioBufferPtr> previewKeep_;
};

// Medios en uso por el proyecto (incluidos originales y versiones afinadas o restauradas).
std::set<std::string> referencedMedia(const Project& p);

// Vistas (archivos separados).
void drawPlaylist(App& app);
void drawMixer(App& app);
void drawBrowser(App& app);
void drawInspector(App& app);
void drawVoiceLab(App& app);
void drawVoiceTrain(App& app);
void drawTune(App& app);
void drawRestore(App& app);
void drawStems(App& app);
void drawPianoRoll(App& app);
void drawInstrumentEditor(App& app, Track& t);
void drawLyrics(App& app);
void drawPrompter(App& app);
void drawFxEditor(App& app);
void drawMastering(App& app);
void drawVocal(App& app);
void drawProducer(App& app);
void drawCompose(App& app);
void drawSmartEdit(App& app);
// Plugins VST3 (ui/mixer/plugin_ui.cpp).
void drawPluginMenu(App& app, std::vector<Effect>& chain);
void drawPluginParams(App& app, Effect& e);
void resetPluginParams(App& app, Effect& e);
bool addPluginToChain(App& app, const std::string& owner, const std::string& path, const std::string& cls);
// Copia al proyecto el estado actual de los plugins cargados (antes de guardar o exportar).
void syncPluginStates(App& app);
// Lista de efectos de una cadena (mezclador e inspector).
// Los nombres que miniaudio pone en ingles, en cristiano.
inline const char* deviceLabel(const std::string& name) {
    return name == "Default Playback Device" ? "salida del sistema" : name == "Default Capture Device" ? "micrófono del sistema" : name.c_str();
}
// 'sendsOf': en el mezclador, el boton de añadir un envío va al lado del de efectos (debajo quedaria escondido).
void drawFxChain(App& app, std::vector<Effect>& chain, const char* id, bool compact, bool allowVocal, Track* sendsOf = nullptr);
// Salida y envios de una pista.
void drawTrackRouting(App& app, Track& t, bool compact);
void drawBusRouting(App& app, Bus& b, bool compact);
void drawLoudness(App& app);     // sonoridad y picos del master, en directo
void drawPhoneMixer(App& app);   // ui/mobile/phone_mixer.cpp
// Crea un bus vacio (0), con reverb (1) o con delay (2). Entre beginEdit/endEdit.
std::string createFxBus(App& app, int kind);

}  // namespace surge
