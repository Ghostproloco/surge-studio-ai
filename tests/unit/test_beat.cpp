// Pruebas de las instrumentales a peticion: entender la frase, componer, y meterlas en el proyecto.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <numbers>
#include <set>
#include <string>
#include <vector>

#include "dsp/effects/fx_params.h"
#include "engine/timeline/edit_time.h"
#include "engine/timeline/history.h"
#include "engine/timeline/midi_edit.h"
#include "services/beat/beat.h"
#include "services/beat/beat_internal.h"
#include "services/midi/smf.h"
#include "services/projects/project_io.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surge::beat;
using namespace surgetest;

namespace {

bool has(const std::vector<Sound>& v, Sound s) { return std::find(v.begin(), v.end(), s) != v.end(); }
bool has(const std::vector<SectionKind>& v, SectionKind s) { return std::find(v.begin(), v.end(), s) != v.end(); }
bool mentions(const std::vector<std::string>& v, const std::string& x) {
    return std::any_of(v.begin(), v.end(), [&](const std::string& s) { return s.find(x) != std::string::npos; });
}
const std::vector<Genre>& allGenres() {
    static const std::vector<Genre> g = [] {
        std::vector<Genre> v;
        for (int k = 0; k < int(Genre::Count); ++k) v.push_back(Genre(k));
        return v;
    }();
    return g;
}
BeatRequest ask(Genre g, uint32_t seed, Mood m = Mood::None) {
    BeatRequest r;
    r.genre = g;
    r.mood = m;
    r.seeds = BeatSeeds::from(seed);
    return r;
}
bool samePart(const BeatPlan& a, const BeatPlan& b, Part p) {
    const PartPlan *x = a.find(p), *y = b.find(p);
    if (!x || !y) return x == y;
    return x->notes == y->notes && x->preset == y->preset && x->params == y->params;
}
size_t noteCount(const PartPlan* p) {
    size_t n = 0;
    if (p)
        for (const auto& v : p->notes) n += v.size();
    return n;
}
// Lo que no es un instrumento con nota: con que piezas del kit (o de las transiciones) se oye.
std::vector<int> piecesOf(Sound s) {
    switch (s) {
        case Sound::Congas: return {62, 63, 64};
        case Sound::Bongos: return {60, 61};
        case Sound::Timbales: return {65, 66};
        case Sound::Guira: return {73, 74};
        case Sound::Shaker: return {82, 70, 69};
        case Sound::Tambourine: return {54};
        case Sound::Cowbell: return {56};
        case Sound::Toms: return {41, 45, 47, 50};
        case Sound::Claps: return {39};
        case Sound::Snaps: return {26};
        case Sound::Rim: return {37};
        case Sound::OpenHats: return {46};
        case Sound::Vinyl: return {48};
        case Sound::Rain: return {50};
        case Sound::AirHorn: return {52};
        case Sound::Siren: return {53};
        case Sound::Risers: return {36, 38, 40, 41, 43, 45, 47};
        default: return {};
    }
}
bool isDrum(Part p) { return p == Part::Kick || p == Part::Snare || p == Part::Hats || p == Part::Perc; }
bool isTuned(Part p) { return p == Part::Bass || p == Part::Chords || p == Part::Pad || p == Part::Arp || p == Part::Lead || p == Part::Counter; }

}  // namespace

// ---- Entender lo que se pide ----
TEST(beat_pide_trap_completo) {
    const ParsedRequest q = parseRequest("trap oscuro a 140 en fa menor con campanas y 808 que haga glide, dos minutos y medio");
    CHECK(q.kind == RequestKind::New);
    CHECK(q.request.genre == Genre::Trap);
    CHECK(q.request.mood == Mood::Dark);
    CHECK_NEAR(q.request.bpm, 140, 1e-9);
    CHECK(q.request.key == 5 && q.request.mode == 2 && q.request.fixedKey && q.request.fixedBpm);
    CHECK_NEAR(q.request.seconds, 150, 1e-9);
    CHECK(has(q.request.want, Sound::Bell) && has(q.request.want, Sound::Bass808));
    CHECK(q.request.glide);
    CHECK(q.notUnderstood.empty());
    const BeatPlan p = beat::compose(q.request);
    CHECK_NEAR(p.bpm, 140, 1e-9);
    CHECK(p.key == 5 && p.scale == pitch::Scale::Minor);
    CHECK(std::fabs(p.seconds() - 150) < 8);
    // Las campanas se oyen: llevan la melodia. Y el 808 resbala de verdad (notas montadas).
    CHECK(p.find(Part::Lead) && p.find(Part::Lead)->preset.rfind("campana", 0) == 0);
    int slides = 0;
    for (const auto& v : p.find(Part::Bass)->notes)
        for (size_t i = 1; i < v.size(); ++i) slides += v[i].start < v[i - 1].start + v[i - 1].length;
    CHECK(slides >= 8);
}

TEST(beat_frases_corrientes) {
    ParsedRequest q = parseRequest("un reggaetón romántico de los 2000 con guitarra");
    CHECK(q.request.genre == Genre::Reggaeton && q.request.mood == Mood::Romantic && q.request.year == 2000);
    CHECK(has(q.request.want, Sound::NylonGuitar) && q.notUnderstood.empty());
    q = parseRequest("drill agresivo sin melodía");
    CHECK(q.request.genre == Genre::Drill && q.request.mood == Mood::Aggressive && q.request.noMelody);
    q = parseRequest("hazme un perreo sucio para la disco, un minuto y medio, sin intro");
    CHECK(q.request.genre == Genre::Perreo && std::fabs(q.request.seconds - 90) < 1e-9);
    CHECK(q.request.dropSections.size() == 1 && q.request.dropSections[0] == SectionKind::Intro);
    q = parseRequest("quiero una balada de piano en re mayor a 70 bpm con puente");
    CHECK(q.request.genre == Genre::Ballad && q.request.key == 2 && q.request.mode == 1 && q.request.bpm == 70);
    CHECK(q.request.addSections.size() == 1 && q.request.addSections[0] == SectionKind::Bridge);
    q = parseRequest("corrido tumbado con requinto y tololoche");
    CHECK(q.request.genre == Genre::Corrido && has(q.request.want, Sound::Requinto) && has(q.request.want, Sound::Tololoche));
    q = parseRequest("boom bap de los noventa a 90 bpm en la menor sin bajo");
    CHECK(q.request.genre == Genre::BoomBap && q.request.year == 1990 && q.request.key == 9 && q.request.noBass);
    q = parseRequest("un lofi tranquilo para estudiar de 3 minutos");
    CHECK(q.request.genre == Genre::LoFi && q.request.mood == Mood::Chill && std::fabs(q.request.seconds - 180) < 1e-9);
    q = parseRequest("house en Sib menor 126 con órgano");
    CHECK(q.request.genre == Genre::House && q.request.key == 10 && q.request.mode == 2 && q.request.bpm == 126 && has(q.request.want, Sound::Organ));
    for (const char* t : {"afrobeat alegre con marimba", "R&B sensual con piano eléctrico", "dembow dominicano a 120", "pop épico en do mayor", "TRAP TRISTE CON GUITARRA"}) {
        q = parseRequest(t);
        if (!q.notUnderstood.empty()) std::printf("  %s -> no entendido: %s\n", t, q.notUnderstood[0].c_str());
        CHECK(q.kind == RequestKind::New && q.notUnderstood.empty());
    }
    // "La disco" es la discoteca y "mi disco" un album: ninguno de los dos es el genero.
    q = parseRequest("quiero un reggaeton para bailar en la disco");
    CHECK(q.request.genre == Genre::Reggaeton && q.request.mood == Mood::Party && q.warnings.empty() && q.notUnderstood.empty());
    q = parseRequest("un trap triste para mi disco");
    CHECK(q.request.genre == Genre::Trap && q.request.mood == Mood::Sad && q.warnings.empty() && q.notUnderstood.empty());
    q = parseRequest("música disco");
    CHECK(q.request.genre == Genre::House && mentions(q.warnings, "disco"));
    // Melodico, callejero, de donde viene y para que es.
    q = parseRequest("un trap melódico callejero");
    CHECK(q.request.density == 1 && q.request.mood == Mood::Dark && q.notUnderstood.empty());
    for (const char* text : {"rap español de los 2000", "drill de UK con violines", "una instrumental épica para un anuncio", "un reggaetón para mi vídeo de YouTube"})
        CHECK(parseRequest(text).notUnderstood.empty());
    CHECK(parseRequest("una instrumental épica").request.genre == Genre::Pop);
    // Cuantas propuestas.
    CHECK(parseRequest("hazme tres opciones de trap oscuro").count == 3 && parseRequest("varias ideas de drill").count == 3);
    CHECK(parseRequest("dame 20 beats de trap").count == 6 && parseRequest("un trap a 140").count == 1);
    q = parseRequest("trap 140 beats por minuto");
    CHECK(q.count == 1 && q.request.bpm == 140 && q.notUnderstood.empty());
}

// Lo que no se entiende se dice; no se da por entendido.
TEST(beat_no_inventa) {
    ParsedRequest q = parseRequest("trap con zanfona y un toque de cuarzo");
    CHECK(q.kind == RequestKind::New);
    CHECK(mentions(q.notUnderstood, "zanfona") && mentions(q.notUnderstood, "cuarzo"));
    CHECK(q.summary().find("zanfona") != std::string::npos);
    q = parseRequest("¿qué hora es en Tokio?");
    CHECK(q.kind == RequestKind::Nothing && !q.summary().empty());
    q = parseRequest("");
    CHECK(q.kind == RequestKind::Nothing);
    q = parseRequest("asdf qwerty");
    CHECK(q.kind == RequestKind::Nothing);
    // Un genero que no se hace: se dice y se ofrece el mas parecido, sin callarselo.
    q = parseRequest("una salsa con piano");
    CHECK(q.kind != RequestKind::Nothing ? mentions(q.warnings, "alsa") : mentions(q.notUnderstood, "alsa"));
    // Un pedido de cambio sin nada que cambiar.
    q = parseRequest("más rápida");
    CHECK(q.kind != RequestKind::Change);
    // Un cambio que no se entiende no toca nada, y lo que se contesta va de cambios, no de generos.
    const BeatRequest now = parseRequest("trap a 140").request;
    q = parseRequest("ponle un solo de zanfona", &now);
    CHECK(q.kind == RequestKind::Nothing && q.request == now);
    CHECK(q.summary().find("zanfona") != std::string::npos && q.summary().find("sigue como estaba") != std::string::npos);
    CHECK(q.summary().find("género") == std::string::npos);
}

// Un nombre de artista solo da genero y ambiente, y se avisa.
TEST(beat_artistas_solo_estilo) {
    const ParsedRequest q = parseRequest("algo tipo Bad Bunny para perrear");
    CHECK(q.kind == RequestKind::New && q.request.genre == Genre::Perreo);
    CHECK(!q.warnings.empty());
    CHECK(mentions(q.warnings, "género") || mentions(q.warnings, "estilo"));
}

// Si a la anterior nadie le puso tempo ni tonalidad (los decide el género), «más lenta» parte de los que suenan.
TEST(beat_cambios_sobre_una_sin_decidir) {
    const BeatRequest open = parseRequest("reggaeton romantico con piano", nullptr, 3).request;
    CHECK(open.bpm == 0 && open.key < 0);
    const BeatPlan a = beat::compose(open);
    for (const char* t : {"más lenta", "mucho más lenta", "baja el tempo", "otra más lenta"}) {
        const double v = parseRequest(t, &open, 5).request.bpm;
        CHECK(v <= a.bpm - 3 && v > a.bpm * 0.7);
    }
    const double v = parseRequest("más rápida", &open, 5).request.bpm;
    CHECK(v >= a.bpm + 3 && v < a.bpm * 1.3);
    CHECK(parseRequest("sube dos semitonos", &open, 5).request.key == (a.key + 2) % 12);
}

TEST(beat_cambios_sobre_la_anterior) {
    const ParsedRequest first = parseRequest("trap oscuro a 140 en fa menor");
    const BeatPlan a = beat::compose(first.request);

    ParsedRequest q = parseRequest("más rápida y con más bajo", &a.request, 5);
    CHECK(q.kind == RequestKind::Change);
    CHECK(q.request.bpm > 140 && q.request.bass > a.request.bass);
    CHECK(q.request.genre == Genre::Trap && q.request.key == 5);

    q = parseRequest("hazme otra más triste", &a.request, 5);
    CHECK(q.kind == RequestKind::Another && q.request.mood == Mood::Sad && q.request.genre == Genre::Trap);

    q = parseRequest("cambia solo la melodía", &a.request, 5);
    CHECK(q.kind == RequestKind::Change);
    BeatPlan b = beat::compose(q.request);
    CHECK(!samePart(a, b, Part::Lead));
    for (Part p : {Part::Kick, Part::Bass, Part::Snare, Part::Hats, Part::Perc, Part::Pad, Part::Chords, Part::Arp}) CHECK(samePart(a, b, p));
    CHECK(a.sections == b.sections && a.bpm == b.bpm);
    std::vector<Part> ch = changedParts(a.request, q.request);
    CHECK(!ch.empty() && std::all_of(ch.begin(), ch.end(), [](Part p) { return p == Part::Lead || p == Part::Counter; }));

    q = parseRequest("cámbiame solo la batería", &a.request, 6);
    b = beat::compose(q.request);
    CHECK(!samePart(a, b, Part::Hats));
    for (Part p : {Part::Bass, Part::Pad, Part::Chords, Part::Arp, Part::Lead, Part::Counter}) CHECK(samePart(a, b, p));
    ch = changedParts(a.request, q.request);
    CHECK(!ch.empty() && std::all_of(ch.begin(), ch.end(), isDrum));

    q = parseRequest("otra parecida", &a.request, 7);
    b = beat::compose(q.request);
    CHECK(q.kind == RequestKind::Another && b.idea == a.idea && b.bpm == a.bpm && b.key == a.key);
    CHECK(!samePart(a, b, Part::Lead));

    q = parseRequest("quita el piano", &a.request, 8);
    CHECK(q.kind == RequestKind::Change && has(q.request.avoid, Sound::Piano));

    q = parseRequest("ahora en sol menor", &a.request, 8);
    CHECK(q.kind == RequestKind::Change && q.request.key == 7 && q.request.mode == 2 && q.request.bpm == 140);

    // "La misma en..." cambia el ritmo y los sonidos, no la cancion: mismos acordes, tono y ambiente.
    for (const char* g : {"drill", "reggaetón", "lo-fi", "house"}) {
        q = parseRequest(std::string("la misma pero en ") + g, &a.request, 9);
        b = beat::compose(q.request);
        CHECK(q.kind == RequestKind::Change && q.request.genre != Genre::Trap);
        CHECK(b.key == a.key && b.scale == a.scale && b.chords == a.chords && q.request.mood == a.request.mood);
    }
    q = parseRequest("la misma en house en la menor", &a.request, 9);
    b = beat::compose(q.request);
    CHECK(b.key == 9 && b.chords.size() == a.chords.size() && b.chords[0].root == (a.chords[0].root + 4) % 12);
    // Se puede decir de mas maneras, y sin que nada quede por no entendido.
    for (const char* text : {"cámbiala a house", "pásala a house", "hazla en house", "ponla en house"}) {
        q = parseRequest(text, &a.request, 9);
        CHECK(q.kind == RequestKind::Change && q.notUnderstood.empty() && q.request.genre == Genre::House && beat::compose(q.request).chords == a.chords);
    }
    q = parseRequest("ponla más rápida", &a.request, 9);
    CHECK(q.kind == RequestKind::Change && q.notUnderstood.empty() && q.request.genre == Genre::Trap && q.request.bpm > a.bpm);
    q = parseRequest("no me gusta, hazme otra", &a.request, 9);
    CHECK(q.kind == RequestKind::Another && q.notUnderstood.empty());
    CHECK(parseRequest("hazme un trap y ponlo triste", &a.request, 9).kind == RequestKind::New);
    for (const char* text : {"la misma", "no me convence"}) CHECK(parseRequest(text, &a.request, 9).kind == RequestKind::Nothing);
}

// El perreo es un reguetón y el drill un trap: en la calle son un solo género. Se hace el que dice más, y no se avisa de nada.
TEST(beat_dos_palabras_un_solo_genero) {
    using enum Genre;
    const std::pair<const char*, Genre> one[] = {
        {"reguetón perreo", Perreo}, {"reggaeton perreo intenso", Perreo}, {"perreo reggaeton", Perreo}, {"trap drill", Drill}, {"drill trap", Drill}, {"R&B y trapsoul", RnB}, {"trapsoul triste", RnB}, {"trap r&b", RnB},
        {"rap trap", Trap}, {"hip hop trap", Trap}, {"rap lofi", LoFi}, {"rap boom bap", BoomBap}, {"dembow y reguetón viejo", Reggaeton}, {"dembow dominicano tipo reggaeton", Dembow}, {"perreo con dembow", Perreo},
        {"dembow para perrear", Dembow}, {"trap para perrear", Trap}, {"pop balada", Ballad}, {"corridos tumbados trap", Corrido}, {"reggaeton pop", Reggaeton}, {"reguetón romántico", Reggaeton}, {"trap latino", Trap},
        {"latin trap", Trap}, {"perreo sucio", Perreo}, {"afro house", House}};
    for (const auto& [text, want] : one) {
        const ParsedRequest q = parseRequest(text);
        const bool ok = q.kind == RequestKind::New && q.request.genre == want && q.warnings.empty() && q.notUnderstood.empty();
        if (!ok) std::printf("  «%s»: %s, %zu avisos, %zu sin entender\n", text, genreKey(q.request.genre), q.warnings.size(), q.notUnderstood.size());
        CHECK(ok);
    }
    CHECK(parseRequest("dembow y reguetón viejo").request.year == 2001);
    CHECK(parseRequest("reggaeton de perreo viejo").request.genre == Reggaeton);
    // Las que sí son dos, se dicen.
    for (const char* text : {"reggaeton con toque de trap", "house con trap", "boom bap con trap", "afrobeat con reggaeton"}) CHECK(mentions(parseRequest(text).warnings, "dos géneros"));
}

// «Sin piano, con guitarra» en una sola frase: la guitarra toca nota por nota lo que tocaba el piano, y los demás ni se enteran.
TEST(beat_el_que_entra_toca_lo_del_que_se_va) {
    const auto plays = [](const PartPlan& x, Sound s) { return sameFamily(s, soundOfPreset(x.preset.c_str())); };
    int cases = 0;
    for (const char* text : {"trap triste con piano", "trap oscuro con campanas", "reggaeton con piano", "pop triste con piano", "boom bap oscuro con piano", "house con piano", "balada"})
        for (uint32_t seed = 1; seed <= 4; ++seed) {
            const BeatPlan a = beat::compose(parseRequest(text, nullptr, seed).request);
            if (std::none_of(a.parts.begin(), a.parts.end(), [&](const PartPlan& x) { return isTuned(x.part) && plays(x, Sound::Piano); })) continue;
            for (const char* change : {"sin piano, con guitarra", "quítale el piano y ponle guitarra", "cambia el piano por una guitarra", "guitarra en vez de piano"}) {
                const ParsedRequest q = parseRequest(change, &a.request, 9);
                const BeatPlan b = beat::compose(q.request);
                CHECK(q.kind == RequestKind::Change && q.notUnderstood.empty());
                CHECK(b.parts.size() == a.parts.size() && b.sections == a.sections && b.chords == a.chords);
                for (const PartPlan& x : a.parts) {
                    const PartPlan* y = b.find(x.part);
                    CHECK(y != nullptr);
                    if (!y || !isTuned(x.part) || !plays(x, Sound::Piano)) {
                        CHECK(samePart(a, b, x.part));
                        continue;
                    }
                    ++cases;
                    CHECK(plays(*y, Sound::NylonGuitar) && y->targetLufs == x.targetLufs && y->name != x.name);
                    const SoundRange& rg = rangeOf(y->preset);
                    bool notes = y->notes.size() == x.notes.size();
                    for (size_t i = 0; notes && i < x.notes.size(); ++i)
                        notes = std::equal(x.notes[i].begin(), x.notes[i].end(), y->notes[i].begin(), y->notes[i].end(), [&](const Note& m, const Note& n) {
                            return m.start == n.start && m.length == n.length && m.velocity == n.velocity && (m.pitch - n.pitch) % 12 == 0 && n.pitch >= rg.lo && n.pitch <= rg.hi;
                        });
                    CHECK(notes);
                }
                BeatRequest back;
                CHECK(requestFromText(requestToText(q.request), back) && back == q.request && beat::compose(back).parts.size() == b.parts.size());
                CHECK(samePart(beat::compose(back), b, Part::Lead));
            }
        }
    CHECK(cases >= 20);
    // En cadena, y de vuelta.
    const BeatPlan a = beat::compose(parseRequest("trap triste con piano", nullptr, 7).request);
    const auto sounds = [&](const BeatPlan& p, Sound s) { return std::any_of(p.parts.begin(), p.parts.end(), [&](const PartPlan& x) { return isTuned(x.part) && plays(x, s); }); };
    const BeatPlan b = beat::compose(parseRequest("sin piano, con guitarra", &a.request, 9).request), c = beat::compose(parseRequest("sin guitarra, con flauta", &b.request, 9).request);
    CHECK(sounds(b, Sound::NylonGuitar) && !sounds(b, Sound::Piano) && sounds(c, Sound::Flute) && !sounds(c, Sound::NylonGuitar) && !sounds(c, Sound::Piano));
    CHECK(noteCount(c.find(Part::Lead)) == noteCount(a.find(Part::Lead)));
    const BeatPlan d = beat::compose(parseRequest("con piano", &c.request, 9).request);
    CHECK(sounds(d, Sound::Piano) && sounds(d, Sound::Flute));
    // Al repartir otra vez los sonidos, lo pedido sigue en pie: sin piano y con guitarra.
    for (const char* change : {"cambia los sonidos", "la misma en drill"})
        for (uint32_t seed = 1; seed <= 4; ++seed) {
            const BeatPlan e = beat::compose(parseRequest(change, &b.request, seed).request);
            CHECK(!sounds(e, Sound::Piano) && sounds(e, Sound::NylonGuitar));
        }
    // Sin piano en la canción no pasa nada raro: la guitarra entra en su sitio y la melodía sigue siendo la misma.
    for (uint32_t seed = 1; seed <= 12; ++seed) {
        const BeatPlan e = beat::compose(parseRequest("trap oscuro", nullptr, seed).request);
        if (sounds(e, Sound::Piano)) continue;
        const ParsedRequest q = parseRequest("sin piano, con guitarra", &e.request, 9);
        const BeatPlan f = beat::compose(q.request);
        CHECK(sounds(f, Sound::NylonGuitar) && f.find(Part::Lead) && noteCount(f.find(Part::Lead)) > 20 && q.request.seats.empty());
        for (Part x : {Part::Kick, Part::Bass, Part::Snare, Part::Hats}) CHECK(samePart(e, f, x));
    }
}

// Pedir más bajo es más del que hay: ni otra canción ni otro instrumento.
TEST(beat_bajo_mas_gordo) {
    for (const char* text : {"trap oscuro", "reggaeton romantico", "boom bap"}) {
        const BeatPlan a = beat::compose(parseRequest(text, nullptr, 7).request);
        const auto check = [&](const char* change, int by) {
            const ParsedRequest q = parseRequest(change, &a.request, 9);
            const BeatPlan b = beat::compose(q.request);
            const bool ok = q.kind == RequestKind::Change && q.notUnderstood.empty() && q.request.bass == by;
            if (!ok) std::printf("  «%s»: %d\n", change, q.request.bass);
            CHECK(ok);
            for (const PartPlan& x : a.parts) {
                const PartPlan* y = b.find(x.part);
                CHECK(y && y->notes == x.notes && y->preset == x.preset);
                if (y && x.part == Part::Bass) CHECK((y->targetLufs - x.targetLufs) * float(by) > 0);
            }
            for (Part p : changedParts(a.request, q.request)) CHECK(p == Part::Bass || p == Part::Kick);
            CHECK(!changedParts(a.request, q.request).empty());
        };
        for (const char* t : {"con un bajo más gordo", "808 más gordo", "el 808 más duro", "que el 808 pegue más", "más bajos", "más bajo", "con el bajo más fuerte", "que el bajo retumbe", "que pegue más el bajo", "que se oiga más el 808",
                              "más pegada en el 808", "dale más cuerpo al bajo", "engorda el bajo", "sube el bajo", "con más graves"}) check(t, 1);
        check("un bajo mucho más gordo", 2);
        for (const char* t : {"el bajo más suave", "bajo menos gordo", "menos bajo"}) check(t, -1);
    }
    // En una nueva, el 808 se elige.
    const BeatRequest r = parseRequest("reggaeton con un 808 más gordo").request;
    CHECK(r.bass == 1 && has(r.want, Sound::Bass808));
    CHECK(parseRequest("trap con 808 duro").request.mood == Mood::Aggressive);   // y duro es también cómo suena la canción
    CHECK(has(parseRequest("corrido con bajo sexto").request.want, Sound::BajoSexto));
    // Al tope ya no hay más: con eso no cambia nada.
    const BeatPlan top = beat::compose(parseRequest("trap con un bajo mucho más gordo").request);
    CHECK(top.request.bass == 2 && sameBeat(top.request, parseRequest("808 más gordo", &top.request).request));
    CHECK(!sameBeat(top.request, parseRequest("menos bajo", &top.request).request));
}

// Más rápida o más lenta es la misma canción: las mismas partes, en el mismo orden y con los mismos compases.
TEST(beat_el_tempo_no_cambia_las_partes) {
    const auto form = [](const BeatPlan& p) {
        std::string s;
        for (const SectionPlan& x : p.sections) s += std::string(sectionName(x.kind)) + std::to_string(x.bars) + " ";
        return s;
    };
    int moved = 0;
    for (Genre g : {Genre::Trap, Genre::Reggaeton, Genre::House, Genre::Corrido, Genre::Pop, Genre::BoomBap})
        for (uint32_t seed = 1; seed <= 3; ++seed) {
            const BeatPlan a = beat::compose(ask(g, seed));
            for (const char* text : {"ponlo un poco más rápido", "mucho más lenta", "sube el tempo a 150", "a 80 bpm"}) {
                ParsedRequest q = parseRequest(text, &a.request, 5);
                CHECK(q.kind == RequestKind::Change && q.tempo);
                moved += form(beat::compose(q.request)) != form(a);   // sin sujetarla, la forma se rehace
                keepForm(a.request, q.request);
                const BeatPlan b = beat::compose(q.request);
                CHECK(b.bpm != a.bpm && form(b) == form(a));
                CHECK(sameBeat(atTempo(a.request, b.bpm), q.request));   // solo cambia el tempo
                // Y sigue así en lo que se pida después...
                ParsedRequest next = parseRequest("cambia solo la melodía", &b.request, 6);
                keepForm(b.request, next.request);
                CHECK(form(beat::compose(next.request)) == form(a));
                // ...salvo que se pida otra forma.
                next = parseRequest("que dure 1 minuto", &b.request, 6);
                keepForm(b.request, next.request);
                CHECK(!next.request.heldForm && std::fabs(beat::compose(next.request).seconds() - 60) < 16);
                next = parseRequest("con puente", &b.request, 6);
                keepForm(b.request, next.request);
                const BeatPlan c = beat::compose(next.request);
                CHECK(std::any_of(c.sections.begin(), c.sections.end(), [](const SectionPlan& x) { return x.kind == SectionKind::Bridge; }));
            }
        }
    CHECK(moved > 10);
    // Un bucle sigue teniendo sus compases.
    const BeatPlan loop = beat::compose(parseRequest("bucle de trap de 20 segundos").request);
    ParsedRequest q = parseRequest("mucho más rápido", &loop.request, 5);
    keepForm(loop.request, q.request);
    CHECK(beat::compose(q.request).bars() == loop.bars() && beat::compose(q.request).bpm > loop.bpm);
    // La receta lo recuerda.
    BeatRequest held = atTempo(beat::compose(ask(Genre::Trap, 2)).request, 151), back;
    CHECK(held.heldForm && requestFromText(requestToText(held), back) && back == held && form(beat::compose(back)) == form(beat::compose(ask(Genre::Trap, 2))));
    // Con algo grabado encima, tampoco al pasarla a otro género. «Más triste» no pide otro tempo.
    const BeatPlan a = beat::compose(ask(Genre::Trap, 2));
    q = parseRequest("pásala a drill", &a.request, 5);
    CHECK(!q.tempo && !parseRequest("más triste", &a.request, 5).tempo);
    keepForm(a.request, q.request, true);
    CHECK(form(beat::compose(q.request)) == form(a));
}

// A una voz sola se le mide mal el tempo: solo se da por bueno el que sale igual al oírla entera y por mitades. Son medidas de voces de verdad.
TEST(beat_el_tempo_de_una_voz_sola) {
    const auto heard = [](double bpm, float sure) {
        analysis::TempoResult t;
        t.ok = bpm > 0;
        t.bpmRaw = bpm;
        t.bpm = std::fabs(bpm - std::round(bpm)) < 0.15 ? std::round(bpm) : bpm;
        t.confidence = sure;
        return t;
    };
    const auto pace = [&](double a, float x, double b, float y, double c, float z) { return voicePace(heard(a, x), heard(b, y), heard(c, z)); };
    VoicePace p = pace(91.00, 0.69f, 91.08, 0.61f, 91.03, 0.80f);
    CHECK(p.sure && p.bpm == 91 && p.maybe.empty());
    p = pace(132.00, 0.39f, 131.99, 0.43f, 131.98, 0.33f);
    CHECK(p.sure && p.bpm == 132);
    // Una balada a 68 se oye a 136: vale, y al hacer una balada se toma la mitad.
    p = pace(136.02, 0.28f, 135.96, 0.13f, 68.00, 0.36f);
    CHECK(p.sure && paceFor(p.bpm, Genre::Ballad) == 68 && paceFor(p.bpm, Genre::Trap) == 136);
    CHECK(paceFor(91, Genre::Reggaeton) == 91 && paceFor(46, Genre::Reggaeton) == 92 && paceFor(137, Genre::Reggaeton) == 137);
    // Esta va a 137: la medida entera dice 93, y muy segura. Al oírla por mitades se ve que no.
    p = pace(92.86, 0.51f, 91.78, 0.58f, 137.05, 0.51f);
    CHECK(!p.sure && p.maybe.size() == 2 && p.maybe[0] == 92 && p.maybe[1] == 137);
    p = pace(89.25, 0.20f, 134.04, 0.37f, 89.34, 0.14f);
    CHECK(!p.sure && p.maybe.size() == 2 && p.maybe[0] == 134);
    // Demasiado corta, o sin ritmo: no se sabe, y no se inventa.
    CHECK(!pace(92, 0.9f, 0, 0, 0, 0).sure && pace(73.1, 0.02f, 73.3, 0.01f, 97, 0.05f).maybe.empty() && !pace(0, 0, 0, 0, 0, 0).sure);
}

// Los acordes escritos por su nombre siguen a la cancion cuando sube o baja de tono; los grados tambien.
TEST(beat_acordes_escritos_siguen_al_tono) {
    for (const char* text : {"trap en la menor con los acordes Am F C G", "trap en la menor con los acordes i VI III VII"}) {
        const BeatPlan a = beat::compose(parseRequest(text).request);
        CHECK(a.chordsText() == "Lam Fa Do Sol");
        const BeatPlan b = beat::compose(parseRequest("sube un tono", &a.request).request);
        CHECK(b.key == 11 && b.chordsText() == "Sim Sol Re La");
        const BeatPlan c = beat::compose(parseRequest("ahora en re menor", &b.request).request);
        CHECK(c.key == 2 && c.chordsText() == "Rem Sib Fa Do");
    }
}

TEST(beat_receta_ida_y_vuelta) {
    BeatRequest r = parseRequest("trap triste a 150 con piano y coro sin flauta, con puente, dos minutos").request;
    r.progression = "i VI iv v";
    r = beat::compose(r).request;
    BeatRequest back;
    CHECK(requestFromText(requestToText(r), back));
    CHECK(back == r);
    CHECK(!requestFromText("", back) && !requestFromText("{}", back) && !requestFromText("[1,2]", back));
    CHECK(!requestFromText("{\"version\":1,\"genero\":\"polka\"}", back));
    CHECK(back == r);  // si no se puede leer, no se toca
}

// ---- Componer ----
TEST(beat_tablas_bien_escritas) {
    const std::string bad = patternProblem();
    if (!bad.empty()) std::printf("  patron mal escrito en %s\n", bad.c_str());
    CHECK(bad.empty());
    for (Genre g : allGenres()) {
        const GenreDef& d = genreDef(g);
        CHECK(d.genre == g && d.bpmLo < d.bpmMid && d.bpmMid < d.bpmHi && !d.palettes.empty());
        CHECK(findInstrumentPreset(d.kit) != nullptr);
        for (const Palette& p : d.palettes)
            for (const char* x : {p.lead, p.counter, p.chords, p.pad, p.arp, p.bass}) CHECK(!x || (findInstrumentPreset(x) && rangeOf(x).lo < rangeOf(x).hi));
        // Las progresiones escritas a mano se leen todas, en su modo.
        for (bool major : {false, true})
            for (const char* t : major ? d.majorProgs : d.minorProgs) {
                std::vector<compose::Chord> out;
                std::string err;
                CHECK(compose::parseProgression(t, 5, major ? pitch::Scale::Major : pitch::Scale::Minor, out, err) && !out.empty());
            }
    }
    for (int s = 0; s < int(Sound::Count); ++s) {
        const SoundDef& d = soundDef(Sound(s));
        CHECK(d.sound == Sound(s) && d.name && d.name[0]);
        for (const char* x : d.presets) CHECK(!x || soundOfPreset(x) == Sound(s));
    }
}

TEST(beat_misma_semilla_mismo_resultado) {
    for (Genre g : allGenres()) {
        const BeatRequest r = ask(g, 77);
        const BeatPlan a = beat::compose(r), b = beat::compose(r), again = beat::compose(a.request);
        CHECK(a.parts.size() == b.parts.size() && a.sections == b.sections && a.chords == b.chords);
        bool same = true, idem = a.sections == again.sections && a.chords == again.chords && a.parts.size() == again.parts.size();
        for (size_t k = 0; k < a.parts.size() && idem; ++k) {
            same = same && a.parts[k].notes == b.parts[k].notes && a.parts[k].params == b.parts[k].params;
            idem = a.parts[k].notes == again.parts[k].notes && a.parts[k].params == again.parts[k].params && a.parts[k].preset == again.parts[k].preset;
        }
        CHECK(same);
        // Con lo decidido ya escrito en la peticion sale la misma: de ahi parten los cambios.
        if (!idem) std::printf("  %s no se repite desde su propia receta\n", genreKey(g));
        CHECK(idem);
    }
}

// Notas validas y dentro de su seccion, en la tonalidad (o marcadas como cromaticas a proposito) y sin montarse encima.
TEST(beat_notas_bien_puestas) {
    for (Genre g : allGenres())
        for (uint32_t seed = 1; seed <= 12; ++seed) {
            const Mood moods[] = {Mood::None, Mood::Dark, Mood::Romantic, Mood::Happy, Mood::Aggressive, Mood::Sad};
            const BeatPlan p = beat::compose(ask(g, seed, moods[seed % 6]));
            const uint32_t scale = pitch::scaleMask(p.scale, p.key);
            uint32_t chords = 0;
            for (const compose::Chord& c : p.chords)
                for (int pc : compose::chordPitchClasses(c)) chords |= 1u << pc;
            int outside = 0, tuned = 0, chromatic = 0, bad = 0, clash = 0;
            for (const PartPlan& x : p.parts) {
                CHECK(x.notes.size() == p.sections.size());
                CHECK(!x.name.empty() && findInstrumentPreset(x.preset) != nullptr);
                const SoundRange& rg = rangeOf(x.preset);
                for (size_t i = 0; i < x.notes.size(); ++i) {
                    const int end = p.sections[i].bars * p.barTicks();
                    std::map<int, int> until;
                    for (const Note& n : x.notes[i]) {
                        if (n.start < 0 || n.length < 1 || n.start + n.length > end || n.velocity < 1 || n.velocity > 127) ++bad;
                        if (isTuned(x.part)) {
                            if (n.pitch < rg.lo || n.pitch > rg.hi) ++bad;
                            ++tuned;
                            const uint32_t bit = 1u << (n.pitch % 12);
                            if (n.chromatic) ++chromatic;
                            else if (!((scale | chords) & bit)) ++outside;
                        }
                        // La misma nota no puede empezar mientras ya suena en la misma pista (salvo el glide del 808).
                        if (x.part != Part::Bass && until.count(n.pitch) && until[n.pitch] > n.start) ++clash;
                        until[n.pitch] = std::max(until[n.pitch], n.start + n.length);
                    }
                }
            }
            if (outside || bad || clash) std::printf("  %s semilla %u: %d fuera de tono, %d mal puestas, %d montadas\n", genreKey(g), seed, outside, bad, clash);
            CHECK(outside == 0 && bad == 0 && clash == 0);
            CHECK(chromatic <= tuned / 6);
        }
}

// El bajo y el bombo van juntos. Donde el bajo sigue al bombo, mas de la mitad de sus ataques largos caen con el (o en
// el uno), muy por encima de lo que saldria al azar; y en todos, casi ningun bombo suena sin bajo debajo.
TEST(beat_bajo_con_bombo) {
    for (Genre g : {Genre::Trap, Genre::Drill, Genre::BoomBap, Genre::Pop, Genre::RnB, Genre::LoFi, Genre::Ballad, Genre::Afrobeat}) {
        int together = 0, all = 0, kicks = 0, kicksWithBass = 0, slots = 0, taken = 0;
        for (uint32_t seed = 1; seed <= 10; ++seed) {
            const BeatPlan p = beat::compose(ask(g, seed));
            const PartPlan *k = p.find(Part::Kick), *b = p.find(Part::Bass);
            CHECK(k && b);
            if (!k || !b) continue;
            const int near = 60;  // un dieciseisavo de negra
            for (size_t i = 0; i < p.sections.size(); ++i) {
                if (p.sections[i].kind != SectionKind::Chorus) continue;
                auto kickAt = [&](int t) {
                    return t % p.barTicks() < near || std::any_of(k->notes[i].begin(), k->notes[i].end(), [&](const Note& x) { return std::abs(x.start - t) <= near; });
                };
                for (int t = 0; t < p.sections[i].bars * p.barTicks(); t += 240) ++slots, taken += kickAt(t);
                for (const Note& n : b->notes[i])
                    if (n.length >= 400) ++all, together += kickAt(n.start);
                for (const Note& x : k->notes[i]) {
                    if (x.velocity < 90) continue;
                    ++kicks;
                    kicksWithBass += std::any_of(b->notes[i].begin(), b->notes[i].end(), [&](const Note& n) { return n.start <= x.start + near && n.start + n.length > x.start; });
                }
            }
        }
        const double a = double(together) / std::max(1, all), chance = double(taken) / std::max(1, slots), c = double(kicksWithBass) / std::max(1, kicks);
        std::printf("  %-9s %3.0f %% del bajo con bombo (al azar, %2.0f %%), %3.0f %% de los bombos con bajo\n", genreKey(g), a * 100, chance * 100, c * 100);
        // En el afrobeat el bajo de tronco contesta entre los bombos: ahi solo se pide que no los deje solos.
        CHECK(c >= 0.7 && (g == Genre::Afrobeat || (a >= 0.5 && a >= 1.6 * chance)));
    }
}

// Lo que distingue cada genero, comprobado en las notas.
TEST(beat_cada_genero_su_ritmo) {
    auto stepsOf = [](const BeatPlan& p, Part part, int pitch) {
        std::vector<int> hist(size_t(p.barTicks() / 240), 0);
        const PartPlan* x = p.find(part);
        for (size_t i = 0; x && i < p.sections.size(); ++i)
            if (p.sections[i].kind == SectionKind::Chorus)
                for (const Note& n : x->notes[i])
                    if ((pitch < 0 || n.pitch == pitch) && n.velocity > 70) ++hist[size_t(((n.start + 60) % p.barTicks()) / 240)];
        return hist;
    };
    for (uint32_t seed = 1; seed <= 5; ++seed) {
        // Trap: la caja en el tres (medio tiempo). Drill: en el tres y, el segundo compas, en el cuatro.
        std::vector<int> h = stepsOf(beat::compose(ask(Genre::Trap, seed)), Part::Snare, 38);
        CHECK(h[8] > 0 && h[4] == 0 && h[12] == 0);
        h = stepsOf(beat::compose(ask(Genre::Drill, seed)), Part::Snare, 38);
        CHECK(h[8] > 0 && h[12] > 0 && h[4] == 0);
        // Reggaeton, perreo y dembow: bombo a negras y caja en 3-6-11-14.
        for (Genre g : {Genre::Reggaeton, Genre::Perreo, Genre::Dembow}) {
            const BeatPlan p = beat::compose(ask(g, seed));
            h = stepsOf(p, Part::Snare, 38);
            CHECK(h[3] > 0 && h[6] > 0 && h[11] > 0 && h[14] > 0 && h[0] == 0 && h[8] == 0);
            h = stepsOf(p, Part::Kick, 36);
            CHECK(h[0] > 0 && h[8] > 0);
        }
        // House: bombo a negras, palmas en el dos y el cuatro, charles abierto a contratiempo.
        const BeatPlan house = beat::compose(ask(Genre::House, seed));
        h = stepsOf(house, Part::Kick, 36);
        CHECK(h[0] > 0 && h[4] == h[8] && h[4] > 0 && h[12] > 0 && h[2] == 0);
        h = stepsOf(house, Part::Hats, 46);
        CHECK(h[2] > 0 && h[6] > 0 && h[0] == 0);
        // Boom bap, pop y lo-fi: caja en el dos y el cuatro.
        for (Genre g : {Genre::BoomBap, Genre::Pop, Genre::LoFi}) {
            h = stepsOf(beat::compose(ask(g, seed)), Part::Snare, 38);
            CHECK(h[4] > 0 && h[12] > 0 && h[0] == 0 && h[8] == 0);
        }
        // Corrido: tres por cuatro, sin bateria, con bajo en el uno.
        const BeatPlan co = beat::compose(ask(Genre::Corrido, seed));
        CHECK(co.num == 3 && !co.find(Part::Kick) && !co.find(Part::Snare) && !co.find(Part::Hats));
        h = stepsOf(co, Part::Bass, -1);
        CHECK(h[0] > 0);
    }
}

// Sin bateria, la forma del corrido la hacen quien entra y quien calla.
TEST(beat_corrido_quien_entra_y_quien_calla) {
    int stops = 0, choruses = 0;
    for (uint32_t seed = 1; seed <= 12; ++seed) {
        BeatRequest r = ask(Genre::Corrido, seed);
        r.want = {Sound::Requinto, Sound::Charcheta};
        const BeatPlan p = beat::compose(r);
        const PartPlan *brass = p.find(Part::Chords), *guitar = p.find(Part::Arp), *lead = p.find(Part::Lead);
        CHECK(brass && guitar && lead);
        if (!brass || !guitar || !lead) continue;
        const int bar = p.barTicks();
        auto count = [&](const PartPlan& x, size_t i, int from, int to) {
            return std::count_if(x.notes[i].begin(), x.notes[i].end(), [&](const auto& n) { return n.start >= from && n.start < to; });
        };
        for (size_t i = 0; i < p.sections.size(); ++i) {
            const SectionPlan& s = p.sections[i];
            const int half = s.bars / 2 * bar, end = s.bars * bar;
            // El primer verso (y el puente, que es el solo) empieza sin la charcheta y ella entra a la mitad.
            if ((s.kind == SectionKind::Verse && s.nth == 0) || s.kind == SectionKind::Bridge)
                CHECK(count(*brass, i, 0, half - 60) == 0 && count(*brass, i, half - 60, end) > 0 && count(*guitar, i, 0, half) > 0);
            if (i + 1 >= p.sections.size() || p.sections[i + 1].kind != SectionKind::Chorus) continue;
            ++choruses;
            if (s.cut == 0) continue;
            ++stops;
            // Calla el grupo, pero no hay silencio: el requinto se mueve hasta el estribillo, con notas en cada pulso.
            for (int q = end - s.cut; q < end; q += kTicksPerBeat) CHECK(count(*lead, i, q - 60, q + kTicksPerBeat - 60) > 0);
            for (const PartPlan& x : p.parts) {
                if (x.part == Part::Lead || x.part == Part::Fx) continue;
                for (const auto& n : x.notes[i]) CHECK(n.start + n.length <= end - s.cut + 60);
            }
        }
    }
    std::printf("  remates antes del estribillo: %d de %d\n", stops, choruses);
    CHECK(stops * 2 > choruses && stops < choruses);
}

// La cancion se mueve: las secciones no son la misma copiada, el estribillo lleva mas y el verso deja sitio a la voz.
TEST(beat_forma_con_contraste) {
    for (Genre g : allGenres())
        for (uint32_t seed = 1; seed <= 6; ++seed) {
            const BeatPlan p = beat::compose(ask(g, seed));
            CHECK(p.sections.size() >= 4);
            int bar = 0;
            for (const SectionPlan& s : p.sections) {
                CHECK(s.firstBar == bar && s.bars >= 2);
                bar += s.bars;
            }
            auto density = [&](size_t i, bool melody) {
                double n = 0;
                for (const PartPlan& x : p.parts)
                    if (!melody || x.part == Part::Lead || x.part == Part::Counter) n += double(x.notes[i].size());
                return n / p.sections[i].bars;
            };
            double verse = -1, chorus = 0, verseMel = -1, chorusMel = 0;
            for (size_t i = 0; i < p.sections.size(); ++i) {
                if (p.sections[i].kind == SectionKind::Verse && verse < 0) verse = density(i, false), verseMel = density(i, true);
                if (p.sections[i].kind == SectionKind::Chorus) chorus = std::max(chorus, density(i, false)), chorusMel = std::max(chorusMel, density(i, true));
            }
            if (verse >= 0 && !(chorus > verse && chorusMel > verseMel)) std::printf("  %s %u: verso %.1f/%.1f, estribillo %.1f/%.1f notas por compas\n", genreKey(g), seed, verse, verseMel, chorus, chorusMel);
            CHECK(verse < 0 || (chorus > verse && chorusMel > verseMel));
        }
}

TEST(beat_duracion_y_partes_pedidas) {
    for (Genre g : allGenres())
        for (double sec : {45.0, 90.0, 150.0, 210.0}) {
            BeatRequest r = ask(g, 3);
            r.seconds = sec;
            const BeatPlan p = beat::compose(r);
            const double bar = p.seconds() / p.bars();
            if (std::fabs(p.seconds() - sec) > std::max(8.0, 3 * bar)) std::printf("  %s pide %.0f s y salen %.0f\n", genreKey(g), sec, p.seconds());
            CHECK(std::fabs(p.seconds() - sec) <= std::max(8.0, 3 * bar));
        }
    BeatRequest r = parseRequest("reggaeton con intro, verso, estribillo, puente, estribillo y final").request;
    const BeatPlan p = beat::compose(r);
    CHECK(p.sections.size() == 6);
    if (p.sections.size() == 6) CHECK(p.sections[3].kind == SectionKind::Bridge && p.sections[5].kind == SectionKind::Outro);
    r = parseRequest("trap de 16 compases").request;
    CHECK(beat::compose(r).bars() == 16);
    // Lo corto sale tal cual: ocho compases son ocho, no doce con intro y final.
    for (const char* text : {"trap de 8 compases", "house de 4 compases", "corrido de 6 compases", "balada de 8 compases"}) {
        r = parseRequest(text).request;
        CHECK(beat::compose(r).bars() == r.bars);
    }
    CHECK(beat::compose(parseRequest("trap de 8 compases con intro").request).sections.front().kind == SectionKind::Intro);
    // "Que empiece por el estribillo" es que lo primero que suena es el estribillo; con intro, solo si se pide.
    auto first = [](const char* text, size_t n) { return beat::compose(parseRequest(text, nullptr, 2).request).sections[n].kind; };
    for (const char* g : {"trap", "reggaetón", "balada", "corrido", "house"}) {
        CHECK(first((std::string(g) + " que empiece por el estribillo").c_str(), 0) == SectionKind::Chorus);
        CHECK(first((std::string(g) + " con intro, que empiece por el estribillo").c_str(), 0) == SectionKind::Intro);
        CHECK(first((std::string(g) + " con intro, que empiece por el estribillo").c_str(), 1) == SectionKind::Chorus);
    }
}

// El asistente atiende muchas cosas: a la instrumental solo le llega lo que es suyo.
TEST(beat_frases_del_asistente) {
    for (const char* text : {"trap oscuro a 140 en fa menor con campanas y 808 que haga glide, dos minutos y medio", "hazme un reggaetón romántico de los 2000 con guitarra",
                             "quiero una base de drill agresivo sin melodía", "una instrumental triste para cantar encima", "trap con zanfona", "algo tipo Bad Bunny",
                             "hazme tres opciones de trap", "un loop de house de 8 compases", "un trap con acordes tristes", "una bachata romántica", "crea un beat", "hazme una instrumental",
                             "quiero un beat para rapear", "¿me haces un trap oscuro?"}) {
        if (!isForBeat(text)) std::printf("  no la coge: %s\n", text);
        CHECK(isForBeat(text));
    }
    const char* const others[] = {"hazme una batería de trap", "crea acordes de pop", "compón una melodía de reggaetón", "haz una línea de bajo de trap", "sube la voz 2 dB", "baja la voz",
                                  "silencia la batería", "ponle reverb a la voz", "masteriza para Spotify", "exporta en mp3", "exporta el trap", "pon el tempo a 140", "pon la tonalidad en sol menor",
                                  "empieza un proyecto de trap", "deshaz", "duplica la pista", "graba la voz", "sube la melodía 2 dB", "hola", "¿qué es un trap?", "exporta la instrumental", "borra la instrumental",
                                  "hazme una canción", "me gusta, guárdala"};
    const BeatRequest now = parseRequest("trap oscuro con piano").request;
    for (const char* text : others) {
        if (isForBeat(text) || isForBeat(text, &now)) std::printf("  la coge y no es suya: %s\n", text);
        CHECK(!isForBeat(text) && !isForBeat(text, &now));
    }
    for (const char* text : {"más triste", "otra parecida", "sin piano", "cambia solo la melodía", "más rápida y con más bajo", "la misma en drill", "ahora en sol menor", "hazme un house", "más larga", "cámbiala a house", "ponla en la menor", "no me gusta, hazme otra",
                             "hazla en drill"}) {
        if (!isForBeat(text, &now)) std::printf("  no la coge: %s\n", text);
        CHECK(isForBeat(text, &now));
    }
    CHECK(!isForBeat("más triste") && !isForBeat("sin piano"));  // sin ninguna que cambiar, no es para ella
}

// Un bucle: una vuelta sola, del largo pedido, que se puede repetir sin que se note la costura.
TEST(beat_bucles) {
    const ParsedRequest q = parseRequest("un loop de drill de 8 compases en do menor");
    CHECK(q.request.loop && q.request.genre == Genre::Drill && q.request.bars == 8 && q.notUnderstood.empty());
    CHECK(parseRequest("hazme un bucle de reggaetón").request.loop);
    CHECK(!parseRequest("trap con un loop de guitarra").request.loop && has(parseRequest("trap con un loop de guitarra").request.want, Sound::NylonGuitar));
    for (Genre g : allGenres())
        for (int bars : {0, 4, 8, 16}) {
            BeatRequest r = ask(g, 5);
            r.loop = true;
            r.bars = bars;
            const BeatPlan p = beat::compose(r);
            CHECK(p.sections.size() == 1 && p.bars() == (bars ? bars : 8) && !p.find(Part::Fx));
            // La vuelta de acordes cabe entera y ninguna nota se sale del bucle.
            int round = 0;
            for (int t : p.chordTicks) round += t;
            CHECK(round <= p.bars() * p.barTicks());
            for (const PartPlan& x : p.parts)
                for (const auto& n : x.notes[0]) CHECK(n.start >= 0 && n.start + n.length <= p.bars() * p.barTicks());
        }
    // Se guarda en la receta, y "la cancion entera" la hace larga con la misma idea.
    BeatRequest back;
    CHECK(requestFromText(requestToText(q.request), back) && back == q.request);
    const ParsedRequest whole = parseRequest("ahora hazla entera", &q.request);
    CHECK(whole.kind == RequestKind::Change && !whole.request.loop && whole.request.bars == 0);
    const BeatPlan a = beat::compose(q.request), b = beat::compose(whole.request);
    CHECK(b.sections.size() >= 5 && b.idea == a.idea && b.chords == a.chords && b.bpm == a.bpm);
}

TEST(beat_lo_que_se_quita_no_suena) {
    for (Genre g : allGenres()) {
        BeatRequest r = ask(g, 4);
        r.noMelody = true;
        BeatPlan p = beat::compose(r);
        for (Part x : {Part::Lead, Part::Counter, Part::Chords, Part::Pad, Part::Arp}) CHECK(!p.find(x));
        r = ask(g, 4);
        r.noDrums = true;
        p = beat::compose(r);
        for (Part x : {Part::Kick, Part::Snare, Part::Hats, Part::Perc}) CHECK(!p.find(x));
        r = ask(g, 4);
        r.noBass = true;
        CHECK(!beat::compose(r).find(Part::Bass));
        r = ask(g, 4);
        r.avoid = {Sound::Piano, Sound::Flute, Sound::Bell};
        for (const PartPlan& x : beat::compose(r).parts) CHECK(x.preset.rfind("piano_", 0) != 0 || x.preset.rfind("piano_electrico", 0) == 0);
        for (const PartPlan& x : beat::compose(r).parts) CHECK(x.preset.rfind("flauta", 0) != 0 && x.preset.rfind("campana", 0) != 0);
    }
}

// Todo instrumento que se puede pedir suena (o se dice que no cabe).
TEST(beat_lo_que_se_pide_suena) {
    for (Genre g : {Genre::Trap, Genre::Perreo, Genre::Corrido, Genre::House, Genre::Ballad})
        for (int s = 0; s < int(Sound::Count); ++s) {
            BeatRequest r = ask(g, 9);
            r.want = {Sound(s)};
            const BeatPlan p = beat::compose(r);
            bool there = has(p.missing, Sound(s));
            const std::vector<int> pieces = piecesOf(Sound(s));
            for (const PartPlan& x : p.parts) {
                if (pieces.empty()) there = there || (noteCount(&x) > 0 && soundOfPreset(x.preset.c_str()) == Sound(s));
                else
                    for (const auto& v : x.notes)
                        there = there || std::any_of(v.begin(), v.end(), [&](const Note& n) { return std::find(pieces.begin(), pieces.end(), n.pitch) != pieces.end(); });
            }
            if (!there) std::printf("  %s con %s: no aparece\n", genreKey(g), soundName(Sound(s)));
            CHECK(there);
        }
}

// El nombre que se ensena no miente: si nombra un instrumento, ese instrumento suena.
TEST(beat_el_nombre_dice_lo_que_suena) {
    int own = 0, all = 0;
    for (Genre g : allGenres())
        for (int s = -1; s < int(Sound::Count); ++s)
            for (uint32_t seed : {3u, 8u, 21u}) {
                BeatRequest r = ask(g, seed);
                if (s >= 0) r.want = {Sound(s)};
                r.noMelody = seed == 21 && s % 3 == 0;
                const BeatPlan p = beat::compose(r);
                CHECK(!p.title.empty() && p.describe().find(p.title) != std::string::npos);
                if (p.title == p.idea) {
                    for (Sound w : parseRequest(p.title, nullptr, 1).request.want) {
                        const bool heard = std::any_of(p.parts.begin(), p.parts.end(), [&](const PartPlan& x) { return sameFamily(w, soundOfPreset(x.preset.c_str())); });
                        if (!heard) std::printf("  %s: «%s» sin %s\n", genreKey(g), p.title.c_str(), soundName(w));
                        CHECK(heard);
                    }
                } else {  // "Acordeón y arpa": sonidos de la propia idea, y el primero es el de la melodia si la hay
                    const PartPlan* lead = p.find(Part::Lead);
                    const bool starts = std::any_of(p.parts.begin(), p.parts.end(), [&](const PartPlan& x) {
                        const InstrumentPreset* q = findInstrumentPreset(x.preset);
                        return q && p.title.rfind(q->name, 0) == 0 && (!lead || &x == lead);
                    });
                    if (!starts || s < 0) std::printf("  %s (%d, %u): «%s» en «%s»\n", genreKey(g), s, seed, p.title.c_str(), p.idea.c_str());
                    CHECK(starts || p.title == "Solo batería");
                    if (s < 0 && !r.noMelody) CHECK(false);  // sin pedir nada, la paleta va entera y su nombre vale
                }
                ++all, own += p.title == p.idea;
            }
    std::printf("  %d de %d ideas llevan el nombre de su paleta\n", own, all);
}

// Varias propuestas: cambian la idea (sonidos, acordes, ritmo y melodia), no dos notas.
TEST(beat_propuestas_distintas) {
    for (Genre g : allGenres()) {
        const std::vector<BeatRequest> v = proposals(ask(g, 11), 3);
        CHECK(v.size() == 3);
        std::vector<BeatPlan> p;
        for (const BeatRequest& r : v) p.push_back(beat::compose(r));
        for (size_t a = 0; a < p.size(); ++a)
            for (size_t b = a + 1; b < p.size(); ++b) {
                CHECK(p[a].idea != p[b].idea || !(p[a].chords == p[b].chords));
                CHECK(!samePart(p[a], p[b], Part::Lead));
                // La melodia, en grados desde la tonica, tampoco es la misma transportada.
                const PartPlan *x = p[a].find(Part::Lead), *y = p[b].find(Part::Lead);
                if (!x || !y) continue;
                std::vector<int> da, dbv;
                for (const auto& s : x->notes) for (const Note& n : s) da.push_back(n.pitch - p[a].key);
                for (const auto& s : y->notes) for (const Note& n : s) dbv.push_back(n.pitch - p[b].key);
                CHECK(da != dbv);
            }
    }
}

TEST(beat_compone_rapido) {
    double worst = 0;
    for (Genre g : allGenres()) {
        const auto t0 = std::chrono::steady_clock::now();
        const BeatPlan p = beat::compose(ask(g, 21));
        worst = std::max(worst, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        CHECK(!p.parts.empty() && !p.describe().empty() && !p.chordsText().empty());
    }
    std::printf("  componer: %.1f ms el genero mas lento\n", worst * 1000);
    CHECK(worst < 2.0);
}

// ---- En el proyecto ----
namespace {
BeatBuild quick(const BeatRequest& r) {
    BuildOptions o;
    o.balance = o.master = false;
    return build(r, o);
}
// Contenido entero como texto: es lo que se guarda, asi que dos iguales son iguales de verdad.
std::string dump(const Project& p) {   // sin la hora de guardado, que cambia sola entre una y otra
    static const MediaPool none;
    std::string s = serializeProject(p, none, fs::path("."));
    if (const size_t at = s.find("\"savedAt\""); at != std::string::npos) s.erase(at, s.find('"', s.find('"', at + 9) + 1) - at);
    return s;
}
std::string dump(const Track& t) {
    Project p;
    p.id = p.createdAt = "x";
    p.tracks.push_back(t);
    return dump(p);
}
size_t allNotes(const Project& p) {
    size_t n = 0;
    for (const Track& t : p.tracks)
        for (const Clip& c : t.clips) n += c.notes.size();
    return n;
}
}  // namespace

TEST(beat_entra_como_pistas_normales) {
    const BeatBuild b = quick(parseRequest("trap oscuro a 140 en fa menor").request);
    CHECK(b.ok);
    Project p;
    p.bpm = 100;
    Track& voz = edit::addInstrumentTrack(p, "Mi pista", InstrumentType::Synth);
    edit::addMidiClip(p, voz.id, 0, 96000, "Mío");
    const std::string mine = voz.id;
    ApplyOptions o;
    o.at = 150000;  // en medio de un compas
    ApplyResult r;
    std::string err;
    CHECK(apply(p, b, o, r, err));
    CHECK(p.bpm == 140 && p.timeSigNum == 4 && p.key == "Fm");
    CHECK(mentions(r.notes, "tempo"));  // habia otra pista con contenido: se avisa
    CHECK(p.findTrack(mine) && p.tracks[0].id == mine);
    CHECK(r.added == int(b.project.tracks.size()) && r.replaced == 0);
    CHECK(p.tracks.size() == 1 + b.project.tracks.size());
    // Empieza al principio de un compas.
    const double bar = p.samplesPerBar();
    int64_t first = INT64_MAX;
    for (const Track& t : p.tracks)
        if (t.id != mine)
            for (const Clip& c : t.clips) first = std::min(first, c.start);
    CHECK(std::fabs(std::fmod(double(first) + 0.5, bar) - 0.5) < 1.5);
    // Pistas de instrumento con clips con nombre, efectos, envios, automatizacion y marcadores.
    size_t sends = 0, autos = 0;
    for (const Track& t : p.tracks) {
        if (t.id == mine) continue;
        CHECK(t.isInstrument() && !t.clips.empty() && !t.inserts.empty());
        sends += t.sends.size();
        autos += t.paramAuto.size() + (t.volumeAuto.empty() ? 0 : 1);
        for (const Send& s : t.sends) CHECK(p.findBus(s.busId) != nullptr);
        if (!t.outputBus.empty()) CHECK(p.findBus(t.outputBus) != nullptr);
        for (const Effect& e : t.inserts)
            if (!e.sidechain.empty()) CHECK(p.findTrack(e.sidechain) != nullptr);
        for (const ParamLane& l : t.paramAuto)
            if (l.target.rfind("fx/", 0) == 0) CHECK(std::any_of(t.inserts.begin(), t.inserts.end(), [&](const Effect& e) { return l.target.find(e.id) != std::string::npos; }));
    }
    CHECK(sends >= 4 && autos >= 1);
    CHECK(p.markers.size() == b.plan.sections.size());
    CHECK(!p.beat.empty() && p.beat.tracks.size() == b.project.tracks.size());
    // Ningun identificador repetido.
    std::set<std::string> ids;
    for (const Track& t : p.tracks) {
        CHECK(ids.insert(t.id).second);
        for (const Clip& c : t.clips) CHECK(ids.insert(c.id).second);
        for (const Effect& e : t.inserts) CHECK(ids.insert(e.id).second);
    }
    for (const Bus& x : p.buses) CHECK(ids.insert(x.id).second);
    BeatRequest back;
    CHECK(currentRequest(p, back) && back == b.plan.request);
}

TEST(beat_deshacer_de_un_paso) {
    Project p;
    edit::addMidiClip(p, edit::addInstrumentTrack(p, "Mía", InstrumentType::Synth).id, 0, 48000);
    const Project before = p;
    History h;
    const BeatBuild b = quick(ask(Genre::Reggaeton, 5));
    h.push(p, "Crear instrumental");
    ApplyResult r;
    std::string err;
    CHECK(apply(p, b, {}, r, err));
    CHECK(p.tracks.size() > before.tracks.size());
    const Project after = p;
    CHECK(h.undoCount() == 1 && h.undo(p));
    CHECK(dump(p) == dump(before) && p.beat.empty());
    CHECK(h.redo(p));
    CHECK(dump(p) == dump(after) && p.beat == after.beat);
}

// Pedir otra la cambia en su sitio: no se acumulan pistas, buses ni marcadores, y lo de la persona no se toca.
TEST(beat_otra_sustituye) {
    Project p;
    const std::string mine = edit::addInstrumentTrack(p, "Mía", InstrumentType::Synth).id;
    edit::addMidiClip(p, mine, 0, 48000);
    const Track saved = *p.findTrack(mine);
    ApplyResult r;
    std::string err;
    const BeatBuild a = quick(ask(Genre::Trap, 5));
    CHECK(apply(p, a, {}, r, err));
    p.markers.push_back({newId(), "Mi marca", 1234});
    const BeatBuild b = quick(ask(Genre::House, 6));
    CHECK(apply(p, b, {}, r, err));
    CHECK(p.tracks.size() == 1 + b.project.tracks.size());
    CHECK(p.buses.size() <= b.project.buses.size() + 1);
    CHECK(p.markers.size() == 1 + b.plan.sections.size());
    CHECK(std::any_of(p.markers.begin(), p.markers.end(), [](const Marker& m) { return m.name == "Mi marca"; }));
    CHECK(dump(*p.findTrack(mine)) == dump(saved));
    CHECK(allNotes(p) == allNotes(b.project));
    CHECK(p.bpm == b.plan.bpm);
}

// "Cambia solo la melodia": esa pista cambia de notas; las demas siguen como la persona las dejo.
TEST(beat_cambio_parcial_respeta_retoques) {
    const BeatBuild a = quick(parseRequest("trap oscuro a 140 en fa menor").request);
    Project p;
    ApplyResult r;
    std::string err;
    CHECK(apply(p, a, {}, r, err));
    auto id = [&](const Project& q, const char* part) {
        for (const auto& [k, v] : q.beat.tracks)
            if (k == part) return v;
        return std::string();
    };
    // Retoques a mano: una nota del bajo, el fader de la caja y el de la melodia.
    Track* bass = p.findTrack(id(p, "bajo"));
    bass->clips[0].notes[0].pitch += 2;
    p.findTrack(id(p, "caja"))->volumeDb = -11.5f;
    p.findTrack(id(p, "melodia"))->volumeDb = -3.25f;
    const Track bassBefore = *bass, snareBefore = *p.findTrack(id(p, "caja"));
    const Track leadBefore = *p.findTrack(id(p, "melodia"));
    BeatRequest now;
    CHECK(currentRequest(p, now));
    const ParsedRequest q = parseRequest("cambia solo la melodía", &now, 33);
    ApplyOptions o;
    o.only = changedParts(now, q.request);
    const BeatBuild b = quick(q.request);
    const size_t tracks = p.tracks.size();
    CHECK(apply(p, b, o, r, err));
    CHECK(p.tracks.size() == tracks);
    CHECK(dump(*p.findTrack(id(p, "bajo"))) == dump(bassBefore));
    CHECK(dump(*p.findTrack(id(p, "caja"))) == dump(snareBefore));
    const Track& lead = *p.findTrack(id(p, "melodia"));
    Track same = leadBefore;
    same.clips = lead.clips;
    CHECK(lead.volumeDb == -3.25f && dump(lead) == dump(same));  // solo han cambiado los clips
    CHECK(dump(lead) != dump(leadBefore));
    CHECK(currentRequest(p, now) && now == b.plan.request);
}

// Lo que la persona cambia en la mezcla sigue ahí al pedir cambios, como diferencia con lo que pone el programa.
TEST(beat_los_cambios_respetan_la_mezcla_de_la_persona) {
    const auto id = [](const Project& q, const char* part) {
        for (const auto& [k, v] : q.beat.tracks)
            if (k == part) return v;
        return std::string();
    };
    const auto track = [&](Project& q, const char* part) -> Track& { return *q.findTrack(id(q, part)); };
    const auto bus = [](Project& q, const char* name) -> Bus& { return *std::find_if(q.buses.begin(), q.buses.end(), [&](const Bus& b) { return b.name == name; }); };
    // Como build() pero sin medir: los faders se ponen a mano, distintos en cada una, como saldrían de medirla.
    const auto made = [](const BeatRequest& r, float from) {
        BeatBuild b = quick(r);
        for (size_t k = 0; k < b.project.tracks.size(); ++k) b.project.tracks[k].volumeDb = from - 0.5f * float(k);
        return b;
    };
    const auto fader = [](const BeatBuild& b, const char* part) {
        for (size_t k = 0; k < b.plan.parts.size(); ++k)
            if (std::string(partKey(b.plan.parts[k].part)) == part) return b.project.tracks[k].volumeDb;
        return -999.0f;
    };
    const BeatBuild a = made(parseRequest("trap oscuro a 140 en fa menor", nullptr, 7).request, -6);
    Project start;
    ApplyResult r;
    std::string err;
    CHECK(apply(start, a, {}, r, err));
    const float padPan = track(start, "colchon").pan;
    Project touched = start;
    track(touched, "melodia").volumeDb += 3;
    track(touched, "charles").volumeDb -= 4;
    track(touched, "colchon").pan = padPan - 0.5f;
    track(touched, "percusion").mute = true;
    track(touched, "bajo").name = "Mi 808";
    edit::addEffect(track(touched, "melodia").inserts, FxType::Delay);
    const std::string delay = track(touched, "melodia").inserts.back().id;
    track(touched, "caja").inserts.clear();
    Track& arp = track(touched, "arpegio");
    CHECK(arp.sends.size() == 2);
    const std::string reverb = arp.sends[0].busId;
    arp.sends[0].levelDb += 5;
    arp.sends.pop_back();
    track(touched, "colchon").inserts[0].params[fxp::EqHsG] = 6;
    bus(touched, "Batería").volumeDb -= 2;
    edit::addEffect(bus(touched, "Música").inserts, FxType::Compressor);
    CHECK(edit::removeTrack(touched, id(touched, "contramelodia")));
    BeatRequest now;
    CHECK(currentRequest(touched, now));
    for (const char* text : {"hazlo un poco más lento", "que dure 3 minutos", "más oscura", "más aguda", "pásala a drill"}) {
        Project p = touched;
        const BeatRequest next = parseRequest(text, &now, 11).request;
        const BeatBuild b = made(next, -9);
        CHECK(apply(p, b, {}, r, err));
        const bool same = std::string(text) != "pásala a drill";   // con los mismos instrumentos
        const auto near = [&](float x, float y) { return std::fabs(x - y) < 0.02f; };
        const bool ok = near(track(p, "melodia").volumeDb, fader(b, "melodia") + 3) && near(track(p, "charles").volumeDb, fader(b, "charles") - 4) && near(track(p, "bombo").volumeDb, fader(b, "bombo"));
        if (!ok) std::printf("  «%s»: melodía %.1f (la mide a %.1f)\n", text, double(track(p, "melodia").volumeDb), double(fader(b, "melodia")));
        CHECK(ok);
        CHECK(near(track(p, "colchon").pan, padPan - 0.5f));
        CHECK(track(p, "percusion").mute && track(p, "bajo").name == "Mi 808");
        CHECK(std::any_of(track(p, "melodia").inserts.begin(), track(p, "melodia").inserts.end(), [&](const Effect& e) { return e.id == delay; }));
        CHECK(track(p, "caja").inserts.empty());
        CHECK(track(p, "colchon").inserts[0].params[fxp::EqHsG] == 6);
        CHECK(near(bus(p, "Batería").volumeDb, -2) && bus(p, "Música").inserts.size() >= bus(touched, "Música").inserts.size());
        if (same) {
            const Track& t = track(p, "arpegio");
            CHECK(t.sends.size() == 1 && t.sends[0].busId == reverb && near(t.sends[0].levelDb, track(start, "arpegio").sends[0].levelDb + 5));
            CHECK(!p.findTrack(id(p, "contramelodia")));   // la borró: no vuelve
        }
        // Lo demás es lo del programa: los efectos y su automatización siguen enlazados.
        for (const Track& t : p.tracks)
            for (const ParamLane& l : t.paramAuto)
                if (l.target.rfind("fx/", 0) == 0) CHECK(std::any_of(t.inserts.begin(), t.inserts.end(), [&](const Effect& e) { return l.target.find(e.id) != std::string::npos; }));
        // Y en el siguiente cambio tampoco se pierde ni se suma dos veces.
        BeatRequest again;
        CHECK(currentRequest(p, again) && again == b.plan.request);
        const BeatBuild c = made(parseRequest("más rápida", &again, 12).request, -7);
        CHECK(apply(p, c, {}, r, err));
        CHECK(near(track(p, "melodia").volumeDb, fader(c, "melodia") + 3) && near(track(p, "charles").volumeDb, fader(c, "charles") - 4));
        if (same) CHECK(!p.findTrack(id(p, "contramelodia")));   // ni a la segunda
    }
    // Un cambio de una sola parte: la que cambia de sonido también se queda con lo suyo.
    {
        Project p = touched;
        const ParsedRequest q = parseRequest("sin campanas, con guitarra", &now, 11);
        ApplyOptions o;
        o.only = changedParts(now, q.request);
        CHECK(!o.only.empty());
        const BeatBuild b = made(q.request, -9);
        CHECK(apply(p, b, o, r, err));
        CHECK(std::fabs(track(p, "melodia").volumeDb - (fader(b, "melodia") + 3)) < 0.02f && dump(track(p, "charles")) == dump(track(touched, "charles")));
    }
    // Una instrumental de antes no tiene apuntados sus faders: con los mismos sonidos se queda el que hay.
    {
        Project p = touched;
        BeatRequest old = now;
        old.faders = {};
        p.beat.recipe = requestToText(old);
        CHECK(p.beat.recipe.find("faders") == std::string::npos);
        const BeatBuild b = made(parseRequest("hazlo un poco más lento", &old, 11).request, -9);
        CHECK(apply(p, b, {}, r, err));
        for (const char* part : {"melodia", "charles", "bombo"}) CHECK(std::fabs(track(p, part).volumeDb - track(touched, part).volumeDb) < 0.02f);
    }
    // Otra idea empieza de cero.
    {
        Project p = touched;
        const BeatBuild b = made(parseRequest("hazme un trap triste", nullptr, 99).request, -9);
        CHECK(apply(p, b, {}, r, err));
        CHECK(track(p, "melodia").volumeDb == fader(b, "melodia") && track(p, "bajo").name != "Mi 808" && p.findTrack(id(p, "contramelodia")));
    }
}

// Se quita, se repite o se mueve una parte con las herramientas de la canción y después se le piden cambios: van sobre las partes que hay, y todas las pistas
// siguen casando. Antes, «cambia solo la batería» volvía con el verso quitado y se descuadraba.
TEST(beat_los_cambios_van_sobre_las_partes_que_hay) {
    for (const char* text : {"trap triste a 140 con puente", "reggaeton a 92", "boom bap a 90", "corrido tumbado a 130"}) {
        const BeatBuild a = quick(parseRequest(text, nullptr, 7).request);
        Project start;
        ApplyResult r;
        std::string err;
        CHECK(apply(start, a, {}, r, err));
        CHECK(!formChanged(start));
        const double bar = start.samplesPerBar();
        const auto& s = a.plan.sections;
        const auto at = [&](size_t k) { return int64_t(std::llround(s[k].firstBar * bar)); };
        const size_t mid = s.size() / 2;
        const int64_t from = at(mid), to = from + int64_t(std::llround(s[mid].bars * bar));
        for (int how = 0; how < 5; ++how) {
            Project p = start;
            if (how == 0) CHECK(edit::deleteTime(p, from, to));
            if (how == 1) CHECK(!edit::duplicateTime(p, from, to, to).empty());
            if (how == 2) CHECK(edit::moveTime(p, from, to, at(1)) || mid == 1);
            if (how == 3) CHECK(edit::deleteTime(p, 0, at(1)));                             // sin intro
            if (how == 4) CHECK(edit::insertTime(p, 0, int64_t(std::llround(4 * bar))));   // y con cuatro compases de silencio delante
            BeatRequest now;
            CHECK(currentRequest(p, now));
            CHECK(formChanged(p) == (how != 4 && !(how == 2 && mid == 1)));
            const BeatPlan plan = beat::compose(now);
            const int bars = a.plan.bars() + (how == 0 ? -s[mid].bars : how == 1 ? s[mid].bars : how == 3 ? -s[0].bars : 0);
            CHECK(plan.bars() == bars);
            const int64_t first = how == 4 ? int64_t(std::llround(4 * bar)) : 0;
            // Cada pista llega hasta donde llega su parte, y ninguna se sale.
            const auto fits = [&](const Project& q, const BeatPlan& now) {
                for (const auto& [part, id] : q.beat.tracks) {
                    const Track* t = q.findTrack(id);
                    const PartPlan* x = nullptr;
                    for (const PartPlan& y : now.parts)
                        if (part == partKey(y.part)) x = &y;
                    if (!t || !x) return false;
                    for (size_t k = 0; k < now.sections.size(); ++k) {
                        const int64_t a = first + int64_t(std::llround(now.sections[k].firstBar * bar)), b = a + int64_t(std::llround(now.sections[k].bars * bar));
                        const bool sounds = std::any_of(t->clips.begin(), t->clips.end(), [&](const Clip& c) {
                            for (const midi::AbsNote& n : midi::audibleNotes(c))
                                if (n.start >= a - 2 && n.start < b - 2) return true;
                            return false;
                        });
                        if (sounds != !x->notes[k].empty()) return false;
                    }
                }
                return true;
            };
            for (const char* change : {"cambia solo la batería", "más oscura"}) {
                Project q = p;
                const ParsedRequest c = parseRequest(change, &now, 33);
                ApplyOptions o;
                o.only = changedParts(now, c.request);
                const BeatBuild b = quick(c.request);
                CHECK(apply(q, b, o, r, err));
                BeatRequest after;
                CHECK(currentRequest(q, after) && after == b.plan.request && !formChanged(q));
                CHECK(b.plan.bars() == bars);
                if (o.only.empty()) {   // cambia entera: sus marcas son las de ahora, sin las de antes
                    CHECK(q.markers.size() == b.plan.sections.size());
                    CHECK(fits(q, b.plan));
                } else {
                    for (const auto& [part, id] : q.beat.tracks)
                        if (std::none_of(o.only.begin(), o.only.end(), [&](Part x) { return part == partKey(x); })) CHECK(dump(*q.findTrack(id)) == dump(*p.findTrack(id)));
                    int64_t end = 0;
                    for (const auto& [part, id] : q.beat.tracks)
                        for (const Clip& x : q.findTrack(id)->clips) end = std::max(end, x.end());
                    CHECK(std::llabs(end - first - int64_t(std::llround(bars * bar))) < 48000 / 20);
                }
            }
        }
    }
    // Con marcas que no son de partes, o que no caen en un compás, se queda la receta.
    Project p;
    ApplyResult r;
    std::string err;
    CHECK(apply(p, quick(parseRequest("trap a 140", nullptr, 7).request), {}, r, err));
    p.markers[1].position += 9000;
    CHECK(!formChanged(p));
    p.markers.clear();
    CHECK(!formChanged(p));
}

// «Sube el tempo a 150» con una voz grabada encima: las partes siguen en su compás, y la voz se va con la suya.
TEST(beat_cambiar_el_tempo_mueve_la_cancion_entera) {
    const BeatBuild a = quick(parseRequest("trap oscuro a 140 en fa menor", nullptr, 7).request);
    Project p;
    p.bpm = 140;
    ApplyOptions o;
    o.at = int64_t(4 * 60.0 / 140 * 4 * 48000);   // empieza en el quinto compás
    ApplyResult r;
    std::string err;
    CHECK(apply(p, a, o, r, err));
    const auto bars = [](const Project& q, int64_t pos) { return double(pos) / q.samplesPerBar(); };
    const auto voice = mediaFrom(sine(1, 48000 * 6, 48000, 220, 0.2f), "voz.wav");
    const std::string mine = edit::addTrack(p, "Voz", TrackRole::LeadVocal).id;
    const Marker hook = *std::find_if(p.markers.begin(), p.markers.end(), [](const Marker& m) { return m.name.rfind("Estribillo", 0) == 0; });
    edit::addClip(p, mine, *voice, hook.position + 1000);
    const Project was = p;
    CHECK_NEAR(bars(p, p.beat.start), 4, 1e-3);
    CHECK(retime(p, 150) && p.bpm == 150);
    CHECK_NEAR(bars(p, p.beat.start), 4, 1e-3);
    CHECK(p.markers.size() == was.markers.size() && p.tracks.size() == was.tracks.size() && allNotes(p) == allNotes(was));
    for (size_t i = 0; i < p.markers.size(); ++i) CHECK(p.markers[i].name == was.markers[i].name && std::fabs(bars(p, p.markers[i].position) - bars(was, was.markers[i].position)) < 1e-3);
    CHECK_NEAR(bars(p, p.findTrack(mine)->clips[0].start), bars(was, was.findTrack(mine)->clips[0].start), 1e-3);
    // La receta dice lo que hay: un cambio posterior cae en su sitio.
    BeatRequest now;
    CHECK(currentRequest(p, now) && now.bpm == 150 && now.heldForm);
    const BeatPlan plan = beat::compose(now);
    CHECK(plan.sections.size() == p.markers.size());
    for (size_t i = 0; i < plan.sections.size() && i < p.markers.size(); ++i) CHECK_NEAR(bars(p, p.markers[i].position) - 4, plan.sections[i].firstBar, 1e-3);
    const ParsedRequest q = parseRequest("cambia solo la melodía", &now, 5);
    ApplyOptions only;
    only.only = changedParts(now, q.request);
    CHECK(!only.only.empty() && std::find(only.only.begin(), only.only.end(), Part::Kick) == only.only.end());
    CHECK(apply(p, quick(q.request), only, r, err));
    for (const auto& [part, id] : p.beat.tracks)
        for (const Clip& c : p.findTrack(id)->clips) CHECK(std::fabs(bars(p, c.start) - std::round(bars(p, c.start))) < 1e-3);
    CHECK(!retime(p, 150) && !retime(p, 5));
    Project none;
    CHECK(!retime(none, 150));
}

// Sin tocar el tempo del proyecto, la instrumental se adapta a el.
TEST(beat_se_adapta_al_tempo_del_proyecto) {
    const BeatBuild b = quick(parseRequest("trap a 140").request);
    Project p;
    p.bpm = 120;
    p.sampleRate = 44100;
    ApplyOptions o;
    o.setTempoAndKey = false;
    ApplyResult r;
    std::string err;
    CHECK(apply(p, b, o, r, err));
    CHECK(p.bpm == 120 && p.key.empty() && r.notes.empty());
    const double beat = p.samplesPerBeat();
    // El segundo clip del bombo empieza en un compas exacto del proyecto.
    const Track* k = p.findTrack(p.beat.tracks[0].second);
    for (const Clip& c : k->clips) CHECK(std::fabs(double(c.start) / (4 * beat) - std::floor(double(c.start) / (4 * beat) + 0.5)) < 1e-3);
    // Lo que no se puede adaptar se avisa: un corrido a tres en un proyecto a cuatro y en otro tono.
    Project w;
    w.key = "Bb";
    CHECK(apply(w, quick(parseRequest("corrido tumbado en la menor").request), o, r, err));
    CHECK(r.notes.size() == 2 && mentions(r.notes, "3/4") && mentions(r.notes, "La menor") && w.key == "Bb" && w.timeSigNum == 4);
}

// La tonalidad se escribe como en la lista de la barra de arriba; si no, alli saldria vacia.
TEST(beat_tonalidad_de_la_barra) {
    static const char* bar[] = {"C", "C#", "D", "Eb", "E", "F", "G", "F#", "Ab", "A", "Bb", "B", "Cm", "C#m", "Dm", "Ebm", "Em", "Fm", "F#m", "Gm", "G#m", "Am", "Bbm", "Bm"};
    for (int k = 0; k < 12; ++k)
        for (int mode : {1, 2}) {
            BeatRequest r = ask(Genre::Pop, 1);
            r.key = k;
            r.mode = mode;
            const BeatBuild b = quick(r);
            CHECK(std::count(std::begin(bar), std::end(bar), b.project.key) == 1);
            int key = -1;
            pitch::Scale s = pitch::Scale::Chromatic;
            CHECK(pitch::parseKey(b.project.key, key, s) && key == k && s == (mode == 1 ? pitch::Scale::Major : pitch::Scale::Minor));
        }
    CHECK(quick(parseRequest("trap en fa menor").request).project.key == "Fm");
}

TEST(beat_guardar_y_abrir) {
    const BeatBuild b = quick(parseRequest("corrido tumbado con requinto y tuba").request);
    Project p;
    ApplyResult r;
    std::string err;
    CHECK(apply(p, b, {}, r, err));
    MediaPool pool;
    const auto dir = tempDir("beat");
    const std::string text = serializeProject(p, pool, dir);
    CHECK(text.find("\"version\": 6") != std::string::npos);
    Project q;
    std::vector<MediaRef> media;
    CHECK(deserializeProject(text, dir, q, media, err));
    CHECK(dump(q) == dump(p) && q.beat == p.beat);
    BeatRequest back;
    CHECK(currentRequest(q, back) && back == b.plan.request);
    // Un proyecto sin nada de esto sigue guardandose en un formato que abren las versiones anteriores.
    Project plain;
    edit::addInstrumentTrack(plain, "Sinte", InstrumentType::Synth);
    CHECK(serializeProject(plain, pool, dir).find("\"version\": 6") == std::string::npos);
}

TEST(beat_errores_claros) {
    BeatRequest r = ask(Genre::Trap, 1);
    r.noMelody = r.noDrums = r.noBass = true;
    r.avoid = {Sound::Risers};
    BeatBuild b = quick(r);
    CHECK(!b.ok && b.error.find("nada que suene") != std::string::npos);
    Project p;
    const Project before = p;
    ApplyResult out;
    std::string err;
    CHECK(!apply(p, b, {}, out, err) && !err.empty() && dump(p) == dump(before));
    BuildOptions o;
    o.sampleRate = 100;
    b = build(ask(Genre::Trap, 1), o);
    CHECK(!b.ok && !b.error.empty());
    std::atomic<bool> cancel{true};
    b = build(ask(Genre::Trap, 1), {}, &cancel);
    CHECK(!b.ok && b.error.find("cancelada") != std::string::npos);
    // Sin sitio para los buses no cambia nada.
    b = quick(ask(Genre::Trap, 1));
    for (int k = 0; k < kMaxBuses - 1; ++k) edit::addBus(p, "Bus");
    const Project full = p;
    CHECK(!apply(p, b, {}, out, err) && err.find("buses") != std::string::npos && dump(p) == dump(full));
}

// ---- Lo que piden los que la usan ----
namespace {
std::string trackOf(const Project& p, const std::string& part) {
    for (const auto& [k, v] : p.beat.tracks)
        if (k == part) return v;
    return {};
}
// Una instrumental puesta, con cosas hechas a mano en todas sus pistas: una nota de más, otra movida y un punto de automatización.
Project touched(const char* text, uint32_t seed = 7) {
    Project p;
    ApplyResult r;
    std::string err;
    CHECK(apply(p, quick(parseRequest(text, nullptr, seed).request), {}, r, err));
    for (const auto& [part, id] : p.beat.tracks) {
        Track& t = *p.findTrack(id);
        Clip& c = t.clips.back();
        c.notes.push_back({p.sampleRate / 2, 9000, 60, 77});
        c.notes[0].velocity = 33;
        edit::setAutoPoint(t, 123456, -3.5f);
    }
    return p;
}
// Lo que hace la ventana al pedir un cambio: el tempo y el tono, moviendo lo que hay, y lo demás, solo en las partes que cambian.
BeatBuild change(Project& p, const std::string& text, uint32_t seed = 33) {
    BeatRequest now;
    CHECK(currentRequest(p, now));
    const ParsedRequest q = parseRequest(text, &now, seed);
    if (!q.notUnderstood.empty()) std::printf("  «%s»: no entiende «%s»\n", text.c_str(), q.notUnderstood[0].c_str());
    CHECK(q.kind == RequestKind::Change && q.notUnderstood.empty());
    const BeatPlan was = beat::compose(now), will = beat::compose(q.request);
    BeatRequest from = now;
    if (will.key != was.key || will.scale != was.scale) {
        CHECK(rekey(p, will.key, will.scale == pitch::Scale::Major ? 1 : 2, q.semitones));
        from = inKey(now, will.key, will.scale == pitch::Scale::Major ? 1 : 2);
    }
    if (sameBeat(from, q.request)) return {};
    ApplyOptions o;
    o.only = changedParts(from, q.request);
    BeatBuild b = quick(q.request);
    ApplyResult r;
    std::string err;
    CHECK(apply(p, b, o, r, err));
    BeatRequest after;
    CHECK(currentRequest(p, after) && after == b.plan.request);
    return b;
}
double loudness(const Track& t) {
    double sum = 0;
    size_t n = 0;
    for (const Clip& c : t.clips)
        for (const MidiNote& x : c.notes) sum += x.velocity, ++n;
    return n ? sum / double(n) : 0;
}
// Suena algo de esa pista en ese tramo.
bool soundsIn(const Track& t, int64_t a, int64_t b) {
    for (const Clip& c : t.clips)
        for (const midi::AbsNote& n : midi::audibleNotes(c))
            if (n.start >= a - 100 && n.start < b - 400) return true;
    return false;
}
}  // namespace

// «Cámbiame solo la batería, la quiero más agresiva»: antes se volvía a componer la canción entera y se perdía lo hecho a mano en las demás pistas.
TEST(beat_el_caracter_de_una_sola_parte) {
    const std::vector<std::string> drums = {"bombo", "caja", "charles", "percusion"};
    const struct {
        const char* text;
        std::vector<std::string> only;
        int force;   // 1: más fuerte; -1: más flojo; 0: da igual
    } cases[] = {{"cámbiame solo la batería, la quiero más agresiva", drums, 1},
                 {"cambia solo la bateria, la quiero mas agresiva", drums, 1},
                 {"solo la batería más suave", drums, -1},
                 {"más agresiva, pero solo la batería", drums, 1},
                 {"la batería más agresiva", drums, 1},
                 {"cambia la batería, que sea más dura", drums, 1},
                 {"más energía en la batería", drums, 1},
                 {"cambia solo la melodía, más triste", {"melodia", "contramelodia"}, -1},
                 {"la melodía más tranquila y con menos notas", {"melodia", "contramelodia"}, -1},
                 {"solo el bajo más suave", {"bajo"}, -1},
                 {"cambia solo el charles", {"charles"}, 0},
                 {"cambia solo el bajo, con más energía", {"bajo"}, 1}};
    for (const char* song : {"trap oscuro a 140 en fa menor", "reggaeton romantico a 92 en la menor", "pop alegre a 110"})
        for (const auto& c : cases) {
            const Project before = touched(song);
            Project p = before;
            const BeatBuild b = change(p, c.text);
            CHECK(p.tracks.size() == before.tracks.size() && p.bpm == before.bpm && p.key == before.key);
            for (const auto& [part, id] : before.beat.tracks) {
                const bool mine = std::find(c.only.begin(), c.only.end(), part) != c.only.end();
                const bool same = dump(*p.findTrack(id)) == dump(*before.findTrack(id));
                if (!mine && !same) std::printf("  %s, «%s»: ha cambiado %s\n", song, c.text, part.c_str());
                CHECK(mine || same);
            }
            // Y la que se pide sí cambia, y hacia donde se dice.
            double was = 0, now = 0;
            bool any = false;
            for (const std::string& part : c.only)
                if (const Track* t = p.findTrack(trackOf(p, part))) {
                    const Track* o = before.findTrack(t->id);
                    any = any || dump(*t) != dump(*o);
                    was += loudness(*o), now += loudness(*t);
                }
            CHECK(any);
            if (c.force * (now - was) < 0 || (c.force && now == was)) std::printf("  %s, «%s»: de %.1f a %.1f\n", song, c.text, was, now);
            CHECK(c.force == 0 || c.force * (now - was) > 0);
            if (&c != cases) continue;
            // El cambio de después tampoco la devuelve a como estaba.
            change(p, "cambia los sonidos");
            BeatRequest r;
            CHECK(currentRequest(p, r) && (r.touches == b.plan.request.touches));
        }
    // Lo que se dice de todos sigue siendo de todos.
    const BeatPlan a = beat::compose(parseRequest("trap oscuro a 140 en fa menor", nullptr, 7).request);
    ParsedRequest q = parseRequest("más agresiva", &a.request, 5);
    CHECK(q.request.mood == Mood::Aggressive && q.request.touches.empty());
    q = parseRequest("la batería más agresiva y todo más oscuro", &a.request, 5);
    CHECK(!q.request.touches.empty() && q.request.mood == Mood::Dark && q.request.energy == a.request.energy && q.notUnderstood.empty());
    // Los acordes no se pueden cambiar solos: la propuesta lo dice antes.
    q = parseRequest("cambia solo los acordes", &a.request, 5);
    CHECK(mentions(q.understood, "bajo") && mentions(q.understood, "melodía"));
    q = parseRequest("cámbiame solo la batería, la quiero más agresiva", &a.request, 5);
    CHECK(mentions(q.understood, "Cambia la batería") && mentions(q.understood, "Solo batería: más agresiva"));
    CHECK(q.tempo == false && beat::compose(q.request).bpm == a.bpm);
    // «Más fuerte» de un instrumento es su volumen, y eso es del mezclador: ni se escribe otra vez ni se le da más energía a la canción entera.
    BeatRequest base = parseRequest("trap oscuro a 140 en fa menor", nullptr, 7).request;
    for (const char* text : {"el bombo más fuerte", "la batería más fuerte"}) {
        const ParsedRequest q = parseRequest(text, &base, 5);
        CHECK(mentions(q.notUnderstood, "fuerte") && q.request.energy == base.energy && q.request.touches.empty());
    }
    CHECK(parseRequest("el bajo más fuerte", &base, 5).notUnderstood.empty());
}

// «Pásala a la menor»: la misma música en otro tono, con lo hecho a mano. Antes componía otra melodía.
TEST(beat_otro_tono_mueve_las_mismas_notas) {
    for (const char* song : {"trap oscuro a 140 en re menor", "reggaeton a 92 en sol menor con guitarra", "corrido tumbado a 130 en mi menor", "house a 124 en si menor"})
        for (const char* text : {"pásala a la menor", "ponla en la menor", "ahora en la menor"}) {
            const Project before = touched(song);
            Project p = before;
            const BeatBuild b = change(p, text);
            CHECK(b.project.tracks.empty());   // no hay nada que volver a componer
            CHECK(p.key == "Am");
            int key = 0;
            pitch::Scale scale{};
            CHECK(pitch::parseKey(before.key, key, scale));
            const int by = semitonesTo(key, 9);
            CHECK(by >= -5 && by <= 6);
            for (const auto& [part, id] : before.beat.tracks) {
                const Track &o = *before.findTrack(id), &t = *p.findTrack(id);
                const bool still = part == "bombo" || part == "caja" || part == "charles" || part == "percusion" || part == "transiciones" || part == "ambiente";
                Track moved = o;
                int shift = still ? 0 : t.clips[0].notes[0].pitch - o.clips[0].notes[0].pitch;
                CHECK(still || shift == by || (part == "bajo" && shift == by + 12));   // un bajo que se saldría por abajo va una octava más arriba, entero
                for (Clip& c : moved.clips)
                    for (MidiNote& n : c.notes) n.pitch += shift;
                CHECK(dump(moved) == dump(t));   // las notas, movidas; todo lo demás, igual
            }
            // La receta también: el cambio siguiente parte de ahí y no toca lo demás.
            const Project mid = p;
            change(p, "cambia solo la melodía");
            for (const auto& [part, id] : mid.beat.tracks)
                if (part != "melodia" && part != "contramelodia") {
                    const bool same = dump(*p.findTrack(id)) == dump(*mid.findTrack(id));
                    if (!same) std::printf("  %s, «%s»: al cambiar la melodía cambia %s\n", song, text, part.c_str());
                    CHECK(same);
                }
        }
    // Hacia donde se diga, aunque no sea lo más corto; y por el camino más corto si solo se dice a cuál.
    Project p = touched("trap a 140 en re menor");
    const int was = p.findTrack(trackOf(p, "melodia"))->clips[0].notes[0].pitch;
    change(p, "sube 8 semitonos");
    CHECK(p.key == "Bbm" && p.findTrack(trackOf(p, "melodia"))->clips[0].notes[0].pitch == was + 8);
    CHECK(semitonesTo(2, 9) == -5 && semitonesTo(9, 2) == 5 && semitonesTo(0, 6) == 6 && semitonesTo(4, 4) == 0);
}

// De menor a mayor cambian las notas que hacen falta, y ninguna se pierde.
TEST(beat_de_menor_a_mayor_sin_perder_nada) {
    for (const char* song : {"trap a 140 en la menor con los acordes Am F C G", "reggaeton a 92 en la menor", "balada a 70 en la menor"})
        for (const char* text : {"pásala a la mayor", "pásala a do mayor"}) {
            const Project before = touched(song);
            Project p = before;
            BeatRequest now;
            CHECK(currentRequest(before, now));
            const BeatPlan a = beat::compose(now);
            change(p, text);
            const int home = std::string(text).find("do mayor") != std::string::npos ? 0 : 9;
            CHECK(p.key == (home ? "A" : "C"));
            CHECK(allNotes(p) == allNotes(before));
            BeatRequest r;
            CHECK(currentRequest(p, r) && r.mode == 1 && r.key == home);
            const BeatPlan b = beat::compose(r);
            CHECK(b.chords.size() == a.chords.size() && b.scale == pitch::Scale::Major && b.sections == a.sections);
            for (const compose::Chord& c : b.chords) CHECK(c.quality != compose::Quality::Dim && c.quality != compose::Quality::HalfDim7);
            // Los acordes y el colchón caen en la escala nueva o en su acorde.
            size_t in = 0, all = 0;
            const uint32_t mask = pitch::scaleMask(pitch::Scale::Major, home);
            for (const char* part : {"acordes", "colchon", "arpegio", "bajo", "melodia"})
                if (const Track* t = p.findTrack(trackOf(p, part)))
                    for (const Clip& c : t->clips)
                        for (const MidiNote& n : c.notes) ++all, in += (mask >> (n.pitch % 12)) & 1u;
            if (double(in) < 0.8 * double(all)) std::printf("  %s, «%s»: %zu de %zu en la escala (%s)\n", song, text, in, all, b.chordsText().c_str());
            CHECK(double(in) >= 0.8 * double(all));   // las del acorde de séptimo grado, que se queda, no lo están
        }
    const BeatPlan a = beat::compose(parseRequest("trap en la menor con los acordes Am F C G").request);
    CHECK(beat::compose(inKey(a.request, 9, 1)).chordsText() == "La Fa#m Do#m Sol");
    const BeatPlan back = beat::compose(inKey(inKey(a.request, 9, 1), 9, 2));
    CHECK(back.chordsText() == "Lam Fa Do Sol");
}

// Los nombres que ofrece el menú de la banda de partes existen para la instrumental, se escriban como se escriban, y se quedan.
TEST(beat_las_partes_con_el_nombre_del_menu) {
    const struct {
        const char* name;
        SectionKind kind;
    } names[] = {{"Pre-estribillo", SectionKind::PreChorus}, {"PRE ESTRIBILLO 2", SectionKind::PreChorus}, {"preestribillo", SectionKind::PreChorus}, {"Precoro", SectionKind::PreChorus}, {"Drop", SectionKind::Chorus}, {"drop 2", SectionKind::Chorus},
                 {"Instrumental", SectionKind::Chorus}, {"Estribillo final", SectionKind::Chorus}, {"último estribillo", SectionKind::Chorus}, {"2ª estrofa", SectionKind::Verse}, {"PUENTE", SectionKind::Bridge}, {"Introducción", SectionKind::Intro}};
    const Project start = touched("trap a 140 en re menor", 3);
    BeatRequest was;
    CHECK(currentRequest(start, was));
    const BeatPlan a = beat::compose(was);
    size_t at = 0;
    for (size_t i = 1; i < a.sections.size() && !at; ++i)
        if (a.sections[i].kind == SectionKind::Chorus && a.sections[i].bars >= 16) at = i;
    CHECK(at > 0);
    for (const auto& n : names) {
        Project p = start;
        const int64_t half = int64_t(std::llround((a.sections[at].firstBar + 8) * p.samplesPerBar()));
        p.markers.push_back({newId(), n.name, half});   // otra parte en mitad del estribillo
        BeatRequest now;
        CHECK(currentRequest(p, now));
        const BeatPlan b = beat::compose(now);
        const bool there = b.sections.size() == a.sections.size() + 1 && b.sections[at].bars == 8 && b.sections[at + 1].kind == n.kind;
        if (!there) std::printf("  «%s» no existe para la instrumental\n", n.name);
        CHECK(there);
        // «Cambia solo la batería» respeta esa parte: con música de lo que es, y las demás pistas, igual.
        const Project mid = p;
        change(p, "cambia solo la batería");
        for (const auto& [part, id] : mid.beat.tracks)
            if (part != "bombo" && part != "caja" && part != "charles" && part != "percusion") CHECK(dump(*p.findTrack(id)) == dump(*mid.findTrack(id)));
        // Y al rehacerla entera se sigue llamando como la persona le puso.
        p = mid;
        change(p, "más oscura y en mi menor");
        CHECK(currentRequest(p, now) && now.sections == b.request.sections);
        const Project full = [&] {
            Project q = mid;
            ApplyResult r;
            std::string err;
            CHECK(apply(q, quick(parseRequest("más rápida", &b.request, 4).request), {}, r, err));
            return q;
        }();
        // Ni esa parte ni las otras cambian de nombre: con una «Instrumental» delante, el primer estribillo pasaba a ser el 2.
        const auto called = [](Project q) {
            std::sort(q.markers.begin(), q.markers.end(), [](const Marker& x, const Marker& y) { return x.position < y.position; });
            std::string out;
            for (const Marker& m : q.markers) out += m.name + "|";
            return out;
        };
        CHECK(called(full) == called(mid));
    }
    // Una nota puesta en la canción no es una parte.
    Project p = start;
    p.markers.push_back({newId(), "Aquí entra la voz del segundo verso", int64_t(std::llround((a.sections[at].firstBar + 8) * p.samplesPerBar()))});
    CHECK(!formChanged(p));
}

// «Sin batería en los versos» calla la batería en los versos: ni en toda la canción, ni quita los versos.
// «Una balada solo a piano»: el piano, con su mano izquierda y su melodía, y nadie más.
TEST(beat_solo_con_esos_instrumentos) {
    const auto who = [](const beat::BeatPlan& p) {
        std::set<std::string> v;
        for (const beat::PartPlan& x : p.parts)
            if (x.part <= beat::Part::Perc && x.part != beat::Part::Bass) v.insert("bateria");
            else if (x.part == beat::Part::Fx || x.part == beat::Part::Ambience) v.insert("efectos");
            else v.insert(beat::soundName(beat::soundOfPreset(x.preset.c_str())));
        return v;
    };
    const auto ask = [&](const char* text) { return who(beat::compose(beat::parseRequest(text, nullptr, 3).request)); };
    using Who = std::set<std::string>;
    for (const char* text : {"una balada solo a piano", "solo piano y voz", "piano solo triste", "una balada a piano y voz", "solo quiero un piano", "nada más que piano", "un trap triste solo con el piano", "piano y nada más", "trap triste, solo el piano y sin bajo",
                             "un beat solo de piano"}) {
        if (ask(text) != Who{"Piano"}) std::printf("  %s\n", text);
        CHECK(ask(text) == Who{"Piano"});
        CHECK(beat::parseRequest(text, nullptr, 3).notUnderstood.empty());
    }
    CHECK(ask("puras guitarras") == Who{"Guitarra"});
    CHECK(ask("una balada acústica") == Who{"Guitarra acústica"});
    CHECK(ask("trap solo con guitarra y 808") == (Who{"Guitarra", "808"}));
    CHECK(ask("pop solo con piano y violines") == (Who{"Piano", "Cuerdas"}));
    CHECK(ask("solo guitarra y palmas") == (Who{"Guitarra", "bateria"}));
    // Hablan de otra cosa: un solo, la intro, o un instrumento más.
    for (const char* text : {"un trap con un solo de guitarra", "trap con solo de guitarra", "un beat de trap con piano y voz", "trap que empiece solo con piano", "solo piano y luego entra la batería, trap", "trap con guitarra acústica", "un reggaeton acústico"}) {
        const beat::ParsedRequest p = beat::parseRequest(text, nullptr, 3);
        if (!who(beat::compose(p.request)).count("bateria") || !p.notUnderstood.empty()) std::printf("  %s\n", text);
        CHECK(who(beat::compose(p.request)).count("bateria") == 1);
        CHECK(p.notUnderstood.empty());
    }
    // «Que empiece solo con piano»: en la intro, y después la banda.
    const beat::BeatPlan intro = beat::compose(beat::parseRequest("trap que empiece solo con piano", nullptr, 3).request);
    CHECK(intro.request.genre == beat::Genre::Trap && intro.sections[0].kind == beat::SectionKind::Intro);
    for (const beat::PartPlan& x : intro.parts)
        if (x.part != beat::Part::Fx) CHECK(x.notes[0].empty() || beat::soundOfPreset(x.preset.c_str()) == beat::Sound::Piano);
    // Un solo pianista: el mismo piano arriba y abajo, y con graves.
    const beat::BeatPlan solo = beat::compose(beat::parseRequest("una balada solo a piano", nullptr, 3).request);
    CHECK(solo.parts.size() == 2 && solo.parts[0].preset == solo.parts[1].preset);
    int low = 127;
    for (const beat::PartPlan& x : solo.parts)
        for (const auto& v : x.notes)
            for (const auto& n : v) low = std::min(low, n.pitch);
    CHECK(low < 48);
    // Se guarda con la receta, y lo que se pida después se suma.
    beat::BeatRequest back;
    CHECK(beat::requestFromText(beat::requestToText(solo.request), back) && back.only && back == solo.request);
    CHECK(who(beat::compose(beat::parseRequest("ponle batería", &solo.request, 3).request)) == (Who{"Piano", "bateria"}));
    CHECK(who(beat::compose(beat::parseRequest("ponle violines", &solo.request, 3).request)) == (Who{"Piano", "Cuerdas"}));
}

TEST(beat_quien_suena_en_cada_parte) {
    using K = SectionKind;
    const std::set<Part> drums = {Part::Kick, Part::Snare, Part::Hats, Part::Perc};
    const struct {
        const char* text;
        std::vector<K> where;
        std::set<Part> quiet;       // los que callan ahí
        const char* says;
    } cases[] = {{"sin batería en los versos", {K::Verse}, drums, "Sin batería en los versos"},
                 {"quita la batería en las estrofas", {K::Verse}, drums, "Sin batería en los versos"},
                 {"quita la batería de los versos", {K::Verse}, drums, "Sin batería en los versos"},
                 {"los versos sin batería", {K::Verse}, drums, "Sin batería en los versos"},
                 {"el estribillo sin bajo", {K::Chorus}, {Part::Bass}, "Sin bajo en los estribillos"},
                 {"en el estribillo, sin bajo ni bombo", {K::Chorus}, {Part::Bass, Part::Kick}, "Sin bajo ni bombo en los estribillos"},
                 {"que la batería no suene en la intro ni en los versos", {K::Intro, K::Verse}, drums, "Sin batería en la intro y en los versos"},
                 {"sin melodía en los versos y en el puente", {K::Verse, K::Bridge}, {Part::Lead, Part::Counter}, "Sin melodía en los versos y en el puente"},
                 {"la batería solo en los estribillos", {K::Intro, K::Verse, K::PreChorus, K::Bridge, K::Outro}, drums, "Batería solo en los estribillos"}};
    for (const char* song : {"trap triste a 140 con puente", "reggaeton a 92 con puente", "pop a 110 con puente", "house a 124"}) {
        const BeatPlan a = beat::compose(parseRequest(song, nullptr, 7).request);
        for (const auto& c : cases) {
            const auto check = [&](const BeatPlan& x, const ParsedRequest& q) {
                if (!q.notUnderstood.empty() || !mentions(q.understood, c.says)) std::printf("  %s, «%s»: %s\n", song, c.text, q.summary().c_str());
                CHECK(q.notUnderstood.empty() && mentions(q.understood, c.says) && !q.request.noDrums && !q.request.noBass && !q.request.noMelody && q.request.dropSections.empty());
                CHECK(x.sections == a.sections);
                for (const PartPlan& p : a.parts) {
                    const PartPlan* y = x.find(p.part);
                    for (size_t i = 0; i < a.sections.size(); ++i) {
                        const bool here = std::find(c.where.begin(), c.where.end(), a.sections[i].kind) != c.where.end() && c.quiet.count(p.part);
                        CHECK(here ? !y || y->notes[i].empty() : y && y->notes[i] == p.notes[i]);   // calla ahí, y nadie más se entera
                    }
                }
            };
            ParsedRequest q = parseRequest(c.text, &a.request, 5);
            CHECK(q.kind == RequestKind::Change);
            check(beat::compose(q.request), q);
            q = parseRequest(std::string(song) + ", " + c.text, nullptr, 7);
            CHECK(q.kind == RequestKind::New);
            check(beat::compose(q.request), q);
            BeatRequest back;
            CHECK(requestFromText(requestToText(q.request), back) && back == q.request);
        }
    }
    // Uno solo: suena de principio a fin de esa parte, y los demás callan.
    for (const char* text : {"solo piano en la intro", "la intro solo con piano", "en la intro que suene solo el piano", "deja solo el piano en la intro"}) {
        const BeatPlan a = beat::compose(parseRequest("trap triste a 140 con piano", nullptr, 7).request);
        const ParsedRequest q = parseRequest(text, &a.request, 5);
        const BeatPlan b = beat::compose(q.request);
        if (!q.notUnderstood.empty()) std::printf("  «%s»: %s\n", text, q.summary().c_str());
        CHECK(q.notUnderstood.empty() && mentions(q.understood, "Solo piano en la intro") && b.sections == a.sections && b.sections[0].kind == K::Intro);
        size_t sound = 0;
        for (const PartPlan& p : b.parts) {
            const bool piano = sameFamily(soundOfPreset(p.preset.c_str()), Sound::Piano);
            CHECK(piano || p.notes[0].empty());
            CHECK(!piano || (!p.notes[0].empty() && p.notes[0][0].start < b.barTicks()));
            if (piano) sound += p.notes[0].size();
            for (size_t i = 1; i < b.sections.size(); ++i) CHECK(a.find(p.part) && a.find(p.part)->notes[i] == p.notes[i]);
        }
        CHECK(sound > 3);
    }
    // Solo en una de ellas, y vuelta atrás.
    const BeatPlan a = beat::compose(parseRequest("trap a 140", nullptr, 7).request);
    ParsedRequest q = parseRequest("sin bombo en el primer verso", &a.request, 5);
    BeatPlan b = beat::compose(q.request);
    CHECK(q.notUnderstood.empty() && mentions(q.understood, "Sin bombo en el primer verso"));
    for (size_t i = 0; i < a.sections.size(); ++i)
        CHECK(b.find(Part::Kick)->notes[i] == (a.sections[i].kind == K::Verse && a.sections[i].nth == 0 ? std::vector<Note>() : a.find(Part::Kick)->notes[i]));
    q = parseRequest("vuelve a poner el bombo en los versos", &b.request, 6);
    CHECK(q.notUnderstood.empty() && q.request.spots.empty() && sameBeat(q.request, a.request));
    q = parseRequest("con batería", &b.request, 6);
    CHECK(q.request.spots.empty());
    // Y con más cosas en la misma frase, cada una es suya.
    q = parseRequest("sin batería en los versos y con más violines", &a.request, 5);
    CHECK(q.notUnderstood.empty() && !q.request.noDrums && q.request.dropSections.empty() && has(q.request.want, Sound::Strings) && q.request.spots.size() == 1);
    q = parseRequest("trap con puente sin batería", nullptr, 5);
    CHECK(has(q.request.addSections, K::Bridge) && !q.request.noDrums && q.request.spots.size() == 1 && q.request.spots[0].where == K::Bridge);
    q = parseRequest("trap sin batería y con puente", nullptr, 5);
    CHECK(q.request.noDrums && q.request.spots.empty() && has(q.request.addSections, K::Bridge));
    q = parseRequest("trap sin intro ni puente", nullptr, 5);
    CHECK(q.request.dropSections.size() == 2 && q.request.spots.empty());
    // Con batería donde no la llevaba.
    q = parseRequest("con batería en la intro", &a.request, 5);
    b = beat::compose(q.request);
    CHECK(q.notUnderstood.empty() && b.find(Part::Kick)->notes[0].size() > 4 && a.find(Part::Kick)->notes[0].empty() && b.find(Part::Bass)->notes == a.find(Part::Bass)->notes);
}

// En el proyecto: calla en los versos, y en las demás partes sigue lo hecho a mano, también en la batería.
TEST(beat_callar_una_parte_respeta_lo_demas) {
    const Project before = touched("trap a 140", 7);
    BeatRequest now;
    CHECK(currentRequest(before, now));
    const BeatPlan a = beat::compose(now);
    Project p = before;
    change(p, "sin batería en los versos");
    const double bar = p.samplesPerBar();
    for (const auto& [part, id] : before.beat.tracks) {
        const Track &o = *before.findTrack(id), &t = *p.findTrack(id);
        const bool drum = part == "bombo" || part == "caja" || part == "charles" || part == "percusion";
        if (!drum) {
            CHECK(dump(o) == dump(t));
            continue;
        }
        for (const SectionPlan& s : a.sections) {
            const int64_t x = std::llround(s.firstBar * bar), y = std::llround((s.firstBar + s.bars) * bar);
            CHECK(soundsIn(t, x, y) == (s.kind != SectionKind::Verse && soundsIn(o, x, y)));
        }
        CHECK(t.clips.back().notes.size() == o.clips.back().notes.size() && t.clips.back().notes[0].velocity == 33);   // lo retocado en el final sigue ahí
        CHECK(t.volumeAuto.size() == o.volumeAuto.size());
    }
    // Vuelve a sonar.
    change(p, "pon la batería en los versos");
    for (const auto& [part, id] : before.beat.tracks)
        for (const SectionPlan& s : a.sections) {
            const int64_t x = std::llround(s.firstBar * bar), y = std::llround((s.firstBar + s.bars) * bar);
            CHECK(soundsIn(*p.findTrack(id), x, y) == soundsIn(*before.findTrack(id), x, y));
        }
}

// Al quitar o meter una parte, las que siguen igual se quedan con lo que se les haya hecho.
TEST(beat_otra_forma_respeta_las_partes_que_siguen) {
    const Project before = touched("trap a 140", 7);
    Project p = before;
    BeatRequest now;
    CHECK(currentRequest(before, now));
    const ParsedRequest q = parseRequest("sin intro", &now, 5);
    BeatRequest r = q.request;
    keepForm(now, r);
    const BeatBuild b = quick(r);
    ApplyResult out;
    std::string err;
    CHECK(apply(p, b, {}, out, err));
    size_t kept = 0;
    for (const auto& [part, id] : p.beat.tracks)
        if (const Track* t = p.findTrack(id))
            for (const Clip& c : t->clips) kept += size_t(std::count_if(c.notes.begin(), c.notes.end(), [](const MidiNote& n) { return n.velocity == 77 && n.length == 9000; }));
    CHECK(b.plan.sections.size() < beat::compose(now).sections.size() && kept >= before.beat.tracks.size() / 2);
}

// La base para una voz: una entrada corta, lo que dura la voz y un final.
TEST(beat_la_base_dura_lo_que_la_voz) {
    for (Genre g : allGenres())
        for (int bars : {3, 8, 13, 20, 27, 40, 64, 90}) {
            BeatRequest r = ask(g, 5);
            const int intro = formForVoice(r, bars);
            const BeatPlan p = beat::compose(r);
            const int body = p.bars() - p.sections.front().bars - p.sections.back().bars;
            const bool ok = p.sections.front().kind == SectionKind::Intro && p.sections.back().kind == SectionKind::Outro && p.sections.front().bars == intro && (intro == 2 || intro == 4) && body >= bars && body < std::max(bars + 4, 5);
            if (!ok) std::printf("  %s, voz de %d compases: %d de entrada y %d de canción\n", genreKey(g), bars, intro, body);
            CHECK(ok);
            CHECK(intro * p.barTicks() / double(kTicksPerBeat) * 60 / p.bpm <= 11.6);
        }
    BeatRequest r = parseRequest("reggaeton sin intro con puente a 90").request;
    CHECK(formForVoice(r, 40) == 0);
    const BeatPlan p = beat::compose(r);
    CHECK(p.sections.front().kind != SectionKind::Intro && has(r.sections, SectionKind::Bridge) && p.bars() == 44);
    r = parseRequest("trap a 140").request;
    CHECK(formForVoice(r, 16, 8) == 8 && beat::compose(r).sections.front().bars == 8);   // ya había dejado ocho compases delante
}

// «Haz que la base dure lo mismo que la voz»: se quitan partes enteras de detrás, o se repiten, y el final sigue. La voz no se toca.
TEST(beat_acortar_o_alargar_hasta_la_voz) {
    for (const char* song : {"reggaeton a 90", "trap a 140", "balada a 70", "bucle de house de 8 compases"})
        for (double part : {0.15, 0.4, 0.8, 1.4, 2.6}) {
            const Project before = [&] {
                Project q = touched(song);
                const int64_t end = q.contentEnd();
                const auto voice = mediaFrom(sine(1, int64_t(double(end) * part), 48000, 220, 0.2f), "voz.wav");
                edit::addClip(q, edit::addTrack(q, "Voz", TrackRole::LeadVocal).id, *voice, 0);
                return q;
            }();
            Project p = before;
            const Track& voice = p.tracks.back();
            const int64_t to = voice.clips[0].end();
            std::string text;
            const bool changed = fitToVoice(p, to, text);
            CHECK(!text.empty() && dump(p.tracks.back()) == dump(before.tracks.back()));
            int64_t end = 0;
            for (const auto& [k, id] : p.beat.tracks)
                for (const Clip& c : p.findTrack(id)->clips) end = std::max(end, c.end());
            const double bar = p.samplesPerBar(), over = double(end - to) / bar;
            BeatRequest now, was;
            CHECK(currentRequest(p, now) && currentRequest(before, was));
            const BeatPlan a = beat::compose(was), b = beat::compose(now);
            int tail = a.sections.size() > 1 && a.sections.back().kind == SectionKind::Outro ? a.sections.back().bars : 0;
            if (changed) tail = std::min(tail, 4);   // después de la voz no sigue sonando un buen rato
            if (changed && (over < tail - 0.4 || over > tail + 4.1)) std::printf("  %s, voz de %.0f %%: sobran %.1f compases (%s)\n", song, part * 100, over, text.c_str());
            CHECK(!changed || (over >= tail - 0.4 && over <= tail + 4.1));
            if (!changed) CHECK(dump(p) == dump(before));
            if (tail) CHECK(b.sections.back().kind == SectionKind::Outro && b.sections.back().bars == tail);
            // Ni dos partes con el mismo nombre, ni trocitos sueltos de un redondeo.
            std::set<std::string> names;
            for (const Marker& m : p.markers) CHECK(names.insert(m.name).second);
            for (const auto& [k, id] : p.beat.tracks)
                for (const Clip& c : p.findTrack(id)->clips) CHECK(double(c.length) > 0.9 * bar);
            // Lo que se le pida después va sobre lo que queda.
            const Project mid = p;
            change(p, "cambia solo la melodía");
            for (const auto& [k, id] : mid.beat.tracks)
                if (k != "melodia" && k != "contramelodia") CHECK(dump(*p.findTrack(id)) == dump(*mid.findTrack(id)));
            std::string again;
            if (changed) CHECK(!fitToVoice(p, to, again));
        }
    Project empty;
    std::string text;
    CHECK(!fitToVoice(empty, 48000, text) && !text.empty());
}

// Una voz sola: el medidor de tempo la ponía una semicorchea tarde. Se busca dónde se apoya: las sílabas fuertes y las que se alargan van en los tiempos.
TEST(beat_donde_se_apoya_una_voz) {
    constexpr int sr = 48000;
    // Cada compás: corta de entrada, larga en el uno, dos cortas, larga en el tres y otra corta a contratiempo. En semicorcheas: (cuándo, cuánto).
    const std::vector<std::pair<double, double>> bar = {{0, 3.4}, {4, 0.9}, {5, 0.9}, {6, 0.9}, {8, 5.2}, {14, 0.8}, {15, 0.8}};
    const auto sing = [&](double bpm, double from, int bars, bool even) {
        const double step = 15 / bpm;
        std::vector<float> x(size_t((from + bars * 16 * step + 1) * sr), 0.0f);
        for (int b = 0; b < bars; ++b) {
            if (b % 4 == 3) continue;   // y una pausa entre frase y frase
            std::vector<std::pair<double, double>> v = bar;
            if (even) v.clear();
            for (int k = 0; even && k < 16; ++k) v.push_back({k, 0.8});
            for (const auto& [at, length] : v) {
                const int64_t a = int64_t((from + (b * 16 + at) * step) * sr), n = int64_t(length * step * sr);
                for (int64_t i = 0; i < n && a + i < int64_t(x.size()); ++i) {
                    const double t = double(i) / sr, env = std::min({1.0, t / 0.02, double(n - i) / sr / 0.03});
                    for (int h = 1; h <= 12; ++h) x[size_t(a + i)] += float(0.12 * env / h * std::sin(2 * std::numbers::pi * 210 * h * t));
                }
            }
        }
        return x;
    };
    for (double bpm : {70.0, 90.0, 101.0, 140.0})
        for (double from : {0.137, 0.402, 0.611, 1.93}) {
            const std::vector<float> x = sing(bpm, from, 12, false);
            const VoiceBeat v = voiceBeat(voiceHits(x.data(), int64_t(x.size()), sr), bpm);
            const double beat = 60 / bpm, off = std::remainder(v.at - from, beat);
            if (!v.ok || std::fabs(off) > 0.03) std::printf("  a %.0f desde %.3f s: %+.0f ms\n", bpm, from, off * 1000);
            CHECK(v.ok && v.sure && std::fabs(off) < 0.03);
            CHECK(std::fabs(v.barAt - from) < 0.04);   // y el uno, donde entra
        }
    // Todo igual, sin apoyarse en ninguna: no se sabe, y se dice.
    const std::vector<float> x = sing(90, 0.3, 12, true);
    const VoiceBeat v = voiceBeat(voiceHits(x.data(), int64_t(x.size()), sr), 90);
    CHECK(!v.ok || !v.sure);
    // Silencio, o casi nada: no se inventa.
    const std::vector<float> none(size_t(sr * 5), 0.0f);
    CHECK(voiceHits(none.data(), int64_t(none.size()), sr).empty() && !voiceBeat({}, 90).ok && voiceHits(nullptr, 0, sr).empty());
}

// «Cambia todo menos la batería» es dejar la batería y cambiar lo demás. Se leía como «sin batería».
TEST(beat_cambiar_todo_menos_una_parte) {
    const struct {
        const char* text;
        std::vector<std::string> same, other;   // lo que se queda nota a nota, y de lo que algo tiene que cambiar
    } cases[] = {{"cambia todo menos la batería", {"bombo", "caja", "charles", "percusion"}, {"bajo", "melodia"}},
                 {"cámbialo todo menos la batería y el bajo", {"bombo", "caja", "charles", "percusion", "bajo"}, {"melodia", "acordes"}},
                 {"cambia todo menos el bajo", {"bajo"}, {"melodia", "charles"}},
                 {"cambia todo menos la melodía", {"melodia", "contramelodia"}, {"bajo", "charles"}},
                 {"más alegre, menos el bajo", {"bajo"}, {"melodia", "charles"}},
                 {"todo más agresivo excepto la batería", {"bombo", "caja", "charles", "percusion"}, {"melodia", "bajo"}}};
    for (const char* base : {"trap a 140 en re menor", "reggaeton romantico", "drill oscuro", "lofi tranquilo", "pop alegre"})
        for (const auto& k : cases) {
            Project p = touched(base, 5);
            const Project was = p;
            change(p, k.text);
            const auto same = [&](const std::string& part) {
                const auto track = [&](const Project& q) -> const Track* {
                    for (const auto& [name, id] : q.beat.tracks)
                        if (name == part) return q.findTrack(id);
                    return nullptr;
                };
                const Track *a = track(was), *b = track(p);
                return a && b ? dump(*a) == dump(*b) : !a && !b;
            };
            for (const std::string& part : k.same) {
                if (!same(part)) std::printf("  %s, «%s»: cambia %s\n", base, k.text, part.c_str());
                CHECK(same(part));
            }
            const bool moved = std::any_of(k.other.begin(), k.other.end(), [&](const std::string& part) { return !same(part); });
            if (!moved) std::printf("  %s, «%s»: no cambia nada\n", base, k.text);
            CHECK(moved);
        }
    // Y quitar todo menos algo es quedarse solo con eso, con las mismas notas donde ya tocaba.
    BeatRequest now;
    CHECK(currentRequest(touched("trap a 140 en re menor", 5), now));
    const ParsedRequest q = parseRequest("quita todo menos la batería", &now, 3);
    CHECK(q.notUnderstood.empty() && !q.request.noDrums);
    const BeatPlan whole = beat::compose(now), left = beat::compose(q.request);
    CHECK(left.sections == whole.sections && left.parts.size() >= 3);
    size_t same = 0;
    for (const PartPlan& x : left.parts) {
        CHECK(x.part == Part::Kick || x.part == Part::Snare || x.part == Part::Hats || x.part == Part::Perc);
        for (size_t i = 0; i < left.sections.size(); ++i) same += whole.find(x.part)->notes[i] == x.notes[i];
    }
    CHECK(same * 2 > left.parts.size() * left.sections.size());
    CHECK(parseRequest("menos batería", &now, 3).request.noDrums || parseRequest("menos batería", &now, 3).request.density < 0);
}
