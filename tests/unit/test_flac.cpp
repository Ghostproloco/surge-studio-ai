// Pruebas del codificador FLAC propio: se escribe, se vuelve a leer con el
// decodificador de miniaudio (dr_flac, independiente del codificador) y se
// comparan las muestras una a una.
#include <cmath>
#include <cstdint>
#include <vector>

#include "engine/audio/media_decoder.h"
#include "services/export/flac_writer.h"
#include "services/export/wav_writer.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

namespace {

uint32_t g_lcg = 12345;
int32_t noise(int32_t range) {
    g_lcg = g_lcg * 1664525u + 1013904223u;
    return int32_t(int64_t(g_lcg >> 8) % (2 * int64_t(range) + 1)) - range;
}

// Devuelve el numero de muestras distintas (0 = sin perdida).
int64_t roundtripInt(const std::vector<int32_t>& data, int channels, int sr, int bps, const char* name,
                     uintmax_t* fileSize = nullptr) {
    auto dir = tempDir("flac");
    fs::path f = dir / name;
    std::string err;
    if (!writeFlacInt(f, data, channels, sr, bps, err)) return -1;
    if (fileSize) *fileSize = fs::file_size(f);
    MediaInfo info;
    auto back = decodeMedia(f, 0, err, nullptr, &info);
    if (!back) return -2;
    const int64_t frames = int64_t(data.size()) / channels;
    if (back->frames != frames || info.channels != channels || info.sampleRate != sr) return -3;
    const double scale = bps == 16 ? 32768.0 : 8388608.0;
    int64_t bad = 0;
    for (int64_t i = 0; i < frames; ++i)
        for (int c = 0; c < channels; ++c) {
            const double v = double(back->channels[size_t(c)][size_t(i)]) * scale;
            if (int64_t(std::llround(v)) != data[size_t(i * channels + c)]) ++bad;
        }
    return bad;
}

}  // namespace

TEST(flac_16_bits_estereo_sin_perdida) {
    std::vector<int32_t> d;
    const int frames = 10007;  // no es multiplo del bloque: el ultimo bloque es corto
    for (int i = 0; i < frames; ++i) {
        const double s = std::sin(i * 0.031) * 20000;
        d.push_back(int32_t(s) + noise(300));
        d.push_back(int32_t(s * 0.5) + noise(3000));
    }
    CHECK(roundtripInt(d, 2, 48000, 16, "e16.flac") == 0);
}

TEST(flac_24_bits_valores_extremos_sin_perdida) {
    // Izquierda al maximo y derecha al minimo: el canal lateral necesita 25 bits.
    std::vector<int32_t> d;
    for (int i = 0; i < 9000; ++i) {
        const bool alt = (i / 7) % 2 == 0;
        d.push_back(alt ? 8388607 : -8388608);
        d.push_back(alt ? -8388608 : 8388607);
    }
    for (int i = 0; i < 5000; ++i) {  // ruido a escala completa (bloques sin prediccion util)
        d.push_back(noise(8388607));
        d.push_back(noise(8388607));
    }
    CHECK(roundtripInt(d, 2, 44100, 24, "e24.flac") == 0);
}

TEST(flac_mono_silencio_y_frecuencia_rara) {
    std::vector<int32_t> d(20000, 0);           // silencio: subtramas constantes
    for (int i = 12000; i < 20000; ++i) d[size_t(i)] = noise(100);
    CHECK(roundtripInt(d, 1, 37800, 16, "mono.flac") == 0);  // frecuencia sin codigo propio
    std::vector<int32_t> tiny = {5, -5, 7};     // menos muestras que el orden del predictor
    CHECK(roundtripInt(tiny, 1, 48000, 24, "corto.flac") == 0);
}

TEST(flac_comprime_un_tono) {
    std::vector<int32_t> d;
    for (int i = 0; i < 48000; ++i) {
        const int32_t s = int32_t(std::sin(i * 2 * 3.14159265358979 * 440 / 48000) * 6000000);
        d.push_back(s);
        d.push_back(s);
    }
    uintmax_t size = 0;
    CHECK(roundtripInt(d, 2, 48000, 24, "tono.flac", &size) == 0);
    const uintmax_t wavSize = 48000ull * 2 * 3;
    CHECK(size > 0 && size < wavSize / 2);
}

TEST(flac_y_wav_dan_las_mismas_muestras) {
    // Mismo dither y mismo redondeo: el FLAC debe contener exactamente lo mismo que el WAV.
    auto dir = tempDir("flac_wav");
    auto b = sine(2, 30000, 48000, 997, 0.7f);
    WavWriteOptions o;
    o.format = WavFormat::Pcm16;
    o.dither = true;
    std::string err;
    CHECK(writeWav(dir / "a.wav", *b, o, err));
    CHECK(writeFlac(dir / "a.flac", *b, o, err));
    auto w = decodeMedia(dir / "a.wav", 0, err);
    auto f = decodeMedia(dir / "a.flac", 0, err);
    CHECK(w && f);
    if (!w || !f) return;
    CHECK(w->frames == f->frames);
    int64_t diff = 0;
    for (int c = 0; c < 2; ++c)
        for (int64_t i = 0; i < w->frames; ++i)
            if (w->channels[size_t(c)][size_t(i)] != f->channels[size_t(c)][size_t(i)]) ++diff;
    CHECK(diff == 0);
    CHECK(!fs::exists(dir / "a.flac.part"));
    o.format = WavFormat::Float32;
    CHECK(!writeFlac(dir / "b.flac", *b, o, err));  // FLAC no admite coma flotante
}
