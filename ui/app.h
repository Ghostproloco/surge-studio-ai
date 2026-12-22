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
#include <atomic>
#include <set>
#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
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
#include "services/producer/producer.h"
#include "services/export/wav_writer.h"
#include "services/jobs/job_manager.h"
#include "services/plugins/vst3_host.h"
#include "services/library/file_index.h"
#include "services/restore/clip_restore.h"
#include "services/settings/settings.h"
#include "services/util/gpu_detect.h"
#include "services/vocal/vocal_analysis.h"
#include "services/vocal/vocal_parts.h"
#include "services/voice/voice_compute.h"
#include "services/voice/voice_engine.h"
#include "services/voice/voice_training.h"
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

struct Toast {
    std::string text;
    unsigned color;
    double until;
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
    void onDropFiles(const std::vector<std::string>& utf8Paths);
    // Pide cerrar; devuelve true si se puede cerrar ya (sin cambios pendientes).
    bool requestQuit();
    bool quitConfirmed() const { return quitConfirmed_; }
    bool isDirty() const { return hasProject_ && dirty_; }
    // Pantallas estrechas (movil): los dialogos ocupan el ancho y las etiquetas van encima del campo.
    bool narrowScreen() const { return ImGui::GetMainViewport()->WorkSize.x < 600 * uiScale(); }
    void labelGap(float x) const {
        if (!narrowScreen()) ImGui::SameLine(x * uiScale());
    }
    float dialogWidth(float w) const {
        return std::min(w * uiScale(), ImGui::GetMainViewport()->WorkSize.x - 16 * uiScale());
    }
    bool needsFontRebuild() const { return fontRebuild_; }
    void rebuildFonts();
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
    std::string selectedTrack_, selectedClip_;
    std::vector<std::string> multiSel_;
    edit::ClipClipboard clipboard_;
    // Submenu que funciona con el dedo: en pantallas estrechas o al usar tactil se
    // despliega dentro del mismo menu (los submenus flotantes no se abren bien al tocar).
    bool beginSubmenu(const char* label, bool enabled = true);
    void endSubmenu();
    std::vector<bool> submenuInline_;
    bool cancelClick_ = false;
    std::set<std::string> takeLanes_;  // pistas con los carriles de tomas abiertos (comping, solo interfaz)
    std::map<std::string, std::string> autoTarget_;  // parametro que muestra el carril de automatizacion ("" = volumen)
    std::string autoTargetOf(const std::string& trackId) const {
        auto it = autoTarget_.find(trackId);
        return it == autoTarget_.end() ? std::string() : it->second;
    }
    std::set<std::string> autoLanes_;  // pistas con la automatizacion de volumen visible (solo interfaz)  // pulsacion larga tactil: el clic izquierdo no cuenta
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
    bool showHistory_ = false, showVoiceLab_ = false, showMonitor_ = false, showAudioSettings_ = false;
    bool showExport_ = false, showNewProject_ = false, showCommandPalette_ = false, showAbout_ = false;
    bool showFirstRun_ = false, showSaveWorkspace_ = false, showPathPrompt_ = false;
    bool resetLayout_ = true;
    std::string pendingWorkspace_;
    // Pellizco de dos dedos (pantallas tactiles): factor de zoom pendiente y su centro.
    float pinchZoom_ = 1.0f;
    float pinchX_ = 0, pinchY_ = 0;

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
    // Avisos desde hilos de trabajo (p. ej. "notice" del motor de voz): se muestran en el siguiente fotograma.
    void postNotice(const std::string& text);
    std::mutex noticeM_;
    std::vector<std::string> pendingNotices_;
    void republish();                      // reconstruye y publica el grafo
    void beginEdit(const std::string& label);  // guarda estado para deshacer
    void endEdit();                        // marca sucio y republica
    void undo();
    void redo();

    void newProject(const std::string& name, const std::string& parentDir, int sampleRate, double bpm,
                    int tsNum, int tsDen);
    void newUntitledProject();
    bool openProject(const std::string& file);
    bool saveProject();
    bool saveProjectAs(const std::string& parentDir, const std::string& name);
    void closeProject();
    void autosaveTick();

    // Importa archivos en segundo plano. Si 'trackId' esta vacio crea una
    // pista por archivo. 'at' = posicion en muestras.
    void importFiles(const std::vector<std::string>& files, const std::string& trackId, int64_t at);
    void requestImportDialog();
    void requestOpenProject();
    bool showProjectList_ = false;

    void play();
    void pause();
    void stopTransport();
    void togglePlay();
    void seek(int64_t pos);
    void toggleLoop();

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

    int64_t snapPosition(int64_t pos) const;
    int64_t snapStep() const;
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
        bool loop = false;
        int64_t loopStart = 0, loopEnd = 0;
        bool punch = false;          // pinchazo: solo cambia [punchIn, punchOut)
        int64_t punchIn = 0, punchOut = 0;
        int64_t stopAt = -1;         // parada automatica tras el pinchazo (-1 = no)
        int64_t latency = 0;         // compensacion aplicada (muestras)
        bool latencyMeasured = false;
        std::vector<float> scratch;  // captura intercalada (inCh canales) aun sin repartir
    } rec_;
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
    void toggleRecord();
    bool startRecording();
    void recordTick();               // cada fotograma: vacia la captura, medidores, fin de toma
    void finishRecording();
    bool ensureInput();              // abre la entrada si hace falta; false si no hay
    std::string latencyKey() const;  // configuracion actual (la latencia medida solo vale para ella)
    int64_t latencyCompensation(bool& measured) const;
    void startLatencyMeasurement();
    std::string webMicState() const; // web: "", "pending", "ok" o "error: ..."
    void drawRecordingSection();
    bool needsContinuousFrames() const {
        return rec_.active || lat_.running || (showAudioSettings_ && engine_.inputActive()) ||
               engine_.inCountIn();
    }

    // Comandos internos (paleta Ctrl+K y futura API del asistente).
    std::vector<Command> commands_;
    void registerCommands();
    bool runCommand(const std::string& line, std::string& result);

    // Exportacion.
    struct ExportUi {
        int range = 0;            // 0 proyecto, 1 loop, 2 clip seleccionado
        int format = 1;           // 0=16, 1=24, 2=float, 3/4=FLAC 16/24, 5=MP3 320, 6=MP3 V0, 7=MP3 192
        bool dither = true;
        bool normalize = false;
        float normalizeDb = -1.0f;
        bool stems = false;
        char fileName[256] = "";
        bool running = false;
        std::shared_ptr<ExportProgress> progress;
        std::vector<ExportResult> results;
    } export_;
    void startExport();

    // Preescucha del navegador.
    void previewFile(const std::string& path);
    void stopPreview();
    std::string previewPath_;

    // Destino de soltado (lo actualiza la Playlist mientras el raton esta encima).
    std::string dropTrack_;
    int64_t dropPos_ = -1;
    double dropTime_ = -10;

    // Recuperacion tras cierre inesperado.
    std::string recoveryCandidate_;
    std::string recoveryOriginal_;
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

    // Entrada de ruta manual (cuando no hay dialogo nativo).
    std::function<void(const std::string&)> pathPromptCallback_;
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
        voice::Paths paths;
        bool pathsReady = false;
        voice::InstallState install;
        bool installRead = false;
        bool pythonChecked = false, pythonChecking = false;
        voice::PythonFound python;
        bool installing = false, converting = false;
        std::shared_ptr<VoiceProgress> prog;
        std::shared_ptr<std::atomic<bool>> cancel;
        bool confirmInstall = false, confirmUninstall = false;
        std::string installError;
        std::string model, index;  // rutas UTF-8 ("" = ninguno)
        std::map<std::string, nlohmann::json> inspect;  // por ruta de modelo
        std::set<std::string> inspecting;
        std::set<std::string> consent;  // modelos con permiso confirmado en esta sesion
        voice::ConvertParams params;
        std::string convClip, lastError;
        std::string abOriginal, abConverted;  // pistas de la ultima conversion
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
    voice::ComputePrefs voiceCompute() const;
    void voiceEnsurePaths();
    void voiceRefreshInstall();
    void voiceCheckPython();
    void voiceStartInstall();
    void voiceInspect(const std::string& model);
    void voiceStartConvert();
    void voiceToggleAB();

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
        std::set<std::string> rendering, failed, activateOnRender;
        std::deque<std::string> derivedOrder;  // del mas viejo al mas nuevo
        std::map<std::string, std::shared_ptr<std::atomic<float>>> renderProgress;
    } tune_;
    bool showTune_ = false, tuneFocused_ = false;
    void tuneOpen(const std::string& clipId, bool show = true);
    void tuneAnalyze();
    void tuneEnsureRendered();        // cada fotograma
    void tuneFlushPending(const std::string& projectDir);  // al guardar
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
        std::set<std::string> rendering, failed, activateOnRender;
        std::map<std::string, std::shared_ptr<std::atomic<float>>> renderProgress;
        std::map<std::string, restore::Report> reports;  // por medio restaurado
    } restore_;
    bool showRestore_ = false;

    // Letras (fase 8): editor, sincronizacion y apuntador.
    struct LyricsUi {
        std::string buf, bufFrom;  // texto del editor y de que version del proyecto salio
        bool editing = false;
        int markIdx = 0;           // siguiente verso a marcar
        float promptScale = 1.6f;
    } lyr_;
    bool showLyrics_ = false, showPrompter_ = false;
    void lyricsImport();
    void lyricsImportFile(const std::string& pathUtf8);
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
    } piano_;
    bool showPianoRoll_ = false, pianoFocused_ = false;
    std::string pendingSampleTrack_;  // web: la proxima muestra elegida va a este Sampler
    void pianoOpen(const std::string& clipId);
    // Toca o suelta una nota en vivo en el instrumento de la pista.
    void liveNote(const std::string& trackId, bool on, int pitch, float velocity);
    std::string addInstrumentTrack(InstrumentType type);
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
    // Un clip; si no, una pista; si tampoco, todas las pistas de instrumento.
    void exportMidi(const std::string& clipId, const std::string& trackId = "");
    void loadSamplerSample(const std::string& trackId);

    // ---- Mastering automatico (fase 10) ----
    struct MasterUi {
        int preset = 0;
        float ceilingDb = -1.0f;
        bool tonal = true, glue = true, running = false;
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

    // ---- SURGE PRODUCER (fase 10) ----
    struct ProducerMsg {
        bool user = false;
        std::string text;
        std::vector<std::string> lines;
        unsigned color = 0;
    };
    struct ProducerUi {
        char input[512] = "";
        std::vector<ProducerMsg> log;
        ProducerPlan pending;           // plan a la espera de confirmacion
        std::string pendingRequest;
        bool hasPending = false;
        bool confirm = true;            // pedir confirmacion antes de ejecutar
        std::vector<ProducerStep> queue; // pasos en ejecucion (esperan a los trabajos en segundo plano)
        bool grouped = false;           // un solo paso de deshacer para todo el plan
        bool autoRunning = false;       // mezcla automatica en marcha
        std::shared_ptr<std::atomic<double>> progress;
        std::shared_ptr<std::atomic<bool>> cancel;
        bool focusInput = false;
        bool scrollDown = false;
        // 1.6: modelo de lenguaje local.
        bool pendingFromModel = false;  // el plan pendiente lo ha propuesto el modelo (siempre se confirma)
        bool thinking = false;          // esperando al modelo
        double thinkingSince = 0;
        std::shared_ptr<std::atomic<bool>> llmCancel;
        bool testing = false;           // probando la conexion
        std::string llmStatus;
        unsigned llmStatusColor = 0;
        std::vector<std::string> models;
        char url[200] = "";
        char model[120] = "";
        bool fieldsLoaded = false;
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
    void producerAskRules(const std::string& request);
    void producerAskModel(const std::string& request);
    void producerShowPlan(const ProducerPlan& plan, const std::string& request, bool fromModel);
    void producerTestModel();
    void producerExecute();
    void producerTick();  // cada fotograma: avanza la cola
    void producerSay(const std::string& text, unsigned color, std::vector<std::string> lines = {});
    bool producerAutoStart(const std::string& preset, std::string& error);

    // Plugins VST3 encontrados (solo nombres y moduleinfo.json: nada se carga al buscar).
    std::vector<vst3::BundleInfo> vst3Bundles_;
    std::map<std::string, std::vector<vst3::ClassInfo>> vst3Classes_;
    bool vst3Scanned_ = false;

private:
    void drawDockspace();
    void drawTopBar();
    void drawTempoControls(bool vertical);
    int lastNarrow_ = -1;  // web: -1 sin decidir, 0 ancho, 1 estrecho
    void drawSnapControl();
    void drawStatusBar();
    void drawHome();
    void drawToasts();
    void drawDialogs();
    void drawNewProjectDialog();
    void drawAudioSettings();
    void drawExportDialog();
    void drawMonitor();
    void drawCommandPalette();
    void drawHistoryPanel();
    void drawAbout();
    void drawFirstRun();
    void drawQuitConfirm();
    void drawPathPrompt();
    void drawProjectList();
    void drawSaveWorkspace();
    void handleShortcuts();
    void updateMeters();
    void buildDefaultLayout(unsigned dockId, const std::string& workspace);
    std::vector<std::string> listWorkspaces() const;

    bool quitRequested_ = false, quitConfirmed_ = false;
    bool fontRebuild_ = false;
    bool styleRebuild_ = false;  // tema/acento/contraste: solo colores (sin rehacer fuentes)
    std::chrono::steady_clock::time_point lastAutosave_;
    std::chrono::steady_clock::time_point startTime_;
    std::string lastWorkspace_ = "Produccion";
    char newProjName_[128] = "Nueva cancion";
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
void drawFxChain(App& app, std::vector<Effect>& chain, const char* id, bool compact, bool allowVocal);
// Salida y envios de una pista.
void drawTrackRouting(App& app, Track& t, bool compact);
void drawBusRouting(App& app, Bus& b, bool compact);
// Crea un bus vacio (0), con reverb (1) o con delay (2). Entre beginEdit/endEdit.
std::string createFxBus(App& app, int kind);

}  // namespace surge
