// Hacer música con palabras: instrumentales enteras, canciones con letra, las partes de la canción, acordes o baterías sueltas, e instrumentos.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <map>
#include <set>

#include "services/beat/beat.h"
#include "services/compose/compose.h"
#include "services/producer/language_internal.h"
#include "services/producer/mix_moves.h"
#include "services/song/song.h"

namespace surge::lang {

bool genreWord(const std::string& w) {
    const beat::ParsedRequest q = beat::parseRequest(w);
    return q.notUnderstood.empty() && !q.understood.empty() && q.understood[0].rfind("Género", 0) == 0;
}

namespace {

using Set = std::set<std::string>;
using moves::fxName;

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
int nthOf(const std::string& w) {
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

// Una palabra que nombra un género para quien hace las instrumentales: "bachata", "corrido".
bool article(const std::string& w) { return w == "el" || w == "la" || w == "los" || w == "las"; }
const Set kPieces = {"bateria", "bombo", "caja", "palmas", "charles"};
// Una palabra del programa, y no de la letra: "cambia el tempo por..."
bool termWord(const std::string& w) {
    static const Set k = {"tempo", "bpm", "velocidad", "volumen", "nivel", "tono", "tonalidad", "escala", "clave", "nota", "pista", "clip", "toma", "voz", "sonido", "instrumento", "ritmo", "nombre", "titulo", "letra", "linea", "frase", "verso", "estribillo", "coro", "puente", "color", "tema", "efecto", "filtro", "golpe", "archivo", "audio", "bus", "microfono", "salida", "entrada"};
    return k.count(w) > 0;
}
const char* const kNoLyrics = "La letra la pones tú: SURGE no las escribe.";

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
    if (trainAlone(trim(urls), rest)) return true;
    if (!urls.empty()) {
        const std::string r = producerNormalize(rest);
        const bool train = r.find("entren") != std::string::npos || r.find("clon") != std::string::npos || r.find("mi voz") != std::string::npos;
        if (ctx_.web) return say("Bajar audio de otras webs solo se puede en el programa de Windows: el navegador no deja."), true;
        if (!train && (r.find("sin voz") != std::string::npos || r.find("la voz") != std::string::npos || r.find("separa") != std::string::npos || r.find("acapella") != std::string::npos)) say("Primero hay que traer el audio. Cuando esté en la canción, dime «separa la voz» y la separo.");
        step(train ? "voice.train" : "media.links", trim(urls), train ? "Abrir «Entrenar una voz» con tus enlaces" : "Abrir «Audio desde enlaces» con lo que has pegado");
        if (train) topic_ = "entrenar";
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
    const bool change = c.verb({Do::Change, Do::Write}) || c.any({"pon", "ponle", "ponla", "ponlo", "diga", "digan", "donde dice", "donde pone"});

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
        // "la palabra corazón cámbiala por ilusión", "donde dice noche, cámbialo por día"
        if (const size_t at = c.find("la palabra"), by1 = c.find("por"); where.empty() && at < 2 && by1 > at + 3 && by1 < c.size() && by1 - at <= 7) {
            const size_t v = size_t(std::find_if(c.t.begin() + long(at), c.t.begin() + long(by1), [](const Token& x) { return x.verb == Do::Change || x.verb == Do::Add; }) - c.t.begin());
            size_t last = v;
            while (last > at + 2 && c.t[last - 1].kind == Kind::Comma) --last;
            if (v + 1 == by1 && last > at + 2) where = inQuotes(said(c.t[at + 2].at, c.t[last - 1].end)), by = by1 + 1;
        }
        // "cambia bebé por mami": unas palabras de la letra, si no son nada de la canción
        if (const size_t change1 = c.find("por"); where.empty() && change1 > 1 && change1 < c.size() && c.t[0].verb == Do::Change && c.t[0].clitic.empty()) {
            size_t from = 1;
            if (c.t[from].w == "la" && c.t[from + 1].w == "palabra") from += 2;
            const bool ours = std::any_of(c.t.begin() + long(from), c.t.begin() + long(change1), [](const Token& x) { return x.kind != Kind::None && x.kind != Kind::Filler && x.kind != Kind::Common && x.kind != Kind::Plain; }) || (change1 - from == 1 && c.t[from].kind == Kind::Common && !c.any({"en la letra", "en toda la letra", "en la cancion", "en toda la cancion", "la palabra"}) && termWord(c.t[from].w)) || ((c.t[from].w == "la" || c.t[from].w == "el") && change1 - from == 2 && termWord(c.t[from + 1].w));
            if (!ours && change1 > from && change1 - from <= 5) where = inQuotes(said(c.t[from].at, c.t[change1 - 1].end)), by = change1 + 1;
        }
        std::string now = where.empty() ? "" : verses(trim(said(words[by - 1].end, text_.size())));
        for (const char* tail : {" en toda la cancion", " en toda la canción", " en toda la letra", " en todo el tema", " en todos lados", " en todas partes", " siempre"})   // dónde, no qué
            if (now.size() > std::strlen(tail) && producerNormalize(now).ends_with(producerNormalize(tail))) now = trim(now.substr(0, now.size() - std::strlen(tail)));
        if ((now.find(' ') != std::string::npos || (where[0] == '\xC2' && !now.empty())) && by < words.size() && !vague.count(words[by].w)) {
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

// Pedir una letra, una rima o que se cambie un verso. No se escribe: se dice y se abre donde se escribe. Se mira entera, para no partir los versos.
bool Reader::lyric() {
    const std::vector<Token> words = readWords(text_, ctx_);
    Clause c;
    c.set(words);
    if (c.size() == 0 || c.any({"video", "videoclip", "mas grande", "mas grandes", "mas pequena", "que canto", "lo que canto", "lo que digo", "transcribe", "transcribeme", "de 0", "tengo una letra", "tengo la letra", "con esta letra", "con mi letra", "apuntador"}) || c.verb({Do::Clear, Do::Export})) return false;
    if (std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Hear && !x.infinitive; }) || (c.verb({Do::Hear}) && c.verb({Do::Want}))) return false;   // "que la va a oír mi abuela" no pide oírla
    // Se venía hablando de la letra: "esa no", "esa sí, sigue"
    static const std::set<std::string> more = {"esa", "esta", "ese", "este", "eso", "no", "si", "sigue", "siguiente", "otra", "otro", "mejor", "me", "gusta", "mas", "dame", "dale", "y", "ahora", "tu", "la", "otras", "va", "ya", "asi"};
    if (talk_.topic_ == "letra" && c.size() <= 5 && std::all_of(c.t.begin(), c.t.end(), [&](const Token& x) { return x.kind == Kind::Comma || more.count(x.w) > 0; }) && !(c.size() == 1 && (c.t[0].w == "si" || c.t[0].w == "no"))) {
        topic_ = "letra";
        ask("Las frases las pones tú: yo no propongo versos." + std::string(ctx_.song ? " Dime la tuya y la pongo: «cambia la línea 3 por: …»." : " Escríbelas en su ventana y le hago la música, la melodía y la voz."), {ctx_.song ? Option{"Abrir la letra", "cambia la letra"} : Option{"Abrir «Canción desde la letra»", "abre canción desde la letra"}});
        return true;
    }
    const auto w = [&](size_t i) { return i < c.size() ? c.t[i].w : std::string(); };
    const Option open = ctx_.song ? Option{"Abrir la letra", "cambia la letra"} : Option{"Abrir «Canción desde la letra»", "abre canción desde la letra"};
    // "canta esto: salgo del barrio con la cabeza alta...": la letra es lo que sigue, tal cual
    size_t k = 0;
    while (k < c.size() && (callWords().count(w(k)) || c.t[k].kind == Kind::Comma) && c.t[k].verb == Do::None) ++k;
    if (k + 1 < c.size() && c.t[k].verb == Do::Sing && c.t[k].order && !c.t[k].wish && (w(k + 1) == "esto" || (w(k + 1) == "esta" && w(k + 2) == "letra") || w(k + 1) == "asi")) {
        size_t from = k + (w(k + 1) == "esta" ? 3 : 2);
        while (from < c.size() && c.t[from].kind == Kind::Comma) ++from;
        const std::string letter = from < c.size() ? verses(trim(said(c.t[from].at, text_.size()))) : "";
        if (c.size() - from >= 5 && !(c.size() - from <= 7 && c.any({"mi voz", "otra vez", "con autotune", "con mas"}))) {
            step("song.open", "\n" + letter, "Abrir «Canción desde la letra» con tu letra (" + std::to_string(lines(letter)) + (lines(letter) == 1 ? " línea)" : " líneas)"));
            return act(Act::Kind::Music, {}, 0, "song.open"), true;
        }
    }
    const bool letter = c.any({"letra", "lirica"}), line = c.any({"frase", "frases", "linea", "lineas", "rima", "rimas", "barra", "barras", "verso nuevo", "otro verso"}), named = c.any({"la letra", "mi letra", "esta letra"});
    const auto verse = [&]() -> std::string {   // "...vale: anoche soñé que volvías"
        for (const char* p : {"vale", "empiezo", "empieza asi", "la primera es"})
            if (const size_t at = c.find(p); at < c.size() && at + 4 < c.size()) {
                size_t from = at + size_t(std::count(p, p + std::strlen(p), ' ')) + 1;
                while (from < c.size() && c.t[from].kind == Kind::Comma) ++from;
                return trim(said(c.t[from].at, text_.size()));
            }
        return {};
    };
    const auto no = [&](const std::string& text, std::vector<Option> o) {
        topic_ = "letra";
        ask(text, std::move(o));
        return true;
    };
    // "dime palabras que peguen con madrugada"
    if ((c.any({"palabras", "palabra", "algo", "cosas"}) && c.any({"que peguen con", "que pegue con", "que rimen con", "que rime con", "que suenen como"})) || c.any({"que rima con", "rimas con", "rimas para", "rimas de"}) || (c.any({"rima", "rime", "rimen", "rimar", "riman"}) && c.has("con")) || (c.has("rima") && c.verb({Do::Tell, Do::Add, Do::Want})))
        return no("Rimas no doy: la letra la pones tú. Si ya tienes el verso, escríbelo en su sitio y la canción lo sigue.", {open});
    // "dame otra frase", "yo digo una línea y tú la siguiente", "vamos haciendo la letra, empieza tú"
    const bool turns = (line && !c.first(Kind::Compose) && !c.first(Kind::Style) && !c.first(Kind::Fx) && !c.first(Kind::Instrument) && !std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Track && x.val != "voz"; }) && (c.any({"tu la siguiente", "tu otra", "la siguiente tu", "yo digo", "yo una", "sigues tu", "sigue tu"}) || (c.verb({Do::Add, Do::Tell, Do::Write, Do::Make, Do::Want}) && c.any({"otra frase", "una frase", "otra linea", "una linea", "otra rima", "una rima", "mas frases", "unas frases", "unas rimas", "otras frases", "otro verso"}) && !c.any({"por", "que diga", "cambia"}) && !c.first(Kind::Section)))) ||
                       (letter && (c.any({"empieza tu", "vamos haciendo", "vamos a hacer", "ayudame con", "ayudame a", "sigue tu", "sigue la letra", "continua la letra", "termina la letra", "acaba la letra", "inventate", "inventa", "inventame"})));
    if (turns) {
        std::vector<Option> o = {open};
        if (const std::string first = verse(); !first.empty()) o.insert(o.begin(), {"Empezar con " + inQuotes(first), "hazme una canción con esta letra: " + first});
        return no(std::string(kNoLyrics) + (ctx_.song ? " Dime tú la frase y la pongo: «cambia la línea 3 por: …»." : " Escríbela verso a verso en su ventana y le hago la música, la melodía y la voz."), o);
    }
    // "letra para una tiradera", "ponle letra de salir de abajo"
    if (letter && !ctx_.song && c.size() <= 6 && c.any({"lista", "ya tengo", "terminada", "acabada", "hecha", "escrita"})) {   // "ya está lista la letra"
        c.done();
        return ask("Pégamela aquí («hazme una canción con esta letra: …») o ábrela en su ventana, y le hago la música, la melodía y la voz.", {open}), true;
    }
    const bool mine = named && c.size() <= 5 && c.verb({Do::Make, Do::Write});   // "hazme la letra"
    if (((letter && !named && !ctx_.song) || (letter && mine) || (letter && ctx_.song && c.any({"otra letra", "una letra", "letra nueva", "nueva letra"}))) && (c.t[k].w == "letra" || c.verb({Do::Write, Do::Make, Do::Add, Do::Want}))) return no(std::string(kNoLyrics) + " Con la tuya hago la música, la melodía y la voz.", {open});
    if (!ctx_.song && c.verb({Do::Write}) && (c.first(Kind::Section) || c.any({"el coro", "un coro", "otro coro"}))) return no(std::string(kNoLyrics) + " Con la tuya hago la música, la melodía y la voz.", {open});   // "escríbeme un verso"
    if (!ctx_.song) return named && c.verb({Do::Shorten, Do::Remove, Do::Fix, Do::Write}) && !c.has("pista") ? no(std::string(kNoLyrics) + " Ábrela y la escribes a tu gusto.", {open}) : false;
    // ---- Con la canción hecha desde la letra
    const std::string part = songPart(c);
    const bool says = c.any({"que vaya de", "que hable de", "que hablen de", "que trate de", "que vaya sobre", "que hable sobre", "que sea sobre", "que diga algo"});
    const bool cramped = (c.any({"esta frase", "este verso", "esta linea", "ese verso", "esa frase"}) && (c.any({"no me cabe", "no cabe", "muy larga", "muy largo", "no entra", "no me entra"}) || c.verb({Do::Shorten})));
    const bool written = c.verb({Do::Write}) && c.first(Kind::Section);
    if (written || (says && !part.empty())) return no(std::string(kNoLyrics) + (part.empty() ? "" : " Dime la nueva: «cambia " + part + " por: …», o escríbela en su ventana."), {open});
    // "borra la frase 2", "la letra está muy larga"
    // "quita el verso 1": si es una parte de la canción, es la parte y no una línea de la letra
    const auto verses = std::count_if(ctx_.sections.begin(), ctx_.sections.end(), [](const ProducerSection& s) { return isSection(s.name, "verso"); });
    const Token* const nth = c.first(Kind::Number);
    const bool partToo = c.has("verso") && !c.any({"frase", "linea", "letra"}) && verses > 0 && (nth ? nth->num >= 1 && nth->num <= double(verses) : verses > 1 && c.any({"primer", "primero", "segundo", "ultimo"}));
    const bool row = !partToo && c.verb({Do::Remove, Do::Cut}) && c.any({"frase", "linea", "verso"}) && !c.first(Kind::Track) && !c.any({"instrumental", "el beat"}), wordy = named && c.any({"larga", "corta", "fea", "mala", "floja", "repetitiva", "aburrida"}) && !ownVerb(c);
    if (row || wordy || cramped || (named && c.any({"palabrotas", "tacos", "groserias", "palabras feas", "en ingles", "en espanol", "mas corta", "mas larga", "que rime", "mas bonita", "mas facil"}) && (c.verb({Do::Remove, Do::Add, Do::Change, Do::Make, Do::Shorten, Do::Clean, Do::Fix, Do::Leave})))) {
        say("La letra la cambias tú: te la abro. Al tocar un verso, la voz lo vuelve a cantar.");
        step("song.open", "", "Abrir la letra de la canción");
        return act(Act::Kind::Other), true;
    }
    return false;
}

// ---------------------------------------------------------------------------------------------------------- Instrumentales

// "más perreo", "de playa", "tipo RKT": dicho con palabras que conoce quien hace las instrumentales. De un estilo que no hay se avisa.
std::string Reader::beatWords(std::string text, bool tell) {
    std::string out;
    std::vector<std::pair<size_t, size_t>> at;   // cada palabra del texto
    Strs plain;
    for (size_t i = 0; i < text.size();) {
        const size_t j = std::min(text.find(' ', i), text.size());
        if (j > i) {
            std::string p = producerNormalize(text.substr(i, j - i));
            while (!p.empty() && std::strchr(",.;:", p.back())) p.pop_back();
            at.push_back({i, j}), plain.push_back(p);
        }
        i = j + 1;
    }
    const bool reg = std::any_of(plain.begin(), plain.end(), [](const std::string& w) { return w == "regueton" || w == "reggaeton" || w == "regeton" || w == "reggeton"; });
    for (size_t i = 0; i < plain.size();) {
        // "un reguetón para perrear, con el dembow bien marcado": el dembow es su ritmo y perrear, para lo que es. No son otros géneros
        if (const bool beat = i + 1 < plain.size() && plain[i] == "el" && plain[i + 1] == "dembow"; reg && (beat || (i + 1 < plain.size() && plain[i] == "para" && plain[i + 1] == "perrear"))) {
            out += std::string(out.empty() ? "" : " ") + (beat ? "mas ritmo" : "de fiesta");
            i += 2;
            continue;
        }
        const BeatWord* best = nullptr;
        size_t len = 0;
        for (const BeatWord& b : kBeatWords) {
            const Strs h = splitWords(b.heard);
            if (h.size() > len && i + h.size() <= plain.size() && std::equal(h.begin(), h.end(), plain.begin() + long(i))) best = &b, len = h.size();
        }
        out += out.empty() ? "" : " ";
        if (best) {
            out += best->meant;
            if (*best->missing && tell) note(std::string(best->missing) + " todavía no lo hago. Lo más parecido: " + std::string(best->meant).substr(0, std::string(best->meant).find(' ')) + ".");
            i += len;
        } else {
            out += text.substr(at[i].first, at[i].second - at[i].first), ++i;
        }
    }
    return out;
}

// "trap", "un drill oscuro", sin que se haya preguntado por ninguno: se propone, y que diga si es eso.
bool Reader::styleAlone(Clause& c) {
    if (c.question || cl_.size() > 1 || c.size() > 7 || tracks_.empty() || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb != Do::None || x.noun() || x.kind == Kind::Section || x.kind == Kind::Fx || x.kind == Kind::Chain || x.kind == Kind::Platform || x.kind == Kind::All || x.kind == Kind::Compose; })) return false;
    const Token* const y = c.first(Kind::Style);
    const std::string text = beatWords(said(c, 0, c.size()), false);
    const beat::ParsedRequest q = beat::parseRequest("hazme una base de " + text);
    if ((!y && !genreWord(c.t[0].w)) || !q.notUnderstood.empty() || c.any({"mas", "menos"}) || c.t[0].w == "en" || c.t[0].w == "a") return false;
    if (c.t[0].w == "un" || c.t[0].w == "una") return false;   // "un trap": ya lo pide
    c.done();
    if (!ctx_.beat.empty() && !ctx_.song) {
        const std::string kind = text.rfind("de ", 0) == 0 ? text.substr(3) : text;
        return ask("Ya hay una instrumental. ¿La paso a ese estilo, o hago otra desde cero?", {{"Pasar esta a " + kind, "que suene a " + kind}, {"Otra desde cero", "hazme una base de " + kind}}), true;
    }
    std::string list;
    for (const std::string& u : q.understood) list += (list.empty() ? "" : " · ") + u;
    step("beat.create", "hazme una base de " + text, "Crear una instrumental. " + list);
    act(Act::Kind::Music, {}, 0, "beat.create"), acts_.back().said = text;
    return unsure(), true;
}

// "hazme un reguetón para esta voz", "hazme la música de esta voz", "ya tengo la voz, ahora hazme el beat": una base nueva, y la voz se queda como está. Va
// al tempo y al tono de lo grabado: eso lo mide quien la hace.
// "que la base dure lo mismo que la voz", "acorta el beat a lo que dura mi voz", "que la música acabe con la voz"
bool lastsLikeVoice(const Clause& c) {
    return c.any({"dure lo que la voz", "dure lo mismo que la voz", "dure lo que mi voz", "dure lo mismo que mi voz", "dure igual que la voz", "dure igual que mi voz", "dure tanto como la voz", "dure tanto como mi voz", "lo que dura la voz", "lo que dura mi voz", "lo que dure la voz",
                              "donde acaba la voz", "donde acaba mi voz", "cuando acabo de cantar", "cuando acabe de cantar", "cuando termino de cantar", "cuando termine de cantar", "donde acabo de cantar", "donde termino de cantar", "acabe con la voz", "acabe con mi voz", "termine con la voz", "termine con mi voz", "acabe cuando la voz", "acabe cuando acaba la voz", "acabe cuando acabe la voz", "termine cuando termina la voz", "termine cuando termine la voz", "donde acaba la voz", "donde llega la voz",
                              "a la vez que la voz", "a la vez que mi voz", "cuando acabo yo", "cuando yo acabo", "cuando acabe yo", "cuando yo acabe", "cuando termino yo", "cuando yo termino", "cuando termine yo", "cuando yo termine", "cuando yo ya he terminado", "cuando yo ya he acabado", "cuando ya he terminado", "cuando ya he acabado", "cuando he terminado de cantar", "cuando he acabado de cantar",
                              "donde termina la voz", "del largo de la voz", "del largo de mi voz", "al largo de la voz", "la duracion de la voz", "la duracion de mi voz", "dura mas que la voz", "dura mas que mi voz", "dura mas que lo que canto", "sigue cuando ya no canto", "sigue sonando cuando ya no canto", "sigue despues de la voz", "mas larga que la voz", "mas largo que la voz", "mas larga que mi voz", "mas largo que mi voz", "mas corta que la voz", "mas corto que la voz"});
}

bool Reader::fitVoice(Clause& c) {
    if (c.question || c.first(Kind::Fx) || c.first(Kind::Section)) return false;
    const bool base = c.any({"base", "beat", "musica", "instrumental", "pista"}) || c.first(Kind::Track, "beat") || !about_.empty();
    const bool itself = (c.t[0].w == "que" || (c.size() > 1 && c.t[1].w == "que" && c.verb({Do::Make, Do::Want}))) && c.any({"dure", "acabe", "termine"}) && (!backing().empty() || !ctx_.beat.empty());   // "que dure lo que mi voz": lo dice el propio botón
    if ((!base && !itself) || !lastsLikeVoice(c)) return false;
    if (!needProject()) return true;
    c.see(0, c.size());
    while (next() && next()->size() <= 3 && next()->verb({Do::Cut, Do::Shorten, Do::Lengthen, Do::Fix, Do::Remove})) ++i_, cl_[i_].done();   // "la base es más larga que la voz, córtala"
    step("beat.fit_voice", "", "Que la base dure lo que la voz");
    act(Act::Kind::Other);
    return true;
}

std::pair<size_t, size_t> Reader::aiWords(const Clause& c) {
    for (const char* p : {"que la ia me invente", "que la ia invente", "que la ia me haga", "que la ia haga", "que la ia me cree", "que la ia cree", "que me invente la ia", "que invente la ia", "que me haga la ia", "que haga la ia",
                          "que me la haga la ia", "que la haga la ia", "que lo haga la ia", "que me la invente la ia", "que la invente la ia", "que lo invente la ia", "que la cree la ia", "que lo cree la ia",
                          "inventada por la ia", "inventado por la ia", "hecha por la ia", "hecho por la ia", "creada por la ia", "creado por la ia", "inventada con ia", "inventado con ia", "hecha con ia", "hecho con ia",
                          "y que suene de verdad", "que suene de verdad", "que suene real", "que suene muy real", "que suene mas real", "que suene como suno", "que la toque la ia", "que lo toque la ia", "tocada por la ia", "tocado por la ia", "tocada con la ia",
                          "tocado con la ia", "con la ia de musica", "con la ia", "con ia", "con inteligencia artificial", "estilo suno", "tipo suno", "como suno", "a lo suno", "como los de suno", "como las de suno"})
        if (const size_t i = c.find(p); i < c.size()) return {i, i + 1 + size_t(std::count(p, p + std::strlen(p), ' '))};
    return {c.size(), c.size()};
}

// "Vuelve a la de la IA", "pon la de la IA", "que suene la de la IA": la que ya hay. Leído como el nombre de una pista, sonaban las dos a la vez; y como petición, hacía otra.
bool Reader::aiSwitch(Clause& c) {
    const auto hers = std::find_if(tracks_.begin(), tracks_.end(), [](const ProducerTrack& t) { return t.name.rfind("IA ·", 0) == 0; });
    if (c.question || ctx_.beat.empty() || c.size() > 10 || hers == tracks_.end()) return false;
    const bool hushed = hers->mute && c.any({"suene la ia", "suena la ia", "pon la ia", "ponme la ia", "oir la ia", "escuchar la ia", "vuelve la ia"});   // está ahí, callada
    if (!hushed && !c.any({"la de la ia", "la version de la ia", "la de ia", "a la ia", "lo de la ia", "la que hizo la ia", "la que ha hecho la ia", "la que invento la ia", "la que ha inventado la ia"})) return false;
    if (c.first(Kind::Fx) || c.first(Kind::Loud) || c.first(Kind::Quiet) || c.first(Kind::Tone) || c.first(Kind::Number) || c.first(Kind::Section) || c.verb({Do::Remove, Do::Mute, Do::Up, Do::Down, Do::Export, Do::Save, Do::Fix, Do::Mix, Do::Master})) return false;
    if (c.any({"otra version", "otra de", "una nueva", "nueva version", "version nueva", "una distinta", "fiel", "libre", "que la haga", "que la invente", "que haga", "que invente", "pidele", "pide", "voz", "voces"})) return false;
    if (!c.any({"vuelve", "volver", "vuelvas", "volvamos", "regresa", "pon", "ponme", "ponla", "poner", "deja", "dejame", "dejala", "dejar", "suene", "suena", "quiero", "prefiero", "mejor", "otra vez", "me quedo con", "cambia", "pasa", "usa", "dame", "ahora", "activa"}) && !c.verb({Do::Hear, Do::Play})) return false;
    c.see(0, c.size());
    step("music_ai.switch", "ia", "Que suene la versión de la IA");
    act(Act::Kind::Other);
    return true;
}

// La instrumental, tocada por la IA de música; y la vuelta a los instrumentos de SURGE.
bool Reader::aiMusic(Clause& c) {
    if (c.question || c.first(Kind::Fx) || c.verb({Do::Export, Do::Save, Do::Open, Do::Record, Do::Master, Do::Mix})) return false;
    const bool ai = c.any({"la ia", "con ia", "de ia", "una ia", "por ia", "la inteligencia artificial", "con inteligencia artificial"}), voice = c.any({"voz", "voces", "cante", "canta", "cantar", "coros"});
    // "que suene como un tema de verdad" es mezclarla; "que suene de verdad", con otros instrumentos.
    const bool real = c.any({"suene de verdad", "suenen de verdad", "sonar de verdad", "suene real", "mas real", "mas realista", "suene realista", "a suno", "como suno", "tipo suno", "estilo suno", "nivel suno"}) &&
                      (c.verb({Do::Sound}) || c.any({"suene", "suenen", "suena"}));
    const bool back = c.any({"la de surge", "las de surge", "los de surge", "los instrumentos de surge", "la version de surge"});
    if (voice || (!ai && !real && !back)) return false;
    // "¿usas inteligencia artificial?" pregunta por SURGE; aquí se le manda hacer algo.
    if (ai && !real && !back && !c.any({"tocala", "tocalo", "toque", "toca", "tocarla", "tocar", "pasa", "pasala", "pasalo", "pasarla", "pon", "ponle", "ponla", "ponlo", "usa", "usala", "haz", "hazme", "hazla", "hazlo", "quiero", "dame", "version", "suene",
                                        "suena", "oir", "escuchar", "vuelve", "sin la ia", "sin ia"}) && !c.verb({Do::Remove, Do::Mute, Do::Make, Do::Want, Do::Add, Do::Hear})) return false;
    const bool out = c.verb({Do::Remove, Do::Mute}) || c.any({"sin la ia", "sin ia"});
    // "que la voz suene de verdad" ya se ha quedado fuera; aquí hace falta una instrumental, o que se esté hablando de ella.
    const bool coming = std::any_of(r_.plan.steps.begin(), r_.plan.steps.end(), [](const ProducerStep& s) { return s.command == "beat.create"; });   // "hazme un trap, que suene de verdad"
    if (ctx_.beat.empty() && !coming) {
        if (!ai && !(real && c.any({"beat", "base", "instrumental"}))) return false;
        if (!needProject()) return true;
        c.see(0, c.size());
        std::vector<Option> o = kStyles;
        for (Option& x : o) x.request += " con la ia";
        return askStyle("En esta canción no hay ninguna instrumental. ¿De qué estilo la hace la IA? También puedes decirme cómo: «trap oscuro a 140 con campanas».", o), true;
    }
    c.see(0, c.size());
    if (back || (ai && out)) step("music_ai.switch", "surge", "Que suenen los instrumentos de SURGE");
    else if (ai && c.verb({Do::Hear}) && !c.verb({Do::Make})) step("music_ai.switch", "ia", "Que suene la versión de la IA");
    else {
        const auto way = [](const Clause& x) {
            if (x.any({"invente", "inventa", "inventes", "inventate", "inventame", "inventada", "inventado", "la cree", "lo cree", "crea", "creame", "desde cero", "de cero", "desde 0", "de 0", "a su bola", "una nueva", "otra nueva", "otra distinta", "otra diferente"})) return "inventada";
            return x.any({"fiel", "igual", "parecida", "parecido", "casi igual"}) ? "fiel" : x.any({"libre", "diferente", "distinta", "distinto"}) ? "libre" : "";
        };
        const char* how = way(c);
        if (!*how && next() && next()->size() <= 3 && *way(*next())) how = way(*next()), ++i_, cl_[i_].done();   // "..., pero más fiel"
        step("music_ai.play", how, "Que la IA de música toque la instrumental");
    }
    act(Act::Kind::Other);
    return true;
}

bool Reader::forVoice(Clause& c) {
    if (c.question || !c.verb({Do::Make, Do::Add, Do::Want}) || c.verb({Do::Up, Do::Down, Do::Remove, Do::Mute, Do::Master, Do::Mix, Do::Export, Do::Save, Do::Open, Do::Fix, Do::Change, Do::Clash, Do::Mask}) || c.first(Kind::Fx) || c.first(Kind::Chain) || c.first(Kind::Section) || c.any({"mas", "menos", "estilo", "toque", "sonido", "aire", "efecto", "efectos", "rollo", "vibra"})) return false;
    const bool voice = c.any({"para esta voz", "para mi voz", "para la voz", "para las voces", "para una voz", "a esta voz", "a mi voz", "a la voz", "con esta voz", "con mi voz", "con la voz", "de esta voz", "de mi voz", "de la voz"}), cue = c.any({"para esto", "para lo que cante", "para lo que canto", "para lo que grabe", "con lo que cante", "con lo que grabe", "encima"});
    if (!voice && !cue) return false;
    const bool style = c.first(Kind::Style) || std::any_of(c.t.begin(), c.t.end(), [&](const Token& x) { return x.kind == Kind::Common && genreWord(x.w); });
    size_t what = c.size();   // lo que se pide: va delante de la voz
    for (size_t i = 0; i < c.size() && what == c.size(); ++i)
        if (c.t[i].val == "beat" || c.t[i].kind == Kind::Style || (c.t[i].kind == Kind::Common && genreWord(c.t[i].w))) what = i;
    const size_t sings = size_t(std::find_if(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Track && (x.val == "voz" || x.val == "voces"); }) - c.t.begin());
    if (what == c.size() || (voice && what > sings)) return false;
    std::string text;   // sin la voz ni lo que tenga que hacer con ella: "que pegue con la voz"
    for (size_t i = 0; i < c.size(); ++i) {
        const std::string& w = c.t[i].w;
        const std::string after = i + 1 < c.size() ? c.t[i + 1].w : "", then = i + 2 < c.size() ? c.t[i + 2].w : "";
        if (i > what && ((w == "que" && (c.t[i + 1 < c.size() ? i + 1 : i].wish || after == "vaya" || after == "pegue")) || ((w == "para" || w == "a" || w == "con" || w == "de") && (after == "esta" || after == "mi" || after == "la" || after == "las" || after == "una" || after == "esto" || after == "lo") && (then == "voz" || then == "voces" || then == "que" || after == "esto")) || w == "encima")) break;
        text += (text.empty() ? "" : " ") + said(c, i, i + 1);
    }
    c.done();
    if (!style) return askStyle("¿De qué estilo? La hago al tempo y al tono de lo que ya tienes.", kStyles);
    text = beatWords(text);
    const beat::ParsedRequest q = beat::parseRequest(text);
    for (const std::string& w : q.notUnderstood)
        if (std::none_of(c.t.begin(), c.t.end(), [&](const Token& x) { return x.w == producerNormalize(w) && (x.verb != Do::None || x.kind == Kind::Filler || x.val == "beat"); })) doubt(w);
    std::string list;
    for (const std::string& u : q.understood) list += (list.empty() ? "" : " · ") + u;
    step("beat.create", text, "Crear una instrumental para tu voz. " + list);
    for (const std::string& w : q.warnings) note(w);
    act(Act::Kind::Music, {}, 0, "beat.create"), acts_.back().said = text;
    return true;
}

// "hazme otro", "dame otra", "otra versión": de lo último que se hizo. Si no se ha hecho nada, ¿otro qué?
bool Reader::another(Clause& c) {
    if (i_ > 0 && std::any_of(cl_[i_ - 1].t.begin(), cl_[i_ - 1].t.end(), [](const Token& x) { return x.kind == Kind::Compose || x.val == "bateria" || x.val == "bajo"; })) return false;   // "no me gusta la batería, hazme otra"
    if (c.question || c.size() > 7 || !c.any({"otra", "otro", "otras", "otros"}) || !hits(c).empty() || c.first(Kind::Section) || c.first(Kind::Fx) || c.first(Kind::Compose) || c.first(Kind::Style) || c.first(Kind::Instrument) || c.first(Kind::Number)) return false;
    if (c.verb({Do::Up, Do::Down, Do::Remove, Do::Mute, Do::Record, Do::Open, Do::Save, Do::Export, Do::Sing, Do::Change, Do::Try, Do::Hear, Do::Play, Do::Back, Do::Undo, Do::Import, Do::Name}) || c.any({"vez", "lado", "toma", "voz", "pista", "cancion", "tema", "proyecto", "letra", "frase", "linea", "verso", "rima", "poco", "tono", "tempo", "cosa", "nombre", "titulo", "plantilla", "oido", "oreja", "copia"})) return false;
    if (!talk_.last_.empty() && talk_.last_.back().kind != Act::Kind::Music) return false;
    if (!ctx_.beat.empty() || ctx_.song || !talk_.last_.empty()) return false;   // quien hace las instrumentales ya sabe qué es "otra"
    if (!(c.verb({Do::Make, Do::Add, Do::Want}) || c.any({"version"}) || c.size() <= 2)) return false;
    if (!needProject()) return true;
    std::string how;   // "otro más oscuro"
    for (const Token& x : c.t)
        if ((x.kind == Kind::Common || x.kind == Kind::Tone) && x.verb == Do::None && x.w != "otra" && x.w != "otro" && x.w != "version" && !beat::parseRequest("una base " + x.w).understood.empty()) how += " " + (x.w.back() == 'o' ? x.w.substr(0, x.w.size() - 1) + "a" : x.w);
    c.done();
    std::vector<Option> o = {{"Otra instrumental" + how, "hazme una instrumental" + how}};
    if (how.empty()) o.push_back({"Otra melodía", "hazme una melodía"});
    o.push_back({"Guardar una copia y seguir", "guarda una copia"});
    return ask("¿Otra qué? Todavía no te he hecho ninguna.", o), true;
}

// "Hazme un trap triste con guitarra, a 140 y en fa menor": va entera a quien las hace, con los trozos que le siguen.
bool Reader::newMusic(Clause& c) {
    // "métele más bajos al beat", "quiero que el beat tenga más bajo": al que ya suena
    if (!group("beat").empty() && !c.verb({Do::Make}) && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Tone; }) && c.any({"mas", "menos"}) && c.any({"al beat", "a la base", "a la instrumental", "a la musica", "el beat", "la base", "la instrumental", "la musica", "del beat"})) return false;
    // "hazme un reggaetón con la IA" pide las dos cosas: primero hay que hacerlo.
    const bool byAi = aiWords(c).first < c.size(), both = byAi && c.first(Kind::Style) && (c.verb({Do::Make, Do::Want, Do::Add}) || c.any({"un", "una", "otro", "otra"}));
    if (!both && aiMusic(c)) return true;
    if (styleAlone(c)) return true;
    if (forVoice(c)) return true;
    if (another(c)) return true;
    if (c.first(Kind::Fx) || c.first(Kind::Chain) || (c.first(Kind::AnyFx) && !c.first(Kind::Style)) || (!both && c.any({"que suene", "que esto suene"})) || c.verb({Do::Up, Do::Down, Do::Remove, Do::Mute, Do::Master, Do::Mix, Do::Produce, Do::Export, Do::Save, Do::Open, Do::Fix, Do::Change, Do::Share, Do::Publish})) return false;
    if (c.verb({Do::Sound}) && c.any({"hazme sonar", "me haces sonar", "sonar como", "suene como"}) && !lead().empty() && !artistIn(said(c, 0, c.size())).empty()) return false;   // "hazme sonar como Anuel": es la voz
    if (!both && c.size() > 2 && c.t[0].verb == Do::Make && c.t[1].w == "que") return false;   // "haz que el beat se vaya apagando": el que ya hay
    if (c.question || c.any({"pon la cancion", "ponme la cancion", "pon el tema", "ponme el tema"})) return false;
    if (c.verb({Do::Begin}) && !group("beat").empty() && !c.verb({Do::Make, Do::Want, Do::Add})) return false;   // "el beat entra muy fuerte"
    if ((c.verb({Do::Add}) || (c.verb({Do::Want}) && (c.first(Kind::Loud) || c.first(Kind::Quiet) || c.any({"mas", "menos"})))) && !group("beat").empty() && c.any({"el beat", "la base", "la instrumental", "la musica", "el ritmo"}) && !c.first(Kind::Style)) return false;   // de la que hay
    if (c.any({"versiones", "opciones"}) && c.first(Kind::Number) && c.first(Kind::Number)->num > 1 && c.verb({Do::Make, Do::Add, Do::Want}) && !c.first(Kind::Section)) {   // "dame 3 versiones"
        c.done();
        say("Aquí la hago de una en una. Para oír varias y elegir, te abro «Crear una instrumental».");
        step("beat.create", "", "Abrir «Crear una instrumental»");
        return act(Act::Kind::Other), true;
    }
    // "quiero una pista para rapear": una base, y no una pista vacía. "Componme algo", también
    if (const bool something = c.verb({Do::Make}) && c.has("algo") && c.size() <= 3 && hits(c).empty(); (something || c.any({"pista para rapear", "pista para cantar", "pistas para rapear", "pista para mi letra", "algo para rapear", "algo para cantar", "base para rapear", "base para cantar", "pista para cantarle", "pista para cantarselo", "algo para cantarle", "algo para cantarselo", "base para cantarle", "pista para freestyle"})) && !c.first(Kind::Style) && group("beat").empty()) return c.done(), askStyle("¿De qué estilo? También puedes decirme cómo: «trap oscuro a 140 con campanas».", kStyles);
    // "quiero la base de Gasolina": la de otra canción no se copia
    if (const size_t of = std::min({c.find("la base de"), c.find("el beat de"), c.find("la instrumental de"), c.find("la musica de")}); of + 3 < c.size() && c.verb({Do::Make, Do::Want, Do::Add, Do::Take, Do::Duplicate}) && !c.first(Kind::Style)) {
        const std::string whose = said(c, of + 3, c.size());
        if (const beat::ParsedRequest q = beat::parseRequest(beatWords(whose, false)); q.understood.empty() && !(c.t[of + 3].kind == Kind::Filler)) {
            while (next() && next()->any({"tumben", "tumbe", "copyright", "derechos", "strike", "me bajen", "me quiten", "me lo quiten", "reclamen"})) ++i_, cl_[i_].done();
            c.done();
            std::vector<Option> o = kStyles;
            o.insert(o.begin(), {"Reggaetón clásico", "hazme una base de reggaetón clásico"});
            return askStyle("La música de otras canciones no la copio. Te hago una original con ese aire: es tuya y nadie te tumba el vídeo. ¿De qué estilo?", o);
        }
    }
    if (beat::BeatRequest now; !ctx_.beat.empty() && beat::requestFromText(ctx_.beat, now)) {   // "ponla a 100", "otra parecida": de la que hay
        const beat::RequestKind k = beat::parseRequest(beatWords(said(c, 0, c.size()), false), &now).kind;
        if (k == beat::RequestKind::Change || k == beat::RequestKind::Another) return false;
    }
    const bool named = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.val == "beat" || x.kind == Kind::Style || x.w == "cancion" || x.w == "tema"; });
    const auto styled = [&](const Token& x) { return x.kind == Kind::Common && genreWord(x.w); };   // "bachata", "corrido"
    if (const Token* v = c.first(Kind::Track, "voz"); v && !c.any({"para mi voz", "para la voz", "a mi voz", "a la voz", "con mi voz", "para una voz"})) return false;
    if (c.any({"a mi voz", "a la voz", "para mi voz", "con mi voz"}) && named && !c.first(Kind::Style) && c.verb({Do::Add, Do::Make})) {   // "ponle música a mi voz"
        c.done();
        return ask("¿De qué estilo? La hago al tempo de lo que ya tienes.", kStyles), true;
    }
    const bool alone = tracks_.empty() && c.size() <= 4 && std::all_of(c.t.begin(), c.t.end(), [&](const Token& x) { return x.verb == Do::None; }) && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Style; });   // "reggaetón", con la canción vacía
    const std::string head = producerNormalize(said(c.t[0].at, c.t[0].end));
    const bool one = c.size() > 2 && c.t[0].kind == Kind::Number && (head == "uno" || head == "una") && c.first(Kind::Style);   // "¿de qué estilo?" "uno de reguetón"
    const bool wants = one || alone || c.verb({Do::Make, Do::Want, Do::Add, Do::Try, Do::Begin, Do::Take, Do::Write}) || c.any({"el estilo de", "al estilo de", "con el estilo de"}) || c.t[0].w == "un" || c.t[0].w == "una" || c.t[0].w == "otra" || c.t[0].w == "otro" || (c.t[0].w == "algo" && tracks_.empty() && c.any({"como", "tipo", "estilo", "rollo"}));
    if (c.any({"remix", "acustica", "acustico"})) {
        if (!ctx_.beat.empty() || ctx_.song) return false;
        const bool soft = c.any({"acustica", "acustico"});
        c.done();
        if (!soft) return askStyle("Te hago otra base al tempo de lo que tienes, y silencias la de ahora. ¿De qué estilo?", kStyles);
        return ask("Lo que ya está grabado no lo puedo volver acústico, pero sí hacerte otra base así para la voz:", {{"Guitarra y piano", "hazme una balada con guitarra y piano"}}), true;
    }
    // Lo que se pide es lo primero que se nombra: "ponle un fundido a la canción" no pide una canción.
    const auto [from, to] = aiWords(c);   // lo que va de la IA no es de cómo es la instrumental
    for (size_t i = c.t[0].verb != Do::None ? 1 : 0; i < c.size(); ++i) {
        if (both && i >= from && i < to) continue;   // "que la IA me invente | un trap"
        const Token& x = c.t[i];
        if (x.kind == Kind::Filler || x.kind == Kind::Degree || x.kind == Kind::Nice || x.kind == Kind::Number || (x.verb != Do::None && x.verb != Do::Record)) continue;
        if (x.kind == Kind::Common && !styled(x) && !beat::parseRequest(x.raw).understood.empty()) continue;   // "una triste", "un buen..."
        const bool music = styled(x) || beatWords(x.w, false) != x.w || !artistIn(said(c, i, c.size())).empty() || x.w == "estilo" || x.val == "beat" || x.val == "bateria" || x.kind == Kind::All || x.kind == Kind::Style || (x.kind == Kind::None && beat::parseRequest(x.raw).notUnderstood.empty()) || x.w == "loop" || x.w == "bucle" || x.w == "pista" || x.w == "canciones" || x.kind == Kind::Tone;
        if (!music) return false;
        break;
    }
    if ((!wants && !both) || (c.first(Kind::Section) && !c.verb({Do::Make, Do::Want}))) return false;
    const auto upTo = [&](size_t start) { return from >= c.size() ? said(c, start, c.size()) : said(c, std::min(start, from), from) + " " + said(c, std::max(start, to), c.size()); };
    std::string text = one ? "una base " + beatWords(upTo(1)) : beatWords(upTo(0));
    const bool song = c.any({"cancion", "tema", "temazo"});
    if (song && (c.any({"con letra", "la letra", "una letra", "cantada", "cantado", "con voz", "sobre", "que hable", "que trate"}) || c.verb({Do::Sing, Do::Write}))) {
        ask("La letra la pones tú: SURGE no las escribe. Pégamela aquí («hazme una canción con esta letra: …») o ábrela en su ventana, y le hago la música, la melodía y la voz.", {{"Abrir «Canción desde la letra»", "abre canción desde la letra"}, {"Solo la música", "hazme una instrumental"}});
        return true;
    }
    // El verbo ya se sabe lo que pide: "invéntate", "ármame"... Sin él se lee lo mismo.
    if (c.any({"pista", "canal"}) && !c.first(Kind::Style)) return false;
    const size_t after = c.t[0].verb != Do::None ? 1 : 0;
    const bool some = std::count_if(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind != Kind::Filler || x.w == "un" || x.w == "una"; }) <= 4 && c.any({"un beat", "una base", "una instrumental", "un ritmo", "otro beat", "otra base"});   // "pon un beat"
    const bool tune = c.size() <= 4 && c.verb({Do::Make}) && c.any({"la musica", "una musica", "musica"}) && c.t.back().w == "musica";   // "hazme la música"
    if (tune) return c.done(), askStyle("¿De qué estilo la quieres? También puedes decirme cómo: «trap oscuro a 140 con campanas».", kStyles);
    if (!beat::isForBeat(text) && !some) {
        std::string rest = beatWords(upTo(after), false);
        if (const size_t algo = c.find("algo"); algo < c.size() && !beat::isForBeat(rest)) {   // "hazme algo así como de playa": una base
            size_t from = algo + 1;
            while (from < c.size() && (c.t[from].w == "asi" || c.t[from].w == "como" || c.t[from].w == "tipo")) ++from;
            rest = "una base " + beatWords(said(c, from, c.size()), false);
            if (from >= c.size() || beat::parseRequest(rest).understood.empty()) return false;
        }
        if (!after || c.size() < 2 || !beat::isForBeat(rest)) return false;
        text = rest;
    }
    beat::ParsedRequest q = beat::parseRequest(text);
    if (const bool same = q.understood.size() == 1 && q.understood[0].rfind("Otra", 0) == 0; same || q.kind == beat::RequestKind::Nothing || (q.understood.empty() && q.notUnderstood.empty())) {   // "hazme un beat", "quiero otra base"
        c.done();
        std::vector<Option> o = kStyles;
        if (song) o.push_back({"Con mi letra", "abre canción desde la letra"});
        return askStyle("¿De qué estilo la quieres? También puedes decirme cómo: «trap oscuro a 140 con campanas».", o);
    }
    // "..., a 140 | y en fa menor | y que tenga guitarra": sigue hablando de ella.
    size_t last = i_;
    while (const Clause* n = last + 1 < cl_.size() ? &cl_[last + 1] : nullptr) {
        if (aiWords(*n).first < n->size()) break;   // "..., que suene de verdad" no es de cómo es: lo hace la IA después
        if (n->verb({Do::Up, Do::Down, Do::Remove, Do::Mute, Do::Master, Do::Mix, Do::Produce, Do::Export, Do::Save, Do::Play, Do::Fix, Do::Record}) || n->first(Kind::Fx) || (n->first(Kind::Track) && ownVerb(*n) && !n->verb({Do::Add}))) break;
        std::string more = beatWords(said(*n, 0, n->size()));
        if (n->first(Kind::Track, "bajo") && (n->verb({Do::Boom, Do::Hit}) || n->first(Kind::Loud) || n->first(Kind::Tone))) more = n->t[0].w == "808" || n->any({"808"}) ? "con 808 y mas bajo" : "con mas bajo";   // "y el 808 que retumbe"
        if (!beat::parseRequest(more).notUnderstood.empty()) more = "con " + more;   // "y su bongó", "y el bajo que se resbale"
        if (!beat::parseRequest(more).notUnderstood.empty()) break;
        text += (n->join == "y" ? " y " : ", ") + more;
        ++last;
    }
    if (last > i_) q = beat::parseRequest(text);
    if (producerNormalize(text).find("808") != std::string::npos && !q.understood.empty() && q.understood[0].rfind("Género", 0) != 0 && ctx_.beat.empty()) {
        text += ", estilo trap", q = beat::parseRequest(text);
        note("Con un 808, lo normal es trap. Si la quieres de otro estilo, dímelo.");
    }
    i_ = last;
    c.see(0, c.size());   // lo que no se ha entendido lo dice 'q'
    for (const std::string& w : q.notUnderstood)
        if (std::none_of(c.t.begin(), c.t.end(), [&](const Token& x) { return (said(x.at, x.end) == w || x.w == producerNormalize(w)) && (x.verb != Do::None || x.kind == Kind::Filler || x.kind == Kind::All || x.val == "beat" || x.val == "bateria" || (x.w == "mitad" && !q.warnings.empty()) || x.w == "marcado"); })) doubt(w);
    std::string list;
    for (const std::string& u : q.understood) list += (list.empty() ? "" : " · ") + u;
    step("beat.create", text, "Crear una instrumental. " + list);
    for (const std::string& w : q.warnings) note(w);
    if (q.count > 1) note("Aquí la hago de una en una. Para oír varias y elegir, abre «Crear una instrumental».");
    if (song) say("Hago la música entera. Si tienes la letra, pégamela y hago la canción cantada.");
    if (from < c.size()) {
        const std::string words = producerNormalize(said(c, from, to));
        const bool its = words.find("invent") != std::string::npos || words.find("hech") != std::string::npos || words.find("haga") != std::string::npos || words.find("cre") != std::string::npos;
        step("music_ai.play", its ? "inventada" : "", its ? "Y que la invente la IA de música" : "Y que la toque la IA de música");
    }
    act(Act::Kind::Music, {}, 0, "beat.create");
    acts_.back().said = text;
    return true;
}

// "no me gusta la melodía", "la batería es muy fea": lo que ha hecho SURGE se puede rehacer. Si tiene su propia pista, se pregunta en otro sitio.
bool Reader::dislikes(Clause& c) {
    if ((ctx_.beat.empty() && !ctx_.song) || c.question || c.size() > 9 || c.first(Kind::Section) || c.first(Kind::Loud) || c.first(Kind::Quiet)) return false;
    static const std::map<std::string, std::pair<const char*, const char*>> parts = {{"melody", {"melodia", "la melodía"}}, {"chords", {"acordes", "los acordes"}}, {"bateria", {"bateria", "la batería"}}, {"bajo", {"bajo", "la línea de bajo"}}};
    const auto of = std::find_if(c.t.begin(), c.t.end(), [](const Token& x) { return (x.kind == Kind::Compose || x.kind == Kind::Track) && parts.count(x.val) > 0; });
    if (of == c.t.end() || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.order && x.verb != Do::Sound && x.verb != Do::Hear && x.verb != Do::Like && x.verb != Do::Other; })) return false;
    const bool tune = of->val == "melody", ugly = c.first(Kind::Poor) || c.first(Kind::Tone, "vida-!") || c.any({"fea", "feo", "mala", "malo", "horrible", "rara", "raro", "raros", "plana", "plano", "simple", "infantil", "fatal", "mal"});
    if (!(c.verb({Do::Like}) && c.has("no")) && !(ugly && (c.any({"es", "esta", "estan", "son", "quedo", "parece"}) || c.verb({Do::Sound, Do::Hear})))) return false;
    if (!tune && !group(of->val).empty()) return false;
    if (tune && !ctx_.song && std::any_of(tracks_.begin(), tracks_.end(), [](const ProducerTrack& t) { return producerNormalize(t.name).rfind("melod", 0) == 0; })) return false;
    if (next() && ownVerb(*next()) && next()->any({"otra", "otro", "otros", "cambiala", "cambialo", "cambiamela", "cambiamelo"})) return c.done(), true;   // "..., hazme otra"
    if (!needProject()) return true;
    const std::string what = of->val == "melody" ? "otra melodia" : of->val == "chords" ? "otros acordes" : of->val == "bateria" ? "otra bateria" : "otro bajo";
    c.done();
    if (ctx_.song && tune) {
        std::string where;
        for (const ProducerSection& x : ctx_.sections)
            if (where.empty() || (producerNormalize(where).rfind("estrib", 0) != 0 && isSection(x.name, "estribillo"))) where = x.name;
        std::vector<Option> o = {{"La de los instrumentos", "otra melodía"}};
        if (!where.empty()) o.insert(o.begin(), {"La que se canta en " + where, "otra melodía para " + where});
        return ask("¿Qué melodía cambio?", o), true;
    }
    const std::string command = ctx_.song ? "song.change" : "beat.create";
    step(command, what, "Hacer otra vez " + std::string(parts.at(of->val).second) + ": lo demás se queda");
    return act(Act::Kind::Music, {}, 0, command), acts_.back().said = what, true;
}

bool Reader::songOnly(const Clause& c) const {
    const std::vector<Hit> found = hits(c);
    return std::all_of(found.begin(), found.end(), [](const Hit& h) { return h.all; });
}

// "ese beat está muy triste", "suena demasiado oscuro": se queja, así que lo contrario. Si después dice qué quiere, eso es lo que vale.
bool Reader::tooMuch(Clause& c) {
    static const std::map<std::string, const char*> turn = {{"triste", "mas alegre"}, {"alegre", "mas triste"}, {"oscuro", "mas alegre"}, {"feliz", "mas triste"}, {"suave", "mas agresivo"}, {"relajado", "mas energia"}, {"tranquilo", "mas energia"}, {"agresivo", "mas suave"}, {"cargado", "mas sencillo"}, {"recargado", "mas sencillo"}, {"movido", "mas tranquilo"}, {"romantico", "mas agresivo"}, {"simple", "mas movimiento"}, {"sencillo", "mas movimiento"}};
    if ((ctx_.beat.empty() && !ctx_.song) || c.question || c.size() > 9 || !c.any({"muy", "demasiado", "demasiada", "tan"}) || !(c.any({"esta", "es", "quedo", "salio", "va"}) || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Sound && !x.wish; })) || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.order && x.verb != Do::Sound; }) || c.has("no")) return false;
    const std::vector<Hit> found = hits(c);
    if (!std::all_of(found.begin(), found.end(), [](const Hit& h) { return h.all || h.noun == "beat"; })) return false;
    for (const Token& x : c.t) {
        const std::string w = x.w.size() > 3 && x.w.back() == 'a' ? x.w.substr(0, x.w.size() - 1) + "o" : x.w;
        const auto it = turn.count(x.w) ? turn.find(x.w) : turn.find(w);
        if (it == turn.end()) continue;
        c.done();
        if (next() && ownVerb(*next()) && std::all_of(next()->t.begin(), next()->t.end(), [](const Token& y) { return !y.noun() || y.val == "beat"; })) return true;
        const std::string command = ctx_.song ? "song.change" : "beat.create";
        step(command, it->second, std::string("Hacer la ") + (ctx_.song ? "canción" : "instrumental") + " " + (std::string(it->second) == "mas energia" ? "con más energía" : std::string("más") + std::string(it->second).substr(3)));
        return act(Act::Kind::Music, {}, 0, command), acts_.back().said = it->second, true;
    }
    return false;
}

// "más triste", "sin piano", "otra parecida", "más lenta": cambia la instrumental o la canción que ya hay.
// Habla de la melodía de guía: es una pista, no la instrumental.
bool Reader::guided(const Clause& c) const {
    return !ctx_.guide.empty() && std::any_of(c.t.begin(), c.t.end(), [&](const Token& x) { return x.kind == Kind::Name && x.val == ctx_.guide; });
}

bool Reader::mood(Clause& c) {
    if (guided(c)) return false;
    if (!about_.empty() || c.verb({Do::Clear, Do::Hear, Do::Annoy, Do::Mask}) || c.first(Kind::Chain) || ((c.first(Kind::Nice) || c.first(Kind::Poor)) && !c.any({"mas", "menos"}))) return false;
    const std::vector<Hit> found = hits(c);
    static const Set spice = {"sabor", "sazon", "flow", "chispa", "sabrosura", "sandunga"};
    const bool asked = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return spice.count(x.w) > 0; }) && (c.verb({Do::Add, Do::Lack, Do::Want, Do::Make}) || c.any({"mas"})) && !c.has("no");   // "ponle sabor", "dale más flow al beat"
    const bool drab = !asked && !c.question && !(found.empty() && !c.any({"se hace", "es", "resulta", "queda"})) && ctx_.beat.empty() && !ctx_.song && std::all_of(found.begin(), found.end(), [](const Hit& h) { return h.all; }) && (c.first(Kind::Tone, "vida-!") || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Life && x.w.rfind("aburr", 0) == 0; }));   // "la canción está aburrida"
    if (((asked && !c.has("chispa")) || drab) && ctx_.beat.empty() && !ctx_.song && !lead().empty() && std::all_of(found.begin(), found.end(), [](const Hit& h) { return h.all || h.noun == "beat"; })) {
        const std::string n = track(lead())->name;
        c.any({"sabor", "sazon", "flow", "chispa", "sabrosura", "sandunga"}), c.done();
        while (next() && next()->size() <= 4 && hits(*next()).empty() && next()->verb({Do::Add, Do::Make, Do::Fix, Do::Lack}) && !next()->first(Kind::Fx)) ++i_, cl_[i_].done();   // "está aburrida, ponle algo"
        return ask("¿Qué le pongo para que tenga más vida?", {{"Coros con mi voz", "hazme coros con mi voz"}, {"Dobles de " + inQuotes(n), "ponle dobles a " + n}, {"Más pegada", "más pegada"}, {"Otra base", "hazme una instrumental"}}), true;
    }
    const bool dull = asked || c.first(Kind::Tone, "vida-!") || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Life && x.w.rfind("aburr", 0) == 0; });
    // "cambia el beat entero": otro
    if (!ctx_.beat.empty() && !ctx_.song && c.verb({Do::Change}) && !found.empty() && found[0].noun == "beat" && c.any({"entero", "entera", "todo", "completo", "del todo"}) && !c.has("por")) {
        c.done();
        step("beat.create", "otro beat", "Hacer otra instrumental del mismo estilo");
        return act(Act::Kind::Music, {}, 0, "beat.create"), acts_.back().said = "otro beat", true;
    }
    // "el beat está muy soso": más movimiento, no más volumen
    if (dull && !ctx_.beat.empty() && std::all_of(found.begin(), found.end(), [](const Hit& h) { return h.all || h.noun == "beat"; })) {
        const char* const text = "mas movimiento y con energia";
        while (next() && next()->size() <= 5 && hits(*next()).empty() && next()->any({"mas color", "mas vida", "mas flow", "mas sabor", "mas ritmo", "mas alegria", "mas movida", "mas movido", "mas energia"})) ++i_, cl_[i_].done();
        c.any({"sabor", "sazon", "flow", "chispa", "sabrosura", "sandunga"}), c.done();
        const std::string command = ctx_.song ? "song.change" : "beat.create";
        step(command, text, std::string("Darle más movimiento y energía a la ") + (ctx_.song ? "canción" : "instrumental"));
        return act(Act::Kind::Music, {}, 0, command), acts_.back().said = text, true;
    }
    // "más duro el beat": más agresivo, no más agudos
    if (!ctx_.beat.empty() && !ctx_.song && c.any({"mas duro", "mas dura"}) && !c.any({"suene", "suena"}) && std::all_of(found.begin(), found.end(), [](const Hit& h) { return h.all || h.noun == "beat"; })) {
        c.done();
        step("beat.create", "mas agresivo", "Hacer la instrumental más agresiva");
        return act(Act::Kind::Music, {}, 0, "beat.create"), acts_.back().said = "mas agresivo", true;
    }
    // "más ritmo" es de cómo va la música, no del volumen de la batería
    const auto pace = [&](const Hit& h) { return h.from > 0 && c.t[h.from].w == "ritmo" && (c.t[h.from - 1].w == "mas" || c.t[h.from - 1].w == "menos" || c.t[h.from - 1].w == "de"); };
    return std::all_of(found.begin(), found.end(), [&](const Hit& h) { return h.all || pace(h); }) && changeMusic(c, true);
}

bool Reader::changeMusic(const Clause& c, bool strict) {
    if (ctx_.beat.empty() && !ctx_.song) return false;
    if (guided(c)) return false;
    if (c.verb({Do::Master, Do::Mix, Do::Produce, Do::Export, Do::Mute, Do::Save, Do::Play, Do::Stop, Do::Record}) || c.question) return false;
    // "deja solo la batería", "que suene solo la melodía": es oírlas así, no escribir otra
    if (c.any({"solo", "sola", "solos", "solas", "solamente"}) && (c.verb({Do::Leave}) || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Sound && x.wish; }))) {
        const std::vector<Hit> found = hits(c);
        if (!found.empty() && std::all_of(found.begin(), found.end(), [](const Hit& h) { return !h.all && !h.missing(); })) return false;
    }
    // "quítale ese violín, que parece una película de miedo": el motivo no es parte de lo que se pide
    size_t end = c.size();
    if (c.verb({Do::Remove}))
        for (size_t i = 2; i + 1 < c.size() && end == c.size(); ++i) {
            const Token& x = c.t[i + 1];
            if (c.t[i].w == "que" && !x.wish && (x.verb == Do::Sound || x.verb == Do::Annoy || x.w == "parece" || x.w == "parecen" || x.w == "esta" || x.w == "da" || x.w == "me")) end = i;
        }
    std::string text = said(c, 0, end);
    if (!ctx_.song || song::flowAsked(text) < 0) text = beatWords(text, false);   // «ponle su flow» no es «ponle flow»
    const std::string command = ctx_.song ? "song.change" : "beat.create", change = std::string("Cambiar la ") + (ctx_.song ? "canción" : "instrumental") + ": ";
    // "cámbiame solo la batería, la quiero más agresiva": se lee entero, que lo segundo habla de lo primero
    const bool more = !r_.plan.steps.empty() && r_.plan.steps.back().command == command && r_.plan.steps.back().text.rfind(change, 0) == 0;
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
    const bool wish = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Sound && x.wish; }) && c.first(Kind::Style);   // "que suene más a trap"
    const bool music = q.kind != beat::RequestKind::Nothing && !(q.kind == beat::RequestKind::New && !wish && !c.verb({Do::Make, Do::Change, Do::Convert, Do::Want, Do::Add}));
    if (!music && list.empty()) return false;
    if (!q.notUnderstood.empty() && !rest.empty()) {
        if (strict || (q.understood.empty() && list.empty())) return false;
        for (const std::string& w : q.notUnderstood)   // "cámbiame la melodía, que está muy fea": lo de fea ya se sabe
            if (std::none_of(c.t.begin(), c.t.end(), [&](const Token& x) { return said(x.at, x.end) == w && (x.kind == Kind::Poor || x.kind == Kind::Nice || x.kind == Kind::Filler || x.kind == Kind::Degree || x.kind == Kind::Compose || x.verb == Do::Like || x.verb == Do::Change || x.verb == Do::Add || x.verb == Do::Make || x.verb == Do::Leave || x.verb == Do::Want || (x.verb == Do::Sing && !list.empty())); })) doubt(w);
    }
    c.see(0, c.size());
    if (music)
        for (const std::string& u : q.understood) list += (list.empty() ? "" : " · ") + u;
    if (!r_.plan.steps.empty() && r_.plan.steps.back().command == command) {   // "más triste y sin piano": un solo cambio
        ProducerStep& s = r_.plan.steps.back();
        s.arg += ", " + text;
        std::string whole = s.arg, all;
        if (more) {
            const auto add = [&](const Strs& what) { for (const std::string& u : what) all += (all.empty() ? "" : " · ") + u; };
            Strs voice;
            song::SongRequest r;
            if (ctx_.song) whole = song::readVoiceWords(s.arg, r, voice), add(voice);
            add(beat::parseRequest(whole, &now).understood);
        }
        s.text = all.empty() ? s.text + " · " + list : change + all;
        return true;
    }
    step(command, text, change + list);
    // "que la cante una mujer": eso cambia la altura; quién la canta es una voz entrenada
    if (ctx_.song && ctx_.guide.empty() && !ctx_.web && list.find("Voz: de ") != std::string::npos) say("Cambia la altura a la que se canta. Si la quieres con otra voz entrenada, elígela en la canción.");
    act(Act::Kind::Music, {}, 0, command);
    acts_.back().said = text;
    return true;
}

// ------------------------------------------------------------------------------------------------------ La canción con letra

// Cómo reparte las palabras por el compás quien la canta. Va delante de casi todo: «su ritmo» no es el del bombo, ni «que lo copie» es duplicar una pista.
bool Reader::ownRhythm(Clause& c) {
    const int own = song::flowAsked(said(c, 0, c.size()));
    const bool named = c.any({"ritmo", "flow", "cadencia", "fraseo", "forma de rapear", "manera de rapear"}), trains = c.verb({Do::Train}) || c.any({"voz entrenada", "la persona"});
    if (std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Track && x.val != "voz" && x.val != "voces" && x.w != "ritmo"; })) return false;   // "que el bajo siga su ritmo"
    const std::vector<Option> go = {{"Entrenar una voz", "entrena mi voz"}, {"Abrir «Canción desde la letra»", "abre canción desde la letra"}};
    if (c.question) {   // "¿al entrenar mi voz copia también el ritmo?", "¿puede cantar con mi mismo flow?"
        if (!named || (own < 0 && !trains)) return false;
        c.done();
        say("Sí. Al entrenar una voz se aprende también con qué ritmo canta la persona: dónde entra, dónde se apoya, dónde respira y si va en tresillos. Las canciones que le hagas dicen tu letra así. Se quita y se pone en «Cómo canta», en la fila «Ritmo».");
        r_.ask = Question{"", ctx_.song ? std::vector<Option>{{"Ponerle su ritmo", "con su ritmo"}} : go};
        return true;
    }
    if (own < 0) return false;
    if (ctx_.song) return changeMusic(c);
    c.done();
    if (!r_.plan.steps.empty() && r_.plan.steps.back().command.rfind("voice.", 0) == 0) return say("Al entrenarla se aprende también con qué ritmo canta."), true;   // "entrena mi voz, y que copie mi ritmo"
    return ask("Eso va con las canciones desde la letra: eliges una voz entrenada, y dice tus palabras con su ritmo.", go), true;
}

std::string Reader::songPart(const Clause& c) const {
    if (const size_t says = std::min({c.find("que dice"), c.find("donde dice"), c.find("donde digo"), c.find("donde pone"), c.find("donde canto"), c.find("donde canta")}); says < c.size()) {
        const std::string text = trim(said(c, says + 2, c.size()));
        if (!text.empty()) return c.see(says, c.size()), inQuotes(text);
    }
    std::string kind, out;
    int nth = 0, line = 0;
    const auto near = [&](size_t i) {
        if (i > 0 && nthOf(c.t[i - 1].w)) return c.see(i - 1, i), nthOf(c.t[i - 1].w);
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
        if (out.empty() && all.size() == 1) out = all[0];   // "el estribillo 2": suena dos veces, y es el mismo
        if (out.empty()) return {};
    } else out = all[0];
    return out + (line ? ", línea " + std::to_string(line) : "");
}

bool Reader::song(Clause& c) {
    const bool sing = c.verb({Do::Sing}), take = c.any({"toma", "tomas"}), melody = c.first(Kind::Compose, "melody") != nullptr, letter = c.any({"letra", "letras"});
    const bool other = c.any({"otra", "otro", "de nuevo", "otra vez", "repite", "distinta", "diferente", "nueva", "nuevo"}) || c.verb({Do::Repeat, Do::Change, Do::Back}) || (melody && c.verb({Do::Make, Do::Add, Do::Want}));
    const bool wantsVoice = sing && !c.any({"fatal", "mal", "mi voz", "encima"}) && (c.any({"canta", "cantala", "cantalo", "cante", "cantar", "canten"}) || !c.t[0].clitic.empty());
    if (ctx_.song) {
        song::SongRequest r;
        Strs voice;
        song::readVoiceWords(said(c, 0, c.size()), r, voice);
        // "que la cante uno con voz rasposa": la voz se elige en la canción
        if (sing && voice.empty() && c.any({"cante", "canten"}) && !c.any({"mi voz"}) && (c.any({"alguien", "otra persona", "otro", "un viejo", "una vieja", "un nino", "una nina"}) || std::any_of(c.t.begin(), c.t.end(), [&](const Token& x) { return x.kind == Kind::Number && (said(x.at, x.end) == "uno" || said(x.at, x.end) == "una"); }))) {
            c.done();
            say("Qué voz la canta se elige en la propia canción. Ronca, de viejo o de niño, solo si tienes una voz entrenada así.");
            step("song.open", "", "Abrir la canción para elegir la voz");
            return act(Act::Kind::Other), true;
        }
        const bool how = c.t[0].w == "con" || c.t[0].w == "sin";   // "con mucho autotune"
        if (!voice.empty() && !(c.verb({Do::Repeat}) && c.first(Kind::Number)) && (how || !c.first(Kind::Fx)) && !c.verb({Do::Up, Do::Down, Do::Remove, Do::Export})) return changeMusic(c);   // "que la cante una mujer", "sin coros"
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
                // La voz es la misma en todos los estribillos; cuál suena dos veces, no.
                const Token* const nth = c.first(Kind::Number);
                const std::string kind = producerNormalize(part.substr(0, part.find(' '))), which = c.any({"ultimo", "ultima"}) ? "el último " + kind : nth ? "el " + kind + " " + number(nth->num) : part;
                const bool bad = c.has("no") || (next() && next()->has("no") && next()->verb({Do::Like}));
                if (!bad) return ask("¿Que la cante otra vez, o que suene dos veces seguidas?", {{"Que la cante otra vez", "otra toma de " + part}, {"Dos veces seguidas", "duplica " + which}}), true;
                if (next()) ++i_;
                step("song.again", part, "Cantar otra vez " + (part.rfind("«", 0) == 0 ? part : inQuotes(part)));
                act(Act::Kind::Music, {}, 0, "song.again", part);
                return true;
            }
        if (sing && !c.question && !c.has("no") && !c.first(Kind::Section) && c.any({"mas despacio", "mas lento", "mas lenta", "mas rapido", "mas rapida", "mas deprisa"})) {   // "que la cante más despacio": la canción
            const bool slow = c.any({"mas despacio", "mas lento", "mas lenta"});
            c.done(), c.see(0, c.size());
            step("song.change", slow ? "más lenta" : "más rápida", slow ? "Cambiar la canción: Más lenta" : "Cambiar la canción: Más rápida");
            return act(Act::Kind::Music, {}, 0, "song.change"), true;
        }
        const bool mine = sing && c.any({"mi voz", "con mi voz"}) && c.any({"cante", "canta", "cantala", "canten"});   // "que la cante mi voz"
        // "la canto yo", "déjame cantarla a mí", "que la voz sea la mía": la graba la persona, no la canta el programa
        const bool self = (sing && (c.any({"yo", "yo mismo", "yo misma"}) || (c.has("a mi") && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Sing && x.order; }))) && !c.any({"como yo", "que yo"})) ||
                          c.any({"la canto yo", "lo canto yo", "canto yo", "yo la canto", "yo lo canto", "la voz sea la mia", "la voz sea mia", "sea mi voz", "sea la mia", "pongo la mia", "pongo yo la mia", "meto la mia", "pongo mi voz", "meto mi voz", "pongo yo la voz"}) || (sing && c.verb({Do::Want}) && c.size() <= 2);
        if (self && !c.question && !c.has("no") && !c.any({"entrenada", "fatal", "mal"}) && c.size() <= 10) {
            const std::string part = songPart(c);
            std::vector<Option> o = {{part.empty() ? "Grabarla ahora" : "Grabar ahora " + part, part.empty() ? "quiero grabar mi voz" : (isSection(part, "intro") ? "graba la " : "graba el ") + part}, {"Ya la tengo: traerla", "importa mi voz"}};
            if (!ctx_.web && ctx_.noVoice.empty() && !sing) o.push_back({"Que la cante mi voz entrenada", "canta con mi voz"});
            return c.done(), ask("¿La grabas ahora, o ya la tienes grabada?", o), true;
        }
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
        if (sing && c.any({"mas agudo", "mas alto", "mas arriba", "mas grave", "mas bajo", "mas abajo"}) && !c.first(Kind::Section)) {   // "que cante más agudo"
            const bool up = c.any({"mas agudo", "mas alto", "mas arriba"});
            c.done();
            return ask("La voz sigue el tono de la canción. ¿La muevo entera?", {{up ? "Subirla 2 semitonos" : "Bajarla 2 semitonos", up ? "sube la canción 2 semitonos" : "baja la canción 2 semitonos"}, {up ? "Que la cante una mujer" : "Que la cante un hombre", up ? "que la cante una mujer" : "que la cante un hombre"}}), true;
        }
        if (sing && c.has("no") && c.verb({Do::Like}) && !c.first(Kind::Section)) return c.done(), ask("¿Qué cambio?", {{"Que la cante otra vez", "cántala otra vez"}, {"Que la cante otra voz", "otra voz"}, {"Otra melodía", "otra melodía"}}), true;   // "no me gusta cómo canta"
        // "el segundo verso quedó muy feo, que lo cante de nuevo": ya dice qué
        if (sing && other && !melody && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Sing && (x.wish || x.order); }) && (c.first(Kind::Section) || c.any({"linea", "frase"})))
            if (const std::string part = songPart(c); !part.empty()) return c.done(), step("song.again", part, "Cantar otra vez " + (part.rfind("«", 0) == 0 ? part : inQuotes(part))), act(Act::Kind::Music, {}, 0, "song.again", part), true;
        // "la tercera frase no pega ni con cola", "el estribillo es un poco soso, hazlo más pegadizo"
        if ((c.has("no") && (c.verb({Do::Like}) || c.any({"no pega", "no rima", "no cabe", "no cuadra", "no engancha", "no me entra"}))) || ((c.first(Kind::Tone, "vida-!") || c.any({"mierda", "repetitivo", "repetitiva", "pegadizo", "pegadiza", "flojo", "floja", "fea", "feo"})) && (c.first(Kind::Section) || c.any({"linea", "frase"})) && !c.first(Kind::Track)))
            if (const std::string part = songPart(c); !part.empty()) {
                while (next() && next()->size() <= 4 && hits(*next()).empty() && (next()->first(Kind::Nice) || next()->verb({Do::Fix, Do::Change}))) ++i_, cl_[i_].done();   // "..., hazlo más pegadizo"
                return c.done(), ask("¿Qué cambio en " + inQuotes(part) + "?", {{"Otra melodía", "otra melodía para " + part}, {"Que la cante otra vez", "otra toma de " + part}, {"La letra", "cambia la letra de " + part}}), true;
            }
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
            step(melody ? "song.melody" : "song.again", where, (melody ? "Otra melodía para " : "Cantar otra vez ") + (where.rfind("«", 0) == 0 ? where : inQuotes(where)));
            act(Act::Kind::Music, {}, 0, melody ? "song.melody" : "song.again", where);
            return true;
        }
        if (mine) c.any({"entrenada", "la que entrene", "propia"});
        if (wantsVoice || mine || (c.any({"voz", "la voz"}) && c.verb({Do::Add}) && c.size() <= 3 && lead().empty())) {
            step("song.sing", "", "Cantar los versos que faltan con tu voz entrenada");
            act(Act::Kind::Music, {}, 0, "song.sing");
            return true;
        }
        if (const std::string part = letter && c.verb({Do::Change, Do::Write, Do::Fix}) ? songPart(c) : ""; !part.empty()) return c.done(), ask("Dime la letra nueva: «cambia " + part + " por: …». O escríbela en su ventana.", {{"Abrir la canción", "cambia la letra"}}), true;
        if (c.verb({Do::Change}) && !melody && !letter && (c.first(Kind::Section) || c.any({"linea", "frase"}))) {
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
    if (c.question) return false;   // "¿quién canta esta canción?"
    if (letter && ((c.size() <= 5 && c.any({"tengo", "tengo una letra", "ya tengo la letra"})) || (c.size() <= 16 && c.any({"tengo la letra", "tengo una letra", "tengo letra", "tengo mi letra", "mi letra", "esta letra"}) && (c.any({"cancion", "tema", "musica", "rola", "temazo"}) || c.verb({Do::Sing, Do::Convert})))) && !c.verb({Do::Write})) {   // "ya tengo la letra escrita, quiero que me la vuelvas canción"
        ask("Pégamela aquí («hazme una canción con esta letra: …») o ábrela en su ventana, y le hago la música, la melodía y la voz.", {{"Abrir «Canción desde la letra»", "abre canción desde la letra"}});
        return c.done(), true;
    }
    if (letter && (c.verb({Do::Write, Do::Make, Do::Want, Do::Add}) || c.any({"inventa", "inventame"})) && !c.any({"las letras", "la letra", "letras"})) {
        ask("La letra la pones tú: SURGE no las escribe. Con la tuya hago la música, la melodía y la voz.", {{"Abrir «Canción desde la letra»", "abre canción desde la letra"}});
        return true;
    }
    if (wantsVoice && (!c.t[0].clitic.empty() || (c.size() <= 2 && c.t[0].verb == Do::Sing && !c.t[0].infinitive) || c.first(Kind::All) || c.any({"que cante", "que la cante", "esto", "esta letra"}))) {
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
    if (kind.empty() && c.has("el final")) kind = "final", at = c.size();
    if (kind.empty()) return {};
    const auto w = [&](size_t i) { return i < c.size() ? c.t[i].w : std::string(); };
    // Las que se llaman así: todas, la que dice su número o su orden, la primera o la última
    const auto named = [&](size_t k, const std::string& what) {
        Strs all;
        for (const ProducerSection& s : ctx_.sections)
            if (isSection(s.name, what)) all.push_back(s.name);
        if (all.empty() || k >= c.size()) return all;
        const bool many = w(k).size() > 5 && w(k).back() == 's';   // "baja las estrofas 1": cuánto, no cuál
        int nth = 0;
        if (k > 0 && nthOf(w(k - 1))) nth = nthOf(w(k - 1)), c.see(k - 1, k);
        else if (!many && k + 1 < c.size() && c.t[k + 1].kind == Kind::Number && !measureWord(w(k + 2))) nth = int(c.t[k + 1].num), c.see(k + 1, k + 2);
        else if (w(k + 1) == "del" && all.size() > 1) {   // "el estribillo del final", "el verso del principio"
            if (w(k + 2) == "final" || w(k + 2) == "fin" || w(k + 2) == "cierre") nth = -1, c.see(k + 1, k + 3);
            else if (w(k + 2) == "principio" || w(k + 2) == "inicio" || w(k + 2) == "comienzo") nth = 1, c.see(k + 1, k + 3);
        }
        if (nth < 0) return Strs{all.back()};
        if (nth > 0) return Strs{all[std::min(size_t(nth), all.size()) - 1]};
        return all;
    };
    if (called) *called = kPartName.count(kind) ? kPartName.at(kind) : kind;
    Strs all = named(at, kind);
    if (all.empty()) {
        const std::string title = kPartTitle.count(kind) ? kPartTitle.at(kind) : kind, who = kPartName.count(kind) ? kPartName.at(kind) : kind;
        std::string has;
        for (const ProducerSection& s : ctx_.sections) has += (has.empty() ? "" : ", ") + s.name;
        ask(has.empty() ? "Todavía no sé dónde empieza cada parte. Pon el cursor donde empieza " + who + " y márcalo, o hazlo con doble clic encima de la regla." : "No hay ninguna parte que se llame así. Tienes: " + has + ".", {{"Marcar " + title + " en el cursor", "marca aquí " + title}});
        return {};
    }
    for (size_t k = at + 1; k < c.size();) {   // "en la intro y en el puente": las dos
        if (c.t[k].kind == Kind::Number) {
            ++k;
            continue;
        }
        if (w(k) != "y" && w(k) != "e") break;
        size_t j = k + 1;
        while (j < c.size() && c.t[j].kind != Kind::Section && c.t[j].kind == Kind::Filler && c.t[j].verb == Do::None) ++j;
        if (j < c.size() && nthOf(w(j))) ++j;
        if (j >= c.size() || c.t[j].kind != Kind::Section || c.t[j].val == "partes") break;
        for (const std::string& n : named(j, c.t[j].val))
            if (std::find(all.begin(), all.end(), n) == all.end()) all.push_back(n);
        c.see(k, j + 1);
        k = j + 1;
    }
    std::string out;
    for (const std::string& n : all) out += (out.empty() ? "" : "|") + n;
    return out;
}

// Solo la parte, sin nada más que pedir: "el último", "en el estribillo", "el segundo verso". 'was': de cuál se hablaba, para "el último".
std::string Reader::otherPart(const Clause& c, const std::string& was) const {
    if (c.size() > 5 || c.question || ownVerb(c) || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun() || x.kind == Kind::Fx || x.kind == Kind::Tone || x.kind == Kind::Loud || x.kind == Kind::Quiet; })) return {};
    const std::string first = was.substr(0, was.find('|')), old = producerNormalize(first);
    std::string kind = old.substr(0, old.find(' '));
    int nth = 0;
    for (size_t i = 0; i < c.size(); ++i) {
        const Token& x = c.t[i];
        if (x.kind == Kind::Section && x.val != "partes") kind = x.val;
        else if (x.w == "coro") kind = "estribillo";
        else if (x.w == "final") kind = "final";
        else if (nthOf(x.w)) nth = nthOf(x.w);
        else if (x.kind == Kind::Number && x.num >= 1 && x.num < 20) nth = int(x.num);
        else if (x.kind != Kind::Filler && x.w != "mejor" && x.w != "digo" && x.w != "en" && x.w != "del" && x.w != "al" && x.w != "el" && x.w != "la" && x.w != "de") return {};
    }
    Strs all;
    for (const ProducerSection& s : ctx_.sections)
        if (isSection(s.name, kind)) all.push_back(s.name);
    if (all.empty()) return {};
    std::string out;
    if (nth) out = nth < 0 ? all.back() : all[std::min(size_t(nth), all.size()) - 1];
    else if (was.find('|') == std::string::npos && !isSection(first, kind)) out = all[0];
    else for (const std::string& n : all) out += (out.empty() ? "" : "|") + n;
    return out == was ? std::string() : out;
}

// "el estribillo": "del estribillo", "al estribillo".
static std::string joined(const char* word, const std::string& who) { return who.rfind("el ", 0) == 0 ? std::string(word) + "l " + who.substr(3) : std::string(word) + " " + who; }

void Reader::sectionGain(const std::string& where, const Strs& ids, double db) {
    std::string list = where;
    if (const size_t p = list.rfind('|'); p != std::string::npos) list.replace(p, 1, " y ");
    for (size_t p; (p = list.find('|')) != std::string::npos;) list.replace(p, 1, ", ");
    const std::string how = db <= -40 ? "Callar " : db >= 0 ? "Subir " : "Bajar ", much = db <= -40 ? "" : " " + decibels(std::fabs(db)).substr(1);
    if (ids.empty()) step("section.gain_all", number(db) + " " + where, how + "todo" + much + " en " + list);
    for (const std::string& id : ids) select(id), step("section.gain", number(db) + " " + where, how + name(id) + much + " en " + list);
    act(Act::Kind::Section, ids, db, where);
}

// Un trozo de la canción por su tiempo. 'to' < 0: hasta el final. En segundos o, si se dice, en compases.
bool Reader::range(const Clause& c, double& from, double& to, std::string& unit) const {
    std::vector<double> at, bars;   // los momentos, y aparte lo que dura
    double length = 0;
    unit = "s";
    const auto w = [&](size_t i) { return i < c.size() ? c.t[i].w : std::string(); };
    const auto isUnit = [&](size_t i, const char* one) { return w(i) == one || w(i) == std::string(one) + (std::string(one) == "compas" ? "es" : "s"); };
    const bool first = c.any({"primeros", "primeras", "primer"}), last = c.any({"ultimos", "ultimas"});
    // "del minuto uno al dos", "del 1:10 al 20": lo que falta se toma del de antes
    const auto later = [&](double n) {
        const double a = at.back(), m = std::floor(a / 60) * 60;
        if (n > a) return n;
        if (a == m && n * 60 > a && (ctx_.seconds <= 0 || n * 60 <= ctx_.seconds + 1)) return n * 60;
        return n < 60 && m + n > a ? m + n : n;
    };
    // "entre los 10 y los 20 segundos": el primero también son segundos
    const auto pair = [&](size_t i) {
        size_t k = i + 1;
        if (w(k) != "y" && w(k) != "a" && w(k) != "al" && w(k) != "hasta") return size_t(0);
        for (++k; article(w(k));) ++k;
        return k < c.size() && c.t[k].kind == Kind::Number && isUnit(k + 1, "segundo") ? k : 0;
    };
    for (size_t i = 0; i < c.size(); ++i) {
        const Token& x = c.t[i];
        if (const size_t k = x.kind == Kind::Number && !x.sign && at.empty() ? pair(i) : 0; k > 0) {
            at = {std::fabs(x.num), std::fabs(c.t[k].num)};
            c.see(i, k + 2), i = k + 1;
        } else if (const size_t k = w(i + 1) == "al" ? i + 2 : (w(i + 1) == "hasta" || w(i + 1) == "y") && w(i + 2) == "el" ? i + 3 : c.size(); x.kind == Kind::Number && !x.sign && at.empty() && i > 0 && (w(i - 1) == "del" || w(i - 1) == "el") && k < c.size() && c.t[k].kind == Kind::Time && x.num * 60 < std::atof(c.t[k].w.c_str()) * 60 + std::atof(c.t[k].w.c_str() + c.t[k].w.find(':') + 1)) {   // "del 2 al 2:15": el primero son minutos
            at.push_back(x.num * 60), c.see(i, i + 1);
        } else if (x.kind == Kind::Time) {
            int m = 0;
            float sec = 0;
            std::sscanf(x.w.c_str(), "%d:%f", &m, &sec);
            if (first || last) length = m * 60 + double(sec);
            else at.push_back(m * 60 + double(sec));
            c.see(i, i + 1);
        } else if (x.kind == Kind::Number && isUnit(i + 1, "compas") && (first || last)) length = std::fabs(x.num), unit = "compases", c.see(i, i + 2);
        else if (x.kind == Kind::Number && isUnit(i + 1, "segundo") && i > 1 && w(i - 1) == "los" && w(i - 2) == "a") at.push_back(std::fabs(x.num)), c.see(i - 2, i + 2);   // "a los 45 segundos"
        else if (x.kind == Kind::Number && isUnit(i + 1, "segundo")) length = std::fabs(x.num), c.see(i, i + 2);   // "10 segundos" dura; "el segundo 10" es un momento
        else if (x.kind == Kind::Number && i > 0 && isUnit(i - 1, "compas")) bars.push_back(std::fabs(x.num)), c.see(i - 1, i + 1);
        else if (x.kind == Kind::Number && !x.sign && i > 0 && bars.size() == 1 && (w(i - 1) == "al" || w(i - 1) == "el" || w(i - 1) == "hasta" || w(i - 1) == "y") && !measureWord(w(i + 1))) bars.push_back(std::fabs(x.num)), c.see(i, i + 1);
        else if (x.kind == Kind::Number && i > 0 && isUnit(i - 1, "segundo")) at.push_back(std::fabs(x.num)), c.see(i - 1, i + 1);
        else if (x.kind == Kind::Number && !x.sign && i > 0 && !at.empty() && (w(i - 1) == "al" || w(i - 1) == "el" || w(i - 1) == "hasta" || w(i - 1) == "y") && !measureWord(w(i + 1))) at.push_back(later(std::fabs(x.num))), c.see(i, i + 1);   // "entre el segundo 10 y el 15"
    }
    // "desde el 1 y medio hasta el 2": minutos, si la canción llega
    if (at.empty() && bars.empty() && length <= 0)
        for (size_t i = 0; i + 1 < c.size() && at.empty(); ++i) {
            const size_t a = w(i) == "del" ? i + 1 : w(i) == "desde" && w(i + 1) == "el" ? i + 2 : c.size(), b = w(a + 1) == "al" ? a + 2 : w(a + 1) == "hasta" && w(a + 2) == "el" ? a + 3 : c.size();
            if (b < c.size() && c.t[a].kind == Kind::Number && c.t[b].kind == Kind::Number && !measureWord(w(b + 1)) && c.t[a].num >= 0 && c.t[b].num > c.t[a].num && c.t[b].num * 60 <= (ctx_.seconds > 0 ? ctx_.seconds + 1 : 600)) at = {c.t[a].num * 60, c.t[b].num * 60}, c.see(i, b + 1);
        }
    const bool tail = c.any({"hasta el final", "hasta el fin", "al final"});   // "del minuto dos al final"
    c.any({"el final", "final", "entre"});
    if (bars.size() > 1 && bars[1] >= bars[0]) return unit = "compases", from = std::max(0.0, bars[0] - 1), to = bars[1], true;   // "del compás 9 al 16", los dos incluidos
    if (bars.size() == 1 && bars[0] >= 1 && c.has("un silencio")) return unit = "compases", from = bars[0] - 1, to = bars[0], true;
    if (first && length > 0) return from = 0, to = length, true;
    if (last && length > 0 && unit == "compases") return from = -length, to = -1, true;   // negativo: contando desde el final
    if (last && length > 0 && unit == "s" && ctx_.seconds > 0) return from = std::max(0.0, ctx_.seconds - length), to = -1, true;
    if (at.empty()) return false;
    from = at[0], to = -1;
    if (tail && at.size() == 1 && length <= 0) return true;
    if (at.size() > 1 && at[1] > at[0]) return to = at[1], true;
    if (length > 0) return to = from + length, true;                                                  // "un segundo en el 1:20"
    if (c.any({"a partir del", "a partir de", "desde el", "desde", "en adelante", "despues del", "despues de", "pasado el", "para adelante"})) return true;
    if (c.any({"hasta el", "hasta", "antes del", "antes de"})) return to = from, from = 0, true;
    if (c.has("un silencio")) return to = from + 1, true;   // "en el 1:30 mete un silencio": de un segundo
    return false;
}
std::string Reader::elsewhere(const std::string& where) const {
    std::string out;
    for (const ProducerSection& x : ctx_.sections)
        if (("|" + where + "|").find("|" + x.name + "|") == std::string::npos) out += (out.empty() ? "" : "|") + x.name;
    return out;
}
// "los primeros 8 compases", "del compás 9 al 16"
static std::string bars(double from, double to) {
    return to == from + 1 && from > 0 ? "en el compás " + number(to) : from < 0 ? "los últimos " + number(-from) + " compases" : from > 0 ? "del compás " + number(from + 1) + (to < 0 ? " hasta el final" : " al " + number(to)) : "los primeros " + number(to) + " compases";
}
void Reader::timeGain(const Strs& ids, double db, double from, double to, const std::string& unit) {
    const std::string where = unit == "compases" ? (from > 0 ? "" : "en ") + bars(from, to) : to < 0 ? "desde " + clock(from) + " hasta el final" : from <= 0 ? "hasta " + clock(to) : "de " + clock(from) + " a " + clock(to);
    std::string all, who;
    for (const std::string& id : ids) all += (all.empty() ? "" : "|") + id, who += (who.empty() ? "" : ids.back() == id ? " y " : ", ") + name(id);
    if (ids.empty()) who = "todo";
    if (ids.size() > 3) who = "la música (" + std::to_string(ids.size()) + " pistas)";
    step("time.gain", number(db) + " " + number(from) + " " + (to < 0 ? "fin" : number(to)) + (unit == "compases" ? " compases" : " s") + (all.empty() ? "" : " " + all), db <= -40 ? "Callar " + who + " " + where : (db > 0 ? "Subir " : "Bajar ") + who + " " + spoken(std::fabs(db)) + " dB " + where);
    act(Act::Kind::Other, ids);
}

bool Reader::byTime(Clause& c) {
    double from = 0, to = -1;
    std::string unit;
    // "en el 1:20 quita el beat | y que vuelva en el 1:28", "baja la voz en el 2:00 | y en el 2:10 como estaba": de dónde a dónde
    if (const Clause* const n = next(); n && n->size() <= 9 && !c.first(Kind::Section) && !n->first(Kind::Section) && (n->verb({Do::Back, Do::On}) || (n->verb({Do::Begin, Do::Sound, Do::Add}) && std::any_of(n->t.begin(), n->t.end(), [](const Token& x) { return x.wish || !x.clitic.empty(); })) || n->any({"otra vez", "de nuevo", "normal", "como estaba", "como antes"})) && !n->any({"mas", "menos"})) {
        const std::vector<char> was = c.seen();
        double a = 0, b = 0;
        if (!range(c, a, b, unit) && moment(c, a) && moment(*n, b) && b > a) {
            const std::vector<Hit> back = hits(*n), mine = hits(c);
            const bool same = back.empty() || back[0].all || (!mine.empty() && back[0].ids == mine[0].ids);
            size_t k = 0;
            while (k < n->size() && n->t[k].kind != Kind::Time && !(n->t[k].kind == Kind::Number && k > 0 && (n->t[k - 1].w == "segundo" || n->t[k - 1].w == "minuto"))) ++k;
            if (same && k < n->size()) {
                std::vector<Token> all = c.t;
                Token join = n->t[k];
                join.kind = Kind::Filler, join.verb = Do::None;
                for (const char* x : {"hasta", "el"}) join.raw = join.w = x, all.push_back(join);
                if (n->t[k].kind == Kind::Number) all.push_back(n->t[k - 1]);
                all.push_back(n->t[k]);
                cl_.erase(cl_.begin() + long(i_) + 1);
                c.set(std::move(all));
                return byTime(c);
            }
        }
        c.restore(was);
    }
    // "corta la voz en el segundo 45 y borra lo de después"
    if (const Clause* const n = next(); n && c.verb({Do::Cut, Do::Slice}) && n->verb({Do::Remove, Do::Cut}) && n->any({"lo de despues", "lo que sigue", "lo demas", "el resto", "lo que queda", "lo de detras", "lo de antes"}) && moment(c, from)) {
        Strs ids;
        for (const Hit& h : hits(c)) {
            if (h.missing()) return missing(c, h.noun);
            if (!h.all) ids.insert(ids.end(), h.ids.begin(), h.ids.end());
        }
        const bool head = n->has("lo de antes");
        ++i_, cl_[i_].done(), c.done();
        if (ids.empty()) return step("song.cut", head ? "0 " + number(from) : number(from) + " fin", head ? "Quitar todo lo de antes de " + clock(from) : "Quitar todo lo que hay después de " + clock(from)), act(Act::Kind::Other), true;
        std::string list, who;
        for (const std::string& id : ids) list += (list.empty() ? "" : "|") + id, who += (who.empty() ? "" : ", ") + name(id);
        step("time.erase", (head ? "0 " + number(from) : number(from) + " fin") + " s " + list, "Borrar " + who + (head ? " hasta " + clock(from) : " desde " + clock(from) + " hasta el final"));
        return act(Act::Kind::Other, ids), true;
    }
    // "ponme en bucle del minuto uno al uno y medio", "repíteme del segundo 10 al 20": para oírlo sin parar
    const bool listens = (c.verb({Do::Hear, Do::Play}) || (c.verb({Do::Add}) && c.t[0].verb == Do::Add && (c.t[0].clitic == "me" || c.t[0].clitic == "la" || c.t[0].clitic == "lo" || c.t[0].clitic == "mela" || c.t[0].clitic == "melo") && !c.any({"un silencio", "una pausa"}))) && !level(c) && !c.first(Kind::Fx) && !c.first(Kind::Tone) && !c.any({"no", "se oye", "se escucha", "se oiga", "se escuche", "que se"});
    if (const bool round = loops(c); (round || listens || (c.verb({Do::Repeat}) && !c.any({"al final", "veces"}))) && !c.first(Kind::Section) && range(c, from, to, unit) && (round || to > 0 || from < 0) && !(listens && !round && (from <= 0 || to <= 0))) {
        if (!needProject()) return true;
        if (!round && !listens && !ctx_.song && unit == "s" && to > from && !lead().empty() && hits(c).empty() && c.any({"quiero", "voy a", "tengo que", "hay que", "necesito"})) {   // ¿a cantarlo otra vez, o a oírlo?
            const std::string span = "del " + clock(from) + " al " + clock(to);
            c.done();
            return ask("¿Lo grabas otra vez, o lo quieres oír en bucle?", {{"Grabarlo otra vez", "graba " + span}, {"Oírlo en bucle", "pon en bucle " + span}}), true;
        }
        for (const Hit& h : hits(c)) {
            if (h.missing()) return missing(c, h.noun);
            for (const std::string& id : h.all ? Strs() : h.ids) select(id), step("track.solo", "on", "Que suene solo " + name(id));
        }
        c.done(), c.any({"solo", "solamente", "sola"});
        step("time.loop", number(from) + " " + (to < 0 ? "fin" : number(to)) + (unit == "compases" ? " compases" : ""), "Repetir en bucle " + (unit == "compases" ? bars(from, to) : to < 0 ? "desde " + clock(from) + " hasta el final" : "de " + clock(from) + " a " + clock(to)));
        step("transport.play", "", "Reproducir");
        return act(Act::Kind::Other), true;
    }
    // "no me gusta el trozo del 1:10 al 1:30"
    if (c.verb({Do::Like}) && !c.first(Kind::Section) && range(c, from, to, unit) && to > 0 && unit == "s") {
        const bool no = c.has("no");
        const std::vector<Hit> found = hits(c);
        c.done();
        const std::string in = " del " + clock(from) + " al " + clock(to), who = found.size() == 1 && found[0].ids.size() == 1 ? name(found[0].ids[0]) : "";
        if (no && !who.empty()) ask("¿Qué hago ahí con " + who + "?", {{"Oírla sola", "repite " + who + in}, {"Bajarla", "baja " + who + in}, {"Borrarla", "borra " + who + in}});
        else if (no) ask("¿Qué hago con ese trozo?", {{"Quitarlo de la canción", "quita" + in}, {"Bajarlo un poco", "baja todo 2 dB" + in}, {"Repetirlo para oírlo", "repite" + in}});
        else say("Me alegro. ¿Qué más hacemos?");
        return true;
    }
    const bool go = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Go && x.w.rfind("vay", 0) != 0; });   // "que vayan sin batería" no pide ir a ningún sitio
    if (c.first(Kind::Fx) || go || c.verb({Do::Play, Do::Record, Do::Move, Do::Export, Do::Begin}) || c.any({"fundido", "fundidos"})) return false;
    if (!range(c, from, to, unit)) {
        // "en el 1:20 sube la voz": ¿hasta cuándo?
        const std::vector<Hit> found = hits(c);
        if (found.size() != 1 || found[0].all || found[0].ids.size() != 1 || c.first(Kind::Section) || !c.verb({Do::Up, Do::Down, Do::Mute}) || !moment(c, from)) return false;
        const std::string what = (c.verb({Do::Mute}) ? "calla " : c.verb({Do::Up}) ? "sube " : "baja ") + name(found[0].ids[0]);
        c.done();
        return ask("¿Desde " + clock(from) + " hasta cuándo?", {{"Hasta el final", what + " desde el " + clock(from) + " hasta el final"}, {"10 segundos", what + " del " + clock(from) + " al " + clock(from + 10)}, {"Un momento", what + " del " + clock(from) + " al " + clock(from + 3)}}), true;
    }
    Strs ids;
    bool all = false;
    for (const Hit& h : hits(c)) {
        if (h.missing()) return missing(c, h.noun);
        if (h.all) all = true;
        else ids.insert(ids.end(), h.ids.begin(), h.ids.end());
    }
    if (ids.empty() && !c.any({"un silencio", "una pausa", "un corte", "un paron"})) ids = about_;   // "bájale al piano y en el 1:45 métele un silencio": un silencio es de todo
    const bool spare = !ids.empty() && c.verb({Do::Extra});   // "del 1:10 al 1:20 me sobra la guitarra"
    if (c.has("hay") || (!spare && c.verb({Do::Extra}))) return false;   // "hay un silencio en el 2:10": eso lo cuenta
    const bool stop = c.t[0].w == "para" && c.size() > 2 && (c.t[1].w == "todo" || (article(c.t[1].w) && (c.t[2].noun() || c.t[2].kind == Kind::All)));   // "para la música un segundo"
    const bool erase = c.verb({Do::Remove, Do::Cut}), hush = stop || spare || (c.has("fuera") && !ids.empty() && !erase) || c.verb({Do::Mute, Do::Off, Do::Stop}) || c.any({"sin", "callado", "callada", "en silencio", "un silencio"}), way = !erase && !hush && level(c);
    if (c.any({"solo", "sola", "solos", "solas"}) && !ids.empty() && !erase && !hush && (!way || c.verb({Do::Hear, Do::Sound})) && !c.verb({Do::Up, Do::Down})) {   // "los últimos 10 segundos, solo la voz"
        if (!needProject()) return true;
        Strs others;
        for (const ProducerTrack& t : tracks_)
            if (std::find(ids.begin(), ids.end(), t.id) == ids.end()) others.push_back(t.id);
        c.done();
        return timeGain(others, -60, from, to, unit), true;
    }
    if (ids.empty() && !all && erase && !hush && unit == "compases") {   // "quita los primeros 8 compases": acorta la canción
        if (!needProject()) return true;
        c.done();
        step("time.cut", number(from) + " " + (to < 0 ? "fin" : number(to)) + " compases", "Quitar " + bars(from, to));
        return act(Act::Kind::Other), true;
    }
    if (ids.empty() && !all && !hush) return false;   // "quita los primeros 10 segundos": eso acorta la canción, y lo hace cut()
    if (!erase && !hush && !way) return false;
    if (ids.empty() && erase && !hush) return false;
    if (!needProject()) return true;
    // "corta la voz en el 45 y borra lo de después", "borra la voz desde el segundo 45"
    if (erase && !hush && !ids.empty()) {
        c.done();
        std::string list, who;
        for (const std::string& id : ids) list += (list.empty() ? "" : "|") + id, who += (who.empty() ? "" : ", ") + name(id);
        step("time.erase", number(from) + " " + (to < 0 ? "fin" : number(to)) + (unit == "compases" ? " compases " : " s ") + list, "Borrar " + who + (unit == "compases" ? " " + (from > 0 ? "" : std::string("en ")) + bars(from, to) : to < 0 ? " desde " + clock(from) + " hasta el final" : " de " + clock(from) + " a " + clock(to)));
        return act(Act::Kind::Other, ids), true;
    }
    if (hush) {
        // "para la música un segundo en el 1:20 y que vuelva con todo"
        const bool everything = all || c.any({"la musica", "todo"}), sings = next() && next()->verb({Do::Leave}) && next()->first(Kind::Track, "voz");   // "..., y deja la voz"
        if (next() && ((next()->verb({Do::Back, Do::Begin}) && hits(*next()).size() <= 1 && !next()->first(Kind::Section)) || sings)) ++i_, cl_[i_].done();
        c.done();
        if (everything) {
            ids.clear();
            for (const ProducerTrack& t : tracks_)
                if (sings && !vocal(t.id)) ids.push_back(t.id);
        }
        return timeGain(ids, -60, from, to, unit), true;
    }
    const int up = level(c);
    const Amount a = amount(c);
    timeGain(ids, up * (a.has ? std::clamp(std::fabs(a.v), 0.5, 12.0) : 2), from, to, unit);
    return true;
}

// Un trozo para enseñarlo: "un cachito de 15 segundos del estribillo para una historia".
bool Reader::snippet(Clause& c) {
    if (!c.first(Kind::Section) || !c.any({"historia", "historias", "story", "stories", "reel", "reels", "estado", "tiktok", "instagram", "cacho", "trozo", "pedazo", "adelanto"}) || !(c.verb({Do::Want, Do::Add, Do::Take, Do::Make, Do::Export, Do::Share, Do::Save})) || c.any({"al principio", "al final", "al comienzo"})) return false;
    if (!needProject()) return true;
    const std::string where = sectionOf(c);
    if (where.empty()) return true;
    const std::string one = where.substr(0, where.find('|'));
    double secs = 0;
    for (size_t i = 0; i + 1 < c.size(); ++i)
        if (c.t[i].kind == Kind::Number && (c.t[i + 1].w == "segundos" || c.t[i + 1].w == "segundo")) secs = std::fabs(c.t[i].num);
    for (const ProducerSection& x : ctx_.sections)
        if (x.name == one) {
            const double to = secs > 0 ? std::min(x.to, x.from + secs) : x.to;
            c.done();
            step("time.loop", number(x.from) + " " + number(to), "Marcar " + (secs > 0 ? spoken(to - x.from) + " segundos de " : std::string()) + one + ", desde " + clock(x.from));
            step("render.export", "wav bucle", "Exportar ese trozo en WAV");
            step("render.run", "", "Guardar el archivo y comprobarlo");
            act(Act::Kind::Other);
            return true;
        }
    return true;
}

// Un efecto, un cambio de tono o una voz nueva solo en una parte: se dice que va en toda la pista, y el botón hace eso mismo.
bool Reader::byParts(Clause& c) {
    const Token* const s = c.first(Kind::Section);
    const bool tail = !s && c.first(Kind::Fx) && !c.any({"frase", "frases", "palabra", "palabras"}) && !c.any({"al final de", "al final del", "al principio de", "al principio del"}) && c.any({"al final", "en el final", "solo al final", "solo en el final", "al principio", "en el principio", "al inicio", "al comienzo", "en el medio", "a la mitad", "a partir de"}) && !c.verb({Do::Fade}) && !c.first(Kind::Number);   // "eco solo al final"
    const bool edge = tail || c.any({"del principio", "al principio", "del final", "del comienzo"}), special = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Tone && x.val.find_first_of("+-=") == std::string::npos; });
    if ((s && s->val == "partes") || (!s && !(edge && (special || c.first(Kind::Fx)) && (tail || c.first(Kind::Track))))) return false;
    if (c.verb({Do::Export, Do::Go, Do::Play, Do::Mark, Do::Name}) || (c.first(Kind::Style) && !c.first(Kind::Fx))) return false;
    const bool fx = c.first(Kind::Fx) || special || c.verb({Do::Compress, Do::Equalize}), slips = !c.question && offKey(c), tune = slips || c.first(Kind::Fx, "tune") || c.verb({Do::Tune, Do::Detune});
    const std::vector<Hit> found = hits(c);
    const bool noun = std::any_of(found.begin(), found.end(), [](const Hit& h) { return !h.all; });
    const Token* const tint = c.first(Kind::Tone);
    const bool color = tint && !special && tint->val.rfind("pegada", 0) != 0 && !c.verb({Do::Hit}) && (noun || (tint->val.rfind("cuerpo", 0) != 0 && tint->val.rfind("vida", 0) != 0));   // "el estribillo más lleno": más fuerza, y eso sí va por partes
    const bool voices = !c.verb({Do::Remove, Do::Mute, Do::Off, Do::Up, Do::Down}) && !c.any({"volumen", "nivel"}) && (c.verb({Do::Double}) || (c.verb({Do::Make, Do::Add, Do::Want}) && (c.any({"octava", "tercera", "quinta", "armonia", "armonias", "unos coros", "unas voces", "mas voces"}) || (c.verb({Do::Make}) && c.first(Kind::Track, "coros") && !c.any({"los coros", "que los coros", "mas", "menos"})) || (c.first(Kind::Track, "dobles") && !c.any({"los dobles", "de los dobles"})))));
    const bool tone = c.any({"tono", "tonos", "semitono", "semitonos"}) && c.verb({Do::Up, Do::Down, Do::Change}), pace = c.any({"mas rapido", "mas rapida", "mas lento", "mas lenta"}) || c.verb({Do::Faster, Do::Slower});
    // "métele un piano solo en la intro", "unas palmas en el estribillo quedarían brutales": un instrumento que aún no está
    const Hit* absent = nullptr;
    for (const Hit& h : found)
        if (h.missing() && !absent) absent = &h;
    const bool some = (absent && (c.any({"solo en"}) || (!c.has("mas") && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Add && (x.clitic == "le" || x.clitic == "les"); })))) || (absent && absent->from > 0 && (c.t[absent->from - 1].w == "un" || c.t[absent->from - 1].w == "una" || c.t[absent->from - 1].w == "unas" || c.t[absent->from - 1].w == "unos" || c.t[absent->from - 1].w == "otro" || c.t[absent->from - 1].w == "otra") && (c.verb({Do::Add, Do::Want, Do::Make, Do::Lack}) || c.any({"quedaria", "quedarian", "estaria", "estarian", "vendria", "vendrian", "irian", "iria", "molaria", "molarian"})));
    const bool side = noun && c.any({"derecha", "izquierda", "a los lados", "al centro"});
    // "voy fuera de tiempo en el segundo verso, cuádramelo": cuadrar es mover la pista entera
    const bool sung = std::all_of(found.begin(), found.end(), [&](const Hit& h) { return h.all || (!h.missing() && vocal(h.ids[0])); });
    if (!fx && !tune && sung && !c.question && (offBeat(c) || c.verb({Do::Align})) && !c.verb({Do::Up, Do::Down, Do::Sound}) && !lead().empty()) {
        if (!needProject()) return true;
        const std::string where = sectionOf(c), one = where.substr(0, where.find('|')), n = noun && !found[0].all ? track(found[0].ids[0])->name : track(lead())->name;
        if (where.empty()) return true;
        while (next() && next()->size() <= 3 && hits(*next()).empty() && next()->verb({Do::Align, Do::Fix, Do::Help})) ++i_, cl_[i_].done();
        c.done();
        return ask("Mover la voz solo en " + one + " todavía no: se mueve la pista entera. Lo que mejor queda es volver a grabarlo; la toma de antes no se pierde.", {{"Grabar " + one + " otra vez", "graba desde " + one}, {"Adelantar toda " + inQuotes(n) + " un pelín", "adelanta " + n + " 30 ms"}, {"Retrasar toda " + inQuotes(n) + " un pelín", "retrasa " + n + " 30 ms"}}), true;
    }
    if (!fx && !tune && !color && !voices && !tone && !pace && !some && !side) return false;
    if (!needProject()) return true;
    // La misma petición, sin la parte.
    std::string whole;
    size_t cut = c.size(), upTo = c.size();
    for (size_t i = 0; i < c.size(); ++i)
        if (c.t[i].kind == Kind::Section || (!s && i > 0 && (c.t[i].w == "principio" || c.t[i].w == "final" || c.t[i].w == "comienzo" || c.t[i].w == "inicio" || (tail && (c.t[i].w == "medio" || c.t[i].w == "mitad"))))) {
            size_t from = i, to = i + 1;
            while (from > 0 && (c.t[from - 1].kind == Kind::Filler || c.t[from - 1].w == "solo" || c.t[from - 1].w == "cada" || ordinal(c.t[from - 1].w)) && c.t[from - 1].w != "que" && c.t[from - 1].w != "y") --from;
            if (to < c.size() && c.t[to].kind == Kind::Number && !(to + 1 < c.size() && measureWord(c.t[to + 1].w))) ++to;
            cut = from, upTo = to;
            break;
        }
    whole = said(c, 0, cut);
    if (upTo < c.size()) whole += (whole.empty() ? "" : " ") + said(c, upTo, c.size());
    for (bool more = true; more;) {   // "ponle eco a la voz | y solo en el coro", "que suene como debajo del agua hasta que | entre el estribillo"
        more = false;
        for (const char* tail : {" y", " hasta", " que", " cuando", " desde", " solo", " pero", " entre", " en", " antes de", " antes"})
            if (whole.ends_with(tail) && whole.size() > std::strlen(tail) + 3) whole.resize(whole.size() - std::strlen(tail)), more = true;
    }
    const auto offer = [&](const std::string& why, const std::string& label, const std::string& request) {
        c.done();
        if (!about_.empty() && !noun) talk_.asked_ = about_;
        return ask(why, {{label, request}}), true;
    };
    if (some) {
        const bool drum = absent->noun == "palmas" || absent->noun == "caja" || absent->noun == "bombo" || absent->noun == "charles" || absent->noun == "bateria";
        if (!ctx_.beat.empty() || ctx_.song) return offer("Un instrumento nuevo suena en toda la canción: solo en una parte, todavía no. Después puedes callarlo donde no lo quieras.", "Ponerlo en toda la canción", "añade " + said(c, absent->from, absent->to));
        c.done();
        if (drum) return ask("Esa pieza suelta todavía no la pongo: va dentro de una batería entera, y en toda la canción. ¿La hago?", {{"Batería de trap", "hazme una batería de trap"}, {"Batería de reggaetón", "hazme una batería de reggaetón"}, {"Una pista para tocarla yo", "crea una pista de batería"}}), true;
        return ask("Un instrumento nuevo no lo pongo solo en una parte. Puedo crear su pista y lo tocas donde quieras.", {{"Crear su pista", "crea una pista de " + said(c, absent->from, absent->to)}}), true;
    }
    if (tone) {
        const bool semi = c.any({"semitono", "semitonos"});
        const double k = c.first(Kind::Number) ? std::fabs(c.first(Kind::Number)->num) : 1, n = std::max(1.0, std::round(semi ? k : 2 * k));
        const std::string verb = c.verb({Do::Down}) ? "Bajar" : "Subir";
        return offer("El tono se cambia en la canción entera: solo en una parte, todavía no.", verb + " toda la canción " + number(n) + (n == 1 ? " semitono" : " semitonos"), (verb == "Bajar" ? "baja" : "sube") + std::string(" la canción ") + number(n) + (n == 1 ? " semitono" : " semitonos"));
    }
    if (pace && !fx && !tune) return offer("El tempo es el mismo en toda la canción: solo en una parte, todavía no.", "Cambiarlo en toda la canción", whole);
    if (tune && (slips || c.verb({Do::Detune}))) {   // "desafino un montón en el coro, arréglamelo"
        Strs ids;
        if (!targets(c, ids, Aim::Voice, false)) return true;
        ids = onlyVoices(ids);
        const bool fix = c.verb({Do::Fix, Do::Help}) || (next() && next()->size() <= 3 && next()->verb({Do::Fix, Do::Help, Do::Tune}) && hits(*next()).empty());
        if (!fix) return offer("El autotune va en la pista entera: solo en una parte, todavía no.", "Afinar toda la pista", "afina " + (ids.empty() ? std::string("la voz") : track(ids[0])->name));
        if (!c.verb({Do::Fix, Do::Help})) ++i_, cl_[i_].done();
        c.done();
        return addFx(ids, "tune"), note("El autotune va en la pista entera: solo en una parte, todavía no."), true;
    }
    if (voices && s) {   // se hacen enteras y se callan en lo demás
        const std::string where = sectionOf(c);
        if (where.empty()) return true;
        std::vector<Token> rest(c.t.begin(), c.t.begin() + long(cut));
        rest.insert(rest.end(), c.t.begin() + long(std::min(upTo, c.size())), c.t.end());
        Clause all;
        all.join = c.join;
        all.set(std::move(rest));
        const size_t had = r_.plan.steps.size();
        const Saved was = save();
        if (parts(all) && r_.plan.steps.size() > had && r_.plan.steps.back().command == "vocal.parts") {
            std::string list = where;
            if (const size_t p = list.rfind('|'); p != std::string::npos) list.replace(p, 1, " y ");
            for (size_t p; (p = list.find('|')) != std::string::npos;) list.replace(p, 1, ", ");
            c.done();
            step("vocal.parts_in", where, "Y que suene solo en " + list + ": callada en lo demás");
            closed_ = r_.plan.steps.size();
            return true;
        }
        load(was);
        return offer("Una voz nueva se hace para toda la canción: solo en una parte, todavía no. Después puedes callarla en las demás.", "Hacerla en toda la canción", whole);
    }
    if (side && !fx && !color) return offer("A un lado o a otro va la pista entera; por partes, todavía no. Por partes puedo subir, bajar o callar.", "Ponerla así en toda la canción", whole);
    const bool drop = c.verb({Do::Remove, Do::Off, Do::Take}) || c.has("sin");
    return offer("Los efectos van en la pista entera; por partes, todavía no. Por partes puedo subir, bajar o callar.", drop ? "Quitarlo de toda la pista" : tune ? "Afinar toda la pista" : "Ponerlo en toda la pista", whole);
}

// "que el beat entre después", "que no se repita tanto", "ponle más cosas", "que suene más grande la voz": se puede de varias maneras, y elige quien lo pide.
bool Reader::arrange(Clause& c) {
    if (c.question || c.first(Kind::Fx) || c.first(Kind::Time)) return false;
    const std::vector<Hit> found = hits(c);
    const Hit* one = nullptr;
    for (const Hit& h : found)
        if (!h.all && !h.missing() && !one) one = &h;
    const std::string n = one ? track(one->ids[0])->name : "", who = one ? (one->ids.size() > 1 ? std::string("la música") : n) : "";
    const auto part = [&](const char* p) { return std::any_of(ctx_.sections.begin(), ctx_.sections.end(), [&](const ProducerSection& x) { return producerNormalize(x.name).rfind(p, 0) == 0; }); };
    if (one && c.any({"entre", "entren", "empiece", "empiecen", "arranque", "aparezca"}) && c.any({"despues", "luego", "mas tarde", "mas adelante"}) && !c.first(Kind::Section) && !c.first(Kind::Number) && !c.any({"un poco", "un pelin", "un poquito"})) {
        c.done();
        std::vector<Option> o;
        if (part("vers")) o.push_back({"En la estrofa", "que " + who + " entre en el verso"});
        if (part("estrib")) o.push_back({"En el estribillo", "que " + who + " entre en el estribillo"});
        o.push_back({"Solo un pelín más tarde", "retrasa " + who + " 30 ms"});
        return ask("¿Dónde quieres que entre " + (one->ids.size() > 1 ? who : inQuotes(n)) + "?", o), true;
    }
    // "métele un bajo más gordo": al que ya hay se le da cuerpo; otro encima no hace falta
    if (one && one->noun == "bajo" && c.verb({Do::Add, Do::Make, Do::Want}) && c.any({"mas gordo", "mas gorda", "mas pesado", "mas grande", "mas potente", "mas grueso", "mas profundo", "mas lleno"}) && !c.first(Kind::Section)) {
        c.done();
        return shape(one->ids, "cuerpo", 2), true;
    }
    if (!ctx_.beat.empty() && !ctx_.song && c.any({"un bajo mas gordo", "bajo mas gordo", "un 808 mas gordo", "808 mas gordo", "bajo mas pesado", "bajo mas potente"})) {
        c.done();
        step("beat.create", "con 808 y mas bajo", "Darle más cuerpo al bajo de la instrumental");
        return act(Act::Kind::Music, {}, 0, "beat.create"), acts_.back().said = "con 808 y mas bajo", true;
    }
    // "quita la campana y ponle guitarra": en la instrumental de SURGE es un solo cambio, y la guitarra toca lo de la campana
    if (!ctx_.beat.empty() && !ctx_.song && c.verb({Do::Remove}) && !c.first(Kind::Section) && next() && next()->verb({Do::Add}) && !next()->first(Kind::Fx) && !next()->first(Kind::Section)) {
        const auto sound = [](const Clause& x) -> std::string {
            for (const Token& t : x.t)
                if (t.kind == Kind::Instrument || (t.kind == Kind::Track && !isVocalRole(guessRoleFromName(t.w)) && t.val != "beat")) return t.w;
            return {};
        };
        const std::string out = sound(c), in = sound(*next()), text = "sin " + out + " con " + in;
        if (!out.empty() && !in.empty() && beat::parseRequest(text).notUnderstood.empty()) {
            ++i_, cl_[i_].done(), c.done();
            step("beat.create", text, "Cambiar la instrumental: " + out + " fuera, y " + in + " en su sitio");
            return act(Act::Kind::Music, {}, 0, "beat.create"), acts_.back().said = text, true;
        }
    }
    // "quítale la melodía", y no hay pista de melodía: va dentro del beat, o la quita quien hizo la instrumental
    if (const Token* const m = c.first(Kind::Compose); m && group(m->val).empty() && !c.first(Kind::Section) && (c.verb({Do::Remove, Do::Mute}) || c.t[0].w == "sin" || c.t[0].w == "fuera") && c.size() <= 5) {
        const std::string what = m->val == "melody" ? "melodia" : "acordes", shown = m->val == "melody" ? "La melodía" : "Los acordes";
        if (!needProject()) return true;
        c.done();
        if (!ctx_.beat.empty() || ctx_.song) {
            const std::string command = ctx_.song ? "song.change" : "beat.create";
            step(command, "sin " + what, "Dejar la " + std::string(ctx_.song ? "canción" : "instrumental") + " sin " + (m->val == "melody" ? "melodía" : "acordes"));
            return act(Act::Kind::Music, {}, 0, command), acts_.back().said = "sin " + what, true;
        }
        const Strs beat = backing();
        if (beat.empty()) return note("No hay ninguna pista de " + std::string(m->val == "melody" ? "melodía" : "acordes") + "."), true;
        const std::string b = track(beat[0])->name;
        std::vector<Option> o = {{"Bajar los medios de " + inQuotes(b), "baja los medios de " + b + " 3 dB"}};
        if (!ctx_.web) o.push_back({"Separar " + inQuotes(b) + " en pistas", "separa las pistas de " + b});
        return ask(shown + (m->val == "melody" ? " va" : " van") + " dentro de " + inQuotes(b) + ": sola no se puede quitar. ¿Qué hago?", o), true;
    }
    // "ponle voces": ¿cuáles?
    if (c.size() <= 3 && c.verb({Do::Add, Do::Make, Do::Want}) && c.t.back().val == "voces" && c.t[c.size() - 2].verb != Do::None && !lead().empty()) {
        c.done();
        return ask("¿Qué voces le pongo?", {{"Coros con mi voz", "hazme coros con mi voz"}, {"Dobles, para que suene más ancha", "ponle dobles a la voz"}, {"Grabar otra voz", "crea una pista de voz para grabar"}}), true;
    }
    if (found.empty() && !c.first(Kind::Section) && ((c.has("no") && c.any({"se repita", "se repitan", "repita", "canse", "canse tanto", "aburra"})) || c.any({"se repite mucho", "se repite demasiado", "se repite todo", "siempre es lo mismo", "suena siempre igual", "es todo igual"}))) {
        if (!needProject()) return true;
        c.done();
        if (!ctx_.beat.empty() || ctx_.song) {
            const std::string command = ctx_.song ? "song.change" : "beat.create", text = "mas movimiento y con energia";
            step(command, text, std::string("Darle más movimiento a la ") + (ctx_.song ? "canción" : "instrumental") + ", para que no canse");
            return act(Act::Kind::Music, {}, 0, command), acts_.back().said = text, true;
        }
        std::vector<Option> o;
        if (part("verso 2") && !group("beat").empty()) o.push_back({"Menos música en Verso 2", "baja la música en Verso 2"});
        if (part("estrib")) o.push_back({"Un silencio antes del estribillo", "pon un silencio antes del estribillo"});
        o.push_back({"Hacerla más corta", "hazla más corta"});
        return ask("Para que no canse puedo cambiar cosas de una parte a otra. ¿Qué probamos?", o), true;
    }
    const bool crowded = c.any({"mucha cosa", "muchas cosas", "demasiada cosa", "demasiadas cosas", "tanta cosa", "tantas cosas", "muy recargada", "muy recargado", "mucho instrumento", "muchos instrumentos", "demasiados instrumentos", "tanto instrumento"}) && !c.verb({Do::Add, Do::Want, Do::Can, Do::Write});   // "hay mucha cosa sonando"
    if (found.empty() && c.size() <= 7 && (crowded || c.t.back().w == "cosas" || (c.any({"algo mas"}) && c.t.back().w == "mas")) && !c.any({"cosas raras"})) {
        const bool less = crowded || c.verb({Do::Remove, Do::Extra}) || c.any({"menos cosas", "demasiadas cosas", "muchas cosas"});
        if (!less && !(c.verb({Do::Add, Do::Lack, Do::Want}))) return false;
        if (!needProject()) return true;
        c.done();
        std::vector<Option> o;
        if (less && !ctx_.beat.empty() && !ctx_.song && backing().size() == 1) return step("beat.create", "mas sencillo", "Hacer la instrumental más sencilla, con menos cosas"), act(Act::Kind::Music, {}, 0, "beat.create"), acts_.back().said = "mas sencillo", true;
        if (less) {
            for (const ProducerTrack& t : tracks_)
                if (!t.mute && t.id != lead() && o.size() < 6) o.push_back({"Callar " + inQuotes(t.name), "silencia " + t.name});
            if (o.empty()) return false;
            return ask("¿Qué callo? Se puede volver a poner.", o), true;
        }
        if (!lead().empty()) o = {{"Coros con mi voz", "hazme coros con mi voz"}, {"Dobles de la voz", "ponle dobles a la voz"}};
        o.push_back({"Un piano", "ponle un piano"}), o.push_back({"Otra base", "hazme una instrumental"});
        return ask("¿Qué le pongo?", o), true;
    }
    if (one && vocal(one->ids[0]) && c.any({"mas grande", "mas ancha", "mas ancho", "mas gorda", "enorme", "mas espaciosa"}) && !c.any({"mas gorda"}) && !c.first(Kind::Section) && (c.verb({Do::Sound, Do::Want, Do::Make, Do::Add, Do::Leave}) || c.size() <= 4)) {
        c.done();
        return ask("¿Cómo de grande?", {{"Abierta a los dos lados, con dobles", one->ids[0] == lead() ? "ponle dobles a " + n : "pon " + n + " a los lados"}, {"Con más sala, con reverb", "ponle reverb a " + n}, {"Más cuerpo", "más cuerpo en " + n}}), true;
    }
    return false;
}

// "hazla más larga", "que dure más": alargarla es repetir algo.
bool Reader::lengthen(Clause& c) {
    if (c.question || c.first(Kind::Section) || c.first(Kind::Fx) || c.first(Kind::Number) || c.first(Kind::Time) || c.has("final") || !about_.empty()) return false;
    const bool tiny = c.size() <= 5 && c.any({"muy corta", "demasiado corta", "cortisima", "se hace corta"}) && !ownVerb(c);   // "es muy corta"
    const bool less = (!ctx_.beat.empty() || ctx_.song) && c.any({"dure menos", "duren menos", "dure un poco menos"});   // a quien la hizo se le pide más corta
    if (!(tiny || less || c.any({"mas larga", "mas largo", "dure mas", "duren mas", "mas larguita"}) || c.verb({Do::Lengthen}))) return false;
    if ((!ctx_.beat.empty() || ctx_.song) && c.any({"mas larga", "mas largo"})) return false;   // quien la hizo ya lo entiende tal cual
    for (const Hit& h : hits(c))
        if (!h.all) return false;
    if (!needProject()) return true;
    c.done();
    if (!ctx_.beat.empty() || ctx_.song) {
        const std::string command = ctx_.song ? "song.change" : "beat.create", text = less ? "más corta" : "más larga";
        step(command, text, std::string("Hacer la ") + (ctx_.song ? "canción" : "instrumental") + " " + text);
        return act(Act::Kind::Music, {}, 0, command), acts_.back().said = text, true;
    }
    std::vector<Option> o;
    Strs seen;
    for (const auto& [part, label, request] : {std::tuple{"estrib", "El estribillo, al final", "repite el estribillo al final"}, {"vers", "La primera estrofa", "repite el verso"}, {"puente", "El puente", "repite el puente"}})
        if (std::any_of(ctx_.sections.begin(), ctx_.sections.end(), [&](const ProducerSection& x) { return producerNormalize(x.name).rfind(part, 0) == 0; })) o.push_back({label, request});
    if (o.empty()) return ask("Para alargarla hay que repetir una parte, y todavía no sé dónde empieza cada una. Pon el cursor donde empieza el estribillo y márcalo.", {{"Aquí empieza el estribillo", "marca aquí Estribillo"}, {"Repetir los primeros 16 compases", "repite los primeros 16 compases"}}), true;
    return ask("Para alargarla repito una parte. ¿Cuál?", o), true;
}

// "exporta del minuto 1 al 2", "hazme un short de 30 segundos", "corta 30 segundos pa TikTok": un trozo, en su archivo.
bool Reader::shareBit(Clause& c) {
    if (c.question || c.first(Kind::Section) || !c.verb({Do::Export, Do::Take, Do::Make, Do::Want, Do::Cut, Do::Share, Do::Save, Do::Add})) return false;
    if (std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun(); })) return false;
    const std::vector<char> was = c.seen();
    double from = 0, to = -1, secs = 0;
    std::string unit;
    const Token* const f = c.first(Kind::Format);
    const auto out = [&](double a, double b) {
        if (!needProject()) return true;
        c.done();
        step("time.loop", number(a) + " " + (b < 0 ? "fin" : number(b)), "Marcar de " + clock(a) + " a " + (b < 0 ? std::string("el final") : clock(b)));
        const std::string kind = f && f->val != "midi" && f->val != "zip" ? f->val : "wav";
        step("render.export", kind + " bucle", "Exportar ese trozo en " + std::string(kind == "mp3" ? "MP3" : kind == "flac" ? "FLAC" : "WAV"));
        step("render.run", "", "Guardar el archivo y comprobarlo");
        return act(Act::Kind::Other), true;
    };
    const bool short_ = c.any({"short", "shorts", "reel", "reels", "historia", "historias", "story", "stories", "adelanto"}), bit = short_ || c.any({"trozo", "cacho", "pedazo", "trocito", "cachito", "pedacito", "un clip", "fragmento"}) || c.first(Kind::Platform, "streaming");
    if (c.verb({Do::Export, Do::Take, Do::Share, Do::Save}) && range(c, from, to, unit) && unit == "s" && (to > from || to < 0)) return out(from, to);
    c.restore(was);
    for (size_t i = 0; i + 1 < c.size(); ++i)
        if (c.t[i].kind == Kind::Number && (c.t[i + 1].w == "segundos" || c.t[i + 1].w == "segundo")) secs = std::fabs(c.t[i].num), c.see(i, i + 2);
        else if (c.t[i].kind == Kind::Time && c.t[i].w == "1:00") secs = 60;
    if (!bit || c.verb({Do::Up}) || (secs <= 0 && !short_) || (c.verb({Do::Cut}) && !c.first(Kind::Platform) && !short_) || c.any({"principio", "final", "primeros", "ultimos"})) return c.restore(was), false;
    if (!needProject()) return true;
    secs = std::clamp(secs > 0 ? secs : 30.0, 3.0, 180.0);
    c.done();
    const std::string much = spoken(secs) + " segundos";
    std::vector<Option> o;
    for (const auto& [part, label] : {std::pair{"estribillo", "Del estribillo"}, {"verso", "De la estrofa"}, {"puente", "Del puente"}})
        for (const ProducerSection& x : ctx_.sections)
            if (producerNormalize(x.name) == part) o.push_back({label, "quiero un trozo de " + much + " del " + part + " para una historia"});
    o.push_back({"Desde el principio", "exporta del 0:00 al " + clock(secs)});
    return ask("¿De qué parte saco los " + much + "? También puedes decirme desde qué minuto: «exporta del 1:00 al 1:30».", o), true;
}

bool Reader::sections(Clause& c) {
    if (arrange(c) || lengthen(c) || shareBit(c)) return true;
    // "el coro va más alto que la estrofa": se queja del primero. "El estribillo más alto que la estrofa", lo pide
    if (const size_t than = c.find("que"); than > 1 && than + 1 < c.size() && c.has("mas") && (c.first(Kind::Loud) || c.first(Kind::Quiet)) && std::count_if(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Section; }) >= 2) {
        Clause a;
        a.set(std::vector<Token>(c.t.begin(), c.t.begin() + long(than)));
        if (a.first(Kind::Section)) {
            if (!needProject()) return true;
            const std::string where = sectionOf(a);
            const int sign = a.first(Kind::Loud) ? 1 : -1;
            const bool told = c.any({"va", "van", "esta", "suena", "queda", "se oye", "se escucha"}) && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.wish; });
            c.done();
            return where.empty() ? true : (sectionGain(where, {}, (told ? -sign : sign) * 1.5), true);
        }
    }
    // "quita la música al final", "los coros del final me sobran", "sube la voz al principio": en la última parte, o en la primera
    const bool rear = c.any({"al final", "en el final", "del final"}), front = !rear && c.any({"al principio", "en el principio", "del principio", "al comienzo", "del comienzo", "al inicio", "del inicio"});
    if (!c.first(Kind::Section) && !ctx_.sections.empty() && (rear || front) && (c.has("fuera") || c.verb({Do::Remove, Do::Mute, Do::Off, Do::Up, Do::Down, Do::Extra})) && !c.any({"fundido", "silencio", "de cada", "poco a poco", "solo", "sola", "hasta", "vaya", "vayan", "apagando", "bajando"}) && !c.first(Kind::Fx) && !c.first(Kind::Time) && !c.any({"segundos", "compases", "minuto", "segundo"})) {
        Strs ids;
        for (const Hit& h : hits(c)) {
            if (h.missing()) return missing(c, h.noun);
            if (!h.all) ids.insert(ids.end(), h.ids.begin(), h.ids.end());
        }
        if (!ids.empty()) {
            const Amount a = amount(c);
            const double much = a.has ? std::clamp(std::fabs(a.v), 0.5, 12.0) : 2, db = c.verb({Do::Up}) ? much : c.verb({Do::Down}) ? -much : -60;
            c.done();
            return sectionGain((rear ? ctx_.sections.back() : ctx_.sections.front()).name, ids, db), true;
        }
    }
    // "que pare todo y entre el coro": un silencio justo antes
    if (c.any({"pare todo", "pare la musica", "se pare todo", "calle todo", "se calle todo"}) && next() && (next()->verb({Do::Begin}) || next()->any({"entre", "entra", "entren"}))) {
        Clause to = *next();
        for (Token& x : to.t)
            if (x.w == "coro") x.kind = Kind::Section, x.val = "estribillo";
        if (to.first(Kind::Section)) {
            if (!needProject()) return true;
            std::string who;
            const std::string where = sectionOf(to, &who);
            ++i_, cl_[i_].done(), c.done();
            if (where.empty()) return true;
            step("section.drop_all", where, "Un tiempo de silencio justo antes " + joined("de", who));
            return act(Act::Kind::Other), true;
        }
    }
    // "los coros se comen la voz en el estribillo": bajan los que tapan, ahí
    if (const size_t v = size_t(std::find_if(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Mask; }) - c.t.begin()); v < c.size() && c.first(Kind::Section) && c.first(Kind::Section)->val != "partes") {
        Strs before, after;
        for (const Hit& h : hits(c))
            if (!h.all && !h.missing()) (h.from < v ? before : after).insert((h.from < v ? before : after).end(), h.ids.begin(), h.ids.end());
        if (v > 0 && (c.has("se me") || c.t[v - 1].w == "se") && (before.empty() != after.empty())) {
            if (!needProject()) return true;
            const std::string where = sectionOf(c);
            c.done();
            return where.empty() ? true : (sectionGain(where, before.empty() ? after : before, 2), true);
        }
        const bool turned = v > 0 && !before.empty() && !after.empty() && (c.t[v - 1].w == "la" || c.t[v - 1].w == "lo");
        if (const Strs blame = turned || before.empty() ? after : before; !blame.empty()) {
            if (!needProject()) return true;
            const std::string where = sectionOf(c);
            c.done();
            return where.empty() ? true : (sectionGain(where, blame, -2), true);
        }
    }
    if (c.verb({Do::Begin}) && c.any({"cantando", "rapeando", "con la voz", "con mi voz", "cantando ya", "ya cantando"}) && !c.first(Kind::Section) && !c.question && !ctx_.sections.empty() && !c.first(Kind::Time)) {
        const std::string first = ctx_.sections.front().name;
        c.done(), c.any({"directamente", "directo", "ya"});
        return ask("¿Quito lo que suena antes de la voz, o callo la música ahí?", {{"Quitar " + first, "quita " + first}, {"Callar la música en " + first, "calla la música en " + first}, {"Quitar el silencio del principio", "quita el silencio del principio"}}), true;
    }
    // "que empiece sin batería": callada en la primera parte
    if (c.verb({Do::Begin}) && c.has("sin") && !c.first(Kind::Section) && !ctx_.sections.empty()) {
        Strs ids;
        for (const Hit& h : hits(c))
            if (!h.all && !h.missing()) ids.insert(ids.end(), h.ids.begin(), h.ids.end());
        if (!ids.empty()) return c.done(), sectionGain(ctx_.sections.front().name, ids, -60), true;
    }
    if (const std::vector<char> was = c.seen(); byTime(c)) return true;
    else c.restore(was);
    // "que arranque solo con la guitarra y después entre todo", "al final que se quede la voz sola"
    if (const bool begins = c.verb({Do::Begin}) && c.any({"solo con", "con solo", "solo la", "solo el"}), ends = !c.first(Kind::Section) && (c.any({"al final", "el final"}) || (c.verb({Do::Finish}) && c.has("con"))) && c.any({"solo", "sola", "solos", "solas"}); (begins || ends) && !c.verb({Do::Up, Do::Down, Do::Export})) {
        Strs ids;
        for (const Hit& h : hits(c)) {
            if (h.missing()) return missing(c, h.noun);
            if (!h.all) ids.insert(ids.end(), h.ids.begin(), h.ids.end());
        }
        if (!ids.empty()) {
            if (!needProject()) return true;
            if (ctx_.sections.empty()) return c.done(), ask("Todavía no sé dónde empieza cada parte. Pon el cursor donde acaba y márcalo.", {{"Aquí empieza la estrofa", "marca aquí Verso"}, {"Aquí empieza el final", "marca aquí Final"}}), true;
            const std::string where = (begins ? ctx_.sections.front() : ctx_.sections.back()).name;
            std::string all;
            for (const std::string& id : ids) select(id), all += (all.empty() ? "" : "|") + id;
            if (c.first(Kind::Fx)) note("El " + fxName(c.first(Kind::Fx)->val) + " no lo pongo solo ahí: los efectos van en la pista entera.");
            while (next() && next()->size() <= 5 && (next()->any({"entre todo", "entra todo", "entren todos", "entre el resto", "entre lo demas", "todo lo demas", "se acabe", "se acaba", "se termine", "acabe", "termine"}) || next()->verb({Do::Finish}))) ++i_, cl_[i_].done();
            c.done();
            step("section.solo", all + " " + where, "Que en " + where + " suene solo " + name(ids[0]) + (ids.size() > 1 ? " y " + std::to_string(ids.size() - 1) + " más" : ""));
            return act(Act::Kind::Other, ids), true;
        }
    }
    if (snippet(c)) return true;
    const Token* s = c.first(Kind::Section);
    if (!s && c.has("el final") && !c.has("hasta") && hits(c).empty() && (c.verb({Do::Lengthen}) || c.has("mas largo")))   // "alarga el final"
        for (const ProducerSection& x : ctx_.sections)
            if (isSection(x.name, "final")) return c.done(), step("section.repeat", x.name, "Alargar el final: repetirlo a continuación"), act(Act::Kind::Other), true;
    const bool parts = (s && s->val == "partes") || c.any({"cada parte", "las partes"});
    if (!s && !ctx_.sections.empty() && c.verb({Do::Remove, Do::Cut, Do::Shorten}) && songOnly(c) && !c.first(Kind::Time) && c.any({"parte de en medio", "parte del medio", "parte de el medio", "parte central", "trozo de en medio", "trozo del medio", "pedazo de en medio", "pedazo del medio", "cacho de en medio", "cacho del medio"})) {   // "quita la parte de en medio": ¿cuál?
        std::vector<Option> o;
        for (const ProducerSection& x : ctx_.sections)
            if (o.size() < 7 && (ctx_.sections.size() < 3 || (&x != &ctx_.sections.front() && &x != &ctx_.sections.back()))) o.push_back({x.name + " (" + clock(x.from) + ")", "quita " + x.name});
        return c.done(), ask("¿Cuál quito? También puedes decirme de dónde a dónde: «quita del 1:00 al 1:20».", o), true;
    }
    if (c.any({"cambia el orden", "cambiar el orden", "cambiame el orden", "cambiale el orden", "otro orden"}) && !c.first(Kind::Track)) {   // y cómo lo quiere viene detrás
        c.done();
        if (next()) return true;
        return ask("Dime qué parte va antes: «pon el puente antes del estribillo», o «pon el estribillo al principio».", {{"Que empiece con el estribillo", "pon el estribillo al principio"}}), true;
    }
    if (!s && !parts) return false;
    if (c.any({"no llego", "no alcanzo"})) return false;   // "no llego al estribillo": va del tono
    if (c.verb({Do::Export, Do::Sing}) || c.first(Kind::Style)) return false;
    if (!needProject()) return true;
    // "que la guitarra entre en el segundo coro": callada hasta ahí
    if (!parts && c.any({"entre", "entren", "empiece", "empiecen", "arranque", "aparezca", "salga"}) && c.any({"en el", "en la", "desde el", "desde la", "a partir del", "al"}) && !c.first(Kind::Fx) && !c.first(Kind::Tone) && !c.first(Kind::Loud) && !c.first(Kind::Quiet) && !c.any({"mas", "menos", "poco a poco"})) {
        Strs ids;
        for (const Hit& h : hits(c)) {
            if (h.missing()) return missing(c, h.noun);
            if (!h.all) ids.insert(ids.end(), h.ids.begin(), h.ids.end());
        }
        if (!ids.empty()) {
            const std::string where = sectionOf(c);
            if (where.empty()) return true;
            const std::string one = where.substr(0, where.find('|'));
            std::string before;
            for (const ProducerSection& x : ctx_.sections) {
                if (x.name == one) break;
                before += (before.empty() ? "" : "|") + x.name;
            }
            if (before.empty()) return note("Ya entra al principio."), true;
            c.done();
            return sectionGain(before, ids, -60), true;
        }
    }
    // "pon el puente antes del segundo estribillo", "cambia de sitio el puente"
    if (const size_t k = std::min({c.find("antes de"), c.find("antes del"), c.find("despues de"), c.find("despues del")}); !parts && c.verb({Do::Add, Do::Move, Do::Change}) && hits(c).empty() && ((k > 1 && k < c.size()) || c.any({"de sitio", "de lugar"}))) {
        Clause a, b;
        a.set(std::vector<Token>(c.t.begin(), c.t.begin() + long(k < c.size() ? k : c.size()))), b.set(std::vector<Token>(c.t.begin() + long(std::min(k, c.size())), c.t.end()));
        if (a.first(Kind::Section) && (b.first(Kind::Section) || k == c.size())) {
            const std::string what = sectionOf(a), one = what.substr(0, what.find('|'));
            if (what.empty()) return true;
            const std::string to = k < c.size() ? sectionOf(b) : "", other = to.substr(0, to.find('|'));
            c.done();
            if (k == c.size()) {
                std::vector<Option> o;
                for (const ProducerSection& x : ctx_.sections)
                    if (x.name != one && o.size() < 6) o.push_back({"Antes de " + x.name, "pon " + one + " antes de " + x.name});
                return ask("¿Adónde llevo " + inQuotes(one) + "?", o), true;
            }
            if (other.empty()) return true;
            const bool after = c.t[k].w == "despues";
            step("section.move", one + (after ? "|despues|" : "|antes|") + other, "Llevar " + one + (after ? " después de " : " antes de ") + other);
            return act(Act::Kind::Other), true;
        }
    }
    if (!parts && c.any({"dure", "duren", "dura"}) && c.any({"la mitad", "mitad"})) {   // "haz que la intro dure la mitad"
        const std::string where = sectionOf(c);
        if (where.empty()) return true;
        const std::string one = where.substr(0, where.find('|'));
        c.done();
        step("section.halve", one, "Dejar " + one + " en la mitad y juntar lo de después");
        return act(Act::Kind::Other), true;
    }
    // "quita desde el puente hasta el final"
    if (!parts && c.verb({Do::Remove, Do::Cut}) && c.has("desde") && c.any({"hasta el final", "en adelante", "para adelante", "hasta el fin"}) && hits(c).empty()) {
        const std::string where = sectionOf(c);
        if (where.empty()) return true;
        for (const ProducerSection& x : ctx_.sections)
            if (x.name == where.substr(0, where.find('|'))) {
                c.done();
                step("song.cut", number(x.from) + " fin", "Quitar desde " + x.name + " (" + clock(x.from) + ") hasta el final");
                return act(Act::Kind::Other), true;
            }
    }
    if (!parts && c.any({"termine", "acabe", "terminar", "acabar"}) && c.any({"con el", "con la", "en el", "en la"}) && songOnly(c) && !c.first(Kind::Fx)) {   // "que termine con el estribillo"
        const std::string where = sectionOf(c);
        if (where.empty()) return true;
        const std::string one = where.substr(0, where.find('|'));
        c.done();
        step("section.copy", one, "Repetir " + one + " al final de la canción");
        return act(Act::Kind::Other), true;
    }
    // "pon un pedacito del coro al principio", "que empiece con el estribillo"
    if (!parts && ((c.any({"al principio", "al comienzo", "al inicio", "para empezar", "primero", "de primeras", "lo primero"}) && c.verb({Do::Add, Do::Duplicate, Do::Repeat, Do::Want})) || (c.verb({Do::Begin}) && c.any({"con el", "por el", "con un", "en el"}))) && songOnly(c) && !c.first(Kind::Quiet)) {
        const std::string where = sectionOf(c);
        if (where.empty()) return true;
        const std::string one = where.substr(0, where.find('|'));
        const bool bit = c.any({"pedazo", "cacho", "trozo", "parte", "poco", "poquito", "adelanto"});
        c.done();
        step("section.open", (bit ? "4 " : "0 ") + one, bit ? "Poner los primeros 4 compases de " + one + " al principio de la canción" : "Que la canción empiece con " + one);
        return act(Act::Kind::Other), true;
    }
    if (parts && c.verb({Do::Remove, Do::Cut, Do::Shorten}) && c.any({"la parte", "una parte", "esa parte", "alguna parte", "de en medio", "del medio"}) && hits(c).empty() && !ctx_.sections.empty() && !c.first(Kind::Time) && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Section && x.val != "partes"; })) {
        const bool middle = c.any({"en medio", "del medio", "de el medio", "del centro"}) && ctx_.sections.size() > 2;
        std::vector<Option> o;
        for (const ProducerSection& x : ctx_.sections)
            if (o.size() < 7 && !(middle && (&x == &ctx_.sections.front() || &x == &ctx_.sections.back()))) o.push_back({x.name + " (" + clock(x.from) + ")", "quita " + x.name});
        return c.done(), ask("¿Cuál quito? También puedes decirme de dónde a dónde: «quita del 1:00 al 1:20».", o), true;
    }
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
    if (wanted && c.any({"un", "una", "otro", "otra"}) && found.empty() && !c.any({"corte", "silencio", "pausa", "pausita", "paron", "stop", "parada", "break", "fundido", "que", "subida", "build up", "buildup", "crescendo"})) {
        if (changeMusic(c)) return true;
        std::string who = kPartName.count(kind) ? kPartName.at(kind) : kind;
        who[0] = char(std::toupper(static_cast<unsigned char>(who[0])));
        ask(who + " se monta por piezas. ¿Por dónde empiezo?", {{"Acordes y melodía", "hazme unos acordes y una melodía"}, {"Coros con tu voz", "hazme los coros con mi voz"}, {"La canción entera desde tu letra", "abre canción desde la letra"}});
        c.done();
        return true;
    }
    Strs ids;
    for (const Hit& h : found) {
        if (h.missing()) return missing(c, h.noun);
        if (!h.all) ids.insert(ids.end(), h.ids.begin(), h.ids.end());
    }
    // "los coros más altos en el estribillo | y en las estrofas que no suenen", "...y en el hook súbelos": siguen siendo los de antes
    if (const size_t k = size_t(s - c.t.data()); ids.empty() && found.empty() && k > 0 && (c.t[k - 1].w == "en" || (k > 1 && (c.t[k - 2].w == "en" || c.t[k - 2].w == "durante")) || (k > 2 && c.t[k - 3].w == "en"))) {
        const Strs before = !about_.empty() ? about_ : !lately().empty() ? lately().back().ids : Strs();
        const bool them = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.clitic.ends_with("lo") || x.clitic.ends_with("la") || x.clitic.ends_with("los") || x.clitic.ends_with("las") || x.clitic == "le" || x.clitic == "les" || (x.wish && (x.verb == Do::Sound || x.verb == Do::Hear || x.verb == Do::Back || x.verb == Do::Begin || x.verb == Do::Mute || x.verb == Do::Up || x.verb == Do::Down)); });
        if (them && !before.empty() && before[0][0] != '@') ids = before;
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
        act(Act::Kind::Other, {}, 0, command, arg), acts_.back().said = text;
        return true;
    };
    if (c.question || c.any({"donde", "cuando empieza", "cuanto dura"})) {
        for (const ProducerSection& x : ctx_.sections)
            if (("|" + where + "|").find("|" + x.name + "|") != std::string::npos) say(x.name + ": de " + clock(x.from) + " a " + clock(x.to) + " (" + number(std::round(x.to - x.from)) + " segundos).");
        c.done();
        return true;
    }
    if (loops(c)) {
        const bool plays = c.verb({Do::Add, Do::Play, Do::Hear}) && !c.verb({Do::Repeat});
        while (next() && next()->size() <= 5 && hits(*next()).empty() && next()->any({"ensayar", "practicar", "cantar", "aprendermela", "aprenderla"})) ++i_, cl_[i_].done();
        simple("section.loop", one, "Repetir " + one + " en bucle");
        if (plays && !c.any({"en bucle", "en loop", "el bucle", "el loop", "una y otra vez"})) step("transport.play", "", "Reproducir"), closed_ = r_.plan.steps.size();   // "ponme el estribillo dando vueltas": que suene
        return true;
    }
    // "pon otra vez el estribillo al final": repetido. "Pon un silencio al final del estribillo" es otra cosa
    if (const size_t end = std::min({c.find("al final"), c.find("para el final"), c.find("para cerrar"), c.find("para terminar"), c.find("para acabar")}); end < c.size() && ids.empty() && found.size() == size_t(std::count_if(found.begin(), found.end(), [](const Hit& h) { return h.all; })) && (c.verb({Do::Add, Do::Back, Do::Want}) || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.wish && x.verb == Do::Sound; })) && !c.any({"mas", "menos", "silencio", "corte", "fundido"}) && !c.first(Kind::Tone) && !c.first(Kind::Fx) &&
        !(end + 3 < c.size() && (c.t[end + 2].w == "del" || c.t[end + 2].w == "de") && size_t(s - c.t.data()) > end)) {
        c.done();
        return simple("section.copy", one, "Repetir " + one + " al final de la canción");
    }
    const bool before = c.any({"antes del", "antes de", "justo antes"}), cut = c.any({"corte", "silencio", "parada", "break", "pausa", "pausita", "paron", "parón", "stop"});
    if (before && !c.question && c.t[0].w == "para" && c.size() > 2) c.see(0, 1);   // "para la música antes del coro"
    if (before && c.any({"la musica", "la instrumental", "la base"}) && !c.has("solo")) ids.clear();   // un parón es de todo
    if (before && c.any({"respiracion", "respiraciones", "ruido", "ruidos", "clic", "clics", "eco", "saliva"})) return false;   // "quítame la respiración antes del estribillo"
    if (cut || (before && (c.t[0].w == "para" || c.verb({Do::Remove, Do::Mute, Do::Off, Do::Stop, Do::Cut})))) {
        double secs = 0;   // "un silencio de un segundo": justo eso
        for (size_t i = 0; i + 1 < c.size(); ++i)
            if (c.t[i].kind == Kind::Number && (c.t[i + 1].w == "segundo" || c.t[i + 1].w == "segundos")) secs = std::clamp(std::fabs(c.t[i].num), 0.1, 10.0), c.see(i, i + 2);
        if (secs > 0) {
            for (const ProducerSection& x : ctx_.sections)
                if (("|" + where + "|").find("|" + x.name + "|") != std::string::npos && x.from > 0) timeGain(ids, -60, std::max(0.0, x.from - secs), x.from);
            return true;
        }
        if (ids.size() > 3 && ids.size() + group("voces").size() >= tracks_.size()) ids.clear();   // "la música": todo
        c.any({"dramatica", "dramatico", "buena", "larga", "largo", "chico", "chiquito", "chiquitito", "pequeno", "pequenito", "corto", "cortito", "breve", "un momento", "un instante", "un segundo"});
        if (ids.empty()) step("section.drop_all", where, "Un tiempo de silencio justo antes " + joined("de", who));
        for (const std::string& id : ids) select(id), step("section.drop", where, "Un tiempo de silencio en " + name(id) + " justo antes " + joined("de", who));
        act(Act::Kind::Other, ids);
        if (next() && next()->size() <= 5 && hits(*next()).empty() && (next()->verb({Do::Hit, Do::Boom, Do::Begin}) || next()->any({"con fuerza", "con todo"}))) ++i_, cl_[i_].done(), sectionGain(where, {}, 1.5);   // "..., y luego que reviente"
        return true;
    }
    // "que acabe con el estribillo": se repite al final
    if (ids.empty() && c.any({"acabe con", "termine con", "acabar con", "terminar con", "acabe en", "termine en", "cierre con", "acabala con", "terminala con", "acabalo con"})) return simple("section.copy", one, "Que la canción acabe con " + one + ": repetirlo al final");
    if ((c.any({"larga", "largo"}) && !c.has("mas")) || c.any({"dura mucho", "dura demasiado", "dura un monton", "tarda mucho", "se hace eterna", "se hace eterno", "es eterna", "es eterno"})) return ask("¿Qué hago con " + who + "?", {{"Quitarle la mitad", "quita la mitad " + joined("de", who)}, {"Quitarla entera", "quita " + who}}), true;
    if (c.has("la mitad") && ids.empty() && !c.any({"volumen", "mas alto", "mas bajo"}) && c.verb({Do::Remove, Do::Cut, Do::Shorten, Do::Leave, Do::Make, Do::Add})) return simple("section.halve", one, "Dejar " + one + " en la mitad y juntar lo de después");
    if ((c.verb({Do::Shorten}) || c.any({"corta", "mas corta", "mas corto"})) && ids.empty() && !c.any({"se queda corta", "se me queda corta", "se queda corto", "se me queda corto", "se quedan cortas", "se quedan cortos", "se corta", "se cortan"})) return simple("section.halve", one, "Dejar " + one + " en la mitad y juntar lo de después");
    if (c.verb({Do::Lengthen}) || c.any({"mas larga", "mas largo"})) return simple("section.repeat", one, "Alargar " + one + ": repetirla a continuación");
    if (times > 1 && c.verb({Do::Add, Do::Want})) return simple("section.repeat", one, "Que " + one + " suene dos veces seguidas");   // "pon el estribillo dos veces"
    if (c.verb({Do::Repeat, Do::Duplicate}))
        for (; times > 1; --times) step("section.repeat", one, "Repetir " + one + " a continuación");
    if (c.verb({Do::Repeat, Do::Duplicate})) {
        const bool last = c.has("al final") || (c.has("final") && !c.any({"del final", "de el final"}));
        return simple(last ? "section.copy" : "section.repeat", one, "Repetir " + one + (last ? " al final de la canción" : " a continuación"));
    }
    // "el piano, solo en el coro", "que no suene en las estrofas, solo en el coro": callado en todo lo demás
    if (!ids.empty() && c.any({"solo en", "solo durante", "solo suene en", "solo suenen en", "solo se oiga en", "solo se oigan en", "solo se escuche en", "solo este en", "solo entre en", "solo toque en", "solo salga en"}) && !c.verb({Do::Up, Do::Down, Do::Soften, Do::Hit, Do::Remove, Do::Mute, Do::Off})) {
        std::string only = where;
        if (const size_t at = c.find("solo en"); at < c.size()) {
            Clause after;
            after.set(std::vector<Token>(c.t.begin() + long(at), c.t.end()));
            if (after.first(Kind::Section)) only = sectionOf(after);
        }
        const std::string rest = elsewhere(only);
        if (rest.empty()) return note("Ya suena solo ahí."), true;
        c.done();
        return sectionGain(rest, ids, -60), true;
    }
    if (!ids.empty() && c.has("no") && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Sound && x.wish; }) && !c.any({"tanto", "tan", "mas", "menos"})) return sectionGain(where, ids, -60), true;   // "que el piano no suene en las estrofas"
    if (!ids.empty() && c.any({"solo", "sola", "solos", "solas"}) && !c.verb({Do::Up, Do::Down, Do::Remove, Do::Mute})) {
        for (const std::string& id : ids) select(id);
        std::string all;
        for (const std::string& id : ids) all += (all.empty() ? "" : "|") + id;
        c.verb({Do::Leave, Do::Want, Do::Add, Do::Sound});
        step("section.solo", all + " " + where, "Que en " + one + " suene solo " + name(ids[0]) + (ids.size() > 1 ? " y " + std::to_string(ids.size() - 1) + " más" : ""));
        act(Act::Kind::Other, ids);
        return true;
    }
    const bool quiet = c.verb({Do::Remove, Do::Mute, Do::Off, Do::Extra}) || c.any({"sin", "fuera"}) || (!ids.empty() && (c.any({"no haya", "no hayan"}) || (c.verb({Do::Take}) && !c.has("mas") && std::any_of(c.t.begin() + 1, c.t.end(), [&](const Token& x) { const size_t k = size_t(&x - c.t.data()); return x.kind == Kind::Section && (c.t[k - 1].w == "del" || (k > 1 && c.t[k - 2].w == "de")); }))));
    if (quiet && ids.empty() && s > c.t.data() && ((s - 1)->w == "un" || (s - 1)->w == "una" || (s - 1)->w == "algun") && where.find('|') != std::string::npos) {   // "quítale un verso": ¿cuál?
        std::vector<Option> o;
        for (const ProducerSection& x : ctx_.sections)
            if (("|" + where + "|").find("|" + x.name + "|") != std::string::npos && o.size() < 6) o.push_back({x.name + " (" + clock(x.from) + ")", "quita " + x.name});
        return c.done(), ask("¿Cuál quito?", o), true;
    }
    const bool without = ids.empty() && c.any({"que no tenga", "que no lleve", "que no haya", "no quiero que tenga", "no quiero que lleve", "no quiero"}) && !level(c) && !c.first(Kind::Tone);   // "que no tenga intro"
    if (((quiet && ids.empty() && c.size() <= 5) || (without && c.size() <= 7)) && !c.any({"volumen", "db"})) {
        // Sin letra dentro, en una canción cantada se quita desde la canción: así se puede seguir cambiando.
        if (ctx_.song && (isSection(one, "intro") || isSection(one, "final"))) return step("song.change", isSection(one, "intro") ? "sin intro" : "sin final", isSection(one, "intro") ? "Que la canción no tenga intro" : "Que la canción acabe sin final"), act(Act::Kind::Music, {}, 0, "song.change"), true;
        return simple("section.delete", one, "Quitar " + one + " entera y juntar lo de después");
    }
    if (quiet && !ids.empty() && !amount(c).has) return sectionGain(where, ids, -60), true;
    // "que la intro empiece bajita y vaya subiendo", "que suba poco a poco hasta el coro": hasta ahí es la parte de antes
    const bool slowly = c.any({"poco a poco", "mas y mas"}), rises = c.any({"subiendo", "creciendo", "crezca", "crezcan", "una subida", "un crescendo", "un build up", "un buildup"}), falls = c.has("bajando") || (slowly && c.verb({Do::Down, Do::Soften}));
    if (slowly || rises || falls || (c.any({"empiece", "empieza"}) && c.first(Kind::Quiet))) {
        if (next() && next()->any({"subiendo", "suba", "poco a poco"})) ++i_, cl_[i_].done();
        const auto at = std::find_if(ctx_.sections.begin(), ctx_.sections.end(), [&](const ProducerSection& x) { return x.name == one; });
        const bool until = c.any({"hasta el", "hasta la", "hasta", "antes del", "antes de la", "antes de"}) && at != ctx_.sections.end() && at != ctx_.sections.begin();
        const std::string in = until ? std::prev(at)->name : one;
        c.done();
        if (!ids.empty()) return ask("Una sola pista todavía no la subo ni la bajo poco a poco: va con toda la canción.", {{"Con toda la canción", std::string(falls ? "que baje" : "que suba") + " poco a poco en " + in}, {(ids.size() == 1 ? "Solo " + name(ids[0]) : std::string("Solo eso")) + ", con menos volumen ahí", "baja " + (ids.size() == 1 ? name(ids[0]) : hits(c)[0].noun) + " en " + in}}), true;
        return simple("section.ramp", (falls ? "0 -12 " : "-12 0 ") + in, falls ? "Que " + in + " vaya bajando poco a poco (hasta -12 dB)" : "Que " + in + " empiece más bajo (-12 dB) y vaya subiendo");
    }
    if (c.verb({Do::Harsh}) && c.any({"oidos", "los oidos", "el oido", "la cabeza"})) return c.done(), sectionGain(where, ids, -2), true;   // "en el estribillo me duelen los oídos"
    const bool louder = c.any({"mas", "grande", "enorme"}) || (c.verb({Do::Add, Do::Make, Do::Want, Do::Lack}) && c.any({"onda", "sabor", "sazon", "flow", "swing", "salero", "rollo", "alegria", "emocion"})) || c.first(Kind::Tone) || c.first(Kind::Loud) || c.first(Kind::Quiet);
    if (c.has("algo") && c.verb({Do::Add, Do::Make, Do::Lack}) && ids.empty() && !c.first(Kind::Tone)) return c.done(), ask("¿Qué le pongo a " + who + "?", {{"Más fuerza", "sube " + who + " 2 dB"}, {"Más coros", "sube los coros en " + who}, {"Un silencio justo antes", "pon un silencio antes " + joined("de", who)}}), true;
    if (before && c.verb({Do::Add, Do::Make, Do::Want})) return c.done(), ask("Justo antes " + joined("de", who) + " puedo hacer esto:", {{"Un silencio, para que entre con más fuerza", "pon un silencio antes " + joined("de", who)}, {"Que la parte de antes vaya subiendo", "que suba poco a poco hasta " + who}}), true;   // "mete un redoble antes del coro"
    if (c.verb({Do::Go}) || (c.verb({Do::Add, Do::Back, Do::Play, Do::Hear, Do::Open}) && ids.empty() && !louder && c.size() <= 7 && !(c.has("me") && level(c)))) {
        simple("section.go", one, "Ir a " + one);
        if (c.has("desde") || c.verb({Do::Play, Do::Hear, Do::Add})) step("transport.play", "", "Reproducir"), closed_ = r_.plan.steps.size();   // "ponla desde el puente", "ponme el coro": que suene
        return true;
    }
    if (ids.empty() && c.has("me") && !lead().empty() && level(c) && c.verb({Do::Hear, Do::Clear})) ids = {lead()};   // "en el coro se me oye poco": a mí
    const int way = level(c) ? level(c) : c.first(Kind::Tone) ? 1 : c.verb({Do::Hit}) ? 1 : c.has("menos") ? -1 : 1;
    if (c.t[0].w == "desde" && c.size() <= 4 && ids.empty() && !louder) return simple("section.go", one, "Ir a " + one), step("transport.play", "", "Reproducir"), closed_ = r_.plan.steps.size(), true;   // "desde el coro"
    const bool asked = level(c) || c.first(Kind::Tone) || c.verb({Do::Hit, Do::Add, Do::Up, Do::Down, Do::Soften}) || louder;
    if (!asked) return r_.vague = !r_.ask && r_.plan.steps.empty(), ask("¿Qué hago con " + who + "?", {{"Ir ahí", "llévame " + joined("a", who)}, {"Darle más fuerza", "sube " + who + " 2 dB"}, {"Repetirla en bucle", "pon en bucle " + who}, {"Quitarla", "quita " + who}}), true;
    const Amount a = amount(c);
    sectionGain(where, ids, (c.verb({Do::Soften}) ? -1 : way) * (a.has ? std::clamp(std::fabs(a.v), 0.5, 12.0) : ids.empty() ? 1.5 : 2));
    return true;
}

// "Quita los primeros 10 segundos", "borra lo que hay después del minuto 3", "deja la canción en 2 minutos y medio", "quita del 1:00 al 1:20".
bool Reader::cut(Clause& c) {
    const bool drop = c.verb({Do::Remove, Do::Cut}), shorter = c.verb({Do::Shorten}) || c.any({"mas corta", "mas corto", "mas cortita", "dure menos", "duren menos"}), keep = c.verb({Do::Leave}) || c.any({"dure", "que dure"}) || (c.verb({Do::Want}) && c.any({"solo", "maximo", "como mucho"}) && c.any({"minuto", "minutos"}) && !c.verb({Do::Hear, Do::Play, Do::Record, Do::Sing}));
    if (c.any({"se corta", "se cortan", "se me corta"})) return false;   // "se corta de golpe al final": se queja
    const bool drags = c.any({"muy larga", "demasiado larga", "larguisima", "se hace larga", "se me hace larga"});
    if (!(drop || shorter || keep || drags) || !ctx_.hasProject || c.first(Kind::Section) || c.first(Kind::Fx) || c.has("fundido")) return false;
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
    // "déjala en dos y medio": si se habla de lo que dura, son minutos
    const bool long_ = c.any({"que dure", "dure"}) || (i_ > 0 && std::any_of(cl_.begin(), cl_.begin() + long(i_), [](const Clause& p) { return p.any({"dura", "minutos", "minuto", "larga", "largo", "duracion"}) || p.first(Kind::Time) != nullptr; }));
    if (at.empty() && (keep || shorter))
        for (size_t i = 1; i < c.size(); ++i)
            if (const Token& x = c.t[i]; x.kind == Kind::Number && !x.sign && x.num >= 0.5 && x.num <= 15 && (c.t[i - 1].w == "en" || c.t[i - 1].w == "a" || c.t[i - 1].w == "de" || c.t[i - 1].w == "dure") && (i + 1 == c.size() || c.t[i + 1].kind == Kind::Filler) && (long_ || x.num != std::floor(x.num))) at.push_back(x.num * 60), c.see(i, i + 1);
    if (ours && keep && at.size() == 1 && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Time; })) {   // la instrumental y la canción se rehacen a esa medida
        const std::string command = ctx_.song ? "song.change" : "beat.create", text = "que dure " + clock(at[0]);
        c.done();
        step(command, text, std::string("Que la ") + (ctx_.song ? "canción" : "instrumental") + " dure " + clock(at[0]));
        return act(Act::Kind::Music, {}, 0, command), acts_.back().said = text, true;
    }
    const auto take = [&](double from, double to, const std::string& text) {   // to < 0: hasta el final
        if (ctx_.seconds > 0 && from >= ctx_.seconds - 0.5) return ask("La canción dura " + clock(ctx_.seconds) + ": ahí ya no hay nada."), true;
        c.any({"lo que hay", "lo de", "lo que va", "todo", "en adelante", "de ahi", "de la cancion", "trozo", "el trozo", "parte"}), c.verb({Do::Other});
        c.any({"para adelante", "adelante", "en adelante", "hacia adelante"});
        step("song.cut", number(from) + (to < 0 ? " fin" : " " + number(to)), text);
        act(Act::Kind::Other);
        return true;
    };
    const bool toolong = (c.any({"muy larga", "demasiado larga", "larguisima", "muy largo", "demasiado largo", "se hace larga", "se hace largo", "se me hace larga"}) && (c.first(Kind::All) || (found.empty() && c.size() <= 5)) && !c.first(Kind::Section) && (!ownVerb(c) || c.any({"se hace larga", "se hace largo", "se me hace larga"}))) || (c.size() == 1 && c.t[0].verb == Do::Cut && (c.t[0].clitic == "la" || c.t[0].clitic == "lo"));
    if (at.empty()) {
        const bool end = c.any({"el final", "final"}), start = c.any({"el principio", "principio", "comienzo"});
        if (drop && (end || start) && !c.any({"silencio", "silencios", "hueco", "vacio", "lo que sobra"})) {
            c.done();
            const std::string where = end ? "final" : "principio";
            return ask("¿Qué le hago al " + where + "?", {{"Quitarle el silencio", "quita el silencio del " + where}, {end ? "Que se vaya apagando" : "Que entre poco a poco", "fundido al " + where}, {"Quitar 10 segundos", end ? "quita los últimos 10 segundos" : "quita los primeros 10 segundos"}}), true;
        }
        if ((!shorter && !toolong) || ours) return false;
        c.done();
        std::vector<Option> o = {{"Quitar el silencio del final", "quita el silencio del final"}};
        if (const double half = ctx_.seconds / 2; c.any({"la mitad", "mitad"}) && half > 5) o = {{"Dejarla en " + clock(half), "deja la canción en " + clock(half)}};
        for (const ProducerSection& s : ctx_.sections)
            if (o.size() < 4 && isSection(s.name, "verso")) o.insert(o.begin(), {"Quitar " + s.name, "quita " + s.name});
        if (!r_.ask) topic_ = "corta";
        return ask("¿Qué le quito? También puedes decirme cuánto: «déjala en 2 minutos y medio».", o), true;
    }
    if (at.size() >= 2 && drop && at[1] > at[0]) return take(at[0], at[1], "Quitar de " + clock(at[0]) + " a " + clock(at[1]) + " y juntar lo de después");
    if (at.size() != 1) return false;
    const double t = at[0];
    if (drop && c.any({"primeros", "primeras", "primer", "del principio", "de principio"})) return take(0, t, "Quitar los primeros " + spoken(t) + " segundos");
    if (drop && ctx_.seconds > 0 && c.any({"ultimos", "ultimas", "del final"})) return take(std::max(0.0, ctx_.seconds - t), -1, "Quitar los últimos " + spoken(t) + " segundos");
    if (drop && c.any({"antes del", "antes de", "hasta el", "hasta"})) return take(0, t, "Quitar todo lo de antes de " + clock(t));
    if (drop && c.any({"despues del", "despues de", "a partir del", "a partir de", "desde el", "desde", "pasado el"})) return take(t, -1, "Quitar todo lo que hay después de " + clock(t));
    const bool song = c.verb({Do::Cut}) && c.first(Kind::All) && c.any({"en", "a los"}) && !c.any({"en el", "en el minuto"}) && t >= 20;   // "corta la canción en 2 minutos": que dure eso
    if ((drop && !song) || ours || c.verb({Do::Go, Do::Move})) return false;   // "corta en el minuto 1": eso divide el clip
    return take(t, -1, "Dejar la canción en " + clock(t) + ": quitar lo que hay después");
}

// El principio y el final de la canción: fundidos y silencios que sobran.
bool Reader::edges(Clause& c) {
    // "hay un hueco feo en el 2:10": se oye y se pregunta si se cierra
    if (double at = 0; c.has("hay") && c.any({"hueco", "silencio", "vacio", "un trozo vacio", "una parte vacia"}) && moment(c, at)) {
        if (!needProject()) return true;
        c.done();
        return ask("¿Cierro el hueco de " + clock(at) + "? Óyelo antes, por si falta algo ahí.", {{"Oírlo", "ponla desde el " + clock(std::max(0.0, at - 3))}, {"Quitar 2 segundos ahí", "quita del " + clock(at) + " al " + clock(at + 2)}, {"Quitar 4 segundos", "quita del " + clock(at) + " al " + clock(at + 4)}}), true;
    }
    const bool plain = c.any({"fade", "fundido"}) && c.verb({Do::Make, Do::Add, Do::Want});   // "haz un fundido": al final, que es lo normal
    const bool soft = c.any({"entrada suave", "entrada lenta", "entrada gradual", "entrada progresiva", "entre suave", "entre despacio", "entrada poco a poco", "entre poco a poco", "entrar poco a poco", "entra poco a poco"});   // "entrada suave de 5 segundos"
    c.any({"al final", "el final", "final"});
    const bool dies = c.any({"se vaya apagando", "se vaya bajando", "se vaya yendo", "se vaya perdiendo", "se vaya acabando", "se vaya muriendo", "se apague poco a poco", "se desvanezca", "vaya desapareciendo", "vaya desvaneciendo"}) && std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return !x.noun() && x.kind != Kind::Section; });   // "que se vaya apagando": el final
    const bool end = dies || c.any({"final", "al final", "el final", "fin", "termine", "acabe", "termina", "acaba", "acabar", "terminar"}), start = soft || c.any({"principio", "al principio", "inicio", "comienzo", "empiece", "empezar"});
    if (c.any({"se corta muy de golpe", "se corta muy de repente", "se corta muy en seco", "se corta de golpe", "se corta de repente", "se corta en seco", "se corta al final", "corta de golpe"}) && !c.question && c.size() <= 8 && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun(); })) {   // "se corta de golpe": la canción, al acabar
        if (!needProject()) return true;
        c.done();
        step("song.fade_out", "4", "Que la canción se vaya apagando los últimos 4 segundos");
        return act(Act::Kind::Other), true;
    }
    if (!end && !start && !plain) return false;
    // "ponle un final": ¿cuál? "El final es muy brusco": que se apague
    if (end && !start && c.size() <= 6 && c.verb({Do::Add, Do::Make, Do::Want, Do::Lack}) && c.t.back().w == "final" && c.t[c.size() - 2].w != "el" && c.t[c.size() - 2].w != "al" && c.t[c.size() - 2].w != "del" && !c.first(Kind::Fx) && !c.first(Kind::Section) && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun(); })) {
        if (!needProject()) return true;
        c.done();
        std::vector<Option> o = {{"Que se vaya apagando", "que se vaya apagando"}, {"Que acabe en seco", "que acabe en seco"}};
        if (std::any_of(ctx_.sections.begin(), ctx_.sections.end(), [](const ProducerSection& x) { return producerNormalize(x.name).rfind("estrib", 0) == 0; })) o.push_back({"Repetir el estribillo", "repite el estribillo al final"});
        return ask("¿Cómo quieres que acabe?", o), true;
    }
    if (end && !start && !c.question && c.size() <= 7 && (c.any({"brusco", "brusca", "de repente", "muy seco", "muy cortado", "muy cortante", "muy abrupto", "abrupto"}) || (c.any({"se corta", "corta"}) && c.any({"de golpe"})))) {
        if (!needProject()) return true;
        c.done();
        step("song.fade_out", "4", "Que la canción se vaya apagando los últimos 4 segundos");
        return act(Act::Kind::Other), true;
    }
    const bool fade = soft || dies || c.verb({Do::Fade}) || c.any({"fade", "fundido", "fundidos", "apagando", "apagandose", "bajando", "vaya bajando", "bajandose", "apague", "poco a poco", "final suave", "final tranquilo", "acabe suave", "termine suave", "de golpe"});
    const bool blank = c.any({"lo que sobra al principio", "lo que sobra del principio", "lo que sobra delante", "lo que sobra al final", "lo que sobra del final", "lo que sobra detras", "sin nada", "en blanco", "sobra un cacho", "sobra un trozo", "sobra un pedazo", "sobra un rato", "sobran unos segundos"});   // "sobra un cacho al final, sin nada"
    const bool gap = blank || (c.any({"silencio", "silencios", "vacio", "hueco"}) && (c.verb({Do::Remove, Do::Cut, Do::Clean, Do::Extra}) || c.any({"muy largo", "largo", "sobra", "hay", "mucho"})));
    if (!fade && !gap) return false;
    if (!needProject()) return true;
    c.first(Kind::All), c.has("la musica");
    if (c.any({"de golpe", "en seco"}) && end) {
        if (!c.has("no") && (c.verb({Do::Want, Do::Make, Do::Leave}) || c.has("que"))) step("song.trim_end", "", "Que la canción acabe en seco, sin silencio al final");
        else step("song.fade_out", "4", "Que la canción se vaya apagando los últimos 4 segundos");
    } else if (gap) {
        c.verb({Do::Remove, Do::Cut, Do::Clean});
        if (next() && next()->size() <= 2 && next()->verb({Do::Remove, Do::Cut}) && !next()->t[0].clitic.empty()) ++i_, cl_[i_].done();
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
    if ((c.any({"no me gusta", "no me convence"}) || (c.verb({Do::Like}) && c.has("no") && next() && next()->any({"otro", "otra", "otros", "otras"}))) && next() && next()->verb({Do::Make, Do::Try, Do::Change})) return c.see(0, c.size()), true;   // la siguiente dice qué hacer
    // "quiero los hi hats más rápidos": una pieza suelta no cambia de velocidad; la batería entera, sí
    if (const Token* const piece = c.first(Kind::Track); piece && kPieces.count(piece->val) && (c.any({"rapido", "rapidos", "rapida", "rapidas", "redoble", "redobles", "metralleta", "lentos", "lentas"}) || c.verb({Do::Faster, Do::Slower})) && !c.any({"tempo"})) {
        if (!needProject()) return true;
        c.done();
        if (!ctx_.beat.empty() || ctx_.song) return ask("Una pieza suelta no la puedo acelerar. Sí hacerte otra batería, con más movimiento.", {{"Batería con más movimiento", "cambia la batería por una con más movimiento"}, {"Otra batería distinta", "otra batería"}}), true;
        return ask("Una pieza suelta no la puedo acelerar. Sí hacerte una batería nueva.", {{"Batería de trap", "hazme una batería de trap"}, {"Batería de reggaetón", "hazme una batería de reggaetón"}}), true;
    }
    const bool make = c.verb({Do::Make}), add = c.verb({Do::Add, Do::Want, Do::Try, Do::Lack}), change = c.verb({Do::Change}), other = c.any({"otra", "otro", "otras", "otros", "distinta", "distinto", "diferente", "nueva"}) || change || c.has("no me gusta");
    const bool some = c.any({"una", "unos", "unas", "otra", "otro", "otros", "otras", "algo", "ideas", "idea"}) || (c.has("un") && !c.any({"un poco", "un poquito", "un pelin", "un momento", "un toque"}));
    if (c.verb({Do::On, Do::Off, Do::Back, Do::Record}) || (c.any({"pista", "canal", "track", "pistas"}) && !c.first(Kind::Style)) || c.first(Kind::Fx) || c.first(Kind::Chain) || c.verb({Do::Up, Do::Down, Do::Mute, Do::Remove, Do::Open}) || c.first(Kind::Loud) || c.first(Kind::Quiet) || c.first(Kind::Section)) return false;
    if (!make && !add && !change && (c.any({"es", "son", "esta", "estan", "parece", "parecen", "hay", "queda", "quedo"}) || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return (x.verb == Do::Sound || x.verb == Do::Hear) && !x.wish; }))) return false;   // "el bajo es una bola": lo cuenta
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
    // "cambia la batería", y la que suena es un audio: no se puede cambiar por otra
    // Con la melodía, igual; salvo que la última la haya hecho yo: entonces, otra.
    const bool tune = parts.size() == 1 && parts[0] == "melody" && !make && (change || (c.verb({Do::Like}) && c.has("no"))) && !(!lately().empty() && lately().back().kind == Act::Kind::Compose);
    if ((change || tune) && !y && !dictated && parts.size() == 1 && (parts[0] == "drums" || parts[0] == "bass" || tune) && !c.first(Kind::Number)) {
        const std::string noun = tune ? "melodia" : parts[0] == "drums" ? "bateria" : "bajo", shown = tune ? "una melodía" : parts[0] == "drums" ? "una batería" : "un bajo";
        const Strs has = group(noun), beat = backing();
        const bool audio = !has.empty() && !track(has[0])->instrument;
        if (audio || (has.empty() && !beat.empty())) {
            const std::string n = audio ? track(has[0])->name : track(beat[0])->name;
            c.done();
            std::vector<Option> o = {{"Hacer " + shown + (parts[0] == "bass" ? " nuevo encima" : " nueva encima"), tune ? "hazme una melodía" : parts[0] == "drums" ? "hazme una batería de trap" : "hazme un bajo"}};
            if (audio) o.push_back({"Callar " + inQuotes(n), "silencia " + n});
            else if (!ctx_.web) o.push_back({"Separar " + inQuotes(n) + " en pistas", "separa las pistas de " + n});
            o.push_back({"Otra base entera", "hazme una instrumental"});
            return ask(audio ? inQuotes(n) + " es audio grabado: no lo puedo cambiar por otro. ¿Qué hago?" : (tune ? "La melodía va dentro de " : parts[0] == "drums" ? "La batería va dentro de " : "El bajo va dentro de ") + inQuotes(n) + (parts[0] == "bass" ? ": no lo puedo cambiar suelto. ¿Qué hago?" : ": no la puedo cambiar suelta. ¿Qué hago?"), o), true;
        }
    }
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
    if (kPieces.count(x.val)) {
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
    // Los que se piden a menudo y no hay: se dice, con lo que más se le parece.
    static const std::map<std::string, std::pair<const char*, std::vector<const char*>>> none = {{"saxo", {"saxofón", {"trompeta", "flauta"}}}, {"saxofon", {"saxofón", {"trompeta", "flauta"}}}, {"clarinete", {"clarinete", {"flauta", "trompeta"}}}, {"ukelele", {"ukelele", {"guitarra de nailon", "arpa"}}}, {"banjo", {"banjo", {"guitarra acústica", "requinto"}}}, {"armonica", {"armónica", {"acordeón", "flauta"}}}, {"gaita", {"gaita", {"flauta", "acordeón"}}}, {"bandoneon", {"bandoneón", {"acordeón", "cuerdas"}}}, {"sitar", {"sitar", {"guitarra de nailon", "arpa"}}}};
    for (const Token& x : c.t)
        if (const auto it = none.find(x.w); it != none.end() && (c.verb({Do::Add, Do::Want, Do::Make, Do::Lack}) || (&x != &c.t[0] && (&x - 1)->w == "un")) && !c.verb({Do::Up, Do::Down, Do::Remove, Do::Mute, Do::Open}) && group(x.w).empty()) {
            if (!needProject()) return true;
            const bool beat = !ctx_.beat.empty() || ctx_.song;
            std::vector<Option> o;
            for (const char* y : it->second.second) o.push_back({std::string("Con ") + y, (beat ? "añade " : "crea una pista de ") + std::string(y)});
            c.done();
            topic_ = "falta";
            return ask(std::string("No tengo ") + it->second.first + ". Lo que más se le parece:", o), true;
        }
    const std::vector<size_t> at = instrumentsIn(c);
    if (at.empty() || !c.verb({Do::Make, Do::Add, Do::Want}) || !c.any({"un", "una", "unas", "unos", "nueva", "nuevo", "otra", "otro"}) || c.first(Kind::Fx) || c.first(Kind::Tone) || c.first(Kind::Loud) || c.first(Kind::Quiet)) return false;
    if (!needProject()) return true;
    if (!ctx_.beat.empty() || ctx_.song) return false;   // se mete en la instrumental que hay
    const Token& x = c.t[at[0]];
    if (kPieces.count(x.val)) {   // "ponme unas palmas"
        c.done();
        return ask("Esa pieza suelta todavía no la hago: va dentro de una batería entera. ¿De qué estilo?", {{"Trap", "hazme una batería de trap"}, {"Reggaetón", "hazme una batería de reggaetón"}, {"Pop", "hazme una batería de pop"}}), true;
    }
    const std::string words = instrumentNamed(c, at[0]);
    if (words.empty()) return false;
    ask("¿Cómo lo quieres?", {{"Una pista de " + words + " para tocarla yo", "crea una pista de " + words}, {"Unos acordes ya hechos", "hazme unos acordes con " + words}, {"Una melodía ya hecha", "hazme una melodía con " + words}});
    return true;
}

}  // namespace surge::lang
