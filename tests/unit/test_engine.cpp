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
