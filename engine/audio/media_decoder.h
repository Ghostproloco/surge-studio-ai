#pragma once
// Decodificacion de archivos de audio (WAV, FLAC, MP3) a un AudioBuffer en
// la frecuencia de muestreo del proyecto. Usa los decodificadores de
// miniaudio; el remuestreo se hace con su remuestreador lineal con filtro
// paso bajo (orden 8). Se ejecuta fuera del hilo de audio.

#include <atomic>
#include <cstdint>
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
    std::string format;       // "wav", "flac", "mp3"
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

bool isSupportedAudioExtension(const fs::path& file);

}  // namespace surge
