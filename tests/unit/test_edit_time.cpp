// Edicion del tiempo de toda la cancion: insertar, borrar, duplicar y mover un tramo, y cambiar el tempo con todo.
#include <algorithm>
#include <cmath>
#include <set>

#include "engine/rendering/render_graph.h"
#include "engine/timeline/edit_time.h"
#include "services/export/exporter.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

namespace {

// 120 BPM a 48 kHz: 1 compas = 96000 muestras. Beat (ruido) en los compases 1-16, voz con tres tomas en 5-9 y una frase
// que se sale 20000 muestras, sinte MIDI en 3-11, automatizacion de panorama (rampa) y de un efecto, marcadores y
// letra.
struct Song {
    static constexpr int64_t B = 96000;
    Project p;
    MediaPool pool;
    std::string beat, voice, synth;

    Song() {
        p.sampleRate = 48000;
        p.bpm = 120;
        auto noise = std::make_shared<AudioBuffer>();
        noise->allocate(1, 20 * B, 48000);
        unsigned z = 7;
        for (float& v : noise->channels[0]) {
            z = z * 1664525u + 1013904223u;
            v = (float(z >> 8) / 16777216.0f - 0.5f) * 0.4f;
        }
        auto m = mediaFrom(noise, "ruido.wav");
        pool.add(m);
        beat = edit::addTrack(p, "Beat", TrackRole::Instrumental).id;
        p.findClip(edit::addClip(p, beat, *m, 0))->length = 16 * B;
        voice = edit::addTrack(p, "Voz", TrackRole::LeadVocal).id;
        for (int i = 0; i < 3; ++i) {
            Clip* c = p.findClip(edit::addClip(p, voice, *m, 4 * B));
            c->offset = (i + 1) * 1000;
            c->length = 4 * B + 20000;
            c->takeGroup = "g";
            c->takeNo = i + 1;
            c->muted = i != 1;
        }
        edit::compRange(p, voice, 3, 6 * B, 7 * B, 480);
        const std::string fx = edit::addEffect(p.findTrack(voice)->inserts, FxType::Saturation);
        const std::string drive = "fx/" + fx + "/drive";
        edit::setLanePoint(*p.findTrack(voice), drive, 4 * B, 3);
        edit::setLanePoint(*p.findTrack(voice), drive, 6 * B, 12);
        edit::setLanePoint(*p.findTrack(voice), drive, 9 * B, 6);
        edit::setLanePoint(*p.findTrack(beat), "pan", 0, -0.5f);
        edit::setLanePoint(*p.findTrack(beat), "pan", 16 * B, 0.5f);
        synth = edit::addInstrumentTrack(p, "Sinte", InstrumentType::Synth).id;
        const std::string mc = edit::addMidiClip(p, synth, 2 * B, 8 * B);
        for (int i = 0; i < 32; ++i) p.findClip(mc)->notes.push_back({i * 24000, 12000, 48 + i % 12, 100});
        p.markers = {{newId(), "Intro", 0},
                     {newId(), "Verso", 4 * B},
                     {newId(), "Estribillo", 8 * B},
                     {newId(), "Final", 12 * B}};
        p.lyrics = {{4 * B + 100, "uno"}, {6 * B, "dos"}, {-1, "sin tiempo"}, {9 * B, "tres"}};
        p.loopStart = 4 * B;
        p.loopEnd = 8 * B;
        p.loopEnabled = true;
        p.punchIn = 9 * B;
        p.punchOut = 10 * B;
        p.punchEnabled = true;
    }
    std::shared_ptr<AudioBuffer> render(const Project& q, int64_t to) const {
        TrackSlots slots;
        auto g = buildRenderGraph(q, pool, slots);
        return renderOffline(*g, 0, to);
    }
};

// Diferencia maxima entre a[at..at+n) y b[bt..bt+n).
double difference(const AudioBuffer& a, int64_t at, const AudioBuffer& b, int64_t bt, int64_t n) {
    double m = 0;
    for (int c = 0; c < 2; ++c)
        for (int64_t i = 0; i < n; ++i) m = std::max(m, double(std::fabs(a.channel(c)[at + i] - b.channel(c)[bt + i])));
    return m;
}

// Notas que suenan, en la posicion de la cancion.
std::vector<std::pair<int64_t, int>> soundingNotes(const Project& p) {
    std::vector<std::pair<int64_t, int>> r;
    for (const Track& t : p.tracks)
        for (const Clip& c : t.clips)
            for (const MidiNote& n : c.notes) {
                const int64_t at = c.start - c.offset + n.start;
                if (at >= c.start && at < c.end()) r.push_back({at, n.pitch});
            }
    std::sort(r.begin(), r.end());
    return r;
}

void checkSane(const Project& p) {
    std::set<std::string> ids;
    size_t total = 0;
    auto ordered = [](const std::vector<AutoPoint>& v) {
        for (size_t i = 1; i < v.size(); ++i)
            if (v[i].pos <= v[i - 1].pos) return false;
        return true;
    };
    for (const Track& t : p.tracks) {
        for (const Clip& c : t.clips) {
            CHECK(c.start >= 0 && c.offset >= 0 && c.length > 0);
            ids.insert(c.id);
            ++total;
        }
        CHECK(std::is_sorted(t.clips.begin(), t.clips.end(),
                             [](const Clip& a, const Clip& b) { return a.start < b.start; }));
        CHECK(ordered(t.volumeAuto));
        for (const ParamLane& l : t.paramAuto) CHECK(ordered(l.points));
    }
    CHECK(ids.size() == total);
}

constexpr int64_t kMargin = 4800;  // 100 ms alrededor de una union (cruce y suavizado de ganancias)

}  // namespace

// Al quitar un trozo se dice antes qué clips se van con él; al moverlo no, que solo cambia de sitio.
TEST(edicion_quitar_un_trozo_dice_lo_que_se_va) {
    Song s;
    const int64_t B = Song::B;
    std::vector<std::pair<std::string, Clip>> gone;
    int asked = 0;
    edit::beforeTimeDelete = [&](Project& p, const std::vector<std::pair<std::string, Clip>>& v) {
        ++asked;
        for (const auto& [track, c] : v) CHECK(p.findTrack(track) && p.findClip(c.id));   // todavía están
        gone = v;
    };
    Project q = s.p;
    CHECK(edit::moveTime(q, 4 * B, 8 * B, 12 * B) && asked == 0);
    q = s.p;
    CHECK(!edit::duplicateTime(q, 4 * B, 8 * B, 8 * B).empty() && asked == 0);
    q = s.p;
    CHECK(edit::deleteTime(q, 4 * B, 8 * B) && asked == 1);
    edit::beforeTimeDelete = nullptr;
    int takes = 0, muted = 0;
    for (const auto& [track, c] : gone) {
        CHECK(!c.midi && !q.findClip(c.id) && c.start >= 4 * B && c.start < 8 * B);
        takes += track == s.voice, muted += track == s.voice && c.muted;
    }
    CHECK(takes >= 3 && muted >= 2);   // también las tomas calladas
}

TEST(tiempo_duplicar_un_tramo_con_todo) {
    Song s;
    const int64_t B = Song::B;
    Project q = s.p;
    const auto before = soundingNotes(q);
    const auto ids = edit::duplicateTime(q, 4 * B, 8 * B, 12 * B);
    CHECK(ids.size() >= 5);
    checkSane(q);
    const auto a = s.render(s.p, 17 * B), b = s.render(q, 21 * B);
    CHECK(difference(*a, 0, *b, 0, 12 * B - kMargin) < 2e-6);  // lo anterior no cambia
    // La copia suena igual que el original (salvo donde empieza y donde acaba la frase que se sale).
    CHECK(difference(*a, 4 * B + 48000, *b, 12 * B + 48000, 4 * B - 48000 - kMargin) < 2e-5);
    // Lo de despues, 4 compases mas tarde (el primer medio segundo lleva encima la cola de la frase copiada).
    CHECK(difference(*a, 12 * B + 48000, *b, 16 * B + 48000, 4 * B - 48000 - kMargin) < 2e-6);
    // Las notas del tramo estan otra vez, 8 compases despues.
    int found = 0;
    for (const auto& n : soundingNotes(q))
        if (n.first >= 12 * B && n.first < 16 * B)
            found += int(std::count(before.begin(), before.end(), std::make_pair(n.first - 8 * B, n.second)));
    CHECK(found == 16);
    // Las tomas copiadas son otro grupo: elegir una toma en la copia no toca el original.
    std::set<std::string> groups;
    for (const Clip& c : q.findTrack(s.voice)->clips) groups.insert(c.takeGroup);
    CHECK(groups.size() == 2);
    CHECK(q.lyrics.size() == 6 && q.markers.size() == 5);
    CHECK(q.loopStart == 4 * B && q.loopEnd == 8 * B);
}

TEST(tiempo_mover_un_tramo_y_devolverlo) {
    Song s;
    const int64_t B = Song::B;
    Project q = s.p;
    const auto a = s.render(s.p, 17 * B);
    CHECK(edit::moveTime(q, 8 * B, 12 * B, 4 * B));  // el estribillo, delante del verso
    checkSane(q);
    CHECK(soundingNotes(q).size() == soundingNotes(s.p).size());
    CHECK(q.contentEnd() == s.p.contentEnd());
    CHECK(q.markers[1].name == "Estribillo" && q.markers[1].position == 4 * B);
    CHECK(q.markers[2].name == "Verso" && q.markers[2].position == 8 * B);
    CHECK(q.loopStart == 8 * B && q.loopEnd == 12 * B);  // el loop estaba en el verso y va con el
    const auto third =
        std::find_if(q.lyrics.begin(), q.lyrics.end(), [](const LyricLine& l) { return l.text == "tres"; });
    CHECK(third != q.lyrics.end() && third->time == 5 * B);
    const auto b = s.render(q, 17 * B);
    CHECK(difference(*a, 0, *b, 0, 4 * B - kMargin) < 2e-6);
    CHECK(difference(*a, 12 * B + 48000, *b, 12 * B + 48000, 4 * B - 48000) < 2e-6);
    CHECK(edit::moveTime(q, 4 * B, 8 * B, 12 * B));  // y de vuelta
    const auto c = s.render(q, 17 * B);
    CHECK(difference(*a, kMargin, *c, kMargin, 4 * B - 2 * kMargin) < 2e-6);
    CHECK(difference(*a, 12 * B + 48000, *c, 12 * B + 48000, 4 * B - 48000) < 2e-6);
}

TEST(tiempo_borrar_cierra_el_hueco) {
    Song s;
    const int64_t B = Song::B;
    Project q = s.p;
    CHECK(edit::deleteTime(q, 0, 4 * B));  // la intro
    checkSane(q);
    CHECK(q.markers.front().name == "Verso" && q.markers.front().position == 0);
    CHECK(q.lyrics.front().time == 100);
    CHECK(q.loopStart == 0 && q.loopEnd == 4 * B);
    const auto a = s.render(s.p, 17 * B), b = s.render(q, 13 * B);
    CHECK(difference(*a, 4 * B + 48000, *b, 48000, 8 * B) < 2e-6);
}

TEST(tiempo_insertar_y_borrar_lo_deja_igual) {
    Song s;
    const int64_t B = Song::B;
    Project q = s.p;
    CHECK(edit::insertTime(q, 10 * B, 2 * B));
    checkSane(q);
    CHECK(q.contentEnd() == s.p.contentEnd() + 2 * B);
    CHECK(edit::deleteTime(q, 10 * B, 12 * B));
    CHECK(q.contentEnd() == s.p.contentEnd());
    const auto a = s.render(s.p, 17 * B), b = s.render(q, 17 * B);
    CHECK(difference(*a, 0, *b, 0, 17 * B) < 2e-4);  // los trozos vuelven a ser seguidos: sin cruce
}

TEST(tiempo_union_de_trozos_distintos_sin_salto) {
    // Un tono continuo al que se le quitan compases: sin cruce, la union podria saltar hasta el doble de la amplitud.
    Project p;
    p.sampleRate = 48000;
    MediaPool pool;
    auto m = mediaFrom(sine(1, 480000, 48000, 110.3, 0.5f), "tono.wav");
    pool.add(m);
    const std::string t = edit::addTrack(p, "Tono", TrackRole::Other).id;
    edit::addClip(p, t, *m, 0);
    CHECK(edit::deleteTime(p, 100000, 210007));
    TrackSlots slots;
    auto g = buildRenderGraph(p, pool, slots);
    const auto x = renderOffline(*g, 0, 300000);
    float jump = 0;
    for (int64_t i = 99000; i < 101000; ++i) jump = std::max(jump, std::fabs(x->channel(0)[i + 1] - x->channel(0)[i]));
    CHECK(jump < 0.02f);  // la pendiente propia del tono es 0,0051 por muestra (con la ley mono, -3 dB)
}

TEST(tiempo_una_frase_que_se_sale_poco_no_se_corta) {
    Song s;
    const int64_t B = Song::B;
    Project q = s.p;
    const size_t clips = q.findTrack(s.voice)->clips.size();
    edit::splitAllAt(q, 8 * B);  // la voz acaba 20000 muestras despues del compas 9 (menos de un tiempo)
    CHECK(q.findTrack(s.voice)->clips.size() == clips);
    CHECK(q.findTrack(s.beat)->clips.size() == 2);
}

TEST(tempo_cambia_y_mueve_la_cancion) {
    Song s;
    const int64_t B = Song::B;
    Project q = s.p;
    CHECK(edit::scaleTempo(q, 90));
    checkSane(q);
    CHECK(q.bpm == 90);
    const auto a = soundingNotes(s.p), b = soundingNotes(q);
    CHECK(a.size() == b.size());
    for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
        CHECK(std::llabs(b[i].first - std::llround(double(a[i].first) * 120 / 90)) <= 1);
        CHECK(a[i].second == b[i].second);
    }
    CHECK(q.lyrics[2].time == -1);  // una linea sin tiempo sigue sin tiempo
    CHECK(q.loopStart == std::llround(4 * B * 120.0 / 90));
    // El audio no se estira: misma duracion, otro sitio.
    CHECK(q.findTrack(s.beat)->clips[0].length == 16 * B);
    CHECK(!edit::scaleTempo(q, 90) && !edit::scaleTempo(q, 5) && !edit::scaleTempo(q, std::nan("")));
}

TEST(tiempo_rechaza_lo_que_no_tiene_sentido) {
    Song s;
    const int64_t B = Song::B;
    Project q = s.p;
    CHECK(!edit::moveTime(q, 4 * B, 8 * B, 6 * B));
    CHECK(!edit::moveTime(q, 8 * B, 4 * B, 0));
    CHECK(!edit::deleteTime(q, 5, 5));
    CHECK(!edit::insertTime(q, -1, 10));
    CHECK(edit::duplicateTime(q, 4 * B, 4 * B, 0).empty());
    CHECK(!edit::duplicateTime(q, 4 * B, 8 * B, 0).empty());  // al principio del todo, si
    checkSane(q);
}
