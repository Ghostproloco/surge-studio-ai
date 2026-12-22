// Hacer música con palabras: instrumentales enteras, canciones con letra, las partes de la canción, acordes o baterías sueltas, e instrumentos.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>

#include "services/beat/beat.h"
#include "services/compose/compose.h"
#include "services/producer/language_internal.h"
#include "services/song/song.h"

namespace surge::lang {

namespace {

using Set = std::set<std::string>;

std::string trim(std::string s) {
    const auto junk = [](char c) { return std::isspace(static_cast<unsigned char>(c)) || c == '"' || c == ':'; };
    while (!s.empty() && junk(s.front())) s.erase(s.begin());
    while (!s.empty() && junk(s.back())) s.pop_back();
    return s;
}
int lines(const std::string& s) {
    int n = 0;
    bool text = false;
    for (char c : s + "\n") {
        if (c != '\n') text = text || !std::isspace(static_cast<unsigned char>(c));
        else n += text, text = false;
    }
    return n;
}
// Escrita en una sola línea, con barras: "no me llames más / que ya no estoy". Con dos, otra estrofa.
std::string verses(std::string s) {
    if (s.find('\n') != std::string::npos) return s;
    for (const auto& [bar, line] : {std::pair<std::string, const char*>{" // ", "\n\n"}, {" / ", "\n"}, {"/", "\n"}})
        for (size_t p = 0; (p = s.find(bar, p)) != std::string::npos;) s.replace(p, bar.size(), line);
    return s;
}
int ordinal(const std::string& w) {
    static const std::map<std::string, int> k = {{"primer", 1}, {"primera", 1}, {"primero", 1}, {"segundo", 2}, {"segunda", 2}, {"tercer", 3}, {"tercera", 3}, {"tercero", 3}, {"cuarto", 4}, {"cuarta", 4}, {"quinto", 5}, {"quinta", 5}, {"ultimo", -1}, {"ultima", -1}, {"ultimos", -1}, {"ultimas", -1}};
    return k.count(w) ? k.at(w) : 0;
}
// Los nombres que puede llevar cada parte en la canción.
bool isSection(const std::string& name, const std::string& kind) {
    const std::string n = producerNormalize(name);
    const auto starts = [&](const char* p) { return n.rfind(p, 0) == 0; };
    if (kind == "verso") return starts("vers") || starts("estrof");
    if (kind == "estribillo") return starts("estrib") || starts("coro") || starts("hook");
    if (kind == "pre") return starts("pre");
    if (kind == "final") return starts("final") || starts("outro");
    return starts(kind.c_str());
}
const std::map<std::string, const char*> kPartName = {{"intro", "la intro"}, {"verso", "la estrofa"}, {"pre", "el preestribillo"}, {"estribillo", "el estribillo"}, {"puente", "el puente"}, {"drop", "el drop"}, {"final", "el final"}};
const std::map<std::string, const char*> kPartTitle = {{"intro", "Intro"}, {"verso", "Verso"}, {"pre", "Preestribillo"}, {"estribillo", "Estribillo"}, {"puente", "Puente"}, {"drop", "Drop"}, {"final", "Final"}};

const std::vector<Option> kStyles = {{"Trap", "hazme una base de trap"}, {"Reggaetón", "hazme una base de reggaetón"}, {"Boom bap", "hazme una base de boom bap"}, {"Pop", "hazme una base de pop"}, {"Balada", "hazme una base de balada"}};

}  // namespace

// ------------------------------------------------------------------------------- Peticiones que no se pueden partir en trozos

bool Reader::whole() {
    // Enlaces: a «Audio desde enlaces» o, si son para la voz, a entrenarla.
    std::string urls, rest;
    for (size_t i = 0; i < text_.size();) {
        size_t j = i;
        while (j < text_.size() && !std::isspace(static_cast<unsigned char>(text_[j]))) ++j;
        const std::string w = text_.substr(i, j - i);
        const bool link = w.find("://") != std::string::npos || w.rfind("www.", 0) == 0 || w.find("youtu.be/") != std::string::npos || w.find("youtube.com/") != std::string::npos;
        (link ? urls : rest) += w + " ";
        i = j + (j < text_.size());
        while (i < text_.size() && std::isspace(static_cast<unsigned char>(text_[i])) && link) ++i;
    }
    if (!urls.empty()) {
        const std::string r = producerNormalize(rest);
        const bool train = r.find("entren") != std::string::npos || r.find("clon") != std::string::npos || r.find("mi voz") != std::string::npos;
        if (ctx_.web) return say("Bajar audio de otras webs solo se puede en el programa de Windows: el navegador no deja."), true;
        step(train ? "voice.train" : "media.links", trim(urls), train ? "Abrir «Entrenar una voz» con tus enlaces" : "Abrir «Audio desde enlaces» con lo que has pegado");
        act(Act::Kind::Other);
        return true;
    }

    // Una letra: detrás de "letra:", o varias líneas pegadas.
    std::string low = text_;
    for (char& ch : low) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    std::string head, letter;
    const size_t word = low.find("letra"), colon = text_.find(':', word == std::string::npos ? 0 : word), line = text_.find('\n');
    if (word != std::string::npos && colon != std::string::npos && colon - word < 45) head = text_.substr(0, colon), letter = text_.substr(colon + 1);
    else if (line != std::string::npos && lines(text_) >= 3) head = text_.substr(0, line), letter = text_.substr(line + 1);
    letter = verses(trim(letter));
    const std::vector<Token> words = readWords(letter.empty() ? text_ : head, ctx_, &r_.fixes);
    Clause c;
    c.set(words);
    const bool change = c.verb({Do::Change, Do::Write}) || c.any({"pon", "ponle", "ponla", "ponlo", "diga", "digan", "donde dice"});

    // "cambia el estribillo por ven conmigo esta noche", "la línea 3 ponla así: ...", "donde dice te quiero pon te odio"
    if (ctx_.song && change && letter.empty()) {
        static const Set link = {"por", "asi", "diga", "digan", "pon", "ponle", ":", "\n"}, vague = {"1", "otro", "otra", "algo"};
        std::string where;
        size_t by = 1;
        for (; by < words.size() && where.empty(); ++by) {
            if (!link.count(words[by].w)) continue;
            Clause before;
            before.set({words.begin(), words.begin() + long(by)});
            where = before.any({"melodia", "toma", "musica", "voz"}) ? "" : songPart(before);
        }
        while (!where.empty() && by < words.size() && link.count(words[by].w)) ++by;   // "por:", "así:"
        const std::string now = where.empty() ? "" : verses(trim(said(words[by - 1].end, text_.size())));
        if (now.find(' ') != std::string::npos && by < words.size() && !vague.count(words[by].w)) {
            r_.fixes.clear();
            step("song.rewrite", where + "\n" + now, "Cambiar la letra de " + (where[0] == '\xC2' ? where : inQuotes(where)) + " por: " + inQuotes(now));
            act(Act::Kind::Music, {}, 0, "song.rewrite");
            return true;
        }
    }
    if (letter.empty() || lines(letter) < 1 || letter.find(' ') == std::string::npos) return r_.fixes.clear(), false;
    if (const std::string where = ctx_.song && change ? songPart(c) : ""; !where.empty() || (ctx_.song && change)) {
        step("song.rewrite", (where.empty() ? "Toda" : where) + "\n" + letter, "Cambiar la letra de " + (where.empty() ? std::string("toda la canción") : inQuotes(where)) + " (" + std::to_string(lines(letter)) + (lines(letter) == 1 ? " línea)" : " líneas)"));
        act(Act::Kind::Music, {}, 0, "song.rewrite");
        return true;
    }
    // El estilo es lo que queda del encargo: "Hazme una canción de reggaetón triste con esta letra".
    static const Set order = {"hazme", "haz", "hace", "haceme", "crea", "creame", "quiero", "quisiera", "necesito", "monta", "montame", "arma", "armame", "una", "un", "cancion", "tema", "temazo", "que", "con", "esta", "este", "la", "el", "mi", "letra", "siguiente", "de", "a", "y", "por", "favor", "porfa", "me", "hagas", "cantame", "canta", "cante", "otra", "otro", "nueva", "nuevo", "pon", "ponle", "musica", "ahi", "va", "te", "paso", "aqui", "tienes", "es", "para", "usa", "usando"};
    std::string style;
    size_t from = 0, to = words.size();
    if (const size_t l = c.find("letra"); l < c.size()) {   // "... con esta letra": lo de delante
        to = l;
        while (to > 0 && order.count(words[to - 1].w)) --to;
        if (to == 0) from = l + 1, to = words.size();
    }
    while (from < to && order.count(words[from].w)) ++from;
    for (size_t i = from; i < to; ++i) style += (style.empty() || words[i].kind == Kind::Comma ? "" : " ") + (words[i].fixed ? words[i].w : said(words[i].at, words[i].end));
    if (head == text_.substr(0, line) && word == std::string::npos && style.empty() == false && beat::parseRequest(style).kind == beat::RequestKind::Nothing) letter = head + "\n" + letter, style.clear();   // la primera línea también era letra
    step("song.open", style + "\n" + letter, "Abrir «Canción desde la letra» con tu letra (" + std::to_string(lines(letter)) + (lines(letter) == 1 ? " línea)" : " líneas)") + (style.empty() ? "" : " y este estilo: " + inQuotes(style)));
    act(Act::Kind::Music, {}, 0, "song.open");
    return true;
}

// ---------------------------------------------------------------------------------------------------------- Instrumentales

// "Hazme un trap triste con guitarra, a 140 y en fa menor": va entera a quien las hace, con los trozos que le siguen.
bool Reader::newMusic(Clause& c) {
    if (c.first(Kind::Fx) || c.first(Kind::Chain) || c.any({"que suene", "que esto suene"}) || c.verb({Do::Up, Do::Down, Do::Remove, Do::Mute, Do::Master, Do::Mix, Do::Produce, Do::Export, Do::Save, Do::Open, Do::Fix, Do::Change, Do::Share, Do::Publish})) return false;
    if (c.question || c.any({"pon la cancion", "ponme la cancion", "pon el tema", "ponme el tema"})) return false;
    if (c.verb({Do::Add}) && !group("beat").empty() && c.any({"el beat", "la base", "la instrumental", "la musica", "el ritmo"}) && !c.first(Kind::Style)) return false;   // de la que hay
    if (beat::BeatRequest now; !ctx_.beat.empty() && beat::requestFromText(ctx_.beat, now)) {   // "ponla a 100", "otra parecida": de la que hay
        const beat::RequestKind k = beat::parseRequest(said(c, 0, c.size()), &now).kind;
        if (k == beat::RequestKind::Change || k == beat::RequestKind::Another) return false;
    }
    const bool named = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.val == "beat" || x.kind == Kind::Style || x.w == "cancion" || x.w == "tema"; });
    if (const Token* v = c.first(Kind::Track, "voz"); v && !c.any({"para mi voz", "para la voz", "a mi voz", "a la voz", "con mi voz", "para una voz"})) return false;
    if (c.any({"a mi voz", "a la voz", "para mi voz", "con mi voz"}) && named && !c.first(Kind::Style) && c.verb({Do::Add, Do::Make})) {   // "ponle música a mi voz"
        c.done();
        return ask("¿De qué estilo? La hago al tempo de lo que ya tienes.", kStyles), true;
    }
    const bool wants = c.verb({Do::Make, Do::Want, Do::Add, Do::Try, Do::Begin, Do::Take, Do::Write}) || c.any({"el estilo de", "al estilo de", "con el estilo de"}) || c.t[0].w == "un" || c.t[0].w == "una" || c.t[0].w == "otra" || c.t[0].w == "otro";
    if (c.any({"remix", "acustica", "acustico"})) {
        if (!ctx_.beat.empty() || ctx_.song) return false;
        const bool soft = c.any({"acustica", "acustico"});
        c.done();
        return ask(soft ? "Lo que ya está grabado no lo puedo volver acústico, pero sí hacerte otra base así para la voz:" : "Te hago otra base al tempo de lo que tienes, y silencias la de ahora. ¿De qué estilo?", soft ? std::vector<Option>{{"Guitarra y piano", "hazme una balada con guitarra y piano"}} : kStyles), true;
    }
    // Lo que se pide es lo primero que se nombra: "ponle un fundido a la canción" no pide una canción.
    for (size_t i = c.t[0].verb != Do::None ? 1 : 0; i < c.size(); ++i) {
        const Token& x = c.t[i];
        if (x.kind == Kind::Filler || x.kind == Kind::Degree || x.kind == Kind::Nice || x.kind == Kind::Number || (x.verb != Do::None && x.verb != Do::Record)) continue;
        if (x.kind == Kind::Common && !beat::parseRequest(x.raw).understood.empty()) continue;   // "una triste", "un buen..."
        const bool music = x.w == "estilo" || x.val == "beat" || x.val == "bateria" || x.kind == Kind::All || x.kind == Kind::Style || (x.kind == Kind::None && beat::parseRequest(x.raw).notUnderstood.empty()) || x.w == "loop" || x.w == "bucle" || x.w == "pista" || x.w == "canciones" || x.kind == Kind::Tone;
        if (!music) return false;
        break;
    }
    if (!wants || (c.first(Kind::Section) && !c.verb({Do::Make, Do::Want}))) return false;
    std::string text = said(c, 0, c.size());
    const bool song = c.any({"cancion", "tema", "temazo"});
    if (song && (c.any({"con letra", "la letra", "una letra", "cantada", "cantado", "con voz", "sobre", "que hable", "que trate"}) || c.verb({Do::Sing, Do::Write}))) {
        ask("La letra la pones tú: SURGE no las escribe. Pégamela aquí («hazme una canción con esta letra: …») o ábrela en su ventana, y le hago la música, la melodía y la voz.", {{"Abrir «Canción desde la letra»", "abre canción desde la letra"}, {"Solo la música", "hazme una instrumental"}});
        return true;
    }
    // El verbo ya se sabe lo que pide: "invéntate", "ármame"... Sin él se lee lo mismo.
    if (c.any({"pista", "canal"}) && !c.first(Kind::Style)) return false;
    const size_t after = c.t[0].verb != Do::None ? 1 : 0;
    const bool some = c.size() <= 4 && c.any({"un beat", "una base", "una instrumental", "un ritmo", "otro beat", "otra base"});   // "pon un beat"
    if (!beat::isForBeat(text) && !some) {
        if (!after || c.size() < 2 || !beat::isForBeat(said(c, after, c.size()))) return false;
        text = said(c, after, c.size());
    }
    beat::ParsedRequest q = beat::parseRequest(text);
    if (const bool same = q.understood.size() == 1 && q.understood[0].rfind("Otra", 0) == 0; same || q.kind == beat::RequestKind::Nothing || (q.understood.empty() && q.notUnderstood.empty())) {   // "hazme un beat", "quiero otra base"
        c.done();
        std::vector<Option> o = kStyles;
        if (song) o.push_back({"Con mi letra", "abre canción desde la letra"});
        ask("¿De qué estilo la quieres? También puedes decirme cómo: «trap oscuro a 140 con campanas».", o);
        return true;
    }
    // "..., a 140 | y en fa menor | y que tenga guitarra": sigue hablando de ella.
    size_t last = i_;
    while (const Clause* n = last + 1 < cl_.size() ? &cl_[last + 1] : nullptr) {
        if (n->verb({Do::Up, Do::Down, Do::Remove, Do::Mute, Do::Master, Do::Mix, Do::Produce, Do::Export, Do::Save, Do::Play, Do::Fix, Do::Record}) || n->first(Kind::Fx) || (n->first(Kind::Track) && ownVerb(*n) && !n->verb({Do::Add}))) break;
        const std::string more = said(*n, 0, n->size());
        if (!beat::parseRequest(more).notUnderstood.empty()) break;
        text += (n->join == "y" ? " y " : ", ") + more;
        ++last;
    }
    if (last > i_) q = beat::parseRequest(text);
    i_ = last;
    c.see(0, c.size());   // lo que no se ha entendido lo dice 'q'
    for (const std::string& w : q.notUnderstood)
        if (std::none_of(c.t.begin(), c.t.end(), [&](const Token& x) { return said(x.at, x.end) == w && (x.verb != Do::None || x.kind == Kind::Filler || x.kind == Kind::All || x.val == "beat" || x.val == "bateria"); })) doubt(w);
    std::string list;
    for (const std::string& u : q.understood) list += (list.empty() ? "" : " · ") + u;
    step("beat.create", text, "Crear una instrumental. " + list);
    for (const std::string& w : q.warnings) note(w);
    if (q.count > 1) note("Aquí la hago de una en una. Para oír varias y elegir, abre «Crear una instrumental».");
    if (song) say("Hago la música entera. Si tienes la letra, pégamela y hago la canción cantada.");
    act(Act::Kind::Music, {}, 0, "beat.create");
    return true;
}

// "más triste", "sin piano", "otra parecida", "más lenta": cambia la instrumental o la canción que ya hay.
bool Reader::mood(Clause& c) {
    if (!about_.empty() || c.verb({Do::Clear, Do::Hear, Do::Annoy, Do::Mask}) || c.first(Kind::Chain) || c.first(Kind::Nice) || c.first(Kind::Poor)) return false;
    const std::vector<Hit> found = hits(c);
    return std::all_of(found.begin(), found.end(), [](const Hit& h) { return h.all; }) && changeMusic(c, true);
}

bool Reader::changeMusic(const Clause& c, bool strict) {
    if (ctx_.beat.empty() && !ctx_.song) return false;
    if (c.verb({Do::Master, Do::Mix, Do::Produce, Do::Export, Do::Mute, Do::Save, Do::Play, Do::Stop, Do::Record}) || c.question) return false;
    const std::string text = said(c, 0, c.size());
    std::string rest = text, list;
    if (ctx_.song) {
        song::SongRequest r;
        Strs voice;
        rest = song::readVoiceWords(text, r, voice);
        for (const std::string& v : voice) list += (list.empty() ? "" : " · ") + v;
    }
    if (list.empty() && c.first(Kind::Fx)) return false;
    beat::BeatRequest now;
    if (!ctx_.beat.empty()) beat::requestFromText(ctx_.beat, now);
    const beat::ParsedRequest q = beat::parseRequest(rest, &now);
    const bool music = q.kind != beat::RequestKind::Nothing && !(q.kind == beat::RequestKind::New && !c.verb({Do::Make, Do::Change, Do::Convert, Do::Want, Do::Add}));
    if (!music && list.empty()) return false;
    if (!q.notUnderstood.empty() && !rest.empty()) {
        if (strict || (q.understood.empty() && list.empty())) return false;
        for (const std::string& w : q.notUnderstood)   // "cámbiame la melodía, que está muy fea": lo de fea ya se sabe
            if (std::none_of(c.t.begin(), c.t.end(), [&](const Token& x) { return said(x.at, x.end) == w && (x.kind == Kind::Poor || x.kind == Kind::Nice || x.kind == Kind::Filler || x.verb == Do::Like); })) doubt(w);
    }
    c.see(0, c.size());
    if (music)
        for (const std::string& u : q.understood) list += (list.empty() ? "" : " · ") + u;
    const std::string command = ctx_.song ? "song.change" : "beat.create";
    const std::string what = std::string("Cambiar la ") + (ctx_.song ? "canción" : "instrumental") + ": " + list;
    if (!r_.plan.steps.empty() && r_.plan.steps.back().command == command) {   // "más triste y sin piano": un solo cambio
        r_.plan.steps.back().arg += ", " + text;
        r_.plan.steps.back().text += " · " + list;
        return true;
    }
    step(command, text, what);
    act(Act::Kind::Music, {}, 0, command);
    return true;
}

// ------------------------------------------------------------------------------------------------------ La canción con letra

std::string Reader::songPart(const Clause& c) const {
    if (const size_t says = std::min({c.find("que dice"), c.find("donde dice"), c.find("donde digo")}); says < c.size()) {
        const std::string text = trim(said(c, says + 2, c.size()));
        if (!text.empty()) return c.see(says, c.size()), inQuotes(text);
    }
    std::string kind, out;
    int nth = 0, line = 0;
    const auto near = [&](size_t i) {
        if (i > 0 && ordinal(c.t[i - 1].w)) return c.see(i - 1, i), ordinal(c.t[i - 1].w);
        if (i + 1 < c.size() && c.t[i + 1].kind == Kind::Number) return c.see(i + 1, i + 2), int(c.t[i + 1].num);
        return 0;
    };
    for (size_t i = 0; i < c.size(); ++i) {
        const Token& x = c.t[i];
        if (x.kind == Kind::Section && x.val != "partes" && kind.empty()) c.see(i, i + 1), kind = x.val, nth = near(i);
        else if (x.w == "linea" || x.w == "lineas" || x.w == "frase") c.see(i, i + 1), line = near(i) ? near(i) : 1;
        else if (x.w == "coro" && kind.empty()) c.see(i, i + 1), kind = "estribillo", nth = near(i);   // en América, el estribillo es el coro
    }
    if (kind.empty()) return line ? "Línea " + std::to_string(line) : "";
    Strs all;
    for (const std::string& p : ctx_.songParts)
        if (isSection(p, kind) && std::find(all.begin(), all.end(), p) == all.end()) all.push_back(p);
    if (all.empty()) return {};
    if (nth < 0) out = all.back();
    else if (nth > 0) {
        for (const std::string& p : all)
            if (p.size() > 1 && p.substr(p.rfind(' ') + 1) == std::to_string(nth)) out = p;
        if (out.empty() && size_t(nth) <= all.size()) out = all[size_t(nth) - 1];
        if (out.empty()) return {};
    } else out = all[0];
    return out + (line ? ", línea " + std::to_string(line) : "");
}

bool Reader::song(Clause& c) {
    const bool sing = c.verb({Do::Sing}), take = c.any({"toma", "tomas"}), melody = c.first(Kind::Compose, "melody") != nullptr, letter = c.any({"letra", "letras"});
    const bool other = c.any({"otra", "otro", "de nuevo", "otra vez", "repite", "distinta", "diferente", "nueva", "nuevo"}) || c.verb({Do::Repeat, Do::Change, Do::Back});
    const bool wantsVoice = sing && !c.any({"fatal", "mal", "mi voz", "encima"}) && (c.any({"canta", "cantala", "cantalo", "cante", "cantar", "canten"}) || !c.t[0].clitic.empty());
    if (ctx_.song) {
        song::SongRequest r;
        Strs voice;
        song::readVoiceWords(said(c, 0, c.size()), r, voice);
        const bool how = c.t[0].w == "con" || c.t[0].w == "sin";   // "con mucho autotune"
        if (!voice.empty() && (how || !c.first(Kind::Fx)) && !c.verb({Do::Up, Do::Down, Do::Remove, Do::Export})) return changeMusic(c);   // "que la cante una mujer", "sin coros"
        if (c.any({"otra voz", "que voz", "quien la canta", "quien canta", "quien lo canta", "de voz"}) || (c.verb({Do::Change}) && c.has("la voz") && c.size() <= 4)) {
            step("song.open", "", "Abrir la canción: ahí ves y eliges qué voz la canta");
            act(Act::Kind::Other);
            return true;
        }
        if (std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.w.rfind("rapea", 0) == 0 || x.w.rfind("rapee", 0) == 0; })) {
            step("song.change", "rapeada", "Que los versos vayan rapeados");
            act(Act::Kind::Music, {}, 0, "song.change");
            return true;
        }
        if (c.verb({Do::Repeat}) && !take && !melody && !sing && !c.any({"al final", "veces", "bucle", "loop"}))
            if (const std::string part = songPart(c); !part.empty()) {
                const bool bad = c.has("no") || (next() && next()->has("no") && next()->verb({Do::Like}));
                if (!bad) return ask("¿Que la cante otra vez, o que suene dos veces seguidas?", {{"Que la cante otra vez", "otra toma de " + part}, {"Dos veces seguidas", "duplica " + part}}), true;
                if (next()) ++i_;
                step("song.again", part, "Cantar otra vez " + inQuotes(part));
                act(Act::Kind::Music, {}, 0, "song.again", part);
                return true;
            }
        const bool mine = sing && c.any({"mi voz", "con mi voz"}) && c.any({"cante", "canta", "cantala", "canten"});   // "que la cante mi voz"
        // Sin una voz con la que cantar se dice ya, no después de aceptar.
        if (!ctx_.noVoice.empty() && (take || wantsVoice || mine || (sing && other))) {
            const std::string why = ctx_.noVoice + (ctx_.noVoice.back() == '.' ? "" : ".");
            c.done();
            return ask("Todavía no puedo cantarla. " + why, ctx_.web ? std::vector<Option>() : std::vector<Option>{{"Mis voces", "abre mis voces"}, {"Entrenar mi voz", "entrena mi voz"}}), true;
        }
        if (sing && other && !take && !melody && !c.first(Kind::Section) && !c.any({"linea", "coro", "que dice", "otra voz"})) {
            step("song.again", "Toda", "Cantar otra vez toda la canción");
            act(Act::Kind::Music, {}, 0, "song.again", "Toda");
            return true;
        }
        if (c.has("no") && c.verb({Do::Like}))
            if (const std::string part = songPart(c); !part.empty()) return ask("¿Qué cambio en " + inQuotes(part) + "?", {{"Que la cante otra vez", "otra toma de " + part}, {"Otra melodía", "otra melodía para " + part}, {"La letra", "cambia la letra de " + part}}), true;
        const std::string where = take || melody || (sing && other) ? songPart(c) : "";
        const bool named = c.first(Kind::Section) || c.any({"linea", "coro", "que dice"});
        if ((take || (sing && other) || (melody && other)) && (named || take)) {
            if (where.empty()) {
                std::vector<Option> o;
                for (const std::string& p : ctx_.songParts)
                    if (o.size() < 6 && std::none_of(o.begin(), o.end(), [&](const Option& x) { return x.label == p; })) o.push_back({p, (melody ? "otra melodía para " : "otra toma de ") + p});
                ask("¿De qué parte?", o);
                return true;
            }
            step(melody ? "song.melody" : "song.again", where, (melody ? "Otra melodía para " : "Cantar otra vez ") + inQuotes(where));
            act(Act::Kind::Music, {}, 0, melody ? "song.melody" : "song.again", where);
            return true;
        }
        if (wantsVoice || mine || (c.any({"voz", "la voz"}) && c.verb({Do::Add}) && c.size() <= 3 && lead().empty())) {
            step("song.sing", "", "Cantar los versos que faltan con tu voz entrenada");
            act(Act::Kind::Music, {}, 0, "song.sing");
            return true;
        }
        if (const std::string part = letter && c.verb({Do::Change, Do::Write, Do::Fix}) ? songPart(c) : ""; !part.empty()) return c.done(), ask("Dime la letra nueva: «cambia " + part + " por: …». O escríbela en su ventana.", {{"Abrir la canción", "cambia la letra"}}), true;
        if (c.verb({Do::Change}) && c.first(Kind::Section)) {
            const std::string part = songPart(c);
            if (!part.empty()) return ask("¿Qué cambio en " + inQuotes(part) + "?", {{"Otra melodía", "otra melodía para " + part}, {"Que la cante otra vez", "otra toma de " + part}, {"La letra", "cambia la letra"}}), true;
        }
        if (letter && c.verb({Do::Change, Do::Write, Do::Fix})) {
            step("song.open", "", "Abrir la canción para cambiar su letra");
            act(Act::Kind::Other);
            return true;
        }
        return false;
    }
    if (letter && c.size() <= 5 && c.any({"tengo", "tengo una letra", "ya tengo la letra"}) && !c.verb({Do::Write})) {
        ask("Pégamela aquí («hazme una canción con esta letra: …») o ábrela en su ventana, y le hago la música, la melodía y la voz.", {{"Abrir «Canción desde la letra»", "abre canción desde la letra"}});
        return c.done(), true;
    }
    if (letter && (c.verb({Do::Write, Do::Make, Do::Want, Do::Add}) || c.any({"inventa", "inventame"})) && !c.any({"las letras", "la letra", "letras"})) {
        ask("La letra la pones tú: SURGE no las escribe. Con la tuya hago la música, la melodía y la voz.", {{"Abrir «Canción desde la letra»", "abre canción desde la letra"}});
        return true;
    }
    if (wantsVoice && (!c.t[0].clitic.empty() || c.first(Kind::All) || c.any({"que cante", "que la cante", "esto", "esta letra"}))) {
        ask("¿Con qué letra? Pégamela aquí («hazme una canción con esta letra: …») o ábrela en su ventana.", {{"Abrir «Canción desde la letra»", "abre canción desde la letra"}});
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------------------------------- Las partes del proyecto

std::string Reader::sectionOf(const Clause& c, std::string* called) {
    std::string kind;
    size_t at = 0;
    for (size_t i = 0; i < c.size() && kind.empty(); ++i)
        if (c.t[i].kind == Kind::Section && c.t[i].val != "partes") kind = c.t[i].val, at = i, c.see(i, i + 1);
    if (kind.empty() && c.has("el final")) kind = "final";
    if (kind.empty()) return {};
    int nth = 0;
    if (at > 0 && ordinal(c.t[at - 1].w)) nth = ordinal(c.t[at - 1].w), c.see(at - 1, at);
    else if (at + 1 < c.size() && c.t[at + 1].kind == Kind::Number && !(at + 2 < c.size() && measureWord(c.t[at + 2].w))) nth = int(c.t[at + 1].num), c.see(at + 1, at + 2);
    if (called) *called = kPartName.count(kind) ? kPartName.at(kind) : kind;
    Strs all;
    for (const ProducerSection& s : ctx_.sections)
        if (isSection(s.name, kind)) all.push_back(s.name);
    if (all.empty()) {
        const std::string title = kPartTitle.count(kind) ? kPartTitle.at(kind) : kind, who = kPartName.count(kind) ? kPartName.at(kind) : kind;
        std::string has;
        for (const ProducerSection& s : ctx_.sections) has += (has.empty() ? "" : ", ") + s.name;
        ask(has.empty() ? "Todavía no sé dónde empieza cada parte. Pon el cursor donde empieza " + who + " y márcalo, o hazlo con doble clic encima de la regla." : "No hay ninguna parte que se llame así. Tienes: " + has + ".", {{"Marcar " + title + " en el cursor", "marca aquí " + title}});
        return {};
    }
    if (nth < 0) return all.back();
    if (nth > 0) return all[std::min(size_t(nth), all.size()) - 1];
    std::string out;
    for (const std::string& n : all) out += (out.empty() ? "" : "|") + n;
    return out;
}

void Reader::sectionGain(const std::string& where, const Strs& ids, double db) {
    std::string list = where;
    for (size_t p; (p = list.find('|')) != std::string::npos;) list.replace(p, 1, " y ");
    const std::string how = db <= -40 ? "Callar " : db >= 0 ? "Subir " : "Bajar ", much = db <= -40 ? "" : " " + decibels(std::fabs(db)).substr(1);
    if (ids.empty()) step("section.gain_all", number(db) + " " + where, how + "todo" + much + " en " + list);
    for (const std::string& id : ids) select(id), step("section.gain", number(db) + " " + where, how + name(id) + much + " en " + list);
    act(Act::Kind::Section, ids, db, where);
}

bool Reader::sections(Clause& c) {
    const Token* s = c.first(Kind::Section);
    const bool parts = (s && s->val == "partes") || c.any({"cada parte", "las partes"});
    if (!s && !parts) return false;
    if (c.verb({Do::Export, Do::Sing}) || c.first(Kind::Style)) return false;
    if (!needProject()) return true;
    if (parts && !std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Section && x.val != "partes"; })) {
        if (!(c.verb({Do::Mark, Do::Name, Do::Add, Do::Tell, Do::See, Do::Open, Do::Check}) || c.question || c.any({"que", "cuales", "cuantas", "donde"}))) return false;
        c.done();
        std::string list;
        for (const ProducerSection& x : ctx_.sections) list += (list.empty() ? "" : " · ") + x.name + " (" + clock(x.from) + ")";
        if (!list.empty()) say("Las partes de la canción: " + list + ".");
        else ask("Aún no hay ninguna marcada. Pon el cursor donde empieza una y dime cuál es, o hazlo con doble clic encima de la regla.", {{"Aquí empieza la intro", "marca aquí Intro"}, {"Aquí empieza la estrofa", "marca aquí Verso"}, {"Aquí empieza el estribillo", "marca aquí Estribillo"}});
        return true;
    }
    const std::string kind = s->val;
    if (c.verb({Do::Mark}) || (c.any({"aqui", "en el cursor"}) && c.verb({Do::Add, Do::Begin, Do::Make}))) {
        const std::string title = kPartTitle.count(kind) ? kPartTitle.at(kind) : kind;
        if (!c.any({"aqui", "ahi", "en el cursor"}) && !ctx_.sections.empty()) {
            std::string list;
            for (const ProducerSection& x : ctx_.sections) list += (list.empty() ? "" : " · ") + x.name + " (" + clock(x.from) + ")";
            c.done();
            return say("Ya están marcadas: " + list + "."), true;
        }
        c.done();
        step("section.create", title, "Marcar que en el cursor empieza " + std::string(kPartName.count(kind) ? kPartName.at(kind) : kind));
        act(Act::Kind::Other);
        return true;
    }
    const std::vector<Hit> found = hits(c);
    const bool wanted = c.verb({Do::Make}) || (c.verb({Do::Add, Do::Want, Do::Lack}) && s > c.t.data() && ((s - 1)->w == "un" || (s - 1)->w == "una" || (s - 1)->w == "otro" || (s - 1)->w == "otra"));   // "ponle un puente"
    if (wanted && c.any({"un", "una", "otro", "otra"}) && found.empty() && !c.any({"corte", "silencio", "parada", "break", "fundido", "que"})) {
        if (changeMusic(c)) return true;
        std::string who = kPartName.count(kind) ? kPartName.at(kind) : kind;
        who[0] = char(std::toupper(static_cast<unsigned char>(who[0])));
        ask(who + " se monta por piezas. ¿Por dónde empiezo?", {{"Acordes y melodía", "hazme unos acordes y una melodía"}, {"Coros con tu voz", "hazme los coros con mi voz"}, {"La canción entera desde tu letra", "abre canción desde la letra"}});
        c.done();
        return true;
    }
    if (c.first(Kind::Fx) || c.verb({Do::Tune, Do::Detune, Do::Double, Do::Compress, Do::Equalize}) || (c.first(Kind::Tone) && !c.first(Kind::Tone, "pegada=") && !c.first(Kind::Tone, "pegada+") && !c.verb({Do::Hit}))) {
        std::string whole;
        for (size_t i = 0; i < c.size(); ++i) {   // la misma petición, sin la parte
            if (c.t[i].kind == Kind::Section) {
                while (!whole.empty() && (whole.ends_with(" el") || whole.ends_with(" la") || whole.ends_with(" en") || whole.ends_with(" los") || whole.ends_with(" las") || whole.ends_with(" solo"))) whole.erase(whole.rfind(' '));
                continue;
            }
            whole += (whole.empty() ? "" : " ") + said(c, i, i + 1);
        }
        c.done();
        ask("Los efectos van en la pista entera; por partes, todavía no. Por partes puedo subir, bajar o callar.", {{"Ponerlo en toda la pista", whole}});
        return true;
    }
    Strs ids;
    for (const Hit& h : found) {
        if (h.missing()) return missing(c, h.noun);
        if (!h.all) ids.insert(ids.end(), h.ids.begin(), h.ids.end());
    }
    std::string who;
    int times = 1;   // "repite el estribillo dos veces"
    if (const size_t k = c.find("veces"); k > 0 && k < c.size() && c.t[k - 1].kind == Kind::Number) times = std::clamp(int(c.t[k - 1].num), 1, 8), c.t[k - 1].kind = Kind::Common, c.see(k - 1, k + 1);
    const std::string where = sectionOf(c, &who);
    if (where.empty()) return true;   // ya se ha preguntado
    c.any({"no", "solo", "otra vez", "de nuevo", "arriba", "mas arriba"}), c.verb({Do::Repeat});
    const std::string one = where.substr(0, where.find('|'));
    const auto simple = [&](const char* command, const std::string& arg, const std::string& text) {
        step(command, arg, text);
        act(Act::Kind::Other);
        return true;
    };
    if (c.question || c.any({"donde", "cuando empieza", "cuanto dura"})) {
        for (const ProducerSection& x : ctx_.sections)
            if (("|" + where + "|").find("|" + x.name + "|") != std::string::npos) say(x.name + ": de " + clock(x.from) + " a " + clock(x.to) + " (" + number(std::round(x.to - x.from)) + " segundos).");
        c.done();
        return true;
    }
    if (c.any({"bucle", "loop"})) return simple("section.loop", one, "Repetir " + one + " en bucle");
    const bool before = c.any({"antes del", "antes de", "justo antes"}), cut = c.any({"corte", "silencio", "parada", "break"});
    if (cut || (before && c.verb({Do::Remove, Do::Mute, Do::Off, Do::Stop, Do::Cut}))) {
        for (const std::string& id : ids) select(id);
        step(ids.empty() ? "section.drop_all" : "section.drop", where, "Un tiempo de silencio" + (ids.empty() ? std::string() : " en " + name(ids[0])) + " justo antes de " + who);
        act(Act::Kind::Other, ids);
        return true;
    }
    if (c.any({"larga", "largo"}) && !c.has("mas")) return ask("¿Qué hago con " + who + "?", {{"Quitarle la mitad", "quita la mitad de " + who}, {"Quitarla entera", "quita " + who}}), true;
    if (c.has("la mitad") && c.verb({Do::Remove, Do::Cut, Do::Shorten})) return simple("section.halve", one, "Dejar " + one + " en la mitad y juntar lo de después");
    if (c.verb({Do::Shorten}) || c.any({"corta", "mas corta", "mas corto"})) return simple("section.halve", one, "Dejar " + one + " en la mitad y juntar lo de después");
    if (c.verb({Do::Lengthen}) || c.any({"mas larga", "mas largo"})) return simple("section.repeat", one, "Alargar " + one + ": repetirla a continuación");
    if (times > 1 && c.verb({Do::Add, Do::Want})) return simple("section.repeat", one, "Que " + one + " suene dos veces seguidas");   // "pon el estribillo dos veces"
    if (c.verb({Do::Repeat, Do::Duplicate}))
        for (; times > 1; --times) step("section.repeat", one, "Repetir " + one + " a continuación");
    if (c.verb({Do::Repeat, Do::Duplicate})) return simple(c.any({"al final", "final"}) ? "section.copy" : "section.repeat", one, "Repetir " + one + (c.any({"al final", "final"}) ? " al final de la canción" : " a continuación"));
    if (!ids.empty() && c.any({"solo", "sola", "solos", "solas", "nada mas que", "unicamente"}) && !c.verb({Do::Up, Do::Down, Do::Remove, Do::Mute})) {
        for (const std::string& id : ids) select(id);
        std::string all;
        for (const std::string& id : ids) all += (all.empty() ? "" : "|") + id;
        c.verb({Do::Leave, Do::Want, Do::Add, Do::Sound});
        step("section.solo", all + " " + where, "Que en " + one + " suene solo " + name(ids[0]) + (ids.size() > 1 ? " y " + std::to_string(ids.size() - 1) + " más" : ""));
        act(Act::Kind::Other, ids);
        return true;
    }
    const bool quiet = c.verb({Do::Remove, Do::Mute, Do::Off}) || c.has("sin");
    if (quiet && ids.empty() && !c.any({"volumen", "db"}) && c.size() <= 5) return simple("section.delete", one, "Quitar " + one + " entera y juntar lo de después");
    if (quiet && !ids.empty() && !amount(c).has) return sectionGain(where, ids, -60), true;
    const bool louder = c.any({"mas", "grande", "enorme"}) || c.first(Kind::Tone) || c.first(Kind::Loud) || c.first(Kind::Quiet);
    if (c.verb({Do::Go}) || (c.verb({Do::Add, Do::Back, Do::Play, Do::Hear, Do::Open}) && ids.empty() && !louder && c.size() <= 7)) return simple("section.go", one, "Ir a " + one);
    if (c.any({"empiece", "empieza", "poco a poco", "vaya subiendo", "subiendo"}) && (c.first(Kind::Quiet) || c.any({"poco a poco", "subiendo", "vaya subiendo"}))) {
        if (next() && next()->any({"subiendo", "suba", "poco a poco"})) ++i_, cl_[i_].done();
        c.any({"volumen"}), c.verb({Do::Up});
        return simple("section.ramp", "-12 0 " + one, "Que " + one + " empiece más bajo (-12 dB) y vaya subiendo");
    }
    const int way = level(c) ? level(c) : c.first(Kind::Tone) ? 1 : c.verb({Do::Hit}) ? 1 : c.has("menos") ? -1 : 1;
    const bool asked = level(c) || c.first(Kind::Tone) || c.verb({Do::Hit, Do::Add, Do::Up, Do::Down, Do::Soften}) || louder;
    if (!asked) return ask("¿Qué hago con " + who + "?", {{"Ir ahí", "llévame a " + who}, {"Darle más fuerza", "sube " + who + " 2 dB"}, {"Repetirla en bucle", "pon en bucle " + who}}), true;
    const Amount a = amount(c);
    sectionGain(where, ids, (c.verb({Do::Soften}) ? -1 : way) * (a.has ? std::clamp(std::fabs(a.v), 0.5, 12.0) : ids.empty() ? 1.5 : 2));
    return true;
}

// "Quita los primeros 10 segundos", "borra lo que hay después del minuto 3", "deja la canción en 2 minutos y medio", "quita del 1:00 al 1:20".
bool Reader::cut(Clause& c) {
    const bool drop = c.verb({Do::Remove, Do::Cut}), shorter = c.verb({Do::Shorten}) || c.any({"mas corta", "mas corto"}), keep = c.verb({Do::Leave}) || c.any({"dure", "que dure"});
    if (!(drop || shorter || keep) || !ctx_.hasProject || c.first(Kind::Section) || c.first(Kind::Fx) || c.has("fundido")) return false;
    const std::vector<Hit> found = hits(c);
    if (std::any_of(found.begin(), found.end(), [](const Hit& h) { return !h.all; }) || !about_.empty()) return false;
    const bool ours = !ctx_.beat.empty() || ctx_.song;   // la instrumental y la canción cambian de duración rehaciéndose
    std::vector<double> at;
    bool minutes = false;
    for (size_t i = 0; i < c.size(); ++i) {
        const auto unit = [&](size_t k) { return k < c.size() && (c.t[k].w == "segundo" || c.t[k].w == "segundos"); };
        double s = 0;
        if (c.t[i].kind == Kind::Time) {
            int m = 0;
            float sec = 0;
            std::sscanf(c.t[i].w.c_str(), "%d:%f", &m, &sec);
            s = m * 60 + double(sec), minutes = true;
        } else if (c.t[i].kind == Kind::Number && (unit(i + 1) || (i > 0 && unit(i - 1)) || !at.empty())) {
            s = std::fabs(c.t[i].num) * (at.empty() || unit(i + 1) || !minutes ? 1 : 60);
        } else {
            continue;
        }
        c.see(i, i + 1), c.any({"segundo", "segundos"});
        at.push_back(s);
    }
    const auto take = [&](double from, double to, const std::string& text) {   // to < 0: hasta el final
        if (ctx_.seconds > 0 && from >= ctx_.seconds - 0.5) return ask("La canción dura " + clock(ctx_.seconds) + ": ahí ya no hay nada."), true;
        c.any({"lo que hay", "lo de", "lo que va", "todo", "en adelante", "de ahi", "de la cancion", "trozo", "el trozo", "parte"}), c.verb({Do::Other});
        step("song.cut", number(from) + (to < 0 ? " fin" : " " + number(to)), text);
        act(Act::Kind::Other);
        return true;
    };
    if (at.empty()) {
        const bool end = c.any({"el final", "final"}), start = c.any({"el principio", "principio", "comienzo"});
        if (drop && (end || start) && !c.any({"silencio", "silencios", "hueco", "vacio"})) {
            c.done();
            const std::string where = end ? "final" : "principio";
            return ask("¿Qué le hago al " + where + "?", {{"Quitarle el silencio", "quita el silencio del " + where}, {end ? "Que se vaya apagando" : "Que entre poco a poco", "fundido al " + where}, {"Quitar 10 segundos", end ? "quita los últimos 10 segundos" : "quita los primeros 10 segundos"}}), true;
        }
        if (!shorter || ours) return false;
        c.done();
        std::vector<Option> o = {{"Quitar el silencio del final", "quita el silencio del final"}};
        for (const ProducerSection& s : ctx_.sections)
            if (o.size() < 4 && isSection(s.name, "verso")) o.insert(o.begin(), {"Quitar " + s.name, "quita " + s.name});
        return ask("¿Qué le quito? También puedes decirme cuánto: «déjala en 2 minutos y medio».", o), true;
    }
    if (at.size() >= 2 && drop && at[1] > at[0]) return take(at[0], at[1], "Quitar de " + clock(at[0]) + " a " + clock(at[1]) + " y juntar lo de después");
    if (at.size() != 1) return false;
    const double t = at[0];
    if (drop && c.any({"primeros", "primeras", "primer", "del principio", "de principio"})) return take(0, t, "Quitar los primeros " + spoken(t) + " segundos");
    if (drop && ctx_.seconds > 0 && c.any({"ultimos", "ultimas", "del final"})) return take(std::max(0.0, ctx_.seconds - t), -1, "Quitar los últimos " + spoken(t) + " segundos");
    if (drop && c.any({"antes del", "antes de", "hasta el", "hasta"})) return take(0, t, "Quitar todo lo de antes de " + clock(t));
    if (drop && c.any({"despues del", "despues de", "a partir del", "a partir de", "desde el", "desde", "pasado el"})) return take(t, -1, "Quitar todo lo que hay después de " + clock(t));
    if (drop || ours || c.verb({Do::Go, Do::Move})) return false;   // "corta en el minuto 1": eso divide el clip
    return take(t, -1, "Dejar la canción en " + clock(t) + ": quitar lo que hay después");
}

// El principio y el final de la canción: fundidos y silencios que sobran.
bool Reader::edges(Clause& c) {
    const bool plain = c.any({"fade", "fundido"}) && c.verb({Do::Make, Do::Add, Do::Want});   // "haz un fundido": al final, que es lo normal
    const bool end = c.any({"final", "al final", "el final", "fin", "termine", "acabe", "termina", "acaba", "acabar", "terminar"}), start = c.any({"principio", "al principio", "inicio", "comienzo", "empiece", "empezar"});
    if (!end && !start && !plain) return false;
    const bool fade = c.verb({Do::Fade}) || c.any({"fade", "fundido", "fundidos", "apagando", "apagandose", "bajando", "vaya bajando", "bajandose", "apague", "poco a poco", "final suave", "final tranquilo", "acabe suave", "termine suave", "de golpe"});
    const bool gap = c.any({"silencio", "silencios", "vacio", "hueco"}) && (c.verb({Do::Remove, Do::Cut, Do::Clean, Do::Extra}) || c.any({"muy largo", "largo", "sobra", "hay", "mucho"}));
    if (!fade && !gap) return false;
    if (!needProject()) return true;
    c.first(Kind::All), c.has("la musica");
    if (c.any({"de golpe", "en seco"}) && end) {
        if (c.verb({Do::Want, Do::Make, Do::Leave}) || c.has("que")) step("song.trim_end", "", "Que la canción acabe en seco, sin silencio al final");
        else step("song.fade_out", "4", "Que la canción se vaya apagando los últimos 4 segundos");
    } else if (gap) {
        if (next() && next()->size() <= 2 && next()->verb({Do::Remove}) && !next()->t[0].clitic.empty()) ++i_, cl_[i_].done();
        step(end && !start ? "song.trim_end" : "song.trim_start", "", end && !start ? "Quitar el silencio del final" : "Quitar el silencio del principio");
    } else {
        double secs = start && !end ? 3 : 6;
        if (double asked = 0; moment(c, asked)) secs = std::clamp(asked, 0.5, 30.0);
        else if (const Amount a = amount(c); a.has && !a.word) secs = std::clamp(std::fabs(a.v), 0.5, 30.0);
        if (start && !end) step("song.fade_in", number(secs), "Que la canción entre poco a poco (" + number(secs) + " segundos)");
        else step("song.fade_out", number(secs), "Que la canción se vaya apagando los últimos " + number(secs) + " segundos");
    }
    act(Act::Kind::Other);
    return true;
}

// ------------------------------------------------------------------------------------------- Acordes, bajos, baterías y melodías

void Reader::composeStep(const std::string& part, const std::string& style, bool other) {
    static const std::map<std::string, const char*> what = {{"chords", "unos acordes"}, {"bass", "un bajo"}, {"drums", "una batería"}, {"melody", "una melodía"}};
    static const std::map<std::string, const char*> shown = {{"reggaeton", "de reggaetón"}, {"trap", "de trap"}, {"boombap", "de boom bap"}, {"pop", "de pop"}, {"house", "de house"}, {"rock", "de rock"}, {"pocas", "con pocas notas"}, {"muchas", "con muchas notas"}, {"otra", ""}};
    const std::string arg = part == "melody" ? (style == "pocas" || style == "muchas" ? style : other ? "otra" : "") : part == "drums" ? (style == "pocas" || style == "muchas" ? "" : style) : part == "bass" ? (style == "octavas" || style == "corcheas" || style == "tresillo" ? style : style == "reggaeton" ? "tresillo" : "") : style;
    step("compose." + part, arg, std::string(other ? "Probar con otra: " : "Crear ") + what.at(part) + (shown.count(arg) && *shown.at(arg) ? " " + std::string(shown.at(arg)) : arg.empty() || arg == "otra" ? "" : " (" + arg + ")"));
    act(Act::Kind::Compose, {}, 0, part, style);
}

bool Reader::compose(Clause& c) {
    if (c.any({"no me gusta", "no me convence"}) && next() && next()->verb({Do::Make, Do::Try, Do::Change})) return c.done(), true;   // la siguiente dice qué hacer
    const bool make = c.verb({Do::Make}), add = c.verb({Do::Add, Do::Want, Do::Try, Do::Lack}), change = c.verb({Do::Change}), other = c.any({"otra", "otro", "otras", "otros", "distinta", "distinto", "diferente", "nueva"}) || change || c.has("no me gusta");
    const bool some = c.any({"una", "unos", "unas", "otra", "otro", "otros", "otras", "algo", "ideas", "idea"}) || (c.has("un") && !c.any({"un poco", "un poquito", "un pelin", "un momento", "un toque"}));
    if (c.verb({Do::On, Do::Off, Do::Back, Do::Record}) || (c.any({"pista", "canal", "track", "pistas"}) && !c.first(Kind::Style)) || c.first(Kind::Fx) || c.first(Kind::Chain) || c.verb({Do::Up, Do::Down, Do::Mute, Do::Remove, Do::Open}) || c.first(Kind::Loud) || c.first(Kind::Quiet) || c.first(Kind::Section)) return false;
    // Se mira hasta "que": en "un bajo que siga los acordes" se pide el bajo.
    Strs parts;
    std::string sound;   // el instrumento que se nombra para tocarlo
    for (size_t i = 0; i < c.size(); ++i) {
        const Token& x = c.t[i];
        if (x.w == "que" && !parts.empty()) {
            c.any({"los acordes", "la melodia", "el bajo", "la bateria"});
            break;
        }
        std::string p;
        if (x.kind == Kind::Compose) p = x.val;
        else if (x.kind == Kind::Track && (x.val == "bateria" || x.val == "bombo")) p = "drums";
        else if (x.kind == Kind::Track && x.val == "bajo") p = "bass";
        else if (x.kind == Kind::Track && (x.val == "beat" || isVocalRole(guessRoleFromName(x.w)))) return false;
        else if ((x.kind == Kind::Track || x.kind == Kind::Instrument) && x.val != "ambiente") sound = x.w;
        else continue;
        c.see(i, i + 1);
        if (!p.empty() && std::find(parts.begin(), parts.end(), p) == parts.end()) parts.push_back(p);
    }
    // "hazme un piano triste": unos acordes, tocados con eso.
    if (parts.empty() && other && (make || add || change)) {   // "no me gusta la batería, hazme otra", "prueba con otra"
        for (const Token& x : i_ > 0 ? cl_[i_ - 1].t : std::vector<Token>()) {
            if (x.kind == Kind::Compose) parts = {x.val};
            else if (x.val == "bateria") parts = {"drums"};
            else if (x.val == "bajo") parts = {"bass"};
        }
        if (parts.empty() && !talk_.last_.empty() && talk_.last_.back().kind == Act::Kind::Compose) parts = {talk_.last_.back().what};
    }
    const bool mood = c.any({"triste", "tristes", "alegre", "alegres", "oscuro", "oscuros", "bonito", "bonitos", "feliz", "melancolico", "emotivo", "romantico"}) || c.first(Kind::Tone);
    if (parts.empty() && !sound.empty() && make && some && mood) parts.push_back("chords");
    if (parts.empty()) return false;
    const Token* y = c.first(Kind::Style);
    const bool dictated = std::count_if(c.t.begin(), c.t.end(), [&](const Token& x) { return chordName(said(x.at, x.end)); }) > 2;   // "pon los acordes I V vi IV"
    if (!(make || (add && (some || y || dictated)) || change || other || (!ownVerb(c) && (some || y)))) {
        // "crea acordes y luego una batería": hereda el verbo.
        if (acts_.empty() || acts_.back().kind != Act::Kind::Compose || ownVerb(c)) return false;
    }
    if (!needProject()) return true;
    if (!ctx_.beat.empty() && other) return false;   // hay una instrumental: el cambio es suyo
    const std::string style = y ? y->val : "";
    std::string k;
    if (key(c, k) && k != ctx_.key) step("project.set_key", k, "Poner la canción en " + keyText(k));
    for (const Token& x : c.t)
        if (x.kind == Kind::Number && x.num >= 40 && x.num <= 300) step("project.set_tempo", number(x.num), "Tempo a " + number(x.num) + " BPM"), c.see(size_t(&x - c.t.data()), size_t(&x - c.t.data()) + 1);
    c.any({"a", "bpm", "tempo", "tipo", "estilo", "linea", "linea de"}), c.verb({Do::Lack});
    for (const std::string& p : parts) {
        if (p == "chords" && !other) {
            chords(c, style);
            if (!sound.empty() && sound != "piano") select("@ultima"), step("track.instrument", sound, "Tocarlos con " + sound), closed_ = r_.plan.steps.size();
        } else if (p == "melody") {
            const std::string tune = sound;
            composeStep(p, c.any({"muchas notas", "rapida", "movida", "muchas"}) ? "muchas" : c.any({"pocas notas", "tranquila", "lenta", "simple", "sencilla", "suave", "pocas"}) ? "pocas" : "", other);
            if (!tune.empty()) select("@ultima"), step("track.instrument", tune, "Tocarla con " + tune), closed_ = r_.plan.steps.size();
        } else if (p == "bass") {
            composeStep(p, c.any({"octavas", "octava"}) ? "octavas" : c.has("corcheas") ? "corcheas" : c.has("tresillo") ? "tresillo" : style, other);
        } else {
            composeStep(p, style, other);
        }
    }
    return true;
}

// La progresión: la que se dicta ("am f c g", "i v vi iv") o la que va con el ánimo.
void Reader::chords(const Clause& c, const std::string& style) {
    int tonic = 0;
    pitch::Scale scale = pitch::Scale::Major;
    if (!ctx_.key.empty()) pitch::parseKey(ctx_.key, tonic, scale);
    const bool minor = compose::isMinorScale(scale);
    std::string arg;
    bool after = false;
    const std::string typed = said(c, 0, c.size());
    const bool cased = std::any_of(typed.begin() + long(std::min<size_t>(1, typed.size())), typed.end(), [](unsigned char x) { return std::isupper(x) != 0; });   // "I V vi IV": tal como lo ha escrito
    for (size_t i = 0; i < c.size(); ++i) {
        const std::string w = cased ? said(c.t[i].at, c.t[i].end) : producerNormalize(said(c.t[i].at, c.t[i].end));
        if (!after) {
            after = c.t[i].kind == Kind::Compose;
            continue;
        }
        if (arg.empty() && (w == "de" || w == "en" || w == "con" || w == "tipo")) continue;
        if (i + 1 < c.size() && (c.t[i + 1].w == "menor" || c.t[i + 1].w == "mayor")) break;   // "en la menor": una tonalidad, no el acorde La
        const std::string fixed = cased ? w : compose::fixLowercaseProgression(w, minor);
        std::vector<compose::Chord> one;
        std::string err;
        if (!compose::parseProgression(fixed, tonic, scale, one, err)) break;
        arg += (arg.empty() ? "" : " ") + fixed;
        c.see(i, i + 1);
    }
    const bool sad = c.any({"triste", "tristes", "oscuro", "oscuros", "oscura", "melancolicos", "emotivos", "tristones"}) || c.first(Kind::Tone, "brillo-!"), happy = c.any({"alegre", "alegres", "feliz", "felices", "bonitos"});
    if (arg.empty())
        for (const auto& p : compose::progressionPresets())
            if (c.has(p.key) || (std::string(p.key) == "urbano" && style == "reggaeton") || (std::string(p.key) == "emotivo" && sad) || (std::string(p.key) == "pop" && happy)) arg = minor ? p.minor : p.major;
    const std::string rhythm = c.any({"arpegio", "arpegios", "arpegiados"}) ? "arpegio" : c.has("tresillo") || style == "reggaeton" ? "tresillo" : c.has("corcheas") ? "corcheas" : c.has("negras") ? "negras" : "";
    step("compose.chords", arg + (rhythm.empty() ? "" : " @" + rhythm), "Crear unos acordes" + (arg.empty() ? std::string() : ": " + arg) + (rhythm.empty() ? "" : ", en " + rhythm));
    act(Act::Kind::Compose, {}, 0, "chords", arg);
}

// ------------------------------------------------------------------------------------------------------------- Instrumentos

namespace {

const Set kDrumPieces = {"bateria", "bombo", "caja", "palmas", "charles"};

std::vector<size_t> instrumentsIn(const Clause& c) {
    static const Set music = {"piano", "guitarra", "sinte", "cuerdas", "vientos", "flauta", "campanas", "bajo", "bateria", "caja", "palmas", "charles", "bombo"};
    std::vector<size_t> at;
    for (size_t i = 0; i < c.size(); ++i)
        if (c.t[i].kind == Kind::Instrument || c.t[i].w == "vinilo" || (c.t[i].kind == Kind::Track && music.count(c.t[i].val))) at.push_back(i);
    return at;
}
std::string soundName(const std::string& words) {
    InstrumentType type = InstrumentType::Synth;
    const InstrumentPreset* preset = nullptr;
    return findInstrument(words, type, preset) ? preset ? preset->name : instrumentInfo(type).name : words;
}

}  // namespace

std::string Reader::instrumentNamed(const Clause& c, size_t at) const {
    std::string best;
    InstrumentType type = InstrumentType::Synth;
    const InstrumentPreset* preset = nullptr;
    for (size_t to = at + 1; to <= std::min(c.size(), at + 5); ++to)
        if (const std::string w = said(c, at, to); findInstrument(w, type, preset)) best = w, c.see(at, to);
    return best;
}

bool Reader::instrumentTrack(Clause& c) {
    const std::vector<size_t> at = instrumentsIn(c);
    if (at.empty() || c.first(Kind::Style)) return false;
    if (c.verb({Do::Change, Do::Convert}) && at.size() >= 2 && c.any({"por", "a", "en"})) {
        const Strs ids = group(c.t[at[0]].val);
        const ProducerTrack* t = ids.empty() ? nullptr : track(ids[0]);
        const std::string to = instrumentNamed(c, at.back());
        if (!t || !t->instrument || to.empty()) return false;
        c.see(at[0], at[0] + 1);
        select(t->id);
        step("track.instrument", to, name(t->id) + " pasa a sonar con " + inQuotes(soundName(to)));
        act(Act::Kind::Other, {t->id});
        return true;
    }
    const bool plays = c.verb({Do::Play}) && c.verb({Do::Want}) && !c.first(Kind::All);   // "quiero tocar el piano yo"
    if (!plays && !(c.any({"pista", "pistas", "canal", "track"}) && c.verb({Do::Make, Do::Add, Do::Want}))) return false;
    if (c.first(Kind::Fx) || c.first(Kind::Tone)) return false;
    startProject();
    const Token& x = c.t[at[0]];
    c.any({"nueva", "nuevo", "una", "un", "instrumento", "ruido"});
    std::string sound = "SURGE Drums";
    if (kDrumPieces.count(x.val)) {
        c.see(at[0], at[0] + 1);
        c.any({"caja de ritmos", "electronica", "midi", "sintetizada"});
        step("track.create_drums", "", "Crear una pista de batería para tocarla tú");
    } else {
        const std::string words = instrumentNamed(c, at[0]);
        if (words.empty()) return ask("No hay ningún instrumento que se llame " + inQuotes(said(x.at, x.end)) + ". Tengo pianos, guitarras, cuerdas, flautas, campanas, 808 y sintetizadores.", {{"Un piano", "crea una pista de piano"}, {"Una guitarra", "crea una pista de guitarra"}, {"Un sintetizador", "crea una pista de sintetizador"}}), true;
        sound = soundName(words);
        step("track.create_instrument", words, "Crear una pista de " + inQuotes(sound) + " para tocarla tú");
    }
    ProducerTrack t;
    t.id = sel_ = "@ultima", t.name = sound, t.instrument = true;
    tracks_.push_back(t);
    act(Act::Kind::Other, {"@ultima"});
    return true;
}

bool Reader::instrument(Clause& c) {
    const std::vector<size_t> at = instrumentsIn(c);
    if (at.empty() || !c.verb({Do::Make, Do::Add, Do::Want}) || !c.any({"un", "una", "unas", "unos", "nueva", "nuevo", "otra", "otro"}) || c.first(Kind::Fx) || c.first(Kind::Tone) || c.first(Kind::Loud) || c.first(Kind::Quiet)) return false;
    if (!needProject()) return true;
    if (!ctx_.beat.empty() || ctx_.song) return false;   // se mete en la instrumental que hay
    const Token& x = c.t[at[0]];
    if (kDrumPieces.count(x.val)) {   // "ponme unas palmas"
        c.done();
        return ask("Esa pieza suelta todavía no la hago: va dentro de una batería entera. ¿De qué estilo?", {{"Trap", "hazme una batería de trap"}, {"Reggaetón", "hazme una batería de reggaetón"}, {"Pop", "hazme una batería de pop"}}), true;
    }
    const std::string words = instrumentNamed(c, at[0]);
    if (words.empty()) return false;
    ask("¿Cómo lo quieres?", {{"Una pista de " + words + " para tocarla yo", "crea una pista de " + words}, {"Unos acordes ya hechos", "hazme unos acordes con " + words}, {"Una melodía ya hecha", "hazme una melodía con " + words}});
    return true;
}

}  // namespace surge::lang
