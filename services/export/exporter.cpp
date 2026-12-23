#include "services/export/exporter.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>

#include "dsp/util/resampler.h"
#include "engine/audio/media_decoder.h"
#include "engine/rendering/renderer.h"
#include "services/export/flac_writer.h"
#include "services/jobs/job_manager.h"
#include "services/util/sysinfo.h"

namespace surge {

static_assert(OfflineMix::kBlock == Renderer::kMaxBlock);

struct OfflineMix::State {
    const RenderGraph& g;
    int64_t start, end, pos;
    Renderer renderer;
};

OfflineMix::OfflineMix(const RenderGraph& g, int64_t start, int64_t end) : s_(new State{g, start, end, start, {}}) {
    s_->renderer.setSampleRate(g.sampleRate);
    rewind();
}
OfflineMix::~OfflineMix() = default;

void OfflineMix::rewind() {
    s_->renderer.reset();
    s_->pos = s_->start;
    // Las cadenas con latencia de buses y master las ceba el propio renderizador, igual que en directo. Solo si piden
    // mas de un bloque (un complemento con mucha latencia en un bus) se renderiza antes lo que falta y se descarta.
    if (s_->g.prerollFrames <= kBlock) return;
    std::vector<float> junk[2] = {std::vector<float>(kBlock), std::vector<float>(kBlock)};
    for (int64_t p = s_->start - s_->g.prerollFrames; p < s_->start;) {
        const int n = int(std::min<int64_t>(kBlock, s_->start - p));
        s_->renderer.render(s_->g, p, n, junk[0].data(), junk[1].data(), nullptr);
        p += n;
    }
}

int OfflineMix::read(float* l, float* r) {
    const int n = int(std::max<int64_t>(0, std::min<int64_t>(kBlock, s_->end - s_->pos)));
    if (n > 0) s_->renderer.render(s_->g, s_->pos, n, l, r, nullptr);
    s_->pos += n;
    return n;
}

std::shared_ptr<AudioBuffer> renderOffline(const RenderGraph& graph, int64_t start, int64_t end, ExportProgress* progress) {
    if (end <= start) return nullptr;
    auto out = std::make_shared<AudioBuffer>();
    out->allocate(2, end - start, graph.sampleRate);
    OfflineMix mix(graph, start, end);
    for (int64_t done = 0; done < end - start;) {
        if (progress && progress->cancel.load()) return nullptr;
        done += mix.read(out->channels[0].data() + done, out->channels[1].data() + done);
        if (progress) progress->fraction.store(0.8 * double(done) / double(end - start));
        pulse();
    }
    return out;
}

// ---------------------------------------------------------------------------
// MixExport
// ---------------------------------------------------------------------------

// Una pasada: mezcla -> frecuencia pedida -> ganancia -> medidas y archivo. Para normalizar, o para que cambiar de frecuencia no
// suba los picos, la ganancia depende de la cancion entera: antes hace falta otra pasada que solo mida.
struct MixExport::State {
    static constexpr size_t kReadBack = 16384;
    static constexpr float kSilence = 3.2e-5f;  // -90 dBFS
    enum class Phase { Begin, Survey, Write, Verify, Done };

    State(const RenderGraph& g, const ExportRequest& r) : graph(g), req(r), out(r.mp3 ? mp3OutputRate(asked(g, r)) : asked(g, r)), t0(std::chrono::steady_clock::now()) {
        result.path = r.path;
        total = r.end - r.start;
        expected = (total * out + g.sampleRate / 2) / std::max(1, g.sampleRate);  // los que da el conversor
        if (r.music > r.start) music = ((r.music - r.start) * out + g.sampleRate - 1) / std::max(1, g.sampleRate);
    }
    static int asked(const RenderGraph& g, const ExportRequest& r) { return r.sampleRate > 0 ? r.sampleRate : g.sampleRate; }

    const RenderGraph& graph;
    const ExportRequest req;
    const int out;  // frecuencia del archivo
    const std::chrono::steady_clock::time_point t0;
    int64_t total = 0, expected = 0, done = 0;
    Phase phase = Phase::Begin;
    ExportResult result;

    std::unique_ptr<OfflineMix> mix;
    std::shared_ptr<AudioBuffer> kept;  // la mezcla de la primera pasada, si cabe: asi no se calcula dos veces
    bool keeping = false;
    std::vector<dsp::Resampler> conv;
    std::vector<float> in[2], wet[2];
    float gain = 1.0f;
    bool again = false;  // el MP3 se pasaba del tope al volver a oírlo, y se está escribiendo otra vez más bajo

    std::unique_ptr<TruePeakMeter> tpBefore, tpAfter;  // solo al medir
    float peak = 0;
    std::unique_ptr<LevelMeter> meter;
    std::unique_ptr<AudioSink> sink;
    // La cola se calcula por lo alto (una muestra que suena entera cuenta hasta 30 s), y el archivo acabaría con segundos de silencio.
    int64_t music = std::numeric_limits<int64_t>::max();  // a partir de aquí, en fotogramas del archivo, lo callado espera por si vuelve a sonar algo
    std::vector<float> held[2];

    std::optional<MediaReader> back;
    MediaInfo backInfo;
    std::vector<float> chunk;
    float backPeak = 0;
    double backSum = 0;  // de cuadrados, y de cuantas muestras
    int64_t backCount = 0;

    bool converts() const { return out != graph.sampleRate; }

    bool fail(const std::string& why) {
        result.error = why;
        sink.reset();
        phase = Phase::Done;
        return false;
    }

    void startPass() {
        done = 0;
        conv.assign(2, dsp::Resampler(graph.sampleRate, out));
        if (kept && !keeping) return;  // se lee de ahi
        if (mix) mix->rewind();
        else mix = std::make_unique<OfflineMix>(graph, req.start, req.end);
    }

    // El siguiente trozo de la mezcla, ya a la frecuencia del archivo, en 'wet'. False = no hay mas (y 'wet' trae lo ultimo).
    bool next() {
        for (auto& w : wet) w.clear();
        const int64_t want = std::min<int64_t>(Renderer::kMaxBlock, total - done);
        for (auto& x : in) x.resize(size_t(Renderer::kMaxBlock));
        if (kept && !keeping) {
            for (size_t c = 0; c < 2; ++c) std::memcpy(in[c].data(), kept->channel(int(c)) + done, size_t(want) * sizeof(float));
        } else if (want > 0) {
            mix->read(in[0].data(), in[1].data());
            if (keeping)
                for (size_t c = 0; c < 2; ++c) std::memcpy(kept->channels[c].data() + done, in[c].data(), size_t(want) * sizeof(float));
        }
        if (tpBefore) {
            const float* ch[2] = {in[0].data(), in[1].data()};
            tpBefore->process(ch, want);
        }
        done += want;
        for (size_t c = 0; c < 2; ++c) {
            conv[c].process(in[c].data(), size_t(want), wet[c]);
            if (done >= total) conv[c].finish(wet[c]);
        }
        return done < total;
    }

    bool begin() {
        if (req.end <= req.start) return fail("El rango de exportación está vacío");
        if (req.normalize || converts()) {
            // Con la mezcla guardada no hay que calcularla otra vez. Si no cabe, se calcula dos veces y ya está.
            if (req.keepMix && memoryShortage(uint64_t(total) * 2 * sizeof(float)).empty()) {
                kept = std::make_shared<AudioBuffer>();
                kept->allocate(2, total, graph.sampleRate);
                keeping = true;
            }
            if (converts()) {
                tpBefore = std::make_unique<TruePeakMeter>(2);
                tpAfter = std::make_unique<TruePeakMeter>(2);
            }
            startPass();
            phase = Phase::Survey;
            return true;
        }
        return openFile();
    }

    bool survey() {
        const bool more = next();
        const float* ch[2] = {wet[0].data(), wet[1].data()};
        const int64_t n = int64_t(wet[0].size());
        if (tpAfter) tpAfter->process(ch, n);
        for (const auto& w : wet)
            for (float x : w) peak = std::max(peak, std::fabs(x));  // un NaN no cuenta
        if (more) return true;
        // Al quitar lo que pasa de 20 kHz algun pico puede subir: se baja lo justo para que el pico real no supere al de antes, y
        // asi el techo del mastering se mantiene.
        if (tpAfter) gain = float(std::pow(10.0, std::min(0.0, tpBefore->finish() - tpAfter->finish()) / 20));
        tpBefore.reset();
        tpAfter.reset();
        if (req.normalize && peak > 1e-9f) gain = std::pow(10.0f, req.normalizeTargetDb / 20.0f) / peak;
        keeping = false;
        return openFile();
    }

    bool openFile() {
        const AudioShape shape{2, out, expected};
        std::string err;
        sink = req.mp3 ? openMp3(req.path, shape, req.mp3opt, err) : req.flac ? openFlac(req.path, shape, req.wav, err) : openWav(req.path, shape, req.wav, err);
        if (!sink) return fail(err);
        meter = std::make_unique<LevelMeter>(out, 2);
        startPass();
        phase = Phase::Write;
        return true;
    }

    bool write() {
        const bool more = next();
        if (gain != 1.0f)
            for (auto& w : wet)
                for (float& x : w) x *= gain;
        std::string err;
        const auto put = [&](const std::vector<float>* x) {
            const float* ch[2] = {x[0].data(), x[1].data()};
            const int64_t n = int64_t(x[0].size());
            meter->process(ch, n);
            result.verify.framesWritten += n;
            return sink->write(ch, n, err);
        };
        bool silent = result.verify.framesWritten + int64_t(held[0].size()) >= music;
        for (size_t c = 0; c < 2 && silent; ++c) silent = std::none_of(wet[c].begin(), wet[c].end(), [](float x) { return std::fabs(x) > kSilence; });
        if (silent) {
            for (size_t c = 0; c < 2; ++c) held[c].insert(held[c].end(), wet[c].begin(), wet[c].end());
        } else {
            if (!held[0].empty() && !put(held)) return fail(err);
            for (auto& h : held) h.clear();
            if (!put(wet)) return fail(err);
        }
        if (more) return true;
        for (auto& h : held) h = {};
        if (!sink->finish(err)) return fail(err);
        sink.reset();
        if (!req.mp3 || again) mix.reset(), kept.reset();  // el MP3 aún puede tener que repetirse
        result.levels = meter->finish();
        backInfo = probeMedia(req.path);
        chunk.resize(kReadBack * 2);
        phase = Phase::Verify;
        ExportVerification& v = result.verify;
        v.seconds = double(v.framesWritten) / out;
        v.peakRenderedDb = std::min(0.0, result.levels.samplePeakDb);
        back.emplace();
        if (!back->open(req.path, backInfo, err)) {
            v.detail = "No se pudo volver a abrir: " + err;
            return finish();
        }
        v.reopened = true;
        return true;
    }

    // Vuelve a leer lo escrito, por trozos.
    bool verify() {
        const size_t got = back->read(chunk.data(), kReadBack);
        const size_t n = got * (backInfo.channels == 1 ? 1 : 2);
        for (size_t i = 0; i < n; ++i) backPeak = std::max(backPeak, std::fabs(chunk[i])), backSum += double(chunk[i]) * chunk[i];
        backCount += int64_t(n);
        result.verify.framesRead += int64_t(got);
        return got > 0 || finish();
    }

    // Comprimir sube los picos: una canción que no pasaba del tope puede sonar rota en el MP3. Entonces se escribe otra vez, más baja lo justo.
    bool quieter() {
        again = true;
        gain *= 0.98f / backPeak;
        back.reset();  // en Windows, abierto no se puede reemplazar
        result.verify = {};
        backPeak = 0, backSum = 0, backCount = 0;
        return openFile();
    }

    bool finish() {
        ExportVerification& v = result.verify;
        if (req.mp3 && !again && v.reopened && backPeak > 1.0f && result.levels.samplePeakDb <= 0) return quieter();
        mix.reset();
        kept.reset();
        if (v.reopened) {
            v.channelsOk = backInfo.channels == 2;
            v.sampleRateOk = backInfo.sampleRate == out;
            v.peakReadDb = linToDb(backPeak);
            v.notEmpty = v.peakReadDb > -120.0;
            if (req.mp3) {
                // Con perdida: como mucho un fotograma de diferencia y 1,5 dB de pico.
                v.durationOk = std::fabs(v.seconds - double(v.framesRead) / std::max(1, backInfo.sampleRate)) <= 1152.0 / out + 1e-6;
                // Comprimir mueve los picos (3 dB en unas palmas, 4 en un ruido) sin que se oiga: lo que delata un archivo roto o
                // mudo es el nivel medio.
                const double rms = 10 * std::log10(std::max(1e-30, backCount ? backSum / double(backCount) : 0.0));
                v.peakOk = result.levels.rmsDb < -60 || std::fabs(rms - result.levels.rmsDb) <= 6;
            } else {
                v.durationOk = v.framesRead == v.framesWritten;
                // Tolerancia: cuantizacion + dither (16 bits: ~1e-4 lineal).
                const WavFormat fmt = req.wav.format;
                const double tol = fmt == WavFormat::Float32 ? 1e-6 : (fmt == WavFormat::Pcm24 ? 2e-6 : 1.5e-4), mixed = std::pow(10.0, result.levels.samplePeakDb / 20);
                v.peakOk = std::fabs((fmt == WavFormat::Float32 ? mixed : std::min(1.0, mixed)) - double(backPeak)) <= tol * std::max(1.0, mixed) + 1e-7;
            }
            if (!v.durationOk) v.detail += "Duración distinta. ";
            if (!v.channelsOk) v.detail += "Canales distintos. ";
            if (!v.sampleRateOk) v.detail += "Frecuencia distinta. ";
            if (!v.peakOk) v.detail += req.mp3 ? "El nivel leído es muy distinto del de la mezcla. " : "El pico leído no es el de la mezcla. ";
            if (!v.notEmpty) v.detail += "El archivo está en silencio. ";
        }
        result.ok = true;
        result.renderSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        phase = Phase::Done;
        return false;
    }

    double fraction() const {
        const double part = total > 0 ? double(done) / double(total) : 0;
        const bool two = req.normalize || converts();
        // Lo que cuesta es calcular la mezcla. Si la segunda pasada la tiene guardada, va mucho mas deprisa.
        const double survey = !two ? 0 : (kept || keeping) ? 0.65 : 0.48;
        const double read = std::min(1.0, double(result.verify.framesRead) / double(std::max<int64_t>(1, result.verify.framesWritten)));
        const double most = req.mp3 ? 0.80 : 0.95;  // puede que haya que escribirlo dos veces
        switch (phase) {
            case Phase::Begin: return 0;
            case Phase::Survey: return survey * most / 0.95 * part;
            case Phase::Write: return again ? 0.85 + 0.12 * part : survey * most / 0.95 + (most - survey * most / 0.95) * part;
            case Phase::Verify: return again ? 0.97 + 0.03 * read : most + 0.05 * read;
            case Phase::Done: return 1;
        }
        return 0;
    }
};

MixExport::MixExport(const RenderGraph& graph, const ExportRequest& req) : s_(std::make_unique<State>(graph, req)) {}
MixExport::~MixExport() {
    // Dejada mientras se comprobaba: el archivo ya estaba en su sitio, pero nadie lo quiere.
    const bool dropped = s_->phase == State::Phase::Verify;
    const fs::path file = s_->req.path;
    s_.reset();
    std::error_code ec;
    if (dropped) fs::remove(file, ec);
}

bool MixExport::step() {
    switch (s_->phase) {
        case State::Phase::Begin: return s_->begin();
        case State::Phase::Survey: return s_->survey();
        case State::Phase::Write: return s_->write();
        case State::Phase::Verify: return s_->verify();
        case State::Phase::Done: break;
    }
    return false;
}

double MixExport::fraction() const { return s_->fraction(); }
const ExportResult& MixExport::result() const { return s_->result; }

ExportResult exportMix(const RenderGraph& graph, const ExportRequest& req, ExportProgress* progress) {
    MixExport x(graph, req);
    while (x.step()) {
        if (!progress) continue;
        progress->fraction.store(x.fraction());
        if (progress->cancel.load()) {
            ExportResult r;
            r.path = req.path;
            r.error = "Exportación cancelada";
            return r;
        }
    }
    if (progress) progress->fraction.store(1.0);
    return x.result();
}

}  // namespace surge
