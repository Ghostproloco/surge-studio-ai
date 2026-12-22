#include "engine/audio/audio_engine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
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
    std::vector<ma_device_info> inputs;
    bool duplex = false;
    std::string inputError;

    // Estado de rampas del hilo de audio.
    bool rampIn = false;
};

// ---------------------------------------------------------------------------
// Cola SPSC
// ---------------------------------------------------------------------------

SpscFloatRing::SpscFloatRing(size_t capacityPow2, size_t growTo) : buf_(capacityPow2, 0.0f), mask_(capacityPow2 - 1), growTo_(growTo) {}

size_t SpscFloatRing::room(size_t wanted) {
    const uint64_t w = w_.load(std::memory_order_relaxed), r = r_.load(std::memory_order_acquire);
    while (buf_.size() - size_t(w - r) < wanted && buf_.size() < growTo_) {
        try {
            std::vector<float> more(buf_.size() * 2);
            for (uint64_t i = r; i < w; ++i) more[size_t(i) & (more.size() - 1)] = buf_[size_t(i) & mask_];
            buf_.swap(more);
            mask_ = buf_.size() - 1;
        } catch (const std::exception&) {  // sin memoria: como si no pudiera crecer
            growTo_ = 0;
        }
    }
    return buf_.size() - size_t(w - r);
}

size_t SpscFloatRing::write(const float* data, size_t n) {
    n = std::min(n, room(n));
    const uint64_t w = w_.load(std::memory_order_relaxed);
    for (size_t i = 0; i < n; ++i) buf_[size_t(w + i) & mask_] = data ? data[i] : 0.0f;
    w_.store(w + n, std::memory_order_release);
    return n;
}

size_t SpscFloatRing::read(float* out, size_t maxN) {
    const uint64_t r = r_.load(std::memory_order_relaxed);
    const uint64_t w = w_.load(std::memory_order_acquire);
    const size_t n = std::min(maxN, size_t(w - r));
    for (size_t i = 0; i < n; ++i) out[i] = buf_[size_t(r + i) & mask_];
    r_.store(r + n, std::memory_order_release);
    return n;
}

size_t SpscFloatRing::available() const {
    return size_t(w_.load(std::memory_order_acquire) - r_.load(std::memory_order_acquire));
}

void SpscFloatRing::reset() { r_.store(w_.load()); }

// ---------------------------------------------------------------------------

#ifdef SURGE_NO_THREADS
static constexpr size_t kRingLimit = size_t(1) << 27;  // 46 minutos en mono: 512 MB
#else
static constexpr size_t kRingLimit = 0;
#endif

AudioEngine::AudioEngine() : impl_(std::make_unique<Impl>()), ring_(size_t(1) << 22, kRingLimit) {
    std::memset(tmpL_, 0, sizeof tmpL_);
    std::memset(tmpR_, 0, sizeof tmpR_);
    renderer_.setSampleRate(48000);
    buildClicks(48000);
}

void AudioEngine::buildClicks(int sr) {
    // Clic corto: seno con caida exponencial (30 ms). El primer tiempo del compas, mas agudo.
    const int len = std::max(1, sr * 30 / 1000);
    clickHi_.assign(size_t(len), 0.0f);
    clickLo_.assign(size_t(len), 0.0f);
    for (int i = 0; i < len; ++i) {
        const double t = double(i) / sr;
        const double env = std::exp(-t / 0.006);
        clickHi_[size_t(i)] = float(std::sin(2 * 3.14159265358979 * 1760.0 * t) * env);
        clickLo_[size_t(i)] = float(std::sin(2 * 3.14159265358979 * 1100.0 * t) * env);
    }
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

std::vector<std::string> AudioEngine::inputDevices() {
    std::vector<std::string> names;
    impl_->inputs.clear();
    if (!impl_->contextOk) return names;
    ma_device_info* cap = nullptr;
    ma_uint32 ncap = 0;
    if (ma_context_get_devices(&impl_->context, nullptr, nullptr, &cap, &ncap) != MA_SUCCESS) return names;
    for (ma_uint32 i = 0; i < ncap; ++i) {
        impl_->inputs.push_back(cap[i]);
        names.emplace_back(cap[i].name);
    }
    return names;
}

std::string AudioEngine::defaultOutputName() {
    if (impl_->outputs.empty()) outputDevices();
    for (auto& d : impl_->outputs)
        if (d.isDefault) return d.name;
    return impl_->outputs.empty() ? std::string() : std::string(impl_->outputs.front().name);
}

static void maDataCallback(ma_device* dev, void* output, const void* input, ma_uint32 frames) {
    auto* self = static_cast<AudioEngine*>(dev->pUserData);
    self->audioCallback(static_cast<float*>(output), static_cast<const float*>(input), static_cast<int>(frames));
}

bool AudioEngine::start(const AudioDeviceConfig& cfg, std::string& error) {
    stopDevice();
    config_ = cfg;
    if (!impl_->contextOk && !initContext(error)) return false;
    if (impl_->outputs.empty()) outputDevices();

    impl_->inputError.clear();
    impl_->duplex = false;
    if (cfg.inputEnabled && impl_->inputs.empty()) inputDevices();
    int wantIn = std::clamp(cfg.inputChannels, 0, kMaxInputChannels);
    auto tryInitEx = [&](ma_context* ctx, const ma_device_id* id, bool duplex, const ma_device_id* inId) -> bool {
        ma_device_config dc = ma_device_config_init(duplex ? ma_device_type_duplex : ma_device_type_playback);
        dc.playback.format = ma_format_f32;
        dc.playback.channels = 2;
        dc.playback.pDeviceID = id;
        if (duplex) {
            dc.capture.format = ma_format_f32;
            // Todos los canales del dispositivo (interfaces de varias entradas) o los pedidos.
            dc.capture.channels = ma_uint32(wantIn);
            dc.capture.pDeviceID = inId;
            dc.capture.shareMode = ma_share_mode_shared;
        }
        dc.sampleRate = static_cast<ma_uint32>(cfg.sampleRate);
        dc.periodSizeInFrames = static_cast<ma_uint32>(std::clamp(cfg.bufferFrames, 32, 4096));
        dc.periods = 2;
        dc.performanceProfile = ma_performance_profile_low_latency;
        dc.noClip = MA_FALSE;  // recorte de seguridad al convertir a enteros
        dc.dataCallback = maDataCallback;
        dc.pUserData = this;
        return ma_device_init(ctx, &dc, &impl_->device) == MA_SUCCESS;
    };
    auto tryInit = [&](ma_context* ctx, const ma_device_id* id) -> bool {
        if (cfg.inputEnabled && ctx == &impl_->context) {
            const ma_device_id* inId = nullptr;
            for (auto& d : impl_->inputs)
                if (!cfg.inputName.empty() && cfg.inputName == d.name) inId = &d.id;
            const ma_device_id* usedIn = inId;
            bool okIn = tryInitEx(ctx, id, true, inId);
            if (!okIn && inId) {
                usedIn = nullptr;
                okIn = tryInitEx(ctx, id, true, nullptr);
            }
            if (okIn) {
                // Mas canales de los que se manejan: se vuelve a abrir con el maximo.
                if (int(impl_->device.capture.channels) > kMaxInputChannels) {
                    ma_device_uninit(&impl_->device);
                    wantIn = kMaxInputChannels;
                    if (!tryInitEx(ctx, id, true, usedIn)) return false;
                }
                impl_->duplex = true;
                inCh_.store(std::clamp(int(impl_->device.capture.channels), 1, kMaxInputChannels),
                            std::memory_order_release);
                return true;
            }
            impl_->inputError = "No se pudo abrir la entrada de audio (sin microfono, sin permiso o en uso)";
        }
        return tryInitEx(ctx, id, false, nullptr);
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
    buildClicks(static_cast<int>(impl_->device.sampleRate));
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

bool AudioEngine::inputActive() const { return impl_->deviceOk && impl_->duplex; }

void AudioEngine::takeInputPeaks(float& l, float& r) {
    const int n = inputChannels();
    l = inPeak_[0].exchange(0.0f);
    r = n > 1 ? inPeak_[1].exchange(0.0f) : l;
}

void AudioEngine::setMonitoring(bool on, float gainDb) {
    monitorGain_.store(std::pow(10.0f, gainDb / 20.0f));
    monitor_.store(on);
}

void AudioEngine::setMetronome(bool enabled, double bpm, int beatsPerBar, float gainDb) {
    metroBpm_.store(std::clamp(bpm, 20.0, 400.0));
    metroBeats_.store(std::clamp(beatsPerBar, 1, 32));
    metroGain_.store(std::pow(10.0f, gainDb / 20.0f));
    metroOn_.store(enabled);
}

void AudioEngine::playWithCountIn(int64_t frames) {
    countInRequest_.store(std::max<int64_t>(0, frames), std::memory_order_release);
    play();
}

void AudioEngine::setRecording(bool on) {
    if (on && !recArmed_.load()) {
        recStart_.store(-1);
        captureDropped_.store(0);
        captureOwed_ = 0;
    }
    recArmed_.store(on, std::memory_order_release);
}

// Lo que no cabe se pierde, pero en cuanto hay sitio entra en su lugar el mismo rato de silencio: lo que viene detras no se
// adelanta. Solo cuadros enteros, para no cruzar los canales.
void AudioEngine::capture(const float* in, size_t frames, size_t ch) {
    const size_t room = ring_.room((size_t(captureOwed_) + frames) * ch) / ch;
    const size_t owed = std::min(size_t(captureOwed_), room);
    ring_.write(nullptr, owed * ch);
    captureOwed_ -= owed;
    const size_t fits = captureOwed_ ? 0 : std::min(frames, room - owed);
    ring_.write(in, fits * ch);
    if (fits < frames) {
        captureOwed_ += frames - fits;
        captureDropped_.fetch_add(frames - fits, std::memory_order_relaxed);
    }
}

void AudioEngine::setInputChannels(int n) {
    if (impl_->deviceOk) return;
    inCh_.store(std::clamp(n, 1, kMaxInputChannels), std::memory_order_release);
}

int AudioEngine::takeInputPeaksAll(float* out, int maxCh) {
    const int n = std::min(inputChannels(), maxCh);
    for (int c = 0; c < n; ++c) out[c] = inPeak_[c].exchange(0.0f);
    return n;
}

size_t AudioEngine::drainCapture(std::vector<float>& out) {
    size_t total = 0;
    float tmp[4096];
    for (;;) {
        const size_t n = ring_.read(tmp, 4096);
        if (n == 0) break;
        out.insert(out.end(), tmp, tmp + n);
        total += n;
    }
    return total;
}

void AudioEngine::startLatencyTest(const AudioBuffer* signal, int64_t tailFrames) {
    testTail_.store(tailFrames);
    captureOwed_ = 0;
    testRestart_.store(true, std::memory_order_release);
    testBuf_.store(signal, std::memory_order_release);
}

void AudioEngine::addMetronome(float* L, float* R, int64_t transportPos, int n, bool countIn) {
    const int sr = rtSampleRate_.load(std::memory_order_relaxed);
    const double spb = 60.0 * sr / metroBpm_.load(std::memory_order_relaxed);
    const int beats = metroBeats_.load(std::memory_order_relaxed);
    const float g = metroGain_.load(std::memory_order_relaxed) * 0.5f;
    const int64_t len = int64_t(clickHi_.size());
    if (spb < 1 || len == 0) return;
    (void)countIn;
    for (int i = 0; i < n; ++i) {
        const int64_t p = transportPos + i;
        const int64_t beat = int64_t(std::floor(double(p) / spb));
        const int64_t t = p - int64_t(std::llround(double(beat) * spb));
        if (t < 0 || t >= len) continue;
        const float v = (beat % beats == 0 ? clickHi_[size_t(t)] : clickLo_[size_t(t)]) * g;
        L[i] += v;
        R[i] += v;
    }
}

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
        if (impl_->duplex) {
            s.inputRunning = true;
            s.inputDeviceName = d.capture.name;
            s.inputChannels = inputChannels();
            const int ip = static_cast<int>(d.capture.internalPeriodSizeInFrames);
            if (s.sampleRate > 0)
                s.reportedInputLatencyMs =
                    1000.0 * double(ip) * std::max<int>(1, int(d.capture.internalPeriods)) / s.sampleRate;
        }
    }
    s.inputError = impl_->inputError;
    s.cpuLoad = cpuLoad_.load();
    s.cpuLoadPeak = cpuLoadPeak_.load();
    s.overloads = overloads_.load();
    s.callbacks = callbacks_.load();
    return s;
}

void AudioEngine::setPreview(const AudioBuffer* buffer, bool keepPlace) {
    // Primero la orden de reinicio y despues el bufer: en el peor caso el
    // reinicio se aplica al bufer anterior y el nuevo empieza un bloque mas
    // tarde; nunca se reproduce el nuevo desde la posicion del anterior
    // (salvo que se pida, para comparar dos versiones de la misma toma).
    if (!keepPlace || !previewActive()) {
        previewSeek_.store(-1.0, std::memory_order_relaxed);  // un salto pedido para el anterior no vale para este
        previewRestart_.store(true, std::memory_order_release);
    }
    previewBuf_.store(buffer, std::memory_order_release);
}

double AudioEngine::previewProgress() const {
    const AudioBuffer* pb = previewBuf_.load();
    if (!pb || pb->frames == 0) return 0.0;
    return double(previewPos_.load()) / double(pb->frames);
}

void AudioEngine::seekPreview(double fraction) { previewSeek_.store(std::clamp(fraction, 0.0, 1.0), std::memory_order_release); }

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

void AudioEngine::audioCallback(float* out, const float* in, int frames) {
    const auto t0 = std::chrono::steady_clock::now();
    callbacks_.fetch_add(1, std::memory_order_relaxed);
    const RenderGraph* graph = latest_.load(std::memory_order_acquire);
    if (graph) ackGeneration_.store(graph->generation, std::memory_order_release);
    const int inCh = inCh_.load(std::memory_order_acquire);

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
                // Parado: solo suenan los instrumentos tocados en vivo (y sus colas).
                if (graph && graph->instrumentsActive()) {
                    renderer_.render(*graph, pos_, n, tmpL_, tmpR_, &meters_, false);
                    for (int i = 0; i < n; ++i) {
                        o[2 * i] = tmpL_[i];
                        o[2 * i + 1] = tmpR_[i];
                    }
                } else {
                    std::fill(o, o + size_t(n) * 2, 0.0f);
                }
                position_.store(pos_, std::memory_order_release);
                done += n;
                continue;
            }
            rtPlaying_ = true;
            playing_.store(true, std::memory_order_release);
            // Al arrancar, los efectos empiezan sin colas de la reproduccion anterior.
            renderer_.reset();
            g0 = 0.0f;
            impl_->rampIn = false;
            countInLeft_ = countInRequest_.exchange(0, std::memory_order_acq_rel);
            countInPos_ = 0;
            countInActive_.store(countInLeft_ > 0, std::memory_order_release);
        } else if (countInLeft_ > 0 && !desired) {
            // Parada durante la cuenta previa: no se ha reproducido nada del proyecto.
            countInLeft_ = 0;
            countInActive_.store(false, std::memory_order_release);
            rtPlaying_ = false;
            playing_.store(false, std::memory_order_release);
            std::fill(o, o + size_t(n) * 2, 0.0f);
            done += n;
            continue;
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

        // Cuenta previa: solo clics; el transporte no avanza ni se graba.
        if (countInLeft_ > 0) {
            const int m = int(std::min<int64_t>(n, countInLeft_));
            std::fill(tmpL_, tmpL_ + m, 0.0f);
            std::fill(tmpR_, tmpR_ + m, 0.0f);
            addMetronome(tmpL_, tmpR_, countInPos_, m, true);
            for (int i = 0; i < m; ++i) {
                o[2 * i] = tmpL_[i];
                o[2 * i + 1] = tmpR_[i];
            }
            countInPos_ += m;
            countInLeft_ -= m;
            if (countInLeft_ == 0) {
                countInActive_.store(false, std::memory_order_release);
                impl_->rampIn = true;  // el proyecto arranca justo detras del ultimo clic
            }
            done += m;
            continue;
        }

        // Grabacion: la entrada de este bloque corresponde a la posicion del transporte
        // con que empieza (la compensacion de latencia se aplica al crear el clip).
        if (in && recArmed_.load(std::memory_order_acquire)) {
            int64_t expected = -1;
            recStart_.compare_exchange_strong(expected, pos_, std::memory_order_acq_rel);
            capture(in + size_t(done) * size_t(inCh), size_t(n), size_t(inCh));
        }

        // Render con loop.
        const bool metro = metroOn_.load(std::memory_order_relaxed);
        if (metro) {
            std::fill(metL_, metL_ + n, 0.0f);
            std::fill(metR_, metR_ + n, 0.0f);
        }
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
                if (metro) addMetronome(metL_ + seg, metR_ + seg, p, m, false);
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
        if (metro && !stopAfter && jumpTo < 0)
            for (int i = 0; i < n; ++i) {
                o[2 * i] += metL_[i];
                o[2 * i + 1] += metR_[i];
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

    // Entrada: medidor y monitorizacion por software.
    if (in) {
        auto atomicMax = [](std::atomic<float>& a, float v) {
            float cur = a.load(std::memory_order_relaxed);
            while (v > cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {
            }
        };
        for (int c = 0; c < inCh; ++c) {
            float pk = 0.0f;
            for (int i = 0; i < frames; ++i) pk = std::max(pk, std::fabs(in[size_t(i) * size_t(inCh) + size_t(c)]));
            atomicMax(inPeak_[c], pk);
        }
        if (monitor_.load(std::memory_order_relaxed)) {
            // Entradas 1 y 2 a izquierda y derecha (una entrada mono, a los dos lados).
            const float mg = monitorGain_.load(std::memory_order_relaxed);
            const size_t c1 = inCh > 1 ? 1 : 0;
            for (int i = 0; i < frames; ++i) {
                out[2 * i] += in[size_t(i) * size_t(inCh)] * mg;
                out[2 * i + 1] += in[size_t(i) * size_t(inCh) + c1] * mg;
            }
        }
    }

    // Preescucha (se suma tras el transporte, a -3 dB).
    if (const AudioBuffer* pb = previewBuf_.load(std::memory_order_acquire)) {
        const bool restart = previewRestart_.exchange(false, std::memory_order_acq_rel);
        if (restart) previewPos_.store(0);
        int64_t pp = previewPos_.load(std::memory_order_relaxed);
        const bool loop = previewLoop_.load(std::memory_order_relaxed);
        const float g = 0.7071f;
        // Cambio de version a mitad, o salto a otro punto: lo que sonaba se apaga mientras entra lo nuevo (la interfaz
        // conserva los dos).
        const AudioBuffer* from = !restart && previewNow_ && previewNow_ != pb ? previewNow_ : nullptr;
        int64_t old = pp;
        const double seek = previewSeek_.exchange(-1.0, std::memory_order_acq_rel);
        const bool jump = seek >= 0.0 && pb->frames > 0;
        if (jump) {
            pp = std::min(pb->frames - 1, int64_t(seek * double(pb->frames)));
            if (!restart && !from && previewNow_ == pb) from = pb;
        }
        const int fade = std::min(frames, std::max(1, outputRate() / 200));
        for (int i = 0; i < frames; ++i, ++pp, ++old) {
            if (pp >= pb->frames) {
                if (!loop) break;
                pp = 0;
                if (!jump) old = 0;
            }
            float l = pb->channel(0)[pp], r = pb->numChannels() > 1 ? pb->channel(1)[pp] : l;
            if ((from || jump) && i < fade) {
                const float t = float(i) / float(fade);
                const bool sounds = from && old < from->frames;
                const float a = sounds ? from->channel(0)[old] : 0.0f;
                const float b = sounds && from->numChannels() > 1 ? from->channel(1)[old] : a;
                l = l * t + a * (1 - t);
                r = r * t + b * (1 - t);
            }
            out[2 * i] += previewLast_[0] = l * g;
            out[2 * i + 1] += previewLast_[1] = r * g;
        }
        previewNow_ = pb;
        previewPos_.store(pp, std::memory_order_relaxed);
        if (pp >= pb->frames && !loop) {
            previewLast_[0] = previewLast_[1] = 0.0f;
            const AudioBuffer* expected = pb;
            previewBuf_.compare_exchange_strong(expected, nullptr);
        }
    } else if (previewNow_) {
        // Se ha parado: el bufer puede no existir ya, asi que se apaga su ultima muestra.
        const int fade = std::min(frames, std::max(1, outputRate() / 200));
        for (int i = 0; i < fade; ++i) {
            const float t = 1.0f - float(i + 1) / float(fade);
            out[2 * i] += previewLast_[0] * t;
            out[2 * i + 1] += previewLast_[1] * t;
        }
        previewNow_ = nullptr;
    }

    spectrum_.push(out, frames);  // sin esperas: si la interfaz no lee, se descarta

    // Prueba de latencia de ida y vuelta: la senal sustituye a toda la salida y la
    // entrada se captura desde la misma muestra, de modo que el retardo medido es
    // el real del sistema (convertidores, controlador y bufferes).
    if (const AudioBuffer* tb = testBuf_.load(std::memory_order_acquire)) {
        if (testRestart_.exchange(false, std::memory_order_acq_rel)) testPos_ = 0;
        const int64_t total = tb->frames + testTail_.load(std::memory_order_relaxed);
        const float* src = tb->channel(0);
        for (int i = 0; i < frames; ++i) {
            const int64_t k = testPos_ + i;
            const float v = (k < tb->frames) ? src[k] : 0.0f;
            out[2 * i] = v;
            out[2 * i + 1] = v;
        }
        if (in) {
            const int64_t keep = std::min<int64_t>(frames, std::max<int64_t>(0, total - testPos_));
            capture(in, size_t(keep), size_t(inCh));
        }
        testPos_ += frames;
        if (testPos_ >= total) {
            const AudioBuffer* expected = tb;
            testBuf_.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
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
