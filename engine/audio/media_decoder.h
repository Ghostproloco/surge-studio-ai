#pragma once
// Decodificacion de archivos de audio (WAV, AIFF, FLAC, MP3) a un AudioBuffer en
// la frecuencia de muestreo del proyecto. Usa los decodificadores de
// miniaudio y el remuestreador propio (dsp/util/resampler). Se ejecuta fuera
// del hilo de audio.

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "engine/audio/audio_buffer.h"
#include "services/util/paths.h"

namespace surge {

struct MediaInfo {
    bool ok = false;
    std::string error;
    int sampleRate = 0;       // frecuencia original del archivo
    int channels = 0;         // canales originales
    int64_t frames = 0;       // duracion original en muestras (puede ser estimada en MP3)
    std::string format;       // "wav", "aiff", "flac", "mp3"
    double cutSeconds = 0;    // lo que falta al final si el archivo esta cortado (solo al leerlo entero)
    double durationSeconds() const { return sampleRate > 0 ? double(frames) / sampleRate : 0.0; }
};

// Lee la cabecera sin decodificar todo.
MediaInfo probeMedia(const fs::path& file);

struct DecodeProgress {
    std::atomic<double> fraction{0.0};
    std::atomic<bool> cancel{false};
};

// Decodifica el archivo completo. Los archivos de mas de 2 canales se
// mezclan a estereo. 'targetRate' = 0 conserva la frecuencia original.
// Devuelve nullptr y rellena 'error' si falla.
std::shared_ptr<AudioBuffer> decodeMedia(const fs::path& file, int targetRate, std::string& error,
                                         DecodeProgress* progress = nullptr, MediaInfo* infoOut = nullptr);

// El mismo audio a otra frecuencia de muestreo. Si ya la tiene, devuelve el que se le da.
AudioBufferPtr atRate(const AudioBufferPtr& audio, int rate);

// Lee el archivo por trozos, sin cargarlo entero en memoria (una hora de audio ocuparia mas de 1 GB): las muestras entrelazadas
// (1 o 2 canales, a la frecuencia original).
class MediaReader {
public:
    MediaReader();
    ~MediaReader();
    bool open(const fs::path& file, const MediaInfo& info, std::string& error);
    size_t read(float* interleaved, size_t frames);  // 0 = no hay mas

private:
    struct Decoder;
    std::unique_ptr<Decoder> dec_;
};
// Lo mismo, entregado a 'sink', que devuelve false para parar.
using MediaSink = std::function<bool(const float* interleaved, size_t frames)>;
bool streamMedia(const fs::path& file, const MediaInfo& info, const MediaSink& sink, std::string& error);

bool isSupportedAudioExtension(const fs::path& file);

}  // namespace surge
