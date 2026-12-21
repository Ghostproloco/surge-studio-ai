#pragma once
// Efecto insertado que aloja un plugin VST3 (FxType::Plugin).
//
// Si el plugin no se puede cargar (no esta instalado, otra arquitectura, falla al
// iniciarse), el efecto deja pasar el audio sin tocarlo y error() explica el motivo:
// el proyecto se abre igual y conserva el estado guardado del plugin.

#include <memory>
#include <string>
#include <vector>

#include "dsp/effects/fx_processor.h"
#include "engine/timeline/project.h"
#include "services/plugins/vst3_host.h"

namespace surge {

class PluginFx final : public FxProcessor {
public:
    // Carga el plugin de 'ref' y le aplica su estado guardado.
    PluginFx(const PluginRef& ref, int sampleRate);
    // Usa una instancia ya cargada (al anadir el plugin desde la interfaz).
    PluginFx(std::unique_ptr<vst3::Plugin> plugin, const PluginRef& ref, int sampleRate);
    ~PluginFx() override;

    vst3::Plugin* plugin() { return plugin_.get(); }
    const std::string& error() const { return error_; }
    // Mismo paquete y clase que 'ref'.
    bool sameIdentity(const PluginRef& ref) const { return ref.path == ref_.path && ref.uid == ref_.uid; }
    // Aplica 'state' si no es el ultimo aplicado o leido (deshacer, abrir proyecto). Hilo de interfaz.
    void syncState(const std::string& state);
    // Lee el estado actual del plugin (y lo recuerda como aplicado). Hilo de interfaz.
    bool readState(std::string& out);

    void process(float* L, float* R, int n, const FxParams& p, const FxContext& ctx) override;
    int latency() const override { return latency_; }
    void delayedInput(float* L, float* R, int n) override;

protected:
    void onReset() override;
    void onParams(const float*, const FxContext&) override {}
    void run(float*, float*, int) override {}

private:
    void allocDelay();
    std::unique_ptr<vst3::Plugin> plugin_;
    PluginRef ref_;
    std::string applied_;
    std::string error_;
    int latency_ = 0;
    // Entrada retrasada 'latency_' muestras (puenteo de un plugin con latencia).
    std::vector<float> dl_, dr_;
    size_t dpos_ = 0;
};

// Plugin de un procesador, o nullptr si no es un PluginFx.
PluginFx* asPluginFx(FxProcessor* p);

}  // namespace surge
