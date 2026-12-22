#include "services/producer/producer.h"

#include "services/vocal/vocal_analysis.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <sstream>

#include "dsp/effects/fx_params.h"
#include "services/compose/compose.h"

namespace surge {

// ===========================================================================
// Normalizacion y utilidades de texto
// ===========================================================================

bool findInstrument(const std::string& words, InstrumentType& type, const InstrumentPreset*& sound) {
    const auto split = [](std::string t) {
        std::vector<std::string> v;
        for (char& c : t)
            if (c == '_' || c == '-' || c == ',' || c == '.' || c == ':' || c == ';') c = ' ';
        std::istringstream in(t);
        for (std::string w; in >> w;)
            if (w != "de" && w != "del" && w != "la" && w != "el" && w != "un" && w != "una" && w != "con" && w != "y" && w != "surge") v.push_back(w);
        return v;
    };
    // "campanas" y "campana", "electricas" y "electrica": la s del plural no cuenta.
    const auto same = [](std::string a, std::string b) {
        if (a.size() > 3 && a.back() == 's') a.pop_back();
        if (b.size() > 3 && b.back() == 's') b.pop_back();
        return a == b || (a.size() >= 4 && b.rfind(a, 0) == 0);
    };
    const std::vector<std::string> asked = split(producerNormalize(words));
    if (asked.empty()) return false;
    double best = 0;
    const auto offer = [&](const std::string& name, InstrumentType t, const InstrumentPreset* s, double extra) {
        const std::vector<std::string> has = split(producerNormalize(name));
        double score = has.size() == asked.size() ? 5 + extra : 0;  // el nombre entero gana a un trozo de otro mas largo
        for (size_t i = 0; i < asked.size(); ++i) {
            const auto it = std::find_if(has.begin(), has.end(), [&](const std::string& h) { return same(asked[i], h); });
            if (it == has.end()) return;
            score += 10 + (size_t(it - has.begin()) == i ? 3 : 0) + (*it == asked[i] ? 1 : 0);
        }
        score -= double(has.size()) * 0.5;  // de dos que responden, el mas corto: "piano" antes que "piano electrico"
        if (score > best) best = score, type = t, sound = s;
    };
    for (int k = 0; k < int(InstrumentType::Count); ++k) {
        const InstrumentInfo& in = instrumentInfo(InstrumentType(k));
        const std::vector<InstrumentPreset>& all = instrumentPresets(in.type);
        const InstrumentPreset* first = all.empty() ? nullptr : &all.front();
        offer(in.name, in.type, first, 1);  // el instrumento por su nombre: su primer sonido
        offer(in.key, in.type, first, 1);
        for (const InstrumentPreset& q : all) offer(q.name, in.type, &q, 0.5), offer(q.key, in.type, &q, 0);
    }
    return best > 0;
}

std::string producerNormalize(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    auto put = [&](char c) {
        if (c == ' ' && (out.empty() || out.back() == ' ')) return;
        out.push_back(c);
    };
    for (size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = (unsigned char)text[i];
        if (c < 0x80) {
            if (std::isalnum(c))
                put(char(std::tolower(c)));
            else if (c == '-' || c == ',' || c == '.' || c == ':' || c == '#' || c == ';')
                put(char(c));
            else
                put(' ');
            continue;
        }
        if (c == 0xC3 && i + 1 < text.size()) {
            const unsigned char d = (unsigned char)text[i + 1];
            ++i;
            switch (d) {
                case 0xA1: case 0x81: case 0xA0: case 0x80: put('a'); break;
                case 0xA9: case 0x89: case 0xA8: case 0x88: put('e'); break;
                case 0xAD: case 0x8D: case 0xAC: case 0x8C: put('i'); break;
                case 0xB3: case 0x93: case 0xB2: case 0x92: put('o'); break;
                case 0xBA: case 0x9A: case 0xBC: case 0x9C: case 0xB9: case 0x99: put('u'); break;
                case 0xB1: case 0x91: put('n'); break;
                default: put(' ');
            }
            continue;
        }
        // Otro caracter UTF-8 (signos de apertura, comillas tipograficas, emojis...): separador.
        if (c >= 0xC0) {
            size_t n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
            i += n;
        }
        put(' ');
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

namespace {

using Words = std::vector<std::string>;

Words splitWords(const std::string& s) {
    Words w;
    std::string cur;
    for (char c : s) {
        if (c == ' ') {
            if (!cur.empty()) w.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) w.push_back(cur);
    // Quita la puntuacion pegada al final de las palabras ("voz," -> "voz"), salvo en numeros.
    for (auto& x : w) {
        while (!x.empty() && (x.back() == ',' || x.back() == '.' || x.back() == ':' || x.back() == ';')) x.pop_back();
    }
    w.erase(std::remove_if(w.begin(), w.end(), [](const std::string& x) { return x.empty(); }), w.end());
    return w;
}

struct Clause {
    std::string text;  // normalizado, con espacios al principio y al final para buscar frases
    Words w;
    bool word(const char* x) const { return std::find(w.begin(), w.end(), x) != w.end(); }
    bool prefix(const char* p) const {
        const size_t n = std::strlen(p);
        for (const auto& x : w)
            if (x.compare(0, n, p) == 0) return true;
        return false;
    }
    bool phrase(const char* p) const { return text.find(std::string(" ") + p + " ") != std::string::npos; }
    bool any(std::initializer_list<const char*> l) const {
        for (const char* x : l)
            if (std::strchr(x, ' ') ? phrase(x) : word(x)) return true;
        return false;
    }
    bool anyPrefix(std::initializer_list<const char*> l) const {
        for (const char* x : l)
            if (prefix(x)) return true;
        return false;
    }
};

// Separa la peticion en ordenes: ';', ',' y '.' (fuera de numeros) y las conjunciones "y", "luego",
// "despues", "tambien", "ademas", "entonces".
std::vector<Clause> splitClauses(const std::string& norm) {
    std::vector<std::string> parts;
    std::string cur;
    for (size_t i = 0; i < norm.size(); ++i) {
        const char c = norm[i];
        const bool between = i > 0 && i + 1 < norm.size() && std::isdigit((unsigned char)norm[i - 1]) &&
                             std::isdigit((unsigned char)norm[i + 1]);
        if (c == ';' || ((c == ',' || c == '.') && !between)) {
            parts.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    parts.push_back(cur);
    static const std::set<std::string> joins = {"y", "luego", "despues", "tambien", "ademas", "entonces", "e"};
    std::vector<Clause> out;
    for (const auto& p : parts) {
        Words w = splitWords(p);
        Words acc;
        auto flush = [&] {
            if (acc.empty()) return;
            Clause c;
            c.w = acc;
            c.text = " ";
            for (auto& x : acc) c.text += x + " ";
            out.push_back(c);
            acc.clear();
        };
        for (auto& x : w) {
            if (joins.count(x)) {
                flush();
            } else {
                acc.push_back(x);
            }
        }
        flush();
    }
    return out;
}

bool parseNumberToken(const std::string& t, double& v) {
    if (t.empty()) return false;
    std::string s = t;
    std::replace(s.begin(), s.end(), ',', '.');
    // "3db", "-6db", "30%"
    while (!s.empty() && std::isalpha((unsigned char)s.back())) s.pop_back();
    if (!s.empty() && s.back() == '%') s.pop_back();
    if (s.empty()) return false;
    size_t i = 0;
    if (s[0] == '-' || s[0] == '+') i = 1;
    bool digit = false;
    for (size_t k = i; k < s.size(); ++k) {
        if (std::isdigit((unsigned char)s[k]))
            digit = true;
        else if (s[k] != '.')
            return false;
    }
    if (!digit) return false;
    v = std::strtod(s.c_str(), nullptr);
    return true;
}

int wordNumber(const std::string& w) {
    static const char* n[] = {"cero", "un", "dos", "tres", "cuatro", "cinco", "seis", "siete", "ocho", "nueve", "diez",
                              "once", "doce"};
    for (int i = 0; i < 13; ++i)
        if (w == n[i]) return i;
    if (w == "uno" || w == "una") return 1;
    if (w == "medio") return -2;  // marca: 0,5
    return -1;
}

// Primer numero de la orden. 'before' recibe la palabra anterior (para "a -6" = absoluto).
bool findNumber(const Clause& c, double& v, std::string* before = nullptr, size_t from = 0) {
    for (size_t i = from; i < c.w.size(); ++i) {
        double x;
        bool ok = parseNumberToken(c.w[i], x);
        if (!ok) {
            const int k = wordNumber(c.w[i]);
            if (k == -2) {
                x = 0.5;
                ok = true;
            } else if (k >= 0 && c.w[i] != "un" && c.w[i] != "una") {
                x = k;
                ok = true;
            }
        }
        if (!ok) continue;
        bool neg = i > 0 && c.w[i - 1] == "menos";
        if (neg) x = -std::fabs(x);
        v = x;
        if (before) *before = i > (neg ? 1u : 0u) ? c.w[i - (neg ? 2 : 1)] : "";
        return true;
    }
    return false;
}

std::string fmtNum(double v) {
    char b[32];
    if (std::fabs(v - std::round(v)) < 1e-6)
        std::snprintf(b, sizeof b, "%.0f", v);
    else
        std::snprintf(b, sizeof b, "%.1f", v);
    return b;
}
std::string fmtDb(double v) {
    std::string s = (v > 0 ? "+" : "") + fmtNum(v);
    for (auto& ch : s)
        if (ch == '.') ch = ',';
    return s + " dB";
}

// ===========================================================================
// Pistas mencionadas
// ===========================================================================

struct RoleWord {
    const char* phrase;
    TrackRole role;
};
// De mas largo a mas corto: "segunda voz" antes que "voz".
const RoleWord kRoleWords[] = {
    {"voz principal", TrackRole::LeadVocal}, {"segunda voz", TrackRole::SecondVocal},
    {"pista de fondo", TrackRole::Instrumental}, {"ad libs", TrackRole::Adlibs},
    {"dobles", TrackRole::Doubles},           {"doble", TrackRole::Doubles},
    {"doblaje", TrackRole::Doubles},          {"coros", TrackRole::Harmonies},
    {"coro", TrackRole::Harmonies},           {"armonias", TrackRole::Harmonies},
    {"armonia", TrackRole::Harmonies},        {"harmonias", TrackRole::Harmonies},
    {"adlibs", TrackRole::Adlibs},            {"adlib", TrackRole::Adlibs},
    {"beat", TrackRole::Instrumental},        {"instrumental", TrackRole::Instrumental},
    {"base", TrackRole::Instrumental},        {"musica", TrackRole::Instrumental},
    {"bateria", TrackRole::Drums},            {"drums", TrackRole::Drums},
    {"bajo", TrackRole::Bass},                {"808", TrackRole::Bass},
    {"ambiente", TrackRole::Ambience},        {"ambientes", TrackRole::Ambience},
    {"voz", TrackRole::LeadVocal},            {"vocal", TrackRole::LeadVocal},
    {"cantante", TrackRole::LeadVocal},       {"lead", TrackRole::LeadVocal},
};

struct Target {
    std::string id;    // vacio + 'last' = la pista recien creada en este mismo plan
    std::string name;
    bool last = false;
};

const char* roleWordFor(TrackRole r) {
    switch (r) {
        case TrackRole::LeadVocal: return "Voz";
        case TrackRole::SecondVocal: return "Segunda voz";
        case TrackRole::Doubles: return "Dobles";
        case TrackRole::Harmonies: return "Coros";
        case TrackRole::Adlibs: return "Adlibs";
        case TrackRole::Instrumental: return "Beat";
        case TrackRole::Drums: return "Bateria";
        case TrackRole::Bass: return "Bajo";
        case TrackRole::Ambience: return "Ambiente";
        default: return "Pista";
    }
}

class Planner {
public:
    Planner(const std::string& original, const ProducerContext& ctx) : orig_(original), ctx_(ctx) {
        sel_ = ctx.selectedTrack;
        for (const auto& t : ctx.tracks) tracks_.push_back(t);
    }

    ProducerPlan run() {
        const std::string norm = producerNormalize(orig_);
        auto clauses = splitClauses(norm);
        if (clauses.empty()) {
            plan_.reply = "Escribe que quieres hacer. Por ejemplo: \"sube la voz 2 dB y masteriza para Spotify\".";
            return plan_;
        }
        clauses_ = &clauses;
        for (idx_ = 0; idx_ < clauses.size(); ++idx_) clause(clauses[idx_]);
        // "produce la cancion y masteriza para Apple": un solo mastering, con ese objetivo.
        auto prod = std::find_if(plan_.steps.begin(), plan_.steps.end(), [](const ProducerStep& x) { return x.command == "producer.auto"; });
        if (prod != plan_.steps.end()) {
            for (auto it = plan_.steps.begin(); it != plan_.steps.end();) {
                if (it->command == "master.auto") {
                    prod->arg = it->arg;
                    prod->text = prod->text.substr(0, prod->text.find(" y mastering")).substr(0, prod->text.find(" (sin mastering)")) +
                                 " y mastering " + presetName(it->arg);
                    it = plan_.steps.erase(it);
                    prod = std::find_if(plan_.steps.begin(), plan_.steps.end(),
                                        [](const ProducerStep& x) { return x.command == "producer.auto"; });
                } else {
                    ++it;
                }
            }
        }
        if (plan_.steps.empty() && plan_.problems.empty() && plan_.reply.empty())
            plan_.reply = "No he entendido la peticion. " + producerHelp();
        return plan_;
    }

private:
    enum class Intent { None, Volume, Pan, Fx, Mute, Solo, Compose, Other };

    const std::string& orig_;
    const ProducerContext& ctx_;
    ProducerPlan plan_;
    std::vector<ProducerTrack> tracks_;
    std::string sel_;      // seleccion simulada ("@ultima" = pista creada en el plan)
    std::string lastNewName_;
    Intent lastIntent_ = Intent::None;
    double lastSign_ = 1.0;
    std::vector<Target> lastTargets_;
    size_t nameCursor_ = 0;  // busqueda de nombres en el texto original
    const std::vector<Clause>* clauses_ = nullptr;
    size_t idx_ = 0;

    void step(const std::string& cmd, const std::string& arg, const std::string& text) {
        plan_.steps.push_back({cmd, arg, text});
    }
    void problem(const std::string& p) { plan_.problems.push_back(p); }

    bool needProject() {
        if (ctx_.hasProject) return true;
        static const char* msg = "No hay ningun proyecto abierto: crea o abre uno primero.";
        if (std::find(plan_.problems.begin(), plan_.problems.end(), msg) == plan_.problems.end()) problem(msg);
        return false;
    }

    const ProducerTrack* trackById(const std::string& id) const {
        for (const auto& t : tracks_)
            if (t.id == id) return &t;
        return nullptr;
    }

    // Pistas que nombra la orden: por nombre (el mas largo), por papel o "todas las voces".
    std::vector<Target> targets(const Clause& c, bool* mentioned) {
        std::vector<Target> out;
        *mentioned = false;
        // Por nombre propio de la pista.
        const ProducerTrack* best = nullptr;
        size_t bestLen = 0;
        for (const auto& t : tracks_) {
            const std::string n = producerNormalize(t.name);
            if (n.empty()) continue;
            if (c.text.find(" " + n + " ") != std::string::npos && n.size() > bestLen) {
                best = &t;
                bestLen = n.size();
            }
        }
        if (!lastNewName_.empty()) {
            const std::string n = producerNormalize(lastNewName_);
            if (!n.empty() && c.text.find(" " + n + " ") != std::string::npos && n.size() > bestLen) {
                *mentioned = true;
                return {Target{"", lastNewName_, true}};
            }
        }
        if (best) {
            *mentioned = true;
            return {Target{best->id, best->name, false}};
        }
        // "todas las voces", "las voces"
        if (c.any({"las voces", "todas las voces", "todas las vocales"})) {
            *mentioned = true;
            for (const auto& t : tracks_)
                if (isVocalRole(t.role)) out.push_back({t.id, t.name, false});
            if (out.empty()) problem("No hay pistas de voz (con papel de voz) en el proyecto.");
            return out;
        }
        if (c.any({"todas las pistas", "todas"})) {
            *mentioned = true;
            for (const auto& t : tracks_) out.push_back({t.id, t.name, false});
            return out;
        }
        // Por papel.
        for (const auto& rw : kRoleWords) {
            const bool hit = std::strchr(rw.phrase, ' ') ? c.phrase(rw.phrase) : c.word(rw.phrase);
            if (!hit) continue;
            // "pista de voz" en "crea una pista de voz" no llega aqui (se trata antes).
            *mentioned = true;
            const ProducerTrack* found = nullptr;
            for (const auto& t : tracks_)
                if (t.role == rw.role) {
                    found = &t;
                    break;
                }
            if (!found && rw.role == TrackRole::LeadVocal)
                for (const auto& t : tracks_)
                    if (isVocalRole(t.role)) {
                        found = &t;
                        break;
                    }
            if (found) return {Target{found->id, found->name, false}};
            problem(std::string("No encuentro ninguna pista de ") + trackRoleName(rw.role) +
                    ": asigna el papel en el Inspector o di el nombre de la pista.");
            return {};
        }
        if (c.any({"master", "general", "salida"})) {
            *mentioned = true;
            return {Target{"@master", "Master", false}};
        }
        return {};
    }

    // Pistas a las que se aplica la orden: las nombradas, las de la orden anterior (si se hereda) o la seleccionada.
    std::vector<Target> resolve(const Clause& c, bool inherit) {
        bool mentioned = false;
        auto t = targets(c, &mentioned);
        if (mentioned) return t;
        if (inherit && !lastTargets_.empty()) return lastTargets_;
        if (sel_ == "@ultima") return {Target{"", lastNewName_, true}};
        if (const ProducerTrack* s = trackById(sel_)) return {Target{s->id, s->name, false}};
        problem("No se a que pista aplicarlo: selecciona una pista o di su nombre (\"" + orderText(c) + "\").");
        return {};
    }

    static std::string orderText(const Clause& c) {
        std::string s = c.text;
        if (!s.empty() && s.front() == ' ') s.erase(0, 1);
        if (!s.empty() && s.back() == ' ') s.pop_back();
        return s;
    }

    void select(const Target& t) {
        if (t.last) {
            if (sel_ != "@ultima") step("track.select", "@ultima", "Seleccionar la pista nueva '" + t.name + "'");
            sel_ = "@ultima";
            return;
        }
        if (sel_ == t.id) return;
        step("track.select", t.id, "Seleccionar la pista '" + t.name + "'");
        sel_ = t.id;
    }

    // Nombre escrito por la persona (con sus mayusculas), tras "llamada", "que se llame", "con el nombre"...
    std::string nameAfter(std::initializer_list<const char*> keys) {
        std::string low;
        for (char ch : orig_) low.push_back(char(std::tolower((unsigned char)ch)));
        size_t best = std::string::npos, klen = 0;
        for (const char* k : keys) {
            size_t p = low.find(k, nameCursor_);
            if (p != std::string::npos && p < best) {
                best = p;
                klen = std::strlen(k);
            }
        }
        if (best == std::string::npos) return {};
        size_t a = best + klen;
        while (a < orig_.size() && (orig_[a] == ' ' || orig_[a] == '"' || orig_[a] == '\'')) ++a;
        size_t b = a;
        // Hasta la siguiente orden: ',', ';', '.', comillas o " y ".
        while (b < orig_.size()) {
            const char ch = orig_[b];
            if (ch == ',' || ch == ';' || ch == '.' || ch == '"' || ch == '\'') break;
            if (low.compare(b, 3, " y ") == 0) break;
            ++b;
        }
        nameCursor_ = b;
        std::string n = orig_.substr(a, b - a);
        while (!n.empty() && n.back() == ' ') n.pop_back();
        if (n.size() > 60) n.resize(60);
        return n;
    }

    static const char* presetFrom(const Clause& c) {
        if (c.any({"apple", "itunes", "apple music"})) return "apple";
        if (c.any({"podcast", "hablado", "locucion", "voz hablada"})) return "podcast";
        if (c.any({"fuerte", "alto", "loud", "club", "maximo", "duro"})) return "loud";
        return "streaming";
    }
    static const char* presetName(const std::string& k) {
        if (k == "apple") return "Apple Music (-16 LUFS)";
        if (k == "podcast") return "Podcast (-16 LUFS)";
        if (k == "loud") return "Fuerte (-9 LUFS)";
        return "Streaming: Spotify, YouTube, Tidal (-14 LUFS)";
    }

    // ---- Una orden ----
    void clause(const Clause& c) {
        if (tryHelp(c) || tryHistory(c) || tryTemplate(c) || tryEdit(c) || tryAutoProduce(c) || tryCompose(c) || tryMidi(c) || tryViews(c) || tryMaster(c) ||
            tryExport(c) || tryBus(c) || tryCreateTrack(c) || tryRename(c) || tryDuplicateDelete(c) || tryVocalParts(c) || tryVocal(c) || tryFx(c) ||
            tryTempo(c) || tryKey(c) || tryVolume(c, false) || tryPan(c, false) || tryMuteSolo(c) || tryTransport(c) ||
            trySave(c) || tryAnalyze(c) || tryImport(c) || tryInherited(c))
            return;
        if (c.any({"hola", "buenas", "hey", "gracias"})) {
            if (plan_.reply.empty()) plan_.reply = "Hola. Dime que hago con la cancion. " + producerHelp();
            return;
        }
        problem("No entiendo \"" + orderText(c) + "\".");
    }

    bool tryHelp(const Clause& c) {
        if (!(c.any({"ayuda", "help"}) || c.phrase("que puedes hacer") || c.phrase("que sabes hacer") ||
              c.phrase("que haces")))
            return false;
        plan_.reply = producerHelp();
        return true;
    }

    bool tryHistory(const Clause& c) {
        if (c.anyPrefix({"deshaz", "deshacer", "deshac"}) || c.any({"anula", "anular", "undo"})) {
            step("history.undo", "", "Deshacer el ultimo cambio");
            return true;
        }
        if (c.anyPrefix({"rehaz", "rehacer", "rehac"}) || c.word("redo")) {
            step("history.redo", "", "Rehacer");
            return true;
        }
        return false;
    }

    // Edicion inteligente (1.8): silencios, respiraciones, transitorios y alinear dobles.
    // "empieza un proyecto de podcast", "usa la plantilla de voz sobre beat": proyecto desde plantilla (1.4).
    bool tryTemplate(const Clause& c) {
        // Sin "plantilla" hace falta "proyecto" con un verbo de empezar o "nuevo", y nada de pistas (crear una
        // pista de voz en el proyecto no es una plantilla).
        const bool tpl = c.anyPrefix({"plantilla"}) ||
                         (c.anyPrefix({"proyecto", "sesion"}) && !c.anyPrefix({"pista"}) &&
                          c.anyPrefix({"empiez", "empez", "comienz", "arranc", "nuevo", "nueva"}));
        if (!tpl) return false;
        struct K {
            std::initializer_list<const char*> words;
            const char* key;
            const char* text;
        };
        const K kinds[] = {
            {{"podcast", "locucion", "entrevista"}, "podcast", "Proyecto desde la plantilla Podcast o locucion"},
            {{"stems", "stem", "pistas separadas"}, "stems", "Proyecto desde la plantilla Mezclar stems"},
            {{"desde cero", "componer", "producir un beat", "hacer un beat", "instrumental"}, "beat",
             "Proyecto desde la plantilla Beat desde cero"},
            {{"voz", "voces", "cantar", "grabar", "beat", "rap", "cancion"}, "voz", "Proyecto desde la plantilla Voz sobre un beat"},
        };
        for (const K& k : kinds)
            for (const char* w : k.words)
                if (std::strchr(w, ' ') ? c.phrase(w) : c.anyPrefix({w})) {
                    step("project.template", k.key, k.text);
                    return true;
                }
        if (!c.anyPrefix({"plantilla"})) return false;
        problem("Plantillas: voz sobre un beat, beat desde cero, mezclar stems o podcast. Dime cual.");
        return true;
    }

    bool tryEdit(const Clause& c) {
        const bool silence = c.anyPrefix({"silencios"}) &&  // "quita el silencio" = quitar el mute
                             c.anyPrefix({"quit", "borr", "elimin", "limpi", "cort", "recort", "fuera", "sobra"});
        const bool breath = c.anyPrefix({"respira"});
        const bool slice = (c.anyPrefix({"transitori", "golpe", "ataque"}) &&
                            c.anyPrefix({"divid", "cort", "trocea", "separ", "parte", "cuantiz"})) ||
                           c.anyPrefix({"trocea"});
        const bool align = c.anyPrefix({"alinea", "alinie", "cuadra", "empareja"}) && !c.anyPrefix({"letra"});
        // "... por golpes y cuantizalo": la segunda orden solo pide cuantizar lo que se acaba de dividir.
        if (!silence && !breath && !slice && !align && c.anyPrefix({"cuantiz"}) && c.w.size() <= 4 && !plan_.steps.empty() &&
            plan_.steps.back().command == "edit.split_transients") {
            plan_.steps.back().arg = "cuantizar";
            plan_.steps.back().text += " y ponerlos a tiempo";
            return true;
        }
        if (!silence && !breath && !slice && !align) return false;
        if (!needProject()) return true;
        if (align) {
            // Guia: la voz principal (o la pista nombrada tras "con"/"a"). Lo que se alinea: los dobles nombrados,
            // o todas las pistas de dobles/coros si no se nombra ninguna.
            const ProducerTrack* guide = nullptr;
            const auto pos = std::max(c.text.find(" con "), c.text.find(" a la "));
            if (pos != std::string::npos) {
                size_t bestLen = 0;
                for (const auto& t : tracks_) {
                    const std::string n = producerNormalize(t.name);
                    if (!n.empty() && c.text.find(" " + n + " ", pos) != std::string::npos && n.size() > bestLen) {
                        guide = &t;
                        bestLen = n.size();
                    }
                }
            }
            if (!guide)
                for (const auto& t : tracks_)
                    if (t.role == TrackRole::LeadVocal && !t.instrument) {
                        guide = &t;
                        break;
                    }
            if (!guide) {
                problem("No se con que voz alinear: di el nombre de la pista guia (\"alinea los coros con Voz\").");
                return true;
            }
            std::vector<Target> ts;
            for (const auto& t : tracks_) {
                if (t.id == guide->id || t.instrument) continue;
                const std::string n = producerNormalize(t.name);
                const auto at = n.empty() ? std::string::npos : c.text.find(" " + n + " ");
                if (at != std::string::npos && (pos == std::string::npos || at < pos)) ts.push_back({t.id, t.name, false});
            }
            if (ts.empty())
                for (const auto& t : tracks_)
                    if (t.id != guide->id && !t.instrument &&
                        (t.role == TrackRole::Doubles || t.role == TrackRole::Harmonies || t.role == TrackRole::Adlibs))
                        ts.push_back({t.id, t.name, false});
            if (ts.empty()) {
                problem("No hay dobles que alinear: crea o graba un doble, o di que pista alinear.");
                return true;
            }
            for (const auto& t : ts) {
                select(t);
                step("edit.align", guide->name, "Alinear '" + t.name + "' con '" + guide->name + "' (tiempo, sin cambiar el tono)");
            }
            lastIntent_ = Intent::Fx;
            return true;
        }
        for (const auto& t : resolve(c, false)) {
            if (t.id == "@master") continue;
            select(t);
            if (silence) step("edit.strip_silence", "", "Quitar los silencios de '" + t.name + "'");
            if (breath) {
                const bool remove = c.anyPrefix({"quit", "borr", "elimin", "fuera"});
                double v = 0;
                const double db = findNumber(c, v) ? -std::fabs(v) : -10.0;
                if (remove)
                    step("edit.breaths", "quitar", "Quitar las respiraciones de '" + t.name + "'");
                else
                    step("edit.breaths", fmtNum(db), "Bajar " + fmtNum(-db) + " dB las respiraciones de '" + t.name + "'");
            }
            if (slice) {
                const bool q = c.anyPrefix({"cuantiz", "rejilla", "tiempo", "cuadr"});
                step("edit.split_transients", q ? "cuantizar" : "",
                     std::string("Dividir '") + t.name + "' en cada golpe" + (q ? " y ponerlos a tiempo" : ""));
            }
        }
        lastIntent_ = Intent::Fx;
        return true;
    }

    bool tryAutoProduce(const Clause& c) {
        const bool produce = c.anyPrefix({"produc", "produz"});
        const bool mix = c.anyPrefix({"mezcl"}) &&
                         (c.anyPrefix({"automatic", "todo", "cancion", "tema"}) || c.any({"mezclalo", "mezclala", "mezclame"}) ||
                          c.phrase("haz la mezcla") || c.phrase("hazme la mezcla"));
        if (!produce && !mix) return false;
        if (!needProject()) return true;
        bool any = false;
        for (const auto& t : tracks_) any = any || t.hasClips;
        if (!any) {
            problem("El proyecto no tiene audio todavia: importa o graba primero y luego te lo mezclo.");
            return true;
        }
        const bool noMaster = c.phrase("sin master") || c.phrase("sin mastering") || c.phrase("solo mezcla") ||
                              c.phrase("solo la mezcla");
        const std::string preset = noMaster ? "none" : presetFrom(c);
        step("producer.auto", preset,
             std::string("Mezcla automatica: cadena de voz en las voces sin efectos, bus de reverb, nivel de cada pista "
                         "segun su papel") +
                 (noMaster ? " (sin mastering)" : std::string(" y mastering ") + presetName(preset)));
        lastIntent_ = Intent::Other;
        return true;
    }

    // ---- Composicion (1.7) ----
    static const char* drumStyleIn(const Clause& c) {
        if (c.anyPrefix({"reggaet", "reguet", "regget", "dembow", "perreo"})) return "reggaeton";
        if (c.word("trap") || c.word("drill")) return "trap";
        if (c.word("boombap") || c.phrase("boom bap") || c.phrase("hip hop") || c.word("hiphop")) return "boombap";
        if (c.word("house") || c.word("techno") || c.word("electronica")) return "house";
        if (c.word("rock")) return "rock";
        if (c.word("pop")) return "pop";
        return "";
    }
    bool tryCompose(const Clause& c) {
        const bool verb = c.anyPrefix({"crea", "haz", "hazme", "genera", "compon", "invent", "escrib", "program"}) ||
                          (c.anyPrefix({"pon", "mete", "anad", "agreg"}) && c.any({"un", "una", "unos", "unas", "otra", "otro"}));
        const bool drums = c.anyPrefix({"bateria", "drum"}) || c.phrase("patron de ritmo") ||
                           (c.word("beat") && !c.phrase("beat completo"));
        const bool chords = c.anyPrefix({"acorde", "progresion"});
        const bool melody = c.anyPrefix({"melodi"});
        const bool bass = c.phrase("linea de bajo") || c.word("bajo") || c.word("bass");
        const bool all = c.phrase("beat completo") || c.phrase("base completa") || c.phrase("cancion completa") ||
                         c.phrase("instrumental completo") || (c.anyPrefix({"compon"}) && c.anyPrefix({"cancion", "tema", "todo", "algo"}));
        if (!(drums || chords || melody || bass || all)) return false;
        const bool inherited = !verb && lastIntent_ == Intent::Compose;
        if (!verb && !inherited) return false;
        if (c.anyPrefix({"pista", "canal", "track"}) && !all) return false;  // "crea una pista de bateria": pista vacia
        if (!needProject()) return true;
        const std::string style = drumStyleIn(c);
        if (all) {
            step("compose.all", style, std::string("Componer acordes, bajo, bateria") + (style.empty() ? "" : " (" + style + ")") +
                                           " y melodia en el cursor");
            lastIntent_ = Intent::Compose;
            return true;
        }
        if (chords) {
            int key = 0;
            pitch::Scale sc = pitch::Scale::Major;
            if (!ctx_.key.empty()) pitch::parseKey(ctx_.key, key, sc);
            const bool minor = compose::isMinorScale(sc);
            // Lo que va justo despues de "acordes"/"progresion" y se lee como acordes es la progresion
            // ("acordes i v vi iv", "progresion lam fa do sol"); si no, un preajuste por su nombre.
            std::string arg;
            bool after = false;
            for (size_t wi = 0; wi < c.w.size(); ++wi) {
                const std::string& w = c.w[wi];
                if (!after) {
                    after = w.compare(0, 6, "acorde") == 0 || w.compare(0, 10, "progresion") == 0;
                    continue;
                }
                if (arg.empty() && (w == "de" || w == "en" || w == "con" || w == "tipo")) continue;
                // "en la menor" es una tonalidad, no el acorde La.
                if (wi + 1 < c.w.size() && (c.w[wi + 1] == "menor" || c.w[wi + 1] == "mayor")) break;
                const std::string fixed = compose::fixLowercaseProgression(w, minor);
                std::vector<compose::Chord> one;
                std::string err;
                if (!compose::parseProgression(fixed, key, sc, one, err)) break;
                arg += (arg.empty() ? "" : " ") + fixed;
            }
            if (arg.empty())
                for (const auto& pr : compose::progressionPresets())
                    if (c.word(pr.key) || (std::string(pr.key) == "urbano" && style == "reggaeton") ||
                        (std::string(pr.key) == "emotivo" && c.anyPrefix({"trist", "emoti", "melanc"})))
                        arg = minor ? pr.minor : pr.major;
            std::string rhythm;
            if (c.anyPrefix({"arpeg"})) rhythm = "arpegio";
            else if (c.word("tresillo") || style == "reggaeton") rhythm = "tresillo";
            else if (c.word("corcheas")) rhythm = "corcheas";
            else if (c.word("negras")) rhythm = "negras";
            const std::string full = arg + (rhythm.empty() ? "" : " @" + rhythm);
            step("compose.chords", full, "Crear acordes" + (arg.empty() ? std::string(" (los de la ventana Composicion)") : ": " + arg) +
                                             (rhythm.empty() ? "" : " en " + rhythm));
        }
        if (bass) {
            std::string b;
            if (c.word("octavas")) b = "octavas";
            else if (c.word("corcheas")) b = "corcheas";
            else if (c.word("tresillo") || style == "reggaeton") b = "tresillo";
            step("compose.bass", b, "Crear el bajo de la progresion" + (b.empty() ? std::string() : " (" + b + ")"));
        }
        if (drums) {
            step("compose.drums", style, std::string("Crear una bateria") + (style.empty() ? " (estilo de la ventana Composicion)" : " de " + style));
        }
        if (melody) {
            std::string d;
            if (c.anyPrefix({"lent", "tranquil", "suave", "senc", "simple"}) || c.phrase("pocas notas")) d = "pocas";
            else if (c.anyPrefix({"rapid", "movid"}) || c.phrase("muchas notas")) d = "muchas";
            else if (c.word("otra") || c.word("otro") || c.word("diferente")) d = "otra";
            step("compose.melody", d, "Crear una melodia sobre la progresion" + (d.empty() ? std::string() : " (" + d + ")"));
        }
        lastIntent_ = Intent::Compose;
        return true;
    }

    bool tryMidi(const Clause& c) {
        if (!c.word("midi")) return false;
        if (!needProject()) return true;
        if (c.anyPrefix({"export", "guard", "saca"}))
            step("midi.export", "", "Exportar las notas como archivo MIDI");
        else
            step("midi.import", "", "Importar un archivo MIDI (te pedira el archivo)");
        return true;
    }

    bool tryViews(const Clause& c) {
        const bool open = c.anyPrefix({"abre", "abri", "muestr", "ensen", "ver", "ventana"}) || c.any({"ir al", "ve al", "vamos al"});
        struct V {
            std::initializer_list<const char*> words;
            const char* cmd;
            const char* text;
            bool needOpen;
            bool desktopOnly;
        };
        const V views[] = {
            {{"voice lab", "laboratorio de voz", "voicelab"}, "view.voice_lab", "Abrir Voice Lab (conversion de voz)", false, false},
            {{"apuntador", "teleprompter", "prompter"}, "view.prompter", "Abrir el apuntador", false, false},
            {{"letra", "letras", "lyrics"}, "view.lyrics", "Abrir las letras", true, false},
            {{"piano roll", "piano", "pianoroll"}, "view.pianoroll", "Abrir el piano roll", true, false},
            {{"composicion", "componer", "compositor"}, "view.compose", "Abrir Composicion", true, false},
            {{"edicion inteligente", "editor inteligente"}, "view.smartedit", "Abrir Edicion inteligente", true, false},
            {{"surge tune", "afinacion", "afinador", "tune"}, "view.tune", "Abrir SURGE TUNE", true, false},
            {{"stems", "acapella", "separar pistas", "separacion"}, "view.stems", "Abrir Separar pistas", false, true},
            {{"restaurar", "restauracion"}, "view.restore", "Abrir Restaurar audio", false, false},
            {{"mastering", "master"}, "view.master", "Abrir la ventana Mastering", true, false},
            {{"efectos", "editor de efectos"}, "view.fx_editor", "Abrir el editor de efectos", true, false},
            {{"exportar", "exportacion"}, "render.export", "Abrir la exportacion", true, false},
        };
        for (const V& v : views) {
            bool hit = false;
            for (const char* w : v.words) hit = hit || (std::strchr(w, ' ') ? c.phrase(w) : c.word(w));
            if (!hit || (v.needOpen && !open)) continue;
            if (!open && !(c.anyPrefix({"separ", "aisla", "quita", "limpi", "restaur"}) || std::string(v.cmd) == "view.voice_lab" ||
                           std::string(v.cmd) == "view.prompter"))
                continue;
            if (v.desktopOnly && ctx_.web) {
                problem("Separar pistas solo esta en la app de PC.");
                return true;
            }
            step(v.cmd, "", v.text);
            return true;
        }
        // Verbos que abren su herramienta: "separa la voz del beat", "limpia el ruido de la voz".
        if (c.anyPrefix({"separ", "aisla", "aisl"}) && !c.word("pista")) {
            if (ctx_.web) {
                problem("Separar pistas solo esta en la app de PC.");
                return true;
            }
            step("view.stems", "", "Abrir Separar pistas (elige el clip y pulsa Separar: tarda y se hace en tu PC)");
            return true;
        }
        if (c.anyPrefix({"limpi", "restaur"}) || (c.anyPrefix({"quita", "elimina"}) && c.any({"ruido", "clics", "zumbido", "chasquidos"}))) {
            step("view.restore", "", "Abrir Restaurar audio (ruido, clics, zumbido, saturacion) con el clip seleccionado");
            return true;
        }
        if (c.anyPrefix({"conviert", "convertir", "transforma", "cambia la voz"}) && c.anyPrefix({"voz", "modelo"})) {
            step("voice.convert", "", "Convertir el clip seleccionado con el modelo elegido en Voice Lab");
            return true;
        }
        return false;
    }

    bool tryMaster(const Clause& c) {
        const bool m = c.anyPrefix({"masteriz", "masteris"}) || c.word("mastering") ||
                       (c.word("master") && (c.any({"spotify", "youtube", "apple", "podcast", "streaming", "tidal", "club"}) ||
                                             c.anyPrefix({"quita", "elimina", "borra"})));
        if (!m) return false;
        if (!needProject()) return true;
        if (c.anyPrefix({"quita", "elimina", "borra", "sin", "desactiva"})) {
            if (!ctx_.masteringActive) {
                problem("No hay mastering automatico que quitar.");
                return true;
            }
            step("master.remove", "", "Quitar el mastering automatico");
            return true;
        }
        const std::string p = presetFrom(c);
        step("master.auto", p, std::string("Masterizar: ") + presetName(p) + ", techo -1 dBTP");
        lastIntent_ = Intent::Other;
        return true;
    }

    bool tryExport(const Clause& c) {
        const bool ex = c.anyPrefix({"export", "renderiz", "bounce"}) ||
                        (c.anyPrefix({"saca", "descarga", "guarda"}) && c.any({"mp3", "wav", "flac"}));
        if (!ex) return false;
        if (!needProject()) return true;
        std::string fmt = "wav", label = "WAV 24 bits";
        if (c.word("mp3")) {
            if (ctx_.web) {
                problem("El MP3 solo esta en la app de PC: en la web exporta WAV o FLAC.");
                return true;
            }
            if (c.any({"v0", "vbr", "variable"})) {
                fmt = "mp3v0";
                label = "MP3 V0 (VBR)";
            } else if (c.word("192")) {
                fmt = "mp3192";
                label = "MP3 192 kb/s";
            } else {
                fmt = "mp3";
                label = "MP3 320 kb/s";
            }
        } else if (c.word("flac")) {
            fmt = c.word("16") ? "flac16" : "flac";
            label = c.word("16") ? "FLAC 16 bits" : "FLAC 24 bits";
        } else if (c.word("16")) {
            fmt = "wav16";
            label = "WAV 16 bits";
        } else if (c.any({"32", "flotante", "float"})) {
            fmt = "wav32";
            label = "WAV 32 bits flotante";
        }
        step("render.export", fmt, "Preparar la exportacion en " + label);
        step("render.run", "", "Exportar la cancion completa y verificar el archivo");
        return true;
    }

    bool tryBus(const Clause& c) {
        if (!c.word("bus")) return false;
        if (!needProject()) return true;
        const char* kind = c.word("reverb") || c.anyPrefix({"reverber"}) ? "reverb" : c.any({"delay", "eco"}) ? "delay" : "vacio";
        step("bus.create", kind, std::string("Crear un bus") + (std::string(kind) == "vacio" ? "" : std::string(" de ") + kind));
        return true;
    }

    bool tryCreateTrack(const Clause& c) {
        const bool verb = c.anyPrefix({"crea", "anad", "agreg", "nueva", "nuevo", "hazme", "inserta"}) ||
                          (c.anyPrefix({"pon", "mete", "haz"}) && c.any({"una", "otra", "dos", "tres", "nueva", "nuevas"}));
        if (!verb || !(c.anyPrefix({"pista", "canal", "track"}))) return false;
        if (!fxWord(c, nullptr).empty() || c.phrase("cadena de voz")) return false;  // "anade reverb a la pista de voz"
        if (!needProject()) return true;
        double n = 1;
        for (const auto& w : c.w) {
            const int k = wordNumber(w);
            if (k >= 2) n = k;
            double x;
            if (parseNumberToken(w, x) && x >= 2 && x <= 8) n = x;
        }
        const int count = std::clamp(int(n), 1, 8);
        std::string name = nameAfter({"llamada ", "llamado ", "que se llame ", "con el nombre ", "con nombre ", "de nombre "});
        for (int i = 0; i < count; ++i) {
            const std::string nm = (count > 1 && !name.empty()) ? name + " " + std::to_string(i + 1) : name;
            if (c.phrase("surge drums") || c.phrase("caja de ritmos") || c.phrase("bateria electronica") ||
                c.phrase("bateria sintetizada") || c.phrase("bateria midi")) {
                step("track.create_drums", "", "Crear una pista de bateria SURGE Drums");
                lastNewName_ = "SURGE Drums";
            } else if (c.anyPrefix({"sinte", "synth", "instrumento", "teclado"})) {
                step("track.create_synth", "", "Crear una pista de instrumento SURGE Synth");
                lastNewName_ = "SURGE Synth";
            } else if (c.word("sampler")) {
                step("track.create_sampler", "", "Crear una pista de instrumento Sampler");
                lastNewName_ = "Sampler";
            } else {
                // Papel por las palabras: voz, coros, adlibs... (la pista de voz se crea como voz).
                TrackRole role = TrackRole::Other;
                for (const auto& rw : kRoleWords)
                    if (std::strchr(rw.phrase, ' ') ? c.phrase(rw.phrase) : c.word(rw.phrase)) {
                        role = rw.role;
                        break;
                    }
                const bool vocal = isVocalRole(role) || c.anyPrefix({"grab"});
                std::string finalName = nm.empty() ? (role == TrackRole::Other ? "" : roleWordFor(role)) : nm;
                if (vocal) {
                    if (finalName.empty()) finalName = "Voz principal";
                    step("track.create_vocal", finalName, "Crear la pista de voz '" + finalName + "'");
                } else {
                    step("track.create", finalName,
                         finalName.empty() ? std::string("Crear una pista de audio") : "Crear la pista de audio '" + finalName + "'");
                }
                lastNewName_ = finalName.empty() ? "Pista nueva" : finalName;
            }
            sel_ = "@ultima";
        }
        lastTargets_ = {Target{"", lastNewName_, true}};
        lastIntent_ = Intent::Other;
        return true;
    }

    bool tryRename(const Clause& c) {
        if (!(c.anyPrefix({"renombr"}) || c.phrase("cambia el nombre") || c.phrase("cambiale el nombre"))) return false;
        if (!needProject()) return true;
        // Nombre nuevo: tras " como " o el ultimo " a ".
        std::string low;
        for (char ch : orig_) low.push_back(char(std::tolower((unsigned char)ch)));
        size_t p = low.find(" como ", nameCursor_);
        size_t k = 6;
        if (p == std::string::npos) {
            p = low.rfind(" a ");
            k = 3;
        }
        if (p == std::string::npos) {
            problem("Dime el nombre nuevo: \"renombra la pista como Coro final\".");
            return true;
        }
        std::string nm = orig_.substr(p + k);
        const size_t cut = nm.find_first_of(",;.\"'");
        if (cut != std::string::npos) nm.resize(cut);
        while (!nm.empty() && nm.back() == ' ') nm.pop_back();
        // Pista: la nombrada antes del nombre nuevo.
        Clause before;
        before.text = " " + producerNormalize(orig_.substr(0, p)) + " ";
        before.w = splitWords(producerNormalize(orig_.substr(0, p)));
        auto t = resolve(before, false);
        if (t.size() != 1 || t[0].id == "@master") {
            if (t.size() > 1) problem("Para renombrar, di una sola pista.");
            return true;
        }
        select(t[0]);
        step("track.rename", nm, "Renombrar '" + t[0].name + "' como '" + nm + "'");
        return true;
    }

    bool tryDuplicateDelete(const Clause& c) {
        const bool dup = c.anyPrefix({"duplic"});
        const bool del = c.anyPrefix({"borra", "elimina", "quita"}) && c.anyPrefix({"pista"});
        if (!dup && !del) return false;
        if (!needProject()) return true;
        if (dup && c.word("clip")) {
            step("clip.duplicate", "", "Duplicar el clip seleccionado");
            return true;
        }
        for (const auto& t : resolve(c, false)) {
            if (t.id == "@master") continue;
            select(t);
            if (dup)
                step("track.duplicate", "", "Duplicar la pista '" + t.name + "'");
            else
                step("track.delete", "", "Eliminar la pista '" + t.name + "' (se puede deshacer)");
            if (del) sel_.clear();
        }
        return true;
    }

    // Efecto nombrado en la orden ("" si ninguno).
    static std::string fxWord(const Clause& c, std::string* label) {
        struct F {
            std::initializer_list<const char*> w;
            const char* arg;
            const char* label;
        };
        const F fx[] = {
            {{"autotune", "auto-tune", "afinacion", "tune", "afinador", "afina"}, "tune", "afinacion automatica"},
            {{"de-esser", "deesser", "desesser", "eses", "sibilancias"}, "deesser", "de-esser"},
            {{"compresor", "compresion", "comprime", "comprimelo", "comprimela"}, "compressor", "compresor"},
            {{"ecualizador", "eq", "ecualizacion", "ecualiza"}, "eq", "ecualizador"},
            {{"puerta", "gate", "noise gate"}, "gate", "puerta de ruido"},
            {{"saturacion", "distorsion", "saturador", "calidez", "satura"}, "saturation", "saturacion"},
            {{"limitador", "limiter"}, "limiter", "limitador"},
            {{"delay", "eco", "retardo"}, "delay", "delay"},
            {{"reverb", "reverberacion", "reverbe", "rever"}, "reverb", "reverb"},
        };
        for (const F& f : fx)
            for (const char* w : f.w)
                if (std::strchr(w, ' ') ? c.phrase(w) : c.word(w)) {
                    if (label) *label = f.label;
                    return f.arg;
                }
        return {};
    }

    // Produccion vocal inteligente (1.2): "analiza la voz", "cadena de voz para reggaeton", "procesa la voz estilo pop".
    // Dobles y armonias (1.2): "ponle dobles a la voz", "haz una armonia a la tercera", "quinta arriba"...
    bool tryVocalParts(const Clause& c) {
        const bool dbl = c.any({"doble", "dobles", "doblaje", "doblajes", "doblada", "doblado"});
        const bool harm = c.anyPrefix({"armoni"}) || c.any({"tercera", "terceras", "quinta", "octava"});
        if (!dbl && !harm) return false;
        if (!needProject()) return true;
        std::string arg;
        std::vector<std::string> what;
        if (dbl) {
            arg += " dobles";
            what.push_back("dos dobles (izquierda y derecha)");
        }
        const bool down = c.any({"abajo", "debajo", "grave", "inferior"});
        if (c.word("terceras")) {
            arg += " terceras";
            what.push_back("terceras arriba y abajo");
        } else if (c.word("tercera") || (harm && !c.word("quinta") && !c.word("octava"))) {
            arg += down && !c.word("quinta") ? " tercera-abajo" : " tercera";
            what.push_back(down && !c.word("quinta") ? "una armonia a la tercera abajo" : "una armonia a la tercera arriba");
        }
        if (c.word("quinta")) {
            arg += " quinta";
            what.push_back("una armonia a la quinta");
        }
        if (c.word("octava")) {
            arg += " octava-abajo";
            what.push_back("una octava abajo");
        }
        std::string list;
        for (size_t i = 0; i < what.size(); ++i) list += (i ? (i + 1 == what.size() ? " y " : ", ") : "") + what[i];
        // "dobles" y "armonias" son aqui lo que se crea, no el papel de la pista a la que se aplica.
        Clause target;
        target.text = " ";
        for (const auto& x : c.w) {
            if (x.rfind("doble", 0) == 0 || x.rfind("doblaje", 0) == 0 || x.rfind("armoni", 0) == 0) continue;
            target.w.push_back(x);
            target.text += x + " ";
        }
        // Sin pista nombrada: la de la orden anterior, la seleccionada si es de voz o la voz principal.
        bool mentioned = false;
        auto ts = targets(target, &mentioned);
        if (!mentioned) {
            const ProducerTrack* s = trackById(sel_);
            if (!lastTargets_.empty())
                ts = lastTargets_;
            else if (s && isVocalRole(s->role))
                ts = {Target{s->id, s->name, false}};
            else {
                const ProducerTrack* v = nullptr;
                for (const auto& t : tracks_)
                    if (t.role == TrackRole::LeadVocal) {
                        v = &t;
                        break;
                    }
                for (const auto& t : tracks_)
                    if (!v && isVocalRole(t.role)) v = &t;
                if (v)
                    ts = {Target{v->id, v->name, false}};
                else
                    problem("No se de que voz crear las voces: selecciona la pista de la voz o di su nombre.");
            }
        }
        lastTargets_ = ts;
        for (const auto& t : ts) {
            if (t.id == "@master") continue;
            select(t);
            step("vocal.parts", arg.substr(1), "Crear " + list + " a partir de '" + t.name + "', en pistas nuevas");
        }
        lastIntent_ = Intent::Fx;
        return true;
    }

    bool tryVocal(const Clause& c) {
        const bool voice = c.anyPrefix({"voz", "voces", "vocal", "toma"});
        if (!voice) return false;
        const bool analyze = c.anyPrefix({"analiz", "revis", "diagnost", "estudi"}) || c.phrase("como suena") ||
                             c.phrase("que le pasa");
        vocal::Style style;
        const bool styled = vocal::styleFromText(c.text, style);
        const bool chain = c.phrase("cadena de voz") || c.phrase("cadena vocal") || c.anyPrefix({"proces", "mezcl"});
        if (!analyze && !(chain && styled)) return false;
        if (!needProject()) return true;
        const bool tune = c.anyPrefix({"afin", "autotune", "auto-tune", "tune"});
        for (const auto& t : resolve(c, false)) {
            if (t.id == "@master") continue;
            select(t);
            if (chain && styled) {
                std::string arg = vocal::styleKey(style);
                if (tune) arg += " afinar";
                step("vocal.chain", arg,
                     "Analizar la voz de '" + t.name + "' y ponerle una cadena " + vocal::styleName(style) +
                         (tune ? " con afinacion automatica" : "") + " ajustada a lo medido");
            } else {
                step("vocal.analyze", "", "Analizar la toma de '" + t.name + "' (nivel, ruido, eses, respiraciones, tono)");
            }
        }
        lastIntent_ = Intent::Fx;
        return true;
    }

    bool tryFx(const Clause& c) {
        const bool chain = c.phrase("cadena de voz") || c.phrase("cadena vocal") || c.phrase("procesa la voz") ||
                           c.phrase("procesa las voces") || (c.anyPrefix({"proces"}) && c.anyPrefix({"voz", "voces"}));
        std::string label;
        const std::string fx = fxWord(c, &label);
        if (!chain && fx.empty()) return false;
        const bool verb = c.anyPrefix({"anad", "pon", "mete", "agreg", "aplic", "usa", "insert", "echa", "dale", "quiero", "necesit",
                                       "afina", "comprim", "ecualiz", "satura", "proces"}) ||
                          c.w.front() == fx || chain;
        if (!verb) return false;
        if (!needProject()) return true;
        if (fx == "limiter" && c.word("master")) {
            step("fx.master_limiter", "", "Anadir un limitador al master");
            return true;
        }
        // "anade compresor y de-esser a la voz": la pista va en la ultima orden de la lista.
        bool mentioned = false;
        const size_t nProblems = plan_.problems.size();
        targets(c, &mentioned);
        std::vector<Target> ahead;
        if (!mentioned && clauses_) {
            for (size_t j = idx_ + 1; j < clauses_->size(); ++j) {
                const Clause& n = (*clauses_)[j];
                if (fxWord(n, nullptr).empty() || n.w.size() > 6) break;
                bool m2 = false;
                auto t2 = targets(n, &m2);
                if (m2) {
                    ahead = t2;
                    break;
                }
            }
        }
        plan_.problems.resize(nProblems);
        auto ts = !ahead.empty() ? ahead : resolve(c, false);
        for (const auto& t : ts) {
            if (t.id == "@master") {
                problem("En el master usa el mastering automatico (\"masteriza para Spotify\") o \"pon un limitador en el master\".");
                continue;
            }
            select(t);
            if (chain) {
                step("fx.vocal_chain", "", "Cadena de voz en '" + t.name + "': corte de graves, de-esser, compresor y EQ de presencia");
            } else if (fx == "reverb" && !c.word("insert") && !c.word("inserto")) {
                step("track.send_reverb", "-14", "Enviar '" + t.name + "' al bus de reverb (-14 dB; lo crea si no existe)");
            } else {
                step("fx.add", fx, "Anadir " + label + " a '" + t.name + "'");
            }
        }
        lastTargets_ = ts;
        lastIntent_ = Intent::Fx;
        return true;
    }

    bool tryTempo(const Clause& c) {
        if (!(c.any({"tempo", "bpm", "velocidad", "pulsaciones"}))) return false;
        if (!needProject()) return true;
        double v;
        if (!findNumber(c, v) || v < 20 || v > 300) {
            problem("Dime el tempo en BPM (20 a 300): \"pon el tempo a 95\".");
            return true;
        }
        step("project.set_tempo", fmtNum(v), "Cambiar el tempo a " + fmtNum(v) + " BPM");
        return true;
    }

    bool tryKey(const Clause& c) {
        if (!c.any({"tonalidad", "tono", "escala", "key", "clave"})) return false;
        if (c.anyPrefix({"afin", "autotune"})) return false;
        if (!needProject()) return true;
        static const std::pair<const char*, const char*> sol[] = {{"do", "C"}, {"re", "D"}, {"mi", "E"}, {"fa", "F"},
                                                                  {"sol", "G"}, {"la", "A"}, {"si", "B"}};
        std::string key;
        for (size_t i = 0; i < c.w.size() && key.empty(); ++i) {
            const std::string& w = c.w[i];
            const std::string next = i + 1 < c.w.size() ? c.w[i + 1] : "";
            const std::string next2 = i + 2 < c.w.size() ? c.w[i + 2] : "";
            for (const auto& [s, l] : sol) {
                if (w != s) continue;
                const bool qual = next == "menor" || next == "mayor" || next == "sostenido" || next == "bemol" || next == "#";
                if (!qual && i + 1 != c.w.size()) continue;
                key = l;
                std::string q = next;
                if (q == "sostenido" || q == "#") {
                    key += "#";
                    q = next2;
                } else if (q == "bemol") {
                    key += "b";
                    q = next2;
                }
                if (q == "menor") key += "m";
            }
            if (key.empty() && w.size() >= 1 && w.size() <= 4 && w[0] >= 'a' && w[0] <= 'g' && (w.size() > 1 || i + 1 == c.w.size())) {
                std::string rest = w.substr(1);
                std::string k(1, char(std::toupper((unsigned char)w[0])));
                if (!rest.empty() && (rest[0] == '#' || rest[0] == 'b')) {
                    k += rest[0];
                    rest.erase(0, 1);
                }
                if (rest.empty() || rest == "m" || rest == "min") {
                    key = k + (rest.empty() ? "" : "m");
                    if (next == "menor") key += "m";
                }
            }
        }
        if (key.empty()) {
            problem("No reconozco la tonalidad. Ejemplos: \"la menor\", \"do sostenido menor\", \"C#m\".");
            return true;
        }
        step("project.set_key", key, "Declarar la tonalidad " + key);
        return true;
    }

    bool tryVolume(const Clause& c, bool inherited) {
        const bool up = c.anyPrefix({"sub", "aument", "levant"}) || c.phrase("mas alto") || c.phrase("mas fuerte") ||
                        c.phrase("que se oiga mas") || c.phrase("que suene mas");
        const bool down = c.anyPrefix({"baja", "bajen", "bajar", "reduc", "disminu", "atenu"}) || c.phrase("mas bajo") || c.phrase("mas flojo") ||
                          c.phrase("menos fuerte") || c.phrase("que se oiga menos");
        const bool vol = c.any({"volumen", "nivel", "fader", "ganancia"});
        if (!up && !down && !vol && !inherited) return false;
        if (!needProject()) return true;
        double v = 0;
        std::string before;
        const bool hasNum = findNumber(c, v, &before);
        bool absolute = hasNum && (before == "a" || before == "en") && !inherited;
        if (!up && !down && !absolute && !inherited) {
            if (!hasNum) {
                problem("Dime cuanto: \"sube la voz 2 dB\" o \"pon el volumen del beat a -6\".");
                return true;
            }
            absolute = true;
        }
        double sign = up ? 1.0 : down ? -1.0 : lastSign_;
        double amount = hasNum ? std::fabs(v) : 2.0;
        if (amount > 24 && !absolute) amount = 24;
        auto ts = resolve(c, inherited);
        for (const auto& t : ts) {
            if (t.id == "@master") {
                const double now = ctx_.masterVolumeDb;
                double nv = absolute ? v : now + sign * amount;
                nv = std::clamp(nv, -60.0, 12.0);
                step("mixer.master_volume", fmtNum(nv), "Volumen del master a " + fmtDb(nv));
                continue;
            }
            double now = 0;
            if (const ProducerTrack* pt = trackById(t.id)) now = pt->volumeDb;
            double nv = absolute ? v : now + sign * amount;
            if (nv > 6) {
                nv = 6;
                problem("'" + t.name + "' se queda en +6 dB (el maximo del fader).");
            }
            nv = std::max(nv, -120.0);
            select(t);
            step("track.set_volume", fmtNum(nv),
                 "Volumen de '" + t.name + "': " + (absolute ? "" : fmtDb(sign * amount) + " -> ") + fmtDb(nv));
            for (auto& pt : tracks_)
                if (pt.id == t.id) pt.volumeDb = float(nv);
        }
        lastTargets_ = ts;
        lastIntent_ = Intent::Volume;
        lastSign_ = sign;
        return true;
    }

    bool tryPan(const Clause& c, bool inherited) {
        const bool left = c.anyPrefix({"izquierd"});
        const bool right = c.anyPrefix({"derech"});
        const bool center = c.anyPrefix({"centr"}) || c.phrase("al medio");
        const bool pan = c.anyPrefix({"pane", "panor"}) || c.word("pan");
        if (!(left || right || center || pan)) return false;
        if (!needProject()) return true;
        double v = 30;
        double num;
        if (findNumber(c, num)) v = std::fabs(num);
        v = std::min(v, 100.0);
        double val = center ? 0.0 : left ? -v : right ? v : (findNumber(c, num) ? num : 0.0);
        if (!left && !right && !center && !findNumber(c, num)) {
            problem("Dime hacia donde: \"panea el coro a la izquierda 30\".");
            return true;
        }
        auto ts = resolve(c, inherited);
        for (const auto& t : ts) {
            if (t.id == "@master") continue;
            select(t);
            const std::string where = val == 0 ? "al centro" : (val < 0 ? fmtNum(-val) + " a la izquierda" : fmtNum(val) + " a la derecha");
            step("track.set_pan", fmtNum(val), "Panorama de '" + t.name + "' " + where);
        }
        lastTargets_ = ts;
        lastIntent_ = Intent::Pan;
        return true;
    }

    bool tryMuteSolo(const Clause& c) {
        const bool unmute = c.anyPrefix({"desilenc", "desmute", "unmute", "reactiv"}) || c.phrase("quita el silencio") ||
                            c.phrase("quita el mute");
        const bool mute = !unmute && (c.anyPrefix({"silenc", "mute", "calla", "apaga"}) || c.phrase("quita el sonido"));
        const bool soloOff = c.phrase("quita el solo") || c.phrase("sin solo");
        const bool solo = !soloOff && (c.word("solo") || c.word("solea") || c.phrase("pon en solo")) &&
                          !c.anyPrefix({"sub", "baj"});
        if (!(mute || unmute || solo || soloOff)) return false;
        if (!needProject()) return true;
        for (const auto& t : resolve(c, false)) {
            if (t.id == "@master") continue;
            const ProducerTrack* pt = trackById(t.id);
            if (mute || unmute) {
                const bool want = mute;
                if (pt && pt->mute == want) {  // ya esta asi
                    problem("'" + t.name + (want ? "' ya esta silenciada." : "' ya suena."));
                    continue;
                }
                select(t);
                step("track.mute", "", (want ? "Silenciar '" : "Volver a activar '") + t.name + "'");
            } else {
                const bool want = solo;
                if (pt && pt->solo == want) {
                    problem("'" + t.name + (want ? "' ya esta en solo." : "' no esta en solo."));
                    continue;
                }
                select(t);
                step("track.solo", "", (want ? "Solo en '" : "Quitar el solo de '") + t.name + "'");
            }
        }
        lastIntent_ = Intent::Other;
        return true;
    }

    bool tryTransport(const Clause& c) {
        if (c.anyPrefix({"reproduc"}) || c.word("play") || c.phrase("dale al play") || c.anyPrefix({"escuch"})) {
            if (c.anyPrefix({"desde", "principio", "inicio"})) step("transport.seek", "0", "Ir al principio");
            step("transport.play", "", "Reproducir");
            return true;
        }
        if (c.anyPrefix({"deten", "stop", "pausa"}) || (c.w.size() <= 2 && (c.w[0] == "para" || c.w[0] == "parar"))) {
            step("transport.stop", "", "Detener");
            return true;
        }
        if (c.anyPrefix({"metronom", "claqueta"}) || c.word("click")) {
            step("record.metronome", "", "Activar o desactivar el metronomo");
            return true;
        }
        if (c.word("loop") || c.word("bucle")) {
            step("transport.loop", "", "Activar o desactivar el loop");
            return true;
        }
        if (c.anyPrefix({"graba", "grabar", "grabacion"})) {
            if (!needProject()) return true;
            auto ts = resolve(c, false);
            for (const auto& t : ts) {
                if (t.id == "@master") continue;
                select(t);
                step("record.arm", "", "Armar '" + t.name + "' para grabar");
                break;
            }
            if (!ts.empty()) step("record.toggle", "", "Empezar a grabar (otra vez para parar)");
            return true;
        }
        if (c.phrase("al principio") || c.phrase("al inicio")) {
            step("transport.seek", "0", "Ir al principio");
            return true;
        }
        const bool go = c.anyPrefix({"ve", "vete", "salta", "ir", "lleva", "ponte"}) || c.any({"al minuto", "al segundo"});
        if (go) {
            for (size_t i = 0; i < c.w.size(); ++i) {
                const std::string& w = c.w[i];
                int m;
                float s;
                if (w.find(':') != std::string::npos && std::sscanf(w.c_str(), "%d:%f", &m, &s) == 2) {
                    step("transport.seek", w, "Ir a " + w);
                    return true;
                }
            }
            double v;
            std::string before;
            if (findNumber(c, v, &before)) {
                const bool minutes = c.anyPrefix({"minut"}) && !c.anyPrefix({"segund"});
                const double sec = minutes ? v * 60 : v;
                step("transport.seek", fmtNum(sec), "Ir al segundo " + fmtNum(sec));
                return true;
            }
        }
        return false;
    }

    bool trySave(const Clause& c) {
        if (!c.anyPrefix({"guard", "salva"})) return false;
        if (!needProject()) return true;
        if (c.anyPrefix({"revision", "version", "copia", "snapshot"})) {
            step("project.create_snapshot", "SURGE PRODUCER", "Guardar una revision del proyecto");
            return true;
        }
        step("project.save", "", "Guardar el proyecto");
        return true;
    }

    bool tryAnalyze(const Clause& c) {
        if (!(c.anyPrefix({"analiz", "mide", "medir", "mideme"}) || c.word("lufs") || c.phrase("cuanto suena"))) return false;
        step("audio.analyze", "", "Analizar el clip seleccionado (pico, true peak, LUFS)");
        return true;
    }

    bool tryImport(const Clause& c) {
        if (!(c.anyPrefix({"import", "carga", "cargar"}) && c.any({"audio", "archivo", "archivos", "cancion", "beat", "wav", "mp3", "flac", "acapella"})))
            return false;
        if (!needProject()) return true;
        step("clip.import", "", "Importar audio (te pedira los archivos)");
        return true;
    }

    // Orden sin verbo que continua la anterior: "sube la voz y el coro", "ponle compresor y reverb".
    bool tryInherited(const Clause& c) {
        if (lastIntent_ == Intent::Volume || lastIntent_ == Intent::Pan) {
            // Solo si nombra otra pista ("y el coro"): si no, no se repite la orden anterior.
            bool mentioned = false;
            const size_t before = plan_.problems.size();
            targets(c, &mentioned);
            plan_.problems.resize(before);
            if (!mentioned) return false;
            return lastIntent_ == Intent::Volume ? tryVolume(c, true) : tryPan(c, true);
        }
        if (lastIntent_ == Intent::Fx) {
            std::string label;
            const std::string fx = fxWord(c, &label);
            bool mentioned = false;
            auto ts = targets(c, &mentioned);
            if (!fx.empty()) {
                if (!mentioned) ts = lastTargets_;
                for (const auto& t : ts) {
                    if (t.id == "@master") continue;
                    select(t);
                    if (fx == "reverb")
                        step("track.send_reverb", "-14", "Enviar '" + t.name + "' al bus de reverb (-14 dB; lo crea si no existe)");
                    else
                        step("fx.add", fx, "Anadir " + label + " a '" + t.name + "'");
                }
                lastTargets_ = ts;
                return true;
            }
            // "ponle reverb a la voz y al coro": mismo efecto a otra pista.
            if (mentioned && !plan_.steps.empty()) {
                const ProducerStep prev = plan_.steps.back();
                for (const auto& t : ts) {
                    if (t.id == "@master") continue;
                    select(t);
                    std::string text = prev.text;
                    const size_t q = text.find('\'');
                    if (q != std::string::npos) text = text.substr(0, q) + "'" + t.name + "'" + text.substr(text.find('\'', q + 1) + 1);
                    step(prev.command, prev.arg, text);
                }
                return true;
            }
        }
        return false;
    }
};

}  // namespace

ProducerPlan producerInterpret(const std::string& request, const ProducerContext& ctx) {
    Planner p(request, ctx);
    return p.run();
}

std::string producerHelp() {
    return "Entiendo ordenes como: \"produce la cancion\" (mezcla automatica y mastering), \"masteriza para Spotify\", "
           "\"sube la voz 2 dB\", \"baja el beat a -6\", \"ponle reverb y compresor a la voz\", \"cadena de voz\", \"analiza la voz\", \"cadena de voz para reggaeton con afinacion\", \"ponle dobles y una armonia a la tercera\", "
           "\"panea el coro a la izquierda 30\", \"silencia los adlibs\", \"pon el tempo a 95\", \"tonalidad la menor\", "
           "\"crea una pista de voz llamada Coro\", \"exporta en mp3\", \"separa la voz del beat\", \"deshaz\". "
           "Varias ordenes a la vez con comas o \"y\". Te enseno el plan y no hago nada hasta que lo confirmes.";
}

// ===========================================================================
// Mezcla automatica
// ===========================================================================

bool isVocalRole(TrackRole r) {
    return r == TrackRole::LeadVocal || r == TrackRole::SecondVocal || r == TrackRole::Doubles || r == TrackRole::Harmonies ||
           r == TrackRole::Adlibs;
}

TrackRole guessRoleFromName(const std::string& name) {
    const std::string n = " " + producerNormalize(name) + " ";
    auto has = [&](const char* w) { return n.find(w) != std::string::npos; };
    if (has("adlib") || has("ad lib")) return TrackRole::Adlibs;
    if (has("doble") || has("dbl") || has("double")) return TrackRole::Doubles;
    if (has("coro") || has("armon") || has("harm") || has("backing") || has("bvs")) return TrackRole::Harmonies;
    if (has("segunda voz") || has("2a voz")) return TrackRole::SecondVocal;
    if (has(" voz") || has("vocal") || has(" vox") || has("voice") || has("acapella") || has("lead")) return TrackRole::LeadVocal;
    if (has("bateria") || has("drum") || has(" kick") || has("bombo") || has("snare") || has(" hat")) return TrackRole::Drums;
    if (has(" bajo") || has(" bass") || has(" 808")) return TrackRole::Bass;
    if (has("beat") || has("instrumental") || has(" inst ") || has("pista ") || has(" base") || has("karaoke"))
        return TrackRole::Instrumental;
    if (has("ambiente") || has(" fx ") || has(" sfx")) return TrackRole::Ambience;
    return TrackRole::Other;
}

double autoMixTargetLufs(TrackRole r) {
    switch (r) {
        case TrackRole::LeadVocal: return -19.0;
        case TrackRole::Instrumental: return -20.0;
        case TrackRole::SecondVocal: return -23.0;
        case TrackRole::Doubles: return -25.0;
        case TrackRole::Harmonies: return -26.0;
        case TrackRole::Adlibs: return -24.0;
        case TrackRole::Drums: return -22.0;
        case TrackRole::Bass: return -23.0;
        case TrackRole::Ambience: return -30.0;
        default: return -23.0;
    }
}

namespace {
float sendLevelFor(TrackRole r) {
    switch (r) {
        case TrackRole::LeadVocal: return -16.0f;
        case TrackRole::SecondVocal: return -16.0f;
        case TrackRole::Doubles: return -18.0f;
        case TrackRole::Harmonies: return -13.0f;
        case TrackRole::Adlibs: return -14.0f;
        default: return -18.0f;
    }
}
}  // namespace

AutoMixPrep prepareAutoMix(const Project& p) {
    AutoMixPrep prep;
    prep.planned = p;
    Project& P = prep.planned;
    bool any = false;
    for (const Track& t : P.tracks) any = any || (!t.clips.empty() && !t.mute);
    if (!any) {
        prep.error = "No hay pistas con audio sin silenciar que mezclar.";
        return prep;
    }
    // 0) Pistas sin papel: se deduce del nombre (se puede cambiar despues en el Inspector).
    for (Track& t : P.tracks) {
        if (t.role != TrackRole::Other || t.clips.empty()) continue;
        const TrackRole g = guessRoleFromName(t.name);
        if (g == TrackRole::Other) continue;
        t.role = g;
        prep.notes.push_back("'" + t.name + "': papel " + trackRoleName(g) + " (deducido del nombre).");
    }
    // 1) Cadena de voz en las voces de audio sin ningun efecto (si ya tienen, se respeta lo que hay).
    int chains = 0;
    for (Track& t : P.tracks) {
        if (t.clips.empty() || t.isInstrument() || !isVocalRole(t.role)) continue;
        if (!t.inserts.empty()) {
            prep.notes.push_back("'" + t.name + "' ya tenia efectos: no se tocan.");
            continue;
        }
        if (edit::addVocalChain(t.inserts)) ++chains;
    }
    if (chains) prep.notes.push_back("Cadena de voz (corte de graves, de-esser, compresor y EQ de presencia) en " +
                                     std::to_string(chains) + (chains == 1 ? " pista." : " pistas."));
    // 2) Bus de reverb: se reutiliza uno con una reverb dentro; si no, se crea.
    std::vector<Track*> needSend;
    for (Track& t : P.tracks)
        if (!t.clips.empty() && isVocalRole(t.role) && t.sends.empty()) needSend.push_back(&t);
    if (!needSend.empty()) {
        std::string busId;
        for (const Bus& b : P.buses)
            for (const Effect& e : b.inserts)
                if (e.type == FxType::Reverb && busId.empty()) busId = b.id;
        if (busId.empty()) {
            busId = edit::addBus(P, "Reverb");
            if (Bus* b = P.findBus(busId)) {
                edit::addEffect(b->inserts, FxType::Reverb);
                b->inserts.back().params[fxp::RevMix] = 100;
                b->color = 0x2EC4B6;
                prep.notes.push_back("Bus 'Reverb' creado (reverb al 100 %, la cantidad la decide cada envio).");
            } else {
                busId.clear();
                prep.notes.push_back("No caben mas buses: sin reverb comun.");
            }
        }
        if (!busId.empty()) {
            int n = 0;
            for (Track* t : needSend)
                if (edit::setSend(P, t->id, busId, sendLevelFor(t->role), false)) ++n;
            if (n) prep.notes.push_back("Envio a la reverb desde " + std::to_string(n) + (n == 1 ? " voz." : " voces."));
        }
    }
    // 3) Dobles y armonias: si hay varias y estan en el centro, se abren a los lados.
    for (TrackRole role : {TrackRole::Doubles, TrackRole::Harmonies}) {
        std::vector<Track*> same;
        for (Track& t : P.tracks)
            if (t.role == role && !t.clips.empty() && std::fabs(t.pan) < 1e-4f) same.push_back(&t);
        if (same.size() < 2) continue;
        const float width = role == TrackRole::Doubles ? 0.3f : 0.45f;
        for (size_t i = 0; i < same.size(); ++i) same[i]->pan = (i % 2 == 0 ? -width : width);
        prep.notes.push_back(std::string(trackRoleName(role)) + ": abiertas a izquierda y derecha (" +
                             std::to_string(int(width * 100)) + ").");
    }
    for (const Track& t : P.tracks)
        if (!t.clips.empty() && !t.mute) prep.measure.push_back(t.id);
    prep.ok = true;
    return prep;
}

Project autoMixSoloProject(const Project& planned, const std::string& trackId) {
    Project s = planned;
    s.masterInserts.clear();
    s.masterVolumeDb = 0.0f;
    s.mastering = MasteringInfo{};
    for (Track& t : s.tracks) {
        t.solo = false;
        t.mute = t.id != trackId;
        if (t.id == trackId) {
            t.volumeDb = 0.0f;
            t.volumeAuto.clear();
            t.sends.clear();
            t.outputBus.clear();
        }
    }
    return s;
}

void finishAutoMix(AutoMixPrep& prep, const std::map<std::string, double>& lufs) {
    // Ganancia que necesita cada pista para llegar a su objetivo.
    std::map<std::string, double> gain;
    for (Track& t : prep.planned.tracks) {
        auto it = lufs.find(t.id);
        if (it == lufs.end()) continue;
        if (it->second < -70.0) {
            prep.notes.push_back("'" + t.name + "' esta casi en silencio: no se toca su volumen.");
            continue;
        }
        gain[t.id] = autoMixTargetLufs(t.role) - it->second;
    }
    // Lo que importa es el equilibrio entre pistas: si alguna necesita subir mas de lo que deja el
    // fader, todas bajan lo mismo (el mastering, o el volumen master, pone despues la sonoridad final).
    double maxG = -1e9;
    for (const auto& [id, g] : gain) maxG = std::max(maxG, g);
    const double shift = maxG > 0.0 ? -maxG : 0.0;
    std::vector<std::string> levels;
    if (shift < -0.05) {
        char b[160];
        std::snprintf(b, sizeof b, "Todas las pistas %.1f dB por debajo de su objetivo para que ningun fader pase de 0 dB.", -shift);
        levels.push_back(b);
    }
    for (Track& t : prep.planned.tracks) {
        auto it = gain.find(t.id);
        if (it == gain.end()) continue;
        // La automatizacion de volumen se respeta: el fader solo desplaza toda la curva.
        const double g = std::clamp(it->second + shift, -40.0, 6.0);
        t.volumeDb = float(std::round(g * 10.0) / 10.0);
        char b[200];
        std::snprintf(b, sizeof b, "%s (%s): %.1f LUFS, objetivo %.0f, fader %+.1f dB", t.name.c_str(), trackRoleName(t.role),
                      lufs.at(t.id), autoMixTargetLufs(t.role), double(t.volumeDb));
        levels.push_back(b);
    }
    for (auto& l : levels) {
        for (size_t i = 1; i + 1 < l.size(); ++i)
            if (l[i] == '.' && std::isdigit((unsigned char)l[i - 1]) && std::isdigit((unsigned char)l[i + 1])) l[i] = ',';
        prep.notes.push_back(l);
    }
    prep.planned.masterVolumeDb = 0.0f;
}

void applyAutoMix(Project& dst, const Project& planned) {
    for (const Bus& b : planned.buses)
        if (!dst.findBus(b.id)) dst.buses.push_back(b);
    for (Track& t : dst.tracks) {
        const Track* src = planned.findTrack(t.id);
        if (!src) continue;
        t.inserts = src->inserts;
        t.role = src->role;
        t.volumeDb = src->volumeDb;
        t.pan = src->pan;
        t.sends.clear();
        for (const Send& s : src->sends)
            if (dst.findBus(s.busId)) t.sends.push_back(s);
    }
    dst.masterVolumeDb = planned.masterVolumeDb;
}

}  // namespace surge
