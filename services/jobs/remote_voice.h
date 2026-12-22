#pragma once
// Mas trabajos largos que se pueden hacer fuera de aqui (remote_work.h): los que escuchan o rehacen un audio. Estirarlo, afinarlo y
// limpiarlo; y de una voz, sus notas, sus respiraciones, su analisis y sus dobles y armonias.

#include <functional>

#include "services/jobs/remote_work.h"
#include "services/restore/clip_restore.h"
#include "services/smartedit/smart_edit.h"
#include "services/tune/clip_tune.h"
#include "services/vocal/vocal_analysis.h"
#include "services/vocal/vocal_parts.h"

namespace surge::remote {

// Hace un encargo de los de este archivo. Falso si 'kind' no es suyo.
bool runVoice(const std::string& kind, const Pack& order, std::atomic<double>* progress, Pack& answer);

// La version estirada, afinada o limpiada de un audio, como dice el clip.
struct Recipe {
    enum Op { Stretch, Tune, Restore } op = Stretch;
    Clip clip;  // solo cuentan sus ajustes de esa operacion
    std::shared_ptr<const pitch::Track> track;  // afinar: el analisis de ese mismo tramo, si ya esta hecho
};
struct Derived {
    AudioBufferPtr audio;    // vacio si se ha cancelado o no se ha podido
    restore::Report report;  // limpiar: lo reparado
};
Derived makeDerived(const Recipe& r, const AudioBuffer& source, const std::function<bool(float)>& progress);
std::string derivedOrder(const Recipe& r);
bool derivedAnswer(const Pack& answer, Derived& out);

// Las notas de una voz sola, en mono.
tune::Analysis hearNotes(const AudioBuffer& mono, const std::function<bool(float)>& progress);
bool notesAnswer(const Pack& answer, tune::Analysis& out);

// Donde respira, en uno o varios trozos puestos uno detras de otro en 'mono'.
using Breaths = std::vector<std::vector<smartedit::Range>>;
Breaths hearBreaths(const AudioBuffer& mono, const std::vector<int64_t>& lengths, const std::atomic<bool>* cancel, std::atomic<double>* progress);
std::string breathsOrder(const std::vector<int64_t>& lengths);
bool breathsAnswer(const Pack& answer, Breaths& out);

// El analisis de una toma y, si se pide, la cadena que le va, probada con ella.
struct VoiceAsk {
    bool plan = false;
    vocal::ChainOptions options;
    double bpm = 120;
    std::shared_ptr<const vocal::Report> known;  // ya analizada: solo la cadena
};
struct VoiceHeard {
    vocal::Report report;
    vocal::ChainPlan plan;
    bool planned = false;
};
VoiceHeard hearVoice(const AudioBuffer& raw, const VoiceAsk& q, const std::atomic<bool>* cancel, std::atomic<double>* progress);
std::string voiceOrder(const VoiceAsk& q);
bool voiceAnswer(const Pack& answer, VoiceHeard& out);

// Dobles y armonias de una voz en mono (vocal::makeParts).
std::string partsOrder(const std::vector<vocal::PartKind>& kinds, const vocal::PartOptions& o);
bool partsAnswer(const Pack& answer, vocal::PartsResult& out);

}  // namespace surge::remote
