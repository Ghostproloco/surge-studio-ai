// Pruebas de «con su ritmo»: que la canción nueva se diga con el ritmo de la persona de la voz, que se entienda igual, y que sin él salga la de siempre.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "services/compose/compose.h"
#include "services/song/song.h"
#include "services/song/song_internal.h"
#include "services/voice/voice_library.h"
#include "song_letras.h"
#include "test_framework.h"

using namespace surge;
using namespace surge::song;
using nlohmann::json;
using Flow = voice::SingerHabits::Flow;

namespace {

// Seis personas inventadas que no se parecen en nada: de cada una, 48 frases con su costumbre.
struct Who {
    const char* name;
    double bpm;
    int grid;
};
const std::vector<Who>& people() {
    static const std::vector<Who> k = {{"todo en tresillos", 142, 3}, {"entra siempre tarde", 94, 4}, {"coge carrerilla", 100, 4}, {"tres, tres y dos", 96, 4}, {"pocas sílabas y muchos huecos", 86, 4}, {"metralleta", 92, 4}};
    return k;
}
json flowOf(size_t who, uint32_t seed = 5) {
    compose::Rng r(seed * 977 + uint32_t(who) * 31 + 1);
    const Who& w = people()[who];
    const auto one = [&](std::initializer_list<int> v) { return *(v.begin() + r.below(int(v.size()))); };
    json lines = json::array();
    int n = 0;
    for (int k = 0; k < 48; ++k) {
        std::vector<int> at, on;
        const int size = who == 4 ? 3 + r.below(4) : who == 5 ? 11 + r.below(7) : 6 + r.below(6);
        at.push_back(who == 0 ? one({0, 0, 0, -1, 1, 3}) : who == 1 ? one({3, 5, 6, 6, 7, 8}) : who == 2 ? one({-6, -5, -5, -4}) : who == 4 ? one({0, 0, 2, 4}) : who == 5 ? one({0, 0, 1, -1, -2}) : 0);
        while (int(at.size()) < size) {
            const int last = at.back();
            int d = 1;
            if (who == 0) d = one({1, 1, 1, 1, 2});
            if (who == 1) d = one({1, 2, 2, 2, 3});
            if (who == 2) d = last < 0 ? 1 : one({1, 2, 2, 3});
            if (who == 3) d = last % 8 == 6 ? 2 : 3;
            if (who == 4) d = one({2, 3, 4, 4, 6});
            if (who == 5) d = one({1, 1, 1, 1, 1, 1, 1, 1, 2});
            at.push_back(last + d);
        }
        for (int i = 0; i < size; ++i)
            if (who == 3 ? at[size_t(i)] % 8 % 3 == 0 : at[size_t(i)] >= 0 && at[size_t(i)] % w.grid == 0) on.push_back(i);
        if (on.empty()) on.push_back(size - 1);
        const char* const say[] = {"sung", "melodic", "spoken"};
        lines.push_back({{"say", say[k % 3]}, {"bpm", w.bpm}, {"grid", w.grid}, {"num", 4}, {"one", true}, {"at", at}, {"on", on}, {"end", at.back() + 2}, {"bars", at.back() < 3 * w.grid ? 1 : 2}});
        n += size;
    }
    return {{"v", 1}, {"songs", 6}, {"n", n}, {"tight", 0.6}, {"tempo", w.bpm}, {"triplet", w.grid == 3 ? 1.0 : 0.0}, {"early", who == 2 ? 1.0 : 0.1}, {"late", who == 1 ? 1.0 : 0.1}, {"by", "music"}, {"lines", lines}};
}
json mannerOf(const json& flow) { return {{"format", 1}, {"seconds", 600}, {"sung_seconds", 300}, {"kind", {{"spoken", 0.4}}}, {"flow", flow}}; }
voice::SingerHabits singer(size_t who, uint32_t seed = 5) { return voice::habitsFrom(mannerOf(flowOf(who, seed))); }

SongRequest ask(const songtest::Letra& l, uint32_t seed = 1) {
    SongRequest r = requestFrom(l.text, l.style, seed);
    r.voice = {l.low, l.mid, l.high};
    return r;
}
std::vector<std::vector<std::vector<SungNote>>> notesOf(const Song& s) {
    std::vector<std::vector<std::vector<SungNote>>> v;
    for (const VoicePart& p : s.parts)
        for (const SungLine& l : p.lines) v.push_back(l.notes);
    return v;
}
// Dónde cae cada sílaba de un verso, contado desde el principio de su hueco.
std::vector<int> rhythm(const SungLine& l) {
    std::vector<int> v;
    for (const auto& n : l.notes)
        if (!n.empty()) v.push_back(n[0].start - l.from);
    return v;
}

}  // namespace

TEST(ritmo_se_lee_y_se_guarda) {
    const json line = json::parse(R"({"say":"spoken","bpm":92.0,"grid":4,"num":4,"one":true,"at":[-2,0,1,2,4,6,7,8,11,12],"on":[1,4,7,9],"end":15,"bars":1})");
    json flow = {{"v", 1}, {"songs", 5}, {"n", 1480}, {"tight", 0.47}, {"tempo", 92.0}, {"triplet", 0.18}, {"early", 0.35}, {"late", 0.10}, {"by", "music"}, {"lines", json::array({line})}};
    const voice::SingerHabits h = voice::habitsFrom(mannerOf(flow));
    CHECK(h.flow.known() && h.flow.songs == 5 && h.flow.triplet == 0.18 && h.flow.lines.size() == 1);
    const auto& p = h.flow.lines[0];
    CHECK(p.say == 2 && p.one && p.at.front() == -2 && p.at.back() == 12 && p.on == (std::vector<int>{1, 4, 7, 9}) && p.end == 15 && p.bars == 1);
    CHECK(voice::habitsFrom(voice::habitsToJson(h)) == h);
    for (size_t w = 0; w < people().size(); ++w) CHECK(singer(w).flow.lines.size() == 48 && voice::habitsFrom(voice::habitsToJson(singer(w))) == singer(w));
    // El ritmo vale aunque de su manera no se use nada.
    voice::SingerHabits only;
    only.flow = h.flow;
    CHECK(!only.known() && voice::habitsFrom(voice::habitsToJson(only)) == only);
    voice::VoiceCard c;
    c.info = {{"manner", mannerOf(flow)}};
    CHECK(c.hasManner() && c.hasFlow());
    c.info["manner"].erase("flow");
    CHECK(c.hasManner() && !c.hasFlow());
}

TEST(ritmo_aguanta_cualquier_basura) {
    // Una voz puede venir de otra persona: lo que no se entienda se deja fuera, y nada se rompe.
    const json good = json::parse(R"({"say":"sung","bpm":92.0,"grid":4,"one":true,"at":[0,2,4],"on":[0],"end":6})");
    const auto lines = [&](const json& l) { return voice::habitsFrom(mannerOf({{"v", 1}, {"lines", json::array({l})}})).flow.lines.size(); };
    CHECK(lines(good) == 1);
    const std::vector<std::pair<const char*, const char*>> bad = {
        {"say", "\"otra\""}, {"say", "3"}, {"bpm", "0"}, {"bpm", "\"92\""}, {"bpm", "1e999"}, {"bpm", "200"}, {"grid", "5"}, {"grid", "null"}, {"num", "7"}, {"at", "[]"}, {"at", "[0,1]"}, {"at", "[0,2,2]"}, {"at", "[4,2,0]"},
        {"at", "[0,2,\"x\"]"}, {"at", "[\"x\",2,4]"}, {"at", "[0,2.5,4]"}, {"at", "[-9,0,4]"}, {"at", "[11,12,13]"}, {"at", "[0,2,900000000000]"}, {"at", "[0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19]"}, {"at", "{}"},
        {"on", "[]"}, {"on", "[3]"}, {"on", "[-1]"}, {"on", "[1,1]"}, {"on", "7"}, {"one", "false"}};
    for (const auto& [key, value] : bad) {
        json l = good;
        l[key] = json::parse(value, nullptr, false);
        if (std::string(key) == "one") l["at"] = {5, 6, 7};   // sin saber el uno, se cuenta desde su pulso
        CHECK(lines(l) == 0);
    }
    for (const char* junk : {"null", "[]", "3", "\"\"", R"({"v":1})", R"({"v":2,"lines":[]})", R"({"v":1,"lines":{}})", R"({"v":1,"lines":[null,3,[],{}]})"}) CHECK(!voice::habitsFrom(mannerOf(json::parse(junk))).flow.known());
    json many = flowOf(1);
    for (int i = 0; i < 400; ++i) many["lines"].push_back(good);
    CHECK(voice::habitsFrom(mannerOf(many)).flow.lines.size() == 96);
    // Y con frases raras pero posibles, la canción sale.
    compose::Rng r(3);
    for (int k = 0; k < 12; ++k) {
        json odd = flowOf(size_t(k) % 6);
        for (json& l : odd["lines"]) {
            std::vector<int> at = {r.below(4)};
            while (at.size() < size_t(3 + r.below(16)) && at.back() < 40) at.push_back(at.back() + 1 + r.below(k % 3 ? 3 : 14));
            while (at.size() < 3) at.push_back(at.back() + 1);
            l["at"] = at, l["on"] = {r.below(int(at.size()))}, l["one"] = r.below(2) == 0, l["grid"] = 3 + r.below(2), l["bpm"] = 80 + r.below(79), l["num"] = 3 + r.below(2), l["end"] = r.below(60), l["bars"] = r.below(9);
            if (!l["one"].get<bool>() && at[0] >= l["grid"].get<int>()) l["grid"] = 4;
        }
        const songtest::Letra& l = songtest::letras()[size_t(k) % songtest::letras().size()];
        SongRequest q = ask(l, uint32_t(k + 1));
        q.singer = voice::habitsFrom(mannerOf(odd));
        const Song s = song::compose(q);
        CHECK(q.singer.flow.known() && s.ok && measure(s).lines > 0 && recompose(q, s) == s);
    }
}

TEST(ritmo_sin_el_sale_la_de_siempre) {
    // Quitado o sin saberse, la canción es la de antes nota por nota, y el proyecto no dice nada de más.
    for (const songtest::Letra& l : songtest::letras()) {
        SongRequest r = ask(l, 3);
        const Song plain = song::compose(r);
        CHECK(plain.ok && songToText(plain).find("own_flow") == std::string::npos && songToText(plain).find("\"tight\"") == std::string::npos);
        r.singer.flow = singer(0).flow;
        r.ownFlow = false;
        const Song off = song::compose(r);
        CHECK(off.parts == plain.parts && off.sections == plain.sections && off.beat == plain.beat && off.notices == plain.notices);
        CHECK(songToText(off).find("\"own_flow\":false") != std::string::npos);
        Song back;
        CHECK(songFromText(songToText(off), back) && back == off && !back.request.ownFlow);
        r.ownFlow = true;
        CHECK(!(song::compose(r).parts == plain.parts));
    }
    // Un proyecto de antes, que no lo nombra, se abre pidiéndolo y sin tenerlo: sus líneas se quedan como estaban al retocarla.
    const Song old = song::compose(ask(songtest::letras()[0], 3));
    Song back;
    CHECK(songFromText(songToText(old), back) && back.request.ownFlow && !hasFlow(back.request) && recompose(back.request, back) == old);
}

TEST(ritmo_contado_a_otro_tempo) {
    // La octava que deja su frase más cerca de como ella la canta.
    const auto counted = [](const char* line, double bpm, int num = 4) {
        const Flow f = voice::habitsFrom(mannerOf({{"v", 1}, {"lines", json::array({json::parse(line)})}})).flow;
        CHECK(f.known());
        return ownFlow(f, bpm, num).lines;
    };
    const char* const semi = R"({"say":"spoken","bpm":92,"grid":4,"one":true,"at":[-1,0,2,3,4,6],"on":[1],"end":8,"bars":1})";
    auto x = counted(semi, 95);
    CHECK(x.size() == 1 && x[0].at == (std::vector<int>{-240, 0, 480, 720, 960, 1440}) && x[0].next == 3840 && x[0].end == 1920 && x[0].one && x[0].lean[1] == 2 && x[0].lean[0] == 1);
    x = counted(semi, 140);   // a 140, sus semicorcheas son corcheas: si no, saldría vez y media más deprisa
    CHECK(x.size() == 1 && x[0].at == (std::vector<int>{-480, 0, 960, 1440, 1920, 2880}) && x[0].next == 7680 && x[0].haste < 0);
    x = counted(R"({"say":"sung","bpm":150,"grid":4,"one":true,"at":[0,2,4,8],"on":[0],"end":10})", 72);   // y a la mitad, al revés
    CHECK(x.size() == 1 && x[0].at == (std::vector<int>{0, 240, 480, 960}));
    x = counted(R"({"say":"sung","bpm":150,"grid":4,"one":true,"at":[0,1,2,3],"on":[0],"end":4})", 72);   // se juntarían dos: más despacio
    CHECK(x.size() == 1 && x[0].at == (std::vector<int>{0, 240, 480, 720}) && x[0].haste < -0.9);
    x = counted(R"({"say":"sung","bpm":140,"grid":3,"one":true,"at":[0,1,2,3],"on":[0],"end":4})", 140);
    CHECK(x.size() == 1 && x[0].step == 320 && x[0].at == (std::vector<int>{0, 320, 640, 960}));
    x = counted(semi, 95, 3);   // en un compás de tres su uno no vale: solo el sitio dentro del pulso
    CHECK(x.size() == 1 && !x[0].one && x[0].at[0] == 720);
    for (size_t w = 0; w < people().size(); ++w)
        for (double bpm = 58; bpm < 176; bpm += 3)
            for (const OwnPhrase& p : ownFlow(singer(w).flow, bpm, 4).lines)
                for (size_t i = 1; i < p.at.size(); ++i) CHECK((p.at[i] - p.at[i - 1]) * 60.0 / bpm / 960 >= kShortest);   // siempre da tiempo a decirlas
}

TEST(ritmo_se_parece_mucho_mas_a_la_persona) {
    const char* const styles[] = {"trap triste a 140", "reggaetón a 92", "boom bap a 90", "balada de piano a 72"};
    double all = 0, allRule = 0, took = 0, tookRule = 0;
    for (size_t w = 0; w < people().size(); ++w) {
        // Se mide contra otras frases de la misma persona, que el programa no ha visto: es su ritmo, y no una copia de una frase.
        const Flow fresh = singer(w, 77).flow;
        double own = 0, rule = 0, strong = 0, worst = 100, air = 9;
        int songs = 0;
        for (const char* const style : styles) {
            Song his, plain;   // las de todas las letras, juntas: en una canción sola caben pocas melodías para compararlas
            for (size_t t = 0; t < 4; ++t) {
                const songtest::Letra& l = songtest::letras()[(t * 3 + w) % songtest::letras().size()];
                SongRequest r = requestFrom(l.text, style, uint32_t(t + 1));
                r.voice = {l.low, l.mid, l.high};
                r.singer = singer(w);
                for (const bool with : {true, false}) {
                    r.ownFlow = with;
                    const auto t0 = surgetest::CpuClock::now();
                    const Song s = song::compose(r);
                    (with ? took : tookRule) += (surgetest::CpuClock::now() - t0).count();
                    CHECK(s.ok);
                    Song& pile = with ? his : plain;
                    if (!pile.ok) pile = s;
                    else pile.parts[0].lines.insert(pile.parts[0].lines.end(), s.parts[0].lines.begin(), s.parts[0].lines.end());
                    if (!with) continue;
                    // Se sigue entendiendo y se puede cantar.
                    const SongStats m = measure(s);
                    strong += m.stressStrong, ++songs, worst = std::min(worst, m.stressStrong), air = std::min(air, m.restMin);
                    CHECK(m.stressStrong >= 60);
                    CHECK(m.restMin >= 0.16);
                    CHECK(m.low >= s.low - 1 && m.high <= s.high + 1 && m.chordOrColor >= 80 && m.maxLeap <= 12);
                    for (const SungLine& x : s.lead()->lines)
                        for (size_t i = 0; i < x.notes.size(); ++i) {
                            if (x.notes[i].empty()) continue;
                            CHECK(s.secondsOf(x.notes[i].back().end() - x.notes[i][0].start) >= kShortest - 0.004);   // ninguna sílaba atropellada
                            if (i + 1 < x.notes.size() && !x.notes[i + 1].empty() && !x.line.syllables[i].wordEnd && !x.line.syllables[i].stretch)
                                CHECK(s.secondsOf(x.notes[i + 1][0].start - x.notes[i][0].start) < 1.25);              // ni una palabra partida
                        }
                    CHECK(song::compose(r) == s && recompose(s.request, s) == s);
                    Song back;
                    CHECK(songFromText(songToText(s), back) && back == s);
                }
            }
            own += flowGap(his, fresh).mean() / std::size(styles), rule += flowGap(plain, fresh).mean() / std::size(styles);
        }
        std::printf("  %s: a %.2f de su ritmo (la peor canción, acentos %.0f %% y aire %.2f s); con el del estilo, a %.2f; acentos en su sitio, %.0f %%\n", people()[w].name, own, worst, air, rule, strong / songs);
        CHECK(own < 0.70 * rule && own < 0.25 && strong / songs >= 80);
        all += own, allRule += rule;
    }
    CHECK(all < 0.5 * allRule);
    std::printf("  componer tarda %.2f veces lo que sin él\n", took / tookRule);
    CHECK(took < 2 * tookRule);
}

TEST(ritmo_no_sale_siempre_la_misma_frase) {
    for (size_t w = 0; w < people().size(); ++w) {
        const songtest::Letra& l = songtest::letras()[w];
        SongRequest r = ask(l, 1);
        r.singer = singer(w);
        const Song a = song::compose(r);
        r.seeds = SongSeeds::from(2);
        const Song b = song::compose(r);
        CHECK(a.ok && b.ok);
        // Cada melodía, su ritmo; y con otra semilla, otros.
        std::map<int, std::vector<int>> first;
        std::set<std::vector<int>> kinds;
        for (const SungLine& x : a.lead()->lines)
            if (!x.empty() && first.emplace(x.tune, rhythm(x)).second) kinds.insert(rhythm(x));
        CHECK(kinds.size() + 1 >= first.size());
        int same = 0, n = 0;
        for (const SungLine& x : a.lead()->lines)
            if (const SungLine* const y = b.find(x.id); y && !x.empty() && !y->empty()) same += rhythm(x) == rhythm(*y), ++n;
        std::printf("  %s: con otra semilla, %d de %d versos con el mismo ritmo\n", people()[w].name, same, n);
        CHECK(n > 0 && same * 3 < n);
        // El estribillo que vuelve, nota por nota.
        std::map<std::string, std::vector<int>> heard;
        for (const SungLine& x : a.lead()->lines)
            if (a.sections[size_t(x.section)].kind == SectionKind::Chorus && !x.empty()) {
                const auto [it, fresh] = heard.emplace(x.line.text + std::to_string(x.to - x.from), rhythm(x));
                CHECK(fresh || it->second.size() == rhythm(x).size());
            }
    }
}

TEST(ritmo_segun_lo_que_se_le_ha_oido) {
    // Con dos frases casi no cambia nada; con muchas, manda.
    double few = 0, many = 0, rule = 0;
    for (size_t w = 0; w < 4; ++w)
        for (uint32_t seed = 1; seed <= 3; ++seed) {
            SongRequest r = ask(songtest::letras()[w], seed);
            const Flow all = singer(w).flow;
            rule += flowGap(song::compose(r), all).mean();
            r.singer = singer(w);
            many += flowGap(song::compose(r), all).mean();
            r.singer.flow.lines.resize(2);
            few += flowGap(song::compose(r), all).mean();
        }
    CHECK(many < 0.6 * rule && few > many + 0.25 * (rule - many));
}

TEST(ritmo_se_pone_y_se_quita_en_una_cancion_hecha) {
    for (size_t w = 0; w < people().size(); ++w) {
        SongRequest r = ask(songtest::letras()[w + 1], 4);
        r.singer = singer(w);
        Song his = song::compose(r);
        // Un verso retocado a mano se queda como está; el resto se escribe otra vez, con la misma música y en el mismo tono.
        const std::string mine = his.lead()->lines[1].id;
        std::vector<std::vector<SungNote>> notes = his.lead()->lines[1].notes;
        for (auto& v : notes)
            for (SungNote& q : v) q.pitch += 1;
        CHECK(setLineNotes(his, mine, notes));
        SongRequest off = his.request;
        off.ownFlow = false;
        const Song plain = recompose(off, his);
        CHECK(plain.ok && !hasFlow(plain.request) && plain.bpm == his.bpm && plain.key == his.key && plain.scale == his.scale && plain.sections == his.sections);
        beat::BeatRequest a = plain.beat, b = his.beat;
        a.sung.clear(), b.sung.clear();
        CHECK(a == b);
        CHECK(plain.find(mine)->notes == his.find(mine)->notes && plain.find(mine)->edited);
        int moved = 0;
        for (const SungLine& x : plain.lead()->lines) moved += rhythm(x) != rhythm(*his.find(x.id));
        CHECK(2 * moved > int(plain.lead()->lines.size()));
        const Flow f = singer(w).flow;
        CHECK(flowGap(plain, f).mean() > 1.3 * flowGap(his, f).mean());
        // Y al ponerlo otra vez vuelve la que era.
        SongRequest on = plain.request;
        on.ownFlow = true;
        const Song again = recompose(on, plain);
        CHECK(again.ok && notesOf(again)[0] == notesOf(his)[0] && again.key == his.key && again.sections == his.sections);
        CHECK(again.find(mine)->notes == his.find(mine)->notes);
        // Sin tocar eso, nada se mueve: ni al pedir lo mismo ni con lo que se le mida después.
        CHECK(recompose(his.request, his) == his && recompose(plain.request, plain) == plain);
        SongRequest later = his.request;
        later.singer = singer((w + 1) % people().size());
        CHECK(notesOf(recompose(later, his)) == notesOf(his));
    }
    // En una canción de antes, de una voz que ahora ya lo sabe, se puede poner.
    SongRequest r = ask(songtest::letras()[2], 4);
    r.singer = singer(3);
    r.singer.flow = {};
    const Song old = song::compose(r);
    SongRequest on = old.request;
    on.singer.flow = singer(3).flow;
    const Song now = recompose(on, old);
    CHECK(now.ok && hasFlow(now.request) && now.key == old.key && now.bpm == old.bpm && now.sections == old.sections && !(now.parts == old.parts));
    CHECK(flowGap(now, singer(3).flow).mean() < 0.7 * flowGap(old, singer(3).flow).mean());
}

TEST(ritmo_al_retocar_un_verso) {
    for (size_t w = 0; w < people().size(); ++w) {
        SongRequest r = ask(songtest::letras()[w], 6);
        r.singer = singer(w);
        const Song s = song::compose(r);
        // Un verso con otras palabras: los demás no se mueven, y él se canta con el dibujo que tenía.
        const int row = s.lead()->lines[2].line.source;
        SongRequest q = s.request;
        q.lyrics = withLyricLine(q.lyrics, row, "Hoy me levanto pensando en tu risa");
        const Song t = recompose(q, s);
        CHECK(t.ok);
        int moved = 0;
        for (const SungLine& x : t.lead()->lines)
            if (const SungLine* const o = s.find(x.id); o && o->line.text == x.line.text) moved += o->notes != x.notes;
        CHECK(moved == 0);
        // Otra melodía para uno: también con su ritmo, sin pisar a sus vecinos, y la misma semilla da la misma.
        Song u = s, v = s;
        const std::string id = s.lead()->lines[3].id;
        CHECK(rewriteLine(u, id, 9) && rewriteLine(v, id, 9) && u == v && u.find(id)->notes != s.find(id)->notes);
        const size_t at = size_t(u.find(id) - u.lead()->lines.data());
        CHECK(u.lead()->lines[at].start() >= u.lead()->lines[at - 1].end() && (at + 1 >= u.lead()->lines.size() || u.lead()->lines[at].end() <= u.lead()->lines[at + 1].start()));
        CHECK(recompose(u.request, u) == u);
        // Más lenta: lo que se cantaba sigue igual, cada nota en su compás.
        q = s.request;
        q.beat.bpm = std::max(60.0, s.bpm * 0.92);
        const Song slow = recompose(q, s);
        CHECK(slow.ok && slow.bpm < s.bpm && notesOf(slow)[0] == notesOf(s)[0]);
    }
}

TEST(ritmo_otra_voz_canta_la_misma_melodia) {
    for (size_t w = 0; w < people().size(); ++w) {
        SongRequest r = ask(songtest::letras()[w], 2);
        r.singer = singer(w);
        const Song hers = song::compose(r);
        // «Ajustarla a su voz»: solo cambia de altura, tenga el ritmo que tenga quien la canta ahora. Su ritmo se le pone si se pide.
        const SongRequest his = forVoice(hers.request, {pitch::midiToHz(42), pitch::midiToHz(47), pitch::midiToHz(56)}, singer((w + 2) % people().size()));
        CHECK(!hasFlow(his) && his.ownFlow);
        const Song a = recompose(his, hers);
        CHECK(a.ok && a.sections == hers.sections);
        int same = 0;
        for (const SungLine& x : a.lead()->lines) same += rhythm(x) == rhythm(*hers.find(x.id));
        CHECK(10 * same >= 9 * int(a.lead()->lines.size()));
        SongRequest on = a.request;
        on.singer.flow = singer((w + 2) % people().size()).flow;
        const Song b = recompose(on, a);
        const Flow f = singer((w + 2) % people().size()).flow;
        CHECK(hasFlow(b.request) && b.key == a.key && b.sections == a.sections && flowGap(b, f).mean() < flowGap(a, f).mean());
    }
}

TEST(ritmo_se_pide_con_palabras) {
    const auto reads = [](const char* phrase, bool was) {
        SongRequest r;
        r.ownFlow = was;
        std::vector<std::string> said;
        const std::string rest = readVoiceWords(phrase, r, said);
        return std::pair{r.ownFlow, rest};
    };
    for (const char* p : {"con su ritmo", "con su flow", "que lleve su flow", "con su propio ritmo", "con el mismo ritmo que canta", "que copie su ritmo", "con su forma de rapear", "como canta él"}) CHECK((reads(p, false) == std::pair{true, std::string()}));
    for (const char* p : {"con el ritmo del estilo", "sin su flow", "sin su ritmo", "con el ritmo del género", "que no copie su ritmo"}) CHECK((reads(p, true) == std::pair{false, std::string()}));
    CHECK((reads("trap triste con su flow y con piano", false) == std::pair{true, std::string("trap triste y con piano")}));
    // Hablar del ritmo de la música no es esto.
    for (const char* p : {"con más ritmo", "cambia el ritmo", "flow rápido", "ritmo de reguetón"}) CHECK(!reads(p, false).first && reads(p, true).first);
    SongRequest r;
    std::vector<std::string> said;
    readVoiceWords("a su manera", r, said);
    CHECK(r.ownFlow && r.ownWay && said == std::vector<std::string>{"Voz: a su manera"});
}
