#pragma once
#include <cstdio>
// Escritor WAV propio: PCM 16 bits, PCM 24 bits y coma flotante 32 bits.
// Dither TPDF opcional al reducir a 16/24 bits. Escritura atomica: el
// archivo de destino solo aparece cuando esta completo.

#include <cstdint>
#include <string>

#include "engine/audio/audio_buffer.h"
#include "services/export/audio_sink.h"
#include "services/util/paths.h"

namespace surge {

enum class WavFormat { Pcm16, Pcm24, Float32 };

const char* wavFormatName(WavFormat f);

struct WavWriteOptions {
    WavFormat format = WavFormat::Pcm24;
    bool dither = true;        // solo aplica a Pcm16/Pcm24
    uint32_t ditherSeed = 0x5EED;
};

// Cuantizador comun a WAV y FLAC: mismo dither TPDF (+-1 LSB) y mismo redondeo,
// de modo que un WAV y un FLAC exportados con las mismas opciones tienen las mismas muestras.
class SampleQuantizer {
public:
    SampleQuantizer(WavFormat format, bool dither, uint32_t seed);
    int32_t operator()(float x);  // solo Pcm16/Pcm24
private:
    uint32_t s_;
    bool dither_;
    double scale_, maxV_, minV_;
    float rnd();
};

bool writeWav(const fs::path& path, const AudioBuffer& buf, const WavWriteOptions& opt, std::string& error);
// Lo mismo por trozos. nullptr si no se puede.
std::unique_ptr<AudioSink> openWav(const fs::path& path, const AudioShape& shape, const WavWriteOptions& opt, std::string& error);

// Escritura incremental de un WAV de 32 bits flotante (grabacion). La cabecera se
// actualiza cada segundo de audio, de modo que si el programa se cierra de golpe el
// archivo sigue siendo un WAV valido con casi todo lo grabado.
class WavStreamWriter {
public:
    ~WavStreamWriter();
    bool open(const fs::path& path, int channels, int sampleRate, std::string& error);
    bool append(const float* interleaved, size_t frames);
    bool close(std::string& error);  // cabecera definitiva
    bool isOpen() const { return f_ != nullptr; }
    int64_t frames() const { return frames_; }
    const fs::path& path() const { return path_; }

private:
    bool patchHeader();
    std::FILE* f_ = nullptr;
    fs::path path_;
    int channels_ = 0, sampleRate_ = 0;
    int64_t frames_ = 0, sinceHeader_ = 0;
    bool failed_ = false;
};

}  // namespace surge
