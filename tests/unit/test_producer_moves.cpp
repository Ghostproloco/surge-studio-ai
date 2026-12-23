// SURGE PRODUCER: los arreglos de mezcla que pide el asistente. Lo que cambia el sonido se comprueba oyéndolo: se dibuja la pista y se mide.
#include <algorithm>
#include <cmath>

#include "dsp/pitch/pitch.h"
#include "engine/rendering/render_graph.h"
#include "services/export/exporter.h"
#include "services/producer/mix_moves.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

namespace {

constexpr int kRate = 48000;

struct Song {
    Project p;
    MediaPool pool;
    std::string add(const char* name, TrackRole role, std::shared_ptr<AudioBuffer> audio, int64_t at = 0) {
        const auto m = mediaFrom(std::move(audio), std::string(name) + ".wav");
        pool.add(m);
        const std::string id = edit::addTrack(p, name, role).id;
        edit::addClip(p, id, *m, at);
        return id;
    }
    Track& track(const std::string& id) { return *p.findTrack(id); }
    // Lo fuerte que suena [from, to), en dB.
    double level(double from, double to) const {
        TrackSlots slots;
        const auto g = buildRenderGraph(p, pool, slots);
        const auto b = renderOffline(*g, 0, int64_t(to * kRate));
        double sum = 0;
        const int64_t a = int64_t(from * kRate);
        for (int64_t i = a; i < b->frames; ++i) sum += double(b->channels[0][size_t(i)]) * b->channels[0][size_t(i)];
        return 10 * std::log10(sum / double(b->frames - a) + 1e-20);
    }
};
int efx(const Track& t, FxType type) {
    return int(std::count_if(t.inserts.begin(), t.inserts.end(), [&](const Effect& e) { return e.type == type; }));
}

}  // namespace

TEST(producer_autotune_en_el_tono_de_la_cancion) {
    Project p;
    Effect e;
    e.type = FxType::Tune;
    e.params = fxDefaults(FxType::Tune);
    p.key = "Cm";
    CHECK(moves::tuneToSong(p, e));
    CHECK(e.params[fxp::TuneKey] == 0 && int(e.params[fxp::TuneScale]) == int(pitch::Scale::Minor));
    p.key = "F#";
    CHECK(moves::tuneToSong(p, e));
    CHECK(e.params[fxp::TuneKey] == 6 && int(e.params[fxp::TuneScale]) == int(pitch::Scale::Major));
    p.key.clear();   // no se sabe: al semitono más cercano, que no lleva la voz a notas que no son
    CHECK(!moves::tuneToSong(p, e));
    CHECK(int(e.params[fxp::TuneScale]) == int(pitch::Scale::Chromatic));
}

TEST(producer_arreglos_efectos) {
    Song s;
    const std::string voz = s.add("Voz", TrackRole::LeadVocal, sine(1, kRate, kRate, 440, 0.3f)), coro = s.add("Coros", TrackRole::Harmonies, sine(1, kRate, kRate, 660, 0.3f));
    const std::string bus = edit::addBus(s.p, "Reverb");
    edit::addEffect(s.p.findBus(bus)->inserts, FxType::Reverb);
    edit::setSend(s.p, voz, bus, -14, false);
    edit::addEffect(s.track(voz).inserts, FxType::Compressor);
    edit::addEffect(s.track(voz).inserts, FxType::Tune);
    CHECK(moves::fxOf(s.p, s.track(voz)) == (std::vector<std::string>{"compressor", "tune", "reverb"}));
    CHECK(moves::fxOf(s.p, s.track(coro)).empty());

    // Más y menos: la reverb llega por un envío; el autotune tiene dos mandos y un tope.
    CHECK(moves::nudgeFx(s.p, voz, "reverb", 1).ok && s.track(voz).sends[0].levelDb == -10);
    CHECK(moves::nudgeFx(s.p, voz, "reverb", -0.5).ok && s.track(voz).sends[0].levelDb == -12);
    CHECK(moves::nudgeFx(s.p, voz, "tune", -1).ok);
    CHECK(s.track(voz).inserts[1].params[fxp::TuneAmount] == 80 && s.track(voz).inserts[1].params[fxp::TuneSpeed] == 25);
    CHECK(moves::nudgeFx(s.p, voz, "tune", 3).ok);
    CHECK(!moves::nudgeFx(s.p, voz, "tune", 1).ok);   // ya no hay más
    CHECK(!moves::nudgeFx(s.p, coro, "delay", 1).ok);
    CHECK(moves::setFx(s.p, voz, "tune", "speed", 60).ok && s.track(voz).inserts[1].params[fxp::TuneSpeed] == 60);
    CHECK(moves::setFx(s.p, voz, "tune", "speed", 9999).ok && s.track(voz).inserts[1].params[fxp::TuneSpeed] == 400);
    CHECK(!moves::setFx(s.p, voz, "tune", "loquesea", 1).ok);

    // Los mismos en otra pista, con identificadores suyos.
    CHECK(moves::copyFx(s.p, voz, coro).ok);
    CHECK(moves::fxOf(s.p, s.track(coro)) == moves::fxOf(s.p, s.track(voz)));
    CHECK(s.track(coro).inserts[0].id != s.track(voz).inserts[0].id);

    CHECK(moves::bypassFx(s.p, voz, "todos", true).ok && !s.track(voz).inserts[0].enabled && !s.track(voz).inserts[1].enabled);
    CHECK(moves::bypassFx(s.p, voz, "tune", false).ok && !s.track(voz).inserts[0].enabled && s.track(voz).inserts[1].enabled);
    CHECK(!moves::bypassFx(s.p, voz, "reverb", true).ok);   // la reverb está en un bus que comparten

    CHECK(moves::removeFx(s.p, voz, "reverb").ok && s.track(voz).sends.empty() && s.track(voz).inserts.size() == 2);
    const moves::Result none = moves::removeFx(s.p, voz, "delay");
    CHECK(!none.ok && !none.text.empty() && s.track(voz).inserts.size() == 2);
    CHECK(moves::removeFx(s.p, voz, "todos").ok && s.track(voz).inserts.empty());
    CHECK(!moves::removeFx(s.p, "no-existe", "todos").ok);
}

TEST(producer_arreglos_color_se_oye) {
    // Una nota en la zona de cada cualidad: al pedir 4 dB más o menos, cambia eso (la pegada reparte, y en los bordes algo menos).
    for (const auto& [quality, hz] : std::vector<std::pair<const char*, double>>{{"brillo", 14000}, {"agudos", 12000}, {"presencia", 3000}, {"dureza", 3800}, {"medios", 1000}, {"caja", 650}, {"barro", 320}, {"cuerpo", 200}, {"graves", 50}, {"pegada", 40}}) {
        for (const double db : {4.0, -4.0}) {
            Song s;
            const std::string id = s.add("Voz", TrackRole::LeadVocal, sine(1, kRate, kRate, hz, 0.1f));
            const double before = s.level(0.3, 0.9);
            CHECK(moves::shape(s.p, id, quality, db).ok);
            const double by = s.level(0.3, 0.9) - before;
            if (std::fabs(by - db) > 0.9) std::printf("  %s %+.0f: %+.2f dB\n", quality, db, by);
            CHECK_NEAR(by, db, 0.9);
        }
    }
}

TEST(producer_arreglos_color_no_amontona) {
    Song s;
    const std::string id = s.add("Voz", TrackRole::LeadVocal, sine(1, kRate, kRate, 440, 0.3f));
    // Lo mismo otra vez usa la misma banda; lo contrario la deshace.
    CHECK(moves::shape(s.p, id, "brillo", 2).ok && moves::shape(s.p, id, "brillo", 2).ok);
    CHECK(s.track(id).inserts.size() == 1);
    CHECK_NEAR(s.track(id).inserts[0].params[fxp::EqHsG], 4, 1e-4);
    CHECK(moves::shape(s.p, id, "brillo", -4).ok);
    CHECK_NEAR(s.track(id).inserts[0].params[fxp::EqHsG], 0, 1e-4);
    // Tres bandas ocupadas en otro sitio: la cuarta va a un ecualizador nuevo, sin tocar las demás.
    for (const char* q : {"barro", "medios", "presencia"}) CHECK(moves::shape(s.p, id, q, -2).ok);
    CHECK(s.track(id).inserts.size() == 1);
    CHECK(moves::shape(s.p, id, "caja", -2).ok);
    CHECK(s.track(id).inserts.size() == 2);
    CHECK_NEAR(s.track(id).inserts[0].params[fxp::EqP1G], -2, 1e-4);
    // Hasta 12 dB. Después dice que no hay más, y no cambia nada.
    for (int i = 0; i < 6; ++i) moves::shape(s.p, id, "graves", 3);
    CHECK_NEAR(s.track(id).inserts[0].params[fxp::EqLsG], 12, 1e-4);
    CHECK(!moves::shape(s.p, id, "graves", 3).ok);
    CHECK(!moves::shape(s.p, id, "azul", 3).ok);
    // Un ecualizador apagado no se usa: lo apagó la persona.
    for (Effect& e : s.track(id).inserts) e.enabled = false;
    CHECK(moves::shape(s.p, id, "brillo", 2).ok && s.track(id).inserts.size() == 3);

    // Un teléfono y vuelta a lo normal.
    const size_t before = s.track(id).inserts.size();
    CHECK(moves::shape(s.p, id, "telefono", 0).ok && s.track(id).inserts.size() == before + 1);
    CHECK(moves::shape(s.p, id, "agua", 0).ok && s.track(id).inserts.size() == before + 1);
    CHECK(moves::shape(s.p, id, "normal", 0).ok && s.track(id).inserts.size() == before);
    CHECK(!moves::shape(s.p, id, "normal", 0).ok);

    // Con la pista llena se dice, y se queda como estaba.
    while (!edit::addEffect(s.track(id).inserts, FxType::Delay).empty()) {}
    CHECK(!moves::shape(s.p, id, "telefono", 0).ok && int(s.track(id).inserts.size()) == kMaxInserts);
}

TEST(producer_arreglos_color_de_la_mezcla_va_antes_del_mastering) {
    Song s;
    s.add("Beat", TrackRole::Instrumental, sine(2, kRate, kRate, 100, 0.3f));
    edit::addEffect(s.p.masterInserts, FxType::Eq);
    edit::addEffect(s.p.masterInserts, FxType::TpLimiter);
    s.p.mastering.active = true;
    for (const Effect& e : s.p.masterInserts) s.p.mastering.fxIds.push_back(e.id);
    CHECK(moves::shape(s.p, {}, "graves", -3).ok);
    CHECK(s.p.masterInserts.size() == 3);
    CHECK(s.p.masterInserts[0].params[fxp::EqLsG] == -3 && s.p.masterInserts[1].id == s.p.mastering.fxIds[0]);
    CHECK(moves::shape(s.p, {}, "graves", -3).ok && s.p.masterInserts.size() == 3);   // la segunda vez, la misma
}

TEST(producer_arreglos_apartar_el_bajo_del_bombo) {
    Song s;
    auto kick = std::make_shared<AudioBuffer>();   // un golpe a cada segundo
    kick->allocate(1, 2 * kRate, kRate);
    for (int64_t i = 0; i < kick->frames; ++i)
        if (const int64_t k = i % kRate; k < 9600) kick->channels[0][size_t(i)] = 0.9f * float(std::exp(-double(k) / 3000) * std::sin(double(k) * 0.03));
    const std::string bajo = s.add("808", TrackRole::Bass, sine(1, 2 * kRate, kRate, 80, 0.4f)), bombo = s.add("Bombo", TrackRole::Drums, kick);
    CHECK(moves::duck(s.p, bajo, bombo).ok);
    CHECK(efx(s.track(bajo), FxType::Compressor) == 1 && s.track(bajo).inserts[0].sidechain == bombo);
    s.track(bombo).volumeDb = 0;
    // Con el bombo fuera del altavoz (no se quita: tiene que seguir llegando al compresor), el bajo baja justo cuando pega.
    const std::string nowhere = edit::addBus(s.p, "Nada");
    s.p.findBus(nowhere)->mute = true;
    edit::setTrackOutput(s.p, bombo, nowhere);
    CHECK(s.level(1.02, 1.08) < s.level(0.7, 0.95) - 4);
    CHECK(!moves::duck(s.p, bajo, bombo).ok);    // ya está
    CHECK(!moves::duck(s.p, bombo, bajo).ok);    // al revés daría vueltas
    CHECK(s.track(bombo).inserts.empty());
    CHECK(!moves::duck(s.p, bajo, bajo).ok);
}

TEST(producer_arreglos_volumen_por_partes) {
    Song s;
    const std::string a = s.add("Beat", TrackRole::Instrumental, sine(2, 8 * kRate, kRate, 300, 0.2f)), b = s.add("Voz", TrackRole::LeadVocal, sine(1, 2 * kRate, kRate, 500, 0.2f), 6 * kRate);
    const double before = s.level(1.0, 1.9);
    CHECK(moves::gain(s.p, a, {{2 * kRate, 4 * kRate}}, -3).ok);
    CHECK_NEAR(s.level(1.0, 1.9), before, 0.05);
    CHECK_NEAR(automationDbAt(s.track(a).volumeAuto, 3 * kRate), -3, 1e-4);
    CHECK_NEAR(automationDbAt(s.track(a).volumeAuto, 4 * kRate), 0, 1e-4);   // el siguiente compás empieza ya entero
    CHECK(moves::gain(s.p, a, {{2 * kRate, 4 * kRate}}, -3).ok);              // se suma a lo que hubiera
    CHECK_NEAR(automationDbAt(s.track(a).volumeAuto, 3 * kRate), -6, 1e-4);
    CHECK_NEAR(automationDbAt(s.track(a).volumeAuto, 2 * kRate - 2400), 0, 1e-4);
    // En todas: solo las que suenan en ese trozo.
    CHECK(moves::gain(s.p, {}, {{5 * kRate, 55 * kRate / 10}}, 2).ok);
    CHECK(s.track(b).volumeAuto.empty());
    CHECK(!moves::gain(s.p, b, {{0, kRate}}, 2).ok && s.track(b).volumeAuto.empty());
    CHECK(moves::gain(s.p, a, {{7 * kRate, 8 * kRate}}, -60).ok && automationDbAt(s.track(a).volumeAuto, 75 * kRate / 10) <= kAutoMinDb);
    CHECK(std::is_sorted(s.track(a).volumeAuto.begin(), s.track(a).volumeAuto.end(), [](const AutoPoint& x, const AutoPoint& y) { return x.pos < y.pos; }));

    Song r;
    const std::string id = r.add("Beat", TrackRole::Instrumental, sine(2, 8 * kRate, kRate, 300, 0.2f));
    CHECK(moves::ramp(r.p, {}, {2 * kRate, 6 * kRate}, -12, 0).ok);
    CHECK_NEAR(automationDbAt(r.track(id).volumeAuto, 4 * kRate), -6, 0.1);
    CHECK_NEAR(automationDbAt(r.track(id).volumeAuto, kRate), 0, 1e-4);
}

TEST(producer_arreglos_principio_y_final) {
    Song s;
    s.add("Beat", TrackRole::Instrumental, sine(2, 10 * kRate, kRate, 300, 0.2f));
    const double full = s.level(4, 5);
    CHECK(moves::fadeOut(s.p, 4).ok && moves::fadeIn(s.p, 2).ok);
    CHECK_NEAR(s.level(4, 5), full, 0.05);
    CHECK(s.level(0, 0.2) < full - 20 && s.level(9.8, 10) < full - 20);
    CHECK(s.level(7.9, 8.1) < full - 4 && s.level(7.9, 8.1) > full - 9);   // a la mitad ya se nota, sin cortarse
    Project empty;
    CHECK(!moves::fadeOut(empty, 4).ok && !moves::fadeIn(empty, 4).ok);

    // Silencio en los bordes de un audio: 3,3 s delante y 2 s detrás.
    const auto quiet = [] {
        auto b = sine(1, 12 * kRate, kRate, 300, 0.3f);
        for (int64_t i = 0; i < b->frames; ++i)
            if (i < int64_t(3.3 * kRate) || i >= 10 * kRate) b->channels[0][size_t(i)] = 0;
        return b;
    };
    Song q;
    q.add("Voz", TrackRole::LeadVocal, quiet());
    const moves::Span span = moves::audible(q.p, q.pool);
    CHECK_NEAR(double(span.from) / kRate, 3.3, 0.06);
    CHECK_NEAR(double(span.to) / kRate, 10, 0.12);
    CHECK(moves::trimEnd(q.p, q.pool).ok);
    CHECK_NEAR(double(q.p.contentEnd()) / kRate, 10, 0.12);
    CHECK(!moves::trimEnd(q.p, q.pool).ok);
    CHECK(moves::trimStart(q.p, q.pool).ok);
    CHECK_NEAR(double(moves::audible(q.p, q.pool).from) / kRate, 0, 0.05);
    CHECK(!moves::trimStart(q.p, q.pool).ok);

    // Con notas en la cuadrícula se quitan compases enteros: la canción sigue a compás (a 120, uno dura 2 s).
    Song g;
    g.add("Voz", TrackRole::LeadVocal, quiet());
    const std::string piano = edit::addInstrumentTrack(g.p, "Piano", InstrumentType::Synth).id;
    const std::string clip = edit::addMidiClip(g.p, piano, 4 * kRate, 4 * kRate);
    g.p.findClip(clip)->notes.push_back({0, kRate, 60, 100});
    CHECK(moves::trimStart(g.p, g.pool).ok);
    CHECK(g.p.findClip(clip)->start == 2 * kRate);

    // Y con el beat, en audio, puesto justo en el compás 3, aunque la voz entre un poco antes: el beat no se sale de su compás.
    Song h;
    h.add("Voz", TrackRole::LeadVocal, quiet());
    const std::string beat = h.add("Beat", TrackRole::Instrumental, sine(1, 6 * kRate, kRate, 220, 0.3f));
    h.p.findTrack(beat)->clips[0].start = 4 * kRate;
    CHECK(moves::headRoom(h.p, int64_t(3.3 * kRate)) == 2 * kRate);
    CHECK(moves::trimStart(h.p, h.pool).ok && h.p.findTrack(beat)->clips[0].start == 2 * kRate);
    // Menos de un compás no se quita, y dice por qué.
    CHECK(moves::headRoom(h.p, int64_t(1.3 * kRate)) == 0);
    const moves::Result no = moves::trimStart(h.p, h.pool);
    CHECK(!no.ok && no.text.find("compás") != std::string::npos);
}

// "El beat se acaba antes que la voz": se repite a compás y acaba donde las demás.
TEST(producer_arreglos_repetir_hasta_el_final) {
    Song s;
    s.p.bpm = 120;   // un compás, dos segundos
    const std::string beat = s.add("Beat", TrackRole::Instrumental, sine(1, kRate * 2, kRate, 220, 0.3f));
    CHECK(!moves::fill(s.p, beat).ok);   // no hay nada más largo
    s.add("Voz", TrackRole::LeadVocal, sine(1, kRate * 7, kRate, 440, 0.0f));
    CHECK(moves::fill(s.p, beat).ok);
    const std::vector<Clip>& c = s.track(beat).clips;
    CHECK(c.size() == 4);
    for (size_t i = 0; i < c.size(); ++i) CHECK(c[i].start == int64_t(i) * 2 * kRate);
    CHECK(!c.empty() && c.back().end() == 7 * kRate);
    CHECK_NEAR(s.level(6.1, 6.9), s.level(0.1, 1.9), 0.2);
    CHECK(!moves::fill(s.p, beat).ok);   // ya llega
}

// «Cambia la guitarra por un piano»: la pista pasa a llamarse piano, y así se la encuentra después. El nombre que ha escrito la persona no se toca.
TEST(producer_arreglos_el_nombre_va_con_el_instrumento) {
    Project p;
    const auto named = [&](const std::string& name, const std::string& words) {
        const std::string id = edit::addInstrumentTrack(p, name, InstrumentType::Plucked).id;
        const moves::Result r = moves::setInstrument(p, id, words);
        CHECK(r.ok);
        return p.findTrack(id)->name;
    };
    const std::string piano = findInstrumentPreset("piano_cola")->name, flute = findInstrumentPreset("flauta")->name, guitar = findInstrumentPreset("guitarra_nailon")->name;
    CHECK(named("Arpegio · " + guitar, "piano").rfind("Arpegio · Piano", 0) == 0);
    CHECK(named("Melodía · " + std::string(findInstrumentPreset("campana_cristal")->name), "flauta") == "Melodía · " + flute);
    CHECK(named(guitar, "piano de cola") == piano);
    CHECK(named("SURGE Synth 3", "flauta") == flute);
    CHECK(named("Melodía", "flauta") == "Melodía · " + flute);
    CHECK(named("La guitarra de mi primo", "piano") == "La guitarra de mi primo");
    // Una batería que pasa a ser otra cosa lo dice; con otro kit, sigue siendo el bombo.
    CHECK(named("Caja y palmas", "piano de cola") == "Caja y palmas · " + piano);
    CHECK(moves::nameWithSound("Bombo", instrumentPresets(InstrumentType::Kit)[0].name) == "Bombo" && moves::nameWithSound("Bombo", instrumentInfo(InstrumentType::Kit).name) == "Bombo");
    CHECK(moves::nameWithSound("Bombo · " + piano, instrumentPresets(InstrumentType::Kit)[0].name).rfind("Bombo · ", 0) == 0);
    CHECK(named("Intro · toma buena", "piano") == "Intro · toma buena");
    // Suena lo que dice, y lo que no se puede se explica.
    const std::string id = p.tracks[1].id;
    CHECK(p.findTrack(id)->instrument.type == findInstrumentPreset("flauta")->type && p.findTrack(id)->instrument.params == findInstrumentPreset("flauta")->params);
    const std::string voice = edit::addTrack(p, "Voz", TrackRole::LeadVocal).id;
    CHECK(!moves::setInstrument(p, voice, "piano").ok && !moves::setInstrument(p, id, "zanfona").ok && !moves::setInstrument(p, "no está", "piano").ok);
}

// «Acorta la base a lo que dura la voz», cuando la base es un audio: acaba en el compás siguiente, apagándose. La voz no se toca.
TEST(producer_arreglos_la_base_acaba_con_la_voz) {
    Song s;
    s.p.bpm = 120;   // compases de dos segundos
    const std::string voice = s.add("Voz", TrackRole::LeadVocal, sine(1, 21 * kRate, kRate, 300, 0.2f), 2 * kRate);
    const std::string beat = s.add("Beat", TrackRole::Instrumental, sine(2, 80 * kRate, kRate, 110, 0.2f)), late = s.add("Barrido", TrackRole::Other, sine(1, 4 * kRate, kRate, 900, 0.2f), 60 * kRate);
    const Clip sung = s.track(voice).clips[0];
    const moves::Result r = moves::endWith(s.p, {voice}, sung.end());
    CHECK(r.ok && r.text.find("0:26") != std::string::npos);
    CHECK(s.track(voice).clips[0].end() == sung.end() && s.track(beat).clips[0].end() == 26 * kRate && s.track(beat).clips[0].fadeOut == 2 * kRate && s.track(late).clips.empty());
    CHECK(!moves::endWith(s.p, {voice}, sung.end()).ok);   // ya está
    CHECK(!moves::endWith(s.p, {voice}, 60 * kRate).ok);   // no se inventa música que falta
    Song lone;
    CHECK(!moves::endWith(lone.p, {}, kRate).ok);
}

// «Sin batería en los versos» y luego «con batería otra vez»: suena como el resto, aunque entre medias se le subieran 2 dB en silencio.
TEST(producer_lo_callado_en_una_parte_vuelve) {
    Project p;
    p.sampleRate = 48000;
    const std::string id = edit::addTrack(p, "Batería", TrackRole::Drums).id;
    Clip c;
    c.id = "c", c.mediaId = "m", c.length = 48000 * 60;
    p.findTrack(id)->clips.push_back(c);
    const int64_t s = 48000;
    const std::vector<moves::Span> verse{{10 * s, 20 * s}, {30 * s, 40 * s}};
    const auto at = [&](int64_t t) { return automationDbAt(p.findTrack(id)->volumeAuto, t); };
    CHECK(!moves::restore(p, id, verse).ok);   // no estaba callada
    CHECK(moves::gain(p, id, verse, -60).ok && moves::gain(p, id, {verse[0]}, 2).ok);
    CHECK(at(15 * s) < -50 && at(35 * s) < -50 && at(25 * s) > -0.1f);
    CHECK(moves::restore(p, id, verse).ok);
    for (const int64_t t : {5, 11, 15, 19, 25, 31, 35, 39, 45}) CHECK(std::fabs(at(t * s)) < 0.1f);
    // Un trozo flojo, pero no callado, se queda como está.
    CHECK(moves::gain(p, id, {verse[0]}, -12).ok && !moves::restore(p, id, verse).ok && std::fabs(at(15 * s) + 12) < 0.1f);
}
