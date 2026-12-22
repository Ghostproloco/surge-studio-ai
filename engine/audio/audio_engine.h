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

#include "dsp/analysis/live_spectrum.h"
#include "engine/rendering/renderer.h"

namespace surge {

struct AudioDeviceConfig {
    std::string outputName;  // vacio = dispositivo predeterminado del sistema
    bool inputEnabled = false;  // abrir tambien la entrada (dispositivo duplex)
    std::string inputName;      // vacio = entrada predeterminada
    int sampleRate = 48000;
    int bufferFrames = 256;
    // Canales de entrada a abrir: 0 = todos los del dispositivo (como mucho kMaxInputChannels).
    int inputChannels = 0;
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
    // Entrada (si se pidio).
    bool inputRunning = false;
    std::string inputDeviceName;
    double reportedInputLatencyMs = 0;   // estimacion a partir del bufer (no es medicion fisica)
    std::string inputError;              // por que no se abrio la entrada, si se pidio
    int inputChannels = 0;               // canales de entrada abiertos
};

// Cola de un productor (hilo de audio) y un consumidor (interfaz), sin bloqueos ni reservas.
class SpscFloatRing {
public:
    // 'growTo': si se llena, crece hasta ahi en vez de perder nada. Solo donde los dos son el mismo hilo (el navegador, que
    // deja de dibujar al esconder la pestana mientras el sonido sigue llegando).
    explicit SpscFloatRing(size_t capacityPow2, size_t growTo = 0);
    // Devuelve cuantas muestras cupieron (el resto se pierde y se cuenta aparte). Sin datos, silencio.
    size_t write(const float* data, size_t n);
    size_t room(size_t wanted);  // hueco libre; crece antes si no llega a 'wanted' y puede
    size_t read(float* out, size_t maxN);
    size_t available() const;
    void reset();  // solo con el productor parado

private:
    std::vector<float> buf_;
    size_t mask_, growTo_;
    std::atomic<uint64_t> w_{0}, r_{0};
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
    std::vector<std::string> inputDevices();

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
    LiveSpectrum& spectrum() { return spectrum_; }  // salida en directo, para la interfaz
    int outputRate() const { return rtSampleRate_.load(std::memory_order_relaxed); }

    // Preescucha independiente del transporte (navegador de archivos).
    // El llamador mantiene vivo el bufer hasta despues de reemplazarlo.
    // 'keepPlace': sigue por donde iba el anterior, con un fundido de 5 ms (comparar dos versiones de la misma toma).
    void setPreview(const AudioBuffer* buffer, bool keepPlace = false);
    void setPreviewLoop(bool loop) { previewLoop_.store(loop, std::memory_order_relaxed); }
    bool previewActive() const { return previewBuf_.load() != nullptr; }
    double previewProgress() const;
    // Sigue desde otro punto (0..1 de lo que suena), con un fundido de 5 ms.
    void seekPreview(double fraction);

    // ---- Entrada ----
    bool inputActive() const;
    static constexpr int kMaxInputChannels = 16;
    // Canales de la entrada (intercalados en la captura). Con el dispositivo parado se puede fijar
    // (pruebas que llaman a audioCallback directamente); por defecto 2.
    int inputChannels() const { return inCh_.load(std::memory_order_acquire); }
    void setInputChannels(int n);
    // Picos de entrada desde la ultima lectura (se ponen a cero al leer): canales 1 y 2 (o el 1 dos veces).
    void takeInputPeaks(float& l, float& r);
    // Picos de todos los canales (hasta maxCh). Devuelve cuantos hay.
    int takeInputPeaksAll(float* out, int maxCh);
    // Monitorizacion por software: la entrada se oye por la salida (con la latencia del sistema).
    void setMonitoring(bool on, float gainDb);

    // ---- Metronomo ----
    // Suena al reproducir (y en la cuenta previa). No entra en la exportacion ni en la grabacion.
    void setMetronome(bool enabled, double bpm, int beatsPerBar, float gainDb);
    // Como play(), pero antes suenan 'frames' muestras de cuenta previa (solo metronomo).
    void playWithCountIn(int64_t frames);
    bool inCountIn() const { return countInActive_.load(std::memory_order_acquire); }

    // ---- Grabacion ----
    // Con la grabacion activada, todo lo que entra mientras el transporte avanza (sin contar la
    // cuenta previa) va a una cola; la interfaz la vacia con drainCapture() (inputChannels() canales
    // intercalados).
    void setRecording(bool on);
    bool recordingEnabled() const { return recArmed_.load(std::memory_order_acquire); }
    // Posicion del transporte que corresponde a la primera muestra grabada (-1 si aun no hay).
    int64_t recordStartPosition() const { return recStart_.load(std::memory_order_acquire); }
    size_t drainCapture(std::vector<float>& interleavedStereo);  // anade al final
    uint64_t droppedCaptureFrames() const { return captureDropped_.load(); }

    // ---- Medicion de latencia de ida y vuelta ----
    // Reproduce 'signal' (mono) por la salida y captura la entrada en el mismo callback, desde
    // la misma muestra, durante signal + tailFrames. La captura se vacia con drainCapture().
    void startLatencyTest(const AudioBuffer* signal, int64_t tailFrames);
    bool latencyTestRunning() const { return testBuf_.load(std::memory_order_acquire) != nullptr; }

    // Procesa un bloque estereo intercalado. Lo llama el callback del dispositivo
    // (hilo de audio); las pruebas lo usan directamente. 'in' puede ser nulo (sin entrada).
    void audioCallback(float* out, const float* in, int frames);
    void audioCallback(float* out, int frames) { audioCallback(out, nullptr, frames); }

private:
    struct Impl;

    std::unique_ptr<Impl> impl_;
    AudioDeviceConfig config_;
    Renderer renderer_;
    Meters meters_;
    LiveSpectrum spectrum_;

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
    float metL_[Renderer::kMaxBlock];  // metronomo aparte: no le afectan las rampas del transporte
    float metR_[Renderer::kMaxBlock];

    std::atomic<const AudioBuffer*> previewBuf_{nullptr};
    std::atomic<bool> previewRestart_{false}, previewLoop_{false};
    const AudioBuffer* previewNow_ = nullptr;  // solo el hilo de audio: el que sonaba en el bloque anterior
    float previewLast_[2] = {0.0f, 0.0f};      // y su ultima muestra, para apagarla sin chasquido al parar
    std::atomic<int64_t> previewPos_{0};
    std::atomic<double> previewSeek_{-1.0};  // < 0: nada pedido

    // Entrada.
    std::atomic<float> inPeak_[kMaxInputChannels] = {};
    std::atomic<int> inCh_{2};
    std::atomic<bool> monitor_{false};
    std::atomic<float> monitorGain_{1.0f};
    SpscFloatRing ring_;
    std::atomic<uint64_t> captureDropped_{0};
    uint64_t captureOwed_ = 0;  // cuadros perdidos que aun hay que poner en silencio (hilo de audio)
    void capture(const float* in, size_t frames, size_t ch);
    std::atomic<bool> recArmed_{false};
    std::atomic<int64_t> recStart_{-1};

    // Metronomo y cuenta previa.
    std::atomic<bool> metroOn_{false};
    std::atomic<double> metroBpm_{120.0};
    std::atomic<int> metroBeats_{4};
    std::atomic<float> metroGain_{0.5f};
    std::atomic<int64_t> countInRequest_{0};
    std::atomic<bool> countInActive_{false};
    int64_t countInLeft_ = 0, countInPos_ = 0;
    std::vector<float> clickHi_, clickLo_;  // se crean en start() (hilo de interfaz)
    void buildClicks(int sampleRate);
    void addMetronome(float* L, float* R, int64_t transportPos, int n, bool countIn);

    // Prueba de latencia.
    std::atomic<const AudioBuffer*> testBuf_{nullptr};
    int64_t testPos_ = 0;
    std::atomic<int64_t> testTail_{0};
    std::atomic<bool> testRestart_{false};

    std::atomic<float> cpuLoad_{0}, cpuLoadPeak_{0};
    std::atomic<uint64_t> overloads_{0}, callbacks_{0};
    std::atomic<int> rtSampleRate_{48000};
};

}  // namespace surge
