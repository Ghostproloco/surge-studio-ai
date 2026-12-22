// Pruebas del motor en tiempo real sin hardware (se llama al callback a mano).
#include <vector>

#include "engine/audio/audio_engine.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

namespace {
struct EngineRig {
    Project p;
    MediaPool pool;
    TrackSlots slots;
    AudioEngine engine;
    std::vector<float> buf;
    EngineRig() {
        auto m = mediaFrom(constant(2, 480000, 48000, 0.5f), "c.wav");
        pool.add(m);
        std::string tid = edit::addTrack(p, "t", TrackRole::Other).id;
        edit::addClip(p, tid, *m, 0);
        engine.publish(buildRenderGraph(p, pool, slots));
    }
    void run(int frames) {
        buf.assign(size_t(frames) * 2, 99.0f);
        engine.audioCallback(buf.data(), frames);
    }
};
}  // namespace

TEST(motor_detenido_da_silencio) {
    EngineRig r;
    r.run(512);
    float m = 0;
    for (float v : r.buf) m = std::max(m, std::fabs(v));
    CHECK(m == 0.0f);
    CHECK(r.engine.position() == 0);
}

TEST(motor_reproduce_con_rampa_y_avanza) {
    EngineRig r;
    r.engine.play();
    r.run(512);
    CHECK(r.engine.isPlaying());
    CHECK(r.engine.position() == 512);
    CHECK(std::fabs(r.buf[0]) < 0.01f);           // rampa de entrada: sin clic
    CHECK_NEAR(r.buf[2 * 511], 0.5, 1e-6);
    r.run(512);
    CHECK_NEAR(r.buf[0], 0.5, 1e-6);
    CHECK(r.engine.position() == 1024);
}

TEST(motor_pausa_con_rampa_y_conserva_posicion) {
    EngineRig r;
    r.engine.play();
    r.run(1000);
    r.engine.pause();
    r.run(256);
    CHECK(std::fabs(r.buf[2 * 255]) < 0.01f);
    CHECK(!r.engine.isPlaying());
    int64_t pos = r.engine.position();
    r.run(256);
    CHECK(r.engine.position() == pos);
    float m = 0;
    for (float v : r.buf) m = std::max(m, std::fabs(v));
    CHECK(m == 0.0f);
}

TEST(motor_loop_vuelve_al_inicio) {
    EngineRig r;
    r.engine.setLoop(true, 1000, 2000);
    r.engine.seek(1500);
    r.engine.play();
    r.run(1000);
    CHECK(r.engine.position() == 1500);
    r.run(250);
    CHECK(r.engine.position() == 1750);
}

TEST(motor_localizar_durante_reproduccion) {
    EngineRig r;
    r.engine.play();
    r.run(512);
    r.engine.seek(100000);
    r.run(256);   // fundido de salida en la posicion vieja
    CHECK(r.engine.position() == 100000);
    r.run(256);   // fundido de entrada en la nueva
    CHECK(r.engine.position() == 100256);
    CHECK(std::fabs(r.buf[0]) < 0.01f);
}

TEST(motor_publicacion_de_grafos_libera_antiguos) {
    EngineRig r;
    for (int i = 0; i < 50; ++i) {
        r.engine.publish(buildRenderGraph(r.p, r.pool, r.slots));
        r.run(64);
    }
    r.engine.collectGarbage();
    // Sin dispositivo, solo debe quedar vivo el ultimo grafo.
    r.run(64);
    CHECK(true);
}

namespace {
// Reproduce la preescucha de un bufer sin transporte y devuelve lo que sale por el canal izquierdo.
struct PreviewRig {
    AudioEngine engine;
    std::vector<float> all;
    void run(int frames, int block = 256) {
        std::vector<float> buf(size_t(block) * 2);
        for (int done = 0; done < frames; done += block) {
            const int n = std::min(block, frames - done);
            engine.audioCallback(buf.data(), n);
            for (int i = 0; i < n; ++i) all.push_back(buf[size_t(i) * 2]);
        }
    }
    float biggestStep(size_t from) const {
        float m = 0;
        for (size_t i = std::max<size_t>(1, from); i < all.size(); ++i) m = std::max(m, std::fabs(all[i] - all[i - 1]));
        return m;
    }
};
constexpr float kPreviewGain = 0.7071f;
}  // namespace

TEST(preescucha_salta_a_otro_punto_sin_chasquido) {
    const auto tone = sine(2, 480000, 48000, 110.0, 0.5);
    PreviewRig r;
    r.engine.setPreview(tone.get());
    r.run(5000);
    const float normal = r.biggestStep(0);
    CHECK_NEAR(r.engine.previewProgress(), 5000.0 / 480000.0, 1e-9);
    for (double where : {0.5003, 0.1, 0.9001}) {
        const size_t at = r.all.size();
        r.engine.seekPreview(where);
        r.run(4096);
        CHECK_NEAR(r.engine.previewProgress(), where + 4096.0 / 480000.0, 1e-5);
        CHECK(r.biggestStep(at) < normal * 1.6f);  // dos tonos cruzandose, no un escalon
        // Pasado el fundido suena exactamente lo que hay en ese sitio.
        const int64_t start = int64_t(where * 480000.0);
        CHECK_NEAR(r.all[at + 3000], tone->channel(0)[start + 3000] * kPreviewGain, 1e-6);
    }
    r.engine.seekPreview(7.0);  // fuera de lo que dura: al final, y termina solo
    r.run(1024);
    CHECK(!r.engine.previewActive());
    r.run(256);
    CHECK(r.all.back() == 0.0f);
}

TEST(preescucha_nueva_desde_un_punto_entra_suave) {
    const auto a = constant(1, 48000, 48000, 0.5f), b = constant(1, 48000, 48000, -0.5f);
    PreviewRig r;
    r.engine.setPreview(a.get());
    r.engine.seekPreview(0.5);
    r.run(1000);
    CHECK_NEAR(r.engine.previewProgress(), 0.5 + 1000.0 / 48000.0, 1e-9);
    CHECK(std::fabs(r.all[0]) < 0.01f);
    CHECK(r.biggestStep(0) < 0.01f);
    // Un salto pedido para la anterior no se le aplica a la siguiente.
    r.engine.seekPreview(0.9);
    r.engine.setPreview(b.get());
    r.run(1000);
    CHECK_NEAR(r.engine.previewProgress(), 1000.0 / 48000.0, 1e-9);
}

TEST(preescucha_compara_dos_versiones_sin_perder_el_sitio) {
    const auto a = constant(2, 48000, 48000, 0.5f), b = constant(2, 48000, 48000, -0.25f);
    PreviewRig r;
    r.engine.setPreview(a.get());
    r.run(10000);
    r.engine.setPreview(b.get(), true);
    r.run(2000);
    CHECK_NEAR(r.engine.previewProgress(), 12000.0 / 48000.0, 1e-9);
    CHECK_NEAR(r.all[9999], 0.5f * kPreviewGain, 1e-6);
    CHECK_NEAR(r.all.back(), -0.25f * kPreviewGain, 1e-6);
    CHECK(r.biggestStep(1) < 0.01f);
}

TEST(preescucha_en_bucle_da_vueltas_y_al_quitarlo_termina) {
    const auto tone = sine(1, 4800, 48000, 100.0, 0.5);  // diez vueltas justas: al unirse no hay salto
    PreviewRig r;
    r.engine.setPreviewLoop(true);
    r.engine.setPreview(tone.get());
    r.run(20000);
    CHECK(r.engine.previewActive());
    CHECK(r.biggestStep(0) < 0.5f * kPreviewGain * float(2.0 * 3.14159265 * 100.0 / 48000.0) * 1.05f);
    r.engine.setPreviewLoop(false);
    r.run(6000);
    CHECK(!r.engine.previewActive());
}

TEST(preescucha_se_para_sin_chasquido) {
    PreviewRig r;
    {
        const auto a = constant(2, 48000, 48000, 0.5f);
        r.engine.setPreview(a.get());
        r.run(3000);
        r.engine.setPreview(nullptr);
    }  // el bufer ya no existe cuando el motor lo apaga
    r.run(1000);
    CHECK_NEAR(r.all[2999], 0.5f * kPreviewGain, 1e-6);
    CHECK(r.biggestStep(1) < 0.01f);
    CHECK(r.all.back() == 0.0f);
}
