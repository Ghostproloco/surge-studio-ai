#pragma once
// Trabajos largos que se pueden hacer fuera de aqui: entra un texto y, si hace falta, un audio, y sale lo mismo. En el navegador
// los hace un trabajador (web/obrero.js) con su propia copia del programa: la pagina no se para, cancelar es inmediato y la
// memoria que gastan se devuelve al acabar. En el escritorio no hacen falta: van en un hilo y se llama a la funcion de siempre.

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "dsp/analysis/tempo_key.h"
#include "engine/audio/audio_buffer.h"
#include "services/beat/beat.h"
#include "services/mastering/mastering.h"

namespace surge::remote {

struct Pack {
    std::string text;
    AudioBufferPtr audio;
};

// Hace el trabajo 'kind' ("beat", "master", "tempo") aqui mismo. Lanza si el encargo no se entiende.
Pack run(const std::string& kind, const Pack& order, std::atomic<double>* progress);

// Una instrumental, y como queda para oirla: a la frecuencia de la tarjeta de sonido y con los picos para dibujar su onda.
struct Beat {
    beat::BeatBuild build;  // sin 'audio': esta en 'heard'
    AudioBufferPtr heard;
    std::vector<float> wave;
};
Beat makeBeat(const beat::BeatRequest& r, const beat::BuildOptions& o, int listenRate, int columns, const std::atomic<bool>* cancel, std::atomic<double>* progress);
Pack beatOrder(const beat::BeatRequest& r, const beat::BuildOptions& o, int listenRate, int columns);
bool beatAnswer(const Pack& answer, const beat::BeatRequest& r, Beat& out);  // falso si no se entiende

// El master de una mezcla (el audio va en el encargo).
std::string masterOrder(const MasterSettings& s, double bpm);
bool masterAnswer(const Pack& answer, MasterPlan& out);

// El tempo y la tonalidad de un audio en mono.
struct Heard {
    analysis::TempoResult tempo;
    analysis::MixKey key;
};
Heard listen(const AudioBuffer& mono, bool wantKey, const std::atomic<bool>* cancel, std::atomic<double>* progress);
std::string tempoOrder(bool wantKey);
bool tempoAnswer(const Pack& answer, Heard& out);

}  // namespace surge::remote
