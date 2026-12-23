// El lector: parte la petición en trozos de una idea, sabe de qué pistas y de cuánto se habla, sigue la conversación y prueba las reglas en orden.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <tuple>
#include <utility>

#include "services/producer/language_internal.h"
#include "services/producer/mix_moves.h"

namespace surge::lang {

bool loops(const Clause& c) {
    bool yes = c.any({"bucle", "en bucle", "loop", "en loop", "una y otra vez"});
    for (size_t i = 0; i < c.size(); ++i)
        if (c.t[i].verb == Do::Repeat && c.t[i].w.rfind("loop", 0) == 0) yes = true, c.see(i, i + 1);
    return yes;
}
bool ordinal(const std::string& w) {
    static const std::set<std::string> k = {"primer", "primera", "primero", "segundo", "segunda", "tercer", "tercera", "tercero", "cuarto", "cuarta", "ultimo", "ultima", "siguiente"};
    return k.count(w) > 0;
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
    return x.kind == Kind::Filler || x.kind == Kind::All || x.kind == Kind::Nice || (x.kind == Kind::Degree && x.w != "menos") || x.w == "pista" || x.w == "pistas";
}
bool article(const std::string& w) { return w == "el" || w == "la" || w == "los" || w == "las"; }
// Cuánto, dicho con palabras: "a la mitad", "un poco".
const Set& muchWords() {
    static const Set k = {"mitad", "poco", "poquito", "mucho", "bastante", "pelin", "tope", "maximo", "minimo"};
    return k;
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
        return (x.verb != Do::None && x.verb != Do::Want && x.verb != Do::Can) || x.kind == Kind::Loud || x.kind == Kind::Quiet || x.w == "esta" || x.w == "estan" || x.w == "quedo" || x.w == "salio" || x.w == "hay" || x.w == "no";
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
        const bool phone = w(2) == "una" || w(2) == "la" || w(2) == "otra" || w(2) == "de";   // "una llamada de teléfono"
        return ((w(1) == "llamada" || w(1) == "llamado") && !phone) || (w(2) == "se" && w(1) == "llame") || (w(2) == "de" && w(1) == "nombre") || (w(2) == "el" && w(1) == "nombre" && w(3) == "con");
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
        const bool twice = x.w == "y" && !cur.empty() && i + 1 < t.size() && ((cur.back().w == "una" && t[i + 1].w == "otra") || (cur.back().w == "mas" && t[i + 1].w == "mas"));   // "una y otra vez", "más y más"
        if (joins.count(x.w) && !between && !twice && x.verb == Do::None && !(x.w == "despues" && ((i + 1 < t.size() && (t[i + 1].w == "de" || t[i + 1].w == "del")) || (!cur.empty() && cur.back().w == "de"))) && !(x.w == "y" && openThat())) {
            flush(x.w);
            continue;
        }
        if (naming()) {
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
            const bool order = x.order && !tells(x.verb) && x.kind == Kind::None && talks(cur);   // "...se oye poco | súbela"
            const bool track = x.noun() || (article(x.w) && i + 1 < t.size() && t[i + 1].noun());   // "la voz más alta | el beat más bajo"
            const Token& e = cur.back();
            const bool done = e.kind == Kind::Loud || e.kind == Kind::Quiet || e.kind == Kind::Number || e.w == "db" || e.w == "dbs" || e.w == "decibelios";
            const bool named = std::any_of(cur.begin(), cur.end(), [](const Token& y) { return y.noun(); });
            if (order || (track && done && named && !(e.kind == Kind::Number && x.w == "voces"))) flush("");   // "coros a tres voces" es una sola cosa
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
        all.push_back(y);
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
        const bool except = b.join == "pero" && b.t[0].w == "no" && b.size() <= 4 && fb && b.t.back().noun();
        if (except) glue(k, "menos");
        else if (subject || also || things || adds || where || front || both) glue(k, "y");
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
    if (beat.empty() && (!ctx_.beat.empty() || ctx_.song) && band.count(noun)) {
        const bool drum = noun == "bombo" || noun == "caja" || noun == "charles" || noun == "palmas" || noun == "bateria";
        if (!drum) o.push_back({"Sí, que tenga " + called, "añade " + called});
        ask("En esta instrumental no hay " + called + (drum ? "." : ". ¿Lo meto?"), o);
        return true;
    }
    if (!beat.empty() && band.count(noun)) {
        const std::string b = track(beat[0])->name, zone = band.at(noun);
        const bool up = c.verb({Do::Up, Do::Add}) || c.has("mas");
        if (!zone.empty()) o.push_back({std::string(up ? "Subir" : "Bajar") + " los " + zone + " de " + inQuotes(b), std::string(up ? "sube" : "baja") + " los " + zone + " de " + b + " 2 dB"});
        if (!ctx_.web) o.push_back({"Separar " + inQuotes(b) + " en pistas", "separa las pistas de " + b});
        ask("No hay una pista de " + called + ": suena dentro de " + inQuotes(b) + ". ¿Qué hago?", o);
        return true;
    }
    if (tracks_.empty()) ask("La canción está vacía. ¿Por dónde empezamos?", starts());
    else ask("No encuentro ninguna pista de " + inQuotes(called) + ". ¿A cuál te refieres?", which(c, noun));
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
        if (h.from > out) drop.insert(drop.end(), h.ids.begin(), h.ids.end());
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
        ids = {vocal(ctx_.selectedTrack) ? ctx_.selectedTrack : voice};
        return true;
    }
    if (track(ctx_.selectedTrack)) return ids = {ctx_.selectedTrack}, true;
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

// A quién se llama, aunque no se conozca: "klk, móntame un dembow", "zutano sube la voz". No cambia lo que se pide; si no se conoce, se dice.
void Reader::calls(std::vector<Token>& t) {
    for (size_t i = 0; i + 2 < t.size(); ++i)   // "métele más bajo", "ponle más bajo": del bajo; "ponla más baja" es otra cosa
        if (t[i].verb == Do::Add && t[i].clitic.ends_with("le") && t[i + 1].w == "mas" && t[i + 2].w == "bajo" && t[i + 2].kind == Kind::Quiet) t[i + 2].kind = Kind::Track, t[i + 2].val = "bajo";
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
    static const std::set<Do> refers = {Do::Change, Do::Cut, Do::Shorten, Do::Open, Do::Write, Do::Repeat, Do::Move, Do::Name, Do::Remove, Do::Hit};
    static const Set things = {"frase", "linea", "letra", "palabra", "palabras", "toma", "archivo", "audio"};
    const auto thing = [&](const Token& x) { return x.noun() || x.kind == Kind::Compose || x.kind == Kind::Instrument || x.kind == Kind::Format || (x.kind == Kind::Section && x.val != "partes") || things.count(x.w) > 0; };
    for (size_t k = 1; k < cl_.size(); ++k) {
        Clause& c = cl_[k];
        size_t v = c.size(), one = c.size();
        for (size_t i = 0; i < c.size() && v == c.size(); ++i) {
            const std::string& p = c.t[i].clitic;
            if (p.size() >= 2 && (p.ends_with("lo") || p.ends_with("la") || p.ends_with("los") || p.ends_with("las")) && refers.count(c.t[i].verb)) v = i;
            if (i > 0 && (c.t[i - 1].verb == Do::Make || c.t[i - 1].verb == Do::Take || c.t[i - 1].verb == Do::Add || c.t[i - 1].verb == Do::Write) && c.t[i].kind == Kind::Number && (said(c.t[i].at, c.t[i].end) == "uno" || said(c.t[i].at, c.t[i].end) == "una") && !(i + 1 < c.size() && measureWord(c.t[i + 1].w))) one = v = i;
        }
        if (v == c.size() || std::any_of(c.t.begin(), c.t.end(), thing)) continue;
        for (size_t b = k; b-- > 0 && b + 2 >= k;) {
            Clause& p = cl_[b];
            const auto at = std::find_if(p.t.begin(), p.t.end(), thing);
            if (at == p.t.end()) continue;
            if (c.t[v].verb == Do::Hit) {   // pegar lo que se ha copiado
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
            p.told = !ownVerb(p);
            break;
        }
    }
}

// Pregunta algo, lleve o no los signos: "donde desafino", "se entiende lo que digo o no", "mi voz va más alta o más baja que...". Pedir las cosas por favor
// ("¿me subes la voz?") no es preguntar.
bool Reader::asks(const Clause& c) const {
    const auto w = [&](size_t i) { return i < c.size() ? c.t[i].w : std::string(); };
    static const Set pronoun = {"le", "la", "lo", "les", "los", "las", "me", "te", "se", "nos", "tu", "yo"}, may = {"puedes", "podrias", "puede", "podria", "pueden", "podemos", "pudieras", "quieres"};
    static const Set which = {"cual", "cuales", "cuanto", "cuanta", "cuantos", "cuantas", "quien", "quienes"}, dice = {"dice", "digo", "dicen", "diga", "ponia", "pone", "decia"};
    static const Set be = {"es", "son", "hay", "ha", "has", "han", "tiene", "tienen", "tengo", "tal", "va", "van", "esta", "estan", "parece", "seria", "quedaria", "opinas", "mas"};
    static const Set still = {"en", "si", "de", "un", "una", "el", "la", "los", "las", "por", "cuando", "con", "al", "antes", "estaba", "estaban", "siempre", "mi", "esta", "este", "esa", "ese", "que"};
    const std::string end = w(c.size() - 1);
    if (c.size() > 2 && (c.any({"no crees", "no creen", "no te parece", "no les parece", "no ves"}) || ((end == "verdad" || end == "cierto") && w(c.size() - 2) != "de"))) return true;   // "la voz está muy alta, ¿no crees?"
    if (c.any({"o la dejo", "o lo dejo", "o las dejo", "o los dejo", "o la quito", "o lo quito", "o asi esta bien", "con o sin", "dime la verdad", "se sincero"})) return true;   // "¿le subo a la voz o la dejo así?"
    bool may_ = false;
    for (size_t i = 0; i < c.size(); ++i) {   // "¿me subes la voz?", "¿puedes subirla?"
        const Token& x = c.t[i];
        may_ = may_ || may.count(x.w) > 0;
        if (tells(x.verb) || which.count(w(0)) || w(0) == "que" || w(0) == "como" || w(0) == "donde") continue;
        if ((x.infinitive && may_) || (!x.order && !x.infinitive && x.w.size() > 3 && x.w.back() == 's' && x.clitic.empty() && (i == 0 || pronoun.count(w(i - 1))))) return false;
    }
    if (c.question) return true;
    const bool head = &c == &cl_.front();
    size_t i = 0;
    static const Set skip = {"y", "pero", "ahora", "entonces", "pues", "bueno", "ey", "oye", "mira", "sabes", "tu"};
    while (i + 1 < c.size() && skip.count(w(i))) ++i;
    if (c.t[i].verb == Do::Tell && c.t[i].order && i + 1 < c.size()) ++i;                                                  // "dime cuánto dura"
    else if ((w(i) == "no" && (w(i + 1) == "se" || w(i + 1) == "entiendo")) && i + 2 < c.size() && w(i + 2) != "que") i += 2;   // "no sé a cuánto va"
    else if (w(i) == "quiero" && c.t[i].verb == Do::Want && (w(i + 1) == "saber")) i += 2;
    const std::string a = w(i), b = w(i + 1), d = w(i + 2);
    const auto fact = [&](size_t k) { return k < c.size() && !c.t[k].wish && !c.t[k].infinitive && (c.t[k].verb != Do::None || be.count(w(k))); };   // cuenta algo: "suena", "tiene"
    static const Set fine = {"afinada", "afinado", "afinadas", "afinados", "lista", "listo", "terminada", "terminado", "guardada", "guardado", "nivelada", "nivelado", "equilibrada", "equilibrado", "mezclada", "masterizada", "cuadrada", "cuadrado", "limpia", "limpio"};
    if ((a == "esta" || a == "estan") && fine.count(b) && c.size() > i + 2) return true;   // "¿está afinada mi voz?"
    if (a == "sera" || a == "acaso") return true;                                         // "será que le falta reverb"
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
        static const Set other = {"mas", "menos", "muy", "le", "esta", "ya", "tiene", "hay", "bien", "mal", "va", "es", "son", "soy", "poco", "mucho", "nada", "demasiado"};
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
        if (cl_.empty()) say("Dime qué hago con la canción.");
        else if (!answer(cl_)) {
            for (Clause& c : cl_) chorus(c);
            relate();
            // "¿Qué le hago a la guitarra?" "Bájala un poco"
            if (!asked.empty() && cl_.size() == 1 && std::any_of(cl_[0].t.begin(), cl_[0].t.end(), [](const Token& x) { return !x.clitic.empty() || x.kind == Kind::Loud || x.kind == Kind::Quiet || x.verb == Do::Up || x.verb == Do::Down; })) about_ = asked;
            // "...y baja el beat": sigue lo que se acaba de proponer.
            if (pending_ && (cl_[0].join == "y" || cl_[0].join == "ademas" || cl_[0].any({"tambien"}))) resume(talk_.proposed_.size());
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
        const bool sure = nth || (!many && b == "del" && of.count(a)) || (there && (other || part || c.verb({Do::Detune, Do::Go, Do::Play, Do::Record})));
        const bool when = !many && !sound && (there || (b == "el" && (a == "por" || a == "con") && c.verb({Do::Begin})) || (b == "al" && c.verb({Do::Go})) || (b == "el" && (ctx_.song || c.verb({Do::Repeat}) || loops(c) || (c.verb({Do::Begin}) && c.any({"cuando", "donde", "que compas", "que minuto", "que segundo"})))) || (b == "al" && c.verb({Do::Add}) && c.any({"energia", "fuerza", "candela", "vida", "ganas", "flow", "sabor", "power", "chispa"})));
        if (sure || (marked && (when || (!many && !sound && group("coros").empty())))) c.t[i].kind = Kind::Section, c.t[i].val = "estribillo";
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
    static const Set no = {"no", "nop", "nope", "cancela", "cancelalo", "dejalo", "dejala", "olvidalo", "olvidate", "nada", "descartalo", "descarta", "quita", "nel", "mejor", "ni", "loco", "para", "espera", "asi", "gracias", "eso", "esto"};
    static const Set firm = {"no", "nop", "nope", "cancela", "cancelalo", "dejalo", "dejala", "olvidalo", "olvidate", "nada", "descartalo", "descarta", "nel", "espera"};
    size_t all = 0, y = 0, n = 0;
    bool sure = false, never = false;
    for (const Clause& c : cl)
        for (const Token& t : c.t) ++all, y += yes.count(t.w), n += no.count(t.w), sure = sure || strong.count(t.w), never = never || firm.count(t.w);
    if (all == 0 || all > 5) return false;
    sure = sure || (all <= 2 && (pending_ || !talk_.last_.empty()) && std::any_of(cl[0].t.begin(), cl[0].t.end(), [](const Token& t) { return t.w == "ahi" || t.w == "asi"; }));   // "más" "más" "ahí"
    if (!pending_ && !talk_.last_.empty() && std::any_of(cl.begin(), cl.end(), [](const Clause& c) { return c.has("quita eso") || c.has("quita esto"); })) return false;   // "uy no no, quita eso": ya dice qué
    if (pending_ && never && n + y == all) {
        r_.kind = Reply::Kind::No;
        say("Vale, no toco nada.");
        return true;
    }
    if (never && n == all && !pending_) {   // un "no" suelto: puede ser a lo que se acaba de hacer
        if (talk_.last_.empty()) return say("Vale. Dime qué hacemos."), true;
        ask("¿Deshago lo último?", {{"Sí, deshazlo", "deshaz"}, {"No, déjalo así", "vale"}});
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

void Reader::one(Clause& c) {
    if (c.told || (c.has("acabo de") && next())) return;   // lo que se pide viene en el siguiente
    c.any({"no se si"});   // "no sé si puedes subir la voz"
    c.question = asks(c);
    // "no subas la voz": lo que se pide es no hacerlo.
    if (const size_t k = c.find("no"); k < c.size() && !c.question) {
        size_t j = k + 1;
        while (j < c.size() && (c.t[j].w == "me" || c.t[j].w == "le" || c.t[j].w == "la" || c.t[j].w == "lo" || c.t[j].w == "les" || c.t[j].w == "se" || c.t[j].w == "te")) ++j;
        if (j < c.size() && !tells(c.t[j].verb) && !c.t[j].order && !c.t[j].infinitive && c.t[j].w.back() == 's') return say("Vale, eso lo dejo como está.");
    }
    // "¿cómo grabo la voz?": se contesta ofreciéndose a hacerlo.
    size_t k = 1;   // "cómo le hago para...", "cómo se hace..."
    while (k + 1 < c.size() && (c.t[k].w == "le" || c.t[k].w == "lo" || c.t[k].w == "la" || c.t[k].w == "me" || c.t[k].w == "se" || tells(c.t[k].verb)) && c.t[k].w != "suena") ++k;
    const bool how = c.t[0].w == "como" && k < c.size() && c.t[k].verb != Do::None && !tells(c.t[k].verb) && !c.any({"como ves", "como lo ves", "como la ves", "como va", "como se llama"});
    const size_t had = r_.plan.steps.size();
    static constexpr Rule rules[] = {
        &Reader::follow, &Reader::history, &Reader::look, &Reader::smallTalk, &Reader::intruder, &Reader::cannot, &Reader::modelVoice, &Reader::silent, &Reader::facts, &Reader::listen, &Reader::record, &Reader::instrumentTrack, &Reader::tracks, &Reader::newMusic, &Reader::song, &Reader::windows, &Reader::byParts, &Reader::sections, &Reader::cut, &Reader::edges, &Reader::files, &Reader::project,
        &Reader::clips, &Reader::compose, &Reader::instrument, &Reader::mood, &Reader::voice, &Reader::clash, &Reader::effects, &Reader::goals, &Reader::tone, &Reader::pan, &Reader::muteSolo, &Reader::balance, &Reader::levels, &Reader::otherMusic, &Reader::transport, &Reader::inherit};
    // Lo que solo mira, abre o suena. Una pregunta no puede hacer nada más.
    const auto looks = [](const ProducerStep& s) {
        static const char* const k[] = {"producer.listen", "producer.loudest", "vocal.analyze", "audio.", "view.", "voice.library", "voice.train", "song.open", "project.where", "transport.", "section.go", "track.select", "media.links"};
        return std::any_of(std::begin(k), std::end(k), [&](const char* p) { return s.command.rfind(p, 0) == 0; });
    };
    const bool strict = c.question && !how;
    const bool done = std::any_of(std::begin(rules), std::end(rules), [&](Rule rule) {
        const std::vector<char> before = c.seen();
        if (!strict) {
            if ((this->*rule)(c)) return true;
        } else {
            const auto was = std::make_tuple(r_, tracks_, acts_, cl_, i_, sel_, closed_, about_, complained_);
            if ((this->*rule)(c) && std::all_of(r_.plan.steps.begin() + long(std::min(had, r_.plan.steps.size())), r_.plan.steps.end(), looks) && r_.kind == Reply::Kind::Plan) return true;
            std::tie(r_, tracks_, acts_, cl_, i_, sel_, closed_, about_, complained_) = was;
            return false;
        }
        c.restore(before);
        return false;
    });
    if (!done && strict) return answerAny(c);
    if (!done && !lost(c)) return;
    if (how && r_.plan.steps.size() > had) say("Puedo hacerlo yo:"), unsure();
    // "apagada, como con una cobija encima", "guárdamelo, que me voy a currar", "sácamela para cantarla en directo": la comparación y el motivo explican lo
    // que ya se ha entendido.
    static const Set because = {"me", "te", "se", "nos", "ya", "yo", "voy", "va", "vamos", "esta", "estoy", "tengo", "parece", "mi", "hoy", "manana"};
    for (size_t j = 1; j < c.size(); ++j) {
        const std::string after = j + 1 < c.size() ? c.t[j + 1].w : "";
        if (c.t[j].w != "como" && c.t[j].w != "tipo" && !(c.t[j].w == "que" && because.count(after)) && !(c.t[j].w == "para" && j + 1 < c.size() && (c.t[j + 1].kind == Kind::Plain || after == "que" || after == "cuando" || (c.t[j + 1].kind == Kind::Filler && (after.ends_with("r") || after.ends_with("rla") || after.ends_with("rlo") || after.ends_with("rme") || after.ends_with("rse")))))) continue;
        for (size_t k = j; k < c.size() && !c.t[k].noun() && c.t[k].kind != Kind::Number && c.t[k].kind != Kind::Time && c.t[k].kind != Kind::Section && c.t[k].kind != Kind::Fx && c.t[k].w != "no" && c.t[k].w != "sin" && c.t[k].w != "menos" && !(c.t[k].order && !tells(c.t[k].verb)); ++k)
            if (c.t[k].kind != Kind::None || c.t[k].verb != Do::None) c.see(k, k + 1);
    }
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

void Reader::finish() {
    std::vector<ProducerStep>& s = r_.plan.steps;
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
    if (s.empty()) r_.doubts.clear();   // sin nada que hacer, no hay nada que confirmar
    if (!r_.doubts.empty() || !r_.plan.problems.empty() || r_.ask) r_.sure = false;
    // Borrar o cerrar se pregunta siempre, por claro que esté.
    static const Set drastic = {"track.delete", "section.delete", "project.new", "project.close", "take.delete"};
    if (std::any_of(s.begin(), s.end(), [](const ProducerStep& x) { return drastic.count(x.command) > 0; })) r_.sure = false;
    if (s.empty() && pending_) return;   // una pregunta entre medias: lo propuesto sigue en pie
    talk_.proposed_ = s.empty() ? std::vector<Act>() : acts_;
    talk_.steps_ = s;
}

// Lo mismo que 'a' en otras pistas, o más o menos cantidad ('times').
bool Reader::again(Act a, const Strs& ids, double times) {
    switch (a.kind) {
        case Act::Kind::Volume: volume(ids, a.absolute ? a.value : a.value * times, a.absolute); return true;
        case Act::Kind::Send: send(ids, a.value); return true;
        case Act::Kind::Tone: shape(ids, a.what, a.value * times); return true;
        case Act::Kind::Fx:   // con menos: el mismo, pero suave
            if (!a.value && a.what == "tune" && (times < 1 || !a.how.empty())) tuneTo(ids, times < 1 ? "soft" : a.how);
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

// «un poco más», «te has pasado», «lo mismo en los coros», «otra», «no, mejor...»: habla de lo último.
bool Reader::follow(Clause& c) {
    const auto quiet = [&](std::initializer_list<const char*> also = {}) {   // nada más que muletillas, "no", "eso" y lo que se diga
        return std::all_of(c.t.begin(), c.t.end(), [&](const Token& x) {
            return x.kind == Kind::Filler || x.kind == Kind::Degree || x.w == "no" || x.w == "nada" || x.verb == Do::Leave || std::any_of(also.begin(), also.end(), [&](const char* w) { return x.w == w; }) || x.verb == Do::Remove || x.verb == Do::Back || x.verb == Do::Undo;
        });
    };
    // "...y nada más", "..., pero sin pasarse", "..., pero sin petar": cómo hacer lo de antes, no otra cosa.
    if (i_ > 0 && !r_.plan.steps.empty() && c.size() <= 4 && ((c.size() == 1 && c.t[0].w == "solo") || (c.t[0].w == "sin" && hits(c).empty() && !c.first(Kind::Fx) && !c.first(Kind::Tone) && c.verb({Do::Hit, Do::Saturate, Do::Share, Do::Boom, Do::Clash})) || c.any({"sin pasarse", "sin pasarte", "sin exagerar", "sin que se pierda", "que no se pierda", "que no se pase"}) || c.has("ponle algo") || c.has("haz algo") || c.has("metele algo"))) return c.done(), true;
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
    if (i_ > 0 && (r_.ask || !r_.plan.steps.empty()) && c.size() <= 2 && !c.t[0].clitic.empty() && c.verb({Do::Remove, Do::Take, Do::Fix, Do::Clean, Do::Tell, Do::Check, Do::Cut}) && !ownVerb(cl_[i_ - 1]) && !(!acts_.empty() && acts_.back().kind == Act::Kind::Volume && !complained_)) return c.done(), true;
    if (i_ > 0 && c.size() == 1 && c.t[0].w == "no" && next() && !acts_.empty()) {   // "sube la voz, no, mejor baja el beat"
        r_.plan.steps.clear();
        acts_.clear();
        tracks_ = ctx_.tracks;
        sel_.clear(), about_.clear();
        closed_ = 0, complained_ = false;
        return c.see(0, 1), true;
    }
    if (i_ > 0 && !acts_.empty()) {   // "súbela, pero no mucho"; "ponle autotune, que no se note"
        const Act last = acts_.back();
        const bool some = c.size() <= 4 && c.any({"no mucho", "no tanto", "no demasiado", "sin pasarse", "sin pasarte", "solo un poco", "un poco", "un poquito", "poquito"}) && std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::None && (x.kind == Kind::Filler || x.kind == Kind::Degree || x.w == "no" || x.w == "pasarse" || x.w == "sin"); });
        const bool heard = !some && (last.kind == Act::Kind::Fx || last.kind == Act::Kind::Send) && c.any({"note", "noten", "oiga", "oigan", "escuche", "escuchen"}) && hits(c).empty();
        const bool soft = some || c.any({"no", "poco", "casi", "apenas"});
        if (some || heard) {
            c.any({"mucho", "mucha", "bien", "bastante", "demasiado"});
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
    // Un "bien" entre medias no pide nada: "perfecto, ahora baja el beat".
    static const Set praise = {"perfecto", "perfecta", "genial", "bien", "vale", "guay", "si", "ahi", "eso", "es", "ya", "asi", "me", "gusta", "encanta", "mola", "muy", "mejor", "ok", "brutal", "listo", "lista", "esta", "queda", "acabada", "terminada", "buenisimo", "joya"};
    if (cl_.size() > 1 && c.size() <= 4 && std::all_of(c.t.begin(), c.t.end(), [&](const Token& x) { return praise.count(x.w); })) {
        c.see(0, c.size());
        return true;
    }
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
    if (L.empty() && acts_.empty() && r_.plan.steps.empty() && c.size() <= 6 && c.verb({Do::Remove}) && c.has("eso") && quiet()) return ask("¿Deshago lo último?", {{"Sí, deshazlo", "deshaz"}, {"No, déjalo así", "vale"}}), true;   // "quita eso", y no he hecho nada
    if (L.empty() || !acts_.empty() || !r_.plan.steps.empty()) return false;
    const Act a = L.back();
    const auto redo = [&](const std::function<void()>& f) {   // si aún no se ha hecho, cambia la propuesta
        if (pending_) resume(L.size() - 1);
        f();
        return true;
    };
    const std::vector<Hit> found = hits(c);
    const bool noun = std::any_of(found.begin(), found.end(), [](const Hit& h) { return !h.all; }), fx = c.first(Kind::Fx) != nullptr;
    const Amount m = amount(c);
    const bool more = c.has("mas") || c.any({"un poco", "otro poco"}), less = c.has("menos");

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
        if (a.kind == Act::Kind::Fx || a.kind == Act::Kind::Send || a.kind == Act::Kind::Tone || a.kind == Act::Kind::NoFx || a.kind == Act::Kind::Chain) return ask("Los efectos van en la pista entera; por partes, todavía no. ¿Lo dejo en toda la canción?", {{"Déjalo así", "vale"}, {"Quítalo", "deshaz"}}), true;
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
    if (same_ && c.t[0].w == "no" && c.size() > 1 && std::count_if(c.t.begin(), c.t.end(), [](const Token& x) { return x.w == "no"; }) == 1 && justNames(c)) return elsewhere_(c);
    if (same_ && c.size() == 1 && c.t[0].w == "no" && i_ + 2 == cl_.size() && next()->join == "," && justNames(cl_[i_ + 1])) return c.see(0, 1), ++i_, elsewhere_(cl_[i_]);

    // "no, mejor cien", "no 2": era otra cantidad.
    const auto instead = [&](const Amount& k) {
        if (a.kind == Act::Kind::Tempo) return redo([&] { step("project.set_tempo", number(k.v), "Tempo a " + number(k.v) + " BPM"), act(a.kind, {}, k.v); });
        const double want = k.absolute ? k.v : a.value < 0 ? -k.v : k.v;
        return redo([&] { pending_ || a.absolute || k.absolute ? volume(a.ids, want, a.absolute || k.absolute) : volume(a.ids, want - a.value, false); });
    };
    if (c.t[0].w == "no" && c.size() >= 2 && c.size() <= 5 && found.empty() && m.has && !m.word && !ownVerb(c) && ((a.kind == Act::Kind::Tempo && m.v >= 40 && m.v <= 300) || a.kind == Act::Kind::Volume)) return c.done(), instead(m);
    // "no, tres": era otra cantidad.
    if (c.size() == 1 && c.t[0].w == "no" && next()) {
        const Clause& n = *next();
        const Amount k = amount(n);
        if (n.size() <= 3 && k.has && !k.word && hits(n).empty() && (a.kind == Act::Kind::Volume || a.kind == Act::Kind::Tempo)) {
            ++i_;
            n.see(0, n.size());
            c.see(0, 1);
            return instead(k);
        }
        c.see(0, 1);
        undoLast("Deshacer lo último");
        return true;
    }
    const bool only = !ownVerb(c) && !noun && !fx && !c.first(Kind::Tone) && !c.first(Kind::Section) && !c.first(Kind::Compose) && !c.first(Kind::Style) && !c.first(Kind::Platform) && !c.first(Kind::Instrument);

    if (c.any({"como estaba", "como antes", "mejor antes", "estaba antes", "mas antes", "vuelve atras", "lo de antes"}) ||
        (only && (c.verb({Do::Like}) || c.any({"feo", "horrible", "fatal", "mierda", "que mal"})) && (c.has("no") || !c.verb({Do::Like})))) {
        if (a.kind == Act::Kind::Compose && next() && (next()->verb({Do::Try, Do::Make, Do::Change}))) return true;   // la siguiente dice qué hacer
        c.done();
        undoLast("Volver a como estaba");
        return true;
    }
    if (!noun && !fx && c.size() <= 6 && c.t[0].verb == Do::Remove && !c.t[0].clitic.empty() && !c.first(Kind::Tone) && !c.first(Kind::AnyFx) && !m.has) return c.see(0, c.size()), undoLast("Quitar lo último que hice"), true;   // "quítalo, que no me gusta"
    if (!noun && !fx && c.size() <= 7 && !c.first(Kind::Tone) && quiet() && ((c.verb({Do::Remove, Do::Undo}) && (c.has("eso") || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return !x.clitic.empty(); }))) || (c.has("no") && c.verb({Do::Leave})))) return c.done(), undoLast(c.verb({Do::Leave}) ? "Dejarlo como estaba" : "Quitar lo último que hice"), true;   // "uy no no quita eso", "bueno no, déjalos"
    if (a.kind == Act::Kind::Pitch && !noun && !fx && c.any({"tono", "semitono", "semitonos", "tonos"}) && c.first(Kind::Number) && (more || less || c.any({"otra vez"}))) {   // "otro medio tono más"
        const double by = std::round(c.first(Kind::Number)->num * (c.any({"semitono", "semitonos"}) ? 1 : 2)) * (less ? -1 : 1) * (a.value < 0 ? -1 : 1);
        c.done();
        return redo([&] {
            pitch(a.ids, a.what == "clip.pitch" || pending_ ? a.value + by : by, a.what);
            acts_.back().how = a.how;
            if (a.how == "key") shiftKey(int(pending_ ? a.value + by : by));
        });
    }
    if (a.kind == Act::Kind::Pan && c.any({"al otro lado", "otro lado", "al reves", "lado contrario"})) return redo([&] { again([&] { Act b = a; b.value = -a.value; return b; }(), a.ids, 1); });
    if (a.kind == Act::Kind::Mute && !noun && c.verb({Do::Back, Do::On, Do::Add})) return c.any({"otra vez", "de nuevo"}), redo([&] { again([&] { Act b = a; b.what = a.what == "on" ? "off" : "on"; return b; }(), a.ids, 1); });

    // Te has pasado. "Ponle eco" "muy poquito": también
    if (c.any({"no tanto", "no tanta", "pasaste", "has pasado", "pasado", "te pasas"}) || (only && c.size() <= 4 && !more && !less && c.any({"muy poquito", "muy poco", "poquito", "apenas", "casi nada", "leve", "levecito", "suavecito"})) || (only && c.any({"demasiado", "demasiada", "tanto", "tanta", "tantos", "tantas", "es mucho", "es mucha", "mucho no", "eso es mucho"}) && !more)) {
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
    // «un poco más», «mucho menos», «más, más», «dale más»
    const bool push = only || (c.verb({Do::Add}) && !noun && !fx && !c.first(Kind::Tone) && c.size() <= 3);
    const bool softer = c.first(Kind::Quiet) != nullptr;   // "más bajito": baja, se hubiera subido o bajado
    if (push && (more || less || c.any({"otra vez", "de nuevo", "mas mas"})) && !(softer && a.kind != Act::Kind::Volume) && !c.first(Kind::Loud) && !c.any({"rapido", "rapida", "lento", "lenta", "despacio", "deprisa"})) {
        const double small = c.any({"un poco", "un poquito", "pelin", "otro poco", "algo mas", "algo menos", "poquito"}) ? 0.5 : 1, big = c.any({"mucho", "mucha", "bastante"}) ? 2 : 1, way = less ? -1 : 1;
        const bool twice = c.any({"otra vez", "de nuevo"});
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
            const double d = way * small * big;
            if (!pending_ || a.value) return redo([&] { moreFx(a.ids, a.what, pending_ ? a.value + d : d); });
            return redo([&] { again(a, a.ids, 1), moreFx(a.ids, a.what, d); });
        }
        if (a.kind == Act::Kind::Section) return redo([&] { sectionGain(a.what, a.ids, pending_ ? a.value + (a.value >= 0 ? 1 : -1) * way : (a.value >= 0 ? 1 : -1) * way * small * big); });
        if (twice) return redo([&] { again(a, a.ids, 1); });
        if (a.kind == Act::Kind::Music && !less && !a.said.empty() && !pending_) {   // "más perreo" "más todavía"
            step(a.what, a.said, "Todavía más: " + inQuotes(a.said)), act(a.kind, {}, 0, a.what, a.how), acts_.back().said = a.said;
            return c.done(), true;
        }
    }
    // «y a los coros también», «lo mismo en el beat», «ahora la voz»
    const bool also = c.any({"tambien", "lo mismo", "igual", "tampoco"}) || (!c.join.empty() && i_ == 0), plain = !ownVerb(c) && noun && !fx && !c.first(Kind::Tone) && !c.first(Kind::Compose) && !c.first(Kind::Section) && !level(c) && !c.first(Kind::Loud) && !c.first(Kind::Quiet);
    if (noun && !fx && (plain && (also || c.size() <= 4))) {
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
    if (found.empty() || found[0].all) return false;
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
    if (h) {
        const std::string n = track(h->ids[0])->name;
        about_ = h->ids;
        std::vector<Option> o = {{"Subirla", "sube " + n}, {"Bajarla", "baja " + n}};
        if (vocal(h->ids[0])) o.push_back({"Que suene mejor", "arregla " + n});
        for (const auto& [part, label] : {std::pair{"melod", "melodía"}, {"acorde", "armonía"}, {"bajo", "línea de bajo"}})   // lo que ha hecho SURGE se puede rehacer
            if ((!ctx_.beat.empty() || ctx_.song) && producerNormalize(n).rfind(part, 0) == 0 && !ctx_.song) o.insert(o.begin(), {std::string("Otra ") + label, std::string("cambia ") + (*part == 'b' ? "el bajo" : *part == 'a' ? "los acordes" : "la melodía")});
        o.push_back({"Oírla sola", "deja sola " + n});
        o.push_back({"Silenciarla", "silencia " + n});
        talk_.asked_ = h->ids;
        return ask("¿Qué le hago a la pista " + inQuotes(n) + "?", o), false;
    }
    for (size_t i = 0; i + 1 < c.size(); ++i)
        if (article(c.t[i].w) && (c.t[i + 1].kind == Kind::None || c.t[i + 1].kind == Kind::Plain) && c.t[i + 1].verb == Do::None && c.t[i + 1].w.size() >= 4 && ownVerb(c)) return !missing(c, said(c.t[i + 1].at, c.t[i + 1].end));
    const std::string words = said(c, 0, c.size());
    if (r_.plan.steps.empty() && cl_.size() == 1 && std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Degree || x.kind == Kind::Filler || x.kind == Kind::Common; }) && c.size() <= 3) return ask("¿A qué te refieres con " + inQuotes(words) + "? Dime la pista o qué quieres cambiar.", {{"La voz más alta", "sube la voz"}, {"La música más baja", "baja el beat"}, {"Que suene mejor", "mejora la mezcla"}}), false;
    r_.lost = true;
    if (r_.ask && r_.plan.steps.empty()) return false;   // ya se ha preguntado algo: con una pregunta basta
    if (!r_.plan.steps.empty() || cl_.size() > i_ + 1) note("Esto no lo he entendido: " + inQuotes(words) + ".");
    else ask("No te he entendido: " + inQuotes(words) + ". Dímelo de otra forma, o prueba con esto:", {{"Que suene mejor", "mejora la mezcla"}, {"Subir la voz", "sube la voz"}, {"Qué sabes hacer", "qué puedes hacer"}});
    return false;
}

// ------------------------------------------------------------------------------------------------------------------- Fuera

// Lo que se contesta a una pregunta: el nombre de un botón, "sí" si solo hay uno, "la segunda", o la pista que faltaba.
std::string Talk::chosen(const std::string& request, bool pending) const {
    if (offered_.empty() && blank_.empty()) return {};
    static const Set yes = {"si", "sip", "dale", "vale", "ok", "okey", "venga", "claro", "hazlo", "si dale", "si porfa", "si por favor", "si venga", "si claro", "si hazlo", "bueno", "va", "perfecto", "eso", "obvio", "simon", "orale"}, no = {"no", "nop", "nope", "no gracias", "nada", "dejalo", "no dejalo", "dejalo asi", "mejor no"};
    const auto plain = [](const std::string& t) {
        std::string w = producerNormalize(t);
        std::erase_if(w, [](char c) { return c == ',' || c == '.' || c == ';' || c == ':'; });
        for (const char* a : {"el ", "la ", "los ", "las ", "a la ", "al ", "en la ", "en el ", "mejor "})
            if (w.rfind(a, 0) == 0 && w.size() > std::strlen(a)) return w.substr(std::strlen(a));
        return w;
    };
    const std::string w = plain(request);
    if (w.empty() || w.size() > 60) return {};
    for (const Option& o : offered_)
        if (plain(o.label) == w) return o.request;
    if (yes.count(w) && !pending && question_ && !offered_.empty() && (offered_.size() == 1 || producerNormalize(offered_[0].label).rfind("si", 0) == 0)) return offered_[0].request;
    if (no.count(w) && !pending && question_)
        for (const Option& o : offered_)
            if (producerNormalize(o.label).rfind("no", 0) == 0) return o.request;
    static const std::map<std::string, size_t> nth = {{"primera", 0}, {"primero", 0}, {"primer", 0}, {"1", 0}, {"segunda", 1}, {"segundo", 1}, {"2", 1}, {"tercera", 2}, {"tercero", 2}, {"3", 2}, {"ultima", 99}, {"ultimo", 99}};
    if (const auto it = nth.find(w); it != nth.end() && offered_.size() > 1 && !pending) return offered_[std::min(it->second, offered_.size() - 1)].request;
    if (blank_.empty() || pending || w.find(' ') != std::string::npos) return {};
    const auto known = readWords(w, {});   // "la guitarra": la pista que faltaba
    return known.size() == 1 && known[0].noun() ? blank_.substr(0, blank_.find('\x01')) + request + blank_.substr(blank_.find('\x01') + 1) : std::string();
}

Reply Talk::say(const std::string& request, const ProducerContext& ctx, bool pending) {
    const std::string whole = chosen(request, pending);
    return Reader(*this, whole.empty() ? request : whole, ctx, pending).run();
}

void Talk::done() {
    const bool heard = !proposed_.empty() && std::all_of(proposed_.begin(), proposed_.end(), [](const Act& a) { return a.kind == Act::Kind::Heard; });
    if (heard) heard_ = proposed_.back();   // preguntar algo no borra lo último que se hizo: «un poco más» sigue valiendo
    else if (!proposed_.empty()) last_ = proposed_, heard_.reset();
    std::string id;
    for (const ProducerStep& s : steps_) {
        if (s.command == "track.select") id = s.arg;
        else if (s.command.rfind("history.", 0) == 0) last_.clear();
        else if (!heard) story_.push_back({id, s.text});
    }
    if (story_.size() > 60) story_.erase(story_.begin(), story_.end() - 60);
    dropped();
}
void Talk::dropped() {
    proposed_.clear();
    steps_.clear();
}
std::vector<Option> Talk::next() const {
    if (heard_ && heard_->what == "desafina") return {{"Afinarla", "afina la voz"}, {"Verla nota a nota", "abre surge tune"}};
    if (heard_ && heard_->what == "fuerte") return {{"Masterizarla fuerte", "masteriza fuerte"}};
    if (heard_) return {};
    if (last_.size() != 1) return {};   // con varias cosas a la vez no se sabría de cuál
    switch (last_.back().kind) {
        case Act::Kind::Volume: case Act::Kind::Send: case Act::Kind::Tone: case Act::Kind::Fx: case Act::Kind::Section: return {{"Un poco más", "un poco más"}, {"Un poco menos", "un poco menos"}};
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
