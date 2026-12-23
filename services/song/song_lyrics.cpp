// La letra: líneas con sus sílabas, rimas y partes.
#include <algorithm>
#include <cctype>
#include <map>
#include <set>

#include "services/song/song_internal.h"

namespace surge::song {

const char* accentKey(Accent a) { return a == Accent::Spain ? "espana" : "latino"; }
const char* accentName(Accent a) { return a == Accent::Spain ? "De España" : "Latino"; }

int Lyrics::lines() const {
    int n = 0;
    for (const LyricSection& s : sections) n += int(s.lines.size());
    return n;
}
int Lyrics::syllables() const {
    int n = 0;
    for (const LyricSection& s : sections)
        for (const Line& l : s.lines) n += int(l.syllables.size());
    return n;
}

static std::string decoded(const std::string& b) {
    const auto at = [&](size_t i) { return (unsigned char)b[i]; };
    if (b.size() >= 3 && at(0) == 0xEF && at(1) == 0xBB && at(2) == 0xBF) return b.substr(3);
    const bool le = b.size() >= 2 && at(0) == 0xFF && at(1) == 0xFE, be = b.size() >= 2 && at(0) == 0xFE && at(1) == 0xFF;
    if (le || be) {
        Text t;
        for (size_t i = 2; i + 1 < b.size(); i += 2) {
            char32_t c = le ? char32_t(at(i) | (at(i + 1) << 8)) : char32_t(at(i + 1) | (at(i) << 8));
            if (c >= 0xD800 && c < 0xDC00 && i + 3 < b.size()) {   // pareja de los signos raros (emoticonos)
                const char32_t d = le ? char32_t(at(i + 2) | (at(i + 3) << 8)) : char32_t(at(i + 3) | (at(i + 2) << 8));
                c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00);
                i += 2;
            }
            t += c;
        }
        return toUtf8(t);
    }
    if (toText32(b).find(U'\uFFFD') == Text::npos) return b;
    // Ni UTF-8 ni UTF-16: el Bloc de notas antiguo de Windows (ANSI occidental).
    static const char32_t high[32] = {0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD,
                                      0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178};
    Text t;
    for (char ch : b) {
        const unsigned char c = (unsigned char)ch;
        t += c >= 0x80 && c < 0xA0 ? high[c - 0x80] : char32_t(c);
    }
    return toUtf8(t);
}
std::string decodeLyricsFile(const std::string& b) {
    // Los finales de linea de Windows y de los Mac antiguos: si no, queda un signo invisible detras de cada verso.
    std::string t = decoded(b);
    for (size_t p = 0; (p = t.find('\r', p)) != std::string::npos;) t.replace(p, p + 1 < t.size() && t[p + 1] == '\n' ? 2 : 1, "\n");
    return t;
}

namespace {

// ---- Una línea ----
struct Cell {
    std::string text;
    std::vector<std::string> onset, nucleus, coda;
    int word = 0;
    float weight = 0;
    bool wordEnd = false, pause = false, joined = false, stretch = false;
    bool loose = false;   // una «y» o una «u» suelta
};

int openness(const std::string& p) { return p == "a" ? 3 : p == "e" || p == "o" ? 2 : 1; }

// Núcleo de dos sílabas juntas: vocales iguales se funden y las cerradas sin acento pasan a semivocal.
std::vector<std::string> fused(const Cell& a, const Cell& b) {
    std::vector<std::string> v = a.nucleus, w = b.nucleus;
    const bool aHeld = a.weight >= 0.5f && !(b.weight >= 0.5f), bHeld = b.weight >= 0.5f;
    const auto plain = [](const std::string& p) { return p == "j" ? std::string("i") : p == "w" ? std::string("u") : p; };
    if (plain(v.back()) == plain(w.front())) {
        // «mi hijo», «la arena», «vi y vencí»: se queda la que suena.
        if (isGlidePhone(v.back())) v.pop_back();
        else w.erase(w.begin());
    }
    std::vector<std::string> out = v;
    out.insert(out.end(), w.begin(), w.end());
    // La que manda se queda como vocal; las otras cerradas, semivocales.
    size_t main = 0;
    int best = -1;
    for (size_t i = 0; i < out.size(); ++i) {
        if (!isVowelPhone(out[i])) continue;
        int o = openness(out[i]) * 2 + (i + 1 == out.size() ? 1 : 0);
        if (aHeld && i < v.size() && isVowelPhone(v[i])) o += 20;
        if (bHeld && i >= v.size()) o += 20;
        if (o > best) best = o, main = i;
    }
    for (size_t i = 0; i < out.size(); ++i)
        if (i != main && (out[i] == "i" || out[i] == "u")) out[i] = out[i] == "i" ? "j" : "w";
    return out;
}

bool canJoin(const Cell& a, const Cell& b, bool last) {
    if (a.pause || !a.coda.empty() || !b.onset.empty() || !a.wordEnd) return false;
    if (a.weight >= 0.5f && b.weight >= 0.5f) return false;            // dos acentos seguidos no caben en una sílaba
    if (last && b.weight >= 0.9f) return false;                         // «te a-mo» al acabar la frase: el acento final pide su sílaba
    if (a.nucleus.size() > 1 && isGlidePhone(a.nucleus.back())) return false;   // «voy a»: la i pasa a la siguiente
    const std::vector<std::string> v = fused(a, b);
    if (v.size() > 3) return false;
    for (size_t j = 1; j + 1 < v.size(); ++j)                           // nada de una vocal cerrada entre dos más abiertas
        if (openness(v[j]) < openness(v[j - 1]) && openness(v[j]) < openness(v[j + 1])) return false;
    return true;
}

Cell join(const Cell& a, const Cell& b) {
    Cell c = a;
    c.nucleus = fused(a, b);
    c.coda = b.coda;
    c.text = a.text + " " + b.text;
    c.weight = std::max(a.weight, b.weight);
    c.wordEnd = b.wordEnd;
    c.pause = b.pause;
    c.stretch = a.stretch || b.stretch;
    c.joined = true;
    c.loose = false;
    return c;
}

// La vocal que se sostiene en una nota larga: la de más peso dentro de su sílaba.
int coreOf(const std::vector<std::string>& phones, size_t from, size_t to) {
    int best = int(from), score = -1;
    for (size_t i = from; i < to && i < phones.size(); ++i) {
        if (!isVowelPhone(phones[i])) continue;
        const int s = openness(phones[i]);
        if (s > score) score = s, best = int(i);
    }
    return best;
}

Text cleanSpaces(const Text& t) {
    Text o;
    for (char32_t c : t) {
        const bool sp = c <= U' ' || c == 0xA0 || c == 0x2009 || c == 0x200B || c == 0xFEFF;
        if (!sp) o += c;
        else if (!o.empty() && o.back() != U' ') o += U' ';
    }
    while (!o.empty() && o.back() == U' ') o.pop_back();
    return o;
}

// Lleva las palabras de 't' a sílabas en 'line'.
void readWords(Line& line, const Text& t, Accent accent, int source, std::vector<Notice>* notices) {
    std::vector<Text> tokens(1);
    for (char32_t c : t) {
        if (c == U' ') tokens.emplace_back();
        else tokens.back() += c;
    }
    std::erase_if(tokens, [](const Text& x) { return x.empty(); });
    bool lower = false;
    int uppers = 0;
    for (const Text& x : tokens)
        for (char32_t c : x) {
            if (isLetter(c) && !isUpper(c)) lower = true;
            uppers += isUpper(c) ? 1 : 0;
        }
    const bool caps = !lower && uppers > 5;
    std::vector<ReadWord> words;
    for (size_t i = 0; i < tokens.size(); ++i) {
        // Las palabras que valen en los dos idiomas se leen en inglés si su vecina es inglesa.
        const bool english = (i > 0 && clearlyEnglish(tokens[i - 1])) || (i + 1 < tokens.size() && clearlyEnglish(tokens[i + 1]));
        for (ReadWord& w : readToken(tokens[i], i + 1 < tokens.size() ? tokens[i + 1] : Text(), english, caps, accent, source, notices)) words.push_back(std::move(w));
    }
    if (!words.empty()) words.back().pause = true;
    std::vector<Cell> cells;
    for (size_t w = 0; w < words.size(); ++w) {
        line.words.push_back(words[w].text);
        for (size_t k = 0; k < words[w].syl.size(); ++k) {
            const ReadSyl& s = words[w].syl[k];
            Cell c;
            c.text = s.text;
            c.onset = s.onset;
            c.nucleus = s.nucleus;
            c.coda = s.coda;
            c.word = int(w);
            c.weight = s.weight;
            c.stretch = s.stretch;
            c.wordEnd = k + 1 == words[w].syl.size();
            c.pause = c.wordEnd && words[w].pause;
            c.loose = words[w].syl.size() == 1 && c.onset.empty() && c.coda.empty() && c.nucleus.size() == 1 && openness(c.nucleus[0]) == 1 && c.weight < 0.5f;
            cells.push_back(std::move(c));
        }
    }
    // «La, la, la»: sueltas serían artículos; seguidas son un canto y llevan su acento.
    for (size_t i = 0; i < cells.size();) {
        size_t j = i;
        while (j < cells.size() && cells[j].wordEnd && (j == 0 || cells[j - 1].wordEnd || j == i) && plainText(cells[j].text) == plainText(cells[i].text)) ++j;
        if (j - i >= 3 && (i == 0 || cells[i - 1].wordEnd))
            for (size_t k = i; k < j; ++k) cells[k].weight = (k - i) % 2 == 0 || k + 1 == j ? 0.62f : 0.0f;
        i = std::max(j, i + 1);
    }
    // La última palabra de la línea se apoya siempre, aunque suelta sea átona: «todo para MI», «es lo que HAY».
    if (!cells.empty()) {
        size_t from = cells.size();
        while (from > 0 && cells[from - 1].word == cells.back().word) --from;
        const auto top = std::max_element(cells.begin() + long(from), cells.end(), [](const Cell& a, const Cell& b) { return a.weight < b.weight; });
        if (top->weight < 0.5f) top->weight = 0.9f;
    }
    // Último acento con peso de cada tramo hasta una pausa.
    std::vector<bool> closing(cells.size(), false);
    bool found = false;
    for (size_t i = cells.size(); i-- > 0;) {
        if (cells[i].pause) found = false;
        if (!found && cells[i].weight >= 0.5f) {
            closing[i] = true;
            found = true;
        }
    }
    std::vector<Cell> out;
    bool lastJoined = false;
    for (size_t i = 0; i < cells.size(); ++i) {
        const Cell& c = cells[i];
        // «risa y amor»: la y suelta entre vocales va con la que la sigue («ri-sa-ya-mor»).
        const bool forward = c.loose && i + 1 < cells.size() && !c.pause && cells[i + 1].onset.empty() && canJoin(c, cells[i + 1], closing[i + 1]);
        if (!out.empty() && !forward && !(lastJoined && c.loose) && canJoin(out.back(), c, closing[i])) {
            out.back() = join(out.back(), c);
            lastJoined = true;
            continue;
        }
        out.push_back(c);
        lastJoined = false;
    }
    // El último acento de la línea es el de la rima: manda aunque la palabra sea ligera («y no puedo MÁS», «tú no es-TÁS»).
    for (size_t i = out.size(); i-- > 0;)
        if (out[i].weight >= 0.5f) {
            if (out.size() - i <= 3) out[i].weight = std::max(out[i].weight, 0.95f);
            break;
        }
    // Dos acentos pegados se estorban: el de la palabra ligera cede («qué FÁ-cil», «TEN-go_es»).
    for (size_t i = 0; i + 1 < out.size(); ++i) {
        Cell &a = out[i], &b = out[i + 1];
        if (a.pause || a.weight < 0.5f || b.weight < 0.5f || (a.weight >= 0.9f && b.weight >= 0.9f)) continue;
        (a.weight < b.weight ? a : b).weight = 0.3f;
    }
    for (const Cell& c : out) {
        Syllable s;
        s.text = c.text;
        s.phones = c.onset;
        s.phones.insert(s.phones.end(), c.nucleus.begin(), c.nucleus.end());
        s.phones.insert(s.phones.end(), c.coda.begin(), c.coda.end());
        s.core = coreOf(s.phones, c.onset.size(), c.onset.size() + c.nucleus.size());
        s.word = c.word;
        s.weight = c.weight;
        s.stress = c.weight >= 0.5f;
        s.joined = c.joined;
        s.wordEnd = c.wordEnd;
        s.pause = c.pause;
        s.stretch = c.stretch;
        line.syllables.push_back(std::move(s));
    }
    if (!line.syllables.empty() && std::none_of(line.syllables.begin(), line.syllables.end(), [](const Syllable& s) { return s.stress; })) {
        // Ninguna palabra con acento («para los que»): se apoya en la última que pueda.
        size_t k = line.syllables.size() - 1;
        for (size_t i = 0; i < line.syllables.size(); ++i)
            if (line.syllables[i].weight > 0) k = i;
        line.syllables[k].stress = true;
        line.syllables[k].weight = 0.62f;
    }
}

// Un solo aviso para todas las tildes que faltaban.
void joinAccentNotices(std::vector<Notice>& v) {
    Notice all;
    all.kind = NoticeKind::Accents;
    int count = 0;
    for (const Notice& n : v) {
        if (n.kind != NoticeKind::Accents) continue;
        if (count == 0) all.source = n.source;
        if (++count <= 8) all.text += (count == 1 ? "«" : ", «") + n.text + "»";
    }
    if (count == 0) return;
    std::erase_if(v, [](const Notice& n) { return n.kind == NoticeKind::Accents; });
    all.text = "Faltan tildes y las pongo al cantar: " + all.text + (count > 8 ? " y " + std::to_string(count - 8) + " más." : ".");
    v.push_back(std::move(all));
}

// Rima, final y sílabas métricas.
void readRhyme(Line& l) {
    const int n = int(l.syllables.size());
    if (n == 0) return;
    int k = n - 1;
    const int lastWord = l.syllables.back().joined ? -1 : l.syllables.back().word;
    for (int i = n - 1; i >= 0; --i) {
        if (l.syllables[size_t(i)].stress) {
            k = i;
            break;
        }
        if (lastWord >= 0 && l.syllables[size_t(i)].word != lastWord && i < n - 3) break;
    }
    l.ending = std::min(2, n - 1 - k);
    l.metric = n + 1 - l.ending;
    l.rhyme.clear();
    l.assonance.clear();
    for (int i = k; i < n; ++i) {
        const Syllable& s = l.syllables[size_t(i)];
        const size_t core = size_t(s.core);
        for (size_t p = i == k ? core : 0; p < s.phones.size(); ++p) l.rhyme += s.phones[p] + (p + 1 < s.phones.size() || i + 1 < n ? " " : "");
        // En las esdrújulas la sílaba de en medio no cuenta para la asonancia.
        if (core < s.phones.size() && !(l.ending == 2 && i == k + 1)) l.assonance += s.phones[core];
    }
}

const std::set<std::string>& directions() {
    static const std::set<std::string> k = {"risas", "silencio", "pausa", "aplausos", "instrumental", "musica", "hablado", "susurrando", "fade out", "voz en off", "guitarra", "solo de guitarra",
                                            "se repite", "repite", "repetir", "suspira", "suspiro", "gritos", "palmas", "beat", "drop"};
    return k;
}

// «que haces», «y donde estas», «con quien»: abriendo una pregunta llevan tilde, y sin ella se cantarían sin acento. Solo se
// mira el principio de cada trozo de la pregunta. «¿Que no...?» repite lo que ha dicho otro y se queda como está.
void askWithAccents(Text& line, std::vector<Notice>* notices) {
    static const std::map<std::string, Text> asks = {{"que", U"qué"}, {"como", U"cómo"}, {"cuando", U"cuándo"}, {"donde", U"dónde"}, {"adonde", U"adónde"}, {"quien", U"quién"},
                                                     {"quienes", U"quiénes"}, {"cual", U"cuál"}, {"cuales", U"cuáles"}, {"cuanto", U"cuánto"}, {"cuanta", U"cuánta"},
                                                     {"cuantos", U"cuántos"}, {"cuantas", U"cuántas"}, {"porque", U"porqué"}};
    static const std::set<std::string> before = {"a", "con", "de", "desde", "en", "hasta", "para", "pa", "por", "y", "e", "o", "pero", "oye", "dime", "entonces"};
    const auto closes = [](char32_t c) { return c == U'?' || c == U'!' || c == U'.' || c == U';' || c == U':' || c == U'…'; };
    const auto put = [&](size_t from, size_t to, const Text& want) {
        const std::string was = toUtf8(line.substr(from, to - from));
        for (size_t k = from; k < to; ++k) line[k] = isUpper(line[k]) ? upperOf(want[k - from]) : want[k - from];
        if (notices) notices->push_back({NoticeKind::Accents, 0, toUtf8(line.substr(from, to - from)), was, {}});
    };
    for (size_t end = line.find(U'?'); end != Text::npos; end = line.find(U'?', end + 1)) {
        size_t from = end;
        while (from > 0 && line[from - 1] != U'¿' && !closes(line[from - 1])) --from;
        for (size_t at = from; at < end;) {
            const size_t piece = std::min(line.find(U',', at), end);
            for (size_t i = at; i < piece;) {
                while (i < piece && !isLetter(line[i])) ++i;
                size_t j = i;
                while (j < piece && isLetter(line[j])) ++j;
                const std::string word = toUtf8(lowered(line.substr(i, j - i)));
                if (const auto it = asks.find(word); it != asks.end()) {
                    const std::string then = plainText(toUtf8(line.substr(j, piece - j)));
                    if (word == "que" && (then == "no" || then.rfind("no ", 0) == 0)) break;
                    put(i, j, it->second);
                    // «¿dónde estas?» solo puede ser el verbo.
                    size_t v = j;
                    while (v < piece && line[v] == U' ') ++v;
                    const size_t w = std::min(line.find(U' ', v), piece);
                    const std::string verb = toUtf8(lowered(line.substr(v, w - v)));
                    if (verb == "esta" || verb == "estas") put(v, w, verb == "esta" ? U"está" : U"estás");
                    break;
                }
                if (!before.count(word)) break;
                i = j;
            }
            at = piece + 1;
        }
    }
}

}  // namespace

Line readLine(const std::string& text, Accent accent, std::vector<Notice>* notices) {
    Line line;
    const Text t = cleanSpaces(toText32(text));
    // Los paréntesis son las voces de apoyo.
    std::vector<std::pair<int, Text>> groups;   // letra de la línea principal tras la que va y su texto
    Text main, group;
    int depth = 0;
    for (char32_t c : t) {
        if (c == U'(' || c == U'[') {
            if (depth++ == 0) group.clear();
            continue;
        }
        if (c == U')' || c == U']') {
            if (depth > 0 && --depth == 0) {
                groups.push_back({int(cleanSpaces(main).size()), cleanSpaces(group)});
                main += U' ';
            }
            continue;
        }
        (depth > 0 ? group : main) += c;
    }
    if (depth > 0) main += U' ' + group;   // un paréntesis que nadie cerró
    main = cleanSpaces(main);
    std::vector<std::pair<int, Text>> asides;
    for (auto& [at, g] : groups) {
        const std::string p = plainText(toUtf8(g));
        if (p.empty()) continue;
        if (directions().count(p)) {
            if (notices) notices->push_back({NoticeKind::Info, 0, "«(" + toUtf8(g) + ")» es una indicación y no se canta.", toUtf8(g), {}});
            continue;
        }
        asides.push_back({at, g});
    }
    line.text = toUtf8(main);
    askWithAccents(main, notices);
    if (plainText(line.text).empty() && !asides.empty()) {
        // Toda la línea es de los coros.
        line.background = true;
        Text all;
        for (const auto& a : asides) all += (all.empty() ? U"" : U" ") + a.second;
        line.text = toUtf8(all);
        readWords(line, all, accent, 0, notices);
        readRhyme(line);
        return line;
    }
    readWords(line, main, accent, 0, notices);
    for (char32_t c : main)
        if (c == U'?') line.question = true;
    // Cada paréntesis va detrás de la sílaba en la que acaba lo escrito antes de él.
    for (const auto& [at, g] : asides) {
        Aside a;
        a.text = toUtf8(g);
        Line inner;
        readWords(inner, g, accent, 0, notices);
        a.syllables = inner.syllables;
        if (a.syllables.empty()) continue;
        int words = 0;
        {
            Line head;
            readWords(head, cleanSpaces(main.substr(0, size_t(at))), accent, 0, nullptr);
            words = int(head.words.size());
        }
        a.after = -1;
        for (size_t i = 0; i < line.syllables.size(); ++i)
            if (line.syllables[i].word < words) a.after = int(i);
        line.asides.push_back(std::move(a));
    }
    readRhyme(line);
    return line;
}

std::string spelled(const Line& l) {
    std::string out;
    for (size_t i = 0; i < l.syllables.size(); ++i) {
        const Syllable& s = l.syllables[i];
        if (i) out += l.syllables[i - 1].wordEnd ? " " : "-";
        std::string t;
        Text x = toText32(s.text);
        for (char32_t& c : x) {
            c = s.stress ? upperOf(c) : lowerOf(c);
            if (c == U' ') c = U'_';
        }
        out += toUtf8(x);
    }
    return out;
}

// ---- Las partes ----
namespace {

struct Label {
    SectionKind kind = SectionKind::Verse;
    std::string name;            // cómo la llamó la persona, sin número
    int number = 0, times = 1;
    bool instrumental = false, known = false;
    Delivery delivery = Delivery::Auto;
    std::string rest;            // lo que sigue en la misma línea
};

const std::map<std::string, SectionKind>& labelNames() {
    using enum SectionKind;
    static const std::map<std::string, SectionKind> k = {
        {"intro", Intro}, {"introduccion", Intro}, {"entrada", Intro}, {"verso", Verse}, {"estrofa", Verse}, {"verse", Verse}, {"parte", Verse}, {"rap", Verse},
        {"pre", PreChorus}, {"precoro", PreChorus}, {"pre coro", PreChorus}, {"preestribillo", PreChorus}, {"pre estribillo", PreChorus}, {"prechorus", PreChorus},
        {"pre chorus", PreChorus}, {"subida", PreChorus}, {"coro", Chorus}, {"estribillo", Chorus}, {"chorus", Chorus}, {"hook", Chorus}, {"gancho", Chorus},
        {"refran", Chorus}, {"drop", Chorus}, {"poscoro", Chorus}, {"post coro", Chorus}, {"postcoro", Chorus}, {"post chorus", Chorus}, {"puente", Bridge},
        {"bridge", Bridge}, {"interludio", Bridge}, {"interlude", Bridge}, {"solo", Bridge}, {"instrumental", Bridge}, {"break", Bridge}, {"outro", Outro},
        {"final", Outro}, {"cierre", Outro}, {"salida", Outro}, {"coda", Outro}, {"fin", Outro}, {"end", Outro}, {"ending", Outro}};
    return k;
}

std::vector<std::string> tokensOf(const std::string& plain) {
    std::vector<std::string> v(1);
    for (char c : plain) {
        if (c == ' ') v.emplace_back();
        else v.back() += c;
    }
    std::erase_if(v, [](const std::string& s) { return s.empty(); });
    return v;
}

bool number(const std::string& s, int& n) {
    if (s.empty() || s.size() > 2 || !std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; })) return false;
    n = std::stoi(s);
    return true;
}

// «x2», «2x», «x 2», «bis», «dos veces», «se repite».
int repeatMark(const std::vector<std::string>& t, size_t i, size_t& used) {
    int n = 0;
    used = 1;
    if (t[i] == "bis" || t[i] == "repite" || t[i] == "repetir") return 2;
    if (t[i].size() >= 2 && t[i][0] == 'x' && number(t[i].substr(1), n)) return std::clamp(n, 1, 4);
    if (t[i].size() >= 2 && t[i].back() == 'x' && number(t[i].substr(0, t[i].size() - 1), n)) return std::clamp(n, 1, 4);
    if (i + 1 < t.size()) {
        used = 2;
        if (t[i] == "x" && number(t[i + 1], n)) return std::clamp(n, 1, 4);
        if (t[i + 1] == "veces" || t[i + 1] == "vez") {
            if (t[i] == "dos") return 2;
            if (t[i] == "tres") return 3;
            if (number(t[i], n)) return std::clamp(n, 1, 4);
        }
        if (t[i] == "se" && t[i + 1] == "repite") return 2;
    }
    used = 0;
    return 0;
}

}  // namespace

int takeRepeat(std::string& line) {
    const std::string s = trimmed(line);
    const size_t open = s.find_last_of("([");
    if (open != std::string::npos && (s.back() == ')' || s.back() == ']')) {
        const std::vector<std::string> t = tokensOf(plainText(s.substr(open)));
        size_t used = 0;
        if (!t.empty()) {
            const int n = repeatMark(t, 0, used);
            if (n > 0 && used == t.size()) {
                line = trimmed(s.substr(0, open));
                return n;
            }
        }
        return 1;
    }
    const size_t sp = s.find_last_of(' ');
    if (sp != std::string::npos && s.size() - sp <= 4) {
        const std::vector<std::string> t = tokensOf(plainText(s.substr(sp)));
        size_t used = 0;
        if (t.size() == 1 && t[0] != "bis" && t[0].find('x') != std::string::npos) {
            const int n = repeatMark(t, 0, used);
            if (n > 0) {
                line = trimmed(s.substr(0, sp));
                return n;
            }
        }
    }
    return 1;
}

namespace {

// Entiende el nombre de una parte: «Verso 2», «Pre-coro x2», «Coro: Ana», «Solo de guitarra».
bool parseLabel(const std::string& name, Label& out) {
    std::string head = name;
    // Lo que va tras dos puntos o un guion largo suele ser quién canta.
    for (const char* cut : {":", " - ", " – ", " — ", "|"}) {
        const size_t p = head.find(cut);
        if (p != std::string::npos && p > 0) head = head.substr(0, p);
    }
    std::vector<std::string> t = tokensOf(plainText(head));
    std::vector<std::string> all = tokensOf(plainText(name));
    for (size_t i = 0; i < all.size(); ++i) {
        size_t used = 0;
        const int n = repeatMark(all, i, used);
        if (n > 1) out.times = n;
        if (all[i] == "rapeado" || all[i] == "rapeada" || all[i] == "rap" || all[i] == "hablado" || all[i] == "hablada" || all[i] == "spoken") out.delivery = Delivery::Spoken;
        if (all[i] == "cantado" || all[i] == "cantada" || all[i] == "sung") out.delivery = Delivery::Sung;
        if (all[i] == "melodico" || all[i] == "melodica" || all[i] == "melodic") out.delivery = Delivery::Melodic;
        if (all[i] == "instrumental" || all[i] == "solo" || all[i] == "break" || all[i] == "interludio" || all[i] == "interlude") out.instrumental = true;
    }
    if (t.empty() || t.size() > 6) return false;
    const std::map<std::string, SectionKind>& names = labelNames();
    std::string one = t[0], two = t.size() > 1 ? t[0] + " " + t[1] : "";
    size_t used = 1;
    if (names.count(two)) {
        out.name = two;
        used = 2;
    } else if (names.count(one)) out.name = one;
    else if (one.size() > 1 && one.back() == 's' && names.count(one.substr(0, one.size() - 1))) out.name = one.substr(0, one.size() - 1);
    else {
        // «Verso1», «Segunda estrofa», «Primer verso»
        while (!one.empty() && std::isdigit((unsigned char)one.back())) one.pop_back();
        static const std::map<std::string, int> ord = {{"primer", 1}, {"primera", 1}, {"segundo", 2}, {"segunda", 2}, {"tercer", 3}, {"tercera", 3}, {"ultimo", 9}, {"ultima", 9}};
        if (names.count(one) && one != t[0]) {
            out.name = one;
            number(t[0].substr(one.size()), out.number);
        } else if (t.size() > 1 && ord.count(t[0]) && names.count(t[1])) {
            out.name = t[1];
            out.number = ord.at(t[0]);
            used = 2;
        } else return false;
    }
    out.kind = names.at(out.name);
    for (size_t i = used; i < t.size(); ++i) {
        int n = 0;
        if (number(t[i], n) && out.number == 0 && !(i > 0 && t[i - 1] == "x")) out.number = n;
    }
    out.known = true;
    return true;
}

// Si la línea es el nombre de una parte. Fuera de los corchetes hay que ser prudente: «Solo» también es una letra.
bool labelOf(const std::string& raw, Label& out, bool& bracket) {
    std::string s = trimmed(raw);
    while (!s.empty() && (s[0] == '#' || s[0] == '*' || s[0] == '>' || s[0] == '_')) s = trimmed(s.substr(1));
    while (!s.empty() && (s.back() == '*' || s.back() == '_')) s.pop_back();
    s = trimmed(s);
    bracket = false;
    if (s.empty()) return false;
    if (s[0] == '[' || s[0] == '{') {
        const size_t end = s.find(s[0] == '[' ? ']' : '}');
        if (end == std::string::npos) return false;
        bracket = true;
        out.rest = trimmed(s.substr(end + 1));
        out.name = trimmed(s.substr(1, end - 1));
        if (parseLabel(out.name, out)) {
            const std::vector<std::string> t = tokensOf(plainText(out.rest));   // «[Coro] x2»
            size_t used = 0;
            const int n = t.empty() ? 0 : repeatMark(t, 0, used);
            if (n > 0 && used == t.size()) {
                out.times = n;
                out.rest.clear();
            }
        }
        return true;
    }
    if (s[0] == '(' && s.back() == ')') {
        const std::string in = s.substr(1, s.size() - 2);
        Label l;
        if (tokensOf(plainText(in)).size() <= 3 && parseLabel(in, l)) {
            out = l;
            return true;
        }
        return false;
    }
    const size_t colon = s.find(':');
    const std::string head = colon == std::string::npos ? s : s.substr(0, colon);
    const std::vector<std::string> t = tokensOf(plainText(head));
    if (t.empty() || t.size() > 4) return false;
    Label l;
    if (!parseLabel(head, l)) return false;
    // Todas las palabras de la línea tienen que ser de la etiqueta («Coro de ángeles» es letra).
    for (const std::string& w : t) {
        int n = 0;
        size_t used = 0;
        const bool fine = number(w, n) || repeatMark({w}, 0, used) > 0 || w == "x" || labelNames().count(w) || w == "de" || w == "guitarra" || w == "primer" || w == "primera" ||
                          w == "segundo" || w == "segunda" || w == "tercer" || w == "tercera" || w == "ultimo" || w == "ultima" || w == "coro" || w == "estribillo" || w == "chorus" ||
                          w == "se" || w == "repite" || w == "bis" || (std::isdigit((unsigned char)w.back()) && labelNames().count(w.substr(0, w.size() - 1)));
        if (!fine) return false;
    }
    if (colon == std::string::npos) {
        static const std::set<std::string> risky = {"solo", "final", "fin", "parte", "rap", "drop", "pre", "end", "entrada", "salida", "subida", "gancho", "break", "coda"};
        const Text u = toText32(head);
        const bool shout = std::none_of(u.begin(), u.end(), [](char32_t c) { return isLetter(c) && !isUpper(c); });
        if (risky.count(l.name) && !shout && l.number == 0) return false;
    }
    out = l;
    if (colon != std::string::npos) {
        out.rest = trimmed(s.substr(colon + 1));
        const std::vector<std::string> r = tokensOf(plainText(out.rest));
        size_t used = 0;
        const int n = r.empty() ? 0 : repeatMark(r, 0, used);
        if (n > 0 && used == r.size()) {
            out.times = n;
            out.rest.clear();
        }
    }
    return true;
}

// Una línea de acordes copiada con la letra: «Am  F  C  G» o «LAm  FA  DO  SOL7».
bool chordLine(const std::string& s) {
    int n = 0;
    bool plain = true;                  // todo nombres de nota, sin nada que diga que son acordes: «la la la» se canta
    std::set<std::string> notes;
    std::string w;
    const auto check = [&] {
        if (w.empty()) return true;
        size_t i = 1;
        const std::string low = plainText(w);
        bool spanish = false;
        for (const char* note : {"sol", "do", "re", "mi", "fa", "la", "si"})
            if (!spanish && low.rfind(note, 0) == 0) spanish = true, i = std::string(note).size(), notes.insert(note);
        if (spanish && (w.size() > i || (std::isupper((unsigned char)w[0]) && std::isupper((unsigned char)w[1])))) plain = false;
        if (!spanish && (w[0] < 'A' || w[0] > 'G')) return false;
        if (!spanish) plain = false;
        if (i < w.size() && (w[i] == '#' || w[i] == 'b')) ++i;
        static const std::set<std::string> tails = {"", "m", "7", "m7", "maj7", "maj", "dim", "aug", "sus", "sus2", "sus4", "add9", "9", "m9", "6", "m6", "5", "7M", "m7b5", "-", "+", "min"};
        std::string t = w.substr(i);
        const size_t slash = t.find('/');
        if (slash != std::string::npos) t = t.substr(0, slash);
        if (!tails.count(t)) return false;
        ++n;
        return true;
    };
    for (char c : s) {
        if (c == ' ' || c == '\t' || c == '|' || c == '-') {
            if (!check()) return false;
            w.clear();
        } else w += c;
    }
    return check() && n >= 2 && !(plain && (notes.size() < 2 || s.find("  ") == std::string::npos));
}

struct Stanza {
    std::vector<Line> lines;
    std::vector<std::string> plain;
    int source = 0;
};

double alike(const Stanza& a, const Stanza& b) {
    size_t same = 0;
    for (const std::string& x : a.plain) same += std::count(b.plain.begin(), b.plain.end(), x) > 0 ? 1 : 0;
    const size_t n = std::max(a.plain.size(), b.plain.size());
    return n ? double(same) / double(n) : 0;
}

// Sin líneas en blanco: se corta por los trozos que se repiten y, donde no los hay, de cuatro en cuatro (o donde
// cambia la rima).
std::vector<Stanza> cutBlock(const Stanza& s) {
    const size_t n = s.lines.size();
    std::vector<int> tag(n, -1);
    // El trozo repetido más largo de al menos dos líneas.
    size_t bestLen = 0, bestAt = 0;
    for (size_t i = 0; i < n; ++i)
        for (size_t j = i + 2; j < n; ++j) {
            size_t k = 0;
            while (j + k < n && i + k < j && s.plain[i + k] == s.plain[j + k]) ++k;
            if (k >= 2 && k > bestLen) bestLen = k, bestAt = i;
        }
    if (bestLen >= 2)
        for (size_t j = 0; j + bestLen <= n;) {
            bool same = true;
            for (size_t k = 0; k < bestLen; ++k) same = same && s.plain[bestAt + k] == s.plain[j + k];
            if (same) {
                for (size_t k = 0; k < bestLen; ++k) tag[j + k] = int(j);
                j += bestLen;
            } else ++j;
        }
    std::vector<Stanza> out;
    size_t free = 0;
    for (size_t i = 0; i < n; ++i) {
        bool start = i == 0 || tag[i] != tag[i - 1];
        if (tag[i] < 0) {
            if (start) free = 0;
            const size_t left = [&] {
                size_t k = i;
                while (k < n && tag[k] < 0) ++k;
                return k - i;
            }();
            if (free > 0 && free % 4 == 0 && left >= 2) start = true;
            ++free;
        }
        if (start) {
            out.emplace_back();
            out.back().source = s.lines[i].source;
        }
        out.back().lines.push_back(s.lines[i]);
        out.back().plain.push_back(s.plain[i]);
    }
    return out;
}

// Reparte las estrofas en partes cuando la letra no las trae marcadas.
void propose(std::vector<Stanza> st, Lyrics& out) {
    if (st.size() == 1 && st[0].lines.size() > 6) st = cutBlock(st[0]);
    const size_t n = st.size();
    std::vector<int> group(n, -1);
    std::vector<int> size;
    for (size_t i = 0; i < n; ++i) {
        for (size_t j = 0; j < i && group[i] < 0; ++j)
            if (alike(st[i], st[j]) >= 0.6) group[i] = group[j];
        if (group[i] < 0) {
            group[i] = int(size.size());
            size.push_back(0);
        }
        ++size[size_t(group[i])];
    }
    // El estribillo: lo que más se repite; si nada se repite, la estrofa con más pinta de estribillo.
    int chorus = -1, pre = -1;
    double best = 0;
    for (size_t g = 0; g < size.size(); ++g) {
        if (size[g] < 2) continue;
        size_t first = 0;
        while (group[first] != int(g)) ++first;
        const double score = size[g] * 10 + double(std::min<size_t>(st[first].lines.size(), 8)) + double(first) * 0.1;
        if (score > best) best = score, chorus = int(g);
    }
    std::string how;
    if (chorus >= 0) {
        how = "lo que se repite es el estribillo";
        // Otra estrofa repetida justo delante del estribillo es el preestribillo.
        for (size_t i = 0; i + 1 < n; ++i)
            if (group[i + 1] == chorus && group[i] != chorus && size[size_t(group[i])] >= 2) pre = group[i];
    } else if (n >= 2) {
        double top = -1e9;
        size_t at = 1;
        double mean = 0;
        for (const Stanza& s : st)
            for (const Line& l : s.lines) mean += double(l.syllables.size());
        int total = 0;
        for (const Stanza& s : st) total += int(s.lines.size());
        mean /= std::max(1, total);
        for (size_t i = 0; i < n; ++i) {
            double sc = 0, len = 0;
            for (size_t a = 0; a < st[i].plain.size(); ++a) {
                len += double(st[i].lines[a].syllables.size());
                for (size_t b = a + 1; b < st[i].plain.size(); ++b) {
                    if (st[i].plain[a] == st[i].plain[b]) sc += 4;
                    else if (!tokensOf(st[i].plain[a]).empty() && !tokensOf(st[i].plain[b]).empty() && tokensOf(st[i].plain[a])[0] == tokensOf(st[i].plain[b])[0]) sc += 0.7;
                    if (st[i].lines[a].rhyme == st[i].lines[b].rhyme) sc += 0.3;
                }
            }
            sc += (mean - len / double(std::max<size_t>(1, st[i].plain.size()))) * 0.35;   // el estribillo suele ir más corto
            if (st[i].lines.size() >= 3 && st[i].lines.size() <= 8) sc += 1;
            if (i == 0) sc -= 2;
            if (i == n - 1 && n > 2) sc -= 0.5;
            if (sc > top) top = sc, at = i;
        }
        chorus = group[at];
        how = "no se repite ninguna estrofa y he elegido como estribillo la más corta y pegadiza";
    } else {
        chorus = st[0].lines.size() <= 6 ? group[0] : -1;
        how = "es una sola estrofa";
    }
    int seenChorus = 0;
    size_t lastChorus = 0;
    for (size_t i = 0; i < n; ++i)
        if (group[i] == chorus) lastChorus = i;
    for (size_t i = 0; i < n; ++i) {
        LyricSection s;
        s.proposed = true;
        const size_t lines = st[i].lines.size();
        if (group[i] == chorus) {
            s.kind = SectionKind::Chorus;
            ++seenChorus;
        } else if (group[i] == pre || (lines <= 2 && i + 1 < n && group[i + 1] == chorus && i > 0 && group[i - 1] != chorus)) s.kind = SectionKind::PreChorus;
        else if (i == 0 && lines <= 2 && n > 2) s.kind = SectionKind::Intro;
        else if (i == n - 1 && lines <= 2 && n > 2) s.kind = SectionKind::Outro;
        else if (seenChorus >= 2 && i < lastChorus && lines <= 6) s.kind = SectionKind::Bridge;
        else s.kind = SectionKind::Verse;
        s.lines = st[i].lines;
        // Dos estrofas de verso seguidas son un solo verso más largo.
        LyricSection* prev = out.sections.empty() ? nullptr : &out.sections.back();
        if (prev && prev->kind == SectionKind::Verse && s.kind == SectionKind::Verse && prev->lines.size() + lines <= 8) {
            prev->lines.back().stanzaEnd = true;
            prev->lines.insert(prev->lines.end(), s.lines.begin(), s.lines.end());
            continue;
        }
        out.sections.push_back(std::move(s));
    }
    Notice note;
    note.kind = NoticeKind::Form;
    note.text = "La letra no trae sus partes marcadas y las he puesto yo: " + how + ". Puedes cambiarlas escribiendo [Verso], [Estribillo], [Puente]... encima de cada una.";
    out.notices.push_back(std::move(note));
}

void nameSections(Lyrics& l) {
    // Los solos se cuentan aparte de los puentes con letra.
    std::array<int, size_t(SectionKind::Count) + 1> total{}, seen{};
    const auto slot = [](const LyricSection& s) { return s.instrumental && s.kind == SectionKind::Bridge ? size_t(SectionKind::Count) : size_t(s.kind); };
    for (const LyricSection& s : l.sections)
        if (s.sameAs < 0) ++total[slot(s)];
    for (size_t i = 0; i < l.sections.size(); ++i) {
        LyricSection& s = l.sections[i];
        if (s.sameAs >= 0) {
            s.title = l.sections[size_t(s.sameAs)].title;
            continue;
        }
        s.title = s.instrumental && s.kind == SectionKind::Bridge ? "Solo" : beat::sectionName(s.kind);
        const int k = ++seen[slot(s)];
        if (total[slot(s)] > 1) s.title += " " + std::to_string(k);
    }
}

void rhymeScheme(LyricSection& s) {
    char next = 'A';
    std::vector<Line>& v = s.lines;
    for (Line& l : v) l.scheme = '-';
    for (size_t i = 0; i < v.size(); ++i) {
        // La rima se oye en las cuatro líneas de antes.
        for (size_t j = i; j-- > 0 && i - j <= 4;) {
            const bool same = v[i].rhyme == v[j].rhyme || (v[i].assonance == v[j].assonance && v[i].ending == v[j].ending);
            if (!same || v[i].assonance.empty()) continue;
            if (v[j].scheme == '-') v[j].scheme = next <= 'Z' ? next++ : 'Z';
            v[i].scheme = v[j].scheme;
            break;
        }
    }
    // Las letras en el orden en que aparecen.
    std::map<char, char> order;
    for (Line& l : v)
        if (l.scheme != '-' && !order.count(l.scheme)) order.emplace(l.scheme, char('A' + order.size()));
    for (Line& l : v)
        if (l.scheme != '-') l.scheme = order[l.scheme];
}

// Las líneas del texto, con cualquier salto de línea (\n, \r\n o \r).
}  // namespace

std::vector<std::string> rowsOf(const std::string& text) {
    std::vector<std::string> rows(1);
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n') continue;
            rows.emplace_back();
        } else if (text[i] == '\n') rows.emplace_back();
        else rows.back() += text[i];
    }
    return rows;
}

std::string lyricLine(const std::string& lyrics, int source) {
    const std::vector<std::string> rows = rowsOf(lyrics);
    return source >= 1 && size_t(source) <= rows.size() ? rows[size_t(source) - 1] : std::string();
}

std::string withLyricLine(const std::string& lyrics, int source, const std::string& line) {
    std::vector<std::string> rows = rowsOf(lyrics);
    if (source < 1 || size_t(source) > rows.size()) return lyrics;
    rows[size_t(source) - 1] = line;
    std::string out;
    for (size_t i = 0; i < rows.size(); ++i) out += (i ? "\n" : "") + rows[i];
    return out;
}

Lyrics readLyrics(const std::string& text, Accent accent) {
    Lyrics out;
    if (trimmed(text).empty()) {
        out.error = "Falta la letra. Escríbela o pégala, con una frase en cada línea.";
        return out;
    }
    const std::vector<std::string> rows = rowsOf(text);
    if (rows.size() > 600) {
        out.error = "La letra es demasiado larga para una canción (más de 600 líneas). Pega solo la de una.";
        return out;
    }
    struct Block {
        Label label;
        bool marked = false;
        std::vector<Stanza> stanzas;
        int source = 0;
    };
    std::vector<Block> blocks(1);
    bool gap = true;
    for (size_t i = 0; i < rows.size(); ++i) {
        const int source = int(i) + 1;
        std::string row = trimmed(rows[i]);
        const std::string plain = plainText(row);
        if (plain.empty()) {
            const bool divider = row.find_first_not_of("-_=*~. ") == std::string::npos;   // vacía o «-----»
            if (divider) gap = true;
            else {
                std::vector<Notice> n;
                readLine(row, accent, &n);
                for (Notice& x : n) {
                    x.source = source;
                    out.notices.push_back(std::move(x));
                }
            }
            continue;
        }
        if (chordLine(row)) {
            if (std::none_of(out.notices.begin(), out.notices.end(), [](const Notice& n) { return n.word == "acordes"; }))
                out.notices.push_back({NoticeKind::Info, source, "He saltado las líneas de acordes: la armonía la pone la instrumental.", "acordes", {}});
            continue;
        }
        // «Título: ...», «Autor: ...»
        const size_t colon = row.find(':');
        if (colon != std::string::npos && blocks.size() == 1 && blocks[0].stanzas.empty()) {
            const std::string k = plainText(row.substr(0, colon));
            static const std::set<std::string> meta = {"titulo", "title", "autor", "autora", "artista", "letra", "genero", "estilo", "bpm", "tempo", "tono", "tonalidad", "musica", "compositor"};
            if (meta.count(k) && !trimmed(row.substr(colon + 1)).empty()) {
                if (k == "titulo" || k == "title") out.title = trimmed(row.substr(colon + 1));
                continue;
            }
            if (meta.count(k)) continue;
        }
        Label label;
        bool bracket = false;
        if (labelOf(row, label, bracket)) {
            if (!label.known) {
                out.notices.push_back({NoticeKind::Info, source, "«[" + label.name + "]» no es una parte de las que conozco: no se canta y sigo con la parte en la que estaba.", label.name, {}});
                if (trimmed(label.rest).empty()) continue;
                row = label.rest;
            } else {
                blocks.emplace_back();
                blocks.back().label = label;
                blocks.back().marked = true;
                blocks.back().source = source;
                gap = true;
                if (label.rest.empty()) continue;
                row = label.rest;
            }
        }
        std::string body = row;
        const int times = takeRepeat(body);
        if (trimmed(plainText(body)).empty()) {
            // Un «(x2)» solo: se repite la estrofa de encima.
            Block& b = blocks.back();
            if (times > 1 && !b.stanzas.empty()) {
                const Stanza s = b.stanzas.back();
                for (int k = 1; k < times; ++k) b.stanzas.push_back(s);
            }
            continue;
        }
        std::vector<Notice> n;
        Line line = readLine(body, accent, &n);
        for (Notice& x : n) {
            x.source = source;
            const bool dup = x.kind != NoticeKind::Info && std::any_of(out.notices.begin(), out.notices.end(), [&](const Notice& y) { return y.kind == x.kind && y.word == x.word; });
            if (!dup) out.notices.push_back(std::move(x));
        }
        if (line.syllables.empty()) continue;
        line.source = source;
        Block& b = blocks.back();
        if (gap || b.stanzas.empty()) {
            b.stanzas.emplace_back();
            b.stanzas.back().source = source;
        }
        gap = false;
        for (int k = 0; k < times; ++k) {
            b.stanzas.back().lines.push_back(line);
            b.stanzas.back().plain.push_back(plainText(line.text));
        }
    }
    const auto put = [&](const Block& b, SectionKind kind) {
        LyricSection s;
        s.kind = kind;
        s.delivery = b.label.delivery;
        for (int k = 0; k < std::max(1, b.label.times); ++k)
            for (const Stanza& st : b.stanzas) {
                s.lines.insert(s.lines.end(), st.lines.begin(), st.lines.end());
                s.lines.back().stanzaEnd = true;
            }
        if (!s.lines.empty()) s.lines.back().stanzaEnd = false;
        s.times = std::max(1, b.label.times);
        out.sections.push_back(std::move(s));
    };
    out.marked = blocks.size() > 1;
    if (!out.marked) {
        if (blocks[0].stanzas.empty()) {
            out.error = "En la letra no he encontrado nada que se pueda cantar. Escríbela con palabras, una frase en cada línea.";
            return out;
        }
        propose(blocks[0].stanzas, out);
    } else {
        // Lo que va suelto antes de la primera parte: un título si es una línea, o un verso.
        const Block& first = blocks[0];
        if (!first.stanzas.empty()) {
            const bool title = first.stanzas.size() == 1 && first.stanzas[0].lines.size() == 1 && first.stanzas[0].lines[0].words.size() <= 7;
            if (title) {
                if (out.title.empty()) out.title = first.stanzas[0].lines[0].text;
                out.notices.push_back({NoticeKind::Info, first.stanzas[0].source, "«" + out.title + "» va suelto antes de la primera parte: lo tomo como título y no se canta.", {}, {}});
            } else {
                put(first, SectionKind::Verse);
                out.sections.back().proposed = true;
            }
        }
        std::vector<std::pair<Label, size_t>> done;   // etiquetas con letra y su parte
        for (size_t i = 1; i < blocks.size(); ++i) {
            const Block& b = blocks[i];
            if (!b.stanzas.empty()) {
                put(b, b.label.kind);
                done.push_back({b.label, out.sections.size() - 1});
                continue;
            }
            // Una parte sin letra: la misma de antes («[Coro]» a secas) o un trozo instrumental.
            // Con número: la que lo lleve escrito; si ninguna, la que ocupe ese puesto; y si no hay tantas, la última («[Estribillo 3]» y
            // solo hay uno: es ese). Sin número, la última.
            int from = -1, last = -1, place = 0, inPlace = -1;
            for (const auto& [l, at] : done)
                if (l.kind == b.label.kind && !b.label.instrumental) {
                    if (b.label.number > 0 && l.number == b.label.number) from = int(at);
                    if (++place == b.label.number) inPlace = int(at);
                    last = int(at);
                }
            if (from < 0) from = b.label.number == 0 ? last : b.label.kind == SectionKind::Chorus ? (inPlace >= 0 ? inPlace : last) : -1;
            if (from >= 0 && (b.label.kind == SectionKind::Chorus || b.label.kind == SectionKind::PreChorus || b.label.number > 0)) {
                LyricSection s = out.sections[size_t(from)];
                while (s.sameAs >= 0) {
                    from = s.sameAs;
                    s = out.sections[size_t(from)];
                }
                if (b.label.times > 1 && s.times == 1) {
                    const std::vector<Line> once = s.lines;
                    for (int k = 1; k < b.label.times; ++k) s.lines.insert(s.lines.end(), once.begin(), once.end());
                    s.times = b.label.times;
                }
                s.sameAs = from;
                out.sections.push_back(std::move(s));
                continue;
            }
            if (b.label.kind == SectionKind::Chorus || b.label.kind == SectionKind::Verse || b.label.kind == SectionKind::PreChorus) {
                out.notices.push_back({NoticeKind::Form, b.source, "La parte «" + b.label.name + "» está vacía y no hay otra igual antes: la salto.", {}, {}});
                continue;
            }
            LyricSection s;
            s.kind = b.label.kind;
            s.instrumental = true;
            out.sections.push_back(std::move(s));
        }
    }
    if (out.lines() == 0) {
        out.sections.clear();
        out.error = "En la letra no he encontrado nada que se pueda cantar. Escríbela con palabras, una frase en cada línea.";
        return out;
    }
    // Partes con la misma letra: comparten melodía.
    for (size_t i = 0; i < out.sections.size(); ++i) {
        LyricSection& s = out.sections[i];
        if (s.sameAs >= 0 || s.lines.empty()) continue;
        for (size_t j = 0; j < i; ++j) {
            const LyricSection& o = out.sections[j];
            if (o.sameAs >= 0 || o.kind != s.kind || o.lines.size() != s.lines.size()) continue;
            bool same = true;
            for (size_t k = 0; k < s.lines.size() && same; ++k) same = plainText(s.lines[k].text) == plainText(o.lines[k].text);
            if (same) {
                s.sameAs = int(j);
                break;
            }
        }
    }
    for (LyricSection& s : out.sections) rhymeScheme(s);
    nameSections(out);
    joinAccentNotices(out.notices);
    return out;
}

std::string withMarks(const std::string& lyrics, const Lyrics& read) {
    std::map<int, std::string> before;   // delante de qué línea va cada nombre
    const std::vector<std::string> rows = rowsOf(lyrics);
    for (const LyricSection& s : read.sections) {
        if (s.lines.empty()) continue;
        int row = s.lines.front().source;
        while (row > 1 && row <= int(rows.size()) && chordLine(rows[size_t(row) - 2])) --row;   // con sus acordes, que van encima
        before.emplace(row, s.title);
    }
    std::string out;
    for (size_t i = 0; i < rows.size(); ++i) {
        if (i) out += "\n";
        if (const auto it = before.find(int(i) + 1); it != before.end()) {
            if (i && !trimmed(rows[i - 1]).empty()) out += "\n";
            out += "[" + it->second + "]\n";
        }
        out += rows[i];
    }
    return out;
}

std::string Lyrics::toText() const {
    std::string out;
    for (const LyricSection& s : sections) {
        if (!out.empty()) out += "\n";
        out += "[" + s.title + "]\n";
        if (s.sameAs >= 0 && s.times == sections[size_t(s.sameAs)].times && s.kind == SectionKind::Chorus) continue;   // el nombre basta
        for (const Line& l : s.lines) {
            // Los paréntesis vuelven a su sitio: detrás de la palabra que los lleva.
            std::string t;
            if (l.background) t = "(" + l.text + ")";
            else {
                std::vector<std::string> words(1);
                for (char c : l.text) {
                    if (c == ' ') words.emplace_back();
                    else words.back() += c;
                }
                const bool match = words.size() == l.words.size();
                std::string front;
                for (const Aside& a : l.asides) {
                    if (a.after < 0) front += "(" + a.text + ") ";
                    else words[match ? size_t(l.syllables[size_t(a.after)].word) : words.size() - 1] += " (" + a.text + ")";
                }
                t = front;
                for (size_t i = 0; i < words.size(); ++i) t += (i ? " " : "") + words[i];
            }
            out += t + "\n";
            if (l.stanzaEnd) out += "\n";
        }
    }
    return out;
}

}  // namespace surge::song
