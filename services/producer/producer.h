#pragma once
// SURGE PRODUCER: el asistente de producción, en el propio equipo.
//
// 1) Lo que se le pide con palabras se convierte en órdenes de la paleta (Ctrl+K). Aquí no se ejecuta nada: la interfaz enseña lo que va a hacer y lo
//    hace en un solo paso de deshacer. Son reglas propias, sin red ni modelos: ver language.h.
// 2) Mezcla automática: cadena de voz en las voces sin efectos, una reverb común y el equilibrio de lo que suena, midiéndolo. Lo que ya viene
//    equilibrado no se toca, y con una voz delante el resultado se tiene que entender.
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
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
    std::optional<std::vector<std::string>> fx{};  // claves de sus efectos ("eq", "reverb"...), con los que le llegan por envío; vacío: no se sabe
    std::optional<float> reverbDb{};               // cuánto manda al bus de reverb; vacío: nada, o no se sabe
};

struct ProducerSection {  // una parte marcada de la canción
    std::string name;
    double from = 0, to = 0;  // segundos
};

struct ProducerContext {
    bool hasProject = false;
    std::vector<ProducerTrack> tracks;
    std::string selectedTrack;
    double bpm = 120.0;
    float masterVolumeDb = 0.0f;
    bool masteringActive = false;
    bool web = false;                // versión web: sin separación de pistas, enlaces ni nada del motor de voz
    std::vector<std::string> buses;  // nombres de los buses
    std::string key;                 // tonalidad declarada
    std::vector<ProducerSection> sections;
    std::string beat;                    // la receta de la instrumental hecha en SURGE (vacía: no hay)
    std::string noVoice;  // por qué ninguna voz entrenada puede cantar ahora; vacío: puede, o no se sabe
    bool song = false;                   // hay una canción hecha desde la letra
    std::vector<std::string> songParts;  // sus partes con voz: "Verso 1", "Estribillo"...
    std::string guide;                   // y la pista que toca lo que se canta, para seguirla al grabar
    std::string sung;                    // la pista de la voz que ha cantado el programa; vacía: no hay, o la canta la persona
    enum class Polish { None, On, Off } polish = Polish::None;   // si la IA de música la ha repasado: no; sí, y suena; o sí, y suena la de antes
    std::string clip;                    // nombre del clip elegido (vacío: ninguno)
    double seconds = 0;                  // lo que dura la canción
    std::string name;                    // cómo se llama la canción
    std::vector<std::string> recent;     // cómo se llaman las últimas que se han abierto, sin la de ahora
    bool playing = false, metronome = false, loop = false;   // qué está sonando o encendido
    int mine = 0;                        // cuántos cambios suyos siguen hechos, para deshacerlos todos
    std::function<bool(uint64_t)> made;  // si un paso del historial sigue hecho; vacía: no se sabe
};

struct ProducerStep {
    std::string command;  // la orden de la paleta: "track.set_volume"
    std::string arg;
    std::string text;     // lo que hace, para leerlo
};

struct ProducerPlan {
    std::vector<ProducerStep> steps;
    std::vector<std::string> problems;  // lo que no se ha entendido o no se puede: se explica
    std::string reply;                  // lo que se contesta
    bool empty() const { return steps.empty(); }
};

// Minúsculas, sin tildes y sin signos: "¡Súbele 2,5 dB!" -> "subele 2,5 db". Conserva dígitos, '-', ',', '.', ':' y '#'.
std::string producerNormalize(const std::string& text);

// Una petición suelta, sin conversación (para hablar, lang::Talk).
ProducerPlan producerInterpret(const std::string& request, const ProducerContext& ctx);

// El instrumento de SURGE, con su sonido, que responde a unas palabras: "piano de fieltro", "808", "flauta", "sampler".
// 'sound' queda en nullptr si se nombra un instrumento sin sonidos propios. false si nada responde a todas las palabras.
bool findInstrument(const std::string& words, InstrumentType& type, const InstrumentPreset*& sound);

// Qué se le puede pedir.
std::string producerHelp();

// ---- Mezcla automática ----

// Lo fuerte que suele ir cada papel, en LUFS y sonando solo: sirve para comparar unos con otros.
double autoMixTargetLufs(TrackRole role);
// Papel deducido del nombre de la pista ("Voz", "Beat", "Coros 2"...); Other si no se sabe.
TrackRole guessRoleFromName(const std::string& name);

// Lo que se mueve junto: una pista suelta, o todas las de la instrumental de SURGE, o todas las voces que canta el programa. Esas ya vienen
// equilibradas entre ellas, y sus distancias no se cambian.
struct AutoMixUnit {
    std::string key;                    // la pista, o el nombre del grupo
    TrackRole role = TrackRole::Other;
    bool voice = false;
    std::vector<std::string> tracks;
};

struct AutoMixPrep {
    Project planned;                    // copia con la estructura nueva (cadenas, bus, envios)
    Project before;                     // y como estaba: lo que se cambie mientras se mide no se pisa
    std::vector<AutoMixUnit> units;
    std::vector<std::string> measure;   // lo que hay que medir: cada cosa, sola, con autoMixSoloProject
    bool dressed = false;               // alguna voz estrena cadena: suena distinta que antes
    std::vector<std::string> notes;
    std::string error;
    bool ok = false;
};

// Prepara la mezcla: cadena de voz en las voces sin efectos, bus "Reverb" (si no hay uno) con envíos de las voces que no
// envían a ningún bus, y abre los dobles y las armonías si hay varias.
AutoMixPrep prepareAutoMix(const Project& p);

// Copia para medir una cosa de prep.measure, con el master limpio. Una pista: solo ella suena, sin envíos, directa al master y con el fader a 0 dB. Un
// grupo: como suena de verdad, con sus volúmenes, sus buses y sus envíos. Lo demás no se calcula.
Project autoMixSoloProject(const Project& planned, const std::string& what);

// Ajusta los faders de 'prep.planned' con lo medido (LUFS de cada cosa de prep.measure).
// 'now': el proyecto como está al acabar de medir; de las pistas que se hayan tocado mientras tanto no se cuenta un volumen que no se les va a poner.
void finishAutoMix(AutoMixPrep& prep, const std::map<std::string, double>& lufs, const Project* now = nullptr);

// Lleva a 'dst' lo planificado (efectos, volumen, panorama y envíos de cada pista y los buses nuevos).
// Las pistas que ya no existen se ignoran.
std::vector<std::string> applyAutoMix(Project& dst, const AutoMixPrep& prep);

}  // namespace surge
