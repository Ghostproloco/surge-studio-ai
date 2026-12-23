#include "services/producer/replies.h"

#include <algorithm>
#include <map>
#include <set>
#include <sstream>

#include "services/producer/producer.h"

namespace surge::replies {
namespace {

using Words = std::vector<std::string>;
using Set = std::set<std::string>;

Words wordsOf(const std::string& text) {
    std::string w = producerNormalize(text);
    std::replace_if(w.begin(), w.end(), [](char c) { return c == ',' || c == '.' || c == ';' || c == ':' || c == '-' || c == '\xC2' || c == '\xBF' || c == '\xA1'; }, ' ');
    std::istringstream in(w);
    Words out;
    for (std::string x; in >> x;) out.push_back(x);
    return out;
}
bool starts(const std::string& w, const char* p) { return w.rfind(p, 0) == 0; }

// Lo que se dice por educación o de muletilla: no cambia nada.
const Set kFill = {"porfa", "porfavor", "porfis", "por", "favor", "plis", "pls", "please", "pues", "anda", "va", "venga", "bueno", "entonces", "ahora", "ya", "tu", "tio", "tia", "bro", "mano", "hermano", "amigo", "loco",
                   "gracias", "y", "e", "o", "de", "a", "en", "una", "un", "vez", "me", "te", "se", "lo", "la", "los", "las", "le", "el", "del", "al", "mejor", "oye", "mira", "asi", "tambien", "puedes", "podrias", "quiero", "que", "osea", "mi", "mueve", "muevela", "muevelo", "muevelos", "moverla", "moverlo"};
const Set kYes = {"si", "sip", "sii", "dale", "vale", "ok", "oki", "okay", "okey", "adelante", "claro", "obvio", "perfecto", "hazlo", "hazla", "hazlos", "hazlas", "hagalo", "hagale", "haz", "aplicalo", "aplicalos", "aplicala", "aplica", "sale"};
// Habla de la lista entera.
const Set kAll = {"todo", "todos", "toda", "todas", "resto", "demas", "cosas", "fallos", "problemas", "errores", "cancion", "tema", "rola", "mezcla"};
const Set kAllToo = {"eso", "esto", "esos", "estos", "esas", "estas", "cosa", "fallo", "problema", "lista", "dijiste", "dices", "dicho", "has", "encontraste", "encontrado", "visto", "viste", "entero", "entera", "completo", "completa", "esta", "este",
                     "mal", "falla", "fallan", "haga", "falta", "falte", "ahi", "alli", "arriba", "solo", "solamente", "nomas", "nada", "mas", "unicamente"};
const Set kExcept = {"menos", "excepto", "salvo", "quitando", "sin"};

bool isFix(const std::string& w) {
    for (const char* p : {"arregl", "areg", "corrig", "correg", "solucion", "repar", "resuel", "compon"})
        if (starts(w, p)) return true;
    return false;
}
int number(const std::string& w) {
    static const std::map<std::string, int> n = {{"uno", 1}, {"una", 1}, {"dos", 2}, {"tres", 3}, {"cuatro", 4}, {"cinco", 5}, {"seis", 6}};
    if (const auto it = n.find(w); it != n.end()) return it->second;
    return !w.empty() && w.size() < 3 && std::all_of(w.begin(), w.end(), [](char c) { return c >= '0' && c <= '9'; }) ? std::atoi(w.c_str()) : 0;
}
int ordinal(const std::string& w) {   // 1, 2, 3...; -1 el último; 0 no lo es
    static const std::map<std::string, int> n = {{"primero", 1}, {"primera", 1}, {"primer", 1}, {"segundo", 2}, {"segunda", 2}, {"tercero", 3}, {"tercera", 3}, {"tercer", 3}, {"cuarto", 4}, {"cuarta", 4}, {"quinto", 5}, {"quinta", 5}, {"ultimo", -1}, {"ultima", -1}};
    const auto it = n.find(w);
    return it == n.end() ? 0 : it->second;
}

// Con qué palabras se habla de cada fallo, además de las de su título.
const std::map<std::string, Words> kTopics = {
    {"guide", {"guia", "melodia", "sinte", "flauta", "pitido"}},
    {"noise", {"ruido", "ruidito", "soplido", "zumbido", "siseo", "fondo"}},
    {"clip", {"rota", "roto", "rotos", "golpes", "recortes", "satura", "saturada", "saturado", "distorsion", "distorsionada"}},
    {"over", {"tope", "satura", "saturada", "saturado", "saturacion", "rota", "pico", "picos", "volumen", "recorte"}},
    {"masked", {"voz", "entiende", "entender", "tapada", "tapa", "bajita"}},
    {"voiceover", {"voz", "adelante", "alta"}},
    {"dry", {"voz", "efectos", "seca", "cadena", "compresor", "reverb"}},
    {"lift", {"estribillo", "estribillos", "coro", "coros"}},
    {"loud", {"masterizar", "masterizarla", "masteriza", "masterizala", "masterices", "master", "mastering", "volumen", "spotify", "floja"}},
    {"stale", {"masterizar", "masterizarla", "masteriza", "masterizala", "masterices", "master", "mastering", "volumen"}},
    {"head", {"principio", "silencio", "inicio"}},
    {"tail", {"final", "silencio"}},
    {"gap", {"hueco", "huecos", "silencio", "silencios"}},
    {"abrupt", {"final", "corte", "fundido"}},
    {"boomy", {"graves", "bajos", "retumba"}},
    {"thin", {"graves", "bajos", "cuerpo", "delgada"}},
    {"dark", {"brillo", "agudos", "apagada"}},
    {"harsh", {"brillo", "agudos", "chillona"}},
    {"sibilance", {"eses", "ese", "s", "silbidos", "seseo"}},
    {"mud", {"caja", "barro", "turbia", "voz"}},
    {"pitch", {"afinar", "afinacion", "afinada", "afinarla", "desafinada", "autotune", "voz"}},
    {"tune", {"autotune", "tono", "voz"}},
    {"mono", {"movil", "celular", "telefono", "mono", "altavoz"}},
    {"phone", {"bajo", "808", "movil", "celular", "telefono"}},
};
bool about(const std::string& w, const ear::Finding& f) {
    if (const auto it = kTopics.find(f.code); it != kTopics.end() && std::find(it->second.begin(), it->second.end(), w) != it->second.end()) return true;
    if (w.size() < 4 || kFill.count(w) || kAll.count(w) || kAllToo.count(w) || kYes.count(w)) return false;
    for (const std::string& t : wordsOf(f.title + " " + f.fix))
        if (t.size() >= 4 && t.compare(0, 6, w, 0, 6) == 0) return true;
    // El nombre de su pista va en el título entre comillas, que al normalizar desaparecen.
    return false;
}

// Los de la lista de los que habla este trozo. 'all': habla de todos. Falso: dice algo que no va con la lista.
bool read(const Words& w, const std::vector<ear::Finding>& list, std::set<size_t>& out, bool& all, bool& sure) {
    const int count = int(list.size());
    for (size_t i = 0; i < w.size(); ++i) {
        const std::string& x = w[i];
        const std::string next = i + 1 < w.size() ? w[i + 1] : "";
        const bool many = next == "primeros" || next == "primeras" || next == "ultimos" || next == "ultimas";
        if (const int n = number(x); n > 0 && many) {   // los dos primeros
            for (int k = 0; k < std::min(n, count); ++k) out.insert(size_t(next[0] == 'p' ? k : count - 1 - k));
            sure = true, ++i;
            continue;
        }
        if ((x == "primeros" || x == "primeras") && number(next) > 0) {   // los primeros dos
            for (int k = 0; k < std::min(number(next), count); ++k) out.insert(size_t(k));
            sure = true, ++i;
            continue;
        }
        if (const int n = ordinal(x); n != 0) {
            if (n > count) return false;
            out.insert(size_t(n < 0 ? count - 1 : n - 1)), sure = true;
            continue;
        }
        if (const int n = number(x); n > 0 && x != "una") {
            // «las tres», «los 2», «las 3 cosas»: todos. «el 1», «la 2», «1 y 3»: esos.
            const std::string before = i ? w[i - 1] : "";
            if (before == "los" || before == "las" || kAll.count(next)) all = sure = true;
            else if (n <= count) out.insert(size_t(n - 1)), sure = true;
            else return false;
            continue;
        }
        bool hit = false;
        for (size_t k = 0; k < list.size(); ++k)
            if (about(x, list[k])) out.insert(k), hit = sure = true;
        if (hit) continue;
        if (kAll.count(x)) all = sure = true;
        else if (isFix(x) || kYes.count(x)) sure = true;
        else if (!kFill.count(x) && !kAllToo.count(x)) return false;
    }
    return true;
}

}  // namespace

// «para, que tardas mucho», «déjalo que va muy lento»: lo que va detrás dice por qué. «Para que suene mejor» es otra cosa.
static std::string bare(const std::string& request) {
    const std::string t = producerNormalize(request);
    for (const char* k : {", que ", ", porque ", " que ", " porque "})
        if (const size_t at = t.find(k); at != std::string::npos && at > 0 && !(k[0] == ' ' && t.compare(0, at, "para") == 0)) {
            std::istringstream why(t.substr(at + std::string(k).size()));
            for (std::string x; why >> x;)
                for (const char* slow : {"tard", "lent", "aburr", "pris", "etern", "espera", "nunca", "siglo", "rato", "mucho", "equivoc"})
                    if (starts(x, slow)) return t.substr(0, at);
        }
    return t;
}

constexpr const char* kLeaves[] = {" voz no ", " voces no ", " menos la voz ", " menos mi voz ", " excepto la voz ", " excepto mi voz ", " salvo la voz ", " sin tocar la voz ", " sin mover la voz ", " voz igual ", " voz la dejas ", " voz dejala ", " no toques la voz ", " no me toques la voz ", " no muevas la voz ", " la voz como esta "};

bool fearsLoss(const std::string& request) {
    const Words w = wordsOf(request);
    const auto any = [&](std::initializer_list<const char*> roots) { return std::any_of(w.begin(), w.end(), [&](const std::string& x) { return std::any_of(roots.begin(), roots.end(), [&](const char* r) { return starts(x, r); }); }); };
    const bool asks = request.find('?') != std::string::npos || (!w.empty() && (w[0] == "se" || w[0] == "pierdo" || w[0] == "voy" || w[0] == "pero" || w[0] == "y"));
    return asks && w.size() <= 14 && any({"perd", "pierd", "borr", "desapare", "elimin", "machac"}) && any({"grab", "voz", "voces", "cant", "toma", "hecho", "mio", "todo", "eso", "algo", "lo"});
}

bool leavesVoice(const std::string& request) {
    const std::string s = " " + producerNormalize(request) + " ";
    return std::any_of(std::begin(kLeaves), std::end(kLeaves), [&](const char* x) { return s.find(x) != std::string::npos; });
}

bool stop(const std::string& request) {
    static const Set strong = {"para", "parate", "parar", "paralo", "parala", "parale", "cancela", "cancelalo", "cancelala", "cancelar", "stop", "espera", "esperate", "espere", "detente", "detenlo", "detener", "alto", "aborta", "abortalo", "frena", "quieto",
                               "dejalo", "dejala", "basta", "olvidalo", "no"},
                     weak = {"eso", "esto", "ahi", "todo", "momento", "segundo", "nada", "hagas", "sigas", "haciendo", "estas", "esta", "deja", "tanto", "todavia", "aun", "si"};
    const Words w = wordsOf(bare(request));
    return std::any_of(w.begin(), w.end(), [](const std::string& x) { return strong.count(x) > 0; }) &&
           std::all_of(w.begin(), w.end(), [](const std::string& x) { return strong.count(x) || weak.count(x) || kFill.count(x); });
}

bool hush(const std::string& request) {
    static const Set what = {"musica", "cancion", "reproduccion", "sonido", "audio", "tema"}, quiet = {"callate", "calla", "silencio", "pausa", "pausalo", "pausala", "shh", "shhh"}, verb = {"para", "parar", "quita", "corta", "apaga", "pon", "dale"};
    const Words w = wordsOf(request);
    if (w.empty() || !std::all_of(w.begin(), w.end(), [&](const std::string& x) { return what.count(x) || quiet.count(x) || verb.count(x) || kFill.count(x); })) return false;
    const auto any = [&](const Set& s) { return std::any_of(w.begin(), w.end(), [&](const std::string& x) { return s.count(x) > 0; }); };
    return any(quiet) || (any(what) && (w[0] == "para" || w[0] == "parar" || w[0] == "quita" || w[0] == "apaga"));
}

int choice(const std::string& said, const std::vector<std::string>& labels) {
    static const Set no = {"no", "nada", "ninguna", "ninguno", "deja", "dejalo", "dejala", "dejarla", "dejarlo", "cancela", "cancelalo", "olvidalo", "quieto", "asi", "como", "esta", "estaba", "igual", "tal", "cual"};
    const Words w = wordsOf(said);
    if (w.empty() || labels.empty()) return -1;
    const auto all = [&](const Set& s) { return std::all_of(w.begin(), w.end(), [&](const std::string& x) { return s.count(x) || kFill.count(x); }); };
    const auto any = [&](const Set& s) { return std::any_of(w.begin(), w.end(), [&](const std::string& x) { return s.count(x) > 0; }); };
    if (w.size() <= 4)
        for (const std::string& x : w)
            if (const int n = ordinal(x); n != 0 && n <= int(labels.size())) return n < 0 ? int(labels.size()) - 1 : n - 1;
    if (any(no) && all(no)) return int(labels.size()) - 1;
    if (any(kYes) && all(kYes)) return 0;
    // Con las palabras del botón, enteras o a medias: «súbela» es «Subir también mi voz».
    int best = -1, most = 0;
    for (size_t i = 0; i < labels.size(); ++i) {
        const Words l = wordsOf(labels[i]);
        int hits = 0;
        bool other = false;
        for (const std::string& x : w) {
            if (kFill.count(x) || kYes.count(x) || x.size() < 3) continue;
            const bool hit = x != "bajo" && std::any_of(l.begin(), l.end(), [&](const std::string& y) { return !kFill.count(y) && y.size() > 2 && x.compare(0, 3, y, 0, 3) == 0; });
            hit ? ++hits : other = true;
        }
        if (!other && hits > most) most = hits, best = int(i);
    }
    return best;
}

std::vector<size_t> pick(const std::string& request, const std::vector<ear::Finding>& list, bool answering) {
    Words w = wordsOf(request);
    if (w.empty() || list.empty() || w == Words{"no"}) return {};
    if (!answering && std::none_of(w.begin(), w.end(), isFix)) return {};
    // Lo que no quiere: detrás de «menos», detrás de «pero» con un «no», o lo que acaba en «no».
    Words out;
    const auto cut = [&](Words::iterator at) { out.assign(at + 1, w.end()), w.erase(at, w.end()); };
    if (const auto it = std::find_if(w.begin(), w.end(), [](const std::string& x) { return kExcept.count(x) > 0; }); it != w.end()) cut(it);
    else if (const auto but = std::find(w.begin(), w.end(), "pero"); but != w.end()) {
        if (std::find(but, w.end(), "no") == w.end()) w.erase(but);   // «sí, pero solo lo primero»
        else cut(but);
    } else if (w.back() == "no") out.assign(w.begin(), w.end()), w = {"todo"};
    std::erase(out, "no");
    for (const char* p : {"toques", "hagas", "quites", "arregles", "cambies", "pongas"}) std::erase(out, p);

    std::set<size_t> in, skip;
    bool all = false, sure = false, none = false, named = false;
    if (!read(w, list, in, all, sure) || (!out.empty() && (!read(out, list, skip, none, named) || skip.empty()))) return {};
    if (!sure && out.empty()) return {};
    if (in.empty())
        for (size_t i = 0; i < list.size(); ++i) in.insert(i);
    std::vector<size_t> r;
    for (const size_t i : in)
        if (!skip.count(i)) r.push_back(i);
    return r;
}

}  // namespace surge::replies
