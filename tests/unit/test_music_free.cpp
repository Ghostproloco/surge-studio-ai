// La IA inventa la instrumental: el esqueleto que se le da (tempo, partes y acordes), cómo se le pide, y cómo se escucha y se cuadra lo que devuelve,
// que no tiene una base con la que compararlo. Con audios hechos aquí; la red tiene sus pruebas en ai/worker/tests/test_music.py.
#include <cmath>
#include <numbers>
#include <set>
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

}  // namespace

TEST(ia_inventa_con_un_esqueleto_que_solo_lleva_la_forma) {
    for (const char* const phrase : {"trap oscuro a 140 en fa menor", "reggaetón romántico", "drill agresivo", "boom bap con piano", "balada solo a piano", "corrido tumbado", "house", "afrobeat alegre", "lofi tranquilo", "r&b lento",
                                     "trap triste sin batería", "un bucle de dembow de 8 compases"}) {
        const BeatPlan p = planFor(phrase), s = beat::skeleton(p);
        CHECK(s.bpm == p.bpm && s.key == p.key && s.bars() == p.bars() && s.sections.size() == p.sections.size());
        if (!p.find(Part::Kick) && !p.find(Part::Snare) && !p.find(Part::Hats) && !p.find(Part::Perc)) {   // sin batería se le da entera: es lo que le marca el tempo
            CHECK(s.parts.size() == p.parts.size() && std::equal(s.parts.begin(), s.parts.end(), p.parts.begin(), [](const auto& a, const auto& b) { return a.part == b.part && a.notes == b.notes; }));
            continue;
        }
        const std::set<Part> kept = {Part::Kick, Part::Snare, Part::Hats, Part::Perc, Part::Pad};
        CHECK(s.parts.size() >= 2);   // siempre hay algo que marca el pulso: con el colchón solo, la red no tiene tempo que seguir
        const beat::PartPlan* const pad = s.find(Part::Pad);
        CHECK(pad && pad->notes.size() == p.sections.size());
        for (const beat::PartPlan& x : s.parts) {
            const bool guide = x.name == "Pulso guía";   // donde pasa mucho rato sin ritmo
            CHECK(guide || kept.count(x.part) == 1);
            if (x.part != Part::Pad && !guide) CHECK(p.find(x.part) && p.find(x.part)->notes == x.notes);   // golpe a golpe
        }
        if (!pad) continue;
        CHECK(!pad->preset.empty());   // con un sonido que se sostiene
        // El colchón no calla nunca, y en cada momento suenan las notas de su acorde y ninguna más.
        for (size_t k = 0; k < p.sections.size() && k < pad->notes.size(); ++k) {
            const int end = p.sections[k].bars * p.barTicks();
            int at = 0;
            for (size_t c = 0; at < end; c = (c + 1) % p.chords.size()) {
                std::set<int> want, got;
                for (const int pc : compose::chordPitchClasses(p.chords[c])) want.insert(pc % 12);
                want.insert((p.chords[c].bass >= 0 ? p.chords[c].bass : p.chords[c].root) % 12);
                for (const beat::Note& n : pad->notes[k])
                    if (n.start <= at && n.start + n.length > at) got.insert(n.pitch % 12);
                CHECK(got == want);
                at += p.chordTicks[c];
            }
        }
    }
}

// En una balada la batería tarda casi un minuto en entrar, y hasta ahí la red no tenía tempo que seguir: ahora se le oye. Una entrada corta se queda sin él.
TEST(ia_inventa_con_tempo_tambien_donde_no_hay_bateria) {
    const BeatPlan p = planFor("balada", 1), s = beat::skeleton(p), trap = beat::skeleton(planFor("trap de 1 minuto"));
    const auto named = [](const BeatPlan& x) { return std::any_of(x.parts.begin(), x.parts.end(), [](const beat::PartPlan& q) { return q.name == "Pulso guía"; }); };
    CHECK(named(s) && !named(trap));
    if (const auto x = play(s, 34)) {
        const musicai::Pulse q = musicai::pulse(*x, p.bpm, std::max(1, p.barTicks() / beat::kTicksPerBeat), true);
        CHECK(q.ok && std::abs(q.bpm / p.bpm - 1) < 0.002);
    }
}

// Lo que se pide sin acordes ni melodía tampoco los lleva en el esqueleto: si no, los pondría ella.
TEST(ia_inventa_sin_acordes_donde_no_se_han_pedido) {
    for (const char* const phrase : {"solo batería", "solo congas", "trap sin melodía", "solo bajo", "solo un 808 y batería"}) {
        const BeatPlan p = planFor(phrase), s = beat::skeleton(p);
        CHECK(!s.parts.empty() && !s.find(Part::Pad) && !s.find(Part::Chords) && !s.find(Part::Lead));
        CHECK((s.find(Part::Bass) != nullptr) == (p.find(Part::Bass) != nullptr) && beat::hasNotes(s) == (p.find(Part::Bass) != nullptr));
    }
    CHECK(beat::hasNotes(planFor("dembow")));
    // Y donde sí, la red los oye en todos los compases, también en un dembow, que no trae ni colchón ni acordes.
    const BeatPlan p = planFor("dembow", 1);
    CHECK(!p.find(Part::Pad) && !p.find(Part::Chords));
    if (const auto x = play(beat::skeleton(p), 26)) CHECK(musicai::judgeFree(*x, p.bpm, p.key, compose::isMinorScale(p.scale), 4, true, {musicai::chordsOf(p), nullptr}).follows > 0.9);
}

TEST(ia_inventa_lo_que_se_le_pide) {
    const fs::path dir = tempDir("ia_inventa");
    const voice::Paths paths = musicai::makePaths(dir / "MusicEngine", dir / "app");
    CHECK(int(musicai::freedoms().size()) == musicai::kInvented + 1);
    for (const char* const phrase : {"trap oscuro a 140 en fa menor con campanas", "reggaetón romántico con guitarra", "drill agresivo", "boom bap con piano", "balada solo a piano", "corrido tumbado", "house", "afrobeat alegre",
                                     "lofi tranquilo", "r&b lento", "perreo", "dembow", "pop alegre"}) {
        const BeatPlan p = planFor(phrase);
        musicai::Order o = musicai::freeOrder(p, "/x/forma.wav");
        o.seeds = {1};
        const json j = musicai::makeRequest(paths, o, dir / "sale", "salida");
        CHECK(j["base"]["path"] == "/x/forma.wav" && j["base"]["follow"] == true && j["base"]["lead"] == 4);
        CHECK_NEAR(j["base"]["strength"].get<double>(), 0.9, 1e-9);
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
    const auto told = [&](const char* phrase) { return musicai::freeOrder(planFor(phrase), "/x/forma.wav").caption; };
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
        const musicai::Pulse p = musicai::pulse(x, bpm, 4, true);
        CHECK(p.ok && std::abs(p.bpm / real - 1) < 0.0005 && p.driftMs < 6 && p.onGrid > 0.8);
        CHECK_NEAR(p.one, late, 0.008);
        const int bars = int(30 / (240 / bpm));
        const auto y = musicai::square(x, p, bpm, 4, bars, 0.5);
        CHECK(y != nullptr);
        if (!y) continue;
        CHECK_NEAR(double(y->frames) / 48000, bars * 240 / bpm + 0.5, 0.02);
        const musicai::Pulse q = musicai::pulse(*y, bpm, 4, true);
        CHECK(q.ok && std::abs(q.bpm / bpm - 1) < 0.0005 && std::abs(q.one) < 0.008);
    }
    // Un tempo que va y viene se nota: 45 ms arriba y abajo no se cuadran estirando.
    CHECK(musicai::pulse(drums(100, 34, 0, 0.045), 100, 4, true).driftMs > 25);
}

TEST(ia_inventa_se_juzga_sin_base) {
    const BeatPlan p = planFor("trap oscuro a 140 en fa menor");
    const auto good = play(p, 30);
    CHECK(good != nullptr);
    if (!good) return;
    const bool minor = compose::isMinorScale(p.scale);
    const musicai::FreeVerdict v = musicai::judgeFree(*good, p.bpm, p.key, minor, 4, true);
    // Se oye en su tono o en la relativa, que son las mismas notas.
    CHECK(v.pulse.ok && v.usable && v.shift == 0 && v.asAsked && (v.heard == p.key || (v.heard == (p.key + (minor ? 3 : 9)) % 12 && v.heardMinor != minor)) && v.chords.size() >= 14);
    // Pedida en el tono de enfrente, no vale y dice en cuál está; la relativa es el mismo sitio con otro nombre.
    const musicai::FreeVerdict far = musicai::judgeFree(*good, p.bpm, (p.key + 6) % 12, minor, 4, true);
    CHECK(!far.asAsked && !far.usable && far.heard == v.heard && far.score < v.score - 15);
    CHECK(musicai::judgeFree(*good, p.bpm, (p.key + (minor ? 3 : 9)) % 12, !minor, 4, true).usable);
    // Callada cuatro segundos en medio.
    AudioBuffer hole = *good;
    for (auto& ch : hole.channels) std::fill(ch.begin() + 48000 * 13, ch.begin() + 48000 * 17, 0.0f);
    const musicai::FreeVerdict h = musicai::judgeFree(hole, p.bpm, p.key, minor, 4, true);
    CHECK(!h.usable && h.silence > 3.5 && !h.notes.empty() && h.score < v.score);
    // Ruido, sin tempo.
    AudioBuffer noise;
    noise.allocate(2, 48000 * 30, 48000);
    uint32_t r = 5;
    for (auto& ch : noise.channels)
        for (float& s : ch) r = r * 1664525u + 1013904223u, s = float(int32_t(r)) / 2147483648.0f * 0.2f;
    CHECK(!musicai::judgeFree(noise, p.bpm, p.key, minor, 4, true).usable);
    // Un audio de nada no rompe nada.
    AudioBuffer little;
    little.allocate(2, 100, 48000);
    CHECK(!musicai::judgeFree(little, p.bpm, p.key, minor).usable && !musicai::judgeFree(AudioBuffer(), 120, -1, false).usable);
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
        const musicai::Asked asked{musicai::chordsOf(p), nullptr};
        CHECK(int(asked.chords.size()) == p.bars());
        const musicai::FreeVerdict plain = musicai::judgeFree(*mix, p.bpm, p.key, minor, 4, true), v = musicai::judgeFree(*mix, p.bpm, p.key, minor, 4, true, asked);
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
        const musicai::FreeVerdict other = musicai::judgeFree(*mix, p.bpm, (p.key + 4) % 12, minor, 4, true, far);
        CHECK(other.follows < 0.4 && other.score < v.score);
    }
    CHECK(fooled > 0);   // si el detector dejara de confundirse, esto sobraría
    // Con la mezcla de SURGE al lado: si el detector oye lo mismo en las dos, están en el mismo tono.
    const BeatPlan p = planFor("corrido tumbado en re menor");
    if (const auto mix = play(p, 26)) CHECK(musicai::judgeFree(*mix, p.bpm, p.key, true, 4, true, {V(), mix.get()}).asAsked);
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
