// Colocar lo importado: pistas, sitio, tempo y tonalidad.
#include <cmath>

#include "engine/timeline/clip_stretch.h"
#include "services/import/import_place.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surge::import;
using surgetest::mediaFrom;
using surgetest::sine;

namespace {

Ready audio(const std::string& name, double seconds, TrackRole role, double bpm = 0, float confidence = 0.9f, double down = 0) {
    Ready r;
    r.media = mediaFrom(sine(1, int64_t(seconds * 8000), 8000, 110, 0.2f), name + ".wav");
    r.name = name;
    r.role = role;
    if (bpm > 0) {
        r.tempo.ok = true;
        r.tempo.bpm = r.tempo.bpmRaw = bpm;
        r.tempo.confidence = confidence;
        r.tempo.firstDownbeat = down;
    }
    return r;
}

Project song(double bpm = 120) {
    Project p;
    p.sampleRate = 8000;
    p.bpm = bpm;
    return p;
}

double seconds(const Project& p, int64_t v) { return double(v) / p.sampleRate; }

}  // namespace

TEST(importar_pistas_de_una_cancion_quedan_juntas_y_a_su_tempo) {
    Project p = song(120);
    // La bateria es la que mejor se mide; la voz, mal. Las tres van con la medida de la bateria.
    const std::vector<Ready> items = {audio("Voz", 40, TrackRole::LeadVocal, 97, 0.4f, 0.31), audio("Bateria", 40, TrackRole::Drums, 140, 0.95f, 0.0),
                                      audio("Bajo", 40.01, TrackRole::Bass)};
    CHECK_NEAR(groupTempo(items).bpm, 140, 1e-9);
    Plan plan;
    plan.tempo = Follow::SongToAudio;
    plan.bpm = 140;
    plan.songKey = "Am";
    const Placed r = place(p, items, plan);
    CHECK_NEAR(p.bpm, 140, 1e-9);
    CHECK(p.key == "Am");
    CHECK(p.heardKey == "Am" && p.heardBpm == 140);   // los ha puesto el programa: no los ha elegido nadie
    CHECK((p.tracks.size()) == (size_t(3)));
    CHECK((r.clips.size()) == (size_t(3)));
    CHECK((r.tracks.size()) == (size_t(3)));
    CHECK(p.tracks[0].name == "Voz" && p.tracks[1].name == "Bateria" && p.tracks[2].name == "Bajo");
    for (const Track& t : p.tracks) {
        CHECK((t.clips.size()) == (size_t(1)));
        CHECK((t.clips[0].start) == (int64_t(0)));
        CHECK(t.clips[0].stretch.empty());
    }
}

TEST(importar_pistas_con_entrada_se_mueven_todas_lo_mismo) {
    // Entrada de 0,7 s antes del primer compas: puestas en el compas 5, su primer compas cae en un compas y siguen juntas.
    Project p = song(100);
    const std::vector<Ready> items = {audio("A", 30, TrackRole::Drums, 100, 0.9f, 0.7), audio("B", 30, TrackRole::Other, 100, 0.5f, 1.9)};
    Plan plan;
    plan.tempo = Follow::SongToAudio;
    plan.bpm = 100;
    plan.at = int64_t(p.samplesPerBar() * 4);
    place(p, items, plan);
    CHECK((p.tracks[0].clips[0].start) == (p.tracks[1].clips[0].start));
    const double bars = (double(p.tracks[0].clips[0].start) + 0.7 * 8000) / p.samplesPerBar();
    CHECK_NEAR(bars, std::round(bars), 0.001);
}

TEST(importar_bucles_se_ajustan_al_tempo_de_la_cancion) {
    Project p = song(120);
    // 100 BPM, 2 compases: 4,8 s. A 120 duran 4 s. 65 BPM es la mitad de 130: se estira muy poco.
    const std::vector<Ready> items = {audio("Bucle", 4.8, TrackRole::Drums, 100), audio("Lento", 7.384, TrackRole::Other, 65), audio("Voz", 7, TrackRole::LeadVocal),
                                      audio("Golpe", 0.4, TrackRole::Drums)};
    Plan plan;
    plan.tempo = Follow::AudioToSong;
    const Placed r = place(p, items, plan);
    CHECK_NEAR(p.bpm, 120, 1e-9);
    CHECK((r.fitted) == (2));
    CHECK((r.unsure) == (1));
    CHECK_NEAR(seconds(p, p.tracks[0].clips[0].length), 4.0, 0.01);
    CHECK_NEAR(edit::stretchSettings(p.tracks[1].clips[0]).ratio, 130.0 / 120.0, 1e-6);
    CHECK_NEAR(seconds(p, p.tracks[2].clips[0].length), 7.0, 0.01);
    CHECK(p.tracks[2].clips[0].stretch.empty());
    CHECK(p.tracks[3].clips[0].stretch.empty());
}

TEST(importar_la_cancion_coge_el_tempo_y_el_bucle_distinto_se_ajusta) {
    Project p = song(120);
    const std::vector<Ready> items = {audio("Bateria", 19.2, TrackRole::Drums, 100, 0.95f), audio("Bajo", 9.6, TrackRole::Bass, 100.01, 0.9f),
                                      audio("Otro", 15, TrackRole::Other, 128, 0.8f)};
    CHECK_NEAR(groupTempo(items).bpm, 100, 0.02);
    Plan plan;
    plan.tempo = Follow::SongToAudio;
    plan.bpm = 100;
    const Placed r = place(p, items, plan);
    CHECK_NEAR(p.bpm, 100, 1e-9);
    CHECK((r.fitted) == (1));
    CHECK(p.tracks[0].clips[0].stretch.empty());
    CHECK(p.tracks[1].clips[0].stretch.empty());  // una centesima de BPM en 10 s no se oye
    CHECK_NEAR(edit::stretchSettings(p.tracks[2].clips[0]).ratio, 128.0 / 100.0, 1e-6);
}

TEST(importar_uno_detras_de_otro) {
    Project p = song(120);
    const std::string into = edit::addTrack(p, "Mis bucles", TrackRole::Drums).id;
    // 2 compases cada uno (4 s), el segundo con una cola de 0,3 s: el tercero empieza en su compas igualmente.
    const std::vector<Ready> items = {audio("Uno", 4, TrackRole::Drums, 120), audio("Dos", 4.3, TrackRole::Drums, 120), audio("Tres", 4, TrackRole::Drums, 120)};
    Plan plan;
    plan.layout = Layout::OneAfterAnother;
    plan.tempo = Follow::AudioToSong;
    plan.trackId = into;
    const Placed r = place(p, items, plan);
    CHECK((p.tracks.size()) == (size_t(1)));
    CHECK((r.tracks.size()) == (size_t(1)));
    CHECK((p.tracks[0].clips.size()) == (size_t(3)));
    CHECK_NEAR(seconds(p, p.tracks[0].clips[1].start), 4.0, 0.001);
    CHECK_NEAR(seconds(p, p.tracks[0].clips[2].start), 8.0, 0.001);
    // Sin tocar el tempo, pegados tal cual.
    Project q = song(90);
    plan.trackId.clear();
    plan.tempo = Follow::Nothing;
    place(q, items, plan);
    CHECK((q.tracks.size()) == (size_t(1)));
    CHECK(q.tracks[0].name == "Uno");
    CHECK_NEAR(seconds(q, q.tracks[0].clips[2].start), 8.3, 0.001);
}

TEST(importar_seguidos_en_una_pista_de_instrumento_hace_una_nueva) {
    Project p = song();
    const std::string synth = edit::addInstrumentTrack(p, "Sinte", InstrumentType::Synth).id;
    Plan plan;
    plan.layout = Layout::OneAfterAnother;
    plan.trackId = synth;
    const Placed r = place(p, {audio("Uno", 1, TrackRole::Other), audio("Dos", 1, TrackRole::Other)}, plan);
    CHECK((p.tracks.size()) == (size_t(2)));
    CHECK((r.clips.size()) == (size_t(2)));
    CHECK(p.findTrack(synth)->clips.empty());
}

TEST(importar_lleva_lo_melodico_a_la_tonalidad_de_la_cancion) {
    CHECK((semitonesBetween(9, true, 0, false)) == (0));   // La menor y Do mayor: las mismas notas
    CHECK((semitonesBetween(0, false, 2, false)) == (2));
    CHECK((semitonesBetween(2, true, 9, true)) == (-5));   // de Re menor a La menor, por el camino corto
    CHECK((semitonesBetween(0, false, 6, false)) == (6));
    CHECK((semitonesBetween(11, true, 0, true)) == (1));
    Project p = song();
    p.key = "Am";
    std::vector<Ready> items = {audio("Guitarra", 4, TrackRole::Other), audio("Caja", 4, TrackRole::Drums), audio("Piano", 4, TrackRole::Other)};
    items[0].keyKnown = items[1].keyKnown = items[2].keyKnown = true;
    items[0].key = 7, items[0].minor = true;  // Sol menor: +2
    items[1].key = 7, items[1].minor = true;  // la bateria no se toca
    items[2].key = 0;                         // Do mayor: ya va
    Plan plan;
    plan.matchKey = true;
    const Placed r = place(p, items, plan);
    CHECK((r.tuned) == (1));
    CHECK_NEAR(edit::stretchSettings(p.tracks[0].clips[0]).semitones, 2, 1e-9);
    CHECK(p.tracks[1].clips[0].stretch.empty());
    CHECK(p.tracks[2].clips[0].stretch.empty());
    int key = -1;
    bool minor = false;
    CHECK(groupKey(items, key, minor));
}

// Una voz con sus dobles y el beat, cada archivo con lo que se le ha medido: manda el beat, que lleva los acordes y el ritmo.
TEST(importar_voces_y_beat_manda_el_beat) {
    std::vector<Ready> items = {audio("Voz", 53, TrackRole::LeadVocal, 93, 0.5f), audio("Doble 1", 53, TrackRole::Doubles, 93, 0.5f), audio("Doble 2", 53, TrackRole::Doubles, 93.1, 0.5f),
                                audio("Coros", 53, TrackRole::Harmonies, 93, 0.4f), audio("Beat", 65, TrackRole::Instrumental, 91, 0.65f)};
    for (Ready& r : items) r.keyKnown = true, r.key = 2, r.minor = true;   // las voces, en Re menor
    items[4].key = 7;                                                      // el beat, en Sol menor
    int key = -1;
    bool minor = false;
    CHECK(groupKey(items, key, minor) && key == 7 && minor);
    CHECK_NEAR(groupTempo(items).bpm, 91, 1e-9);
    // Con pistas de una misma canción, igual: aunque una voz se mida «más segura».
    for (Ready& r : items) r = audio(r.name, 53, r.role, r.tempo.bpm, r.role == TrackRole::Instrumental ? 0.5f : 0.9f);
    CHECK_NEAR(groupTempo(items).bpm, 91, 1e-9);
    // Sin beat, los acordes y el bajo. Dos contra uno entre ellos: la que más se repite.
    items = {audio("Voz", 30, TrackRole::LeadVocal), audio("Doble", 30, TrackRole::Doubles), audio("Coros", 30, TrackRole::Harmonies), audio("Guitarra", 30, TrackRole::Other), audio("Piano", 30, TrackRole::Other), audio("Bajo", 30, TrackRole::Bass)};
    const int keys[] = {0, 0, 0, 9, 4, 9};
    for (size_t i = 0; i < items.size(); ++i) items[i].keyKnown = true, items[i].key = keys[i], items[i].minor = i > 2;
    items[0].key = items[1].key = items[2].key = 5;
    CHECK(groupKey(items, key, minor) && key == 9 && minor);
    // Solo voces: la principal, y las demás no suman.
    items.resize(3);
    items[0] = audio("Doble 1", 30, TrackRole::Doubles, 120, 0.8f), items[1] = audio("Doble 2", 30, TrackRole::Doubles, 120, 0.8f), items[2] = audio("Voz", 30, TrackRole::LeadVocal, 90, 0.6f);
    items[0].keyKnown = items[1].keyKnown = items[2].keyKnown = true;
    items[2].key = 7, items[2].minor = true;
    CHECK(groupKey(items, key, minor) && key == 7 && minor);
    CHECK_NEAR(groupTempo(items).bpm, 90, 1e-9);
    // Si el beat no tiene un ritmo claro, se pregunta a los demás.
    items.push_back(audio("Ambiente", 40, TrackRole::Instrumental, 77, 0.1f));
    CHECK_NEAR(groupTempo(items).bpm, 90, 1e-9);
}

TEST(importar_los_dobles_cambian_de_tono_con_su_voz) {
    Project p = song();
    p.key = "Am";
    std::vector<Ready> items = {audio("Voz", 4, TrackRole::LeadVocal), audio("Doble", 4, TrackRole::Doubles), audio("Guitarra", 4, TrackRole::Other)};
    items[0].keyKnown = items[1].keyKnown = items[2].keyKnown = true;
    items[0].key = 7, items[0].minor = true;   // Sol menor: +2
    items[1].key = 2, items[1].minor = true;   // el doble, mal medido: canta lo mismo que la voz
    items[2].key = 0;
    Plan plan;
    plan.matchKey = true;
    place(p, items, plan);
    CHECK_NEAR(edit::stretchSettings(p.tracks[0].clips[0]).semitones, 2, 1e-9);
    CHECK_NEAR(edit::stretchSettings(p.tracks[1].clips[0]).semitones, 2, 1e-9);
    CHECK(p.tracks[2].clips[0].stretch.empty());
}

TEST(importar_el_tempo_del_nombre_manda) {
    analysis::TempoResult m;
    m.ok = true;
    m.bpm = m.bpmRaw = 70.02;
    m.confidence = 0.4f;
    m.firstDownbeat = 0.25;
    // 140 en el nombre y 70 medido: es el mismo ritmo, y vale su primer compas.
    analysis::TempoResult r = withNamedTempo(m, 140);
    CHECK(r.ok && r.confidence == 1);
    CHECK_NEAR(r.bpm, 140, 1e-9);
    CHECK_NEAR(r.firstDownbeat, 0.25, 1e-9);
    // 95 en el nombre: lo medido no cuadra y no se usa nada de ello.
    r = withNamedTempo(m, 95);
    CHECK_NEAR(r.bpm, 95, 1e-9);
    CHECK_NEAR(r.firstDownbeat, 0, 1e-9);
    CHECK_NEAR(withNamedTempo(m, 0).bpm, 70.02, 1e-9);
    // Bucles sueltos: manda el tempo que mas se repite, contando el doble y la mitad como el mismo.
    const auto g = groupTempo({audio("a", 5, TrackRole::Drums, 90, 0.9f), audio("b", 6, TrackRole::Drums, 128, 0.6f), audio("c", 7, TrackRole::Drums, 64, 0.6f)});
    CHECK(std::fabs(g.bpm - 128) < 1e-9 || std::fabs(g.bpm - 64) < 1e-9);
}

TEST(importar_en_una_cancion_con_musica_mueve_lo_que_habia) {
    Project p = song(120);
    edit::addClip(p, edit::addTrack(p, "Voz", TrackRole::LeadVocal).id, *audio("Voz", 3, TrackRole::LeadVocal).media, int64_t(p.samplesPerBar() * 4));
    Plan plan;
    plan.tempo = Follow::SongToAudio;
    plan.bpm = 100;
    place(p, {audio("Beat", 20, TrackRole::Instrumental, 100)}, plan);
    CHECK_NEAR(p.bpm, 100, 1e-9);
    CHECK_NEAR(double(p.tracks[0].clips[0].start) / p.samplesPerBar(), 4, 0.001);  // la voz sigue en el compas 5
}

TEST(importar_sin_nada_que_poner_no_toca_la_cancion) {
    Project p = song(120);
    Plan plan;
    plan.tempo = Follow::SongToAudio;
    plan.bpm = 90;
    const Placed r = place(p, {}, plan);
    CHECK(r.clips.empty());
    CHECK(p.tracks.empty());
    CHECK_NEAR(p.bpm, 120, 1e-9);
}
