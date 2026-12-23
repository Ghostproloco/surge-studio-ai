// Pruebas de las canciones cantadas: que se puedan cantar (registro, acentos, respiraciones), que el estribillo se
// repita, que la instrumental deje sitio, y su paso al proyecto, al .mid y a la petición para el cantante.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "dsp/analysis/loudness.h"
#include "engine/rendering/render_graph.h"
#include "engine/timeline/history.h"
#include "engine/timeline/midi_edit.h"
#include "services/export/exporter.h"
#include "services/midi/smf.h"
#include "services/projects/project_io.h"
#include "services/song/song.h"
#include "services/song/song_internal.h"
#include "song_letras.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surge::song;
using namespace surgetest;

namespace {

SongRequest ask(const songtest::Letra& l, uint32_t seed = 1) {
    SongRequest r = requestFrom(l.text, l.style, seed);
    r.voice = {l.low, l.mid, l.high};
    return r;
}
const songtest::Letra& letra(const std::string& key) {
    for (const songtest::Letra& l : songtest::letras())
        if (key == l.key) return l;
    return songtest::letras()[0];
}
// Notas de una línea respecto al principio de su hueco.
std::vector<std::vector<int>> relative(const SungLine& l) {
    std::vector<std::vector<int>> v;
    for (const auto& s : l.notes) {
        std::vector<int> x;
        for (const SungNote& n : s) x.insert(x.end(), {n.start - l.from, n.length, n.pitch, n.velocity});
        v.push_back(x);
    }
    return v;
}
// Esa línea y, como mucho, las voces que la acompañan (su doble, su coro: "d1-2", "u1-2").
bool onlyLine(const std::vector<std::string>& ids, const std::string& id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end() && std::all_of(ids.begin(), ids.end(), [&](const std::string& x) { return x.substr(1) == id.substr(1); });
}
voice::VoiceCard card(double low, double mid, double high) {
    voice::VoiceCard c;
    c.path = "/voces/mi voz.surgevoice";
    c.name = "mi voz";
    c.rights = {"own", "", "2026-12-22", "", "", true};
    c.info = {{"range", {{"low", low}, {"mid", mid}, {"high", high}}}};
    return c;
}
SingOptions singTo(const std::string& dir) {
    SingOptions o;
    o.outDir = dir;
    o.baseDir = "/modelos";
    o.guideDir = "/guia";
    return o;
}
// La instrumental y la melodía en un proyecto, sin medir niveles (aquí no se escucha).
Project projectWith(const Song& s) {
    beat::BuildOptions o;
    o.balance = o.master = false;
    const beat::BeatBuild b = beat::build(s.beat, o);
    CHECK(b.ok);
    Project p = b.project;
    ApplyResult r;
    std::string error;
    CHECK(apply(p, s, {}, r, error));
    CHECK(error.empty());
    return p;
}

// Da la canción por cantada, con su voz puesta: un clip que la ocupa entera.
void giveVoice(Project& p, Song s) {
    for (const char* part : {"principal", "coros"}) {
        Track& t = edit::addTrack(p, part, TrackRole::LeadVocal);
        Clip c;
        c.id = newId(), c.mediaId = "voz", c.start = p.song.start, c.length = int64_t(s.ticks() * p.samplesPerBeat() / 960.0);
        t.clips.push_back(c);
        p.song.tracks.emplace_back(part, t.id);
    }
    markSung(s, pendingLines(s));
    store(p, s);
}

}  // namespace

TEST(cancion_se_puede_cantar) {
    double strong = 0, chord = 0;
    int n = 0;
    for (const songtest::Letra& l : songtest::letras())
        for (uint32_t seed = 1; seed <= 4; ++seed) {
            const Song s = song::compose(ask(l, seed));
            CHECK(s.ok);
            if (!s.ok) continue;
            const SongStats m = measure(s);
            const int failed = g_failures;
            CHECK(m.lines > 0 && m.syllables > 0);
            CHECK(m.stressStrong >= 72);                    // los acentos de las palabras, en parte fuerte
            CHECK(m.weakDown <= 14);                        // y las sílabas átonas casi nunca en el uno
            CHECK(m.low >= s.low - 1 && m.high <= s.high + 1);   // dentro del registro de esa voz
            CHECK(s.high - s.low <= 21 && m.high - m.low <= 19);
            CHECK(m.maxLeap <= 9 && m.bigLeaps <= 6);       // sin saltos que no se pueden afinar
            CHECK(m.stepwise >= 62);
            CHECK(m.rateMax <= 7.6 && m.rateMean <= 5.6);   // hay tiempo de decirlo
            CHECK(m.restMin >= 0.18);                       // y de respirar entre una línea y la siguiente
            CHECK(m.chordOrColor >= 88);
            if (g_failures > failed) std::printf("  %s, semilla %u: %s\n", l.key, seed, s.describe().c_str());
            strong += m.stressStrong;
            chord += m.chordStrong;
            ++n;
        }
    CHECK(strong / n >= 90);
    CHECK(chord / n >= 84);
}

TEST(cancion_hombre_y_mujer) {
    // La misma letra para tres voces: cada una canta en su sitio y la canción sigue siendo la misma en forma y ritmo.
    for (const char* key : {"pop", "trap", "balada", "corrido", "reggaeton"}) {
        double before = 0;
        for (const char* reg : {"grave", "media", "aguda"}) {
            SongRequest r = ask(letra(key));
            r.voice = voice::rangeForRegister(reg);
            const Song s = song::compose(r);
            CHECK(s.ok);
            const SongStats m = measure(s);
            const double low = pitch::hzToMidi(r.voice.low), high = pitch::hzToMidi(r.voice.high), mid = pitch::hzToMidi(r.voice.mid);
            CHECK(m.low >= low - 1 && m.high <= high + 5);   // un poco por encima de lo que habla, que es donde canta
            const double center = 0.5 * (m.verseCenter + m.chorusCenter);
            CHECK(std::fabs(center - mid) <= 7);
            CHECK(center > before);
            before = center;
        }
    }
    // «Más grave» o «más aguda» mueve la melodía.
    SongRequest r = ask(letra("pop"));
    const double a = measure(song::compose(r)).verseCenter;
    r.transpose = -3;
    CHECK(measure(song::compose(r)).verseCenter < a - 0.8);
}

TEST(cancion_estribillo) {
    for (const songtest::Letra& l : songtest::letras()) {
        const Song s = song::compose(ask(l));
        std::map<int, std::vector<const SungLine*>> first;
        int choruses = 0;
        const Lyrics lyr = readLyrics(l.text);
        for (size_t i = 0; i < s.sections.size(); ++i) {
            if (s.sections[i].kind != beat::SectionKind::Chorus || s.sections[i].lyric < 0) continue;
            ++choruses;
            const int same = lyr.sections[size_t(s.sections[i].lyric)].sameAs, id = same >= 0 ? same : s.sections[i].lyric;
            std::vector<const SungLine*> v;
            for (const SungLine& x : s.parts[0].lines)
                if (x.section == int(i)) v.push_back(&x);
            const auto [it, fresh] = first.emplace(id, v);
            if (fresh) continue;
            CHECK(it->second.size() == v.size());
            // El estribillo que vuelve es el mismo, nota por nota. (La primera nota puede moverse si la frase de antes
            // acaba tarde.)
            for (size_t k = 0; k < std::min(v.size(), it->second.size()); ++k) {
                const bool same = relative(*v[k]) == relative(*it->second[k]);
                if (!same) std::printf("  %s: %s no canta lo mismo que %s\n", l.key, v[k]->id.c_str(), it->second[k]->id.c_str());
                CHECK(same);
            }
        }
        CHECK(choruses >= 2);
        // Se reconoce: más agudo que el verso, y alguna de sus frases ya ha sonado antes dentro de él.
        const SongStats m = measure(s);
        CHECK(m.chorusCenter >= m.verseCenter + 1.0);
        CHECK(m.chorusRepeat >= 50);
    }
}

TEST(cancion_instrumental_deja_sitio) {
    for (const songtest::Letra& l : songtest::letras())
        for (uint32_t seed = 1; seed <= 2; ++seed) {
            const Song s = song::compose(ask(l, seed));
            const beat::BeatPlan plan = beat::compose(s.beat);
            // La forma es la que pide la letra, compás a compás.
            CHECK(plan.sections.size() == s.sections.size());
            for (size_t i = 0; i < std::min(plan.sections.size(), s.sections.size()); ++i)
                CHECK(plan.sections[i].firstBar == s.sections[i].firstBar && plan.sections[i].bars == s.sections[i].bars && plan.sections[i].kind == s.sections[i].kind);
            CHECK(plan.bpm == s.bpm && plan.key == s.key && plan.chords.size() == s.chords.size());
            // Mientras se canta no suena su melodía, y casi nada choca.
            const Clash c = countClashes(s, plan);
            CHECK(c.leadOver == 0);
            CHECK(c.semitones * 100 <= measure(s).notes * 5);
        }
    // Sin voz, la melodía de la instrumental sí suena en el verso.
    Song s = song::compose(ask(letra("trap")));
    beat::BeatRequest alone = s.beat;
    alone.sung.clear();
    CHECK(countClashes(s, beat::compose(alone)).leadOver > 10);
    // La petición viaja con la instrumental: se puede guardar y volver a leer.
    beat::BeatRequest back;
    CHECK(beat::requestFromText(beat::requestToText(s.beat), back) && back == s.beat);
}

TEST(cancion_misma_semilla_mismo_resultado) {
    for (const char* key : {"trap", "pop", "corrido", "lofi"}) {
        const SongRequest r = ask(letra(key), 7);
        const Song a = song::compose(r), b = song::compose(r);
        CHECK(a == b);
        const Song c = song::compose(ask(letra(key), 8));
        CHECK(!(a.parts[0] == c.parts[0]));
    }
    // Una huella fija: si cambia sin querer, se nota.
    const std::vector<SongRequest> v = proposals(ask(letra("reggaeton")), 4);
    CHECK(v.size() == 4);
    for (size_t i = 0; i < v.size(); ++i)
        for (size_t j = i + 1; j < v.size(); ++j) CHECK(!(song::compose(v[i]).parts[0] == song::compose(v[j]).parts[0]));
}

TEST(cancion_otra_melodia_para_una_linea) {
    const Song a = song::compose(ask(letra("reggaeton")));
    Song b = a;
    CHECK(rewriteLine(b, "v1-2", 5));
    int changed = 0;
    for (size_t i = 0; i < a.parts[0].lines.size(); ++i) {
        const bool same = a.parts[0].lines[i].notes == b.parts[0].lines[i].notes;
        changed += same ? 0 : 1;
        CHECK(same || a.parts[0].lines[i].id == "v1-2");
    }
    CHECK(changed == 1);
    // Sigue cabiendo entre sus vecinas.
    const SungLine *l = b.find("v1-2"), *prev = b.find("v1-1"), *next = b.find("v1-3");
    CHECK(l && prev && next && l->start() > prev->end() && l->end() < next->start());
    // La misma semilla da la misma melodía; otra, otra.
    Song c = a, d = a;
    rewriteLine(c, "v1-2", 5);
    rewriteLine(d, "v1-2", 6);
    CHECK(c == b);
    CHECK(d.find("v1-2")->notes != b.find("v1-2")->notes);
    // En el estribillo se puede pedir que cambie en todos.
    Song e = a;
    CHECK(rewriteLine(e, "c1-1", 9, true));
    CHECK(relative(*e.find("c1-1")) == relative(*e.find("c2-1")));
    CHECK(relative(*e.find("c1-1")) != relative(*a.find("c1-1")));
    CHECK(!rewriteLine(e, "z9-9", 1));
    // Y vuelve a hacer falta cantar solo lo cambiado.
    Song f = a;
    markSung(f, pendingLines(f));
    CHECK(pendingLines(f).empty());
    rewriteLine(f, "v1-2", 5);
    CHECK(pendingLines(f) == std::vector<std::string>{"v1-2"});
    // «Otra toma»: la melodía no se mueve, pero esa línea (y solo esa) hay que volver a cantarla. Se guarda y se conserva
    // al cambiar otra cosa de la canción.
    Song g = a;
    markSung(g, pendingLines(g));
    CHECK(anotherTake(g, "c1-1") && !anotherTake(g, "z9-9"));
    CHECK(g.find("c1-1")->notes == a.find("c1-1")->notes && g.find("c1-1")->take == 1);
    CHECK(pendingLines(g) == std::vector<std::string>{"c1-1"});
    markSung(g, pendingLines(g));
    CHECK(pendingLines(g).empty());
    Song back;
    CHECK(songFromText(songToText(g), back) && back == g && pendingLines(back).empty());
    CHECK(pendingLines(recompose(g.request, g)).empty());
    CHECK(anotherTake(g, "c1-1") && g.find("c1-1")->take == 2);
}

TEST(cancion_respeta_lo_cambiado_a_mano) {
    Song a = song::compose(ask(letra("pop")));
    SungLine* l = a.find("v1-3");
    CHECK(l != nullptr);
    if (!l) return;
    std::vector<std::vector<SungNote>> mine = l->notes;
    for (auto& s : mine)
        for (SungNote& n : s) n.pitch += 1;
    CHECK(setLineNotes(a, "v1-3", mine));
    CHECK(a.find("v1-3")->edited);
    // Otra melodía para el resto: esa línea se queda como la dejó.
    SongRequest r = a.request;
    r.seeds.melody = 999;
    r.beat.key = a.beat.key;
    const Song b = recompose(r, a);
    CHECK(b.ok && b.find("v1-3")->notes == mine && b.find("v1-3")->edited);
    CHECK(b.find("v1-1")->notes != a.find("v1-1")->notes);
    // Si cambia la tonalidad, sus notas van detrás.
    SongRequest up = a.request;
    up.beat.key = (a.key + 2) % 12;
    const Song c = recompose(up, a);
    CHECK(c.key == up.beat.key);
    for (size_t i = 0; i < mine.size(); ++i)
        for (size_t j = 0; j < mine[i].size(); ++j) CHECK(c.find("v1-3")->notes[i][j].pitch == mine[i][j].pitch + 2);
    // Notas que no casan con la línea se rechazan.
    CHECK(!setLineNotes(a, "v1-3", {}));
}

TEST(cancion_cambiar_un_verso_no_mueve_los_demas) {
    int tried = 0, stay = 0, others = 0, music = 0;
    double strong = 0, fresh = 0, close = 0;
    for (const songtest::Letra& l : songtest::letras()) {
        const SongRequest r = ask(l, 5);
        Song a = song::compose(r);
        CHECK(a.ok);
        markSung(a, pendingLines(a), "voz");
        for (size_t i = tried % 3; i < a.parts[0].lines.size(); i += 4) {
            const SungLine& old = a.parts[0].lines[i];
            if (old.empty()) continue;
            const char* words = tried % 2 ? "Ya no quiero verte" : "Con esa mirada encendiste la noche";
            SongRequest q = r;
            q.lyrics = withLyricLine(r.lyrics, old.line.source, words);
            const Song b = recompose(q, a);
            CHECK(b.ok && b.sungBy == "voz");
            ++tried;
            // Lo nuevo se canta con las palabras nuevas, dentro de su sitio y sin pisar a las vecinas.
            for (const VoicePart& p : b.parts) {
                if (p.id != "principal") continue;
                for (size_t k = 0; k < p.lines.size(); ++k) {
                    const SungLine& x = p.lines[k];
                    if (x.empty()) continue;
                    if (k + 1 < p.lines.size() && !p.lines[k + 1].empty()) CHECK(x.end() <= p.lines[k + 1].start());
                    if (x.line.text != words) continue;
                    CHECK(x.notes.size() == x.line.syllables.size());
                    for (const auto& v : x.notes)
                        for (const SungNote& n : v) CHECK(n.pitch >= b.low - 1 && n.pitch <= b.high + 1 && n.length > 0);
                    if (x.id != old.id) continue;
                    // Los acentos caen igual de bien que en una canción escrita de cero, y la melodía es la que había.
                    const auto accents = [&](Song s) {
                        const SungLine* one = s.find(x.id);
                        if (!one) return 0.0;
                        s.parts[0].lines = {*one};
                        return measure(s).stressStrong;
                    };
                    strong += accents(b);
                    fresh += accents(song::compose(q));
                    double off = 0;
                    for (const auto& v : x.notes) {
                        double near = 1e9, pitch = 0;
                        for (const auto& w : old.notes)
                            if (std::fabs(double(w[0].start - old.from - v[0].start + x.from)) < near) near = std::fabs(double(w[0].start - old.from - v[0].start + x.from)), pitch = w[0].pitch;
                        off += std::fabs(v[0].pitch - pitch) <= 2 ? 1 : 0;
                    }
                    close += off / double(x.notes.size());
                }
            }
            if (b.seconds() != a.seconds()) continue;
            ++stay;
            music += b.beat == a.beat ? 1 : 0;
            for (const std::string& id : pendingLines(b))
                if (const SungLine* x = b.find(id); x && x->line.text != words) ++others;
        }
    }
    std::printf("  %d cambios: %d sin cambiar la duración, %d con la misma música, %d versos vecinos movidos; acentos %.0f %% (de cero, %.0f %%), notas cerca de las de antes %.0f %%\n", tried, stay, music,
                others, strong / tried, fresh / tried, 100 * close / tried);
    CHECK(tried > 60);
    CHECK(stay * 10 >= tried * 9);        // la canción casi nunca cambia de duración
    CHECK(others * 50 <= stay);           // y los demás versos no hay que volver a cantarlos
    CHECK(music * 100 >= stay * 93);      // ni volver a hacer la música
    CHECK(strong > 85 * tried && strong > fresh - 7 * tried);   // los acentos siguen cayendo en su sitio, aunque la frase vaya más apretada
    CHECK(close > 0.75 * tried);          // y se reconoce la melodía
    // Mismas sílabas y mismos acentos: ni una nota distinta.
    SongRequest r = ask(letra("reggaeton"));
    const Song a = song::compose(r);
    const SungLine* v = a.find("v1-2");
    CHECK(v && v->line.text == "Con ese vestido encendiste el salón");
    if (!v) return;
    r.lyrics = withLyricLine(r.lyrics, v->line.source, "Con ese vestido encendiste el balcón");
    const Song b = recompose(r, a);
    CHECK(b.find("v1-2")->notes == v->notes && b.find("v1-2")->line.text != v->line.text && b.find("v1-2")->line.syllables != v->line.syllables);
    CHECK(b.beat == a.beat);
    // Cambiar solo quién acompaña tampoco toca la melodía.
    SongRequest alone = a.request;
    alone.doubles = alone.harmonies = alone.adlibs = 0;
    const Song c = recompose(alone, a);
    CHECK(c.parts.size() <= 2);
    for (size_t i = 0; i < a.parts[0].lines.size(); ++i) CHECK(c.parts[0].lines[i].notes == a.parts[0].lines[i].notes);
}

TEST(cancion_en_texto_ida_y_vuelta) {
    for (const songtest::Letra& l : songtest::letras()) {
        Song a = song::compose(ask(l, 3));
        rewriteLine(a, a.parts[0].lines[1].id, 4);
        markSung(a, {a.parts[0].lines[0].id}, "voz");
        Song b;
        CHECK(songFromText(songToText(a), b));
        CHECK(a == b);
    }
    Song x;
    CHECK(!songFromText("", x) && !songFromText("{}", x) && !songFromText("{\"v\":99}", x));
    std::string t = songToText(song::compose(ask(letra("lofi"))));
    CHECK(!songFromText(t.substr(0, t.size() / 2), x));
}

TEST(cancion_peticion_para_el_cantante) {
    const Song s = song::compose(ask(letra("rnb")));
    SingJob job;
    std::string error;
    // Sin permiso no canta nadie.
    voice::VoiceCard none = card(147, 208, 349);
    none.rights = {};
    CHECK(!makeSingJob(s, none, singTo("/salida"), job, error) && error.find("permiso") != std::string::npos);
    CHECK(makeSingJob(s, card(147, 208, 349), singTo("/salida"), job, error));
    const nlohmann::json& j = job.request;
    for (const char* k : {"model", "index", "base_dir", "guide_dir", "output", "accent", "guide_voice", "device", "precision", "cancel_file"}) CHECK(j.contains(k) && j[k].is_string());
    CHECK(j["accent"] == "latino" && j["out_sr"] == 48000 && j["parts"].is_array() && j["parts"].size() == job.outputs.size());
    for (const char* k : {"glide", "vibrato", "tune", "energy", "breath", "loose"}) CHECK(j["style"].contains(k) && j["style"][k].get<double>() >= 0 && j["style"][k].get<double>() <= 1);
    CHECK_NEAR(j["seconds"].get<double>(), s.seconds(), 0.01);
    std::set<std::string> roles;
    size_t syllables = 0;
    for (const auto& p : j["parts"]) {
        roles.insert(p["role"].get<std::string>());
        double last = 0;
        for (const auto& l : p["lines"]) {
            CHECK(l["id"].is_string() && l["text"].is_string() && !l["syllables"].empty());
            int word = 0;
            for (const auto& y : l["syllables"]) {
                syllables += p["id"] == "principal";
                CHECK(y["phones"].is_array() && !y["phones"].empty() && y["stress"].is_boolean() && y["word"].get<int>() >= word);
                word = y["word"].get<int>();
                for (const auto& n : y["notes"]) {
                    // Una voz canta una nota a la vez, sin pisarse, y hay sitio para la primera consonante.
                    CHECK(n["t"].get<double>() >= last - 1e-4 && n["t"].get<double>() >= 0.08 && n["d"].get<double>() > 0.05);
                    last = n["t"].get<double>() + n["d"].get<double>();
                    CHECK(n["midi"].get<int>() > 30 && n["midi"].get<int>() < 90 && n["vel"].get<double>() > 0 && n["vel"].get<double>() <= 1);
                }
            }
        }
        CHECK(last <= j["seconds"].get<double>() + 1e-3);
    }
    CHECK(syllables == size_t(measure(s).syllables));
    CHECK(roles.count("lead") && roles.count("harmony"));
    // Los dobles son otras tomas: su semilla, y unas milésimas detrás de la principal y distintas entre sí.
    {
        SingJob t;
        CHECK(makeSingJob(song::compose(ask(letra("trap"))), card(98, 139, 233), singTo("/salida"), t, error));
        std::map<std::string, nlohmann::json> of;
        for (const auto& p : t.request["parts"]) of[p["id"].get<std::string>()] = p;
        CHECK(of.count("doble-izq") && of.count("doble-der"));
        if (of.count("doble-izq") && of.count("doble-der")) {
            CHECK(of["principal"]["seed"] == t.request["seed"] && of["doble-izq"]["seed"] != of["doble-der"]["seed"] && of["doble-izq"]["seed"] != of["principal"]["seed"]);
            const auto first = [](const nlohmann::json& l) { return l["syllables"][0]["notes"][0]["t"].get<double>(); };
            for (size_t i = 0; i < of["doble-izq"]["lines"].size(); ++i) {
                const auto& left = of["doble-izq"]["lines"][i];
                const auto& right = of["doble-der"]["lines"][i];
                double lead = -1;
                for (const auto& l : of["principal"]["lines"])
                    if (l["id"] == left["id"]) lead = first(l);
                CHECK(lead > 0 && first(left) - lead >= 0.005 && first(right) - lead <= 0.025 && std::fabs(first(left) - first(right)) >= 0.0009);
            }
        }
    }
    // Solo una línea: la petición es corta y sus tiempos cuentan desde su propio principio.
    SingOptions one = singTo("/salida");
    one.lines = {"v2-2"};
    SingJob part;
    CHECK(makeSingJob(s, card(147, 208, 349), one, part, error));
    CHECK(part.lines == one.lines && part.origin > 5 && part.seconds < 16);
    const double t0 = part.request["parts"][0]["lines"][0]["syllables"][0]["notes"][0]["t"].get<double>();
    CHECK_NEAR(t0 + part.origin, s.secondsOf(s.find("v2-2")->start()), 0.001);
    CHECK(t0 >= 0.9);
    // El silencio que tiene delante es el de la canción entera, cantada suelta o con las demás; y dice qué toma es.
    const auto lineOf = [](const SingJob& j, const std::string& id) {
        for (const auto& l : j.request["parts"][0]["lines"])
            if (l["id"] == id) return l;
        return nlohmann::json();
    };
    const nlohmann::json alone = lineOf(part, "v2-2"), among = lineOf(job, "v2-2");
    CHECK(alone["gap"] == among["gap"] && alone["take"] == 0);
    CHECK_NEAR(alone["gap"].get<double>(), s.secondsOf(s.find("v2-2")->start()) - s.secondsOf(s.find("v2-1")->end()), 0.001);
    Song again = s;
    CHECK(anotherTake(again, "v2-2"));
    CHECK(makeSingJob(again, card(147, 208, 349), one, part, error) && lineOf(part, "v2-2")["take"] == 1);
    one.lines = {"no-existe"};
    CHECK(!makeSingJob(s, card(147, 208, 349), one, part, error) && !error.empty());
}

TEST(cancion_en_el_proyecto) {
    const Song s = song::compose(ask(letra("trap")));
    Project p = projectWith(s);
    const Track* t = p.findTrack(p.song.melodyId);
    CHECK(t && t->isInstrument());
    if (!t) return;
    // Un clip por parte cantada; las sílabas, en las notas.
    size_t notes = 0, withText = 0, sung = 0;
    std::set<int> sections;
    for (const Clip& c : t->clips)
        for (const MidiNote& n : c.notes) ++notes, withText += n.text.empty() ? 0 : 1;
    for (const SungLine& l : s.parts[0].lines) {
        sections.insert(l.section);
        for (const auto& v : l.notes) sung += v.size();
    }
    CHECK(notes == sung && withText == sung && t->clips.size() == sections.size());
    for (size_t i = 0; i + 1 < t->clips.size(); ++i) CHECK(t->clips[i].end() <= t->clips[i + 1].start);
    CHECK(p.lyrics.size() == s.parts[0].lines.size());
    // Suenan todas: ninguna cae fuera de su clip.
    size_t audible = 0;
    for (const Clip& c : t->clips) audible += midi::audibleNotes(c).size();
    CHECK(audible == sung);
    // Recién puesta, no hay nada cambiado a mano.
    Song now;
    CHECK(currentSong(p, now));
    CHECK(now == s);
    // La música que apunta el proyecto es la que apunta la canción: al cambiar unas palabras se sabe que no hay que rehacerla.
    beat::BeatRequest music;
    CHECK(beat::currentRequest(p, music) && music == now.beat);
    SongRequest words = now.request;
    words.lyrics = withLyricLine(words.lyrics, now.find("v1-2")->line.source, "Ya no quiero verte");
    CHECK(recompose(words, now).beat == music);

    // Guardar y abrir: vuelven la letra de las notas y la canción.
    std::string error, text = serializeProject(p, MediaPool{}, tempDir("cancion"));
    Project back;
    std::vector<MediaRef> media;
    CHECK(deserializeProject(text, tempDir("cancion"), back, media, error));
    CHECK(back.song == p.song);
    const Track* bt = back.findTrack(p.song.melodyId);
    CHECK(bt && bt->clips.size() == t->clips.size());
    if (bt && bt->clips.size() == t->clips.size())
        for (size_t i = 0; i < t->clips.size(); ++i) CHECK(bt->clips[i].notes == t->clips[i].notes);
    Song opened;
    CHECK(currentSong(back, opened) && opened == s);
    // Volver a ponerla no crea otra pista ni cambia los clips de identidad.
    const size_t before = p.tracks.size();
    const std::string clip = t->clips[0].id;
    ApplyResult r;
    CHECK(apply(p, s, {}, r, error) && p.tracks.size() == before && r.trackId == p.song.melodyId && p.findTrack(r.trackId)->clips[0].id == clip);
}

TEST(cancion_en_un_proyecto_con_cosas) {
    const Song s = song::compose(ask(letra("perreo")));
    beat::BuildOptions o;
    o.balance = o.master = false;
    const beat::BeatBuild b = beat::build(s.beat, o);
    // Un proyecto con una guitarra de la persona y otro tempo; la canción entra en el segundo 20.
    Project p;
    p.bpm = 100;
    const auto guitar = mediaFrom(sine(1, p.sampleRate * 4, p.sampleRate, 220, 0.2f), "guitarra.wav");
    const std::string mine = edit::addTrack(p, "Mi guitarra", TrackRole::Other).id;
    edit::addClip(p, mine, *guitar, 0);
    const Track before = *p.findTrack(mine);
    beat::ApplyOptions at;
    at.at = int64_t(p.sampleRate) * 20;
    beat::ApplyResult br;
    ApplyResult r;
    std::string error;
    CHECK(beat::apply(p, b, at, br, error) && apply(p, s, {}, r, error));
    CHECK(p.song.start == p.beat.start && p.song.start >= at.at / 2);
    const auto firstNote = [&] {
        int64_t v = INT64_MAX;
        for (const Clip& c : p.findTrack(p.song.melodyId)->clips)
            for (const midi::AbsNote& n : midi::audibleNotes(c)) v = std::min(v, n.start);
        return v;
    };
    const int64_t expected = p.song.start + int64_t(std::llround(double(s.parts[0].lines[0].start()) * p.samplesPerBeat() / beat::kTicksPerBeat));
    CHECK(std::llabs(firstNote() - expected) <= 2);
    const Track* after = p.findTrack(mine);
    CHECK(after && after->clips.size() == 1 && after->clips[0].start == before.clips[0].start && after->clips[0].mediaId == before.clips[0].mediaId);
    // La persona mueve la canción entera cuatro compases: sigue siendo la misma, sin líneas cambiadas, y las voces
    // caen en el sitio nuevo.
    const int64_t move = int64_t(p.samplesPerBar()) * 4;
    for (Track& t : p.tracks)
        if (t.id != mine)
            for (Clip& c : t.clips) c.start += move;
    Song now;
    CHECK(currentSong(p, now) && now == s);
    SingJob job;
    CHECK(makeSingJob(now, card(98, 139, 233), singTo("/salida"), job, error));
    PlaceResult placed;
    CHECK(placeVoices(p, now, job, {{"principal", mediaFrom(sine(1, int64_t(job.seconds * p.sampleRate), p.sampleRate, 220, 0.2f), "principal.wav")}}, {}, placed, error));
    CHECK(placed.trackIds.size() == 1);
    if (placed.trackIds.size() == 1) CHECK(std::llabs(p.findTrack(placed.trackIds[0])->clips[0].start - (p.beat.start + move)) <= 2);
}

TEST(cancion_cambios_en_el_piano_roll) {
    const Song s = song::compose(ask(letra("pop")));
    Project p = projectWith(s);
    const SungLine& target = *s.find("v1-2");
    const auto clipOf = [&](const SungLine& l) -> Clip& {
        Track* t = p.findTrack(p.song.melodyId);
        for (Clip& c : t->clips)
            for (const MidiNote& n : c.notes)
                if (std::llabs(c.start + n.start - int64_t(std::llround(double(l.start()) * p.samplesPerBeat() / 960.0))) < 4) return c;
        return t->clips[0];
    };
    const auto indexAt = [&](Clip& c, int tick) {
        int best = 0;
        for (size_t i = 0; i < c.notes.size(); ++i)
            if (std::llabs(c.start + c.notes[i].start - int64_t(double(tick) * p.samplesPerBeat() / 960.0)) < std::llabs(c.start + c.notes[size_t(best)].start - int64_t(double(tick) * p.samplesPerBeat() / 960.0)))
                best = int(i);
        return best;
    };
    giveVoice(p, s);
    // Subir una nota: solo esa línea queda tocada y es la única que hay que volver a cantar.
    Clip& c = clipOf(target);
    const int third = indexAt(c, target.notes[2][0].start);
    c.notes[size_t(third)].pitch += 2;
    Song a;
    CHECK(currentSong(p, a));
    CHECK(a.find("v1-2")->edited && a.find("v1-2")->notes[2][0].pitch == target.notes[2][0].pitch + 2);
    CHECK(onlyLine(pendingLines(a), "v1-2"));
    CHECK(!a.find("v1-1")->edited && a.find("v1-1")->notes == s.find("v1-1")->notes);
    // Partir una nota en dos sin escribir nada: es un adorno de su sílaba.
    MidiNote extra = c.notes[size_t(third)];
    extra.start += extra.length / 2;
    extra.length /= 2;
    extra.pitch += 1;
    extra.text.clear();
    c.notes[size_t(third)].length /= 2;
    c.notes.push_back(extra);
    CHECK(currentSong(p, a));
    CHECK(a.find("v1-2")->notes[2].size() == 2 && a.find("v1-2")->notes[3].size() == target.notes[3].size());
    // Borrar una nota: su sílaba no se pierde, y se avisa.
    c.notes.pop_back();
    midi::deleteNotes(c, {third});
    std::vector<std::string> warnings;
    Song b;
    CHECK(songFromText(p.song.recipe, b));
    const std::vector<std::string> edited = readEdits(p, b, &warnings);
    CHECK(onlyLine(edited, "v1-2"));
    CHECK(warnings.size() == 1 && warnings[0].find("no tiene nota") != std::string::npos);
    for (const auto& v : b.find("v1-2")->notes) CHECK(!v.empty());
    // Otra nota encima de una que ya canta: la voz se queda con la de la sílaba, y se avisa.
    const SungLine& near = *s.find("v1-1");
    Clip& d = clipOf(near);
    MidiNote over = d.notes[size_t(indexAt(d, near.notes[1][0].start))];
    over.pitch += 4;
    over.length *= 2;
    over.text.clear();
    d.notes.push_back(over);
    warnings.clear();
    CHECK(currentSong(p, a, &warnings));
    CHECK(warnings.size() == 2 && warnings[0].find("a la vez") != std::string::npos);
    CHECK(!a.find("v1-1")->edited && a.find("v1-1")->notes == near.notes);
}

// El nombre del proyecto sale del estribillo, sin palabras colgando al final.
// "Otra toma del segundo verso", "cambia el estribillo por...": de lo que se dice, a las líneas y a la letra.
TEST(cancion_encontrar_lo_que_se_nombra) {
    const std::string lyrics = "[Verso 1]\nLa brisa del puerto me trajo tu voz\nVenías cantando, descalza, hacia el sol\n\n[Estribillo]\nMueve la marea\nMueve el corazón\n\n[Verso 2]\nNo traje maletas, no traje reloj\nMe traje las ganas de verte y ya estoy\n\n[Estribillo]";
    const Song s = song::compose(requestFrom(lyrics, "pop", 1));
    CHECK(s.ok);
    const auto said = [&](const std::string& where) {
        std::string t;
        for (const std::string& id : findLines(s, where)) t += (t.empty() ? "" : " | ") + s.find(id)->line.text;
        return t;
    };
    CHECK(said("Verso 2") == "No traje maletas, no traje reloj | Me traje las ganas de verte y ya estoy");
    CHECK(said("Verso 1, línea 2") == "Venías cantando, descalza, hacia el sol");
    CHECK(said("Línea 3") == "Mueve la marea");
    CHECK(said("Línea 5") == "No traje maletas, no traje reloj");   // el estribillo repetido no cuenta dos veces
    CHECK(said("«DESCALZA hacia el sol»") == "Venías cantando, descalza, hacia el sol");
    CHECK(findLines(s, "Estribillo").size() == 4);                  // las dos vueltas
    CHECK(findLines(s, "Toda").size() == 8);
    CHECK(said("Puente").empty() && said("«nada de esto»").empty() && said("Verso 1, línea 9").empty());

    // La letra cambiada: esa parte y nada más. El estribillo está escrito una vez y suena dos.
    const auto with = [&](const std::string& where, const std::string& text) { return readLyrics(lyricsWith(s, where, text)); };
    const Lyrics verse = with("Verso 2", "Dime que te quedas\nAunque salga el sol\nAunque llueva fuera");
    CHECK(verse.sections.size() == 4 && verse.sections[2].lines.size() == 3 && verse.sections[2].lines[1].text == "Aunque salga el sol");
    CHECK(verse.sections[0].lines[0].text == "La brisa del puerto me trajo tu voz" && verse.sections[1].lines.size() == 2);
    const Lyrics chorus = with("Estribillo", "Ven conmigo esta noche");
    CHECK(chorus.sections[1].lines.size() == 1 && chorus.sections[3].lines.size() == 1 && chorus.sections[3].lines[0].text == "Ven conmigo esta noche");
    const Lyrics line = with("Verso 1, línea 1", "La luna del puerto me trajo tu voz");
    CHECK(line.sections[0].lines.size() == 2 && line.sections[0].lines[0].text == "La luna del puerto me trajo tu voz");
    // Entre comillas cambia esas palabras, no la línea entera, y respeta la puntuación de alrededor.
    CHECK(lyricLine(lyricsWith(s, "«descalza»", "despacio"), 3) == "Venías cantando, despacio, hacia el sol");
    CHECK(lyricsWith(s, "Puente", "nada").empty() && lyricsWith(s, "«no está»", "nada").empty());
    CHECK(lyricsWith(s, "Toda", "otra letra") == "otra letra");
}

TEST(cancion_titulo) {
    const auto title = [](const char* line) {
        SongRequest r;
        r.lyrics = std::string("[Verso]\nAyer dejé la puerta abierta\n[Estribillo]\n") + line + "\n";
        return song::compose(r).title;
    };
    CHECK(title("Domingo de sol") == "Domingo de sol");
    CHECK(title("Vuelve, que la casa no me habla") == "Vuelve");
    CHECK(title("Hoy todo me suena a la misma canción") == "Hoy todo me suena");
    CHECK(title("¿qué hago yo contigo?") == "Qué hago yo contigo");
}

// Al cambiar el tempo del proyecto la canción va detrás y hay que volver a cantarla. Si solo cambia la rejilla (es un
// ajuste de la aplicación) nada se ha movido y no hay nada que repetir.
TEST(cancion_cambia_el_tempo) {
    const Song s = song::compose(ask(letra("pop")));
    Project p = projectWith(s);
    giveVoice(p, s);
    Song now;
    Project grid = p;
    grid.bpm = s.bpm * 0.8;
    CHECK(currentSong(grid, now));
    CHECK(now.bpm == s.bpm && pendingLines(now).empty());

    Project fast = p;
    fast.bpm = s.bpm * 1.25;
    const double k = p.bpm / fast.bpm;
    const auto scaled = [&](int64_t v) { return int64_t(std::llround(double(v) * k)); };
    for (Track& t : fast.tracks)
        for (Clip& c : t.clips) {
            const int64_t was = c.start;
            c.start = scaled(was);
            c.length = scaled(was + c.length) - c.start;
            for (MidiNote& n : c.notes) {
                const int64_t a = scaled(was + n.start), b = scaled(was + n.start + n.length);
                n.start = a - c.start;
                n.length = b - a;
            }
        }
    CHECK(currentSong(fast, now));
    CHECK_NEAR(now.bpm, fast.bpm, 1e-6);
    for (const SungLine& l : now.parts[0].lines) CHECK(!l.edited);
    CHECK(pendingLines(now).size() == pendingLines(s).size());
    SingJob before, after;
    std::string error;
    CHECK(makeSingJob(s, card(165, 233, 392), singTo("/salida"), before, error) && makeSingJob(now, card(165, 233, 392), singTo("/salida"), after, error));
    const auto last = [](const SingJob& j) { return j.request["parts"][0]["lines"].back()["syllables"][0]["notes"][0]["t"].get<double>(); };
    CHECK_NEAR(last(after), last(before) * k, 0.01);
    // Y volver a componer respeta el tempo elegido.
    CHECK_NEAR(recompose(now.request, now).bpm, fast.bpm, 0.51);
}

// Los cambios de música se piden sobre lo que suena; la forma sigue siendo cosa de la letra, y la tonalidad, de la voz.
TEST(cancion_cambiar_la_musica) {
    const Song s = song::compose(ask(letra("reggaeton")));
    CHECK(s.request.beat.bpm == 0 && s.request.beat.key < 0);
    const beat::BeatRequest music = musicOf(s);
    CHECK(music.bpm == s.bpm && music.key == s.key && music.mode != 0 && music.palette == s.beat.palette && music.palette >= 0);
    const auto asked = [&](const char* t) { return recompose(withMusic(s, beat::parseRequest(t, &music, 5).request), s); };
    const Song slow = asked("más lenta"), fast = asked("más rápida"), strings = asked("con violines"), sol = asked("en sol menor");
    CHECK(slow.ok && slow.bpm <= s.bpm - 3 && slow.bpm > s.bpm * 0.85);
    CHECK(fast.ok && fast.bpm >= s.bpm + 3 && fast.bpm < s.bpm * 1.15);
    CHECK(slow.key == s.key && slow.chords == s.chords);
    // Lo que no se ha pedido se queda como está, y la tonalidad sigue libre por si la canta otra voz.
    CHECK(strings.bpm == s.bpm && strings.key == s.key && strings.chords == s.chords && strings.request.beat.key < 0);
    CHECK(sol.key == 7 && sol.request.beat.key == 7);
    // «Otra melodía con la misma música» es con la misma: solo se mueve la melodía de la instrumental, que calla al cantar.
    for (uint32_t seed = 2; seed < 12; ++seed) {
        SongRequest q = s.request;
        q.seeds = SongSeeds::from(seed);
        const Song other = recompose(q, s);
        CHECK(other.ok && other.key == s.key && other.chords == s.chords && !(other.parts[0].lines == s.parts[0].lines));
        for (beat::Part x : beat::changedParts(s.beat, other.beat)) CHECK(x == beat::Part::Lead || x == beat::Part::Counter);
        CHECK(other.request.beat.key < 0);
    }
    // Con la receta que guarda el proyecto (la forma ya hecha) no se pierde lo que se pidió sobre las partes.
    SongRequest r = ask(letra("pop"));
    r.beat.dropSections = {beat::SectionKind::Intro};
    const Song plain = song::compose(r);
    const SongRequest back = withMusic(plain, plain.beat);
    CHECK(back.beat.dropSections == r.beat.dropSections && back.beat.sections.empty() && back.beat.sung.empty() && back.beat.key < 0);
    const Song same = recompose(back, plain);
    CHECK(same.sections == plain.sections && same.bpm == plain.bpm && same.key == plain.key);
    CHECK(same.parts[0].lines == plain.parts[0].lines && same.beat == plain.beat);
}

// «Sin batería en los versos y con más violines»: la batería calla en los versos y suena en los estribillos. Antes se iba de toda la canción, y con ella los versos.
TEST(cancion_callar_la_bateria_en_los_versos) {
    using beat::Part, beat::SectionKind;
    const std::set<Part> drums = {Part::Kick, Part::Snare, Part::Hats, Part::Perc};
    for (const char* key : {"reggaeton", "trap", "pop"}) {
        const Song s = song::compose(ask(letra(key), 5));
        CHECK(s.ok);
        const beat::BeatRequest music = musicOf(s);
        for (const char* t : {"sin batería en los versos y con más violines", "quita la batería en las estrofas"}) {
            const beat::ParsedRequest q = beat::parseRequest(t, &music, 5);
            const Song b = recompose(withMusic(s, q.request), s);
            CHECK(b.ok && q.notUnderstood.empty() && b.sections == s.sections && b.parts == s.parts && b.bpm == s.bpm && b.key == s.key);
            const beat::BeatPlan was = beat::compose(s.beat), now = beat::compose(b.beat);
            for (const beat::PartPlan& p : was.parts) {
                if (!drums.count(p.part)) continue;
                const beat::PartPlan* const x = now.find(p.part);
                for (size_t i = 0; i < was.sections.size(); ++i) {
                    if (was.sections[i].kind == SectionKind::Verse) CHECK(!x || x->notes[i].empty());
                    else CHECK(x && x->notes[i] == p.notes[i]);
                }
            }
            for (const Part x : beat::changedParts(s.beat, b.beat)) CHECK(drums.count(x) || std::string(t).find("violines") != std::string::npos);
            // Se guarda con la canción, y el cambio de después no la devuelve.
            const beat::BeatRequest again = musicOf(b);
            CHECK(again.spots.size() == 1);
            const Song c = recompose(withMusic(b, beat::parseRequest("más lenta", &again, 6).request), b);
            CHECK(c.ok && c.beat.spots == b.beat.spots);
        }
    }
}

// Pedirla más lenta, más alta o para otra voz es pedir la misma canción: la melodía no cambia. Con otro ambiente cambian los
// acordes, pero cada verso se sigue diciendo igual.
TEST(cancion_la_misma_a_otro_tempo_altura_o_voz) {
    struct Kept {
        int lines = 0, same = 0, rhythm = 0, said = 0;   // said: cada sílaba en su sitio, aunque cambie un adorno
        std::set<int> shifts;
    };
    const auto compare = [](const Song& a, const Song& b, const char* part) {
        Kept k;
        const VoicePart *x = nullptr, *y = nullptr;
        for (const VoicePart& p : a.parts)
            if (p.id == part) x = &p;
        for (const VoicePart& p : b.parts)
            if (p.id == part) y = &p;
        if (!x || !y) return k;
        for (size_t i = 0; i < x->lines.size(); ++i) {
            ++k.lines;
            const SungLine& o = x->lines[i];
            if (i >= y->lines.size() || y->lines[i].id != o.id || y->lines[i].notes.size() != o.notes.size()) continue;
            const SungLine& n = y->lines[i];
            bool rhythm = true, said = true;
            for (size_t s = 0; said && s < o.notes.size(); ++s)
                said = o.notes[s].empty() == n.notes[s].empty() && (o.notes[s].empty() || o.notes[s][0].start - o.from == n.notes[s][0].start - n.from);
            k.said += said ? 1 : 0;
            std::set<int> by;
            for (size_t s = 0; rhythm && s < o.notes.size(); ++s) {
                rhythm = o.notes[s].size() == n.notes[s].size();
                for (size_t q = 0; rhythm && q < o.notes[s].size(); ++q) {
                    rhythm = o.notes[s][q].start - o.from == n.notes[s][q].start - n.from;
                    by.insert(n.notes[s][q].pitch - o.notes[s][q].pitch);
                }
            }
            k.rhythm += rhythm ? 1 : 0;
            if (rhythm && by.size() == 1) ++k.same, k.shifts.insert(*by.begin());
        }
        return k;
    };
    const auto form = [](const Song& s) {
        std::vector<int> v;
        for (const SongSection& x : s.sections) v.push_back(x.bars);
        return v;
    };
    const auto inside = [](const Song& s) {
        for (const SungLine& l : s.parts[0].lines)
            for (const auto& v : l.notes)
                for (const SungNote& q : v)
                    if (q.pitch < s.low - 1 || q.pitch > s.high + 1) return false;
        return true;
    };
    for (const char* key : {"reggaeton", "balada", "corrido", "trap"}) {
        SongRequest first = ask(letra(key), 5);
        first.voice = {131, 185, 294};
        const Song s = song::compose(first);
        CHECK(s.ok);
        const beat::BeatRequest music = musicOf(s);
        const auto asked = [&](const char* t) { return recompose(withMusic(s, beat::parseRequest(t, &music, 5).request), s); };
        for (const char* t : {"más lenta", "más rápida"}) {
            const Song b = asked(t);
            const Kept k = compare(s, b, "principal");
            CHECK(b.bpm != s.bpm && form(b) == form(s) && k.lines == int(s.parts[0].lines.size()));
            CHECK(k.rhythm == k.lines && k.same * 100 >= k.lines * 90 && k.shifts == std::set<int>{0});
        }
        // Un salto grande de tempo tampoco cambia los compases mientras se pueda cantar.
        const Song hundred = asked("a 100 bpm");
        const Kept h = compare(s, hundred, "principal");
        CHECK(hundred.bpm == 100 && form(hundred) == form(s) && h.rhythm * 100 >= h.lines * 90);
        // Más alta o más baja es la canción entera, y volver atrás la deja como estaba.
        for (int by : {2, -3, 9, -12}) {
            SongRequest q = s.request;
            q.transpose += by;
            const Song b = recompose(q, s);
            CHECK(b.key == ((s.key + by) % 12 + 12) % 12 && form(b) == form(s) && (b.request.beat.key < 0) == (s.request.beat.key < 0));
            for (const VoicePart& p : s.parts) {
                const Kept k = compare(s, b, p.id.c_str());
                CHECK(k.same == k.lines || p.role == VoiceRole::Harmony);   // los coros buscan su sitio dentro de lo que alcanza la voz
                if (p.role != VoiceRole::Harmony) CHECK(k.shifts == std::set<int>{by} || k.lines == 0);
            }
            CHECK(inside(b));
            const Song back = recompose(s.request, b);
            CHECK(back.parts == s.parts && back.key == s.key);
        }
        // Otra voz: el tono en el que ella canta a gusto.
        for (const voice::VoiceRange& v : {voice::VoiceRange{98, 139, 233}, voice::VoiceRange{196, 262, 440}}) {
            SongRequest q = s.request;
            q.voice = v;
            const Song b = recompose(q, s);
            const Kept k = compare(s, b, "principal");
            CHECK(b.key != s.key && k.same == k.lines && k.shifts.size() == 1 && inside(b) && form(b) == form(s));
            CHECK(!k.shifts.empty() && (*k.shifts.begin() < 0) == (v.mid < s.request.voice.mid));
        }
        const SongStats was = measure(s);
        for (const char* t : {"más oscura", "más alegre", "en la menor"}) {
            const Song b = asked(t);
            const Kept k = compare(s, b, "principal");
            const SongStats now = measure(b);
            CHECK(form(b) == form(s) && k.said * 100 >= k.lines * 90 && inside(b));
            CHECK(now.chordOrColor >= 93 && now.stressStrong >= was.stressStrong - 3);
        }
        // Lo retocado a mano se mueve con lo demás.
        Song mine = s;
        const std::string id = mine.parts[0].lines[1].id;
        std::vector<std::vector<SungNote>> notes = mine.parts[0].lines[1].notes;
        notes[0][0].pitch += 1;
        CHECK(setLineNotes(mine, id, notes));
        SongRequest q = mine.request;
        q.transpose += 2;
        const Song up = recompose(q, mine);
        const SungLine *a = mine.find(id), *b = up.find(id);
        CHECK(a && b && b->edited && b->notes[0][0].pitch == a->notes[0][0].pitch + 2 && b->notes[0][0].start == a->notes[0][0].start);
    }
}

// Meter compases en medio (o mover partes) deja notas de unas frases donde iban otras: no se toman por retoques.
TEST(cancion_partes_movidas) {
    const Song s = song::compose(ask(letra("pop")));
    Project p = projectWith(s);
    Track* t = p.findTrack(p.song.melodyId);
    CHECK(t && t->clips.size() > 4);
    if (!t || t->clips.size() <= 4) return;
    const int64_t bars = int64_t(std::llround(p.samplesPerBar() * 4));
    for (size_t i = t->clips.size() - 2; i < t->clips.size(); ++i) t->clips[i].start += bars;
    Song now = s;
    std::vector<std::string> warnings;
    CHECK(readEdits(p, now, &warnings).empty());
    CHECK(now.parts[0].lines == s.parts[0].lines);
    CHECK(!warnings.empty());
}

TEST(cancion_midi_con_letra) {
    const Song s = song::compose(ask(letra("corrido")));
    const Project p = projectWith(s);
    const smf::File f = smf::exportFromProject(p, {p.song.melodyId});
    smf::File g;
    std::string error;
    CHECK(smf::read(smf::write(f), g, error));
    CHECK(g.tsNum == 3 && f.tracks.size() == 1);
    const smf::Track* t = nullptr;
    for (const smf::Track& x : g.tracks)
        if (!x.notes.empty()) t = &x;
    CHECK(t && t->notes.size() == f.tracks[0].notes.size());
    if (!t || t->notes.size() != f.tracks[0].notes.size()) return;
    bool accents = false;
    for (size_t i = 0; i < t->notes.size(); ++i) {
        CHECK(t->notes[i].text == f.tracks[0].notes[i].text && !t->notes[i].text.empty() && t->notes[i].pitch == f.tracks[0].notes[i].pitch);
        accents = accents || t->notes[i].text.find("ó") != std::string::npos;
    }
    CHECK(accents);
}

TEST(cancion_se_ajusta_a_la_voz_antes_de_cantarla) {
    const voice::VoiceRange deep{80, 101, 124}, bright{220, 290, 440};
    const auto height = [](const Song& x) {
        double sum = 0, n = 0;
        for (const SungLine& l : x.parts[0].lines)
            for (const auto& v : l.notes)
                for (const SungNote& note : v) sum += note.pitch, ++n;
        return sum / n;
    };
    int moved = 0;
    for (const songtest::Letra& l : songtest::letras()) {
        SongRequest q = ask(l);
        q.voice = {};  // «La canto yo»: para nadie en particular
        const Song s = song::compose(q);
        CHECK(s.ok && !fitTo(s, {}).known);
        for (const voice::VoiceRange& v : {deep, bright}) {
            const voice::SungRange was = fitTo(s, v);
            q.voice = v;
            const Song b = recompose(q, s);
            const voice::SungRange now = fitTo(b, v);
            CHECK(was.known && now.known && now.suggest == 0);  // compuesta para ella: nada que mover
            CHECK(fitTo(song::compose(q), v).suggest == 0);
            if (was.suggest) {
                ++moved;
                CHECK((was.suggest < 0) == (was.above > was.below) && (was.suggest < 0) == (height(b) < height(s)));
            }
        }
    }
    CHECK(moved > 0);
}

TEST(cancion_lo_cantado_se_va_con_su_verso) {
    for (const char* key : {"reggaeton", "trap", "balada"}) {
        const SongRequest r = ask(letra(key), 3);
        const Song composed = song::compose(r);
        const std::vector<std::string> text = [&] {
            std::vector<std::string> v(1);
            for (char c : r.lyrics) {
                if (c == '\n') v.emplace_back();
                else v.back() += c;
            }
            return v;
        }();
        const SungLine* second = composed.find("v1-2");
        CHECK(second != nullptr);
        if (!second) return;
        const auto lyricsWith = [&](const std::function<void(std::vector<std::string>&, size_t)>& change) {
            std::vector<std::string> v = text;
            change(v, size_t(second->line.source - 1));
            std::string out;
            for (size_t i = 0; i < v.size(); ++i) out += (i ? "\n" : "") + v[i];
            return out;
        };
        const std::vector<std::string> versions = {
            // Un verso tan largo que pide más compases, uno que se añade, dos que se quitan y una parte entera de más.
            lyricsWith([](auto& v, size_t i) { v[i] = "Te lo dije mil veces, te lo dije llorando, y nunca me quisiste escuchar ni mirarme a la cara ni una sola vez en toda la semana"; }),
            lyricsWith([](auto& v, size_t i) { v.insert(v.begin() + long(i), {"Ayer pasé por tu calle", "Nadie me quiso abrir"}); }),
            lyricsWith([](auto& v, size_t i) { v.erase(v.begin() + long(i), v.begin() + long(i) + 2); }),
            "[Verso]\nHoy empiezo otra vez de cero\nHoy no miro para atrás\nHoy me quito este sombrero\nHoy no vuelvo a preguntar\n\n" + r.lyrics,
        };
        for (size_t n = 0; n < versions.size(); ++n) {
            Project p = projectWith(composed);
            Song was;
            CHECK(currentSong(p, was));
            SingJob job;
            std::string error;
            CHECK(makeSingJob(was, card(165, 233, 392), singTo("/salida"), job, error));
            std::vector<SungFile> files;
            for (const SingOutput& o : job.outputs) files.push_back({o.part, mediaFrom(sine(1, int64_t(job.seconds * p.sampleRate), p.sampleRate, 220, 0.2f), o.part + ".wav")});
            PlaceResult pr;
            CHECK(placeVoices(p, was, job, files, {}, pr, error));
            CHECK(pendingLines(was).empty());
            const std::string lead = p.song.tracks[0].second;
            SongRequest q = was.request;
            q.lyrics = versions[n];
            Song now = recompose(q, was);
            CHECK(now.ok && (n == 2 || now.seconds() != was.seconds()));
            const int kept = moveSung(p, was, now);
            const std::vector<std::string> left = pendingLines(now);
            int all = 0;
            for (const VoicePart& part : now.parts)
                if (part.id == "principal" || part.id == "coros")
                    for (const SungLine& l : part.lines) all += l.empty() ? 0 : 1;
            CHECK(kept > 8 && kept + int(left.size()) == all);
            std::printf("  %s %d: %d de %d versos se conservan\n", key, int(n), kept, all);
            ApplyResult ar;
            CHECK(song::apply(p, now, {}, ar, error));
            // Debajo de cada línea que se conserva suena lo que se cantó para ella, en todas sus voces.
            const double k = p.samplesPerBeat() / 960.0;
            int checked = 0;
            for (const VoicePart& part : now.parts) {
                const auto t = std::find_if(p.song.tracks.begin(), p.song.tracks.end(), [&](const auto& x) { return x.first == part.id; });
                if (t == p.song.tracks.end()) continue;
                const Track& track = *p.findTrack(t->second);
                for (const SungLine& l : part.lines) {
                    const bool pending = std::find(left.begin(), left.end(), l.id) != left.end();
                    const int64_t at = p.song.start + int64_t(double(l.start() + l.end()) / 2 * k);
                    const auto c = std::find_if(track.clips.begin(), track.clips.end(), [&](const Clip& x) { return !x.muted && x.start <= at && x.end() > at; });
                    if (pending) {
                        CHECK(c == track.clips.end());   // la letra vieja no suena en otro sitio
                        continue;
                    }
                    CHECK(c != track.clips.end());
                    if (c == track.clips.end()) continue;
                    // La línea de antes que se canta en ese punto del audio dice lo mismo.
                    const double tick = double(c->offset + (at - c->start)) / k;
                    const VoicePart* old = nullptr;
                    for (const VoicePart& x : was.parts)
                        if (x.id == part.id) old = &x;
                    CHECK(old != nullptr);
                    const auto o = std::find_if(old->lines.begin(), old->lines.end(), [&](const SungLine& x) { return !x.empty() && x.start() <= tick && x.end() > tick; });
                    CHECK(o != old->lines.end() && o->line.text == l.line.text && std::fabs((o->start() + o->end()) / 2.0 - tick) < 2);
                    ++checked;
                }
                // Sin trozos encima de otros.
                for (size_t i = 0; i + 1 < track.clips.size(); ++i) CHECK(track.clips[i].end() <= track.clips[i + 1].start);
                CHECK(track.clips.size() <= 5);
            }
            CHECK(checked > 12);
            // Y lo que falta se canta en su hueco, sin tocar lo demás.
            CHECK(n == 2 || !left.empty());
            if (left.empty()) continue;
            SingOptions rest = singTo("/salida");
            rest.lines = left;
            SingJob more;
            CHECK(makeSingJob(now, card(165, 233, 392), rest, more, error));
            files.clear();
            for (const SingOutput& o : more.outputs) files.push_back({o.part, mediaFrom(sine(1, int64_t(more.seconds * p.sampleRate), p.sampleRate, 220, 0.2f), o.part + "2.wav")});
            CHECK(placeVoices(p, now, more, files, {}, pr, error));
            CHECK(pendingLines(now).empty());
            for (const SungLine& l : now.parts[0].lines) {
                if (l.empty()) continue;
                const int64_t at = p.song.start + int64_t(double(l.start() + l.end()) / 2 * k);
                CHECK(std::any_of(p.findTrack(lead)->clips.begin(), p.findTrack(lead)->clips.end(), [&](const Clip& x) { return !x.muted && x.start <= at && x.end() > at; }));
            }
        }
        // Nada que mover si solo cambian palabras.
        Project p = projectWith(composed);
        Song was = composed;
        markSung(was, pendingLines(was), "voz");
        SongRequest q = was.request;
        q.lyrics = lyricsWith([](auto& v, size_t i) { v[i] = "Ya no quiero verte"; });
        Song now = recompose(q, was);
        CHECK(moveSung(p, was, now) == 0);
    }
}

TEST(cancion_voces_al_proyecto) {
    const Song composed = song::compose(ask(letra("reggaeton")));
    Project p = projectWith(composed);
    Song s;
    CHECK(currentSong(p, s));
    SingJob job;
    std::string error;
    CHECK(makeSingJob(s, card(165, 233, 392), singTo("/salida"), job, error));
    // Audio de prueba, un tono por voz: aquí se comprueba dónde y cómo se colocan, no cómo cantan.
    const auto sung = [&](const SingJob& j) {
        std::vector<SungFile> v;
        for (const SingOutput& o : j.outputs) v.push_back({o.part, mediaFrom(sine(1, int64_t(j.seconds * p.sampleRate), p.sampleRate, 220, 0.2f), o.part + ".wav")});
        return v;
    };
    std::vector<VoiceMix> mix;
    for (const SingOutput& o : job.outputs) {
        VoiceMix m;
        m.part = o.part;
        m.volumeDb = -3;
        m.reverbDb = -15;
        m.delayDb = -20;
        Effect e;
        e.type = FxType::Compressor;
        e.params = fxDefaults(e.type);
        m.chain.push_back(e);
        mix.push_back(m);
    }
    const Project before = p;
    PlaceResult r;
    CHECK(placeVoices(p, s, job, sung(job), mix, r, error));
    CHECK(r.trackIds.size() == job.outputs.size() && p.tracks.size() == before.tracks.size() + job.outputs.size());
    CHECK(p.findTrack(p.song.melodyId)->mute);
    CHECK(pendingLines(s).empty() && s.sungBy == job.voice);
    CHECK(p.song.busIds.size() == 3);
    std::set<TrackRole> roles;
    for (const auto& [part, id] : p.song.tracks) {
        const Track* t = p.findTrack(id);
        CHECK(t && t->clips.size() == 1 && t->clips[0].start == p.song.start && t->inserts.size() == 1 && t->sends.size() == 2 && !t->outputBus.empty());
        if (t) roles.insert(t->role);
    }
    CHECK(roles.count(TrackRole::LeadVocal) && roles.count(TrackRole::Doubles) && roles.count(TrackRole::Harmonies) && roles.count(TrackRole::Adlibs));
    CHECK(p.findTrack(p.song.tracks[0].second) == &p.tracks[0]);   // la voz, arriba del todo
    // Las demás pistas, intactas.
    for (const Track& t : before.tracks)
        if (t.id != p.song.melodyId) CHECK(p.findTrack(t.id) && p.findTrack(t.id)->clips.size() == t.clips.size());

    // Volver a cantar una sola línea: solo cambia su trozo, y lo de antes queda como otra toma.
    CHECK(rewriteLine(s, "v1-2", 5));
    SingOptions one = singTo("/salida");
    one.lines = pendingLines(s, job.voice);
    CHECK(one.lines == std::vector<std::string>{"v1-2"});
    SingJob part;
    CHECK(makeSingJob(s, card(165, 233, 392), one, part, error));
    const std::string lead = p.song.tracks[0].second;
    CHECK(placeVoices(p, s, part, sung(part), {}, r, error));
    const Track* t = p.findTrack(lead);
    int64_t a = 1 << 30, b = 0;
    int muted = 0, playing = 0;
    for (const Clip& c : t->clips) {
        muted += c.muted ? 1 : 0;
        if (!c.muted && c.takeNo > 1) a = std::min(a, c.start), b = std::max(b, c.end()), ++playing;
    }
    CHECK(muted == 1 && playing == 1);
    const double k = p.samplesPerBeat() / 960.0;
    const SungLine *l = s.find("v1-2"), *prev = s.find("v1-1"), *next = s.find("v1-3");
    CHECK(double(a) < double(l->start()) * k - 0.05 * p.sampleRate && double(b) >= double(l->end()) * k);
    CHECK(double(a) >= double(prev->end()) * k - 0.02 * p.sampleRate && double(b) <= double(next->start()) * k);
    CHECK(pendingLines(s).empty());
    // Dos líneas pedidas y una que no sale: la buena entra, la otra se queda como estaba y sigue pendiente.
    CHECK(anotherTake(s, "v1-1") && anotherTake(s, "v1-3"));
    one.lines = pendingLines(s, job.voice);
    CHECK(one.lines.size() == 2 && makeSingJob(s, card(165, 233, 392), one, part, error));
    CHECK(dropFailed(s, part, {"v1-3"}) && part.lines == std::vector<std::string>{"v1-1"});
    CHECK(placeVoices(p, s, part, sung(part), {}, r, error));
    CHECK(pendingLines(s, job.voice) == std::vector<std::string>{"v1-3"});
    Song none = s;
    CHECK(!dropFailed(none, part, {"v1-1"}));
    // Con otra voz, lo que falle tampoco se da por cantado aunque antes lo estuviera.
    Song other = s;
    markSung(other, pendingLines(other));
    SingJob all = job;
    all.voice = "otra.surgevoice";
    CHECK(dropFailed(other, all, {"v1-2"}));
    markSung(other, all.lines, all.voice);
    CHECK(pendingLines(other, all.voice) == std::vector<std::string>{"v1-2"});
    // Sin audio no se toca nada.
    const Project keep = p;
    CHECK(!placeVoices(p, s, part, {}, {}, r, error) && !error.empty() && p.tracks.size() == keep.tracks.size());
}

TEST(cancion_un_verso_cantado_de_nuevo_suena_solo) {
    // Cualquier verso, vuelto a cantar igual o con otras palabras más cortas: en ninguna pista de voz suenan dos a la vez, y del
    // de antes no queda nada fuera de sitio.
    const auto put = [](Project& p, Song& s, const std::vector<std::string>& lines, MediaPool& pool, const std::string& voice) {
        SingOptions o = singTo("/salida");
        o.lines = lines;
        SingJob job;
        std::string error;
        voice::VoiceCard c = card(165, 233, 392);
        c.path = voice;
        CHECK(makeSingJob(s, c, o, job, error));
        std::vector<SungFile> files;
        for (const SingOutput& x : job.outputs) {
            files.push_back({x.part, mediaFrom(sine(1, int64_t(job.seconds * p.sampleRate), p.sampleRate, 220, 0.2f), x.part + ".wav")});
            pool.add(files.back().media);
        }
        PlaceResult r;
        CHECK(placeVoices(p, s, job, files, {}, r, error));
    };
    size_t lines = 0;
    for (const char* style : {"reggaeton", "balada", "drill", "corrido"}) {
        Project first = projectWith(song::compose(ask(letra(style))));
        MediaPool pool;
        Song sung;
        CHECK(currentSong(first, sung));
        put(first, sung, {}, pool, "a.surgevoice");
        CHECK(currentSong(first, sung) && pendingLines(sung, "a.surgevoice").empty());
        for (const SungLine& l : sung.parts[0].lines) {
            if (l.empty() || (style != std::string("reggaeton") && l.id.back() != '1')) continue;
            for (const char* words : {"", "Corazón"}) {
                Project p = first;
                Song s = sung;
                if (*words) {
                    SongRequest q = s.request;
                    q.lyrics = withLyricLine(q.lyrics, l.line.source, words);
                    Song next = recompose(q, s);
                    if (!next.ok) continue;
                    moveSung(p, s, next);
                    ApplyResult ar;
                    std::string error;
                    CHECK(song::apply(p, next, {}, ar, error));
                    s = next;
                } else {
                    CHECK(anotherTake(s, l.id));
                }
                const std::vector<std::string> left = pendingLines(s, "a.surgevoice");
                if (left.empty()) continue;
                put(p, s, left, pool, "a.surgevoice");
                ++lines;
                Song back;
                CHECK(currentSong(p, back) && pendingLines(back, "a.surgevoice").empty());
                const double k = p.samplesPerBeat() / 960.0;
                for (const auto& [part, id] : p.song.tracks) {
                    std::vector<const Clip*> on;
                    for (const Clip& c : p.findTrack(id)->clips)
                        if (!c.muted) on.push_back(&c);
                    std::sort(on.begin(), on.end(), [](const Clip* a, const Clip* b) { return a->start < b->start; });
                    for (size_t i = 0; i + 1 < on.size(); ++i) CHECK(on[i]->end() - on[i + 1]->start <= p.sampleRate / 50);   // solo el fundido de la unión
                    // Lo de la primera vez solo suena donde sigue cantando algo que no se ha vuelto a pedir.
                    const auto voice = std::find_if(s.parts.begin(), s.parts.end(), [&, name = part](const VoicePart& v) { return v.id == name; });
                    if (voice == s.parts.end()) continue;
                    for (const Clip* c : on) {
                        if (c->takeNo > 1 || c->length < p.sampleRate / 2) continue;
                        CHECK(std::any_of(voice->lines.begin(), voice->lines.end(), [&](const SungLine& x) {
                            return !x.empty() && double(c->start) < x.end() * k && double(c->end()) > x.start() * k && std::find(left.begin(), left.end(), x.id) == left.end();
                        }) || c->start == 0 || c->end() >= int64_t(s.ticks() * k));
                    }
                }
            }
        }
    }
    CHECK(lines > 30);
}

TEST(cancion_sin_su_voz_vuelve_a_faltar) {
    Project p = projectWith(song::compose(ask(letra("pop"))));
    Song s;
    CHECK(currentSong(p, s));
    SingJob job;
    std::string error;
    CHECK(makeSingJob(s, card(165, 233, 392), singTo("/salida"), job, error));
    std::vector<SungFile> files;
    for (const SingOutput& o : job.outputs) files.push_back({o.part, mediaFrom(sine(1, int64_t(job.seconds * p.sampleRate), p.sampleRate, 220, 0.2f), o.part + ".wav")});
    PlaceResult r;
    CHECK(placeVoices(p, s, job, files, {}, r, error));
    const size_t all = pendingLines(song::compose(ask(letra("pop")))).size();
    CHECK(currentSong(p, s) && pendingLines(s).empty() && s.sungBy == job.voice);
    // Sin los dobles sigue cantada: los habrá quitado porque no los quiere.
    Project q = p;
    for (const auto& [part, id] : p.song.tracks)
        if (part != "principal" && part != "coros") edit::removeTrack(q, id);
    CHECK(currentSong(q, s) && pendingLines(s).empty());
    // Borra el trozo de un verso: falta ese.
    const std::string lead = p.song.tracks[0].second;
    q = p;
    CHECK(currentSong(q, s));
    const double k = p.samplesPerBeat() / 960.0;
    const SungLine l = *s.find("v1-2");
    const std::string whole = q.findTrack(lead)->clips[0].id, middle = edit::splitClip(q, whole, int64_t(l.start() * k) - 4000);
    edit::splitClip(q, middle, int64_t(l.end() * k) + 4000);
    CHECK(currentSong(q, s) && pendingLines(s).empty());
    edit::removeClip(q, middle);
    CHECK(currentSong(q, s) && pendingLines(s) == std::vector<std::string>{"v1-2"});
    // Y sin la pista de la voz, falta entera y ya no la canta nadie.
    q = p;
    edit::removeTrack(q, lead);
    CHECK(currentSong(q, s) && pendingLines(s).size() >= all - 2 && s.sungBy.empty());
    // Se canta otra vez, en una pista nueva: ya no falta nada.
    CHECK(placeVoices(q, s, job, files, {}, r, error));
    CHECK(currentSong(q, s) && pendingLines(s).empty() && s.sungBy == job.voice);
    CHECK(std::count_if(q.song.tracks.begin(), q.song.tracks.end(), [](const auto& x) { return x.first == "principal"; }) == 1);
}

TEST(cancion_un_verso_con_otra_voz) {
    Song s = song::compose(ask(letra("trap")));
    const std::vector<std::string> all = pendingLines(s);
    markSung(s, all, "a.surgevoice");
    CHECK(pendingLines(s, "a.surgevoice").empty() && pendingLines(s, "b.surgevoice") == all);
    CHECK(anotherTake(s, all[2]));
    markSung(s, {all[2]}, "b.surgevoice");   // probar cómo suena la otra en un verso no es cantarla entera
    CHECK(pendingLines(s, "a.surgevoice") == std::vector<std::string>{all[2]});
    CHECK(pendingLines(s, "b.surgevoice").size() == all.size() - 1);
    Song back;
    CHECK(songFromText(songToText(s), back) && pendingLines(back, "a.surgevoice") == std::vector<std::string>{all[2]});
    // Al moverse con su verso, sigue siendo de quien la cantó.
    markSung(s, {all[2]});
    CHECK(pendingLines(s, "a.surgevoice") == std::vector<std::string>{all[2]});
}

TEST(cancion_recien_creada_no_tiene_versos_tocados_a_mano) {
    int songs = 0;
    for (const char* style : {"house", "corrido", "reggaeton", "trap", "balada", "pop"})
        for (uint32_t seed = 1; seed <= 12; ++seed, ++songs) {
            Project p = projectWith(song::compose(requestFrom(letra(style).text, letra(style).style, seed)));
            Song s;
            CHECK(currentSong(p, s));
            for (const SungLine& l : s.parts[0].lines) CHECK(!l.edited);
        }
    CHECK(songs == 72);
}

TEST(cancion_arreglos_de_la_letra) {
    // Partir un verso largo no se lleva por delante los coros ni el nombre de la parte.
    const std::string text = "Verso: La madrugada me encuentra despierto pensando en todo lo que nunca te dije (se me rompe)\nY la ciudad se apaga (ey) poco a poco detrás de los cristales mojados de mi habitación\nNada más";
    const Song s = song::compose(requestFrom(text, "trap a 150", 3));
    CHECK(s.ok);
    int fixed = 0;
    for (const Notice& n : s.notices) {
        if (n.fix.empty()) continue;
        ++fixed;
        std::string joined = n.fix;
        CHECK(std::count(joined.begin(), joined.end(), '\n') == 1);
        std::replace(joined.begin(), joined.end(), '\n', ' ');
        CHECK(joined == lyricLine(text, n.source));   // las mismas palabras, en dos renglones
    }
    CHECK(fixed == 2);

    // Marcar las partes solo añade sus nombres.
    const std::string plain = "Título: La puerta\n\nLam  Fa  Do\nTe quiero (mucho) de verdad\nY no sé si volverás\n(guitarra)\n\nVuelve conmigo esta noche\nQue la luna está sola\n\nTe quiero (mucho) de verdad\nY ya no me importa más";
    const Lyrics l = readLyrics(plain);
    CHECK(l.ok() && !l.marked);
    const std::string marked = withMarks(plain, l);
    std::string without;
    std::istringstream in(marked);
    for (std::string row; std::getline(in, row);)
        if (row.empty() || row[0] != '[') without += row + "\n";
    CHECK(without == plain + "\n");
    const Lyrics again = readLyrics(marked);
    CHECK(again.marked && again.title == l.title && again.sections.size() == l.sections.size());
    for (size_t i = 0; i < std::min(again.sections.size(), l.sections.size()); ++i) {
        const LyricSection &a = again.sections[i], &b = l.sections[i];
        CHECK(a.kind == b.kind && a.lines.size() == b.lines.size());
        for (size_t k = 0; k < std::min(a.lines.size(), b.lines.size()); ++k) CHECK(a.lines[k].text == b.lines[k].text && a.lines[k].asides == b.lines[k].asides);
    }
    CHECK(l.toText().find("Te quiero (mucho) de verdad") != std::string::npos);

    // «[Estribillo 1]» a secas es el primero, aunque haya otro después.
    const Lyrics two = readLyrics("[Estribillo 1]\nVuelve conmigo\n[Verso]\nNo sé qué hacer\n[Estribillo 2]\nVete de aquí\n[Estribillo 1]\n[Estribillo]\n[Estribillo 3]");
    CHECK(two.sections.size() == 6);
    if (two.sections.size() == 6) CHECK(two.sections[3].lines[0].text == "Vuelve conmigo" && two.sections[4].lines[0].text == "Vete de aquí" && two.sections[5].lines[0].text == "Vete de aquí");
    // Y también si el primero se escribió sin número.
    const Lyrics first = readLyrics("[Estribillo]\nVuelve conmigo\n[Verso]\nNo sé qué hacer\n[Estribillo 2]\nVete de aquí\n[Estribillo 1]");
    CHECK(first.sections.size() == 4 && first.sections[3].lines[0].text == "Vuelve conmigo");
}

TEST(cancion_otra_voz_vuelve_a_mezclar) {
    Project p = projectWith(song::compose(ask(letra("reggaeton"))));
    Song s;
    CHECK(currentSong(p, s));
    SingJob job;
    std::string error;
    CHECK(makeSingJob(s, card(165, 233, 392), singTo("/salida"), job, error));
    const auto sung = [&](const SingJob& j) {
        std::vector<SungFile> v;
        for (const SingOutput& o : j.outputs) v.push_back({o.part, mediaFrom(sine(1, int64_t(j.seconds * p.sampleRate), p.sampleRate, 220, 0.2f), o.part + ".wav")});
        return v;
    };
    const auto mix = [&](float volume, float reverb, int effects) {
        std::vector<VoiceMix> v;
        for (const SingOutput& o : job.outputs) {
            VoiceMix m;
            m.part = o.part, m.volumeDb = volume, m.reverbDb = reverb, m.delayDb = -20, m.peakDb = double(volume);
            for (int i = 0; i < effects; ++i) {
                Effect e;
                e.type = FxType::Compressor;
                e.params = fxDefaults(e.type);
                m.chain.push_back(e);
            }
            v.push_back(m);
        }
        return v;
    };
    const auto ducks = [&] {
        size_t n = 0;
        for (const Bus& b : p.buses)
            for (const Effect& e : b.inserts) n += e.sidechain == p.song.tracks[0].second ? 1 : 0;
        return n;
    };
    PlaceResult r;
    CHECK(placeVoices(p, s, job, sung(job), mix(-3, -15, 1), r, error));
    CHECK(ducks() == 1);
    const size_t tracks = p.tracks.size();
    // La persona mueve el fader de una de las voces y cambia una línea de la melodía; luego la canta otra voz, entera.
    const std::string lead = p.song.tracks[0].second, touched = p.song.tracks[1].second;
    p.findTrack(touched)->volumeDb = -8;
    CHECK(currentSong(p, s));
    CHECK(rewriteLine(s, "v1-2", 5));
    s = recompose(s.request, s);
    Song copy;
    CHECK(songFromText(songToText(s), copy) && copy == s);
    s = copy;
    SingJob again;
    voice::VoiceCard other = card(120, 160, 280);
    other.path = "/voces/Otra.surgevoice";
    CHECK(makeSingJob(s, other, singTo("/salida2"), again, error));
    CHECK(placeVoices(p, s, again, sung(again), mix(-6, -60, 2), r, error));
    CHECK(p.tracks.size() == tracks && ducks() == 1 && s.sungBy == other.path && pendingLines(s, other.path).empty());
    for (const auto& [part, id] : p.song.tracks) {
        const Track* t = p.findTrack(id);
        CHECK(t && t->clips.size() == 1);
        if (!t) continue;
        const bool mine = id == touched;
        CHECK_NEAR(t->volumeDb, mine ? -8.0 : -6.0, 1e-6);
        CHECK(t->inserts.size() == (mine ? 1u : 2u) && t->sends.size() == (mine ? 2u : 1u));   // sin reverb ya no hay envío
    }
    CHECK(std::count_if(r.tell.begin(), r.tell.end(), [](const std::string& n) { return n.find("has cambiado su mezcla a mano") != std::string::npos; }) == 1);
    // Sin mezcla nueva, o cantando solo una línea, la que hay no se toca.
    CHECK(anotherTake(s, "v1-1"));
    SingOptions one = singTo("/salida3");
    one.lines = {"v1-1"};
    CHECK(makeSingJob(s, other, one, again, error));
    CHECK(placeVoices(p, s, again, sung(again), mix(-1, -10, 0), r, error));
    CHECK_NEAR(p.findTrack(lead)->volumeDb, -6.0, 1e-6);
    CHECK(p.findTrack(lead)->inserts.size() == 2);
}

TEST(cancion_lo_cantado_mientras_se_cambiaba) {
    const Song base = song::compose(ask(letra("pop")));
    SingJob all;
    std::string error;
    CHECK(makeSingJob(base, card(165, 233, 392), singTo("/salida"), all, error));
    using Ids = std::vector<std::string>;
    {   // Mientras canta, la persona cambia una línea en el piano roll y otra se canta con otra toma: solo queda pendiente la primera.
        Song sent = base, now = base;
        CHECK(rewriteLine(now, "v1-2", 7));
        CHECK(anotherTake(sent, "v1-3"));
        SingJob job = all;
        CHECK(landSung(now, base, sent, {}, job) == Ids{"v1-2"});
        CHECK(job.lines.size() + 1 == all.lines.size() && now.find("v1-3")->take == 1);
        markSung(now, job.lines, job.voice);
        CHECK(pendingLines(now, job.voice) == Ids{"v1-2"});
    }
    {   // La melodía nueva llega con su voz, y lo que se ha tocado mientras tanto se respeta.
        Song sent = base, now = base;
        CHECK(rewriteLine(sent, "v1-2", 7) && rewriteLine(sent, "v1-3", 8));
        std::vector<std::vector<SungNote>> mine = now.find("v1-3")->notes;
        for (auto& v : mine)
            for (SungNote& n : v) n.pitch += 2;
        CHECK(setLineNotes(now, "v1-3", mine));
        SingJob job = all;
        job.lines = {"v1-2", "v1-3"};
        CHECK(landSung(now, base, sent, {"v1-2", "v1-3"}, job) == Ids{"v1-3"});
        CHECK(job.lines == Ids{"v1-2"} && now.find("v1-2")->notes == sent.find("v1-2")->notes && now.find("v1-3")->notes == mine);
    }
    {   // Se ha deshecho un cambio que añadía compases: lo cantado para la otra forma no se pone encima de lo bueno.
        SongRequest longer = base.request;
        longer.lyrics = "[Verso]\nHoy empiezo otra vez de cero\nHoy no miro para atrás\nHoy me quito este sombrero\nHoy no vuelvo a preguntar\n\n" + longer.lyrics;
        const Song sent = recompose(longer, base);
        Song now = base;
        SingJob job = all;
        job.lines = pendingLines(sent);
        const size_t asked = job.lines.size();
        CHECK(landSung(now, sent, sent, {}, job).size() == asked && job.lines.empty() && now == base);
    }
    {   // Ya no quedan ni la voz de apoyo ni media canción: no pasa nada.
        Song now = base;
        now.parts.resize(1);
        now.parts[0].lines.resize(3);
        SingJob job = all;
        landSung(now, base, base, {}, job);
        CHECK(now.parts.size() == 1 && job.lines.size() <= 3);
    }
    {   // Los adornos de las líneas que no se tocan no cambian al reescribir otra.
        Song s = song::compose(ask(letra("trap"), 4));
        const Song before = s;
        CHECK(rewriteLine(s, "v1-2", 7));
        markSung(s, pendingLines(s), "voz");
        Song again = s;
        CHECK(rewriteLine(again, "v1-2", 9) && pendingLines(again) == Ids{"v1-2"});
        CHECK(before.find("v1-1")->notes == again.find("v1-1")->notes);
    }
}

TEST(cancion_donde_empieza) {
    Project p = projectWith(song::compose(ask(letra("pop"))));
    Song s;
    CHECK(currentSong(p, s));
    const int64_t at = songStart(p, s);
    CHECK(at == p.song.start);
    for (Clip& c : p.findTrack(p.song.melodyId)->clips) c.start += 96000;
    CHECK(std::llabs(songStart(p, s) - at - 96000) <= 2);
    CHECK(songStart(Project{}, s) == 0);
}

TEST(cancion_mezcla_de_las_voces) {
    // Una «voz» de mentira (tono con armónicos que sube y baja): la mezcla la deja al nivel pedido respecto a la música.
    const Song s = song::compose(ask(letra("pop")));
    auto b = std::make_shared<AudioBuffer>();
    b->allocate(1, 48000 * 12, 48000);
    double phase = 0;
    for (int64_t i = 0; i < b->frames; ++i) {
        const double t = double(i) / 48000.0;
        phase += 2 * 3.14159265358979 * (180.0 + 25.0 * std::sin(t * 2.0)) / 48000.0;
        const double on = std::fmod(t, 2.0) < 1.5 ? 1.0 : 0.0;
        double v = 0;
        for (int h = 1; h <= 12; ++h) v += std::sin(phase * h) / h;
        b->channels[0][size_t(i)] = float(0.08 * on * v);
    }
    const std::vector<VoiceMix> m = planVoices(s, {{"principal", mediaFrom(b, "a.wav")}, {"doble-izq", mediaFrom(b, "b.wav")}}, -18.0);
    CHECK(m.size() == 2);
    if (m.size() != 2) return;
    CHECK(!m[0].chain.empty() && m[0].reverbDb > -20 && m[0].volumeDb <= 6);
    CHECK_NEAR(m[0].volumeDb - m[1].volumeDb, 10.0, 1.5);   // el doble, unos 10 dB por debajo
    CHECK(m[1].chain[0].params[fxp::EqHpf] >= 170.0f);
    // El brillo es de la principal: el doble no repite las consonantes, y lo que dice su nota es lo que lleva puesto.
    const auto presence = [](const VoiceMix& v) {
        float db = 0;
        for (const Effect& e : v.chain)
            if (e.type == FxType::Eq) db = e.params[fxp::EqP3G];
        return db;
    };
    CHECK(presence(m[0]) >= 0 && presence(m[1]) <= -3);
    CHECK(std::count_if(m[1].notes.begin(), m[1].notes.end(), [](const std::string& n) { return n.rfind("EQ de tono", 0) == 0; }) == 1);
}

TEST(cancion_la_musica_cede_y_master_con_voz) {
    SongRequest q = requestFrom("[Coro]\nDejé la puerta abierta por si vienes\ncon la maleta llena de canciones\ndejé la luz prendida en los andenes\ny una guitarra para tus razones", "pop alegre sin coros", 3);
    q.voice = {165, 233, 392};
    Project p = projectWith(song::compose(q));
    for (Track& t : p.tracks) t.volumeDb -= 8;   // que a la voz le quede sitio: si no, además de ceder, la música baja
    Song s;
    CHECK(currentSong(p, s));
    SingJob job;
    std::string error;
    CHECK(makeSingJob(s, card(165, 233, 392), singTo("/salida"), job, error));
    // Una «voz» que solo suena donde se canta, con fuerza de sobra para ir por encima de la música.
    const auto tone = sine(1, int64_t(job.seconds * p.sampleRate), p.sampleRate, 330, 0.9f);
    const double k = p.samplesPerBeat() / 960.0;
    const std::vector<SungLine>& lines = s.parts[0].lines;
    for (int64_t i = 0; i < tone->frames; ++i)
        if (std::none_of(lines.begin(), lines.end(), [&](const SungLine& l) { return double(i) >= l.start() * k && double(i) < l.end() * k; })) tone->channels[0][size_t(i)] = 0;
    MediaPool pool;
    const std::vector<SungFile> files = {{"principal", mediaFrom(tone, "principal.wav")}};
    pool.add(files[0].media);
    PlaceResult r;
    const double alone = musicLoudness(p, pool);
    CHECK(alone < 0 && alone > -40);
    CHECK(placeVoices(p, s, job, files, planVoices(s, files, alone), r, error));
    CHECK_NEAR(musicLoudness(p, pool), alone, 0.05);   // con la voz puesta mide lo mismo: volver a cantarla no la sube
    // El compresor de la música escucha a la voz.
    Effect* duck = nullptr;
    for (Bus& b : p.buses)
        for (Effect& e : b.inserts)
            if (e.sidechain == r.trackIds[0]) duck = &e;
    CHECK(duck != nullptr);
    if (!duck) return;
    // Con la voz sin salida, lo que queda es la música: baja entre 1 y 4 dB mientras se canta y nada donde no hay voz.
    const auto musicAt = [&](double from, double seconds) {
        Project m = p;
        m.findTrack(r.trackIds[0])->volumeDb = -60;
        m.findTrack(r.trackIds[0])->sends.clear();
        for (Track& t : m.tracks)
            if (t.id != r.trackIds[0] && t.outputBus.empty()) t.mute = true;   // el bajo no pasa por el bus de la música
        TrackSlots slots;
        const auto graph = buildRenderGraph(m, pool, slots);
        const auto b = renderOffline(*graph, 0, int64_t((from + seconds) * p.sampleRate));
        double sum = 0;
        for (int64_t i = int64_t(from * p.sampleRate); i < b->frames; ++i) sum += double(b->channels[0][size_t(i)]) * double(b->channels[0][size_t(i)]);
        return 10 * std::log10(sum / std::max(1.0, seconds * p.sampleRate) + 1e-12);
    };
    const double t0 = s.secondsOf(lines[0].start()), t1 = s.secondsOf(lines[0].end());
    const double sung = musicAt(t0 + 0.2, t1 - t0 - 0.2), before = musicAt(0.2, t0 - 0.4);
    duck->enabled = false;
    const double sungFree = musicAt(t0 + 0.2, t1 - t0 - 0.2), beforeFree = musicAt(0.2, t0 - 0.4);
    duck->enabled = true;
    std::printf("  la música cede %.1f dB mientras se canta (%.2f donde no)\n", sungFree - sung, beforeFree - before);
    CHECK(sungFree - sung > 1.0 && sungFree - sung < 4.0);
    CHECK_NEAR(beforeFree - before, 0.0, 0.05);
    // Borrar la voz y volver a ponerla no acumula compresores.
    const auto comps = [&] {
        size_t n = 0;
        for (const Bus& b : p.buses)
            for (const Effect& e : b.inserts) n += e.type == FxType::Compressor && e.params[fxp::CompRatio] == 1.5f ? 1 : 0;
        return n;
    };
    const size_t had = comps();
    edit::removeTrack(p, r.trackIds[0]);
    CHECK(placeVoices(p, s, job, files, planVoices(s, files, musicLoudness(p, pool)), r, error) && comps() == had);

    // El máster de la canción entera: queda en su sonoridad y sin pasarse de pico, y recuerda lo que medía la música sola.
    p.mastering.active = true, p.mastering.lufsBefore = -19.5, p.mastering.targetLufs = -14, p.mastering.ceilingDb = -1;
    p.masterInserts.clear(), p.mastering.fxIds.clear();
    const MasterPlan plan = planSongMaster(p, pool);
    CHECK(plan.ok);
    CHECK(setSongMaster(p, plan));
    CHECK(p.masterInserts.size() == plan.chain.size() && p.mastering.fxIds.size() == plan.chain.size());
    CHECK_NEAR(p.mastering.lufsBefore, plan.before.lufs, 0.001);
    TrackSlots slots;
    const auto graph = buildRenderGraph(p, pool, slots);
    const LevelReport level = measureLevels(*renderOffline(*graph, 0, p.contentEnd() + graph->tailFrames));
    CHECK_NEAR(level.integratedLufs, -14.0, 0.7);
    CHECK(level.truePeakDb <= -0.9);
    CHECK(currentSong(p, s));
    // Un máster con un efecto de la persona no se toca.
    Effect mine;
    mine.id = newId();
    mine.type = FxType::Eq;
    mine.params = fxDefaults(mine.type);
    p.masterInserts.push_back(mine);
    const size_t inserts = p.masterInserts.size();
    const MasterPlan no = planSongMaster(p, pool);
    CHECK(!no.ok && !no.error.empty() && !setSongMaster(p, plan) && p.masterInserts.size() == inserts);
}

TEST(cancion_forma_y_avisos) {
    // Una línea imposible para el tempo se avisa y se propone por dónde partirla.
    const std::string text = "[Verso]\nLa madrugada se me llena de preguntas que no sé cómo contestarte sin que se me rompa la voz\nY luego nada\n\n[Coro]\nVuelve conmigo\nVuelve conmigo\n";
    const Song s = song::compose(requestFrom(text, "trap a 150", 1));
    CHECK(s.ok);
    const auto n = std::find_if(s.notices.begin(), s.notices.end(), [](const Notice& x) { return x.kind == NoticeKind::TooLong; });
    CHECK(n != s.notices.end() && n->source == 2);
    if (n != s.notices.end()) CHECK(n->fix.find('\n') != std::string::npos);
    // Letra corta, de una línea, larguísima y con partes instrumentales.
    CHECK(song::compose(requestFrom("Te quiero", "balada", 1)).ok);
    std::string big;
    for (int i = 0; i < 60; ++i) big += "Otra noche más contando las estrellas\n" + std::string(i % 4 == 3 ? "\n" : "");
    CHECK(song::compose(requestFrom(big, "pop", 1)).ok);
    const Song solo = song::compose(requestFrom("[Verso]\nSe va la tarde\nSe va la vida\n[Solo]\n[Coro]\nNo te vayas\nNo te vayas\n", "corrido", 1));
    CHECK(solo.ok && std::any_of(solo.sections.begin(), solo.sections.end(), [](const SongSection& x) { return x.kind == beat::SectionKind::Bridge && x.lyric < 0; }));
    // Siempre queda un poco de sitio antes de la primera sílaba, también si se pide sin introducción.
    for (const char* style : {"trap sin intro", "pop que empiece con el estribillo", "balada"})
        for (uint32_t seed = 1; seed < 6; ++seed) {
            const Song x = song::compose(requestFrom(letra("pop").text, style, seed));
            CHECK(x.ok && x.secondsOf(x.parts[0].lines[0].start()) >= 0.1);
        }
    // Letra vacía: error claro.
    const Song none = song::compose(requestFrom("", "trap", 1));
    CHECK(!none.ok && !none.error.empty());
}

TEST(cancion_estilo_de_la_voz) {
    std::string said;
    SongRequest r = requestFrom(letra("trap").text, "trap oscuro rapeado sin coros con autotune y acento de España", 1, &said);
    CHECK(r.verse == Delivery::Spoken && r.harmonies == 0 && r.tune > 0.8f && r.accent == Accent::Spain && r.beat.genre == beat::Genre::Trap);
    CHECK(!said.empty());
    const Song s = song::compose(r);
    CHECK(s.ok && s.style.tune > 0.8f);
    for (const VoicePart& p : s.parts) CHECK(p.role != VoiceRole::Harmony || p.id == "coros");
    for (const SungLine& l : s.parts[0].lines)
        if (s.sections[size_t(l.section)].kind == beat::SectionKind::Verse) CHECK(l.delivery == Delivery::Spoken);
    // Quién canta: vale para elegir la tonalidad mientras no haya una voz entrenada, que trae su registro.
    std::string who;
    const SongRequest her = requestFrom(letra("balada").text, "balada romántica con voz de mujer", 1, &who);
    CHECK(who.find("Voz: de mujer") != std::string::npos && who.find("No he entendido") == std::string::npos);
    const SongRequest him = requestFrom(letra("balada").text, "balada romántica cantada por un hombre", 1, &who);
    CHECK(who.find("Voz: de hombre") != std::string::npos && who.find("No he entendido") == std::string::npos);
    CHECK(song::compose(her).parts[0].lines[0].notes[0][0].pitch > song::compose(him).parts[0].lines[0].notes[0][0].pitch + 3);
    CHECK(measure(song::compose(her)).high > measure(song::compose(him)).high + 4);
    // «Un loop de...» con letra es una canción entera.
    const Song whole = song::compose(requestFrom(letra("pop").text, "un loop de trap triste", 1));
    CHECK(whole.ok && whole.sections.size() > 4 && beat::compose(whole.beat).sections.size() == whole.sections.size());
    // Rap hablado: se mueve poco. Cantado: más.
    SongRequest q = r;
    q.verse = Delivery::Sung;
    const auto spread = [](const Song& x) {
        int lo = 127, hi = 0;
        for (const SungLine& l : x.parts[0].lines)
            if (x.sections[size_t(l.section)].kind == beat::SectionKind::Verse)
                for (const auto& v : l.notes)
                    for (const SungNote& n : v) lo = std::min(lo, n.pitch), hi = std::max(hi, n.pitch);
        return hi - lo;
    };
    CHECK(spread(s) <= 9 && spread(song::compose(q)) >= spread(s));
    // Cambios que obligan a escribir otra vez la voz, y cambios que no.
    beat::BeatRequest b = s.beat;
    b.bass = 2;
    CHECK(!needsNewVoice(s.beat, b));
    b.bpm = 120;
    CHECK(needsNewVoice(s.beat, b));
}
