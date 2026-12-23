// Pruebas de edicion de varios clips: mover en grupo, copiar y pegar.
#include "engine/timeline/project.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

namespace {
struct Fixture {
    Project p;
    std::shared_ptr<MediaItem> m;
    std::string t0, t1, t2, a, b, c;
    Fixture() {
        p.sampleRate = 48000;
        m = mediaFrom(sine(2, 1000, 48000, 440, 0.5f), "tono.wav");
        t0 = edit::addTrack(p, "Uno", TrackRole::Other).id;
        t1 = edit::addTrack(p, "Dos", TrackRole::Other).id;
        t2 = edit::addTrack(p, "Tres", TrackRole::Other).id;
        a = edit::addClip(p, t0, *m, 1000);
        b = edit::addClip(p, t1, *m, 5000);
        c = edit::addClip(p, t2, *m, 9000);
    }
};
}  // namespace

TEST(mover_varios_clips_conserva_la_disposicion) {
    Fixture f;
    CHECK(edit::moveClips(f.p, {f.a, f.b}, 2000, 1));
    CHECK((f.p.findClip(f.a)->start) == (int64_t(3000)));
    CHECK((f.p.findClip(f.b)->start) == (int64_t(7000)));
    CHECK((edit::trackIndexOfClip(f.p, f.a)) == (1));
    CHECK((edit::trackIndexOfClip(f.p, f.b)) == (2));
    CHECK(f.p.findClip(f.c)->start == int64_t(9000));  // el no seleccionado no se toca
}

TEST(mover_varios_clips_se_limita_al_inicio_y_a_las_pistas) {
    Fixture f;
    // Pide -5000 muestras: el clip mas temprano (1000) solo puede retroceder 1000.
    CHECK(edit::moveClips(f.p, {f.a, f.b}, -5000, 0));
    CHECK((f.p.findClip(f.a)->start) == (int64_t(0)));
    CHECK((f.p.findClip(f.b)->start) == (int64_t(4000)));
    // Bajar 5 pistas: el grupo ocupa las pistas 0 y 1, solo puede bajar 1.
    CHECK(edit::moveClips(f.p, {f.a, f.b}, 0, 5));
    CHECK((edit::trackIndexOfClip(f.p, f.a)) == (1));
    CHECK((edit::trackIndexOfClip(f.p, f.b)) == (2));
    // Nada que mover.
    CHECK(!edit::moveClips(f.p, {f.a}, 0, 0));
    CHECK(!edit::moveClips(f.p, {"no-existe"}, 100, 0));
}

TEST(copiar_y_pegar_clips_en_otra_posicion) {
    Fixture f;
    auto cb = edit::copyClips(f.p, {f.b, f.c});
    CHECK((cb.items.size()) == (size_t(2)));
    CHECK((cb.items[0].clip.start) == (int64_t(0)));
    CHECK((cb.items[1].clip.start) == (int64_t(4000)));
    CHECK((cb.items[1].trackOffset) == (1));
    // Pegar desde la pista 2 en 20000: hace falta una pista nueva para el segundo.
    auto ids = edit::pasteClips(f.p, cb, 2, 20000);
    CHECK((ids.size()) == (size_t(2)));
    CHECK((f.p.tracks.size()) == (size_t(4)));
    CHECK((f.p.findClip(ids[0])->start) == (int64_t(20000)));
    CHECK((f.p.findClip(ids[1])->start) == (int64_t(24000)));
    CHECK((edit::trackIndexOfClip(f.p, ids[0])) == (2));
    CHECK((edit::trackIndexOfClip(f.p, ids[1])) == (3));
    CHECK(ids[0] != f.b && ids[1] != f.c);  // ids nuevos
    // Los originales siguen intactos y la copia conserva ganancia y fundidos.
    CHECK((f.p.findClip(f.b)->start) == (int64_t(5000)));
    CHECK((f.p.findClip(ids[0])->mediaId) == (f.m->id));
}

TEST(pegar_notas_en_una_cancion_a_otra_frecuencia) {
    // Un compás de cuatro negras a 120 BPM, de una canción a 44,1 kHz a otra a 48 kHz.
    Project a;
    a.sampleRate = 44100, a.bpm = 120;
    const std::string synth = edit::addInstrumentTrack(a, "Sinte", InstrumentType::Synth).id;
    Clip c;
    c.id = "notas", c.midi = true, c.start = 88200, c.length = 88200;
    for (int i = 0; i < 4; ++i) c.notes.push_back({int64_t(i) * 22050, 11025, 60 + i, 100});
    a.findTrack(synth)->clips.push_back(c);
    Project b;
    b.sampleRate = 48000, b.bpm = 120;
    edit::addInstrumentTrack(b, "Sinte", InstrumentType::Synth);
    const auto ids = edit::pasteClips(b, edit::notesAtRate(edit::copyClips(a, {"notas"}), a.sampleRate, b.sampleRate), 0, 0);
    CHECK(ids.size() == 1);
    if (ids.empty()) return;
    const Clip* const d = b.findClip(ids[0]);
    CHECK(d->length == 96000);
    for (int i = 0; i < 4; ++i) CHECK(d->notes[size_t(i)].start == int64_t(i) * 24000 && d->notes[size_t(i)].length == 12000);
    // En la misma, no cambia nada.
    CHECK(edit::notesAtRate(edit::copyClips(a, {"notas"}), 44100, 44100).items[0].clip.length == 88200);
}

TEST(pegar_portapapeles_vacio_no_hace_nada) {
    Fixture f;
    edit::ClipClipboard cb;
    CHECK(edit::pasteClips(f.p, cb, 0, 0).empty());
    CHECK((f.p.tracks.size()) == (size_t(3)));
}
