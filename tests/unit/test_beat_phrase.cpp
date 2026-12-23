// Los botones de «Crear una instrumental» escriben en la frase: aqui se comprueba que cada uno cambia lo suyo, que lo
// demas se queda como estaba y que lo que queda escrito se lee bien.
#include <algorithm>
#include <random>
#include <string>
#include <vector>

#include "services/beat/beat_phrase.h"
#include "test_framework.h"

using namespace surge;
using namespace surge::beat;

namespace {

void same(const std::string& got, const std::string& want) {
    if (got != want) std::printf("    sale «%s»\n    y era «%s»\n", got.c_str(), want.c_str());
    CHECK(got == want);
}
BeatRequest read(const std::string& t) { return parseRequest(t).request; }

}  // namespace

TEST(beat_frase_dice_de_que_habla_cada_trozo) {
    const std::string t = "Un trap oscuro a 140 en fa menor con campanas, sin piano ni batería y con glides, de 2 minutos";
    std::vector<std::string> got;
    for (const PhrasePart& p : phraseParts(t)) got.push_back(std::to_string(int(p.facet)) + (p.on ? "+" : "-") + t.substr(p.at, p.length));
    const auto k = [](Facet f, const char* s) { return std::to_string(int(f)) + s; };
    const std::vector<std::string> want = {k(Facet::Genre, "+trap"), k(Facet::Mood, "+oscuro"), k(Facet::Tempo, "+a 140"), k(Facet::Key, "+en fa menor"), k(Facet::Sound, "+campanas"),
                                           k(Facet::Sound, "-piano"), k(Facet::Drums, "-batería"), k(Facet::Glide, "+glides"), k(Facet::Length, "+de 2 minutos")};
    if (got != want)
        for (const std::string& s : got) std::printf("    %s\n", s.c_str());
    CHECK(got == want);
    CHECK(phraseParts("").empty() && phraseParts("hola qué tal").empty());
}

TEST(beat_frase_genero_desde_el_boton) {
    same(withGenre("", Genre::Trap), "trap");
    same(withGenre("trap", Genre::Drill), "drill");
    same(withGenre("Trap oscuro a 140 con campanas", Genre::Reggaeton), "Reggaetón oscuro a 140 con campanas");
    same(withGenre("a 140 con campanas", Genre::House), "house a 140 con campanas");
    same(withGenre("Oscuro con piano", Genre::Drill), "Drill oscuro con piano");
    same(withGenre("hazme una instrumental con piano", Genre::LoFi), "hazme una instrumental de lo-fi con piano");
    same(withGenre("un beat triste", Genre::BoomBap), "un beat de boom bap triste");
    same(withGenre("un reggaetón romántico con toque de trap", Genre::Dembow), "un dembow romántico con toque");
    // El adjetivo concuerda con lo que acompana.
    same(withGenre("trap oscuro", Genre::Ballad), "balada oscura");
    same(withGenre("balada romántica con cuerdas", Genre::Pop), "pop romántico con cuerdas");
    same(withGenre("una balada soñadora", Genre::RnB), "una R&B soñador");
    // La epoca que lleva la contraria se quita; la que no, se queda.
    same(withGenre("reggaetón actual con flauta", Genre::Reggaeton), "reggaetón con flauta");
    same(withGenre("trap de los 2000", Genre::Perreo), "perreo");
    same(withGenre("trap de los 2000", Genre::House), "house de los 2000");
    same(withGenre("algo tipo Bad Bunny", Genre::Trap), "trap algo tipo Bad Bunny");
    for (int g = 0; g < int(Genre::Count); ++g)
        for (const char* t : {"", "trap", "un reggaetón de los de antes", "instrumental épica a 120", "balada", "con campanas y piano", "quiero algo triste", "perreo actual", "corridos tumbados bélicos", "drill con toque de house"}) {
            const std::string x = withGenre(t, Genre(g));
            if (read(x).genre != Genre(g)) std::printf("    «%s» + %s = «%s»\n", t, genreKey(Genre(g)), x.c_str());
            CHECK(read(x).genre == Genre(g));
            same(withGenre(x, Genre(g)), x);  // pulsar dos veces no cambia nada
        }
}

TEST(beat_frase_ambiente_desde_el_boton) {
    same(withMood("trap", Mood::Dark), "trap oscuro");
    same(withMood("trap a 140 con campanas", Mood::Sad), "trap triste a 140 con campanas");
    same(withMood("trap oscuro a 140", Mood::Romantic), "trap romántico a 140");
    same(withMood("trap oscuro y triste a 140", Mood::Happy), "trap alegre a 140");
    same(withMood("un trap muy oscuro", Mood::Epic), "un trap muy épico");
    same(withMood("un trap muy oscuro, con piano", Mood::None), "un trap, con piano");
    same(withMood("trap que sea oscuro y con piano", Mood::None), "trap y con piano");
    same(withMood("balada", Mood::Dark), "balada oscura");
    same(withMood("una instrumental de trap", Mood::Aggressive), "una instrumental de trap agresiva");
    same(withMood("una instrumental", Mood::Romantic), "una instrumental romántica");
    same(withMood("un beat", Mood::Romantic), "un beat romántico");
    same(withMood("", Mood::Chill), "instrumental tranquila");
    same(withMood("a 90 con piano", Mood::Party), "instrumental de fiesta a 90 con piano");
    same(withMood("reggaetón de fiesta con marimba", Mood::Dreamy), "reggaetón soñador con marimba");
    same(withMood("balada triste", Mood::Romantic), "balada romántica");
    for (int m = 0; m < int(Mood::Count); ++m)
        for (const char* t : {"", "trap", "drill oscuro", "house de fiesta y alegre a 124", "balada triste con piano", "con campanas", "una base de rap de calle", "perreo sin piano, para discoteca", "trap menos triste"}) {
            const std::string x = withMood(t, Mood(m));
            const BeatRequest r = read(x);
            if (r.mood != Mood(m) || r.mood2 != Mood::None) std::printf("    «%s» + %s = «%s»\n", t, moodKey(Mood(m)), x.c_str());
            CHECK(r.mood == Mood(m) && r.mood2 == Mood::None);
            same(withMood(x, Mood(m)), x);
        }
}

TEST(beat_frase_instrumentos_desde_los_botones) {
    same(withSound("trap oscuro a 140", Sound::Bell, true), "trap oscuro a 140 con campanas");
    same(withSound("trap con campanas", Sound::Piano, true), "trap con campanas y piano");
    same(withSound("trap con campanas y piano", Sound::NylonGuitar, true), "trap con campanas, piano y guitarra");
    same(withSound("trap con campanas, piano y guitarra", Sound::Piano, false), "trap con campanas y guitarra");
    same(withSound("trap con campanas y piano a 140", Sound::Bell, false), "trap con piano a 140");
    same(withSound("trap con campanas a 140", Sound::Bell, false), "trap a 140");
    same(withSound("trap, con unas campanas, a 140", Sound::Bell, false), "trap, a 140");
    same(withSound("trap con unas campanas y un piano", Sound::Flute, true), "trap con unas campanas, un piano y flauta");
    same(withSound("quiero campanas y un trap", Sound::Bell, false), "un trap");
    same(withSound("trap sin piano", Sound::Bell, true), "trap sin piano, con campanas");
    same(withSound("trap sin piano", Sound::Piano, true), "trap con piano");
    same(withSound("trap sin piano ni guitarra", Sound::Piano, true), "trap sin guitarra, con piano");
    same(withSound("", Sound::Organ, true), "con órgano");
    same(withSound("con órgano", Sound::Organ, false), "");
    same(withSound("Trap con Campanas", Sound::Bell, true), "Trap con Campanas");
    same(withoutPart("trap con piano", Facet::Melody, true), "trap con piano, sin melodía");
    same(withoutPart("trap sin piano", Facet::Melody, true), "trap sin piano ni melodía");
    same(withoutPart("trap sin melodía", Facet::Melody, false), "trap");
    same(withoutPart("trap sin melodía ni piano", Facet::Melody, false), "trap sin piano");
    same(withoutPart("", Facet::Drums, true), "sin batería");
    same(withGlide("trap", true), "trap con glides");
    same(withGlide("trap con campanas", true), "trap con campanas y glides");
    same(withGlide("trap con glides", false), "trap");
}

TEST(beat_frase_tempo_tono_y_duracion_desde_los_botones) {
    same(withTempo("trap oscuro con campanas", 140), "trap oscuro a 140 con campanas");
    same(withTempo("trap oscuro a 140 con campanas", 150), "trap oscuro a 150 con campanas");
    same(withTempo("trap 140 bpm", 0), "trap");
    same(withTempo("tempo de 92, reggaetón", 95), "a 95, reggaetón");
    same(withKey("trap oscuro a 140 con campanas", 5, 2), "trap oscuro a 140 en fa menor con campanas");
    same(withKey("trap en la menor", 10, 2), "trap en sib menor");
    same(withTempo("pop tranquilo con campanas, bucle de 8 compases", 97), "pop tranquilo a 97 con campanas, bucle de 8 compases");
    same(withKey("pop con campanas, bucle de 8 compases", 9, 2), "pop en la menor con campanas, bucle de 8 compases");
    same(withTempo("un bucle de 8 compases con piano", 90), "un bucle a 90 de 8 compases con piano");
    same(withKey("trap en la menor a 140", -1, 0), "trap a 140");
    same(withLength("trap con campanas", 120), "trap con campanas, 2 minutos");
    same(withLength("trap con campanas, 2 minutos", 90), "trap con campanas, 1:30");
    same(withLength("trap de dos minutos y medio con piano", 60), "trap 1 minuto con piano");
    same(withLength("trap de dos minutos con piano", 0), "trap con piano");
    same(withLoop("trap con campanas, 2 minutos", 8), "trap con campanas, bucle de 8 compases");
    same(withLoop("trap con campanas, bucle de 8 compases", 0), "trap con campanas");
    same(withLength("trap, bucle de 8 compases", 120), "trap, 2 minutos");
    same(withLength("un bucle de trap oscuro a 140 de 8 compases con piano", 120), "trap oscuro a 140 con piano, 2 minutos");
    same(withLoop("con piano, sin melodía, bucle triste de 8 compases", 0), "instrumental triste con piano, sin melodía");
    same(withLoop("un bucle de trap oscuro de 8 compases con piano", 4), "un bucle de trap oscuro de 4 compases con piano");
    for (int key = 0; key < 12; ++key)
        for (int mode : {1, 2}) {
            const BeatRequest r = read(withKey("trap oscuro a 140 con campanas", key, mode));
            CHECK(r.key == key && r.mode == mode && r.fixedKey && r.fixedMode && r.bpm == 140 && r.mood == Mood::Dark);
        }
    for (int s : {30, 45, 60, 90, 125, 150, 180, 240}) CHECK(int(read(withLength("trap con piano", s)).seconds + 0.5) == s);
    for (int b : {4, 8, 16}) {
        const BeatRequest r = read(withLoop("drill triste", b));
        CHECK(r.loop && r.bars == b && r.genre == Genre::Drill && r.mood == Mood::Sad);
    }
}

// Pulsar botones al azar sobre frases escritas a mano: lo que queda escrito siempre dice exactamente lo que se ha pulsado.
TEST(beat_frase_botones_al_azar) {
    std::mt19937 rng(7);
    const auto pick = [&](int n) { return int(rng() % uint32_t(n)); };
    const std::vector<Sound> chips = {Sound::Bell, Sound::Piano, Sound::NylonGuitar, Sound::Flute, Sound::Strings, Sound::Choir, Sound::Bass808, Sound::Organ, Sound::Congas, Sound::SteelDrum};
    const std::vector<std::string> starts = {"", "trap", "un trap oscuro a 140 con campanas", "hazme una instrumental de reggaetón romántico, con guitarra y flauta, de dos minutos", "boom bap de los 90 con piano y contrabajo, en re menor",
                                             "Quiero un drill muy agresivo sin melodía", "balada triste, con piano y cuerdas", "una base de rap a 90 sin piano ni guitarra", "perreo para discoteca con 808", "con campanas y piano"};
    int wrong = 0, longest = 0;
    for (int run = 0; run < 400; ++run) {
        std::string t = starts[size_t(run) % starts.size()];
        const BeatRequest r0 = read(t);
        bool genre = false;
        for (const PhrasePart& p : phraseParts(t)) genre = genre || p.facet == Facet::Genre;
        Genre g = r0.genre;
        Mood m = r0.mood;
        std::vector<Sound> with = r0.want;
        double bpm = r0.bpm, seconds = r0.seconds;
        int key = r0.key, mode = r0.key >= 0 ? r0.mode : 0, bars = r0.bars;
        bool noMelody = r0.noMelody, glide = r0.glide;
        std::string did = "«" + t + "»";
        for (int step = 0; step < 12; ++step) {
            switch (pick(8)) {
                case 0: g = Genre(pick(int(Genre::Count))), genre = true, t = withGenre(t, g), did += std::string(" + ") + genreKey(g); break;
                case 1: m = Mood(pick(int(Mood::Count))), t = withMood(t, m), did += std::string(" + ") + moodKey(m); break;
                case 2:
                case 3: {
                    const Sound s = chips[size_t(pick(int(chips.size())))];
                    const bool on = std::find(with.begin(), with.end(), s) == with.end();
                    t = withSound(t, s, on);
                    if (on) with.push_back(s);
                    else std::erase(with, s);
                    did += std::string(on ? " + con " : " + quitar ") + soundName(s);
                    break;
                }
                case 4: bpm = pick(3) ? 70 + pick(100) : 0, t = withTempo(t, int(bpm)), did += " + tempo " + std::to_string(int(bpm)); break;
                case 5:
                    key = pick(13) - 1, mode = key < 0 ? 0 : 1 + pick(2), t = withKey(t, key, mode), did += " + tono " + std::to_string(key);
                    break;
                case 6: {
                    const int which = pick(3);
                    bars = which == 2 ? 8 : 0;
                    seconds = which == 1 ? 90 : 0;
                    t = which == 2 ? withLoop(t, 8) : withLength(t, int(seconds));
                    did += " + duración " + std::to_string(which);
                    break;
                }
                default:
                    if (pick(2)) noMelody = !noMelody, t = withoutPart(t, Facet::Melody, noMelody), did += noMelody ? " + sin melodía" : " + melodía";
                    else glide = !glide, t = withGlide(t, glide), did += glide ? " + glides" : " + sin glides";
            }
            const ParsedRequest q = parseRequest(t);
            const BeatRequest& r = q.request;
            std::vector<Sound> a = with, b = r.want;
            std::sort(a.begin(), a.end());
            std::sort(b.begin(), b.end());
            if (glide) std::erase(b, Sound::Bass808), std::erase(a, Sound::Bass808);  // pedir glides ya pone un 808
            const bool ok = (!genre || r.genre == g) && r.mood == m && r.mood2 == Mood::None && a == b && r.bpm == bpm && r.key == key && (key < 0 || r.mode == mode) && r.seconds == seconds && r.bars == bars &&
                            r.loop == (bars > 0) && r.noMelody == noMelody && r.glide == glide && q.notUnderstood.empty();
            if (!ok && wrong++ < 6) std::printf("    %s\n    queda «%s»\n    %s\n", did.c_str(), t.c_str(), q.summary().c_str());
            longest = std::max(longest, int(t.size()));
            CHECK(t.find("  ") == std::string::npos && t.find(" ,") == std::string::npos && t.find(",,") == std::string::npos);
            if (!ok) break;
        }
    }
    CHECK(wrong == 0);
    std::printf("    400 tandas de 12 botones, la frase mas larga tiene %d letras\n", longest);
}

TEST(beat_frase_solo_estos) {
    // El botón escribe «solo» delante de lo que se ha elegido, y al quitarlo la frase queda como estaba.
    for (const char* text : {"balada con piano", "trap triste con guitarra y piano", "Trap oscuro a 140 con campanas", "una instrumental de pop con piano y cuerdas"}) {
        const std::string on = withOnly(text, true), off = withOnly(on, false);
        if (!parseRequest(on).request.only || off != text) std::printf("  %s → %s → %s\n", text, on.c_str(), off.c_str());
        CHECK(parseRequest(on).request.only && !parseRequest(text).request.only);
        CHECK(off == text);
        CHECK(parseRequest(on).request.want == parseRequest(text).request.want);
    }
    CHECK(withOnly("trap triste", true) == "trap triste");   // sin nadie elegido no hay de quién decirlo
    CHECK(!parseRequest(withOnly("una balada solo a piano", false)).request.only);
    CHECK(!parseRequest(withOnly("piano y nada más", false)).request.only);
    // Con «solo a piano», «Sin batería» está encendido: al tocarlo vuelve la batería, y al tocarlo otra vez se va.
    const std::string drums = withoutPart("balada solo a piano", Facet::Drums, false);
    CHECK(!parseRequest(drums).request.noDrums && parseRequest(drums).request.only && parseRequest(drums).request.noBass);
    CHECK(parseRequest(withoutPart(drums, Facet::Drums, true)).request.noDrums);
    // Y elegir otro instrumento lo suma a los que tocan.
    const auto both = parseRequest(withSound("balada solo a piano", Sound::Strings, true));
    CHECK(both.request.only && both.request.want.size() == 2 && both.notUnderstood.empty());
}
