#pragma once
// Motor de conversion de voz de Voice Lab (lado C++).
//
// La IA corre en un proceso de Python aparte (ai_worker/voice_worker.py)
// dentro de un entorno virtual propio, instalado SOLO cuando la persona lo
// confirma. Un fallo del trabajador nunca tumba la DAW. Comunicacion: una
// peticion JSON en un archivo y eventos JSON linea a linea por la salida.
//
// Este modulo no dibuja nada: la interfaz (ui/voice_lab) lo llama desde
// trabajos en segundo plano y le pasa la funcion que lanza procesos.

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "engine/audio/audio_buffer.h"
#include "json.hpp"
#include "services/util/paths.h"
#include "services/voice/voice_library.h"

namespace surge::voice {

// Lanza un proceso y entrega su salida linea a linea (ver
// platform::runProcessStreaming). Devuelve false si no se pudo lanzar.
using ProcessRunner = std::function<bool(const std::vector<std::string>& args,
                                         const std::function<void(const std::string&)>& onLine,
                                         const std::atomic<bool>* cancel, int& exitCode, int timeoutMs)>;

constexpr int kPyMinMinor = 12;  // Python 3.12 .. 3.14 (versiones con paquetes fijados para Windows)
constexpr int kPyMaxMinor = 14;

struct Paths {
    fs::path root;          // carpeta de datos del motor
    fs::path env;           // entorno virtual
    fs::path base;          // modelos base (HuBERT, RMVPE)
    fs::path tmp;           // peticiones y audio temporal
    fs::path worker;        // ai_worker/voice_worker.py
    fs::path requirements;  // ai_worker/requirements.txt
    std::string who = "motor de voz";  // para los mensajes: el motor de musica usa esto mismo con sus carpetas
    fs::path marker() const { return root / "engine.json"; }
};
// 'dataRoot': carpeta de datos local del usuario; 'appDir': carpeta del programa.
Paths makePaths(const fs::path& dataRoot, const fs::path& appDir);
fs::path envPython(const Paths& p);

// "Python 3.13.1" -> 3, 13. false si no se reconoce.
bool parsePythonVersion(const std::string& text, int& major, int& minor);

using LineSink = std::function<void(const std::string& line)>;

struct PythonFound {
    bool ok = false;
    std::vector<std::string> cmd;  // p. ej. {"py", "-3.13"} o {"python3"}
    std::string version;
    std::string error;
    // No hay ninguno que sirva, pero SURGE puede traer el suyo (Windows): se hace al instalar, y deja en 'exe' donde ha quedado.
    std::function<bool(const LineSink& onLine, const std::atomic<bool>* cancel, std::string& error, fs::path& exe)> fetch;
    bool usable() const { return ok || fetch != nullptr; }
};
// Busca uno entre 3.12 y 3.14: el que ya haya traido SURGE a 'dataRoot' (la carpeta donde van los motores) o el del sistema.
PythonFound findPython(const ProcessRunner& run, const fs::path& dataRoot = {});

// Evento de la salida del trabajador.
struct WorkerEvent {
    std::string event;  // progress | step | epoch | result | error
    std::string stage;
    std::string message;
    double value = 0.0;
    nlohmann::json data;
};
bool parseWorkerLine(const std::string& line, WorkerEvent& out);

struct WorkerResult {
    bool ok = false;
    bool cancelled = false;
    nlohmann::json result = nlohmann::json::object();  // vacio si ha fallado, pero siempre se le puede preguntar
    std::string error;
    std::string log;  // ultimas lineas que no eran eventos (para diagnostico)
};
// 'onProgress' recibe todos los eventos salvo result y error.
WorkerResult runWorker(const Paths& p, const ProcessRunner& run, const std::string& command,
                       const nlohmann::json& request, const std::function<void(const WorkerEvent&)>& onProgress,
                       const std::atomic<bool>* cancel, int timeoutMs = 0);

// Estado de la instalacion (lee engine.json; no lanza procesos).
struct InstallState {
    bool installed = false;
    bool outdated = false;  // instalado con otra lista de paquetes: hay que reinstalar
    std::string torch, device, python;
    std::string flavor = "cpu";  // cpu | cuda (desde la 1.1; los motores anteriores son "cpu")
};
InstallState readInstallState(const Paths& p);

// Crea el entorno de Python aislado si aún no está, trayendo antes Python si hace falta. Lo usan los dos motores y las herramientas de enlaces.
bool ensureEnv(const Paths& p, const PythonFound& py, const ProcessRunner& run, const LineSink& onLine,
               const std::atomic<bool>* cancel, std::string& error);
// Instala paquetes en ese entorno: 'args' es lo que se le pasa a su Python ("-m", "pip", "install"...).
bool runEnvPython(const Paths& p, const ProcessRunner& run, const std::vector<std::string>& args, const LineSink& onLine,
                  const std::atomic<bool>* cancel, std::string& error);

// Lo que lleva bajado pip ("Progress 123 of 456", en bytes), sumando los paquetes anteriores.
class PipMeter {
public:
    explicit PipMeter(double expectedBytes) : expected_(expectedBytes) {}
    bool read(const std::string& line);              // false: esa linea no habla de eso
    double fraction() const;                         // 0..1 de lo que se espera bajar
    std::string text() const;                        // "Bajando 1.230 de 2.300 MB"
    bool installing() const { return installing_; }  // ya no baja: esta cambiando los paquetes que hubiera

private:
    double expected_, before_ = 0, now_ = 0, size_ = 0;
    bool installing_ = false;
};
// pip install en ese entorno. 'onLine' recibe la linea que ensenar y por donde va (0..1).
bool pipInstall(const Paths& p, const ProcessRunner& run, const std::vector<std::string>& args, PipMeter& meter,
                const std::function<void(const std::string& line, double fraction)>& onLine, const std::atomic<bool>* cancel, std::string& error);

// Instala o repara el motor: entorno virtual, paquetes fijados (solo binarios)
// y modelos base verificados. 'onStep' recibe el paso (1..4), su texto y la
// ultima linea de salida. Bloquea: llamar desde un trabajo en segundo plano.
// 'flavor': "cpu" o "cuda" (ver voice_compute.h). En Windows "cuda" usa requirements-cuda.txt.
bool installEngine(const Paths& p, const PythonFound& py, const ProcessRunner& run,
                   const std::function<void(int step, const std::string& text, double fraction, const std::string& line)>& onStep,
                   const std::atomic<bool>* cancel, std::string& error, const std::string& flavor = "cpu");

// Borra la carpeta del motor, de voz o de musica (solo si es la carpeta esperada).
bool uninstallEngine(const Paths& p, std::string& error);

// Como se decide el tono de la conversion.
enum class KeyMode {
    Manual,     // los semitonos que diga la persona
    Octaves,    // automatico, de octava en octava: la cancion sigue en su tonalidad
    Semitones,  // automatico, al semitono: para voz hablada o a capela
};

// Parametros de una conversion.
struct ConvertParams {
    std::string model, index;
    bool natural = true;  // false: RVC clasico, sin nada de lo que evita el sonido robotico
    KeyMode key = KeyMode::Octaves;
    double transpose = 0.0;  // semitonos (con KeyMode::Manual)
    double indexRate = 0.5;
    double protect = 0.33;
    double rmsMix = 0.25;
    // Solo en modo natural.
    double consonants = 0.5;    // cuanto de las consonantes y respiraciones reales de la toma
    double syllables = 0.5;     // cuanto sigue la fuerza de cada silaba de la toma
    double noise = 0.4;         // variacion del modelo: menos = mas estable, mas = mas aire (RVC usa 0.67)
    int speaker = 0;
    bool embeddedIndex = false;  // modelo .surgevoice con el indice dentro
    nlohmann::json voiceRange;   // registro de la voz si el modelo no lo dice ({"low","mid","high"} en Hz)
};
nlohmann::json makeConvertRequest(const Paths& p, const ConvertParams& c, const std::string& input,
                                  const std::string& output, int outRate);

// Varias tomas de una vez (una pista entera): el tono automatico se decide una sola vez para todas.
// 'own': ajustes solo para esa toma (sirve para comparar estilos con la misma frase).
struct ConvertItem {
    std::string input, output;
    const ConvertParams* own = nullptr;
};
nlohmann::json makeBatchRequest(const Paths& p, const ConvertParams& c, const std::vector<ConvertItem>& items, int outRate);
struct Converted {
    std::string output;
    double transpose = 0.0, peak = 0.0, inputSeconds = 0.0;
};
// Resultado de "convert" (de una toma o de varias, en orden).
bool parseConverted(const nlohmann::json& result, std::vector<Converted>& out);

// Estilos listos para elegir.
struct VoicePreset {
    const char *id, *label, *tip;
    bool natural;
    double indexRate, protect, rmsMix, consonants, syllables, noise;
};
const std::vector<VoicePreset>& voicePresets();
void applyPreset(const VoicePreset& v, ConvertParams& c);
// Estilo que corresponde a estos ajustes, o nullptr si se han tocado a mano.
const VoicePreset* matchPreset(const ConvertParams& c);

// Registro de una toma: se mide aquí mismo, al momento, sin arrancar el motor. El tono definitivo lo decide el motor al
// convertir con las mismas reglas (surge_voice/natural.py: pitch_range y best_shift).
struct PitchReport {
    double takeMid = 0, voiceMid = 0;  // Hz (0 = no se sabe)
    int octaves = 0, semitones = 0;
};
// Notas (MIDI) de la voz en un trozo de audio, un valor cada 5 ms de lo que suena con tono.
std::vector<double> sungNotes(const AudioBuffer& audio, int64_t offset, int64_t frames);
// Semitonos que hay que mover esas notas para que la voz trabaje en su registro; step 12 = por octavas, 1 = libre.
int bestShift(const std::vector<double>& notes, const VoiceRange& voice, int step);
PitchReport reportPitch(std::vector<double> notes, const VoiceRange& voice);
// "Tu toma está en torno a 210 Hz y la voz se entrenó alrededor de 118 Hz: se baja una octava."
std::string explainKey(const PitchReport& r, KeyMode key, double transpose);

// Busca el indice (.index) que acompana a un modelo en la misma carpeta:
// primero el que contiene el nombre del modelo, despues el unico que haya.
std::string guessIndexFor(const fs::path& model);

// Nombre de archivo para el resultado: "<clip> - <modelo> (+3).wav".
std::string convertedFileName(const std::string& clipName, const std::string& modelName, double transpose);

// Separacion de pistas (fase 8, Demucs local). El modelo se guarda en <motor>/stems y
// el trabajador lo baja la primera vez con su huella fijada.
fs::path stemsModelDir(const Paths& p);
// Archivo del modelo (debe coincidir con stems.MODELS del trabajador) y su tamano.
constexpr const char* kStemsModelFile = "htdemucs_955717e8-8726e21a.th";
constexpr long long kStemsModelBytes = 84141911;
// true si el modelo ya esta descargado (tamano correcto; la huella la comprueba el trabajador).
bool stemsModelPresent(const Paths& p);
// Las dos redes que sacan la voz limpia (deben coincidir con roformer.MODELS del trabajador). El trabajador las deja con una marca al lado.
constexpr const char* kVocalsFiles[] = {"roformer_voz_87201f4d.safetensors", "roformer_seca_9262877b.safetensors"};
constexpr double kVocalsGigabytes = 1.8;
bool vocalsModelsPresent(const Paths& p);
nlohmann::json makeSeparateRequest(const Paths& p, const std::string& input, const std::string& outDir,
                                   const std::string& baseName, bool twoStems);
// Parte del resultado del trabajador ("stems": [{stem, label, path, peak}]).
struct StemFile {
    std::string stem, label, path;
    double peak = 0.0;
};
// Lee la lista; false si falta o algun elemento no es valido.
bool parseStemFiles(const nlohmann::json& result, std::vector<StemFile>& out);
// Clave de rol de pista (trackRoleKey) para cada parte: vocals -> lead_vocal, etc.
const char* stemRoleKey(const std::string& stem);

}  // namespace surge::voice
