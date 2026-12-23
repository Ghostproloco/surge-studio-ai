// Mover con iman sin perder la anacrusa y repetir a tempo.
#include <cmath>
#include <map>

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

// Un beat suelto en el que el programa oyó 70 y va a 140: escribir 140 lo corrige, no lo acelera.
TEST(corregir_el_tempo_medido_no_estira_el_audio) {
    Project p;
    p.sampleRate = 48000;
    p.bpm = p.heardBpm = 70;
    Track t;
    t.id = "t";
    Clip c;
    c.id = "c", c.mediaId = "beat", c.length = 48000 * 181 + 777;
    t.clips.push_back(c);
    p.tracks.push_back(t);
    edit::Source beat{48000 * 181 + 777, 70, false};
    const auto source = [&](const Clip&) { return beat; };
    const auto fixes = [&](double bpm) { return edit::correctsTempo(p, bpm, edit::paces(p, source), source); };
    CHECK(fixes(140) && fixes(35) && fixes(93) && fixes(71));
    p.heardBpm = 0;   // el tempo lo eligió la persona: quiere otra velocidad, salvo que sea el doble o la mitad
    CHECK(fixes(140) && !fixes(93));
    p.heardBpm = 70;
    beat.named = true;   // «beat 70 bpm.wav»: no es una medida
    CHECK(!fixes(93));
    beat = {int64_t(std::llround(p.samplesPerBar() * 4)), 70, false};   // un bucle de compases justos lo confirma
    p.tracks[0].clips[0].length = beat.frames;
    CHECK(!fixes(80) && fixes(140));
    beat = {48000 * 181 + 777, 70, false};
    Clip other = c;
    other.id = "d", other.mediaId = "otro";
    p.tracks[0].clips.push_back(other);
    CHECK(!fixes(93));   // dos audios que van a lo mismo: el tempo era ese
    p.tracks[0].clips.pop_back();
    p.tracks[0].clips[0].stretch.ratio = 1.1;
    p.tracks[0].clips[0].stretch.sourceMediaId = "beat";
    CHECK(!fixes(140));   // ya se ha puesto a otro tempo una vez
}

TEST(un_bucle_sigue_el_tempo_y_de_una_voz_no_se_sabe) {
    Project p;
    p.sampleRate = 48000;
    p.bpm = 95;
    const std::string tid = edit::addTrack(p, "Audio", TrackRole::Other).id;
    std::map<std::string, edit::Source> files;
    const auto put = [&](const char* id, double bars, double bpm = 0) -> Clip& {
        Clip c;
        c.id = c.mediaId = id;
        c.length = 1000;  // un trozo: lo que cuenta es el archivo
        files[id] = {std::llround(bars * p.samplesPerBar()), bpm};
        p.findTrack(tid)->clips.push_back(c);
        return p.findTrack(tid)->clips.back();
    };
    // Uno solo en su pista: 's' si va con el tempo, '?' si no se sabe, '-' si es un golpe.
    const auto only = [&](double bars, double bpm = 0) {
        p.findTrack(tid)->clips.clear();
        put("x", bars, bpm);
        const auto r = edit::paces(p, [&](const Clip& c) { return files[c.id]; });
        return !r.follow.empty() ? 's' : !r.unknown.empty() ? '?' : '-';
    };
    CHECK(only(4) == 's' && only(1) == 's' && only(8.001) == 's');  // compases justos: un bucle
    CHECK(only(4.3) == '?' && only(21.71) == '?' && only(8.02) == '?');
    CHECK(only(0.2) == '-');
    // Si se sabe su ritmo, manda. La mitad y el doble son el mismo.
    CHECK(only(4.3, 95.1) == 's' && only(4.3, 190) == 's' && only(0.2, 95) == 's');
    CHECK(only(4, 97) == '?' && only(4.3, 120) == '?');
    p.timeSigNum = 3;
    CHECK(only(5) == 's' && only(5.33) == '?');
    p.timeSigNum = 4;

    // Una voz a trozos: que uno mida compases justos es casualidad.
    p.findTrack(tid)->clips.clear();
    put("a", 2.81), put("b", 3), put("c", 2.67), put("golpe", 0.1);
    auto r = edit::paces(p, [&](const Clip& c) { return files[c.id]; });
    CHECK(r.follow.empty() && r.unknown.size() == 3);
    // Lo que ya se estiró fue para que fuera con la canción. Cambiarle solo el tono no dice nada.
    p.findClip("a")->stretch.sourceMediaId = "a", p.findClip("a")->stretch.ratio = 1.03;
    p.findClip("c")->stretch.sourceMediaId = "c", p.findClip("c")->stretch.semitones = 2;
    r = edit::paces(p, [&](const Clip& c) { return files[c.id]; });
    CHECK(r.follow == std::vector<std::string>{"a"} && r.unknown.size() == 2);
    // Y lo que canta el programa se hizo sobre su canción; lo que graba la persona en esa pista, no se sabe.
    p.song.recipe = "algo", p.song.tracks = {{"principal", tid}}, p.song.media = {"c"};
    r = edit::paces(p, [&](const Clip& c) { return files[c.id]; });
    CHECK(r.follow == (std::vector<std::string>{"a", "c", "b"}) && r.unknown.empty());  // sin dudas a su lado, los compases justos valen
    files["b"].frames = std::llround(3.3 * p.samplesPerBar());
    r = edit::paces(p, [&](const Clip& c) { return files[c.id]; });
    CHECK(r.follow == (std::vector<std::string>{"a", "c"}) && r.unknown == std::vector<std::string>{"b"});
}
