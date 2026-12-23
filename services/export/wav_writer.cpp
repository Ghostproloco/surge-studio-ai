#include "services/export/wav_writer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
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

namespace {

class WavSink : public AudioSink {
public:
    WavSink(const AudioShape& shape, const WavWriteOptions& opt)
        : shape_(shape), opt_(opt), bytes_(opt.format == WavFormat::Pcm16 ? 2 : (opt.format == WavFormat::Pcm24 ? 3 : 4)), quant_(opt.format, opt.dither, opt.ditherSeed) {}

    bool open(const fs::path& path, std::string& error) {
        if (shape_.channels < 1 || shape_.channels > 2) {
            error = "Número de canales no soportado";
            return false;
        }
        const uint64_t data = dataBytes(shape_.frames);
        if (data > 0xFFFFFFFFull - 64) {
            error = "El archivo supera el límite de 4 GB del formato WAV";
            return false;
        }
        const std::vector<uint8_t> head = header(shape_.frames);
        if (!file_.open(path, head.size() + data, error)) return false;
        put(head);
        return true;
    }

    bool write(const float* const* ch, int64_t frames, std::string& error) override {
        constexpr int64_t kChunk = 8192;
        for (int64_t pos = 0; pos < frames; pos += kChunk) {
            chunk_.clear();
            for (int64_t i = pos; i < std::min(frames, pos + kChunk); ++i)
                for (int c = 0; c < shape_.channels; ++c) sample(ch[c][i]);
            put(chunk_);
        }
        written_ += frames;
        if (file_.out()) return true;
        error = "No se ha podido escribir el audio: el disco está lleno o no deja escribir";
        return false;
    }

    bool finish(std::string& error) override {
        const std::vector<uint8_t> head = header(written_);
        if (written_ != shape_.frames) {
            file_.out().seekp(0);
            put(head);
        }
        return file_.commit(error, head.size() + dataBytes(written_));
    }

private:
    uint64_t dataBytes(int64_t frames) const { return uint64_t(frames) * uint64_t(shape_.channels) * uint64_t(bytes_); }

    std::vector<uint8_t> header(int64_t frames) const {
        const bool isFloat = opt_.format == WavFormat::Float32;
        const uint32_t fmtSize = isFloat ? 18 : 16, factSize = isFloat ? 12 : 0, data = uint32_t(dataBytes(frames));
        std::vector<uint8_t> h;
        putTag(h, "RIFF");
        put32(h, 4 + 8 + fmtSize + factSize + 8 + data);
        putTag(h, "WAVE");
        putTag(h, "fmt ");
        put32(h, fmtSize);
        put16(h, isFloat ? 3 : 1);  // 3 = IEEE float
        put16(h, uint16_t(shape_.channels));
        put32(h, uint32_t(shape_.sampleRate));
        put32(h, uint32_t(shape_.sampleRate * shape_.channels * bytes_));
        put16(h, uint16_t(shape_.channels * bytes_));
        put16(h, uint16_t(bytes_ * 8));
        if (isFloat) {
            put16(h, 0);  // cbSize
            putTag(h, "fact");
            put32(h, 4);
            put32(h, uint32_t(frames));
        }
        putTag(h, "data");
        put32(h, data);
        return h;
    }

    void sample(float x) {
        if (opt_.format == WavFormat::Float32) {
            if (!std::isfinite(x)) x = 0.0f;
            uint32_t bits;
            std::memcpy(&bits, &x, 4);
            put32(chunk_, bits);
            return;
        }
        const uint32_t v = uint32_t(quant_(x));
        for (int k = 0; k < bytes_; ++k) chunk_.push_back(uint8_t(v >> (8 * k) & 0xFF));
    }

    void put(const std::vector<uint8_t>& v) { file_.out().write(reinterpret_cast<const char*>(v.data()), std::streamsize(v.size())); }

    AudioShape shape_;
    WavWriteOptions opt_;
    int bytes_;
    SampleQuantizer quant_;
    PartFile file_;
    std::vector<uint8_t> chunk_;
    int64_t written_ = 0;
};

}  // namespace

std::unique_ptr<AudioSink> openWav(const fs::path& path, const AudioShape& shape, const WavWriteOptions& opt, std::string& error) {
    auto s = std::make_unique<WavSink>(shape, opt);
    if (!s->open(path, error)) return nullptr;
    return s;
}

bool writeWav(const fs::path& path, const AudioBuffer& buf, const WavWriteOptions& opt, std::string& error) {
    return writeAll(openWav(path, {buf.numChannels(), buf.sampleRate, buf.frames}, opt, error), buf, error);
}

// ---------------------------------------------------------------------------
// WavStreamWriter
// ---------------------------------------------------------------------------

WavStreamWriter::~WavStreamWriter() {
    std::string e;
    close(e);
}

bool WavStreamWriter::open(const fs::path& path, int channels, int sampleRate, std::string& error) {
    std::string e;
    close(e);
#ifdef _WIN32
    f_ = _wfopen(path.wstring().c_str(), L"w+b");
#else
    f_ = std::fopen(path.string().c_str(), "w+b");
#endif
    if (!f_) {
        error = "No se pudo crear el archivo de la toma";
        return false;
    }
    path_ = path;
    channels_ = channels;
    sampleRate_ = sampleRate;
    frames_ = sinceHeader_ = 0;
    failed_ = false;
    if (!patchHeader()) {
        error = "No se pudo escribir la cabecera de la toma";
        return false;
    }
    return true;
}

bool WavStreamWriter::patchHeader() {
    if (!f_) return false;
    const uint32_t dataBytes = uint32_t(std::min<int64_t>(frames_ * channels_ * 4, 0xFFFFFFFFll - 64));
    std::vector<uint8_t> h;
    putTag(h, "RIFF");
    put32(h, 36 + 14 + dataBytes);  // fmt de 18 bytes + fact de 12 + data
    putTag(h, "WAVE");
    putTag(h, "fmt ");
    put32(h, 18);
    put16(h, 3);  // IEEE float
    put16(h, uint16_t(channels_));
    put32(h, uint32_t(sampleRate_));
    put32(h, uint32_t(sampleRate_ * channels_ * 4));
    put16(h, uint16_t(channels_ * 4));
    put16(h, 32);
    put16(h, 0);
    putTag(h, "fact");
    put32(h, 4);
    put32(h, uint32_t(std::min<int64_t>(frames_, 0xFFFFFFFFll)));
    putTag(h, "data");
    put32(h, dataBytes);
    if (std::fseek(f_, 0, SEEK_SET) != 0) return false;
    const bool ok = std::fwrite(h.data(), 1, h.size(), f_) == h.size();
    // Y a seguir por el final. Sin preguntar donde estaba: en Windows, ftell no sabe pasar de 2 GB (hora y media en estereo).
#ifdef _WIN32
    const bool back = _fseeki64(f_, 0, SEEK_END) == 0;
#else
    const bool back = std::fseek(f_, 0, SEEK_END) == 0;
#endif
    sinceHeader_ = 0;
    return ok && back && std::fflush(f_) == 0;
}

bool WavStreamWriter::append(const float* x, size_t frames) {
    if (!f_ || failed_) return false;
    if (frames == 0) return true;
    // Little-endian en todas las plataformas de destino (x86-64, wasm, ARM64).
    const size_t n = frames * size_t(channels_);
    if (std::fwrite(x, sizeof(float), n, f_) != n) {
        failed_ = true;
        return false;
    }
    frames_ += int64_t(frames);
    sinceHeader_ += int64_t(frames);
    if (sinceHeader_ >= sampleRate_ && !patchHeader()) {
        failed_ = true;
        return false;
    }
    return true;
}

bool WavStreamWriter::close(std::string& error) {
    if (!f_) return true;
    bool ok = !failed_ && patchHeader();
    if (std::fclose(f_) != 0) ok = false;
    f_ = nullptr;
    if (!ok) error = "Error de escritura en la toma (disco lleno o sin permiso)";
    return ok;
}

}  // namespace surge
