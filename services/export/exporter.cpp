#include "services/export/exporter.h"

#include "services/export/flac_writer.h"

#include <chrono>
#include <cmath>

#include "dsp/util/resampler.h"
#include "engine/audio/media_decoder.h"
#include "engine/rendering/renderer.h"

namespace surge {

std::shared_ptr<AudioBuffer> renderOffline(const RenderGraph& graph, int64_t start, int64_t end,
                                           ExportProgress* progress) {
    if (end <= start) return nullptr;
    auto out = std::make_shared<AudioBuffer>();
    out->allocate(2, end - start, graph.sampleRate);
    auto renderer = std::make_unique<Renderer>();  // ~20 KB: mejor en el montón
    renderer->setSampleRate(graph.sampleRate);
    renderer->reset();
    // Las cadenas con latencia de buses y master las ceba el propio renderizador, igual que en directo. Solo si piden
    // mas de un bloque (un complemento con mucha latencia en un bus) se renderiza antes lo que falta y se descarta.
    if (graph.prerollFrames > Renderer::kMaxBlock) {
        std::vector<float> junkL(Renderer::kMaxBlock), junkR(Renderer::kMaxBlock);
        int64_t pre = graph.prerollFrames;
        int64_t pos = start - pre;
        while (pre > 0) {
            const int n = int(std::min<int64_t>(Renderer::kMaxBlock, pre));
            renderer->render(graph, pos, n, junkL.data(), junkR.data(), nullptr);
            pos += n;
            pre -= n;
        }
    }
    const int64_t total = end - start;
    int64_t done = 0;
    while (done < total) {
        if (progress && progress->cancel.load()) return nullptr;
        const int n = int(std::min<int64_t>(Renderer::kMaxBlock, total - done));
        renderer->render(graph, start + done, n, out->channels[0].data() + done, out->channels[1].data() + done,
                         nullptr);
        done += n;
        if (progress) progress->fraction.store(0.8 * double(done) / double(total));
    }
    return out;
}

ExportVerification verifyExport(const fs::path& path, const AudioBuffer& rendered, WavFormat fmt) {
    ExportVerification v;
    v.framesWritten = rendered.frames;
    v.seconds = rendered.sampleRate > 0 ? double(rendered.frames) / rendered.sampleRate : 0;
    v.peakRenderedDb = linToDb(std::min(1.0f, rendered.peakAbs()));
    std::string err;
    MediaInfo info;
    auto back = decodeMedia(path, 0, err, nullptr, &info);
    if (!back) {
        v.detail = "No se pudo volver a abrir: " + err;
        return v;
    }
    v.reopened = true;
    v.framesRead = back->frames;
    v.durationOk = back->frames == rendered.frames;
    v.channelsOk = info.channels == rendered.numChannels();
    v.sampleRateOk = info.sampleRate == rendered.sampleRate;
    v.peakReadDb = linToDb(back->peakAbs());
    v.notEmpty = v.peakReadDb > -120.0;
    // Tolerancia: cuantizacion + dither (16 bits: ~1e-4 lineal).
    const double tolLin = fmt == WavFormat::Float32 ? 1e-6 : (fmt == WavFormat::Pcm24 ? 2e-6 : 1.5e-4);
    const double pr = fmt == WavFormat::Float32 ? double(rendered.peakAbs())
                                                : std::min(1.0, double(rendered.peakAbs()));
    const double pb = back->peakAbs();
    v.peakOk = std::fabs(pr - pb) <= tolLin + 1e-7;
    if (!v.durationOk) v.detail += "Duración distinta. ";
    if (!v.channelsOk) v.detail += "Canales distintos. ";
    if (!v.sampleRateOk) v.detail += "Frecuencia distinta. ";
    if (!v.peakOk) v.detail += "El pico leído no es el de la mezcla. ";
    if (!v.notEmpty) v.detail += "El archivo está en silencio. ";
    return v;
}

ExportVerification verifyMp3(const fs::path& path, const AudioBuffer& rendered) {
    ExportVerification v;
    v.framesWritten = rendered.frames;
    v.seconds = rendered.sampleRate > 0 ? double(rendered.frames) / rendered.sampleRate : 0;
    v.peakRenderedDb = linToDb(std::min(1.0f, rendered.peakAbs()));
    std::string err;
    MediaInfo info;
    // Se decodifica a la frecuencia del MP3 (si se remuestreo al codificar, se compara la duracion en segundos).
    const int rate = mp3OutputRate(rendered.sampleRate);
    auto back = decodeMedia(path, rate, err, nullptr, &info);
    if (!back) {
        v.detail = "No se pudo volver a abrir: " + err;
        return v;
    }
    v.reopened = true;
    v.framesRead = back->frames;
    const double want = double(rendered.frames) / rendered.sampleRate, got = double(back->frames) / rate;
    v.durationOk = std::fabs(want - got) <= 1152.0 / rate + 1e-6;  // como mucho un fotograma de diferencia
    v.channelsOk = info.channels == rendered.numChannels();
    v.sampleRateOk = info.sampleRate == rate;
    v.peakReadDb = linToDb(back->peakAbs());
    v.notEmpty = v.peakReadDb > -120.0;
    v.peakOk = v.notEmpty == (v.peakRenderedDb > -120.0) && std::fabs(v.peakReadDb - v.peakRenderedDb) <= 1.5;
    if (!v.durationOk) v.detail += "Duración distinta. ";
    if (!v.channelsOk) v.detail += "Canales distintos. ";
    if (!v.sampleRateOk) v.detail += "Frecuencia distinta. ";
    if (!v.peakOk) v.detail += "El nivel leído es muy distinto del de la mezcla. ";
    if (!v.notEmpty) v.detail += "El archivo está en silencio. ";
    return v;
}

namespace {

// Al quitar lo que pasa de 20 kHz algun pico puede subir: se baja lo justo para que el pico real no supere al de antes, y asi
// el techo del mastering se mantiene.
void convertRate(AudioBuffer& b, int rate) {
    const double before = truePeak4x(b);  // dBTP
    for (auto& ch : b.channels) ch = dsp::resample(ch, b.sampleRate, rate);
    b.sampleRate = rate;
    b.frames = int64_t(b.channels[0].size());
    const double after = truePeak4x(b);
    if (after <= before) return;
    const float g = float(std::pow(10.0, (before - after) / 20));
    for (auto& ch : b.channels)
        for (float& x : ch) x *= g;
}

}  // namespace

ExportResult exportMix(const RenderGraph& graph, const ExportRequest& req, ExportProgress* progress) {
    ExportResult r;
    r.path = req.path;
    const auto t0 = std::chrono::steady_clock::now();
    if (req.end <= req.start) {
        r.error = "El rango de exportacion esta vacio";
        return r;
    }
    auto buf = renderOffline(graph, req.start, req.end, progress);
    if (!buf) {
        r.error = progress && progress->cancel.load() ? "Exportacion cancelada" : "No se pudo renderizar";
        return r;
    }
    // El MP3 tambien se convierte aqui: el conversor de LAME es peor.
    const int asked = req.sampleRate > 0 ? req.sampleRate : buf->sampleRate, rate = req.mp3 ? mp3OutputRate(asked) : asked;
    if (rate != buf->sampleRate) convertRate(*buf, rate);
    if (req.normalize) {
        float peak = buf->peakAbs();
        if (peak > 1e-9f) {
            float g = std::pow(10.0f, req.normalizeTargetDb / 20.0f) / peak;
            for (auto& ch : buf->channels)
                for (float& x : ch) x *= g;
        }
    }
    r.levels = measureLevels(*buf);
    if (progress) progress->fraction.store(0.85);
    if (req.mp3) {
        if (!writeMp3(req.path, *buf, req.mp3opt, r.error)) return r;
    } else if (req.flac ? !writeFlac(req.path, *buf, req.wav, r.error) : !writeWav(req.path, *buf, req.wav, r.error)) {
        return r;
    }
    if (progress) progress->fraction.store(0.92);
    r.verify = req.mp3 ? verifyMp3(req.path, *buf) : verifyExport(req.path, *buf, req.wav.format);
    if (progress) progress->fraction.store(1.0);
    r.renderSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    r.ok = true;
    return r;
}

}  // namespace surge
