// El lector: parte la petición en trozos de una idea, sabe de qué pistas y de cuánto se habla, sigue la conversación y prueba las reglas en orden.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>

#include "services/producer/language_internal.h"
#include "services/producer/mix_moves.h"

namespace surge::lang {

namespace {

using Set = std::set<std::string>;
using moves::fxName;

// Cuentan lo que pasa, no mandan nada: "no se oye", "me gusta", "quiero", "tapa la voz".
bool tells(Do d) {
    switch (d) {
        case Do::Sound: case Do::Hear: case Do::See: case Do::Clear: case Do::Lack: case Do::Extra: case Do::Mask: case Do::Annoy: case Do::Hit: case Do::Boom: case Do::Harsh: case Do::Shine: case Do::Clash:
        case Do::Like: case Do::Breathe: case Do::Sing: case Do::Want: case Do::Can: case Do::Other: case Do::Detune: case Do::Begin: case Do::None: return true;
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

// Solo nombra pistas: "los coros", "al beat y a la voz". Puede llevar un número detrás: "el coro 1 dB".
bool bare(const Clause& c, bool number = false) {
    static const Set small = {"el", "la", "los", "las", "a", "al", "de", "del", "mi", "mis", "y", "tambien", "todas", "todos", "un", "db", "dbs", "decibelio", "decibelios"};
    bool any = false;
    for (const Token& x : c.t) {
        if (x.noun()) any = true;
        else if (!small.count(x.w) && !(number && x.kind == Kind::Number)) return false;
    }
    return any;
}
bool talks(const std::vector<Token>& t) {
    return std::any_of(t.begin(), t.end(), [](const Token& x) {
        return (x.verb != Do::None && x.verb != Do::Want && x.verb != Do::Can) || x.kind == Kind::Loud || x.kind == Kind::Quiet || x.w == "esta" || x.w == "estan" || x.w == "hay" || x.w == "no";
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
        if (t[i].kind != Kind::None || t[i].verb != Do::None) seen_[i] = 1;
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
    static const Set opener = {"uf", "uff", "ay", "ah", "eh", "jaja", "jajaja", "mmm", "ahi", "primero", "oye", "mira", "bueno", "venga", "vale", "ok", "okey", "okay", "hey", "ey", "tio", "tia", "bro", "hermano", "porfa", "favor", "porfavor", "gracias", "hola", "pues",
                               "claro", "anda", "dale", "compa", "jefe", "parce", "wey", "guey", "loco", "crack", "mejor", "que", "papi", "hoy"};
    static const Set linked = {"que", "no", "a", "al", "el", "la", "los", "las", "un", "una", "del", "para", "de", "si", "se", "me", "te", "le", "por", "sin", "y", "como"};   // detrás de esto no empieza otra orden
    std::vector<Clause> v;
    std::vector<Token> cur;
    std::string join;
    const auto naming = [&] {   // "una pista de voz llamada | Puente Final"
        const auto w = [&](size_t back) { return cur.size() >= back ? cur[cur.size() - back].w : std::string(); };
        return w(1) == "llamada" || w(1) == "llamado" || (w(2) == "se" && w(1) == "llame") || (w(2) == "de" && w(1) == "nombre") || (w(2) == "el" && w(1) == "nombre" && w(3) == "con");
    };
    const auto flush = [&](const std::string& with) {
        const bool that = cur.size() > 1 && cur[0].w == "que";   // "que suene más": ese "que" sí dice algo
        const bool rest = std::any_of(cur.begin(), cur.end(), [&](const Token& x) { return x.kind != Kind::Filler || x.verb != Do::None; });
        while (cur.size() > 1 && rest && opener.count(cur.front().w) && cur.front().verb == Do::None && !that) cur.erase(cur.begin());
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
            if (cur[i].w == "que") return i > 0 && cur.size() - i >= 2 && cur.size() - i <= 4;
            if (cur[i].verb != Do::None) return false;
        }
        return false;
    };
    for (size_t i = 0; i < t.size(); ++i) {
        const Token& x = t[i];
        if (x.kind == Kind::Comma) {
            const size_t n = v.size();
            flush(",");
            if (x.w == "?" && v.size() > n) v.back().question = true;
            continue;
        }
        if (joins.count(x.w) && x.verb == Do::None && !(x.w == "despues" && i + 1 < t.size() && (t[i + 1].w == "de" || t[i + 1].w == "del")) && !(x.w == "y" && openThat())) {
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
        if (!cur.empty() && !linked.count(cur.back().w)) {
            const bool order = x.order && !tells(x.verb) && x.kind == Kind::None && talks(cur);   // "...se oye poco | súbela"
            const bool track = x.noun() || (article(x.w) && i + 1 < t.size() && t[i + 1].noun());   // "la voz más alta | el beat más bajo"
            const Token& e = cur.back();
            const bool done = e.kind == Kind::Loud || e.kind == Kind::Quiet || e.kind == Kind::Number || e.w == "db" || e.w == "dbs" || e.w == "decibelios";
            const bool named = std::any_of(cur.begin(), cur.end(), [](const Token& y) { return y.noun(); });
            if (order || (track && done && named)) flush("");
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
        const bool subject = bare(a) && !bare(b, true) && (b.join == "y" || b.join == "e") && fb && fb->noun() && (k == 0 || a.join != "y") && (talks(b.t) || b.any({"mas", "menos", "muy"})) && !counts(b);
        const bool also = list && bare(b, true) && talks(a.t) && la && (la->noun() || !la->clitic.empty() || counts(a)) && !(counts(a) && counts(b));
        const bool things = list && la && fb && thing(*la) && fb->kind == la->kind && !std::any_of(b.t.begin(), b.t.end(), [](const Token& x) { return x.verb != Do::None || x.w == "poco" || x.w == "poquito" || x.kind == Kind::Degree; });
        const bool adds = (b.join == "y" && b.size() == 1 && (b.t[0].kind == Kind::Common || b.t[0].kind == Kind::Nice) && b.t[0].verb == Do::None && la && (la->kind == Kind::Common || la->kind == Kind::Nice)) ||   // "limpia y profesional"
                          (b.join == "pero" && b.size() <= 3 && b.t[0].w != "no" && std::all_of(b.t.begin(), b.t.end(), [](const Token& x) { return x.verb == Do::None && (x.kind == Kind::Degree || x.kind == Kind::Filler || x.kind == Kind::Tone || x.kind == Kind::Common); }));   // "a los coros también, pero menos"
        const bool except = b.join == "pero" && b.t[0].w == "no" && b.size() <= 4 && fb && b.t.back().noun();
        if (except) glue(k, "menos");
        else if (subject || also || things || adds) glue(k, "y");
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
    else r_.plan.problems.push_back(text);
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
        if (over.count(x.w) && i + 1 < end && (w(i + 1) == "de" || w(i + 1) == "del" || c.t[i + 1].noun())) {
            end = i;
            break;
        }
        if (i >= 2 && prev == "de" && c.t[i - 2].kind == Kind::Chain) continue;   // "cadena de voz"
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

std::vector<Option> Reader::which(const Clause& c, const std::string& noun) const {
    size_t at = c.size();
    for (size_t i = 0; i < c.size(); ++i)
        if (!noun.empty() && (c.t[i].val == noun || said(c.t[i].at, c.t[i].end) == noun)) at = i;
    std::vector<Option> o;
    for (const ProducerTrack& t : tracks_) {
        if (o.size() == 5) break;
        const std::string before = said(c, 0, at), after = said(c, at + 1, c.size());
        o.push_back({t.name, before + (noun.empty() ? " en la pista " : " ") + t.name + (after.empty() ? "" : " " + after)});
    }
    return o;
}

// Las pistas a las que se les hace algo. Si no se nombra ninguna: la que se acaba de nombrar, la voz ('Voice') o la elegida. false: se ha preguntado.
bool Reader::targets(const Clause& c, Strs& ids, Aim aim, bool whole) {
    ids.clear();
    const std::vector<Hit> found = hits(c);
    size_t out = c.size(), when = c.find("cuando");   // "todas menos la voz"; "el beat satura cuando entra el bajo"
    c.has("cuando");
    for (size_t i = 1; i + 1 < c.size(); ++i)
        if ((c.t[i].w == "menos" && (article(c.t[i + 1].w) || c.t[i + 1].noun() || c.t[i + 1].w == "no")) || c.t[i].w == "excepto" || c.t[i].w == "salvo") {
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
            if (const Token& x = c.t[i + 1]; x.kind == Kind::None && x.verb == Do::None && x.w.size() >= 4) return missing(c, said(x.at, x.end)), false;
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
    static const Set other = {"bpm", "bits", "bit", "minuto", "minutos", "segundo", "segundos", "compas", "compases", "tono", "tonos", "semitono", "semitonos", "veces", "copias", "pistas", "tempo", "hercios", "hz", "khz"};
    Amount a;
    const auto w = [&](size_t i) { return i < c.size() ? c.t[i].w : std::string(); };
    for (size_t i = 0; i < c.size(); ++i) {
        const Token& x = c.t[i];
        if (x.kind != Kind::Number || other.count(w(i + 1)) || (i && other.count(w(i - 1)))) continue;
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
    word({"la mitad", "mitad", "el doble"}, 6);
    word({"casi nada", "al minimo"}, 6);
    word({"un pelin", "pelin", "pizca", "poquitin", "pellizco", "una pizca"}, 0.5);
    word({"un poco", "un poquito", "poquito", "poquita", "ligeramente", "algo mas", "algo menos", "otro poco", "puntito", "tantito", "toque", "un toque", "un chin", "algo", "suavemente"}, 1);
    word({"bastante"}, 3);
    word({"mucho", "mucha", "muchisimo", "monton", "a tope", "un monton", "burda", "full"}, 4);
    word({"casi no", "casi ni"}, 6);
    return a;
}

// ---------------------------------------------------------------------------------------------------------- La conversación

Reply Reader::run() {
    if (whole()) return finish(), std::move(r_);
    const std::vector<Token> words = readWords(text_, ctx_, &r_.fixes);
    cl_ = split(words);
    if (cl_.empty()) return say("Dime qué hago con la canción."), std::move(r_);
    if (answer(cl_)) return std::move(r_);
    for (Clause& c : cl_) chorus(c);
    // "...y baja el beat": sigue lo que se acaba de proponer.
    if (pending_ && (cl_[0].join == "y" || cl_[0].join == "ademas" || cl_[0].any({"tambien"}))) resume(talk_.proposed_.size());
    for (i_ = 0; i_ < cl_.size(); ++i_) one(cl_[i_]);
    finish();
    return std::move(r_);
}

// "el coro" es también el estribillo: lo es si se habla de un momento ("antes del coro") o si no hay pista de coros.
void Reader::chorus(Clause& c) const {
    const bool marked = std::any_of(ctx_.sections.begin(), ctx_.sections.end(), [](const ProducerSection& s) { const std::string n = producerNormalize(s.name); return n.rfind("estrib", 0) == 0 || n.rfind("coro", 0) == 0; });
    if (!marked || c.first(Kind::Fx) || c.first(Kind::Tone) || c.first(Kind::Chain) || c.first(Kind::Track, "dobles") || c.verb({Do::Make, Do::Double, Do::Align, Do::Tune})) return;
    for (size_t i = 0; i < c.size(); ++i) {
        if (c.t[i].w != "coro") continue;
        const std::string a = i > 1 ? c.t[i - 2].w : "", b = i > 0 ? c.t[i - 1].w : "";
        const bool when = (b == "del" && (a == "antes" || a == "despues")) || (b == "el" && (a == "en" || a == "desde" || a == "hasta" || a == "durante")) || (b == "al" && c.verb({Do::Go})) || (b == "el" && (ctx_.song || c.verb({Do::Repeat})));
        if (when || group("coros").empty()) c.t[i].kind = Kind::Section, c.t[i].val = "estribillo";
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
    static const Set yes = {"si", "sip", "sipi", "dale", "vale", "ok", "okey", "okay", "venga", "hazlo", "hacelo", "hagale", "adelante", "claro", "perfecto", "perfecta", "genial", "ejecuta", "ejecutalo", "correcto", "eso", "bien", "bueno", "confirmo", "acepto", "tira", "va", "guay", "ya", "asi", "listo", "orale", "sale", "simon", "obvio", "exacto", "efectivamente", "mola", "de", "una", "es", "me", "gusta"};
    static const Set strong = {"si", "sip", "sipi", "dale", "vale", "ok", "okey", "okay", "venga", "hazlo", "hacelo", "hagale", "adelante", "claro", "perfecto", "perfecta", "genial", "ejecuta", "ejecutalo", "correcto", "eso", "bien", "bueno", "confirmo", "acepto", "tira", "va", "guay", "listo", "orale", "sale", "simon", "obvio", "exacto", "efectivamente"};
    static const Set no = {"no", "nop", "nope", "cancela", "cancelalo", "dejalo", "dejala", "olvidalo", "olvidate", "nada", "descartalo", "descarta", "quita", "nel", "mejor", "ni", "loco", "para", "espera", "asi", "gracias", "eso", "esto"};
    static const Set firm = {"no", "nop", "nope", "cancela", "cancelalo", "dejalo", "dejala", "olvidalo", "olvidate", "nada", "descartalo", "descarta", "nel", "espera"};
    size_t all = 0, y = 0, n = 0;
    bool sure = false, never = false;
    for (const Clause& c : cl)
        for (const Token& t : c.t) ++all, y += yes.count(t.w), n += no.count(t.w), sure = sure || strong.count(t.w), never = never || firm.count(t.w);
    if (all == 0 || all > 5) return false;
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
    if (pending_) r_.kind = Reply::Kind::Yes;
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
    act(Act::Kind::Other);
}

void Reader::one(Clause& c) {
    // "no subas la voz": lo que se pide es no hacerlo.
    if (const size_t k = c.find("no"); k < c.size()) {
        size_t j = k + 1;
        while (j < c.size() && (c.t[j].w == "me" || c.t[j].w == "le" || c.t[j].w == "la" || c.t[j].w == "lo" || c.t[j].w == "les" || c.t[j].w == "se" || c.t[j].w == "te")) ++j;
        if (j < c.size() && !tells(c.t[j].verb) && !c.t[j].order && c.t[j].w.back() == 's') return say("Vale, eso lo dejo como está.");
    }
    // "¿cómo grabo la voz?": se contesta ofreciéndose a hacerlo.
    size_t k = 1;   // "cómo le hago para...", "cómo se hace..."
    while (k + 1 < c.size() && (c.t[k].w == "le" || c.t[k].w == "lo" || c.t[k].w == "la" || c.t[k].w == "me" || c.t[k].w == "se" || tells(c.t[k].verb)) && c.t[k].w != "suena") ++k;
    const bool how = c.t[0].w == "como" && k < c.size() && c.t[k].verb != Do::None && !tells(c.t[k].verb) && !c.any({"como ves", "como lo ves", "como la ves", "como va", "como se llama"});
    const size_t had = r_.plan.steps.size();
    static constexpr Rule rules[] = {
        &Reader::follow, &Reader::history, &Reader::look, &Reader::smallTalk, &Reader::cannot, &Reader::modelVoice, &Reader::silent, &Reader::facts, &Reader::listen, &Reader::instrumentTrack, &Reader::tracks, &Reader::newMusic, &Reader::song, &Reader::windows, &Reader::sections, &Reader::cut, &Reader::edges, &Reader::files, &Reader::project,
        &Reader::clips, &Reader::compose, &Reader::instrument, &Reader::mood, &Reader::voice, &Reader::clash, &Reader::effects, &Reader::goals, &Reader::tone, &Reader::pan, &Reader::muteSolo, &Reader::balance, &Reader::levels, &Reader::otherMusic, &Reader::transport, &Reader::inherit};
    const bool done = std::any_of(std::begin(rules), std::end(rules), [&](Rule rule) {
        const std::vector<char> before = c.seen();
        if ((this->*rule)(c)) return true;
        c.restore(before);
        return false;
    });
    if (!done && !lost(c)) return;
    if (how && r_.plan.steps.size() > had) say("Puedo hacerlo yo:"), unsure();
    // Lo que nadie ha mirado: se dice, y la propuesta espera un sí.
    const std::vector<char> seen = c.seen();
    for (size_t j = 0; j < c.size(); ++j) {
        const Token& x = c.t[j];
        if (!seen[j] && !light(x) && (x.w.size() > 1 || x.kind == Kind::Number)) doubt(said(x.at, x.end));
        if (x.guess) r_.sure = false;
    }
}

void Reader::finish() {
    std::vector<ProducerStep>& s = r_.plan.steps;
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
    static const Set drastic = {"track.delete", "section.delete", "project.new", "project.close"};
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
        case Act::Kind::Fx: a.value ? moreFx(ids, a.what, a.value) : addFx(ids, a.what); return true;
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
        default: return false;
    }
}

// «un poco más», «te has pasado», «lo mismo en los coros», «otra», «no, mejor...»: habla de lo último.
bool Reader::follow(Clause& c) {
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
        if (same && (complained_ || acts_.back().kind != Act::Kind::Volume)) return true;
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
    const std::vector<Act>& L = pending_ ? talk_.proposed_ : talk_.last_;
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

    // "no, tres": era otra cantidad.
    if (c.size() == 1 && c.t[0].w == "no" && next()) {
        const Clause& n = *next();
        const Amount k = amount(n);
        if (n.size() <= 3 && k.has && !k.word && hits(n).empty() && (a.kind == Act::Kind::Volume || a.kind == Act::Kind::Tempo)) {
            ++i_;
            n.see(0, n.size());
            c.see(0, 1);
            if (a.kind == Act::Kind::Tempo) return redo([&] { step("project.set_tempo", number(k.v), "Tempo a " + number(k.v) + " BPM"), act(a.kind, {}, k.v); });
            const double want = k.absolute ? k.v : a.value < 0 ? -k.v : k.v;
            return redo([&] { pending_ || a.absolute || k.absolute ? volume(a.ids, want, a.absolute || k.absolute) : volume(a.ids, want - a.value, false); });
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
    if (a.kind == Act::Kind::Pan && c.any({"al otro lado", "otro lado", "al reves", "lado contrario"})) return redo([&] { again([&] { Act b = a; b.value = -a.value; return b; }(), a.ids, 1); });
    if (a.kind == Act::Kind::Mute && !noun && c.verb({Do::Back, Do::On, Do::Add})) return redo([&] { again([&] { Act b = a; b.what = a.what == "on" ? "off" : "on"; return b; }(), a.ids, 1); });

    // Te has pasado.
    if (c.any({"no tanto", "no tanta", "pasaste", "has pasado", "pasado", "te pasas"}) || (only && c.any({"demasiado", "demasiada", "tanto", "tanta", "tantos", "tantas", "es mucho", "es mucha", "mucho no", "eso es mucho"}) && !more)) {
        if (a.kind == Act::Kind::Volume && !a.absolute) return redo([&] { pending_ ? again(a, a.ids, 0.5) : again(a, a.ids, -0.5); });
        if (a.kind == Act::Kind::Tone) return redo([&] { again(a, a.ids, pending_ ? 0.5 : -0.5); });
        if (a.kind == Act::Kind::Send) return redo([&] { send(a.ids, a.value - 4); });
        if (a.kind == Act::Kind::Master) return c.done(), redo([&] { goal(a.what, "apple"); });
        undoLast("Deshacer lo último");
        return true;
    }
    if (a.kind == Act::Kind::Master && !noun) {
        const Token* p = c.first(Kind::Platform);
        const bool loud = c.first(Kind::Loud) || c.any({"volumen", "duro", "cana"}), soft = c.first(Kind::Quiet) || c.first(Kind::Tone);
        if (p && !ownVerb(c)) return redo([&] { goal(a.what, p->val); });
        if (!ownVerb(c) && more && (loud || soft)) return redo([&] { goal(a.what, loud ? "loud" : "apple"); });
    }
    // «un poco más», «mucho menos», «más, más», «dale más»
    const bool push = only || (c.verb({Do::Add}) && !noun && !fx && !c.first(Kind::Tone) && c.size() <= 3);
    if (push && (more || less || c.any({"otra vez", "de nuevo", "mas mas"})) && !c.first(Kind::Loud) && !c.any({"rapido", "rapida", "lento", "lenta", "despacio", "deprisa"})) {
        const double small = c.any({"un poco", "un poquito", "pelin", "otro poco", "algo mas", "algo menos", "poquito"}) ? 0.5 : 1, big = c.any({"mucho", "mucha", "bastante"}) ? 2 : 1, way = less ? -1 : 1;
        const bool twice = c.any({"otra vez", "de nuevo"});
        if (a.kind == Act::Kind::Volume) {
            double base = a.absolute ? 1 : std::max(1.0, std::fabs(a.value));
            if (small < 1) base = 1;
            const double plus = m.has && !m.word ? m.v : base * big * (twice ? 1 : 1);
            const double d = (a.absolute || a.value >= 0 ? 1 : -1) * way * plus;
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
        if (again(b, ids, b.kind == Act::Kind::Volume && softer ? 0.5 : 1)) return true;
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
        o.push_back({"Oírla sola", "deja sola " + n});
        return ask("¿Qué le hago a la pista " + inQuotes(n) + "?", o), false;
    }
    for (size_t i = 0; i + 1 < c.size(); ++i)
        if (article(c.t[i].w) && c.t[i + 1].kind == Kind::None && c.t[i + 1].verb == Do::None && c.t[i + 1].w.size() >= 4 && ownVerb(c)) return !missing(c, said(c.t[i + 1].at, c.t[i + 1].end));
    const std::string words = said(c, 0, c.size());
    if (r_.plan.steps.empty() && cl_.size() == 1 && std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Degree || x.kind == Kind::Filler || x.kind == Kind::Common; }) && c.size() <= 3) return ask("¿A qué te refieres con " + inQuotes(words) + "? Dime la pista o qué quieres cambiar.", {{"La voz más alta", "sube la voz"}, {"La música más baja", "baja el beat"}, {"Que suene mejor", "mejora la mezcla"}}), false;
    r_.lost = true;
    if (!r_.plan.steps.empty() || cl_.size() > i_ + 1) note("Esto no lo he entendido: " + inQuotes(words) + ".");
    else ask("No te he entendido: " + inQuotes(words) + ". Dímelo de otra forma, o prueba con esto:", {{"Que suene mejor", "mejora la mezcla"}, {"Subir la voz", "sube la voz"}, {"Qué sabes hacer", "qué puedes hacer"}});
    return false;
}

// ------------------------------------------------------------------------------------------------------------------- Fuera

Reply Talk::say(const std::string& request, const ProducerContext& ctx, bool pending) { return Reader(*this, request, ctx, pending).run(); }

void Talk::done() {
    if (!proposed_.empty()) last_ = proposed_;
    std::string id;
    for (const ProducerStep& s : steps_) {
        if (s.command == "track.select") id = s.arg;
        else if (s.command.rfind("history.", 0) == 0) last_.clear();
        else story_.push_back({id, s.text});
    }
    if (story_.size() > 60) story_.erase(story_.begin(), story_.end() - 60);
    dropped();
}
void Talk::dropped() {
    proposed_.clear();
    steps_.clear();
}
std::vector<Option> Talk::next() const {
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
