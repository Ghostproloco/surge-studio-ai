#include "engine/audio/media_decoder.h"

#include <algorithm>
#include <cctype>
#include <vector>

#include "dsp/util/resampler.h"
#include "miniaudio.h"

namespace surge {

static ma_result initDecoder(ma_decoder* dec, const fs::path& file, const ma_decoder_config* cfg) {
#ifdef _WIN32
    return ma_decoder_init_file_w(file.wstring().c_str(), cfg, dec);
#else
    return ma_decoder_init_file(file.c_str(), cfg, dec);
#endif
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
        info.error = "Formato no reconocido o archivo danado";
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
    if (!info.ok) info.error = "Cabecera de audio no valida";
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

    auto buf = std::make_shared<AudioBuffer>();
    buf->sampleRate = outRate;
    buf->channels.assign(static_cast<size_t>(outCh), {});
    if (expected > 0)
        for (auto& c : buf->channels) c.reserve(static_cast<size_t>(double(expected) * outRate / info.sampleRate) + 16);

    constexpr ma_uint64 kChunk = 16384;
    std::vector<float> chunk(static_cast<size_t>(kChunk) * static_cast<size_t>(outCh)), one(static_cast<size_t>(kChunk));
    int64_t total = 0;
    for (;;) {
        if (progress && progress->cancel.load()) {
            ma_decoder_uninit(&dec);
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
    ma_decoder_uninit(&dec);

    if (total == 0) {
        error = "El archivo no contiene audio decodificable";
        return nullptr;
    }
    for (int c = 0; c < outCh; ++c) conv[size_t(c)].finish(buf->channels[size_t(c)]);
    buf->frames = int64_t(buf->channels[0].size());
    if (progress) progress->fraction.store(1.0);
    return buf;
}

bool streamMedia(const fs::path& file, const MediaInfo& info, const MediaSink& sink, std::string& error) {
    const ma_uint32 ch = info.channels == 1 ? 1 : 2;
    const ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, ch, static_cast<ma_uint32>(info.sampleRate));
    ma_decoder dec;
    if (!info.ok || initDecoder(&dec, file, &cfg) != MA_SUCCESS) {
        error = info.error.empty() ? "No se pudo abrir el archivo" : info.error;
        return false;
    }
    std::vector<float> chunk(size_t(16384) * ch);
    bool any = false, go = true;
    while (go) {
        ma_uint64 got = 0;
        const ma_result r = ma_decoder_read_pcm_frames(&dec, chunk.data(), 16384, &got);
        if (got == 0) break;
        for (size_t i = 0; i < size_t(got) * ch; ++i)
            if (!(chunk[i] == chunk[i]) || chunk[i] > 1e6f || chunk[i] < -1e6f) chunk[i] = 0.0f;
        any = true;
        go = sink(chunk.data(), size_t(got));
        if (r != MA_SUCCESS) break;
    }
    ma_decoder_uninit(&dec);
    if (!any) error = "El archivo no contiene audio decodificable";
    return any && go;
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
