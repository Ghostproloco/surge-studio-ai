// Efecto que aloja un plugin VST3. Ver plugin_fx.h.
#include "services/plugins/plugin_fx.h"

#include <algorithm>
#include <cstring>

#include "engine/rendering/renderer.h"

namespace surge {

namespace {
constexpr int kMaxDelayedRead = 4096;  // delayedInput() lee como mucho esto (ver FxProcessor)
}

PluginFx::PluginFx(const PluginRef& ref, int sampleRate) : FxProcessor(FxType::Plugin, sampleRate), ref_(ref) {
    plugin_ = vst3::Plugin::load(ref.path, ref.uid, sampleRate, Renderer::kMaxBlock, error_);
    if (plugin_) {
        if (!ref.state.empty() && !plugin_->setState(ref.state))
            error_ = "El plugin no acepto el estado guardado: se usan sus valores por defecto.";
        applied_ = ref.state;
        latency_ = plugin_->latency();
    } else if (error_.empty()) {
        error_ = "No se pudo cargar el plugin.";
    }
    allocDelay();
}

PluginFx::PluginFx(std::unique_ptr<vst3::Plugin> plugin, const PluginRef& ref, int sampleRate)
    : FxProcessor(FxType::Plugin, sampleRate), plugin_(std::move(plugin)), ref_(ref), applied_(ref.state) {
    if (plugin_) latency_ = plugin_->latency();
    allocDelay();
}

PluginFx::~PluginFx() = default;

void PluginFx::allocDelay() {
    if (latency_ <= 0) return;
    const size_t len = size_t(latency_) + kMaxDelayedRead + size_t(Renderer::kMaxBlock);
    dl_.assign(len, 0.0f);
    dr_.assign(len, 0.0f);
    dpos_ = 0;
}

void PluginFx::syncState(const std::string& state) {
    if (!plugin_ || state.empty() || state == applied_) return;
    plugin_->setState(state);
    applied_ = state;
}

bool PluginFx::readState(std::string& out) {
    if (!plugin_ || !plugin_->getState(out)) return false;
    applied_ = out;
    return true;
}

void PluginFx::process(float* L, float* R, int n, const FxParams&, const FxContext& ctx) {
    if (latency_ > 0) {
        const size_t len = dl_.size();
        for (int i = 0; i < n; ++i) {
            dl_[dpos_] = L[i];
            dr_[dpos_] = R[i];
            dpos_ = (dpos_ + 1) % len;
        }
    }
    if (plugin_) plugin_->process(L, R, n, ctx.bpm);
}

void PluginFx::delayedInput(float* L, float* R, int n) {
    if (latency_ <= 0 || dl_.empty()) return;
    n = std::min(n, kMaxDelayedRead);
    const size_t len = dl_.size();
    // dpos_ apunta tras la ultima muestra escrita; la mas reciente retrasada es la de hace 'latency_'.
    size_t start = (dpos_ + len * 2 - size_t(n) - size_t(latency_)) % len;
    for (int i = 0; i < n; ++i) {
        L[i] = dl_[(start + size_t(i)) % len];
        R[i] = dr_[(start + size_t(i)) % len];
    }
}

void PluginFx::onReset() {
    if (plugin_) plugin_->reset();
    std::fill(dl_.begin(), dl_.end(), 0.0f);
    std::fill(dr_.begin(), dr_.end(), 0.0f);
}

PluginFx* asPluginFx(FxProcessor* p) {
    return (p && p->type() == FxType::Plugin) ? static_cast<PluginFx*>(p) : nullptr;
}

}  // namespace surge
