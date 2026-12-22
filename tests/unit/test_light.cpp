// Luces de la interfaz: limites para personas sensibles a los destellos, reposo y espectro real.
#include <cmath>
#include <vector>

#include "dsp/analysis/live_spectrum.h"
#include "test_framework.h"
#include "ui/fx/light.h"

using namespace surge;
using namespace surge::fx;

namespace {
// Destellos en el segundo peor (WCAG 2.3.1): pareja de cambios opuestos de luminancia relativa >= 0,10
// con el estado oscuro por debajo de 0,80.
int worstFlashes(const std::vector<float>& y, int fps) {
    std::vector<int> at;  // fotograma de cada cambio
    float ref = y[0];
    int dir = 0;
    for (size_t i = 1; i < y.size(); ++i) {
        const float d = y[i] - ref;
        if (dir >= 0 && y[i] > ref && dir == 1) { ref = y[i]; continue; }
        if (dir <= 0 && y[i] < ref && dir == -1) { ref = y[i]; continue; }
        if (std::fabs(d) >= 0.10f && std::min(y[i], ref) < 0.80f) {
            at.push_back(int(i));
            dir = d > 0 ? 1 : -1;
            ref = y[i];
        }
    }
    int worst = 0;
    for (size_t a = 0; a < at.size(); ++a) {
        size_t b = a;
        while (b < at.size() && at[b] - at[a] < fps) ++b;
        worst = std::max(worst, int(b - a) / 2);
    }
    return worst;
}
}  // namespace

TEST(luz_paleta_visible_en_los_dos_temas) {
    // Graficos: al menos 3:1 frente a los fondos (WCAG 1.4.11).
    auto ratio = [](float a, float b) { return (std::max(a, b) + 0.05f) / (std::min(a, b) + 0.05f); };
    for (int i = 0; i < 240; ++i) {
        CHECK(ratio(relativeLuminance(huePalette(float(i) / 240.0f, false)), relativeLuminance(0x1B202C)) >= 3.0f);
        CHECK(ratio(relativeLuminance(huePalette(float(i) / 240.0f, true)), relativeLuminance(0xE4E8F0)) >= 3.0f);
    }
}

TEST(luz_nunca_mas_de_tres_destellos_por_segundo) {
    // Peor musica posible: puerta de 0 a 1 en nivel y graves, de 1 a 20 Hz, con la intensidad al maximo.
    for (int mode = 1; mode <= 4; ++mode)
        for (int hz = 1; hz <= 20; ++hz) {
            LightEngine e;
            e.cfg.mode = RgbMode(mode);
            e.cfg.intensity = 1.0f;
            std::vector<float> y;
            for (int f = 0; f < 600; ++f) {
                const float t = float(f) / 60.0f;
                const bool on = std::fmod(t * float(hz), 1.0f) < 0.5f;
                LightInput in;
                in.dt = 1.0f / 60.0f;
                in.playing = true;
                in.rmsDb = on ? -6.0f : -90.0f;
                in.low = on ? 1.0f : 0.0f;
                e.update(in);
                y.push_back(relativeLuminance(e.colorAt(0.3f)) * e.brightness());
            }
            CHECK(worstFlashes(y, 60) <= 3);
        }
}

TEST(luz_se_detiene_en_reposo) {
    for (int mode = 0; mode <= 4; ++mode) {
        LightEngine e;
        e.cfg.mode = RgbMode(mode);
        LightInput in;
        in.dt = 1.0f / 60.0f;
        in.playing = true;
        in.rmsDb = -8.0f;
        for (int f = 0; f < 120; ++f) e.update(in);
        in = {};
        in.dt = 1.0f / 60.0f;
        in.input = true;
        e.update(in);
        in.input = false;
        int frames = 0;
        while (e.moving() && frames < 60 * 30) e.update(in), ++frames;
        CHECK(!e.moving());
        CHECK(frames <= 60 * 10);  // como mucho diez segundos despues del ultimo gesto
    }
}

TEST(luz_reducir_movimiento) {
    LightEngine e;
    e.cfg.mode = RgbMode::Music;
    e.cfg.reduceMotion = true;
    LightInput in;
    in.dt = 1.0f / 60.0f;
    in.playing = true;
    in.rmsDb = -6;
    in.low = 1;
    e.update(in);
    const float b = e.brightness();
    const unsigned c = e.colorAt(0.2f);
    for (int f = 0; f < 300; ++f) {
        in.rmsDb = f % 20 < 10 ? -6.0f : -80.0f;
        in.low = f % 20 < 10 ? 1.0f : 0.0f;
        e.update(in);
        CHECK(std::fabs(e.brightness() - b) < 1e-6f);
        CHECK(e.colorAt(0.2f) == c);
        CHECK(e.pulse() == 0.0f);
    }
    e.cfg.highContrast = true;
    e.update(in);
    CHECK(e.brightness() == 0.0f);
}

TEST(espectro_en_directo_mide_un_seno) {
    LiveSpectrum sp;
    const int sr = 48000;
    std::vector<float> st(size_t(sr / 10) * 2);
    for (float hz : {60.0f, 440.0f, 5000.0f}) {
        for (size_t i = 0; i < st.size() / 2; ++i) st[2 * i] = st[2 * i + 1] = 0.5f * std::sin(6.2831853f * hz * float(i) / float(sr));
        for (int k = 0; k < 12; ++k) sp.update(sr, 1.0f);  // vacia lo anterior
        for (size_t i = 0; i + 256 <= st.size() / 2; i += 256) {
            sp.push(&st[2 * i], 256);
            sp.update(sr, 256.0f / float(sr));
        }
        int best = 0;
        for (int b = 1; b < LiveSpectrum::kBands; ++b)
            if (sp.bandsDb()[size_t(b)] > sp.bandsDb()[size_t(best)]) best = b;
        CHECK(std::fabs(std::log2(LiveSpectrum::bandHz(best) / hz)) < 0.35f);  // la banda correcta
        CHECK(std::fabs(sp.bandsDb()[size_t(best)] - (-6.0f)) < 2.0f);          // -6 dBFS
    }
    // Sin audio nuevo cae a silencio; si nadie lee, el productor no se bloquea ni desborda.
    for (int k = 0; k < 30; ++k) sp.update(sr, 0.1f);
    for (float v : sp.bandsDb()) CHECK(v <= -119.0f);
    for (int k = 0; k < 200; ++k) sp.push(st.data(), 256);
    sp.update(sr, 0.01f);
    CHECK(true);
}
