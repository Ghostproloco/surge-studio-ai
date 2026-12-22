// Ortografía y prosodia del español: letras, sílabas, sonidos y acento de cada palabra.
//
// La palabra se lee de izquierda a derecha como una fila de unidades (una vocal, o una consonante que puede ocupar dos
// letras: ch, ll, rr, qu, gu...). Las vocales seguidas forman un núcleo o se separan según las reglas de diptongos e
// hiatos, y las consonantes de en medio se reparten entre las dos sílabas.
#include <algorithm>
#include <map>
#include <set>

#include "services/song/song_internal.h"

namespace surge::song {

// ---- UTF-8 ----
Text toText32(const std::string& s) {
    Text out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        int n = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 0;
        char32_t v = c < 0x80 ? c : c >= 0xF0 ? c & 0x07u : c >= 0xE0 ? c & 0x0Fu : c & 0x1Fu;
        bool good = n > 0 && i + size_t(n) <= s.size();
        for (int k = 1; good && k < n; ++k) {
            const unsigned char d = (unsigned char)s[i + size_t(k)];
            if ((d & 0xC0) != 0x80) good = false;
            v = (v << 6) | (d & 0x3Fu);
        }
        if (!good) {  // byte suelto: se marca y se sigue
            out += U'\uFFFD';
            ++i;
            continue;
        }
        // Tildes escritas aparte (así las guardan los nombres de archivo de Mac): se unen a su letra.
        if ((v == 0x301 || v == 0x303 || v == 0x308 || v == 0x300) && !out.empty()) {
            const char32_t b = out.back();
            static const std::map<std::pair<char32_t, char32_t>, char32_t> join = {
                {{U'a', 0x301}, U'á'}, {{U'e', 0x301}, U'é'}, {{U'i', 0x301}, U'í'}, {{U'o', 0x301}, U'ó'}, {{U'u', 0x301}, U'ú'},
                {{U'A', 0x301}, U'Á'}, {{U'E', 0x301}, U'É'}, {{U'I', 0x301}, U'Í'}, {{U'O', 0x301}, U'Ó'}, {{U'U', 0x301}, U'Ú'},
                {{U'n', 0x303}, U'ñ'}, {{U'N', 0x303}, U'Ñ'}, {{U'u', 0x308}, U'ü'}, {{U'U', 0x308}, U'Ü'}};
            const auto it = join.find({b, v});
            if (it != join.end()) out.back() = it->second;
            i += size_t(n);
            continue;
        }
        out += v;
        i += size_t(n);
    }
    return out;
}

std::string toUtf8(const Text& t) {
    std::string out;
    for (char32_t c : t) {
        if (c < 0x80) out += char(c);
        else if (c < 0x800) {
            out += char(0xC0 | (c >> 6));
            out += char(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += char(0xE0 | (c >> 12));
            out += char(0x80 | ((c >> 6) & 0x3F));
            out += char(0x80 | (c & 0x3F));
        } else {
            out += char(0xF0 | (c >> 18));
            out += char(0x80 | ((c >> 12) & 0x3F));
            out += char(0x80 | ((c >> 6) & 0x3F));
            out += char(0x80 | (c & 0x3F));
        }
    }
    return out;
}

char32_t lowerOf(char32_t c) {
    if (c >= U'A' && c <= U'Z') return c + 32;
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;  // À..Þ
    return c;
}
char32_t upperOf(char32_t c) {
    if (c >= U'a' && c <= U'z') return c - 32;
    if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return c - 32;
    return c;
}
bool isUpper(char32_t c) { return lowerOf(c) != c; }
bool isDigit(char32_t c) { return c >= U'0' && c <= U'9'; }
bool isLetter(char32_t c) {
    const char32_t l = lowerOf(c);
    return (l >= U'a' && l <= U'z') || (l >= 0xE0 && l <= 0xFF && l != 0xF7);
}
char32_t plainOf(char32_t c) {
    switch (c = lowerOf(c)) {
        case U'á': case U'à': case U'â': case U'ä': case U'ã': return U'a';
        case U'é': case U'è': case U'ê': case U'ë': return U'e';
        case U'í': case U'ì': case U'î': case U'ï': return U'i';
        case U'ó': case U'ò': case U'ô': case U'ö': case U'õ': return U'o';
        case U'ú': case U'ù': case U'û': case U'ü': return U'u';
        case U'ç': return U'c';
        default: return c;
    }
}
bool isVowelLetter(char32_t c) {
    const char32_t p = plainOf(c);
    return p == U'a' || p == U'e' || p == U'i' || p == U'o' || p == U'u';
}
Text lowered(const Text& t) {
    Text o = t;
    for (char32_t& c : o) c = lowerOf(c);
    return o;
}
std::string trimmed(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') ++a;
    while (b > a && (unsigned char)s[b - 1] <= ' ') --b;
    return s.substr(a, b - a);
}
std::string plainText(const std::string& utf8) {
    Text o;
    for (char32_t c : toText32(utf8)) {
        if (isLetter(c)) o += plainOf(c) == U'ñ' ? U'n' : plainOf(c);
        else if (isDigit(c)) o += c;
        else if (!o.empty() && o.back() != U' ') o += U' ';
    }
    while (!o.empty() && o.back() == U' ') o.pop_back();
    return toUtf8(o);
}

bool isVowelPhone(const std::string& p) { return p == "a" || p == "e" || p == "i" || p == "o" || p == "u"; }
bool isGlidePhone(const std::string& p) { return p == "j" || p == "w"; }

namespace {

struct Unit {
    int from = 0, len = 1;            // letras que ocupa
    bool vowel = false, silent = false;
    bool open = false, tilde = false; // de las vocales
    char32_t base = 0;                // vocal sin tilde, o primera letra de la consonante
    std::vector<std::string> phones;  // de las consonantes
};

bool has(const Text& w, const char32_t* start) { return w.rfind(start, 0) == 0; }
bool front(char32_t c) { return plainOf(c) == U'e' || plainOf(c) == U'i'; }

// La equis de «México» suena como jota.
bool jotaX(const Text& w) {
    for (const char32_t* s : {U"méxic", U"mexic", U"mexiqu", U"texas", U"texan", U"tex-mex", U"oaxa", U"xalap", U"ximena", U"xavi"})
        if (has(w, s)) return true;
    return false;
}

std::vector<Unit> unitsOf(const Text& w, Accent accent) {
    const char* ce = accent == Accent::Spain ? "z" : "s";
    std::vector<Unit> out;
    const size_t n = w.size();
    auto at = [&](size_t i) { return i < n ? w[i] : U'\0'; };
    const bool jx = jotaX(w);
    // En «deshacer» la ese y la hache van aparte; en «show» son un solo sonido.
    const bool splitSh = has(w, U"desh") || has(w, U"transh") || has(w, U"tras");
    for (size_t i = 0; i < n;) {
        Unit u;
        u.from = int(i);
        const char32_t c = w[i], next = at(i + 1);
        u.base = plainOf(c);
        const auto cons = [&](std::initializer_list<const char*> p, int len = 1) {
            u.phones.assign(p.begin(), p.end());
            u.len = len;
        };
        if (isVowelLetter(c)) {
            u.vowel = true;
            u.open = u.base == U'a' || u.base == U'e' || u.base == U'o';
            u.tilde = c != u.base && c != U'ü';
        } else {
            switch (c) {
                case U'y':
                    if (isVowelLetter(next)) cons({"y"});
                    else {
                        u.vowel = true;
                        u.base = U'i';
                    }
                    break;
                case U'h':
                    if (next == U'u' && isVowelLetter(at(i + 2))) cons({"w"}, 2);
                    else if (next == U'i' && plainOf(at(i + 2)) == U'e') cons({"y"}, 2);
                    else u.silent = true;
                    break;
                case U'c':
                    if (next == U'h') cons({"ch"}, 2);
                    else if (next == U'k') cons({"k"}, 2);
                    else if (front(next)) cons({ce});
                    else cons({"k"});
                    break;
                case U'q':
                    if (next == U'u' && front(at(i + 2))) cons({"k"}, 2);
                    else cons({"k"});
                    break;
                case U'g':
                    if (next == U'u' && front(at(i + 2))) cons({"g"}, 2);
                    else if (front(next)) cons({"x"});
                    else cons({"g"});
                    break;
                case U'l':
                    if (next == U'l') cons({i + 2 < n ? "y" : "l"}, 2);
                    else cons({"l"});
                    break;
                case U'r':
                    if (next == U'r') cons({"rr"}, 2);
                    else if (i == 0 || w[i - 1] == U'n' || w[i - 1] == U'l' || w[i - 1] == U's') cons({"rr"});
                    else cons({"r"});
                    break;
                case U'n':
                    if (next == U'b' || next == U'p' || next == U'v') cons({"m"});
                    else cons({"n"});
                    break;
                case U's':
                    if (next == U'h' && !splitSh) cons({"sh"}, 2);
                    else cons({"s"});
                    break;
                case U'x':
                    if (jx) cons({"x"});
                    else if (i == 0) cons({"s"});
                    else cons({"k", "s"});
                    break;
                case U'z': cons({ce}); break;
                case U'j': cons({"x"}); break;
                case U'v': cons({"b"}); break;
                case U'ñ': cons({"ny"}); break;
                case U'ç': cons({"s"}); break;
                case U'b': cons({"b"}); break;
                case U'd': cons({"d"}); break;
                case U'f': cons({"f"}); break;
                case U'k': cons({"k"}); break;
                case U'm': cons({"m"}); break;
                case U'p': cons({"p"}); break;
                case U't': cons({"t"}); break;
                case U'w': cons({"w"}); break;
                default: u.silent = true; break;
            }
        }
        i += size_t(u.len);
        out.push_back(std::move(u));
    }
    // Grupos del principio con una letra que no se dice: psicólogo, gnomo, mnemotecnia, pterodáctilo.
    if (out.size() > 1 && !out[0].vowel && !out[1].vowel) {
        const char32_t a = out[0].base, b = out[1].base;
        if ((a == U'p' && (b == U's' || b == U't' || b == U'n')) || ((a == U'g' || a == U'm') && b == U'n')) {
            out[0].silent = true;
            out[0].phones.clear();
        }
    }
    return out;
}

// Si dos vocales seguidas van en la misma sílaba (la hache de en medio no cuenta).
bool sameNucleus(const Unit& a, const Unit& b) {
    if (a.open && b.open) return false;
    const bool accA = !a.open && a.tilde, accB = !b.open && b.tilde;
    if (a.open != b.open) return !(accA || accB);
    return a.base != b.base;   // cerrada con cerrada: diptongo, salvo que sea la misma repetida
}

// Consonantes que no se separan: pr, bl, dr...
bool cluster(const Unit& a, const Unit& b, Accent accent) {
    if (a.len != 1 || b.len != 1 || a.phones.size() != 1 || b.phones.size() != 1) return false;
    const std::string &x = a.phones[0], &y = b.phones[0];
    if (y != "l" && y != "r") return false;
    if (x == "p" || x == "b" || x == "f" || x == "k" || x == "g") return true;
    if (y == "r") return x == "t" || x == "d";
    return x == "t" && accent == Accent::Latin;   // «a-tle-ta» en América, «at-le-ta» en España
}

void nucleusPhones(const std::vector<Unit>& u, size_t a, size_t b, std::vector<std::string>& out) {
    std::vector<size_t> v;
    for (size_t i = a; i <= b; ++i)
        if (u[i].vowel) v.push_back(i);
    // La vocal que manda: la que lleva tilde, la abierta o, entre dos cerradas, la segunda («rui-do», «ciu-dad»), menos
    // en «muy».
    size_t main = v.back();
    bool found = false;
    for (size_t i : v)
        if (u[i].tilde) main = i, found = true;
    for (size_t i : v)
        if (!found && u[i].open) main = i, found = true;
    if (!found && v.size() == 2 && u[v[1]].phones.empty() && v[1] == u.size() - 1 && u[v[0]].base == U'u') main = v[0];
    for (size_t i : v) {
        if (i == main || u[i].open) out.push_back(toUtf8(Text(1, u[i].base)));
        else out.push_back(u[i].base == U'i' ? "j" : "w");
    }
}

int stressOf(const Text& w, const std::vector<std::pair<size_t, size_t>>& nuclei, const std::vector<Unit>& u) {
    for (size_t k = 0; k < nuclei.size(); ++k)
        for (size_t i = nuclei[k].first; i <= nuclei[k].second; ++i)
            if (u[i].tilde) return int(k);
    const int n = int(nuclei.size());
    if (n == 1) return 0;
    const char32_t last = w.back(), before = w.size() > 1 ? w[w.size() - 2] : U'\0';
    bool plain = isVowelLetter(last);
    if (last == U'n' || last == U's') plain = isVowelLetter(before);   // «robots» es aguda
    return plain ? n - 2 : n - 1;
}

}  // namespace

ReadWord splitSpanish(const Text& word, Accent accent, int stress) {
    ReadWord out;
    out.text = toUtf8(word);
    const Text w = lowered(word);
    const std::vector<Unit> u = unitsOf(w, accent);
    // Núcleos: primera y última unidad de cada uno.
    std::vector<std::pair<size_t, size_t>> nuclei;
    for (size_t i = 0; i < u.size(); ++i) {
        if (!u[i].vowel) continue;
        if (!nuclei.empty()) {
            const size_t p = nuclei.back().second;
            bool touching = true;
            for (size_t k = p + 1; k < i; ++k) touching = touching && u[k].silent;
            // Una cerrada entre dos vocales empieza la sílaba siguiente: «pa-ra-no-ia».
            bool between = false;
            if (touching && !u[i].open && !u[i].tilde && nuclei.back().first != i) {
                size_t k = i + 1;
                while (k < u.size() && u[k].silent) ++k;
                between = k < u.size() && u[k].vowel && u[k].open && u[p].open;
            }
            if (touching && !between && sameNucleus(u[p], u[i])) {
                nuclei.back().second = i;
                continue;
            }
        }
        nuclei.push_back({i, i});
    }
    if (nuclei.empty()) return out;
    const Text shown = word;
    std::vector<size_t> starts(nuclei.size(), 0);           // primera letra de cada sílaba
    out.syl.resize(nuclei.size());
    for (size_t k = 0; k < nuclei.size(); ++k) {
        nucleusPhones(u, nuclei[k].first, nuclei[k].second, out.syl[k].nucleus);
        const size_t a = k ? nuclei[k - 1].second + 1 : 0, b = nuclei[k].first;
        std::vector<size_t> c;
        for (size_t i = a; i < b; ++i)
            if (!u[i].silent) c.push_back(i);
        size_t stay = 0;                                    // cuántas se quedan en la sílaba de antes
        if (k > 0 && c.size() >= 2) stay = c.size() - (cluster(u[c[c.size() - 2]], u[c.back()], accent) ? 2 : 1);
        // «sub-ra-yar»: el prefijo no se junta con la erre.
        if (k == 1 && c.size() == 2 && (has(w, U"subray") || has(w, U"subrog") || has(w, U"sublun"))) stay = 1;
        for (size_t j = 0; j < c.size(); ++j) {
            const std::vector<std::string>& p = u[c[j]].phones;
            if (j < stay) out.syl[k - 1].coda.insert(out.syl[k - 1].coda.end(), p.begin(), p.end());
            else if (k > 0 && p.size() == 2) {              // equis entre vocales: «ek-sa-men»
                out.syl[k - 1].coda.push_back(p[0]);
                out.syl[k].onset.push_back(p[1]);
            } else out.syl[k].onset.insert(out.syl[k].onset.end(), p.begin(), p.end());
        }
        if (k > 0) {
            starts[k] = stay < c.size() ? size_t(u[c[stay]].from) : size_t(u[a].from);
            // Una hache muda va con la vocal que la sigue.
            if (c.empty()) starts[k] = size_t(u[a].from);
            // «es-ce-na», «ex-ce-so»: dos eses seguidas suenan como una.
            std::vector<std::string>& coda = out.syl[k - 1].coda;
            if (!coda.empty() && !out.syl[k].onset.empty() && coda.back() == "s" && out.syl[k].onset[0] == "s") coda.pop_back();
        }
    }
    for (size_t i = nuclei.back().second + 1; i < u.size(); ++i)
        out.syl.back().coda.insert(out.syl.back().coda.end(), u[i].phones.begin(), u[i].phones.end());
    for (size_t k = 0; k < out.syl.size(); ++k) {
        const size_t end = k + 1 < starts.size() ? starts[k + 1] : shown.size();
        out.syl[k].text = toUtf8(shown.substr(starts[k], end - starts[k]));
    }
    const int n = int(out.syl.size());
    int s = stress >= 0 ? std::min(stress, n - 1) : stress < -1 ? std::max(0, n + 1 + stress) : stressOf(w, nuclei, u);
    out.syl[size_t(s)].weight = 1;
    // «Fácilmente»: el adjetivo conserva un acento más suave.
    if (stress == -1 && n >= 4 && w.size() > 7 && w.substr(w.size() - 5) == U"mente") {
        static const std::set<Text> verbs = {U"inclemente", U"vehemente", U"experimente", U"fundamente", U"documente", U"incremente", U"implemente", U"sedimente",
                                             U"argumente", U"alimente", U"atormente", U"clemente", U"complemente", U"reglamente", U"ornamente"};
        if (!verbs.count(w)) {
            const Text base = w.substr(0, w.size() - 5);
            const ReadWord b = splitSpanish(base, accent);
            for (size_t k = 0; k < b.syl.size() && k + 2 < out.syl.size(); ++k)
                if (b.syl[k].weight >= 1) out.syl[k].weight = 0.6f;
            for (ReadSyl& x : out.syl)
                if (x.weight >= 1) x.weight = 0;
            out.syl[size_t(n - 2)].weight = 1;
        }
    }
    return out;
}

// Palabras sin acento propio dentro de la frase (artículos, preposiciones, conjunciones, posesivos y pronombres átonos) y
// palabras que lo llevan pero no son de las importantes.
float wordWeight(const std::string& w) {
    static const std::map<std::string, float> k = [] {
        std::map<std::string, float> m;
        for (const char* s : {"el", "la", "los", "las", "lo", "le", "les", "me", "te", "se", "nos", "os", "mi", "tu", "su", "mis", "tus", "sus", "a", "de", "en",
                              "con", "por", "sin", "y", "e", "o", "u", "ni", "que", "si", "del", "al", "pa", "don", "san", "un", "pal", "tan", "ha", "he", "hay",
                              "pues", "the", "to", "cual", "quien"})
            m[s] = 0.0f;
        // De dos sílabas o más: un punto de apoyo suave donde tendrían el acento.
        for (const char* s : {"para", "pero", "porque", "aun", "desde", "hasta", "hacia", "entre", "sobre", "contra", "como", "cuando", "donde", "aunque", "sino", "ante",
                              "bajo", "tras", "mientras", "nuestro", "nuestra", "nuestros", "nuestras", "vuestro", "vuestra", "quienes", "cuales", "una", "unos", "unas",
                              "durante", "segun", "cuyo", "cuya"})
            m[s] = 0.3f;
        for (const char* s : {"es", "soy", "eres", "era", "fue", "son", "fui", "han", "hemos", "has", "había", "sea", "ser", "va", "voy", "vas", "van", "vamos", "está",
                              "estoy", "estás", "están", "estar", "yo", "tú", "él", "ella", "ellos", "ellas", "mí", "ti", "sí", "ya", "más", "mas", "muy", "este", "esta",
                              "ese", "esa", "eso", "esto", "estos", "estas", "esos", "esas", "aquel", "aquella", "qué", "quién", "cómo", "cuándo", "dónde", "cuál",
                              "así", "aquí", "ahí", "allí", "allá", "acá", "bien", "mal", "hoy", "todo", "toda", "todos", "todas", "nada", "algo", "alguien", "nadie",
                              "otro", "otra", "otros", "otras", "poco", "mucho", "mucha", "sé", "ve", "ves", "vi", "da", "dan", "doy", "aún", "según", "usted", "ustedes",
                              "nosotros", "conmigo", "contigo", "uno", "dos", "tres", "cada", "luego", "después", "antes", "solo", "sólo", "también", "tampoco", "eh", "ah",
                              "oh", "uh", "to'", "na'", "ey", "quiero", "quiere", "puedo", "puede", "tengo", "tiene", "tienes", "hace", "hacer", "you", "my", "it", "is"})
            m[s] = 0.62f;
        m["no"] = 0.60f;   // cede ante cualquiera que tenga al lado: «y no PUE-do», «a-QUÍ no»
        return m;
    }();
    const auto it = k.find(w);
    return it == k.end() ? 1.0f : it->second;
}

}  // namespace surge::song
