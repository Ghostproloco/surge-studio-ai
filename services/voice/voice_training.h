#pragma once
// Entrenamiento de voces de Voice Lab (lado C++, fase 6).
//
// Cada entrenamiento vive en su propia carpeta local:
//   <Documentos>/SURGE STUDIO AI/Entrenamientos de voz/<Nombre>/
//     entrenamiento.json   datos (nombre, permiso, fuentes, informe, historial)
//     fuentes/             copias WAV del audio elegido (nunca los originales)
//     dataset/             trozos limpios y caracteristicas (lo crea Python)
//     checkpoints/         punto de control para pausar y reanudar
//     export/              .pth + .index para otros programas compatibles
// Nada de esto sale del equipo. El trabajo pesado lo hace voice_worker.py
// (comandos dataset, train y export); este modulo prepara las peticiones,
// lee los eventos y guarda el estado. No dibuja nada.

#include <string>
#include <vector>

#include "json.hpp"
#include "services/util/paths.h"
#include "services/voice/voice_engine.h"

namespace surge::voice {

constexpr const char* kTrainingFile = "entrenamiento.json";
constexpr double kMinDatasetSeconds = 60.0;        // por debajo no se deja entrenar
constexpr double kRecommendedDatasetSeconds = 600.0;  // 10 minutos

fs::path trainingsRoot(const fs::path& documents);

struct Training {
    fs::path dir;
    nlohmann::json meta;  // contenido de entrenamiento.json
    std::string name() const { return meta.value("name", pathToUtf8(dir.filename())); }
};

// Crea la carpeta (nombre limpio y unico) y su entrenamiento.json.
// sampleRate: "40k" | "48k" | "32k".
// 'others': otras carpetas donde tampoco puede estar ya ese nombre (de él sale el de la voz terminada, y se pisarían).
bool createTraining(const fs::path& root, const std::string& name, const std::string& creator,
                    const std::string& sampleRate, const nlohmann::json& consent, Training& out, std::string& error, const std::vector<fs::path>& others = {});
bool loadTraining(const fs::path& dir, Training& out, std::string& error);
bool saveTraining(const Training& t, std::string& error);
// Entrenamientos de la carpeta raiz, mas recientes primero.
std::vector<Training> listTrainings(const std::vector<fs::path>& roots);
inline std::vector<Training> listTrainings(const fs::path& root) { return listTrainings(std::vector<fs::path>{root}); }

fs::path sourcesDir(const Training& t);
fs::path pauseFile(const Training& t);
bool hasCheckpoint(const Training& t);
// Archivos WAV de fuentes/ (ordenados).
std::vector<fs::path> listSources(const Training& t);
// Nombre de destino en fuentes/ para una fuente: "<n>_<nombre limpio>.wav".
fs::path sourceTarget(const Training& t, const std::string& label);

// Peticiones para el trabajador.
nlohmann::json makeDatasetRequest(const Paths& p, const Training& t);
struct TrainParams {
    int epochs = 100;  // con 'automatic', el maximo
    int batchSize = 4;
    int saveEvery = 5;
    bool resume = false;
    bool natural = true;    // cuida lo que hace sonar robotica una voz (false: RVC clasico)
    bool automatic = true;  // para solo cuando deja de mejorar
};
nlohmann::json makeTrainRequest(const Paths& p, const Training& t, const TrainParams& tp);
nlohmann::json makeExportRequest(const Training& t, const fs::path& output, const std::string& appVersion);

// Evento "step" del entrenamiento.
struct TrainStep {
    int epoch = 0, epochs = 0, step = 0, steps = 0, globalStep = 0;
    double secPerStep = 0.0;
    double lossMel = 0.0, lossKl = 0.0, lossFm = 0.0, lossGen = 0.0, lossDisc = 0.0;
    double eta = -1.0;      // segundos que faltan, medidos por el motor (-1 = no lo dice)
};
bool parseTrainStep(const WorkerEvent& ev, TrainStep& out);
// Evento "epoch": se guarda tal cual en el historial.
bool isEpochEvent(const WorkerEvent& ev);

// Segundos que faltan: lo que mide el motor (cuenta tambien las comprobaciones de cada epoca) o, si no lo dice,
// pasos restantes x segundos por paso. -1 si aun no hay medida.
double etaSeconds(const TrainStep& s);

// Como va el entrenamiento, a partir de su historial de epocas.
struct TrainQuality {
    int epoch = 0;             // epocas hechas
    int bestEpoch = 0;         // la que se exporta (0 = no se sabe: entrenamiento antiguo)
    double start = 0, best = 0, last = 0;  // distancia de la conversion a las grabaciones reales (menor = mejor)
    bool stopped = false;      // ha parado solo porque ya no mejoraba
    bool known() const { return bestEpoch > 0 && start > 0; }
    double improvement() const { return known() ? 1.0 - best / start : 0.0; }  // 0..1
    int sinceBest() const { return epoch - bestEpoch; }
};
TrainQuality trainQuality(const nlohmann::json& history);
// "Mejorando: la voz se parece un 23 % más que al empezar", "Ya no mejora desde hace 6 épocas: puedes parar"...
std::string qualityText(const TrainQuality& q);
// Audio de muestra de la mejor epoca (y la grabacion real con la que se compara), si existen.
fs::path previewFile(const Training& t);
fs::path previewRealFile(const Training& t);
// "2 h 05 min", "12 min", "45 s".
std::string formatDuration(double seconds);

// Estado legible del entrenamiento a partir de sus datos.
std::string trainingStatusText(const Training& t);

}  // namespace surge::voice
