#include "services/export/wav_writer.h"

#include <cmath>
#include <cstring>
#include <fstream>
#include <vector>

namespace surge {

const char* wavFormatName(WavFormat f) {
    switch (f) {
        case WavFormat::Pcm16: return "WAV PCM 16 bits";
        case WavFormat::Pcm24: return "WAV PCM 24 bits";
        case WavFormat::Float32: return "WAV 32 bits flotante";
    }
    return "WAV";
}

namespace {

void put16(std::vector<uint8_t>& v, uint16_t x) {
    v.push_back(uint8_t(x & 0xFF));
    v.push_back(uint8_t(x >> 8));
}
void put32(std::vector<uint8_t>& v, uint32_t x) {
    for (int i = 0; i < 4; ++i) v.push_back(uint8_t((x >> (8 * i)) & 0xFF));
}
void putTag(std::vector<uint8_t>& v, const char* t) { v.insert(v.end(), t, t + 4); }

}  // namespace

SampleQuantizer::SampleQuantizer(WavFormat format, bool dither, uint32_t seed)
    : s_(seed ? seed : 1u), dither_(dither && format != WavFormat::Float32) {
    // Convencion simetrica habitual (x * 2^(N-1)), recortando en el maximo positivo.
    scale_ = format == WavFormat::Pcm16 ? 32768.0 : 8388608.0;
    maxV_ = scale_ - 1.0;
    minV_ = -scale_;
}

// Generador xorshift32 para el dither (determinista y sin bloqueo).
float SampleQuantizer::rnd() {
    s_ ^= s_ << 13;
    s_ ^= s_ >> 17;
    s_ ^= s_ << 5;
    return float(s_) * (1.0f / 4294967296.0f);  // [0,1)
}

int32_t SampleQuantizer::operator()(float x) {
    if (!std::isfinite(x)) x = 0.0f;
    double v = double(x) * scale_;
    if (dither_) {  // TPDF +-1 LSB (orden de evaluacion fijo: igual en todos los compiladores)
        const double a = rnd();
        const double b = rnd();
        v += a - b;
    }
    v = std::floor(v + 0.5);
    if (v > maxV_) v = maxV_;
    if (v < minV_) v = minV_;
    return int32_t(v);
}

bool writeWav(const fs::path& path, const AudioBuffer& buf, const WavWriteOptions& opt, std::string& error) {
    const int nch = buf.numChannels();
    if (nch < 1 || nch > 2) {
        error = "Numero de canales no soportado";
        return false;
    }
    const int bytesPerSample = opt.format == WavFormat::Pcm16 ? 2 : (opt.format == WavFormat::Pcm24 ? 3 : 4);
    const uint16_t fmtTag = opt.format == WavFormat::Float32 ? 3 : 1;  // 3 = IEEE float
    const uint64_t dataBytes = uint64_t(buf.frames) * uint64_t(nch) * uint64_t(bytesPerSample);
    if (dataBytes > 0xFFFFFFFFull - 64) {
        error = "El archivo supera el limite de 4 GB del formato WAV";
        return false;
    }

    std::vector<uint8_t> header;
    putTag(header, "RIFF");
    const bool isFloat = fmtTag == 3;
    const uint32_t fmtSize = isFloat ? 18 : 16;
    const uint32_t factSize = isFloat ? 12 : 0;
    put32(header, uint32_t(4 + 8 + fmtSize + factSize + 8 + dataBytes));
    putTag(header, "WAVE");
    putTag(header, "fmt ");
    put32(header, fmtSize);
    put16(header, fmtTag);
    put16(header, uint16_t(nch));
    put32(header, uint32_t(buf.sampleRate));
    put32(header, uint32_t(buf.sampleRate * nch * bytesPerSample));
    put16(header, uint16_t(nch * bytesPerSample));
    put16(header, uint16_t(bytesPerSample * 8));
    if (isFloat) {
        put16(header, 0);  // cbSize
        putTag(header, "fact");
        put32(header, 4);
        put32(header, uint32_t(buf.frames));
    }
    putTag(header, "data");
    put32(header, uint32_t(dataBytes));

    fs::path tmp = path;
    tmp += ".part";
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) {
        error = "No se puede crear el archivo de destino";
        return false;
    }
    f.write(reinterpret_cast<const char*>(header.data()), std::streamsize(header.size()));

    SampleQuantizer quant(opt.format, opt.dither, opt.ditherSeed);

    std::vector<uint8_t> chunk;
    chunk.reserve(size_t(8192) * size_t(nch) * size_t(bytesPerSample));
    for (int64_t i = 0; i < buf.frames; ++i) {
        for (int c = 0; c < nch; ++c) {
            float x = buf.channel(c)[i];
            if (opt.format == WavFormat::Float32) {
                if (!std::isfinite(x)) x = 0.0f;
                uint32_t bits;
                std::memcpy(&bits, &x, 4);
                put32(chunk, bits);
            } else {
                const int32_t s = quant(x);
                if (opt.format == WavFormat::Pcm16) {
                    put16(chunk, uint16_t(int16_t(s)));
                } else {
                    uint32_t u = uint32_t(s) & 0xFFFFFFu;
                    chunk.push_back(uint8_t(u & 0xFF));
                    chunk.push_back(uint8_t((u >> 8) & 0xFF));
                    chunk.push_back(uint8_t((u >> 16) & 0xFF));
                }
            }
        }
        if (chunk.size() >= size_t(8192) * size_t(nch) * size_t(bytesPerSample)) {
            f.write(reinterpret_cast<const char*>(chunk.data()), std::streamsize(chunk.size()));
            chunk.clear();
        }
    }
    if (!chunk.empty()) f.write(reinterpret_cast<const char*>(chunk.data()), std::streamsize(chunk.size()));
    f.flush();
    const bool ok = bool(f);
    f.close();
    if (!ok) {
        std::error_code ec;
        fs::remove(tmp, ec);
        error = "Error al escribir el audio (disco lleno o sin permisos)";
        return false;
    }
    if (!replaceFileAtomic(tmp, path, error)) {
        std::error_code ec;
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

}  // namespace surge
