// La IA inventa la instrumental a partir de la de SURGE: cómo se le pide, y cómo se escucha y se cuadra lo que devuelve,
// que no tiene una base con la que compararlo. Con audios hechos aquí; la red tiene sus pruebas en ai/worker/tests/test_music.py.
#include <array>
#include <cmath>
#include <numbers>
#include <string>
#include <vector>

#include "engine/rendering/render_graph.h"
#include "services/export/exporter.h"
#include "services/beat/beat.h"
#include "services/beat/beat_internal.h"
#include "services/music_ai/music_engine.h"
#include "services/music_ai/music_free.h"
#include "services/music_ai/music_judge.h"
#include "services/music_ai/music_prompt.h"
#include "services/projects/project_io.h"
#include "services/settings/settings.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;
using json = nlohmann::json;
using beat::BeatPlan;
using beat::Part;

namespace {

BeatPlan planFor(const std::string& phrase, uint32_t seed = 3) { return beat::compose(beat::parseRequest(phrase, nullptr, seed).request); }
bool has(const std::string& text, const std::string& what) { return text.find(what) != std::string::npos; }

std::shared_ptr<AudioBuffer> play(const BeatPlan& p, double seconds) {
    const Project project = beat::sketch(p, 48000);
    TrackSlots slots;
    MediaPool pool;
    return renderOffline(*buildRenderGraph(project, pool, slots), 0, int64_t(seconds * 48000));
}

// Una batería: bombo en cada tiempo y un golpe agudo en cada corchea, más fuerte en el uno. 'late': segundos hasta el primer uno.
AudioBuffer drums(double bpm, double seconds, double late = 0, double wobble = 0) {
    AudioBuffer b;
    b.allocate(2, int64_t(seconds * 48000), 48000);
    uint32_t r = 7;
    const double beat = 60 / bpm;
    for (int k = 0;; ++k) {
        const double at = late + k * beat / 2 + wobble * std::sin(2 * std::numbers::pi * k * beat / 2 / 14);
        const int64_t from = std::llround(at * 48000);
        if (from >= b.frames) break;
        for (int64_t i = std::max<int64_t>(0, from); i < std::min(b.frames, from + 9600); ++i) {
            const double t = double(i - from) / 48000;
            r = r * 1664525u + 1013904223u;
            const double noise = double(int32_t(r)) / 2147483648.0;
            double v = 0.25 * std::exp(-t * 90) * noise;
            if (k % 2 == 0) v += (k % 8 == 0 ? 0.6 : 0.35) * std::exp(-t * 22) * std::sin(2 * std::numbers::pi * (50 * t + 1.6 * (1 - std::exp(-t * 40))));
            for (auto& ch : b.channels) ch[size_t(i)] += float(v);
        }
    }
    return b;
}

// Un colchón que sostiene el acorde de cada compás, y nada más.
beat::PartPlan held(const BeatPlan& p) {
    beat::PartPlan pad;
    pad.part = Part::Pad;
    if (const InstrumentPreset* const warm = findInstrumentPreset("pad_calido")) pad.type = warm->type, pad.params = warm->params, pad.preset = warm->key;
    pad.targetLufs = -20;
    for (const beat::SectionPlan& sec : p.sections) {
        std::vector<beat::Note> notes;
        const int end = sec.bars * p.barTicks();
        for (int at = 0, i = 0; at < end; at += p.chordTicks[size_t(i)], i = (i + 1) % int(p.chords.size()))
            for (const int pc : compose::chordPitchClasses(p.chords[size_t(i)])) notes.push_back({at, std::min(p.chordTicks[size_t(i)], end - at), 60 + pc % 12, 80});
        pad.notes.push_back(std::move(notes));
    }
    return pad;
}

}  // namespace

// De lo que no lleva notas no se habla de tono ni de acordes, y de lo que no lleva melodía no se echa en falta.
TEST(ia_inventa_sabe_que_se_ha_pedido) {
    for (const char* const phrase : {"solo batería", "solo congas"}) CHECK(!beat::hasNotes(planFor(phrase)) && !beat::hasTune(planFor(phrase)));
    for (const char* const phrase : {"trap sin melodía", "solo bajo", "solo un 808 y batería"}) CHECK(beat::hasNotes(planFor(phrase)) && !beat::hasTune(planFor(phrase)));
    for (const char* const phrase : {"dembow", "trap oscuro", "balada", "corrido tumbado", "solo a piano"}) CHECK(beat::hasNotes(planFor(phrase)) && beat::hasTune(planFor(phrase)));
}

TEST(ia_inventa_lo_que_se_le_pide) {
    const fs::path dir = tempDir("ia_inventa");
    const voice::Paths paths = musicai::makePaths(dir / "MusicEngine", dir / "app");
    CHECK(int(musicai::freedoms().size()) == musicai::kInvented + 1);
    for (const char* const phrase : {"trap oscuro a 140 en fa menor con campanas", "reggaetón romántico con guitarra", "drill agresivo", "boom bap con piano", "balada solo a piano", "corrido tumbado", "house", "afrobeat alegre",
                                     "lofi tranquilo", "r&b lento", "perreo", "dembow", "pop alegre"}) {
        const BeatPlan p = planFor(phrase);
        musicai::Order o = musicai::ownOrder(p), with = musicai::looseOrder(p, "/x/base.wav");
        o.seeds = with.seeds = {1};
        // La compone ella, y no se le da nada de SURGE; o hace su versión de la de SURGE. Lo que se pide es lo mismo.
        const json j = musicai::makeRequest(paths, o, dir / "sale", "salida"), k = musicai::makeRequest(paths, with, dir / "sale", "salida");
        CHECK(j["write"] == true && !j.contains("base"));
        CHECK(!k.contains("write") && k["base"]["path"] == "/x/base.wav" && k["base"]["follow"] == true && k["base"]["lead"] == 4);
        CHECK_NEAR(k["base"]["strength"].get<double>(), 0.9, 1e-9);
        CHECK(k["fix"] == true && k["caption"] == j["caption"] && k["tags"] == j["tags"]);
        CHECK(j["fix"] == true);
        CHECK(j["bpm"] == p.bpm && !j["key"].get<std::string>().empty());
        // Un párrafo, y no una lista: con él se entrenó. Sin el tempo ni el tono, que van en su sitio, y sin palabras que llamen a una voz.
        std::string c = j["caption"];
        CHECK(c.size() > 120 && c.size() < 900 && has(c, ". ") && c.back() == '.');
        for (char& ch : c) ch = char(std::tolower((unsigned char)ch));
        CHECK(!has(c, "bpm") && !has(c, " minor") && !has(c, " major") && !has(c, "vocal pad") && !has(c, "choir"));
        CHECK(has(c, "instrumental"));
        CHECK(!j["tags"].get<std::string>().empty() && has(j["tags"], "nstrumental"));
    }
    // Lo que no se ha pedido no se nombra, y lo que se ha quitado se dice.
    const auto told = [&](const char* phrase) { return musicai::ownOrder(planFor(phrase)).caption; };
    const std::string none = told("trap sin melodía"), drums = told("solo batería"), bass = told("solo bajo"), full = told("trap oscuro"), palms = told("solo guitarra y palmas"), congas = told("solo congas"),
                      quiet = told("trap sin batería ni bajo"), piano = told("un bucle solo a piano");
    CHECK(has(palms, "hand claps") && !has(palms, "drums that build") && has(palms, "Nothing else plays") && !has(palms, "beat") && !has(palms, "Extra detail"));
    CHECK(has(congas, "congas") && !has(congas, "drums that build") && !has(congas, "melody opens"));
    CHECK(has(quiet, "no drums") && !has(quiet, "low end") && !has(piano, "beat"));
    CHECK(has(told("drill"), "UK drill") && !has(told("drill"), "An UK"));
    CHECK(has(none, "no melody") && !has(none, "The melody opens") && !has(none, "catchy"));
    CHECK(has(drums, "Nothing else plays: only drums") && !has(drums, "The melody opens") && !has(drums, "bass line"));
    CHECK(!has(bass, "only ,") && has(bass, "Nothing plays but the bass"));
    CHECK(has(full, "catchy") && !has(full, " no melody"));   // "piano melody" no cuenta
    // La base de siempre no cambia: toda la partitura, sin parar a medias.
    musicai::Order o = musicai::orderFor(planFor("trap"));
    o.base = "/x/base.wav", o.follow = true, o.seeds = {1};
    const json was = musicai::makeRequest(paths, o, dir / "sale", "salida");
    CHECK(!was["base"].contains("lead") && !was.contains("fix"));
}

TEST(ia_inventa_se_le_oye_el_tempo_y_se_cuadra) {
    for (const double bpm : {92.0, 140.0}) {
        const double real = bpm * 1.011, late = 0.012;
        const AudioBuffer x = drums(real, 34, late);
        const musicai::Pulse p = musicai::pulse(x, bpm, 4, musicai::One::Base);
        CHECK(p.ok && std::abs(p.bpm / real - 1) < 0.0005 && p.driftMs < 6 && p.onGrid > 0.8);
        CHECK_NEAR(p.one, late, 0.008);
        const int bars = int(30 / (240 / bpm));
        const auto y = musicai::square(x, p, bpm, 4, bars, 0.5);
        CHECK(y != nullptr);
        if (!y) continue;
        CHECK_NEAR(double(y->frames) / 48000, bars * 240 / bpm + 0.5, 0.02);
        const musicai::Pulse q = musicai::pulse(*y, bpm, 4, musicai::One::Base);
        CHECK(q.ok && std::abs(q.bpm / bpm - 1) < 0.0005 && std::abs(q.one) < 0.008);
    }
    // La que compone ella puede entrar un poco tarde: el uno es el pulso, no la semicorchea que caiga más cerca.
    for (const double late : {0.0, 0.03, 0.09, 0.13}) CHECK_NEAR(musicai::pulse(drums(92, 30, late), 92, 4, musicai::One::Start).one, late, 0.008);
    // Un tempo que va y viene se nota: 45 ms arriba y abajo no se cuadran estirando.
    CHECK(musicai::pulse(drums(100, 34, 0, 0.045), 100, 4, musicai::One::Base).driftMs > 25);
}

// Lo que compone ella no siempre empieza en el pulso más cercano al principio: un trap entró casi un pulso después. Aquí, con mezclas de SURGE, que se sabe
// dónde empiezan, quitándoles un trozo a propósito para que el uno caiga a esos pulsos del principio.
TEST(ia_inventa_se_le_oye_donde_empieza) {
    for (const auto& [phrase, beats] : {std::pair{"trap oscuro a 140 en fa menor con campanas", 4}, std::pair{"reggaetón romántico a 92 con guitarra", 4}, std::pair{"house a 124", 4}, std::pair{"corrido tumbado", 3}}) {
        const BeatPlan p = planFor(phrase);
        const auto mix = play(p, 40);
        CHECK(mix != nullptr);
        if (!mix) continue;
        const double beat = 60.0 / p.bpm;
        for (const double one : {0.67, -0.5}) {
            const auto cut = std::ptrdiff_t((one > 0 ? beats - one : -one) * beat * 48000);
            AudioBuffer x = *mix;
            for (auto& ch : x.channels) ch.erase(ch.begin(), ch.begin() + cut);
            x.frames -= cut;
            CHECK_NEAR(musicai::pulse(x, p.bpm, beats, musicai::One::Start).one, one * beat, 0.02);
        }
    }
}

// De un bucle que compone ella se coge la vuelta de en medio, y al volver a empezar no hay salto.
TEST(ia_inventa_un_bucle_que_enlaza) {
    AudioBuffer x;
    x.allocate(2, 48000 * 6, 48000);
    for (auto& ch : x.channels)
        for (size_t i = 0; i < ch.size(); ++i) ch[i] = float(double(i) / 48000 / 10);   // cada momento, un número distinto
    musicai::loopMiddle(x, 96000);
    CHECK(x.frames == 96000 && x.channels[0].size() == 96000);
    CHECK_NEAR(x.channels[0][0], 0.2, 1e-4);
    CHECK_NEAR(x.channels[0][50000], 0.2 + 50000.0 / 480000, 1e-4);
    CHECK_NEAR(x.channels[1][95999], 0.2, 1e-3);   // y el final, lo que sonaba justo antes de empezar
    AudioBuffer little;
    little.allocate(1, 100, 48000);
    musicai::loopMiddle(little, 96000);   // la red ha devuelto de menos: calla, no revienta
    CHECK(little.frames == 96000);
}

TEST(ia_inventa_se_juzga_sin_base) {
    const BeatPlan p = planFor("trap oscuro a 140 en fa menor");
    const auto good = play(p, 30);
    CHECK(good != nullptr);
    if (!good) return;
    const bool minor = compose::isMinorScale(p.scale);
    const musicai::FreeVerdict v = musicai::judgeFree(*good, p.bpm, p.key, minor, 4, musicai::One::Base);
    // Se oye en su tono o en la relativa, que son las mismas notas.
    CHECK(v.pulse.ok && v.usable && v.shift == 0 && v.asAsked && (v.heard == p.key || (v.heard == (p.key + (minor ? 3 : 9)) % 12 && v.heardMinor != minor)) && v.chords.size() >= 14);
    // Pedida en el tono de enfrente, no vale y dice en cuál está; la relativa es el mismo sitio con otro nombre.
    const musicai::FreeVerdict far = musicai::judgeFree(*good, p.bpm, (p.key + 6) % 12, minor, 4, musicai::One::Base);
    CHECK(!far.asAsked && !far.usable && far.heard == v.heard && far.score < v.score - 15);
    CHECK(musicai::judgeFree(*good, p.bpm, (p.key + (minor ? 3 : 9)) % 12, !minor, 4, musicai::One::Base).usable);
    // Callada cuatro segundos en medio.
    AudioBuffer hole = *good;
    for (auto& ch : hole.channels) std::fill(ch.begin() + 48000 * 13, ch.begin() + 48000 * 17, 0.0f);
    const musicai::FreeVerdict h = musicai::judgeFree(hole, p.bpm, p.key, minor, 4, musicai::One::Base);
    CHECK(!h.usable && h.silence > 3.5 && !h.notes.empty() && h.score < v.score);
    // Ruido, sin tempo.
    AudioBuffer noise;
    noise.allocate(2, 48000 * 30, 48000);
    uint32_t r = 5;
    for (auto& ch : noise.channels)
        for (float& s : ch) r = r * 1664525u + 1013904223u, s = float(int32_t(r)) / 2147483648.0f * 0.2f;
    CHECK(!musicai::judgeFree(noise, p.bpm, p.key, minor, 4, musicai::One::Base).usable);
    // Un audio de nada no rompe nada.
    AudioBuffer little;
    little.allocate(2, 100, 48000);
    CHECK(!musicai::judgeFree(little, p.bpm, p.key, minor).usable && !musicai::judgeFree(AudioBuffer(), 120, -1, false).usable);
}

// Una pieza que se queda en la batería, el bajo y los acordes va igual de clavada, y antes salía con 95 puntos. La melodía se mira aparte.
TEST(ia_inventa_con_melodia_o_no_vale) {
    // Lo que mide: un acorde quieto con batería no se mueve, y el mismo acorde nota a nota, sí.
    const auto tones = [](bool broken) {
        AudioBuffer b = drums(120, 16);
        for (int k = 0; k * 12000 < b.frames; ++k)
            for (int n = 0; n < 4; ++n) {
                if (broken && k % 4 != n) continue;
                const double hz = 440 * std::pow(2.0, (std::array{57, 60, 64, 67}[size_t(n)] + 12 - 69) / 12.0);
                for (int64_t i = 0; i < 12000 && k * 12000 + i < b.frames; ++i) {
                    const double t = double(broken ? i : k * 12000 + i) / 48000;
                    for (auto& ch : b.channels) ch[size_t(k * 12000 + i)] += float(0.12 * (std::sin(2 * std::numbers::pi * hz * t) + 0.4 * std::sin(4 * std::numbers::pi * hz * t)) * (broken ? std::exp(-3 * t) : 1));
                }
            }
        return b;
    };
    const double still = musicai::movement(tones(false), 120), moving = musicai::movement(tones(true), 120);
    CHECK(still < 0.01 && moving > 0.1);
    CHECK(musicai::movement(AudioBuffer(), 120) == 0 && musicai::movement(drums(120, 0.5), 120) == 0);
    for (const char* const phrase : {"trap oscuro a 140 en fa menor", "boom bap con piano"}) {
        const BeatPlan p = planFor(phrase);
        CHECK(beat::hasTune(p));
        BeatPlan bare = p;   // la misma, sin nada que se mueva por encima de los acordes
        std::erase_if(bare.parts, [](const beat::PartPlan& x) { return x.part == Part::Lead || x.part == Part::Counter || x.part == Part::Arp || x.part == Part::Chords || x.part == Part::Pad; });
        bare.parts.push_back(held(p));
        const auto mix = play(p, 24), poor = play(bare, 24);
        CHECK(mix && poor);
        if (!mix || !poor) continue;
        const bool minor = compose::isMinorScale(p.scale);
        const musicai::Asked asked{musicai::chordsOf(p), mix.get(), true, {}};
        const musicai::FreeVerdict v = musicai::judgeFree(*mix, p.bpm, p.key, minor, 4, musicai::One::Base, asked), w = musicai::judgeFree(*poor, p.bpm, p.key, minor, 4, musicai::One::Base, asked);
        CHECK(v.usable && !v.flat && v.moves > 0.99);
        CHECK_NEAR(v.tune, 1, 0.02);   // contra ella misma
        CHECK(w.flat && !w.usable && w.tune < 0.4 && w.score < v.score - 12 && std::find(w.notes.begin(), w.notes.end(), "Casi sin melodía") != w.notes.end());
        // Si no se ha pedido melodía, no se echa en falta.
        CHECK(!musicai::judgeFree(*poor, p.bpm, p.key, minor, 4, musicai::One::Base, {asked.chords, mix.get(), false, {}}).flat);
    }
    CHECK(!beat::hasTune(planFor("trap sin melodía")) && !beat::hasTune(planFor("solo batería")));
}

// El detector de tono también se confunde con lo que toca SURGE, que está en su tono seguro: un corrido en menor armónica le suena mayor, y un dembow de dos acordes, al
// otro. Con los acordes que se le dieron se sabe que no es «otro tono»; y si de verdad es otro, se sigue diciendo.
TEST(ia_inventa_no_confunde_su_tono_con_otro) {
    using V = std::vector<std::vector<std::string>>;
    int fooled = 0;
    for (const char* const phrase : {"drill en fa menor", "dembow en sol sostenido menor", "boom bap en sol menor"}) {
        const BeatPlan p = planFor(phrase);
        const auto mix = play(p, 26);
        CHECK(mix != nullptr);
        if (!mix) continue;
        const bool minor = compose::isMinorScale(p.scale);
        const musicai::Asked asked{musicai::chordsOf(p), nullptr, false, {}};
        CHECK(int(asked.chords.size()) == p.bars());
        const musicai::FreeVerdict plain = musicai::judgeFree(*mix, p.bpm, p.key, minor, 4, musicai::One::Base), v = musicai::judgeFree(*mix, p.bpm, p.key, minor, 4, musicai::One::Base, asked);
        fooled += !plain.asAsked;
        CHECK(plain.follows < 0 && v.follows >= 0.5 && v.asAsked && v.usable);
        // La misma, pedida cuatro semitonos más arriba: ni va por esos acordes ni está en ese tono.
        musicai::Asked far = asked;
        for (auto& bar : far.chords)
            for (std::string& c : bar) {
                constexpr const char* names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
                const bool m = c.back() == 'm';
                const std::string root = m ? c.substr(0, c.size() - 1) : c;
                for (int k = 0; k < 12; ++k)
                    if (root == names[k]) {
                        c = std::string(names[(k + 4) % 12]) + (m ? "m" : "");
                        break;
                    }
            }
        const musicai::FreeVerdict other = musicai::judgeFree(*mix, p.bpm, (p.key + 4) % 12, minor, 4, musicai::One::Base, far);
        CHECK(other.follows < 0.4 && other.score < v.score);
    }
    CHECK(fooled > 0);   // si el detector dejara de confundirse, esto sobraría
    // Con la mezcla de SURGE al lado: si el detector oye lo mismo en las dos, están en el mismo tono.
    const BeatPlan p = planFor("corrido tumbado en re menor");
    if (const auto mix = play(p, 26)) CHECK(musicai::judgeFree(*mix, p.bpm, p.key, true, 4, musicai::One::Base, {V(), mix.get(), false, {}}).asAsked);
    // De un acorde con séptima vale lo que se oye de él.
    BeatPlan q = p;
    q.chords = {{5, compose::Quality::Min7}, {1, compose::Quality::Maj7}}, q.chordTicks = {q.barTicks() / 2, q.barTicks() / 2};
    q.sections.resize(1), q.sections[0].firstBar = 0, q.sections[0].bars = 2;
    CHECK(musicai::chordsOf(q) == (V{{"Fm", "G#", "C#"}, {"Fm", "G#", "C#"}}));
    q.chordTicks = {q.barTicks() * 2, q.barTicks()}, q.sections[0].bars = 4;
    CHECK(musicai::chordsOf(q) == (V{{"Fm", "G#"}, {"Fm", "G#"}, {"C#", "Fm"}, {"Fm", "G#"}}));
}

TEST(ia_inventa_los_acordes_que_suenan) {
    using V = std::vector<std::string>;
    // Cuatro compases que se repiten, con uno mal oído.
    musicai::Harmony h = musicai::harmonyOf({"Fm", "Db", "Ab", "Eb", "Fm", "Db", "Ab", "Eb", "Fm", "Db", "C", "Eb"}, {4, 8});
    CHECK(h.loop == (V{"Fm", "Db", "Ab", "Eb"}) && h.agree > 0.9);
    CHECK(musicai::harmonyOf({"Am", "Am", "Am", "Am"}, {4}).loop == V{"Am"});
    // El ciclo empieza otra vez con cada parte, aunque la de antes no lo acabe.
    h = musicai::harmonyOf({"C", "G", "C", "G", "Am", "F", "C", "G", "C", "G", "Am", "F"}, {2, 6, 4});
    CHECK(h.loop.size() <= 4 && h.agree > 0.5);
    CHECK(musicai::harmonyOf({}, {}).loop.empty());
}

TEST(ia_inventa_lo_que_se_guarda) {
    // Por defecto la inventa ella, y sola si hay tarjeta. Lo elegido en una versión que no conocía «La inventa ella» no la quita del medio.
    CHECK(Settings().musicFreedom == musicai::kInvented && Settings().musicAuto == -1);
    CHECK(beat::isWholeAi("ia") && !beat::isWholeAi("ia_bajo") && !beat::isWholeAi("lead") && beat::isAiPart("ia_bajo") && !beat::isAiPart("lead"));
}
