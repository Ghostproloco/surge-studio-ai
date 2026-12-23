#pragma once
// Grafo de render inmutable.
//
// El hilo de interfaz construye un RenderGraph a partir del Project y del
// MediaPool y lo publica al motor. El hilo de audio solo lee punteros
// crudos al audio; los buferes se mantienen vivos mediante 'keepAlive'
// y el grafo se libera en el hilo de interfaz cuando el hilo de audio ha
// confirmado que ya usa uno mas reciente. Asi el callback de audio nunca
// reserva ni libera memoria, ni toma mutex.

#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "dsp/effects/fx_processor.h"
#include "dsp/instruments/instrument.h"
#include "engine/timeline/project.h"

namespace surge {

constexpr int kMaxTracks = 256;
constexpr int kMaxSidechains = 16;  // pistas fuente de sidechain distintas

struct GClip {
    const float* src[2] = {nullptr, nullptr};
    int srcChannels = 0;
    int64_t srcFrames = 0;
    int64_t start = 0, length = 0, offset = 0;
    float gain = 1.0f;
    int64_t fadeIn = 0, fadeOut = 0;
    // Fundido cruzado automatico con el clip vecino (curva de potencia constante).
    int64_t xfadeIn = 0, xfadeOut = 0;
};

// Calcula los fundidos cruzados de clips solapados en una pista (ordenados por inicio).
// Solo hay fundido cuando el solape es parcial: un clip contenido entero dentro de otro
// suena encima sin fundido.
void computeAutoCrossfades(std::vector<GClip>& clips);

// Efecto de una cadena: el procesador (con su estado) vive fuera del grafo y se
// reutiliza entre grafos sucesivos; el grafo solo lleva los parametros.
struct GFx {
    FxProcessor* proc = nullptr;
    bool enabled = true;
    FxParams params{};
    int sidechain = -1;  // indice del bufer de sidechain (-1 = la propia senal)
    std::string id;      // efecto del proyecto (para enlazar su automatizacion)
    struct Auto {
        int param = 0;
        std::vector<AutoPoint> pts;
    };
    std::vector<Auto> autos;  // automatizacion de parametros (1.5), en posicion de la linea de tiempo
};

struct GSend {
    int bus = 0;          // indice en RenderGraph::buses
    float gain = 0.0f;    // lineal
    bool preFader = false;
};

struct GTrack {
    int slot = 0;           // indice estable para estado de suavizado y medidores
    float volume = 1.0f;    // lineal, sin mute/solo
    float pan = 0.0f;
    bool audible = true;    // resultado de mute/solo
    bool invert = false;
    bool monoSource = true; // todos los clips son mono (ley de panorama tras los efectos)
    int outBus = -1;        // -1 = master
    int scOut = -1;         // fuente de sidechain: bufer donde deja su senal (tras efectos, antes del fader)
    // Compensacion de latencia: los clips se leen 'readAhead' muestras por delante (latencia de
    // su cadena + la del bus al que sale + la del master) para que la salida quede alineada.
    int64_t readAhead = 0;
    int chainLatency = 0;   // latencia de sus propias inserciones (para cebar la cadena tras un salto)
    std::vector<GClip> clips;  // ordenados por inicio
    std::vector<AutoPoint> volumeAuto;  // automatizacion de volumen (vacia = sin automatizacion)
    std::vector<AutoPoint> panAuto;     // automatizacion de panorama (1.5)
    std::vector<GFx> fx;
    std::vector<GSend> sends;
    // Pista de instrumento: el procesador (con sus voces) vive fuera del grafo.
    InstrumentProcessor* inst = nullptr;
    InstParams instParams{};
    SampleRef sample;
    std::vector<InstNote> notes;  // ordenadas por inicio
};

struct GBus {
    int slot = 0;
    int outBus = -1;  // -1 = master; otro bus (1.5)
    float volume = 1.0f;
    float pan = 0.0f;
    bool audible = true;
    std::vector<GFx> fx;
};

struct RenderGraph {
    uint64_t generation = 0;
    int sampleRate = 48000;
    double bpm = 120.0;
    float masterVolume = 1.0f;
    int64_t contentEnd = 0;
    // Cola de los efectos de tiempo (reverb, delay) tras el final del contenido.
    int64_t tailFrames = 0;
    // Latencia de las cadenas de buses y master (las pistas leen por delante). Al exportar se
    // renderiza antes este tramo y se descarta, asi esas cadenas empiezan cebadas.
    int prerollFrames = 0;
    std::vector<GTrack> tracks;   // en orden de render: las fuentes de sidechain antes que quien las escucha
    std::vector<GBus> buses;
    std::vector<int> busOrder;    // orden de render de los buses: primero los que salen a otro bus
    std::vector<GFx> masterFx;
    // Solo al sacar una pista suelta: la cancion entera, con los mismos buses. El compresor de un bus se mueve con todo lo que pasa por el, y a la
    // pista le toca esa misma ganancia: si no, sumadas no darian la mezcla. El renderizador la calcula a la vez, y para eso reserva memoria.
    std::shared_ptr<const RenderGraph> whole;
    std::vector<AudioBufferPtr> keepAlive;
    std::vector<std::shared_ptr<FxProcessor>> keepAliveFx;
    std::vector<std::shared_ptr<InstrumentProcessor>> keepAliveInst;
    // Algun instrumento tiene voces sonando o notas en vivo pendientes (hilo de audio).
    bool instrumentsActive() const {
        for (const auto& i : keepAliveInst)
            if (i->active()) return true;
        return false;
    }
};

// Instrumentos por id de pista (hilo de interfaz), como FxRegistry.
class InstrumentRegistry {
public:
    std::shared_ptr<InstrumentProcessor> get(const std::string& trackId, InstrumentType type, int sampleRate);
    void retainOnly(const std::vector<std::string>& ids);
    InstrumentProcessor* find(const std::string& trackId) const;

private:
    std::map<std::string, std::shared_ptr<InstrumentProcessor>> map_;
};

// Procesadores de efectos por id de efecto (hilo de interfaz). Conserva el estado
// (colas de reverb, envolventes) entre grafos sucesivos. Cada consumidor (la
// reproduccion, cada exportacion) usa su propio registro: un procesador nunca se
// usa desde dos hilos a la vez.
class FxRegistry {
public:
    std::shared_ptr<FxProcessor> get(const std::string& effectId, FxType type, int sampleRate);
    // Igual, y para un plugin VST3 lo carga (o reutiliza si es el mismo paquete y clase) y le
    // aplica el estado guardado en el efecto si cambio (deshacer, abrir proyecto).
    std::shared_ptr<FxProcessor> get(const std::string& key, const Effect& e, int sampleRate);
    // Registra un procesador ya creado (un plugin recien cargado desde la interfaz).
    void adopt(const std::string& effectId, std::shared_ptr<FxProcessor> p) { map_[effectId] = std::move(p); }
    // Suelta los procesadores que ya no usa ningun efecto (el grafo vivo los mantiene
    // mientras los necesite).
    void retainOnly(const std::vector<std::string>& ids);
    FxProcessor* find(const std::string& effectId) const;
    size_t size() const { return map_.size(); }

private:
    std::map<std::string, std::shared_ptr<FxProcessor>> map_;
};

// Asigna un 'slot' estable a cada pista (hilo de interfaz).
class TrackSlots {
public:
    int slotFor(const std::string& trackId);
    void release(const std::string& trackId);
    // Libera los slots de pistas que ya no existen.
    void sync(const Project& p);
    int find(const std::string& trackId) const;

private:
    std::map<std::string, int> map_;
};

// Con 'fx' / 'inst' = nullptr se usan procesadores nuevos (exportacion, pruebas).
std::unique_ptr<RenderGraph> buildRenderGraph(const Project& project, const MediaPool& pool, TrackSlots& slots,
                                              FxRegistry* fx = nullptr, InstrumentRegistry* inst = nullptr);

// Ley de panorama: constante en potencia (-3 dB en el centro) para fuentes
// mono; balance (0 dB en el centro) para fuentes estereo.
void panGainsMono(float pan, float& l, float& r);
void panGainsStereo(float pan, float& l, float& r);

inline float dbToLin(float db) { return db <= -120.0f ? 0.0f : std::pow(10.0f, db / 20.0f); }

}  // namespace surge
