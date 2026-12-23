// De letras a palabras: faltas, dictado, palabras pegadas o partidas, verbos conjugados y números escritos con letras.
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#include "services/beat/beat.h"
#include "services/producer/language_internal.h"

namespace surge::lang {

Strs splitWords(const std::string& s) {
    std::istringstream in(s);
    Strs v;
    for (std::string w; in >> w;) v.push_back(w);
    return v;
}

std::string number(double v) {
    char b[32];
    std::snprintf(b, sizeof b, std::fabs(v - std::round(v)) < 0.05 ? "%.0f" : "%.1f", v);
    return std::string(b) == "-0" ? "0" : b;
}
std::string spoken(double v) {
    std::string s = number(v);
    std::replace(s.begin(), s.end(), '.', ',');
    return s;
}
std::string decibels(double v) { return (v > 0 && spoken(v) != "0" ? "+" : "") + spoken(v) + " dB"; }
std::string inQuotes(const std::string& name) { return "«" + name + "»"; }
bool measureWord(const std::string& w) {
    static const std::unordered_set<std::string> k = {"db", "dbs", "decibelio", "decibelios", "decibel", "decibeles", "puntos", "bpm", "semitono", "semitonos", "tono", "tonos", "minuto", "minutos", "compas", "compases", "segundo", "segundos"};
    return k.count(w) > 0;
}

std::string sound(const std::string& w) {
    std::string o;
    const auto at = [&](size_t i) { return i < w.size() ? w[i] : '\0'; };
    for (size_t i = 0; i < w.size(); ++i) {
        const char c = w[i], d = at(i + 1);
        const bool ei = d == 'e' || d == 'i';
        char r = c;
        if (c == 'h') continue;
        if (c == 'c' && d == 'h') r = 'C', ++i;
        else if (c == 'v' || c == 'w') r = 'b';
        else if (c == 'q') r = 'k', i += d == 'u';
        else if (c == 'c') r = ei ? 's' : 'k';
        else if (c == 'z' || c == 'x') r = 's';
        else if (c == 'g' && ei) r = 'j';
        else if (c == 'g' && d == 'u' && (at(i + 2) == 'e' || at(i + 2) == 'i')) ++i;
        else if (c == 'l' && d == 'l') r = 'y', ++i;
        else if (c == 'm' && (d == 'p' || d == 'b' || d == 'v')) r = 'n';
        if (o.empty() || o.back() != r) o += r;
    }
    if (o.size() >= 4 && o.back() == 's') o.pop_back();   // "lo silencio"
    if (o.size() >= 4 && o.compare(o.size() - 2, 2, "ao") == 0) o.insert(o.size() - 1, "d");   // "demasiao"
    if (o.size() > 1 && o.back() == 'y') o.back() = 'i';
    return o;
}

// Letras que hay que cambiar, quitar, poner o intercambiar para ir de una a otra; limit + 1 si son más.
int distance(const std::string& a, const std::string& b, int limit) {
    const size_t n = a.size(), m = b.size();
    if (n > m + size_t(limit) || m > n + size_t(limit) || n > 40 || m > 40) return limit + 1;
    int d[41][41];
    for (size_t i = 0; i <= n; ++i) d[i][0] = int(i);
    for (size_t j = 0; j <= m; ++j) d[0][j] = int(j);
    for (size_t i = 1; i <= n; ++i)
        for (size_t j = 1; j <= m; ++j) {
            d[i][j] = std::min({d[i - 1][j] + 1, d[i][j - 1] + 1, d[i - 1][j - 1] + (a[i - 1] != b[j - 1])});
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1]) d[i][j] = std::min(d[i][j], d[i - 2][j - 2] + 1);
        }
    return d[n][m];
}

namespace {

struct Entry {
    Do verb = Do::None;
    bool order = false, takes = false, infinitive = false;   // forma de mandar; admite pronombres pegados
    bool wish = false, past = false;                         // "suene"; "grabe", que sin tilde también puede ser "grabé"
    Kind kind = Kind::None;
    std::string val;
    bool noun() const { return kind != Kind::None && kind != Kind::Common && kind != Kind::Filler; }
    bool known() const { return verb != Do::None || kind != Kind::None; }
};

const char* const kClitics[] = {"melos", "melas", "telos", "telas", "selos", "selas", "noslo", "nosla", "melo", "mela", "telo", "tela", "selo", "sela", "nos", "les", "los", "las", "me", "te", "se", "le", "lo", "la"};

bool ends(const std::string& w, const std::string& tail) { return w.size() > tail.size() && w.compare(w.size() - tail.size(), tail.size(), tail) == 0; }

class Lexicon {
public:
    static const Lexicon& get() {
        static const Lexicon l;
        return l;
    }

    // La palabra tal cual: un nombre, un adjetivo en cualquier género o tamaño ("flojitas"), o un verbo con su pronombre. 'base': la palabra sin el
    // diminutivo ni el aumentativo ("lentito" -> "lento").
    Entry find(const std::string& w, std::string* clitic = nullptr, std::string* base = nullptr) const {
        Entry e;
        if (const auto it = words_.find(w); it != words_.end()) e = it->second;
        if (e.verb == Do::None)
            for (const char* c : kClitics)
                if (ends(w, c))
                    if (const auto it = words_.find(w.substr(0, w.size() - std::string(c).size())); it != words_.end() && it->second.takes) {
                        e.verb = it->second.verb;
                        e.infinitive = it->second.infinitive;
                        e.order = it->second.order;
                        e.wish = it->second.wish;
                        if (clitic) *clitic = c;
                        break;
                    }
        if (e.kind == Kind::None)
            for (const std::string& s : simpler(w))
                if (const auto it = words_.find(s); it != words_.end() && it->second.kind != Kind::None && it->second.kind != Kind::Filler && (it->second.kind != Kind::Plain || s.size() < w.size())) {   // "suena" no es "sueño"
                    e.kind = s == "bajo" ? Kind::Quiet : it->second.kind;   // "bajito", "bajisima"
                    e.val = e.kind == Kind::Quiet ? "" : it->second.val;
                    if (base && e.kind != Kind::Quiet && s.size() + 1 < w.size()) *base = s;
                    break;
                }
        if (e.kind == Kind::None && e.verb == Do::None)   // "un momentico", "un ratito"
            for (const std::string& s : simpler(w))
                if (const auto it = words_.find(s); it != words_.end() && it->second.kind == Kind::Filler && it->second.verb == Do::None && s.size() >= 4 && s.size() + 1 < w.size()) {
                    e.kind = Kind::Filler;
                    break;
                }
        return e;
    }

    // La que suena igual ("bos" -> "voz") o, si no hay, la que más se parece. 'names': palabras de los nombres de las pistas.
    std::string closest(const std::string& w, const std::unordered_set<std::string>& names, bool& guess) const {
        static const std::unordered_set<int> ours = {int(Kind::Track), int(Kind::All), int(Kind::Fx), int(Kind::NoFx), int(Kind::AnyFx), int(Kind::Chain), int(Kind::Tone), int(Kind::Section), int(Kind::Style), int(Kind::Platform), int(Kind::Compose), int(Kind::Format)};
        std::string best;
        int score = 1000;
        const auto offer = [&](const std::string& x, int s) {
            s += distance(w, x, 6);
            if (s < score || (s == score && x < best)) best = x, score = s;
        };
        const auto rank = [](const Entry& e) { return e.noun() ? 0 : e.verb != Do::None ? 10 : 20; };
        const std::string key = sound(w);
        guess = false;
        if (w.size() < 2 || key.size() < 2) return {};
        for (const std::string& n : names)
            if (sound(n) == key) offer(n, -5);
        if (const auto it = heard_.find(key); it != heard_.end())
            for (const std::string& x : it->second) offer(x, rank(words_.at(x)) - (words_.at(x).val == x));   // "vos": antes "voz" que "vox"
        for (const char* c : kClitics) {
            const std::string tail = sound(c);
            if (!ends(key, tail)) continue;
            if (const auto it = heard_.find(key.substr(0, key.size() - tail.size())); it != heard_.end())
                for (const std::string& x : it->second)
                    if (words_.at(x).takes) offer(x + c, 10);
        }
        if (score < 1000 || key.size() < 5) return best;
        // A ojo: una letra de más, de menos o cambiada (dos en las largas). En las cortas casi siempre es otra palabra de verdad: "cobija" no es
        // "corrija" ni "cuela" es "cuelga".
        guess = true;
        const int limit = key.size() >= 8 ? 2 : 1;   // un verbo cambia más las cosas: solo una letra
        for (const auto& [k, list] : heard_) {
            if (k[0] != key[0] || key.size() < 6) continue;
            const int d = distance(key, k, limit);
            if (d > limit) continue;
            for (const std::string& x : list)
                if (const Entry& e = words_.at(x); x.size() >= 4 && (ours.count(int(e.kind)) || (e.order && d == 1 && key.size() >= 8))) offer(x, 100 * d + rank(e));
        }
        for (const char* c : kClitics) {   // "mastericalo"
            const std::string tail = sound(c), base = ends(key, tail) ? key.substr(0, key.size() - tail.size()) : "";
            if (base.size() < 8) continue;
            for (const auto& [k, list] : heard_)
                if (k[0] == base[0] && distance(base, k, 1) <= 1)
                    for (const std::string& x : list)
                        if (words_.at(x).takes) offer(x + c, 110);
        }
        for (const std::string& n : names)
            if (n.size() >= 4 && distance(key, sound(n), 1) <= 1) offer(n, 100);
        return best;
    }

    // Un nombre o una forma de mandar que suena igual: "baya" -> "vaya".
    std::string heardAs(const std::string& w) const {
        std::string best;
        if (const auto it = heard_.find(sound(w)); it != heard_.end())
            for (const std::string& x : it->second)
                if (const Entry& e = words_.at(x); (e.noun() || e.order) && (best.empty() || distance(w, x, 6) < distance(w, best, 6))) best = x;
        return best;
    }

private:
    std::unordered_map<std::string, Entry> words_;
    std::unordered_map<std::string, Strs> heard_;   // por cómo suenan

    Lexicon() {
        for (const Noun& n : kNouns)
            for (const std::string& w : splitWords(n.words)) {
                words_[w].kind = n.kind, words_[w].val = n.value;
                const bool adjective = n.kind == Kind::Loud || n.kind == Kind::Quiet || n.kind == Kind::Nice || n.kind == Kind::Poor || n.kind == Kind::Tone;
                if (adjective && ends(w, "o"))   // también en femenino y plural, para que se corrijan igual de bien
                    for (const char* tail : {"a", "as", "os"}) words_[w.substr(0, w.size() - 1) + tail] = words_[w];
            }
        for (const char* w : {"baja", "bajas"}) words_[w].kind = Kind::Quiet;   // el volumen; "bajo" y "bajos" son también el instrumento
        words_["demas"].kind = Kind::Common;   // "lo demás", y no el femenino de "demo"
        for (const char* list : {kFiller, kCalls})
            for (const std::string& w : splitWords(list))
                if (words_[w].kind == Kind::None) words_[w].kind = Kind::Filler;
        for (const std::string& w : splitWords(kCommon))
            if (words_[w].kind == Kind::None) words_[w].kind = Kind::Common;
        for (const std::string& w : splitWords(kPlain))
            if (words_[w].kind == Kind::None) words_[w].kind = Kind::Plain;
        for (const Verb& v : kVerbs) conjugate(v);
        for (const char* w : {"vaya", "vayan", "vea", "vean", "den"}) words_[w].wish = true;
        for (const char* w : {"puesto", "puesta", "puestos", "hecho", "hecha", "hechos", "hechas", "dicho", "abierto", "abierta", "abiertos", "abiertas", "compuesto", "deshecho", "dando", "dado", "viendo", "visto"}) words_[w].order = false;
        for (const char* w : {"tumbado", "tumbada", "tumbados", "tumbadas"}) words_[w] = {}, words_[w].kind = Kind::Common;   // "corridos tumbados": un género
        for (const char* w : {"puse", "hice", "dije", "traje", "quise", "tuve", "supe", "pude", "compuse", "produje"}) words_[w].verb = Do::Other, words_[w].order = words_[w].takes = false;   // ya está hecho: no lo manda
        for (const char* w : {"equivoque", "trabe", "cague"}) words_[w].verb = Do::Other, words_[w].order = words_[w].takes = words_[w].wish = false;
        for (const auto& [w, e] : words_) heard_[sound(w)].push_back(w);
    }

    void put(const std::string& w, Do what, bool order, bool takes, bool wish = false, bool past = false) {
        Entry& e = words_[w];
        if (e.verb == Do::None) e.verb = what, e.order = order, e.takes = takes, e.wish = wish, e.past = past;
        else if (e.verb == what) e.order |= order, e.takes |= takes, e.past |= past;
    }

    // "buscar" -> "busque", "llegar" -> "llegue", "alzar" -> "alce"; "coger" -> "coja", "convencer" -> "convenza".
    static std::string spelled(std::string root, bool ar) {
        const char c = root.empty() ? '\0' : root.back();
        if (ar && c == 'c') root.back() = 'q', root += 'u';
        else if (ar && c == 'g') root += 'u';
        else if (ar && c == 'z') root.back() = 'c';
        else if (!ar && c == 'g') root.back() = 'j';
        else if (!ar && c == 'c') root.back() = 'z';
        else if (!ar && ends(root, "gu")) root.pop_back();
        return root;
    }

    void conjugate(const Verb& v) {
        const std::string inf = v.infinitive;
        for (const std::string& w : splitWords(v.forms)) put(w, v.what, true, true);
        put(inf, v.what, false, true);
        words_[inf].infinitive = true;
        const std::string root = inf.substr(0, inf.size() - 2), kind = inf.substr(inf.size() - 2);
        const bool ar = kind == "ar";
        Strs roots = splitWords(v.roots);
        if (root.size() > 1) roots.insert(roots.begin(), root);   // "ir", "dar", "ver": sus formas van escritas
        for (const std::string& r : roots) {
            const bool odd = r != root && !ar && (r.back() == 'g' || ends(r, "zc") || ends(r, "j"));   // "pong", "reduzc": ya van escritas
            const std::string x = odd ? r : spelled(r, ar);
            const auto orders = [&](const std::string& s, std::initializer_list<const char*> tails, bool wish = false) { for (const char* t : tails) put(s + t, v.what, true, true, wish); };
            const auto plain = [&](const std::string& s, std::initializer_list<const char*> tails) { for (const char* t : tails) put(s + t, v.what, false, false); };
            if (ar) {
                orders(r, {"a", "ad"});
                put(x + "e", v.what, true, true, true, r == root);
                orders(x, {"en"}, true);
                put(r + "ando", v.what, false, true);
                plain(r, {"o", "as", "amos", "an", "aba", "abas", "aban", "aste", "aron", "ado", "ada", "ados", "adas", "ara", "aras", "aran", "aria", "arias", "arian", "are"});
                plain(x, {"es", "emos"});
            } else {
                orders(r, {"e", kind == "er" ? "ed" : "id"});
                if (kind == "er") put(r + "i", Do::Other, false, false);   // "el beat que metí"
                if (r.back() != 'a') orders(x, {"a", "an"}, true);   // "traer" y "caer" ya traen las suyas: "traig", "caig"
                if (kind == "ir") orders(r, {"i"});
                put(r + "iendo", v.what, false, true);
                if (r.back() != 'a') plain(x, {"o", "as", "amos"});
                plain(r, {"es", "en", "emos", "imos", "ia", "ias", "ian", "iste", "io", "ieron", "ido", "ida", "idos", "idas", "iera", "ieras", "ieran", "o"});
                plain(root + kind, {"a", "as", "ia", "ias", "ian"});
            }
        }
    }

public:
    // "flojitas" -> "flojo", "altísima" -> "alto", "vocales" -> "vocal": lo que se busca en la tabla.
    static Strs simpler(const std::string& w) {
        static const std::pair<const char*, Strs> tails[] = {
            {"isimas", {"a", "o", "e", ""}}, {"isimos", {"o", "e", "", "os"}}, {"isima", {"a", "o", "e", ""}}, {"isimo", {"o", "e", ""}}, {"ecitas", {"e", "o"}}, {"ecitos", {"e", "o"}}, {"ecita", {"e", "o"}}, {"ecito", {"e", "o"}},
            {"citas", {"", "e"}}, {"citos", {"", "e"}}, {"cita", {"", "e"}}, {"cito", {"", "e"}}, {"itas", {"a", "o", "e"}}, {"itos", {"o", "a", "e"}}, {"ita", {"a", "o", "e"}}, {"ito", {"o", "a", "e"}},
            {"icas", {"a", "o"}}, {"icos", {"o", "a"}}, {"ica", {"a", "o"}}, {"ico", {"o", "a"}},
            {"illas", {"o", "a"}}, {"illos", {"o"}}, {"illa", {"o", "a"}}, {"illo", {"o"}}, {"azos", {"a", "o", ""}}, {"azo", {"a", "o", ""}}, {"as", {"o", "a"}}, {"os", {"o"}}, {"a", {"o"}}, {"es", {"", "e"}}, {"s", {""}}};
        Strs out;
        for (const auto& [tail, bases] : tails) {
            if (!ends(w, tail)) continue;
            std::string root = w.substr(0, w.size() - std::string(tail).size());
            if (root.size() < (tail[0] == 'i' && tail[1] == 'c' ? 4u : 2u)) continue;   // "bachatica", pero no "unica"
            for (const std::string& b : bases) {
                out.push_back(root + b);
                if (ends(root, "c") && tail[0] == 'i' && tail[1] == 't') out.push_back(root.substr(0, root.size() - 1) + "z" + b);   // "pedacito"
                if (b.empty() || b == "e") continue;
                if (ends(root, "qu")) out.push_back(root.substr(0, root.size() - 2) + "c" + b);        // "flaquito"
                else if (ends(root, "gu")) out.push_back(root.substr(0, root.size() - 1) + b);         // "larguito"
            }
        }
        return out;
    }
};

// La primera palabra del nombre de cada instrumento de SURGE y de cada sonido: "marimba", "arpa", "acordeon". Con 'any', cualquiera de ellas:
// "electrica", "nailon".
bool instrumentWord(const std::string& w, bool any = false) {
    static const auto all = [] {
        std::array<std::unordered_set<std::string>, 2> s;
        for (int i = 0; i < int(InstrumentType::Count); ++i) {
            const InstrumentInfo& in = instrumentInfo(InstrumentType(i));
            s[0].insert(in.key);
            for (const InstrumentPreset& p : instrumentPresets(in.type)) {
                const Strs name = splitWords(producerNormalize(p.name));
                s[0].insert(name.front()), s[1].insert(name.begin(), name.end());
            }
        }
        for (const char* x : {"fx", "keys", "kit", "lead", "ensemble", "wind", "plucked", "seno", "reese"}) s[0].erase(x);
        return s;
    }();
    return all[any].count(w) || (w.size() > 4 && w.back() == 's' && all[any].count(w.substr(0, w.size() - 1)));
}

// "alavoz" -> a la voz, "ponlereverb" -> ponle reverb, "antesdel" -> antes del: trozos conocidos, y alguno con contenido. Vacío si no se puede. Con
// 'heard', el último trozo puede estar escrito como suena: "sebaya".
Strs unglue(const Lexicon& L, const std::string& w, bool heard = false) {
    static const std::unordered_set<std::string> link = {"a", "de", "y", "en", "con", "que", "se", "poco", "poquito"}, article = {"al", "el", "la", "los", "las", "del", "un", "una", "me", "mi", "mas", "muy", "le", "les"},
                                                 tail = {"la", "el", "lo", "los", "las", "en", "al", "del", "de", "que", "un", "una", "mi"},
                                                 last = {"volumen", "silencio", "ruido", "brillo", "graves", "agudos", "tempo", "tono", "cancion", "letra", "sonido", "todo", "nivel"}, when = {"antes", "despues", "desde", "hasta", "durante", "sobre"};
    Strs cut;
    std::string swap;   // lo que quiso ser el último trozo
    const std::function<bool(size_t)> from = [&](size_t a) {
        if (a == w.size()) return cut.size() > 1;
        if (cut.size() >= 8) return false;
        for (size_t b = w.size(); b > a; --b) {
            const std::string p = w.substr(a, b - a);
            const Entry e = L.find(p);
            const bool small = link.count(p) || article.count(p), after = !cut.empty() && article.count(cut.back());   // tras "la" va ya lo que sea
            const bool solid = !cut.empty() && (when.count(cut.back()) || (cut.back().size() >= 3 && !link.count(cut.back()) && !article.count(cut.back())));
            const bool thing = e.kind == Kind::Track || e.kind == Kind::Fx || e.kind == Kind::Section || e.kind == Kind::Compose;
            bool good = b == w.size() ? (p.size() >= 3 && (e.noun() || e.order || last.count(p))) || (solid && tail.count(p)) : (small && !after) || (p.size() >= 4 && e.order) || when.count(p) || (thing && p.size() >= 3 && w.size() - b <= 3 && tail.count(w.substr(b)));
            if (!good && heard && b == w.size() && p.size() >= 4 && !cut.empty() && small == false) swap = L.heardAs(p), good = !swap.empty();
            if (!good) continue;
            cut.push_back(swap.empty() || b != w.size() ? p : swap);
            if (from(b)) return true;
            cut.pop_back(), swap.clear();
        }
        return false;
    };
    return w.size() >= 5 && from(0) ? cut : Strs();
}

// "subelealavozunpoco", "vozmas", "unpoco": por donde sea, en palabras que se conocen. El corte con menos trozos, y más largos. Vacío si no se puede.
Strs apart(const Lexicon& L, const std::unordered_set<std::string>& names, const std::string& w) {
    static const std::unordered_set<std::string> tiny = {"a", "y", "de", "la", "el", "lo", "los", "las", "un", "una", "al", "del", "me", "mi", "tu", "su", "te", "le", "les", "se", "que", "en", "con", "por", "mas", "muy", "sin", "no", "si", "ya", "ahi", "asi", "eso", "esa", "ese", "voz", "bus"};
    const size_t n = w.size();
    if (n < 6 || n > 80) return {};
    constexpr double never = 1e9;
    std::vector<double> best(n + 1, never);
    std::vector<size_t> from(n + 1, 0);
    best[0] = 0;
    for (size_t j = 1; j <= n; ++j)
        for (size_t i = j > 16 ? j - 16 : 0; i < j; ++i) {
            const std::string p = w.substr(i, j - i);
            const bool small = p.size() < 4;
            if (best[i] >= never || (small ? !tiny.count(p) : !L.find(p).known() && !names.count(p))) continue;
            const Entry e = L.find(p);
            const bool odd = !small && !names.count(p) && (e.kind == Kind::Plain || e.verb == Do::Life || e.verb == Do::Other);   // "leala": existe, pero aquí casi nunca es eso
            const double cost = best[i] + (small ? (p.size() == 1 ? 1.3 : 1.0) : 1 + 1 / double(p.size())) + (odd ? 1.6 : 0);
            if (cost < best[j]) best[j] = cost, from[j] = i;
        }
    if (best[n] >= never || from[n] == 0) return {};
    Strs out;
    size_t small = 0;
    for (size_t j = n; j > 0; j = from[j]) out.insert(out.begin(), w.substr(from[j], j - from[j])), small += out.front().size() < 3;
    const bool says = std::any_of(out.begin(), out.end(), [](const std::string& p) { return p.size() >= 4; }) || (small == 0 && out.size() == 2);   // "almas" no es "al mas"
    return says ? out : Strs();
}

const char* const kUnits[] = {"cero", "uno", "dos", "tres", "cuatro", "cinco", "seis", "siete", "ocho", "nueve", "diez", "once", "doce", "trece", "catorce", "quince", "dieciseis", "diecisiete", "dieciocho", "diecinueve",
                              "veinte", "veintiuno", "veintidos", "veintitres", "veinticuatro", "veinticinco", "veintiseis", "veintisiete", "veintiocho", "veintinueve"};
const char* const kTens[] = {"treinta", "cuarenta", "cincuenta", "sesenta", "setenta", "ochenta", "noventa"};
int unitOf(const std::string& w) {
    for (int i = 0; i < 30; ++i)
        if (w == kUnits[i]) return i;
    return -1;
}
int tensOf(const std::string& w) {
    for (int i = 0; i < 7; ++i)
        if (w == kTens[i]) return 30 + 10 * i;
    return -1;
}
// "voz_final2.wav": hasta dónde llega el nombre de un archivo que empieza en 'i'; 0 si no lo es. El ".wav" del nombre no pide exportar nada.
size_t fileName(const std::string& text, size_t i) {
    size_t j = i;
    while (j < text.size() && !std::isspace(static_cast<unsigned char>(text[j])) && !std::strchr(",;:()?!\"", text[j])) ++j;
    while (j > i && text[j - 1] == '.') --j;
    const std::string w = producerNormalize(text.substr(i, j - i));
    for (const char* x : {".wav", ".mp3", ".flac", ".m4a", ".ogg", ".aif", ".aiff", ".opus", ".aac", ".wma", ".mid", ".zip", ".mp4"})
        if (ends(w, x)) return j;
    return 0;
}
// "1'20", "1m20s", "1min20", y "el 1.20": un momento escrito sin los dos puntos. Dónde acaba, y en 'seconds' cuánto es; 0 si no lo es.
size_t clockAt(const std::string& text, size_t i, const std::string& before, double& seconds) {
    static const std::unordered_set<std::string> when = {"el", "al", "del", "minuto", "los", "las", "dure", "hasta", "desde"};
    if (i > 0 && (std::isalnum(static_cast<unsigned char>(text[i - 1])) || std::strchr(".,:-+", text[i - 1]))) return 0;
    const auto free = [&](size_t j) { return j >= text.size() || !(std::isalnum(static_cast<unsigned char>(text[j])) || static_cast<unsigned char>(text[j]) >= 0xC3 || ((text[j] == ':' || text[j] == '.' || text[j] == ',') && j + 1 < text.size() && std::isdigit(static_cast<unsigned char>(text[j + 1])))); };
    int m = 0, s = 0, n = 0;
    for (const char* shape : {"%2d'%2d%n", "%2dm%2ds%n", "%2dm%2d%n", "%2dmin%2d%n", "%2dm %2ds%n", "%2dmin %2ds%n"})
        if (n = 0, std::sscanf(text.c_str() + i, shape, &m, &s, &n) == 2 && n > 0 && s >= 0 && s < 60 && free(i + size_t(n))) return seconds = m * 60 + s, i + size_t(n);
    char tail[3] = {};
    if (n = 0, when.count(before) && std::sscanf(text.c_str() + i, "%2d%*1[.,]%2[0-9]%n", &m, tail, &n) == 2 && n > 0 && tail[1] && tail[0] < '6' && free(i + size_t(n))) {
        size_t j = i + size_t(n);
        while (j < text.size() && text[j] == ' ') ++j;
        size_t k = j;
        while (k < text.size() && std::isalpha(static_cast<unsigned char>(text[k]))) ++k;
        if (const std::string unit = producerNormalize(text.substr(j, k - j)); !measureWord(unit) && unit != "veces") return seconds = m * 60 + std::atoi(tail), i + size_t(n);   // "a 1,50 dB" es un número
    }
    return 0;
}
// Palabras y signos con su sitio en el texto. "3db" son dos; "1:20", "2,5" y "do#", una.
std::vector<Token> cutUp(const std::string& text) {
    std::vector<Token> out;
    const auto digit = [&](size_t i) { return i < text.size() && std::isdigit(static_cast<unsigned char>(text[i])); };
    const auto letter = [&](size_t i) { return i < text.size() && (static_cast<unsigned char>(text[i]) >= 0xC3 ? static_cast<unsigned char>(text[i]) == 0xC3 : std::isalnum(static_cast<unsigned char>(text[i])) != 0); };
    const auto add = [&](size_t a, size_t b) {
        Token t;
        t.at = a, t.end = b;
        t.raw = t.w = producerNormalize(text.substr(a, b - a));
        if (!t.raw.empty()) out.push_back(t);
    };
    double when = 0;
    for (size_t i = 0; i < text.size();) {
        const char c = text[i];
        if (const size_t to = digit(i) ? clockAt(text, i, out.empty() ? "" : out.back().raw, when) : 0; to > i) {
            Token t;
            t.at = i, t.end = to;
            t.raw = t.w = clock(when);
            t.kind = Kind::Time;
            out.push_back(t);
            i = to;
        } else if (const size_t file = letter(i) && (i == 0 || std::isspace(static_cast<unsigned char>(text[i - 1]))) ? fileName(text, i) : 0; file > i) {
            Token t;
            t.at = i, t.end = file;
            t.raw = t.w = "archivo";
            t.kind = Kind::Common;
            out.push_back(t);
            i = file;
        } else if (c == ',' || c == '.' || c == ';' || c == ':' || c == '\n' || c == '(' || c == ')' || c == '?' || c == '!') {
            Token t;
            t.at = i, t.end = i + 1;
            t.kind = Kind::Comma;
            t.raw = t.w = std::string(1, c);
            out.push_back(t);
            ++i;
        } else if (digit(i) || ((c == '-' || c == '+') && digit(i + 1) && !letter(i - 1))) {
            size_t j = i + 1;
            while (digit(j) || ((text[j] == ',' || text[j] == '.' || text[j] == ':') && digit(j + 1))) ++j;
            add(i, j);
            Token& t = out.back();
            std::string v = t.w;
            std::replace(v.begin(), v.end(), ',', '.');
            t.kind = v.find(':') != std::string::npos ? Kind::Time : Kind::Number;
            t.num = std::atof(v.c_str());
            t.sign = c == '-' || c == '+';
            i = j;
        } else if (letter(i)) {
            size_t j = i;
            while (letter(j) || text[j] == '#' || ((text[j] == '-' || text[j] == '&') && letter(j + 1))) j += static_cast<unsigned char>(text[j]) == 0xC3 ? 2 : 1;
            add(i, std::min(j, text.size()));
            if (const std::string_view r = std::string_view(text).substr(i, j - i); r == "r&b" || r == "R&B" || r == "R&b") out.back().w = out.back().raw = "rnb";
            i = j;
        } else {
            ++i;
        }
    }
    return out;
}

// El dictado separa el pronombre de su verbo: "arregla me eso", "quita me lo", "mete le un piano", "ponme la mas grave", "hazme lo slowed". En "ponme la voz" y
// "quita lo de antes" no se junta: ahí va con lo que sigue.
void attach(const Lexicon& L, std::vector<Token>& t) {
    using Set = std::unordered_set<std::string>;
    static const Set weak = {"me", "te", "se", "le", "les", "nos"}, direct = {"lo", "la", "los", "las"}, idle = {"mira", "oye", "dale", "vale", "anda", "venga", "para", "como", "perdona"},
                     before = {"el", "la", "los", "las", "un", "una", "mi", "tu", "su", "esta", "esa", "este", "ese", "otra", "cada", "que", "quien", "donde", "cuando", "se", "me", "te", "le", "lo", "no", "nos", "de", "del", "al"},
                     // detrás de esto, "la" y "lo" no son un artículo
                     loose = {"a", "al", "en", "desde", "hasta", "hacia", "para", "por", "con", "sin", "sobre", "entre", "como", "cuando", "mientras", "donde", "y", "e", "pero", "o", "si", "no", "ya", "ahi", "aqui", "asi", "ahora", "luego", "despues", "antes", "primero", "siempre", "tambien", "igual", "tal", "bien", "muy", "super",
                              "tan", "poco", "poquito", "bastante", "mucho", "algo", "solo", "todo", "toda", "todos", "todas", "medio", "porfa", "porfavor", "favor", "gracias", "bro", "tio", "illo", "porque", "pues", "entero", "entera", "nada", "despacio", "rapido", "arriba", "abajo", "alante", "adelante", "atras", "detras", "delante", "encima", "debajo", "fuera"},
                     much = {"poco", "poquito", "poquitin", "pelin", "pelo", "toque", "monton", "tono", "semitono", "db", "punto", "puntito", "tantito", "cacho", "momento", "segundo", "pizca", "barbaridad"}, again = {"nuevo", "una", "golpe", "vuelta", "verdad"},
                     state = {"sola", "solo", "solas", "solos", "limpia", "limpio", "corta", "corto", "cortita", "larga", "largo", "lenta", "lento", "rapida", "triste", "alegre", "lista", "listo", "slowed", "spedup", "junto", "junta", "natural", "seria", "simple", "tranquila", "tranquilo", "ancha", "abierta"};
    const auto word = [&](size_t k) { return k < t.size() && t[k].kind != Kind::Comma && t[k].kind != Kind::Name ? t[k].w : std::string(); };
    const auto join = [&](size_t i) {
        Token& x = t[i];
        std::string clitic;
        const std::string w = x.w + t[i + 1].w;
        if (L.find(w, &clitic).verb != x.verb || clitic.empty()) return false;
        x.raw += " " + t[i + 1].raw, x.end = t[i + 1].end;
        x.w = w, x.clitic = clitic, x.fixed = true;
        x.kind = Kind::None, x.val.clear();
        t.erase(t.begin() + long(i) + 1);
        return true;
    };
    for (size_t i = 0; i + 1 < t.size(); ++i) {
        const Token& x = t[i];
        if (x.verb == Do::None || !(x.order || x.infinitive) || idle.count(x.w) || (!x.infinitive && i > 0 && before.count(t[i - 1].w))) continue;
        if (x.clitic.empty() && weak.count(word(i + 1))) {
            const Token* const z = i + 2 < t.size() ? &t[i + 2] : nullptr;
            if (z && z->verb != Do::None && !z->infinitive && z->clitic.empty() && !direct.count(z->w)) continue;   // "la mezcla me gusta", "canta se oye mal"
            if (!join(i)) continue;
        }
        const std::string& own = t[i].clitic;
        if (i + 1 >= t.size() || !direct.count(word(i + 1)) || !(own.empty() || own == "me" || own == "te" || own == "se" || own == "nos")) continue;
        const std::string q = t[i + 1].w, n = word(i + 2), m = word(i + 3);
        const Do does = t[i].verb;
        const bool sets = does == Do::Make || does == Do::Add || does == Do::Leave;
        bool stands = false;
        if (n.empty()) {   // "guarda lo". Un "sube la" suelto se ha quedado a medias
            stands = q == "lo" || !own.empty() || std::any_of(t.begin(), t.begin() + long(i), [](const Token& y) { return y.noun() || y.verb != Do::None || y.kind == Kind::All || y.kind == Kind::Section; });
        } else if (const Token& y = t[i + 2]; n == "mas" || n == "menos") {
            stands = sets || q == "lo" || m.empty() || loose.count(m) > 0;   // "ponme la mas grave"; "sube la mas alta" es una pista
        } else if (y.kind == Kind::Number) {
            stands = does == Do::Up || does == Do::Down || q == "lo" || measureWord(m);
        } else if (n == "un" || n == "una") {
            stands = much.count(m) > 0;
        } else if (n == "otra" || n == "de") {
            stands = n == "de" ? again.count(m) > 0 : m == "vez";
        } else {
            stands = loose.count(n) > 0 || (y.order && y.kind == Kind::None && !y.wish) || (sets && (state.count(n) || y.kind == Kind::Loud || y.kind == Kind::Quiet || y.kind == Kind::Poor || (y.kind == Kind::Tone && y.val.find('=') == std::string::npos)));
        }
        if (stands) join(i);
    }
}

}  // namespace

std::vector<Token> readWords(const std::string& text, const ProducerContext& ctx, Strs* fixes) {
    const Lexicon& L = Lexicon::get();
    std::vector<Token> t = cutUp(text);

    // ---- Los nombres de las pistas, tal como están escritos. Uno de una sola palabra que además es otra cosa ("Final"), solo tras "pista".
    std::unordered_set<std::string> names;
    std::vector<std::pair<const ProducerTrack*, Strs>> called;   // enteros y, en "Colchón · Pad cálido", también lo de delante
    for (const ProducerTrack& tr : ctx.tracks)
        for (const std::string& name : {tr.name, tr.name.substr(0, tr.name.find(" · "))})
            if (const Strs n = splitWords(producerNormalize(name)); !n.empty() && (called.empty() || called.back().second != n)) called.push_back({&tr, n});
    const auto takeNames = [&](bool fixed) {
        for (const auto& [track, n] : called) {
            const ProducerTrack& tr = *track;
            if (!fixed)
                for (const std::string& w : n)
                    if (w.size() >= 3) names.insert(w);
            if (n.size() == 1 && L.find(n[0]).noun() && L.find(n[0]).kind == Kind::Track) continue;   // "Voz", "Beat": ya se entienden
            for (size_t i = 0; i + n.size() <= t.size(); ++i) {
                bool same = true;
                for (size_t k = 0; k < n.size() && same; ++k) same = t[i + k].kind != Kind::Name && (t[i + k].raw == n[k] || (fixed && t[i + k].w == n[k]));
                const size_t e = i + n.size();
                if (!same || (t[e - 1].kind == Kind::Number && e < t.size() && measureWord(t[e].raw))) continue;   // "la voz 2 dB" no es «Voz 2»
                if (n.size() == 1 && L.find(n[0]).noun() && !(i > 0 && (t[i - 1].raw == "pista" || t[i - 1].raw == "canal"))) continue;
                Token x = t[i];
                x.kind = Kind::Name;
                x.end = t[e - 1].end;
                x.val = tr.id;
                x.raw = x.w = producerNormalize(tr.name);
                t.erase(t.begin() + long(i), t.begin() + long(e));
                t.insert(t.begin() + long(i), x);
            }
        }
    };
    takeNames(false);

    // ---- Lo que el dictado escribe de otra manera
    static const std::vector<Strs> heard = [] {
        std::vector<Strs> v;
        for (const Swap& s : kDictation) v.push_back(splitWords(s.heard));
        return v;
    }();
    for (size_t i = 0; i < t.size(); ++i) {
        const Swap* best = nullptr;
        size_t len = 0;
        for (const Swap& s : kDictation) {
            const Strs& h = heard[size_t(&s - kDictation)];
            bool same = h.size() > len && i + h.size() <= t.size();
            for (size_t k = 0; k < h.size() && same; ++k) same = (t[i + k].raw == h[k] || (h[k] == "voz" && (t[i + k].raw == "vos" || t[i + k].raw == "boz" || t[i + k].raw == "bos"))) && t[i + k].kind != Kind::Name;
            if (same) best = &s, len = h.size();
        }
        if (!best) continue;
        std::string letters;
        for (size_t k = 0; k < len; ++k) letters += t[i + k].raw;
        std::erase(letters, '-');
        const Kind shown = L.find(best->meant).kind;
        if (fixes && letters != best->meant && (shown == Kind::Track || shown == Kind::Fx || shown == Kind::NoFx || shown == Kind::Format || shown == Kind::Platform || shown == Kind::Style)) fixes->push_back(std::string(best->heard) + " → " + best->meant);
        std::vector<Token> with;
        for (const std::string& w : splitWords(best->meant)) {
            Token x;
            x.at = t[i].at, x.end = t[i + len - 1].end;
            x.raw = x.w = w;
            x.fixed = true;
            if (std::isdigit(static_cast<unsigned char>(w[0]))) x.kind = Kind::Number, x.num = std::atof(w.c_str());
            if (std::isdigit(static_cast<unsigned char>(w[0])) && L.find(w).known()) x.kind = Kind::None;   // "808"
            with.push_back(x);
        }
        t.erase(t.begin() + long(i), t.begin() + long(i + len));
        t.insert(t.begin() + long(i), with.begin(), with.end());
        i += with.size() - 1;
    }

    // ---- Cada palabra: lo que es, o lo que quiso ser
    const auto known = [&](const std::string& w) { return L.find(w).known() || names.count(w) || unitOf(w) >= 0 || tensOf(w) >= 0; };
    const auto fix = [&](Token& x, std::string w, bool guess) {
        for (const Swap& s : kDictation)
            if (w == s.heard) w = s.meant;   // "rever" -> "reverb"
        if (fixes && w != x.raw) fixes->push_back(x.raw + " → " + w);
        x.w = w;
        x.fixed = true;
        x.guess = guess;
    };
    const auto classify = [&](Token& x) {
        x.clitic.clear();
        std::string base;
        const Entry e = L.find(x.w, &x.clitic, &base);
        if (!base.empty() && e.verb == Do::None) x.w = base, x.fixed = true;   // "lentito": lento
        x.verb = e.verb;
        if (e.kind == Kind::Plain && !x.clitic.empty()) x.verb = Do::None, x.clitic.clear();   // "juguete" no es "juegue" y "te"
        x.order = e.order;
        x.wish = e.wish;
        x.infinitive = e.infinitive;
        if (x.w == "bit") x.w = "beat", x.fixed = true;
        x.kind = e.kind != Kind::None ? e.kind : names.count(x.w) ? Kind::Common : Kind::None;
        x.val = e.val;
    };
    const bool shouting = std::none_of(text.begin(), text.end(), [](unsigned char c) { return std::islower(c) != 0; });
    for (size_t i = 0; i < t.size(); ++i) {
        if (t[i].kind == Kind::Number && t[i].raw == "808") t[i].kind = Kind::None;
        if (t[i].kind != Kind::None) continue;
        const std::string raw = t[i].raw, before = i ? t[i - 1].w : "";
        if (raw.size() >= 3 && raw.find_first_not_of("sh") == std::string::npos) t[i].w = "siseo", t[i].fixed = true;   // "ese ssss de fondo"
        if (raw.size() >= 3 && raw.find_first_not_of("z") == std::string::npos) t[i].w = "zumbido", t[i].fixed = true;
        static const std::unordered_set<std::string> whose = {"la", "mi", "tu", "su", "una", "de", "esta", "esa", "otra", "misma", "segunda", "a", "sin", "solo", "mas", "menos", "tanta", "poca", "primera", "propia"};
        if (raw == "vos" && !whose.count(before)) {   // "hacelo vos": tú. "La vos" es la voz
            t[i].kind = Kind::Filler;
            continue;
        }
        if (t[i].fixed || known(raw)) {
            classify(t[i]);
            continue;
        }
        if (const size_t dash = raw.find('-'); dash != std::string::npos) {   // "mi-voz"
            Token b = t[i];
            b.raw = b.w = raw.substr(dash + 1);
            t[i].raw = t[i].w = raw.substr(0, dash);
            t.insert(t.begin() + long(i) + 1, b);
            --i;
            continue;
        }
        if (instrumentWord(raw)) {
            t[i].kind = Kind::Instrument;
            t[i].val = raw;
            continue;
        }
        if (raw.find('x') != std::string::npos) {   // "escuxa", "muxo": deprisa, la x hace de ch
            std::string ch;
            for (const char k : raw) ch += k == 'x' ? std::string("ch") : std::string(1, k);
            if (known(ch)) {
                fix(t[i], ch, false);
                classify(t[i]);
                continue;
            }
        }
        // Partida en dos: "re verb", "mas teriza".
        const auto useful = [&](const std::string& w) { const Entry e = L.find(w); return e.noun() || e.order; };
        std::string pair = i + 1 < t.size() && t[i + 1].kind == Kind::None ? raw + t[i + 1].raw : "";
        if (!pair.empty() && !useful(pair)) {   // "masteri sala": escrita como suena. "suveme la" son dos
            bool eye = false;
            pair = pair.size() >= 8 && t[i + 1].raw.size() >= 3 && L.find(t[i + 1].raw).kind != Kind::Filler ? L.closest(pair, {}, eye) : "";
            if (eye || !useful(pair)) pair.clear();
        }
        if (!pair.empty()) {
            t[i].raw += " " + t[i + 1].raw;
            t[i].end = t[i + 1].end;
            fix(t[i], pair, false);
            t.erase(t.begin() + long(i) + 1);
            classify(t[i]);
            continue;
        }
        static const std::unordered_set<std::string> loose = {"me", "te", "se", "le", "nos", "lo"};
        const auto joins = [&](size_t from) {   // las de 'from' hasta aquí hacen una sola. "me dan" son dos
            std::string w;
            if (loose.count(t[from].raw)) return w;
            for (size_t k = from; k <= i; ++k)
                if (t[k].kind == Kind::Comma || t[k].kind == Kind::Name || t[k].kind == Kind::Number || t[k].fixed) return std::string();
                else w += t[k].raw;
            return useful(w) ? w : std::string();
        };
        size_t from = i;
        std::string whole;
        for (size_t back = 1; back <= 2 && back <= i && whole.empty(); ++back) whole = joins(from = i - back);
        if (!whole.empty()) {
            for (size_t k = from + 1; k <= i; ++k) t[from].raw += " " + t[k].raw;
            t[from].end = t[i].end;
            fix(t[from], whole, false);
            classify(t[from]);
            t.erase(t.begin() + long(from) + 1, t.begin() + long(i) + 1);
            i = from;
            continue;
        }
        // Una cualidad hecha verbo: "engórdala" es "hazla más gorda".
        static const std::pair<const char*, const char*> become[] = {{"engord", "gorda"}, {"aclar", "clara"}, {"oscurec", "oscura"}, {"oscurezc", "oscura"}, {"endulz", "suave"}, {"adelgaz", "fina"}, {"abrillant", "brillante"}};
        const auto quality = std::find_if(std::begin(become), std::end(become), [&](const auto& b) { return raw.rfind(b.first, 0) == 0 && raw.size() > std::strlen(b.first) && raw.find("ad", std::strlen(b.first)) == std::string::npos; });
        if (quality != std::end(become)) {
            std::vector<Token> with;
            for (const std::string& p : {std::string(raw.ends_with("lo") ? "hazlo" : "hazla"), std::string("mas"), std::string(quality->second)}) {
                Token x = t[i];
                x.raw = x.w = p, x.fixed = true;
                with.push_back(x);
            }
            t.erase(t.begin() + long(i));
            t.insert(t.begin() + long(i--), with.begin(), with.end());
            continue;
        }
        // La conoce quien hace las instrumentales, sola o con la de al lado ("eladio carrion"), o es un nombre propio: así se queda.
        const auto music = [](const std::string& w) { return beat::parseRequest(w).notUnderstood.empty(); };
        const auto plain = [&](size_t k) { return k < t.size() && t[k].kind != Kind::Comma && t[k].kind != Kind::Number && t[k].kind != Kind::Filler; };
        for (const std::string& x : Lexicon::simpler(raw))   // "bachatica": quien hace las instrumentales conoce "bachata"
            if (raw.size() > x.size() + 1 && (instrumentWord(x) || music(x))) {
                t[i].w = x, t[i].fixed = true, t[i].kind = Kind::Common;
                break;
            }
        if (t[i].kind == Kind::Common) continue;
        if (instrumentWord(raw, true) || music(raw) || (i > 0 && plain(i - 1) && music(t[i - 1].raw + " " + raw)) || (plain(i + 1) && music(raw + " " + t[i + 1].raw))) {
            t[i].kind = Kind::Common;
            continue;
        }
        if (!shouting && i > 0 && t[i - 1].kind != Kind::Comma && std::isupper(static_cast<unsigned char>(text[t[i].at]))) continue;
        bool guess = false;
        const std::string same = L.closest(raw, names, guess);
        Strs cut = unglue(L, raw);
        if (cut.empty() && (same.empty() || guess)) cut = apart(L, names, raw);
        if (cut.empty() && (same.empty() || guess)) cut = unglue(L, raw, true);
        if (!cut.empty()) {
            std::string shown;
            std::vector<Token> with;
            for (const std::string& p : cut) {
                Token x = t[i];
                x.raw = x.w = p;
                x.fixed = true;
                with.push_back(x);
                shown += (shown.empty() ? "" : " ") + p;
            }
            if (fixes) fixes->push_back(raw + " → " + shown);
            t.erase(t.begin() + long(i));
            t.insert(t.begin() + long(i--), with.begin(), with.end());
            continue;
        }
        if (!same.empty()) fix(t[i], same, guess);
        classify(t[i]);
    }
    takeNames(true);
    attach(L, t);

    // ---- Números con letras: "noventa y cinco", "ciento veinte", "uno coma cinco", "tres y medio", "menos seis", "dos decibelios y medio"
    std::vector<Token> out;
    for (size_t i = 0; i < t.size();) {
        const auto raw = [&](size_t k) { return k < t.size() ? t[k].raw : std::string(); };
        const auto under10 = [&](size_t k) { return unitOf(raw(k)) > 0 && unitOf(raw(k)) < 10; };
        double v = -1;
        size_t j = i + 1;
        if (t[i].kind == Kind::Number) v = t[i].num;
        else if (t[i].kind == Kind::Name) v = -1;
        else if (raw(i) == "cien" || raw(i) == "ciento" || raw(i) == "doscientos" || (raw(i) == "siento" && (tensOf(raw(i + 1)) > 0 || unitOf(raw(i + 1)) > 0))) {
            v = raw(i) == "doscientos" ? 200 : 100;
            if (tensOf(raw(j)) > 0) v += tensOf(raw(j++));
            else if (unitOf(raw(j)) > 0) v += unitOf(raw(j++));
            if (int(v) % 10 == 0 && int(v) % 100 >= 30 && raw(j) == "y" && under10(j + 1)) v += unitOf(raw(j + 1)), j += 2;
        } else if (tensOf(raw(i)) > 0) {
            v = tensOf(raw(i));
            if (raw(j) == "y" && under10(j + 1)) v += unitOf(raw(j + 1)), j += 2;
        } else if (unitOf(raw(i)) >= 0) {
            v = unitOf(raw(i));
        } else if ((raw(i) == "un" || raw(i) == "una") && measureWord(raw(j))) {
            v = 1;
        } else if ((raw(i) == "medio" || raw(i) == "media") && measureWord(raw(j))) {
            v = 0.5;
        } else if (t[i].raw == "tono" && raw(j) == "y" && raw(j + 1) == "medio" && (out.empty() || out.back().kind != Kind::Number)) {   // "tono y medio"
            Token n = t[i];
            n.kind = Kind::Number, n.num = 1.5, n.raw = n.w = "1.5", n.fixed = true;
            out.push_back(n), out.push_back(t[i]);
            i += 3;
            continue;
        }
        if (v < 0 && t[i].kind != Kind::Number) {
            out.push_back(t[i++]);
            continue;
        }
        if (raw(j) == "coma" || raw(j) == "punto") {
            const double f = j + 1 < t.size() && t[j + 1].kind == Kind::Number ? t[j + 1].num : unitOf(raw(j + 1));
            if (f >= 0 && f < 100) v += f >= 10 ? f / 100 : f / 10, j += 2;
        } else if (raw(j) == "y" && (raw(j + 1) == "medio" || raw(j + 1) == "media")) {
            v += 0.5, j += 2;
        }
        const bool half = measureWord(raw(j)) && raw(j) != "minuto" && raw(j) != "minutos" && raw(j + 1) == "y" && (raw(j + 2) == "medio" || raw(j + 2) == "media");
        if (half) v += 0.5;
        static const std::unordered_set<std::string> another = {"otro", "otra", "otros", "otras"};
        if (!out.empty() && another.count(out.back().w) && (j >= t.size() || t[j].kind == Kind::Comma || measureWord(raw(j)) || raw(j) == "y" || raw(j) == "mas" || raw(j) == "menos")) out.pop_back();   // "y el bajo otros dos"
        Token n = t[i];
        n.kind = Kind::Number;
        n.verb = Do::None;
        n.end = t[j - 1].end;
        if (!out.empty() && (out.back().w == "menos" || out.back().w == "negativo") && v > 0) v = -v, n.sign = true, n.at = out.back().at, out.pop_back();
        n.num = v;
        n.raw = n.w = number(v);
        out.push_back(n);
        i = j;
        if (half) out.push_back(t[j]), i = j + 3;
    }

    // ---- "2 minutos y medio", "el minuto 1 con 20", "3 minutos y 5 segundos": un momento, "2:30"
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i].w != "minuto" && out[i].w != "minutos") continue;
        const auto is = [&](size_t k, std::initializer_list<const char*> w) { return k < out.size() && std::any_of(w.begin(), w.end(), [&](const char* x) { return out[k].w == x; }); };
        const auto count = [&](size_t k) { return k < out.size() && out[k].kind == Kind::Number && !out[k].sign; };
        const bool before = i > 0 && count(i - 1);
        if (!before && !count(i + 1) && out[i].w == "minuto" && is(i + 1, {"y"}) && is(i + 2, {"medio", "media"})) {   // "minuto y medio"
            const size_t from = i > 0 && (out[i - 1].w == "un" || out[i - 1].w == "1") ? i - 1 : i;
            Token x = out[from];
            x.kind = Kind::Time, x.verb = Do::None, x.end = out[i + 2].end, x.raw = x.w = "1:30";
            out.erase(out.begin() + long(from), out.begin() + long(i) + 3);
            out.insert(out.begin() + long(from), x);
            i = from;
            continue;
        }
        if (!before && !count(i + 1)) continue;
        const size_t n = before ? i - 1 : i + 1;
        double s = out[n].num * 60;
        size_t to = std::max(i, n) + 1;
        const size_t more = is(to, {"y", "con"}) ? to + 1 : to;
        if (more > to && is(more, {"medio", "media"})) s += 30, to = more + 1;
        else if (count(more) && out[more].num < 60 && (more > to || !before || is(more + 1, {"segundo", "segundos"}))) s += out[more].num, to = more + 1 + is(more + 1, {"segundo", "segundos"});
        Token x = out[std::min(i, n)];
        x.kind = Kind::Time, x.verb = Do::None, x.end = out[to - 1].end;
        x.raw = x.w = clock(s);
        out.erase(out.begin() + long(std::min(i, n)), out.begin() + long(to));
        out.insert(out.begin() + long(std::min(i, n)), x);
        i = std::min(i, n);
    }

    // ---- "en el 2 15", "desde el tres diez": dictado, también es un momento
    for (size_t i = 0; i + 2 < out.size() + 0; ++i) {
        if (i + 2 >= out.size() || !(out[i].w == "el" || out[i].w == "al" || out[i].w == "del")) continue;
        const Token &m = out[i + 1], &sec = out[i + 2];
        const auto whole = [](const Token& x) { return x.kind == Kind::Number && !x.sign && x.num >= 0 && x.num == std::floor(x.num); };
        if (!whole(m) || !whole(sec) || m.num > 20 || sec.num > 59 || (sec.num < 10 && sec.end - sec.at < 2) || (i + 3 < out.size() && (measureWord(out[i + 3].w) || out[i + 3].w == "veces"))) continue;
        Token x = m;
        x.kind = Kind::Time, x.end = sec.end;
        x.raw = x.w = clock(m.num * 60 + sec.num);
        out.erase(out.begin() + long(i) + 1, out.begin() + long(i) + 3);
        out.insert(out.begin() + long(i) + 1, x);
    }

    // ---- "la última parte", "esa parte": el nombre, no el verbo partir
    for (size_t i = 1; i < out.size(); ++i)
        if (out[i].w == "parte" && out[i].verb != Do::None && (out[i - 1].w == "la" || out[i - 1].w == "una" || out[i - 1].w == "esa" || out[i - 1].w == "esta" || out[i - 1].w == "otra" || out[i - 1].w == "cada" || ordinal(out[i - 1].w)) && !(i + 1 < out.size() && (out[i + 1].noun() || (i + 2 < out.size() && out[i + 1].w == "la" && out[i + 2].noun())))) out[i].verb = Do::None, out[i].order = false, out[i].kind = Kind::Filler;
    // ---- "mi propia voz" es "mi voz"
    for (size_t i = 1; i + 1 < out.size(); ++i)
        if ((out[i].w == "propia" || out[i].w == "propio" || out[i].w == "propias") && (out[i - 1].w == "mi" || out[i - 1].w == "mis" || out[i - 1].w == "tu" || out[i - 1].w == "su")) out.erase(out.begin() + long(i));

    // ---- Las que pueden ser verbo o nombre: "la mezcla" y "mezcla la voz", "muy baja" y "baja la voz"
    using Set = std::unordered_set<std::string>;
    static const Set article = {"el", "la", "los", "las", "un", "una", "unos", "unas", "mi", "tu", "su", "mis", "este", "esta", "ese", "esa", "otro", "otra", "cada", "del", "al", "de", "primera", "segunda", "misma", "mismo"};
    static const Set state = {"esta", "estan", "suena", "suenan", "queda", "quedan", "oye", "oyen", "escucha", "escuchan", "sigue", "era", "va", "van", "mas", "muy", "menos", "tan", "demasiado", "bastante", "medio", "super", "poco", "algo"};
    static const Set adjective = {"baja", "limpia", "llena", "corta", "suelta", "junta", "completa", "doble"};   // adjetivos que también mandan
    static const Set object = {"el", "la", "los", "las", "un", "una", "todo", "mi"}, pronoun = {"se", "me", "te", "le", "lo", "la", "nos", "que", "no"};
    bool starts = true;   // solo ha habido muletillas desde la última coma
    for (size_t i = 0; i < out.size(); ++i) {
        Token& x = out[i];
        const std::string prev = i ? out[i - 1].w : ".", next = i + 1 < out.size() ? out[i + 1].w : ".";
        const bool last = i + 1 == out.size() || out[i + 1].kind == Kind::Comma, first = starts && !pronoun.count(prev);
        starts = x.kind == Kind::Comma || (starts && x.kind == Kind::Filler);
        const bool afterNoun = i > 0 && (out[i - 1].noun() || out[i - 1].kind == Kind::All) && !object.count(next) && !(i + 1 < out.size() && out[i + 1].kind == Kind::Number);
        const auto ended = [&](const char* tail) { return ends(x.w, tail); };
        const bool participle = x.verb != Do::None && !x.order && !x.infinitive && (ended("ado") || ended("ada") || ended("ados") || ended("adas") || ended("ido") || ended("ida") || ended("idos") || ended("idas"));
        const std::string prior = i > 1 ? out[i - 2].w : ".";
        static const Set life = {"tiempo", "igual", "miedo", "pena", "cosa", "risa", "rabia", "verguenza", "palo", "sueno"}, whose = {"lo", "la", "el", "los", "las", "una", "un"}, when = {"ayer", "anoche", "hoy", "antes", "recien", "ya"};
        if (x.w == "hecha" && first && (object.count(next) || next == "me" || next == "le" || next == "mas" || next == "algo")) {   // "hecha los coros para atras": echa
            x.w = "echa", x.fixed = true, x.verb = Do::Add, x.order = true;
            continue;
        }
        if (L.find(x.raw).past && x.clitic.empty() && x.verb != Do::None) {   // "grabé en mi cuarto", "la que entrené": lo que ya hizo, no lo que hay que hacer
            const bool accent = x.end >= 2 && x.end <= text.size() && text.compare(x.end - 2, 2, "é") == 0;
            const bool got = x.verb == Do::Search || x.verb == Do::Export || x.verb == Do::Record || x.verb == Do::Train;   // "el beat que compre"
            if (accent || (prev == "que" && (whose.count(prior) || (got && i > 1 && (out[i - 2].noun() || out[i - 2].kind == Kind::All || out[i - 2].kind == Kind::Common)))) || when.count(prev) || when.count(next) || (x.verb == Do::Record && next == "en")) {
                x.verb = Do::Other, x.order = x.wish = false;
                continue;
            }
        }
        if ((x.w == "da" && (life.count(next) || (prev == "que" && prior == "lo"))) || (x.w == "partir" && prev == "a" && (next == "de" || next == "del"))) {   // "no me da tiempo", "a todo lo que da", "a partir de"
            x.verb = Do::None, x.kind = Kind::Filler;
            continue;
        }
        if ((x.w == "hueco" || x.w == "huecos") && (article.count(prev) || prev == "hay" || prev == "algun")) {   // "hay un hueco": un silencio. "Suena hueco" es otra cosa
            x.kind = Kind::Common, x.val.clear();
            continue;
        }
        if (x.w == "sueno" && !article.count(prev) && prev != "tengo" && prev != "con" && prev != "da" && prev != "mucho") {   // "sueno como con la nariz tapada"
            x.verb = Do::Sound, x.kind = Kind::None, x.order = x.wish = false;
            continue;
        }
        if (x.w == "re" && i + 1 < out.size() && (out[i + 1].kind == Kind::Tone || out[i + 1].kind == Kind::Loud || out[i + 1].kind == Kind::Quiet || out[i + 1].kind == Kind::Nice || out[i + 1].kind == Kind::Poor || out[i + 1].w == "mal" || out[i + 1].w == "bien" || out[i + 1].w == "lento" || out[i + 1].w == "rapido")) {   // "re finita": muy
            x.w = "muy", x.kind = Kind::Degree, x.fixed = true;
            continue;
        }
        if ((x.w == "lleva" || x.w == "llevan") && (next == "mucho" || next == "mucha" || next == "demasiado" || next == "demasiada" || next == "tanto" || next == "tanta" || next == "poco" || next == "poca" || next == "muy" || next == "un" || next == "bastante" || next == "algo" || (i + 1 < out.size() && (out[i + 1].kind == Kind::Fx || out[i + 1].kind == Kind::AnyFx)))) {   // "lleva mucho eco": tiene
            x.w = x.w == "lleva" ? "tiene" : "tienen", x.verb = Do::None, x.kind = Kind::Filler, x.order = x.wish = false, x.fixed = true;
            continue;
        }
        if ((x.w == "acabo" || x.w == "acabas" || x.w == "acaba" || x.w == "acabamos") && next == "de" && i + 2 < out.size() && out[i + 2].infinitive) {   // "lo que acabo de grabar": hace un momento, y no terminar nada
            x.verb = Do::None, x.kind = Kind::Filler, x.order = x.wish = false;
            continue;
        }
        if (x.w == "doble" && (prev == "el" || prev == "al") && (next == "de" || last)) {   // "el doble de fuerte", "la voz al doble": cuánto
            x.verb = Do::None, x.kind = Kind::Common, x.val.clear();
            continue;
        }
        static const Set to = {"me", "te", "le", "lo", "la", "los", "las", "nos"};
        if (x.w == "subes" || (x.w == "bajas" && (to.count(prev) || object.count(next)))) {   // "me bajas la música" lo pide; "van muy bajas" cuenta cómo están
            x.verb = x.w == "subes" ? Do::Up : Do::Down, x.kind = Kind::None, x.order = x.wish = false, x.val.clear();
            continue;
        }
        if ((x.w == "oiga" || x.w == "oigan" || x.w == "mire" || x.w == "miren" || x.w == "vea" || x.w == "fijese") && first && !last) {   // "oiga, subame la voz"
            x.verb = Do::None, x.kind = Kind::Filler, x.order = x.wish = false;
            continue;
        }
        // "ponle nombre", "hazle copia": detrás de una orden con "le" va una cosa, no otra orden
        if (x.verb != Do::None && x.order && !x.infinitive && x.clitic.empty() && (x.kind == Kind::None || x.kind == Kind::Common) && i > 0 && out[i - 1].order && (out[i - 1].clitic == "le" || out[i - 1].clitic == "les") && (out[i - 1].verb == Do::Add || out[i - 1].verb == Do::Make || out[i - 1].verb == Do::Change) && out[i - 1].w != "dale" && !object.count(next)) {
            x.verb = Do::None, x.order = x.wish = false, x.kind = Kind::Common;
            continue;
        }
        static const Set names = {"un", "una", "unos", "unas", "del", "al", "ningun", "algun", "este", "ese", "en"};
        if (x.verb != Do::None && !x.infinitive && x.clitic.empty() && x.kind == Kind::None && names.count(prev) && !(prev == "ese" && x.order)) {   // "un cambio de ritmo", "en descargas"
            x.verb = Do::None, x.order = x.wish = false, x.kind = Kind::Common;
            continue;
        }
        if (x.verb != Do::None && x.kind == Kind::Common && prev == "que" && (prior == "en" || prior == "a" || prior == "de")) {   // "en qué nota está"
            x.verb = Do::None, x.order = false;
            continue;
        }
        if (x.w == "principal" && prev == "la" && !(i > 1 && out[i - 2].noun())) {   // "los dobles no van con la principal"
            x.kind = Kind::Track, x.val = "voz";
            continue;
        }
        static const std::unordered_set<int> lasting = {int(Do::Saturate), int(Do::Detune), int(Do::Compress), int(Do::Align), int(Do::Mask), int(Do::Mute), int(Do::Off), int(Do::Double)};
        if (participle && state.count(prev) && !lasting.count(int(x.verb))) {   // "está muy cargado" no manda cargar nada
            x.verb = Do::None;
            if (x.kind == Kind::None) x.kind = Kind::Common;
        } else if (x.w == "adelante" && x.verb != Do::None && (prev == "mas" || prev == "para" || prev == "hacia" || prev == "muy")) {
            x.verb = Do::None, x.kind = Kind::Loud;
        } else if (x.w == "adelante" && x.verb != Do::None && i > 0 && (out[i - 1].noun() || prev == "bien" || prev == "principal" || prev == "quede" || prev == "suene")) {   // "pon la voz alante": no manda adelantar nada
            x.verb = Do::None;
            if (x.kind == Kind::None) x.kind = Kind::Common;
        } else if (x.infinitive && (prev == "para" || (prev == "de" && !(i > 1 && out[i - 2].verb == Do::Stop))) && out[0].w != "como") {   // "lista para subir": no manda nada; "¿cómo hago para grabar?", sí
            x.verb = Do::None, x.kind = Kind::Filler;
        } else if (x.w == "bajo" || x.w == "bajos") {
            x.verb = Do::None;
            if (state.count(prev) || (afterNoun && prev != "bajo")) x.kind = Kind::Quiet, x.val.clear();
        } else if (x.w == "altos" && (prev == "los" || prev == "unos")) {
            x.kind = Kind::Tone, x.val = "agudos=";
        } else if (x.w == "caja" && prev == "a") {
            x.kind = Kind::Tone, x.val = "caja=!";
        } else if (x.w == "para") {   // "para la música", y no "para Spotify"
            const bool sound = i + 2 < out.size() && (out[i + 2].kind == Kind::All || out[i + 2].val == "beat" || out[i + 2].w == "reproduccion") && i + 3 >= out.size();
            if (!first || !(last || next == "ya" || next == "todo" || next == "de" || sound)) x.verb = Do::None;
        } else if (x.w == "mira" || x.w == "oye" || x.w == "dale") {   // muletillas, salvo que manden algo
            if (x.w == "oye" && (prev == "se" || prev == "me" || prev == "te" || prev == "nos")) {   // "la guitarra casi ni se oye"
                x.kind = Kind::None;
                continue;
            }
            const bool more = std::any_of(out.begin() + long(i) + 1, out.end(), [](const Token& y) { return y.verb != Do::None && y.verb != Do::Can && y.w != "pasa"; });
            if (last || (first && (x.w == "oye" || (x.w == "mira" && more) || (i + 1 < out.size() && out[i + 1].order && out[i + 1].kind == Kind::None)))) x.verb = Do::None;
            else x.kind = Kind::None;
        } else if (x.verb != Do::None && x.clitic.empty() && x.kind != Kind::None) {
            const bool noun = !x.order || x.kind == Kind::Filler || article.count(prev) || (adjective.count(x.w) && (state.count(prev) || afterNoun || (i > 0 && (out[i - 1].verb == Do::Leave || out[i - 1].verb == Do::Make || out[i - 1].verb == Do::Add) && (out[i - 1].clitic.ends_with("la") || out[i - 1].clitic.ends_with("lo") || out[i - 1].clitic.ends_with("las") || out[i - 1].clitic.ends_with("los")))));   // "déjala limpia"
            if (noun) x.verb = Do::None;
            else x.kind = Kind::None, x.val.clear();
        }
        if (x.verb != Do::None && x.kind == Kind::Common) x.kind = Kind::None;
        static const Set weak = {"me", "te", "se", "nos"}, direct = {"la", "lo", "las", "los"};
        if (x.verb != Do::None && x.order && !x.wish && x.clitic.empty() && (weak.count(prev) || (direct.count(prev) && weak.count(prior)))) x.order = false;   // "me la mezcla un colega", "se oye": cuenta lo que pasa; mandar sería "mézclamela"
    }
    return out;
}

}  // namespace surge::lang
