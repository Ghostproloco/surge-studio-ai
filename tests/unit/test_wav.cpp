// Pruebas de escritura/lectura WAV, exportacion verificada y medicion.
#include <cmath>
#include <fstream>

#include "dsp/analysis/loudness.h"
#include "engine/audio/media_decoder.h"
#include "services/export/exporter.h"
#include "services/export/flac_writer.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

static void roundtrip(WavFormat fmt, double tol) {
    auto dir = tempDir("wav");
    auto b = sine(2, 48000, 48000, 1000, 0.9f);
    fs::path f = dir / pathFromUtf8("Canción ñandú con espacios.wav");
    WavWriteOptions o;
    o.format = fmt;
    o.dither = false;
    std::string err;
    CHECK(writeWav(f, *b, o, err));
    MediaInfo info;
    auto back = decodeMedia(f, 0, err, nullptr, &info);
    CHECK(back != nullptr);
    if (!back) return;
    CHECK(back->frames == b->frames);
    CHECK(info.channels == 2);
    CHECK(info.sampleRate == 48000);
    double maxErr = 0;
    for (int c = 0; c < 2; ++c)
        for (int64_t i = 0; i < b->frames; ++i)
            maxErr = std::max(maxErr, double(std::fabs(back->channels[size_t(c)][size_t(i)] - b->channels[size_t(c)][size_t(i)])));
    CHECK(maxErr <= tol);
    CHECK(!fs::exists(dir / pathFromUtf8("Canción ñandú con espacios.wav.part")));
}

TEST(wav_float32_es_exacto) { roundtrip(WavFormat::Float32, 0.0); }
TEST(wav_24_bits) { roundtrip(WavFormat::Pcm24, 1.0 / 8388607.0); }
TEST(wav_16_bits) { roundtrip(WavFormat::Pcm16, 1.0 / 32767.0); }

TEST(wav_mono_y_44100) {
    auto dir = tempDir("wav_mono");
    auto b = sine(1, 44100, 44100, 441, 0.5f);
    fs::path f = dir / "mono.wav";
    std::string err;
    CHECK(writeWav(f, *b, {WavFormat::Pcm24, false, 1}, err));
    MediaInfo info = probeMedia(f);
    CHECK(info.ok && info.channels == 1 && info.sampleRate == 44100 && info.frames == 44100);
}

TEST(remuestreo_44100_a_48000_conserva_duracion_y_tono) {
    auto dir = tempDir("resample");
    auto b = sine(1, 44100 * 2, 44100, 1000, 0.5f);
    fs::path f = dir / "a.wav";
    std::string err;
    CHECK(writeWav(f, *b, {WavFormat::Float32, false, 1}, err));
    auto r = decodeMedia(f, 48000, err);
    CHECK(r != nullptr);
    if (!r) return;
    CHECK(r->sampleRate == 48000);
    CHECK(std::llabs(r->frames - 96000) <= 64);
    // Contar cruces por cero ascendentes en 1 s central: ~1000.
    int crossings = 0;
    for (int64_t i = 24000; i < 72000; ++i)
        if (r->channels[0][size_t(i - 1)] < 0 && r->channels[0][size_t(i)] >= 0) ++crossings;
    CHECK(std::abs(crossings - 1000) <= 1);
}

TEST(archivo_danado_no_rompe) {
    auto dir = tempDir("corrupt");
    fs::path f = dir / "roto.wav";
    std::string err;
    writeFileAtomic(f, "RIFF1234WAVEbasura que no es audio", err);
    auto r = decodeMedia(f, 48000, err);
    CHECK(r == nullptr);
    CHECK(!err.empty());
    auto missing = decodeMedia(dir / "no_existe.wav", 48000, err);
    CHECK(missing == nullptr);
}

TEST(exportacion_refleja_volumen_y_se_verifica) {
    Project p;
    MediaPool pool;
    TrackSlots slots;
    auto m = mediaFrom(sine(2, 96000, 48000, 440, 0.8f), "v.wav");
    pool.add(m);
    std::string tid = edit::addTrack(p, "voz", TrackRole::LeadVocal).id;
    edit::addClip(p, tid, *m, 0);
    p.findTrack(tid)->volumeDb = -6.0206f;
    auto g = buildRenderGraph(p, pool, slots);
    auto dir = tempDir("export");
    for (WavFormat fmt : {WavFormat::Pcm16, WavFormat::Pcm24, WavFormat::Float32}) {
        ExportRequest req;
        req.path = dir / pathFromUtf8(std::string("mezcla ") + wavFormatName(fmt) + ".wav");
        req.wav.format = fmt;
        req.start = 0;
        req.end = p.contentEnd();
        ExportResult res = exportMix(*g, req);
        CHECK(res.ok);
        CHECK(res.verify.allOk());
        if (!res.verify.allOk()) std::printf("    detalle: %s\n", res.verify.detail.c_str());
        CHECK_NEAR(res.levels.samplePeakDb, 20 * std::log10(0.4), 0.05);
    }
}

// AIFF escrito a mano, como lo dejan Logic y Pro Tools: enteros con el byte alto primero y la frecuencia en 80 bits.
static void writeAiff(const fs::path& path, const AudioBuffer& b, int bits, bool littleEndian) {
    std::string out;
    const auto be = [&](uint64_t v, int bytes) {
        for (int i = bytes - 1; i >= 0; --i) out += char(v >> (8 * i) & 255);
    };
    const int bytes = bits / 8;
    const uint32_t data = uint32_t(b.frames * b.numChannels() * bytes), comm = littleEndian ? 24 : 18;
    out += "FORM", be(4 + 8 + comm + 8 + 8 + data, 4), out += littleEndian ? "AIFC" : "AIFF";
    out += "COMM", be(comm, 4), be(uint64_t(b.numChannels()), 2), be(uint64_t(b.frames), 4), be(uint64_t(bits), 2);
    int e = 0;
    for (uint32_t r = uint32_t(b.sampleRate); r > 1; r >>= 1) ++e;
    be(uint64_t(16383 + e), 2), be(uint64_t(b.sampleRate) << (63 - e), 8);
    if (littleEndian) out += "sowt", be(0, 2);
    out += "SSND", be(8 + data, 4), be(0, 8);
    for (int64_t i = 0; i < b.frames; ++i)
        for (const auto& ch : b.channels) {
            const uint32_t v = uint32_t(int32_t(std::lround(double(ch[size_t(i)]) * ((1 << (bits - 1)) - 1))));
            for (int k = 0; k < bytes; ++k) out += char(v >> (8 * (littleEndian ? k : bytes - 1 - k)) & 255);
        }
    std::ofstream(path, std::ios::binary) << out;
}

TEST(se_abren_los_aiff) {
    const auto dir = tempDir("aiff");
    const auto b = sine(2, 44100, 44100, 440, 0.7f);
    struct Case {
        const char* name;
        int bits;
        bool little;
    };
    for (const Case& c : {Case{"Logic.aif", 24, false}, Case{"Pro Tools.aiff", 16, false}, Case{"Mac.aifc", 16, true}}) {
        writeAiff(dir / c.name, *b, c.bits, c.little);
        std::string err;
        MediaInfo info;
        const auto back = decodeMedia(dir / c.name, 0, err, nullptr, &info);
        CHECK(back != nullptr);
        if (!back) {
            std::printf("    %s: %s\n", c.name, err.c_str());
            continue;
        }
        CHECK(info.sampleRate == 44100 && info.channels == 2 && back->frames == b->frames);
        double worst = 0;
        for (int ch = 0; ch < 2; ++ch)
            for (int64_t i = 0; i < b->frames; ++i)
                worst = std::max(worst, std::fabs(double(back->channels[size_t(ch)][size_t(i)]) - double(b->channels[size_t(ch)][size_t(i)])));
        CHECK(worst < (c.bits == 24 ? 1e-6 : 1e-4));
    }
}

TEST(archivo_cortado_se_abre_y_se_dice) {
    // Una descarga a medias: la cabecera promete 3 s y solo esta el primero.
    const auto dir = tempDir("cortado");
    std::string err;
    const auto b = sine(2, 44100 * 3, 44100, 440, 0.5f);
    CHECK(writeWav(dir / "x.wav", *b, {WavFormat::Pcm16, false, 1}, err));
    CHECK(writeWav(dir / "y.wav", *b, {WavFormat::Float32, false, 1}, err));
    CHECK(writeFlac(dir / "x.flac", *b, {WavFormat::Pcm16, false, 1}, err));
    writeAiff(dir / "x.aiff", *b, 24, false);
    for (const char* name : {"x.wav", "y.wav", "x.aiff", "x.flac"}) {
        std::string all;
        MediaInfo info;
        CHECK(decodeMedia(dir / name, 0, err, nullptr, &info) && info.cutSeconds == 0);  // entero: ni una palabra
        readFileToString(dir / name, all, err);
        CHECK(writeFileAtomic(dir / (std::string("medio ") + name), all.substr(0, all.size() / 3), err));
        const auto part = decodeMedia(dir / (std::string("medio ") + name), 48000, err, nullptr, &info);
        CHECK(part != nullptr);
        if (part) CHECK_NEAR(part->durationSeconds() + info.cutSeconds, 3.0, 0.02);
        CHECK_NEAR(info.cutSeconds, 2.0, 0.15);
    }
    // Grabado sobre la marcha por otro programa, que no sabia cuanto iba a durar: no le falta nada.
    std::string all;
    readFileToString(dir / "x.wav", all, err);
    const size_t at = all.find("data") + 4;
    for (size_t i = 0; i < 4; ++i) all[at + i] = char(0xFF);
    CHECK(writeFileAtomic(dir / "directo.wav", all, err));
    MediaInfo info;
    const auto live = decodeMedia(dir / "directo.wav", 0, err, nullptr, &info);
    CHECK(live && live->frames == b->frames && info.cutSeconds == 0);
}

TEST(exportar_a_otra_frecuencia) {
    // Ruido fuerte limitado por el master: el caso en que quitar los agudos mas altos puede subir un pico.
    Project p;
    MediaPool pool;
    TrackSlots slots;
    auto b = std::make_shared<AudioBuffer>();
    b->allocate(2, 96000, 48000);
    uint32_t r = 7;
    for (auto& ch : b->channels)
        for (float& x : ch) x = ((r = r * 1664525u + 1013904223u) >> 16) & 1 ? 0.9f : -0.9f;
    auto m = mediaFrom(b, "ruido.wav");
    pool.add(m);
    edit::addClip(p, edit::addTrack(p, "ruido", TrackRole::Other).id, *m, 0);
    auto g = buildRenderGraph(p, pool, slots);
    ExportRequest req;
    req.end = p.contentEnd();
    req.path = tempDir("export_frecuencia") / "igual.wav";
    const ExportResult same = exportMix(*g, req);
    req.sampleRate = 44100;
    req.path = req.path.parent_path() / "44100.wav";
    const ExportResult out = exportMix(*g, req);
    CHECK(out.ok && out.verify.allOk());
    CHECK((out.verify.framesRead) == (int64_t(88200)));
    CHECK_NEAR(out.verify.seconds, 2.0, 1e-9);  // lo que se enseña al terminar: la duración real, no la de la canción a 48 kHz
    CHECK(out.levels.truePeakDb <= same.levels.truePeakDb + 0.01);
    // Normalizar cuenta sobre lo convertido.
    req.normalize = true;
    req.normalizeTargetDb = -3;
    CHECK_NEAR(exportMix(*g, req).levels.samplePeakDb, -3, 0.01);
}

TEST(exportar_rango_vacio_falla_con_mensaje) {
    RenderGraph g;
    ExportRequest req;
    req.path = tempDir("export_empty") / "x.wav";
    ExportResult r = exportMix(g, req);
    CHECK(!r.ok);
    CHECK(!r.error.empty());
}

TEST(lufs_seno_1khz_estereo_menos_23) {
    double amp = std::pow(10.0, -23.0 / 20.0);
    auto b = std::make_shared<AudioBuffer>();
    b->allocate(2, 48000 * 10, 48000);
    for (int64_t i = 0; i < b->frames; ++i)
        b->channels[0][size_t(i)] = b->channels[1][size_t(i)] = float(amp * std::sin(2 * 3.14159265358979 * 1000.0 * double(i) / 48000));
    double l = integratedLoudness(*b);
    CHECK_NEAR(l, -23.0, 0.1);
    auto silent = constant(2, 48000 * 2, 48000, 0.0f);
    CHECK(integratedLoudness(*silent) <= -199.0);
}

TEST(true_peak_detecta_picos_entre_muestras) {
    auto b = std::make_shared<AudioBuffer>();
    b->allocate(1, 48000, 48000);
    for (int64_t i = 0; i < b->frames; ++i)
        b->channels[0][size_t(i)] = float(std::sin(3.14159265358979 / 2 * double(i) + 3.14159265358979 / 4));
    double sp = linToDb(b->peakAbs());
    double tp = truePeak4x(*b);
    CHECK_NEAR(sp, -3.01, 0.05);
    CHECK_NEAR(tp, 0.0, 0.3);
}
