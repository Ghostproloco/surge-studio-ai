#pragma once
// Lo que tarda de verdad (crear una instrumental, masterizar, limpiar un audio, analizar una voz) sin parar la pantalla: en un hilo, o en
// el navegador en un trabajador aparte. Si el navegador no puede tener uno, se hace aqui y la pantalla espera, como antes.
// 'done' y 'failed' llegan en el hilo de la interfaz. Con 'cancel' en marcha, 'done' llega igual, con el resultado sin hacer.

#include <atomic>
#include <functional>
#include <memory>
#include <string>

#include "engine/rendering/render_graph.h"
#include "services/jobs/job_manager.h"
#include "services/jobs/remote_voice.h"
#include "services/jobs/remote_work.h"

namespace surge {

class App;

namespace heavy {

using Cancel = std::shared_ptr<std::atomic<bool>>;
using Progress = std::shared_ptr<std::atomic<double>>;

void beat(App& app, const std::string& label, const beat::BeatRequest& r, const beat::BuildOptions& o, int columns, Cancel cancel, Progress progress,
          std::function<void(std::shared_ptr<remote::Beat>)> done, JobManager::Failed failed);

// La mezcla de 'graph' de 0 a 'end' y su master.
void master(App& app, const std::string& label, std::shared_ptr<RenderGraph> graph, int64_t end, const MasterSettings& s, double bpm, Cancel cancel, Progress progress,
            std::function<void(std::shared_ptr<MasterPlan>)> done, JobManager::Failed failed);

void tempo(App& app, const std::string& label, std::shared_ptr<AudioBuffer> mono, bool wantKey, std::function<void(const remote::Heard&)> done, JobManager::Failed failed = nullptr);

// Estirar, afinar o limpiar un audio.
void derived(App& app, const std::string& label, const remote::Recipe& how, AudioBufferPtr source, std::shared_ptr<std::atomic<float>> progress,
             std::function<void(const remote::Derived&, std::shared_ptr<PeakCache>, bool cancelled)> done, JobManager::Failed failed);

// Las notas de una voz sola, de ese tramo. Vacio si se ha cancelado.
void notes(App& app, const std::string& label, AudioBufferPtr source, int64_t offset, int64_t length, std::shared_ptr<std::atomic<float>> progress,
           std::function<void(std::shared_ptr<tune::Analysis>)> done, JobManager::Failed failed);

// Donde respira en cada trozo (en mono, todos a la misma frecuencia).
void breaths(App& app, const std::string& label, std::vector<std::vector<float>> voices, int sampleRate, Cancel cancel, Progress progress,
             std::function<void(const remote::Breaths&)> done, JobManager::Failed failed = nullptr);

// Escuchar una voz: la mezcla de 'graph' de 'from' a 'to', o 'raw' si ya esta hecha.
void voice(App& app, const std::string& label, std::shared_ptr<RenderGraph> graph, int64_t from, int64_t to, std::shared_ptr<AudioBuffer> raw, const remote::VoiceAsk& q, Cancel cancel, Progress progress,
           std::function<void(std::shared_ptr<AudioBuffer> raw, std::shared_ptr<remote::VoiceHeard>)> done, JobManager::Failed failed);

// Dobles y armonias de esa mezcla. 'finish' guarda los audios (en el hilo de trabajo, si lo hay).
void parts(App& app, const std::string& label, std::shared_ptr<RenderGraph> graph, int64_t from, int64_t to, bool monoSource, const std::vector<vocal::PartKind>& kinds, const vocal::PartOptions& o, Cancel cancel,
           Progress progress, std::function<void(vocal::PartsResult&)> finish, std::function<void(std::shared_ptr<vocal::PartsResult>)> done, JobManager::Failed failed);

}  // namespace heavy
}  // namespace surge
