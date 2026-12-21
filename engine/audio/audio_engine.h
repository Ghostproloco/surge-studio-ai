#pragma once
// Motor de audio en tiempo real.
//
// Responsabilidades:
//  - Abrir y cerrar el dispositivo de salida (miniaudio: WASAPI/DirectSound
//    en Windows; PulseAudio/ALSA/JACK en Linux; CoreAudio en macOS).
//  - Transporte (reproducir, pausar, localizar, loop) con rampas para evitar clics.
//  - Recibir grafos de render inmutables del hilo de interfaz.
//  - Medir la carga del callback y las sobrecargas.
//
// El callback no reserva memoria, no bloquea, no escribe en disco y no
// registra mensajes. La comunicacion con la interfaz es solo por atomicos.

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "engine/rendering/renderer.h"

namespace surge {

struct AudioDeviceConfig {
    std::string outputName;  // vacio = dispositivo predeterminado del sistema
    int sampleRate = 48000;
    int bufferFrames = 256;
};

struct AudioEngineStats {
    bool running = false;
    std::string backend;
    std::string deviceName;
    int sampleRate = 0;
    int bufferFrames = 0;         // tamano de periodo concedido por el backend
    int periods = 0;
    double reportedOutputLatencyMs = 0;  // estimacion a partir del bufer (no es medicion fisica)
    float cpuLoad = 0;            // 0..1 del presupuesto de tiempo del callback (suavizado)
    float cpuLoadPeak = 0;
    uint64_t overloads = 0;       // callbacks que superaron el 90 % del presupuesto
    uint64_t callbacks = 0;
    bool nullBackend = false;     // sin hardware: el reloj avanza pero no suena nada
};

class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();
    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    bool initContext(std::string& error);
    std::vector<std::string> outputDevices();  // nombres; el primero marcado por defecto lleva " *"
    std::string defaultOutputName();

    bool start(const AudioDeviceConfig& cfg, std::string& error);
    void stopDevice();
    bool isRunning() const;
    AudioEngineStats stats() const;
    const AudioDeviceConfig& config() const { return config_; }

    // Transporte (hilo de interfaz).
    void play();
    void pause();
    bool isPlaying() const { return playing_.load(std::memory_order_acquire); }
    bool playRequested() const { return playRequest_.load() != 0; }
    int64_t position() const { return position_.load(std::memory_order_acquire); }
    void seek(int64_t samples);
    void setLoop(bool enabled, int64_t start, int64_t end);

    // Grafos (hilo de interfaz).
    void publish(std::unique_ptr<RenderGraph> graph);
    void collectGarbage();

    Meters& meters() { return meters_; }

    // Preescucha independiente del transporte (navegador de archivos).
    // El llamador mantiene vivo el bufer hasta despues de reemplazarlo.
    void setPreview(const AudioBuffer* buffer);
    bool previewActive() const { return previewBuf_.load() != nullptr; }
    double previewProgress() const;

    // Procesa un bloque estereo intercalado. Lo llama el callback del
    // dispositivo (hilo de audio); las pruebas lo usan directamente.
    void audioCallback(float* out, int frames);

private:
    struct Impl;

    std::unique_ptr<Impl> impl_;
    AudioDeviceConfig config_;
    Renderer renderer_;
    Meters meters_;

    std::atomic<const RenderGraph*> latest_{nullptr};
    std::atomic<uint64_t> ackGeneration_{0};
    uint64_t nextGeneration_ = 1;
    std::vector<std::unique_ptr<RenderGraph>> live_;

    std::atomic<int> playRequest_{0};
    std::atomic<bool> playing_{false};
    std::atomic<int64_t> position_{0};
    std::atomic<int64_t> seekRequest_{-1};
    std::atomic<bool> loopEnabled_{false};
    std::atomic<int64_t> loopStart_{0}, loopEnd_{0};

    // Estado del hilo de audio.
    int64_t pos_ = 0;
    bool rtPlaying_ = false;
    float tmpL_[Renderer::kMaxBlock];
    float tmpR_[Renderer::kMaxBlock];

    std::atomic<const AudioBuffer*> previewBuf_{nullptr};
    std::atomic<bool> previewRestart_{false};
    std::atomic<int64_t> previewPos_{0};

    std::atomic<float> cpuLoad_{0}, cpuLoadPeak_{0};
    std::atomic<uint64_t> overloads_{0}, callbacks_{0};
    std::atomic<int> rtSampleRate_{48000};
};

}  // namespace surge
