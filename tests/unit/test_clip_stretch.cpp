// Pruebas de los clips estirados: sitio del clip, fundidos, afinacion, restauracion, guardado y audio.
#include <algorithm>
#include <cmath>

#include "engine/timeline/clip_stretch.h"
#include "engine/timeline/history.h"
#include "services/projects/project_io.h"
#include "services/stretch/clip_render.h"
#include "services/tune/clip_tune.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

namespace {

constexpr int kSr = 48000, kHop = 240;

struct Song {
    Project p;
    std::shared_ptr<MediaItem> src;
    std::string id;
    Clip& clip() { return *p.findClip(id); }
};

// Un clip de 1 s que suena desde el segundo 0,5 de un audio de 2 s y empieza en el segundo 3 de la cancion.
Song song() {
    Song s;
    s.p.sampleRate = kSr;
    s.src = mediaFrom(sine(1, 2 * kSr, kSr, 220, 0.3f), "voz.wav");
    s.id = edit::addClip(s.p, edit::addTrack(s.p, "Voz", TrackRole::LeadVocal).id, *s.src, 3 * kSr);
    Clip& c = s.clip();
    c.offset = kSr / 2;
    c.length = kSr;
    c.fadeIn = 4800;
    c.fadeOut = 9600;
    return s;
}

bool stretchTo(Song& s, edit::StretchSettings to) {
    return edit::applyClipStretch(s.p, s.id, to, s.src->buffer->frames, kHop);
}

}  // namespace

TEST(estirar_clip_mismo_trozo_y_vuelta_atras) {
    Song s = song();
    CHECK(!stretchTo(s, {}));  // nada que cambiar
    CHECK(stretchTo(s, {.ratio = 1.5}));
    const Clip& c = s.clip();
    CHECK(c.start == 3 * kSr);
    CHECK(c.offset == 36000 && c.length == 72000);
    CHECK(c.fadeIn == 7200 && c.fadeOut == 14400);
    CHECK(c.stretch.sourceMediaId == s.src->id && c.stretch.sourceFrames == 2 * kSr);
    CHECK(c.mediaId == c.stretch.stretchedMediaId && c.mediaId.rfind("stre-", 0) == 0);
    CHECK(c.mediaId == edit::stretchMediaId(c.stretch));
    // De un ajuste a otro se parte siempre del original, y al volver a 1 queda como estaba.
    CHECK(stretchTo(s, {.ratio = 0.5}));
    CHECK(s.clip().offset == 12000 && s.clip().length == 24000);
    CHECK(stretchTo(s, {}));
    CHECK(s.clip().stretch.empty() && s.clip().mediaId == s.src->id);
    CHECK(s.clip().offset == kSr / 2 && s.clip().length == kSr);
    CHECK(s.clip().fadeIn == 4800 && s.clip().fadeOut == 9600);
    // Fuera de limites se queda en el limite; sin sentido se rechaza.
    CHECK(stretchTo(s, {.ratio = 100}));
    CHECK_NEAR(s.clip().stretch.ratio, edit::kStretchMax, 1e-12);
    CHECK(!stretchTo(s, {.ratio = std::nan("")}));
    CHECK(!edit::applyClipStretch(s.p, "no existe", {.ratio = 2}, 1000, kHop));
}

TEST(estirar_clip_del_reves) {
    Song s = song();
    s.clip().offset = kSr / 4;
    CHECK(stretchTo(s, {.reverse = true}));
    // Sonaba de 0,25 a 1,25 s de un audio de 2 s: ahora de 0,75 a 1,75 s del audio dado la vuelta.
    CHECK(s.clip().offset == 36000 && s.clip().length == kSr);
    CHECK(s.clip().fadeIn == 9600 && s.clip().fadeOut == 4800);
    const auto r = edit::sourceRange(s.clip(), s.clip().start, s.clip().end());
    CHECK(r.start == kSr / 4 && r.length == kSr);
    // Un tramo del principio del clip es el final de lo que sonaba.
    const auto first = edit::sourceRange(s.clip(), s.clip().start, s.clip().start + 4800);
    CHECK(first.start == kSr / 4 + kSr - 4800 && first.length == 4800);
    CHECK(stretchTo(s, {.ratio = 2, .reverse = true}));
    const auto half = edit::sourceRange(s.clip(), s.clip().start, s.clip().start + kSr);
    CHECK(half.start == kSr / 4 + kSr / 2 && half.length == kSr / 2);
    CHECK(stretchTo(s, {}));
    CHECK(s.clip().offset == kSr / 4 && s.clip().fadeIn == 4800);
}

TEST(estirar_clip_afinado_mueve_las_notas) {
    Song s = song();
    ClipTune t;
    t.sourceOffset = kSr / 2;
    t.length = kSr;
    t.notes = {{10, 49, 57.0f, 57.0f}, {50, 119, 60.0f, 62.0f}};
    CHECK(edit::applyClipTune(s.p, s.id, tune::tuneMediaId(t), t));
    CHECK(stretchTo(s, {.ratio = 2, .semitones = 3}));
    const Clip& c = s.clip();
    CHECK(c.tune.sourceMediaId == c.stretch.stretchedMediaId && c.stretch.sourceMediaId == s.src->id);
    CHECK(c.mediaId == c.tune.tunedMediaId);
    CHECK(c.tune.sourceOffset == kSr && c.tune.length == 2 * kSr);
    CHECK(c.offset == 0 && c.length == 2 * kSr);
    CHECK(c.tune.notes.size() == 2);
    CHECK(c.tune.notes[0].first == 20 && c.tune.notes[0].last == 99);
    CHECK(c.tune.notes[1].first == 100 && c.tune.notes[1].last == 239);
    CHECK_NEAR(c.tune.notes[1].center, 63.0, 1e-6);
    CHECK_NEAR(c.tune.notes[1].target, 65.0, 1e-6);
    // Del reves: las mismas notas en orden contrario, en el sitio que les toca.
    CHECK(stretchTo(s, {.reverse = true}));
    CHECK(c.tune.notes[0].first == kSr / kHop - 119 && c.tune.notes[0].last == kSr / kHop - 50);
    CHECK_NEAR(c.tune.notes[0].target, 62.0, 1e-6);
    CHECK(c.tune.notes[1].first == kSr / kHop - 49 && c.tune.notes[1].last == kSr / kHop - 10);
    CHECK(stretchTo(s, {}));
    CHECK(c.stretch.empty() && c.tune.sourceMediaId == s.src->id);
    CHECK(c.tune.notes[0].first == 10 && c.tune.notes[0].last == 49 && c.tune.notes[1].last == 119);
    CHECK_NEAR(c.tune.notes[1].target, 62.0, 1e-6);
    // En cinta, el doble de rapido es una octava mas arriba.
    CHECK(stretchTo(s, {.ratio = 0.5, .mode = 2}));
    CHECK_NEAR(c.tune.notes[0].center, 69.0, 1e-5);
    CHECK(edit::removeClipTune(s.p, s.id));
    CHECK(c.mediaId == c.stretch.stretchedMediaId && c.offset == kSr / 4 && c.length == kSr / 2);
}

TEST(estirar_clip_con_restauracion_debajo) {
    Song s = song();
    CHECK(stretchTo(s, {.ratio = 1.25, .semitones = -2, .mode = 1}));
    const std::string plain = s.clip().mediaId;
    ClipRestore r;
    r.noise = true;
    r.restoredMediaId = "rest-1";
    CHECK(edit::applyClipRestore(s.p, s.id, r));
    const Clip& c = s.clip();
    // Se restaura el original, y lo que suena es esa version estirada.
    CHECK(c.restore.sourceMediaId == s.src->id && c.stretch.sourceMediaId == "rest-1");
    CHECK(c.mediaId == c.stretch.stretchedMediaId && c.mediaId != plain);
    CHECK(c.offset == 30000 && c.length == 60000);
    CHECK(edit::setClipRestoreActive(s.p, s.id, false));
    CHECK(c.mediaId == plain);
    CHECK(edit::setClipRestoreActive(s.p, s.id, true));
    CHECK(stretchTo(s, {}));
    CHECK(c.mediaId == "rest-1" && c.stretch.empty());
    CHECK(stretchTo(s, {.ratio = 2}));
    CHECK(edit::removeClipRestore(s.p, s.id));
    CHECK(c.stretch.sourceMediaId == s.src->id && c.mediaId == edit::stretchMediaId(c.stretch));
}

TEST(estirar_clip_se_guarda_y_se_abre) {
    Song s = song();
    MediaPool pool;
    pool.add(s.src);
    CHECK(stretchTo(s, {.ratio = 0.8, .semitones = 1.5, .mode = 1, .reverse = true}));
    auto out = mediaFrom(stretch::renderClip(*s.src->buffer, s.clip().stretch), "voz_estirado.wav");
    out->id = s.clip().mediaId;
    out->path.clear();
    out->derived = out->pendingWrite = true;
    pool.add(out);
    const fs::path dir = fs::temp_directory_path();
    auto reopen = [&](const Project& p) {
        Project q;
        std::vector<MediaRef> refs;
        std::string err;
        CHECK(deserializeProject(serializeProject(p, pool, dir), dir, q, refs, err));
        CHECK(std::count_if(refs.begin(), refs.end(), [&](const MediaRef& r) { return r.id == s.src->id || r.id == out->id; }) == 2);
        return q;
    };
    Project q = reopen(s.p);
    const Clip* c = q.findClip(s.id);
    CHECK(c != nullptr);
    if (!c) return;
    CHECK(c->mediaId == out->id && c->offset == s.clip().offset && c->length == s.clip().length);
    CHECK(edit::stretchSettings(*c) == edit::stretchSettings(s.clip()));
    CHECK(c->stretch.sourceFrames == 2 * kSr);
    CHECK(edit::stretchMediaId(c->stretch) == out->id);
    // Una version anterior no lo abre: al guardarlo perderia el estirado. Sin clips estirados, la version de siempre.
    CHECK(serializeProject(s.p, pool, dir).find("\"version\": 6") != std::string::npos);
    CHECK(serializeProject(song().p, pool, dir).find("\"version\": 6") == std::string::npos);
    // Datos que no cuadran: el clip se abre con el audio que lleva y sin estirado.
    Project bad = s.p;
    bad.findClip(s.id)->stretch.ratio = 50;
    CHECK(reopen(bad).findClip(s.id)->stretch.empty());
}

TEST(estirar_clip_se_deshace) {
    Song s = song();
    History h;
    h.push(s.p, "Estirar");
    CHECK(stretchTo(s, {.ratio = 2}));
    CHECK(h.undo(s.p));
    CHECK(s.clip().stretch.empty() && s.clip().length == kSr && s.clip().mediaId == s.src->id);
    CHECK(h.redo(s.p));
    CHECK(s.clip().length == 2 * kSr && !s.clip().stretch.empty());
}

TEST(estirar_clip_el_audio_cae_donde_dice_el_clip) {
    // Estereo con un golpe corto en el segundo 0,75: a donde vaya el golpe tiene que mirar el clip.
    auto b = std::make_shared<AudioBuffer>();
    b->allocate(2, 2 * kSr, kSr);
    for (int i = 0; i < 480; ++i)
        for (auto& ch : b->channels) ch[size_t(36000 + i)] = 0.8f * std::exp(-float(i) / 90.0f) * std::sin(0.4f * float(i));
    auto peakAt = [](const AudioBuffer& x) {
        const auto& ch = x.channels[1];
        return int64_t(std::max_element(ch.begin(), ch.end(), [](float a, float c) { return std::fabs(a) < std::fabs(c); }) - ch.begin());
    };
    const int64_t hit = peakAt(*b);
    for (const edit::StretchSettings& to : {edit::StretchSettings{.ratio = 1.5}, {.ratio = 0.75, .mode = 1}, {.ratio = 2, .mode = 2},
                                            {.reverse = true}, {.ratio = 1.5, .reverse = true}, {.semitones = 5}}) {
        ClipStretch c;
        c.sourceMediaId = "x";
        c.sourceFrames = b->frames;
        c.ratio = to.ratio;
        c.semitones = to.semitones;
        c.mode = to.mode;
        c.reverse = to.reverse;
        const auto out = stretch::renderClip(*b, c);
        CHECK(out != nullptr);
        if (!out) continue;
        CHECK(out->numChannels() == 2 && out->sampleRate == kSr && !out->hasNonFinite());
        CHECK(out->frames == edit::stretchedFrames(b->frames, to.ratio));
        const double want = double(to.reverse ? b->frames - 1 - hit : hit) * to.ratio;
        CHECK_NEAR(double(peakAt(*out)), want, kSr * 0.012);  // 12 ms
    }
    // Solo del reves: las mismas muestras, exactas.
    ClipStretch c;
    c.sourceMediaId = "x";
    c.sourceFrames = b->frames;
    c.reverse = true;
    const auto out = stretch::renderClip(*b, c);
    CHECK(out && std::equal(b->channels[0].begin(), b->channels[0].end(), out->channels[0].rbegin()));
    c.ratio = 1.3;
    CHECK(stretch::renderClip(*b, c, [](float) { return false; }) == nullptr);  // cancelado
}

TEST(estirar_clip_midi_mueve_sus_notas) {
    Project p;
    p.sampleRate = kSr;
    const std::string tid = edit::addInstrumentTrack(p, "Piano", InstrumentType::Synth).id;
    const std::string id = edit::addMidiClip(p, tid, 1000, 4 * kSr);
    Clip& c = *p.findClip(id);
    c.offset = 4800;
    c.notes = {{4800, 24000, 60, 100}, {52800, 48000, 67, 90}};
    CHECK(edit::applyClipStretch(p, id, {.ratio = 0.5, .semitones = 12}, 0, kHop));
    CHECK(c.start == 1000 && c.offset == 2400 && c.length == 2 * kSr && c.stretch.empty());
    CHECK(c.notes[0].pitch == 72 && c.notes[0].start == 2400 && c.notes[0].length == 12000);
    CHECK(c.notes[1].pitch == 79 && c.notes[1].start == 26400 && c.notes[1].length == 24000);
    // Del reves: la primera nota pasa a ser la ultima del tramo que suena.
    CHECK(edit::applyClipStretch(p, id, {.reverse = true}, 0, kHop));
    CHECK(c.notes[0].start == 2400 + 2 * kSr - 12000 && c.notes[0].length == 12000);
    // Subir mas de lo que cabe: suben todas lo mismo.
    CHECK(edit::applyClipStretch(p, id, {.semitones = 24}, 0, kHop));
    CHECK(edit::applyClipStretch(p, id, {.semitones = 24}, 0, kHop));
    CHECK(c.notes[1].pitch == 127 && c.notes[0].pitch == 120);
    CHECK(!edit::applyClipStretch(p, id, {.semitones = 24}, 0, kHop));
    CHECK(!edit::applyClipStretch(p, id, {}, 0, kHop));
}
