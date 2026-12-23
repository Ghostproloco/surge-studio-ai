// De lo que escribe la persona a una peticion.
//
// Se parte en palabras (sin tildes ni mayusculas) y se van gastando: numeros con su unidad, tonalidad, frases
// conocidas y palabras de relleno. Lo que queda sin gastar se devuelve tal cual en 'notUnderstood': nunca se da por
// entendido algo que no lo es.
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <map>

#include "services/beat/beat_internal.h"
#include "services/beat/beat_phrase.h"

namespace surge::beat {

// Los acordes con su nombre ("Fm Db Ab Eb"), movidos 'shift' semitonos.
std::string chordNames(const std::vector<Chord>& chords, int shift) {
    std::string out;
    for (Chord c : chords) {
        c.root = ((c.root + shift) % 12 + 12) % 12;
        if (c.bass >= 0) c.bass = ((c.bass + shift) % 12 + 12) % 12;
        out += (out.empty() ? "" : " ") + compose::chordName(c);
    }
    return out;
}
// Acordes escritos por su nombre: al cambiar de tono se mueven con el. Los grados ("i VI III") ya lo hacen solos.
std::string transposed(const std::string& text, int from, int to, pitch::Scale scale) {
    std::vector<Chord> a, b;
    std::string err;
    if (text.empty() || !compose::parseProgression(text, from, scale, a, err) || !compose::parseProgression(text, to, scale, b, err) || !(a == b)) return text;
    return chordNames(a, to - from);
}

namespace {

struct Tok {
    std::string n;       // normalizada
    std::string raw;     // como se escribio
    bool used = false;
    bool stop = false;   // despues viene coma, punto o final
    size_t at = 0, len = 0;  // donde esta en el texto, en bytes
};

std::string fold(const std::string& text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        const unsigned char ch = (unsigned char)text[i];
        if (ch < 0x80) {
            out += char(std::tolower(ch));
            continue;
        }
        if (ch == 0xC3 && i + 1 < text.size()) {
            const unsigned char d = (unsigned char)text[++i] | 0x20u;  // mayuscula y minuscula a la vez
            if (d >= 0xA0 && d <= 0xA5) out += 'a';
            else if (d >= 0xA8 && d <= 0xAB) out += 'e';
            else if (d >= 0xAC && d <= 0xAF) out += 'i';
            else if (d >= 0xB2 && d <= 0xB6) out += 'o';
            else if (d >= 0xB9 && d <= 0xBC) out += 'u';
            else if (d == 0xB1) out += 'n';
            else if (d == 0xA7) out += 'c';
            else out += ' ';
            continue;
        }
        // Otros signos (comillas, guiones largos, bemol...): separan palabras.
        if (ch == 0xE2 && i + 2 < text.size()) {
            const unsigned char a = (unsigned char)text[i + 1], b = (unsigned char)text[i + 2];
            i += 2;
            if (a == 0x99 && b == 0xAF) out += '#';
            else if (a == 0x99 && b == 0xAD) out += " bemol ";
            else out += ' ';
            continue;
        }
        while (i + 1 < text.size() && ((unsigned char)text[i + 1] & 0xC0) == 0x80) ++i;
        out += ' ';
    }
    return out;
}

bool isWordChar(char c) { return std::isalnum((unsigned char)c) || c == '#' || c == '&' || c == '\''; }

std::vector<Tok> tokenize(const std::string& text) {
    std::vector<Tok> out;
    size_t i = 0;
    while (i < text.size()) {
        const unsigned char c = (unsigned char)text[i];
        const bool part = c >= 0x80 || isWordChar(char(c));
        if (!part) {
            if ((c == ',' || c == '.' || c == ';' || c == '\n' || c == '(' || c == ')' || c == '!') && !out.empty()) out.back().stop = true;
            ++i;
            continue;
        }
        size_t j = i;
        while (j < text.size()) {
            const unsigned char d = (unsigned char)text[j];
            if (d >= 0x80 || isWordChar(char(d))) {
                ++j;
                continue;
            }
            // Dentro de un numero o de "lo-fi" el signo es parte de la palabra.
            const bool digits = j > i && std::isdigit((unsigned char)text[j - 1]) && j + 1 < text.size() && std::isdigit((unsigned char)text[j + 1]);
            if (digits && (d == ':' || d == '.' || d == ',')) {
                ++j;
                continue;
            }
            break;
        }
        Tok t;
        t.at = i;
        t.len = j - i;
        t.raw = text.substr(i, j - i);
        std::string f = fold(t.raw);
        // Un signo raro dentro (comillas tipograficas) puede partir la palabra en dos.
        std::string cur;
        std::vector<std::string> parts;
        for (char x : f) {
            if (x == ' ') {
                if (!cur.empty()) parts.push_back(cur);
                cur.clear();
            } else {
                cur += x;
            }
        }
        if (!cur.empty()) parts.push_back(cur);
        for (const std::string& p : parts) {
            Tok q = t;
            q.n = p;
            out.push_back(q);
        }
        i = j;
    }
    if (!out.empty()) out.back().stop = true;
    return out;
}

// ---- Numeros ----
bool parseNumber(const std::string& s, double& v) {
    if (s.empty() || !std::isdigit((unsigned char)s[0])) return false;
    double x = 0, scale = 0;
    for (char c : s) {
        if (std::isdigit((unsigned char)c)) {
            if (scale > 0) {
                x += (c - '0') * scale;
                scale *= 0.1;
            } else {
                x = x * 10 + (c - '0');
            }
        } else if ((c == ',' || c == '.') && scale == 0) {
            scale = 0.1;
        } else {
            return false;
        }
    }
    v = x;
    return true;
}

const std::map<std::string, int>& numberWords() {
    static const std::map<std::string, int> m = {
        {"cero", 0}, {"un", 1}, {"uno", 1}, {"una", 1}, {"dos", 2}, {"tres", 3}, {"cuatro", 4}, {"cinco", 5}, {"seis", 6}, {"siete", 7}, {"ocho", 8}, {"nueve", 9},
        {"diez", 10}, {"once", 11}, {"doce", 12}, {"trece", 13}, {"catorce", 14}, {"quince", 15}, {"dieciseis", 16}, {"diecisiete", 17}, {"dieciocho", 18},
        {"diecinueve", 19}, {"veinte", 20}, {"veinticinco", 25}, {"treinta", 30}, {"cuarenta", 40}, {"cincuenta", 50}, {"sesenta", 60}, {"setenta", 70},
        {"ochenta", 80}, {"noventa", 90}, {"cien", 100}, {"ciento", 100}, {"doscientos", 200}};
    return m;
}

struct Parser {
    std::vector<Tok> t;
    ParsedRequest out;
    BeatRequest& r;
    const BeatRequest* prev;

    // Lo que se ha visto (para decidir si es nueva, otra o un cambio).
    bool acoustic = false;   // "una balada acústica"
    bool genreSeen = false, another = false, similar = false, convert = false, anyChange = false, whole = false;
    bool changeMelody = false, changeDrums = false, changeBass = false, changeChords = false, changeSound = false, changeForm = false;
    bool moodSeen = false, soundSeen = false, tempoSeen = false;
    double tempoFactor = 1.0;
    int shift = 0;
    std::string genreSaid;            // con que palabras se ha dicho el genero
    std::vector<Sound> gone, come;    // los instrumentos que se quitan y los que se ponen, en orden
    std::vector<SectionKind> listed;  // las partes que se nombran, en orden
    std::vector<PhrasePart> marks;    // de que habla cada trozo, para los botones de la ventana
    std::vector<Part> about;          // de quién se está hablando: «la batería, más agresiva» no cambia lo demás
    std::string aboutName;            // y cómo se dice
    bool aboutShe = false, tight = false;   // en femenino; con «solo» delante, hasta el final de la frase no cambia nada más
    std::vector<Part> keep;                 // «cambia todo menos la batería»: lo que se queda como está
    bool others = false;                    // y se ha pedido cambiar lo demás, sin decir cómo
    int sense = 0;                    // -1 detrás de «sin», 1 detrás de «con»
    std::vector<Part> again, touched; // las que se escriben otra vez por su cuenta, y las que han cambiado de carácter en esta frase

    explicit Parser(const std::string& text, const BeatRequest* p) : t(tokenize(text)), r(out.request), prev(p) {}

    size_t size() const { return t.size(); }
    bool is(size_t i, const char* w) const { return i < t.size() && t[i].n == w; }
    bool any(size_t i, std::initializer_list<const char*> ws) const {
        return i < t.size() && std::any_of(ws.begin(), ws.end(), [&](const char* w) { return t[i].n == w; });
    }
    void use(size_t a, size_t n) {
        for (size_t k = a; k < a + n && k < t.size(); ++k) t[k].used = true;
    }
    size_t mark(size_t i, size_t n, Facet f, int value = 0, bool on = true) {
        if (n && i + n <= t.size()) marks.push_back({f, value, on, t[i].at, t[i + n - 1].at + t[i + n - 1].len - t[i].at});
        return n;
    }
    void say(const std::string& s) {
        if (std::find(out.understood.begin(), out.understood.end(), s) == out.understood.end()) out.understood.push_back(s);
    }
    void warn(const std::string& s) {
        if (std::find(out.warnings.begin(), out.warnings.end(), s) == out.warnings.end()) out.warnings.push_back(s);
    }

    // Numero con cifras o en palabras ("ciento cuarenta"). Devuelve cuantas palabras ocupa.
    size_t number(size_t i, double& v) const {
        if (i >= t.size()) return 0;
        if (parseNumber(t[i].n, v)) return 1;
        const auto& m = numberWords();
        auto it = m.find(t[i].n);
        if (it == m.end()) return 0;
        double x = it->second;
        size_t n = 1;
        if (x == 100 && t[i].n == "ciento" && i + 1 < t.size()) {
            auto b = m.find(t[i + 1].n);
            if (b != m.end() && b->second < 100) {
                x += b->second;
                ++n;
            }
        }
        const int tens = int(x) % 100;
        if (tens >= 30 && tens % 10 == 0 && is(i + n, "y") && i + n + 1 < t.size()) {
            auto u = m.find(t[i + n + 1].n);
            if (u != m.end() && u->second < 10) {
                x += u->second;
                n += 2;
            }
        }
        v = x;
        return n;
    }

    size_t tempo(size_t i);
    size_t duration(size_t i);
    size_t keyAt(size_t i);
    size_t progression(size_t i);
    size_t era(size_t i);
    size_t artist(size_t i);
    size_t genre(size_t i);
    size_t swap(size_t i);
    size_t fatter(size_t i);
    size_t mood(size_t i, int how);
    size_t sound(size_t i, int polarity);
    size_t section(size_t i, int polarity);
    size_t looseTempo(size_t i);
    size_t relative(size_t i);
    size_t change(size_t i);
    size_t howMany(size_t i);
    size_t filler(size_t i) const;
    // Una parte o un instrumento, por su nombre.
    struct Named {
        size_t at = 0, n = 0;             // n: palabras que ocupa. 0: ahí no hay ninguno
        std::vector<Part> parts;
        std::vector<Sound> sounds;
        std::string name;                 // "batería"
        bool she = false, many = false;
    };
    Named named(size_t i) const;
    std::vector<Part> playing(Sound s) const;   // quién toca ese instrumento en la que hay
    struct Place {
        SectionKind kind = SectionKind::Verse;
        int nth = 0;
    };
    size_t place(size_t i, Place& out) const;
    size_t places(size_t i, std::vector<Place>& out) const;
    void spots();
    void putSpot(BeatSpot::Who who, const std::vector<Named>& who_, const std::vector<Place>& where, bool elsewhere);
    void wake(const std::vector<Part>& parts, const std::vector<Sound>& sounds, const Place* where);
    BeatTouch& touchOf(Part p);
    bool stillAbout(size_t i) const;
    void onlyAbout();
    void onlyThese();
    void unplug(bool bare);
    void exceptAbout();
    size_t character(size_t i, size_t (Parser::*read)(size_t));
    size_t plainMood(size_t i) { return mood(i, sense < 0 && i > 0 && !t[i - 1].stop ? -1 : 0); }   // "sin piano, triste": detras de una coma ya no se quita nada
    size_t manner(size_t i);
    size_t talkOf(size_t i);
    void run();
    void takeOver();
    template <class F>
    void leaveSeats(F which);
    void finish(uint32_t seed);
};

struct Phrase {
    const char* words;  // separadas por espacios
    int value;
};
// La frase mas larga de la tabla que empieza en i. Devuelve cuantas palabras ocupa.
size_t matchTable(const std::vector<Tok>& t, size_t i, const std::vector<Phrase>& table, int& value) {
    size_t best = 0;
    for (const Phrase& p : table) {
        size_t n = 0;
        const char* s = p.words;
        bool ok = true;
        while (*s && ok) {
            const char* e = s;
            while (*e && *e != ' ') ++e;
            ok = i + n < t.size() && t[i + n].n.size() == size_t(e - s) && t[i + n].n.compare(0, std::string::npos, s, size_t(e - s)) == 0;
            // Una frase no salta por encima de una coma.
            if (ok && *e && t[i + n].stop) ok = false;
            ++n;
            s = *e ? e + 1 : e;
        }
        if (ok && n > best) {
            best = n;
            value = p.value;
        }
    }
    return best;
}

std::string decimal(double v) {
    char b[32];
    if (v == double(int(v))) std::snprintf(b, sizeof b, "%d", int(v));
    else std::snprintf(b, sizeof b, "%.1f", v);
    for (char* c = b; *c; ++c)
        if (*c == '.') *c = ',';
    return b;
}
std::string clockText(double sec) {
    char b[32];
    std::snprintf(b, sizeof b, "%d:%02d", int(sec + 0.5) / 60, int(sec + 0.5) % 60);
    return b;
}

// ---- Tempo: "a 140", "140 bpm", "tempo 92,5", "a ciento cuarenta" ----
size_t Parser::tempo(size_t i) {
    size_t k = i;
    bool named = false;
    if (any(k, {"tempo", "bpm", "velocidad"})) {
        named = true;
        ++k;
        if (any(k, {"de", "a", "en"})) ++k;
    } else if (any(k, {"a", "en", "sobre", "unos"})) {
        ++k;
        if (any(k, {"unos", "los", "un", "tempo"})) {
            named = is(k, "tempo");
            ++k;
            if (named && is(k, "de")) ++k;
        }
    }
    double v = 0;
    const size_t n = number(k, v);
    if (!n) return 0;
    const size_t e = k + n;
    const bool unit = any(e, {"bpm", "bpms", "pulsos", "beats", "ppm"});
    // Un numero suelto solo es un tempo si lo parece y no lleva otra unidad detras.
    if (!unit && !named && k == i) return 0;
    if (!unit && any(e, {"minuto", "minutos", "min", "segundos", "segundo", "seg", "s", "compases", "compas", "partes", "tono", "tonos", "semitonos", "acordes"})) return 0;
    if (!unit && !named && (v < 45 || v > 220)) return 0;
    size_t len = e - i + (unit ? 1 : 0);
    if (unit && is(e + 1, "por") && is(e + 2, "minuto")) len += 2;
    if (v < 40 || v > 240) {
        warn("Un tempo de " + decimal(v) + " BPM se sale de lo que se puede tocar (40 a 240). Se usa el más cercano.");
        v = std::clamp(v, 40.0, 240.0);
    }
    r.bpm = v;
    r.fixedBpm = anyChange = tempoSeen = true;
    say("Tempo: " + decimal(v) + " BPM");
    return len;
}
// "trap 140 en fa menor": un numero suelto que parece un tempo lo es, si no se ha dicho otro.
size_t Parser::looseTempo(size_t i) {
    double v = 0;
    const size_t n = tempoSeen ? 0 : number(i, v);
    if (!n || v < 60 || v > 200) return 0;
    r.bpm = v;
    r.fixedBpm = anyChange = tempoSeen = true;
    say("Tempo: " + decimal(v) + " BPM");
    return n;
}

// ---- Duracion: "dos minutos y medio", "2:30", "90 segundos", "16 compases" ----
size_t Parser::duration(size_t i) {
    size_t k = i;
    if (any(k, {"de", "dure", "durar", "duracion", "que"})) {
        while (any(k, {"que", "dure", "duracion", "de", "durar"})) ++k;
    }
    auto done = [&](double sec, size_t end) {
        r.seconds = std::clamp(sec, 8.0, 600.0);
        r.bars = 0;
        anyChange = true;
        if (sec > 600) warn("Diez minutos es lo máximo: se queda en 10:00.");
        say("Duración: " + clockText(r.seconds));
        return end - i;
    };
    if (k < t.size() && t[k].n.find(':') != std::string::npos) {
        int m = 0, s = 0;
        if (std::sscanf(t[k].n.c_str(), "%d:%d", &m, &s) == 2 && s < 60) {
            size_t e = k + 1;
            if (any(e, {"min", "minutos", "m"})) ++e;
            return done(m * 60.0 + s, e);
        }
    }
    if (is(k, "medio") && is(k + 1, "minuto")) return done(30, k + 2);
    if (is(k, "minuto") && is(k + 1, "y") && any(k + 2, {"medio", "pico"})) return done(90, k + 3);
    double v = 0;
    const size_t n = number(k, v);
    if (!n) return 0;
    size_t e = k + n;
    bool half = false;
    if (is(e, "y") && any(e + 1, {"medio", "media"}) && any(e + 2, {"minuto", "minutos"})) {  // "dos y medio minutos"
        half = true;
        e += 2;
    }
    if (any(e, {"minuto", "minutos", "min", "mins", "m", "minutitos"})) {
        ++e;
        double sec = v * 60 + (half ? 30 : 0);
        if (is(e, "y") && any(e + 1, {"medio", "media"})) {
            sec += 30;
            e += 2;
        } else {
            size_t q = e;
            if (any(q, {"y", "con"})) ++q;
            double s = 0;
            const size_t ns = number(q, s);
            if (ns && any(q + ns, {"segundos", "segundo", "seg", "s"})) {
                sec += s;
                e = q + ns + 1;
            }
        }
        return done(sec, e);
    }
    if (any(e, {"segundos", "segundo", "seg", "segs", "s"})) return done(v, e + 1);
    if (any(e, {"compases", "compas"})) {
        r.bars = std::clamp(int(v + 0.5), 2, 400);
        r.seconds = 0;
        anyChange = true;
        say("Duración: " + std::to_string(r.bars) + " compases");
        return e + 1 - i;
    }
    return 0;
}

// ---- Tonalidad: "en fa menor", "en do sostenido menor", "en Am", "tono de sol" ----
size_t Parser::keyAt(size_t i) {
    size_t k = i;
    bool named = false;
    if (any(k, {"en", "tono", "tonalidad"})) {
        named = t[k].n != "en";
        ++k;
        while (any(k, {"tono", "tonalidad", "de", "clave", "la", "el"}) && !(is(k, "la") && !any(k + 1, {"tonalidad", "clave", "de"}))) {
            named = named || any(k, {"tono", "tonalidad", "clave"});
            ++k;
        }
    }
    if (k >= t.size()) return 0;
    static const std::map<std::string, int> es = {{"do", 0}, {"re", 2}, {"mi", 4}, {"fa", 5}, {"sol", 7}, {"la", 9}, {"si", 11}};
    static const std::map<std::string, int> en = {{"c", 0}, {"d", 2}, {"e", 4}, {"f", 5}, {"g", 7}, {"a", 9}, {"b", 11}};
    std::string w = t[k].n;
    int pc = -1, mode = 0;
    bool spanish = false, english = false;
    auto strip = [&](const std::string& s) {
        std::string x = s;
        int acc = 0;
        if (!x.empty() && x.back() == 'm' && x.size() > 1 && x != "m") {  // "lam", "am", "f#m"
            const std::string y = x.substr(0, x.size() - 1);
            const std::string z = !y.empty() && y.back() == '#' ? y.substr(0, y.size() - 1) : y;
            if (es.count(z) || en.count(z) || (z.size() > 1 && z.back() == 'b' && (es.count(z.substr(0, z.size() - 1)) || en.count(z.substr(0, z.size() - 1))))) {
                mode = 2;
                x = y;
            }
        }
        if (!x.empty() && x.back() == '#') {
            acc = 1;
            x.pop_back();
        } else if (x.size() > 1 && x.back() == 'b' && x != "b") {
            const std::string y = x.substr(0, x.size() - 1);
            if (es.count(y) || en.count(y)) {
                acc = -1;
                x = y;
            }
        }
        if (auto a = es.find(x); a != es.end()) {
            pc = a->second + acc;
            spanish = true;
        } else if (auto b = en.find(x); b != en.end()) {
            pc = b->second + acc;
            english = true;
        }
        if (acc) named = true;
    };
    strip(w);
    if (pc < 0 && pc > -2 && !spanish && !english) return 0;
    if (!spanish && !english) return 0;
    size_t e = k + 1;
    if (any(e, {"sostenido", "#"})) {
        ++pc;
        ++e;
        named = true;
    } else if (any(e, {"bemol", "b"})) {
        --pc;
        ++e;
        named = true;
    }
    if (any(e, {"menor", "minor", "min", "m"})) {
        mode = 2;
        ++e;
    } else if (any(e, {"mayor", "major", "maj"})) {
        mode = 1;
        ++e;
    }
    // "en la intro", "en mi estilo", "a e i": sin modo ni alteracion hay que ir con cuidado.
    const bool sure = named || mode != 0;
    if (!sure) {
        if (english || k == i) return 0;
        if ((w == "la" || w == "mi" || w == "si") && !t[k].stop) return 0;
    }
    if (k == i && mode == 0) return 0;
    if (k == i && english && w.size() == 1 && !any(k + 1, {"menor", "mayor", "minor", "major", "sostenido", "bemol"})) return 0;
    r.key = ((pc % 12) + 12) % 12;
    r.fixedKey = true;
    if (mode) {
        r.mode = mode;
        r.fixedMode = true;
    }
    anyChange = true;
    const std::string full = keyText(r.key, mode == 2 ? pitch::Scale::Minor : pitch::Scale::Major);
    say("Tonalidad: " + (mode ? full : full.substr(0, full.find(' '))));
    return e - i;
}

// ---- Acordes escritos: "con los acordes Am F C G", "progresion i VI III VII" ----
size_t Parser::progression(size_t i) {
    if (!any(i, {"acordes", "progresion"})) return 0;
    size_t k = i + 1;
    if (any(k, {"de", "son", "en"})) ++k;
    std::string text, best;
    size_t end = 0;
    for (size_t q = k; q < t.size() && q < k + 16; ++q) {
        text += (text.empty() ? "" : " ") + t[q].raw;
        std::vector<Chord> ch;
        std::string err;
        if (!compose::parseProgression(text, r.key >= 0 ? r.key : 0, r.mode == 1 ? pitch::Scale::Major : pitch::Scale::Minor, ch, err)) break;
        if (ch.size() >= 2) {
            best = text;
            end = q + 1;
        }
    }
    if (!end) return 0;
    r.progression = best;
    changeChords = anyChange = true;
    say("Acordes: " + best);
    return end - i;
}

// ---- Epoca ----
size_t Parser::era(size_t i) {
    static const std::vector<Phrase> table = {
        {"de los 2000", 2000}, {"los 2000", 2000}, {"de los dosmiles", 2000}, {"de los dos mil", 2000}, {"dosmilero", 2000}, {"2000s", 2000}, {"de los 2010", 2010},
        {"de los 90", 1990}, {"de los noventa", 1990}, {"los 90", 1990}, {"noventero", 1990}, {"noventera", 1990}, {"90s", 1990}, {"de los 80", 1980},
        {"de los ochenta", 1980}, {"los 80", 1980}, {"ochentero", 1980}, {"ochentera", 1980}, {"80s", 1980}, {"vieja escuela", 1995}, {"de la vieja escuela", 1995},
        {"old school", 1995}, {"clasico", 2001}, {"clasica", 2001}, {"de antes", 2001}, {"de toda la vida", 2001}, {"antiguo", 2001}, {"viejo", 2001}, {"playero", 2001},
        {"actual", 2024}, {"moderno", 2024}, {"moderna", 2024}, {"nuevo", 2024}, {"de ahora", 2024}, {"de hoy", 2024}, {"de los de ahora", 2024}, {"de esta epoca", 2024}};
    int y = 0;
    const size_t n = matchTable(t, i, table, y);
    if (!n) return 0;
    r.year = y;
    anyChange = true;
    say(y >= 2020 ? "Época: actual" : (y == 2001 || y == 1995 ? "Época: clásica" : "Época: años " + std::to_string(y)));
    return n;
}

// ---- Generos ----
// En la calle son uno solo: el perreo es un reguetón, el drill un trap, el dembow el ritmo del reguetón, y casi todo eso es rap. De dos así manda el que
// dice más, y no hay nada que avisar. Genre::Count: son dos de verdad.
Genre oneOfTwo(Genre a, const std::string& saidA, Genre b, const std::string& saidB) {
    using enum Genre;
    const auto broad = [](const std::string& s) { return s == "rap" || s == "rapero" || s == "hip hop" || s == "hiphop"; };
    const auto rapped = [](Genre g) { return g == Trap || g == Drill || g == LoFi; };
    const auto island = [](const std::string& s) { return s == "dembow dominicano" || s == "teteo"; };
    const auto both = [&](Genre x, Genre y) { return (a == x && b == y) || (a == y && b == x); };
    if (broad(saidA) && rapped(b)) return b;
    if (broad(saidB) && rapped(a)) return a;
    if (saidB == "perrear" && a != Reggaeton) return a;   // «un dembow para perrear» dice para qué, no de qué
    if (both(Reggaeton, Perreo)) return Perreo;
    if (both(Trap, Drill)) return Drill;
    if (both(Trap, RnB)) return RnB;
    if (both(Trap, Corrido)) return Corrido;
    if (both(Pop, Ballad)) return Ballad;
    if (both(Reggaeton, Pop)) return Reggaeton;
    if (both(Perreo, Pop)) return Perreo;
    if (both(Reggaeton, Dembow) || both(Perreo, Dembow)) return island(saidA) || island(saidB) ? Dembow : both(Reggaeton, Dembow) ? Reggaeton : a;
    return Count;
}
size_t Parser::genre(size_t i) {
    using enum Genre;
    static const std::vector<Phrase> table = {
        {"trap", int(Trap)}, {"trap latino", int(Trap)}, {"trapero", int(Trap)}, {"trapera", int(Trap)}, {"trapeo", int(Trap)}, {"latin trap", int(Trap)}, {"plugg", int(Trap)}, {"pluggnb", int(Trap)}, {"rage", int(Trap)},
        {"reggaeton", int(Reggaeton)}, {"regueton", int(Reggaeton)}, {"reggeton", int(Reggaeton)}, {"regaeton", int(Reggaeton)}, {"reguetton", int(Reggaeton)},
        {"regeton", int(Reggaeton)}, {"reggaton", int(Reggaeton)}, {"regeaton", int(Reggaeton)}, {"reguaeton", int(Reggaeton)}, {"regaton", int(Reggaeton)}, {"reggetton", int(Reggaeton)},
        {"reggaetton", int(Reggaeton)}, {"reguetonero", int(Reggaeton)}, {"reggaetonero", int(Reggaeton)}, {"reggaeton clasico", int(Reggaeton)}, {"reggaeton viejo", int(Reggaeton)},
        {"perreo", int(Perreo)}, {"perrear", int(Perreo)}, {"perreito", int(Perreo)}, {"neoperreo", int(Perreo)}, {"bellaqueo", int(Perreo)}, {"bellakeo", int(Perreo)},
        {"reggaeton actual", int(Perreo)}, {"reggaeton moderno", int(Perreo)}, {"reggaeton nuevo", int(Perreo)}, {"reggaeton de ahora", int(Perreo)}, {"regueton actual", int(Perreo)},
        {"regueton moderno", int(Perreo)}, {"regueton nuevo", int(Perreo)}, {"regueton de ahora", int(Perreo)}, {"reggaeton de hoy", int(Perreo)}, {"perreo clasico", int(Reggaeton)},
        {"dembow", int(Dembow)}, {"dembow dominicano", int(Dembow)}, {"denbow", int(Dembow)}, {"dembo", int(Dembow)}, {"denbo", int(Dembow)}, {"teteo", int(Dembow)},
        {"drill", int(Drill)}, {"dril", int(Drill)}, {"uk drill", int(Drill)}, {"ny drill", int(Drill)}, {"drill latino", int(Drill)}, {"drill uk", int(Drill)},
        {"boom bap", int(BoomBap)}, {"boombap", int(BoomBap)}, {"boom", int(BoomBap)}, {"bum bap", int(BoomBap)}, {"hip hop", int(BoomBap)}, {"hiphop", int(BoomBap)}, {"rap", int(BoomBap)}, {"rapero", int(BoomBap)},
        {"r&b", int(RnB)}, {"rnb", int(RnB)}, {"r and b", int(RnB)}, {"r n b", int(RnB)}, {"r y b", int(RnB)}, {"rhythm and blues", int(RnB)}, {"rb", int(RnB)}, {"neo soul", int(RnB)}, {"neosoul", int(RnB)}, {"soul", int(RnB)}, {"trapsoul", int(RnB)}, {"trap soul", int(RnB)},
        {"afrobeat", int(Afrobeat)}, {"afrobeats", int(Afrobeat)}, {"afro beat", int(Afrobeat)}, {"afro beats", int(Afrobeat)}, {"afro", int(Afrobeat)}, {"afropop", int(Afrobeat)},
        {"corrido", int(Corrido)}, {"corridos", int(Corrido)}, {"corridos tumbados", int(Corrido)}, {"corrido tumbado", int(Corrido)}, {"tumbado", int(Corrido)}, {"tumbados", int(Corrido)},
        {"corrido belico", int(Corrido)}, {"corridos belicos", int(Corrido)}, {"belico", int(Corrido)}, {"belicos", int(Corrido)}, {"sierreno", int(Corrido)}, {"regional mexicano", int(Corrido)}, {"norteno", int(Corrido)},
        {"house", int(House)}, {"afro house", int(House)}, {"deep house", int(House)}, {"tech house", int(House)}, {"musica house", int(House)},
        {"pop", int(Pop)}, {"synthpop", int(Pop)}, {"synth pop", int(Pop)}, {"pop latino", int(Pop)}, {"dance pop", int(Pop)}, {"popero", int(Pop)},
        {"lofi", int(LoFi)}, {"lo fi", int(LoFi)}, {"low fi", int(LoFi)}, {"lofi hip hop", int(LoFi)}, {"lo fi hip hop", int(LoFi)}, {"chillhop", int(LoFi)},
        {"balada", int(Ballad)}, {"baladas", int(Ballad)}, {"baladon", int(Ballad)}, {"power ballad", int(Ballad)}, {"balada pop", int(Ballad)}};
    int g = 0;
    size_t n = matchTable(t, i, table, g);
    if (n) {
        std::string said;
        for (size_t k = i; k < i + n; ++k) said += (k > i ? " " : "") + t[k].n;
        if (genreSeen && r.genre != Genre(g)) {
            if (const Genre one = oneOfTwo(r.genre, genreSaid, Genre(g), said); one != Genre::Count) {
                if (said == "perrear" && r.mood == Mood::None && one != Perreo) r.mood = Mood::Party;
                if (one != r.genre) r.genre = one, genreSaid = said;
                return mark(i, n, Facet::Genre, g);
            }
            // Dos generos en la misma frase ("reggaeton con toque de trap"): manda el primero.
            warn(std::string("Has pedido dos géneros. Se hace en ") + genreName(r.genre) + "; mezclar dos todavía no se puede.");
            return mark(i, n, Facet::Genre, g);
        }
        r.genre = Genre(g);
        genreSaid = said;
        genreSeen = true;
        if (n >= 2 && (is(i + n - 1, "clasico") || is(i + n - 1, "viejo"))) r.year = 2001;
        if (is(i, "plugg") || is(i, "pluggnb")) r.mood = Mood::Dreamy;
        if (is(i, "rage")) r.mood = Mood::Aggressive;
        if (is(i, "belico") || is(i, "belicos") || is(i + 1, "belico") || is(i + 1, "belicos")) r.mood = Mood::Aggressive;
        return mark(i, n, Facet::Genre, g);
    }
    // Los que aun no se saben hacer: se dice y se usa el mas cercano.
    struct Near {
        const char* words;
        const char* name;
        Genre to;
        Mood mood;
    };
    static const std::vector<Near> near = {
        {"phonk", "phonk", Trap, Mood::Dark}, {"bachata", "bachata", Reggaeton, Mood::Romantic}, {"salsa", "salsa", Afrobeat, Mood::Party}, {"cumbia", "cumbia", Reggaeton, Mood::Happy},
        {"merengue", "merengue", Dembow, Mood::Party}, {"dancehall", "dancehall", Afrobeat, Mood::Party}, {"reggae", "reggae", Afrobeat, Mood::Chill}, {"amapiano", "amapiano", Afrobeat, Mood::Chill},
        {"techno", "techno", House, Mood::Dark}, {"tecno", "techno", House, Mood::Dark}, {"edm", "EDM", House, Mood::Epic}, {"electronica", "electrónica", House, Mood::None}, {"dance", "dance", House, Mood::Party},
        {"disco", "disco", House, Mood::Party}, {"trance", "trance", House, Mood::Epic}, {"dubstep", "dubstep", Trap, Mood::Aggressive}, {"jersey club", "jersey club", House, Mood::Party},
        {"funk", "funk", Pop, Mood::Party}, {"funk brasileno", "funk brasileño", Dembow, Mood::Party}, {"rock", "rock", Pop, Mood::Epic}, {"metal", "metal", Pop, Mood::Aggressive}, {"punk", "punk", Pop, Mood::Aggressive},
        {"indie", "indie", Pop, Mood::Dreamy}, {"jazz", "jazz", BoomBap, Mood::Chill}, {"blues", "blues", RnB, Mood::Sad}, {"gospel", "góspel", RnB, Mood::Epic}, {"country", "country", Ballad, Mood::Happy},
        {"flamenco", "flamenco", Reggaeton, Mood::Romantic}, {"flamenquito", "flamenco", Reggaeton, Mood::Romantic}, {"rumba", "rumba", Reggaeton, Mood::Happy}, {"ranchera", "ranchera", Corrido, Mood::Romantic}, {"banda", "banda", Corrido, Mood::Party},
        {"mariachi", "mariachi", Corrido, Mood::Romantic}, {"bolero", "bolero", Ballad, Mood::Romantic}, {"k pop", "k-pop", Pop, Mood::Party}, {"kpop", "k-pop", Pop, Mood::Party}, {"hyperpop", "hyperpop", Pop, Mood::Party},
        {"grime", "grime", Drill, Mood::Aggressive}, {"drum and bass", "drum and bass", House, Mood::Aggressive}, {"dnb", "drum and bass", House, Mood::Aggressive}, {"clasica", "música clásica", Ballad, Mood::Epic}};
    std::vector<Phrase> nt;
    for (size_t k = 0; k < near.size(); ++k) nt.push_back({near[k].words, int(k)});
    int k = 0;
    // "la disco" es la discoteca y "mi disco" un album; el genero es "disco" a secas.
    if (is(i, "disco") && i > 0 && any(i - 1, {"la", "una", "mi", "nuestro", "el", "del", "un"})) return 0;
    // "clasica" solo es un genero si se dice "musica clasica" (si no, es la epoca).
    n = matchTable(t, i, nt, k);
    if (!n || (std::string(near[size_t(k)].words) == "clasica" && !(i > 0 && is(i - 1, "musica")))) return 0;
    const Near& x = near[size_t(k)];
    if (genreSeen) {
        warn(std::string("No sé hacer ") + x.name + " todavía; se queda en " + genreName(r.genre) + ".");
        return mark(i, n, Facet::Genre, int(x.to));
    }
    r.genre = x.to;
    if (r.mood == Mood::None) r.mood = x.mood;
    if (std::string(x.words) == "phonk") r.want.push_back(Sound::Cowbell);
    genreSeen = true;
    warn(std::string("No sé hacer ") + x.name + " todavía. Se ha hecho lo más parecido: " + genreName(x.to) + ".");
    return mark(i, n, Facet::Genre, int(x.to));
}

// ---- Artistas: solo se usa el genero y el ambiente ----
size_t Parser::artist(size_t i) {
    using enum Genre;
    struct Who {
        const char* words;
        const char* name;
        Genre g;
        Mood m;
    };
    static const std::vector<Who> who = {
        {"bad bunny", "Bad Bunny", Perreo, Mood::Dark}, {"anuel", "Anuel AA", Trap, Mood::Dark}, {"anuel aa", "Anuel AA", Trap, Mood::Dark}, {"feid", "Feid", Perreo, Mood::Romantic}, {"karol g", "Karol G", Perreo, Mood::Party},
        {"rauw alejandro", "Rauw Alejandro", Perreo, Mood::Party}, {"rauw", "Rauw Alejandro", Perreo, Mood::Party}, {"daddy yankee", "Daddy Yankee", Reggaeton, Mood::Party}, {"don omar", "Don Omar", Reggaeton, Mood::Dark},
        {"wisin y yandel", "Wisin y Yandel", Reggaeton, Mood::Party}, {"tego calderon", "Tego Calderón", Reggaeton, Mood::Chill}, {"tito el bambino", "Tito El Bambino", Reggaeton, Mood::Romantic}, {"plan b", "Plan B", Reggaeton, Mood::Party},
        {"zion y lennox", "Zion y Lennox", Reggaeton, Mood::Romantic}, {"ivy queen", "Ivy Queen", Reggaeton, Mood::Party}, {"hector el father", "Héctor el Father", Reggaeton, Mood::Aggressive}, {"quevedo", "Quevedo", Perreo, Mood::Sad},
        {"bizarrap", "Bizarrap", House, Mood::Party}, {"biza", "Bizarrap", House, Mood::Party}, {"mora", "Mora", Perreo, Mood::Dreamy}, {"ozuna", "Ozuna", Perreo, Mood::Romantic}, {"j balvin", "J Balvin", Perreo, Mood::Party},
        {"maluma", "Maluma", Perreo, Mood::Romantic}, {"nicky jam", "Nicky Jam", Reggaeton, Mood::Romantic}, {"eladio carrion", "Eladio Carrión", Trap, Mood::Dark}, {"eladio", "Eladio Carrión", Trap, Mood::Dark}, {"myke towers", "Myke Towers", Trap, Mood::Dark},
        {"arcangel", "Arcángel", Reggaeton, Mood::Dark}, {"duki", "Duki", Trap, Mood::Epic}, {"ysy a", "YSY A", Trap, Mood::Dark}, {"travis scott", "Travis Scott", Trap, Mood::Dark}, {"travis", "Travis Scott", Trap, Mood::Dark}, {"drake", "Drake", Trap, Mood::Chill}, {"future", "Future", Trap, Mood::Dark},
        {"21 savage", "21 Savage", Trap, Mood::Dark}, {"metro boomin", "Metro Boomin", Trap, Mood::Dark}, {"juice wrld", "Juice WRLD", Trap, Mood::Sad}, {"playboi carti", "Playboi Carti", Trap, Mood::Aggressive}, {"lil baby", "Lil Baby", Trap, Mood::Dark},
        {"kendrick lamar", "Kendrick Lamar", BoomBap, Mood::Aggressive}, {"kendrick", "Kendrick Lamar", BoomBap, Mood::Aggressive}, {"eminem", "Eminem", BoomBap, Mood::Aggressive}, {"50 cent", "50 Cent", BoomBap, Mood::Aggressive}, {"tupac", "2Pac", BoomBap, Mood::Chill},
        {"2pac", "2Pac", BoomBap, Mood::Chill}, {"biggie", "The Notorious B.I.G.", BoomBap, Mood::Chill}, {"nas", "Nas", BoomBap, Mood::Dark}, {"mobb deep", "Mobb Deep", BoomBap, Mood::Dark}, {"wu tang", "Wu-Tang Clan", BoomBap, Mood::Dark}, {"j dilla", "J Dilla", LoFi, Mood::Chill},
        {"nujabes", "Nujabes", LoFi, Mood::Dreamy}, {"canserbero", "Canserbero", BoomBap, Mood::Dark}, {"nach", "Nach", BoomBap, Mood::Sad}, {"kase o", "Kase.O", BoomBap, Mood::Chill}, {"sfdk", "SFDK", BoomBap, Mood::Aggressive}, {"residente", "Residente", BoomBap, Mood::Aggressive},
        {"natos y waor", "Natos y Waor", BoomBap, Mood::Dark}, {"cruz cafune", "Cruz Cafuné", Trap, Mood::Chill}, {"saiko", "Saiko", Perreo, Mood::Romantic}, {"omar montes", "Omar Montes", Reggaeton, Mood::Party}, {"morad", "Morad", Drill, Mood::Dark}, {"beny jr", "Beny Jr", Drill, Mood::Dark},
        {"central cee", "Central Cee", Drill, Mood::Dark}, {"pop smoke", "Pop Smoke", Drill, Mood::Aggressive}, {"headie one", "Headie One", Drill, Mood::Dark}, {"el alfa", "El Alfa", Dembow, Mood::Party}, {"rochy rd", "Rochy RD", Dembow, Mood::Aggressive}, {"tokischa", "Tokischa", Dembow, Mood::Party},
        {"peso pluma", "Peso Pluma", Corrido, Mood::Aggressive}, {"natanael cano", "Natanael Cano", Corrido, Mood::Aggressive}, {"natanael", "Natanael Cano", Corrido, Mood::Aggressive}, {"junior h", "Junior H", Corrido, Mood::Sad}, {"fuerza regida", "Fuerza Regida", Corrido, Mood::Aggressive},
        {"ivan cornejo", "Iván Cornejo", Corrido, Mood::Sad}, {"xavi", "Xavi", Corrido, Mood::Romantic}, {"eslabon armado", "Eslabón Armado", Corrido, Mood::Romantic}, {"burna boy", "Burna Boy", Afrobeat, Mood::Party}, {"wizkid", "Wizkid", Afrobeat, Mood::Chill}, {"rema", "Rema", Afrobeat, Mood::Dreamy},
        {"tems", "Tems", Afrobeat, Mood::Chill}, {"the weeknd", "The Weeknd", Pop, Mood::Dreamy}, {"weeknd", "The Weeknd", Pop, Mood::Dreamy}, {"sza", "SZA", RnB, Mood::Dreamy}, {"frank ocean", "Frank Ocean", RnB, Mood::Sad}, {"bryson tiller", "Bryson Tiller", RnB, Mood::Dark},
        {"brent faiyaz", "Brent Faiyaz", RnB, Mood::Dark}, {"billie eilish", "Billie Eilish", Pop, Mood::Dark}, {"dua lipa", "Dua Lipa", Pop, Mood::Party}, {"taylor swift", "Taylor Swift", Pop, Mood::Happy}, {"ed sheeran", "Ed Sheeran", Pop, Mood::Romantic}, {"adele", "Adele", Ballad, Mood::Sad},
        {"rosalia", "Rosalía", Perreo, Mood::Dark}, {"c tangana", "C. Tangana", Reggaeton, Mood::Romantic}, {"aitana", "Aitana", Pop, Mood::Party}, {"pablo alboran", "Pablo Alborán", Ballad, Mood::Romantic}, {"alejandro sanz", "Alejandro Sanz", Ballad, Mood::Romantic},
        {"romeo santos", "Romeo Santos", Reggaeton, Mood::Romantic}, {"aventura", "Aventura", Reggaeton, Mood::Romantic}, {"david guetta", "David Guetta", House, Mood::Party}, {"calvin harris", "Calvin Harris", House, Mood::Happy}, {"avicii", "Avicii", House, Mood::Epic}, {"martin garrix", "Martin Garrix", House, Mood::Epic},
        {"jhayco", "Jhayco", Perreo, Mood::Dark}, {"jhay cortez", "Jhayco", Perreo, Mood::Dark}, {"chencho corleone", "Chencho Corleone", Reggaeton, Mood::Romantic}, {"sech", "Sech", Perreo, Mood::Sad}, {"lunay", "Lunay", Perreo, Mood::Happy}, {"trueno", "Trueno", BoomBap, Mood::Aggressive},
        {"nicki nicole", "Nicki Nicole", RnB, Mood::Romantic}, {"cazzu", "Cazzu", Trap, Mood::Dark}, {"khea", "KHEA", Trap, Mood::Sad}, {"paulo londra", "Paulo Londra", Trap, Mood::Happy}, {"michael jackson", "Michael Jackson", Pop, Mood::Party}, {"yan block", "Yan Block", Perreo, Mood::Dark},
        {"dei v", "Dei V", Perreo, Mood::Dark}, {"young miko", "Young Miko", Trap, Mood::Chill}, {"alvaro diaz", "Álvaro Díaz", Perreo, Mood::Dreamy}, {"kidd keo", "Kidd Keo", Trap, Mood::Aggressive}, {"yung beef", "Yung Beef", Trap, Mood::Dark}, {"dellafuente", "Dellafuente", Reggaeton, Mood::Sad}};
    static const std::vector<Phrase> table = [] {
        std::vector<Phrase> v;
        for (size_t k = 0; k < who.size(); ++k) v.push_back({who[k].words, int(k)});
        return v;
    }();
    int k = 0;
    const size_t n = matchTable(t, i, table, k);
    if (!n) return 0;
    const Who& w = who[size_t(k)];
    // "aventura", "future", "nas"... tambien son palabras normales: hace falta que se diga "tipo", "estilo", "como"...
    static const std::vector<std::string> common = {"future", "mora", "nas", "aventura", "eladio", "trueno", "xavi", "rema", "plan b", "nach", "natanael", "biza"};
    const bool plain = std::find(common.begin(), common.end(), std::string(w.words)) != common.end();
    bool said = false;
    for (size_t b = i; b > 0 && b + 4 > i; --b)
        if (any(b - 1, {"tipo", "estilo", "como", "rollo", "plan", "onda", "vibra", "a", "type", "suene", "parecido", "de"})) said = true;
    if (plain && !said) return 0;
    if (!genreSeen) {
        r.genre = w.g;
        genreSeen = true;
    }
    if (r.mood == Mood::None) r.mood = w.m;
    warn(std::string("Has nombrado a ") + w.name + ": se usa solo el género y el ambiente (" + genreName(r.genre) + (r.mood == Mood::None ? "" : std::string(", ") + moodName(r.mood)) +
         "). La melodía y los sonidos son nuevos: nunca se copia una canción ni la voz de nadie.");
    return mark(i, n, Facet::Artist);
}

// ---- Ambientes ----
size_t Parser::mood(size_t i, int how) {
    using enum Mood;
    static const std::vector<Phrase> table = {
        {"oscuro", int(Dark)}, {"oscura", int(Dark)}, {"oscuros", int(Dark)}, {"oscuras", int(Dark)}, {"siniestro", int(Dark)}, {"siniestra", int(Dark)}, {"tenebroso", int(Dark)}, {"tenebrosa", int(Dark)}, {"misterioso", int(Dark)}, {"misteriosa", int(Dark)},
        {"malote", int(Dark)}, {"callejero", int(Dark)}, {"callejera", int(Dark)}, {"de calle", int(Dark)}, {"de la calle", int(Dark)}, {"de barrio", int(Dark)}, {"maleante", int(Dark)}, {"maleanteo", int(Dark)}, {"nocturno", int(Dark)}, {"nocturna", int(Dark)}, {"tenso", int(Dark)}, {"tensa", int(Dark)}, {"de miedo", int(Dark)}, {"frio", int(Dark)}, {"fria", int(Dark)}, {"sucio", int(Dark)}, {"sucia", int(Dark)},
        {"triste", int(Sad)}, {"tristes", int(Sad)}, {"tristona", int(Sad)}, {"tristeza", int(Sad)}, {"melancolico", int(Sad)}, {"melancolica", int(Sad)}, {"depre", int(Sad)}, {"depresivo", int(Sad)}, {"depresiva", int(Sad)}, {"nostalgico", int(Sad)}, {"nostalgica", int(Sad)},
        {"de desamor", int(Sad)}, {"desamor", int(Sad)}, {"dolido", int(Sad)}, {"para llorar", int(Sad)}, {"sentimental", int(Sad)}, {"emotivo", int(Sad)}, {"emotiva", int(Sad)}, {"emocional", int(Sad)}, {"sad", int(Sad)},
        {"romantico", int(Romantic)}, {"romantica", int(Romantic)}, {"romanticos", int(Romantic)}, {"romanticas", int(Romantic)}, {"romanticon", int(Romantic)}, {"romanticona", int(Romantic)}, {"de amor", int(Romantic)}, {"amor", int(Romantic)}, {"enamorado", int(Romantic)}, {"sensual", int(Romantic)}, {"sexy", int(Romantic)}, {"bonito", int(Romantic)}, {"bonita", int(Romantic)}, {"dulce", int(Romantic)},
        {"alegre", int(Happy)}, {"alegres", int(Happy)}, {"feliz", int(Happy)}, {"animado", int(Happy)}, {"animada", int(Happy)}, {"positivo", int(Happy)}, {"positiva", int(Happy)}, {"veraniego", int(Happy)}, {"veraniega", int(Happy)}, {"de verano", int(Happy)}, {"verano", int(Happy)}, {"luminoso", int(Happy)}, {"luminosa", int(Happy)}, {"divertido", int(Happy)}, {"divertida", int(Happy)},
        {"agresivo", int(Aggressive)}, {"agresiva", int(Aggressive)}, {"agresivos", int(Aggressive)}, {"agresivas", int(Aggressive)}, {"duros", int(Aggressive)}, {"duras", int(Aggressive)}, {"duro", int(Aggressive)}, {"dura", int(Aggressive)}, {"canero", int(Aggressive)}, {"canera", int(Aggressive)}, {"violento", int(Aggressive)}, {"violenta", int(Aggressive)}, {"rabioso", int(Aggressive)}, {"guerrero", int(Aggressive)}, {"guerrera", int(Aggressive)}, {"heavy", int(Aggressive)}, {"de guerra", int(Aggressive)}, {"bestia", int(Aggressive)},
        {"gimnasio", int(Aggressive)}, {"gym", int(Aggressive)}, {"tranquilo", int(Chill)}, {"tranquila", int(Chill)}, {"tranquilos", int(Chill)}, {"tranquilas", int(Chill)}, {"suaves", int(Chill)}, {"tranquilito", int(Chill)}, {"relajado", int(Chill)}, {"relajada", int(Chill)}, {"relajante", int(Chill)}, {"calmado", int(Chill)}, {"calmada", int(Chill)}, {"chill", int(Chill)}, {"chilling", int(Chill)}, {"suave", int(Chill)}, {"suavecito", int(Chill)}, {"suavecita", int(Chill)}, {"para estudiar", int(Chill)},
        {"epico", int(Epic)}, {"epica", int(Epic)}, {"grandioso", int(Epic)}, {"cinematico", int(Epic)}, {"cinematica", int(Epic)}, {"cinematografico", int(Epic)}, {"de pelicula", int(Epic)}, {"de cine", int(Epic)}, {"triunfal", int(Epic)}, {"heroico", int(Epic)}, {"majestuoso", int(Epic)},
        {"fiesta", int(Party)}, {"de fiesta", int(Party)}, {"fiestero", int(Party)}, {"fiestera", int(Party)}, {"discoteca", int(Party)}, {"disco", int(Party)}, {"de discoteca", int(Party)}, {"para discoteca", int(Party)}, {"para la discoteca", int(Party)}, {"bailable", int(Party)}, {"para bailar", int(Party)}, {"club", int(Party)}, {"rumbero", int(Party)}, {"movido", int(Party)}, {"movida", int(Party)},
        {"sonador", int(Dreamy)}, {"sonadora", int(Dreamy)}, {"etereo", int(Dreamy)}, {"eterea", int(Dreamy)}, {"espacial", int(Dreamy)}, {"atmosferico", int(Dreamy)}, {"atmosferica", int(Dreamy)}, {"magico", int(Dreamy)}, {"magica", int(Dreamy)}, {"ambiental", int(Dreamy)}, {"flotante", int(Dreamy)}, {"psicodelico", int(Dreamy)}, {"onirico", int(Dreamy)}};
    if (is(i, "disco") && !(i > 0 && any(i - 1, {"la", "una"}))) return 0;
    int m = 0;
    const size_t n = matchTable(t, i, table, m);
    if (!n) return 0;
    const Mood x = Mood(m);
    if (how < 0) {  // "menos triste", "sin que sea triste"
        if (r.mood == x) r.mood = Mood::None;
        if (r.mood2 == x) r.mood2 = Mood::None;
        if (x == Dark || x == Sad) r.bright = std::min(2, r.bright + 1);
        if (x == Aggressive || x == Epic || x == Party) r.energy = std::max(-2, r.energy - 1);
        anyChange = moodSeen = true;
        say(std::string("Menos ") + moodName(x));
        return mark(i, n, Facet::Mood, m, false);
    }
    if (!moodSeen) {
        r.mood = x;
        r.mood2 = Mood::None;
    } else if (r.mood != x) {
        r.mood2 = x;
    }
    if (how > 0 && (x == Aggressive || x == Epic || x == Party)) r.energy = std::min(2, r.energy + 1);
    if (how > 0 && (x == Chill || x == Sad)) r.energy = std::max(-2, r.energy - 1);
    if (how > 0 && x == Dark) r.bright = std::max(-2, r.bright - 1);
    moodSeen = anyChange = true;
    return mark(i, n, Facet::Mood, m);
}

// ---- Instrumentos ----
const std::vector<Phrase>& soundWords() {
    using enum Sound;
    static const std::vector<Phrase> table = {
        {"campana", int(Bell)}, {"campanas", int(Bell)}, {"campanita", int(Bell)}, {"campanitas", int(Bell)}, {"bells", int(Bell)}, {"bell", int(Bell)}, {"caja de musica", int(MusicBox)}, {"cajita de musica", int(MusicBox)}, {"celesta", int(Celesta)},
        {"piano", int(Piano)}, {"pianos", int(Piano)}, {"pianito", int(Piano)}, {"piano electrico", int(ElectricPiano)}, {"pianos electricos", int(ElectricPiano)}, {"rhodes", int(ElectricPiano)}, {"teclado", int(ElectricPiano)}, {"teclados", int(ElectricPiano)}, {"teclas", int(ElectricPiano)}, {"wurlitzer", int(ElectricPiano)},
        {"organo", int(Organ)}, {"hammond", int(Organ)}, {"marimba", int(Marimba)}, {"marimbas", int(Marimba)}, {"kalimba", int(Kalimba)}, {"vibrafono", int(Vibes)}, {"steel drum", int(SteelDrum)}, {"steel drums", int(SteelDrum)}, {"steelpan", int(SteelDrum)}, {"tambor metalico", int(SteelDrum)},
        {"guitarra", int(NylonGuitar)}, {"guitarras", int(NylonGuitar)}, {"guitarrita", int(NylonGuitar)}, {"guitarra espanola", int(NylonGuitar)}, {"guitarra de nailon", int(NylonGuitar)}, {"guitarra nailon", int(NylonGuitar)}, {"guitarra clasica", int(NylonGuitar)}, {"guitarra flamenca", int(NylonGuitar)},
        {"guitarra acustica", int(SteelGuitar)}, {"guitarras acusticas", int(SteelGuitar)}, {"guitarra electrica", int(ElectricGuitar)}, {"guitarras electricas", int(ElectricGuitar)}, {"requinto", int(Requinto)}, {"requintos", int(Requinto)}, {"docerola", int(TwelveString)}, {"doce cuerdas", int(TwelveString)}, {"bajo sexto", int(BajoSexto)}, {"bajo quinto", int(BajoSexto)}, {"arpa", int(Harp)},
        {"cuerdas", int(Strings)}, {"cuerda", int(Strings)}, {"violin", int(Strings)}, {"violines", int(Strings)}, {"orquesta", int(Strings)}, {"chelo", int(Strings)}, {"pizzicato", int(Pizzicato)}, {"pizzicatos", int(Pizzicato)}, {"cuerdas pulsadas", int(Pizzicato)},
        {"coro", int(Choir)}, {"coros", int(Choir)}, {"voces", int(Voices)}, {"voces suaves", int(Voices)}, {"voces de fondo", int(Voices)}, {"vocales", int(Voices)}, {"pad", int(Pad)}, {"pads", int(Pad)}, {"colchon", int(Pad)}, {"colchones", int(Pad)}, {"atmosfera", int(Pad)}, {"atmosferas", int(Pad)},
        {"flauta", int(Flute)}, {"flautas", int(Flute)}, {"flautita", int(Flute)}, {"flauta de pan", int(PanFlute)}, {"flauta andina", int(PanFlute)}, {"zampona", int(PanFlute)}, {"silbido", int(Whistle)}, {"silbidos", int(Whistle)}, {"trompeta", int(Trumpet)}, {"trompetas", int(Trumpet)}, {"metales", int(Trumpet)}, {"vientos", int(Trumpet)},
        {"trombon", int(Trombone)}, {"trombones", int(Trombone)}, {"charcheta", int(Charcheta)}, {"charchetas", int(Charcheta)}, {"tuba", int(Tuba)}, {"acordeon", int(Accordion)}, {"acordeones", int(Accordion)},
        {"sinte", int(SynthLead)}, {"sintes", int(SynthLead)}, {"sintetizador", int(SynthLead)}, {"sintetizadores", int(SynthLead)}, {"synth", int(SynthLead)}, {"synths", int(SynthLead)}, {"lead", int(SynthLead)}, {"pluck", int(Pluck)}, {"plucks", int(Pluck)}, {"pulsado", int(Pluck)}, {"pulsados", int(Pluck)}, {"supersierra", int(SuperSaw)}, {"supersaw", int(SuperSaw)}, {"supersaws", int(SuperSaw)},
        {"808", int(Bass808)}, {"808s", int(Bass808)}, {"un 808", int(Bass808)}, {"ocho cero ocho", int(Bass808)}, {"sub", int(SubBass)}, {"subgrave", int(SubBass)}, {"subgraves", int(SubBass)}, {"subbajo", int(SubBass)}, {"bajo sintetico", int(SynthBass)}, {"bajo de sinte", int(SynthBass)}, {"bajo electrico", int(ElectricBass)}, {"bajo de verdad", int(ElectricBass)},
        {"contrabajo", int(DoubleBass)}, {"tololoche", int(Tololoche)}, {"log drum", int(LogDrum)}, {"log drums", int(LogDrum)}, {"reese", int(Reese)}, {"congas", int(Congas)}, {"conga", int(Congas)}, {"tumbadoras", int(Congas)}, {"bongo", int(Bongos)}, {"bongos", int(Bongos)}, {"timbal", int(Timbales)}, {"timbales", int(Timbales)},
        {"guira", int(Guira)}, {"guiro", int(Guira)}, {"shaker", int(Shaker)}, {"shakers", int(Shaker)}, {"maracas", int(Shaker)}, {"pandereta", int(Tambourine)}, {"panderetas", int(Tambourine)}, {"cencerro", int(Cowbell)}, {"cencerros", int(Cowbell)}, {"cowbell", int(Cowbell)}, {"cowbells", int(Cowbell)}, {"palmas", int(Claps)}, {"claps", int(Claps)}, {"clap", int(Claps)},
        {"chasquidos", int(Snaps)}, {"chasquido", int(Snaps)}, {"snaps", int(Snaps)}, {"aro", int(Rim)}, {"rim", int(Rim)}, {"rimshot", int(Rim)}, {"toms", int(Toms)}, {"tom", int(Toms)}, {"charles abierto", int(OpenHats)}, {"hi hat abierto", int(OpenHats)}, {"open hat", int(OpenHats)}, {"open hats", int(OpenHats)},
        {"bocina", int(AirHorn)}, {"bocinas", int(AirHorn)}, {"airhorn", int(AirHorn)}, {"sirena", int(Siren)}, {"sirenas", int(Siren)}, {"vinilo", int(Vinyl)}, {"ruido de vinilo", int(Vinyl)}, {"lluvia", int(Rain)}, {"sonido de lluvia", int(Rain)}, {"subidas", int(Risers)}, {"risers", int(Risers)}, {"efectos", int(Risers)}, {"transiciones", int(Risers)}};
    return table;
}
size_t Parser::sound(size_t i, int polarity) {
    using enum Sound;
    int s = 0;
    const size_t n = matchTable(t, i, soundWords(), s);
    if (!n) {
        // Instrumentos que se piden a menudo y no hay: se dice cual falta y que se pone en su lugar.
        static const std::vector<Phrase> none = {{"saxofon", 0}, {"saxo", 0}, {"saxofones", 0}, {"saxos", 0}, {"clarinete", 1}, {"ukelele", 2}, {"banjo", 3}, {"armonica", 4}, {"gaita", 5}, {"sitar", 6}, {"bandoneon", 7}, {"cajon", 8}, {"tabla", 9}, {"guitarra distorsionada", 10}, {"guitarras distorsionadas", 10}, {"cuatro", 11}, {"bandurria", 12}, {"theremin", 13}};
        static const char* const names[] = {"saxofón", "clarinete", "ukelele", "banjo", "armónica", "gaita", "sitar", "bandoneón", "cajón", "tabla", "guitarra distorsionada", "cuatro", "bandurria", "theremín"};
        const size_t m = matchTable(t, i, none, s);
        if (!m || polarity == 0) return 0;
        if (polarity > 0) warn(std::string("No hay ") + names[s] + " entre los instrumentos: la instrumental sale sin él.");
        return m;
    }
    const Sound x = Sound(s);
    auto erase = [](std::vector<Sound>& v, Sound y) { std::erase(v, y); };
    auto add = [](std::vector<Sound>& v, Sound y) {
        if (std::find(v.begin(), v.end(), y) == v.end()) v.push_back(y);
    };
    if (polarity < 0) {
        add(r.avoid, x);
        erase(r.want, x);
        gone.push_back(x);
        say(std::string("Sin ") + soundName(x));
    } else {
        add(r.want, x);
        erase(r.avoid, x);
        come.push_back(x);
        if (is(i, "metales") || is(i, "vientos")) add(r.want, Trombone);
        say(std::string("Con ") + soundName(x));
    }
    soundSeen = anyChange = true;
    return mark(i, n, Facet::Sound, s, polarity >= 0);
}

// ---- "Cambia el piano por una guitarra", "guitarra en vez de piano" ----
size_t Parser::swap(size_t i) {
    int from = 0, to = 0;
    size_t a = 0, b = 0, k = i;
    const auto skip = [&] { while (any(k, {"el", "la", "los", "las", "un", "una", "unos", "unas", "ese", "esa", "pon", "ponle", "mete", "metele", "con"})) ++k; };
    const auto look = [&](int& s) {
        skip();
        const size_t at = k;
        k += matchTable(t, k, soundWords(), s);
        return k > at ? at : size_t(-1);
    };
    const auto instead = [&](size_t q) { return any(q, {"en"}) && any(q + 1, {"vez", "lugar"}) && any(q + 2, {"de", "del"}) ? size_t(3) : size_t(0); };
    const auto done = [&] {
        sound(a, -1);
        sound(b, 1);
        return k - i;
    };
    if (any(i, {"cambia", "cambiame", "cambiale", "sustituye", "reemplaza", "quita", "quitale"})) {
        ++k;
        // «Cambia la caja por unas palmas»: el golpe del dos y del cuatro, con otro sonido.
        const size_t was = k;
        skip();
        if (any(k, {"caja", "cajas", "snare", "snares", "redoblante", "tarola"}) && is(k + 1, "por")) {
            k += 2;
            if ((b = look(to)) != size_t(-1) && (Sound(to) == Sound::Claps || Sound(to) == Sound::Snaps || Sound(to) == Sound::Rim)) return sound(b, 1), changeDrums = true, k - i;
        }
        k = was;
        if ((a = look(from)) == size_t(-1) || !is(k, "por")) return 0;
        ++k;
        return (b = look(to)) == size_t(-1) ? 0 : done();
    }
    if (const size_t n = instead(i)) {
        k = i + n;
        return (a = look(from)) == size_t(-1) || (b = look(to)) == size_t(-1) ? 0 : done();
    }
    if ((b = look(to)) == size_t(-1) || !instead(k)) return 0;
    k += instead(k);
    return (a = look(from)) == size_t(-1) ? 0 : done();
}

// ---- "Con un bajo mas gordo", "que el 808 pegue mas", "mas pegada en los bajos": el que hay, con mas cuerpo ----
size_t Parser::fatter(size_t i) {
    const auto article = [&](size_t k) { return any(k, {"el", "la", "los", "las", "un", "una", "unos", "unas", "mi", "su", "ese", "este", "al", "del"}) ? size_t(1) : size_t(0); };
    const auto noun = [&](size_t k) -> size_t {
        if (any(k, {"bajo", "bajos"}) && any(k + 1, {"sexto", "quinto"})) return 0;   // es una guitarra
        if (any(k, {"bajo", "bajos"}) && any(k + 1, {"electrico", "electricos", "sintetico", "sinteticos"})) return 2;
        if (is(k, "linea") && is(k + 1, "de") && is(k + 2, "bajo")) return 3;
        return any(k, {"bajo", "bajos", "808", "808s", "grave", "graves", "sub", "subs", "subgrave", "subgraves", "subbajo"}) ? 1 : 0;
    };
    const auto fat = [&](size_t k) { return any(k, {"gordo", "gorda", "gordos", "gordas", "gordito", "gordote", "grueso", "gruesos", "pesado", "pesados", "profundo", "profundos", "hondo", "hondos", "contundente", "contundentes", "potente", "potentes", "fuerte", "fuertes"}); };
    const auto big = [&](size_t k) { return fat(k) || any(k, {"duro", "duros", "grande", "grandes", "alto", "altos", "presente", "presentes", "marcado", "marcados", "lleno", "llenos", "sucio", "sucios", "roto", "rotos", "saturado", "saturados", "bestia", "cuerpo", "peso", "pegada", "fuerza", "potencia", "presencia", "grosor", "volumen", "golpe", "punch"}); };
    const auto thin = [&](size_t k) { return any(k, {"suave", "suaves", "fino", "finos", "flojo", "flojos", "discreto", "discretos", "bajito", "bajitos", "flaco", "delgado"}); };
    const auto force = [&](size_t k) { return any(k, {"cuerpo", "peso", "pegada", "fuerza", "potencia", "presencia", "grosor", "volumen", "golpe", "punch"}); };
    const auto acts = [&](size_t k) {
        return any(k, {"pegue", "peguen", "pega", "pegan", "suene", "suenen", "retumbe", "retumben", "golpee", "golpeen", "empuje", "empujen", "vibre", "vibren", "tiemble", "tiemblen", "truene", "truenen", "oiga", "oigan", "note", "noten", "escuche", "escuchen", "tenga", "tengan", "sea", "sean", "vaya", "vayan", "este", "esten"});
    };
    int sign = 0, step = 1;
    const auto degree = [&](size_t k) {   // "mucho mas", "un poco mas", "mas"
        size_t n = 0;
        int much = 1;
        if (any(k, {"mucho", "bastante"})) n = 1, much = 2;
        else if (is(k, "un") && any(k + 1, {"poco", "poquito", "pelin"})) n = 2;
        else if (is(k, "algo")) n = 1;
        if (!any(k + n, {"mas", "menos"})) return size_t(0);
        sign = is(k + n, "mas") ? 1 : -1, step = much;
        return n + 1;
    };
    size_t k = i, name = 0;
    bool found = false;
    if (any(k, {"engorda", "engordale", "engordame", "refuerza", "potencia", "aumenta", "resalta", "destaca", "infla"})) {
        ++k, k += article(k);
        if (!noun(k)) return 0;
        name = k, k += noun(k), sign = 1, found = true;
    } else if (const size_t d = degree(k); d && force(k + d)) {   // "mas pegada en el 808"
        k += d + 1;
        if (any(k, {"a", "en", "de", "para"})) ++k;
        k += article(k);
        if (!noun(k)) return 0;
        name = k, k += noun(k), found = true;
    } else {
        if (is(k, "que")) ++k;
        if (is(k, "se")) ++k;
        if (acts(k) && degree(k + 1)) {   // "que pegue mas el bajo", "que se oiga mas fuerte el 808"
            k += 1 + degree(k + 1);
            if (big(k)) ++k;
            k += article(k);
            if (!noun(k)) return 0;
            name = k, k += noun(k), found = true;
        } else {
            k += article(k);
            if (!noun(k)) return 0;
            name = k, k += noun(k);
            if (t[k - 1].stop) return 0;
            if (any(k, {"que", "con"})) ++k;
            if (is(k, "se")) ++k;
            if (acts(k)) {   // "que el 808 pegue mas", "el bajo que retumbe"
                const bool shakes = any(k, {"retumbe", "retumben", "tiemble", "tiemblen", "truene", "truenen", "empuje", "empujen"});
                ++k;
                if (const size_t n = degree(k)) k += n, found = true;
                else sign = 1, found = shakes;
                if (found && (big(k) || thin(k))) sign = thin(k) ? -sign : sign, ++k;
            } else if (const size_t n = degree(k); n && (big(k + n) || thin(k + n))) {   // "808 mas gordo"
                k += n;
                sign = thin(k) ? -sign : sign, ++k, found = true;
            } else if (any(k, {"bien", "muy", "super"}) && fat(k + 1)) {
                k += 2, sign = 1, found = true;
            } else if (fat(k)) {   // "con un bajo gordo"
                ++k, sign = 1, found = true;
            }
        }
    }
    if (!found) return 0;
    if (!prev && any(name, {"808", "808s"})) sound(name, 1);   // en una nueva se elige; en la que hay, «el 808» es su bajo
    r.bass = std::clamp(r.bass + sign * step, -2, 2);
    if (sign > 0) r.noBass = false;
    anyChange = true;
    say(sign > 0 ? "Bajo más gordo" : "Bajo más suave");
    return k - i;
}

// ---- Partes de la cancion ----
const std::vector<Phrase>& sectionWords() {
    using enum SectionKind;
    static const std::vector<Phrase> table = {
        {"intro", int(Intro)}, {"introduccion", int(Intro)}, {"entrada", int(Intro)}, {"verso", int(Verse)}, {"versos", int(Verse)}, {"estrofa", int(Verse)}, {"estrofas", int(Verse)}, {"preestribillo", int(PreChorus)}, {"pre estribillo", int(PreChorus)}, {"precoro", int(PreChorus)}, {"pre", int(PreChorus)},
        {"estribillo", int(Chorus)}, {"estribillos", int(Chorus)}, {"coro", int(Chorus)}, {"drop", int(Chorus)}, {"hook", int(Chorus)}, {"puente", int(Bridge)}, {"bridge", int(Bridge)}, {"final", int(Outro)}, {"outro", int(Outro)}, {"cierre", int(Outro)}};
    return table;
}
size_t Parser::section(size_t i, int polarity) {
    int s = 0;
    const size_t n = matchTable(t, i, sectionWords(), s);
    if (!n) return 0;
    const SectionKind k = SectionKind(s);
    // «Con más energía en el estribillo», «la batería de los versos»: dice dónde, no que se añada. Eso no se sabe hacer: que se diga.
    if (polarity == 0 && listed.empty() && i > 0) {
        const bool article = any(i - 1, {"el", "la", "los", "las"});
        const size_t b = i - (article ? 1 : 0);
        if ((b > 0 && any(b - 1, {"en", "del", "de"}) && (article || is(b - 1, "del"))) || is(b, "del")) return 0;
    }
    // "coro" es estribillo si se habla de partes y voces de coro si se piden instrumentos.
    if (is(i, "coro") && listed.empty()) {
        size_t next = i + 1;
        if (any(next, {"y", "e"})) ++next;
        int other = 0;
        if (polarity < 0 || !matchTable(t, next, sectionWords(), other)) return 0;
    }
    if (is(i, "pre") && listed.empty()) return 0;
    if (polarity < 0) {
        r.dropSections.push_back(k);
        std::erase(r.addSections, k);
        anyChange = true;
        say(std::string("Sin ") + sectionName(k));
        return n;
    }
    listed.push_back(k);  // una lista entera o una suelta: se decide al final
    return n;
}

// ---- De quién se habla ----
Parser::Named Parser::named(size_t i) const {
    using enum Part;
    struct Word {
        const char* words;
        std::vector<Part> parts;
        const char* name;
        bool she = false, many = false;
    };
    static const std::vector<Word> words = {
        {"bateria", {Kick, Snare, Hats, Perc}, "batería", true}, {"baterias", {Kick, Snare, Hats, Perc}, "batería", true}, {"drums", {Kick, Snare, Hats, Perc}, "batería", true}, {"ritmo", {Kick, Snare, Hats, Perc}, "batería", true},
        {"percusion", {Perc}, "percusión", true}, {"percusiones", {Perc}, "percusión", true}, {"bombo", {Kick}, "bombo"}, {"bombos", {Kick}, "bombo"}, {"kick", {Kick}, "bombo"},
        {"caja", {Snare}, "caja", true}, {"cajas", {Snare}, "caja", true}, {"snare", {Snare}, "caja", true}, {"redoblante", {Snare}, "caja", true},
        {"charles", {Hats}, "charles"}, {"hats", {Hats}, "charles"}, {"hi hat", {Hats}, "charles"}, {"hi hats", {Hats}, "charles"}, {"hihat", {Hats}, "charles"}, {"hihats", {Hats}, "charles"}, {"platillos", {Hats}, "charles"},
        {"bajo", {Bass}, "bajo"}, {"bajos", {Bass}, "bajo"}, {"linea de bajo", {Bass}, "bajo"}, {"graves", {Bass}, "bajo"}, {"808", {Bass}, "bajo"}, {"808s", {Bass}, "bajo"},
        {"melodia", {Lead, Counter}, "melodía", true}, {"melodias", {Lead, Counter}, "melodía", true}, {"contramelodia", {Counter}, "contramelodía", true},
        {"acordes", {Chords, Pad, Arp}, "acordes", false, true}, {"armonia", {Chords, Pad, Arp}, "acordes", false, true}, {"arpegio", {Arp}, "arpegio"}, {"arpegios", {Arp}, "arpegio"},
        {"colchon", {Pad}, "colchón"}, {"colchones", {Pad}, "colchón"}, {"efectos", {Fx}, "efectos", false, true}, {"transiciones", {Fx}, "transiciones", true, true},
        {"musica", {Chords, Pad, Arp, Lead, Counter}, "música", true}, {"instrumentos", {Chords, Pad, Arp, Lead, Counter}, "música", true}};
    static const std::vector<Phrase> table = [] {
        std::vector<Phrase> v;
        for (size_t k = 0; k < words.size(); ++k) v.push_back({words[k].words, int(k)});
        return v;
    }();
    Named x;
    x.at = i;
    int w = 0, sound = 0;
    const size_t a = matchTable(t, i, table, w), b = matchTable(t, i, soundWords(), sound);
    if (b > a || (b && !a)) {   // «caja de música» no es la caja
        static const std::vector<Sound> she = {Sound::MusicBox, Sound::Celesta, Sound::Marimba, Sound::Kalimba, Sound::NylonGuitar, Sound::SteelGuitar, Sound::ElectricGuitar, Sound::TwelveString, Sound::Flute, Sound::PanFlute, Sound::Trumpet, Sound::Charcheta, Sound::Tuba, Sound::Guira, Sound::Tambourine, Sound::AirHorn, Sound::Siren, Sound::Rain},
                                        many = {Sound::Bell, Sound::Strings, Sound::Voices, Sound::Congas, Sound::Bongos, Sound::Timbales, Sound::Claps, Sound::Snaps, Sound::Toms, Sound::Risers};
        x.n = b;
        x.sounds = {Sound(sound)};
        x.name = soundName(Sound(sound));
        if (x.name.size() > 1 && (unsigned char)x.name[0] == 0xC3) x.name[1] = char((unsigned char)x.name[1] | 0x20u);
        else if (x.name[0] >= 'A' && x.name[0] <= 'Z') x.name[0] = char(x.name[0] + 32);
        x.many = std::find(many.begin(), many.end(), x.sounds[0]) != many.end();
        x.she = std::find(she.begin(), she.end(), x.sounds[0]) != she.end() || (x.many && x.sounds[0] != Sound::Bongos && x.sounds[0] != Sound::Timbales && x.sounds[0] != Sound::Snaps && x.sounds[0] != Sound::Toms);
    } else if (a) {
        x.n = a;
        x.parts = words[size_t(w)].parts;
        x.name = words[size_t(w)].name;
        x.she = words[size_t(w)].she, x.many = words[size_t(w)].many;
    }
    return x;
}
std::vector<Part> Parser::playing(Sound s) const {
    std::vector<Part> v;
    if (!prev || !soundDef(s).presets[0]) return v;
    for (const PartPlan& x : compose(*prev).parts)
        if (x.part != Part::Fx && x.part != Part::Ambience && !x.inDrumBus && sameFamily(s, soundOfPreset(x.preset.c_str()))) v.push_back(x.part);
    return v;
}
BeatTouch& Parser::touchOf(Part p) {
    for (BeatTouch& x : r.touches)
        if (x.part == p) return x;
    r.touches.push_back({p});
    return r.touches.back();
}

// Lo que cambia el carácter («más agresiva», «con menos notas») se lee igual hable de toda la instrumental o de una parte: si es de una parte, se le apunta
// a ella y lo demás se queda como estaba.
size_t Parser::character(size_t i, size_t (Parser::*read)(size_t)) {
    if (about.empty()) return (this->*read)(i);
    const BeatRequest was = r;
    const bool seen = moodSeen;
    const size_t said = out.understood.size();
    r.mood = r.mood2 = Mood::None, r.energy = r.density = r.bass = r.bright = 0;
    moodSeen = false;
    const size_t n = (this->*read)(i);
    BeatTouch d{Part::Kick, r.mood, r.energy, r.density, r.bass, r.bright};
    const bool low = std::find(about.begin(), about.end(), Part::Bass) != about.end();
    r.mood = was.mood, r.mood2 = was.mood2, r.energy = was.energy, r.density = was.density, r.bass = was.bass, r.bright = was.bright;
    moodSeen = seen;
    if (!low) r.bass = std::clamp(r.bass + d.bass, -2, 2), d.bass = 0;   // «con más bajo» es del bajo, se esté hablando de quien se esté hablando
    if (!n || d == BeatTouch{}) return n;
    switch (d.mood) {   // en una sola parte, el ambiente es sobre todo cuánto toca y con qué fuerza
        case Mood::Aggressive: case Mood::Party: d.density = std::max(d.density, 1), d.energy = std::max(d.energy, 1); break;
        case Mood::Epic: d.energy = std::max(d.energy, 1); break;
        case Mood::Sad: case Mood::Chill: d.density = std::min(d.density, -1), d.energy = std::min(d.energy, -1); break;
        case Mood::Romantic: case Mood::Dreamy: d.energy = std::min(d.energy, -1); break;
        case Mood::Dark: d.bright = std::min(d.bright, -1); break;
        case Mood::Happy: d.bright = std::max(d.bright, 1); break;
        default: break;
    }
    if (low && d.energy) d.bass += d.energy;
    for (Part p : about) {
        BeatTouch& x = touchOf(p);
        touched.push_back(p);
        if (d.mood != Mood::None) x.mood = d.mood;
        const auto more = [](int& v, int by) { v = std::clamp(v + by, -2, 2); };
        more(x.energy, d.energy), more(x.density, d.density), more(x.bright, d.bright);
        if (p == Part::Bass) more(x.bass, d.bass);
    }
    std::string how;
    if (d.mood != Mood::None) {
        how = moodName(d.mood);
        if (aboutShe) {
            if (how.size() > 1 && how.back() == 'o') how.back() = 'a';
            else if (how.size() > 2 && how.compare(how.size() - 2, 2, "or") == 0) how += "a";
        }
        how = "más " + how;
        out.understood.resize(said);
    }
    for (size_t k = said; k < out.understood.size(); ++k) {
        std::string x = out.understood[k];
        if (x[0] >= 'A' && x[0] <= 'Z') x[0] = char(x[0] + 32);
        how += (how.empty() ? "" : ", ") + x;
    }
    out.understood.resize(said);
    std::string who = aboutName;
    if ((unsigned char)who[0] < 0x80) who[0] = char(std::toupper((unsigned char)who[0]));
    say((tight && keep.empty() ? "Solo " + aboutName : who) + ": " + how);
    return n;
}
// ¿Sigue hablando de la misma? «..., la quiero más agresiva», «y que suene más dura», «y con menos notas».
bool Parser::stillAbout(size_t i) const {
    if (any(i, {"y", "e"}) && (any(i + 1, {"mas", "menos"}) || (is(i + 1, "con") && any(i + 2, {"mas", "menos"})))) return true;
    if (any(i, {"y", "e", "pero"})) ++i;
    if (any(i, {"la", "lo", "las", "los"}) && any(i + 1, {"quiero", "quisiera", "necesito", "prefiero"})) return true;
    if (is(i, "que") && any(i + 1, {"sea", "sean", "suene", "suenen", "vaya", "vayan", "este", "esten", "pegue", "peguen"})) return true;
    return any(i, {"hazla", "hazlo", "hazlas", "hazlos", "ponla", "ponlo", "ponlas", "ponlos", "dejala", "dejalo"});
}
// «Solo la batería», «solo el piano»: se busca antes de leer nada, porque lo de «más agresiva» puede ir delante.
void Parser::onlyAbout() {
    if (!prev) return;
    for (size_t i = 0; i < t.size(); ++i) {
        if (t[i].used || !any(i, {"solo", "solamente", "unicamente"})) continue;
        size_t k = i + 1;
        while (true) {
            while (any(k, {"la", "el", "las", "los", "al", "a", "en", "de", "con", "un", "una", "y", "e", "ni", "nada", "mas"})) ++k;
            const Named x = named(k);
            if (!x.n) break;
            std::vector<Part> who = x.parts;
            for (Sound s : x.sounds) who = playing(s);
            if (is(k, "percusion")) who = {Part::Kick, Part::Snare, Part::Hats, Part::Perc};
            if (who.empty()) break;
            about.insert(about.end(), who.begin(), who.end());
            aboutName += (aboutName.empty() ? "" : " y ") + x.name;
            aboutShe = x.she;
            tight = true;
            k += x.n;
            if (t[k - 1].stop || !any(k, {"y", "e", "ni"})) break;
        }
    }
}

// «Una balada solo a piano», «trap solo con guitarra y 808», «piano solo», «a guitarra y voz»: una instrumental nueva con esos y nadie más. «Un solo de
// guitarra» es otra cosa, y «que empiece solo con piano» habla de la intro.
void Parser::onlyThese() {
    const auto lone = [&](size_t k) { return any(k, {"solo", "solamente", "unicamente", "exclusivamente", "nomas", "sola", "solos", "solas", "solito", "solita"}); };
    const auto pass = [&](size_t k, std::initializer_list<const char*> l) {
        while (any(k, l)) ++k;
        return k;
    };
    // En un cambio, «solo el piano» a secas es «cambia solo el piano»: tiene que decir que se quede así.
    const std::initializer_list<const char*> keeps = {"sea", "sean", "hazla", "hazlo", "ponla", "ponlo", "dejala", "dejalo", "deja", "dejame", "conviertela", "conviertelo", "pasala", "pasalo", "tocala", "tocalo", "quede", "queden", "suene", "suenen", "toque", "toquen", "version", "quiero", "oiga", "oigan"};
    bool drops = false, changes = false;   // «solo el piano y sin bajo»: sin decir que se cambie nada, también es quedarse con él
    for (size_t k = 0; k < t.size(); ++k) drops = drops || is(k, "sin"), changes = changes || any(k, {"cambia", "cambiame", "cambiale", "otra", "otro", "otras", "otros", "rehaz", "mas", "menos", "varia", "modifica"});
    const auto stays = [&](size_t k) { return !prev || (drops && !changes) || is(k + 1, "a") || (k > 0 && any(k - 1, keeps)) || (any(k + 1, keeps) && !any(k + 1, {"deja", "dejame", "quiero"})); };
    bool voice = false;
    const auto list = [&](size_t k, std::vector<Named>& who) {
        size_t end = k;
        voice = false;
        while (end < t.size()) {
            size_t q = end;
            if (q > k) {
                const bool comma = t[q - 1].stop, more = any(q, {"y", "e", "con"});
                if (!comma && !more) break;
                q += more;
            }
            q = pass(q, {"la", "el", "los", "las", "un", "una", "unos", "unas", "de", "del", "a", "al", "con", "mi"});
            if (any(q, {"voz", "voces"}) && !is(q + 1, "suaves")) {   // la pone quien canta
                voice = true, end = q + 1;
                continue;
            }
            const Named x = named(q);
            if (!x.n || x.name == "música") break;
            who.push_back(x);
            end = q + x.n;
        }
        return end;
    };
    for (size_t i = 0; i < t.size(); ++i) {
        if (t[i].used) continue;
        std::vector<Named> who;
        size_t end = i;
        const bool nothing = is(i, "nada") && is(i + 1, "mas") && !(i > 0 && is(i - 1, "y"));
        if (prev && any(i, {"quita", "quitale", "quitame", "elimina", "borra", "calla", "silencia", "fuera"}) && any(i + 1, {"todo", "toda", "todos", "todas"})) {   // «quita todo menos el piano»
            const size_t k = pass(i + 2, {"lo", "los", "las", "demas", "instrumentos"});
            if (any(k, {"menos", "excepto", "salvo"})) end = list(k + 1, who);
        } else if (lone(i) || nothing || any(i, {"puro", "pura", "puros", "puras"})) {
            if (!stays(i)) continue;
            if (i > 0 && any(i - 1, {"un", "el", "otro", "gran", "buen", "largo", "mini", "algun", "ese", "este", "no"})) continue;
            if (i > 0 && is(i + 1, "de") && any(i - 1, {"con", "y", "mete", "metele", "pon", "ponle", "anade", "lleve", "tenga", "haya"})) continue;   // "con solo de guitarra"
            end = list(pass(i + (nothing ? 2 : 1), {"quiero", "quisiera", "necesito", "que", "suene", "suenen", "lleve", "lleven", "tenga", "tengan", "haya", "toque", "toquen", "se", "oiga", "oigan", "quede", "queden", "sea", "sean", "usa", "usando", "tocada", "tocado", "hecha", "hecho"}), who);
        } else if (named(i).n && !(i > 0 && t[i - 1].used)) {
            end = list(i, who);
            const bool closed = lone(end) && (end + 1 >= t.size() || t[end].stop || !any(end + 1, {"en", "de", "del", "al", "para", "que", "con", "un", "una"}));
            const size_t more = is(end, "y") ? end + 1 : end;
            if (closed && stays(end)) ++end;
            else if (is(more, "nada") && is(more + 1, "mas")) end = more + 2;
            else if (more > end && is(more, "ya") && (more + 1 >= t.size() || t[more].stop)) end = more + 1;
            else if (!(voice && i > 0 && is(i - 1, "a"))) continue;   // "a piano y voz"
        }
        if (who.empty()) continue;
        // ¿De toda, o solo de cómo empieza o cómo acaba?
        size_t a = i;
        std::vector<Place> where;
        for (size_t k = i; k > 0 && i - k < 5 && !t[k - 1].stop && !t[k - 1].used && where.empty(); --k) {
            const bool first = any(k - 1, {"empiece", "empieza", "empezando", "arranque", "arranca", "comience", "comienza"});
            if (first || any(k - 1, {"acabe", "acaba", "termine", "termina"})) where = {Place{first ? SectionKind::Intro : SectionKind::Outro, 0}}, a = k - 1 - (k > 1 && any(k - 2, {"que", "y"}));
        }
        if (const size_t then = is(end, "y") ? end + 1 : end; where.empty() && any(then, {"luego", "despues", "hasta"})) {   // "solo piano y luego entra la batería", "solo piano hasta el estribillo"
            size_t k = pass(then + 1, {"que", "ya", "entra", "entre", "entran", "entren", "viene", "venga", "vienen", "suena", "suene", "la", "el", "los", "las", "todo", "toda", "lo", "demas", "resto", "con", "llegue", "llega"});
            where = {Place{SectionKind::Intro, 0}};
            if (is(then, "hasta") && any(k, {"estribillo", "coro", "hook", "drop"})) where.insert(where.end(), {Place{SectionKind::Verse, 1}, Place{SectionKind::PreChorus, 1}}), ++k;
            for (Named x = named(k); x.n && !t[k - 1].stop; x = named(k)) k = pass(k + x.n, {"y", "e", "la", "el", "los", "las"});
            end = k;
        }
        if (!where.empty()) {
            putSpot(BeatSpot::Only, who, where, false);
            use(a, end - a);
            return;
        }
        size_t from = i;
        while (prev && from > 0 && !t[from - 1].used && any(from - 1, {"deja", "dejame", "que", "sea", "sean", "suene", "suenen", "quede", "queden", "quiero", "toque", "toquen", "oiga", "oigan", "se", "una", "version"})) --from;
        bool drums = false, bass = false, music = false, pieces = false;
        std::string names;
        const size_t before = out.understood.size();
        if (prev && std::all_of(who.begin(), who.end(), [](const Named& x) { return x.sounds.empty(); })) {   // «deja solo la melodía»: las mismas notas, y los demás callados
            for (int k = 0; k < int(SectionKind::Count); ++k) where.push_back({SectionKind(k), 0});
            for (size_t k = 0; k < who.size(); ++k) names += (k == 0 ? "" : k + 1 == who.size() ? " y " : ", ") + who[k].name;
            putSpot(BeatSpot::Only, who, where, false);
            out.understood.resize(before);
            say("Solo " + names);
            use(from, end - from);
            return;
        }
        if (prev) r.want.clear(), r.seats.clear();
        for (size_t k = 0; k < who.size(); ++k) {
            names += (k == 0 ? "" : k + 1 == who.size() ? " y " : ", ") + who[k].name;
            for (Part p : who[k].parts) (p == Part::Bass ? bass : p == Part::Kick || p == Part::Snare || p == Part::Hats || p == Part::Perc ? drums : music) = true;
            if (!who[k].parts.empty()) mark(who[k].at, who[k].n, who[k].parts[0] == Part::Bass ? Facet::Bass : who[k].parts[0] == Part::Kick ? Facet::Drums : who[k].parts[0] == Part::Lead ? Facet::Melody : Facet::Other);
            for (Sound s : who[k].sounds) {
                (!soundDef(s).presets[0] ? pieces : soundDef(s).parts[0] == Part::Bass ? bass : music) = true;
                sound(who[k].at, 1);
            }
        }
        out.understood.resize(before);
        if (prev) come.clear();
        if (drums && !bass && !music && !pieces) continue;   // «solo batería»: se entiende más abajo
        r.only = anyChange = true;
        r.noDrums = !drums, r.noBass = !bass, r.noMelody = !music;
        say("Solo " + names);
        use(from, end - from);
        return;
    }
    // «Una balada acústica», «una versión acústica», «un unplugged». «Guitarra acústica» es un instrumento, y de eso ya se ocupa otro.
    for (size_t i = 0; i < t.size(); ++i)
        if (!t[i].used && any(i, {"acustico", "acustica", "acusticos", "acusticas", "unplugged", "desenchufado", "desenchufada"}) && !(i > 0 && named(i - 1).n)) {
            acoustic = true, use(i, 1);
            for (size_t k = i; k > 0 && !t[k - 1].used && any(k - 1, {"version", "en", "un", "una", "formato"}); --k) use(k - 1, 1);
        }
}

// «Cambia todo menos la batería», «más alegre, menos el bajo»: lo que se pida va para las demás. Con artículo: «menos batería», a secas, es que tenga menos.
void Parser::exceptAbout() {
    if (!prev || tight) return;
    for (size_t i = 1; i < t.size(); ++i) {
        if (t[i].used || !any(i, {"menos", "excepto", "salvo"}) || is(i - 1, "o") || !any(i + 1, {"la", "el", "las", "los"})) continue;
        size_t k = i + 1;
        std::string names;
        while (any(k, {"la", "el", "las", "los"})) {
            const std::string art = is(k, "la") ? "la" : is(k, "el") ? "el" : is(k, "las") ? "las" : "los";
            const Named x = named(++k);
            std::vector<Part> who = x.parts;
            for (Sound s : x.sounds) who = playing(s);
            if (x.n && is(k, "percusion")) who = {Part::Kick, Part::Snare, Part::Hats, Part::Perc};
            if (who.empty()) break;
            keep.insert(keep.end(), who.begin(), who.end());
            names += (names.empty() ? "" : " y ") + art + " " + x.name;
            k += x.n;
            if (t[k - 1].stop || !any(k, {"y", "e", "ni"}) || !any(k + 1, {"la", "el", "las", "los"})) break;
            ++k;
        }
        if (keep.empty()) continue;
        // «quita todo menos la batería» no es cambiar lo demás: que no se haga a medias
        for (size_t q = 0; q < i; ++q)
            if (any(q, {"quita", "quitale", "quitame", "elimina", "borra", "fuera", "sin", "calla", "silencia"}) && any(q + 1, {"todo", "toda", "todos", "todas", "lo"})) {
                out.notUnderstood.push_back(t[q].raw + " " + t[q + 1].raw), use(q, 2), use(i, k - i);
                return keep.clear();
            }
        use(i, k - i);
        for (const PartPlan& x : compose(*prev).parts)
            if (x.part != Part::Fx && x.part != Part::Ambience && std::find(keep.begin(), keep.end(), x.part) == keep.end() && std::find(about.begin(), about.end(), x.part) == about.end()) about.push_back(x.part);
        aboutName = "todo menos " + names, aboutShe = false, tight = true;
        return;
    }
}

// «La batería más agresiva», «más energía en la batería»: sin decir «solo», pero se habla de una. Devuelve lo que ocupa su nombre si va delante; si va
// detrás, ya lo da por leído.
size_t Parser::talkOf(size_t i) {
    if (!prev || tight) return 0;
    const auto take = [&](const Named& x) {
        std::vector<Part> who = x.parts;
        for (Sound s : x.sounds) who = playing(s);
        if (who.empty() || x.name == "música") return false;   // «la música, más triste» es toda
        about = who, aboutName = x.name, aboutShe = x.she;
        return true;
    };
    if (const Named x = named(i); x.n && !t[i + x.n - 1].stop) {
        size_t k = i + x.n;
        while (any(k, {"que", "sea", "sean", "suene", "suenen", "este", "esten", "vaya", "vayan", "un", "poco", "poquito", "pelin", "mucho", "bastante", "algo"})) ++k;
        std::vector<Part> who = x.parts;
        for (Sound s : x.sounds) who = playing(s);
        if (any(k, {"mas", "menos"}) && any(k + 1, {"fuerte", "fuertes"}) && !who.empty() && x.name != "música" && std::find(who.begin(), who.end(), Part::Bass) == who.end()) {
            out.notUnderstood.push_back(t[k + 1].raw);   // «el bombo más fuerte» es volumen: ni se escribe otra vez, ni es más energía en toda la canción
            use(k, 2);
            return 0;
        }
        return any(k, {"mas", "menos"}) && !any(k + 1, {"bajo", "bajos"}) && take(x) ? x.n : 0;
    }
    size_t k = i;
    while (any(k, {"mucho", "bastante", "un", "poco", "poquito", "pelin", "algo"})) ++k;
    if (!any(k, {"mas", "menos"}) || t[k].stop || k + 1 >= t.size() || t[k + 1].stop || named(k + 1).n) return 0;
    k += 2;
    const size_t from = k;
    if (any(k, {"en", "de", "a", "para"})) ++k;
    if (!any(k, {"la", "el", "los", "las"})) return 0;
    if (const Named x = named(++k); x.n && take(x)) use(from, k + x.n - from);
    return 0;
}

// ---- Quién suena en cada parte: "sin bateria en los versos", "el estribillo sin bajo", "solo piano en la intro" ----
size_t Parser::place(size_t i, Place& out) const {
    size_t k = i;
    while (any(k, {"el", "la", "los", "las", "cada", "todos", "todas"})) ++k;
    const auto nthOf = [&](size_t q) {
        static const std::vector<Phrase> order = {{"primer", 1}, {"primero", 1}, {"primera", 1}, {"segundo", 2}, {"segunda", 2}, {"tercer", 3}, {"tercero", 3}, {"tercera", 3}, {"cuarto", 4}, {"cuarta", 4}, {"ultimo", -1}, {"ultima", -1}, {"1", 1}, {"2", 2}, {"3", 3}, {"4", 4}, {"5", 5}, {"6", 6}};
        int v = 0;
        matchTable(t, q, order, v);
        return v;
    };
    out = {};
    if ((out.nth = nthOf(k))) ++k;
    int s = 0;
    size_t n = matchTable(t, k, sectionWords(), s);
    if (!n && any(k, {"principio", "comienzo", "inicio"})) n = 1, s = int(SectionKind::Intro);
    if (!n) return 0;
    out.kind = SectionKind(s);
    k += n;
    if (!out.nth && !t[k - 1].stop && !any(k + 1, {"compases", "minutos", "segundos", "bpm", "db"}))
        if ((out.nth = nthOf(k))) ++k;
    return k - i;
}
// Una o varias seguidas: "en los versos y en el puente". No se lleva la que ya empieza a decir otra cosa: "..., y el estribillo sin bajo".
size_t Parser::places(size_t i, std::vector<Place>& out) const {
    size_t k = i;
    while (true) {
        size_t q = k;
        if (!out.empty()) {
            const bool comma = t[q - 1].stop, more = any(q, {"y", "e", "ni", "o"});
            if (more) ++q;
            if (!comma && !more) break;
        }
        if (any(q, {"en", "de", "del", "al"})) ++q;
        Place x;
        const size_t n = place(q, x);
        if (!n || (!out.empty() && !t[q + n - 1].stop && any(q + n, {"sin", "solo", "con", "solamente", "unicamente"}))) break;
        out.push_back(x);
        k = q + n;
        if (k >= t.size()) break;
    }
    return k - i;
}

namespace {
// "los versos", "el segundo verso", "la intro".
std::string placeName(SectionKind k, int nth) {
    static const char* const one[] = {"la intro", "el verso", "el preestribillo", "el estribillo", "el puente", "el final"};
    static const char* const all[] = {"la intro", "los versos", "los preestribillos", "los estribillos", "el puente", "el final"};
    if (nth == 0) return all[size_t(k)];
    const std::string x = one[size_t(k)];
    const size_t cut = x.find(' ') + 1;
    const bool she = x[1] == 'a';
    const char* const order[] = {"primer", "segundo", "tercer", "cuarto", "quinto", "sexto"};
    std::string how = nth < 0 ? "último" : order[size_t(std::min(nth, 6)) - 1];
    if (she) how = nth < 0 ? "última" : nth == 1 ? "primera" : nth == 3 ? "tercera" : how.substr(0, how.size() - 1) + "a";
    return x.substr(0, cut) + how + " " + x.substr(cut);
}
}  // namespace

// Vuelve a sonar lo que callaba. 'where' vacío: en todas partes.
void Parser::wake(const std::vector<Part>& parts, const std::vector<Sound>& sounds, const Place* where) {
    for (BeatSpot& x : r.spots) {
        if (x.who != BeatSpot::Quiet || (where && (x.where != where->kind || (where->nth && x.nth && x.nth != where->nth)))) continue;
        std::erase_if(x.parts, [&](Part p) { return std::find(parts.begin(), parts.end(), p) != parts.end(); });
        std::erase_if(x.sounds, [&](Sound p) { return std::find(sounds.begin(), sounds.end(), p) != sounds.end(); });
    }
    std::erase_if(r.spots, [](const BeatSpot& x) { return x.parts.empty() && x.sounds.empty(); });
}

// 'elsewhere': calla en todas las demás ("la bateria solo en los estribillos").
void Parser::putSpot(BeatSpot::Who who, const std::vector<Named>& names, const std::vector<Place>& where, bool elsewhere) {
    BeatSpot x;
    std::string list, at;
    for (size_t k = 0; k < names.size(); ++k) {
        x.parts.insert(x.parts.end(), names[k].parts.begin(), names[k].parts.end());
        x.sounds.insert(x.sounds.end(), names[k].sounds.begin(), names[k].sounds.end());
        list += (k == 0 ? "" : who == BeatSpot::Quiet ? " ni " : " y ") + names[k].name;
    }
    for (size_t k = 0; k < where.size(); ++k) at += (k == 0 ? "" : k + 1 == where.size() ? " y en " : ", en ") + placeName(where[k].kind, where[k].nth);
    const auto put = [&](SectionKind kind, int nth, BeatSpot::Who how) {
        BeatSpot y = x;
        y.where = kind, y.nth = nth, y.who = how;
        if (how == BeatSpot::Only) std::erase_if(r.spots, [&](const BeatSpot& z) { return z.where == kind && (nth == 0 || z.nth == nth); });
        std::erase(r.spots, y);
        if (r.spots.size() < 48) r.spots.push_back(std::move(y));
    };
    if (elsewhere) {
        wake(x.parts, x.sounds, nullptr);
        for (int k = 0; k < int(SectionKind::Count); ++k) {
            const auto it = std::find_if(where.begin(), where.end(), [&](const Place& w) { return int(w.kind) == k; });
            if (it == where.end() || it->nth) put(SectionKind(k), 0, BeatSpot::Quiet);
        }
        for (const Place& w : where)
            if (w.nth) put(w.kind, w.nth, BeatSpot::Also);
        say((list.empty() ? "" : std::string(1, char(std::toupper((unsigned char)list[0]))) + list.substr(1)) + " solo en " + at);
    } else {
        for (const Place& w : where) {
            if (who != BeatSpot::Also) {
                put(w.kind, w.nth, who);
                continue;
            }
            // Si callaba porque se pidió, vuelve lo que había; si no tocaba ahí, se le pide que toque.
            const std::vector<BeatSpot> was = r.spots;
            wake(x.parts, x.sounds, &w);
            if (was == r.spots) put(w.kind, w.nth, who);
        }
        say(std::string(who == BeatSpot::Quiet ? "Sin " : who == BeatSpot::Only ? "Solo " : "Con ") + list + " en " + at);
    }
    // El que tiene que sonar y no está en la instrumental, entra.
    if (who != BeatSpot::Quiet || elsewhere)
        for (const Named& n : names)
            for (Sound s : n.sounds)
                if (playing(s).empty()) sound(n.at, 1);
    if (who != BeatSpot::Quiet || elsewhere)
        for (Part p : x.parts) {
            if (p == Part::Kick) r.noDrums = false;
            if (p == Part::Bass) r.noBass = false;
            if (p == Part::Lead) r.noMelody = false;
        }
    if (who != BeatSpot::Quiet) out.named.insert(out.named.end(), x.parts.begin(), x.parts.end());
    anyChange = true;
}

void Parser::spots() {
    const auto articles = [&](size_t k) {
        while (any(k, {"la", "el", "los", "las", "un", "una", "ningun", "ninguna", "nada", "de", "del", "otra", "vez", "a"})) ++k;
        return k;
    };
    // Los que se nombran seguidos: "bateria ni bajo", "bombo, caja y charles".
    const auto list = [&](size_t k, std::vector<Named>& who) {
        size_t end = k;
        while (true) {
            size_t q = end;
            if (!who.empty()) {
                const bool comma = t[q - 1].stop, more = any(q, {"y", "e", "ni"});
                if (more) ++q;
                if (!comma && !more) break;
                if (more && is(q, "sin")) ++q;
            }
            const Named x = named(articles(q));
            if (!x.n) break;
            who.push_back(x);
            end = x.at + x.n;
            if (end >= t.size()) break;
        }
        return end;
    };
    // Qué se pide: sin, solo o con. Devuelve cuántas palabras ocupa.
    const auto wanted = [&](size_t k, BeatSpot::Who& who) -> size_t {
        size_t n = 0;
        while (any(k + n, {"que", "quiero", "deja", "dejame", "dejalo", "dejala", "pon", "ponme", "ponle", "lo", "la"}) && any(k + n + 1, {"solo", "solamente", "unicamente", "sin", "no", "que", "suene", "suenen", "haya"})) ++n;
        if (any(k + n, {"suene", "suenen", "haya"}) && any(k + n + 1, {"solo", "solamente", "unicamente"})) ++n;
        if (any(k + n, {"solo", "solamente", "unicamente"})) {
            who = BeatSpot::Only, ++n;
            while (any(k + n, {"con", "suene", "suenen", "se", "oiga", "oigan", "haya", "este", "esten", "quede", "queden"})) ++n;
            return n;
        }
        who = BeatSpot::Quiet;
        if (any(k + n, {"sin", "quita", "quitale", "quitame", "quitar", "elimina", "fuera", "calla", "callame", "silencia", "silenciame", "mutea"})) return n + 1;
        if (is(k + n, "nada") && is(k + n + 1, "de")) return n + 2;
        if (is(k + n, "no") && any(k + n + 1, {"quiero", "pongas", "metas", "lleve", "lleven", "tenga", "tengan", "haya", "suene", "suenen", "entre", "entren", "toque", "toquen"})) return n + 2;
        who = BeatSpot::Also;
        n = 0;
        if (is(k, "vuelve") && is(k + 1, "a") && any(k + 2, {"poner", "ponerle", "meter", "meterle", "traer"})) return 3;
        if (is(k, "que") && any(k + 1, {"suene", "suenen", "haya", "entre", "entren", "toque", "toquen"})) return 2;
        return any(k, {"con", "pon", "ponle", "ponme", "mete", "metele", "anade", "devuelve", "recupera"}) ? 1 : 0;
    };
    const auto spend = [&](size_t a, size_t b) { use(a, b - a); };
    for (size_t i = 0; i < t.size(); ++i) {
        if (t[i].used) continue;
        std::vector<Named> who;
        std::vector<Place> where;
        BeatSpot::Who how = BeatSpot::Quiet;
        // «Sin batería en los versos», «solo piano en la intro», «quita el bajo del estribillo».
        if (const size_t n = wanted(i, how)) {
            const size_t end = list(i + n, who);
            if (!who.empty() && end < t.size() && !t[end - 1].stop && (any(end, {"en", "al"}) || (how == BeatSpot::Quiet && any(end, {"de", "del"})))) {
                size_t k = end;
                if (is(end, "en") && any(end + 1, {"solo", "solamente"})) ++k;
                if (const size_t m = places(k, where); m && !where.empty()) {
                    putSpot(how, who, where, false);
                    spend(i, k + m);
                    continue;
                }
            }
            who.clear(), where.clear();
        }
        // «La batería solo en los estribillos», «que el bajo no suene en la intro».
        if (!i || !t[i - 1].used) {
            size_t k = i;
            if (is(k, "que")) ++k;
            const size_t from = articles(k);
            if (const Named x = named(from); x.n && (from > i || !x.parts.empty()) && !t[from + x.n - 1].stop) {
                size_t q = from + x.n;
                bool no = false;
                if (is(q, "no")) no = true, ++q;
                while (any(q, {"suene", "suenen", "entre", "entren", "este", "esten", "toque", "toquen", "vaya", "vayan", "haya", "sea", "salga", "salgan"})) ++q;
                const bool lone = any(q, {"solo", "solamente", "unicamente"}) && !no;
                if (lone) ++q;
                if ((lone || no) && any(q, {"en", "al"}))
                    if (const size_t m = places(q, where); m && !where.empty()) {
                        putSpot(BeatSpot::Quiet, {x}, where, lone);
                        spend(i, q + m);
                        continue;
                    }
                where.clear();
            }
        }
        // «El estribillo sin bajo», «en la intro, solo piano».
        size_t k = i;
        const bool in = any(k, {"en", "al"});
        if (in) ++k;
        const bool article = in || any(k, {"el", "la", "los", "las"});
        const size_t m = places(k, where);
        if (!m || where.empty() || (t[k + m - 1].stop && !in)) continue;
        size_t q = k + m;
        while (any(q, {"que", "sea", "sean", "vaya", "vayan", "va", "van", "este", "esten", "quiero", "lo", "la", "los", "las"}) && q + 1 < t.size() && !is(q, "solo") && !(is(q, "que") && any(q + 1, {"no", "suene", "suenen", "haya"}))) ++q;
        const bool only = is(q, "con") && any(q + 1, {"solo", "solamente", "unicamente"});
        const size_t n = only ? 2 : wanted(q, how);
        if (only) how = BeatSpot::Only;
        if (!n || (how == BeatSpot::Also && !in)) continue;   // «con intro con piano» son dos cosas
        const size_t end = list(q + n, who);
        if (who.empty() || (end < t.size() && !t[end - 1].stop && any(end, {"en", "por"}))) continue;
        putSpot(how, who, where, false);
        spend(article ? i : k + m, end);   // «con puente sin batería»: el puente se pide aparte
    }
}

// ---- "mas rapida", "menos bajo", "sube un tono" ----
size_t Parser::relative(size_t i) {
    size_t k = i;
    double amount = 1.0;
    if (any(k, {"mucho", "bastante"})) {
        amount = 2.0;
        ++k;
    } else if (is(k, "un") && any(k + 1, {"poco", "poquito", "pelin"})) {
        amount = 0.5;
        k += 2;
    } else if (any(k, {"algo", "ligeramente"})) {
        amount = 0.5;
        ++k;
    }
    int sign = 0;
    if (is(k, "mas")) sign = 1;
    else if (is(k, "menos")) sign = -1;
    else if (any(k, {"sube", "subele", "subelo", "subela", "bajale", "bajalo", "bajala", "baja"})) {
        // "sube un tono", "baja dos semitonos", "sube el bajo", "baja el tempo"
        const int dir = t[k].n[0] == 's' ? 1 : -1;
        size_t q = k + 1;
        if (is(q, "medio") && is(q + 1, "tono")) {
            shift += dir;
            anyChange = true;
            say(dir > 0 ? "Sube medio tono" : "Baja medio tono");
            return q + 2 - i;
        }
        double v = 0;
        const size_t n = number(q, v);
        if (n && any(q + n, {"tono", "tonos", "semitono", "semitonos"})) {
            const int semis = int(v + 0.5) * (t[q + n].n[0] == 't' ? 2 : 1);
            shift += dir * std::clamp(semis, 0, 12);
            anyChange = true;
            say(std::string(dir > 0 ? "Sube " : "Baja ") + std::to_string(semis) + (semis == 1 ? " semitono" : " semitonos"));
            return q + n + 1 - i;
        }
        while (any(q, {"el", "la", "los", "un", "poco"})) ++q;
        if (any(q, {"bajo", "bajos", "graves", "808", "grave"})) {
            r.bass = std::clamp(r.bass + dir, -2, 2);
            anyChange = true;
            say(dir > 0 ? "Más bajo" : "Menos bajo");
            return q + 1 - i;
        }
        if (any(q, {"tempo", "velocidad", "ritmo", "bpm"})) {
            tempoFactor *= dir > 0 ? 1.08 : 0.92;
            anyChange = true;
            say(dir > 0 ? "Más rápida" : "Más lenta");
            return q + 1 - i;
        }
        if (any(q, {"energia", "intensidad"})) {
            r.energy = std::clamp(r.energy + dir, -2, 2);
            anyChange = true;
            say(dir > 0 ? "Más energía" : "Menos energía");
            return q + 1 - i;
        }
        return 0;
    } else {
        return 0;
    }
    size_t e = k + 1;
    if (any(e, {"de", "en"})) ++e;
    auto done = [&](const char* up, const char* down) {
        anyChange = true;
        say(sign > 0 ? up : down);
        return e + 1 - i;
    };
    const int step = amount >= 2.0 ? 2 : 1;
    if (any(e, {"rapido", "rapida", "acelerado", "acelerada", "rapidita", "rapidito", "velocidad", "ligero", "ligera"})) {
        tempoFactor *= 1.0 + 0.08 * amount * sign;
        return done("Más rápida", "Menos rápida");
    }
    if (any(e, {"lento", "lenta", "despacio", "pausado", "pausada"})) {
        tempoFactor *= 1.0 - 0.08 * amount * sign;
        return done("Más lenta", "Menos lenta");
    }
    if (any(e, {"bajo", "bajos", "grave", "graves", "808", "subgraves", "peso"})) {
        r.bass = std::clamp(r.bass + sign * step, -2, 2);
        r.noBass = false;
        return done("Más bajo", "Menos bajo");
    }
    if (std::find(about.begin(), about.end(), Part::Bass) != about.end() && any(e, {"gordo", "gorda", "grueso", "gruesa", "profundo", "profunda", "hondo", "honda", "contundente", "gordito"})) {
        r.bass = std::clamp(r.bass + sign * step, -2, 2);
        return done("Más gordo", "Menos gordo");
    }
    if (any(e, {"agudo", "agudos", "brillo", "brillante", "claro", "clara", "aire"})) {
        r.bright = std::clamp(r.bright + sign * step, -2, 2);
        return done("Más brillante", "Menos brillante");
    }
    if (any(e, {"apagado", "apagada", "sordo", "opaco"})) {
        r.bright = std::clamp(r.bright - sign * step, -2, 2);
        return done("Más apagada", "Menos apagada");
    }
    if (any(e, {"energia", "fuerte", "potente", "potencia", "intensa", "intenso", "cana", "marcha", "fuerza", "intensidad", "bestia"})) {
        r.energy = std::clamp(r.energy + sign * step, -2, 2);
        return done("Más energía", "Menos energía");
    }
    if (any(e, {"larga", "largo"})) {
        r.seconds = (r.seconds > 0 ? r.seconds : double(genreDef(r.genre).seconds)) * (sign > 0 ? 1.0 + 0.25 * amount : 1.0 / (1.0 + 0.25 * amount));
        r.bars = 0;
        return done("Más larga", "Menos larga");
    }
    if (any(e, {"corta", "corto"})) {
        r.seconds = (r.seconds > 0 ? r.seconds : double(genreDef(r.genre).seconds)) * (sign > 0 ? 1.0 / (1.0 + 0.25 * amount) : 1.0 + 0.25 * amount);
        r.bars = 0;
        return done("Más corta", "Menos corta");
    }
    if (any(e, {"notas", "cargada", "cargado", "llena", "lleno", "densa", "denso", "cosas", "elementos", "variada", "variado", "movimiento", "compleja", "complejo"})) {
        r.density = std::clamp(r.density + sign * step, -2, 2);
        return done("Más cargada", "Más limpia");
    }
    if (any(e, {"vacia", "vacio", "limpia", "limpio", "simple", "sencilla", "sencillo", "minimalista", "minimal", "espacio", "hueco"})) {
        r.density = std::clamp(r.density - sign * step, -2, 2);
        return done("Más limpia", "Más cargada");
    }
    if (any(e, {"percusion", "percusiones", "ritmo", "ritmica", "ritmico"})) {
        r.density = std::clamp(r.density + sign, -2, 2);
        if (sign > 0) {
            for (Sound x : {Sound::Shaker, Sound::Congas})
                if (std::find(r.want.begin(), r.want.end(), x) == r.want.end()) r.want.push_back(x);
        }
        changeDrums = true;
        return done("Más percusión", "Menos percusión");
    }
    if (any(e, {"melodia", "melodica", "melodico"})) {
        r.density = std::clamp(r.density + sign, -2, 2);
        r.noMelody = false;
        changeMelody = true;
        return done("Más melodía", "Menos melodía");
    }
    const size_t m = mood(e, sign);
    if (m) {
        const Mood x = moodSeen && r.mood2 != Mood::None ? r.mood2 : r.mood;
        if (sign > 0) say(std::string("Más ") + moodName(x));
        return e + m - i;
    }
    // "con mas piano": se queda el instrumento.
    const size_t s = sound(e, sign);
    return s ? e + s - i : 0;
}

// ---- "cambia solo la melodia", "otra bateria", "solo el bajo" ----
size_t Parser::change(size_t i) {
    size_t k = i;
    bool verb = false, only = false;
    if (any(k, {"cambia", "cambiame", "cambiale", "cambialo", "rehaz", "repite", "vuelve", "varia", "modifica", "ponle", "dame", "hazme", "haz", "quiero", "con"})) {
        verb = any(k, {"cambia", "cambiame", "cambiale", "rehaz", "varia", "modifica"});
        ++k;
        if (is(k, "a") && any(k + 1, {"hacer"})) k += 2;
    }
    while (any(k, {"solo", "solamente", "unicamente", "nada", "mas"})) {
        only = only || any(k, {"solo", "solamente", "unicamente"});
        ++k;
    }
    bool fresh = false;
    while (any(k, {"la", "el", "los", "las", "otra", "otro", "otros", "otras", "nueva", "nuevo", "distinta", "distinto", "una", "un"})) {
        fresh = fresh || any(k, {"otra", "otro", "otros", "otras", "nueva", "nuevo", "distinta", "distinto"});
        ++k;
    }
    if (!verb && !only && !fresh) return 0;
    static const std::vector<Phrase> parts = {{"melodia", 0}, {"melodias", 0}, {"bateria", 1}, {"baterias", 1}, {"ritmo", 1}, {"percusion", 1}, {"drums", 1}, {"bajo", 2}, {"linea de bajo", 2}, {"808", 2}, {"acordes", 3}, {"armonia", 3}, {"progresion", 3},
                                              {"sonidos", 4}, {"instrumentos", 4}, {"sonido", 4}, {"timbres", 4}, {"estructura", 5}, {"forma", 5}, {"orden", 5}, {"partes", 5}};
    int p = 0;
    bool got = false;
    const auto talk = [&](const std::vector<Part>& who, const std::string& name, bool she) {   // lo que siga hablará de ella, o de ellas
        if (!prev || tight) return;
        if (!got) about.clear(), aboutName.clear();
        about.insert(about.end(), who.begin(), who.end());
        aboutName += (aboutName.empty() ? "" : " y ") + name, aboutShe = she;
    };
    while (true) {
        const size_t n = matchTable(t, k, parts, p);
        if (!n && prev && (verb || only))   // un instrumento o una pieza de la batería: otra versión de sus notas, con los mismos acordes
            if (const Named x = named(k); x.n && !is(k + x.n, "por")) {
                std::vector<Part> who = x.parts;
                for (Sound s : x.sounds) who = playing(s);
                if (!who.empty()) {
                    again.insert(again.end(), who.begin(), who.end());
                    talk(who, x.name, x.she);
                    got = anyChange = true;
                    say(std::string("Cambia ") + (x.she ? (x.many ? "las " : "la ") : x.many ? "los " : "el ") + x.name);
                    k += x.n;
                    if (any(k, {"y", "e"}) && !t[k - 1].stop && any(k + 1, {"la", "el", "los", "las"}) && (named(k + 2).n || matchTable(t, k + 2, parts, p))) {
                        k += 2;
                        continue;
                    }
                }
            }
        if (!n) break;
        // "solo bateria" sin nada anterior: una base de ritmo.
        if (!prev && only && !fresh && !verb && p == 1) {
            r.noMelody = r.noBass = true;
            anyChange = true;
            say("Solo batería");
            return k + n - i;
        }
        if (!prev && !fresh && !verb) return 0;
        static const char* const names[] = {"Cambia la melodía", "Cambia la batería", "Cambia el bajo", "Cambia los acordes", "Cambia los sonidos", "Cambia la estructura"};
        switch (p) {
            case 0: changeMelody = true; r.noMelody = false; talk({Part::Lead, Part::Counter}, "melodía", true); break;
            case 1: changeDrums = true; r.noDrums = false; talk({Part::Kick, Part::Snare, Part::Hats, Part::Perc}, "batería", true); break;
            case 2: changeBass = true; r.noBass = false; talk({Part::Bass}, "bajo", false); break;
            case 3: changeChords = true; talk({Part::Chords, Part::Pad, Part::Arp}, "acordes", false); break;
            case 4: changeSound = true; break;
            default: changeForm = true; break;
        }
        got = anyChange = true;
        say(names[p] + std::string(p == 3 && prev ? ", y con ellos el bajo y la melodía" : ""));   // van juntos: solos no casarían
        k += n;
        // "la melodia y los acordes"
        size_t q = k;
        if (any(q, {"y", "e"})) ++q;
        while (any(q, {"la", "el", "los", "las"})) ++q;
        int dummy = 0;
        if (q > k && matchTable(t, q, parts, dummy)) {
            k = q;
            continue;
        }
        break;
    }
    return got ? k - i : 0;
}

// ---- "hazme tres opciones", "varias ideas": cuantas propuestas quiere ----
size_t Parser::howMany(size_t i) {
    double v = 3;  // "varias"; de 40 para arriba, "140 beats", es un tempo
    const size_t n = any(i, {"varias", "varios"}) ? size_t(1) : number(i, v);
    if (!n || v < 2 || v > 40 || v != double(int(v)) || !any(i + n, {"opciones", "propuestas", "ideas", "versiones", "instrumentales", "bases", "beats", "variantes", "alternativas"})) return 0;
    if (v > 6) warn("Como mucho se hacen seis propuestas de una vez.");
    out.count = std::min(int(v), 6);
    say("Propuestas: " + std::to_string(out.count));
    return n + 1;
}

// ---- Palabras de relleno ----
size_t Parser::filler(size_t i) const {
    static const std::vector<Phrase> table = {
        {"por favor", 0}, {"para cantar", 0}, {"para cantar encima", 0}, {"para rapear", 0}, {"para rapear encima", 0}, {"para mi voz", 0}, {"para voz", 0}, {"para una voz", 0}, {"para grabar", 0}, {"de verdad", 0}, {"una barbaridad", 0}, {"que te cagas", 0}, {"lo que quieras", 0},
        {"no me gusta", 0}, {"no me gusto", 0}, {"no me ha gustado", 0}, {"no me convence", 0}, {"no me mola", 0}, {"y todo", 0}, {"o sea", 0}, {"mas o menos", 0}, {"al estilo", 0}, {"estilo", 0}, {"tipo", 0}, {"rollo", 0}, {"onda", 0}, {"en plan", 0}, {"vibra", 0}, {"que suene", 0}, {"como si", 0},
        // Para que es o de donde viene la idea: no cambia como se hace la instrumental.
        {"lo demas igual", 0}, {"todo lo demas igual", 0}, {"el resto igual", 0}, {"lo demas dejalo igual", 0}, {"deja lo demas igual", 0}, {"deja todo lo demas igual", 0}, {"lo demas como esta", 0}, {"lo demas no lo toques", 0}, {"no toques lo demas", 0}, {"lo demas", 0}, {"el resto", 0},
        {"de fondo", 0}, {"mi disco", 0}, {"un disco", 0}, {"el disco", 0}, {"nuestro disco", 0}, {"del disco", 0}, {"en espanol", 0}, {"de uk", 0}, {"de londres", 0}};
    int v = 0;
    const size_t n = matchTable(t, i, table, v);
    if (n) return n;
    static const std::vector<std::string> words = {
        "a", "al", "algo", "anade", "agrega", "ahi", "ahora", "base", "bases", "beat", "beats", "bien", "buen", "buena", "bueno", "cancion", "canciones", "chula", "chulo", "como", "con", "cosa", "crea", "creame", "cual", "cualquier", "cambiala", "cambialo", "da", "dame", "de", "dejala", "dejalo", "del", "dale",
        "e", "el", "ella", "en", "encima", "entera", "entero", "es", "esa", "ese", "esta", "este", "esto", "eso", "genera", "generame", "genial", "gracias", "guapa", "guapo", "guay", "guapisima", "guapisimo", "haga", "hagas", "hacer", "haz", "hazla", "hazlo", "hazme", "hola", "ideal", "increible",
        "instrumental", "instrumentales", "la", "las", "le", "lleve", "lleven", "lo", "los", "me", "mi", "mis", "mola", "mole", "molona", "monta", "montame", "muy", "necesito", "ni", "o", "oye", "para", "pero", "pista", "plan", "pon", "ponla", "ponle", "ponlo", "ponme", "por", "porfa", "porfavor", "pues", "puedes", "podrias",
        "que", "quiero", "quisiera", "quede", "quedar", "sale", "salga", "se", "sea", "sean", "siempre", "suena", "suene", "su", "tal", "tambien", "te", "tema", "temazo", "tenga", "tengan", "tenias", "todo", "toque", "toques", "tu", "tus", "un", "una", "unas", "unos", "va", "vale", "vamos", "venga", "voz",
        "anuncio", "video", "videos", "youtube", "tiktok", "instagram", "reel", "reels", "podcast", "juego", "videojuego", "corto", "album", "maqueta", "directo", "concierto", "freestyle", "novia", "novio",
        "urbano", "urbana", "argentino", "argentina", "colombiano", "colombiana", "chileno", "chilena", "espanol", "espanola", "latino", "latina", "mexicano", "mexicana", "dominicano", "dominicana", "boricua", "puertorriqueno",
        "y", "ya", "super", "mucho", "mucha", "poco", "tio", "bro", "hermano", "produccion", "profesional", "musica", "ambiente", "aire", "vibes", "sonido", "gusta", "gustaria", "pega", "pegue", "pegadizo", "pegadiza", "mezcla", "rica", "rico", "brutal", "top", "hit", "original", "propia", "propio", "nuestro", "nuestra"};
    return i < t.size() && std::find(words.begin(), words.end(), t[i].n) != words.end() ? 1 : 0;
}

size_t Parser::manner(size_t i) {
    if (any(i, {"energia", "energica", "energico", "potente", "potencia", "fuerte", "intenso", "intensa"})) {
        r.energy = std::clamp(r.energy + (sense < 0 ? -1 : 1), -2, 2);
        say(sense < 0 ? "Con poca energía" : "Con energía");
    } else if (any(i, {"melodico", "melodica", "melodicos", "melodicas"})) {
        r.density = std::clamp(r.density + (sense < 0 ? -1 : 1), -2, 2);
        if (sense >= 0) r.noMelody = false;
        say(sense < 0 ? "Menos melodía" : "Más melodía");
    } else if (any(i, {"minimalista", "minimal", "sencilla", "sencillo", "simple", "vacio", "vacia"})) {
        r.density = std::max(-2, r.density - 1);
        say("Con pocos elementos");
    } else {
        return 0;
    }
    anyChange = true;
    return 1;
}

void Parser::run() {
    spots();
    onlyThese();
    onlyAbout();
    exceptAbout();
    int& polarity = sense;
    polarity = 0;
    size_t item = t.size();  // donde empieza lo que va justo detras de "con" o "sin"
    bool only = false;
    for (size_t i = 0; i < t.size();) {
        size_t n = 0;
        const auto spend = [&](size_t len) {  // una coma no cambia el "con" o el "sin" en curso
            use(i, len);
            i += len;
        };
        if (t[i].used) {
            ++i;
            continue;
        }
        // Se deja de hablar de una parte al acabar la frase, salvo que siga («..., la quiero más dura»). Con «solo», cuando se nombra a las demás.
        if (!keep.empty() && any(i, {"cambia", "cambiame", "cambiamelo", "cambialo", "cambiala", "cambiale", "rehaz", "rehazlo", "rehazla", "varia", "modifica", "otra", "otro", "distinto", "distinta", "diferente", "nuevo", "nueva"})) {
            others = true, use(i++, 1);
            continue;
        }
        if (!keep.empty() && any(i, {"todo", "toda", "lo", "la", "el", "resto", "demas", "quiero", "hazme", "haz", "de", "nuevo", "vez", "pero"})) {
            use(i++, 1);
            continue;
        }
        if (tight && keep.empty() ? any(i, {"todo", "toda", "resto", "demas"}) : tight ? false : !about.empty() && i > 0 && (t[i - 1].stop || any(i, {"y", "e", "pero"})) && !stillAbout(i)) about.clear(), aboutName.clear(), tight = false;
        if ((n = mark(i, howMany(i), Facet::HowMany))) {
            spend(n);
            continue;
        }
        if ((n = character(i, &Parser::fatter))) {
            spend(n);
            polarity = 0;
            continue;
        }
        if ((n = talkOf(i))) {
            spend(n);
            continue;
        }
        if ((n = swap(i)) || (n = change(i))) {
            spend(n);
            polarity = 0;
            continue;
        }
        if ((n = character(i, &Parser::relative)) || (n = mark(i, duration(i), Facet::Length)) || (n = mark(i, tempo(i), Facet::Tempo)) || (n = mark(i, keyAt(i), Facet::Key)) ||
            (n = mark(i, progression(i), Facet::Chords))) {
            spend(n);
            polarity = 0;
            continue;
        }
        // Otra, conversiones y formas de pedir.
        if (polarity > 0 && is(i, "otra") && is(i + 1, "vez")) {   // "ponle otra vez el piano" no es otra canción
            spend(2);
            while (i < t.size() && any(i, {"la", "el", "los", "las", "un", "una"})) use(i++, 1);
            continue;
        }
        if (any(i, {"otra", "otro", "otras"})) {
            another = true;
            n = 1;
            if (any(i + 1, {"parecida", "parecido", "igual", "similar", "asi"})) {
                similar = true;
                n = 2;
                say("Otra parecida");
            } else if (any(i + 1, {"distinta", "distinto", "diferente", "version", "idea", "vez", "opcion"})) {
                n = 2;
                say("Otra distinta");
            } else {
                say("Otra");
            }
            spend(n);
            continue;
        }
        if (any(i, {"parecida", "similar"})) {
            similar = another = true;
            spend(1);
            say("Otra parecida");
            continue;
        }
        // "La misma en drill", "pasala a house", "hazla en la menor": se habla de la que hay, no de una nueva.
        if (any(i, {"conviertela", "conviertelo", "pasala", "pasalo", "misma", "mismo"}) ||
            (!genreSeen && any(i, {"hazla", "hazlo", "ponla", "ponlo", "cambiala", "cambialo", "dejala", "dejalo"}))) {
            convert = true;
            spend(1);
            continue;
        }
        if (is(i, "que") && any(i + 1, {"empiece", "empieza", "arranque"})) {
            size_t k = i + 2;
            while (any(k, {"con", "por", "en", "directamente", "directo", "el", "la"})) ++k;
            if (any(k, {"estribillo", "coro", "drop", "hook"})) {
                r.startWithChorus = anyChange = true;
                say("Empieza con el estribillo");
                spend(k + 1 - i);
                continue;
            }
        }
        // Un bucle es una vuelta sola que se repite; "la cancion entera" lo deshace.
        if (any(i, {"loop", "loops", "bucle", "bucles"})) {
            double bars = 0;
            if (polarity == 1 && i == item && is(i + 1, "de") && !number(i + 2, bars)) {  // "con un loop de guitarra": se pide la guitarra, no un bucle
                spend(2);
                continue;
            }
            r.loop = !(polarity < 0 && i == item);
            anyChange = true;
            say(r.loop ? "Bucle: una sola parte, sin intro ni final" : "La canción entera");
            mark(i, 1, Facet::Loop, 0, r.loop);
            polarity = 0;  // "sin melodia, un bucle triste": lo que sigue habla del bucle
            spend(1);
            continue;
        }
        if (r.loop && any(i, {"entera", "entero", "completa", "completo"})) {
            r.loop = false;
            if (!prev || r.bars == prev->bars) r.bars = 0;
            if (!prev || r.seconds == prev->seconds) r.seconds = 0;
            anyChange = true;
            say("La canción entera");
            spend(1);
            continue;
        }
        // "sin", "quita", "nada de", "no quiero": lo que sigue sobra.
        if (any(i, {"sin", "quita", "quitale", "quitar", "elimina", "fuera", "menos"}) || (is(i, "nada") && is(i + 1, "de")) || (is(i, "no") && any(i + 1, {"quiero", "pongas", "metas", "lleve", "tenga"}))) {
            polarity = -1;
            spend(any(i, {"nada", "no"}) ? 2 : 1);
            while (i < t.size() && any(i, {"la", "el", "los", "las", "ningun", "ninguna", "de", "del", "nada"})) use(i++, 1);
            item = i;
            continue;
        }
        const bool back = is(i, "vuelve") && is(i + 1, "a") && any(i + 2, {"poner", "ponerle", "meter", "meterle", "traer", "anadir"});
        if (back || any(i, {"con", "mete", "metele", "ponle", "anade", "anadele", "agrega", "agregale", "suma", "lleve", "tenga", "recupera", "recuperame", "devuelve", "devuelveme"})) {
            polarity = 1;
            spend(back ? 3 : 1);
            while (i < t.size() && any(i, {"la", "el", "los", "las", "un", "una", "unos", "unas"})) use(i++, 1);
            item = i;
            continue;
        }
        if (any(i, {"solo", "solamente", "unicamente"})) {
            only = true;
            spend(1);
            continue;
        }
        // Partes enteras: "sin melodia", "sin bateria", "sin bajo".
        if (polarity < 0 && any(i, {"melodia", "melodias", "musica", "instrumentos"})) {
            r.noMelody = anyChange = true;
            say("Sin melodía");
            mark(i, 1, Facet::Melody, 0, false);
            spend(1);
            continue;
        }
        if (polarity < 0 && any(i, {"bateria", "baterias", "ritmo", "drums"})) {
            r.noDrums = anyChange = true;
            say("Sin batería");
            mark(i, 1, Facet::Drums, 0, false);
            spend(1);
            continue;
        }
        if (polarity < 0 && any(i, {"bajo", "bajos", "graves"}) && !any(i + 1, {"sexto", "electrico", "sintetico"})) {
            r.noBass = anyChange = true;
            say("Sin bajo");
            mark(i, 1, Facet::Bass, 0, false);
            spend(1);
            continue;
        }
        if (any(i, {"percusion", "percusiones"})) {
            for (Sound x : {Sound::Congas, Sound::Bongos, Sound::Timbales, Sound::Guira, Sound::Shaker, Sound::Tambourine, Sound::Cowbell, Sound::Toms}) {
                if (polarity < 0) r.avoid.push_back(x);
                else if (x == Sound::Congas || x == Sound::Shaker) r.want.push_back(x);
            }
            anyChange = true;
            say(polarity < 0 ? "Sin percusión" : "Con percusión");
            mark(i, 1, Facet::Percussion, 0, polarity >= 0);
            spend(1);
            continue;
        }
        if (polarity > 0 && any(i, {"melodia", "bateria", "bajo"}) && !any(i + 1, {"sexto", "electrico", "sintetico"})) {
            if (is(i, "melodia")) r.noMelody = false;
            if (is(i, "bateria")) r.noDrums = false;
            if (is(i, "bajo")) r.noBass = false;
            wake(named(i).parts, {}, nullptr);
            anyChange = true;
            mark(i, 1, is(i, "melodia") ? Facet::Melody : (is(i, "bateria") ? Facet::Drums : Facet::Bass));
            spend(1);
            continue;
        }
        // El glide del 808.
        if (any(i, {"glide", "glides", "slide", "slides", "resbale", "resbalen", "deslice", "resbalones", "resbalando", "deslizando", "portamento"})) {
            r.glide = polarity >= 0;
            anyChange = true;
            say(r.glide ? "808 con glides" : "Sin glides");
            mark(i, 1, Facet::Glide, 0, r.glide);
            spend(1);
            continue;
        }
        if (only && !prev && any(i, {"bateria", "ritmo", "percusion"})) {
            r.noMelody = r.noBass = anyChange = true;
            say("Solo batería");
            spend(1);
            continue;
        }
        if ((n = artist(i)) || (n = genre(i))) {
            spend(n);
            polarity = 0;
            continue;
        }
        if ((n = section(i, polarity))) {
            spend(n);
            continue;
        }
        if ((n = sound(i, polarity))) {
            spend(n);
            continue;
        }
        if ((n = mark(i, era(i), Facet::Era))) {
            spend(n);
            continue;
        }
        if ((n = character(i, &Parser::plainMood))) {
            spend(n);
            polarity = 0;
            continue;
        }
        if ((n = character(i, &Parser::manner))) {
            spend(n);
            continue;
        }
        if (any(i, {"lento", "lenta", "rapido", "rapida"})) {
            tempoFactor *= t[i].n[0] == 'l' ? 0.92 : 1.08;
            anyChange = true;
            say(t[i].n[0] == 'l' ? "Lenta" : "Rápida");
            spend(1);
            continue;
        }
        if (any(i, {"menor", "mayor"})) {
            r.mode = is(i, "mayor") ? 1 : 2;
            r.fixedMode = anyChange = true;
            say(is(i, "mayor") ? "Modo mayor" : "Modo menor");
            spend(1);
            continue;
        }
        if ((n = mark(i, looseTempo(i), Facet::Tempo)) || (n = filler(i))) {
            spend(n);
            continue;
        }
        ++i;  // se queda sin gastar
    }
}

template <class V, class T>
bool has(const V& v, const T& x) { return std::find(v.begin(), v.end(), x) != v.end(); }
template <class T>
void put(std::vector<T>& v, const T& x, bool in) {
    if (!in) std::erase(v, x);
    else if (!has(v, x)) v.push_back(x);
}

// Esos dejan su sitio: lo que decían pasa a ser «sin esto, con lo otro».
template <class F>
void Parser::leaveSeats(F which) {
    std::erase_if(r.seats, [&](const BeatSeat& x) {
        if (!which(x)) return false;
        const Sound was = soundOfPreset(x.as.c_str());
        if (!has(come, was)) put(r.avoid, was, true), put(r.want, was, false);
        if (!has(gone, x.sound)) put(r.want, x.sound, true), put(r.avoid, x.sound, false);
        return true;
    });
}

// «Sin piano, con guitarra» en una sola frase: la guitarra se sienta donde estaba el piano, y nadie más se mueve.
void Parser::takeOver() {
    const auto tune = [](Sound x) { return soundDef(x).presets[0] && soundDef(x).parts[0] != Part::Bass; };
    std::vector<BeatSeat> fresh;
    for (size_t k = 0; k < std::min(gone.size(), come.size()); ++k) {
        if (!tune(gone[k]) || !tune(come[k])) continue;
        bool there = false;
        for (const PartPlan& x : compose(*prev).parts) {
            if (x.part == Part::Bass || !sameFamily(gone[k], soundOfPreset(x.preset.c_str()))) continue;
            const auto old = std::find_if(prev->seats.begin(), prev->seats.end(), [&](const BeatSeat& s) { return s.part == x.part; });
            fresh.push_back({x.part, come[k], old == prev->seats.end() ? x.preset : old->as});
            there = true;
        }
        if (!there) continue;   // en la canción no había: el que entra va a su sitio de siempre
        for (Sound x : {gone[k], come[k]}) {
            put(r.avoid, x, has(prev->avoid, x));
            put(r.want, x, false);
            if (const auto at = std::find(prev->want.begin(), prev->want.end(), x); at != prev->want.end()) r.want.insert(r.want.begin() + std::min<long>(at - prev->want.begin(), long(r.want.size())), x);
        }
    }
    std::erase_if(r.seats, [&](const BeatSeat& x) { return std::any_of(fresh.begin(), fresh.end(), [&](const BeatSeat& y) { return y.part == x.part; }); });
    leaveSeats([&](const BeatSeat& x) { return has(gone, x.sound) || has(come, soundOfPreset(x.as.c_str())); });
    r.seats.insert(r.seats.end(), fresh.begin(), fresh.end());
}

// El tempo de una petición, también si lo dejó al género.
double tempoOf(const BeatRequest& r) { return r.bpm > 0 ? r.bpm : compose(r).bpm; }

// Acústica: la guitarra (o el piano, si está), sin batería ni 808. En un género de baile, que sin batería no sería nada, solo entra la guitarra.
void Parser::unplug(bool bare) {
    const auto heard = [&](Facet f) { return std::any_of(marks.begin(), marks.end(), [&](const PhrasePart& m) { return m.facet == f && m.on; }); };
    const auto unplugged = [](Sound s) { return s == Sound::Piano || sameFamily(s, Sound::SteelGuitar) || s == Sound::Strings || s == Sound::Harp || s == Sound::Flute || s == Sound::Accordion; };
    if (prev) std::erase_if(r.want, [&](Sound s) { return !unplugged(s); });
    if (std::none_of(r.want.begin(), r.want.end(), [](Sound s) { return s == Sound::Piano || sameFamily(s, Sound::SteelGuitar); })) r.want.push_back(Sound::SteelGuitar);
    if (bare && !r.only) r.only = true, r.noDrums = !heard(Facet::Drums), r.noBass = !heard(Facet::Bass), r.noMelody = false;
    if (prev) r.seats.clear();
    say("Acústica");
}

void Parser::finish(uint32_t seed) {
    out.tempo = tempoSeen || tempoFactor != 1.0;
    for (const Tok& x : t)
        if (!x.used) out.notUnderstood.push_back(x.raw);
    // Una lista de partes ("intro, verso, estribillo y final") es la forma entera; una suelta no.
    if (listed.size() >= 3) {
        r.sections = listed;
        anyChange = changeForm = true;
        std::string s = "Partes:";
        for (size_t k = 0; k < listed.size(); ++k) s += (k ? ", " : " ") + std::string(sectionName(listed[k]));
        say(s);
    } else {
        for (SectionKind k : listed) {
            r.addSections.push_back(k);
            std::erase(r.dropSections, k);
            anyChange = true;
            say(std::string("Con ") + sectionName(k));
        }
    }
    // Lo demás, sin decir cómo: otras notas. Los acordes solo cambian si lo que se queda es la batería: el bajo y la melodía van sobre ellos.
    if (others && touched.empty()) {
        const auto drum = [](Part p) { return p == Part::Kick || p == Part::Snare || p == Part::Hats || p == Part::Perc; };
        const auto stays = [&](Part p) { return std::find(keep.begin(), keep.end(), p) != keep.end(); };
        const bool notes = !std::all_of(keep.begin(), keep.end(), drum);
        changeDrums = std::none_of(keep.begin(), keep.end(), drum), changeBass = !stays(Part::Bass), changeMelody = !stays(Part::Lead) && !stays(Part::Counter), changeChords = !notes;
        for (Part p : about)
            if (drum(p) ? !changeDrums : p == Part::Bass ? false : p == Part::Lead || p == Part::Counter ? !changeMelody : !changeChords) again.push_back(p);
        anyChange = true;
        say("Cambia " + aboutName);
    }
    const bool parts = changeMelody || changeDrums || changeBass || changeChords || changeSound || changeForm || !again.empty() || !touched.empty();
    const bool useful = genreSeen || another || anyChange || moodSeen || soundSeen || parts || acoustic;
    if (!useful) {
        out.kind = RequestKind::Nothing;
        return;
    }
    if (genreSeen) out.understood.insert(out.understood.begin(), std::string("Género: ") + genreName(r.genre));
    if (moodSeen && r.mood != Mood::None) {
        std::string s = std::string("Ambiente: ") + moodName(r.mood);
        if (r.mood2 != Mood::None) s += std::string(" y ") + moodName(r.mood2);
        if (std::none_of(out.understood.begin(), out.understood.end(), [&](const std::string& x) { return x == std::string("Más ") + moodName(r.mood); })) out.understood.push_back(s);
    }

    if (!prev || (genreSeen && !convert && !another)) {
        out.kind = RequestKind::New;
        if (acoustic) unplug(!genreSeen || r.genre == Genre::Ballad || r.genre == Genre::Pop || r.genre == Genre::RnB || r.genre == Genre::Corrido);
        if (!genreSeen) {
            // Sin genero: el que mejor lleva ese ambiente, y se dice.
            static const Genre by[] = {Genre::Trap, Genre::Trap, Genre::LoFi, Genre::RnB, Genre::Pop, Genre::Drill, Genre::LoFi, Genre::Pop, Genre::Perreo, Genre::RnB};
            r.genre = r.only && r.noDrums ? Genre::Ballad : by[size_t(r.mood)];
            warn(std::string("No has dicho el género: se ha elegido ") + genreName(r.genre) + ".");
        }
        // El reggaeton de hoy es perreo; el de antes, el clasico.
        if (r.genre == Genre::Reggaeton && r.year >= 2020) r.genre = Genre::Perreo;
        if (r.genre == Genre::Perreo && r.year > 0 && r.year < 2012) r.genre = Genre::Reggaeton;
        if (genreSeen) out.understood[0] = std::string("Género: ") + genreName(r.genre);
        // Cada genero y ambiente parte de otro sitio: con la misma semilla, un trap y un drill no comparten decisiones.
        r.seeds = BeatSeeds::from(mixSeed(seed, 0x100u + uint32_t(r.genre) * 16u + uint32_t(r.mood)));
        if (tempoFactor != 1.0 && !r.fixedBpm) {
            const GenreDef& g = genreDef(r.genre);
            r.bpm = double(int(std::clamp(g.bpmMid * tempoFactor, g.bpmLo * 0.92, g.bpmHi * 1.08) + 0.5));
        }
    } else if (another) {
        out.kind = RequestKind::Another;
        const BeatSeeds old = prev->seeds;
        if (!genreSeen) r.genre = prev->genre;
        if (!prev->fixedBpm && !r.fixedBpm) r.bpm = 0;
        if (!prev->fixedKey && !r.fixedKey) r.key = -1;
        if (!prev->fixedMode && !r.fixedMode) r.mode = 0;
        // Lo escrito a mano no se arrastra a una cancion distinta.
        if (r.progression == prev->progression) r.progression.clear();
        for (BeatTouch& x : r.touches) x = similar ? BeatTouch{x.part, x.mood, x.energy, x.density, x.bass, x.bright} : BeatTouch{x.part};
        r.seeds = BeatSeeds::from(seed);
        if (similar) {
            // Parecida: la misma idea de sonidos y el mismo pulso, con otra melodia, otros acordes y otra bateria.
            r.seeds.idea = old.idea;
            r.seeds.sound = old.sound;
            r.bpm = prev->bpm;
            r.key = prev->key;
            r.mode = prev->mode;
            r.palette = prev->palette;
        } else {
            r.palette = -1;
            leaveSeats([](const BeatSeat&) { return true; });
            const BeatPlan before = compose(*prev);
            for (uint32_t k = 0; k < 24; ++k) {
                r.seeds = BeatSeeds::from(mixSeed(seed, k));
                const BeatPlan now = compose(r);
                if (now.idea != before.idea || genreDef(r.genre).palettes.size() < 2) break;
            }
        }
        if (tempoFactor != 1.0) r.bpm = double(int(std::clamp((r.bpm > 0 ? r.bpm : tempoOf(*prev)) * tempoFactor, 40.0, 240.0) + 0.5));
    } else {
        out.kind = RequestKind::Change;
        out.semitones = shift;
        if (acoustic) unplug(true);
        const uint32_t s = seed;
        const auto said = [&](Facet f) { return std::any_of(marks.begin(), marks.end(), [&](const PhrasePart& m) { return m.facet == f && m.on; }); };
        if (changeMelody || said(Facet::Melody)) out.named.push_back(Part::Lead);
        if (changeBass || said(Facet::Bass)) out.named.push_back(Part::Bass);
        if (changeDrums || said(Facet::Drums)) out.named.insert(out.named.end(), {Part::Kick, Part::Snare, Part::Hats, Part::Perc});
        out.named.insert(out.named.end(), again.begin(), again.end());
        out.named.insert(out.named.end(), touched.begin(), touched.end());
        if (genreSeen && convert && r.genre != prev->genre) {
            r.palette = -1;
            if (!r.fixedBpm || r.bpm == prev->bpm) r.bpm = 0;
            r.fixedBpm = r.fixedBpm && r.bpm > 0;
        }
        const bool moodChanged = moodSeen && (r.mood != prev->mood || r.mood2 != prev->mood2);
        if (moodChanged) {
            // Otro ambiente: otros acordes y otra melodia, con los mismos sonidos y la misma bateria.
            changeChords = changeMelody = true;
            for (BeatTouch& x : r.touches)   // lo que se pide para todos vale también para quien tenía lo suyo de antes
                if (!has(touched, x.part)) x = {x.part, Mood::None, 0, 0, 0, 0, x.seed};
            if (!r.fixedMode || r.mode == prev->mode) r.mode = prev->fixedMode ? prev->mode : 0;
            if (!prev->fixedBpm && !r.fixedBpm) {
                const bool calm = r.mood == Mood::Sad || r.mood == Mood::Chill || r.mood == Mood::Romantic;
                const bool hot = r.mood == Mood::Party || r.mood == Mood::Aggressive;
                tempoFactor *= calm ? 0.95 : (hot ? 1.04 : 1.0);
            }
        }
        if (shift) r.key = (((prev->key >= 0 ? prev->key : compose(*prev).key) + shift) % 12 + 12) % 12;
        // Otro tono, o de menor a mayor: es la misma canción, con sus acordes.
        const bool written = r.progression != prev->progression;
        if (!written && !changeChords && ((r.key >= 0 && r.key != prev->key) || (r.fixedMode && r.mode != prev->mode))) {
            const BeatRequest there = inKey(*prev, r.key >= 0 ? r.key : compose(*prev).key, r.mode);
            r.key = there.key, r.mode = there.mode, r.progression = there.progression;
        }
        // Cambia la semilla de lo que se pide cambiar; el resto queda nota por nota.
        if (changeMelody) r.seeds.melody = mixSeed(prev->seeds.melody, s ^ 0x31u);
        if (changeDrums) {
            r.seeds.drums = mixSeed(prev->seeds.drums, s ^ 0x41u);
            // «Otra más agresiva» no puede salir con menos golpes que la que había; ni «otra más suave», con más.
            const auto own = std::find_if(r.touches.begin(), r.touches.end(), [](const BeatTouch& x) { return x.part == Part::Hats; });
            if (const int way = own == r.touches.end() || !has(touched, Part::Hats) ? 0 : own->density) {
                const auto hits = [](const BeatPlan& p) {
                    size_t n = 0;
                    for (const PartPlan& x : p.parts)
                        for (const std::vector<Note>& v : x.notes) n += x.inDrumBus ? v.size() : 0;
                    return n;
                };
                const size_t was = hits(compose(*prev));
                for (uint32_t k = 0; k < 8; ++k) {
                    r.seeds.drums = mixSeed(prev->seeds.drums, (s ^ 0x41u) + k * 7919u);
                    const size_t now = hits(compose(r));
                    if (way > 0 ? now >= was : now <= was) break;
                }
            }
        }
        if (changeBass) r.seeds.bass = mixSeed(prev->seeds.bass, s ^ 0x51u);
        if (changeChords) {
            r.seeds.harmony = mixSeed(prev->seeds.harmony, s ^ 0x21u);
            if (!written) r.progression.clear();
        }
        for (BeatTouch& x : r.touches)
            if (x.part == Part::Bass ? changeBass : x.part == Part::Lead || x.part == Part::Counter ? changeMelody : x.part <= Part::Perc ? changeDrums : changeChords) x.seed = 0;
        for (Part p : again) {
            BeatTouch& x = touchOf(p);
            x.seed = mixSeed(x.seed, s ^ 0x91u);
        }
        std::erase_if(r.touches, [](const BeatTouch& x) { return x == BeatTouch{x.part}; });
        if (changeForm) r.seeds.form = mixSeed(prev->seeds.form, s ^ 0x61u);
        if (!gone.empty() || !come.empty()) takeOver();
        if (changeSound || r.genre != prev->genre) leaveSeats([](const BeatSeat&) { return true; });
        if (changeSound) {
            r.seeds.sound = mixSeed(prev->seeds.sound, s ^ 0x71u);
            const int n = int(genreDef(r.genre).palettes.size());
            r.palette = prev->palette >= 0 ? (prev->palette + 1 + int(s % uint32_t(std::max(1, n - 1)))) % n : -1;
            if (n > 1 && r.palette == prev->palette) r.palette = (r.palette + 1) % n;
        }
        if (tempoFactor != 1.0) {
            const double base = r.bpm > 0 ? r.bpm : tempoOf(*prev);
            double v = base * tempoFactor;
            // Que se note: al menos tres pulsos.
            if (tempoFactor > 1.0) v = std::max(v, base + 3);
            else v = std::min(v, base - 3);
            r.bpm = double(int(std::clamp(v, 40.0, 240.0) + 0.5));
        }
        // "La misma en drill": los mismos acordes con el ritmo y los sonidos del otro genero, en su tono o en el que pida.
        if (genreSeen && convert && r.genre != prev->genre && !changeChords) {
            const BeatPlan before = compose(*prev);
            const int mode = before.scale == pitch::Scale::Major ? 1 : 2;
            if (!r.fixedMode || r.mode == mode) {
                if (r.key < 0) r.key = before.key;
                r.mode = mode;
                r.progression = chordNames(before.chords, r.key - before.key);
                say(r.key == before.key ? "Mismos acordes y tono" : "Mismos acordes");
            }
        }
    }
    if (out.kind == RequestKind::Change && !come.empty())
        for (const PartPlan& x : compose(r).parts)
            if (std::any_of(come.begin(), come.end(), [&](Sound s) { return soundDef(s).presets[0] ? sameFamily(s, soundOfPreset(x.preset.c_str())) : has(soundDef(s).parts, x.part); })) out.named.push_back(x.part);
    // Pedir el glide sin 808 no tiene sentido: se pone uno.
    if (r.glide && !r.noBass && std::none_of(r.want.begin(), r.want.end(), [](Sound x) { return x == Sound::Bass808 || x == Sound::LogDrum; }) && r.genre != Genre::Trap && r.genre != Genre::Drill)
        r.want.push_back(Sound::Bass808);
    if (r.bpm > 0 && (genreSeen || r.fixedBpm)) {
        const GenreDef& g = genreDef(r.genre);
        // Medio tempo y doble tempo son lo mismo para el oido: se avisa solo si de verdad queda lejos.
        auto far = [&](double v) { return v < g.bpmLo * 0.82 || v > g.bpmHi * 1.2; };
        if (far(r.bpm) && far(r.bpm * 2) && far(r.bpm / 2))
            warn(std::string("A ") + decimal(r.bpm) + " BPM se aleja de lo habitual en " + genreName(r.genre) + " (" + std::to_string(g.bpmLo) + " a " + std::to_string(g.bpmHi) + "). Se hace igual.");
    }
}

}  // namespace

std::string plainWords(const std::string& text) { return fold(text); }

ParsedRequest parseRequest(const std::string& text, const BeatRequest* previous, uint32_t seed) {
    Parser p(text, previous);
    if (previous) p.r = *previous;
    p.r.text = text;
    p.run();
    // Un genero nuevo empieza de cero: lo que se pidio para la anterior no se arrastra.
    if (previous && p.genreSeen && !p.convert && !p.another) {
        Parser q(text, nullptr);
        q.r.text = text;
        q.run();
        q.finish(seed);
        return std::move(q.out);
    }
    p.finish(seed);
    if (p.out.kind == RequestKind::Nothing && previous) p.out.request = *previous;
    p.out.hadPrevious = previous != nullptr;
    return std::move(p.out);
}

std::vector<PhrasePart> phraseParts(const std::string& text) {
    Parser p(text, nullptr);
    p.run();
    std::stable_sort(p.marks.begin(), p.marks.end(), [](const PhrasePart& a, const PhrasePart& b) { return a.at < b.at; });
    return std::move(p.marks);
}

bool isForBeat(const std::string& text, const BeatRequest* previous) {
    Parser p(text, nullptr);
    const auto one = [&](size_t i, std::initializer_list<const char*> words) { return p.any(i, words); };
    if (text.find('?') != std::string::npos && one(0, {"que", "cual", "como", "cuanto", "cuando", "donde", "por"})) return false;  // "¿qué es un trap?"
    const ParsedRequest q = parseRequest(text, previous);
    if (q.kind == RequestKind::Nothing) {
        // "Hazme un beat": falta decir de que, y summary() lo pregunta.
        bool beat = false, create = false;
        for (size_t i = 0; i < p.t.size(); ++i) {
            beat = beat || one(i, {"instrumental", "instrumentales", "beat", "beats", "base", "bases"});
            create = create || one(i, {"crea", "creame", "haz", "hazme", "genera", "generame", "monta", "montame", "quiero", "quisiera", "necesito", "dame"});
        }
        return beat && create && q.notUnderstood.empty();
    }
    if (q.kind != RequestKind::New) {
        // Un cambio lo es si todo lo que dice va con ella. El tempo y la tonalidad a secas son los del proyecto.
        bool project = false;
        for (size_t i = 0; i < p.t.size(); ++i) project = project || one(i, {"tempo", "bpm", "tonalidad"});
        return q.notUnderstood.empty() && !(project && q.understood.size() == 1);
    }
    // Nueva: manda lo primero que se nombra. "Un trap con acordes tristes" es una instrumental; "acordes de trap", no. Y si
    // el verbo no es de crear ("exporta el trap"), tampoco.
    if (!q.notUnderstood.empty() && !p.t.empty() && q.notUnderstood[0] == p.t[0].raw) return false;
    for (size_t i = 0; i < p.t.size(); ++i) {
        if (one(i, {"bateria", "acorde", "acordes", "progresion", "progresiones", "melodia", "melodias", "linea", "patron", "bajo", "proyecto", "plantilla"})) return false;
        if (one(i, {"instrumental", "instrumentales", "beat", "beats", "base", "bases", "tema", "temazo", "cancion", "loop", "loops", "bucle", "bucles"})) return true;
        if (p.genre(i) || p.artist(i)) return true;
    }
    return false;
}

std::string ParsedRequest::summary() const {
    std::string lost;
    for (const std::string& x : notUnderstood) lost += (lost.empty() ? "«" : ", «") + x + "»";
    if (kind == RequestKind::Nothing) {
        std::string s = hadPrevious ? "No he entendido qué quieres cambiar" : "No he entendido qué instrumental quieres";
        s += (lost.empty() ? "" : ": " + lost) + ". ";
        if (hadPrevious)
            return s + "La instrumental sigue como estaba. Di, por ejemplo: «más triste», «más rápida», «sin piano», «cambia solo la melodía» u «otra parecida».";
        s += "Di al menos un género: ";
        for (int g = 0; g < int(Genre::Count); ++g) s += std::string(g ? ", " : "") + genreName(Genre(g));
        return s + ". Por ejemplo: «trap oscuro a 140 con campanas».";
    }
    std::string s;
    for (const std::string& x : understood) s += (s.empty() ? "" : " · ") + x;
    if (!lost.empty()) s += (s.empty() ? "" : "\n") + std::string("No he entendido: ") + lost + ". Lo demás sí se ha tenido en cuenta.";
    for (const std::string& w : warnings) s += (s.empty() ? "" : "\n") + w;
    return s;
}

}  // namespace surge::beat
