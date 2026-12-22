// Unir clips: la cancion suena igual antes y despues.
#include <algorithm>
#include <cmath>

#include "engine/timeline/clip_stretch.h"
#include "services/export/exporter.h"
#include "services/export/join_clips.h"
#include "services/util/paths.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

namespace {

constexpr int kSr = 48000;

std::shared_ptr<MediaItem> put(MediaPool& pool, std::shared_ptr<MediaItem> m) {
    pool.add(m);
    return m;
}

double biggestDifference(const AudioBuffer& a, const AudioBuffer& b) {
    double d = a.numChannels() == b.numChannels() && a.frames == b.frames ? 0 : 1e9;
    for (int ch = 0; d < 1e9 && ch < a.numChannels(); ++ch)
        for (int64_t i = 0; i < a.frames; ++i) d = std::max(d, std::fabs(double(a.channels[size_t(ch)][size_t(i)]) - b.channels[size_t(ch)][size_t(i)]));
    return d;
}

std::shared_ptr<AudioBuffer> mix(const Project& p, const MediaPool& pool) {
    TrackSlots slots;
    const auto g = buildRenderGraph(p, pool, slots);
    return renderOffline(*g, 0, 6 * kSr);
}

// Une 'ids' como lo hace el programa y devuelve cuanto cambia la mezcla.
double joinAndCompare(Project& p, MediaPool& pool, const std::vector<std::string>& ids, size_t expectParts, int expectChannels) {
    const auto before = mix(p, pool);
    std::string problem;
    const auto parts = join::prepare(p, pool, ids, problem);
    CHECK(problem.empty());
    CHECK(parts.size() == expectParts);
    for (const auto& part : parts) {
        const auto audio = join::render(part);
        CHECK(audio != nullptr);
        if (!audio) return 1e9;
        if (expectChannels) CHECK(audio->numChannels() == expectChannels);
        CHECK(audio->frames == part.end - part.start);
        auto m = std::make_shared<MediaItem>();
        m->id = newId();
        m->buffer = audio;
        pool.add(m);
        CHECK(!join::replace(p, part, *m).empty());
    }
    for (const auto& id : ids) CHECK(p.findClip(id) == nullptr);
    return biggestDifference(*before, *mix(p, pool));
}

struct Song {
    Project p;
    MediaPool pool;
    std::string track, a, b, c;
};

// Tres clips de voz (mono): dos que se pisan (cruce automatico) y otro con ganancia y fundidos, en una pista con su
// volumen, su panorama y un efecto.
Song song() {
    Song s;
    s.p.sampleRate = kSr;
    const auto m = put(s.pool, mediaFrom(sine(1, 2 * kSr, kSr, 220, 0.4f), "voz.wav"));
    const auto n = put(s.pool, mediaFrom(sine(1, 2 * kSr, kSr, 331, 0.3f), "voz2.wav"));
    s.track = edit::addTrack(s.p, "Voz", TrackRole::LeadVocal).id;
    s.a = edit::addClip(s.p, s.track, *m, kSr / 2);
    s.b = edit::addClip(s.p, s.track, *n, 2 * kSr);
    s.c = edit::addClip(s.p, s.track, *m, 4 * kSr);
    Clip& c = *s.p.findClip(s.c);
    c.offset = 5000;
    c.length = kSr;
    c.gainDb = -7;
    c.fadeIn = 9000;
    c.fadeOut = 12000;
    Track& t = *s.p.findTrack(s.track);
    t.volumeDb = -4;
    t.pan = 0.35f;
    return s;
}

}  // namespace

TEST(unir_clips_mono_suena_igual) {
    Song s = song();
    CHECK(joinAndCompare(s.p, s.pool, {s.a, s.b, s.c}, 1, 1) < 1e-5);
    CHECK(s.p.findTrack(s.track)->clips.size() == 1);
    const Clip& c = s.p.findTrack(s.track)->clips[0];
    CHECK(c.start == kSr / 2 && c.end() == 5 * kSr);
}

TEST(unir_solo_algunos_clips_suena_igual) {
    // El tercero se queda como estaba, y el segundo se une cruzandose con el primero, que no entra.
    Song s = song();
    CHECK(joinAndCompare(s.p, s.pool, {s.b, s.c}, 1, 1) < 1e-5);
    CHECK(s.p.findTrack(s.track)->clips.size() == 2);
}

TEST(unir_clips_mono_y_estereo_suena_igual) {
    // Sin efectos y con ellos: el programa trata distinto lo mono en cada caso, y la mezcla no puede cambiar.
    for (const bool fx : {false, true})
        for (const bool all : {true, false}) {
            Song s = song();
            if (fx) edit::addEffect(s.p.findTrack(s.track)->inserts, FxType::Saturation);  // no lineal: nota cualquier cambio de nivel
            const std::string d = edit::addClip(s.p, s.track, *put(s.pool, mediaFrom(sine(2, kSr, kSr, 150, 0.3f), "coro.wav")), 5 * kSr);
            if (all) {
                s.p.findTrack(s.track)->pan = 0;
                CHECK(joinAndCompare(s.p, s.pool, {s.a, s.b, s.c, d}, 1, 2) < 1e-5);  // de todo un poco
            } else {
                CHECK(joinAndCompare(s.p, s.pool, {s.b, s.c}, 1, 1) < 1e-5);  // solo los mono de una pista con estereo
                CHECK(s.p.findClip(d) != nullptr);
            }
        }
}

TEST(unir_clips_con_otro_en_medio_no_lo_tapa) {
    Song s = song();
    std::string problem;
    CHECK(join::prepare(s.p, s.pool, {s.a, s.c}, problem).empty());
    CHECK(problem.find(s.p.findClip(s.b)->name) != std::string::npos);
    // Una toma silenciada debajo no estorba: no suena.
    s.p.findClip(s.b)->muted = true;
    CHECK(joinAndCompare(s.p, s.pool, {s.a, s.c}, 1, 1) < 1e-5);
}

TEST(unir_varias_pistas_da_un_clip_por_pista) {
    Song s = song();
    const std::string other = edit::addTrack(s.p, "Coro", TrackRole::Harmonies).id;
    const std::string d = edit::addClip(s.p, other, *put(s.pool, mediaFrom(sine(1, kSr, kSr, 440, 0.2f), "coro.wav")), kSr);
    CHECK(joinAndCompare(s.p, s.pool, {s.a, s.b, d}, 2, 1) < 1e-5);
    CHECK(s.p.findTrack(s.track)->clips.size() == 2 && s.p.findTrack(other)->clips.size() == 1);
}

TEST(unir_clips_que_han_cambiado_no_toca_nada) {
    Song s = song();
    std::string problem;
    const auto parts = join::prepare(s.p, s.pool, {s.a, s.b}, problem);
    CHECK(parts.size() == 1);
    MediaItem m;
    m.id = "x";
    m.buffer = join::render(parts[0]);
    s.p.findClip(s.b)->start += 10;  // se ha movido mientras se calculaba
    CHECK(join::replace(s.p, parts[0], m).empty());
    CHECK(s.p.findTrack(s.track)->clips.size() == 3);
}

TEST(unir_clips_sin_audio_avisa) {
    Song s = song();
    s.p.findClip(s.b)->mediaId = "stre-todavia-no";
    std::string problem;
    CHECK(join::prepare(s.p, s.pool, {s.a, s.b}, problem).empty());
    CHECK(problem.find("todavía") != std::string::npos);
}
