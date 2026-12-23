// Exportacion MP3 (LAME 3.100 cargado en tiempo de ejecucion). Estas pruebas
// necesitan la biblioteca: tools/build_lame.sh linux (o SURGE_LAME_PATH=/ruta/libmp3lame.so.0).
// Si no se encuentra, FALLAN (no se dan por superadas sin ejecutarse).
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <vector>

#include "engine/audio/media_decoder.h"
#include "services/export/exporter.h"
#include "services/export/mp3_writer.h"
#include "dsp/analysis/loudness.h"
#include "engine/rendering/render_graph.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

namespace {

constexpr double kPi = 3.14159265358979323846;

bool needLame() {
#if defined(SURGE_TEST_LAME) && !defined(_WIN32)
    if (!std::getenv("SURGE_LAME_PATH") && fs::exists(SURGE_TEST_LAME)) setenv("SURGE_LAME_PATH", SURGE_TEST_LAME, 0);
#endif
    std::string why;
    if (mp3Available(&why)) return true;
    std::printf("  LAME no disponible (%s). Define SURGE_LAME_PATH.\n", why.c_str());
    return false;
}

// Busca el desfase (en muestras) que mejor alinea 'b' con 'a' y devuelve la SNR en dB con ese desfase.
double alignedSnr(const AudioBuffer& a, const AudioBuffer& b, int maxLag, int* lagOut) {
    const int64_t n = std::min(a.frames, b.frames) - maxLag - 1;
    double best = -1e9;
    int bestLag = 0;
    for (int lag = -maxLag; lag <= maxLag; ++lag) {
        double sig = 0, err = 0;
        for (int c = 0; c < a.numChannels(); ++c)
            for (int64_t i = maxLag; i < n; ++i) {
                const double x = a.channels[size_t(c)][size_t(i)];
                const double y = b.channels[size_t(c)][size_t(i + lag)];
                sig += x * x;
                err += (x - y) * (x - y);
            }
        const double snr = 10.0 * std::log10(sig / std::max(err, 1e-20));
        if (snr > best) {
            best = snr;
            bestLag = lag;
        }
    }
    if (lagOut) *lagOut = bestLag;
    return best;
}

std::shared_ptr<AudioBuffer> music(int sr, double seconds) {
    auto b = std::make_shared<AudioBuffer>();
    b->allocate(2, int64_t(seconds * sr), sr);
    for (int64_t i = 0; i < b->frames; ++i) {
        const double t = double(i) / sr;
        const double env = std::min(1.0, t / 0.05) * std::min(1.0, (seconds - t) / 0.05);
        const double l = 0.3 * std::sin(2 * kPi * 220 * t) + 0.15 * std::sin(2 * kPi * 1320 * t) +
                         0.08 * std::sin(2 * kPi * 5000 * t);
        const double r = 0.3 * std::sin(2 * kPi * 330 * t) + 0.12 * std::sin(2 * kPi * 2200 * t);
        b->channels[0][size_t(i)] = float(env * l);
        b->channels[1][size_t(i)] = float(env * r);
    }
    return b;
}

}  // namespace

TEST(mp3_cbr_320_se_relee_con_buena_calidad) {
    if (!needLame()) {
        CHECK(false);
        return;
    }
    CHECK(mp3EncoderVersion().rfind("LAME 3.", 0) == 0);
    auto src = music(48000, 3.0);
    auto f = tempDir("mp3") / "cbr.mp3";
    std::string err;
    Mp3Options o;
    o.title = "Prueba ñ";
    CHECK(writeMp3(f, *src, o, err));
    // 320 kb/s durante 3 s ~ 120 KB.
    const auto size = fs::file_size(f);
    CHECK(size > 110000 && size < 135000);
    MediaInfo info;
    auto back = decodeMedia(f, 0, err, nullptr, &info);
    CHECK(back != nullptr);
    if (!back) return;
    CHECK(info.sampleRate == 48000);
    CHECK(info.channels == 2);
    // El retardo y el relleno del codificador se descuentan con la etiqueta LAME: misma duracion.
    CHECK(std::llabs(back->frames - src->frames) <= 1152);
    int lag = 0;
    const double snr = alignedSnr(*src, *back, 1200, &lag);
    std::printf("  CBR 320: %ju bytes, %lld muestras (orig %lld), desfase %d, SNR %.1f dB\n", uintmax_t(size),
                (long long)back->frames, (long long)src->frames, lag, snr);
    CHECK(snr > 25.0);
    CHECK(std::abs(lag) <= 2);  // sin desfase: la etiqueta LAME se respeta
}

TEST(mp3_vbr_y_44100) {
    if (!needLame()) {
        CHECK(false);
        return;
    }
    auto src = music(44100, 2.0);
    auto f = tempDir("mp3") / "vbr.mp3";
    std::string err;
    Mp3Options o;
    o.vbr = true;
    o.vbrQuality = 0;
    CHECK(writeMp3(f, *src, o, err));
    MediaInfo info;
    auto back = decodeMedia(f, 0, err, nullptr, &info);
    CHECK(back != nullptr);
    if (!back) return;
    CHECK(info.sampleRate == 44100);
    CHECK(std::llabs(back->frames - src->frames) <= 1152);
    int lag = 0;
    const double snr = alignedSnr(*src, *back, 1200, &lag);
    std::printf("  VBR V0: %ju bytes, SNR %.1f dB, desfase %d\n", uintmax_t(fs::file_size(f)), snr, lag);
    CHECK(snr > 20.0);
}

TEST(mp3_frecuencia_no_admitida_se_convierte) {
    CHECK(mp3OutputRate(48000) == 48000);
    CHECK(mp3OutputRate(44100) == 44100);
    CHECK(mp3OutputRate(32000) == 32000);
    CHECK(mp3OutputRate(96000) == 48000);
    CHECK(mp3OutputRate(88200) == 44100);
    if (!needLame()) {
        CHECK(false);
        return;
    }
    auto src = sine(2, 96000 * 2, 96000, 1000.0, 0.5f);
    auto f = tempDir("mp3") / "96k.mp3";
    std::string err;
    CHECK(writeMp3(f, *src, Mp3Options{}, err));
    MediaInfo info;
    auto back = decodeMedia(f, 0, err, nullptr, &info);
    CHECK(back != nullptr);
    if (!back) return;
    CHECK(info.sampleRate == 48000);
    CHECK_NEAR(double(back->frames) / 48000.0, 2.0, 0.03);
    CHECK_NEAR(linToDb(back->peakAbs()), linToDb(0.5f), 0.5);
}

TEST(mp3_exportar_proyecto_y_verificar) {
    if (!needLame()) {
        CHECK(false);
        return;
    }
    Project p;
    MediaPool pool;
    auto m = mediaFrom(music(48000, 2.0), "m.wav");
    pool.add(m);
    std::string tid = edit::addTrack(p, "Voz", TrackRole::Instrumental).id;
    edit::addClip(p, tid, *m, 0);
    ExportRequest req;
    req.path = tempDir("mp3") / "mezcla.mp3";
    req.mp3 = true;
    req.mp3opt.bitrateKbps = 192;
    req.start = 0;
    req.end = p.contentEnd();
    TrackSlots slots;
    auto g = buildRenderGraph(p, pool, slots);
    auto r = exportMix(*g, req);
    CHECK(r.ok);
    CHECK(r.verify.allOk());
    if (!r.verify.allOk()) std::printf("  %s\n", r.verify.detail.c_str());
    // 192 kb/s * 2 s ~ 48 KB
    const auto size = fs::file_size(req.path);
    CHECK(size > 40000 && size < 60000);
}

TEST(mp3_no_se_pasa_del_tope) {
    if (!needLame()) {
        CHECK(false);
        return;
    }
    // Una mezcla apretada contra el tope: al comprimirla, los picos suben y sonaría rota.
    Project p;
    MediaPool pool;
    const auto b = std::make_shared<AudioBuffer>();
    b->allocate(2, 48000 * 3, 48000);
    uint32_t r = 9;
    for (auto& ch : b->channels)
        for (float& x : ch) x = (r = r * 1664525u + 1013904223u) >> 31 ? 0.97f : -0.97f;
    const auto m = mediaFrom(b, "ruido.wav");
    pool.add(m);
    edit::addClip(p, edit::addTrack(p, "Voz", TrackRole::Instrumental).id, *m, 0);
    ExportRequest req;
    req.path = tempDir("mp3") / "tope.mp3";
    req.mp3 = true;
    req.mp3opt.bitrateKbps = 192;
    req.end = p.contentEnd();
    TrackSlots slots;
    const auto g = buildRenderGraph(p, pool, slots);
    MixExport x(*g, req);
    double last = 0;
    bool back = false;
    while (x.step()) back = back || x.fraction() < last - 1e-9, last = x.fraction();
    CHECK(!back);
    CHECK(x.result().ok && x.result().verify.reopened);
    std::printf("  pico de la mezcla %.1f dB, del MP3 %.1f dB\n", x.result().levels.samplePeakDb, x.result().verify.peakReadDb);
    CHECK(x.result().levels.samplePeakDb < -1.0);  // se ha escrito otra vez, más baja
    CHECK(x.result().verify.peakReadDb < 0.6);
}

TEST(mp3_error_claro_si_no_hay_lame) {
    // Ruta inexistente: tras el primer intento real ya cargado no se puede probar en el mismo
    // proceso, asi que solo se comprueba que el error de escritura en una carpeta inexistente es claro.
    if (!needLame()) {
        CHECK(false);
        return;
    }
    auto src = sine(1, 4800, 48000, 440.0, 0.3f);
    std::string err;
    CHECK(!writeMp3(tempDir("mp3") / "no" / "existe" / "x.mp3", *src, Mp3Options{}, err));
    CHECK(!err.empty());
    // Mono tambien funciona.
    auto f = tempDir("mp3") / "mono.mp3";
    CHECK(writeMp3(f, *src, Mp3Options{}, err));
    MediaInfo info;
    auto back = decodeMedia(f, 0, err, nullptr, &info);
    CHECK(back && info.channels == 1);
}
