// El lector: parte la petición en trozos de una idea, sabe de qué pistas y de cuánto se habla, sigue la conversación y prueba las reglas en orden.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <tuple>
#include <utility>

#include "services/beat/beat.h"
#include "services/producer/language_internal.h"
#include "services/producer/mix_moves.h"
#include "services/producer/similar.h"

namespace surge::lang {

bool loops(const Clause& c) {
    bool yes = c.any({"bucle", "en bucle", "loop", "en loop", "una y otra vez", "dando vueltas", "sin parar", "en repeat", "en repeticion"});
    for (size_t i = 0; i < c.size(); ++i)
        if (c.t[i].verb == Do::Repeat && c.t[i].w.rfind("loop", 0) == 0) yes = true, c.see(i, i + 1);
    return yes;
}
bool ordinal(const std::string& w) {
    static const std::set<std::string> k = {"primer", "primera", "primero", "segundo", "segunda", "tercer", "tercera", "tercero", "cuarto", "cuarta", "ultimo", "ultima", "siguiente"};
    return k.count(w) > 0;
}
int person(const std::string& w) {
    static const std::set<std::string> she = {"mujer", "mujeres", "chica", "tia", "nena", "nina", "piba", "mina", "jeva", "jevita", "chava", "morra", "morrita", "muchacha", "senora", "hembra", "chama", "tipa", "girl", "chiquilla", "dama", "mami", "femenina"},
                                       he = {"hombre", "hombres", "chico", "tio", "man", "varon", "pibe", "tipo", "macho", "senor", "chavo", "morro", "vato", "bato", "muchacho", "chamo", "chabon", "caballero", "masculina", "masculino"};
    return she.count(w) ? 1 : he.count(w) ? -1 : 0;
}
const std::set<std::string>& callWords() {
    static const std::set<std::string> k = [] {
        const Strs v = splitWords(kCalls);
        std::set<std::string> s(v.begin(), v.end());
        s.insert({"oiga", "oigan", "mire", "miren", "vea", "fijese"});   // delante; en "que se oiga" son otra cosa
        return s;
    }();
    return k;
}

namespace {

using Set = std::set<std::string>;
using moves::fxName;

// Cuentan lo que pasa, no mandan nada: "no se oye", "me gusta", "quiero", "tapa la voz".
bool tells(Do d) {
    switch (d) {
        case Do::Sound: case Do::Hear: case Do::See: case Do::Clear: case Do::Lack: case Do::Extra: case Do::Mask: case Do::Annoy: case Do::Hit: case Do::Boom: case Do::Harsh: case Do::Shine: case Do::Clash:
        case Do::Like: case Do::Breathe: case Do::Sing: case Do::Want: case Do::Can: case Do::Other: case Do::Detune: case Do::Begin: case Do::Life: case Do::None: return true;
        default: return false;
    }
}
// Sin mirar no cambia lo que se pide: "ponle", "que suene", "la canción", "muy". Un "menos" o un "no" que nadie ha mirado, sí.
bool light(const Token& x) {
    if (x.verb != Do::None) {
        static const std::set<Do> k = {Do::Add, Do::Make, Do::Want, Do::Sound, Do::Hear, Do::Can, Do::Leave, Do::Other, Do::Begin, Do::See, Do::Tell, Do::Go, Do::Try, Do::Like};
        return k.count(x.verb) > 0;
    }
    static const Set when = {"ayer", "anteayer", "anoche", "hoy", "manana", "tarde", "noche", "lunes", "martes", "miercoles", "jueves", "viernes", "sabado", "domingo", "semana", "productor", "colega", "movil"};
    return when.count(x.w) > 0 || x.kind == Kind::Filler || x.kind == Kind::All || x.kind == Kind::Nice || x.kind == Kind::Poor || (x.kind == Kind::Degree && x.w != "menos") || x.w == "pista" || x.w == "pistas";
}
bool article(const std::string& w) { return w == "el" || w == "la" || w == "los" || w == "las"; }
// Cuánto, dicho con palabras: "a la mitad", "un poco".
const Set& muchWords() {
    static const Set k = {"mitad", "poco", "poquito", "mucho", "bastante", "pelin", "tope", "maximo", "minimo"};
    return k;
}

// Lo que solo mira, abre o suena. Una pregunta no puede hacer nada más, y no cuenta como un cambio.
bool looking(const ProducerStep& s) {
    static const char* const k[] = {"producer.listen", "producer.loudest", "vocal.analyze", "audio.", "view.", "voice.library", "voice.train", "voice.alone", "song.open", "project.where", "project.folder", "transport.", "section.go", "track.select", "media.links"};
    return std::any_of(std::begin(k), std::end(k), [&](const char* p) { return s.command.rfind(p, 0) == 0; });
}

// Solo nombra pistas: "los coros", "al beat y a la voz". Puede llevar cuánto detrás: "el coro 1 dB", "los dobles a la mitad".
bool bare(const Clause& c, bool number = false) {
    static const Set small = {"el", "la", "los", "las", "a", "al", "de", "del", "mi", "mis", "y", "tambien", "todas", "todos", "un", "db", "dbs", "decibelio", "decibelios"};
    bool any = false;
    for (const Token& x : c.t) {
        if (x.noun()) any = true;
        else if (!small.count(x.w) && !(number && (x.kind == Kind::Number || muchWords().count(x.w)))) return false;
    }
    return any;
}
// Solo dice dónde: "solo en el coro", "en el segundo estribillo".
bool placeOnly(const Clause& c) {
    bool part = false, in = false;
    for (const Token& x : c.t) {
        if ((x.kind == Kind::Section && x.val != "partes") || x.w == "coro") part = true;
        else if (x.w == "solo" || x.w == "en" || x.w == "durante") in = true;
        else if (x.verb != Do::None || !(x.kind == Kind::Filler || x.kind == Kind::Number || x.w == "cada" || ordinal(x.w))) return false;
    }
    return part && in;
}
bool sized(const Clause& c) {
    return std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Number || muchWords().count(x.w) > 0; });
}
bool talks(const std::vector<Token>& t) {
    return std::any_of(t.begin(), t.end(), [](const Token& x) {
        return (x.verb != Do::None && x.verb != Do::Want && x.verb != Do::Can) || x.kind == Kind::Loud || x.kind == Kind::Quiet || x.w == "esta" || x.w == "estan" || x.w == "quedo" || x.w == "salio" || x.w == "hay" || x.w == "no" || x.w == "tengo" || x.w == "tenemos" || x.w == "va" || x.w == "van" || x.w == "es" || x.w == "son" || x.w == "tiene" || x.w == "tienen";
    });
}
bool counts(const Clause& c) { return c.first(Kind::Number) != nullptr; }
const Token* lastWord(const Clause& c) {
    for (size_t i = c.size(); i-- > 0;)
        if (c.t[i].kind != Kind::Filler || c.t[i].verb != Do::None) return &c.t[i];
    return nullptr;
}
const Token* firstWord(const Clause& c) {
    for (const Token& x : c.t)
        if (x.kind != Kind::Filler || x.verb != Do::None) return &x;
    return nullptr;
}
bool thing(const Token& x) { return x.kind == Kind::Fx || x.kind == Kind::Compose || x.kind == Kind::Section; }

}  // namespace

// ---------------------------------------------------------------------------------------------------------------- Trozos

void Clause::set(std::vector<Token> tokens) {
    t = std::move(tokens);
    text_ = " ";
    pos_.clear();
    for (const Token& x : t) pos_.push_back(text_.size()), text_ += x.w + " ";
    seen_.assign(t.size(), 0);
}
size_t Clause::find(const char* phrase) const {
    const size_t p = text_.find(std::string(" ") + phrase + " ");
    return p == std::string::npos ? size() : size_t(std::upper_bound(pos_.begin(), pos_.end(), p + 1) - pos_.begin()) - 1;
}
void Clause::see(size_t from, size_t to) const {
    for (size_t i = from; i < std::min(to, size()); ++i) seen_[i] = 1;
}
void Clause::done() const {
    for (size_t i = 0; i < size(); ++i)
        if ((t[i].kind != Kind::None && t[i].kind != Kind::Plain) || t[i].verb != Do::None) seen_[i] = 1;
}
bool Clause::has(const char* phrase) const {
    const size_t i = find(phrase);
    if (i == size()) return false;
    see(i, i + size_t(std::count(phrase, phrase + std::string(phrase).size(), ' ')) + 1);
    return true;
}
bool Clause::any(std::initializer_list<const char*> phrases) const {
    bool yes = false;
    for (const char* p : phrases) yes = has(p) || yes;
    return yes;
}
bool Clause::verb(std::initializer_list<Do> what) const {
    bool yes = false;
    for (size_t i = 0; i < size(); ++i)
        if (t[i].verb != Do::None && std::find(what.begin(), what.end(), t[i].verb) != what.end()) see(i, i + 1), yes = true;
    return yes;
}
const Token* Clause::first(Kind k) const {
    for (size_t i = 0; i < size(); ++i)
        if (t[i].kind == k) return see(i, i + 1), &t[i];
    return nullptr;
}
const Token* Clause::first(Kind k, const char* val) const {
    for (size_t i = 0; i < size(); ++i)
        if (t[i].kind == k && t[i].val == val) return see(i, i + 1), &t[i];
    return nullptr;
}

std::vector<Clause> Reader::split(const std::vector<Token>& t) const {
    static const Set joins = {"y", "e", "luego", "despues", "pero", "ademas", "entonces", "aunque"};
    static const Set often = {"uf", "uff", "ay", "ah", "eh", "jaja", "jajaja", "mmm", "ahi", "primero", "oye", "mira", "bueno", "venga", "vale", "ok", "okey", "okay", "hey", "ey", "tio", "tia", "bro", "hermano", "porfa", "favor", "porfavor", "gracias", "hola", "pues",
                               "claro", "anda", "dale", "compa", "jefe", "parce", "wey", "guey", "loco", "crack", "mejor", "que", "papi", "hoy"};
    const auto opener = [](const std::string& w) { return often.count(w) > 0 || callWords().count(w) > 0; };
    static const Set linked = {"que", "no", "a", "al", "el", "la", "los", "las", "un", "una", "del", "para", "de", "si", "se", "me", "te", "le", "por", "sin", "y", "como"};   // detrás de esto no empieza otra orden
    std::vector<Clause> v;
    std::vector<Token> cur;
    std::string join;
    const auto naming = [&] {   // "una pista de voz llamada | Puente Final"
        const auto w = [&](size_t back) { return cur.size() >= back ? cur[cur.size() - back].w : std::string(); };
        if (w(1) == "nombre" && cur.size() == 2 && cur[0].order && (cur[0].clitic == "le" || cur[0].clitic == "mele") && cur[0].verb == Do::Add) return true;   // "ponle nombre calle 13"
        const bool phone = w(2) == "una" || w(2) == "la" || w(2) == "otra" || w(2) == "de";   // "una llamada de teléfono"
        const bool calls = cur.size() == 1 && (w(1) == "llamala" || w(1) == "llamalo" || w(1) == "llamale"), told = w(2) == "se" && w(1) == "llama" && cur.size() >= 3 && cur.size() <= 5 && std::any_of(cur.begin(), cur.end(), [](const Token& x) { return x.kind == Kind::All || x.w == "proyecto"; }) && cur[0].w != "como";
        return calls || told || ((w(1) == "llamada" || w(1) == "llamado") && !phone) || (w(2) == "se" && w(1) == "llame") || (w(2) == "de" && w(1) == "nombre") || (w(2) == "el" && w(1) == "nombre" && w(3) == "con");
    };
    const auto flush = [&](const std::string& with) {
        const bool that = cur.size() > 1 && cur[0].w == "que";   // "que suene más": ese "que" sí dice algo
        const bool rest = std::any_of(cur.begin(), cur.end(), [&](const Token& x) { return x.kind != Kind::Filler || x.verb != Do::None; });
        while (cur.size() > 1 && rest && opener(cur.front().w) && cur.front().verb == Do::None && !that) cur.erase(cur.begin());
        if (!cur.empty()) {
            Clause c;
            c.join = join;
            c.set(std::move(cur));
            v.push_back(std::move(c));
        }
        cur.clear();
        join = with;
    };
    // "haz que la voz | y el beat peguen": tras "que" aún no ha salido su verbo.
    const auto openThat = [&] {
        for (size_t i = cur.size(); i-- > 0;) {
            if (cur[i].w == "que") return cur.size() - i >= 2 && cur.size() - i <= 4;
            if (cur[i].verb != Do::None) return false;
        }
        return false;
    };
    for (size_t i = 0; i < t.size(); ++i) {
        const Token& x = t[i];
        if (x.w == "," && i + 2 < t.size() && (t[i + 1].w == "linea" || t[i + 1].w == "frase") && t[i + 2].kind == Kind::Number && std::any_of(cur.begin(), cur.end(), [](const Token& y) { return y.kind == Kind::Section; })) continue;   // "Estribillo, línea 2"
        if (x.kind == Kind::Comma) {
            const size_t n = v.size();
            flush(",");
            if (x.w == "?" && v.size() > n) v.back().question = true;
            continue;
        }
        // "entre el segundo 10 y el 15": de dónde a dónde, no dos peticiones
        const bool between = x.w == "y" && !cur.empty() && (cur.back().kind == Kind::Number || cur.back().kind == Kind::Time) && std::any_of(cur.begin(), cur.end(), [](const Token& y) { return y.w == "entre"; }) && i + 1 < t.size() && (t[i + 1].kind == Kind::Number || t[i + 1].kind == Kind::Time || (i + 2 < t.size() && article(t[i + 1].w) && (t[i + 2].kind == Kind::Number || t[i + 2].kind == Kind::Time || t[i + 2].w == "segundo" || t[i + 2].w == "minuto")));
        const bool twice = x.w == "y" && !cur.empty() && i + 1 < t.size() && ((cur.back().w == "una" && t[i + 1].w == "otra") || (cur.back().w == "mas" && t[i + 1].w == "mas") || (cur.back().w == "antes" && t[i + 1].w == "despues"));   // "una y otra vez", "más y más", "antes y después"
        // "entre la guitarra y la voz se pelean", "la diferencia entre WAV y MP3": las dos cosas van juntas
        const bool pair = x.w == "y" && !cur.empty() && i + 1 < t.size() && std::any_of(cur.begin(), cur.end(), [](const Token& y) { return y.w == "entre"; }) && std::none_of(std::find_if(cur.begin(), cur.end(), [](const Token& y) { return y.w == "entre"; }), cur.end(), [](const Token& y) { return y.verb != Do::None && !y.infinitive; }) && std::none_of(cur.begin(), cur.end(), [](const Token& y) { return y.w == "y"; }) && !t[i + 1].order;
        if (joins.count(x.w) && !between && !twice && !pair && x.verb == Do::None && !(x.w == "despues" && ((i + 1 < t.size() && (t[i + 1].w == "de" || t[i + 1].w == "del")) || (!cur.empty() && (cur.back().w == "de" || cur.back().w == "y" || cur.back().w == "entre" || cur.back().w == "entren" || cur.back().wish)))) && !(x.w == "y" && openThat())) {
            flush(x.w);
            continue;
        }
        if (x.w == "de" && cur.size() > 2 && cur.back().w == "nombre" && cur[cur.size() - 2].w == "el" && cur[cur.size() - 3].w == "con" && i + 1 < t.size() && t[i + 1].kind != Kind::Comma) continue;   // "con el nombre de la bandida"
        if (naming() && !(cur.size() == 2 && cur[1].w == "nombre" && cur[0].verb == Do::Add && (x.w == "a" || x.w == "al" || x.w == "para" || x.w == "tu" || x.w == "que" || x.w == "de" || x.w == "nuevo"))) {
            size_t to = i;
            while (to < t.size() && t[to].kind != Kind::Comma && t[to].w != "y" && !(to > i && (t[to].w == "al" || (t[to].w == "a" && to + 1 < t.size() && article(t[to + 1].w))))) ++to;
            if (to > i) {
                Token name = x;
                name.kind = Kind::Title;
                name.verb = Do::None;
                name.fixed = false;
                name.end = t[to - 1].end;
                name.val = said(name.at, name.end);
                name.raw = name.w = producerNormalize(name.val);
                cur.push_back(name);
                i = to - 1;
                continue;
            }
        }
        // "..., no sé si puedes nivelar eso": otra idea
        if (x.w == "no" && i + 2 < t.size() && t[i + 1].w == "se" && t[i + 2].w == "si" && std::any_of(cur.begin(), cur.end(), [](const Token& y) { return y.noun(); })) flush("");
        if (!cur.empty() && !linked.count(cur.back().w)) {
            const bool order = x.order && !tells(x.verb) && x.kind == Kind::None && talks(cur) && !(x.wish && openThat());   // "...se oye poco | súbela", y no "haz que la canción | acabe..."
            const bool track = x.noun() || (article(x.w) && i + 1 < t.size() && t[i + 1].noun());   // "la voz más alta | el beat más bajo"
            const Token& e = cur.back();
            const bool done = e.kind == Kind::Loud || e.kind == Kind::Quiet || e.kind == Kind::Number || e.w == "db" || e.w == "dbs" || e.w == "decibelios" || e.w == "izquierda" || e.w == "derecha" || e.w == "centro" || (e.w == "lados" && article(x.w)) || (e.kind == Kind::Tone && !e.val.empty() && e.val.back() != '=' && article(x.w));   // "la voz en el centro | la guitarra a la izquierda"; "la voz clara | el bajo fuerte"
            const bool named = std::any_of(cur.begin(), cur.end(), [](const Token& y) { return y.noun(); });
            const auto to = [&](size_t k) { return k < t.size() && (t[k].w == "a" || t[k].w == "al" || t[k].w == "en" || t[k].w == "para"); };   // "... a los coros"
            const bool other = x.kind == Kind::Fx && named && e.noun() && std::any_of(cur.begin(), cur.end(), [&](const Token& y) { return y.kind == Kind::Fx && y.val != x.val; }) && to(i + 1) && i + 2 < t.size() && (t[i + 2].noun() || (i + 3 < t.size() && t[i + 3].noun()));
            const bool lacks = (x.w == "le" || x.w == "me") && i + 1 < t.size() && (t[i + 1].verb == Do::Lack || t[i + 1].verb == Do::Extra) && !t[i + 1].infinitive && talks(cur) && !named;   // "eso está muy vacío | le falta sabor"
            if (other || lacks || order || (track && done && named && !(e.kind == Kind::Number && x.w == "voces"))) flush("");   // "coros a tres voces" es una sola cosa
        }
        cur.push_back(x);
    }
    flush("");

    // Lo que se partió por una "y" que solo une pistas o efectos vuelve a juntarse: "sube la voz y los coros 1 dB", "ponle eco y reverb a la voz".
    const auto glue = [&](size_t k, const char* with) {
        Token y;
        y.raw = y.w = with;
        y.kind = Kind::Filler;
        y.at = y.end = v[k + 1].t.front().at;
        std::vector<Token> all = v[k].t;
        if (*with) all.push_back(y);
        all.insert(all.end(), v[k + 1].t.begin(), v[k + 1].t.end());
        v[k].question = v[k].question || v[k + 1].question;
        v[k].set(std::move(all));
        v.erase(v.begin() + long(k) + 1);
    };
    for (size_t k = 0; k + 1 < v.size();) {
        const Clause &a = v[k], &b = v[k + 1];
        const bool list = b.join == "y" || b.join == "e" || b.join == ",";
        const Token *la = lastWord(a), *fb = firstWord(b);
        const bool subject = bare(a) && (!bare(b, true) || (sized(b) && !counts(b))) && (b.join == "y" || b.join == "e") && fb && fb->noun() && (k == 0 || a.join != "y") && (talks(b.t) || sized(b) || b.any({"mas", "menos", "muy", "fuera"})) && !counts(b);
        const bool words = sized(b) && !counts(b);   // "baja los coros y los dobles a la mitad": cuánto es para los dos, si solo se dice una vez
        const bool also = list && bare(b, true) && talks(a.t) && la && (la->noun() || !la->clitic.empty() || counts(a)) && !(words ? sized(a) || !a.verb({Do::Up, Do::Down, Do::Soften}) : counts(a) && counts(b));
        const bool where = (b.join == "pero" || b.join == "," || b.join.empty()) && placeOnly(b) && !placeOnly(a) && talks(a.t);             // "súbela, pero solo en el coro"
        const bool front = b.join == "," && placeOnly(a) && talks(b.t) && std::none_of(b.t.begin(), b.t.end(), [](const Token& x) { return x.kind == Kind::Section || x.w == "coro"; });   // "en el coro, súbela"
        const bool things = list && la && fb && thing(*la) && fb->kind == la->kind && !std::any_of(b.t.begin(), b.t.end(), [](const Token& x) { return x.verb != Do::None || x.w == "poco" || x.w == "poquito" || x.kind == Kind::Degree; });
        const bool adds = (b.join == "y" && b.size() == 1 && (b.t[0].kind == Kind::Common || b.t[0].kind == Kind::Nice) && b.t[0].verb == Do::None && la && (la->kind == Kind::Common || la->kind == Kind::Nice)) ||   // "limpia y profesional"
                          (b.join == "pero" && b.size() <= 3 && b.t[0].w != "no" && std::all_of(b.t.begin(), b.t.end(), [](const Token& x) { return x.verb == Do::None && (x.kind == Kind::Degree || x.kind == Kind::Filler || x.kind == Kind::Tone || x.kind == Kind::Common); }));   // "a los coros también, pero menos"
        const bool both = b.join == "y" && fb && (fb->noun() || fb->kind == Kind::Compose) && a.verb({Do::Join, Do::Export}) && std::none_of(b.t.begin(), b.t.end(), [](const Token& x) { return !tells(x.verb); });   // "junta la voz y los dobles en una sola pista"
        const bool alone = b.join == "y" && !b.question && a.has("solo") && la && la->noun() && fb && fb->noun() && std::none_of(b.t.begin(), b.t.end(), [](const Token& x) { return x.order || x.verb != Do::None; }) && std::any_of(b.t.begin(), b.t.end(), [](const Token& x) { return x.kind == Kind::Section; });   // "quiero solo voz y piano en el puente"
        const bool except = b.join == "pero" && b.t[0].w == "no" && b.size() <= 6 && fb && b.t.back().noun() && std::none_of(b.t.begin(), b.t.end(), [](const Token& x) { return x.verb != Do::None; });
        if (except) {   // "sube las voces, pero no los coros": menos esas. "Ponle eco a los coros, pero no a la voz": a la voz ya no se le ponía
            Strs mine, not_;
            bool all = false;
            for (const Hit& h : hits(a)) all = all || h.all, mine.insert(mine.end(), h.ids.begin(), h.ids.end());
            for (const Hit& h : hits(b)) not_.insert(not_.end(), h.ids.begin(), h.ids.end());
            if (!all && !mine.empty() && std::none_of(not_.begin(), not_.end(), [&](const std::string& id) { return std::find(mine.begin(), mine.end(), id) != mine.end(); })) v.erase(v.begin() + long(k) + 1);
            else glue(k, "menos");
        }
        else if (b.join == "," && b.size() > 1 && b.size() <= 6 && !b.question && (b.t[0].w == "como" || b.t[0].w == "tipo" || b.t[0].w == "estilo") && b.t[1].verb == Do::None && std::none_of(b.t.begin(), b.t.end(), [](const Token& x) { return x.order; }) && std::any_of(a.t.begin(), a.t.end(), [](const Token& x) { return x.order; })) glue(k, "");   // "ponme la voz más gruesa, como de hombre"
        else if (subject || also || things || adds || where || front || both || alone) {
            if (adds && b.join == "pero" && (b.t.back().w == "poca" || b.t.back().w == "poco" || b.t.back().w == "pocas" || b.t.back().w == "pocos")) v[k + 1].t.back().w = v[k + 1].t.back().raw = "poquito", v[k + 1].t.back().fixed = true;   // "ponle reverb, pero poca"
            glue(k, "y");
        }
        else ++k;
    }
    for (Clause& c : v) c.set();
    v.erase(std::unique(v.begin(), v.end(), [&](const Clause& a, const Clause& b) { return b.join == "," && a.size() == b.size() && b.size() <= 2 && std::equal(a.t.begin(), a.t.end(), b.t.begin(), [](const Token& x, const Token& y) { return x.w == y.w; }); }), v.end());   // "menos, menos"
    return v;
}

// -------------------------------------------------------------------------------------------------------------- Utilidades

bool chordName(std::string w) {
    static const std::set<std::string> romans = {"I", "II", "III", "IV", "V", "VI", "VII", "i", "ii", "iii", "iv", "v", "vi", "vii"}, kinds = {"", "m", "7", "m7", "maj7", "dim", "aug", "sus2", "sus4"};
    if (w.size() > 1 && w.back() == '7' && romans.count(w.substr(0, w.size() - 1))) w.pop_back();
    if (w.empty() || romans.count(w)) return !w.empty();
    return w[0] >= 'A' && w[0] <= 'G' && kinds.count(w.substr(w.size() > 1 && (w[1] == '#' || w[1] == 'b') ? 2 : 1)) > 0;
}
// "los acordes I, V, vi, IV", "de Am, F, C y G": son una sola cosa, no cuatro peticiones.
static std::string chordsTogether(const std::string& request) {
    if (request.size() > 300 || (request.find("corde") == std::string::npos && request.find("rogresi") == std::string::npos && request.find("ueda") == std::string::npos)) return request;
    std::string out, row, last;   // 'row': los acordes seguidos que van; 'last': lo que los separaba tal como estaba
    int n = 0;
    std::string raw;
    const auto close = [&] {
        out += n >= 3 ? row : raw;
        out += last;
        row.clear(), raw.clear(), last.clear(), n = 0;
    };
    for (size_t i = 0; i < request.size();) {
        size_t j = i;
        while (j < request.size() && !std::strchr(" ,-", request[j])) ++j;
        const std::string word = request.substr(i, j - i);
        size_t k = j;
        while (k < request.size() && std::strchr(" ,-", request[k])) ++k;
        const std::string gap = request.substr(j, k - j);
        if (chordName(word)) {
            raw += last + word;
            row += (n++ ? " " : "") + word;
            last = gap;
        } else if (word == "y" && n > 0) {
            last += word + gap;
        } else {
            close();
            out += word + gap;
        }
        i = k;
    }
    close();
    return out;
}

Reader::Reader(Talk& talk, const std::string& request, const ProducerContext& ctx, bool pending) : talk_(talk), text_(chordsTogether(request)), ctx_(ctx), pending_(pending && !talk.proposed_.empty()), tracks_(ctx.tracks) {}

void Reader::step(const std::string& command, const std::string& arg, const std::string& text) {
    std::vector<ProducerStep>& v = r_.plan.steps;
    if (command == "producer.listen" && !v.empty() && v.back().command == command && v.back().arg == arg) return;   // «escúchala y dime qué mejorarías»
    v.push_back({command, arg, text});
}
void Reader::select(const std::string& id) {
    if (id.empty() || id == "@master" || sel_ == id) return;
    step("track.select", id, "Elegir la pista " + name(id));
    sel_ = id;
}
void Reader::act(Act::Kind k, const Strs& ids, double value, const std::string& what, const std::string& how) {
    Act a;
    a.kind = k, a.ids = ids, a.value = value, a.what = what, a.how = how;
    for (const Act& x : acts_) a.from = std::max(a.from, x.from);
    if (!acts_.empty()) a.from = closed_;
    acts_.push_back(a);
    closed_ = r_.plan.steps.size();
    if (!ids.empty()) about_ = ids;
}
void Reader::ask(const std::string& text, std::vector<Option> options) {
    if (!r_.ask) r_.ask = Question{text, std::move(options)};
    else if (r_.ask->text != text) note(text);   // "borra todo y empezamos de cero": una pregunta, no dos veces la misma
    r_.sure = false;
}
void Reader::say(const std::string& text) { r_.plan.reply += (r_.plan.reply.empty() ? "" : "\n") + text; }
void Reader::doubt(const std::string& word) {
    if (std::find(r_.doubts.begin(), r_.doubts.end(), word) == r_.doubts.end()) r_.doubts.push_back(word);
}
void Reader::note(const std::string& text) {
    if (std::find(r_.plan.problems.begin(), r_.plan.problems.end(), text) == r_.plan.problems.end()) r_.plan.problems.push_back(text);
}
ProducerTrack* Reader::track(const std::string& id) {
    for (ProducerTrack& t : tracks_)
        if (t.id == id) return &t;
    return nullptr;
}
std::string Reader::name(const std::string& id) const {
    if (id == "@master") return "toda la mezcla";
    const ProducerTrack* t = track(id);
    return inQuotes(t ? t->name : id);
}
Strs Reader::byRole(std::initializer_list<TrackRole> roles) const {
    Strs v;
    for (TrackRole r : roles)
        for (const ProducerTrack& t : tracks_)
            if (t.role == r) v.push_back(t.id);
    return v;
}
Strs Reader::backing() const {
    Strs v = byRole({TrackRole::Instrumental});
    std::erase_if(v, [&](const std::string& id) { return track(id)->instrument; });
    return v;
}
bool Reader::vocal(const std::string& id) const {
    const ProducerTrack* t = track(id);
    return t && isVocalRole(t->role) && !t->instrument;
}
std::string Reader::lead() const {
    // La que se está mirando, si es una voz; si no, la principal.
    if (const ProducerTrack* s = track(ctx_.selectedTrack); s && s->role == TrackRole::LeadVocal && !s->instrument) return s->id;
    for (const ProducerTrack& t : tracks_)
        if (t.role == TrackRole::LeadVocal && !t.instrument) return t.id;
    for (const ProducerTrack& t : tracks_)
        if (vocal(t.id)) return t.id;
    return {};
}
bool Reader::needProject() {
    if (ctx_.hasProject) return true;
    std::vector<Option> o = starts();
    o.push_back({"Abrir una que ya tengo", "abre un proyecto"});
    if (!r_.ask) ask("No hay ninguna canción abierta. ¿Por dónde empezamos?", o);
    return false;
}
std::vector<Option> Reader::starts() { return {{"Importar audio", "importa un audio"}, {"Grabar mi voz", "quiero grabar mi voz"}, {"Hacer una instrumental", "hazme una instrumental"}, {"Canción desde mi letra", "abre canción desde la letra"}}; }
void Reader::startProject() {
    if (!ctx_.hasProject && r_.plan.steps.empty()) step("project.untitled", "", "Empezar una canción nueva");
}
bool Reader::askStyle(const std::string& text, std::vector<Option> options) {
    if (!r_.ask) topic_ = "estilo";
    return ask(text, std::move(options)), true;
}
const Clause* Reader::next(int n) const { return i_ + size_t(n) < cl_.size() ? &cl_[i_ + size_t(n)] : nullptr; }
bool Reader::ownVerb(const Clause& c) const {
    return std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return !tells(x.verb); });
}

std::string Reader::said(size_t from, size_t to) const {
    std::string s = text_.substr(std::min(from, text_.size()), to > from ? to - from : 0);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && (std::isspace(static_cast<unsigned char>(s.back())) || s.back() == ',' || s.back() == '.')) s.pop_back();
    return s;
}
// Con las palabras corregidas en su sitio.
std::string Reader::said(const Clause& c, size_t from, size_t to) const {
    std::string s;
    for (size_t i = from; i < std::min(to, c.size()); ++i) {
        const Token& x = c.t[i];
        if (i > from && c.t[i - 1].at == x.at && c.t[i - 1].end == x.end && !x.fixed) continue;
        const std::string w = x.fixed || x.at == x.end ? x.w : said(x.at, x.end);
        s += (s.empty() ? "" : " ") + w;
    }
    return s;
}

// ------------------------------------------------------------------------------------------------- De qué pistas se habla

// Las pistas de un nombre común: primero las que se llaman así, luego las que hacen ese papel.
Strs Reader::group(const std::string& n) const {
    Strs v;
    const auto add = [&](const std::string& id) {
        if (std::find(v.begin(), v.end(), id) == v.end()) v.push_back(id);
    };
    const auto called = [&](std::initializer_list<const char*> words, bool sound = false) {   // una palabra del nombre empieza así; con 'sound', también del instrumento: "Acordes · Guitarra de nailon"
        for (const ProducerTrack& t : tracks_) {
            const std::string s = " " + producerNormalize(sound ? t.name : t.name.substr(0, t.name.find(" · ")));
            for (const char* w : words)
                if (s.find(std::string(" ") + w) != std::string::npos) add(t.id);
        }
    };
    const auto exact = [&] {
        for (const ProducerTrack& t : tracks_)
            if (producerNormalize(t.name) == n) add(t.id);
    };
    const auto roles = [&](std::initializer_list<TrackRole> l) {
        for (const std::string& id : byRole(l)) add(id);
    };
    using enum TrackRole;
    exact();
    if (n == "voz") {
        if (const std::string id = lead(); !id.empty()) add(id);
    } else if (n == "voces") {
        for (const std::string& id : byRole({LeadVocal, SecondVocal, Doubles, Harmonies, Adlibs}))
            if (vocal(id)) add(id);
    } else if (n == "coros") {
        roles({Harmonies, SecondVocal});
        called({"coro"});
    } else if (n == "adlibs") {
        roles({Adlibs});
        called({"adorno"});
    } else if (n == "dobles") {
        roles({Doubles});
    } else if (n == "beat") {
        for (const std::string& id : backing()) add(id);
        if (v.empty())   // sin un archivo con la música, todo lo que no es voz
            for (const ProducerTrack& t : tracks_)
                if (!isVocalRole(t.role)) add(t.id);
    } else if (n == "bateria") {
        roles({Drums});
        called({"bater", "drum", "bombo", "caja", "charles", "percus"});
    } else if (n == "bajo") {
        roles({Bass});
        called({"bajo", "808", "bass"});
    } else if (n == "bombo") called({"bombo", "kick"});
    else if (n == "caja") called({"caja", "snare", "clap"});
    else if (n == "charles") called({"charl", "hat", "hihat", "plat"});
    else if (n == "palmas") called({"palma", "clap"});
    else if (n == "piano") called({"piano", "tecl", "keys", "rhodes"}, true);
    else if (n == "guitarra") called({"guitar", "requinto", "docerola"}, true);
    else if (n == "sinte") called({"sint", "synth", "pad", "colchon", "lead", "supersierra", "pulsado"}, true);
    else if (n == "cuerdas") called({"cuerd", "viol", "string", "pizzicato"}, true);
    else if (n == "vientos") called({"trompet", "trombon", "metal", "saxo", "viento", "tuba", "charcheta"}, true);
    else if (n == "ambiente") roles({Ambience}), called({"ambiente"});
    else if (n == "melody") called({"melod"});
    else if (n == "chords") called({"acorde"});
    else if (n.size() >= 3) called({(n.size() > 5 && n.back() == 's' ? n.substr(0, n.size() - 1) : n).c_str()}, true);   // "campanas", "arpa", "acordeon"
    return v;
}

std::vector<Hit> Reader::hits(const Clause& c) const {
    std::vector<Hit> v;
    const auto w = [&](size_t i) { return i < c.size() ? c.t[i].w : std::string(); };
    size_t end = c.size();
    // Lo que sirve para comparar no es a quien se le hace: "más alta que el beat", "por delante de la guitarra", "con tanto beat".
    static const Set over = {"delante", "encima", "detras", "debajo"};
    bool sort = false;   // "más", "igual", "la misma"
    for (size_t i = 0; i < c.size(); ++i) {
        const std::string& x = c.t[i].w;
        if (x == "mas" || x == "menos" || x == "igual" || x == "misma" || x == "mismo" || x == "mismos" || x == "mismas") sort = true;
        if (i > 0 && ((x == "que" && sort && i + 1 < c.size() && !std::any_of(c.t.begin() + long(i), c.t.end(), [](const Token& y) { return y.verb != Do::None; })) || (x == "como" && i + 1 < c.size() && article(w(i + 1))))) {
            end = i;
            break;
        }
    }
    for (size_t i = 0; i < end; ++i) {
        const Token& x = c.t[i];
        const std::string prev = i ? w(i - 1) : "";
        if (x.w == "sin" && (w(i + 1) == "tocar" || w(i + 1) == "mover" || w(i + 1) == "cambiar")) {   // "sube la voz sin tocar el beat"
            end = i;
            break;
        }
        if (prev == "con" && (x.w == "tanto" || x.w == "tanta" || x.w == "tantos")) {
            end = i;
            break;
        }
        if ((x.w == "comparada" || x.w == "comparado" || ((x.w == "vez" || x.w == "lugar") && prev == "en")) && i > 0) {   // "flojita comparada con las de Spotify", "en vez de la guitarra"
            end = i;
            break;
        }
        if (over.count(x.w) && i + 1 < end && (w(i + 1) == "de" || w(i + 1) == "del" || c.t[i + 1].noun())) {
            end = i;
            break;
        }
        if (i >= 2 && prev == "de" && c.t[i - 2].kind == Kind::Chain) continue;   // "cadena de voz"
        if (x.val == "voz" && w(i + 1) == "de" && i + 2 < end && c.t[i + 2].kind == Kind::Tone && std::any_of(c.t.begin() + long(i) + 3, c.t.begin() + long(end), [](const Token& y) { return y.noun(); })) {   // "voz de ardilla en los dobles": es de los dobles
            c.see(i, i + 1);
            continue;
        }
        if (x.kind == Kind::Track && x.val == "voz" && w(i + 1) == "de" && i + 2 < end) {   // "la voz de los coros": los coros
            const Token& y = c.t[i + (article(w(i + 2)) && i + 3 < end ? 3 : 2)];
            if (y.kind == Kind::Track && (y.val == "coros" || y.val == "dobles" || y.val == "adlibs")) {
                c.see(i, i + 1);
                continue;
            }
        }
        Hit h;
        h.from = i, h.to = i + 1;
        const bool plural = prev == "los" || prev == "las" || prev == "todas" || prev == "todos" || (x.w.size() > 3 && x.w.back() == 's' && x.w != "charles");
        if (x.kind == Kind::Name) {
            h.ids = {x.val};
            h.noun = x.w;
        } else if (x.kind == Kind::Track || x.kind == Kind::Compose || x.kind == Kind::Instrument) {
            h.noun = x.val;
            h.ids = group(x.val);
            if (x.kind == Kind::Compose && h.ids.empty()) continue;   // no hay pista de melodía: se habla de hacer una
            static const Set one = {"voz", "beat", "bajo", "bombo", "caja"};
            const bool band = x.val == "beat" && backing().empty();   // la música son varias pistas
            if (h.ids.size() > 1 && !plural && !band && one.count(x.val)) {
                const auto chosen = std::find(h.ids.begin(), h.ids.end(), ctx_.selectedTrack);
                h.ids = {chosen != h.ids.end() ? *chosen : h.ids[0]};
            }
        } else if (x.kind == Kind::All && w(i + 1) == "lo" && w(i + 2) == "que") {   // "a todo lo que da": cuánto, no a quién
            c.see(i, i + 3);
            continue;
        } else if (x.kind == Kind::All && x.w != "salida") {
            h.all = true;
            h.noun = x.w;
        } else if ((x.w == "todas" || x.w == "todos") && (i + 1 == c.size() || w(i + 1) == "pistas" || (w(i + 1) == "las" && w(i + 2) == "pistas"))) {
            for (const ProducerTrack& t : tracks_) h.ids.push_back(t.id);
            h.noun = "pistas";
            h.to = i + (i + 1 == c.size() ? 1 : w(i + 1) == "pistas" ? 2 : 3);
        } else if (x.w == "ultima" && w(i + 1) == "pista" && !tracks_.empty()) {
            h.ids = {tracks_.back().id};
            h.noun = "pista";
            h.to = i + 2;
        } else if ((x.w == "esta" || x.w == "esa") && w(i + 1) == "pista" && track(ctx_.selectedTrack)) {
            h.ids = {ctx_.selectedTrack};
            h.noun = "pista";
            h.to = i + 2;
        } else {
            continue;
        }
        c.see(h.from, h.to);
        v.push_back(h);
        i = h.to - 1;
    }
    c.see(end, end < c.size() ? c.size() : end);
    return v;
}

// Lo que el proyecto no tiene. Se pregunta, con salidas de verdad: un bombo suele ir dentro del beat.
bool Reader::missing(const Clause& c, const std::string& noun) {
    if (!ctx_.beat.empty() && changeMusic(c, true)) return true;   // "quítale los hats": es cosa de la instrumental
    if (noun == "adlibs" && c.verb({Do::Add, Do::Make, Do::Want, Do::Lack}) && !c.verb({Do::Up, Do::Down}) && !c.first(Kind::Fx)) {
        c.done();
        return ask("Los ad-libs son tu voz: hay que grabarlos. Te preparo su pista y los sueltas en los huecos.", {{"Crear la pista «Adlibs»", "crea una pista de voz para los adlibs"}, {"Hacer coros con mi voz", "hazme coros con mi voz"}}), true;
    }
    static const std::map<std::string, const char*> band = {{"bombo", "graves"}, {"bajo", "graves"}, {"charles", "agudos"}, {"caja", "agudos"}, {"palmas", "agudos"}, {"piano", "medios"}, {"guitarra", "medios"}, {"sinte", "medios"}, {"bateria", ""}, {"cuerdas", "medios"}, {"vientos", "medios"}, {"flauta", "agudos"}, {"campanas", "agudos"}};
    static const std::map<std::string, const char*> shown = {{"bateria", "batería"}, {"sinte", "sintetizador"}};
    const std::string called = shown.count(noun) ? shown.at(noun) : noun;
    const Strs beat = backing();
    std::vector<Option> o;
    const Token* const part = c.first(Kind::Section);
    if (!beat.empty() && part && part->val != "partes" && (c.verb({Do::Remove, Do::Mute, Do::Off, Do::Down}) || c.any({"no tenga", "no lleve", "no haya", "no suene", "sin"}))) {   // "quita el bombo en la intro"
        const std::string b = track(beat[0])->name, in = " en " + said(c, size_t(part - c.t.data()), size_t(part - c.t.data()) + 1);
        o = {{"Bajar " + inQuotes(b) + " ahí", "baja " + b + in}, {"Callar " + inQuotes(b) + " ahí", "calla " + b + in}};
        if (c.any({"antes del", "antes de", "justo antes"})) o = {{"Un silencio justo antes", std::string("pon un silencio antes ") + (part->val == "intro" ? "de la " : "del ") + in.substr(4)}};
        if (!ctx_.web) o.push_back({"Separar " + inQuotes(b) + " en pistas", "separa las pistas de " + b});
        return ask("No hay una pista de " + called + ": suena dentro de " + inQuotes(b) + ". ¿Qué hago?", o), true;
    }
    if (beat.empty() && (!ctx_.beat.empty() || ctx_.song) && band.count(noun)) {
        const bool drum = noun == "bombo" || noun == "caja" || noun == "charles" || noun == "palmas" || noun == "bateria";
        if (!drum) o.push_back({"Sí, que tenga " + called, "añade " + called});
        ask("En esta instrumental no hay " + called + (drum ? "." : ". ¿Lo meto?"), o);
        return true;
    }
    if (!beat.empty() && band.count(noun)) {
        const std::string b = track(beat[0])->name, zone = band.at(noun);
        const bool up = level(c) > 0 || c.verb({Do::Up, Do::Add, Do::Lack}) || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.wish && (x.verb == Do::Hit || x.verb == Do::Boom || x.verb == Do::Hear || x.verb == Do::Sound); }) || c.has("mas") || (c.has("no") && c.verb({Do::Hit, Do::Boom, Do::Hear, Do::Sound}));   // "el bombo no pega": le falta
        if (noun == "bateria") o.push_back({std::string(up ? "Más" : "Menos") + " pegada en " + inQuotes(b), std::string(up ? "más" : "menos") + " pegada en " + b});
        if (!zone.empty()) o.push_back({std::string(up ? "Subir" : "Bajar") + " los " + zone + " de " + inQuotes(b), std::string(up ? "sube" : "baja") + " los " + zone + " de " + b + " 2 dB"});
        if (!ctx_.web) o.push_back({"Separar " + inQuotes(b) + " en pistas", "separa las pistas de " + b});
        ask("No hay una pista de " + called + ": suena dentro de " + inQuotes(b) + ". ¿Qué hago?", o);
        return true;
    }
    if (tracks_.empty()) ask("La canción está vacía. ¿Por dónde empezamos?", starts());
    else r_.vague = !r_.ask && r_.plan.steps.empty(), ask("No encuentro ninguna pista de " + inQuotes(called) + ". ¿A cuál te refieres?", which(c, noun));
    return true;
}

std::vector<Option> Reader::which(const Clause& c, const std::string& noun) {
    size_t at = c.size();
    for (size_t i = 0; i < c.size(); ++i)
        if (!noun.empty() && (c.t[i].val == noun || said(c.t[i].at, c.t[i].end) == noun)) at = i;
    std::vector<Option> o;
    const std::string before = said(c, 0, at) + (noun.empty() ? " en la pista " : " "), after = at + 1 < c.size() ? " " + said(c, at + 1, c.size()) : "";
    for (const ProducerTrack& t : tracks_)
        if (o.size() < 12) o.push_back({t.name, before + t.name + after});
    blank_ = before + "\x01" + after;   // por si se contesta con el nombre: "la guitarra"
    return o;
}

// Las pistas a las que se les hace algo. Si no se nombra ninguna: la que se acaba de nombrar, la voz ('Voice') o la elegida. false: se ha preguntado.
bool Reader::targets(const Clause& c, Strs& ids, Aim aim, bool whole) {
    ids.clear();
    const std::vector<Hit> found = hits(c);
    size_t out = c.size(), when = c.find("cuando");   // "todas menos la voz"; "el beat satura cuando entra el bajo"
    c.has("cuando");
    for (size_t i = 1; i + 1 < c.size(); ++i)
        if ((c.t[i].w == "menos" && (article(c.t[i + 1].w) || c.t[i + 1].noun() || c.t[i + 1].w == "no" || ((c.t[i + 1].w == "al" || c.t[i + 1].w == "a") && !found.empty() && found[0].all))) || c.t[i].w == "excepto" || c.t[i].w == "salvo") {
            if (!found.empty() && found[0].from < i) out = i, c.see(i, i + 1);
            break;
        }
    Strs drop;
    bool named = false, all = false;
    for (const Hit& h : found) {
        if (h.from > when && (named || all)) continue;
        if (h.missing()) return missing(c, h.noun), false;
        if (h.from > out) drop.insert(drop.end(), h.ids.begin(), h.ids.end()), spared_ = drop;
        else if (h.all) all = true;
        else
            for (const std::string& id : h.ids)
                if (named = true; std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
    }
    if (all && !named) {
        if (aim == Aim::Voice && !whole && drop.empty() && !lead().empty()) return ids = {lead()}, true;   // "desafino en toda la canción"
        if (!drop.empty())
            for (const ProducerTrack& t : tracks_) ids.push_back(t.id);
        else if (whole) return ids = {"@master"}, true;
        else
            for (const ProducerTrack& t : tracks_) ids.push_back(t.id);
    }
    std::erase_if(ids, [&](const std::string& id) { return std::find(drop.begin(), drop.end(), id) != drop.end(); });
    if (!ids.empty()) return true;
    // "sube el theremin": un nombre que no es de nada.
    for (size_t i = 0; i + 1 < c.size(); ++i)
        if (article(c.t[i].w) || c.t[i].w == "al" || c.t[i].w == "del")
            if (const Token& x = c.t[i + 1]; (x.kind == Kind::None || (x.kind == Kind::Plain && i > 0 && c.t[i - 1].order && !tells(c.t[i - 1].verb))) && x.verb == Do::None && x.w.size() >= 4) return missing(c, said(x.at, x.end)), false;
    if (!about_.empty()) return ids = about_, true;
    const std::string voice = lead();
    if (aim == Aim::Voice && !voice.empty()) {
        ids = {vocal(picked()) ? picked() : voice};
        return true;
    }
    if (track(picked())) return ids = {picked()}, true;
    if (tracks_.empty()) ask("La canción está vacía. ¿Por dónde empezamos?", starts());
    else ask("¿En qué pista?", which(c, {}));
    return false;
}

Amount Reader::amount(const Clause& c) const {
    static const Set other = {"bpm", "bits", "bit", "minuto", "minutos", "segundo", "segundos", "compas", "compases", "tono", "tonos", "semitono", "semitonos", "veces", "copias", "pistas", "tempo", "hercios", "hz", "khz", "frase", "frases", "linea", "lineas", "verso", "versos", "estrofa", "toma", "tomas", "parte", "partes", "version", "versiones"};
    Amount a;
    const auto w = [&](size_t i) { return i < c.size() ? c.t[i].w : std::string(); };
    for (size_t i = 0; i < c.size(); ++i) {
        const Token& x = c.t[i];
        if (x.kind == Kind::Number && x.num >= 2 && i + 1 < c.size() && c.t[i + 1].kind == Kind::Track && c.t[i + 1].w.back() == 's' && c.t[i + 1].w != "bajos") continue;   // "dos beats": cuántos, no cuánto
        if (x.kind != Kind::Number || other.count(w(i + 1)) || w(i + 1) == "voces" || (i && other.count(w(i - 1)))) continue;
        if (i >= 2 && !x.sign && w(i - 1) == "el" && w(i - 2) == "hasta" && !measureWord(w(i + 1)) && std::any_of(c.t.begin(), c.t.begin() + long(i), [](const Token& y) { return y.kind == Kind::Time || y.w == "segundo" || y.w == "minuto" || y.w == "compas"; })) continue;   // "en el segundo 50 baja todo hasta el 55"
        size_t k = i;   // "del segundo 10 al 20": el 20 también es un momento
        while (k > 0 && (w(k - 1) == "al" || w(k - 1) == "hasta" || w(k - 1) == "el" || w(k - 1) == "y")) --k;
        if (k < i && k > 0 && (c.t[k - 1].kind == Kind::Time || (c.t[k - 1].kind == Kind::Number && k > 1 && measureWord(w(k - 2)) && other.count(w(k - 2))))) continue;
        const std::string prev = i ? w(i - 1) : "";
        c.see(i, i + (measureWord(w(i + 1)) ? 2 : 1));
        a.has = true;
        a.v = std::fabs(x.num);
        const bool more = w(i + 1) == "mas" || w(i + 2) == "mas" || w(i + 1) == "menos";
        if ((((prev == "a" || prev == "en" || prev == "hasta") && !(i >= 2 && w(i - 2) == "pan")) && !more) || (x.sign && !c.verb({Do::Up, Do::Down}))) a.absolute = true, a.v = x.num;
        return a;
    }
    const auto word = [&](std::initializer_list<const char*> l, double v) {
        if (!a.has && c.any(l)) a.has = a.word = true, a.v = v;
    };
    word({"la mitad", "mitad", "el doble", "al doble"}, 6);
    word({"casi nada", "al minimo"}, 6);
    const auto bit = [&](const char* w2) { const size_t k = c.find(w2); return k < c.size() && w(k + 2) != "de" && w(k + 2) != "del" && w(k + 2) != "al"; };   // "un cacho", y no "un cacho del final"
    if (!a.has && (bit("un cacho") || bit("un pedazo"))) c.any({"un cacho", "un pedazo"}), a.has = a.word = true, a.v = 1;
    word({"un pelin", "pelin", "pizca", "poquitin", "pellizco", "una pizca", "un pelo"}, 0.5);
    word({"un poco", "un poquito", "poquito", "poquita", "ligeramente", "algo mas", "algo menos", "otro poco", "puntito", "tantito", "toque", "un toque", "un chin", "algo", "suavemente"}, 1);
    word({"bastante"}, 3);
    word({"mucho", "mucha", "muchisimo", "monton", "a tope", "un monton", "burda", "full"}, 4);
    word({"casi no", "casi ni"}, 6);
    return a;
}

// ---------------------------------------------------------------------------------------------------------- La conversación

// "Bajos" son los graves o lo que suena flojo. "Ponle más bajos", "que tenga más bajo", "le faltan bajos" piden graves; "los coros más bajos", "ponlos más
// bajos" y "suenan muy bajos", menos volumen. Con otra pista delante ("más bajos al beat"), son los graves de esa.
void Reader::lows(std::vector<Token>& t) const {
    static const Set much = {"mas", "menos", "mucho", "muchos", "tanto", "tantos", "demasiado", "demasiados", "bastante", "bastantes", "pocos", "algo"}, has = {"tenga", "tengan", "tiene", "tienen", "lleve", "lleva", "necesita", "necesitan", "con", "sin", "hay", "haya"},
                     are = {"estan", "esten", "suenan", "suenen", "van", "vayan", "quedan", "queden", "oyen", "oigan", "escuchan", "escuchen", "son", "sean", "ponlos", "ponlas", "dejalos", "hazlos"};
    const auto ends = [&](size_t k) { return t[k].kind == Kind::Comma || t[k].w == "y" || t[k].w == "pero"; };
    for (size_t i = 0; i < t.size(); ++i) {
        Token& x = t[i];
        if (x.kind == Kind::Tone && x.val == "dureza+!" && x.w == "duro") {
            size_t from = i, to = i + 1;
            while (from > 0 && !ends(from - 1)) --from;
            while (to < t.size() && !ends(to)) ++to;
            const auto any = [&](const std::function<bool(const Token&)>& f) { return std::any_of(t.begin() + long(from), t.begin() + long(to), f); };
            const Token* who = nullptr;
            for (size_t k = from; k < to; ++k)
                if (t[k].noun() && !who) who = &t[k];
            const std::string prev = i ? t[i - 1].w : "";
            const bool grade = prev == "muy" || prev == "tan" || prev == "demasiado" || prev == "super" || x.raw.rfind("durisim", 0) == 0, tells_ = any([](const Token& y) { return y.w == "esta" || y.w == "estan" || y.w == "va" || y.w == "van" || ((y.verb == Do::Sound || y.verb == Do::Hear) && !y.wish); });
            if (who && !any([](const Token& y) { return y.verb == Do::Hit || y.verb == Do::Boom || y.kind == Kind::Fx; }) && (who->val == "beat" ? grade && tells_ : grade || tells_ || prev == "mas")) x.kind = Kind::Loud, x.val.clear();
            continue;
        }
        // "que el beat parta": con fuerza. "Que lo parta en trozos", no
        if (x.verb == Do::Slice && x.wish && x.w.rfind("part", 0) == 0 && std::none_of(t.begin() + long(i), t.end(), [](const Token& y) { return y.w == "en" || y.w == "por" || y.w == "trozos" || y.w == "golpes"; })) x.verb = Do::Hit;
        if ((x.w != "bajo" && x.w != "bajos") || x.kind == Kind::Name) continue;
        const std::string prev = i ? t[i - 1].w : "", next = i + 1 < t.size() ? t[i + 1].w : "";
        size_t from = i, to = i + 1;
        while (from > 0 && !ends(from - 1)) --from;
        while (to < t.size() && !ends(to)) ++to;
        const bool many = x.w == "bajos", graded = much.count(prev) > 0;
        const Token* const verb = i > size_t(graded) ? &t[i - 1 - size_t(graded)] : nullptr;   // lo que lleva delante
        const bool takes = many && verb && (verb->verb == Do::Remove || verb->verb == Do::Down) && verb == &t[i - 1];   // "quítale bajos"
        const bool gives = verb && (((verb->verb == Do::Add || verb->verb == Do::Up) && (verb->clitic.ends_with("le") || verb->clitic.ends_with("les") || (many && !verb->clitic.ends_with("s")))) || verb->verb == Do::Want || verb->verb == Do::Lack || verb->verb == Do::Extra || has.count(verb->w));
        size_t other = t.size();
        bool stands = false;   // habla de otra cosa que suena bajo
        for (size_t k = from; k < to; ++k) {
            if (k == i) continue;
            const Token& y = t[k];
            if (y.noun() || y.kind == Kind::All) {
                other = k;
                stands = stands || (many && k < i && y.w.back() == 's' && y.w != "charles");
            }
            stands = stands || (many && are.count(y.w)) || (many && k < i && y.w == "los" && k + 1 != i) || y.w == "volumen" || y.w == "tono" || y.w == "tonos" || y.w == "semitono" || y.w == "semitonos";
        }
        const bool heard = next == "que" && i + 2 < t.size() && t[i + 2].w == "no";   // "más bajo, que no se oye"
        const bool sings = other < t.size() && !many && (t[other].val == "voz" || t[other].val == "voces" || t[other].val == "coros" || t[other].val == "dobles");   // "ponle más bajo a la voz": menos volumen
        const bool low = !stands && !sings && (many ? graded || gives : (gives && (graded || (verb == &t[i - 1] && verb->verb != Do::Want))) || (graded && prev == "mas" && (heard || next == "al" || next == "ala")));
        const bool eats = many && other < t.size() && prev == "los" && (std::any_of(t.begin() + long(from), t.begin() + long(i), [](const Token& y) { return y.verb == Do::Up || y.verb == Do::Down || y.verb == Do::Remove; }));   // "súbele los bajos al beat"
        if (!low && !eats && !takes) continue;
        const bool bass = !group("bajo").empty(), band = other < t.size() && (t[other].val == "beat" || t[other].kind == Kind::All) && backing().empty();   // la música son varias pistas: sus graves son los del bajo
        const bool excess = takes || (graded && prev != "mas" && prev != "menos" && prev != "algo" && !(verb && (verb->verb == Do::Add || verb->verb == Do::Want || verb->verb == Do::Lack)));   // "tiene muchos bajos"
        if (bass && !excess && (other == t.size() || band)) {
            x.kind = Kind::Track, x.val = "bajo";
            if (band) t[other].kind = Kind::Filler, t[other].val.clear();
        } else {
            x.kind = Kind::Tone, x.val = "graves=";
        }
        x.verb = Do::None;
    }
}

// Lo que se dice con rodeos, con las palabras de siempre: "qué vaina es un compresor", "antes de que caiga el coro", "cuando llegue al 1:20", "súbela, mi amor".
void Reader::tidy(std::vector<Token>& t) const {
    static const Set what = {"vaina", "cosa", "carajo", "diablos", "diablo", "demonios", "rayos", "cono", "narices", "leches", "mierda", "chingados", "huevada", "onda", "coso"}, is = {"es", "son", "hace", "significa", "sirve", "era"}, near = {"arma", "alma", "amor", "vida", "rey", "reina", "cielo", "corazon", "hermano", "hermana", "pana", "llave", "loco", "sangre", "gente", "nino", "nina", "bro", "compa", "socio", "negro", "negra", "gordo", "gorda", "viejo", "brother", "king", "parcero", "santa", "hijo", "hija", "herma"},
                     tied = {"para", "a", "de", "con", "por", "y", "es", "sin", "en"};
    const auto w = [&](size_t i) { return i < t.size() ? t[i].w : std::string(); };
    const auto word = [&](size_t i, const char* x) { t[i].raw = t[i].w = x, t[i].verb = Do::None, t[i].kind = Kind::Filler, t[i].val.clear(), t[i].clitic.clear(), t[i].order = t[i].wish = t[i].infinitive = false, t[i].fixed = true; };
    const auto erase = [&](size_t a, size_t b) { t.erase(t.begin() + long(a), t.begin() + long(std::min(b, t.size()))); };
    const auto part = [&](size_t i) { return i < t.size() && ((t[i].kind == Kind::Section && t[i].val != "partes") || t[i].w == "coro" || t[i].w == "final"); };
    // "sácale la intro", "sácale el final": quitarla
    for (size_t i = 0; i + 1 < t.size(); ++i)
        if ((t[i].w == "sacale" || t[i].w == "sacarle" || t[i].w == "sacame") && (part(i + 1) || (i + 2 < t.size() && article(t[i + 1].w) && part(i + 2)))) t[i].raw = t[i].w = "quitale", t[i].verb = Do::Remove, t[i].kind = Kind::None, t[i].clitic = "le", t[i].order = true, t[i].wish = t[i].infinitive = false, t[i].fixed = true;
    // "cuádramela con el ritmo": con la música, no con la batería
    if (std::any_of(t.begin(), t.end(), [](const Token& x) { return x.verb == Do::Align; }))
        for (size_t i = 2; i < t.size(); ++i)
            if (t[i].w == "ritmo" && ((t[i - 1].w == "el" && t[i - 2].w == "con") || t[i - 1].w == "al")) t[i].raw = t[i].w = "beat", t[i].kind = Kind::Track, t[i].val = "beat", t[i].fixed = true;
    const auto comes = [&](size_t i) {   // "entre", "llegue", "caiga": empieza
        if (i >= t.size()) return false;
        const Token& x = t[i];
        const auto root = [&](const char* p) { return x.w.rfind(p, 0) == 0; };
        return x.verb == Do::Begin || x.verb == Do::Sound || root("lleg") || root("veng") || root("vien") || root("caig") || root("cae") || root("salg") || root("sale") || root("rompa") || root("rompe") || root("revient") || root("explot") || root("explo");
    };
    // "sube la voz punto baja el beat", "sube la voz coma y baja el beat": lo ha dictado
    for (size_t i = 1; i < t.size(); ++i)
        if ((w(i) == "coma" || w(i) == "punto") && t[i].raw == w(i) && t[i - 1].kind != Kind::Number && w(i - 1) != "medio" && w(i - 1) != "un" && w(i - 1) != "el" && w(i - 1) != "la" && w(i - 1) != "que" && w(i - 1) != "se" && (i + 1 == t.size() || t[i + 1].kind == Kind::Comma || (t[i + 1].order && !tells(t[i + 1].verb)) || w(i + 1) == "y" || w(i + 1) == "pero" || w(i + 1) == "luego" || w(i + 1) == "despues"))
            t[i].raw = t[i].w = ",", t[i].kind = Kind::Comma, t[i].verb = Do::None, t[i].order = t[i].wish = false, t[i].clitic.clear(), t[i].val.clear();
    static const Set cuss = {"joder", "cono", "puta", "puto", "putas", "putos", "maldita", "maldito", "malditas", "malditos", "pinche", "pinches", "jodida", "jodido", "jodidas", "jodidos", "carajo", "hostia", "hostias", "ostia", "ostias", "condenada", "condenado", "bendita", "bendito", "dichosa", "dichoso", "punetera", "punetero", "fucking", "fokin", "fuckin", "fakin", "leche", "mierda", "verga"}, held = {"una", "un", "la", "el", "de", "a", "al", "es", "que", "es", "son", "como"};
    for (size_t i = 0; i < t.size() && t.size() > 1; ++i)   // "la puta voz", "joder, sube el beat"
        if (cuss.count(w(i)) && (i == 0 || t[i - 1].kind == Kind::Comma || (i + 1 < t.size() && (t[i + 1].noun() || t[i + 1].kind == Kind::All || t[i + 1].kind == Kind::Fx || cuss.count(w(i + 1)))) || ((i + 1 == t.size() || t[i + 1].kind == Kind::Comma) && !held.count(w(i - 1))))) erase(i, i + 1), --i;
    const bool asked = std::any_of(t.begin(), t.end(), [](const Token& x) { return x.w == "?"; });
    // "la melodía de la voz", "la guía", "el sinte ese que suena a la vez que mi voz": la pista que toca lo que se canta
    if (!ctx_.guide.empty()) {
        static const Set tune = {"melodia", "sinte", "sintetizador", "flauta", "piano", "pitido", "sonido", "instrumento", "teclado", "musiquita", "notas", "eso"};
        const auto guide = [&](size_t i, size_t to) {
            erase(i + 1, to);
            t[i].raw = t[i].w = "melodia", t[i].kind = Kind::Name, t[i].val = ctx_.guide, t[i].verb = Do::None, t[i].order = t[i].wish = t[i].infinitive = false, t[i].clitic.clear();
        };
        for (size_t i = 0; i < t.size(); ++i) {
            if (w(i) == "guia" && i > 0 && (article(w(i - 1)) || w(i - 1) == "mi")) {
                guide(i, i + 1);
            } else if (w(i) == "melodia" && (w(i + 1) == "guia" || w(i + 1) == "principal")) {
                guide(i, i + 2);
            } else if (w(i) == "melodia" && w(i + 1) == "de" && w(i + 2) == "guia") {
                guide(i, i + 3);
            } else if (w(i) == "melodia" && w(i + 1) == "de" && ((w(i + 2) == "la" && w(i + 3) == "voz") || (w(i + 2) == "mi" && w(i + 3) == "voz"))) {
                guide(i, i + 4);
            } else if (tune.count(w(i))) {
                size_t end = i + 1;
                while (end < t.size() && t[end].kind != Kind::Comma) ++end;
                std::string rest = " ";
                for (size_t k = i + 1; k < end; ++k) rest += w(k) + " ";
                const auto has = [&](const char* x) { return rest.find(x) != std::string::npos; };
                if (has(" que ") && (has(" mi voz ") || has(" yo ") || has(" canto ") || has(" cantando ")) && (has(" a la vez ") || has(" al mismo tiempo ") || has(" lo mismo ") || has(" igual ") || has(" encima ") || has(" me sigue ") || has(" me dobla ") || has(" mis notas "))) guide(i, end);
            }
        }
    }
    for (size_t i = 0; i < t.size(); ++i) {
        const bool fresh = i == 0 || t[i - 1].kind == Kind::Comma || t[i - 1].kind == Kind::Filler;
        // Lo que se dice antes de decirlo: "te cuento", "una pregunta", "lo que pasa es que...", "mi productor me dijo que..."
        size_t before = i;
        while (before > 0 && t[before - 1].kind == Kind::Filler && t[before - 1].verb == Do::None && callWords().count(w(before - 1))) --before;   // "a ver, te cuento"
        if (before == 0 || t[before - 1].kind == Kind::Comma || w(before - 1) == "y" || w(before - 1) == "pero") {
            static const std::vector<Strs> heads = {{"te", "cuento"}, {"te", "explico"}, {"te", "comento"}, {"una", "pregunta"}, {"una", "duda"}, {"una", "consulta"}, {"tengo", "una", "duda"}, {"tengo", "una", "pregunta"}, {"lo", "que", "pasa", "es", "que"}, {"es", "que", "pasa", "que"}, {"pasa", "que"}, {"resulta", "que"}, {"la", "cosa", "es", "que"}, {"el", "caso", "es", "que"}, {"el", "tema", "es", "que"}, {"el", "problema", "es", "que"}, {"la", "verdad", "es", "que"}, {"pues", "nada", "que"}, {"pues", "nada"}};
            bool cut = false;
            for (const Strs& h : heads) {
                bool same = i + h.size() < t.size();
                for (size_t k = 0; k < h.size() && same; ++k) same = w(i + k) == h[k];
                if (!same) continue;
                size_t to = i + h.size();
                while (to < t.size() && t[to].kind == Kind::Comma && t[to].w != "?") ++to;
                erase(i, to), cut = true;
                break;
            }
            if (!cut)   // "mi productor me dijo que le bajara 2 dB": lo que importa es lo que le dijo
                for (size_t k = i + 1; k + 2 < t.size() && k < i + 6 && t[k].kind != Kind::Comma; ++k)
                    if ((w(k) == "dijo" || w(k) == "dice" || w(k) == "dicen" || w(k) == "dijeron" || w(k) == "opina" || w(k) == "comenta" || w(k) == "pide" || w(k) == "pidio" || w(k) == "recomendo" || w(k) == "recomienda") && w(k + 1) == "que" && !std::any_of(t.begin() + long(i), t.begin() + long(k), [](const Token& x) { return x.noun() || x.w == "que" || x.w == "donde" || x.w == "lo" || x.w == "no" || x.w == "letra" || x.w == "cancion"; })) {
                        erase(i, k + 2), cut = true;
                        break;
                    }
            if (cut) {
                --i;
                continue;
            }
        }
        // "suena muy lejos, así que ponla más cerca", "y que luego entre todo"
        if (i > 1 && ((w(i) == "asi" && w(i + 1) == "que") || (w(i) == "por" && w(i + 1) == "eso") || (w(i) == "por" && w(i + 1) == "lo" && w(i + 2) == "que")) && i + 2 < t.size() && w(i - 1) != "no" && w(i - 1) != "es" && w(i - 1) != "y" && !(w(i) == "asi" && (w(i - 1) == "algo" || w(i - 1) == "un" || w(i - 1) == "una"))) {
            const size_t n = w(i) == "por" && w(i + 1) == "lo" ? 3 : 2;
            t[i].raw = t[i].w = ",", t[i].kind = Kind::Comma, t[i].verb = Do::None, t[i].order = t[i].wish = false;
            erase(i + 1, i + n);
            continue;
        }
        if (w(i) == "que" && (w(i + 1) == "luego" || w(i + 1) == "despues" || w(i + 1) == "entonces") && i > 0 && (w(i - 1) == "y" || t[i - 1].kind == Kind::Comma) && i + 2 < t.size()) {
            erase(i, i + 1), --i;
            continue;
        }
        // "la voz no se oye por culpa del beat", "con el beat no se oye la voz": el beat la tapa
        if (w(i) == "no" && (w(i + 1) == "se" || w(i + 1) == "oigo" || w(i + 1) == "escucho" || w(i + 1) == "me")) {
            size_t v = i + 1;
            while (v < t.size() && (w(v) == "se" || w(v) == "me" || w(v) == "la" || w(v) == "lo")) ++v;
            if (v < t.size() && (t[v].verb == Do::Hear || t[v].verb == Do::Clear) && !t[v].wish) {
                const auto noun = [&](size_t from, size_t& end) {   // "(el) beat": dónde acaba, o nada
                    size_t k = from;
                    while (k < t.size() && (article(w(k)) || w(k) == "mi")) ++k;
                    if (k >= t.size() || !t[k].noun()) return false;
                    return end = k + 1, true;
                };
                size_t from = i, to = v + 1, end = 0;
                std::vector<Token> who, whom;
                if (size_t p = v + 1; w(p) == "bien" || w(p) == "por" || w(p) == "con") {
                    if (w(p) == "bien") ++p;
                    size_t n = p + 1;
                    if (w(p) == "por" && w(n) == "culpa") n = p + 2;
                    while (w(n) == "de" || w(n) == "del") ++n;
                    if ((w(p) == "por" || w(p) == "con") && noun(n, end)) {   // "... no se oye por el beat"
                        who.assign(t.begin() + long(n), t.begin() + long(end)), to = end;
                        size_t s = i;
                        while (s > 0 && t[s - 1].kind != Kind::Comma && !t[s - 1].noun()) --s;
                        if (s > 0 && t[s - 1].noun()) {
                            size_t b = s - 1;
                            while (b > 0 && (article(w(b - 1)) || w(b - 1) == "mi")) --b;
                            whom.assign(t.begin() + long(b), t.begin() + long(s)), from = b;
                        }
                    }
                } else if (i > 1 && t[i - 1].noun()) {   // "con el beat no se oye la voz"
                    size_t b = i - 1;
                    while (b > 0 && (article(w(b - 1)) || w(b - 1) == "mi")) --b;
                    if (b > 0 && w(b - 1) == "con" && (b < 2 || t[b - 2].kind == Kind::Comma || t[b - 2].kind == Kind::Filler)) {
                        who.assign(t.begin() + long(b), t.begin() + long(i)), from = b - 1;
                        if (noun(v + 1, end)) whom.assign(t.begin() + long(v) + 1, t.begin() + long(end)), to = end;
                    }
                }
                if (!who.empty()) {
                    Token hide = t[v];
                    hide.raw = hide.w = "tapa", hide.verb = Do::Mask, hide.kind = Kind::None, hide.fixed = true;
                    if (whom.empty()) {   // "con el beat no se me oye": a mí
                        Token voice = t[v];
                        voice.raw = voice.w = "voz", voice.kind = Kind::Track, voice.val = "voz", voice.verb = Do::None, voice.fixed = true;
                        whom = {voice};
                    }
                    std::vector<Token> now = who;
                    now.push_back(hide);
                    Token to_ = t[v];
                    to_.raw = to_.w = "a", to_.kind = Kind::Filler, to_.verb = Do::None, to_.fixed = true;
                    now.push_back(to_), now.insert(now.end(), whom.begin(), whom.end());
                    erase(from, to);
                    t.insert(t.begin() + long(from), now.begin(), now.end());
                    i = from + now.size() - 1;
                    continue;
                }
            }
        }
        // "no se distingue la guitarra del piano": se pisan
        if (w(i) == "no" && w(i + 1) == "se" && i + 3 < t.size() && (t[i + 2].w.rfind("disting", 0) == 0 || t[i + 2].w.rfind("diferenci", 0) == 0 || t[i + 2].w.rfind("separa", 0) == 0)) {
            size_t of = i + 3, end;
            while (of < t.size() && w(of) != "del" && w(of) != "de" && t[of].kind != Kind::Comma) ++of;
            end = of + 1;
            while (end < t.size() && (article(w(end)) || w(end) == "mi")) ++end;
            if (of > i + 3 && of < t.size() && t[of - 1].noun() && end < t.size() && t[end].noun()) {
                std::vector<Token> now(t.begin() + long(i) + 3, t.begin() + long(of));
                Token and_ = t[of], se = t[i + 1], fight = t[i + 1];
                and_.raw = and_.w = "y", and_.kind = Kind::Filler, and_.verb = Do::None, and_.fixed = true;
                fight.raw = fight.w = "pelean", fight.kind = Kind::None, fight.verb = Do::Clash, fight.fixed = true;
                now.push_back(and_), now.insert(now.end(), t.begin() + long(of) + 1, t.begin() + long(end) + 1), now.push_back(se), now.push_back(fight);
                erase(i, end + 1);
                t.insert(t.begin() + long(i), now.begin(), now.end());
                i += now.size() - 1;
                continue;
            }
        }
        // "más lenta, sin cambiar el tono": así es como se hace
        if (i > 0 && w(i) == "sin" && ((w(i + 1).rfind("cambi", 0) == 0 && w(i + 2) == "el" && w(i + 3) == "tono") || (w(i + 1) == "que" && w(i + 2).rfind("cambi", 0) == 0 && w(i + 3) == "el" && w(i + 4) == "tono") || (w(i + 1) == "tocar" && w(i + 2) == "el" && w(i + 3) == "tono"))) {
            erase(i, i + (w(i + 1) == "que" ? 5 : 4)), --i;
            continue;
        }
        // "el final se alarga demasiado": se queja, y lo que quiere es recortarlo
        if (w(i) == "el" && w(i + 1) == "final" && w(i + 2) == "se" && i + 3 < t.size() && (t[i + 3].verb == Do::Lengthen || w(i + 3) == "hace") && !t[i + 3].wish) {
            size_t to = i + 4;
            while (to < t.size() && t[to].kind != Kind::Comma && !(t[to].order && !tells(t[to].verb))) ++to;
            Token cut = t[i];
            cut.raw = cut.w = "recorta", cut.kind = Kind::None, cut.verb = Do::Cut, cut.order = true, cut.fixed = true;
            erase(i + 2, to);
            t.insert(t.begin() + long(i), cut);
            i += 2;
            continue;
        }
        // "hazme la versión acelerada esa de ardilla": acelerada
        if (w(i) == "version" && i + 1 < t.size() && (t[i + 1].verb == Do::Faster || t[i + 1].verb == Do::Slower)) {
            size_t from = i;
            while (from > 0 && t[from - 1].kind != Kind::Comma && (t[from - 1].kind == Kind::Filler || t[from - 1].verb == Do::Make || t[from - 1].verb == Do::Want || t[from - 1].verb == Do::Add)) --from;
            t[i + 1].order = true;
            erase(from, i + 1), i = from;
            continue;
        }
        // "hay poco bajo", "hay poca voz": falta
        if (w(i) == "hay" && (w(i + 1) == "poco" || w(i + 1) == "poca" || w(i + 1) == "pocos" || w(i + 1) == "pocas") && i + 2 < t.size() && (t[i + 2].noun() || t[i + 2].kind == Kind::Fx || t[i + 2].kind == Kind::Tone || w(i + 2) == "bajo" || w(i + 2) == "bajos") && !(i > 0 && w(i - 1) == "no")) {
            t[i].raw = t[i].w = "falta", t[i].kind = Kind::None, t[i].verb = Do::Lack, t[i].fixed = true;
            erase(i + 1, i + 2);
            continue;
        }
        // "que vaya a 100": ponla a 100
        if (w(i) == "que" && (w(i + 1) == "vaya" || w(i + 1) == "vayan" || w(i + 1) == "este") && w(i + 2) == "a" && i + 3 < t.size() && t[i + 3].kind == Kind::Number && t[i + 3].num >= 50 && t[i + 3].num <= 220 && !t[i + 3].sign && w(i + 4) != "db" && w(i + 4) != "porciento" && fresh) {
            Token put = t[i];
            put.raw = put.w = "ponla", put.kind = Kind::None, put.verb = Do::Add, put.clitic = "la", put.order = true, put.wish = false, put.fixed = true;
            erase(i, i + 2), t.insert(t.begin() + long(i), put);
            continue;
        }
        // "sobran 10 segundos al final": quitar los últimos 10
        if (t[i].verb == Do::Extra && !t[i].infinitive && i + 2 < t.size() && t[i + 1].kind == Kind::Number && (w(i + 2) == "segundos" || w(i + 2) == "segundo" || w(i + 2) == "compases") && (w(i + 3) == "al" || w(i + 3) == "del" || w(i + 3) == "por") && (w(i + 4) == "final" || w(i + 4) == "principio" || w(i + 4) == "inicio")) {
            const bool rear = w(i + 4) == "final";
            Token cut = t[i], the = t[i], which = t[i], n = t[i + 1], unit = t[i + 2];
            cut.raw = cut.w = "quita", cut.kind = Kind::None, cut.verb = Do::Remove, cut.order = true, cut.fixed = true;
            the.raw = the.w = "los", the.kind = Kind::Filler, the.verb = Do::None, the.order = false, the.fixed = true;
            which.raw = which.w = rear ? "ultimos" : "primeros", which.kind = Kind::Common, which.verb = Do::None, which.order = false, which.fixed = true;
            erase(i, i + 5);
            const std::vector<Token> now = {cut, the, which, n, unit};
            t.insert(t.begin() + long(i), now.begin(), now.end());
            i += 4;
            continue;
        }
        // "más grave, sin que parezca un monstruo": es un aviso, no otra cosa que hacer
        if (w(i) == "sin" && i > 1 && ((w(i + 1) == "que" && (w(i + 2) == "parezca" || w(i + 2) == "parezcan" || (w(i + 2) == "suene" && w(i + 3) == "a"))) || w(i + 1) == "parecer" || (w(i + 1) == "sonar" && w(i + 2) == "a")) && std::any_of(t.begin(), t.begin() + long(i), [](const Token& x) { return (x.order && !tells(x.verb)) || x.wish || x.verb == Do::Want; })) {
            size_t to = i + 1;
            while (to < t.size() && t[to].kind != Kind::Comma && !(to > i + 3 && w(to) == "y" && to + 1 < t.size() && t[to + 1].order)) ++to;
            erase(i, to), --i;
            continue;
        }
        // "¡qué ladilla, ese ruido!", "qué pena, la voz está muy baja": lo de delante no pregunta ni pide nada
        static const Set sighs = {"ladilla", "fastidio", "pesadez", "coraje", "rabia", "pereza", "pena", "pecado", "pecao", "mamera", "jartera", "embole", "garron", "bajon", "lastima", "cruz", "putada", "conazo", "tedio", "estres", "agobio", "locura", "pasada", "susto", "risa", "emocion", "nervios"};
        if (w(i) == "que" && fresh && sighs.count(w(i + 1)) && i + 2 < t.size() && w(i + 2) != "?") {
            size_t to = i + 2;
            while (to < t.size() && (t[to].kind == Kind::Comma || w(to) == "de" || w(to) == "da" || w(to) == "me")) ++to;
            erase(i, to), --i;
            continue;
        }
        // "no veas cómo satura la voz", "mira cómo suena esto": lo cuenta
        if (w(i) == "como" && i > 0 && (w(i - 1) == "veas" || w(i - 1) == "ver" || w(i - 1) == "mira" || w(i - 1) == "flipas" || w(i - 1) == "ojo" || w(i - 1) == "mia" || w(i - 1) == "vaya") && i + 1 < t.size() && t[i + 1].verb != Do::None && !t[i + 1].infinitive && t[i + 1].clitic.empty()) {
            size_t end = i + 2;
            while (end < t.size() && t[end].kind != Kind::Comma && !(t[end].order && !tells(t[end].verb))) ++end;
            size_t from = i;
            while (from > 0 && t[from - 1].kind != Kind::Comma && (t[from - 1].kind == Kind::Filler || w(from - 1) == "no" || w(from - 1) == "veas" || w(from - 1) == "mira" || w(from - 1) == "ver" || w(from - 1) == "madre" || w(from - 1) == "flipas")) --from;
            Token verb = t[i + 1];
            verb.order = verb.wish = false;
            std::vector<Token> now(t.begin() + long(i) + 2, t.begin() + long(end));   // "la voz satura"
            now.push_back(verb);
            erase(from, end);
            t.insert(t.begin() + long(from), now.begin(), now.end());
            i = from + now.size() - 1;
            continue;
        }
        // "la voz más al fondo, ¿no?": pide que se le dé la razón
        if (w(i) == "no" && i > 4 && (i + 1 == t.size() || w(i + 1) == "?") && std::any_of(t.begin(), t.begin() + long(i), [](const Token& x) { return x.w == "mas" || x.w == "menos" || (x.order && !tells(x.verb)); }) && !(t[i - 1].noun()) && w(i - 1) != "o" && w(i - 1) != "que" && w(i - 1) != "mejor") {
            erase(i, i + (w(i + 1) == "?" ? 2 : 1)), --i;
            continue;
        }
        // "mándale más graves", "tírale reverb": ponerlos, no mandar la canción a nadie
        if (t[i].order && (t[i].verb == Do::Share || t[i].verb == Do::Go) && (t[i].clitic == "le" || t[i].clitic == "les") && i + 1 < t.size() && (t[i + 1].kind == Kind::Fx || t[i + 1].kind == Kind::Tone || ((w(i + 1) == "mas" || w(i + 1) == "menos" || w(i + 1) == "mucho" || w(i + 1) == "bien" || w(i + 1) == "un" || w(i + 1) == "algo") && std::any_of(t.begin() + long(i) + 1, t.begin() + long(std::min(i + 5, t.size())), [](const Token& x) { return x.kind == Kind::Fx || x.kind == Kind::Tone || x.kind == Kind::Loud || x.w == "volumen"; })))) t[i].verb = Do::Add;
        // "suena como si tuviera un trapo en la boca", "como con una manta encima": apagada
        static const Set cover = {"trapo", "manta", "mantas", "cobija", "cobijas", "almohada", "algodon", "algodones", "mordaza", "bufanda", "mascarilla", "tapabocas", "cojin", "calcetin", "media", "toalla"};
        if (cover.count(w(i)) && i > 1) {
            size_t from = i;
            while (from > 0 && t[from - 1].kind != Kind::Comma && w(from) != "como" && w(from) != "parece") --from;
            if (w(from) == "como" || w(from) == "parece") {
                size_t end = i + 1;
                while (end < t.size() && end < i + 5 && (w(end) == "en" || w(end) == "la" || w(end) == "boca" || w(end) == "encima" || w(end) == "delante" || w(end) == "el" || w(end) == "micro" || w(end) == "microfono" || w(end) == "de" || w(end) == "puesto" || w(end) == "puesta" || w(end) == "cara")) ++end;
                const bool said = std::any_of(t.begin(), t.begin() + long(from), [](const Token& x) { return x.kind == Kind::Tone; });   // "apagada, como con una manta": ya lo dice
                if (!said) word(from, "apagada"), t[from].kind = Kind::Tone, t[from].val = "brillo-!", erase(from + 1, end), i = from;
                if (!said && !std::any_of(t.begin(), t.begin() + long(from), [](const Token& x) { return x.verb == Do::Sound || x.verb == Do::Hear || x.w == "esta"; })) {
                    Token v = t[from];
                    v.raw = v.w = "suena", v.kind = Kind::None, v.verb = Do::Sound, v.val.clear();
                    t.insert(t.begin() + long(from), v), ++i;
                }
                continue;
            }
        }
        // "¡qué baja está la guitarra!": está muy baja
        if (w(i) == "que" && !asked && (i == 0 || t[i - 1].kind == Kind::Comma || w(i - 1) == "pero" || w(i - 1) == "y") && i + 2 < t.size() && (w(i + 2) == "esta" || w(i + 2) == "estan" || w(i + 2) == "va" || w(i + 2) == "queda" || w(i + 2) == "quedo" || (w(i + 2) == "se" && i + 3 < t.size() && t[i + 3].verb == Do::Hear) || (t[i + 2].verb == Do::Sound && !t[i + 2].wish))) {
            Token& x = t[i + 1];
            const bool down = x.w == "baja" || x.w == "bajo" || x.w == "bajas" || x.w == "bajos";
            if (down || x.kind == Kind::Loud || x.kind == Kind::Quiet || x.kind == Kind::Tone || x.kind == Kind::Poor) {
                word(i, "muy"), t[i].kind = Kind::Degree;
                if (down) x.kind = Kind::Quiet, x.verb = Do::None, x.order = false, x.val.clear();
            }
        }
        // "la voz sube y baja sola", "me sube y me baja": va a saltos
        if (t[i].verb == Do::Up && !t[i].wish && !t[i].infinitive && t[i].clitic.empty() && w(i + 1) == "y" && (t[i].w == "sube" || t[i].w == "suben")) {
            const size_t k = w(i + 2) == "me" || w(i + 2) == "se" ? i + 3 : i + 2;
            const bool ends = k + 1 >= t.size() || t[k + 1].kind == Kind::Comma || t[k + 1].w == "solo" || t[k + 1].w == "sola" || t[k + 1].w == "mucho" || t[k + 1].w == "todo" || t[k + 1].w == "cada" || t[k + 1].w == "sin" || t[k + 1].w == "de" || t[k + 1].w == "a";
            if (k < t.size() && t[k].verb == Do::Down && t[k].clitic.empty() && ends) {
                size_t to = k + 1;
                while (to < t.size() && t[to].kind != Kind::Comma && !t[to].order) ++to;
                word(i, "a"), word(i + 1, "saltos"), t[i + 1].kind = Kind::Common;
                erase(i + 2, to);
            }
        }
        if (w(i) == "que" && fresh && what.count(w(i + 1)) && is.count(w(i + 2))) erase(i + 1, i + 2);
        if (w(i) == "no" && w(i + 1) == "se" && t.size() > 3 && !(i > 0 && w(i - 1) == "que") && (i + 2 >= t.size() || t[i + 2].kind == Kind::Comma || (t[i + 2].order && !t[i + 2].wish && !tells(t[i + 2].verb)))) {   // "molesta un poco, no sé, bájala"
            erase(i, i + 2), --i;
            continue;
        }
        if (w(i) == "como" && (w(i + 1) == "cuando" || w(i + 1) == "si")) {   // "como cuando uno llama por teléfono": como por teléfono. "Como si cantara en un estadio": como en un estadio
            static const Set at = {"por", "en", "desde", "dentro", "debajo", "bajo"};
            const auto sounds = [&](size_t j) { return j < t.size() && (t[j].kind == Kind::Place || (t[j].kind == Kind::Tone && t[j].val.find_first_of("+-=") == std::string::npos) || w(j) == "movil"); };
            size_t k = i + 2;
            while (k < t.size() && k < i + 8 && t[k].kind != Kind::Comma && !(at.count(w(k)) && (sounds(k + 1) || sounds(k + 2) || sounds(k + 3)))) ++k;
            if (k < t.size() && at.count(w(k)) && t[k].kind != Kind::Comma) {
                erase(i + 1, k);
                if (w(i + 2) == "movil") word(i + 2, "telefono"), t[i + 2].kind = Kind::Tone, t[i + 2].val = "telefono";
            }
        }
        // "la voz y el beat no pegan, uno va en un tono y el otro en otro": van en distinto tono
        if (t[i].kind == Kind::Number && t[i].num == 1 && i > 2 && (w(i + 1) == "va" || w(i + 1) == "esta" || (i + 1 < t.size() && t[i + 1].verb == Do::Sound)) && w(i + 2) == "en") {
            size_t k = i + 3;
            bool key = false, other = false;
            for (; k < t.size() && k < i + 14; ++k) key = key || w(k) == "tono" || w(k) == "tonalidad" || w(k) == "nota", other = other || w(k) == "otro" || w(k) == "otra";
            if (key && other) {
                erase(i + 3, k);
                word(i, "van"), word(i + 1, "en"), word(i + 2, "distinto");
                Token tone = t[i + 2];
                tone.raw = tone.w = "tono", tone.kind = Kind::Common;
                t.insert(t.begin() + long(i) + 3, tone);
            }
        }
        // "sube el tono medio punto": medio tono
        if (i > 0 && w(i) == "punto" && (w(i - 1) == "medio" || w(i - 1) == "un" || t[i - 1].kind == Kind::Number) && std::any_of(t.begin(), t.end(), [](const Token& x) { return x.w == "tono" || x.w == "tonalidad"; })) {
            word(i, "tono"), t[i].kind = Kind::Common;
            if (w(i - 1) == "medio") word(i - 1, "medio"), t[i - 1].kind = Kind::Number, t[i - 1].num = 0.5;
        }
        // "canta muy robótico", "canta fatal": lo cuenta, no pide que cante
        if (ctx_.song && t[i].verb == Do::Sing && !t[i].infinitive && t[i].clitic.empty() && (w(i) == "canta" || w(i) == "cantan") && i + 1 < t.size() && (t[i + 1].kind == Kind::Degree || w(i + 1) == "mal" || w(i + 1) == "fatal" || w(i + 1) == "raro" || w(i + 1) == "como") && w(i + 1) != "mas" && w(i + 1) != "menos") {
            const bool who = i > 0 && t[i - 1].noun();
            Token voice = t[i], la = t[i];
            la.raw = la.w = "la", la.kind = Kind::Filler, la.verb = Do::None, la.order = la.wish = false, la.fixed = true;
            voice = la, voice.raw = voice.w = "voz", voice.kind = Kind::Track, voice.val = "voz";
            t[i].raw = t[i].w = "suena", t[i].verb = Do::Sound, t[i].order = t[i].wish = false, t[i].fixed = true;
            if (!who) t.insert(t.begin() + long(i), voice), t.insert(t.begin() + long(i), la), i += 2;
        }
        // "parece que estoy resfriado", "sueno como con mocos": la voz suena nasal
        static const Set cold = {"resfriado", "resfriada", "constipado", "constipada", "acatarrado", "acatarrada", "griposo", "griposa", "congestionado", "congestionada", "mocos", "catarro"};
        if (cold.count(w(i))) {
            size_t from = i;
            while (from > 0 && t[from - 1].kind != Kind::Comma && !(t[from - 1].order && !tells(t[from - 1].verb))) --from;
            if (std::any_of(t.begin() + long(from), t.begin() + long(i), [](const Token& x) { return x.w == "parece" || x.w == "parezco" || x.w == "como" || x.w == "sueno" || (x.verb == Do::Sound && !x.wish); })) {
                Token base = t[i];
                base.kind = Kind::Filler, base.verb = Do::None, base.order = base.wish = base.infinitive = false, base.clitic.clear(), base.val.clear(), base.fixed = true;
                std::vector<Token> now(4, base);
                now[0].raw = now[0].w = "la";
                now[1].raw = now[1].w = "voz", now[1].kind = Kind::Track, now[1].val = "voz";
                now[2].raw = now[2].w = "suena", now[2].kind = Kind::None, now[2].verb = Do::Sound;
                now[3].raw = now[3].w = "nasal", now[3].kind = Kind::Tone, now[3].val = "caja+!";
                erase(from, i + 1);
                t.insert(t.begin() + long(from), now.begin(), now.end());
                i = from + 3;
                continue;
            }
        }
        // "quiero sonar más maduro": la voz
        if (w(i) == "sonar" && i > 0 && (t[i - 1].verb == Do::Want || w(i - 1) == "gustaria") && i + 1 < t.size() && t[i + 1].kind != Kind::Comma) {
            static const Set own = {"maduro", "madura", "mayor", "joven", "viejo", "vieja", "adulto", "adulta", "grave", "aguda", "agudo"};
            if (std::any_of(t.begin() + long(i), t.end(), [](const Token& x) { return own.count(x.w) > 0; })) {
                const Token sound = t[i];
                std::vector<Token> now;
                for (const char* x : {"que", "la", "voz", "suene"}) {
                    Token y = sound;
                    y.raw = y.w = x, y.fixed = true, y.infinitive = false, y.order = false, y.wish = false, y.verb = Do::None, y.kind = Kind::Filler;
                    now.push_back(y);
                }
                now[2].kind = Kind::Track, now[2].val = "voz";
                now[3].verb = Do::Sound, now[3].wish = true, now[3].kind = Kind::None;
                erase(i, i + 1);
                t.insert(t.begin() + long(i), now.begin(), now.end());
                for (size_t k = i + 4; k < t.size(); ++k)
                    if (w(k) == "maduro") word(k, "madura"), t[k].kind = Kind::Common;
                    else if (w(k) == "viejo") word(k, "vieja"), t[k].kind = Kind::Common;
                i += 3;
                continue;
            }
        }
        if (i == 0 && (w(0) == "dimelo" || w(0) == "digame") && t.size() > 2 && (t[1].kind == Kind::Comma || (t[1].order && !tells(t[1].verb)))) erase(0, t[1].kind == Kind::Comma ? 2 : 1);   // "dímelo, sube la voz": un saludo
        if (i == 0 && w(0) == "otra" && w(1) == "cosa" && t.size() > 3) erase(0, t[2].kind == Kind::Comma ? 3 : 2);   // "otra cosa: sube la voz"
        // "guárdamela, no se vaya a borrar", "expórtala por si acaso": por qué lo pide
        if (i > 0 && ((w(i) == "no" && (w(i + 1) == "se" || w(i + 1) == "vaya" || w(i + 1) == "sea") && (w(i + 1) == "sea" || w(i + 1) == "vaya" || w(i + 2) == "vaya" || w(i + 2) == "me")) || (w(i) == "por" && w(i + 1) == "si" && w(i + 2) == "las")) && std::any_of(t.begin(), t.begin() + long(i), [](const Token& x) { return x.order && !tells(x.verb); })) {
            size_t k = i + 1;
            while (k < t.size() && t[k].kind != Kind::Comma && !(t[k].order && !t[k].wish)) ++k;
            const bool tale = w(i) == "por" || std::any_of(t.begin() + long(i), t.begin() + long(k), [](const Token& x) { return x.w == "vaya" || x.w == "sea"; });
            if (tale) {
                erase(i, k), --i;
                continue;
            }
        }
        // "hay un lío entre el bajo y el bombo", "entre la voz y la guitarra hay pelea": se pelean
        if (w(i) == "entre" && !(i > 0 && t[i - 1].w == "que")) {
            static const Set mess = {"lio", "pelea", "choque", "guerra", "jaleo", "barullo", "follon", "quilombo", "desmadre", "despelote", "conflicto", "competencia", "bronca", "revoltijo", "problema"};
            size_t y = i + 1, end = i + 1;
            while (y < t.size() && t[y].w != "y" && t[y].kind != Kind::Comma) ++y;
            if (w(y) == "y" && y > i + 1 && t[y - 1].noun())
                for (end = y + 1; end < t.size() && (article(t[end].w) || t[end].w == "mi") && !t[end].noun();) ++end;
            if (end > y && end < t.size() && t[end].noun()) {
                size_t from = i, to = end + 1;
                bool found = false;
                for (size_t k = i > 4 ? i - 4 : 0; k < i; ++k) found = found || mess.count(t[k].w) > 0;
                if (found) {
                    while (from > 0 && t[from - 1].kind != Kind::Comma && t[from - 1].w != "y") --from;
                } else if (w(to) == "hay" || w(to) == "tienen" || w(to) == "tengo") {
                    size_t k = to;
                    while (k < t.size() && k < to + 4 && t[k].kind != Kind::Comma && !mess.count(t[k].w)) ++k;
                    if (k < t.size() && mess.count(t[k].w)) found = true, to = k + 1;
                }
                if (found) {
                    std::vector<Token> now(t.begin() + long(i) + 1, t.begin() + long(end) + 1);
                    Token se = t[i], fight = t[i];
                    se.raw = se.w = "se", se.kind = Kind::Filler, se.verb = Do::None, se.order = se.wish = false, se.clitic.clear();
                    fight = se, fight.raw = fight.w = "pelean", fight.verb = Do::Clash;
                    now.push_back(se), now.push_back(fight);
                    erase(from, to);
                    t.insert(t.begin() + long(from), now.begin(), now.end());
                    i = from + now.size() - 1;
                    continue;
                }
            }
        }
        // "mi amor", "mi rey": a quién se llama, delante o detrás
        if (w(i) == "mi" && near.count(w(i + 1)) && !(i > 0 && tied.count(w(i - 1)))) {
            const bool ends = i + 2 >= t.size() || t[i + 2].kind == Kind::Comma, starts = i == 0 || t[i - 1].kind == Kind::Comma || callWords().count(w(i - 1)) > 0;
            if ((ends && t.size() > 2) || (starts && !ends && ((t[i + 2].order && !tells(t[i + 2].verb)) || t[i + 2].verb == Do::Want || t[i + 2].verb == Do::Can || w(i + 2) == "me" || w(i + 2) == "que" || w(i + 2) == "como" || w(i + 2) == "la" || w(i + 2) == "el"))) {
                erase(i, i + 2);
                if (i == 0 && !t.empty() && t[0].kind == Kind::Comma) erase(0, 1);
                --i;   // se vuelve a mirar lo que queda en ese sitio
                continue;
            }
        }
        // "que lo cante una tía en vez de un tío", "con voz de man": una mujer, un hombre
        if (const int who = i > 0 ? person(w(i)) : 0; who && (w(i - 1) == "un" || w(i - 1) == "una" || w(i - 1) == "de" || w(i - 1) == "a") && std::any_of(t.begin() + long(i > 9 ? i - 9 : 0), t.begin() + long(i), [](const Token& x) { return x.verb == Do::Sing || (x.kind == Kind::Track && (x.val == "voz" || x.val == "voces")); }) && !(i > 1 && (w(i - 2) == "vez" || w(i - 2) == "lugar"))) {
            if (w(i) != "mujer" && w(i) != "hombre") {
                word(i, who > 0 ? "mujer" : "hombre"), t[i].kind = who > 0 ? Kind::Common : Kind::Tone;
                if (who < 0) t[i].val = "cuerpo+";
            }
            if (w(i + 1) == "en" && (w(i + 2) == "vez" || w(i + 2) == "lugar") && w(i + 3) == "de") {
                size_t to = i + 4;
                while (to < t.size() && (w(to) == "un" || w(to) == "una" || w(to) == "el" || w(to) == "la" || person(w(to)))) ++to;
                erase(i + 1, to);
            }
            for (size_t k = i; k-- > 0 && k + 4 > i;)
                if (t[k].verb == Do::Sing && k > 1 && w(k - 1) == "lo" && w(k - 2) == "que") word(k - 1, "la");
        }
        // "esa guitarra me está dando dolor de cabeza", "me tiene loca", "me pone de los nervios": molesta
        if (w(i) == "me" || w(i) == "nos") {
            size_t k = i + 1;
            while (w(k) == "esta" || w(k) == "estan" || (k < t.size() && (t[k].w.rfind("d", 0) == 0) && t[k].verb == Do::Add) || w(k) == "pone" || w(k) == "ponen" || w(k) == "poniendo" || w(k) == "tiene" || w(k) == "tienen" || w(k) == "deja" || w(k) == "dejan") ++k;
            size_t to = w(k) == "dolor" && w(k + 1) == "de" && w(k + 2) == "cabeza" ? k + 3 : w(k) == "de" && w(k + 1) == "los" && w(k + 2) == "nervios" ? k + 3 : k > i + 1 && (w(k) == "loca" || w(k) == "loco" || w(k) == "harta" || w(k) == "harto" || w(k) == "nerviosa" || w(k) == "nervioso" || w(k) == "enferma" || w(k) == "enfermo" || w(k) == "malo" || w(k) == "mala") ? k + 1 : 0;
            if (to && std::any_of(t.begin(), t.begin() + long(i), [](const Token& x) { return x.noun() || x.kind == Kind::Tone; })) {
                erase(i + 2, to);
                word(i + 1, "molesta"), t[i + 1].verb = Do::Annoy, t[i + 1].kind = Kind::None;
            }
        }
        // "antes de que caiga el coro": antes del coro. "Hasta que entre el estribillo": hasta el estribillo. "Cuando llegue el puente": en el puente
        const std::string a = w(i);
        if (a == "antes" || a == "hasta" || a == "desde" || a == "cuando" || a == "despues") {
            size_t k = i + 1;
            if (w(k) == "de" && a != "cuando") ++k;
            if (w(k) == "que") ++k;
            else if (a != "cuando") continue;
            while (w(k) == "me" || w(k) == "se" || w(k) == "nos") ++k;
            const bool ended = k < t.size() && t[k].verb == Do::Finish;
            if (a == "despues" ? !ended : !comes(k)) {
                if (!(a == "cuando" && article(w(k)) && part(k + 1) && comes(k + 2))) continue;   // "cuando el coro entre"
                erase(k + 2, k + 3), word(i, "en");
                continue;
            }
            size_t at = k + 1;
            const bool to = w(at) == "al";   // "cuando llegue al coro", "cuando vaya por el 1:20"
            if (w(at) == "a" || w(at) == "por" || w(at) == "en") ++at;
            if (!((article(w(at)) || to) && (part(at + 1) || (at + 1 < t.size() && t[at + 1].kind == Kind::Time)))) continue;
            const bool she = w(at) == "la";
            if (to) word(at, "el");
            erase(i + 1, at);   // queda el artículo
            if (a == "cuando") word(i, "en");
            else if (a == "antes" || a == "despues") she ? void(t.insert(t.begin() + long(i) + 1, t[i + 1])) : void(), word(i + 1, she ? "de" : "del");
        }
    }
}

// A quién se llama, aunque no se conozca: "klk, móntame un dembow", "zutano sube la voz". No cambia lo que se pide; si no se conoce, se dice.
void Reader::calls(std::vector<Token>& t) {
    tidy(t);
    lows(t);
    bool starts = true;
    for (size_t i = 0; i < t.size();) {
        const Token& x = t[i];
        const Token* const n = i + 1 < t.size() ? &t[i + 1] : nullptr;
        if (x.kind == Kind::Comma) starts = true;
        else if (starts && x.kind == Kind::None && x.verb == Do::None && n && (n->verb == Do::Want || (n->order && !tells(n->verb)))) {
            strangers_.push_back(said(x.at, x.end));
            t.erase(t.begin() + long(i));
            continue;
        } else if (!callWords().count(x.w) || x.verb != Do::None) starts = false;
        ++i;
    }
}

// "la melodía me aburre, cámbiamela", "copia el estribillo y pégalo al final", "no me sale ningún beat, hazme uno": se pone lo que se nombró antes, y todo
// lo demás lo lee como si se hubiera dicho entero.
void Reader::relate() {
    const auto filler = [](const char* w) {
        Token x;
        x.raw = x.w = w, x.kind = Kind::Filler, x.fixed = true;
        return x;
    };
    static const std::set<Do> refers = {Do::Change, Do::Cut, Do::Shorten, Do::Open, Do::Write, Do::Repeat, Do::Move, Do::Name, Do::Remove, Do::Hit};
    static const std::set<Do> parts = {Do::Leave, Do::Make, Do::Up, Do::Down, Do::Lengthen, Do::Mute};   // "la intro se hace eterna, déjala en la mitad": solo si es una parte
    static const Set things = {"frase", "linea", "letra", "palabra", "palabras", "toma", "archivo", "audio"};
    const auto thing = [&](const Token& x) { return x.noun() || x.kind == Kind::Compose || x.kind == Kind::Instrument || x.kind == Kind::Format || (x.kind == Kind::Section && x.val != "partes") || things.count(x.w) > 0; };
    for (size_t k = 1; k < cl_.size(); ++k) {
        Clause& c = cl_[k];
        Clause& p = cl_[k - 1];
        // "a la segunda estrofa le sobra la guitarra, quítasela": lo primero ya dice qué y dónde
        if (c.size() <= 2 && c.verb({Do::Remove}) && !c.t[0].clitic.empty() && p.verb({Do::Extra}) && p.first(Kind::Section) && std::any_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.noun(); })) {
            cl_.erase(cl_.begin() + long(k--));
            continue;
        }
        if (p.first(Kind::Section) && p.any({"me equivoque", "me he equivocado", "la cague", "me trabe", "me confundi", "me lie", "no me salio", "no me sale"})) continue;   // turns() lo lee entero
        // "sube todo un tono, la voz también": la voz ya va en todo
        if (p.first(Kind::All) && p.any({"tono", "tonos", "semitono", "semitonos"}) && c.size() <= 4 && !ownVerb(c) && c.any({"tambien", "incluida", "incluidas"}) && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun(); })) {
            cl_.erase(cl_.begin() + long(k--));
            continue;
        }
        // "sube todo un tono, pero la voz no", "sube la base un tono y la voz la dejas igual": todo menos ella
        if (!p.question && !c.question && c.size() <= 7 && p.any({"tono", "tonos", "semitono", "semitonos"}) && (p.first(Kind::All) || p.any({"base", "beat", "musica", "instrumental"})) && c.any({"voz", "voces"}) &&
            (c.t.back().w == "no" || c.any({"igual", "como esta", "como estaba", "donde esta", "en su tono", "no la toques", "no la muevas", "no me la toques", "no me la muevas"}))) {
            if (p.first(Kind::All)) {
                std::vector<Token> t = p.t;
                for (const char* x : {"menos", "la"}) t.push_back(filler(x));
                t.push_back(*std::find_if(c.t.begin(), c.t.end(), [](const Token& x) { return x.w == "voz" || x.w == "voces"; }));
                p.set(std::move(t));
            }
            cl_.erase(cl_.begin() + long(k--));
            continue;
        }
        // "la batería está muy floja, dale caña": a ella
        if (!p.question && !c.question && c.size() <= 8 && c.has("cana") && !ownVerb(p) && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun(); }) &&
            p.any({"floja", "flojo", "flojas", "flojos", "sosa", "soso", "debil", "apagada", "apagado", "muerta", "muerto", "blanda", "blando", "sin fuerza", "le falta fuerza", "le falta pegada"})) {
            const auto what = std::find_if(p.t.begin(), p.t.end(), [](const Token& x) { return x.noun(); });
            if (what != p.t.end()) {
                std::vector<Token> t(c.t.begin(), std::find_if(c.t.begin(), c.t.end(), [](const Token& x) { return x.w == "cana"; }) + 1);
                t.push_back(filler("a")), t.push_back(*what);
                c.set(std::move(t));
                cl_.erase(cl_.begin() + long(--k));
                continue;
            }
        }
        // "mueve la voz medio segundo | adelante"
        if (c.size() == 1 && p.verb({Do::Move}) && p.any({"segundo", "segundos", "milisegundos", "ms", "tiempo", "tiempos", "compas", "compases", "corchea", "semicorchea"}) && (c.t[0].w == "adelante" || c.t[0].w == "alante" || c.t[0].w == "atras")) {
            std::vector<Token> t = p.t;
            t.push_back(filler(c.t[0].w == "atras" ? "atras" : "adelante"));
            p.set(std::move(t));
            cl_.erase(cl_.begin() + long(k--));
            continue;
        }
        // "pon mucha reverb pero que se entienda": lo que se tiene que entender es la voz
        if (!p.question && c.size() <= 6 && c.t[0].w == "que" && c.any({"se entienda", "se entiendan", "se me entienda", "se siga entendiendo"}) && p.first(Kind::Fx) && std::none_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.noun(); }) && !lead().empty()) {
            std::vector<Token> t = p.t;
            for (const Token& x : readWords("a la voz", ctx_)) t.push_back(x);
            p.set(std::move(t));
            cl_.erase(cl_.begin() + long(k--));
            continue;
        }
        // "empieza muy tarde, quita lo que sobra al principio": lo primero es el porqué
        if (!p.question && p.size() <= 6 && p.any({"empieza tarde", "empieza muy tarde", "tarda en empezar", "tarda mucho en empezar", "tarda en entrar", "tarda mucho en entrar"}) && c.any({"principio", "inicio", "delante", "silencio"})) {
            p.told = true;
            continue;
        }
        // "corta la base donde | acaba la voz"
        if (c.size() <= 6 && !p.question && p.any({"base", "beat", "musica", "instrumental"}) && (p.t.back().w == "donde" || p.t.back().w == "cuando" || p.t.back().w == "hasta" || lastsLikeVoice(c))) {
            Clause both;
            both.join = p.join;
            both.set([&] { std::vector<Token> t = p.t; t.insert(t.end(), c.t.begin(), c.t.end()); return t; }());
            if (lastsLikeVoice(both)) {
                p = std::move(both);
                cl_.erase(cl_.begin() + long(k--));
                continue;
            }
        }
        if (lastsLikeVoice(p)) continue;   // "la base es más larga que la voz, córtala": ya dice hasta dónde
        const auto fresh = [&](const char* x, Do verb) {
            Token y = c.t.back();
            y.raw = y.w = x, y.kind = verb == Do::None ? Kind::Filler : Kind::None, y.verb = verb, y.val.clear(), y.clitic.clear(), y.order = y.wish = y.infinitive = false, y.fixed = true;
            return y;
        };
        if (c.size() <= 5 && c.t.back().w == "no" && (c.join == "pero" || c.join == "y" || c.join == "," || c.join.empty()) && !p.question && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun(); }) && std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::None; }) && std::any_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.verb == Do::Hear && !x.order && !x.wish; }) && std::none_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.w == "no"; })) {
            c.t.push_back(fresh("se", Do::None)), c.t.push_back(fresh("oye", Do::Hear));
            c.set();
            if (std::any_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.w == "bien" || x.w == "perfecto" || x.w == "perfecta" || x.w == "genial"; }) || p.size() <= 5) p.told = true;
            continue;
        }
        if (c.size() <= 5 && c.t.back().w == "no" && !p.question && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun() || x.kind == Kind::Section || x.kind == Kind::Compose; }) && std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::None; }) && std::any_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.verb == Do::Like; }) && std::none_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.w == "no" || x.order; })) {
            c.t.push_back(fresh("me", Do::None)), c.t.push_back(fresh("gusta", Do::Like));
            c.set();
            p.told = true;
            continue;
        }
        // "no quiero que suene a robot, pero sí que esté afinada": afinada, y que no se note
        if (std::any_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.kind == Kind::Tone && x.val == "robot"; }) && p.any({"no"}) && c.size() <= 7 && (c.any({"afinada", "afinado", "afinadas"}) || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Tune || (x.kind == Kind::Fx && x.val == "tune"); })) && !c.has("no")) {
            Token tune = fresh("afina", Do::Tune);
            tune.order = true;
            c.set({tune, fresh("la", Do::None), fresh("voz", Do::None), fresh("suave", Do::None)});
            c.t[2].kind = Kind::Track, c.t[2].val = "voz", c.t[3].kind = Kind::Common;
            c.set();
            p.told = true;
            continue;
        }
        // "la voz no me gusta como quedó, y quiero grabarla otra vez": se graba, y ya está
        if (p.size() <= 10 && !p.question && std::any_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.verb == Do::Like; }) && std::any_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.w == "no"; }) && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Record && (x.infinitive || x.order); }) && std::none_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.order && !tells(x.verb); })) {
            p.told = true;
            continue;
        }
        // "ayer la escuché en el coche, y los graves retumbaban": la primera solo dice dónde
        if (!p.question && p.size() <= 8 && std::any_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.w == "escuche" || x.w == "oi" || x.w == "puse" || x.w == "probe" || x.w == "escuchamos" || x.w == "ensene" || x.w == "escucho"; }) && p.any({"ayer", "anoche", "hoy", "antes", "el otro dia", "en el coche", "en mi coche", "en el carro", "en los cascos", "en casa", "en el movil", "esta manana"}) && std::none_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.noun() || x.verb == Do::Want || x.w == "no" || x.w == "si"; })) {
            p.told = true;
            continue;
        }
        // "la voz está bien, pero sube el beat": de la voz no se pide nada
        if (p.size() <= 6 && !p.question && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun(); }) && std::any_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.noun(); }) && p.any({"esta bien", "estan bien", "va bien", "suena bien", "suenan bien", "se oye bien", "se escucha bien", "quedo bien", "esta perfecta", "esta perfecto", "asi esta bien"}) && std::none_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.w == "no" || x.w == "mas" || x.w == "menos" || x.order || x.wish; })) {
            p.told = true;
            continue;
        }
        // "sube la voz, y si satura, bájala": lo de después depende de cómo suene
        if (c.t[0].w == "si" && k + 1 < cl_.size() && c.size() <= 6 && std::any_of(c.t.begin() + 1, c.t.end(), [](const Token& x) { return x.verb == Do::Saturate || x.verb == Do::Sound || x.verb == Do::Hear || x.verb == Do::Annoy || x.verb == Do::Mask || x.verb == Do::Clash || x.verb == Do::Lack || x.verb == Do::Extra || x.verb == Do::Like || x.w == "queda" || x.w == "ves"; }) && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.order && !tells(x.verb) && x.verb != Do::Saturate && x.verb != Do::Mask && x.verb != Do::Clash && x.verb != Do::Annoy && x.verb != Do::Lack && x.verb != Do::Extra && x.verb != Do::Like; }) && std::any_of(cl_[k + 1].t.begin(), cl_[k + 1].t.end(), [](const Token& x) { return x.order && !tells(x.verb); })) {
            c.told = cl_[k + 1].told = true;
            say("Óyelo primero. Si luego hace falta lo otro, dímelo y lo cambio.");
            ++k;
            continue;
        }
        // "quiero la voz clara, el bajo fuerte y el piano suave": a cada uno, lo que se quiere
        const auto trait = [](const Token& x) { return x.kind == Kind::Loud || x.kind == Kind::Quiet || (x.kind == Kind::Tone && x.val.back() != '='); };
        if (c.size() <= 5 && c.size() > 1 && trait(c.t.back()) && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun(); }) && std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::None && x.w != "esta" && x.w != "es" && x.w != "va"; }) && (p.t[0].verb == Do::Want || (p.t[0].order && (p.t[0].verb == Do::Leave || p.t[0].verb == Do::Add))) && trait(p.t.back()) && std::any_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.noun(); })) {
            c.t.insert(c.t.begin(), p.t[0]);
            c.set();
            continue;
        }
        // "el beat va por un lado y la voz por otro": no van a la vez
        if ((p.any({"va por un lado", "van por un lado", "va por su lado", "van por su lado", "va a su bola"})) && c.size() <= 6 && c.any({"por otro", "por otro lado", "por el otro", "por su lado", "por el suyo"})) {
            const bool mine = std::any_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.kind == Kind::Track && (x.val == "voz" || x.val == "voces"); });
            const Token late = fresh("destiempo", Do::None);
            Clause& voice = mine ? p : c;
            Clause& other = mine ? c : p;
            if (std::any_of(voice.t.begin(), voice.t.end(), [](const Token& x) { return x.kind == Kind::Track && (x.val == "voz" || x.val == "voces"); })) {
                std::vector<Token> now;
                for (const Token& x : voice.t)
                    if (x.noun() || article(x.w) || x.w == "mi") now.push_back(x);
                now.push_back(fresh("va", Do::None)), now.push_back(fresh("a", Do::None)), now.push_back(late);
                now.back().kind = Kind::Common;
                voice.set(std::move(now));
                other.told = true;
                continue;
            }
        }
        // "en los cascos bien, pero en el coche mal"
        if (c.join == "pero" && p.size() <= 5 && p.t.back().w == "bien" && std::all_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.verb == Do::None && !x.noun(); }) && c.any({"mal", "fatal", "no", "horrible", "raro"})) {
            p.told = true;
            continue;
        }
        if (p.any({"por un lado", "por una parte"}) && c.any({"por otro", "por el otro", "por otra", "por otro lado", "por otra parte"}) && std::any_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.verb == Do::Take || x.verb == Do::Export || x.verb == Do::Share || x.verb == Do::Save || x.verb == Do::Want; })) {
            std::vector<Token> now;
            for (const Token& x : p.t)
                if (x.verb != Do::None && now.empty()) now.push_back(x);
            for (const char* x : {"las", "pistas", "por", "separado"}) now.push_back(fresh(x, Do::None)), now.back().kind = x == std::string("pistas") || x == std::string("separado") ? Kind::Common : Kind::Filler;
            p.set(std::move(now));
            cl_.erase(cl_.begin() + long(k));
            --k;
            continue;
        }
        size_t v = c.size(), one = c.size();
        for (size_t i = 0; i < c.size() && v == c.size(); ++i) {
            const std::string& p = c.t[i].clitic;
            if (p.size() >= 2 && (p.ends_with("lo") || p.ends_with("la") || p.ends_with("los") || p.ends_with("las")) && (refers.count(c.t[i].verb) || parts.count(c.t[i].verb) || ((c.t[i].verb == Do::Add || c.t[i].verb == Do::Go) && cl_[k - 1].verb({Do::Duplicate})))) v = i;
            if (i > 0 && (c.t[i - 1].verb == Do::Make || c.t[i - 1].verb == Do::Take || c.t[i - 1].verb == Do::Add || c.t[i - 1].verb == Do::Write) && c.t[i].kind == Kind::Number && (said(c.t[i].at, c.t[i].end) == "uno" || said(c.t[i].at, c.t[i].end) == "una") && !(i + 1 < c.size() && measureWord(c.t[i + 1].w))) one = v = i;
        }
        // "el estribillo es muy cutre, cámbiale la letra": la del estribillo
        const auto whose = std::find_if(c.t.begin(), c.t.end(), [](const Token& x) { return (x.clitic == "le" || x.clitic == "les" || x.clitic == "sela") && x.order; });
        if (v == c.size() && whose != c.t.end() && c.size() <= 6 && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Section || x.noun(); }) && (c.any({"la letra", "la melodia", "otra melodia", "una melodia", "otra letra", "el final", "el principio"}))) {
            const auto part = std::find_if(p.t.begin(), p.t.end(), [](const Token& x) { return x.kind == Kind::Section && x.val != "partes"; });
            if (part != p.t.end() && std::none_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.noun() || (x.order && !tells(x.verb)); })) {
                size_t from = size_t(part - p.t.begin()), to = from + 1;
                if (from > 0 && ordinal(p.t[from - 1].w)) --from;
                if (to < p.size() && p.t[to].kind == Kind::Number) ++to;
                Token of = p.t[from];
                of.raw = of.w = "de", of.kind = Kind::Filler, of.val.clear(), of.fixed = true;
                c.t.push_back(of), c.t.insert(c.t.end(), p.t.begin() + long(from), p.t.begin() + long(to));
                c.set();
                p.told = true;
                continue;
            }
        }
        if (v == c.size() || std::any_of(c.t.begin(), c.t.end(), thing)) continue;
        for (size_t b = k; b-- > 0 && b + 2 >= k;) {
            Clause& p = cl_[b];
            const auto at = std::find_if(p.t.begin(), p.t.end(), thing);
            if (at == p.t.end()) continue;
            if (one == c.size() && !refers.count(c.t[v].verb) && (at->kind != Kind::Section || std::any_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.noun(); }))) break;
            if (c.t[v].verb == Do::Hit || ((c.t[v].verb == Do::Add || c.t[v].verb == Do::Go) && p.verb({Do::Duplicate}))) {   // pegar lo que se ha copiado: "copia el primer verso y ponlo al final"
                if (!p.verb({Do::Duplicate, Do::Cut, Do::Take})) break;
                p.t.insert(p.t.end(), c.t.begin() + long(v) + 1, c.t.end());
                p.set();
                cl_.erase(cl_.begin() + long(k));
                --k;
                break;
            }
            if (c.t[v].verb == Do::Remove && !things.count(at->w) && at->kind != Kind::Section) break;   // "tiene mucho eco, quítalo": eso ya lo entiende cada regla
            size_t from = size_t(at - p.t.begin()), to = from + 1;
            while (from > 0 && (article(p.t[from - 1].w) || ordinal(p.t[from - 1].w) || p.t[from - 1].w == "esta" || p.t[from - 1].w == "esa" || p.t[from - 1].w == "mi" || p.t[from - 1].w == "un" || p.t[from - 1].w == "una")) --from;
            if (to < p.size() && p.t[to].kind == Kind::Number) ++to;
            std::vector<Token> named(p.t.begin() + long(from), p.t.begin() + long(to));
            if (one < c.size()) {
                named = {*at};
                c.t[v].w = c.t[v].raw = "un", c.t[v].kind = Kind::Filler, c.t[v].fixed = true;
            } else {   // "cámbiamela" pasa a ser "cámbiame la melodía"
                Token& x = c.t[v];
                const std::string tail = x.clitic.ends_with("s") ? x.clitic.substr(x.clitic.size() - 3) : x.clitic.substr(x.clitic.size() - 2);
                x.w.erase(x.w.size() - tail.size()), x.clitic.erase(x.clitic.size() - tail.size());
                x.fixed = true;
            }
            c.t.insert(c.t.begin() + long(v) + 1, named.begin(), named.end());
            c.set();
            p.told = std::none_of(p.t.begin(), p.t.end(), [](const Token& x) { return x.order && !tells(x.verb); });
            break;
        }
    }
}

// Pregunta algo, lleve o no los signos: "donde desafino", "se entiende lo que digo o no", "mi voz va más alta o más baja que...". Pedir las cosas por favor
// ("¿me subes la voz?") no es preguntar.
bool Reader::asks(const Clause& c) const {
    if (c.any({"como tu veas", "como veas", "como quieras", "como tu quieras"})) return false;   // no pregunta: que lo haga a su manera
    if (c.t[0].w == "que" && text_.find('?') == std::string::npos) {   // "...y que me baje los coros": lo pide
        size_t k = 1;
        while (k < c.size() && (c.t[k].w == "me" || c.t[k].w == "le" || c.t[k].w == "les" || c.t[k].w == "nos")) ++k;
        if (k > 1 && k < c.size() && c.t[k].wish && !tells(c.t[k].verb) && c.verb({Do::Up, Do::Down, Do::Remove, Do::Add, Do::Mute, Do::Make, Do::Change, Do::Cut, Do::Clean, Do::Tune})) return false;
    }
    const auto w = [&](size_t i) { return i < c.size() ? c.t[i].w : std::string(); };
    static const Set pronoun = {"le", "la", "lo", "les", "los", "las", "me", "te", "se", "nos", "tu", "yo"}, may = {"puedes", "podrias", "puede", "podria", "pueden", "podemos", "pudieras", "quieres"};
    static const Set which = {"cual", "cuales", "cuanto", "cuanta", "cuantos", "cuantas", "quien", "quienes"}, dice = {"dice", "digo", "dicen", "diga", "ponia", "pone", "decia"};
    static const Set be = {"es", "son", "hay", "ha", "has", "han", "tiene", "tienen", "tengo", "tal", "va", "van", "esta", "estan", "parece", "seria", "quedaria", "opinas", "mas"};
    static const Set still = {"en", "si", "de", "un", "una", "el", "la", "los", "las", "por", "cuando", "con", "al", "antes", "estaba", "estaban", "siempre", "mi", "esta", "este", "esa", "ese", "que"};
    const std::string end = w(c.size() - 1);
    if (c.size() > 2 && (c.any({"no crees", "no creen", "no te parece", "no les parece", "no ves"}) || ((end == "verdad" || end == "cierto") && w(c.size() - 2) != "de"))) return true;   // "la voz está muy alta, ¿no crees?"
    if (c.any({"o la dejo", "o lo dejo", "o las dejo", "o los dejo", "o la quito", "o lo quito", "o asi esta bien", "con o sin", "dime la verdad", "se sincero"})) return true;   // "¿le subo a la voz o la dejo así?"
    // "se puede publicar ya", "la puedo subir a Spotify así": si está para sacarla
    if (c.any({"se puede", "se podria", "la puedo", "lo puedo", "puedo", "la podemos", "podemos"}) && c.verb({Do::Publish, Do::Take, Do::Up, Do::Share}) && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun() || x.kind == Kind::Tone || x.kind == Kind::Fx || x.kind == Kind::Number || x.w == "volumen" || x.w == "tono" || x.w == "tempo"; })) return true;
    if (c.size() <= 4 && c.any({"mejor o peor", "peor o mejor", "mejor o no", "bien o mal"})) return true;
    // "¿tendría que subir la voz?", "¿me recomiendas comprimirla?", "¿tú le pondrías eco?": pide consejo
    if (std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.infinitive && x.verb != Do::None && x.verb != Do::Can; })) {
        size_t at = c.size();
        for (const char* p : {"deberia", "deberiamos", "tendria que", "tendriamos que", "convendria", "conviene", "me recomiendas", "me recomendarias", "me aconsejas", "me aconsejarias", "recomiendas", "aconsejas", "recomendarias", "aconsejarias", "vale la pena", "merece la pena", "seria mejor", "seria bueno", "que opinas de", "te parece bien", "es recomendable", "es aconsejable", "cuando hay que", "crees que hay que", "crees que hace falta"}) at = std::min(at, c.find(p));
        if (at < c.size() && at <= 3 && std::none_of(c.t.begin(), c.t.begin() + long(at), [](const Token& x) { return x.noun() || x.order; })) return true;
    }
    if (!c.any({"me", "nos", "porfa", "favor", "podrias"}))
        for (size_t k = 0; k < c.size() && k < 4; ++k)
            if (c.t[k].w.size() > 5 && c.t[k].w.ends_with("rias") && c.t[k].w != "deberias" && c.t[k].w != "tendrias" && c.t[k].w != "podrias" && c.t[k].verb != Do::None) return true;
    bool may_ = false;
    for (size_t i = 0; i < c.size(); ++i) {   // "¿me subes la voz?", "¿puedes subirla?"
        const Token& x = c.t[i];
        may_ = may_ || may.count(x.w) > 0;
        if (tells(x.verb) || which.count(w(0)) || w(0) == "que" || w(0) == "como" || w(0) == "donde") continue;
        if ((x.infinitive && may_) || (!x.order && !x.infinitive && x.w.size() > 3 && x.w.back() == 's' && x.clitic.empty() && (i == 0 || pronoun.count(w(i - 1))))) return false;
    }
    if (c.question) return true;
    {
        const std::string first = w(0), second = w(1);
        const bool orders = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return (x.order && !tells(x.verb)) || x.wish || x.verb == Do::Want; });
        const bool much = c.any({"mucho", "mucha", "muchos", "muchas", "demasiado", "demasiada", "poco", "poca", "algo de", "un poco"});
        if ((first == "tiene" || first == "tienen" || first == "lleva" || first == "llevan") && c.size() > 2 && !orders && !much && (c.t[1].kind == Kind::Fx || c.t[1].kind == Kind::AnyFx || c.t[1].kind == Kind::Tone)) return true;   // "tiene autotune la voz"
        if ((first == "hay" && (second == "algo" || second == "alguna" || second == "algun") && c.size() > 3 && !c.any({"no", "me"})) || (first == "tienes" && c.size() > 1)) return true;   // "hay algo que sature"
        if (first == "no" && (second == "esta" || second == "estan" || second == "suena" || second == "suenan" || second == "queda" || second == "va" || second == "crees") && c.any({"un poco", "algo", "un pelin", "demasiado"}) && !orders) return true;   // "no está un poco bajo el beat"
        if ((first == "deberia" || first == "deberiamos" || first == "convendria" || first == "conviene") && c.size() > 2 && c.t[1].infinitive) return true;   // "debería subir la voz"
        if (first == "como" && second == "de" && c.size() > 3 && (c.t[2].kind == Kind::Loud || c.t[2].kind == Kind::Quiet || c.t[2].kind == Kind::Tone || c.t[2].kind == Kind::Common)) return true;   // "cómo de alta está la voz"
        if (first == "es" && second == "mejor" && c.has("o")) return true;                                                        // "es mejor WAV o MP3"
        if (first == "se" && !orders && c.size() <= 6 && c.t.back().w == "bien" && c.t[c.size() - 2].verb == Do::Hear) return true;   // "se me escucha bien"
        if (c.t[0].verb == Do::Sound && second == "mejor" && c.has("o")) return true;                                             // "suena mejor así o como antes"
        if (c.has("o") && c.any({"antes o despues", "arriba o abajo", "delante o detras", "dentro o fuera"}) && !orders) return true;
        if (c.any({"es legal", "es ilegal", "me pueden denunciar", "me pueden demandar", "me denuncian", "me demandan", "me van a denunciar"})) return true;
    }
    const bool head = &c == &cl_.front();
    size_t i = 0;
    static const Set skip = {"y", "pero", "ahora", "entonces", "pues", "bueno", "ey", "oye", "mira", "sabes", "tu"};
    while (i + 1 < c.size() && skip.count(w(i))) ++i;
    if (c.t[i].verb == Do::Tell && c.t[i].order && i + 1 < c.size()) ++i;                                                  // "dime cuánto dura"
    else if ((w(i) == "no" && (w(i + 1) == "se" || w(i + 1) == "entiendo")) && i + 2 < c.size() && w(i + 2) != "que") i += 2;   // "no sé a cuánto va"
    else if ((c.t[i].verb == Do::Want || w(i) == "gustaria") && w(i + 1) == "saber") return true;   // "quisiera saber si la voz está bien"
    else if (w(i) == "me" && w(i + 1) == "gustaria" && w(i + 2) == "saber") return true;
    const std::string a = w(i), b = w(i + 1), d = w(i + 2);
    const auto fact = [&](size_t k) { return k < c.size() && !c.t[k].wish && !c.t[k].infinitive && (c.t[k].verb != Do::None || be.count(w(k))); };   // cuenta algo: "suena", "tiene"
    static const Set fine = {"afinada", "afinado", "afinadas", "afinados", "lista", "listo", "terminada", "terminado", "guardada", "guardado", "nivelada", "nivelado", "equilibrada", "equilibrado", "mezclada", "masterizada", "cuadrada", "cuadrado", "limpia", "limpio"};
    if ((a == "esta" || a == "estan") && fine.count(b) && c.size() > i + 2) return true;   // "¿está afinada mi voz?"
    if (a == "sera" || a == "acaso") return true;                                         // "será que le falta reverb"
    if (c.has("diferencia") && c.any({"entre", "hay"})) return true;                      // "diferencia entre WAV y MP3"
    if (a == "cuando" && c.size() <= 6 && fact(i + 1) && !next()) return true;                  // "¿cuándo entra la voz?"
    if (which.count(a) && b != "antes" && b != "mas") return true;
    if (a == "donde" && !dice.count(b)) return true;
    if ((a == "por" && b == "que") || (a == "porque" && head)) return true;
    static const Set before = {"a", "en", "de", "con", "por", "desde", "hasta"};
    if (before.count(a) && (b == "cuanto" || b == "cuantos" || b == "cuantas" || b == "cual" || b == "donde" || b == "quien" || (b == "que" && d != "no" && d != "se" && !pronoun.count(d) && !article(d) && !(i + 2 < c.size() && c.t[i + 2].wish)))) return true;
    if (a == "para" && b == "que" && (d == "es" || d == "sirve" || d == "vale" || d == "son")) return true;
    if (a == "como" && !still.count(b)) {
        size_t k = i + 1;
        while (pronoun.count(w(k))) ++k;
        if (fact(k) || w(k) == "va" || w(k) == "quedo") return true;
    }
    if (a == "que" && b == "tan" && c.size() > i + 2) return true;   // "qué tan fuerte suena"
    if (a == "como" && (b == "esta" || b == "estan") && !pronoun.count(d) && c.size() > i + 2 && c.t[i + 2].kind != Kind::All) return true;   // "cómo está la voz", y no "como esta canción"
    if (a == "que" && (head || c.join == "y" || c.join == "luego" || c.join == "despues" || c.join == "entonces")) {
        size_t k = i + 1;
        while (pronoun.count(w(k)) && k + 1 < c.size() && !(c.t[k + 1].noun() || c.t[k + 1].kind == Kind::All || c.t[k + 1].kind == Kind::Section || c.t[k + 1].kind == Kind::Common)) ++k;
        if (fact(k)) return true;
        if (k == i + 1 && k < c.size() && (c.t[k].noun() || c.t[k].kind == Kind::Common || c.t[k].kind == Kind::Compose || c.t[k].kind == Kind::AnyFx || (c.t[k].kind == Kind::Section && c.t[k].val == "partes")) && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.wish; }) && w(k) != "no") return true;   // "qué tono tiene"
    }
    // "... o no", "... o qué", "más alta o más baja", "¿la puedo sacar o le falta?"
    bool mand = false;   // manda algo. "más baja" no manda bajar
    for (size_t k = 0; k < c.size(); ++k) {
        const Token& x = c.t[k];
        const bool grade = k > 0 && (c.t[k - 1].w == "mas" || c.t[k - 1].w == "menos" || c.t[k - 1].w == "muy" || c.t[k - 1].w == "tan");
        mand = mand || (x.order && !x.wish && !tells(x.verb) && !grade) || (x.wish && x.verb != Do::None) || x.verb == Do::Want;
    }
    if (c.size() > 2 && w(c.size() - 2) == "o" && (w(c.size() - 1) == "no" || w(c.size() - 1) == "que")) return true;
    for (size_t k = 1; k + 1 < c.size() && !mand; ++k) {
        static const Set other = {"mejor", "peor", "mas", "menos", "muy", "le", "esta", "ya", "tiene", "hay", "bien", "mal", "va", "es", "son", "soy", "poco", "mucho", "nada", "demasiado"};
        if (w(k) == "o" && (other.count(w(k + 1)) || c.t[k + 1].kind == Kind::Loud || c.t[k + 1].kind == Kind::Quiet || c.t[k + 1].verb == Do::Lack || c.t[k + 1].verb == Do::Extra)) return true;
    }
    if (c.any({"crees que", "piensas que", "te parece que", "sabes si", "dime si", "no se si"}) && !mand) return true;
    if (a == "se" && c.t[std::min(i + 1, c.size() - 1)].verb == Do::Clear && !c.t[std::min(i + 1, c.size() - 1)].wish && !c.any({"no", "mal", "poco", "nada", "apenas"})) return true;   // "se entiende lo que digo"
    // "ya la puedo sacar": sacarla es publicarla
    if (c.has("puedo") && c.verb({Do::Take, Do::Publish, Do::Up, Do::Share}) && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun(); })) return true;
    return false;
}

// Palabras de la vida, y no de una canción.
static bool lifeWord(const std::string& w) {
    static const Set k = {"hora", "dia", "noche", "semana", "manana", "tarde", "casa", "trabajo", "comida", "gato", "perro", "mama", "papa", "novia", "novio", "hijo", "hija", "mujer", "amor", "mundo", "dinero", "cabeza", "corazon", "verano", "invierno", "plays", "reproducciones", "correo"};
    return k.count(w) > 0;
}
bool Reader::foreign(const Clause& c) const {
    static const Set before = {"el", "la", "los", "las", "un", "una", "unos", "unas", "mi", "mis", "tu", "tus", "al", "este", "esta", "ese", "esa"};
    for (size_t i = 0; i < c.size(); ++i) {
        const Token& x = c.t[i];
        if (x.w == "como" || x.w == "tipo" || x.w == "para" || (x.w == "que" && i > 0)) return false;   // lo de detrás compara, o dice para qué
        if (i > 0 && x.verb == Do::None && (x.kind == Kind::None || x.kind == Kind::Plain || lifeWord(x.w)) && x.w.size() > 2 && before.count(c.t[i - 1].w)) return true;
    }
    return false;
}

// Palabras que no son de la canción y ninguna que lo sea: "ponme el partido del madrid", "¿va a llover mañana?".
bool Reader::offTopic(const Clause& c, bool asked) const {
    static const Set ours = {"tempo", "bpm", "velocidad", "volumen", "nivel", "tono", "tonalidad", "nota", "notas", "frase", "golpe", "golpes", "ruido", "ruidos", "silencio", "pista", "pistas", "proyecto", "archivo", "audio", "clip", "toma", "tomas", "grabacion", "sonido", "instrumento", "letra", "letras", "linea", "palabra", "palabras", "version", "copia", "microfono", "micro", "auriculares", "cascos", "audifonos", "altavoz", "altavoces",
                             "latencia", "mono", "estereo", "bucle", "loop", "metronomo", "clic", "programa", "botones", "luces", "historial", "video", "algo", "karaoke", "entrenamiento", "referencia", "minuto", "minutos", "segundo", "segundos", "principio", "final", "oidos", "zumbido", "pitido", "claxon"};
    bool away = false, ask = c.question;
    for (size_t i = 0; i < c.size(); ++i) {
        const Token& x = c.t[i];
        switch (x.kind) {
            case Kind::Track: case Kind::Name: case Kind::All: case Kind::Fx: case Kind::NoFx: case Kind::AnyFx: case Kind::Chain: case Kind::Tone: case Kind::Section: case Kind::Style: case Kind::Platform: case Kind::Compose: case Kind::Format: case Kind::Instrument: case Kind::Loud: case Kind::Quiet: case Kind::Time: return false;
            default: break;
        }
        if (ours.count(x.w) || (!asked && (x.verb == Do::Sound || x.verb == Do::Hear || x.verb == Do::Sing || x.verb == Do::Clear))) return false;   // "sueno como si tuviera gripe" sí va de la canción
        if (!tells(x.verb) && x.verb != Do::Add && x.verb != Do::Tell && x.verb != Do::Search && x.verb != Do::Open && x.verb != Do::Go && !(x.verb == Do::Make && i + 2 < c.size() && c.t[i + 2].kind == Kind::Plain)) return false;
        if (i == 0 && x.kind == Kind::None && x.verb == Do::None && x.w.size() > 4 && (x.w.ends_with("me") || x.w.ends_with("nos"))) ask = true;   // "pídeme una pizza"
        if (x.verb == Do::Want || x.verb == Do::Add || x.verb == Do::Tell || x.verb == Do::Search || x.verb == Do::Open || x.verb == Do::Go || x.verb == Do::Make) ask = true;
        away = away || x.kind == Kind::Plain || lifeWord(x.w) || (x.verb == Do::Life && x.w.rfind("lluev", 0) == 0) || x.w == "llover";
    }
    return away && (ask || !asked || c.has("llover"));
}

Reply Reader::run() {
    const Strs asked = std::exchange(talk_.asked_, {});
    shelved_ = std::exchange(talk_.shelved_, {}), shelvedSteps_ = std::exchange(talk_.shelvedSteps_, {});
    if (!whole() && !lyric()) {
        std::vector<Token> words = readWords(text_, ctx_, &r_.fixes);
        calls(words);
        // "quita los coros" "no, esos no, los dobles": "no, los dobles"
        if (!talk_.last_.empty() && words.size() > 3)
            for (size_t i = 0; i < 3 && i + 2 < words.size(); ++i)
                if (const std::string& w = words[i].w; (w == "esos" || w == "esas" || w == "ese" || w == "esa" || w == "eso") && words[i + 1].w == "no") {
                    const bool first = i > 0 && std::any_of(words.begin(), words.begin() + long(i), [](const Token& x) { return x.w == "no"; });
                    words.erase(words.begin() + long(i), words.begin() + long(i) + (first ? 2 : 1));
                    break;
                }
        cl_ = split(words);
        // "déjalo, que va muy lento": lo de detrás dice por qué lo deja
        if (cl_.size() == 2 && !pending_ && cl_[0].size() <= 2 && (cl_[0].t[0].w == "dejalo" || cl_[0].t[0].w == "dejala" || cl_[0].t[0].w == "olvidalo" || cl_[0].t[0].w == "cancela" || cl_[0].t[0].w == "cancelalo") && cl_[1].size() > 1 && (cl_[1].t[0].w == "que" || cl_[1].t[0].w == "porque")) cl_.pop_back();
        if (cl_.size() > 1) {
            const auto shrug = [](const Clause& c) {
                return c.size() > 1 && c.size() <= 7 && ((c.t[0].w == "no" && (c.t[1].w == "se" || (c.t[1].w == "tengo" && c.size() > 2)) && c.t[1].verb == Do::None) || (c.t[0].w == "uno" && c.has("en un"))) &&
                       std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Filler || x.w == "no" || x.w == "ni" || x.w == "nada" || x.w == "idea" || (tells(x.verb) && x.verb != Do::None && !x.order); });
            };
            if (std::any_of(cl_.begin(), cl_.end(), [&](const Clause& c) { return !shrug(c); })) std::erase_if(cl_, shrug);
        }
        // "está brutal, pero le falta algo", "me encanta, déjala así": el elogio de delante no pide nada
        const auto likes = [](const Clause& c) {
            static const Set own = {"esta", "quedo", "queda", "quedando", "suena", "va", "me", "asi", "verdad", "eso", "esto", "como", "la", "se", "oye", "escucha", "ya", "todo", "super"};
            return !c.question && c.size() <= 6 && (c.first(Kind::Nice) || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Like; })) &&
                   std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.w != "no" && x.w != "mas" && x.w != "menos" && x.w != "ni" && (x.kind == Kind::Nice || x.kind == Kind::Degree || x.kind == Kind::All || (x.kind == Kind::Filler && !x.order && !x.wish) || (x.verb == Do::Like && !x.wish && !x.infinitive) || own.count(x.w) > 0); });
        };
        while (!pending_ && cl_.size() > 1 && likes(cl_.front())) cl_.erase(cl_.begin()), cl_.front().join.clear();
        if (cl_.empty()) say("Dime qué hago con la canción.");
        else if (!answer(cl_)) {
            for (Clause& c : cl_) chorus(c);
            relate();
            // "sin final", "que no tenga final": la última parte
            for (Clause& c : cl_)
                for (size_t i = 1; i < c.size(); ++i)
                    if (c.t[i].w == "final" && c.t[i].kind != Kind::Section && (c.t[i - 1].w == "sin" || c.t[i - 1].w == "tenga" || c.t[i - 1].w == "lleve" || c.t[i - 1].w == "haya")) c.t[i].kind = Kind::Section, c.t[i].val = "final";
            // "mézclala con la voz bien delante", "masterízala con el bajo más fuerte": dos cosas
            for (size_t k = 0; k < cl_.size(); ++k) {
                const size_t with = cl_[k].find("con");
                if (cl_[k].question || with == 0 || with > 6 || with + 2 >= cl_[k].size()) continue;
                Clause first, then;
                first.join = cl_[k].join;
                const auto again = [&] { first.set(std::vector<Token>(cl_[k].t.begin(), cl_[k].t.begin() + long(with))), then.set(std::vector<Token>(cl_[k].t.begin() + long(with) + 1, cl_[k].t.end())); };
                const auto noun = [](const Token& x) { return x.noun(); };
                again();
                if (std::any_of(first.t.begin(), first.t.end(), noun) || std::none_of(then.t.begin(), then.t.end(), noun) || (!level(then) && !amount(then).has)) continue;
                if (!first.verb({Do::Mix, Do::Master, Do::Produce, Do::Ready}) && !first.any({"una mezcla", "la mezcla", "un master", "lista", "listo"})) continue;
                again();   // sin nada dado ya por mirado
                then.join = "y";
                cl_[k] = first;
                cl_.insert(cl_.begin() + long(k) + 1, then);
            }
            // "baja la guitarra" "no" "bueno, sí, bájala": la guitarra
            if (!shelved_.empty() && !pending_ && !shelved_.back().ids.empty() && shelved_.back().ids[0][0] != '@' && hits(cl_[0]).empty() && std::any_of(cl_[0].t.begin(), cl_[0].t.end(), [](const Token& x) { return x.order && !x.clitic.empty() && x.clitic != "me"; })) about_ = shelved_.back().ids;
            // "¿Qué le hago a la guitarra?" "Bájala un poco"
            if (!asked.empty() && cl_.size() == 1 && std::any_of(cl_[0].t.begin(), cl_[0].t.end(), [](const Token& x) { return !x.clitic.empty() || x.kind == Kind::Loud || x.kind == Kind::Quiet || x.verb == Do::Up || x.verb == Do::Down; })) about_ = asked;
            // "...y baja el beat": sigue lo que se acaba de proponer.
            const Act* const was = lately().empty() ? nullptr : &lately().back();
            // "hazme coros" "más bajitos" "y ábremelos": los nuevos
            if (was && was->kind == Act::Kind::Voices && hits(cl_[0]).empty() && (level(cl_[0]) || std::any_of(cl_[0].t.begin(), cl_[0].t.end(), [](const Token& x) { return x.clitic.ends_with("los") || x.clitic.ends_with("las") || x.clitic == "les"; }))) about_ = group(was->what);
            // "quita los coros" "mejor ponlos" "pero bajitos": los coros
            else if (was && !was->ids.empty() && was->ids[0][0] != '@' && cl_.size() == 1 && cl_[0].size() <= 3 && !cl_[0].question && std::all_of(cl_[0].t.begin(), cl_[0].t.end(), [](const Token& x) { return x.kind == Kind::Quiet || x.kind == Kind::Loud || x.kind == Kind::Degree || (x.kind == Kind::Filler && x.verb == Do::None); }) && (cl_[0].first(Kind::Quiet) || cl_[0].first(Kind::Loud))) about_ = was->ids;
            // "...y métele un piano triste", con la instrumental sin aceptar: la cambia, no la sigue
            const bool same = was && was->kind == Act::Kind::Music && was->what == "beat.create" && !was->said.empty() && beat::parseRequest(was->said + ", " + said(cl_[0], 0, cl_[0].size())).notUnderstood.size() <= beat::parseRequest(was->said).notUnderstood.size();
            if (pending_ && !same && !asks(cl_[0]) && !cl_[0].any({"como estaba", "como antes", "igual que antes", "para que", "porque", "por que", "que es", "que significa"}) && (cl_[0].join == "y" || cl_[0].join == "ademas" || cl_[0].any({"tambien"}))) resume(talk_.proposed_.size());
            uneven();
            for (i_ = 0; i_ < cl_.size(); ++i_) one(cl_[i_]);
            finish();
        }
    } else {
        finish();
    }
    talk_.offered_ = r_.ask ? r_.ask->options : std::vector<Option>();
    talk_.question_ = r_.ask && !r_.ask->text.empty();
    r_.instead = pending_ && talk_.question_ && r_.plan.steps.empty() && !r_.lost && std::none_of(cl_.begin(), cl_.end(), [](const Clause& c) { return c.question; });
    talk_.blank_ = r_.ask ? blank_ : std::string();
    talk_.topic_ = topic_;
    talk_.said_ = r_.plan.reply + (r_.ask && !r_.ask->text.empty() ? "\n" + r_.ask->text : std::string());
    for (const ProducerStep& x : r_.plan.steps)
        if (x.command != "track.select" && x.command != "track.select_clips") talk_.said_ += "\n" + x.text;
    return std::move(r_);
}

// "el coro" es también el estribillo: lo es si se habla de un momento ("antes del coro", "el segundo coro", "sube la voz en el coro") o si no hay pista de coros.
void Reader::chorus(Clause& c) const {
    const bool marked = std::any_of(ctx_.sections.begin(), ctx_.sections.end(), [](const ProducerSection& s) { const std::string n = producerNormalize(s.name); return n.rfind("estrib", 0) == 0 || n.rfind("coro", 0) == 0; });
    const bool sound = c.first(Kind::Fx) || c.first(Kind::Tone) || c.first(Kind::Chain) || c.first(Kind::Track, "dobles") || c.verb({Do::Make, Do::Double, Do::Align, Do::Tune});
    const bool makes = c.verb({Do::Make, Do::Add, Do::Double, Do::Want});   // "crea dobles en el coro": los dobles aún no están
    const bool other = std::any_of(c.t.begin(), c.t.end(), [&](const Token& x) { return x.kind == Kind::Name || (x.kind == Kind::Track && x.w != "coro" && x.w != "coros" && !(makes && x.val == "dobles")); }), part = c.first(Kind::Section) != nullptr;
    static const Set in = {"en", "desde", "hasta", "durante"}, of = {"voz", "antes", "despues", "principio", "inicio", "comienzo", "final", "entrada", "mitad", "pedazo", "trozo", "cacho", "parte", "resto", "letra", "segundos"};
    for (size_t i = 0; i < c.size(); ++i) {
        const std::string a = i > 1 ? c.t[i - 2].w : "", b = i > 0 ? c.t[i - 1].w : "";
        if (c.t[i].w == "entrada" && b == "la" && in.count(a) && !(i + 1 < c.size() && c.t[i + 1].w == "de")) c.t[i].kind = Kind::Section, c.t[i].val = "intro";   // "un piano solo en la entrada"
        if (c.t[i].w == "parte" && marked && (b == "ultima" || b == "primera")) {   // "quita la última parte"
            const std::string whole = producerNormalize(b == "ultima" ? ctx_.sections.back().name : ctx_.sections.front().name);
            c.t[i].kind = Kind::Section, c.t[i].val = whole.substr(0, whole.find(' '));
            if (std::count_if(ctx_.sections.begin(), ctx_.sections.end(), [&](const ProducerSection& s) { return producerNormalize(s.name).rfind(c.t[i].val, 0) == 0; }) == 1) c.t[i - 1].kind = Kind::Filler, c.t[i - 1].w = "la";   // solo hay una: "la última" ya no hace falta
            continue;
        }
        if (c.t[i].w != "coro" && c.t[i].w != "coros") continue;
        const bool many = c.t[i].w == "coros";
        const bool nth = !many && (ordinal(b) || b == "cada" || (i + 1 < c.size() && c.t[i + 1].kind == Kind::Number && !c.t[i + 1].sign && c.t[i + 1].num >= 1 && c.t[i + 1].num <= 9 && !(i + 2 < c.size() && measureWord(c.t[i + 2].w)) && !c.verb({Do::Up, Do::Down})));
        const bool there = (b == "el" && in.count(a)) || (many && b == "los" && in.count(a) && other && !sound);
        const bool sure = nth || (!many && b == "del" && of.count(a)) || (there && (other || part || c.verb({Do::Detune, Do::Go, Do::Play, Do::Record}) || c.any({"entre todo", "entra todo", "suene todo", "explote todo", "reviente todo", "entren todos", "entre el beat", "entre la musica"})));   // "en el coro, que entre todo"
        const bool put = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return (x.verb == Do::Add && !x.clitic.ends_with("le") && x.w != "dame") || x.verb == Do::Play || x.verb == Do::Go; });
        const bool plays = !many && c.size() <= 6 && !level(c) && !c.first(Kind::Number) && !other && !c.any({"mas", "menos", "derecha", "izquierda", "lados", "centro"}) && ((b == "el" && put) || (b == "al" && c.t[0].w == "dale"));   // "ponme el coro", "dale al coro"
        const bool again = b == "el" && ((c.verb({Do::Duplicate}) && c.any({"al final", "al principio", "despues", "otra vez"})) || (part && c.any({"que la", "que el"})));   // "copia el coro al final", "el coro va más alto que la estrofa"
        const bool when = !many && !sound && (there || plays || again || (b == "el" && (a == "por" || a == "con") && c.verb({Do::Begin})) || (b == "al" && c.verb({Do::Go})) || (b == "el" && (ctx_.song || c.verb({Do::Repeat}) || loops(c) || (c.verb({Do::Begin}) && c.any({"cuando", "donde", "que compas", "que minuto", "que segundo"})) || c.any({"donde esta"}) || (!c.verb({Do::Up, Do::Down}) && (c.verb({Do::Lengthen, Do::Shorten}) || c.any({"mas largo", "mas corto", "muy largo", "muy corto", "dura mucho", "dura poco", "dura demasiado"}))) || (a == "con" && c.any({"acabe", "termine", "acabar", "terminar", "cierre", "acabala", "terminala"})))) || (b == "al" && c.verb({Do::Add}) && c.any({"energia", "fuerza", "candela", "vida", "ganas", "flow", "sabor", "power", "chispa"})));
        const bool lifts = !many && ((b == "al" && c.verb({Do::Add, Do::Make}) && c.any({"energia", "fuerza", "candela", "vida", "ganas", "potencia", "una subida", "un build up", "un buildup", "un crescendo"})) || (b == "el" && i <= 2 && c.t[0].w == "que" && c.verb({Do::Hit, Do::Boom})));   // "dale más energía al coro", "que el coro explote"
        if (sure || (marked && lifts) || (marked && !c.any({"solo el", "solamente el"}) && (when || (!many && !sound && group("coros").empty())))) c.t[i].kind = Kind::Section, c.t[i].val = "estribillo";
    }
    c.set();
}

// Vuelve a poner los primeros 'n' actos de lo que se había propuesto: lo que se diga ahora los sigue o cambia el siguiente.
void Reader::resume(size_t n) {
    const std::vector<Act>& old = talk_.proposed_;
    const size_t to = n < old.size() ? old[n].from : talk_.steps_.size();
    r_.plan.steps.assign(talk_.steps_.begin(), talk_.steps_.begin() + long(std::min(to, talk_.steps_.size())));
    acts_.assign(old.begin(), old.begin() + long(n));
    closed_ = r_.plan.steps.size();
    r_.extends = true;
    for (const ProducerStep& s : r_.plan.steps) {
        if (s.command == "track.select") sel_ = s.arg;
        else if (ProducerTrack* t = track(sel_)) {
            if (s.command == "track.set_volume") t->volumeDb = float(std::atof(s.arg.c_str()));
            if (s.command == "track.mute") t->mute = s.arg == "on";
            if (s.command == "track.send_reverb") t->reverbDb = float(std::atof(s.arg.c_str()));
        }
    }
    if (!acts_.empty() && !acts_.back().ids.empty()) about_ = acts_.back().ids;
}

// «sí, dale», «no», «gracias»: una respuesta y nada más.
bool Reader::answer(const std::vector<Clause>& cl) {
    static const Set yes = {"si", "sip", "sipi", "dale", "vale", "ok", "okey", "okay", "venga", "hazlo", "hacelo", "hagale", "adelante", "claro", "perfecto", "perfecta", "genial", "ejecuta", "ejecutalo", "correcto", "eso", "bien", "bueno", "confirmo", "acepto", "tira", "va", "guay", "ya", "asi", "listo", "orale", "sale", "simon", "obvio", "exacto", "efectivamente", "mola", "de", "una", "es", "me", "gusta", "ahi", "esta", "queda", "quedo", "muy", "ta", "porfa"};
    static const Set strong = {"si", "sip", "sipi", "dale", "vale", "ok", "okey", "okay", "venga", "hazlo", "hacelo", "hagale", "adelante", "claro", "perfecto", "perfecta", "genial", "ejecuta", "ejecutalo", "correcto", "eso", "bien", "bueno", "confirmo", "acepto", "tira", "va", "guay", "listo", "orale", "sale", "simon", "obvio", "exacto", "efectivamente"};
    static const Set no = {"ya", "no", "nop", "nope", "cancela", "cancelalo", "dejalo", "dejala", "olvidalo", "olvidate", "nada", "descartalo", "descarta", "quita", "nel", "mejor", "ni", "loco", "para", "espera", "asi", "gracias", "eso", "esto"};
    static const Set firm = {"no", "nop", "nope", "cancela", "cancelalo", "dejalo", "dejala", "olvidalo", "olvidate", "nada", "descartalo", "descarta", "nel", "espera"};
    if (!pending_ && std::any_of(cl.begin(), cl.end(), [](const Clause& c) { return c.question; })) return false;   // "¿está bien?" lo pregunta
    size_t all = 0, y = 0, n = 0;
    bool sure = false, never = false;
    for (const Clause& c : cl)
        for (const Token& t : c.t) ++all, y += yes.count(t.w), n += no.count(t.w), sure = sure || strong.count(t.w), never = never || firm.count(t.w);
    if (all == 0 || all > 5) return false;
    sure = sure || (all <= 2 && (pending_ || !talk_.last_.empty()) && std::any_of(cl[0].t.begin(), cl[0].t.end(), [](const Token& t) { return t.w == "ahi" || t.w == "asi"; }));   // "más" "más" "ahí"
    if (!pending_ && !talk_.last_.empty() && std::any_of(cl.begin(), cl.end(), [](const Clause& c) { return c.has("quita eso") || c.has("quita esto") || (c.has("asi no") && c.size() <= 4); })) return false;   // "uy no no, quita eso", "así no": ya dice qué
    if (pending_ && cl.size() == 1 && all <= 3 && cl[0].any({"ahi", "ahi esta", "ahi va", "ahi estamos"}) && std::all_of(cl[0].t.begin(), cl[0].t.end(), [](const Token& x) { return x.w == "ahi" || x.w == "esta" || x.w == "va" || x.w == "bien" || x.w == "ya" || x.w == "estamos"; })) return r_.kind = Reply::Kind::Yes, true;
    if (pending_ && cl.size() == 1 && cl[0].any({"ahora si", "asi mejor", "mejor asi", "mucho mejor", "asi si", "eso si"}) && all <= 3) return r_.kind = Reply::Kind::Yes, true;
    if (pending_ && never && n + y == all) {
        r_.kind = Reply::Kind::No;
        say("Vale, no toco nada.");
        return true;
    }
    if (!pending_ && all == 2 && producerNormalize(text_).rfind("no gracias", 0) == 0) return say("Vale. Aquí estoy si me necesitas."), true;
    if (never && n == all && !pending_) {   // un "no" suelto: puede ser a lo que se acaba de hacer
        if (talk_.last_.empty()) return say("Vale. Dime qué hacemos."), true;
        ask("¿Deshago lo último?", {{"Sí, deshazlo", "deshaz"}, {"No, déjalo así", "déjalo así"}});
        return true;
    }
    if (!sure || y != all) return false;
    static const Set go = {"si", "sip", "sipi", "dale", "hazlo", "venga", "claro", "adelante"};
    if (pending_) r_.kind = Reply::Kind::Yes;
    else if (talk_.question_ && talk_.offered_.size() > 1 && std::any_of(cl.begin(), cl.end(), [](const Clause& c) { return std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return go.count(x.w) > 0; }); })) ask("¿Cuál de estas?", talk_.offered_);   // un "sí" a varias salidas
    else say("Vale. ¿Qué más hacemos?");
    return true;
}

void Reader::undoLast(const std::string& text) {
    if (pending_ && next()) {   // "bueno, no, mejor déjalos | pero más bajitos": lo propuesto no, y ahora viene lo que sí
        dropped_ = true;
        if (!talk_.proposed_.empty() && !talk_.proposed_.back().ids.empty() && talk_.proposed_.back().ids[0][0] != '@') about_ = talk_.proposed_.back().ids;
        return;
    }
    if (pending_) {   // aún no se ha hecho: basta con no hacerlo
        r_.kind = Reply::Kind::No;
        if (r_.plan.reply.empty() && cl_.size() == i_ + 1) say("Vale, no toco nada.");
        return;
    }
    step("history.undo", "", text);
    for (const Act& a : talk_.last_)   // lo que se pida ahora parte de como estaba: "sube la guitarra" "no, mejor bájala"
        if (a.kind == Act::Kind::Volume && !a.absolute)
            for (const std::string& id : a.ids)
                if (ProducerTrack* t = track(id)) t->volumeDb -= float(a.value);
    act(Act::Kind::Other);
}

bool Reader::states(const Clause& c, size_t from) const {
    static const Set be = {"es", "son", "esta", "estan", "va", "van", "hay", "tiene", "tienen", "tengo", "estoy", "quedo", "quedaron", "ando", "voy", "era", "fue", "parece", "me", "se"};
    for (size_t i = from; i < std::min(from + 6, c.size()); ++i) {
        const Token& x = c.t[i];
        if (x.wish && x.verb != Do::None) return false;   // "que suene", "que pegue": eso se pide
        if ((x.verb != Do::None && !x.infinitive) || (be.count(x.w) && x.w.size() > 2)) return true;
    }
    return false;
}
// "borra la voz del 3:10 al 3:20 | que ahí me equivoqué", "saca la base sin mi voz | para cantarla en directo". Lo de delante tiene que pedir algo entero, y lo de
// detrás, contarlo sin nombrar otra pista, otra parte ni otro momento: "quita el eco que tiene la guitarra" va junto.
size_t Reader::aside(const Clause& c, bool& purpose) const {
    static const Set tied = {"lo", "el", "la", "los", "las", "mas", "menos", "para", "a", "en", "de", "con", "sin", "hasta", "desde", "como", "igual", "mismo", "misma", "mismos", "mismas", "asi", "es", "hay", "tan", "tanto", "tal", "algo", "nada", "todo", "sino", "antes", "despues", "luego", "siempre", "vez", "mejor", "peor", "mayor", "menor", "cada", "creo", "parece", "seguro", "ojala", "o", "y"},
                     things = {"ruido", "ruidos", "silencio", "silencios", "metronomo", "letra", "toma", "pista", "pistas", "tempo", "volumen", "trozo", "trozos", "cacho", "cachos", "pedazo", "pedazos", "audio", "archivo", "grabacion", "copia", "respiraciones", "respiracion", "efecto", "tono", "volumenes", "nivel", "niveles", "melodia"};
    static const std::set<Do> whole = {Do::Record, Do::Save, Do::Export, Do::Play, Do::Stop, Do::Undo, Do::Redo, Do::Mix, Do::Master}, open = {Do::Want, Do::Make, Do::Leave, Do::Tell, Do::Can, Do::See, Do::Clear, Do::Try, Do::Check};
    const auto w = [&](size_t i) { return i < c.size() ? c.t[i].w : std::string(); };
    if (c.question) return c.size();
    for (size_t j = 1; j + 1 < c.size(); ++j) {
        size_t from = j, say = c.size();
        purpose = false;
        if (w(j) == "porque") say = j + 1;
        else if (w(j) == "si" && w(j + 1) == "no") say = j + 2;
        else if (w(j) == "que" && (w(j - 1) == "es" || w(j - 1) == "ya")) from = j - 1, say = j + 1;
        else if (w(j) == "que" && w(j - 1) == "para") from = j - 1, say = j + 1, purpose = true;
        else if (w(j) == "que" && !tied.count(w(j - 1)) && !open.count(c.t[j - 1].verb)) say = j + 1;
        else if (w(j) == "para" && c.t[j + 1].infinitive) say = j + 1, purpose = true;
        if (from == 0 || say >= c.size() || (!purpose && !states(c, say))) continue;
        bool order = w(0) == "mas" || w(0) == "menos", object = false, who = false, blank = false;
        for (size_t i = 0; i < from; ++i) {
            const Token& x = c.t[i];
            order = order || x.w == "fuera" || (x.verb != Do::None && (x.verb == Do::Want || (!tells(x.verb) && (x.order || x.infinitive || x.wish))));
            who = who || x.noun() || x.kind == Kind::All;
            object = object || who || whole.count(x.verb) || things.count(x.w) || x.kind == Kind::Fx || x.kind == Kind::NoFx || x.kind == Kind::AnyFx || x.kind == Kind::Chain || x.kind == Kind::Section || x.kind == Kind::Time || x.kind == Kind::Format || x.kind == Kind::Compose || x.kind == Kind::Instrument || x.kind == Kind::Style;
            blank = blank || (purpose && (x.verb == Do::Leave || x.verb == Do::Ready || x.verb == Do::Make || x.verb == Do::Mix || x.verb == Do::Master || x.verb == Do::Produce || x.verb == Do::Want) && !c.has("sin"));   // "déjala lista para subirla", "hazme una base para rapear": eso sí dice qué
        }
        // Lo que hace falta para hacerlo: otra parte, otra pista, cuánto se nota, o qué le pasa al sonido ("que retumba"). Y "como una canción que tengo" dice cuál.
        const bool erase = std::any_of(c.t.begin(), c.t.begin() + long(from), [](const Token& x) { return x.verb == Do::Write || (x.verb == Do::Remove && (x.w.rfind("borr", 0) == 0 || x.w.rfind("elimin", 0) == 0)); });
        bool more = std::any_of(c.t.begin(), c.t.begin() + long(from), [](const Token& x) { return x.w == "como" || x.w == "tipo"; });
        for (size_t i = say; i < c.size(); ++i) {
            const Token& x = c.t[i];
            more = more || x.kind == Kind::Section || x.kind == Kind::Time || x.kind == Kind::Number || x.kind == Kind::Format || x.verb == Do::Boom || x.w == "fondo" || x.w == "nota" || x.w == "notan" || x.w == "note" || (erase && (x.verb == Do::Like || x.verb == Do::Sing)) || (!who && (x.noun() || x.kind == Kind::All));
        }
        if (order && object && !more && !blank) return from;
    }
    return c.size();
}
bool Reader::idle(const Clause& c) const {
    static const Set small = {"no", "nada", "idea", "ni", "que", "verdad", "claro", "rato", "raro", "asi", "bien", "eso", "esto", "cosa", "manera", "forma", "tu", "yo", "aqui", "estado"};
    static const std::set<Do> verbs = {Do::None, Do::Other, Do::Can, Do::Tell, Do::Hear, Do::See, Do::Life, Do::Help, Do::Want, Do::Check};
    const bool due = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.w == "entregar" || x.w == "entregarla" || x.w == "entregarlo" || x.w == "presentar" || x.w == "presentarla"; });   // "tengo que entregarla mañana"
    if (due && c.size() <= 9 && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun() || x.kind == Kind::Fx || (x.order && !tells(x.verb) && x.verb != Do::Life); })) return true;
    return c.size() > 1 && std::all_of(c.t.begin(), c.t.end(), [&](const Token& x) { return verbs.count(x.verb) && !(x.order && x.verb != Do::None && x.verb != Do::Other && x.verb != Do::Life && x.w != "mira") && (x.verb != Do::None || x.kind == Kind::Filler || x.kind == Kind::Degree || small.count(x.w)); });
}
const Token* Reader::stranger(const Clause& c) const {
    for (const Token& x : c.t)
        if (x.kind == Kind::None && x.verb == Do::None && x.w.size() > 2) return &x;
    return nullptr;
}
int Reader::left(const Reply& was) const {
    const bool said = r_.plan.steps.size() != was.plan.steps.size() || r_.plan.reply != was.plan.reply || r_.kind != was.kind || (r_.ask && !was.ask);
    return (r_.lost && !was.lost ? 100 : 0) + (said ? 0 : 50) + (r_.ask && !was.ask ? 20 : 0) + 10 * int(r_.doubts.size() - was.doubts.size()) + 5 * int(r_.plan.problems.size() - was.plan.problems.size()) + (was.sure && !r_.sure);
}

// El motivo y el para qué no cambian lo que se pide, y sus palabras confunden: se lee también sin ellos, y vale la lectura que deje menos por entender.
void Reader::one(Clause& c) {
    bool purpose = false;
    const size_t at = aside(c, purpose), k = i_;
    if (at >= c.size()) return single(c);
    const Clause whole = c;
    Clause main;
    main.join = c.join;
    main.set(std::vector<Token>(c.t.begin(), c.t.begin() + long(at)));
    const Saved was = save();
    const auto read = [&](const Clause& x) { return cl_[k] = x, single(cl_[k]), left(was.r); };
    const int first = read(purpose ? whole : main);
    if (first == 0) return;
    const Saved kept = save();
    load(was);
    if (read(purpose ? main : whole) >= first) load(kept);
}

void Reader::single(Clause& c) {
    if (c.told || (c.has("acabo de") && next())) return;   // lo que se pide viene en el siguiente
    // "baja los coros porque es que están más duros que la voz": el porqué no se pide
    if (const size_t k = c.find("porque"); k >= 2 && k < c.size() && std::any_of(c.t.begin(), c.t.begin() + long(k), [](const Token& x) { return x.verb != Do::None && (x.order || x.wish || x.infinitive) && !tells(x.verb) && x.verb != Do::Want; })) c.t.resize(k), c.set();
    // "la voz que he grabado suena apagada", "el coro que grabé ayer": la voz, el coro
    for (size_t i = 1; i + 1 < c.size() && !c.question; ++i)
        if (c.t[i].w == "que" && c.t[i - 1].noun()) {
            size_t k = i + 1;
            while (k < c.size() && (c.t[k].w == "me" || c.t[k].w == "yo" || c.t[k].w == "he" || c.t[k].w == "hemos" || c.t[k].w == "acabo" || c.t[k].w == "de")) ++k;
            if (k >= c.size() || c.t[k].verb != Do::Record || c.t[k].wish || c.t[k].order) continue;
            ++k;
            while (k < c.size() && (c.t[k].w == "yo" || c.t[k].w == "ayer" || c.t[k].w == "hoy" || c.t[k].w == "antes" || c.t[k].w == "ahora" || c.t[k].w == "anoche")) ++k;
            if (k >= c.size()) break;   // "sube la voz que he grabado"
            c.t.erase(c.t.begin() + long(i), c.t.begin() + long(k)), c.set();
            break;
        }
    // "más lento, que así no me da tiempo a cantar": tampoco
    for (const char* x : {"que asi no", "que si no no", "que no me da tiempo", "que me ahogo"})
        if (const size_t k = c.find(x); k >= 1 && k < c.size() && !c.question) c.t.resize(k), c.set();
    if (asked(c)) return;
    if (next() && !ownVerb(c) && ownVerb(*next()) && c.size() <= 6 && c.any({"ya tengo", "ya grabe", "ya tenemos", "ya hice", "ya tengo grabada", "ya esta grabada", "tengo grabada"}) && !level(c)) return c.done();   // "ya tengo la voz, ahora hazme el beat"
    if (next() && c.t[0].w == "cuando" && c.size() <= 4 && c.verb({Do::Finish})) return c.done();   // "cuando acabes, expórtala"
    if (i_ > 0 && c.size() > 2 && c.t[0].w == "sin" && (c.t[1].w == "tocar" || c.t[1].w == "mover" || c.t[1].w == "cambiar" || c.t[1].w == "modificar")) return leaveAlone(c);   // "masteriza, pero sin tocar la voz"
    if (i_ > 0 && !c.question && c.t[0].verb == Do::Leave && (c.any({"como esta", "como estan", "tal cual", "tal como esta", "quieta", "quieto", "en paz", "tranquila"}) || c.t.back().w == "igual") && !hits(c).empty()) return leaveAlone(c);   // "mézclala, pero deja la voz como está"
    c.any({"no se si"});   // "no sé si puedes subir la voz"
    // "quita la melodía", y suenan dos: la de guía y la de la música
    if (const ProducerTrack* const guide = ctx_.guide.empty() ? nullptr : track(ctx_.guide); guide && !guide->mute && !c.question && c.size() <= 8 && c.verb({Do::Remove, Do::Mute, Do::Off, Do::Extra, Do::Annoy, Do::Down, Do::Up, Do::Soften})) {
        const size_t at = size_t(std::find_if(c.t.begin(), c.t.end(), [](const Token& x) { return x.w == "melodia" && x.kind != Kind::Name; }) - c.t.begin());
        Strs others = at < c.size() ? group("melodia") : Strs();
        std::erase(others, ctx_.guide);
        if (!others.empty()) {
            const std::string before = said(c, 0, at) + " ", after = at + 1 < c.size() ? " " + said(c, at + 1, c.size()) : "";
            c.done();
            return ask("¿Cuál de las dos? La de guía toca lo mismo que cantas; la otra es de la música.", {{"La de guía", before + "guía" + after}, {"La de la música", before + track(others[0])->name + after}});
        }
    }
    // "baja todo menos la voz y ponle autotune": a la voz
    if (!spared_.empty()) about_ = std::exchange(spared_, {});
    // "¿cómo hago para que se oiga más la voz?": se contesta haciéndolo
    bool helps = false, tries = false;
    {
        static const std::map<std::string, const char*> now = {{"pongo", "pon"}, {"quito", "quita"}, {"subo", "sube"}, {"bajo", "baja"}, {"meto", "mete"}, {"echo", "echa"}, {"hago", "haz"}, {"dejo", "deja"}, {"corto", "corta"}, {"repito", "repite"}, {"acelero", "acelera"}, {"cambio", "cambia"}, {"muevo", "mueve"}, {"uso", "usa"}, {"doblo", "dobla"}, {"alargo", "alarga"}, {"acorto", "acorta"}, {"silencio", "silencia"}, {"ponemos", "pon"}, {"quitamos", "quita"}, {"subimos", "sube"}, {"bajamos", "baja"}, {"metemos", "mete"}, {"hacemos", "haz"}, {"dejamos", "deja"}, {"cortamos", "corta"}, {"repetimos", "repite"}, {"aceleramos", "acelera"}, {"cambiamos", "cambia"}, {"probamos", "prueba"}};
        const auto pronoun = [&](size_t i) { return i < c.size() && (c.t[i].w == "le" || c.t[i].w == "les" || c.t[i].w == "la" || c.t[i].w == "lo" || c.t[i].w == "las" || c.t[i].w == "los" || c.t[i].w == "me"); };
        size_t v = c.t[0].w == "si" ? 1 : c.find("que tal si") == 0 ? 3 : c.find("que te parece si") == 0 ? 4 : c.find("que pasa si") == 0 || c.find("que pasaria si") == 0 || c.find("que tal queda si") == 0 ? (c.t[1].w == "tal" ? 4 : 3) : (c.t[0].w == "puedo" || c.t[0].w == "podemos" || c.t[0].w == "podria" || c.t[0].w == "podriamos") && c.size() > 2 ? 1 : c.size();
        const bool may = v < c.size() && c.t[0].w != "si" && c.t[0].w != "que";
        size_t k = v;
        while (k < c.size() && pronoun(k)) ++k;
        const bool acts = k < c.size() && (may ? c.t[k].infinitive && !tells(c.t[k].verb) && !c.verb({Do::Publish, Do::Share, Do::Take, Do::Up, Do::Down}) : now.count(c.t[k].w) > 0 && (c.t[k].w != "bajo" || (k + 1 < c.size() && (article(c.t[k + 1].w) || c.t[k + 1].w == "un" || k > v))));
        if (acts && (may || c.t[0].w != "si" || i_ == 0 || c.join == "y") && std::none_of(c.t.begin() + long(k) + 1, c.t.end(), [](const Token& x) { return x.verb == Do::Sound || x.verb == Do::Hear || x.verb == Do::Saturate || x.w == "entonces"; })) {
            std::vector<Token> rest(c.t.begin() + long(k), c.t.end());
            if (!may) {
                const std::vector<Token> verb = readWords(now.at(rest[0].w), ctx_);
                if (!verb.empty()) {
                    const Token was = rest[0];
                    rest[0] = verb[0], rest[0].at = was.at, rest[0].end = was.end, rest[0].fixed = true;
                }
            }
            rest[0].order = true;
            if (k > v) rest[0].clitic = c.t[k - 1].w, rest[0].w += c.t[k - 1].w;
            c.set(std::move(rest));
            c.question = false, tries = true;
        }
    }
    if (tries) {
    } else if (const size_t at = c.find("para"); at > 0 && at <= 5 && at + 1 < c.size() && (c.t[0].w == "como" || c.t[0].w == "que") && std::all_of(c.t.begin() + 1, c.t.begin() + long(at), [](const Token& x) { return x.verb == Do::Make || x.verb == Do::Can || x.kind == Kind::Filler; }) && c.t[at + 1].w == "que") {
        c.set(std::vector<Token>(c.t.begin() + long(at) + 1, c.t.end()));
        c.question = false, helps = true;
    } else
    c.question = asks(c);
    // "no subas la voz": lo que se pide es no hacerlo.
    if (const size_t k = c.find("no"); k < c.size() && !c.question) {
        size_t j = k + 1;
        while (j < c.size() && (c.t[j].w == "me" || c.t[j].w == "le" || c.t[j].w == "la" || c.t[j].w == "lo" || c.t[j].w == "les" || c.t[j].w == "se" || c.t[j].w == "te")) ++j;
        if (j < c.size() && !tells(c.t[j].verb) && !c.t[j].order && !c.t[j].infinitive && c.t[j].w.back() == 's') return leaveAlone(c);
    }
    // "¿cómo grabo la voz?": se contesta ofreciéndose a hacerlo.
    size_t k = 1;   // "cómo le hago para...", "cómo se hace..."
    while (k + 1 < c.size() && (c.t[k].w == "le" || c.t[k].w == "lo" || c.t[k].w == "la" || c.t[k].w == "me" || c.t[k].w == "se" || tells(c.t[k].verb)) && c.t[k].w != "suena") ++k;
    const bool how = c.t[0].w == "como" && k < c.size() && c.t[k].verb != Do::None && !tells(c.t[k].verb) && !c.any({"como ves", "como lo ves", "como la ves", "como va", "como se llama"});
    const bool where = !how && c.size() >= 2 && c.t[0].w == "donde" && !hits(c).size() && ((c.t[1].verb != Do::None && !tells(c.t[1].verb) && c.t[1].w.ends_with("o")) || (c.size() > 2 && c.t[1].w == "se" && c.t[2].verb != Do::None && c.t[2].verb != Do::Save && c.t[2].verb != Do::Export && !tells(c.t[2].verb) && !c.t[2].w.ends_with("o") && !c.first(Kind::Time) && !c.any({"tempo", "bpm"})));   // "¿dónde cambio el nombre?". "¿Dónde se guardó?" pregunta otra cosa
    if ((how && c.t[k].verb != Do::Other && c.t[k].verb != Do::Life && c.t[k].verb != Do::Tell && !foreign(c)) || where) {   // "¿cómo guardo?": "guarda". Lo de delante solo pregunta
        const size_t from = where ? (c.t[1].w == "se" ? 2 : 1) : k;
        std::vector<Token> rest(c.t.begin() + long(from), c.t.end());
        rest[0].order = true;
        c.set(std::move(rest));
        c.question = false;
    }
    const size_t had = r_.plan.steps.size();
    static constexpr Rule rules[] = {
        &Reader::ownRhythm, &Reader::explain, &Reader::polish, &Reader::aiSwitch, &Reader::fitVoice, &Reader::reason, &Reader::worry, &Reader::words, &Reader::comesBack, &Reader::oneOnly, &Reader::turns, &Reader::thread, &Reader::fine, &Reader::regret, &Reader::notHeard, &Reader::hearIt, &Reader::everything, &Reader::undoAll, &Reader::follow, &Reader::history, &Reader::incomplete, &Reader::songs, &Reader::switches, &Reader::look, &Reader::smallTalk, &Reader::intruder, &Reader::cannot, &Reader::modelVoice, &Reader::silent, &Reader::facts, &Reader::listen, &Reader::record, &Reader::instrumentTrack, &Reader::tracks, &Reader::newMusic, &Reader::song, &Reader::windows, &Reader::byParts, &Reader::sections, &Reader::cut, &Reader::edges, &Reader::files, &Reader::project,
        &Reader::clips, &Reader::compose, &Reader::instrument, &Reader::dislikes, &Reader::tooMuch, &Reader::mood, &Reader::voice, &Reader::clash, &Reader::effects, &Reader::goals, &Reader::tone, &Reader::pan, &Reader::muteSolo, &Reader::balance, &Reader::levels, &Reader::otherMusic, &Reader::transport, &Reader::inherit};
    const bool strict = c.question && !how && !helps && !where;
    const bool done = std::any_of(std::begin(rules), std::end(rules), [&](Rule rule) {
        const std::vector<char> before = c.seen();
        if (!strict) {
            if ((this->*rule)(c)) return true;
        } else {
            const Saved was = save();
            if ((this->*rule)(c) && std::all_of(r_.plan.steps.begin() + long(std::min(had, r_.plan.steps.size())), r_.plan.steps.end(), looking) && r_.kind == Reply::Kind::Plan) return true;
            load(was);
            return false;
        }
        c.restore(before);
        return false;
    });
    if (!done && strict) return answerAny(c);
    if (!done && cl_.size() > 1 && idle(c)) return c.done();
    if (!done && !lost(c)) return;
    if (tries && r_.plan.steps.size() > had) say("Podemos probarlo:"), unsure();
    if ((how || helps || where) && r_.plan.steps.size() > had) say("Puedo hacerlo yo:"), unsure();
    // "apagada, como con una cobija encima", "guárdamelo, que me voy a currar", "sácamela para cantarla en directo": la comparación y el motivo explican lo
    // que ya se ha entendido.
    static const Set because = {"me", "te", "se", "nos", "ya", "yo", "voy", "va", "vamos", "esta", "estoy", "tengo", "parece", "mi", "hoy", "manana"};
    for (size_t j = 1; j < c.size(); ++j) {
        const std::string after = j + 1 < c.size() ? c.t[j + 1].w : "";
        if (c.t[j].w != "como" && c.t[j].w != "tipo" && !(c.t[j].w == "que" && because.count(after)) && !(c.t[j].w == "para" && j + 1 < c.size() && (c.t[j + 1].kind == Kind::Plain || after == "que" || after == "cuando" || (c.t[j + 1].kind == Kind::Filler && (after.ends_with("r") || after.ends_with("rla") || after.ends_with("rlo") || after.ends_with("rme") || after.ends_with("rse")))))) continue;
        for (size_t k = j; k < c.size() && !c.t[k].noun() && c.t[k].kind != Kind::Number && c.t[k].kind != Kind::Time && c.t[k].kind != Kind::Section && c.t[k].kind != Kind::Fx && c.t[k].w != "no" && c.t[k].w != "sin" && c.t[k].w != "menos" && !(c.t[k].order && !tells(c.t[k].verb)); ++k)
            if (c.t[k].kind != Kind::None || c.t[k].verb != Do::None) c.see(k, k + 1);
    }
    for (size_t j = 1; j < c.size(); ++j)   // "autotune a tope, rollo Anuel": el nombre también se conoce
        if (c.t[j - 1].w == "rollo" || c.t[j - 1].w == "estilo" || c.t[j - 1].w == "tipo" || c.t[j - 1].w == "como" || c.t[j - 1].w == "plan")
            if (c.t[j].verb == Do::None && !c.t[j].noun() && !artistIn(said(c, j, c.size())).empty()) c.see(j - 1, c.size());
    // Lo que nadie ha mirado: se dice, y la propuesta espera un sí.
    const std::vector<char> seen = c.seen();
    for (size_t j = 0; j < c.size(); ++j) {
        const Token& x = c.t[j];
        const bool just = x.w == "solo" && x.fixed;   // "nomás": suaviza lo que se pide
        if (!seen[j] && !light(x) && !just && (x.w.size() > 1 || x.kind == Kind::Number)) doubt(said(x.at, x.end));
        if (x.guess) r_.sure = false;
    }
}

// Se ha preguntado algo que ninguna regla sabe contestar. Si va de cómo suena, se escucha; si no va de música, se dice. Nunca se cambia nada.
void Reader::answerAny(Clause& c) {
    if (offTopic(c) || (c.has("cuanto es") && c.first(Kind::Number)) || c.any({"como se dice", "como se traduce", "que significa", "quien gano", "quien invento"})) return c.done(), say("De eso no sé: lo mío es tu canción.");
    if (!needProject()) return;
    const std::vector<Hit> found = hits(c);
    std::string id;
    for (const Hit& h : found)
        if (!h.all && !h.ids.empty() && id.empty()) id = h.ids[0];
    const bool sound = std::any_of(found.begin(), found.end(), [](const Hit& h) { return !h.all; }) || c.verb({Do::Hear, Do::Sound, Do::Clear, Do::Detune, Do::Saturate, Do::Lack, Do::Extra, Do::Mask, Do::Clash, Do::Annoy, Do::Harsh}) || c.first(Kind::Tone) || c.first(Kind::Section) || c.first(Kind::Fx) || c.first(Kind::Loud) || c.first(Kind::Quiet) || c.first(Kind::Nice) || c.first(Kind::Poor);
    c.done();
    if (sound) return hear(id.empty() ? "todo" : "pista", id, id.empty() ? "todo" : "pista");
    ask("Eso no lo sé contestar. Puedo escuchar la canción y decirte cómo está, o hacer lo que me pidas con ella.", {{"Escúchala", "escucha la canción"}, {"Qué sabes hacer", "qué puedes hacer"}});
}

// Los volúmenes los pone la mezcla: lo que se ha pedido va detrás, sumado a lo que ella deje. Y el máster, el último, con todo ya en su sitio.
std::vector<ProducerStep> Reader::afterMix(const std::vector<ProducerStep>& s) const {
    const auto is = [&](const char* k) { return std::find_if(s.begin(), s.end(), [&](const ProducerStep& x) { return x.command == k; }); };
    const auto mix = is("producer.auto"), master = is("master.auto");
    if (mix == s.end() && master == s.end()) return s;
    const auto output = [](const std::string& c) {   // lo que no cambia cómo suena: va detrás del máster
        for (const char* p : {"render.", "project.", "transport.", "view.", "producer.", "midi.export"})
            if (c.rfind(p, 0) == 0) return true;
        return false;
    };
    std::vector<ProducerStep> head, levels, sound, tail;
    ProducerStep on;   // la pista elegida
    const auto put = [&](std::vector<ProducerStep>& to, const ProducerStep& x) {
        const auto last = std::find_if(to.rbegin(), to.rend(), [](const ProducerStep& y) { return y.command == "track.select"; });
        if (!on.arg.empty() && (last == to.rend() || last->arg != on.arg)) to.push_back(on);
        to.push_back(x);
    };
    Strs moved;
    for (auto x = s.begin(); x != s.end(); ++x) {
        if (x == mix || x == master) continue;
        if (x->command == "track.select") {
            on = *x;
            if (x + 1 == s.end()) put(tail, *x), tail.pop_back();
        } else if (mix != s.end() && x->command == "track.set_volume") {
            const bool fixed = std::any_of(acts_.begin(), acts_.end(), [&](const Act& a) { return a.kind == Act::Kind::Volume && a.absolute && std::find(a.ids.begin(), a.ids.end(), on.arg) != a.ids.end(); });
            const auto was = std::find_if(ctx_.tracks.begin(), ctx_.tracks.end(), [&](const ProducerTrack& t) { return t.id == on.arg; });
            if (fixed || was == ctx_.tracks.end()) {
                put(levels, *x);
            } else if (std::find(moved.begin(), moved.end(), on.arg) == moved.end()) {   // si se ha movido dos veces, de una
                moved.push_back(on.arg);
                const double by = double(track(on.arg)->volumeDb) - double(was->volumeDb);
                levels.push_back({"track.nudge_volume", number(by) + " " + on.arg, (by >= 0 ? "Subir " : "Bajar ") + name(on.arg) + " " + spoken(std::fabs(by)) + " dB sobre lo que deje la mezcla"});
            }
        } else if (mix != s.end() && x->command == "track.nudge_volume") {
            levels.push_back(*x);
        } else if (output(x->command) || !tail.empty()) {
            put(tail, *x);
        } else {
            put(x < (mix != s.end() ? mix : master) ? head : sound, *x);
        }
    }
    if (levels.empty() && sound.empty()) return s;
    std::vector<ProducerStep> out = std::move(head);
    const auto add = [&](std::vector<ProducerStep>& more) { out.insert(out.end(), more.begin(), more.end()); };
    if (mix != s.end()) out.push_back({"producer.auto", "none", goalText("producer.auto", "none")});
    add(levels), add(sound);
    if (mix == s.end()) out.push_back(*master);
    else if (mix->arg != "none") out.push_back({"master.auto", mix->arg, goalText("master.auto", mix->arg)});
    add(tail);
    return out;
}

void Reader::finish() {
    std::vector<ProducerStep>& s = r_.plan.steps;
    // "sube la voz en el estribillo y ponle reverb": subir, solo ahí; la reverb va en la pista entera, y se dice
    for (size_t k = 1; k < acts_.size(); ++k) {
        const Act &a = acts_[k], &was = acts_[k - 1];
        if (was.kind != Act::Kind::Section || (a.kind != Act::Kind::Fx && a.kind != Act::Kind::Send && a.kind != Act::Kind::Tone && a.kind != Act::Kind::Chain) || a.ids != was.ids) continue;
        note("Los efectos van en la pista entera: eso suena en toda la canción, no solo en esa parte.");
        break;
    }
    for (const std::string& w : strangers_) doubt(w);
    // "produce la canción y masteriza para Apple": un solo máster, con ese destino.
    const auto mix = std::find_if(s.begin(), s.end(), [](const ProducerStep& x) { return x.command == "producer.auto"; });
    const auto master = std::find_if(s.begin(), s.end(), [](const ProducerStep& x) { return x.command == "master.auto"; });
    if (mix != s.end() && master != s.end()) {
        const std::string preset = master->arg;
        s.erase(master);
        for (ProducerStep& x : s)
            if (x.command == "producer.auto") x.arg = preset, x.text = goalText(x.command, preset);
        for (Act& a : acts_)
            if (a.kind == Act::Kind::Master) a.what = "producer.auto", a.how = preset;
    }
    if (s.empty() && !r_.ask && r_.plan.reply.empty() && r_.plan.problems.empty() && r_.kind == Reply::Kind::Plan && !dropped_ && !cl_.empty()) {   // nadie ha dicho nada: se dice que no se ha entendido
        r_.lost = true;
        ask("No te he entendido: " + inQuotes(text_) + ". Dímelo de otra forma, o prueba con esto:", near(cl_.front()));
    }
    if (s.empty()) r_.doubts.clear();   // sin nada que hacer, no hay nada que confirmar
    if (!r_.doubts.empty() || !r_.plan.problems.empty() || r_.ask) r_.sure = false;
    if (!s.empty() && r_.plan.reply == "De eso no sé: lo mío es tu canción.") r_.plan.reply.clear();   // "esto está de locos, sube la voz": se hace, y ya está
    // Borrar o cerrar se pregunta siempre, por claro que esté.
    static const Set drastic = {"track.delete", "section.delete", "project.new", "project.close", "take.delete", "producer.undo_all", "mixer.reset", "app.quit"};
    if (std::any_of(s.begin(), s.end(), [](const ProducerStep& x) { return drastic.count(x.command) > 0; })) r_.sure = false;
    if (s.empty() && dropped_ && r_.kind == Reply::Kind::Plan && !r_.ask) {
        r_.kind = Reply::Kind::No;
        if (r_.plan.reply.empty()) say("Vale, no toco nada.");
    }
    if (s.empty() && pending_) return;   // una pregunta entre medias: lo propuesto sigue en pie
    talk_.proposed_ = s.empty() ? std::vector<Act>() : acts_;
    talk_.steps_ = s;
    talk_.run_ = s = afterMix(s);
}

// Lo mismo que 'a' en otras pistas, o más o menos cantidad ('times').
bool Reader::again(Act a, const Strs& ids, double times) {
    switch (a.kind) {
        case Act::Kind::Volume: volume(ids, a.absolute ? a.value : a.value * times, a.absolute); return true;
        case Act::Kind::Send: send(ids, a.value); return true;
        case Act::Kind::Tone: shape(ids, a.what, a.value * times); return true;
        case Act::Kind::Fx:   // con menos: el mismo, pero suave
            if (a.what == "tune" && ((!a.value && times < 1) || !a.how.empty())) tuneTo(ids, times < 1 ? "soft" : a.how);
            else if (!a.how.empty()) addFx(ids, a.what, a.how == "soft" ? -1 : 2);   // se le puso y luego se suavizó: aquí, ya suave
            else a.value ? moreFx(ids, a.what, a.value) : addFx(ids, a.what, times < 1 ? -1 : 0);
            return true;
        case Act::Kind::NoFx: dropFx(ids, a.what); return true;
        case Act::Kind::Pan:
            for (const std::string& id : ids) select(id), step("track.set_pan", number(a.value), name(id) + panText(a.value));
            act(a.kind, ids, a.value);
            return true;
        case Act::Kind::Mute:
            for (const std::string& id : ids) select(id), step("track.mute", a.what, (a.what == "on" ? "Silenciar " : "Volver a oír ") + name(id));
            act(a.kind, ids, 0, a.what);
            return true;
        case Act::Kind::Chain:
            for (const std::string& id : ids) select(id), step(a.what, a.how, "La misma cadena de voz en " + name(id));
            act(a.kind, ids, 0, a.what, a.how);
            return true;
        case Act::Kind::Section: sectionGain(a.what, ids, a.value * times); return true;
        case Act::Kind::Pitch: pitch(ids, a.value * times, a.what); return true;
        default: return false;
    }
}

// "...pero no toques la voz", "...y a la voz no le hagas nada": se queda como está. Si lo de antes iba a tocarla, ya no.
void Reader::leaveAlone(const Clause& c) {
    Strs keep;
    Clause who = c;   // "sin tocar la voz": de quien va detrás
    if (c.size() > 2 && c.t[0].w == "sin") who.set(std::vector<Token>(c.t.begin() + 2, c.t.end()));
    for (const Hit& h : hits(who))
        if (!h.all && !h.missing()) keep.insert(keep.end(), h.ids.begin(), h.ids.end());
    c.done();
    if (acts_.empty()) return say("Vale, eso lo dejo como está.");
    const Act a = acts_.back();
    if (keep.empty()) return;
    if (a.kind == Act::Kind::Master) return acts_.clear(), r_.plan.steps.clear(), closed_ = 0, keepOut(a.what, keep[0]);
    const auto kept = [&](const std::string& id) { return std::find(keep.begin(), keep.end(), id) != keep.end(); };
    const bool whole = !a.ids.empty() && a.ids[0] == "@master";
    if (!whole && std::none_of(a.ids.begin(), a.ids.end(), kept)) return;   // no la tocaba
    Strs ids = a.ids;
    if (whole) ids.clear();
    for (const ProducerTrack& t : ctx_.tracks)
        if (whole) ids.push_back(t.id);
    std::erase_if(ids, kept);
    acts_.pop_back();
    r_.plan.steps.resize(a.from), closed_ = a.from, sel_.clear(), tracks_ = ctx_.tracks;
    if (!ids.empty()) again(a, ids, 1);
}
// La mezcla y el máster son de todas las pistas: con una fuera, no.
void Reader::keepOut(const std::string& command, const std::string& id) {
    if (command == "master.auto") return ask("El mastering se hace sobre la canción entera ya mezclada: no puede dejar fuera " + name(id) + ". Lo que suene ahí se oirá un poco distinto, pero su pista no se toca.", {{"Masterizarla", "masteriza la canción"}, {"No, déjalo", "no"}});
    ask("La mezcla automática coloca todas las pistas a la vez: dejar fuera " + name(id) + " todavía no se puede. Masterizar sí, porque no toca ninguna pista.", {{"Mezclarla entera", "mezcla la canción"}, {"Solo masterizar", "masteriza la canción"}, {"Dime qué falla", "escucha la canción"}});
}

// "arregla lo primero", "todo menos lo del ruido", "arregla las tres cosas": de una lista que todavía no hay. Se escucha, y ya habrá de dónde elegir.
bool Reader::notHeard(Clause& c) {
    if (pending_) return false;   // "sube los dobles" "pero menos": va de lo propuesto
    if (i_ > 0 || cl_.size() > 2 || c.question || c.size() > 7 || !ctx_.hasProject || talk_.heard_) return false;
    static const Set nth = {"primero", "primera", "primer", "segundo", "segunda", "tercero", "tercera", "ultimo", "ultima", "primeros", "primeras", "ultimos", "ultimas"};
    static const Set polite = {"porfa", "favor", "por", "todo", "eso", "esto", "lo", "la", "los", "las", "de", "del", "el", "que", "me", "ya", "y", "cosas", "cosa", "si", "pero", "dale", "bueno", "vale", "ok", "esas", "esos", "tambien", "solo", "a", "tu", "fallos", "fallo", "problemas", "problema", "errores", "error"};
    const bool fix = c.verb({Do::Fix}) || (c.t[0].verb == Do::Add && c.t[0].w == "dale");
    const bool left = c.t[0].w == "todo" && c.any({"menos", "excepto", "salvo"}) && !ownVerb(c) && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun(); });                                  // "todo menos el brillo"
    const bool but = (c.join == "pero" && (c.has("no") || c.any({"menos", "lo del", "lo de la", "lo de los", "lo de las", "lo de"}) || cl_.size() == 2 || c.size() <= 2)) || (c.any({"si pero"}) && !ownVerb(c)) || (cl_.size() == 2 && next() && next()->join == "pero" && c.size() == 1 && c.t[0].w == "si" && next()->t.back().w == "no");   // "sí, pero lo del brillo no"
    const bool said = c.any({"que dijiste", "que dices", "que has dicho", "que me dijiste", "que encontraste", "que has encontrado", "que viste", "todo eso"});
    const bool some = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return nth.count(x.w) > 0; }) || (c.t.back().kind == Kind::Number && c.size() > 1 && article(c.t[c.size() - 2].w)) || (c.first(Kind::Number) && c.any({"cosas", "fallos", "problemas"})) || (c.size() == 1 && (c.t[0].clitic == "las" || c.t[0].clitic == "los"));
    const bool only = std::all_of(c.t.begin(), c.t.end(), [&](const Token& x) { return polite.count(x.w) > 0 || nth.count(x.w) > 0 || x.kind == Kind::Number || x.verb == Do::Fix || x.verb == Do::Tell || x.kind == Kind::Filler; });
    if (!(left || (but && (c.t.back().w != "si" || cl_.size() == 2)) || (fix && only && (some || said)))) return false;
    if (!talk_.last_.empty() && !said && !fix) return false;
    if (cl_.size() == 2 && next()) ++i_, cl_[i_].done();
    c.done();
    say("Todavía no la he escuchado, así que no tengo ninguna lista. La escucho, te digo qué falla y eliges qué arreglo.");
    return hear("todo", "", "todo"), true;
}

// "escúchala otra vez", "oye cómo quedó": oírla y decir cómo está, aunque lo último haya sido otra cosa. "Escucha la voz": ¿para contármelo, o para oírla tú?
bool Reader::hearIt(Clause& c) {
    const bool puts = c.t[0].verb == Do::Add && c.t[0].order && (c.t[0].clitic.ends_with("la") || c.t[0].clitic.ends_with("lo")), returns = c.size() <= 4 && c.t[0].verb == Do::Back && c.t.back().verb == Do::Add && (c.t.back().clitic.ends_with("la") || c.t.back().clitic.ends_with("lo"));   // "vuelve a ponerla"
    if (pending_ && talk_.proposed_.back().kind == Act::Kind::Mute && cl_.size() == 1 && c.size() <= 5 && (returns || puts) && hits(c).empty()) return c.done(), undoLast({}), true;   // "quita la guitarra" "ponla otra vez", y aún no se había quitado
    if (c.size() <= 5 && !c.question && (returns || (puts && c.any({"otra vez", "de nuevo", "desde el principio", "desde el inicio"}))) && !c.any({"mas", "menos"}) && hits(c).empty() && (talk_.last_.empty() || talk_.last_.back().kind != Act::Kind::Mute)) {   // "ponla otra vez": que suene desde el principio
        if (afterSolo(c)) return false;
        if (!needProject()) return true;
        c.done();
        step("transport.seek", "0", "Ir al principio"), step("transport.play", "", "Reproducir");
        return act(Act::Kind::Other), true;
    }
    if (c.question && c.size() <= 6 && hits(c).empty() && (c.any({"mejor o peor", "peor o mejor", "mejor o no", "bien o mal", "mejor que antes", "mejor ahora", "mejor asi", "peor que antes", "ha mejorado", "suena mejor"}))) {   // "¿quedó mejor o peor?"
        if (!needProject()) return true;
        return c.done(), hear("todo", "", "todo"), true;
    }
    const auto it = std::find_if(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Hear && (x.order || x.infinitive) && x.w.rfind("not", 0) != 0 && x.w.rfind("sient", 0) != 0; });
    if (it == c.t.end() || c.question || c.size() > 7 || c.first(Kind::Section) || c.first(Kind::Time) || c.first(Kind::Number) || c.first(Kind::Fx) || c.first(Kind::Tone) || c.verb({Do::Up, Do::Down, Do::Add, Do::Leave, Do::Want, Do::Remove, Do::Share, Do::Mask}) || c.any({"no", "sin", "desde", "donde", "referencia", "antes", "movil", "coche", "carro", "karaoke"})) return false;
    const std::vector<Hit> found = hits(c);
    const Hit* one = nullptr;
    for (const Hit& h : found)
        if (h.missing()) return false;
        else if (!h.all) one = &h;
    const bool again = c.any({"otra vez", "de nuevo", "una vez mas"}) || c.verb({Do::Back}), how = c.any({"como quedo", "como queda", "como ha quedado", "como esta", "como suena", "a ver"});
    if (one && !again && !how && it->order && cl_.size() == 1 && c.size() <= 4 && !c.any({"solo", "sola", "solos", "solas"})) {
        const std::string n = track(one->ids[0])->name;
        c.done();
        return ask("¿Te digo cómo está " + inQuotes(n) + ", o la dejo sola para que la oigas tú?", {{"Dime cómo está", "¿cómo suena " + n + "?"}, {"Dejarla sola", "deja sola " + n}}), true;
    }
    if (one || !(again || how)) return false;
    if (!needProject()) return true;
    c.done();
    return hear("todo", "", "todo"), true;
}

// "ponle", "sube la", "quiero que", "ponle eco en": se ha quedado a medias. Se pregunta por lo que falta y no se hace nada.
bool Reader::incomplete(Clause& c) {
    static const Set open = {"el", "la", "los", "las", "un", "una", "unos", "unas", "al", "del", "de", "en", "con", "que", "para", "por", "y", "sin", "mi"};
    const Token& z = c.t.back();
    if (c.t[0].w == "te" || (z.w == "una" && c.size() > 1 && c.t[c.size() - 2].w == "de") || (z.w == "mi" && c.size() > 1 && (c.t[c.size() - 2].w == "por" || c.t[c.size() - 2].w == "para" || c.t[c.size() - 2].w == "a"))) return false;   // "te quiero", "arréglalo de una", "hazlo por mí"
    // "quita esta parte", "repite ese trozo": ¿cuál? "Borra esto", "corta esto": ¿el qué?
    if (cl_.size() == 1 && !c.question && c.size() <= 4 && (c.verb({Do::Remove, Do::Repeat, Do::Cut}) || loops(c)) && c.any({"esta parte", "esa parte", "este trozo", "ese trozo", "este cacho", "ese cacho", "este pedazo", "ese pedazo"}) && !ctx_.sections.empty()) {
        const std::string does = loops(c) ? "pon en bucle " : c.verb({Do::Repeat}) ? "repite " : "quita ";
        std::vector<Option> o;
        for (const ProducerSection& x : ctx_.sections)
            if (o.size() < 10 && (does == "quita " || producerNormalize(x.name).rfind("final", 0) != 0)) o.push_back({x.name, does + x.name});
        c.done();
        return ask(does == "quita " ? "¿Qué parte quito?" : "¿Qué parte repito?", o), true;
    }
    if (cl_.size() == 1 && !c.question && c.size() == 2 && c.t[0].order && c.t[1].w == "esto" && talk_.last_.empty() && ctx_.hasProject && c.verb({Do::Remove, Do::Cut})) {
        const bool cut = c.t[0].verb == Do::Cut;
        c.done();
        if (cut) return ask("¿Qué corto?", {{"Partir el clip donde está el cursor", "corta aquí"}, {"El silencio del final", "quita el silencio del final"}, {"La canción, que dure menos", "hazla más corta"}}), true;
        std::vector<Option> o = {{"Lo último que se ha hecho", "deshaz"}};
        if (const ProducerTrack* const t = track(ctx_.selectedTrack)) o.push_back({"La pista " + inQuotes(t->name), "borra la pista " + t->name});
        return ask("¿Qué quito?", o), true;
    }
    if (cl_.size() == 1 && c.size() == 1 && z.verb == Do::Clean && z.order && !z.clitic.empty() && !lead().empty()) {   // "límpiala"
        const std::string n = track(lead())->name;
        c.done();
        return ask("¿Qué limpio?", {{"El ruido de la voz", "quita el ruido de " + n}, {"La voz, que se entienda mejor", "limpia " + n}, {"La canción entera", "que suene limpio"}}), true;
    }
    if (cl_.size() == 1 && c.size() == 1 && (z.w == "que" || z.w == "como")) return c.question = true, explain(c);   // "qué", sin signos
    if (cl_.size() != 1 || c.question || (z.w == "la" && c.any({"tono", "tonalidad", "en la", "a la"}) && !c.t[0].order) || c.any({"tono", "tonalidad"})) return false;
    const bool dangling = c.size() > 1 && z.verb == Do::None && open.count(z.w) > 0 && z.end > z.at && (c.t[0].verb != Do::None || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.order; }));
    static const std::set<Do> needs = {Do::Add, Do::Remove, Do::Change, Do::Make, Do::Want, Do::Take, Do::Leave, Do::Open};
    const bool lone = z.verb != Do::None && z.clitic != "la" && z.clitic != "lo" && !z.clitic.ends_with("las") && !z.clitic.ends_with("los") && !z.clitic.ends_with("lo") && !z.clitic.ends_with("la") && needs.count(z.verb) && z.w != "dale" && (z.order || z.verb == Do::Want);
    const bool bare_ = (lone || (c.size() == 1 && (z.w == "hazla" || z.w == "dejala"))) && std::all_of(c.t.begin(), c.t.end() - 1, [](const Token& x) { return x.verb == Do::None && (x.noun() || x.kind == Kind::Filler); });
    const bool some = c.size() <= 5 && c.has("algo") && c.t[0].verb == Do::Add && c.t[0].order && c.t[0].clitic.ends_with("le") && std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun() || x.w == "algo" || x.verb != Do::None || x.kind == Kind::Filler; });   // "ponle algo a la voz"
    const bool other = c.size() <= 3 && c.t[0].verb == Do::Change && c.t[0].order && c.t.back().w == "algo";   // "cámbiale algo"
    if (other) c.see(0, c.size());
    const bool swap = c.size() == 1 && (z.w == "cambiala" || z.w == "cambialo") && (!ctx_.beat.empty() || ctx_.song);
    if (swap) {
        c.done();
        return ask("¿Qué le cambio?", {{"Todo: otra parecida", "otra parecida"}, {"La melodía", "otra melodía"}, {"La batería", "otra batería"}, {"Más rápida", "más rápida"}}), true;
    }
    const bool any_ = c.size() == 2 && c.t[0].verb == Do::Make && c.t[0].order && c.t[0].w.rfind("ha", 0) == 0 && c.t[1].w == "algo";   // "hazme algo"
    if (any_) c.see(1, 2);
    if (!dangling && !bare_ && !some && !any_ && !other) return false;
    if (!ctx_.hasProject && !(z.verb == Do::Make || z.verb == Do::Want)) return needProject(), true;
    const Token* verb = nullptr;
    for (const Token& x : c.t)
        if (x.verb != Do::None && !verb) verb = &x;
    if (!verb || !(needs.count(verb->verb) || verb->verb == Do::Up || verb->verb == Do::Down)) return false;
    const std::vector<Hit> found = hits(c);
    std::string who;   // la pista de la que se habla
    for (const Hit& h : found)
        if (!h.all && !h.missing() && who.empty()) who = track(h.ids[0])->name;
    size_t end = c.size();
    while (end > 0 && open.count(c.t[end - 1].w)) --end;
    const std::string before = said(c, 0, end), voice = !who.empty() ? who : lead().empty() ? std::string("la voz") : track(lead())->name;
    c.done();
    if (dangling && end > 1 && !who.empty() && c.any({"en el", "en la", "en"})) {   // "sube la voz en el"
        std::vector<Option> o;
        for (const auto& [part, label] : {std::pair{"estribillo", "En el estribillo"}, {"verso", "En la estrofa"}})
            if (std::any_of(ctx_.sections.begin(), ctx_.sections.end(), [&](const ProducerSection& x) { return producerNormalize(x.name).rfind(part, 0) == 0; })) o.push_back({label, before + (*part == 'e' ? " en el estribillo" : " en la estrofa")});
        o.push_back({"En toda la canción", before});
        return ask("¿En qué parte?", o), true;
    }
    if (dangling && end > 1 && c.first(Kind::Fx)) {   // "ponle eco en"
        std::vector<Option> o;
        for (const ProducerTrack& t : tracks_)
            if (o.size() < 12) o.push_back({t.name, before + " a " + t.name});
        blank_ = before + " a \x01";
        return ask("¿A qué pista?", o), true;
    }
    const std::string music = group("beat").empty() ? std::string() : backing().empty() ? "la música" : track(backing()[0])->name;
    if (verb->verb == Do::Up || verb->verb == Do::Down) {
        const std::string v = verb->verb == Do::Up ? "sube " : "baja ";
        std::vector<Option> o = {{"La voz", v + "la voz"}};
        if (!music.empty()) o.push_back({"La música", v + music});
        o.push_back({"Toda la canción", v + "toda la canción 2 dB"});
        return ask(verb->verb == Do::Up ? "¿Qué subo?" : "¿Qué bajo?", o), true;
    }
    if (verb->verb == Do::Add) return ask(who.empty() ? "¿Qué le pongo, y a qué?" : "¿Qué le pongo a " + inQuotes(who) + "?", {{"Autotune", "ponle autotune a " + voice}, {"Eco", "ponle eco a " + voice}, {"Reverb", "ponle reverb a " + voice}, {"Más volumen", "sube " + voice}}), true;
    if (verb->verb == Do::Remove || verb->verb == Do::Take) return ask(who.empty() ? "¿Qué quito?" : "¿Qué le quito a " + inQuotes(who) + "?", {{"El ruido", "quita el ruido de " + voice}, {"El eco", "quita la reverb y el eco de " + voice}, {"Los efectos", "quita los efectos de " + voice}, {"Lo último que se ha hecho", "deshaz"}}), true;
    if (verb->verb == Do::Open) return ask("¿Qué abro?", {{"Otra canción", "abre un proyecto"}, {"El mezclador", "abre el mezclador"}, {"Las letras", "abre las letras"}, {"Un audio", "importa un audio"}}), true;
    if (verb->verb == Do::Change) return ask("¿Qué cambio?", {{"El tempo", "cambia el tempo"}, {"El tono", "cambia el tono"}, {"La base", "hazme una instrumental"}}), true;
    if (verb->verb == Do::Make && verb->clitic != "la") return ask("¿Qué te hago?", {{"Una instrumental", "hazme una instrumental"}, {"Coros con tu voz", "hazme coros con mi voz"}, {"Una canción con tu letra", "abre canción desde la letra"}}), true;
    return ask(verb->verb == Do::Want ? "¿Qué quieres que haga?" : "¿Cómo la quieres?", {{"Que la voz se oiga más", "sube la voz"}, {"Que suene mejor", "mejora la mezcla"}, {"Más rápida", "más rápida"}, {"Más corta", "hazla más corta"}}), true;
}

// «un poco más», «te has pasado», «lo mismo en los coros», «otra», «no, mejor...»: habla de lo último.
bool Reader::follow(Clause& c) {
    const auto quiet = [&](std::initializer_list<const char*> also = {}) {   // nada más que muletillas, "no", "eso" y lo que se diga
        return std::all_of(c.t.begin(), c.t.end(), [&](const Token& x) {
            return x.kind == Kind::Filler || x.kind == Kind::Degree || x.w == "no" || x.w == "nada" || x.verb == Do::Leave || std::any_of(also.begin(), also.end(), [&](const char* w) { return x.w == w; }) || x.verb == Do::Remove || x.verb == Do::Back || x.verb == Do::Undo;
        });
    };
    // "...y nada más", "..., pero sin pasarse", "..., pero sin petar": cómo hacer lo de antes, no otra cosa.
    if (i_ > 0 && !r_.plan.steps.empty() && c.size() <= 4 && ((c.size() == 1 && c.t[0].w == "solo") || (c.t[0].w == "sin" && hits(c).empty() && !c.first(Kind::Fx) && !c.first(Kind::Tone) && c.verb({Do::Hit, Do::Saturate, Do::Share, Do::Boom, Do::Clash})) || c.any({"sin pasarse", "sin pasarte", "sin exagerar", "sin que se pierda", "que no se pierda", "que no se pase"}) || c.has("ponle algo") || c.has("haz algo") || c.has("metele algo"))) return c.done(), true;
    // "quita la melodía, que me lía", "para, que tardas mucho": dice por qué
    static const Set mine = {"me", "te", "se", "nos", "le"};
    const auto slow = [](const Token& x) { return x.w.rfind("tard", 0) == 0 || x.w.rfind("aburr", 0) == 0 || x.w == "prisa"; };
    if (i_ > 0 && (r_.ask || !r_.plan.steps.empty()) && !c.question && c.size() > 1 && c.size() <= 7 && (c.t[0].w == "que" || c.t[0].w == "porque") && (states(c, 1) || std::any_of(c.t.begin(), c.t.end(), slow) || (mine.count(c.t[1].w) && c.size() == 3 && !c.t[2].wish)) && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return (x.order && !tells(x.verb)) || x.kind == Kind::Number || x.kind == Kind::Section; }) && !(amount(c).has && !amount(c).word)) return c.see(0, c.size()), true;
    // "no, el tono: no llego a las notas agudas": nombra de qué va, y lo dice detrás
    if (i_ > 0 && next() && c.size() <= 2 && c.t.back().w == "tono" && cl_[i_ - 1].t[0].w == "no") return c.done(), true;
    // "que la cante mi voz, la que entrené": dice cuál, y ya está dicho
    if (i_ > 0 && !r_.plan.steps.empty() && c.size() <= 5 && c.size() > 2 && c.t[1].w == "que" && (c.t[0].w == "la" || c.t[0].w == "el" || c.t[0].w == "los" || c.t[0].w == "las") && std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Filler || x.verb == Do::Other || x.verb == Do::Life; })) return c.done(), true;
    // "¿cuál pista está más alta?" "bájala": cuál es solo se sabe al medirlas
    if (talk_.heard_ && talk_.heard_->what == "pistas" && acts_.empty() && c.size() <= 4 && c.verb({Do::Up, Do::Down, Do::Mute, Do::Soften}) && !c.t[0].clitic.empty() && hits(c).empty()) {
        const std::string how = c.verb({Do::Up}) ? "sube " : c.verb({Do::Mute}) ? "calla " : "baja ";
        std::vector<Option> o;
        for (const ProducerTrack& t : tracks_)
            if (o.size() < 12) o.push_back({t.name, how + t.name});
        c.done();
        blank_ = how + "\x01";
        return ask("¿Cuál?", o), true;
    }
    // "baja el beat y deja el piano": el piano, como está.
    if (i_ > 0 && !acts_.empty() && c.t[0].verb == Do::Leave && c.t[0].order && std::all_of(c.t.begin() + 1, c.t.end(), [](const Token& x) { return x.noun() || (x.kind == Kind::Filler && x.verb == Do::None) || x.w == "igual" || x.w == "tranquilo" || x.w == "tranquila" || x.w == "quieto" || x.w == "quieta" || x.w == "tal" || x.w == "cual"; }) && c.first(Kind::Track)) {
        if (acts_.back().kind == Act::Kind::Mute && acts_.back().what == "on")   // "calla todo y deja la voz": esa no
            for (const Hit& h : hits(c))
                for (const std::string& id : h.ids) {
                    std::vector<ProducerStep>& s = r_.plan.steps;
                    for (size_t k = 0; k + 1 < s.size(); ++k)
                        if (s[k].command == "track.select" && s[k].arg == id && s[k + 1].command == "track.mute") s.erase(s.begin() + long(k), s.begin() + long(k) + 2), std::erase(acts_.back().ids, id), sel_.clear(), closed_ = s.size();
                }
        return c.done(), true;
    }
    // "quiero un saxo", "más bajito", "quítalo": no se ha puesto nada, y no va de otra pista.
    if (talk_.topic_ == "falta" && acts_.empty() && r_.plan.steps.empty() && c.size() <= 4 && !c.question && hits(c).empty() && (level(c) || c.verb({Do::Remove, Do::Leave, Do::Down}))) {
        const bool off = c.verb({Do::Remove, Do::Leave});
        c.done();
        topic_ = "falta";
        return say(off ? "Vale. No llegué a poner nada, así que no hay nada que quitar." : "Todavía no he puesto nada. Dime con qué instrumento, y luego lo bajo o lo subo."), true;
    }
    // Un "arréglalo" o un "averígualo" detrás de lo que ya se ha atendido: "ladra un perro en el 1:30, sácalo".
    if (i_ > 0 && !acts_.empty() && acts_.back().kind == Act::Kind::Volume && complained_ && acts_.back().value < 0 && !acts_.back().ids.empty() && acts_.back().ids[0][0] != '@' && c.size() <= 2 && c.t[0].verb == Do::Remove && (c.t[0].clitic.ends_with("la") || c.t[0].clitic.ends_with("lo") || c.t[0].clitic.ends_with("las") || c.t[0].clitic.ends_with("los")) && cl_[i_ - 1].verb({Do::Annoy, Do::Extra, Do::Like, Do::Clash})) {
        Act last = acts_.back();
        acts_.pop_back();
        r_.plan.steps.resize(last.from);
        closed_ = last.from, complained_ = false;
        sel_.clear();
        tracks_ = ctx_.tracks;
        c.done();
        last.kind = Act::Kind::Mute, last.what = "on", last.how.clear();
        return again(last, last.ids, 1), true;
    }
    if (i_ > 0 && (r_.ask || !r_.plan.steps.empty()) && c.size() <= 2 && !c.t[0].clitic.empty() && c.verb({Do::Remove, Do::Take, Do::Fix, Do::Clean, Do::Tell, Do::Check, Do::Cut}) && !ownVerb(cl_[i_ - 1]) && !(!acts_.empty() && acts_.back().kind == Act::Kind::Volume && !complained_)) return c.done(), true;
    if (i_ > 0 && c.size() == 1 && c.t[0].w == "no" && next() && !acts_.empty()) {   // "sube la voz, no, mejor baja el beat"
        r_.plan.steps.clear();
        acts_.clear();
        tracks_ = ctx_.tracks;
        sel_.clear(), about_.clear();
        closed_ = 0, complained_ = false;
        return c.see(0, 1), true;
    }
    if (i_ > 0 && !acts_.empty() && (acts_.back().kind == Act::Kind::Fx || acts_.back().kind == Act::Kind::Send) && !acts_.back().ids.empty() && c.size() <= 9 && hits(c).empty() && !c.first(Kind::Fx) && c.any({"ultima palabra", "ultimas palabras", "ultima silaba", "ultima frase", "final de cada frase", "final de las frases", "final de la frase", "unas palabras", "algunas palabras"})) {   // "mete eco, pero que repita nada más la última palabra"
        const Act last = acts_.back();
        const std::string n = track(last.ids[0])->name, what = last.kind == Act::Kind::Send ? "reverb" : fxName(last.what);
        acts_.pop_back();
        r_.plan.steps.resize(last.from);
        closed_ = last.from;
        sel_.clear();
        tracks_ = ctx_.tracks;
        c.done(), c.any({"solo", "repita", "ultima", "palabra"});
        return ask("El efecto va en la pista entera: solo en unas palabras, todavía no.", {{"Un poco de " + what + " en toda " + inQuotes(n), "ponle un poco de " + what + " a " + n}}), true;
    }
    if (i_ > 0 && !acts_.empty()) {   // "súbela, pero no mucho"; "ponle autotune, que no se note"
        const Act last = acts_.back();
        const bool some = c.size() <= 6 && c.any({"no mucho", "no tanto", "no demasiado", "sin pasarse", "sin pasarte", "sin molestar", "sin que moleste", "sin que tape", "sin tapar", "sin exagerar", "solo un poco", "un poco", "un poquito", "poquito"}) && std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return (x.verb == Do::None && (x.kind == Kind::Filler || x.kind == Kind::Degree || x.w == "no" || x.w == "pasarse" || x.w == "sin" || x.w == "solo")) || x.verb == Do::Annoy || x.verb == Do::Mask || x.w == "exagerar"; });
        if (last.kind == Act::Kind::Volume && last.value < 0 && c.size() <= 4 && c.has("no") && hits(c).empty() && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.wish && (x.verb == Do::Annoy || x.verb == Do::Mask || x.verb == Do::Clash); })) return c.done(), true;   // "que los coros acompañen, pero no molesten": ya se han bajado
        const bool heard = !some && (last.kind == Act::Kind::Fx || last.kind == Act::Kind::Send) && c.any({"note", "noten", "oiga", "oigan", "escuche", "escuchen"}) && hits(c).empty();
        const bool soft = some || c.any({"no", "poco", "casi", "apenas"});
        if (some || heard) {
            c.any({"mucho", "mucha", "bien", "bastante", "demasiado", "solo"});
            if (last.kind != Act::Kind::Volume && last.kind != Act::Kind::Send && last.kind != Act::Kind::Tone && last.kind != Act::Kind::Fx) return true;
            if (heard && last.what == "tune") {
                for (const std::string& id : last.ids) select(id), step("fx.set", soft ? "tune speed 60" : "tune speed 0", soft ? "Que no se note" : "Que se note mucho");
                return closed_ = r_.plan.steps.size(), true;
            }
            acts_.pop_back();
            r_.plan.steps.resize(last.from);
            closed_ = last.from;
            sel_.clear();
            tracks_ = ctx_.tracks;
            Act now = last;
            if (last.kind == Act::Kind::Send) now.value += soft ? -4 : 4;
            return last.kind == Act::Kind::Fx && last.value == 0 ? addFx(last.ids, last.what, soft ? -1 : 2) : void(again(now, last.ids, last.absolute ? 1 : soft ? 0.5 : 2)), true;
        }
    }
    if (i_ > 0 && !acts_.empty() && !(cl_[0].size() == 1 && cl_[0].t[0].w == "no")) {
        // Dentro de la misma petición: "la voz se oye poco, súbela" ya está hecho.
        const bool same = c.size() <= 2 && !c.t[0].clitic.empty() && !ownVerb(cl_[i_ - 1]) && c.verb({Do::Remove, Do::Fix, Do::Clean, Do::Up, Do::Down, Do::Soften, Do::Align, Do::Tune}) && !amount(c).has && hits(c).empty();
        if (same && (complained_ || acts_.back().kind != Act::Kind::Volume || (acts_.back().value < 0 ? c.verb({Do::Down, Do::Soften}) : c.verb({Do::Up})))) return true;
    }
    if (i_ > 0 && !acts_.empty() && c.size() <= 5 && c.has("no") && c.verb({Do::Like}) && !ownVerb(c)) return true;   // "repítelo, que no me convence"
    // "lleva mucho eco | quítale un poco": ya se le ha quitado
    if (i_ > 0 && !acts_.empty() && c.size() <= 4 && !c.t[0].clitic.empty() && c.verb({Do::Remove, Do::Down, Do::Soften}) && (acts_.back().kind == Act::Kind::Fx || acts_.back().kind == Act::Kind::Send || acts_.back().kind == Act::Kind::Tone) && !ownVerb(cl_[i_ - 1]) && hits(c).empty() && !c.first(Kind::Fx) && !c.first(Kind::Tone) && (c.size() == 1 || amount(c).word)) return c.done(), true;
    // Un "bien" entre medias no pide nada: "perfecto, ahora baja el beat".
    if (cl_.size() == 1 && !c.question && !pending_ && c.size() <= 5 && c.any({"ahora si", "asi mejor", "mejor asi", "mucho mejor", "ahora mejor", "asi si", "ahi si", "eso si", "ahora suena mejor", "ahora esta mejor", "ahora se oye mejor"}) && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun() || x.order || x.wish; })) return c.done(), say("Me alegro. ¿Qué más hacemos?"), true;
    static const Set praise = {"ahora", "mucho", "perfecto", "perfecta", "genial", "bien", "vale", "guay", "si", "ahi", "eso", "es", "ya", "asi", "me", "gusta", "encanta", "mola", "muy", "mejor", "ok", "brutal", "listo", "lista", "esta", "queda", "acabada", "terminada", "buenisimo", "joya"};
    if (cl_.size() > 1 && c.size() <= 4 && std::all_of(c.t.begin(), c.t.end(), [&](const Token& x) { return praise.count(x.w); })) {
        c.see(0, c.size());
        return true;
    }
    if (i_ > 0 && !acts_.empty() && !c.question && c.size() <= 6 && c.first(Kind::Nice) && !c.has("no") && std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Nice || x.kind == Kind::Degree || (x.kind == Kind::Filler && !x.order) || (x.wish && (x.verb == Do::Sound || x.verb == Do::Other)); })) return c.see(0, c.size()), true;   // "hazme un corrido, pero que esté bien perrón"
    if (i_ == 0 && next() && c.size() <= 4 && c.any({"la misma", "el mismo", "igual"}) && !ownVerb(c) && hits(c).empty()) return c.see(0, c.size()), true;   // "quiero la misma, pero con piano"
    if (i_ > 0 && !r_.plan.steps.empty() && r_.plan.steps.back().command == "history.undo" && c.size() <= 4 && (c.verb({Do::Leave, Do::Remove, Do::Back}) || c.any({"como estaba", "como antes"}))) return c.done(), true;   // "no, déjalo como estaba": ya está
    // "bórralo y haz otro": lo que sigue ya lo cambia
    if (c.size() <= 2 && c.verb({Do::Remove}) && !c.t[0].clitic.empty() && next() && next()->verb({Do::Make, Do::Change}) && next()->any({"otro", "otra", "otros", "otras"})) return c.done(), true;
    // "no me gustó lo que hiciste": deshacer
    if (acts_.empty() && r_.plan.steps.empty() && !c.question && c.has("no") && c.verb({Do::Like}) && c.any({"lo que hiciste", "lo que has hecho", "lo que le hiciste", "lo que le has hecho", "lo que le pusiste", "como lo dejaste", "como la dejaste", "el cambio"})) return c.done(), undoLast("Deshacer lo último"), true;
    // "antes sonaba mejor", "déjalo como estaba": deshacer, aunque lo de antes no lo hiciera yo.
    if (acts_.empty() && r_.plan.steps.empty() && !c.question && c.any({"como estaba", "como estaban", "como antes", "mejor antes", "estaba antes", "mas antes", "antes sonaba", "antes estaba", "antes era", "lo de antes", "antes me gustaba", "antes molaba"}) && !c.first(Kind::Number) && !c.any({"pero", "vuelve a poner", "que antes"}) && !c.verb({Do::Up, Do::Down, Do::Compare})) {
        c.done();
        if (c.first(Kind::Compose) && next() && ownVerb(*next())) return true;
        return undoLast("Volver a como estaba"), true;
    }
    if (acts_.empty() && r_.plan.steps.empty() && c.has("no") && c.verb({Do::Like}) && next() && next()->any({"como estaba", "como antes"})) return c.done(), true;   // "no me gusta cómo quedó, déjalo como estaba"
    const std::vector<Act>& L = pending_ ? talk_.proposed_ : talk_.last_;
    // "¿dónde desafino?" "arréglalo": lo que se preguntó
    if (acts_.empty() && r_.plan.steps.empty() && talk_.heard_ && c.size() <= 3 && quiet({"arreglalo", "arreglala", "arreglamelo", "arreglamela", "arregla", "corrigelo", "corrigela", "corrige", "solucionalo", "afinala", "afinalo"}) && c.verb({Do::Fix, Do::Tune})) {
        const Act h = *talk_.heard_;
        c.done();
        if (h.what == "desafina" && !h.ids.empty()) return addFx(h.ids, "tune"), true;
        if (h.what == "volumen") return goal("master.auto", "streaming"), true;
        if (h.what == "recortes") return volume({"@master"}, -3, false), true;
        if (h.what == "tono" || h.what == "tempo") return ask("¿Qué quieres que arregle?", {{"La afinación de la voz", "afina la voz"}, {"La mezcla", "mejora la mezcla"}}), true;
        if (!h.ids.empty() && vocal(h.ids[0])) return say("Le pongo efectos a su medida: nivel, eses, brillo y ruido."), select(h.ids[0]), step("vocal.chain", "pop", "Escuchar " + name(h.ids[0]) + " y ponerle una cadena a su medida"), act(Act::Kind::Chain, h.ids, 0, "vocal.chain", "pop"), true;
        return goal("producer.auto", "streaming"), true;
    }
    // "esa guitarra está fea, sácala": que no suene
    if (i_ > 0 && acts_.empty() && r_.plan.steps.empty() && !about_.empty() && about_[0][0] != '@' && !c.question && c.size() <= 2 && c.t[0].order && (c.t[0].verb == Do::Remove || c.t[0].verb == Do::Take) && (c.t[0].clitic.ends_with("la") || c.t[0].clitic.ends_with("lo") || c.t[0].clitic.ends_with("las") || c.t[0].clitic.ends_with("los")) && !cl_[i_ - 1].first(Kind::Fx) && !cl_[i_ - 1].first(Kind::Tone) && !cl_[i_ - 1].any({"ruido", "ruidos", "silencio", "pitido", "zumbido"})) {
        const Strs ids = about_;
        c.done();
        for (const std::string& id : ids) select(id), step("track.mute", "on", "Silenciar " + name(id));
        return act(Act::Kind::Mute, ids, 0, "on"), true;
    }
    // "hazme coros, ponlos bajitos y a los lados": los que se acaban de crear
    if (i_ > 0 && !acts_.empty() && acts_.back().kind == Act::Kind::Voices && !c.question && c.size() <= 6 && !c.first(Kind::Fx) && !c.first(Kind::Section)) {
        const std::vector<Hit> f = hits(c);
        const bool them = f.empty() ? (!ownVerb(c) || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.clitic.ends_with("los") || x.clitic.ends_with("las"); })) : f.size() == 1 && (f[0].noun == "dobles" || f[0].noun == "coros");
        if (them && c.any({"los lados", "a los lados", "a cada lado", "por los lados", "en los lados", "abiertos", "abiertas"})) return c.done(), true;   // ya salen uno a cada lado
        if (const int way = them ? level(c) : 0; way) {
            const Amount m = amount(c);
            const double by = way * (m.has ? std::clamp(std::fabs(m.v), 0.5, 12.0) : 3);
            const Act kept = acts_.back();
            c.done();
            step("vocal.parts_level", number(by), std::string("Y dejar las voces nuevas ") + (by < 0 ? "más bajas" : "más altas"));
            closed_ = r_.plan.steps.size();
            return true;
        }
    }
    // "quita el eco de la voz y pónselo a los coros": el eco
    if (c.t[0].verb == Do::Add && (c.t[0].clitic == "selo" || c.t[0].clitic == "sela" || c.t[0].clitic == "selos" || c.t[0].clitic == "selas") && !c.question && !c.first(Kind::Fx) && !c.first(Kind::Tone) && c.size() <= 6) {
        const Act* const o = !acts_.empty() ? &acts_.back() : !L.empty() ? &L.back() : nullptr;
        if (o && (o->kind == Act::Kind::Fx || o->kind == Act::Kind::NoFx || o->kind == Act::Kind::Send) && o->what != "todos") {
            const Act was = *o;
            Strs ids;
            if (!targets(c, ids, Aim::Voice, false)) return true;
            c.done();
            if (acts_.empty() && pending_) resume(L.size());
            const std::string what = was.kind == Act::Kind::Send ? "reverb" : was.what;
            return what == "reverb" ? send(ids, was.kind == Act::Kind::Send ? was.value : -14) : addFx(ids, what), true;
        }
    }
    // "¿qué tal suena la voz?" "¿y los coros?"
    if (talk_.heard_ && acts_.empty() && r_.plan.steps.empty() && cl_.size() == 1 && c.size() <= 4 && !ownVerb(c) && (c.join == "y" || c.has("y") || c.any({"ahora", "tambien"})))
        if (const std::vector<Hit> f = hits(c); f.size() == 1 && !f[0].all && !f[0].missing() && !c.first(Kind::Fx) && !level(c)) {
            c.done();
            select(f[0].ids[0]);
            step("producer.listen", "pista", "Escuchar " + name(f[0].ids[0]) + " y decirte cómo está");
            return act(Act::Kind::Heard, {f[0].ids[0]}, 0, "pista"), true;
        }
    // "repite el estribillo" "otra vez": lo mismo que se acaba de hacer
    static const Set oncemore = {"otra", "otro", "vez", "de", "nuevo", "mas", "repitelo", "repite", "repitela", "una", "uno", "y", "dale", "hazlo", "venga"}, doable = {"section.repeat", "section.copy", "clip.repeat", "history.undo", "history.redo", "song.again", "section.halve"};
    const std::vector<ProducerStep>& just = pending_ ? talk_.steps_ : talk_.did_;
    if (acts_.empty() && r_.plan.steps.empty() && !just.empty() && !c.question && c.size() <= 4 && std::all_of(c.t.begin(), c.t.end(), [&](const Token& x) { return oncemore.count(x.w) > 0; }) && c.any({"otra vez", "de nuevo", "otro mas", "otra mas", "uno mas", "una mas", "repitelo", "repitela", "otra", "otro"}) && std::all_of(just.begin(), just.end(), [&](const ProducerStep& s) { return doable.count(s.command) > 0; })) {
        c.done(), c.see(0, c.size());
        r_.plan.steps = just;
        if (pending_) r_.plan.steps.insert(r_.plan.steps.end(), just.begin(), just.end());   // aún sin hacer: las dos
        closed_ = r_.plan.steps.size();
        return act(L.empty() ? Act::Kind::Other : L.back().kind, L.empty() ? Strs() : L.back().ids, L.empty() ? 0 : L.back().value, L.empty() ? std::string() : L.back().what), acts_.back().from = 0, true;
    }
    // "ponle eco" "¿a quién?"
    if (c.size() <= 4 && c.any({"a quien", "a cual", "a que pista", "a quien se lo has puesto", "a cual se lo has puesto"}) && !L.empty() && !L.back().ids.empty() && L.back().ids[0][0] != '@') return c.done(), say("A " + name(L.back().ids[0]) + "."), true;
    if (L.empty() && acts_.empty() && r_.plan.steps.empty() && c.size() <= 6 && c.verb({Do::Remove}) && c.has("eso") && quiet()) return ask("¿Deshago lo último?", {{"Sí, deshazlo", "deshaz"}, {"No, déjalo así", "déjalo así"}}), true;   // "quita eso", y no he hecho nada
    if (L.empty() || !acts_.empty() || !r_.plan.steps.empty()) return false;
    const Act a = L.back();
    if (!c.question && c.size() <= 4 && (a.kind == Act::Kind::Volume || a.kind == Act::Kind::Tone || a.kind == Act::Kind::Pan || a.kind == Act::Kind::Pitch) && !a.absolute && a.value != 0 && c.any({"al reves", "lo contrario", "al contrario", "todo lo contrario"}) && hits(c).empty()) {   // "sube la voz" "no, al revés": lo hecho, y otro tanto
        c.done(), c.see(0, c.size());
        if (pending_) resume(L.size() - 1);
        return again(a, a.ids, a.kind == Act::Kind::Pan || pending_ ? -1 : -2), true;
    }
    const auto redo = [&](const std::function<void()>& f) {   // si aún no se ha hecho, cambia la propuesta
        if (pending_) resume(L.size() - 1);
        f();
        return true;
    };
    const std::vector<Hit> found = hits(c);
    const bool noun = std::any_of(found.begin(), found.end(), [](const Hit& h) { return !h.all; }), fx = c.first(Kind::Fx) != nullptr;
    const Amount m = amount(c);
    const bool more = c.has("mas") || c.any({"un poco", "otro poco"}), less = c.has("menos");
    // "sube la voz" "pero los coros no": esos, como estaban
    if (!c.question && noun && c.size() <= 4 && c.t.back().w == "no" && !ownVerb(c) && !fx && found.size() == 1 && !found[0].all && !found[0].missing()) {
        Strs back;
        for (const std::string& id : found[0].ids)
            if (std::find(a.ids.begin(), a.ids.end(), id) != a.ids.end()) back.push_back(id);
        c.done();
        if (back.empty()) return say("Vale, " + name(found[0].ids[0]) + " se queda como está."), true;
        if (back.size() == a.ids.size() || a.kind != Act::Kind::Volume || a.absolute) return undoLast("Dejar lo de antes como estaba"), true;
        return redo([&] { volume(back, -a.value, false); });
    }
    // "suena peor", "la has liado": como estaba
    if (!c.question && !noun && !fx && c.size() <= 6 && c.any({"suena peor", "esta peor", "quedo peor", "ha quedado peor", "se oye peor", "va peor", "es peor", "mucho peor", "peor que antes", "lo has empeorado", "la has empeorado", "la cagaste", "la has cagado", "la has liado", "la liaste"})) return c.done(), undoLast("Volver a como estaba"), true;
    // "sigue muy baja", "no se nota", "no ha hecho nada": lo mismo, un poco más
    const bool still = c.any({"sigue", "siguen"}), same0 = c.any({"sigue igual", "siguen igual", "suena igual", "esta igual", "se oye igual", "no se nota", "no se nota nada", "todavia poco", "aun poco", "muy poco", "se queda corto", "se queda corta", "me sabe a poco", "no es suficiente", "no noto nada", "no noto la diferencia", "no se oye la diferencia", "no hizo nada", "no ha hecho nada", "no has hecho nada", "no hiciste nada", "no cambio nada", "no ha cambiado nada", "no funciono", "no ha funcionado", "no sirvio", "no ha servido", "sigue sin oirse", "sigue sin escucharse", "sigue sin notarse", "sigue sin entenderse", "siguen sin oirse"});
    const bool little = c.size() == 1 && c.t[0].w == "poco";   // "sube la voz" "poco"
    if (!c.question && !noun && !fx && c.size() <= 5 && (a.kind == Act::Kind::Fx || a.kind == Act::Kind::Send) && c.any({"se nota mucho", "se nota demasiado", "se nota bastante", "se nota mas de la cuenta", "se oye mucho", "canta mucho", "canta demasiado"})) return c.done(), redo([&] { a.kind == Act::Kind::Send ? send(a.ids, a.value - 4) : pending_ && a.value == 0 ? void(again(a, a.ids, 0.5)) : moreFx(a.ids, a.what, -1); });   // "afina la voz" "se nota mucho"
    if (pending_ && !c.question && !noun && !fx && c.size() <= 7 && (same0 || little || (still && level(c)))) return c.done(), say("Es que todavía no lo he hecho. Dime «sí», o toca «Hacerlo»."), true;
    if (pending_ && a.kind == Act::Kind::Music && !c.question && c.size() <= 7 && c.verb({Do::Like}) && c.has("no") && (c.first(Kind::Compose) || noun)) return c.done(), say("Todavía no la he hecho. Dime «sí», o toca «Hacerlo», y luego cambio lo que no te guste."), true;   // "hazme un trap" "no me gusta la batería"
    // "hazme un beat de trap" "más oscuro", "a 140", "con guitarra": aún no está hecho, y así sale ya como se quiere
    if (pending_ && a.kind == Act::Kind::Music && a.what == "beat.create" && !a.said.empty() && !c.question && aiWords(c).first == 0 && aiWords(c).second == c.size()) {   // "que suene de verdad"
        const std::string text = a.said;
        c.done();
        return redo([&] {
            std::string list;
            for (const std::string& u : beat::parseRequest(text).understood) list += (list.empty() ? "" : " · ") + u;
            step("beat.create", text, "Crear una instrumental. " + list);
            step("music_ai.play", "", "Y que la toque la IA de música");
            act(Act::Kind::Music, {}, 0, "beat.create"), acts_.back().said = text;
        });
    }
    if (pending_ && a.kind == Act::Kind::Music && a.what == "beat.create" && !a.said.empty() && !c.question && c.size() <= 8 && !c.first(Kind::Section) && !fx && (!ownVerb(c) || c.verb({Do::Make, Do::Add, Do::Want, Do::Change, Do::Remove, Do::Faster, Do::Slower}))) {
        const std::string both = a.said + ", " + beatWords(said(c, 0, c.size()), false);
        const beat::ParsedRequest was = beat::parseRequest(a.said), now = beat::parseRequest(both);
        if (now.notUnderstood.size() <= was.notUnderstood.size() && beat::requestToText(now.request) != beat::requestToText(was.request)) {
            c.done();
            return redo([&] {
                std::string list;
                for (const std::string& u : now.understood) list += (list.empty() ? "" : " · ") + u;
                step("beat.create", both, "Crear una instrumental. " + list);
                act(Act::Kind::Music, {}, 0, "beat.create"), acts_.back().said = both;
            });
        }
    }
    if (!c.question && !noun && !fx && !pending_ && c.size() <= 7 && (same0 || little || (still && level(c)))) {
        const int way = same0 || little ? 0 : level(c);
        const bool volume_ = (a.kind == Act::Kind::Volume && !a.absolute) || a.kind == Act::Kind::Section;
        if (volume_ || ((same0 || little) && (a.kind == Act::Kind::Tone || a.kind == Act::Kind::Send || a.kind == Act::Kind::Fx))) {
            c.done();
            const double by = a.kind == Act::Kind::Send ? 4 : 2, sign = way ? way : a.value < 0 ? -1 : 1;
            if (a.kind == Act::Kind::Volume) return volume(a.ids, sign * by, false), true;
            if (a.kind == Act::Kind::Section) return sectionGain(a.what, a.ids, sign * by), true;
            if (a.kind == Act::Kind::Tone) return shape(a.ids, a.what, sign * by), true;
            if (a.kind == Act::Kind::Send) return send(a.ids, a.value + by), true;
            return moreFx(a.ids, a.what, 1), true;
        }
        if (same0) {
            c.done();
            const std::vector<Talk::Deed> did = talk_.deeds(ctx_);
            return ask((did.empty() ? std::string("Lo último sí está hecho.") : "Lo último que hice: " + did.back().text + ".") + " ¿Qué hago?", {{"Escucharla y decirte qué falla", "escucha la canción"}, {"Deshacerlo", "deshaz"}}), true;
        }
    }

    if (c.t[0].w == "no" && c.size() > 3 && !c.question && c.any({"solo en"})) {   // "quita los coros" "no, solo en el verso"
        Clause n;
        n.join = c.join;
        n.set(std::vector<Token>(c.t.begin() + 1, c.t.end()));
        if (placeOnly(n)) c.set(std::move(n.t));
    }
    // "sube los dobles" "pero solo en el coro": se deja donde se dice y en lo demás vuelve a como estaba.
    if (placeOnly(c) && !c.question) {
        std::string who;
        const std::string where = sectionOf(c, &who);
        if (where.empty()) return true;
        c.done();
        const auto here = [&](double db) {
            if (pending_) resume(L.size() - 1);
            sectionGain(where, a.ids, db);
            return true;
        };
        const bool whole = !a.ids.empty() && a.ids[0] == "@master";
        if (a.kind == Act::Kind::Volume && !a.absolute && !whole) {
            if (!pending_)
                for (const std::string& id : a.ids)
                    if (ProducerTrack* t = track(id)) {
                        const double was = double(t->volumeDb) - a.value;
                        select(id), step("track.set_volume", number(was), name(id) + " vuelve a " + decibels(was) + " en lo demás");
                        t->volumeDb = float(was);
                    }
            return here(a.value);
        }
        if (a.kind == Act::Kind::Mute && a.what == "on" && !whole) {
            if (!pending_)
                for (const std::string& id : a.ids) select(id), step("track.mute", "off", "Volver a oír " + name(id) + " en lo demás");
            return here(-60);
        }
        if (a.kind == Act::Kind::Section) return here(a.value);
        if (a.kind == Act::Kind::Fx || a.kind == Act::Kind::Send || a.kind == Act::Kind::Tone || a.kind == Act::Kind::NoFx || a.kind == Act::Kind::Chain) return ask("Los efectos van en la pista entera; por partes, todavía no. ¿Lo dejo en toda la canción?", {{"Déjalo así", "déjalo así"}, {"Quítalo", "deshaz"}}), true;
    }

    // "ponle eco" "pero solo al final de las frases": por trozos, no.
    if ((a.kind == Act::Kind::Fx || a.kind == Act::Kind::Send || a.kind == Act::Kind::Tone) && !c.question && !ownVerb(c) && ((c.has("solo") && c.any({"frase", "frases", "palabra", "palabras", "finales"})) || (c.size() <= 5 && c.any({"solo al final", "solo en el final", "solo al principio", "solo en el medio", "nada mas al final"})))) {
        c.done();
        return ask("El efecto va en la pista entera: solo en unas palabras, todavía no. ¿Lo dejo así?", {{"Déjalo así", "déjalo así"}, {"Que se note menos", "un poco menos"}, {"Quítalo", "deshaz"}}), true;
    }

    // "no, los dobles", "no, mejor el piano": lo mismo, pero ahí; la de antes, como estaba.
    const auto elsewhere_ = [&](Clause& n) {
        Strs ids;
        if (!targets(n, ids, Aim::Any, false)) return true;
        n.see(0, n.size());
        if (pending_) resume(L.size() - 1);
        else undoLast("Dejar lo de antes como estaba");
        return again(a, ids, 1);
    };
    const auto justNames = [&](Clause& n) {
        const std::vector<Hit> f = hits(n);
        return n.size() <= 6 && !f.empty() && std::none_of(f.begin(), f.end(), [](const Hit& h) { return h.all || h.missing(); }) && !ownVerb(n) && !level(n) && !amount(n).has && !n.first(Kind::Fx) && !n.first(Kind::Tone) && !n.first(Kind::Section) && !n.first(Kind::Compose) && !n.first(Kind::Style);
    };
    const bool same_ = a.kind == Act::Kind::Volume || a.kind == Act::Kind::Mute || a.kind == Act::Kind::Fx || a.kind == Act::Kind::NoFx || a.kind == Act::Kind::Send || a.kind == Act::Kind::Tone || a.kind == Act::Kind::Pan;
    // "y el puente": lo mismo en otra parte
    if (a.kind == Act::Kind::Section && !noun && !fx && !c.question && c.size() <= 5 && !ownVerb(c) && !level(c) && !c.first(Kind::Tone) && c.first(Kind::Section) && c.first(Kind::Section)->val != "partes" && (c.join == "y" || c.any({"tambien", "lo mismo", "igual"}))) {
        const std::string where = sectionOf(c);
        if (where.empty()) return true;
        if (pending_) resume(L.size());
        c.done();
        return sectionGain(where, a.ids, a.value), true;
    }
    if (same_ && c.size() <= 4 && producerNormalize(text_).rfind("mejor ", 0) == 0 && cl_.size() == 1 && justNames(c)) return elsewhere_(c);   // "baja la guitarra" "mejor el piano"
    if (same_ && c.t[0].w == "no" && c.size() > 1 && std::count_if(c.t.begin(), c.t.end(), [](const Token& x) { return x.w == "no"; }) == 1 && justNames(c)) return elsewhere_(c);
    if (same_ && c.size() <= 10 && c.any({"no era", "ahi no", "ahi no era", "en esa no", "en ese no", "a esa no", "a ese no", "esa no", "ese no", "no es ahi", "era en", "era a", "era para", "me equivoque", "queria decir", "quise decir"}) && found.size() == 1 && !found[0].all && !found[0].missing() && !ownVerb(c) && !level(c) && !c.first(Kind::Fx) && !c.first(Kind::Section)) {
        if (std::find(a.ids.begin(), a.ids.end(), found[0].ids[0]) != a.ids.end()) return c.done(), undoLast("Dejar lo de antes como estaba"), true;   // "ay no, en la guitarra no"
        return elsewhere_(c);
    }
    static const Set wrong = {"no", "perdon", "perdona", "perdone", "digo"};
    if (same_ && c.size() == 1 && wrong.count(c.t[0].w) && i_ + 2 == cl_.size() && next()->join == "," && justNames(cl_[i_ + 1])) return c.see(0, 1), ++i_, elsewhere_(cl_[i_]);
    if (same_ && c.size() > 1 && c.t[0].w != "no" && wrong.count(c.t[0].w) && justNames(c)) return elsewhere_(c);   // "perdón, el beat"
    if (const size_t k = c.t[0].w == "no" ? size_t(std::find_if(c.t.begin() + 1, c.t.end(), [](const Token& x) { return x.w == "no"; }) - c.t.begin()) : c.size(); same_ && k + 1 < c.size() && found.size() == 2 && found[0].from < k && found[1].from > k && found[0].ids == a.ids && !ownVerb(c)) {   // "no la voz no el beat"
        Clause n;
        n.set(std::vector<Token>(c.t.begin() + long(k) + 1, c.t.end()));
        c.done();
        return elsewhere_(n);
    }

    // "no, mejor cien", "no 2": era otra cantidad.
    const auto instead = [&](const Amount& k) {
        if (a.kind == Act::Kind::Tempo && !a.how.empty()) return redo([&] { step("project.speed", number(k.v), "Que la canción vaya a " + number(k.v) + " BPM"), act(a.kind, {}, k.v, "", a.how); });   // "ponlo a 95" "no, mejor 100"
        if (a.kind == Act::Kind::Tempo) return redo([&] { step("project.set_tempo", number(k.v), "Tempo a " + number(k.v) + " BPM"), act(a.kind, {}, k.v); });
        const double want = k.absolute ? k.v : a.value < 0 ? -k.v : k.v;
        return redo([&] { pending_ || a.absolute || k.absolute ? volume(a.ids, want, a.absolute || k.absolute) : volume(a.ids, want - a.value, false); });
    };
    if (c.t[0].w == "no" && c.size() >= 2 && c.size() <= 5 && found.empty() && m.has && !m.word && !ownVerb(c) && ((a.kind == Act::Kind::Tempo && m.v >= 40 && m.v <= 300) || a.kind == Act::Kind::Volume)) return c.done(), instead(m);
    // "quita el primer estribillo" "no, el último", "baja el beat en el verso" "no, en el estribillo": lo mismo, en otra parte.
    if (const bool gain = a.kind == Act::Kind::Section; c.t[0].w == "no" && (gain || (a.kind == Act::Kind::Other && a.what.rfind("section.", 0) == 0))) {
        const bool apart = c.size() == 1 && next();
        Clause n;
        n.set(apart ? next()->t : std::vector<Token>(c.t.begin() + 1, c.t.end()));
        if (const std::string where = n.size() ? otherPart(n, gain ? a.what : a.how) : std::string(); !where.empty()) {
            c.see(0, c.size());
            if (apart) ++i_, cl_[i_].see(0, cl_[i_].size());
            std::string text = a.said;
            if (const size_t at = text.find(a.how); !gain && at != std::string::npos) text.replace(at, a.how.size(), where);
            if (pending_) resume(L.size() - 1);
            else undoLast("Dejar lo de antes como estaba");
            if (gain) return sectionGain(where, a.ids, a.value), true;
            step(a.what, where, text);
            act(Act::Kind::Other, {}, 0, a.what, where), acts_.back().said = text;
            return true;
        }
    }
    // "no, tres": era otra cantidad.
    if (c.t[0].w == "no" && next() && (c.size() == 1 || (c.size() == 2 && c.t[1].w == "mejor"))) {
        const Clause& n = *next();
        if (a.kind == Act::Kind::Mute && hits(n).empty() && n.size() <= 3 && n.verb({Do::Add, Do::Back, Do::On})) return c.see(0, c.size()), true;   // "quita la guitarra" "no, mejor ponla"
        const Amount k = amount(n);
        if (n.size() <= 3 && k.has && !k.word && hits(n).empty() && (a.kind == Act::Kind::Volume || a.kind == Act::Kind::Tempo)) {
            ++i_;
            n.see(0, n.size());
            c.see(0, 1);
            return instead(k);
        }
        c.see(0, c.size());
        undoLast("Deshacer lo último");
        return true;
    }
    const bool only = !ownVerb(c) && !noun && !fx && !c.first(Kind::Tone) && !c.first(Kind::Section) && !c.first(Kind::Compose) && !c.first(Kind::Style) && !c.first(Kind::Platform) && !c.first(Kind::Instrument);

    if (c.any({"como estaba", "como antes", "mejor antes", "estaba antes", "mas antes", "vuelve atras", "lo de antes", "al tempo de antes", "el tempo de antes", "a la velocidad de antes", "la velocidad de antes", "al tono de antes", "el tono de antes", "al volumen de antes", "como sonaba"}) ||
        (only && (c.verb({Do::Like}) || c.any({"feo", "horrible", "fatal", "mierda", "que mal"})) && (c.has("no") || !c.verb({Do::Like})))) {
        if (a.kind == Act::Kind::Compose && next() && (next()->verb({Do::Try, Do::Make, Do::Change}))) return true;   // la siguiente dice qué hacer
        c.done();
        undoLast("Volver a como estaba");
        return true;
    }
    if (a.kind == Act::Kind::Volume && !a.ids.empty() && a.ids[0] != "@master" && c.size() <= 3 && (c.t[0].w == "mejor" || c.t[0].w == "no" || producerNormalize(text_).rfind("mejor ", 0) == 0) && c.t.back().verb == Do::Remove && (c.t.back().clitic.ends_with("la") || c.t.back().clitic.ends_with("lo") || c.t.back().clitic.ends_with("las") || c.t.back().clitic.ends_with("los"))) {   // "baja la guitarra" "mejor quítala": la guitarra, no el cambio
        c.done();
        return redo([&] {
            for (const std::string& id : a.ids) select(id), step("track.mute", "on", "Silenciar " + name(id));
            act(Act::Kind::Mute, a.ids, 0, "on");
        });
    }
    if (!noun && !fx && c.size() <= 6 && c.t[0].verb == Do::Remove && !c.t[0].clitic.empty() && !c.first(Kind::Tone) && !c.first(Kind::AnyFx) && !c.first(Kind::Section) && !m.has) {   // "quítalo, que no me gusta"
        c.see(0, c.size());
        if (!pending_ && !a.how.empty() && (a.kind == Act::Kind::Fx || a.kind == Act::Kind::Send) && !c.has("eso")) return dropFx(a.ids, a.kind == Act::Kind::Send ? "reverb" : a.what), true;   // "ponle eco" "menos" "mejor quítaselo": el eco, no el "menos"
        return undoLast("Quitar lo último que hice"), true;
    }
    if (!noun && !fx && c.size() <= 7 && !c.first(Kind::Tone) && quiet() && ((c.verb({Do::Remove, Do::Undo}) && (c.has("eso") || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return !x.clitic.empty(); }))) || (c.has("no") && c.verb({Do::Leave})))) return c.done(), undoLast(c.verb({Do::Leave}) ? "Dejarlo como estaba" : "Quitar lo último que hice"), true;   // "uy no no quita eso", "bueno no, déjalos"
    if (a.kind == Act::Kind::Pitch && !noun && !fx && c.size() <= 4 && !c.first(Kind::Number) && !c.any({"tono", "semitono"}) && !less && c.any({"otro mas", "otra mas", "uno mas", "otra vez", "otro igual", "otro tanto"})) {   // "súbela un tono" "otro más"
        c.done();
        return redo([&] {
            pitch(a.ids, a.what == "clip.pitch" || pending_ ? a.value * 2 : a.value, a.what);
            acts_.back().how = a.how;
            if (a.how == "key") shiftKey(int(pending_ ? a.value * 2 : a.value));
        });
    }
    if (a.kind == Act::Kind::Pitch && !noun && !fx && c.any({"tono", "semitono", "semitonos", "tonos"}) && c.first(Kind::Number) && (more || less || c.any({"otra vez"}))) {   // "otro medio tono más"
        const double by = std::round(c.first(Kind::Number)->num * (c.any({"semitono", "semitonos"}) ? 1 : 2)) * (less ? -1 : 1) * (a.value < 0 ? -1 : 1);
        c.done();
        return redo([&] {
            pitch(a.ids, a.what == "clip.pitch" || pending_ ? a.value + by : by, a.what);
            acts_.back().how = a.how;
            if (a.how == "key") shiftKey(int(pending_ ? a.value + by : by));
        });
    }
    if (a.kind == Act::Kind::Pan && noun && c.any({"al otro lado", "otro lado", "lado contrario"})) {   // "la guitarra a la izquierda" "y el piano al otro lado"
        Strs ids;
        if (!targets(c, ids, Aim::Any, false)) return true;
        if (pending_) resume(L.size());
        Act b = a;
        b.value = -a.value;
        c.done();
        return again(b, ids, 1);
    }
    if (a.kind == Act::Kind::Pan && !noun && !fx && !ownVerb(c) && c.size() <= 4 && (more || less || c.any({"no tanto", "demasiado"})) && !c.any({"izquierda", "derecha", "centro"})) {   // "a la izquierda" "un poco menos"
        const double by = (less || c.any({"no tanto", "demasiado"}) ? -1 : 1) * (c.any({"mucho"}) ? 30 : 15);
        Act b = a;
        b.value = (a.value < 0 ? -1 : 1) * std::clamp(std::fabs(a.value) + by, 5.0, 100.0);
        c.done();
        return redo([&] { again(b, a.ids, 1); });
    }
    if (a.kind == Act::Kind::Pan && c.any({"al otro lado", "otro lado", "al reves", "lado contrario"})) return redo([&] { again([&] { Act b = a; b.value = -a.value; return b; }(), a.ids, 1); });
    if (a.kind == Act::Kind::Mute && !noun && c.verb({Do::Back, Do::On, Do::Add})) return c.any({"otra vez", "de nuevo"}), redo([&] { again([&] { Act b = a; b.what = a.what == "on" ? "off" : "on"; return b; }(), a.ids, 1); });

    // "hazla más rápida" "más", "no tanto", "menos": desde como iba
    if (a.kind == Act::Kind::Tempo && !a.how.empty() && only && found.empty() && c.size() <= 4 && !c.first(Kind::Number) && (more || less || c.any({"otra vez", "no tanto", "pasaste", "has pasado", "demasiado", "demasiada", "tanto", "tanta"})) && !c.any({"rapido", "rapida", "lento", "lenta"})) {
        const double was = std::atof(a.how.c_str()), by = a.value - was, small = c.any({"un poco", "un poquito", "poquito"}) ? 0.5 : 1;
        const bool back = less || c.any({"no tanto", "pasaste", "has pasado", "demasiado", "demasiada", "tanto", "tanta"});
        const double to = std::round(back ? was + by / 2 : a.value + by * small);
        c.done();
        return redo([&] {
            step("project.speed", number(to), std::string("Que la canción vaya ") + (back ? (by > 0 ? "algo más lenta" : "algo más rápida") : by > 0 ? "todavía más rápida" : "todavía más lenta") + ": a " + number(to) + " BPM");
            act(a.kind, {}, to, "", back ? number(was) : number(a.value));
        });
    }
    if (c.any({"pasaste", "has pasado", "te pasas"})) c.see(0, c.size());   // "te has pasado tres pueblos"
    // Te has pasado. "Ponle eco" "muy poquito": también
    const bool half = !c.question && !noun && !fx && c.size() <= 5 && c.any({"la mitad", "a la mitad"}) && !c.first(Kind::Section) && (c.verb({Do::Remove, Do::Down, Do::Leave, Do::Add}) || !ownVerb(c));   // "ponle eco" "quítale la mitad"
    if (half || c.any({"no tanto", "no tanta", "pasaste", "has pasado", "pasado", "te pasas"}) || (only && c.size() <= 4 && !more && !less && c.any({"muy poquito", "muy poco", "poquito", "apenas", "casi nada", "leve", "levecito", "suavecito"})) || (only && c.any({"demasiado", "demasiada", "tanto", "tanta", "tantos", "tantas", "es mucho", "es mucha", "mucho no", "eso es mucho"}) && !more)) {
        if (a.kind == Act::Kind::Volume && !a.absolute) return redo([&] { pending_ ? again(a, a.ids, 0.5) : again(a, a.ids, -0.5); });
        if (a.kind == Act::Kind::Tone) return redo([&] { again(a, a.ids, pending_ ? 0.5 : -0.5); });
        if (a.kind == Act::Kind::Send) return redo([&] { send(a.ids, a.value - 4); });
        if (a.kind == Act::Kind::Fx) return redo([&] {
            if (pending_ && a.value == 0) again(a, a.ids, 0.5);   // aún no está puesto: que sea menos
            else moreFx(a.ids, a.what, pending_ ? a.value * 0.5 : a.value < 0 ? 1 : -1);
        });
        if (a.kind == Act::Kind::Section) return redo([&] { sectionGain(a.what, a.ids, pending_ ? a.value * 0.5 : -a.value * 0.5); });
        if (a.kind == Act::Kind::Master) return c.done(), redo([&] { goal(a.what, "apple"); });
        undoLast("Deshacer lo último");
        return true;
    }
    if (a.kind == Act::Kind::Fx && !noun && !fx && !ownVerb(c) && c.size() <= 4 && c.any({"mas suave", "mas natural", "mas discreto", "mas disimulado", "mas flojo", "mas suavecito"})) return redo([&] { a.what == "tune" ? tuneTo(a.ids, "soft") : moreFx(a.ids, a.what, -1); });   // "ponle autotune", "más suave"
    if (a.kind == Act::Kind::Master && !noun) {
        const Token* p = c.first(Kind::Platform);
        const bool loud = c.first(Kind::Loud) || c.any({"volumen", "duro", "cana"}), soft = c.first(Kind::Quiet) || c.first(Kind::Tone);
        if (p && !ownVerb(c)) return redo([&] { goal(a.what, p->val); });
        if (!ownVerb(c) && more && (loud || soft)) return redo([&] { goal(a.what, loud ? "loud" : "apple"); });
    }
    // "ponle eco" "más corto", "más fuerte": del eco, no de la voz
    if (a.kind == Act::Kind::Fx && only && c.size() <= 4 && (c.any({"mas corto", "mas corta", "mas largo", "mas larga", "menos largo", "menos corto"}) || (more && c.first(Kind::Loud)))) {
        const double d = c.any({"mas corto", "mas corta", "menos largo"}) ? -1 : 1;
        c.done();
        if (pending_ && a.value == 0) return redo([&] { again(a, a.ids, 1), moreFx(a.ids, a.what, d); });
        return redo([&] { moreFx(a.ids, a.what, pending_ ? a.value + d : d); });
    }
    if (a.kind == Act::Kind::Send && only && c.size() <= 4 && more && c.first(Kind::Loud)) return c.done(), redo([&] { send(a.ids, a.value + 4); });
    // «un poco más», «mucho menos», «más, más», «dale más»
    const bool repeats = c.size() <= 4 && !noun && !fx && ((c.t[0].verb == Do::Make && !c.t[0].clitic.empty() && c.any({"otra vez", "de nuevo", "una vez mas"})) || (c.t[0].verb == Do::Repeat && (!c.t[0].clitic.empty() || c.any({"eso", "lo mismo"}))));   // "hazlo otra vez", "repite eso"
    const bool push = only || repeats || (c.verb({Do::Add}) && !noun && !fx && !c.first(Kind::Tone) && c.size() <= 3);
    const bool softer = c.first(Kind::Quiet) != nullptr;   // "más bajito": baja, se hubiera subido o bajado
    if (push && (more || less || repeats || c.any({"otra vez", "de nuevo", "mas mas"})) && !(softer && a.kind != Act::Kind::Volume) && !c.first(Kind::Loud) && !c.any({"rapido", "rapida", "lento", "lenta", "despacio", "deprisa"})) {
        const double small = c.any({"un poco", "un poquito", "pelin", "otro poco", "algo mas", "algo menos", "poquito"}) ? 0.5 : 1, big = c.any({"mucho", "mucha", "bastante"}) ? 2 : 1, way = less ? -1 : 1;
        const bool twice = repeats || c.any({"otra vez", "de nuevo"});
        if (!pending_ && !less && ((a.kind == Act::Kind::Section && a.value <= -40) || (a.kind == Act::Kind::Mute && a.what == "on"))) return c.done(), say(a.kind == Act::Kind::Mute ? "Ya no se oye nada: está en silencio." : "Ahí ya no se oye nada: está en silencio."), true;
        if (a.kind == Act::Kind::Volume) {
            double base = a.absolute ? 1 : std::max(1.0, std::fabs(a.value));
            if (small < 1) base = 1;
            const double plus = m.has && !m.word ? m.v : base * big * (less && !softer && base > 1 && big == 1 ? 0.5 : 1);   // "pero menos": la mitad, no como estaba
            const double d = softer ? (less ? plus : -plus) : (a.absolute || a.value >= 0 ? 1 : -1) * way * plus;
            return redo([&] { volume(a.ids, pending_ ? a.value + d : d, pending_ && a.absolute); });
        }
        if (a.kind == Act::Kind::Send) return redo([&] { send(a.ids, a.value + way * 4 * small * big); });
        if (a.kind == Act::Kind::Tone) return redo([&] { shape(a.ids, a.what, (pending_ ? a.value : 0) + (a.value >= 0 ? 1 : -1) * way * 2 * small * big); });
        if (a.kind == Act::Kind::Fx) {
            c.any({"largo", "larga", "corto", "corta"});
            const double d = way * small * big;
            if (!pending_ || a.value) return redo([&] { moreFx(a.ids, a.what, pending_ ? a.value + d : d); });
            return redo([&] { again(a, a.ids, 1), moreFx(a.ids, a.what, d); });
        }
        if (a.kind == Act::Kind::Section) return redo([&] { sectionGain(a.what, a.ids, pending_ ? a.value + (a.value >= 0 ? 1 : -1) * way : (a.value >= 0 ? 1 : -1) * way * small * big); });
        if (twice) return redo([&] { again(a, a.ids, 1); });
        if (a.kind == Act::Kind::Music && !less && !a.said.empty() && !pending_ && !c.any({"dure", "dura", "duren", "larga", "largo", "corta", "corto"})) {   // "más perreo" "más todavía"
            step(a.what, a.said, "Todavía más: " + inQuotes(a.said)), act(a.kind, {}, 0, a.what, a.how), acts_.back().said = a.said;
            return c.done(), true;
        }
    }
    // «y a los coros también», «lo mismo en el beat», «ahora la voz»
    const bool also = c.any({"tambien", "lo mismo", "igual", "tampoco"}) || (!c.join.empty() && i_ == 0), plain = (!ownVerb(c) || (c.t[0].verb == Do::Make && c.any({"lo mismo", "eso mismo", "igual"}))) && noun && !fx && !c.first(Kind::Tone) && !c.first(Kind::Compose) && !c.first(Kind::Section) && !level(c) && !c.first(Kind::Loud) && !c.first(Kind::Quiet);
    if (noun && !fx && (plain && (also || c.size() <= 4)) && c.t[0].w != "sin" && c.t[0].w != "con" && !(a.kind == Act::Kind::Mute && c.any({"solo", "sola", "solos", "solas"}))) {
        Strs ids;
        if (!targets(c, ids)) return true;
        if (pending_) resume(L.size());
        Act b = a;
        const bool softer = less || c.any({"poca", "poco"});
        if (b.kind == Act::Kind::Send && (softer || (more && !m.has))) b.value += softer ? -4 : 4;
        if (m.has && !m.word && b.kind == Act::Kind::Volume) b.value = m.absolute ? m.v : (a.value < 0 ? -m.v : m.v), b.absolute = m.absolute;
        if (again(b, ids, (b.kind == Act::Kind::Volume || b.kind == Act::Kind::Fx) && softer ? 0.5 : 1)) return true;
    }
    // «otra», «prueba con trap», «más movida»
    if (a.kind == Act::Kind::Compose && !noun) {
        const Token* y = c.first(Kind::Style);
        const bool other = c.any({"otra", "otro", "otras", "otros", "distinta", "distinto", "diferente"}) || (c.verb({Do::Change}) && !c.first(Kind::Compose)) || c.verb({Do::Try});
        const bool calm = c.any({"tranquila", "tranquilo", "suave", "simple", "sencilla", "menos notas"}), busy = c.any({"movida", "movido", "rapida", "animada", "animado", "cargada", "mas notas"});
        if (!c.first(Kind::Compose) && (other || calm || busy)) return redo([&] { composeStep(a.what, y ? y->val : calm ? "pocas" : busy ? "muchas" : a.how, true); });
    }
    return false;
}

// "...y al coro", "...y reverb": sin verbo propio, sigue la orden de antes.
bool Reader::inherit(Clause& c) {
    if (acts_.empty() || ownVerb(c)) return false;
    const Act a = acts_.back();
    if (a.kind == Act::Kind::Other || a.kind == Act::Kind::Compose || a.kind == Act::Kind::Master) return false;
    const std::vector<Hit> found = hits(c);
    if (a.kind == Act::Kind::Section && found.empty() && c.size() <= 5 && c.first(Kind::Section) && c.first(Kind::Section)->val != "partes" && !level(c) && !c.first(Kind::Tone)) {   // "sube el estribillo" "y el puente"
        const std::string where = sectionOf(c);
        if (where.empty()) return true;
        c.done();
        return sectionGain(where, a.ids, a.value), true;
    }
    if (found.empty() || found[0].all) return false;
    c.any({"igual", "tambien", "lo mismo", "asi"});   // "y el beat igual"
    Strs ids;
    if (!targets(c, ids, Aim::Any, false)) return true;
    Act b = a;
    if ((a.kind == Act::Kind::Section || a.kind == Act::Kind::Volume) && !a.absolute && c.any({"menos", "mas"})) b.value = std::fabs(a.value) * (c.has("menos") ? -1 : 1);
    if (const Amount m = amount(c); m.has && a.kind == Act::Kind::Volume) b.absolute = m.absolute, b.value = m.absolute ? m.v : (a.value < 0 ? -1 : 1) * m.v;
    return again(b, ids, 1);
}

// Nadie lo ha entendido: se pregunta por lo que falta, no "no te entiendo" a secas.
bool Reader::lost(Clause& c) {
    if (offTopic(c, false) || (foreign(c) && hits(c).empty() && !c.verb({Do::Up, Do::Down, Do::Remove, Do::Cut, Do::Mix}))) return c.done(), (cl_.size() > 1 && !r_.plan.steps.empty() ? unsure() : void()), say("De eso no sé: lo mío es tu canción."), false;
    const std::vector<Hit> found = hits(c);
    for (const Hit& h : found)
        if (h.missing()) return !missing(c, h.noun);
    const Hit* h = nullptr;
    for (const Hit& x : found)
        if (!x.all && !h) h = &x;
    if (h && next() && std::none_of(next()->t.begin(), next()->t.end(), [](const Token& x) { return x.noun(); })) {   // "los coros, bájalos"; "la guitarra casi ni la pongas, muy bajita"
        about_ = h->ids;
        if (ownVerb(c)) unsure();
        return true;
    }
    if (h && i_ == 0 && cl_.size() == 2 && bare(c) && bare(*next())) {   // "la voz y el beat", y nada más
        const std::vector<Hit> also = hits(*next());
        if (!also.empty() && !also[0].all && !also[0].missing()) {
            const std::string a = track(h->ids[0])->name, b = also[0].ids.size() > 1 ? "la música" : track(also[0].ids[0])->name;
            next()->done(), ++i_, c.done();
            return ask("¿Qué hago con " + inQuotes(a) + " y " + inQuotes(b) + "?", {{"Que se oiga más " + inQuotes(a), "sube " + a + " y baja " + b}, {"Que se oiga más " + inQuotes(b), "sube " + b + " y baja " + a}, {"Subir las dos", "sube " + a + " y " + b}, {"Mezclarlo todo", "mezcla la canción"}}), false;
        }
    }
    if (h && c.size() <= 3 && c.t[0].verb == Do::Add && c.t[0].order && c.t.back().noun() && c.t[c.size() - 2].verb != Do::None && !vocal(h->ids[0]) && h->noun != "beat") {   // "ponle guitarra", y ya hay una
        const std::string n = track(h->ids[0])->name, what = said(c, h->from, h->to);
        c.done();
        return ask("Ya hay una pista " + inQuotes(n) + ". ¿La subo, o pongo otra?", {{"Subirla", "sube " + n}, {"Otra pista de " + what, "crea una pista de " + what}, {"Oír la que hay", "deja sola " + n}}), false;
    }
    if (h) {
        const std::string n = track(h->ids[0])->name;
        about_ = h->ids;
        if (c.verb({Do::Move}) && c.size() <= 5) return ask("¿Hacia dónde muevo " + inQuotes(n) + "?", {{"Un pelín antes", "adelanta " + n + " 30 ms"}, {"Un pelín después", "retrasa " + n + " 30 ms"}, {"A la izquierda", "pon " + n + " a la izquierda"}, {"A la derecha", "pon " + n + " a la derecha"}}), false;
        if (vocal(h->ids[0]) && ((c.verb({Do::Like}) && c.has("no")) || c.any({"odio"})) && c.size() <= 5) return ask("¿Qué hacemos con " + inQuotes(n) + "?", {{"Que suene mejor", "arregla " + n}, {"Grabar otra toma", "otra toma"}, {"Cambiarla por otra voz", "convierte " + n + " con otra voz"}}), false;
        std::vector<Option> o = {{"Subirla", "sube " + n}, {"Bajarla", "baja " + n}};
        if (vocal(h->ids[0])) o.push_back({"Que suene mejor", "arregla " + n});
        else if (h->noun == "beat" && c.verb({Do::Like})) o.push_back({"Hacer otra base", "hazme una instrumental"});
        for (const auto& [part, label] : {std::pair{"melod", "melodía"}, {"acorde", "armonía"}, {"bajo", "línea de bajo"}})   // lo que ha hecho SURGE se puede rehacer
            if ((!ctx_.beat.empty() || ctx_.song) && producerNormalize(n).rfind(part, 0) == 0 && !ctx_.song) o.insert(o.begin(), {std::string("Otra ") + label, std::string("cambia ") + (*part == 'b' ? "el bajo" : *part == 'a' ? "los acordes" : "la melodía")});
        o.push_back({"Oírla sola", "deja sola " + n});
        o.push_back({"Silenciarla", "silencia " + n});
        talk_.asked_ = h->ids;
        r_.vague = !r_.ask && r_.plan.steps.empty();
        if (const Token* const x = stranger(c)) return ask("No sé qué quieres decir con " + inQuotes(said(x->at, x->end)) + ". ¿Qué le hago a la pista " + inQuotes(n) + "?", o), false;
        return ask("¿Qué le hago a la pista " + inQuotes(n) + "?", o), false;
    }
    for (size_t i = 0; i + 1 < c.size(); ++i)
        if (article(c.t[i].w) && (c.t[i + 1].kind == Kind::None || c.t[i + 1].kind == Kind::Plain) && c.t[i + 1].verb == Do::None && c.t[i + 1].w.size() >= 4 && ownVerb(c)) return !missing(c, said(c.t[i + 1].at, c.t[i + 1].end));
    const std::string words = said(c, 0, c.size());
    if (r_.plan.steps.empty() && cl_.size() == 1 && std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Degree || x.kind == Kind::Filler || x.kind == Kind::Common; }) && c.size() <= 3) return ask("¿A qué te refieres con " + inQuotes(words) + "? Dime la pista o qué quieres cambiar.", near(c)), false;
    r_.lost = true;
    if (r_.ask && r_.plan.steps.empty()) return false;   // ya se ha preguntado algo: con una pregunta basta
    if (!r_.plan.steps.empty() || cl_.size() > i_ + 1) note("Esto no lo he entendido: " + inQuotes(words) + ".");
    else r_.vague = true, ask("No te he entendido: " + inQuotes(words) + ". Dímelo de otra forma, o prueba con esto:", near(c));
    return false;
}

// De cada palabra que sí se ha reconocido, lo que se sabe hacer con ella: cuatro como mucho, y lo de siempre solo si no hay nada mejor.
std::vector<Option> Reader::near(const Clause& c) const {
    std::vector<Option> o;
    const auto add = [&](const std::string& label, const std::string& request) {
        if (o.size() < 4 && std::none_of(o.begin(), o.end(), [&](const Option& x) { return x.label == label; })) o.push_back({label, request});
    };
    const auto is = [&](std::initializer_list<const char*> w) { return std::any_of(c.t.begin(), c.t.end(), [&](const Token& x) { return std::any_of(w.begin(), w.end(), [&](const char* k) { return x.w == k; }); }); };
    const auto does = [&](std::initializer_list<Do> v) { return std::any_of(c.t.begin(), c.t.end(), [&](const Token& x) { return x.verb != Do::None && std::find(v.begin(), v.end(), x.verb) != v.end(); }); };
    const auto kind = [&](Kind k) -> const Token* {
        for (const Token& x : c.t)
            if (x.kind == k) return &x;
        return nullptr;
    };
    if (!ctx_.hasProject || tracks_.empty()) {
        for (const Option& x : starts()) add(x.label, x.request);
        return o;
    }
    const bool made = !ctx_.beat.empty() || ctx_.song;
    const std::string voice = lead().empty() ? std::string() : track(lead())->name, music = group("beat").empty() ? std::string() : backing().empty() ? "la música" : track(backing()[0])->name;
    std::string named;
    for (const Hit& h : hits(c))
        if (!h.all && !h.missing() && named.empty()) named = track(h.ids[0])->name;
    const std::string who = !named.empty() ? named : voice;
    const auto part = [&](const char* p) { return std::any_of(ctx_.sections.begin(), ctx_.sections.end(), [&](const ProducerSection& x) { return producerNormalize(x.name).rfind(p, 0) == 0; }); };
    if (const Token* f = kind(Kind::Fx); f && !who.empty()) {
        const std::string what = fxName(f->val);
        add("Poner " + what + " a " + inQuotes(who), "ponle " + what + " a " + who), add("Quitar " + what + " de " + inQuotes(who), "quita " + what + " de " + who);
    }
    if (is({"larga", "largo", "dure", "dura", "alarga", "duracion"}) || does({Do::Lengthen})) {
        add(made ? "Hacerla más larga" : "Repetir el estribillo al final", made ? "hazla más larga" : part("estribillo") ? "repite el estribillo al final" : "hazla más larga");
        add("Hacerla más corta", "hazla más corta");
    }
    if (is({"corta", "corto", "minuto", "minutos"}) || does({Do::Shorten, Do::Cut})) add("Hacerla más corta", "hazla más corta"), add("Quitar el silencio del final", "quita el silencio del final");
    if (const Token* p = kind(Kind::Section); p && p->val != "partes" && part("estribillo")) add("Ir al estribillo", "llévame al estribillo"), add("Darle más fuerza al estribillo", "sube el estribillo 2 dB");
    if (is({"rapido", "rapida", "lento", "lenta", "tempo", "velocidad", "bpm", "ritmo"}) || does({Do::Faster, Do::Slower})) add("Más rápida", "más rápida"), add("Más lenta", "más lenta");
    if (is({"sabor", "sazon", "flow", "swing", "vacilon", "rollo"})) add("Más pegada", "más pegada"), voice.empty() ? void() : add("Dobles y coros con mi voz", "hazme dobles y coros con mi voz"), add("Otra base", "hazme una instrumental");
    if (is({"tono", "tonos", "agudo", "aguda", "tonalidad", "nota", "notas"}) || does({Do::Tune, Do::Transpose})) add("Cambiar el tono", "cambia el tono"), add("Afinar la voz", "afina la voz");
    if (is({"nombre", "titulo"}) || does({Do::Name})) add("Cambiarle el nombre", "cámbiale el nombre a la canción"), add("Guardarla", "guarda la canción");
    if (does({Do::Save})) add("Guardarla", "guarda la canción"), add("Guardar una copia", "guarda una copia");
    if (does({Do::Export, Do::Share, Do::Publish}) || kind(Kind::Format) || kind(Kind::Platform)) add("Sacarla en MP3", "exporta en mp3"), add("Dejarla lista para Spotify", "déjala lista para spotify");
    if (does({Do::Open, Do::Import, Do::Search}) || is({"canciones", "proyecto", "archivo", "carpeta"})) add("Abrir otra canción", "abre un proyecto"), add("Traer un audio", "importa un audio");
    if (does({Do::Record}) || is({"toma", "grabacion", "micro", "microfono"})) add("Grabar mi voz", "quiero grabar mi voz"), add("Elegir el micrófono", "abre los ajustes de audio");
    if (kind(Kind::Style) || kind(Kind::Compose) || kind(Kind::Instrument) || is({"instrumental", "base", "musica"})) add(made ? "Otra instrumental" : "Hacer una instrumental", made ? "otra parecida" : "hazme una instrumental"), add("Unos acordes", "hazme unos acordes");
    if (is({"letra", "letras", "frase", "verso"}) || does({Do::Write, Do::Sing})) add("Canción desde mi letra", "abre canción desde la letra");
    if (is({"ruido", "zumbido", "limpia", "limpio", "sucio"}) || does({Do::Clean})) add("Quitar el ruido de la voz", "quita el ruido de la voz");
    if (is({"triste", "alegre", "feliz", "oscuro", "oscura", "romantica", "romantico"})) made ? add("Cambiar la instrumental", "más " + c.t.back().w) : add("Bajarla un tono", "baja la canción un tono"), add("Más lenta", "más lenta"), add("Otra base así", "hazme una instrumental " + c.t.back().w);
    if (is({"vez"})) add("Oírla desde el principio", "ponla desde el principio"), add("Grabar otra toma", "otra toma");
    if (does({Do::Undo, Do::Back, Do::Reset}) || is({"antes", "anterior", "original"})) add("Deshacer lo último", "deshaz"), add("Abrir el historial", "abre el historial");
    if (does({Do::Remove, Do::Mute})) add("Deshacer lo último", "deshaz"), voice.empty() ? void() : add("Quitar los efectos de la voz", "quita los efectos de la voz"), voice.empty() ? void() : add("Quitar el ruido de la voz", "quita el ruido de la voz");
    if (does({Do::Fix, Do::Check, Do::Hear, Do::Like, Do::Sound}) || kind(Kind::Poor) || kind(Kind::Nice) || is({"mal", "bien", "raro", "falta", "repita", "repite"})) add("Escucharla y decirte qué falla", "escucha la canción"), add("Mezclarla y masterizarla", "mezcla la canción");
    if (does({Do::Make, Do::Want, Do::Add})) voice.empty() ? add("Grabar mi voz", "quiero grabar mi voz") : add("Coros con tu voz", "hazme coros con mi voz"), add("Hacer una instrumental", "hazme una instrumental");
    if (is({"master"})) add("Masterizarla", "masteriza la canción"), add("Quitar el mastering", "quita el mastering");
    if (is({"natural"}) && !voice.empty()) add("Menos autotune en la voz", "menos autotune"), add("Quitar los efectos de la voz", "quita los efectos de la voz");
    if (is({"mas"}) && o.empty()) voice.empty() ? void() : add("La voz más alta", "sube la voz"), add("Más graves", "más graves");
    if (is({"menos"}) && o.empty()) music.empty() ? void() : add("La música más baja", "baja " + music), add("Hacerla más corta", "hazla más corta");
    if (o.empty() && !voice.empty()) add("La voz más alta", "sube la voz");
    if (o.empty() && !music.empty()) add("La música más baja", "baja " + music);
    add("Escucharla y decirte qué falla", "escucha la canción");
    if (o.size() < 4) o.push_back({"Qué sabes hacer", "qué puedes hacer"});
    return o;
}

// ------------------------------------------------------------------------------------------------------------------- Fuera

namespace {

// "¿De qué estilo?": "de trap", "trap oscuro a 140 con campanas", "rápido". Vacío: no contesta a eso.
std::string styleSaid(const std::string& w) {
    static const Set lead = {"de", "un", "algo", "tipo", "quiero", "que", "sea", "pues", "mejor", "hazlo", "hazla", "hazme", "ponlo", "ponla", "estilo", "el", "la", "dame", "bueno", "vale", "si", "venga", "como", "ponme", "eh", "mmm", "me", "gustaria", "seria"};
    Strs v = splitWords(w);
    if (v.empty() || v.size() > 14 || v[0] == "uno" || v[0] == "una" || std::any_of(v.begin(), v.end(), [](const std::string& x) { return x == "base" || x == "beat" || x == "instrumental" || x == "cancion" || x == "tema"; })) return {};   // "uno de reguetón" ya se entiende entero
    size_t from = 0;
    while (from + 1 < v.size() && lead.count(v[from])) ++from;
    std::string rest;
    for (size_t i = from; i < v.size(); ++i) rest += (rest.empty() ? "" : " ") + v[i];
    if (from > 0 && (v[from - 1] == "tipo" || v[from - 1] == "como") && !artistIn(rest).empty()) return "hazme una base tipo " + rest;
    const beat::ParsedRequest q = beat::parseRequest("hazme una base de " + rest);
    const bool genre = std::any_of(q.understood.begin(), q.understood.end(), [](const std::string& u) { return u.rfind("Género", 0) == 0; });
    if (genre && q.notUnderstood.size() <= 1) return "hazme una base de " + rest;   // una palabra que no se conozca se dirá
    const beat::ParsedRequest how = beat::parseRequest("hazme una base " + rest);   // "rápida", "con guitarra", "como las de Anuel"
    return !how.understood.empty() && how.notUnderstood.empty() ? "hazme una base " + rest : std::string();
}
// "¿Cuánto le cambio el tono?": "2", "dos semitonos", "uno más arriba", "un poco más grave". 'first': el primer botón, que dice a qué.
std::string toneSaid(const std::string& w, const std::string& first) {
    static const Set up = {"arriba", "agudo", "aguda", "agudos", "alto", "alta", "sube", "subelo", "subela", "subele", "subir"}, down = {"abajo", "grave", "graves", "bajo", "baja", "bajalo", "bajala", "bajale", "bajar", "menos"};
    double n = 0;
    int way = 0;
    bool tones = false, little = false;
    const std::vector<Token> t = readWords(w, {});
    if (t.empty() || t.size() > 7) return {};
    for (const Token& x : t) {
        if (x.kind == Kind::Number && n == 0) n = std::fabs(x.num), way = x.sign && x.num < 0 ? -1 : way;
        else if (x.w == "tono" || x.w == "tonos") tones = true;
        else if (x.w == "poco" || x.w == "poquito" || x.w == "pelin") little = true;
        else if (up.count(x.w)) way = 1;
        else if (down.count(x.w)) way = -1;
        else if (!(x.w.rfind("semitono", 0) == 0 || x.kind == Kind::Filler || x.kind == Kind::Degree)) return {};
    }
    if (n == 0 && way == 0) return {};
    const int by = std::clamp(int(std::lround(n > 0 ? n * (tones ? 2 : 1) : little ? 1 : 2)), 1, 12);
    const Strs f = splitWords(first);
    if (f.size() < 4) return {};
    std::string who;
    for (size_t i = 1; i + 2 < f.size(); ++i) who += " " + f[i];
    return (way < 0 ? "baja" : "sube") + who + " " + std::to_string(by) + (by == 1 ? " semitono" : " semitonos");
}
// "¿Qué le quito? También puedes decirme cuánto": "a dos minutos", "2:30", "en dos y medio".
std::string lengthSaid(const std::string& w) {
    static const Set small = {"minuto", "minutos", "dure", "dejala", "deja", "ponla", "hasta", "cancion"};
    std::string at;
    const std::vector<Token> t = readWords(w, {});
    if (t.empty() || t.size() > 7) return {};
    for (const Token& x : t) {
        if (x.kind == Kind::Time) at = x.w;
        else if (x.kind == Kind::Number && x.num >= 0.5 && x.num <= 15 && at.empty()) at = clock(x.num * 60);
        else if (!small.count(x.w) && x.kind != Kind::Filler && x.kind != Kind::All) return {};
    }
    return at.empty() ? std::string() : "deja la canción en " + at;
}
// "¿Cómo la llamamos?": lo que se escriba, salvo que mande otra cosa.
std::string titleSaid(const std::string& request) {
    const std::vector<Token> t = readWords(request, {});
    static const Set not_ = {"no", "nada", "ninguno", "ninguna", "dejalo", "dejala", "luego", "si", "vale", "ok", "que", "cual", "como"};
    if (t.empty() || t.size() > 8 || not_.count(t[0].w) || (t[0].verb != Do::None && t[0].order && (!tells(t[0].verb) || t[0].verb == Do::Add))) return {};
    return "ponle de nombre " + request;
}

}  // namespace

// Lo que se contesta a una pregunta: el nombre de un botón o parte de él, "sí" si solo hay uno, "la segunda", "el que quieras", cuánto, un estilo, un
// nombre o la pista que faltaba. Vacío: es una petición nueva.
std::string Talk::chosen(const std::string& request, bool pending) const {
    if (offered_.empty() && blank_.empty() && topic_.empty()) return {};
    static const Set yes = {"si", "sip", "dale", "vale", "ok", "okey", "venga", "claro", "hazlo", "si dale", "si porfa", "si por favor", "si venga", "si claro", "si hazlo", "bueno", "va", "perfecto", "eso", "obvio", "simon", "orale"}, no = {"no", "nop", "nope", "no gracias", "nada", "dejalo", "no dejalo", "dejalo asi", "mejor no", "ninguna", "ninguno", "ninguna de esas", "ninguno de esos", "no nada"};
    // "me da igual, sorpréndeme": dos maneras de decirlo, o más
    const auto whatever = [](std::string t) {
        bool hit = false;
        t = " " + t + " ";
        for (const char* x : {" me da igual ", " da igual ", " sorprendeme ", " lo que quieras ", " lo que tu quieras ", " el que quieras ", " la que quieras ", " el que tu quieras ", " la que tu quieras ", " elige tu ", " escoge tu ", " tu eliges ", " tu decides ", " cualquiera ", " pues ", " y ", " venga ", " vale "})
            for (size_t at; (at = t.find(x)) != std::string::npos;) t.replace(at, std::strlen(x), " "), hit = hit || std::strlen(x) > 7;
        return hit && t.find_first_not_of(' ') == std::string::npos;
    };
    static const Set any = {"el que quieras", "la que quieras", "el que tu quieras", "la que tu quieras", "lo que quieras", "lo que tu quieras", "cualquiera", "cualquier", "cualquiera me vale", "me da igual", "da igual", "sorprendeme", "elige tu", "eligelo tu", "eligela tu", "escoge tu", "tu eliges", "tu decides", "tu mismo", "tu misma", "decide tu", "el que sea", "la que sea", "lo que sea", "el que mas te guste", "la que mas te guste", "la que mejor veas", "el que mejor veas", "como quieras", "como veas", "como tu veas", "lo que tu veas", "lo que veas", "lo que tu digas", "lo que digas", "tu mandas", "tu sabras", "tu sabes mas", "no se elige tu", "no se"};
    const auto plain = [](const std::string& t) {
        std::string w = producerNormalize(t);
        std::erase_if(w, [](char c) { return c == ',' || c == '.' || c == ';' || c == ':'; });
        for (const char* a : {"el ", "la ", "los ", "las ", "a la ", "al ", "en la ", "en el ", "mejor "})
            if (w.rfind(a, 0) == 0 && w.size() > std::strlen(a)) return w.substr(std::strlen(a));
        return w;
    };
    std::string full = producerNormalize(request);
    std::erase_if(full, [](char c) { return c == ',' || c == '.' || c == ';'; });
    const std::string w = plain(request);
    if (w.empty() || w.size() > 90) return {};
    const auto wants = [](const Option& o) { return o.request == "déjalo así" ? std::string("vale") : o.request; };   // que se quede como está: no es un "sí" ni un "no" a lo que se hizo
    for (const Option& o : offered_)
        if (o.request == request && request.find(' ') != std::string::npos) return wants(o) == request ? std::string() : wants(o);   // es el propio botón: ya va entera
    for (const Option& o : offered_)
        if (plain(o.label) == w || producerNormalize(o.label) == full) return wants(o);
    if (!pending && question_) {
        std::string said;
        if (topic_ == "estilo") said = (any.count(full) || whatever(full)) && full != "no se" && !offered_.empty() ? offered_[0].request : styleSaid(full);
        else if (topic_ == "tono" && !offered_.empty()) said = toneSaid(full, offered_[0].request);
        else if (topic_ == "corta") said = lengthSaid(full);
        else if (topic_ == "nombre") said = titleSaid(request);
        if (!said.empty()) return said;
    }
    if (!pending && !question_ && offered_.size() == 1) {   // la explicación lleva un botón: "pónselo a la voz"
        static const Set it = {"ponselo", "ponsela", "poneselo", "ponesela", "ponmelo", "ponmela", "ponlo", "ponla", "hazlo", "hazmelo", "hacelo", "quitaselo", "pruebalo"}, idle = {"a", "la", "voz", "mi", "pues", "entonces", "vale", "venga", "ok", "tu", "va", "y"};
        const Strs said = splitWords(full);
        const bool asks_ = std::any_of(said.begin(), said.end(), [&](const std::string& x) { return it.count(x) > 0; });
        if (asks_ && std::all_of(said.begin(), said.end(), [&](const std::string& x) { return it.count(x) > 0 || idle.count(x) > 0; })) return offered_[0].request;
        // "¿qué es eso del autotune?" "pues ponme un poquito"
        static const Set put = {"ponme", "ponle", "pon", "ponmelo", "ponselo", "echale", "dame"}, some = {"un", "una", "poco", "poquito", "poquita", "pelin", "pizca", "de", "eso", "chin"};
        if (std::any_of(said.begin(), said.end(), [&](const std::string& x) { return put.count(x) > 0; }) && std::any_of(said.begin(), said.end(), [&](const std::string& x) { return x == "poco" || x == "poquito" || x == "poquita" || x == "pelin" || x == "pizca" || x == "chin"; }) &&
            std::all_of(said.begin(), said.end(), [&](const std::string& x) { return put.count(x) > 0 || some.count(x) > 0 || idle.count(x) > 0; })) return offered_[0].request + " suave";
        const std::string& o = offered_[0].request;
        const size_t whom = o.rfind(" a la voz");
        if (const size_t to = full.find(" a "), al = full.find(" al "); asks_ && whom != std::string::npos && it.count(said[0]) && (to != std::string::npos || al != std::string::npos)) return o.substr(0, whom) + full.substr(std::min(to, al));
    }
    // "hazme otro beat" "de reguetón romántico" "¿paso esta, u otra desde cero?" "un poco más lento": con lo que se acaba de decir
    if (!pending && question_ && offered_.size() == 2 && offered_[1].label == "Otra desde cero" && splitWords(full).size() <= 6 && (full.find("mas ") != std::string::npos || full.find("menos ") != std::string::npos)) {
        const bool fresh = !last_.empty() && last_.back().said.find("otr") != std::string::npos;
        const std::string both = offered_[fresh ? 1 : 0].request + ", " + full;
        if (beat::parseRequest(both).notUnderstood.empty()) return both;
    }
    if (yes.count(w) && !pending && question_ && !offered_.empty() && (offered_.size() == 1 || producerNormalize(offered_[0].label).rfind("si", 0) == 0)) return offered_[0].request;
    if (no.count(w) && !pending && question_) {
        for (const Option& o : offered_)
            if (producerNormalize(o.label).rfind("no", 0) == 0) return wants(o);
        return "vale";   // que no a lo que se le preguntaba, y no a lo último que se hizo
    }
    if ((any.count(full) || whatever(full)) && !pending && question_ && offered_.size() > 1) return "sí";   // ¿cuál de estas?
    static const std::map<std::string, size_t> nth = {{"primera", 0}, {"primero", 0}, {"primer", 0}, {"1", 0}, {"uno", 0}, {"segunda", 1}, {"segundo", 1}, {"2", 1}, {"dos", 1}, {"tercera", 2}, {"tercero", 2}, {"3", 2}, {"tres", 2}, {"cuarta", 3}, {"cuarto", 3}, {"4", 3}, {"ultima", 99}, {"ultimo", 99}};
    if (const auto it = nth.find(w); it != nth.end() && offered_.size() > 1 && !pending && (it->second == 99 || it->second < offered_.size())) return wants(offered_[std::min(it->second, offered_.size() - 1)]);
    if (!pending && question_) {   // una parte de lo que pone en un botón, si solo puede ser ese: "el silencio", "borrarla"
        static const Set small = {"el", "la", "los", "las", "de", "del", "a", "al", "en", "un", "una", "que", "lo", "mejor", "pues", "si", "ese", "esa", "con", "y", "por", "favor", "porfa", "quiero", "dale", "vale", "se", "le", "me", "su"};
        Strs v = splitWords(w);
        std::erase_if(v, [](const std::string& x) { return small.count(x) > 0; });
        const auto same = [](const std::string& x, const std::string& y) { return x == y || (x.size() >= 4 && y.size() >= 4 && x.compare(0, 4, y, 0, 4) == 0); };
        const Option* only = nullptr;
        int hits = 0;
        if (!v.empty() && v.size() <= 4)
            for (const Option& o : offered_) {
                const Strs l = splitWords(plain(o.label));
                if (std::all_of(v.begin(), v.end(), [&](const std::string& x) { return std::any_of(l.begin(), l.end(), [&](const std::string& y) { return same(x, y); }); })) only = &o, ++hits;
            }
        if (hits == 1) return wants(*only);
    }
    if (blank_.empty() || pending || w.find(' ') != std::string::npos) return {};
    const auto known = readWords(w, {});   // "la guitarra": la pista que faltaba
    return known.size() == 1 && known[0].noun() ? blank_.substr(0, blank_.find('\x01')) + request + blank_.substr(blank_.find('\x01') + 1) : std::string();
}

// Lo que se ha hecho y sigue hecho.
std::vector<Talk::Deed> Talk::deeds(const ProducerContext& ctx) const {
    std::vector<Deed> v = story_;
    if (ctx.made) std::erase_if(v, [&](const Deed& d) { return d.step && !ctx.made(d.step); });
    return v;
}

// Lo que se dice de muletilla o por educación, delante y detrás, no cambia nada: «trap», «pues trap», «oye bro, trap» y «trap porfa» piden lo mismo.
static std::string plainly(const std::string& request) {
    static const Set head = {"oye", "oiga", "oigan", "pues", "bueno", "ey", "eh", "hey", "ehh", "mmm", "mm", "ah", "uy", "uf", "uff", "epa", "buah", "tio", "tia", "bro", "hermano", "hermana", "compa", "parce", "wey", "guey", "jefe", "crack", "pana", "che", "brother", "amigo", "amiga", "mijo"},
                     asks = {"porfa", "porfavor", "porfis", "porfi", "plis", "pls", "please"},
                     tail = {"bro", "tio", "tia", "hermano", "hermana", "compa", "wey", "guey", "parce", "pana", "brother", "broder", "jefe", "crack", "amigo", "amiga", "che", "eh", "gracias"},
                     holds = {"no", "por", "a", "con", "de", "mi", "un", "una", "el", "la", "al", "tu", "su", "para", "como", "que", "es", "eres", "muchas", "mil", "los", "las", "y"};   // "cambia bebé por hermano", "eres un crack"
    if (request.size() > 400 || request.find('\n') != std::string::npos) return request;
    std::string s = request;
    for (const char* p : {"hazme el favor de ", "haz el favor de ", "me haces el favor de ", "hacedme el favor de ", "por favor ", "porfa ", "porfavor "})
        if (const size_t n = std::strlen(p); s.size() > n + 3 && producerNormalize(s.substr(0, n)) + (producerNormalize(s.substr(0, n)).ends_with(" ") ? "" : " ") == p) s.erase(0, n);
    for (size_t i = 1; i < s.size(); ++i)   // "un 10 %"
        if (s[i] == '%' && (std::isdigit(static_cast<unsigned char>(s[i - 1])) || (s[i - 1] == ' ' && i > 1 && std::isdigit(static_cast<unsigned char>(s[i - 2]))))) s.replace(i, 1, " porciento");
    const auto gap = [](char c) { return c == ' ' || c == ',' || c == '.' || c == ';' || c == '!'; };
    for (;;) {   // delante
        size_t at = 0;
        while (at < s.size() && (s[at] == ' ' || (at + 1 < s.size() && s[at] == '\xC2' && (s[at + 1] == '\xBF' || s[at + 1] == '\xA1')))) at += s[at] == ' ' ? 1 : 2;
        size_t to = at;
        while (to < s.size() && !gap(s[to]) && s[to] != '?') ++to;
        size_t next = to;
        while (next < s.size() && gap(s[next])) ++next;
        if (next >= s.size() || s[next] == '?' || !head.count(producerNormalize(s.substr(at, to - at)))) break;
        s.erase(at, next - at);
    }
    const bool quotes = s.find(':') != std::string::npos || s.find('"') != std::string::npos || producerNormalize(s).find("llam") != std::string::npos || producerNormalize(s).find("nombre") != std::string::npos;
    for (;;) {   // y detrás, sin perder el signo de preguntar
        size_t end = s.size();
        while (end > 0 && (gap(s[end - 1]) || s[end - 1] == '?')) --end;
        const std::string marks = s.find('?', end) != std::string::npos ? "?" : "";
        const auto wordBefore = [&](size_t e) {
            size_t b = e;
            while (b > 0 && !gap(s[b - 1])) --b;
            return b;
        };
        size_t from = wordBefore(end);
        const std::string last = producerNormalize(s.substr(from, end - from));
        size_t before = from;
        while (before > 0 && gap(s[before - 1])) --before;
        const size_t prevAt = wordBefore(before);
        const std::string prev = producerNormalize(s.substr(prevAt, before - prevAt));
        bool drop = asks.count(last) > 0 || (!quotes && tail.count(last) > 0 && !holds.count(prev));
        if (last == "favor" && prev == "por") {
            drop = true, before = prevAt;
            while (before > 0 && gap(s[before - 1])) --before;
        }
        if (!drop || before == 0) break;
        s = s.substr(0, before) + marks;
    }
    return s;
}

// La petición con las faltas ya corregidas, y un espacio delante y otro detrás.
static std::string corrected(const std::string& request, const Strs& fixes) {
    static const std::string arrow = " → ";
    std::string t = " " + producerNormalize(request) + " ";
    for (const std::string& x : fixes) {
        const size_t cut = x.find(arrow);
        if (cut == std::string::npos) continue;
        const std::string bad = " " + producerNormalize(x.substr(0, cut)) + " ";
        if (const size_t at = t.find(bad); at != std::string::npos) t.replace(at + 1, bad.size() - 2, producerNormalize(x.substr(cut + arrow.size())));
    }
    return t;
}
// Cada orden con la pista a la que va: para saber si dos peticiones harían lo mismo.
static Strs acts(const ProducerPlan& p) {
    Strs out;
    std::string on;
    for (const ProducerStep& s : p.steps) {
        if (s.command == "track.select") on = s.arg;
        else if (s.command != "track.select_clips") out.push_back(on + ":" + s.command + " " + s.arg);
    }
    return out;
}

Reply Talk::say(const std::string& asked, const ProducerContext& ctx, bool pending) {
    const std::string request = topic_ == "nombre" ? asked : plainly(asked), whole = chosen(request, pending);
    Reply r = Reader(*this, whole.empty() ? request : whole, ctx, pending).run();
    const std::string fixed = corrected(request, r.fixes);
    if (r.vague && r.ask && r.plan.steps.empty()) {
        // «la voz», «en el coro»: no ha dicho nada más, y lo de siempre es lo suyo.
        const bool bare = !r.lost && std::count(fixed.begin(), fixed.end(), ' ') < 5;
        // Delante, lo que más se parece a lo que ha dicho; detrás, lo de siempre.
        std::vector<Option> o = bare ? std::vector<Option>() : alike(fixed, ctx, {}, 3, r.lost ? 0.33f : 0.22f);
        if (!o.empty()) {
            std::vector<Strs> have;
            for (const Option& x : o) have.push_back(acts(aside(x.request, ctx).plan));
            for (const Option& x : r.ask->options)
                if (o.size() < 5 && std::find(have.begin(), have.end(), acts(aside(x.request, ctx).plan)) == have.end()) o.push_back(x);
            r.ask->options = offered_ = o;
        }
    } else if (!r.sure && !r.doubts.empty() && !r.plan.steps.empty()) {
        r.others = alike(fixed, ctx, acts(r.plan), 2, 0.38f);   // ya hay una propuesta: solo si se parece de verdad
    }
    return r;
}

Reply Talk::aside(const std::string& request, const ProducerContext& ctx) const {
    Talk copy = *this;
    copy.dropped();
    return Reader(copy, request, ctx, false).run();
}

std::vector<Option> Talk::alike(const std::string& request, const ProducerContext& ctx, const Strs& skip, size_t most, float least) const {
    std::vector<Option> o;
    std::vector<Strs> seen;
    float best = 0;
    for (const Similar& s : similar(request)) {
        if (o.size() >= most || s.score < (o.empty() ? least : 0.6f * best)) break;
        const Reply r = aside(s.phrase, ctx);
        if (r.kind != Reply::Kind::Plan || r.ask || r.lost || !r.doubts.empty()) continue;
        const Strs does = acts(r.plan);
        if (does.empty() || does.size() > 2 || std::find(seen.begin(), seen.end(), does) != seen.end()) continue;
        if (std::any_of(does.begin(), does.end(), [&](const std::string& x) { return std::find(skip.begin(), skip.end(), x) != skip.end(); })) continue;
        std::string label;
        for (const ProducerStep& x : r.plan.steps)
            if (x.command != "track.select" && x.command != "track.select_clips" && !x.text.empty()) label += (label.empty() ? "" : " y ") + x.text;
        if (label.empty() || label.size() > 90) continue;
        if (o.empty()) best = s.score;
        seen.push_back(does);
        o.push_back({label, s.phrase});
    }
    return o;
}

void Talk::done(uint64_t step) {
    const bool heard = !proposed_.empty() && std::all_of(proposed_.begin(), proposed_.end(), [](const Act& a) { return a.kind == Act::Kind::Heard; });
    if (heard) heard_ = proposed_.back();   // preguntar algo no borra lo último que se hizo: «un poco más» sigue valiendo
    else if (!proposed_.empty()) last_ = proposed_, heard_.reset();
    std::string id;
    for (const ProducerStep& s : run_) {
        if (s.command == "track.select") id = s.arg;
        else if (s.command.rfind("history.", 0) == 0 || s.command == "producer.undo_all") last_.clear();
        else if (!heard && s.command != "track.select_clips" && !looking(s) && s.command.rfind("project.open", 0) != 0 && s.command != "project.new" && s.command != "project.close" && s.command != "app.quit") story_.push_back({id, s.text, step});
    }
    if (story_.size() > 400) story_.erase(story_.begin(), story_.end() - 400);
    if (!heard && !steps_.empty() && !std::all_of(steps_.begin(), steps_.end(), looking)) undone_ = std::any_of(steps_.begin(), steps_.end(), [](const ProducerStep& s) { return s.command == "history.undo"; });
    if (!heard && !steps_.empty() && !std::all_of(steps_.begin(), steps_.end(), looking)) did_ = steps_;
    dropped();
    shelved_.clear(), shelvedSteps_.clear();   // esto sí se ha hecho
}
void Talk::leave() {
    last_.clear(), story_.clear(), offered_.clear(), asked_.clear(), did_.clear(), shelved_.clear(), shelvedSteps_.clear();
    blank_.clear(), topic_.clear(), said_.clear();
    question_ = undone_ = false, heard_.reset();
}
std::vector<uint64_t> Talk::steps() const {
    std::vector<uint64_t> v;
    for (const Deed& d : story_)
        if (d.step && std::find(v.begin(), v.end(), d.step) == v.end()) v.push_back(d.step);
    return v;
}
void Talk::also(const std::string& track, const std::string& what, uint64_t step) {
    story_.push_back({track, what, step});
    if (story_.size() > 400) story_.erase(story_.begin());
}
void Talk::dropped() {
    shelved_ = std::move(proposed_), shelvedSteps_ = std::move(steps_);
    proposed_.clear();
    steps_.clear(), run_.clear();
}
std::vector<Option> Talk::next() const {
    if (heard_ && heard_->what == "desafina") return {{"Afinarla", "afina la voz"}, {"Verla nota a nota", "abre surge tune"}};
    if (heard_ && heard_->what == "fuerte") return {{"Masterizarla fuerte", "masteriza fuerte"}};
    if (heard_) return {};
    if (last_.size() != 1) return {};   // con varias cosas a la vez no se sabría de cuál
    if (last_.back().kind == Act::Kind::Section && last_.back().value <= -40) return {};   // callado del todo: no hay más ni menos
    switch (last_.back().kind) {
        case Act::Kind::Volume: case Act::Kind::Send: case Act::Kind::Tone: case Act::Kind::Fx: case Act::Kind::Section: return {{"Un poco más", "un poco más"}, {"Un poco menos", "un poco menos"}};
        case Act::Kind::Voices: return {{"Más bajitos", "más bajitos"}, {"Quitarlos", "deshaz"}};
        case Act::Kind::Compose: return {{"Otra distinta", "prueba con otra"}};
        case Act::Kind::Music: return last_.back().how.empty() && last_.back().what == "beat.create" ? std::vector<Option>{{"Otra parecida", "otra parecida"}} : std::vector<Option>();
        default: return {};
    }
}

}  // namespace surge::lang

namespace surge {

ProducerPlan producerInterpret(const std::string& request, const ProducerContext& ctx) {
    lang::Reply r = lang::Talk().say(request, ctx);
    if (r.ask) r.plan.problems.insert(r.plan.problems.begin(), r.ask->text);
    return r.plan;
}

}  // namespace surge
