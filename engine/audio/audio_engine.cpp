#include "engine/audio/audio_engine.h"

#include <algorithm>
#include <chrono>
#include <cstring>

#include "miniaudio.h"

namespace surge {

struct AudioEngine::Impl {
    ma_context context{};
    bool contextOk = false;
    ma_context nullContext{};
    bool nullContextOk = false;
    ma_device device{};
    bool deviceOk = false;
    bool usingNull = false;
    std::vector<ma_device_info> outputs;

    // Estado de rampas del hilo de audio.
    bool rampIn = false;
};

AudioEngine::AudioEngine() : impl_(std::make_unique<Impl>()) {
    std::memset(tmpL_, 0, sizeof tmpL_);
    std::memset(tmpR_, 0, sizeof tmpR_);
    renderer_.setSampleRate(48000);
}

AudioEngine::~AudioEngine() {
    stopDevice();
    if (impl_->contextOk) ma_context_uninit(&impl_->context);
    if (impl_->nullContextOk) ma_context_uninit(&impl_->nullContext);
}

bool AudioEngine::initContext(std::string& error) {
    if (impl_->contextOk) return true;
    ma_context_config cc = ma_context_config_init();
    if (ma_context_init(nullptr, 0, &cc, &impl_->context) != MA_SUCCESS) {
        error = "No se pudo iniciar ningun sistema de audio del sistema operativo";
        return false;
    }
    impl_->contextOk = true;
    return true;
}

std::vector<std::string> AudioEngine::outputDevices() {
    std::vector<std::string> names;
    impl_->outputs.clear();
    if (!impl_->contextOk) return names;
    ma_device_info* play = nullptr;
    ma_uint32 nplay = 0;
    if (ma_context_get_devices(&impl_->context, &play, &nplay, nullptr, nullptr) != MA_SUCCESS) return names;
    for (ma_uint32 i = 0; i < nplay; ++i) {
        impl_->outputs.push_back(play[i]);
        names.emplace_back(play[i].name);
    }
    return names;
}

std::string AudioEngine::defaultOutputName() {
    if (impl_->outputs.empty()) outputDevices();
    for (auto& d : impl_->outputs)
        if (d.isDefault) return d.name;
    return impl_->outputs.empty() ? std::string() : std::string(impl_->outputs.front().name);
}

static void maDataCallback(ma_device* dev, void* output, const void* /*input*/, ma_uint32 frames) {
    auto* self = static_cast<AudioEngine*>(dev->pUserData);
    self->audioCallback(static_cast<float*>(output), static_cast<int>(frames));
}

bool AudioEngine::start(const AudioDeviceConfig& cfg, std::string& error) {
    stopDevice();
    config_ = cfg;
    if (!impl_->contextOk && !initContext(error)) return false;
    if (impl_->outputs.empty()) outputDevices();

    auto tryInit = [&](ma_context* ctx, const ma_device_id* id) -> bool {
        ma_device_config dc = ma_device_config_init(ma_device_type_playback);
        dc.playback.format = ma_format_f32;
        dc.playback.channels = 2;
        dc.playback.pDeviceID = id;
        dc.sampleRate = static_cast<ma_uint32>(cfg.sampleRate);
        dc.periodSizeInFrames = static_cast<ma_uint32>(std::clamp(cfg.bufferFrames, 32, 4096));
        dc.periods = 2;
        dc.performanceProfile = ma_performance_profile_low_latency;
        dc.noClip = MA_FALSE;  // recorte de seguridad al convertir a enteros
        dc.dataCallback = maDataCallback;
        dc.pUserData = this;
        return ma_device_init(ctx, &dc, &impl_->device) == MA_SUCCESS;
    };

    const ma_device_id* id = nullptr;
    for (auto& d : impl_->outputs)
        if (!cfg.outputName.empty() && cfg.outputName == d.name) id = &d.id;

    bool ok = tryInit(&impl_->context, id);
    if (!ok && id) ok = tryInit(&impl_->context, nullptr);  // volver al predeterminado
    impl_->usingNull = false;
    if (!ok) {
        // Sin hardware disponible: backend nulo para que el programa siga
        // siendo utilizable (edicion, exportacion). Se informa en la interfaz.
        if (!impl_->nullContextOk) {
            ma_backend nb[] = {ma_backend_null};
            ma_context_config cc = ma_context_config_init();
            impl_->nullContextOk = ma_context_init(nb, 1, &cc, &impl_->nullContext) == MA_SUCCESS;
        }
        if (impl_->nullContextOk) ok = tryInit(&impl_->nullContext, nullptr);
        impl_->usingNull = ok;
    }
    if (!ok) {
        error = "No se pudo abrir ningun dispositivo de salida";
        return false;
    }
    impl_->deviceOk = true;
    rtSampleRate_.store(static_cast<int>(impl_->device.sampleRate));
    renderer_.setSampleRate(static_cast<int>(impl_->device.sampleRate));
    renderer_.reset();
    overloads_.store(0);
    callbacks_.store(0);
    cpuLoadPeak_.store(0);
    if (ma_device_start(&impl_->device) != MA_SUCCESS) {
        ma_device_uninit(&impl_->device);
        impl_->deviceOk = false;
        error = "El dispositivo se abrio pero no pudo arrancar";
        return false;
    }
    return true;
}

void AudioEngine::stopDevice() {
    if (impl_->deviceOk) {
        ma_device_uninit(&impl_->device);  // espera a que termine el callback
        impl_->deviceOk = false;
    }
    playing_.store(false);
    rtPlaying_ = false;
}

bool AudioEngine::isRunning() const { return impl_->deviceOk; }

AudioEngineStats AudioEngine::stats() const {
    AudioEngineStats s;
    s.running = impl_->deviceOk;
    if (impl_->deviceOk) {
        const ma_device& d = impl_->device;
        s.backend = ma_get_backend_name(d.pContext->backend);
        s.deviceName = d.playback.name;
        s.sampleRate = static_cast<int>(d.sampleRate);
        s.bufferFrames = static_cast<int>(d.playback.internalPeriodSizeInFrames);
        s.periods = static_cast<int>(d.playback.internalPeriods);
        if (s.sampleRate > 0)
            s.reportedOutputLatencyMs = 1000.0 * double(s.bufferFrames) * std::max(1, s.periods) / s.sampleRate;
        s.nullBackend = impl_->usingNull;
    }
    s.cpuLoad = cpuLoad_.load();
    s.cpuLoadPeak = cpuLoadPeak_.load();
    s.overloads = overloads_.load();
    s.callbacks = callbacks_.load();
    return s;
}

void AudioEngine::setPreview(const AudioBuffer* buffer) {
    // Primero la orden de reinicio y despues el bufer: en el peor caso el
    // reinicio se aplica al bufer anterior y el nuevo empieza un bloque mas
    // tarde; nunca se reproduce el nuevo desde la posicion del anterior.
    previewRestart_.store(true, std::memory_order_release);
    previewBuf_.store(buffer, std::memory_order_release);
}

double AudioEngine::previewProgress() const {
    const AudioBuffer* pb = previewBuf_.load();
    if (!pb || pb->frames == 0) return 0.0;
    return double(previewPos_.load()) / double(pb->frames);
}

void AudioEngine::play() { playRequest_.store(1, std::memory_order_release); }
void AudioEngine::pause() { playRequest_.store(0, std::memory_order_release); }

void AudioEngine::seek(int64_t samples) {
    samples = std::max<int64_t>(0, samples);
    seekRequest_.store(samples, std::memory_order_release);
    if (!impl_->deviceOk && !playing_.load()) {
        // Nadie esta ejecutando el callback: se aplica directamente.
        position_.store(samples);
        pos_ = samples;
        seekRequest_.store(-1);
    }
}

void AudioEngine::setLoop(bool enabled, int64_t start, int64_t end) {
    loopStart_.store(start);
    loopEnd_.store(end);
    loopEnabled_.store(enabled && end > start);
}

void AudioEngine::publish(std::unique_ptr<RenderGraph> graph) {
    graph->generation = nextGeneration_++;
    const RenderGraph* raw = graph.get();
    live_.push_back(std::move(graph));
    latest_.store(raw, std::memory_order_release);
    collectGarbage();
}

void AudioEngine::collectGarbage() {
    const RenderGraph* latest = latest_.load(std::memory_order_acquire);
    // Si el dispositivo no esta en marcha, nadie usa los grafos antiguos.
    const uint64_t ack = impl_->deviceOk ? ackGeneration_.load(std::memory_order_acquire)
                                         : (latest ? latest->generation : 0);
    live_.erase(std::remove_if(live_.begin(), live_.end(),
                               [&](const std::unique_ptr<RenderGraph>& g) {
                                   return g.get() != latest && g->generation < ack;
                               }),
                live_.end());
}

void AudioEngine::audioCallback(float* out, int frames) {
    const auto t0 = std::chrono::steady_clock::now();
    callbacks_.fetch_add(1, std::memory_order_relaxed);
    const RenderGraph* graph = latest_.load(std::memory_order_acquire);
    if (graph) ackGeneration_.store(graph->generation, std::memory_order_release);

    int done = 0;
    while (done < frames) {
        const int n = std::min(Renderer::kMaxBlock, frames - done);
        float* o = out + size_t(done) * 2;
        const int desired = playRequest_.load(std::memory_order_acquire);
        float g0 = 1.0f, g1 = 1.0f;
        bool stopAfter = false;
        int64_t jumpTo = -1;

        if (!rtPlaying_) {
            int64_t s = seekRequest_.exchange(-1, std::memory_order_acq_rel);
            if (s >= 0) pos_ = s;
            if (!desired) {
                std::fill(o, o + size_t(n) * 2, 0.0f);
                position_.store(pos_, std::memory_order_release);
                done += n;
                continue;
            }
            rtPlaying_ = true;
            playing_.store(true, std::memory_order_release);
            g0 = 0.0f;
            impl_->rampIn = false;
        } else if (!desired) {
            g1 = 0.0f;
            stopAfter = true;
        } else {
            int64_t s = seekRequest_.exchange(-1, std::memory_order_acq_rel);
            if (s >= 0) {
                g1 = 0.0f;  // fundido de salida en la posicion anterior
                jumpTo = s;
            } else if (impl_->rampIn) {
                g0 = 0.0f;
                impl_->rampIn = false;
            }
        }

        // Render con loop.
        const bool le = loopEnabled_.load(std::memory_order_relaxed);
        const int64_t ls = loopStart_.load(std::memory_order_relaxed);
        const int64_t lend = loopEnd_.load(std::memory_order_relaxed);
        int seg = 0;
        int64_t p = pos_;
        while (seg < n) {
            int m = n - seg;
            bool clamped = false;
            if (le && p < lend && p + m >= lend) {
                m = int(lend - p);
                clamped = true;
            }
            if (m > 0) {
                if (graph)
                    renderer_.render(*graph, p, m, tmpL_ + seg, tmpR_ + seg, &meters_);
                else {
                    std::fill(tmpL_ + seg, tmpL_ + seg + m, 0.0f);
                    std::fill(tmpR_ + seg, tmpR_ + seg + m, 0.0f);
                }
            }
            p += m;
            seg += m;
            if (clamped) p = ls;
        }
        pos_ = p;

        const float inv = 1.0f / float(n);
        for (int i = 0; i < n; ++i) {
            const float g = (g0 == g1) ? g0 : g0 + (g1 - g0) * float(i + 1) * inv;
            o[2 * i] = tmpL_[i] * g;
            o[2 * i + 1] = tmpR_[i] * g;
        }
        if (stopAfter) {
            rtPlaying_ = false;
            playing_.store(false, std::memory_order_release);
        }
        if (jumpTo >= 0) {
            pos_ = jumpTo;
            impl_->rampIn = true;
        }
        position_.store(pos_, std::memory_order_release);
        done += n;
    }

    // Preescucha (se suma tras el transporte, a -3 dB).
    if (const AudioBuffer* pb = previewBuf_.load(std::memory_order_acquire)) {
        if (previewRestart_.exchange(false, std::memory_order_acq_rel)) previewPos_.store(0);
        int64_t pp = previewPos_.load(std::memory_order_relaxed);
        const int nch = pb->numChannels();
        const float g = 0.7071f;
        for (int i = 0; i < frames && pp < pb->frames; ++i, ++pp) {
            const float l = pb->channel(0)[pp];
            const float r = nch > 1 ? pb->channel(1)[pp] : l;
            out[2 * i] += l * g;
            out[2 * i + 1] += r * g;
        }
        previewPos_.store(pp, std::memory_order_relaxed);
        if (pp >= pb->frames) {
            const AudioBuffer* expected = pb;
            previewBuf_.compare_exchange_strong(expected, nullptr);
        }
    }

    const auto t1 = std::chrono::steady_clock::now();
    const double elapsed = std::chrono::duration<double>(t1 - t0).count();
    const int sr = rtSampleRate_.load(std::memory_order_relaxed);
    const double budget = sr > 0 ? double(frames) / sr : 1.0;
    const float load = float(elapsed / budget);
    const float prev = cpuLoad_.load(std::memory_order_relaxed);
    cpuLoad_.store(prev * 0.95f + load * 0.05f, std::memory_order_relaxed);
    if (load > cpuLoadPeak_.load(std::memory_order_relaxed)) cpuLoadPeak_.store(load, std::memory_order_relaxed);
    if (load > 0.9f) overloads_.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace surge
