#include "engine/audio/media_decoder.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <string>
#include <vector>

#include "dsp/util/resampler.h"
#include "miniaudio.h"
#include "services/util/sysinfo.h"

namespace surge {

static ma_result initDecoder(ma_decoder* dec, const fs::path& file, const ma_decoder_config* cfg) {
#ifdef _WIN32
    return ma_decoder_init_file_w(file.wstring().c_str(), cfg, dec);
#else
    return ma_decoder_init_file(file.c_str(), cfg, dec);
#endif
}

// Cuanto falta de un WAV o AIFF cortado, en proporcion a lo que hay (0 = esta entero). El decodificador se queda con lo que hay y
// no dice nada, asi que se lee lo que prometia la cabecera.
static double missingPart(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    unsigned char h[24];
    const auto get = [&](std::streamsize n) { return bool(in.read(reinterpret_cast<char*>(h), n)); };
    const auto id = [&] { return std::string(reinterpret_cast<const char*>(h), 4); };
    if (!get(12)) return 0;
    const std::string kind = id();
    const bool big = kind == "FORM" || kind == "RIFX", rf64 = kind == "RF64";
    if (!big && !rf64 && kind != "RIFF") return 0;
    std::error_code ec;
    const uint64_t size = fs::file_size(file, ec);
    uint64_t at = 12, long64 = 0;
    for (int i = 0; i < 1000 && at + 8 <= size && in.seekg(std::streamoff(at)) && get(8); ++i) {
        const std::string name = id();
        uint64_t n = 0;
        for (int k = 0; k < 4; ++k) n = n << 8 | h[big ? 4 + k : 7 - k];
        at += 8;
        if (name == "ds64" && get(16))
            for (int k = 15; k >= 8; --k) long64 = long64 << 8 | h[k];
        if (name == "data" || name == "SSND") {
            if (rf64 && n == 0xFFFFFFFFu) n = long64;
            else if (n >= 0x7FFFF000u) return 0;  // escrito sobre la marcha: no sabia cuanto iba a durar
            const uint64_t there = size - at;
            return n > there && there > 0 ? double(n - there) / double(there) : 0.0;
        }
        at += n + (n & 1);
    }
    return 0;
}

static std::string lowerExt(const fs::path& file) {
    std::string e = pathToUtf8(file.extension());
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (!e.empty() && e[0] == '.') e.erase(0, 1);
    return e;
}

bool isSupportedAudioExtension(const fs::path& file) {
    std::string e = lowerExt(file);
    return e == "wav" || e == "wave" || e == "flac" || e == "mp3" || e == "aif" || e == "aiff" || e == "aifc";
}

MediaInfo probeMedia(const fs::path& file) {
    MediaInfo info;
    info.format = lowerExt(file);
    std::error_code ec;
    if (!fs::exists(file, ec)) {
        info.error = "El archivo no existe";
        return info;
    }
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 0, 0);
    ma_decoder dec;
    if (initDecoder(&dec, file, &cfg) != MA_SUCCESS) {
        info.error = "Formato no reconocido o archivo dañado";
        return info;
    }
    ma_format fmt;
    ma_uint32 ch = 0, rate = 0;
    ma_decoder_get_data_format(&dec, &fmt, &ch, &rate, nullptr, 0);
    ma_uint64 len = 0;
    ma_decoder_get_length_in_pcm_frames(&dec, &len);
    ma_decoder_uninit(&dec);
    info.sampleRate = static_cast<int>(rate);
    info.channels = static_cast<int>(ch);
    info.frames = static_cast<int64_t>(len);
    info.ok = rate > 0 && ch > 0;
    if (!info.ok) info.error = "Cabecera de audio no válida";
    return info;
}

std::shared_ptr<AudioBuffer> decodeMedia(const fs::path& file, int targetRate, std::string& error,
                                         DecodeProgress* progress, MediaInfo* infoOut) {
    MediaInfo info = probeMedia(file);
    if (infoOut) *infoOut = info;
    if (!info.ok) {
        error = info.error;
        return nullptr;
    }
    const int outCh = info.channels == 1 ? 1 : 2;
    const int outRate = targetRate > 0 ? targetRate : info.sampleRate;

    // Se lee a su frecuencia y se convierte con el remuestreador propio: el de miniaudio es lineal, apaga los agudos
    // (-1,5 dB a 10 kHz y -5 dB a 18 kHz de 44,1 a 48 kHz) y mete tonos falsos.
    const ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, static_cast<ma_uint32>(outCh), static_cast<ma_uint32>(info.sampleRate));
    std::vector<dsp::Resampler> conv(static_cast<size_t>(outCh), dsp::Resampler(info.sampleRate, outRate));
    ma_decoder dec;
    if (initDecoder(&dec, file, &cfg) != MA_SUCCESS) {
        error = "No se pudo abrir el decodificador";
        return nullptr;
    }

    ma_uint64 expected = 0;
    ma_decoder_get_length_in_pcm_frames(&dec, &expected);
    const double outFrames = double(expected) * outRate / info.sampleRate;
    if (error = memoryShortage(uint64_t(outFrames * outCh * double(sizeof(float)))); !error.empty()) {
        ma_decoder_uninit(&dec);
        return nullptr;
    }
    const struct Close {  // tambien si se acaba la memoria a mitad
        ma_decoder& d;
        ~Close() { ma_decoder_uninit(&d); }
    } close{dec};

    auto buf = std::make_shared<AudioBuffer>();
    buf->sampleRate = outRate;
    buf->channels.assign(static_cast<size_t>(outCh), {});
    if (expected > 0)
        for (auto& c : buf->channels) c.reserve(static_cast<size_t>(outFrames) + 16);

    constexpr ma_uint64 kChunk = 16384;
    std::vector<float> chunk(static_cast<size_t>(kChunk) * static_cast<size_t>(outCh)), one(static_cast<size_t>(kChunk));
    int64_t total = 0;
    for (;;) {
        if (progress && progress->cancel.load()) {
            error = "Cancelado";
            return nullptr;
        }
        ma_uint64 got = 0;
        ma_result r = ma_decoder_read_pcm_frames(&dec, chunk.data(), kChunk, &got);
        // Saneamiento: un archivo danado no debe introducir NaN en el motor (ni en el filtro, que lo extenderia).
        for (float& v : chunk)
            if (!(v == v) || v > 1e6f || v < -1e6f) v = 0.0f;
        for (int c = 0; c < outCh; ++c) {
            for (size_t i = 0; i < size_t(got); ++i) one[i] = chunk[i * size_t(outCh) + size_t(c)];
            conv[size_t(c)].process(one.data(), size_t(got), buf->channels[size_t(c)]);
        }
        total += static_cast<int64_t>(got);
        if (progress && expected > 0)
            progress->fraction.store(std::min(1.0, double(total) / double(expected)));
        if (got == 0 || r != MA_SUCCESS) break;
    }

    if (total == 0) {
        error = "El archivo no contiene audio decodificable";
        return nullptr;
    }
    // Una descarga a medias o una copia interrumpida: la cabecera promete mas de lo que hay. En MP3 la duracion es una cuenta.
    if (infoOut && info.format != "mp3") {
        const double cut = std::max(double(int64_t(expected) - total), double(total) * missingPart(file)) / info.sampleRate;
        if (cut > 0.05) infoOut->cutSeconds = cut;
    }
    for (int c = 0; c < outCh; ++c) conv[size_t(c)].finish(buf->channels[size_t(c)]);
    buf->frames = int64_t(buf->channels[0].size());
    if (progress) progress->fraction.store(1.0);
    return buf;
}

struct MediaReader::Decoder {
    ma_decoder dec;
    size_t channels = 0;  // 0 = sin abrir
    ~Decoder() {
        if (channels) ma_decoder_uninit(&dec);
    }
};

MediaReader::MediaReader() = default;
MediaReader::~MediaReader() = default;

bool MediaReader::open(const fs::path& file, const MediaInfo& info, std::string& error) {
    dec_ = std::make_unique<Decoder>();
    const ma_uint32 ch = info.channels == 1 ? 1 : 2;
    const ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, ch, static_cast<ma_uint32>(info.sampleRate));
    if (!info.ok || initDecoder(&dec_->dec, file, &cfg) != MA_SUCCESS) {
        error = info.error.empty() ? "No se pudo abrir el archivo" : info.error;
        return false;
    }
    dec_->channels = ch;
    return true;
}

size_t MediaReader::read(float* x, size_t frames) {
    if (!dec_ || !dec_->channels) return 0;
    ma_uint64 got = 0;
    ma_decoder_read_pcm_frames(&dec_->dec, x, frames, &got);
    for (size_t i = 0; i < size_t(got) * dec_->channels; ++i)
        if (!(x[i] == x[i]) || x[i] > 1e6f || x[i] < -1e6f) x[i] = 0.0f;
    return size_t(got);
}

bool streamMedia(const fs::path& file, const MediaInfo& info, const MediaSink& sink, std::string& error) {
    MediaReader in;
    if (!in.open(file, info, error)) return false;
    std::vector<float> chunk(size_t(16384) * (info.channels == 1 ? 1 : 2));
    bool any = false;
    while (const size_t got = in.read(chunk.data(), 16384)) {
        any = true;
        if (!sink(chunk.data(), got)) return false;
    }
    if (!any) error = "El archivo no contiene audio decodificable";
    return any;
}

AudioBufferPtr atRate(const AudioBufferPtr& audio, int rate) {
    if (!audio || audio->sampleRate == rate || rate <= 0 || audio->channels.empty()) return audio;
    const auto out = std::make_shared<AudioBuffer>();
    out->sampleRate = rate;
    for (const std::vector<float>& ch : audio->channels) out->channels.push_back(dsp::resample(ch, audio->sampleRate, rate));
    out->frames = int64_t(out->channels[0].size());
    return out;
}

}  // namespace surge
