// SURGE · Composicion (1.7). Ver compose.h.
#include "services/compose/compose.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <functional>

#include "dsp/instruments/instrument.h"

namespace surge::compose {

namespace {

int pcOf(int p) { return ((p % 12) + 12) % 12; }

// Grados de la escala mayor y de la menor natural (las fundamentales de los grados).
constexpr int kMajorSteps[7] = {0, 2, 4, 5, 7, 9, 11};
constexpr int kMinorSteps[7] = {0, 2, 3, 5, 7, 8, 10};

const char* const kSharpNames[12] = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
const char* const kSpanishNames[12] = {"Do", "Do#", "Re", "Mib", "Mi", "Fa", "Fa#", "Sol", "Lab", "La", "Sib", "Si"};

const char* suffixOf(Quality q) {
    switch (q) {
        case Quality::Major: return "";
        case Quality::Minor: return "m";
        case Quality::Dim: return "dim";
        case Quality::Aug: return "aug";
        case Quality::Sus2: return "sus2";
        case Quality::Sus4: return "sus4";
        case Quality::Dom7: return "7";
        case Quality::Maj7: return "maj7";
        case Quality::Min7: return "m7";
        case Quality::HalfDim7: return "m7b5";
        case Quality::Dim7: return "dim7";
        case Quality::Add9: return "add9";
        default: return "";
    }
}

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Sufijo de calidad. 'minorBase': la base ya es menor (grado en minuscula o "m" en el nombre).
bool parseSuffix(const std::string& sfx, bool minorBase, Quality& q) {
    const std::string s = sfx;
    if (s.empty()) {
        q = minorBase ? Quality::Minor : Quality::Major;
        return true;
    }
    struct S {
        const char* t;
        Quality major, minor;
    };
    static const S table[] = {
        {"maj7", Quality::Maj7, Quality::Maj7}, {"M7", Quality::Maj7, Quality::Maj7},
        {"m7b5", Quality::HalfDim7, Quality::HalfDim7}, {"\xC3\xB8" "7", Quality::HalfDim7, Quality::HalfDim7},
        {"\xC3\xB8", Quality::HalfDim7, Quality::HalfDim7}, {"dim7", Quality::Dim7, Quality::Dim7},
        {"\xC2\xB0" "7", Quality::Dim7, Quality::Dim7}, {"o7", Quality::Dim7, Quality::Dim7},
        {"dim", Quality::Dim, Quality::Dim}, {"\xC2\xB0", Quality::Dim, Quality::Dim}, {"o", Quality::Dim, Quality::Dim},
        {"aug", Quality::Aug, Quality::Aug}, {"+", Quality::Aug, Quality::Aug},
        {"sus2", Quality::Sus2, Quality::Sus2}, {"sus4", Quality::Sus4, Quality::Sus4}, {"sus", Quality::Sus4, Quality::Sus4},
        {"add9", Quality::Add9, Quality::Add9}, {"m7", Quality::Min7, Quality::Min7}, {"min7", Quality::Min7, Quality::Min7},
        {"7", Quality::Dom7, Quality::Min7}, {"m", Quality::Minor, Quality::Minor}, {"min", Quality::Minor, Quality::Minor},
    };
    for (const S& t : table)
        if (s == t.t) {
            q = minorBase ? t.minor : t.major;
            return true;
        }
    return false;
}

// Numero romano (I..VII) al principio de 's': devuelve el grado 0..6 y cuantos caracteres ocupa; -1 si no hay.
int romanPrefix(const std::string& s, size_t& len, bool& upper) {
    static const char* const romans[7] = {"vii", "iii", "vi", "iv", "ii", "v", "i"};
    static const int degrees[7] = {6, 2, 5, 3, 1, 4, 0};
    const std::string l = lower(s);
    for (int k = 0; k < 7; ++k) {
        const size_t n = std::char_traits<char>::length(romans[k]);
        if (l.compare(0, n, romans[k]) == 0) {
            // Todo en mayusculas o todo en minusculas.
            bool allUp = true, allLow = true;
            for (size_t i = 0; i < n; ++i) {
                allUp = allUp && std::isupper(static_cast<unsigned char>(s[i]));
                allLow = allLow && std::islower(static_cast<unsigned char>(s[i]));
            }
            if (!allUp && !allLow) return -1;
            len = n;
            upper = allUp;
            return degrees[k];
        }
    }
    return -1;
}

// Nombre de nota al principio (Do Re Mi Fa Sol La Si o C D E F G A B, con # o b). -1 si no hay.
int notePrefix(const std::string& s, size_t& len) {
    struct N {
        const char* t;
        int pc;
        bool caseSensitive;
    };
    static const N names[] = {{"sol", 7, false}, {"do", 0, false}, {"re", 2, false}, {"mi", 4, false},
                              {"fa", 5, false},  {"la", 9, false}, {"si", 11, false}, {"C", 0, true},
                              {"D", 2, true},    {"E", 4, true},   {"F", 5, true},   {"G", 7, true},
                              {"A", 9, true},    {"B", 11, true}};
    const std::string l = lower(s);
    for (const N& n : names) {
        const size_t L = std::char_traits<char>::length(n.t);
        if (n.caseSensitive ? s.compare(0, L, n.t) == 0 : l.compare(0, L, n.t) == 0) {
            int pc = n.pc;
            size_t i = L;
            if (i < s.size() && s[i] == '#') {
                ++pc;
                ++i;
            } else if (i < s.size() && s[i] == 'b') {  // ningun sufijo empieza por b: siempre es bemol
                --pc;
                ++i;
            }
            len = i;
            return pcOf(pc);
        }
    }
    return -1;
}

bool parseToken(const std::string& tok, int key, bool minorKey, Chord& c, std::string& error) {
    std::string body = tok, slash;
    const size_t sl = tok.find('/');
    if (sl != std::string::npos) {
        body = tok.substr(0, sl);
        slash = tok.substr(sl + 1);
    }
    size_t i = 0;
    int accidental = 0;
    while (i < body.size() && (body[i] == 'b' || body[i] == '#')) {
        accidental += body[i] == '#' ? 1 : -1;
        ++i;
    }
    size_t len = 0;
    bool upper = false;
    const int degree = romanPrefix(body.substr(i), len, upper);
    if (degree >= 0) {
        const int* steps = minorKey ? kMinorSteps : kMajorSteps;
        c.root = pcOf(key + steps[degree] + accidental);
        if (!parseSuffix(body.substr(i + len), !upper, c.quality)) {
            error = "No entiendo el acorde '" + tok + "'";
            return false;
        }
    } else {
        if (accidental != 0) {
            error = "No entiendo el acorde '" + tok + "'";
            return false;
        }
        const int pc = notePrefix(body, len);
        if (pc < 0 || !parseSuffix(body.substr(len), false, c.quality)) {
            error = "No entiendo el acorde '" + tok + "' (ejemplos: I V vi IV, Am F C G, Lam Fa Do Sol)";
            return false;
        }
        c.root = pc;
    }
    c.bass = -1;
    if (!slash.empty()) {
        size_t bl = 0;
        bool up = false;
        const int deg = romanPrefix(slash, bl, up);
        if (deg >= 0 && bl == slash.size()) {
            c.bass = pcOf(key + (minorKey ? kMinorSteps : kMajorSteps)[deg]);
            return true;
        }
        bl = 0;
        const int b = notePrefix(slash, bl);
        if (b < 0 || bl != slash.size()) {
            error = "No entiendo el bajo de '" + tok + "'";
            return false;
        }
        c.bass = b;
    }
    return true;
}

// Ritmo de tresillo (3+3+2) en semicorcheas de un compas de 4/4.
constexpr int kTresillo[6] = {0, 3, 6, 8, 11, 14};

}  // namespace

std::vector<int> chordIntervals(Quality q) {
    switch (q) {
        case Quality::Major: return {0, 4, 7};
        case Quality::Minor: return {0, 3, 7};
        case Quality::Dim: return {0, 3, 6};
        case Quality::Aug: return {0, 4, 8};
        case Quality::Sus2: return {0, 2, 7};
        case Quality::Sus4: return {0, 5, 7};
        case Quality::Dom7: return {0, 4, 7, 10};
        case Quality::Maj7: return {0, 4, 7, 11};
        case Quality::Min7: return {0, 3, 7, 10};
        case Quality::HalfDim7: return {0, 3, 6, 10};
        case Quality::Dim7: return {0, 3, 6, 9};
        case Quality::Add9: return {0, 4, 7, 14};
        default: return {0, 4, 7};
    }
}

std::vector<int> chordPitchClasses(const Chord& c) {
    std::vector<int> v;
    for (int i : chordIntervals(c.quality)) v.push_back(pcOf(c.root + i));
    return v;
}

std::string chordName(const Chord& c) {
    std::string s = std::string(kSharpNames[pcOf(c.root)]) + suffixOf(c.quality);
    if (c.bass >= 0) s += std::string("/") + kSharpNames[pcOf(c.bass)];
    return s;
}

std::string chordNameSpanish(const Chord& c) {
    std::string s = std::string(kSpanishNames[pcOf(c.root)]) + suffixOf(c.quality);
    if (c.bass >= 0) s += std::string("/") + kSpanishNames[pcOf(c.bass)];
    return s;
}

bool isMinorScale(pitch::Scale s) {
    return !(s == pitch::Scale::Major || s == pitch::Scale::MajorPentatonic || s == pitch::Scale::Chromatic);
}

bool parseProgression(const std::string& text, int key, pitch::Scale scale, std::vector<Chord>& out,
                      std::string& error) {
    out.clear();
    std::string tok;
    std::vector<std::string> toks;
    for (size_t i = 0; i <= text.size(); ++i) {
        const char ch = i < text.size() ? text[i] : ' ';
        if (ch == ' ' || ch == ',' || ch == '|' || ch == '-' || ch == '\t' || ch == ';') {
            if (!tok.empty()) toks.push_back(tok);
            tok.clear();
        } else {
            tok += ch;
        }
    }
    if (toks.empty()) {
        error = "Escribe la progresion (por ejemplo I V vi IV o Am F C G)";
        return false;
    }
    if (toks.size() > 32) {
        error = "Como mucho 32 acordes";
        return false;
    }
    for (const std::string& t : toks) {
        if (t.size() > 16) {
            error = "Acorde demasiado largo";
            return false;
        }
        Chord c;
        if (!parseToken(t, key, isMinorScale(scale), c, error)) return false;
        out.push_back(c);
    }
    return true;
}

std::string fixLowercaseProgression(const std::string& lower, bool minorKey) {
    // Calidad diatonica de cada grado: 0 mayor, 1 menor, 2 disminuido.
    static const int majQ[7] = {0, 1, 1, 0, 0, 1, 2};
    static const int minQ[7] = {1, 2, 0, 1, 1, 0, 0};
    std::string out, tok;
    auto flush = [&](char sep) {
        if (!tok.empty()) {
            size_t i = 0;
            std::string acc;
            while (i < tok.size() && (tok[i] == 'b' || tok[i] == '#') && i + 1 < tok.size() &&
                   (tok[i + 1] == 'i' || tok[i + 1] == 'v' || tok[i + 1] == 'b' || tok[i + 1] == '#'))
                acc += tok[i++];
            size_t len = 0;
            bool up = false;
            const int deg = romanPrefix(tok.substr(i), len, up);
            const std::string rest = tok.substr(i + len);
            Quality q;
            std::string fixed;
            if (deg >= 0 && (rest.empty() || rest.find('/') == 0 || parseSuffix(rest, false, q))) {
                std::string roman = tok.substr(i, len);
                const int quality = (minorKey ? minQ : majQ)[deg];
                if (quality == 0)
                    for (char& ch : roman) ch = char(std::toupper(static_cast<unsigned char>(ch)));
                std::string sfx = rest;
                if (quality == 2 && (sfx.empty() || sfx[0] == '/')) sfx = "dim" + sfx;
                fixed = acc + roman + sfx;
            } else if (tok[0] >= 'a' && tok[0] <= 'g' &&
                       !(tok.compare(0, 2, "do") == 0 || tok.compare(0, 2, "re") == 0 || tok.compare(0, 2, "fa") == 0)) {
                // "am", "f#m7", "bbmaj7", "c/e": nombre en ingles.
                std::string t = tok;
                t[0] = char(std::toupper(static_cast<unsigned char>(t[0])));
                const size_t sl = t.find('/');
                if (sl != std::string::npos && sl + 1 < t.size())
                    t[sl + 1] = char(std::toupper(static_cast<unsigned char>(t[sl + 1])));
                fixed = t;
            } else {
                fixed = tok;
            }
            out += fixed;
        }
        tok.clear();
        if (sep) out += sep;
    };
    for (char ch : lower) {
        if (ch == ' ' || ch == ',' || ch == '-' || ch == '|')
            flush(ch);
        else
            tok += ch;
    }
    flush(0);
    return out;
}

const std::vector<ProgressionPreset>& progressionPresets() {
    static const std::vector<ProgressionPreset> p = {
        {"pop", "Pop (la de siempre)", "I V vi IV", "i VI III VII"},
        {"urbano", "Urbano / reggaeton", "vi IV I V", "i VII VI VII"},
        {"balada", "Balada", "I vi IV V", "i VI iv V"},
        {"andaluza", "Cadencia andaluza", "vi V IV III", "i VII VI V"},
        {"emotivo", "Emotivo", "IV I V vi", "VI III VII i"},
        {"jazz", "Jazz (ii-V-I)", "ii7 V7 Imaj7 Imaj7", "ii\xC3\xB8" "7 V7 i7 i7"},
    };
    return p;
}

std::vector<std::vector<int>> voiceLead(const std::vector<Chord>& chords, int voices, int lo, int hi) {
    voices = std::clamp(voices, 3, 5);
    lo = std::clamp(lo, 0, 115);
    if (hi - lo < 12) hi = lo + 12;
    hi = std::min({hi, 127, lo + 36});  // como mucho tres octavas (la busqueda prueba todas las combinaciones)
    std::vector<std::vector<int>> out;
    std::vector<int> prev;
    const double center = 0.5 * (lo + hi);
    for (const Chord& c : chords) {
        const std::vector<int> pcs = chordPitchClasses(c);
        // Notas obligatorias: fundamental, tercera (o la nota suspendida) y la septima o la novena si las hay.
        // La quinta (indice 2) puede faltar.
        std::vector<int> must;
        for (size_t k = 0; k < pcs.size(); ++k)
            if (k != 2 || pcs.size() == 3) must.push_back(pcs[k]);
        if (int(must.size()) > voices) must.resize(size_t(voices));
        std::vector<int> pool;
        for (int n = lo; n <= hi; ++n)
            if (std::find(pcs.begin(), pcs.end(), pcOf(n)) != pcs.end()) pool.push_back(n);
        const int bassPc = c.bass >= 0 ? c.bass : -1;
        std::vector<int> best;
        double bestCost = 1e18;
        std::vector<int> pick;
        // Todas las combinaciones de 'voices' notas del acorde dentro del rango (como mucho unas pocas centenas).
        std::function<void(size_t)> rec = [&](size_t from) {
            if (int(pick.size()) == voices) {
                for (int m : must)
                    if (std::none_of(pick.begin(), pick.end(), [&](int n) { return pcOf(n) == m; })) return;
                for (size_t k = 1; k < pick.size(); ++k)
                    if (pick[k] - pick[k - 1] > 12) return;  // sin huecos de mas de una octava
                if (bassPc >= 0 && pcOf(pick[0]) != bassPc && std::find(pcs.begin(), pcs.end(), bassPc) != pcs.end())
                    return;  // "C/E": la voz grave toca el bajo pedido si es nota del acorde
                double cost = 0;
                if (prev.empty()) {
                    double mean = 0;
                    for (int n : pick) mean += n;
                    mean /= double(pick.size());
                    cost = std::fabs(mean - center) + (pcOf(pick[0]) == pcs[0] ? 0.0 : 4.0) +
                           0.2 * double(pick.back() - pick.front());
                } else {
                    for (size_t k = 0; k < pick.size(); ++k) cost += std::abs(pick[k] - prev[std::min(k, prev.size() - 1)]);
                    double mean = 0;
                    for (int n : pick) mean += n;
                    cost += 0.1 * std::fabs(mean / double(pick.size()) - center);
                }
                // Doblar la tercera suena peor que doblar la fundamental.
                int thirds = 0;
                for (int n : pick) thirds += pcOf(n) == pcs[1] ? 1 : 0;
                if (thirds > 1) cost += 1.5;
                if (cost < bestCost - 1e-9) {
                    bestCost = cost;
                    best = pick;
                }
                return;
            }
            for (size_t k = from; k < pool.size(); ++k) {
                if (pool.size() - k < size_t(voices) - pick.size()) break;
                pick.push_back(pool[k]);
                rec(k + 1);
                pick.pop_back();
            }
        };
        rec(0);
        if (best.empty()) {
            // Rango demasiado estrecho: posicion cerrada desde la fundamental mas grave posible.
            int n = lo;
            while (pcOf(n) != pcs[0]) ++n;
            best.push_back(n);
            for (int k = 1; k < voices; ++k) {
                int m = best.back() + 1;
                while (pcOf(m) != pcs[size_t(k) % pcs.size()]) ++m;
                best.push_back(m);
            }
        }
        prev = best;
        out.push_back(best);
    }
    return out;
}

Grid gridOf(const Project& p) {
    Grid g;
    g.samplesPerBeat = p.samplesPerBeat() * (4.0 / std::max(1, p.timeSigDen));
    g.beatsPerBar = std::max(1, p.timeSigNum);
    return g;
}

// ---- Ritmos de acordes ----

const char* chordRhythmKey(ChordRhythm r) {
    static const char* const k[] = {"sostenidos", "blancas", "negras", "corcheas", "arpegio", "tresillo"};
    return k[std::clamp(int(r), 0, int(ChordRhythm::Count) - 1)];
}
const char* chordRhythmName(ChordRhythm r) {
    static const char* const k[] = {"Sostenidos (un acorde largo)", "Blancas (2 por compas)", "Negras (4 por compas)",
                                    "Corcheas", "Arpegio (nota a nota)", "Tresillo 3+3+2 (urbano)"};
    return k[std::clamp(int(r), 0, int(ChordRhythm::Count) - 1)];
}
bool chordRhythmFromKey(const std::string& k, ChordRhythm& out) {
    const std::string l = lower(k);
    for (int i = 0; i < int(ChordRhythm::Count); ++i)
        if (l == chordRhythmKey(ChordRhythm(i))) {
            out = ChordRhythm(i);
            return true;
        }
    return false;
}

std::vector<MidiNote> chordPart(const std::vector<Chord>& chords, const std::vector<std::vector<int>>& voicings,
                                const Grid& g, int barsPerChord, ChordRhythm rhythm, int velocity) {
    std::vector<MidiNote> out;
    barsPerChord = std::clamp(barsPerChord, 1, 8);
    const double spanBeats = double(barsPerChord * g.beatsPerBar);
    auto add = [&](double startBeat, double lenBeats, int pitch, int vel) {
        MidiNote n;
        n.start = g.at(startBeat);
        n.length = std::max<int64_t>(16, g.at(startBeat + lenBeats) - n.start);
        n.pitch = std::clamp(pitch, 0, 127);
        n.velocity = std::clamp(vel, 1, 127);
        out.push_back(n);
    };
    for (size_t ci = 0; ci < chords.size() && ci < voicings.size(); ++ci) {
        const double t0 = double(ci) * spanBeats;
        const std::vector<int>& v = voicings[ci];
        switch (rhythm) {
            case ChordRhythm::Sustained:
                for (int p : v) add(t0, spanBeats, p, velocity);
                break;
            case ChordRhythm::Half:
            case ChordRhythm::Quarter:
            case ChordRhythm::Eighths: {
                const double step = rhythm == ChordRhythm::Half ? 2.0 : rhythm == ChordRhythm::Quarter ? 1.0 : 0.5;
                const double len = rhythm == ChordRhythm::Half ? 1.95 : step * 0.85;
                for (double b = 0; b < spanBeats - 1e-9; b += step) {
                    const bool onBeat = std::fabs(b - std::round(b)) < 1e-9 && int(std::lround(b)) % 2 == 0;
                    for (int p : v) add(t0 + b, len, p, onBeat ? velocity : velocity - 14);
                }
                break;
            }
            case ChordRhythm::Arpeggio: {
                // Sube y baja por la disposicion en corcheas.
                std::vector<int> seq = v;
                for (int k = int(v.size()) - 2; k >= 1; --k) seq.push_back(v[size_t(k)]);
                int i = 0;
                for (double b = 0; b < spanBeats - 1e-9; b += 0.5, ++i)
                    add(t0 + b, 0.5, seq[size_t(i) % seq.size()], i % 2 == 0 ? velocity : velocity - 12);
                break;
            }
            case ChordRhythm::Tresillo: {
                for (int bar = 0; bar < barsPerChord; ++bar)
                    for (int k = 0; k < 6; ++k) {
                        const int s16 = kTresillo[k];
                        if (s16 >= g.beatsPerBar * 4) continue;
                        const int next = k + 1 < 6 ? kTresillo[k + 1] : 16;
                        const double len = (next - s16) * 0.25 * 0.8;
                        for (int p : v) add(t0 + bar * g.beatsPerBar + s16 * 0.25, len, p, k % 3 == 0 ? velocity : velocity - 10);
                    }
                break;
            }
            default: break;
        }
    }
    return out;
}

// ---- Bajo ----

const char* bassStyleKey(BassStyle b) {
    static const char* const k[] = {"fundamental", "corcheas", "octavas", "tresillo"};
    return k[std::clamp(int(b), 0, int(BassStyle::Count) - 1)];
}
const char* bassStyleName(BassStyle b) {
    static const char* const k[] = {"Fundamental (una nota por acorde)", "Corcheas", "Octavas", "Tresillo 3+3+2"};
    return k[std::clamp(int(b), 0, int(BassStyle::Count) - 1)];
}
bool bassStyleFromKey(const std::string& k, BassStyle& out) {
    const std::string l = lower(k);
    for (int i = 0; i < int(BassStyle::Count); ++i)
        if (l == bassStyleKey(BassStyle(i))) {
            out = BassStyle(i);
            return true;
        }
    return false;
}

std::vector<MidiNote> bassPart(const std::vector<Chord>& chords, const Grid& g, int barsPerChord, BassStyle style,
                               int velocity) {
    std::vector<MidiNote> out;
    barsPerChord = std::clamp(barsPerChord, 1, 8);
    const double span = double(barsPerChord * g.beatsPerBar);
    auto add = [&](double b, double len, int pitch, int vel) {
        MidiNote n;
        n.start = g.at(b);
        n.length = std::max<int64_t>(16, g.at(b + len) - n.start);
        n.pitch = pitch;
        n.velocity = std::clamp(vel, 1, 127);
        out.push_back(n);
    };
    for (size_t ci = 0; ci < chords.size(); ++ci) {
        const int pc = chords[ci].bass >= 0 ? chords[ci].bass : chords[ci].root;
        const int root = 36 + pcOf(pc);  // Do2..Si2
        const double t0 = double(ci) * span;
        switch (style) {
            case BassStyle::Root: add(t0, span * 0.97, root, velocity); break;
            case BassStyle::Eighths:
            case BassStyle::Octaves: {
                int i = 0;
                for (double b = 0; b < span - 1e-9; b += 0.5, ++i) {
                    const int p = style == BassStyle::Octaves && i % 2 == 1 ? root + 12 : root;
                    add(t0 + b, 0.42, p, i % 2 == 0 ? velocity : velocity - 15);
                }
                break;
            }
            case BassStyle::Tresillo:
                for (int bar = 0; bar < barsPerChord; ++bar)
                    for (int k = 0; k < 6; ++k) {
                        const int s16 = kTresillo[k];
                        if (s16 >= g.beatsPerBar * 4) continue;
                        const int next = k + 1 < 6 ? kTresillo[k + 1] : 16;
                        add(t0 + bar * g.beatsPerBar + s16 * 0.25, (next - s16) * 0.25 * 0.85, root,
                            k % 3 == 0 ? velocity : velocity - 12);
                    }
                break;
            default: break;
        }
    }
    return out;
}

// ---- Bateria ----

const char* drumStyleKey(DrumStyle s) {
    static const char* const k[] = {"reggaeton", "trap", "boombap", "pop", "house", "rock"};
    return k[std::clamp(int(s), 0, int(DrumStyle::Count) - 1)];
}
const char* drumStyleName(DrumStyle s) {
    static const char* const k[] = {"Reggaeton (dembow)", "Trap", "Boom bap", "Pop", "House", "Rock"};
    return k[std::clamp(int(s), 0, int(DrumStyle::Count) - 1)];
}
int drumStyleBpm(DrumStyle s) {
    static const int b[] = {95, 140, 90, 110, 124, 120};
    return b[std::clamp(int(s), 0, int(DrumStyle::Count) - 1)];
}
bool drumStyleFromKey(const std::string& k, DrumStyle& out) {
    std::string l = lower(k);
    l.erase(std::remove(l.begin(), l.end(), ' '), l.end());
    if (l == "dembow" || l == "regueton" || l == "reguetón") l = "reggaeton";
    if (l == "boom-bap") l = "boombap";
    for (int i = 0; i < int(DrumStyle::Count); ++i)
        if (l == drumStyleKey(DrumStyle(i))) {
            out = DrumStyle(i);
            return true;
        }
    return false;
}

namespace {

struct Lane {
    int note;
    const char* steps;  // 16 semicorcheas: 'X' acento, 'x' normal, 'o' suave, '.' nada
};
struct Pattern {
    std::vector<Lane> lanes;
};

const Pattern& patternOf(DrumStyle s) {
    using namespace surge::gm;
    static const std::array<Pattern, size_t(DrumStyle::Count)> p = {{
        // Reggaeton: bombo a negras y caja en el dembow (3+3+2).
        {{{Kick, "X...x...X...x..."}, {Snare, "...x..x....x..x."}, {HatClosed, "o.o.o.o.o.o.o.o."}}},
        // Trap (medio tiempo): caja y palmas en el 3, charles a corcheas con redobles (se anaden con la semilla).
        {{{Kick, "X......x..x....."}, {Snare, "........X......."}, {Clap, "........X......."}, {HatClosed, "x.o.x.o.x.o.x.o."}}},
        // Boom bap.
        {{{Kick, "X.......x.x....."}, {Snare, "....X..o....X..o"}, {HatClosed, "x.o.x.o.x.o.x.o."}}},
        // Pop.
        {{{Kick, "X.......x..x...."}, {Snare, "....X.......X..."}, {HatClosed, "x.o.x.o.x.o.x.o."}}},
        // House: bombo a negras, palmas en 2 y 4, charles abierto a contratiempo.
        {{{Kick, "X...X...X...X..."}, {Clap, "....X.......X..."}, {HatOpen, "..x...x...x...x."}, {HatClosed, ".o.o.o.o.o.o.o.o"}}},
        // Rock.
        {{{Kick, "X.....x.X......."}, {Snare, "....X.......X..."}, {HatClosed, "X.x.X.x.X.x.X.x."}}},
    }};
    return p[size_t(std::clamp(int(s), 0, int(DrumStyle::Count) - 1))];
}

}  // namespace

std::vector<MidiNote> drumPart(DrumStyle style, const Grid& g, const DrumOptions& o) {
    using namespace surge::gm;
    std::vector<MidiNote> out;
    Rng rng(o.seed);
    const int bars = std::clamp(o.bars, 1, 64);
    const int steps = std::min(16, g.beatsPerBar * 4);
    const double stepBeats = 0.25;
    const float swing = std::clamp(o.swing, 0.0f, 1.0f);
    const float hum = std::clamp(o.humanize, 0.0f, 1.0f);
    auto add = [&](int bar, double step, int note, int vel) {
        // Swing: las semicorcheas pares de cada corchea (1, 3, 5...) se retrasan hasta 1/3 de semicorchea.
        double s = step;
        const double frac = s - std::floor(s);
        if (frac < 1e-9 && (int(s) % 2) == 1) s += swing / 3.0;
        MidiNote n;
        n.start = g.at(double(bar * g.beatsPerBar) + s * stepBeats);
        n.length = g.at(0.25) / 2;
        n.pitch = note;
        const int jitter = int(std::lround((rng.unit() * 2.0f - 1.0f) * hum * 18.0f));
        n.velocity = std::clamp(vel + jitter, 1, 127);
        out.push_back(n);
    };
    const Pattern& pat = patternOf(style);
    const bool crashes = style == DrumStyle::Rock || style == DrumStyle::Pop || style == DrumStyle::House;
    for (int bar = 0; bar < bars; ++bar) {
        const bool fillBar = o.fills && bars >= 2 && (bar % 4 == 3 || bar == bars - 1) && !(bars < 4 && bar != bars - 1);
        const int fillFrom = fillBar ? std::max(0, steps - 4) : steps;  // ultimo tiempo
        for (const Lane& ln : pat.lanes) {
            for (int s = 0; s < steps; ++s) {
                const char c = ln.steps[s];
                if (c == '.') continue;
                // En el compas de redoble, la caja, el bombo y las palmas del ultimo tiempo los hace el redoble.
                if (s >= fillFrom && ln.note != HatClosed && ln.note != HatOpen) continue;
                const int vel = c == 'X' ? 118 : c == 'x' ? 100 : 72;
                add(bar, s, ln.note, vel);
            }
        }
        // Platillo al empezar cada grupo de 4 compases (despues de un redoble) en los estilos que lo usan.
        if (crashes && o.fills && (bar == 0 || bar % 4 == 0)) add(bar, 0, Crash, 108);
        // Trap: redobles de charles con la semilla (un tiempo de cada dos, de media).
        if (style == DrumStyle::Trap) {
            for (int beat = 0; beat < g.beatsPerBar; ++beat) {
                if (beat * 4 >= fillFrom) break;
                const int r = rng.below(6);
                if (r == 0) {  // semicorcheas
                    for (int k = 1; k < 4; k += 2) add(bar, beat * 4 + k, HatClosed, 70);
                } else if (r == 1) {  // tresillo de semicorcheas en el segundo medio tiempo
                    for (int k = 0; k < 3; ++k) add(bar, beat * 4 + 2 + k * (2.0 / 3.0), HatClosed, 64 + k * 8);
                } else if (r == 2) {  // fusas al final del tiempo
                    for (int k = 0; k < 4; ++k) add(bar, beat * 4 + 2 + k * 0.5, HatClosed, 60 + k * 10);
                }
            }
            if (rng.below(3) == 0) add(bar, 14, HatOpen, 84);
        }
        if (fillBar) {
            if (style == DrumStyle::Trap) {
                // Redoble de caja en fusas.
                for (int k = 0; k < 8; ++k) add(bar, fillFrom + k * 0.5, Snare, 60 + k * 7);
            } else if (style == DrumStyle::Reggaeton) {
                // Dembow con el bombo y la caja juntos en el ultimo tiempo.
                for (int k : {0, 2, 3}) add(bar, fillFrom + k, Snare, 96 + k * 6);
                add(bar, fillFrom, Kick, 110);
            } else {
                const int kind = rng.below(3);
                if (kind == 0) {
                    for (int k = 0; k < 4; ++k) add(bar, fillFrom + k, Snare, 84 + k * 10);
                } else if (kind == 1) {
                    const int toms[4] = {TomHigh, TomHiMid, TomLow, TomLowFloor};
                    for (int k = 0; k < 4; ++k) add(bar, fillFrom + k, toms[k], 100 + k * 5);
                } else {
                    add(bar, fillFrom, Snare, 96);
                    add(bar, fillFrom + 1, Snare, 80);
                    add(bar, fillFrom + 2, TomHiMid, 104);
                    add(bar, fillFrom + 3, TomLowFloor, 112);
                }
                add(bar, fillFrom, Kick, 104);
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const MidiNote& a, const MidiNote& b) {
        return a.start != b.start ? a.start < b.start : a.pitch < b.pitch;
    });
    return out;
}

// ---- Melodia ----

namespace {

using Cell = std::vector<int>;  // duraciones en semicorcheas; negativo = silencio; suma 16

const std::vector<Cell>& cells(int level) {
    static const std::vector<Cell> low = {{8, 8}, {4, 4, 8}, {12, 4}, {8, 4, -4}, {6, 2, 8}, {-4, 4, 8}};
    static const std::vector<Cell> mid = {{4, 4, 4, 4}, {6, 2, 4, 4}, {4, 2, 2, 8}, {2, 2, 4, 4, 4},
                                          {4, 4, 6, 2}, {-2, 2, 4, 4, 4}, {3, 3, 2, 8}};
    static const std::vector<Cell> high = {{2, 2, 2, 2, 4, 4}, {3, 3, 2, 2, 2, 4}, {2, 2, 2, 2, 2, 2, 4},
                                           {-2, 2, 2, 2, 4, 2, 2}, {3, 3, 2, 4, 4}, {2, 2, 4, 2, 2, 4}};
    return level <= 0 ? low : level == 1 ? mid : high;
}
const std::vector<Cell>& cadenceCells() {
    static const std::vector<Cell> c = {{4, 4, 8}, {8, 8}, {2, 2, 4, 8}, {4, 12}};
    return c;
}

Cell pickCell(Rng& rng, float density) {
    int level = density < 0.34f ? 0 : density < 0.67f ? 1 : 2;
    // A veces una celda del nivel vecino, para que no suene mecanico.
    const int r = rng.below(5);
    if (r == 0 && level > 0) --level;
    else if (r == 1 && level < 2) ++level;
    const auto& v = cells(level);
    return v[size_t(rng.below(int(v.size())))];
}

}  // namespace

std::vector<MidiNote> melodyPart(const std::vector<Chord>& chords, const Grid& g, int barsPerChord, int key,
                                 pitch::Scale scale, const MelodyOptions& o) {
    std::vector<MidiNote> out;
    if (chords.empty()) return out;
    barsPerChord = std::clamp(barsPerChord, 1, 8);
    const int low = std::clamp(std::min(o.low, o.high - 12), 0, 115);
    const int high = std::clamp(std::max(o.high, low + 12), 12, 127);
    const int bars = int(chords.size()) * barsPerChord;
    const int s16PerBar = g.beatsPerBar * 4;
    Rng rng(o.seed);
    pitch::Scale melodic = isMinorScale(scale) ? pitch::Scale::Minor : pitch::Scale::Major;
    if (scale == pitch::Scale::HarmonicMinor) melodic = pitch::Scale::HarmonicMinor;
    const uint16_t mask = pitch::scaleMask(melodic, key);
    auto inScale = [&](int p) { return ((mask >> pcOf(p)) & 1u) != 0; };
    auto chordAt = [&](int bar) -> const Chord& { return chords[size_t(std::clamp(bar / barsPerChord, 0, int(chords.size()) - 1))]; };
    auto isChordTone = [&](const Chord& c, int p) {
        for (int pc : chordPitchClasses(c))
            if (pc == pcOf(p)) return true;
        return false;
    };

    // Ritmo: frases de 4 compases. Compases 1 y 3 con el motivo, 2 con otra celda, 4 la cadencia.
    std::vector<Cell> rhythm(static_cast<size_t>(bars));
    Cell motifA = pickCell(rng, o.density), motifB = pickCell(rng, o.density);
    Cell answerA = pickCell(rng, o.density), answerB = pickCell(rng, o.density);
    for (int b = 0; b < bars; ++b) {
        const int phrase = b / 4, pos = b % 4;
        const bool sectionB = phrase % 4 == 2;
        const Cell& motif = sectionB ? motifB : motifA;
        const Cell& answer = sectionB ? answerB : answerA;
        const bool last = b == bars - 1 || pos == 3;
        if (last) rhythm[size_t(b)] = cadenceCells()[size_t(rng.below(int(cadenceCells().size())))];
        else if (pos == 0 || pos == 2) rhythm[size_t(b)] = motif;
        else rhythm[size_t(b)] = answer;
        // Compases que no son de 4/4: se recorta o rellena la celda.
        Cell& c = rhythm[size_t(b)];
        int sum = 0;
        Cell fixed;
        for (int d : c) {
            const int ad = std::abs(d);
            if (sum + ad > s16PerBar) break;
            fixed.push_back(d);
            sum += ad;
        }
        if (sum < s16PerBar) fixed.push_back(s16PerBar - sum);
        c = fixed;
    }

    // Contorno de cada frase: 0 arco (sube y baja), 1 baja, 2 sube y se queda.
    std::vector<int> contour(static_cast<size_t>(bars / 4 + 1));
    for (int& c : contour) c = rng.below(3);

    const int center = (low + high) / 2;
    int prev = center;
    {
        // Primera nota: nota del primer acorde mas cercana al centro del rango.
        int best = center, bd = 99;
        for (int p = low; p <= high; ++p)
            if (isChordTone(chords[0], p) && std::abs(p - center) < bd) {
                bd = std::abs(p - center);
                best = p;
            }
        prev = best;
    }
    int prevInterval = 0, repeats = 0;
    std::vector<std::vector<int>> barPitches(static_cast<size_t>(bars));
    for (int b = 0; b < bars; ++b) {
        const int phrase = b / 4, pos = b % 4;
        const bool finalBar = b == bars - 1;
        const Cell& cell = rhythm[size_t(b)];
        // Repeticion del motivo: el compas 3 de la frase repite el dibujo del 1 (transportado si cambia el acorde).
        const bool repeatMotif = pos == 2 && b >= 2 && barPitches[size_t(b - 2)].size() == size_t(std::count_if(
                                                           cell.begin(), cell.end(), [](int d) { return d > 0; }));
        int shift = 0;
        if (repeatMotif) {
            const int r0 = chordAt(b - 2).root, r1 = chordAt(b).root;
            shift = pcOf(r1 - r0);
            if (shift > 6) shift -= 12;
        }
        int t16 = 0, noteIdx = 0;
        const int nNotes = int(std::count_if(cell.begin(), cell.end(), [](int d) { return d > 0; }));
        for (int d : cell) {
            const int dur = std::abs(d);
            if (d < 0) {
                t16 += dur;
                continue;
            }
            const Chord& ch = chordAt(b);
            const bool strong = t16 % 8 == 0 || dur >= 6;
            const bool lastNote = finalBar && noteIdx == nNotes - 1;
            const bool phraseEnd = pos == 3 && noteIdx == nNotes - 1;
            int chosen = -1;
            if (repeatMotif) {
                int cand = barPitches[size_t(b - 2)][size_t(noteIdx)] + shift;
                while (cand > high) cand -= 12;
                while (cand < low) cand += 12;
                // Se ajusta a la escala y, en los tiempos fuertes, al acorde.
                const bool ok = strong ? isChordTone(ch, cand) : (inScale(cand) || isChordTone(ch, cand));
                if (ok && std::abs(cand - prev) <= 7) chosen = cand;
            }
            if (lastNote) {
                // Final: la tonica mas cercana (o, si el ultimo acorde no la tiene, su fundamental).
                const int target = isChordTone(ch, key) ? pcOf(key) : ch.root;
                int best = -1, bd = 99;
                for (int p = low; p <= high; ++p)
                    if (pcOf(p) == target && std::abs(p - prev) < bd) {
                        bd = std::abs(p - prev);
                        best = p;
                    }
                if (best >= 0) chosen = best;
            }
            if (chosen < 0) {
                const int dir = [&] {
                    const int c = contour[size_t(phrase)];
                    const float progress = float(pos * 16 + t16) / 64.0f;
                    if (c == 0) return progress < 0.5f ? 1 : -1;
                    if (c == 1) return -1;
                    return progress < 0.6f ? 1 : 0;
                }();
                double bestCost = 1e9;
                for (int p = low; p <= high; ++p) {
                    const bool ct = isChordTone(ch, p);
                    if (strong || phraseEnd) {
                        if (!ct) continue;
                    } else if (!inScale(p) && !ct) {
                        continue;
                    }
                    const int iv = p - prev;
                    const int aiv = std::abs(iv);
                    if (aiv > 12) continue;
                    double cost = strong ? aiv * 0.6 : (aiv <= 2 ? aiv * 0.4 : aiv * 1.2);
                    if (aiv > 7) cost += 6.0;
                    if (aiv == 0) cost += repeats >= 1 ? 6.0 : 1.5;
                    // Tras un salto, mejor volver por grados en sentido contrario.
                    if (std::abs(prevInterval) > 4 && iv * prevInterval > 0) cost += 5.0;
                    if (dir != 0 && iv * dir < 0) cost += 1.5;
                    if (phraseEnd && !finalBar) {
                        // Final de frase abierto: tercera o quinta del acorde.
                        const int rel = pcOf(p - ch.root);
                        if (rel == 0) cost += 2.0;
                    }
                    // Lejos del centro del rango cuesta un poco mas.
                    cost += 0.08 * std::abs(p - center);
                    cost += rng.unit() * 2.5;
                    if (cost < bestCost) {
                        bestCost = cost;
                        chosen = p;
                    }
                }
                if (chosen < 0) chosen = prev;
            }
            prevInterval = chosen - prev;
            repeats = chosen == prev ? repeats + 1 : 0;
            prev = chosen;
            barPitches[size_t(b)].push_back(chosen);
            MidiNote n;
            n.start = g.at(double(b * g.beatsPerBar) + t16 * 0.25);
            n.length = std::max<int64_t>(16, int64_t(double(g.at(dur * 0.25)) * 0.94));
            n.pitch = chosen;
            const int accent = strong ? 6 : -6;
            n.velocity = std::clamp(o.velocity + accent + int(std::lround((rng.unit() - 0.5f) * 10.0f)), 1, 127);
            out.push_back(n);
            t16 += dur;
            ++noteIdx;
        }
    }
    return out;
}

// ---- En el proyecto ----

const char* partKindKey(PartKind k) {
    static const char* const v[] = {"acordes", "bajo", "bateria", "melodia"};
    return v[std::clamp(int(k), 0, int(PartKind::Count) - 1)];
}
const char* partKindName(PartKind k) {
    static const char* const v[] = {"Acordes", "Bajo", "Bateria", "Melodia"};
    return v[std::clamp(int(k), 0, int(PartKind::Count) - 1)];
}

bool keyFromProject(const Project& p, int& key, pitch::Scale& scale) {
    key = 0;
    scale = pitch::Scale::Major;
    if (p.key.empty()) return false;
    int k = 0;
    pitch::Scale sc = pitch::Scale::Major;
    if (!pitch::parseKey(p.key, k, sc)) return false;
    key = k;
    scale = sc == pitch::Scale::Chromatic ? pitch::Scale::Major : sc;
    return true;
}

int partBars(const Settings& s, size_t chords) {
    return int(chords) * std::clamp(s.barsPerChord, 1, 8) * std::clamp(s.repeats, 1, 16);
}

bool buildPart(PartKind kind, const Settings& s, const Grid& g, std::vector<MidiNote>& out, std::string& error) {
    out.clear();
    std::vector<Chord> chords;
    if (!parseProgression(s.progression, s.key, s.scale, chords, error)) return false;
    std::vector<Chord> all;
    for (int r = 0; r < std::clamp(s.repeats, 1, 16); ++r) all.insert(all.end(), chords.begin(), chords.end());
    const int bpc = std::clamp(s.barsPerChord, 1, 8);
    switch (kind) {
        case PartKind::Chords: out = chordPart(all, voiceLead(all), g, bpc, s.chordRhythm); break;
        case PartKind::Bass: out = bassPart(all, g, bpc, s.bassStyle); break;
        case PartKind::Drums: {
            DrumOptions o = s.drums;
            o.bars = partBars(s, chords.size());
            out = drumPart(s.drumStyle, g, o);
            break;
        }
        case PartKind::Melody: out = melodyPart(all, g, bpc, s.key, s.scale, s.melody); break;
        default: error = "Parte desconocida"; return false;
    }
    if (out.empty()) {
        error = "No ha salido ninguna nota";
        return false;
    }
    return true;
}

bool addPartToProject(Project& p, PartKind kind, const Settings& s, int64_t at, const std::string& trackId,
                      const std::string& replaceClipId, PartResult& out, std::string& error) {
    out = PartResult{};
    std::vector<MidiNote> notes;
    const Grid g = gridOf(p);
    if (!buildPart(kind, s, g, notes, error)) return false;
    std::vector<Chord> chords;
    parseProgression(s.progression, s.key, s.scale, chords, error);
    const int64_t length = std::max<int64_t>(1, g.at(double(partBars(s, chords.size()) * g.beatsPerBar)));
    const std::string clipName = std::string(partKindName(kind)) + (kind == PartKind::Drums ? std::string(" ") + drumStyleName(s.drumStyle) : "");
    // Sustituir las notas de un clip que ya existe.
    if (!replaceClipId.empty())
        for (Track& t : p.tracks)
            for (Clip& c : t.clips)
                if (c.id == replaceClipId && c.midi && t.isInstrument()) {
                    c.notes = notes;
                    c.offset = 0;
                    c.length = length;
                    c.name = clipName;
                    out.trackId = t.id;
                    out.clipId = c.id;
                    out.notes = notes.size();
                    return true;
                }
    Track* t = p.findTrack(trackId);
    if (!t || !t->isInstrument()) {
        static const char* const names[] = {"Acordes", "Bajo", "Bateria", "Melodia"};
        const InstrumentType type = kind == PartKind::Drums ? InstrumentType::Drums : InstrumentType::Synth;
        Track& nt = edit::addInstrumentTrack(p, names[int(kind)], type);
        if (kind == PartKind::Chords) nt.instrument.params = synthPreset("pad");
        if (kind == PartKind::Bass) {
            nt.instrument.params = synthPreset("bass");
            nt.role = TrackRole::Bass;
            nt.color = 0x60A5FA;
        }
        if (kind == PartKind::Melody) {
            nt.instrument.params = synthPreset("lead");
            nt.color = 0xC084FC;
        }
        out.newTrack = true;
        t = &nt;
    }
    const std::string tid = t->id;
    const std::string cid = edit::addMidiClip(p, tid, std::max<int64_t>(0, at), length, clipName);
    Clip* c = p.findClip(cid);
    if (!c) {
        error = "No se pudo crear el clip";
        return false;
    }
    c->notes = notes;
    out.trackId = tid;
    out.clipId = cid;
    out.notes = notes.size();
    return true;
}

}  // namespace surge::compose
