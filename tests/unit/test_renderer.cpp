// Pruebas del renderizador de mezcla (motor de audio offline).
#include <cmath>
#include <vector>

#include "engine/rendering/renderer.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

namespace {

struct Rig {
    Project p;
    MediaPool pool;
    TrackSlots slots;
    Rig() { p.sampleRate = 48000; }
    std::string addTrackWith(std::shared_ptr<AudioBuffer> b, int64_t start = 0, const std::string& name = "t") {
        auto m = mediaFrom(b, name + ".wav");
        pool.add(m);
        Track& t = edit::addTrack(p, name, TrackRole::Other);
        std::string tid = t.id;
        edit::addClip(p, tid, *m, start);
        return tid;
    }
    std::vector<float> L, R;
    void render(int64_t pos, int frames, int block = 0) {
        auto g = buildRenderGraph(p, pool, slots);
        auto r = std::make_unique<Renderer>();
        r->setSampleRate(p.sampleRate);
        L.assign(size_t(frames), 99.0f);
        R.assign(size_t(frames), 99.0f);
        if (block <= 0) {
            r->render(*g, pos, frames, L.data(), R.data(), nullptr);
        } else {
            for (int d = 0; d < frames; d += block) {
                int n = std::min(block, frames - d);
                r->render(*g, pos + d, n, L.data() + d, R.data() + d, nullptr);
            }
        }
    }
    float maxAbs() const {
        float m = 0;
        for (size_t i = 0; i < L.size(); ++i) m = std::max({m, std::fabs(L[i]), std::fabs(R[i])});
        return m;
    }
};

}  // namespace

TEST(silencio_sin_pistas_da_silencio) {
    Rig r;
    r.render(0, 5000);
    CHECK(r.maxAbs() == 0.0f);
}

TEST(pista_vacia_da_silencio) {
    Rig r;
    edit::addTrack(r.p, "vacia", TrackRole::Other);
    r.render(0, 3000);
    CHECK(r.maxAbs() == 0.0f);
}

TEST(clip_estereo_ganancia_unitaria_es_identico) {
    Rig r;
    auto b = sine(2, 10000, 48000, 440, 0.8f);
    r.addTrackWith(b);
    r.render(0, 10000);
    float maxErr = 0;
    for (int i = 0; i < 10000; ++i) {
        maxErr = std::max(maxErr, std::fabs(r.L[size_t(i)] - b->channels[0][size_t(i)]));
        maxErr = std::max(maxErr, std::fabs(r.R[size_t(i)] - b->channels[1][size_t(i)]));
    }
    CHECK(maxErr == 0.0f);
}

TEST(mono_centrado_usa_ley_menos_3db) {
    Rig r;
    r.addTrackWith(constant(1, 1000, 48000, 1.0f));
    r.render(0, 1000);
    CHECK_NEAR(r.L[10], std::sqrt(0.5), 1e-6);
    CHECK_NEAR(r.R[10], std::sqrt(0.5), 1e-6);
}

TEST(panorama_extremo) {
    Rig r;
    std::string tid = r.addTrackWith(constant(1, 1000, 48000, 0.5f));
    r.p.findTrack(tid)->pan = -1.0f;
    r.render(0, 1000);
    CHECK_NEAR(r.L[5], 0.5, 1e-6);
    CHECK_NEAR(r.R[5], 0.0, 1e-6);
    Rig s;
    std::string t2 = s.addTrackWith(constant(2, 1000, 48000, 0.5f));
    s.p.findTrack(t2)->pan = 1.0f;
    s.render(0, 1000);
    CHECK_NEAR(s.L[5], 0.0, 1e-6);
    CHECK_NEAR(s.R[5], 0.5, 1e-6);
}

TEST(suma_de_pistas) {
    Rig r;
    r.addTrackWith(constant(2, 1000, 48000, 0.25f), 0, "a");
    r.addTrackWith(constant(2, 1000, 48000, 0.125f), 0, "b");
    r.render(0, 1000);
    CHECK_NEAR(r.L[500], 0.375, 1e-7);
    CHECK_NEAR(r.R[500], 0.375, 1e-7);
}

TEST(fader_menos_6db_es_mitad) {
    Rig r;
    std::string tid = r.addTrackWith(constant(2, 1000, 48000, 0.8f));
    r.p.findTrack(tid)->volumeDb = -6.0206f;
    r.render(0, 1000);
    CHECK_NEAR(r.L[100], 0.4, 1e-4);
}

TEST(volumen_master) {
    Rig r;
    r.addTrackWith(constant(2, 1000, 48000, 0.8f));
    r.p.masterVolumeDb = -6.0206f;
    r.render(0, 1000);
    CHECK_NEAR(r.R[100], 0.4, 1e-4);
}

TEST(mute_y_solo) {
    Rig r;
    std::string a = r.addTrackWith(constant(2, 1000, 48000, 0.25f), 0, "a");
    std::string b = r.addTrackWith(constant(2, 1000, 48000, 0.5f), 0, "b");
    r.p.findTrack(a)->mute = true;
    r.render(0, 1000);
    CHECK_NEAR(r.L[10], 0.5, 1e-7);
    r.p.findTrack(a)->mute = false;
    r.p.findTrack(a)->solo = true;
    r.render(0, 1000);
    CHECK_NEAR(r.L[10], 0.25, 1e-7);
    (void)b;
}

TEST(inversion_de_polaridad) {
    Rig r;
    std::string a = r.addTrackWith(constant(2, 1000, 48000, 0.3f));
    r.p.findTrack(a)->polarityInvert = true;
    r.render(0, 1000);
    CHECK_NEAR(r.L[10], -0.3, 1e-7);
}

TEST(posicion_y_desplazamiento_del_clip) {
    Rig r;
    auto b = std::make_shared<AudioBuffer>();
    b->allocate(2, 1000, 48000);
    for (int i = 0; i < 1000; ++i) b->channels[0][size_t(i)] = b->channels[1][size_t(i)] = float(i) / 1000.0f;
    std::string tid = r.addTrackWith(b, 0);
    Clip& c = r.p.findTrack(tid)->clips[0];
    c.start = 100;
    c.offset = 50;
    c.length = 200;
    r.render(0, 400);
    CHECK(r.L[99] == 0.0f);
    CHECK_NEAR(r.L[100], 0.050, 1e-7);
    CHECK_NEAR(r.L[299], 0.249, 1e-7);
    CHECK(r.L[300] == 0.0f);
}

TEST(render_independiente_del_tamano_de_bloque) {
    Rig r;
    r.addTrackWith(sine(1, 20000, 48000, 330, 0.5f), 123, "a");
    r.addTrackWith(sine(2, 15000, 48000, 1000, 0.3f), 777, "b");
    r.p.tracks[0].pan = 0.3f;
    r.p.tracks[0].clips[0].fadeIn = 500;
    r.p.tracks[1].clips[0].fadeOut = 900;
    r.render(0, 21000);
    std::vector<float> L1 = r.L, R1 = r.R;
    for (int blk : {32, 64, 257, 1024, 2048}) {
        r.render(0, 21000, blk);
        float maxErr = 0;
        for (size_t i = 0; i < L1.size(); ++i)
            maxErr = std::max({maxErr, std::fabs(L1[i] - r.L[i]), std::fabs(R1[i] - r.R[i])});
        CHECK(maxErr == 0.0f);
    }
}

TEST(fundidos_de_entrada_y_salida) {
    Rig r;
    std::string tid = r.addTrackWith(constant(2, 1000, 48000, 1.0f));
    Clip& c = r.p.findTrack(tid)->clips[0];
    c.fadeIn = 100;
    c.fadeOut = 100;
    r.render(0, 1000);
    CHECK(r.L[0] == 0.0f);
    CHECK_NEAR(r.L[50], 0.5, 1e-5);
    CHECK_NEAR(r.L[500], 1.0, 1e-7);
    CHECK(r.L[999] < 0.01f);
    for (int i = 1; i < 100; ++i) CHECK(r.L[size_t(i)] >= r.L[size_t(i - 1)]);
}

TEST(dividir_un_clip_no_cambia_el_audio) {
    Rig r;
    std::string tid = r.addTrackWith(sine(2, 30000, 48000, 220, 0.7f), 1000);
    r.render(0, 32000);
    std::vector<float> before = r.L;
    std::string cid = r.p.findTrack(tid)->clips[0].id;
    std::string right = edit::splitClip(r.p, cid, 12345);
    CHECK(!right.empty());
    CHECK(r.p.findTrack(tid)->clips.size() == 2);
    r.render(0, 32000);
    float maxErr = 0;
    for (size_t i = 0; i < before.size(); ++i) maxErr = std::max(maxErr, std::fabs(before[i] - r.L[i]));
    CHECK(maxErr == 0.0f);
}

TEST(sin_nan_ni_infinitos) {
    Rig r;
    auto b = constant(2, 1000, 48000, 0.5f);
    b->channels[0][10] = std::nanf("");
    b->channels[1][20] = INFINITY;
    r.addTrackWith(b);
    r.render(0, 1000);
    bool finite = true;
    for (size_t i = 0; i < r.L.size(); ++i) finite = finite && std::isfinite(r.L[i]) && std::isfinite(r.R[i]);
    CHECK(finite);
}

TEST(cambio_de_volumen_suavizado_sin_saltos) {
    Rig r;
    std::string tid = r.addTrackWith(constant(2, 48000, 48000, 1.0f));
    auto renderer = std::make_unique<Renderer>();
    renderer->setSampleRate(48000);
    std::vector<float> L(4096), R(4096);
    auto g1 = buildRenderGraph(r.p, r.pool, r.slots);
    renderer->render(*g1, 0, 256, L.data(), R.data(), nullptr);
    r.p.findTrack(tid)->mute = true;
    auto g2 = buildRenderGraph(r.p, r.pool, r.slots);
    renderer->render(*g2, 256, 4096, L.data(), R.data(), nullptr);
    // El primer valor no puede caer de golpe a 0 y la bajada debe ser monotona.
    CHECK(L[0] > 0.9f);
    float maxStep = 0;
    for (int i = 1; i < 4096; ++i) maxStep = std::max(maxStep, std::fabs(L[size_t(i)] - L[size_t(i - 1)]));
    CHECK(maxStep < 0.01f);
    CHECK(L[4095] < 0.01f);
}

TEST(edicion_mover_duplicar_recortar) {
    Rig r;
    std::string tid = r.addTrackWith(constant(2, 1000, 48000, 0.5f));
    std::string t2 = edit::addTrack(r.p, "dest", TrackRole::Other).id;
    std::string cid = r.p.findTrack(tid)->clips[0].id;
    CHECK(edit::moveClip(r.p, cid, t2, 500));
    CHECK(r.p.findTrack(tid)->clips.empty());
    CHECK(r.p.findTrack(t2)->clips[0].start == 500);
    std::string dup = edit::duplicateClip(r.p, cid);
    CHECK(r.p.findClip(dup)->start == 1500);
    CHECK(edit::trimClipEnd(r.p, cid, 900, 1000));
    CHECK(r.p.findClip(cid)->length == 400);
    CHECK(edit::trimClipEnd(r.p, cid, 99999, 1000));
    CHECK(r.p.findClip(cid)->length == 1000);  // limitado al medio
    CHECK(edit::trimClipStart(r.p, cid, 700, 1000));
    CHECK(r.p.findClip(cid)->offset == 200);
    CHECK(r.p.findClip(cid)->length == 800);
    CHECK(edit::trimClipStart(r.p, cid, 0, 1000));
    CHECK(r.p.findClip(cid)->start == 500);  // no antes del inicio del medio
    CHECK(r.p.findClip(cid)->offset == 0);
}

TEST(crossfade_automatico_en_clips_solapados) {
    // Dos clips constantes en la misma pista, solapados 1000 muestras.
    Rig r;
    std::string tid = r.addTrackWith(constant(1, 3000, 48000, 0.5f), 0, "a");
    auto m = mediaFrom(constant(1, 3000, 48000, 0.5f), "b.wav");
    r.pool.add(m);
    edit::addClip(r.p, tid, *m, 2000);  // a: 0..3000, b: 2000..5000
    r.render(0, 5000);
    const float v0 = r.L[1000];                     // solo a
    CHECK(v0 > 0.1f);
    CHECK(std::fabs(r.L[4000] - v0) < 1e-5f);       // solo b
    // Potencia constante: en el centro del solape cada clip vale cos/sen(45 grados).
    CHECK(std::fabs(r.L[2500] - v0 * 1.41421356f) < 1e-3f);
    // Sin saltos al entrar y salir del solape.
    CHECK(std::fabs(r.L[2000] - r.L[1999]) < 0.01f);
    CHECK(std::fabs(r.L[3000] - r.L[2999]) < 0.01f);
    // Desactivado: los clips simplemente se suman.
    r.p.autoCrossfades = false;
    r.render(0, 5000);
    CHECK(std::fabs(r.L[2500] - 2 * v0) < 1e-5f);
}

TEST(crossfade_solo_con_solape_parcial) {
    std::vector<GClip> c(3);
    c[0].start = 0;    c[0].length = 1000;
    c[1].start = 200;  c[1].length = 100;   // contenido dentro de c[0]: sin fundido
    c[2].start = 1500; c[2].length = 100;   // separado: sin fundido
    computeAutoCrossfades(c);
    CHECK(c[0].xfadeOut == 0 && c[1].xfadeIn == 0 && c[1].xfadeOut == 0 && c[2].xfadeIn == 0);
    std::vector<GClip> d(2);
    d[0].start = 0;   d[0].length = 1000;
    d[1].start = 900; d[1].length = 500;
    computeAutoCrossfades(d);
    CHECK(d[0].xfadeOut == 100 && d[1].xfadeIn == 100);
}

TEST(automatizacion_de_volumen) {
    Rig r;
    std::string tid = r.addTrackWith(constant(1, 4000, 48000, 0.5f), 0, "a");
    r.render(0, 4000);
    const float v0 = r.L[100];
    Track* t = r.p.findTrack(tid);
    edit::setAutoPoint(*t, 1000, 0.0f);
    edit::setAutoPoint(*t, 2000, -20.0f);
    edit::setAutoPoint(*t, 3000, kAutoMinDb);  // silencio
    r.render(0, 4000);
    CHECK(std::fabs(r.L[500] - v0) < 1e-5f);                          // antes del primer punto: su valor
    CHECK(std::fabs(r.L[1500] - v0 * std::pow(10.f, -10.f / 20)) < 1e-4f);  // a mitad: -10 dB
    CHECK(std::fabs(r.L[2000] - v0 * 0.1f) < 1e-4f);                  // -20 dB exactos en el punto
    CHECK(r.L[3500] == 0.0f);                                          // despues del ultimo: silencio
    // Mismo resultado por bloques pequenos (el render en tiempo real va por partes).
    std::vector<float> whole = r.L;
    r.render(0, 4000, 97);
    float maxDiff = 0;
    for (size_t i = 0; i < whole.size(); ++i) maxDiff = std::max(maxDiff, std::fabs(whole[i] - r.L[i]));
    CHECK(maxDiff < 1e-6f);
}

TEST(puntos_de_automatizacion_ordenados_y_limitados) {
    Track t;
    edit::setAutoPoint(t, 500, 3.0f);
    edit::setAutoPoint(t, 100, -100.0f);   // se limita a kAutoMinDb
    edit::setAutoPoint(t, 300, 20.0f);     // se limita a kAutoMaxDb
    CHECK(edit::setAutoPoint(t, 500, -6.0f) == 2);  // misma posicion: se sustituye
    CHECK(t.volumeAuto.size() == 3);
    CHECK(t.volumeAuto[0].pos == 100 && t.volumeAuto[0].db == kAutoMinDb);
    CHECK(t.volumeAuto[1].db == kAutoMaxDb && t.volumeAuto[2].db == -6.0f);
    CHECK(std::fabs(automationDbAt(t.volumeAuto, 400) - 0.0f) < 1e-4f);  // entre +6 y -6
    CHECK(edit::removeAutoPoint(t, 1) && t.volumeAuto.size() == 2 && !edit::removeAutoPoint(t, 5));
    CHECK(automationDbAt({}, 123) == 0.0f);
}
