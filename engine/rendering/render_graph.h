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

#include "engine/timeline/project.h"

namespace surge {

constexpr int kMaxTracks = 256;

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

struct GTrack {
    int slot = 0;           // indice estable para estado de suavizado y medidores
    float volume = 1.0f;    // lineal, sin mute/solo
    float pan = 0.0f;
    bool audible = true;    // resultado de mute/solo
    bool invert = false;
    std::vector<GClip> clips;  // ordenados por inicio
    std::vector<AutoPoint> volumeAuto;  // automatizacion de volumen (vacia = sin automatizacion)
};

struct RenderGraph {
    uint64_t generation = 0;
    int sampleRate = 48000;
    float masterVolume = 1.0f;
    int64_t contentEnd = 0;
    std::vector<GTrack> tracks;
    std::vector<AudioBufferPtr> keepAlive;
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

std::unique_ptr<RenderGraph> buildRenderGraph(const Project& project, const MediaPool& pool, TrackSlots& slots);

// Ley de panorama: constante en potencia (-3 dB en el centro) para fuentes
// mono; balance (0 dB en el centro) para fuentes estereo.
void panGainsMono(float pan, float& l, float& r);
void panGainsStereo(float pan, float& l, float& r);

inline float dbToLin(float db) { return db <= -120.0f ? 0.0f : std::pow(10.0f, db / 20.0f); }

}  // namespace surge
