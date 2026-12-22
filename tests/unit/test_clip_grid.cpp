// Mover con iman sin perder la anacrusa y repetir a tempo.
#include <cmath>

#include "engine/timeline/clip_grid.h"
#include "test_framework.h"

using namespace surge;

namespace {
constexpr double kBeat = 48000 * 60.0 / 93, kBar = 4 * kBeat;  // 93 BPM, 4/4
int64_t at(double beats) {
    return std::llround(beats * kBeat);
}
}  // namespace

TEST(mover_con_iman_conserva_la_anacrusa) {
    // Una voz que entra medio tiempo antes del compas 5 y se lleva 16 compases mas alla, soltada 0,2 tiempos tarde.
    CHECK_NEAR(edit::snapMove(at(15.5), at(64.2), kBeat, 0), at(79.5), 1);
    CHECK_NEAR(edit::snapMove(at(15.5), at(64.2), kBar, 0), at(79.5), 1);
    // Con iman de linea: a menos de 6 px (aqui 0,05 tiempos) se pega; si no, conserva su desfase.
    CHECK_NEAR(edit::snapMove(at(15.5), at(64.47), kBeat, 0.05 * kBeat), at(80), 1);
    CHECK_NEAR(edit::snapMove(at(15.5), at(64.40), kBeat, 0.05 * kBeat), at(79.5), 1);
    // Un clip que ya esta en la cuadricula sigue en ella, tambien lejos (sin error acumulado).
    CHECK_NEAR(edit::snapMove(at(16), at(400.3), kBeat, 0), at(416), 1);
    CHECK(edit::snapMove(at(16), 0, kBeat, 0) == at(16));
    CHECK(edit::snapMove(at(15.5), 0, kBeat, 0) == at(15.5));  // un clic sin mover no cambia nada
    CHECK(edit::snapMove(at(1), at(-9), kBeat, 0) == 0);
    CHECK(edit::snapMove(1000, 234, 0, 0) == 1234);  // sin cuadricula
}

TEST(repetir_cae_siempre_a_tempo) {
    const double cases[][2] = {{0.25, 1}, {1.317, 2}, {2.1, 2},    {3.2, 4},   {4, 4},  {4.13, 4},
                               {8, 8},    {14, 16},   {32.52, 32}, {31.9, 32}, {16, 16}};
    for (const auto& c : cases) CHECK_NEAR(edit::repeatPeriod(at(c[0]), kBeat, kBar, kBeat), at(c[1]), 1);
    CHECK_NEAR(edit::repeatPeriod(at(0.2), kBeat, kBar, kBeat / 4), at(0.25), 1);  // un golpe con cuadricula de 1/16
    CHECK(edit::repeatPeriod(0, kBeat, kBar, kBeat) == 0);
}

TEST(repetir_varios_clips_a_la_vez) {
    Project p;
    const std::string a = edit::addInstrumentTrack(p, "Bateria", InstrumentType::Drums).id;
    const std::string b = edit::addInstrumentTrack(p, "Bajo", InstrumentType::Synth).id;
    const std::string k = edit::addMidiClip(p, a, 1000, 4000), n = edit::addMidiClip(p, b, 3000, 1000);
    const auto made = edit::repeatClips(p, {n, k}, 3, 4000);
    CHECK(made.size() == 6);
    CHECK(p.findTrack(a)->clips.size() == 4 && p.findTrack(b)->clips.size() == 4);
    for (int i = 0; i < 4; ++i) {
        CHECK(p.findTrack(a)->clips[size_t(i)].start == 1000 + 4000 * i);
        CHECK(p.findTrack(b)->clips[size_t(i)].start == 3000 + 4000 * i);
    }
    CHECK(edit::repeatClips(p, {}, 2, 4000).empty() && edit::repeatClips(p, {k}, 2, 0).empty());
}

TEST(alinear_un_bucle_no_lo_mueve_y_una_cancion_con_entrada_si) {
    const int sr = 48000;
    const double beat = 24000, bar = 4 * beat;  // 120 BPM
    // Un bucle que empieza en el compas 1: el detector puede creer que el primer compas es el tercer tiempo.
    CHECK(edit::alignToGrid(0, 0, 0, beat, bar, sr) == 0);
    CHECK(edit::alignToGrid(0, 0, 2 * beat + 300, beat, bar, sr) == 0);
    CHECK(edit::alignToGrid(int64_t(5 * bar), int64_t(5 * bar), 3 * beat, beat, bar, sr) == 0);
    // Puesto a ojo: al tiempo mas cercano.
    CHECK(edit::alignToGrid(int64_t(2 * bar) + 900, int64_t(2 * bar) + 900, 0, beat, bar, sr) == -900);
    // Con 0,37 s de entrada: su primer compas va a un compas, y si por la izquierda no cabe, al siguiente.
    const double down = 0.37 * sr;
    CHECK(edit::alignToGrid(0, 0, down, beat, bar, sr) == std::llround(bar - down));
    CHECK(edit::alignToGrid(int64_t(3 * bar), int64_t(3 * bar), down, beat, bar, sr) == std::llround(-down));
    // Un trozo recortado del medio: cuenta el archivo entero.
    CHECK(edit::alignToGrid(int64_t(bar) + 5000, int64_t(bar) + 5000 - 70000, down, beat, bar, sr) ==
          std::llround(std::round((bar + 5000 - 70000 + down) / bar) * bar - (bar + 5000 - 70000 + down)));
    CHECK(edit::alignToGrid(100, 100, 0, 0, bar, sr) == 0);
}
