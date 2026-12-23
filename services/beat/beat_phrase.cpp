#include "services/beat/beat_phrase.h"

#include <algorithm>
#include <cctype>
#include <initializer_list>

namespace surge::beat {

namespace {

using std::string;

// Las palabras que escribe cada boton.
const char* genreWords(Genre g) {
    static const char* const w[] = {"trap", "reggaetón", "perreo", "dembow", "drill", "boom bap", "R&B", "afrobeat", "corrido tumbado", "house", "pop", "lo-fi", "balada"};
    return w[size_t(g)];
}
const char* moodWords(Mood m, bool feminine) {
    static const char* const him[] = {"", "oscuro", "triste", "romántico", "alegre", "agresivo", "tranquilo", "épico", "de fiesta", "soñador"};
    static const char* const her[] = {"", "oscura", "triste", "romántica", "alegre", "agresiva", "tranquila", "épica", "de fiesta", "soñadora"};
    return (feminine ? her : him)[size_t(m)];
}
string soundWords(Sound s) {
    string w = soundName(s);
    if (w.size() > 1 && (unsigned char)w[0] == 0xC3) w[1] = char((unsigned char)w[1] | 0x20u);  // "Órgano"
    else if (!w.empty()) w[0] = char(std::tolower((unsigned char)w[0]));
    return w;
}

bool space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

struct Word {
    size_t at, end;
};
Word wordBefore(const string& t, size_t p) {
    while (p > 0 && space(t[p - 1])) --p;
    size_t a = p;
    while (a > 0 && !space(t[a - 1]) && t[a - 1] != ',' && t[a - 1] != '.' && t[a - 1] != ';') --a;
    return {a, p};
}
Word wordAt(const string& t, size_t p) {
    while (p < t.size() && space(t[p])) ++p;
    size_t e = p;
    while (e < t.size() && !space(t[e]) && t[e] != ',' && t[e] != '.' && t[e] != ';') ++e;
    return {p, e};
}
// Sin mayusculas ni tildes, para comparar palabras sueltas.
string plain(const string& s) {
    string o;
    for (size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = (unsigned char)s[i];
        if (c == 0xC3 && i + 1 < s.size()) {
            const unsigned char d = (unsigned char)s[++i] | 0x20u;
            o += d <= 0xA5 ? 'a' : d <= 0xAB ? 'e' : d <= 0xAF ? 'i' : d == 0xB1 ? 'n' : d <= 0xB6 ? 'o' : 'u';
        } else {
            o += char(std::tolower(c));
        }
    }
    return o;
}
bool isOne(const string& t, const Word& w, std::initializer_list<const char*> words) {
    const string p = plain(t.substr(w.at, w.end - w.at));
    return !p.empty() && std::any_of(words.begin(), words.end(), [&](const char* x) { return p == x; });
}

// Lo que va delante de un trozo y se marcha con el: "con unas", "sin", "que lleve", "muy"...
bool leads(const string& t, const Word& w) {
    return isOne(t, w, {"con", "sin", "de", "que", "y", "e", "ni", "un", "una", "unos", "unas", "el", "la", "los", "las", "muy", "mas", "menos", "mucho", "mucha", "algo", "bien", "super", "poco", "a", "en",
                        "mete", "metele", "ponle", "pon", "anade", "anadele", "agrega", "agregale", "suma", "lleve", "tenga", "sea", "suene", "quiero", "quita", "quitale", "nada", "no", "dure"});
}
size_t leadStart(const string& t, size_t at, bool comma = true) {
    size_t p = at;
    for (;;) {
        const Word w = wordBefore(t, p);
        // Una coma corta: lo de antes es otra cosa.
        if (w.at == w.end || !leads(t, w)) break;
        p = w.at;
    }
    if (comma) {
        size_t q = p;
        while (q > 0 && space(t[q - 1])) --q;
        if (q > 0 && t[q - 1] == ',') return q - 1;
    }
    return p;
}

// Un espacio entre palabras, ninguno delante de una coma, y sin restos al principio ni al final.
string tidy(const string& s) {
    string o;
    for (char c : s) {
        if (c == '\t' || c == '\r') c = ' ';
        if (c == ' ' && (o.empty() || o.back() == ' ' || o.back() == '\n')) continue;
        if ((c == ',' || c == '.' || c == ';' || c == '\n') && !o.empty() && o.back() == ' ') o.pop_back();
        if (c == ',' && (o.empty() || o.back() == ',')) continue;
        o += c;
    }
    size_t a = 0;
    for (bool more = true; more;) {  // "y piano", ", con piano": sin nada delante, la union sobra
        more = false;
        while (a < o.size() && (space(o[a]) || o[a] == ',')) ++a;
        const Word w = wordAt(o, a);
        if (isOne(o, w, {"y", "e", "ni"})) a = w.end, more = true;
    }
    o.erase(0, a);
    while (!o.empty() && (space(o.back()) || o.back() == ',')) o.pop_back();
    return o;
}
string cut(const string& t, size_t a, size_t b) { return tidy(t.substr(0, a) + " " + t.substr(b)); }
string put(const string& t, size_t at, const string& words) {
    const bool comma = !words.empty() && words[0] == ',';
    return tidy(t.substr(0, at) + (comma ? "" : " ") + words + " " + t.substr(at));
}
// "Oscuro con piano" con algo delante pasa a "Trap oscuro con piano".
string putFirst(const string& text, string words) {
    string t = tidy(text);
    if (t.size() > 1 && std::isupper((unsigned char)t[0]) && std::islower((unsigned char)t[1])) {
        t[0] = char(std::tolower((unsigned char)t[0]));
        words[0] = char(std::toupper((unsigned char)words[0]));
    }
    return tidy(words + " " + t);
}

// "una instrumental", "un beat": delante de que va el genero, y si es ella o el.
struct Noun {
    size_t end = string::npos;
    bool feminine = false;
};
Noun nounOf(const string& t) {
    for (size_t p = 0; p < t.size();) {
        const Word w = wordAt(t, p);
        if (w.at == w.end) {
            p = w.end + 1;
            continue;
        }
        if (isOne(t, w, {"instrumental", "instrumentales", "base", "bases", "cancion", "canciones", "pista", "musica"})) return {w.end, true};
        if (isOne(t, w, {"beat", "beats", "tema", "temazo", "loop", "bucle"})) return {w.end, false};
        p = w.end;
    }
    return {};
}

bool isPart(Facet f) { return f == Facet::Sound || f == Facet::Melody || f == Facet::Drums || f == Facet::Bass || f == Facet::Glide || f == Facet::Percussion; }

// Trozos seguidos de la misma lista: "con piano, guitarra y campanas", "sin piano ni bajo", "oscuro y triste".
struct List {
    std::vector<size_t> items;  // indices en 'parts'
    bool on = true;
    size_t at = 0, end = 0;     // del primero al ultimo
};
std::vector<List> listsOf(const string& t, const std::vector<PhrasePart>& parts, bool moods) {
    std::vector<List> out;
    for (size_t k = 0; k < parts.size(); ++k) {
        const PhrasePart& p = parts[k];
        if (moods ? p.facet != Facet::Mood : !isPart(p.facet)) continue;
        bool joined = !out.empty() && out.back().on == p.on;
        if (joined)
            for (size_t q = out.back().end; q < p.at && joined;) {
                if (space(t[q]) || t[q] == ',') {
                    ++q;
                    continue;
                }
                const Word w = wordAt(t, q);
                joined = w.end <= p.at && leads(t, w) && !isOne(t, w, {"sin", "a", "en"});
                q = w.end;
            }
        if (!joined) out.push_back({{}, p.on, p.at, 0});
        out.back().items.push_back(k);
        out.back().end = p.at + p.length;
    }
    return out;
}
// El trozo con su articulo: "unas campanas".
string withArticle(const string& t, const PhrasePart& p) {
    const Word w = wordBefore(t, p.at);
    const size_t a = isOne(t, w, {"un", "una", "unos", "unas", "el", "la", "los", "las", "mucho", "mucha", "poco"}) ? w.at : p.at;
    return t.substr(a, p.at + p.length - a);
}
string joinList(const std::vector<string>& v, bool on) {
    string o;
    for (size_t k = 0; k < v.size(); ++k) o += (k == 0 ? "" : k + 1 < v.size() ? ", " : on ? " y " : " ni ") + v[k];
    return o;
}
// Reescribe una lista sin el elemento 'drop' y con 'extra' al final. Vacia, se va entera con su "con" o su "sin".
string rewriteList(const string& t, const std::vector<PhrasePart>& parts, const List& l, size_t drop, const string& extra) {
    std::vector<string> v;
    for (size_t k : l.items)
        if (k != drop) v.push_back(withArticle(t, parts[k]));
    if (!extra.empty()) v.push_back(extra);
    const PhrasePart& first = parts[l.items[0]];
    if (v.empty()) return cut(t, leadStart(t, first.at), l.end);
    const Word w = wordBefore(t, first.at);
    const size_t a = withArticle(t, first).size() > first.length ? w.at : first.at;
    return tidy(t.substr(0, a) + joinList(v, l.on) + t.substr(l.end));
}
// Donde acaba lo que dice que es: "un trap oscuro y triste". Ahi detras van el tempo y la tonalidad.
size_t endOfWhat(const string& t, const std::vector<PhrasePart>& parts) {
    size_t e = 0;
    for (const PhrasePart& p : parts)
        if (p.on && (p.facet == Facet::Genre || p.facet == Facet::Mood || p.facet == Facet::Era || p.facet == Facet::Artist)) e = std::max(e, p.at + p.length);
    // "pop con campanas, bucle de 8 compases": lo que es ya estaba dicho antes de la coma.
    if (const Noun n = nounOf(t); n.end != string::npos && n.end > e && (e == 0 || t.find(',', e) >= n.end)) e = n.end;
    return e;
}
bool feminineIn(const string& t, const std::vector<PhrasePart>& parts) {
    if (const Noun n = nounOf(t); n.end != string::npos) return n.feminine;
    for (const PhrasePart& p : parts)
        if (p.facet == Facet::Genre) return Genre(p.value) == Genre::Ballad;
    return false;
}
// Los adjetivos que escriben los botones van en el genero de lo que acompanan: "trap oscuro", "balada oscura".
string agree(string t) {
    const std::vector<PhrasePart> parts = phraseParts(t);
    const bool her = feminineIn(t, parts);
    for (size_t k = parts.size(); k-- > 0;) {
        const PhrasePart& p = parts[k];
        if (p.facet != Facet::Mood) continue;
        const char *other = moodWords(Mood(p.value), !her), *mine = moodWords(Mood(p.value), her);
        if (plain(t.substr(p.at, p.length)) == plain(other)) t.replace(p.at, p.length, mine);
    }
    return t;
}
// Quita todos los trozos de una clase, con lo que los une a la frase.
string without(string t, Facet f) {
    for (int guard = 0; guard < 16; ++guard) {
        const std::vector<PhrasePart> parts = phraseParts(t);
        const auto p = std::find_if(parts.begin(), parts.end(), [&](const PhrasePart& x) { return x.facet == f; });
        if (p == parts.end()) break;
        t = cut(t, leadStart(t, p->at), p->at + p->length);
    }
    return t;
}
// Pone 'words' donde estaba el primer trozo de esa clase (y quita los demas), o en 'at' si no habia ninguno.
string replaceOrPut(const string& text, Facet f, const string& words, size_t at) {
    const std::vector<PhrasePart> parts = phraseParts(text);
    const auto p = std::find_if(parts.begin(), parts.end(), [&](const PhrasePart& x) { return x.facet == f; });
    if (p == parts.end()) return put(text, at, words);
    const string rest = without(text.substr(p->at + p->length), f);
    string w = words;
    if (w[0] == ',') w = w.substr(2);
    return tidy(text.substr(0, p->at) + w + (rest.empty() || rest[0] == ',' ? "" : " ") + rest);
}

// Quita la palabra "bucle". Si el genero o el ambiente iban con ella ("bucle de trap oscuro"), se devuelven a su sitio.
string withoutLoop(const string& text) {
    string t = text;
    for (int guard = 0; guard < 16; ++guard) {
        const std::vector<PhrasePart> parts = phraseParts(t);
        size_t k = 0;
        while (k < parts.size() && parts[k].facet != Facet::Loop) ++k;
        if (k == parts.size()) break;
        const size_t comma = std::min(t.find(',', parts[k].at), t.size());
        int genre = -1, mood = -1;
        for (size_t j = parts.size(); j-- > k + 1;) {
            const PhrasePart& p = parts[j];
            if (p.at >= comma || !p.on || (p.facet != Facet::Genre && p.facet != Facet::Mood)) continue;
            (p.facet == Facet::Genre ? genre : mood) = p.value;
            t = cut(t, leadStart(t, p.at, false), p.at + p.length);
        }
        t = cut(t, leadStart(t, parts[k].at), parts[k].at + parts[k].length);
        if (genre >= 0) t = withGenre(t, Genre(genre));
        if (mood >= 0) t = withMood(t, Mood(mood));
    }
    return t;
}
bool hasLoop(const string& t) {
    const std::vector<PhrasePart> parts = phraseParts(t);
    return std::any_of(parts.begin(), parts.end(), [](const PhrasePart& p) { return p.facet == Facet::Loop && p.on; });
}

}  // namespace

string withGenre(const string& text, Genre g) {
    const string words = genreWords(g);
    std::vector<PhrasePart> parts = phraseParts(text);
    const auto first = std::find_if(parts.begin(), parts.end(), [](const PhrasePart& p) { return p.facet == Facet::Genre; });
    string t;
    if (first != parts.end()) {
        // Los demas generos que se nombran se van: no se mezclan dos.
        string rest = text.substr(first->at + first->length);
        rest = without(rest, Facet::Genre);
        t = text.substr(0, first->at) + words + (rest.empty() || rest[0] == ',' ? "" : " ") + rest;
        if (first->at == 0 && !text.empty() && std::isupper((unsigned char)text[0])) t[0] = char(std::toupper((unsigned char)t[0]));
        t = tidy(t);
    } else if (const Noun n = nounOf(text); n.end != string::npos) {
        t = put(text, n.end, "de " + words);
    } else {
        t = putFirst(text, words);
    }
    // "reggaeton actual" es perreo y "perreo de los 2000", reggaeton: si la epoca lleva la contraria, se quita.
    if (parseRequest(t).request.genre != g)
        if (const string timeless = without(text, Facet::Era); timeless != text) return withGenre(timeless, g);
    return agree(t);
}

string withMood(const string& text, Mood m) {
    string t = text;
    // Se queda una sola lista de ambientes, en el sitio de la primera.
    for (int guard = 0; guard < 16; ++guard) {
        const std::vector<PhrasePart> parts = phraseParts(t);
        const std::vector<List> l = listsOf(t, parts, true);
        if (l.empty()) break;
        const List& last = l.back();
        if (l.size() == 1 && m != Mood::None && last.on) {
            t = tidy(t.substr(0, last.at) + moodWords(m, feminineIn(t, parts)) + t.substr(last.end));
            return agree(t);
        }
        t = cut(t, leadStart(t, last.at), last.end);
    }
    if (m == Mood::None) return tidy(t);
    const std::vector<PhrasePart> parts = phraseParts(t);
    const string word = moodWords(m, feminineIn(t, parts));
    for (const PhrasePart& p : parts)
        if (p.facet == Facet::Genre) return agree(put(t, p.at + p.length, word));
    if (const Noun n = nounOf(t); n.end != string::npos) return agree(put(t, n.end, word));
    return putFirst(t, string("instrumental ") + moodWords(m, true));
}

string withSound(const string& text, Sound s, bool on) {
    string t = text;
    for (int guard = 0; guard < 16; ++guard) {
        const std::vector<PhrasePart> parts = phraseParts(t);
        size_t k = 0;
        while (k < parts.size() && !(parts[k].facet == Facet::Sound && parts[k].value == int(s))) ++k;
        if (k == parts.size()) break;
        if (on && parts[k].on) return tidy(t);
        for (const List& l : listsOf(t, parts, false))
            if (std::find(l.items.begin(), l.items.end(), k) != l.items.end()) {
                t = rewriteList(t, parts, l, k, "");
                break;
            }
    }
    if (!on) return tidy(t);
    const std::vector<PhrasePart> parts = phraseParts(t);
    const std::vector<List> lists = listsOf(t, parts, false);
    for (auto l = lists.rbegin(); l != lists.rend(); ++l)
        if (l->on) return rewriteList(t, parts, *l, size_t(-1), soundWords(s));
    const string words = "con " + soundWords(s);
    if (tidy(t).empty()) return words;
    return put(t, t.size(), !lists.empty() || t.find(',') != string::npos ? ", " + words : words);
}

string withoutPart(const string& text, Facet part, bool off) {
    if (part != Facet::Melody && part != Facet::Drums && part != Facet::Bass) return text;
    string t = text;
    for (int guard = 0; guard < 16; ++guard) {
        const std::vector<PhrasePart> parts = phraseParts(t);
        size_t k = 0;
        while (k < parts.size() && parts[k].facet != part) ++k;
        if (k == parts.size()) break;
        if (off && !parts[k].on) return tidy(t);
        for (const List& l : listsOf(t, parts, false))
            if (std::find(l.items.begin(), l.items.end(), k) != l.items.end()) {
                t = rewriteList(t, parts, l, k, "");
                break;
            }
    }
    const string word = part == Facet::Melody ? "melodía" : part == Facet::Drums ? "batería" : "bajo";
    if (!off) {   // en «solo a piano» la batería no suena sin que nadie diga «sin batería»: para que vuelva hay que nombrarla
        const BeatRequest r = parseRequest(t).request;
        const bool still = part == Facet::Melody ? r.noMelody : part == Facet::Drums ? r.noDrums : r.noBass;
        return r.only && still ? put(t, t.size(), ", con " + word) : tidy(t);
    }
    const std::vector<PhrasePart> parts = phraseParts(t);
    const std::vector<List> lists = listsOf(t, parts, false);
    for (auto l = lists.rbegin(); l != lists.rend(); ++l)
        if (!l->on) return rewriteList(t, parts, *l, size_t(-1), word);
    return tidy(t).empty() ? "sin " + word : put(t, t.size(), !lists.empty() || t.find(',') != string::npos ? ", sin " + word : "sin " + word);
}

string withOnly(const string& text, bool on) {
    if (parseRequest(text).request.only == on) return tidy(text);
    if (on) {   // delante del primero que se nombra, con lo que lleve: "balada con piano" pasa a "balada solo con piano"
        const std::vector<PhrasePart> parts = phraseParts(text);
        for (const List& l : listsOf(text, parts, false)) {
            if (!l.on) continue;
            const string t = put(text, leadStart(text, l.at, false), "solo");
            return parseRequest(t).request.only ? t : tidy(text);
        }
        return tidy(text);
    }
    string t = text;
    for (size_t p = 0; p < t.size();) {
        const Word w = wordAt(t, p), next = wordAt(t, w.end);
        const bool more = isOne(t, w, {"nada"}) && isOne(t, next, {"mas"});
        if (w.at == w.end) {
            p = w.end + 1;
        } else if (more || isOne(t, w, {"solo", "sola", "solos", "solas", "solamente", "unicamente", "exclusivamente", "nomas", "puro", "pura", "puros", "puras", "solito", "solita", "acustico", "acustica", "unplugged", "desenchufado", "desenchufada"})) {
            t = t.substr(0, w.at) + t.substr(more ? next.end : w.end);
            p = w.at;
        } else {
            p = w.end;
        }
    }
    return tidy(t);
}

string withGlide(const string& text, bool on) {
    string t = text;
    for (int guard = 0; guard < 16; ++guard) {
        const std::vector<PhrasePart> parts = phraseParts(t);
        size_t k = 0;
        while (k < parts.size() && parts[k].facet != Facet::Glide) ++k;
        if (k == parts.size()) break;
        if (on && parts[k].on) return tidy(t);
        for (const List& l : listsOf(t, parts, false))
            if (std::find(l.items.begin(), l.items.end(), k) != l.items.end()) {
                t = rewriteList(t, parts, l, k, "");
                break;
            }
    }
    if (!on) return tidy(t);
    const std::vector<PhrasePart> parts = phraseParts(t);
    const std::vector<List> lists = listsOf(t, parts, false);
    for (auto l = lists.rbegin(); l != lists.rend(); ++l)
        if (l->on) return rewriteList(t, parts, *l, size_t(-1), "glides");
    return tidy(t).empty() ? "con glides" : put(t, t.size(), !lists.empty() || t.find(',') != string::npos ? ", con glides" : "con glides");
}

string withTempo(const string& text, int bpm) {
    if (bpm <= 0) return without(text, Facet::Tempo);
    return replaceOrPut(text, Facet::Tempo, "a " + std::to_string(bpm), endOfWhat(text, phraseParts(text)));
}

string withKey(const string& text, int key, int mode) {
    if (key < 0) return without(text, Facet::Key);
    static const char* const major[] = {"do", "reb", "re", "mib", "mi", "fa", "fa#", "sol", "lab", "la", "sib", "si"};
    static const char* const minor[] = {"do", "do#", "re", "mib", "mi", "fa", "fa#", "sol", "sol#", "la", "sib", "si"};
    const string words = string("en ") + (mode == 1 ? major : minor)[size_t(key % 12)] + (mode == 1 ? " mayor" : " menor");
    const std::vector<PhrasePart> parts = phraseParts(text);
    size_t at = endOfWhat(text, parts);
    for (const PhrasePart& p : parts)
        if (p.facet == Facet::Tempo) at = std::max(at, p.at + p.length);
    return replaceOrPut(text, Facet::Key, words, at);
}

string withLength(const string& text, int seconds) {
    string t = tidy(text);
    if (seconds <= 0 || hasLoop(t)) t = without(withoutLoop(t), Facet::Length);  // los compases eran del bucle
    if (seconds <= 0) return t;
    string words;
    if (seconds % 60 == 0) words = std::to_string(seconds / 60) + (seconds == 60 ? " minuto" : " minutos");
    else words = std::to_string(seconds / 60) + ":" + (seconds % 60 < 10 ? "0" : "") + std::to_string(seconds % 60);
    return replaceOrPut(t, Facet::Length, tidy(t).empty() ? words : ", " + words, t.size());
}

string withLoop(const string& text, int bars) {
    if (bars <= 0) return without(withoutLoop(tidy(text)), Facet::Length);
    const string words = "de " + std::to_string(bars) + " compases";
    if (hasLoop(text)) {
        const std::vector<PhrasePart> parts = phraseParts(text);
        size_t at = 0;
        for (const PhrasePart& p : parts)
            if (p.facet == Facet::Loop && !at) at = p.at + p.length;
        const size_t comma = std::min(text.find(',', at), text.size());
        for (const PhrasePart& p : parts)
            if (p.at >= at && p.at < comma && (p.facet == Facet::Genre || p.facet == Facet::Mood)) at = p.at + p.length;
        return replaceOrPut(text, Facet::Length, words, at);
    }
    const string t = without(text, Facet::Length);
    return put(t, t.size(), (tidy(t).empty() ? "bucle " : ", bucle ") + words);
}

}  // namespace surge::beat
