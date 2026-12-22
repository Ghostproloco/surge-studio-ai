#pragma once
// SURGE PRODUCER (fase 10): asistente de produccion local.
//
// 1) Interprete: convierte una peticion en espanol ("sube la voz 2 dB y masteriza para Spotify")
//    en un plan de comandos internos de SURGE (los mismos de la paleta Ctrl+K). No ejecuta nada:
//    la interfaz muestra el plan y lo ejecuta al confirmar, en un solo paso de deshacer.
//    Funciona sin internet y sin enviar nada a ningun servicio (reglas propias, no un modelo de lenguaje).
// 2) Mezcla automatica: cadena de voz en las voces sin efectos, bus de reverb con envios y
//    volumen de cada pista segun su papel, medido en LUFS sobre su propio audio.
#include <atomic>
#include <map>
#include <string>
#include <vector>

#include "engine/timeline/project.h"

namespace surge {

struct ProducerTrack {
    std::string id;
    std::string name;
    TrackRole role = TrackRole::Other;
    bool instrument = false;
    bool hasClips = false;
    bool mute = false;
    bool solo = false;
    float volumeDb = 0.0f;
    float pan = 0.0f;  // -1..1
};

struct ProducerContext {
    bool hasProject = false;
    std::vector<ProducerTrack> tracks;
    std::string selectedTrack;
    double bpm = 120.0;
    float masterVolumeDb = 0.0f;
    bool masteringActive = false;
    bool web = false;  // version web: sin MP3 ni separacion de pistas
    std::vector<std::string> buses;  // nombres de los buses (1.6: para el modelo de lenguaje)
    std::string key;                 // tonalidad declarada
};

struct ProducerStep {
    std::string command;  // nombre del comando interno (p. ej. "track.set_volume")
    std::string arg;
    std::string text;     // descripcion en espanol para el plan
};

struct ProducerPlan {
    std::vector<ProducerStep> steps;
    std::vector<std::string> problems;  // partes no entendidas o imposibles (se explican, no se ejecutan)
    std::string reply;                  // respuesta sin pasos (ayuda, saludo)
    bool empty() const { return steps.empty(); }
};

// Minusculas, sin tildes (a e i o u u n) y sin signos: "¿Súbele 2,5 dB!" -> "subele 2,5 db".
// Conserva digitos, '-', ',', '.', ':' y '#'.
std::string producerNormalize(const std::string& text);

ProducerPlan producerInterpret(const std::string& request, const ProducerContext& ctx);

// El instrumento de SURGE, con su sonido, que responde a unas palabras: "piano de fieltro", "808", "flauta", "sampler".
// 'sound' queda en nullptr si se nombra un instrumento sin sonidos propios. false si nada responde a todas las palabras.
bool findInstrument(const std::string& words, InstrumentType& type, const InstrumentPreset*& sound);

// Texto de ayuda (lo que entiende el interprete).
std::string producerHelp();

// ---- Mezcla automatica ----

// Sonoridad objetivo de cada papel (LUFS integrados de la pista sola, tras sus efectos).
// La voz principal queda 1 LU por encima del instrumental; el resto, por debajo.
double autoMixTargetLufs(TrackRole role);
bool isVocalRole(TrackRole role);
// Papel deducido del nombre de la pista ("Voz", "Beat", "Coros 2"...); Other si no se sabe.
TrackRole guessRoleFromName(const std::string& name);

struct AutoMixPrep {
    Project planned;                    // copia con la estructura nueva (cadenas, bus, envios)
    std::vector<std::string> measure;   // pistas que hay que medir
    std::vector<std::string> notes;
    std::string error;
    bool ok = false;
};

// Prepara la mezcla: cadena de voz en las voces sin efectos, bus "Reverb" (si no hay uno) con
// envios de las voces que no envian a ningun bus, y abre los dobles y armonias si hay varias.
AutoMixPrep prepareAutoMix(const Project& p);

// Copia para medir una pista: solo ella suena, sin envios, directa al master, master limpio a 0 dB.
Project autoMixSoloProject(const Project& planned, const std::string& trackId);

// Ajusta los faders de 'prep.planned' con lo medido (LUFS de cada pista sola con el fader a 0 dB).
void finishAutoMix(AutoMixPrep& prep, const std::map<std::string, double>& lufs);

// Lleva a 'dst' lo planificado (efectos, volumen, panorama y envios de cada pista y los buses nuevos).
// Las pistas que ya no existen se ignoran.
void applyAutoMix(Project& dst, const Project& planned);

}  // namespace surge
