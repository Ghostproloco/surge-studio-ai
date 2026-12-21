#pragma once
// Escritor WAV propio: PCM 16 bits, PCM 24 bits y coma flotante 32 bits.
// Dither TPDF opcional al reducir a 16/24 bits. Escritura atomica: el
// archivo de destino solo aparece cuando esta completo.

#include <cstdint>
#include <string>

#include "engine/audio/audio_buffer.h"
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

}  // namespace surge
