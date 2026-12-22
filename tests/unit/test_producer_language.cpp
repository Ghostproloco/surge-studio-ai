// SURGE PRODUCER: que entienda lo que se le pide. Los bancos de frases (tests/data/producer_*.tsv) y la conversación.
//
//   surge_tests producer_frases                        pasa todos los bancos y dice qué frases fallan
//   SURGE_FRASES=mis_frases.tsv surge_tests producer_mirar   enseña lo que hace con cada frase de ese archivo, sin juzgar
//
// Una línea de un banco, con tabuladores:  categoría | contexto | petición | esperado | permitido
//   contexto:  A canción con un beat y voces; B canción producida por pistas; D la de cuatro minutos (Voz, Dobles, Coros, Beat, Bajo, Guitarra y Piano);
//              T y U las de las pruebas de siempre; I la A con una instrumental de SURGE; S canción hecha desde la letra; N sin proyecto; V proyecto vacío. Con una v detrás, está elegida la voz.
//   petición:  si son varias seguidas, separadas por >>. Cada una se hace antes de la siguiente.
//   esperado:  expresiones sobre "Pista: orden argumento", separadas por " && "; todas tienen que salir. "*": no se hace nada y se dice por qué.
//              "?": se pregunta. "=texto": se contesta eso. Se pueden dar varias salidas buenas con " || ".
//   permitido: pasos de más que valen.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>

#include "services/beat/beat.h"
#include "services/producer/language.h"
#include "test_framework.h"

using namespace surge;
using lang::Reply;
using lang::Talk;

namespace {

using Strs = std::vector<std::string>;

Strs cut(const std::string& s, const std::string& sep) {
    Strs v;
    for (size_t a = 0;;) {
        const size_t b = s.find(sep, a);
        v.push_back(s.substr(a, b == std::string::npos ? b : b - a));
        if (b == std::string::npos) return v;
        a = b + sep.size();
    }
}
std::string trim(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    size_t i = 0;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    return s.substr(i);
}

ProducerContext context(const std::string& name) {
    ProducerContext c;
    if (name[0] == 'N') return c;
    c.hasProject = true;
    c.bpm = 90;
    c.key = "Am";
    const auto add = [&](const char* id, const char* n, TrackRole r, float db, bool instrument = false, bool mute = false) {
        ProducerTrack t;
        t.id = id, t.name = n, t.role = r, t.volumeDb = db, t.instrument = instrument, t.mute = mute, t.hasClips = true;
        c.tracks.push_back(t);
    };
    if (name[0] == 'V') return c;
    if (name[0] == 'A' || name[0] == 'I') {
        add("a1", "Voz principal", TrackRole::LeadVocal, 0);
        add("a2", "Beat", TrackRole::Instrumental, -3);
        add("a3", "Coros", TrackRole::Harmonies, -4);
        add("a4", "Adlibs", TrackRole::Adlibs, -6, false, true);
        c.selectedTrack = "a2";
    } else if (name[0] == 'B') {
        add("b1", "Bombo", TrackRole::Drums, 0, true);
        add("b2", "Caja", TrackRole::Drums, -2, true);
        add("b3", "Charles", TrackRole::Drums, -6, true);
        add("b4", "808", TrackRole::Bass, -3, true);
        add("b5", "Piano", TrackRole::Other, -4, true);
        add("b6", "Guitarra", TrackRole::Other, -5);
        add("b7", "Sinte", TrackRole::Other, -8, true);
        add("b8", "Voz", TrackRole::LeadVocal, 0);
        add("b9", "Coro", TrackRole::Harmonies, -5);
        c.selectedTrack = "b5";
    } else if (name[0] == 'T' || name[0] == 'U') {
        add("t1", "Voz principal", TrackRole::LeadVocal, 0);
        add("t2", "Beat", TrackRole::Instrumental, -3);
        add("t3", "Coro final", TrackRole::Harmonies, 0);
        add("t4", "Adlibs", TrackRole::Adlibs, -2, false, true);
        if (name[0] == 'U') add("t5", "808", TrackRole::Bass, 0);
        c.selectedTrack = "t2";
        c.key.clear();
    } else if (name[0] == 'J') {   // una instrumental de SURGE, con sus pistas tal como las crea, y la voz encima
        add("j1", "Bombo", TrackRole::Drums, -8, true);
        add("j2", "Bajo · 808 limpio", TrackRole::Bass, -10, true);
        add("j3", "Caja y palmas", TrackRole::Drums, -8, true);
        add("j4", "Charles", TrackRole::Drums, -14, true);
        add("j5", "Acordes · Guitarra de nailon", TrackRole::Instrumental, -5, true);
        add("j6", "Colchón · Pad cálido", TrackRole::Instrumental, -14, true);
        add("j7", "Melodía · Campana de cristal", TrackRole::Instrumental, -15, true);
        add("j8", "Voz", TrackRole::LeadVocal, 0);
        c.selectedTrack = "j1";
    } else if (name[0] == 'S') {
        add("s1", "Voz principal", TrackRole::LeadVocal, 0);
        add("s2", "Coro alto", TrackRole::Harmonies, -4);
        add("s3", "Bombo", TrackRole::Drums, 0, true);
        add("s4", "Bajo · 808 saturado", TrackRole::Bass, -2, true);
        add("s5", "Melodía · Campana de cristal", TrackRole::Other, -5, true);
        c.selectedTrack = "s5";
        c.song = true;
        c.songParts = {"Verso 1", "Estribillo", "Verso 2", "Puente"};
    } else {
        add("d1", "Voz", TrackRole::LeadVocal, 0);
        add("d2", "Dobles", TrackRole::Doubles, -8);
        add("d3", "Coros", TrackRole::Harmonies, -6);
        add("d4", "Beat", TrackRole::Instrumental, -3);
        add("d5", "Bajo", TrackRole::Bass, -4);
        add("d6", "Guitarra", TrackRole::Other, -5);
        add("d7", "Piano", TrackRole::Other, -6);
        c.selectedTrack = "d4";
    }
    if (name[0] == 'I' || name[0] == 'J' || name[0] == 'S') c.beat = beat::requestToText(beat::parseRequest("trap triste a 140 en la menor").request);
    if (name.size() > 1 && name[1] == 'v')
        for (const ProducerTrack& t : c.tracks)
            if (t.role == TrackRole::LeadVocal) c.selectedTrack = t.id;
    c.sections = {{"Intro", 0, 20}, {"Verso", 20, 60}, {"Estribillo", 60, 100}, {"Verso 2", 100, 140}, {"Estribillo 2", 140, 180}, {"Puente", 180, 200}, {"Final", 200, 240}};
    c.seconds = 240;
    return c;
}

// Los pasos con la pista a la que se hacen, y el contexto como queda después.
Strs carryOut(const ProducerPlan& p, ProducerContext& c) {
    static const std::set<std::string> project = {"mixer.", "master.", "producer.", "project.", "transport.", "render.", "compose.", "beat.", "song.", "history.", "view.", "voice.", "media.", "midi.", "bus.", "audio.", "clip.import", "clip.split", "track.create", "track.nudge_volume", "fx.master", "tone.master", "section.go", "section.loop", "section.create", "section.gain_all", "section.drop_all", "section.solo", "section.copy", "section.repeat", "section.halve", "section.delete", "section.ramp", "record.toggle", "record.metronome"};
    Strs out;
    std::string now = c.selectedTrack;
    for (const ProducerStep& s : p.steps) {
        if (s.command == "track.select") {
            now = s.arg;
            continue;
        }
        if (s.command == "track.select_clips") {
            if (!s.arg.empty()) now = "@varias";
            continue;
        }
        ProducerTrack* t = nullptr;
        for (ProducerTrack& x : c.tracks)
            if (x.id == now) t = &x;
        const bool whole = std::any_of(project.begin(), project.end(), [&](const std::string& k) { return s.command.rfind(k, 0) == 0; });
        std::string arg = s.arg;
        std::replace(arg.begin(), arg.end(), '\n', '/');
        out.push_back((whole || (!t && now != "@copia" && now != "@varias") ? "-" : t ? t->name : now == "@copia" ? "Copia" : "Varias") + ": " + s.command + " " + arg);
        if (s.command == "track.duplicate") now = "@copia";
        if (t && !whole) {
            if (s.command == "track.set_volume") t->volumeDb = float(std::atof(s.arg.c_str()));
            if (s.command == "track.set_pan") t->pan = float(std::atof(s.arg.c_str()) / 100);
            if (s.command == "track.mute") t->mute = s.arg == "on";
            if (s.command == "track.solo") t->solo = s.arg == "on";
            if (s.command == "track.send_reverb") t->reverbDb = float(std::atof(s.arg.c_str()));
        }
        if (s.command == "track.nudge_volume")
            for (ProducerTrack& x : c.tracks)
                if (("|" + s.arg.substr(s.arg.find(' ') + 1) + "|").find("|" + x.id + "|") != std::string::npos) x.volumeDb += float(std::atof(s.arg.c_str()));
        if (s.command == "mixer.master_volume") c.masterVolumeDb = float(std::atof(s.arg.c_str()));
        if (s.command == "project.set_tempo") c.bpm = std::atof(s.arg.c_str());
        if (s.command == "master.auto") c.masteringActive = true;
    }
    if (now[0] != '@') c.selectedTrack = now;
    return out;
}

struct Outcome {
    Reply reply;
    Strs steps;
    std::string text() const {
        std::string s;
        for (const std::string& x : steps) s += "[" + x + "] ";
        if (reply.ask) s += "¿" + reply.ask->text + "? ";
        for (const std::string& x : reply.plan.problems) s += "{" + x + "} ";
        if (!reply.plan.reply.empty()) s += "«" + reply.plan.reply.substr(0, 110) + "» ";
        for (const std::string& x : reply.fixes) s += "~" + x + " ";
        for (const std::string& x : reply.doubts) s += "?" + x + " ";
        return s + (reply.kind == Reply::Kind::Yes ? "(sí)" : reply.kind == Reply::Kind::No ? "(no)" : steps.empty() ? "" : reply.sure ? "(seguro)" : "(confirmar)");
    }
};
Outcome talkThrough(const std::string& where, const std::string& request) {
    ProducerContext c = context(where);
    Talk talk;
    Outcome o;
    for (const std::string& turn : cut(request, ">>")) {
        o.reply = talk.say(trim(turn), c, false);
        o.steps = carryOut(o.reply.plan, c);
        talk.done();
    }
    return o;
}

bool matches(const Outcome& o, const std::string& expected, const std::string& allowed) {
    if (expected == "*") return o.steps.empty() && (o.reply.ask || !o.reply.plan.problems.empty() || !o.reply.plan.reply.empty() || o.reply.kind != Reply::Kind::Plan);
    if (expected == "?") return o.steps.empty() && o.reply.ask && !o.reply.ask->text.empty();
    if (expected[0] == '=') return std::regex_search(o.reply.plan.reply + (o.reply.ask ? o.reply.ask->text : ""), std::regex(expected.substr(1)));
    const Strs want = cut(expected, " && ");
    std::vector<bool> hit(want.size(), false);
    for (const std::string& s : o.steps) {
        bool good = !allowed.empty() && std::regex_search(s, std::regex(allowed));
        for (size_t k = 0; k < want.size(); ++k)
            if (std::regex_search(s, std::regex(want[k]))) hit[k] = good = true;
        if (!good) return false;
    }
    return std::all_of(hit.begin(), hit.end(), [](bool h) { return h; });
}

}  // namespace

TEST(producer_frases) {
    std::vector<std::filesystem::path> banks;
    for (const auto& f : std::filesystem::directory_iterator(SURGE_TEST_DATA))
        if (f.path().extension() == ".tsv" && f.path().filename().string().rfind("producer_", 0) == 0) banks.push_back(f.path());
    std::sort(banks.begin(), banks.end());
    CHECK(!banks.empty());
    for (const auto& path : banks) {
        std::ifstream f(path);
        int n = 0, bad = 0, line = 0, doubtful = 0;
        for (std::string l; std::getline(f, l);) {
            ++line;
            if (trim(l).empty() || l[0] == '#') continue;
            Strs col = cut(l, "\t");
            col.resize(5);
            for (std::string& x : col) x = trim(x);
            ++n;
            const Outcome o = talkThrough(col[1], col[2]);
            const Strs ways = cut(col[3], " || ");
            doubtful += !o.steps.empty() && !o.reply.sure;
            if (std::any_of(ways.begin(), ways.end(), [&](const std::string& w) { return matches(o, trim(w), col[4]); })) continue;
            ++bad;
            std::printf("  %s:%d  %s\n      esperado: %s\n      hace:     %s\n", path.filename().string().c_str(), line, col[2].c_str(), col[3].c_str(), o.text().c_str());
        }
        std::printf("  [info] %s: %d frases, %d fallan, %d esperan un sí\n", path.filename().string().c_str(), n, bad, doubtful);
        CHECK(n > 0 && bad == 0);
    }
}

// La conversación. 'pending': lo propuesto está a la espera; si no, ya se ha hecho.
namespace {
struct Chat {
    ProducerContext c = context("A");
    Talk talk;
    bool pending = false;
    std::string say(const std::string& text) {
        const Outcome o = [&] {
            Outcome x;
            x.reply = talk.say(text, c, pending);
            return x;
        }();
        last = o.reply;
        if (last.kind == Reply::Kind::Yes) return pending = false, "(sí)";
        if (last.kind == Reply::Kind::No) return pending = false, talk.dropped(), "(no)";
        std::string s;
        ProducerContext after = c;
        for (const std::string& x : carryOut(last.plan, after)) s += (s.empty() ? "" : " | ") + x;
        if (!last.plan.steps.empty()) pending = true;
        next = after;
        return s;
    }
    void yes() { c = next, talk.done(), pending = false; }
    ProducerContext next;
    Reply last;
};
}  // namespace

TEST(producer_conversacion_con_una_propuesta_delante) {
    Chat x;
    CHECK(x.say("sube la voz 2") == "Voz principal: track.set_volume 2");
    CHECK(x.last.sure && !x.last.extends);
    CHECK(x.say("sí, dale") == "(sí)");
    x = {};
    x.say("sube la voz 2");
    CHECK(x.say("no") == "(no)");
    CHECK(x.say("sí").empty() && x.last.kind == Reply::Kind::Plan);   // ya no hay nada que confirmar
    x = {};
    x.say("sube la voz 2");
    CHECK(x.say("un poco más") == "Voz principal: track.set_volume 3" && x.last.extends);   // cambia la propuesta, no la suma
    CHECK(x.say("no, 5") == "Voz principal: track.set_volume 5");
    CHECK(x.say("y baja el beat") == "Voz principal: track.set_volume 5 | Beat: track.set_volume -5");
    CHECK(x.say("lo mismo en los coros") == "Voz principal: track.set_volume 5 | Beat: track.set_volume -5 | Coros: track.set_volume -6");
    CHECK(x.say("¿qué es un compresor?").empty() && !x.last.plan.reply.empty());
    CHECK(x.say("vale") == "(sí)");                                    // la pregunta de en medio no la ha borrado
    x = {};
    x.say("sube la voz 2");
    CHECK(x.say("mejor ponle eco a los coros") == "Coros: fx.add delay" && !x.last.extends);   // otra cosa: la de antes se deja
}

TEST(producer_conversacion_sobre_lo_ya_hecho) {
    Chat x;
    x.say("sube la voz 2"), x.yes();
    CHECK(x.say("un poco más") == "Voz principal: track.set_volume 3");
    x.yes();
    CHECK(x.say("lo mismo en los coros") == "Coros: track.set_volume -3");
    x.yes();
    CHECK(x.say("te has pasado") == "Coros: track.set_volume -3.5");
    x.yes();
    CHECK(x.say("no me gusta") == "-: history.undo ");
    x = {};
    x.say("ponle reverb a la voz"), x.yes();
    CHECK(x.say("no tanta") == "Voz principal: track.send_reverb -18");
    x.yes();
    CHECK(x.say("y a los coros también") == "Coros: track.send_reverb -18");
    x = {};
    x.say("ponle eco a la voz"), x.yes();
    CHECK(x.say("más") == "Voz principal: fx.nudge delay 1");
    x = {};
    CHECK(x.say("un poco más").empty() && x.last.ask);                 // no se ha hecho nada: ¿de qué?
    // Un "no" suelto después de hacer algo no lo deshace por su cuenta.
    x.say("sube la voz 2"), x.yes();
    CHECK(x.say("no").empty() && x.last.ask && x.last.ask->options[0].request == "deshaz");
    CHECK(x.say("¿qué le has hecho a la voz?").empty() && x.last.plan.reply.find("Subir «Voz principal» 2 dB") != std::string::npos);
}

// Lo que no se conoce no se hace sin preguntar, por mucho que lo demás se entienda.
TEST(producer_lo_dudoso_se_confirma) {
    const auto c = context("A");
    const auto say = [&](const char* t) { return Talk().say(t, c); };
    for (const char* t : {"sube la voz con zascandileo", "ponle reverb a la voz estilo grumplin", "masteriza la canción a lo borogove", "baja el beat menos que el frumioso"}) {
        const Reply r = say(t);
        if (r.sure || r.doubts.empty()) std::printf("  «%s» se haría sin preguntar\n", t);
        CHECK(!r.sure && !r.doubts.empty());
    }
    // Un número que nadie ha usado también cuenta. Y borrar o cerrar se pregunta siempre.
    for (const char* t : {"silencia el beat 7", "borra la voz", "quita la intro", "cierra el proyecto"}) CHECK(!say(t).sure && !say(t).plan.steps.empty());
    // Corregido porque suena igual: se dice y se hace. Corregido a ojo: se pregunta.
    Reply r = say("sube la boz");
    CHECK(r.sure && r.fixes == (Strs{"boz → voz"}));
    r = say("mastrerizala");
    CHECK(!r.plan.steps.empty() && !r.sure && !r.fixes.empty());
    // A medias también.
    r = say("sube la voz y tráeme un café");
    CHECK(!r.sure);
    // Cada opción de una pregunta lleva a alguna parte: ni un botón que no haga nada.
    for (const char* t : {"hazme una instrumental", "sube el bombo", "ponle música a mi voz", "pon el tempo", "sube la batería", "la voz va descuadrada", "recorta el final", "hazla más corta", "cambia el tono del beat", "ponle un filtro a la voz", "se oye mucho el cuarto", "pon mi voz en tono de mujer", "qué acordes tiene el beat", "hazme la voz más grave", "borra todo", "¿qué puedes hacer?", "quiero bajarme la canción", "plantilla", "asdfgh qwerty"}) {
        r = say(t);
        CHECK(r.ask && !r.ask->options.empty());
        if (!r.ask) continue;
        for (const lang::Option& o : r.ask->options) {
            Talk talk;
            const Reply x = talk.say(o.request, c);
            const bool ok = !x.lost && (!x.plan.steps.empty() || x.ask || !x.plan.reply.empty() || x.kind != Reply::Kind::Plan);
            if (!ok) std::printf("  «%s»: el botón «%s» pide «%s» y no lleva a nada\n", t, o.label.c_str(), o.request.c_str());
            CHECK(ok);
        }
    }
}

// Los ejemplos de la ventana y los de la ayuda se entienden del todo: enseñan lo que de verdad sabe hacer.
TEST(producer_ejemplos_de_verdad) {
    for (const char* where : {"N", "V", "A", "D", "I", "S"}) {
        const ProducerContext c = context(where);
        for (const std::string& x : lang::examples(c)) {
            const Reply r = Talk().say(x, c);
            const bool ok = !r.lost && r.doubts.empty() && r.fixes.empty() && (r.sure ? !r.plan.steps.empty() || !r.plan.reply.empty() : r.ask.has_value());
            if (!ok) std::printf("  %s: «%s» no se entiende del todo\n", where, x.c_str());
            CHECK(ok);
        }
    }
    const std::string help = producerHelp();
    int n = 0;
    for (size_t a = 0; (a = help.find("«", a)) != std::string::npos; ++n) {
        const size_t b = help.find("»", a);
        std::string x = help.substr(a + 2, b - a - 2);
        a = b;
        if (const size_t dots = x.find("…"); dots != std::string::npos) x.replace(dots, 3, "te espero aquí / como cada abril");
        const bool follows = x == "un poco más" || x == "lo mismo en los coros", music = x == "más lenta";
        const std::string where = music ? "I" : "A";
        Talk talk;
        ProducerContext c = context(where);
        if (follows) talk.say("sube la voz 2 dB", c), talk.done();
        const Reply r = talk.say(x, c);
        const bool ok = !r.lost && r.doubts.empty() && !r.plan.steps.empty();
        if (!ok) std::printf("  ayuda: «%s» no se entiende del todo\n", x.c_str());
        CHECK(ok);
    }
    CHECK(n > 12);
}

// Sin una voz que pueda cantar no se propone cantar: se dice por qué. Cambiar la música o la melodía, sí.
TEST(producer_cantar_necesita_una_voz) {
    ProducerContext c = context("S");
    CHECK(Talk().say("cántala", c).plan.steps.size() == 1);
    c.noVoice = "Falta decir de quién es la voz";
    for (const char* t : {"cántala", "otra toma del estribillo", "cántala otra vez", "que la cante mi voz"}) {
        const Reply r = Talk().say(t, c);
        CHECK(r.plan.steps.empty() && r.ask && r.ask->text.find(c.noVoice) != std::string::npos && r.ask->options.size() == 2);
    }
    for (const char* t : {"más lenta", "otra melodía para el estribillo", "cambia el estribillo por ven conmigo esta noche"}) CHECK(Talk().say(t, c).plan.steps.size() == 1);
}

// Una letra pegada llega entera, con sus líneas y su estilo; un enlace, tal cual.
TEST(producer_letras_y_enlaces_no_se_parten) {
    ProducerContext c = context("V");
    const auto steps = [&](const std::string& t) { return Talk().say(t, c).plan.steps; };
    auto s = steps("Hazme una canción de trap triste con esta letra:\nNo me llames más, que ya no estoy\n\nMe fui y no volveré");
    CHECK(s.size() == 1 && s[0].command == "song.open" && s[0].arg == "trap triste\nNo me llames más, que ya no estoy\n\nMe fui y no volveré");
    s = steps("quiero una balada con esta letra: te espero aquí / como cada abril");
    CHECK(s.size() == 1 && s[0].arg == "balada\nte espero aquí\ncomo cada abril");
    s = steps("Te espero aquí\ncomo cada abril\nsin saber por qué\nno te vi venir");   // solo la letra
    CHECK(s.size() == 1 && s[0].command == "song.open" && s[0].arg == "\nTe espero aquí\ncomo cada abril\nsin saber por qué\nno te vi venir");
    s = steps("baja esto https://youtu.be/AbC-12_x");
    CHECK(s.size() == 1 && s[0].command == "media.links" && s[0].arg == "https://youtu.be/AbC-12_x");
    s = steps("entrena mi voz con https://youtu.be/AbC-12_x");
    CHECK(s.size() == 1 && s[0].command == "voice.train" && s[0].arg == "https://youtu.be/AbC-12_x");
    c = context("S");
    s = steps("cambia el estribillo por ven conmigo esta noche");
    CHECK(s.size() == 1 && s[0].command == "song.rewrite" && s[0].arg == "Estribillo\nven conmigo esta noche");
}

TEST(producer_mirar) {
    const char* path = std::getenv("SURGE_FRASES");
    if (!path) return;
    std::ifstream f(path);
    CHECK(bool(f));
    for (std::string l; std::getline(f, l);) {
        if (trim(l).empty() || l[0] == '#') continue;
        const Strs col = cut(l, "\t");
        const std::string where = col.size() > 2 ? trim(col[1]) : "D", request = trim(col.size() > 2 ? col[2] : l);
        std::printf("%s\n      %s\n", request.c_str(), talkThrough(where, request).text().c_str());
    }
}
