#pragma once
// El motor de musica: una red neuronal que corre en el ordenador de la persona y vuelve a tocar lo que compone SURGE.
//
// Va aparte del de voz: otra carpeta (MusicEngine), otro entorno de Python y otros archivos. Comparte con el la manera de lanzar el proceso
// (services/voice/voice_engine.h): una peticion en un archivo y eventos JSON por la salida.
//
// Este modulo no dibuja nada ni decide cuando se instala: solo se baja algo cuando la persona lo pide.
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "json.hpp"
#include "services/music_ai/music_prompt.h"
#include "services/util/paths.h"
#include "services/voice/voice_engine.h"

namespace surge::musicai {

// La red que se usa. Las dos son de ACE-Step 1.5 (licencia MIT); la grande suena mejor y pide mas tarjeta.
struct Model {
    const char *key, *name, *about;
    double gigabytes;      // lo que se baja
    double vramGb;         // memoria de tarjeta con la que va suelta
};
const std::vector<Model>& models();
const Model* findModel(const std::string& key);
double gigabytes(const std::string& net);         // lo que se baja: "normal", "large" o "planner"
constexpr const char* kPlanner = "planner";   // la que escribe la cancion antes de tocarla. Sin ella, la otra solo toca lo que se le da
constexpr double kPlannerGb = 3.7;
constexpr double kPackagesGb[2] = {0.4, 3.2}; // PyTorch y lo demas: procesador y tarjeta NVIDIA
constexpr const char* kLicenseUrl = "https://huggingface.co/ACE-Music/Ace-Step1.5";

voice::Paths makePaths(const fs::path& dataRoot, const fs::path& appDir);

struct State {
    bool installed = false;
    bool outdated = false;           // instalado con otra lista de paquetes: hay que repararlo
    std::string torch, python, device, gpu, why;
    double vramGb = 0;
    std::string flavor = "cpu";      // cpu | cuda
    std::vector<std::string> models; // las redes que ya estan bajadas y enteras: "normal", "large", "planner"
    bool has(const std::string& model) const;
};
// Lee lo que quedo apuntado y mira que los archivos sigan ahi. No lanza procesos.
State readState(const voice::Paths& p);
// Si hay tarjeta y cabe, la grande; si no, la normal. De las que esten bajadas.
std::string bestModel(const State& s);

using StepSink = std::function<void(int step, const std::string& text, double fraction, const std::string& line)>;
// Instala o repara: entorno de Python, paquetes fijados con su huella y la red pedida. 'onStep' recibe el paso (1..4). Bloquea: en un hilo de trabajo.
bool install(const voice::Paths& p, const voice::PythonFound& py, const voice::ProcessRunner& run, const std::vector<std::string>& nets, const StepSink& onStep,
             const std::atomic<bool>* cancel, std::string& error, const std::string& flavor = "cpu");
// Baja otra red con el motor ya instalado. 'onStep' recibe el paso 3.
bool addModel(const voice::Paths& p, const voice::ProcessRunner& run, const std::string& model, const StepSink& onStep, const std::atomic<bool>* cancel, std::string& error, double from = 0.3, double to = 0.95);

// ---- Pedirle musica ----
struct Order {
    std::string model = "normal";
    std::string device = "auto";     // auto | cpu | cuda
    std::string caption, tags, key, meter;
    double bpm = 0, seconds = 0;
    std::vector<uint32_t> seeds;     // una version por semilla
    std::string base;                // la instrumental de SURGE a 48 kHz (WAV); vacio: desde cero
    double strength = 0.8;           // cuanto se aleja de ella (ver Freedom)
    bool follow = false;             // ademas, siguiendo su partitura
    int lead = 0;                    // y solo en los primeros pasos (0: en todos): asi la forma es la pedida, y lo demas lo inventa ella
    bool fix = false;                // con la correccion del programa oficial de la red: solo cuando la inventa ella, que es como se ha medido
    std::string old;                 // la version que hay (WAV a 48 kHz), para rehacer solo un trozo
    double from = -1, to = -1;       // y ese trozo, en segundos
    bool write = false;              // desde cero, escribiendola antes con el planificador
    std::string language;            // "es": en 'tags' va la letra que se canta, en ese idioma. Vacio: solo toca
};
Order orderFor(const beat::BeatPlan& plan, Stem stem = Stem::All);
// Para que la invente con lo que se ha pedido: la compone entera el planificador (melodía, acordes, partes) y la otra red la toca. Hace falta tener las dos.
Order ownOrder(const beat::BeatPlan& plan);
// Para que haga su versión de la de SURGE, que va en un WAV: los mismos acordes y la misma melodía, con libertades. El bajo, el arpegio y los sonidos, suyos.
Order looseOrder(const beat::BeatPlan& plan, const std::string& base);
// Los acordes que se le dan, por compas y con todos los nombres que valen, para 'Asked' (music_free.h): de un Fam7 vale oir Fam y Lab, que son sus notas.
std::vector<std::vector<std::string>> chordsOf(const beat::BeatPlan& plan);
nlohmann::json makeRequest(const voice::Paths& p, const Order& o, const fs::path& outDir, const std::string& name);
struct Made {
    std::string path;
    uint32_t seed = 0;
    struct Verse {                   // con letra, y con la red normal: donde ha cantado cada verso y cuanto se ve (0..1). Si no lo ha cantado, casi nada
        std::string text;
        double from = 0, to = 0, seen = 0;
    };
    std::vector<Verse> verses;
};
bool parseMade(const nlohmann::json& result, std::vector<Made>& out);
// Segundos que tardara, con lo que tardo la ultima vez en este equipo ('perSecond': segundos de calculo por segundo de musica; 0: no se sabe).
double estimate(const Order& o, bool gpu, double perSecond);

}  // namespace surge::musicai
