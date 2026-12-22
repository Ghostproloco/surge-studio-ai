#pragma once
// Instrumentos integrados (fase 9): SURGE Synth (sustractivo polifonico) y Sampler.
// 1.7: SURGE Drums, kit de bateria sintetizado con el mapa General MIDI (36 bombo, 38 caja,
// 39 palmas, 42/44/46 charles, 41-50 toms, 49/51/57 platos, 56 cencerro...). Cada golpe suena
// entero (ignora la nota-off) y el charles cerrado ahoga al abierto.
// 2.0: la familia SURGE para las instrumentales: 808 con glide, kits por genero, teclas (campanas, pianos electricos,
// kalimba), piano, cuerda pulsada, conjuntos (cuerdas, pads, coro), viento, lead y transiciones. Cada uno tiene su
// motor (inst_engine.h) detras de este mismo InstrumentProcessor y preajustes con nombre (instrumentPresets).
//
// Parametros: informacion pura (se guarda en el proyecto) con la misma descripcion que
// los efectos (FxParamInfo), asi la interfaz reutiliza sus controles.
//
// Procesado: InstrumentProcessor conserva las voces entre bloques y entre grafos
// sucesivos (vive en un registro por pista, como los efectos). render() no reserva
// memoria ni bloquea. Las notas de la linea temporal llegan como una lista ordenada
// por inicio; las del teclado en vivo por una cola sin bloqueos (un productor: la
// interfaz; un consumidor: el hilo de audio).

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "dsp/effects/fx_params.h"

namespace surge {

// El proyecto guarda la clave (key), no el numero: se pueden anadir tipos delante de Count sin romper nada.
enum class InstrumentType : int {
    Synth, Sampler, Drums,                                                 // 0.9 y 1.7
    Bass808, Kit, Keys, Piano, Plucked, Ensemble, Wind, Lead, Fx,          // 2.0
    Count
};

constexpr int kInstMaxParams = 20;
constexpr int kInstVoices = 16;
using InstParams = std::array<float, kInstMaxParams>;

struct InstrumentInfo {
    InstrumentType type;
    const char* key;   // "synth", "sampler"
    const char* name;  // "SURGE Synth"
    const char* description;
    int numParams;
    const FxParamInfo* params;
};

const InstrumentInfo& instrumentInfo(InstrumentType t);
bool instrumentTypeFromKey(const std::string& key, InstrumentType& out);
InstParams instrumentDefaults(InstrumentType t);
// Sonidos de partida de SURGE Synth: "pad", "bass", "lead", "keys" (otro valor: los de por defecto).
InstParams synthPreset(const std::string& key);
float instrumentClampParam(InstrumentType t, int index, float v);
std::string instrumentFormatParam(InstrumentType t, int index, float v);
// Duracion maxima de la cola tras soltar una nota (segundos).
double instrumentTailSeconds(InstrumentType t, const InstParams& p);

// Sonidos con nombre de los instrumentos 2.0 ("Campana de cristal", "Requinto"...).
struct InstrumentPreset {
    InstrumentType type;
    const char* key;   // estable, unico entre todos los tipos: "campana_cristal"
    const char* name;  // lo que ve la persona usuaria
    InstParams params;
};
const std::vector<InstrumentPreset>& instrumentPresets(InstrumentType t);  // vacio en los tipos antiguos
const InstrumentPreset* findInstrumentPreset(const std::string& key);      // nullptr si no existe
// Nombre de lo que suena en esa nota si el instrumento es un mapa de piezas (bateria, kits, transiciones); "" si no.
const char* instrumentNoteName(InstrumentType t, int pitch);
// El instrumento es un mapa de piezas de percusion (canal 10 en MIDI, piano roll con nombres).
inline bool isDrumMap(InstrumentType t) { return t == InstrumentType::Drums || t == InstrumentType::Kit; }

namespace instp {
enum Synth { SyWave, SyDetune, SyMix2, SyCutoff, SyReso, SyEnvAmt, SyFDecay, SyAtk, SyDec, SySus, SyRel, SyGain, SyVel };
enum Sampler { SaAtk, SaDec, SaSus, SaRel, SaGain, SaVel, SaTune, SaRoot, SaOneShot };
enum Drums { DrKickTune, DrKickDecay, DrKickPunch, DrSnareTone, DrSnareDecay, DrSnappy, DrHatDecay, DrOpenDecay,
             DrTomDecay, DrCymDecay, DrDrive, DrGain, DrVel };
}  // namespace instp

// Nota de la linea temporal en posiciones absolutas (muestras).
struct InstNote {
    int64_t start = 0, end = 0;
    uint8_t pitch = 60;
    float velocity = 0.8f;  // 0..1 (incluye la ganancia del clip)
};

// Muestra del Sampler (punteros al audio; lo mantiene vivo el grafo).
struct SampleRef {
    const float* ch[2] = {nullptr, nullptr};
    int channels = 0;
    int64_t frames = 0;
};

// Nombre de una nota MIDI (60 = "Do4").
std::string midiNoteName(int pitch);
// Pieza de SURGE Drums en esa nota ("Bombo", "Caja"...) o "" si la nota no suena en el kit.
const char* drumNoteName(int pitch);
// Notas General MIDI que usa el kit.
namespace gm {
enum : int { Kick2 = 35, Kick = 36, Rim = 37, Snare = 38, Clap = 39, Snare2 = 40, TomLowFloor = 41, HatClosed = 42,
             TomHighFloor = 43, HatPedal = 44, TomLow = 45, HatOpen = 46, TomLowMid = 47, TomHiMid = 48,
             Crash = 49, TomHigh = 50, Ride = 51, China = 52, RideBell = 53, Splash = 55, Cowbell = 56, Crash2 = 57,
             Ride2 = 59 };
}

// Nota a frecuencia (La4 = 69 = 440 Hz).
inline double midiToHz(double pitch) { return 440.0 * std::exp2((pitch - 69.0) / 12.0); }

namespace inst {
class InstEngine;
}

class InstrumentProcessor {
public:
    InstrumentProcessor(InstrumentType type, int sampleRate);
    ~InstrumentProcessor();
    InstrumentType type() const { return type_; }
    int sampleRate() const { return sr_; }

    // Hilo de interfaz: notas del teclado en vivo. Devuelve false si la cola esta llena.
    bool pushLive(bool on, int pitch, float velocity);
    // Hilo de interfaz: suelta todas las notas en vivo (p. ej. al perder el foco).
    void allLiveOff();

    // Hilo de audio. Suma (no sobrescribe) 'n' muestras en L/R. 'pos' es la posicion de la
    // linea temporal del primer sample; 'timeline' = false ignora las notas (transporte
    // parado: solo suenan las notas en vivo y las colas). Un salto de posicion suelta las
    // notas de la linea temporal y arranca las que ya estaban sonando en la nueva posicion.
    void render(const InstNote* notes, size_t count, int64_t pos, int n, bool timeline, const InstParams& p,
                const SampleRef& sample, float* L, float* R);
    // Corta todas las voces de la linea temporal (las del teclado siguen).
    void resetTimeline();
    // Hay voces sonando o notas en vivo pendientes.
    bool active() const;
    int activeVoices() const;

    uint32_t epoch = 0;  // lo usa el renderizador (como FxProcessor::epoch)

private:
    struct Voice {
        bool on = false;
        bool live = false;
        bool released = false;
        int pitch = 60;
        float vel = 0.0f;
        int64_t end = 0;       // posicion absoluta de la nota-off (voces de la linea temporal)
        int stage = 0;         // 0 ataque, 1 decaimiento/sostenido, 2 liberacion
        float env = 0.0f;
        float fenv = 0.0f;
        double ph1 = 0.0, ph2 = 0.0;
        float tri1 = 0.0f, tri2 = 0.0f;  // integradores del triangulo
        float ic1 = 0.0f, ic2 = 0.0f;    // filtro (SVF)
        double spos = 0.0;               // posicion en la muestra (Sampler)
        uint32_t age = 0;
        // SURGE Drums.
        int64_t t = 0;                   // muestras desde el golpe
        uint32_t rng = 1;
        double mph[6] = {0, 0, 0, 0, 0, 0};  // osciladores metalicos (charles, platos, cencerro)
        float g1 = 0.0f, g2 = 0.0f;      // coeficientes de los filtros
        float d1 = 0.0f, d2 = 0.0f;      // segundo filtro
        float choke = 1.0f;              // fundido al ahogar el charles abierto
        bool choking = false;
    };
    void startVoice(int pitch, float vel, bool live, int64_t end, int64_t elapsed, const InstParams& p);
    void releaseLive(int pitch);
    void renderEngine(const InstNote* notes, size_t count, int64_t pos, int n, bool timeline, const InstParams& p,
                      float* L, float* R);
    void jumpEngine(const InstNote* notes, size_t count, int64_t pos, const InstParams& p);
    void renderVoices(int64_t pos, int from, int to, bool timeline, const InstParams& p, const SampleRef& s, float* L,
                      float* R);
    float synthSample(Voice& v, const InstParams& p);
    void samplerSample(Voice& v, const InstParams& p, const SampleRef& s, float& l, float& r);
    // Devuelve false cuando el golpe ha terminado.
    bool drumSample(Voice& v, const InstParams& p, float& l, float& r);

    InstrumentType type_;
    int sr_;
    std::unique_ptr<inst::InstEngine> engine_;  // tipos 2.0; nulo en los antiguos, que usan voices_
    Voice voices_[kInstVoices];
    uint32_t ageCounter_ = 0;
    int64_t expectPos_ = INT64_MIN;
    int64_t freePos_ = 0;  // con el transporte parado los osciladores lentos siguen desde aqui
    // Cola de eventos en vivo: bit 31 = on, bits 8..14 = nota, bits 0..7 = velocidad (0..127).
    static constexpr uint32_t kLiveCap = 256;
    std::atomic<uint32_t> liveBuf_[kLiveCap];
    std::atomic<uint32_t> liveW_{0}, liveR_{0};
    std::atomic<bool> allOff_{false};
    std::atomic<int> activeCount_{0};
};

}  // namespace surge
