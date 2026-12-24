// Pruebas de «canta a su manera»: leer lo que se ha medido de la persona de una voz, que la canción se escriba para ella y que se pueda quitar.
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "services/song/song.h"
#include "services/song/song_internal.h"
#include "dsp/pitch/pitch.h"
#include "services/voice/voice_auto.h"
#include "services/voice/voice_library.h"
#include "song_letras.h"
#include "test_framework.h"

using namespace surge;
using namespace surge::song;
using nlohmann::json;

namespace {

// Un hombre que canta grave y despacio, con saltos y repitiendo poca nota. Números redondos: no son de nadie.
json baritone() {
    return json::parse(R"({"format":1,"seconds":120,"sung_seconds":118,"kind":{"sung":0.95,"melodic":0.05,"spoken":0},
        "pace":{"sung":{"rate":1.6,"fast":2.2,"n":180}},"range":{"low":46,"from":50,"mid":53,"to":56,"high":60,"top":61,"bottom":45,"seconds":100},
        "tunes":{"n":160,"same":0.2,"step":0.45,"third":0.2,"leap":0.15,"melisma_end":0.3,"shapes":[[[5.5,1,-0.5,-2.8,-3.2],0.6],[[-2.5,1.5,4,-0.5,-2.5],0.4]]},
        "words":["Vibrato en 6 de cada 10 notas largas.","Afinación: natural."]})");
}
// Alguien a quien solo se le ha oído rapear, deprisa.
json rapper() {
    return json::parse(R"({"format":1,"seconds":200,"sung_seconds":4,"kind":{"sung":0,"melodic":0.02,"spoken":0.98},"pace":{"spoken":{"rate":6.4,"fast":7.6,"n":900}},"talk":{"mid":47,"n":60}})");
}
SongRequest ask(const songtest::Letra& l, uint32_t seed) {
    SongRequest r = requestFrom(l.text, l.style, seed);
    r.voice = {l.low, l.mid, l.high};
    return r;
}
voice::VoiceCard card(const json& manner) {
    voice::VoiceCard c;
    c.path = "/voces/mi voz.surgevoice";
    c.name = "mi voz";
    c.rights = {"own", "", "2026-12-24", "", "", true};
    c.info = {{"range", {{"low", 116}, {"mid", 175}, {"high", 262}}}};
    if (!manner.is_null()) c.info["manner"] = manner;
    return c;
}

}  // namespace

TEST(manera_se_lee_y_se_guarda) {
    const voice::SingerHabits h = voice::habitsFrom(baritone());
    CHECK(h.known() && h.low == 46 && h.to == 56 && h.top == 61 && h.sung.rate == 1.6 && h.sung.n == 180 && h.shapes.size() == 2);
    CHECK(std::fabs(h.wide - 0.35) < 1e-9 && h.melisma == 0.3 && h.moves == 160);
    CHECK(voice::habitsFrom(voice::habitsToJson(h)) == h);
    // Una voz de fuera puede traer cualquier cosa: lo que no se entienda, sin saber.
    for (const char* junk : {"null", "[]", "3", R"({"seconds":-1})", R"({"seconds":"x"})", R"({"seconds":1e999})",
                             R"({"seconds":100,"range":{"low":90,"from":20,"to":10,"high":5},"pace":7,"tunes":{"shapes":[[1],[[1,2,3,4,"a"],1],[[1,2,3,4,5],0.5]]}})"}) {
        const voice::SingerHabits x = voice::habitsFrom(json::parse(junk, nullptr, false));
        CHECK(x.low == 0 && x.high == 0 && x.sungSeconds == 0 && x.shapes.size() <= 1);
    }
    CHECK(card(baritone()).mannerWords().size() == 2 && card(baritone()).manner().is_object());
    CHECK(card(json()).mannerWords().empty() && !card(json()).manner().is_object());
    CHECK(card(json::parse(R"({"seconds":5,"words":[3,"bien",null]})")).mannerWords() == std::vector<std::string>{"bien"});
}

TEST(manera_la_cancion_se_escribe_para_quien_la_canta) {
    const voice::SingerHabits h = voice::habitsFrom(baritone());
    int own = 0, rule = 0, n = 0;
    double ownRate = 0, ruleRate = 0;
    for (const songtest::Letra& l : songtest::letras())
        for (uint32_t seed = 1; seed <= 2; ++seed) {
            SongRequest r = ask(l, seed);
            r.voice = {116, 175, 262};   // lo que se sabía de su voz: del La#2 al Do4
            const Song plain = song::compose(r);
            r.singer = h;
            const Song his = song::compose(r);
            CHECK(plain.ok && his.ok);
            if (!his.ok || !plain.ok) continue;
            const SongStats a = measure(plain), b = measure(his);
            // No se le manda donde no llega, y lo demás sigue siendo cantable.
            CHECK(b.high <= 62 && b.low >= 43);
            CHECK(b.stressStrong >= 72 && b.maxLeap <= 12 && b.restMin >= 0.12);
            own += b.high, rule += a.high, ++n;
            ownRate += b.rateMean, ruleRate += a.rateMean;
            // Siempre lo mismo, se guarda entera y al rehacerla sin cambios no se mueve nada.
            CHECK(song::compose(r) == his);
            Song back;
            CHECK(songFromText(songToText(his), back) && back == his);
            CHECK(recompose(r, his) == his);
        }
    CHECK(n > 0 && own <= rule + n);
    CHECK(ownRate < ruleRate);   // canta despacio: menos sílabas por segundo
}

TEST(manera_quien_rapea_no_canta_el_verso) {
    SongRequest r = ask(songtest::letras()[0], 1);   // trap: el verso va melódico
    CHECK(flowFor(r).verse == Delivery::Melodic);
    r.singer = voice::habitsFrom(rapper());
    const FlowDef f = flowFor(r);
    CHECK(f.verse == Delivery::Spoken && f.rateVerse > flowDef(r.beat.genre).rateVerse && f.rateVerse <= 1.31f * flowDef(r.beat.genre).rateVerse);
    // Con unos segundos oídos casi no cambia nada.
    json little = rapper();
    little["seconds"] = 6, little["pace"]["spoken"]["n"] = 8;
    r.singer = voice::habitsFrom(little);
    CHECK(flowFor(r).verse == Delivery::Melodic && std::fabs(flowFor(r).rateVerse / flowDef(r.beat.genre).rateVerse - 1) < 0.08);
}

TEST(manera_quien_rapea_mas_grave_de_lo_que_canta) {
    // Rapea por el Mi2 y canta los estribillos del Sol3 al La4. Antes el verso se quedaba sin una sola nota, y al cantarlo se cerraba el programa.
    json j = baritone();
    j["kind"] = {{"sung", 0.4}, {"melodic", 0.1}, {"spoken", 0.5}};
    j["range"] = {{"low", 55}, {"from", 58}, {"mid", 61}, {"to", 64}, {"high", 69}, {"top", 69}, {"bottom", 55}, {"seconds", 200}};
    for (const double talk : {40.0, 47.0, 74.0}) {
        j["talk"] = {{"mid", talk}, {"n", 300}};
        for (const songtest::Letra& l : songtest::letras()) {
            SongRequest r = ask(l, 1);
            r.voice = {196, 277, 440};
            r.verse = Delivery::Spoken;
            r.singer = voice::habitsFrom(j);
            const Song s = song::compose(r);
            CHECK(s.ok);
            for (const VoicePart& p : s.parts)
                for (const SungLine& x : p.lines) CHECK(&p != &s.parts[0] || !x.empty());
            CHECK(recompose(r, s) == s);   // pedir lo que ya es no mueve ni un verso: habría que cantarlo otra vez
            SingOptions o;
            o.outDir = "/tmp/voces", o.baseDir = "/modelos", o.guideDir = "/guia";
            SingJob job;
            std::string error;
            CHECK(makeSingJob(s, card(j), o, job, error) && job.lines.size() == pendingLines(s).size());
        }
    }
}

TEST(manera_no_se_escribe_donde_la_voz_se_estropea) {
    // Cuatro estribillos cantados arriba, en 40 minutos de rap, no son su registro: la canción salía casi una octava más aguda de lo que ha practicado su voz, y
    // al acabar de cantarla el propio programa proponía bajarla.
    json rap = rapper();
    rap["seconds"] = 2400;
    rap["talk"] = {{"mid", 47}, {"n", 900}};
    rap["range"] = {{"low", 57}, {"from", 60}, {"mid", 63}, {"to", 66}, {"high", 70}, {"top", 70}, {"bottom", 57}, {"seconds", 60}};
    const voice::VoiceRange low{pitch::midiToHz(42), pitch::midiToHz(47), pitch::midiToHz(52)};
    for (const double sung : {25.0, 72.0, 300.0}) {
        rap["sung_seconds"] = sung;
        for (const songtest::Letra& l : songtest::letras()) {
            SongRequest r = ask(l, 2);
            r.voice = low;
            r.singer = voice::habitsFrom(rap);
            const Song s = song::compose(r);
            CHECK(s.ok && fitTo(s, low).suggest == 0);
        }
    }
    for (const songtest::Letra& l : songtest::letras()) {   // y a quien canta, tampoco
        SongRequest r = ask(l, 2);
        r.voice = {pitch::midiToHz(46), pitch::midiToHz(53), pitch::midiToHz(60)};
        r.singer = voice::habitsFrom(baritone());
        CHECK(fitTo(song::compose(r), r.voice).suggest == 0);
    }
}

TEST(manera_otra_voz_no_cambia_como_se_dice) {
    // «Ajustarla a su voz»: la melodía es la misma y solo cambia de altura, rapee o no quien la canta ahora.
    int moved = 0, lines = 0;
    for (const songtest::Letra& l : songtest::letras()) {
        SongRequest r = ask(l, 1);
        r.voice = {208, 294, 466};
        const Song hers = song::compose(r);
        SongRequest his = forVoice(hers.request, {pitch::midiToHz(42), pitch::midiToHz(47), pitch::midiToHz(52)}, voice::habitsFrom(rapper()));
        const Song a = recompose(his, hers);
        CHECK(a.ok);
        const auto same = [](const Song& x, const Song& y) {
            int n = 0;
            for (const SungLine& q : x.lead()->lines)
                if (const SungLine* const o = y.find(q.id); o && o->delivery != q.delivery) ++n;
            return n;
        };
        CHECK(same(hers, a) == 0);
        // Y sigue así al cambiar luego otra cosa, al guardarla y al volver a una voz de la que no se sabe nada.
        SongRequest again = a.request;
        again.pace = 1;
        const Song b = recompose(again, a);
        CHECK(same(hers, b) == 0);
        Song back;
        CHECK(songFromText(songToText(b), back) && back == b);
        SongRequest other = b.request;
        other.voice = {98, 139, 233};
        CHECK(same(hers, recompose(other, b)) == 0);
        // Con otra melodía ya se escribe para quien la canta.
        SongRequest fresh = a.request;
        fresh.seeds = SongSeeds::from(77);
        const Song c = recompose(fresh, a);
        CHECK(c.request.heldVerse == Delivery::Auto && c.request.heldChorus == Delivery::Auto);
        lines += int(hers.lead()->lines.size()), moved += same(hers, c);
    }
    CHECK(lines > 0 && moved > 0);
}

TEST(manera_una_cancion_ya_escrita_no_se_mueve) {
    // Escrita antes de medirle: al abrirla con el perfil cambia cómo la canta, no las notas.
    SongRequest r = ask(songtest::letras()[0], 3);
    const Song old = song::compose(r);
    r.singer = voice::habitsFrom(baritone());
    const Song now = recompose(r, old);
    CHECK(now.ok && old.lead() && now.lead() && now.lead()->lines == old.lead()->lines);
}

TEST(manera_va_con_su_voz) {
    const voice::VoiceRange his{116, 175, 262}, hers{208, 294, 466};
    SongRequest r = ask(songtest::letras()[0], 3);
    r.voice = his;
    r.singer = voice::habitsFrom(baritone());
    const Song s = song::compose(r);
    CHECK(s.ok && s.request.singer.known());
    // La canta otra persona, de la que no se sabe nada: se escribe con su registro y no con el de la voz de antes.
    SongRequest other = s.request;
    other.voice = hers;
    const Song t = recompose(other, s);
    SongRequest fresh = r;
    fresh.voice = hers, fresh.singer = {};
    CHECK(t.ok && !t.request.singer.known() && t.low == song::compose(fresh).low && t.high == song::compose(fresh).high && t.low > s.low + 5);
    // De ella también se sabe: con la suya.
    json j = baritone();
    for (const char* k : {"low", "from", "mid", "to", "high", "top", "bottom"}) j["range"][k] = j["range"][k].get<double>() + 11;
    other.singer = voice::habitsFrom(j);
    CHECK(recompose(other, s).request.singer == other.singer);
    // Otra melodía para la misma voz: con lo que se sabe ahora de cómo canta, aunque la primera se escribiera antes.
    SongRequest before = r;
    before.singer = {};
    const Song old = song::compose(before);
    SongRequest again = old.request;
    again.singer = r.singer;
    CHECK(!recompose(again, old).request.singer.known());
    again.seeds = SongSeeds::from(99);
    CHECK(recompose(again, old).request.singer == r.singer);
}

TEST(manera_se_puede_quitar) {
    SongRequest r = ask(songtest::letras()[0], 1);
    r.singer = voice::habitsFrom(baritone());
    Song s = song::compose(r);
    SingOptions o;
    o.outDir = "/tmp/voces", o.baseDir = "/modelos", o.guideDir = "/guia";
    SingJob job;
    std::string error;
    CHECK(makeSingJob(s, card(baritone()), o, job, error) && job.request.contains("manner") && job.request["asked"].empty());
    CHECK(makeSingJob(s, card(json()), o, job, error) && !job.request.contains("manner"));   // una voz de antes canta como siempre
    s.request.tune = 0.9f;   // lo pedido con botones o palabras manda sobre su manera
    CHECK(makeSingJob(s, card(baritone()), o, job, error) && job.request["asked"] == json::array({"tune"}));
    // Como el estilo: se canta sin su manera, y lo ya cantado hay que cantarlo otra vez.
    markSung(s, pendingLines(s));
    CHECK(pendingLines(s).empty());
    s.request.ownWay = false;
    CHECK(!pendingLines(s).empty());
    CHECK(makeSingJob(s, card(baritone()), o, job, error) && !job.request.contains("manner"));
    Song back;
    CHECK(songFromText(songToText(s), back) && !back.request.ownWay && back == s);
    s.request.ownWay = true;
    CHECK(pendingLines(s).empty() && songToText(s).find("own_way") == std::string::npos);
}

TEST(manera_un_verso_suelto_como_los_demas) {
    SongRequest r = ask(songtest::letras()[0], 1);
    Song s = song::compose(r);
    SingOptions o;
    o.outDir = "/tmp/voces", o.baseDir = "/modelos", o.guideDir = "/guia";
    SingJob job;
    std::string error;
    const std::string voz = card(json()).path;
    // Cantada antes de saber cómo canta: un verso retocado se canta como los otros, y la canción entera, ya a su manera.
    CHECK(makeSingJob(s, card(json()), o, job, error) && !job.own);
    markSung(s, job.lines, voz, job.own);
    const std::string one = s.lead()->lines[2].id;
    CHECK(anotherTake(s, one));
    o.lines = {one};
    CHECK(makeSingJob(s, card(baritone()), o, job, error) && !job.own && !job.request.contains("manner"));
    markSung(s, job.lines, voz, job.own);
    CHECK(!sungOwnWay(s, voz));
    o.lines.clear();
    CHECK(makeSingJob(s, card(baritone()), o, job, error) && job.own && job.request.contains("manner"));
    markSung(s, job.lines, voz, job.own);
    CHECK(sungOwnWay(s, voz));
    Song back;
    CHECK(songFromText(songToText(s), back) && sungOwnWay(back, voz) && back == s);
    o.lines = {one};
    CHECK(makeSingJob(s, card(baritone()), o, job, error) && job.own);
    // Un verso con otra voz no tiene nada que ver con cómo se cantaron los demás.
    voice::VoiceCard other = card(baritone());
    other.path = "/voces/otra.surgevoice";
    CHECK(makeSingJob(s, other, o, job, error) && job.own);
    // Ni al revés: que otra voz cante un verso sin su manera no cambia lo que se sabe de la primera.
    json none;
    voice::VoiceCard third = card(none);
    third.path = "/voces/tercera.surgevoice";
    CHECK(makeSingJob(s, third, o, job, error) && !job.own);
    markSung(s, job.lines, third.path, job.own);
    CHECK(sungOwnWay(s, voz) && !sungOwnWay(s, third.path));
    o.lines = {s.lead()->lines[4].id};
    CHECK(makeSingJob(s, card(baritone()), o, job, error) && job.own);
    // Uno suelto «como el estilo» tampoco; la canción entera, sí.
    s.request.ownWay = false;
    CHECK(makeSingJob(s, card(baritone()), o, job, error) && !job.own);
    markSung(s, job.lines, voz, job.own);
    CHECK(sungOwnWay(s, voz));
    o.lines.clear();
    CHECK(makeSingJob(s, card(baritone()), o, job, error) && !job.own);
    markSung(s, job.lines, voz, job.own);
    CHECK(!sungOwnWay(s, voz) && s.sungOwn.empty());
    s.request.ownWay = true;
    // Las pistas de apoyo que se han borrado no se cantan.
    o.lines.clear();
    for (const VoicePart& p : s.parts)
        if (p.role != VoiceRole::Lead) o.skip.insert(p.id);
    CHECK(!o.skip.empty() && makeSingJob(s, card(baritone()), o, job, error) && job.outputs.size() == 1 && job.outputs[0].part == "principal");
}

TEST(manera_se_pide_con_palabras) {
    SongRequest r;
    std::vector<std::string> said;
    CHECK(readVoiceWords("trap triste sin su manera de cantar", r, said) == "trap triste" && !r.ownWay && said == std::vector<std::string>{"Voz: con la manera del estilo"});
    said.clear();
    CHECK(readVoiceWords("a su manera, con piano", r, said) == "con piano" && r.ownWay && said == std::vector<std::string>{"Voz: a su manera"});
}

TEST(manera_lo_que_cuenta_el_entrenamiento) {
    voice::AutoDone d;
    CHECK(voice::parseDone(json::parse(R"({"status":"done","output":"/v/a.surgevoice","manner":["Afinación: natural.",3]})"), d) && d.learned && d.words.size() == 1);
    CHECK(voice::parseDone(json::parse(R"({"status":"done","output":"/v/a.surgevoice","manner":[]})"), d) && d.learned && d.words.empty());
    CHECK(voice::parseDone(json::parse(R"({"status":"done","output":"/v/a.surgevoice"})"), d) && !d.learned);
}
