#pragma once
// Escribir un audio por trozos. El archivo solo aparece con su nombre cuando está completo: hasta finish() se llama
// «nombre.part», y sin finish() no queda nada.

#include <cstdint>
#include <fstream>
#include <memory>
#include <string>

#include "engine/audio/audio_buffer.h"
#include "services/util/paths.h"

namespace surge {

struct AudioShape {
    int channels = 2;
    int sampleRate = 48000;
    int64_t frames = 0;  // los que va a haber
};

class AudioSink {
public:
    virtual ~AudioSink() = default;
    virtual bool write(const float* const* channels, int64_t frames, std::string& error) = 0;
    virtual bool finish(std::string& error) = 0;
};

// Un audio que ya está entero en memoria. Sin 'sink' (no se pudo abrir), false: el motivo ya está en 'error'.
bool writeAll(std::unique_ptr<AudioSink> sink, const AudioBuffer& buf, std::string& error);

// El archivo a medio escribir.
class PartFile {
public:
    ~PartFile();
    // 'size': lo que va a ocupar, si se sabe. En el navegador el disco es memoria: creciendo a trozos, a ratos ocuparía el doble.
    bool open(const fs::path& path, uint64_t size, std::string& error);
    bool commit(std::string& error, uint64_t size = 0);  // 'size': lo que ocupa de verdad, si se le dio más sitio
    std::fstream& out() { return f_; }

private:
    std::fstream f_;
    fs::path path_, part_;
};

}  // namespace surge
