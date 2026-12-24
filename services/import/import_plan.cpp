#include "services/import/import_plan.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <utility>

#include "services/projects/project_zip.h"

namespace surge::import {

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string stemOf(const std::string& fileName) {
    const size_t dot = fileName.rfind('.');
    return dot == std::string::npos || dot == 0 ? fileName : fileName.substr(0, dot);
}

// Quita las tildes para comparar palabras ("batería" = "bateria"). Solo las letras latinas de dos bytes.
std::string plain(const std::string& text) {
    static const std::map<std::string, char> kFlat = {{"á", 'a'}, {"é", 'e'}, {"í", 'i'}, {"ó", 'o'}, {"ú", 'u'}, {"ü", 'u'}, {"ñ", 'n'}, {"Á", 'a'}, {"É", 'e'},
                                                      {"Í", 'i'}, {"Ó", 'o'}, {"Ú", 'u'}, {"Ñ", 'n'}, {"ã", 'a'}, {"õ", 'o'}, {"ç", 'c'}, {"â", 'a'}, {"ê", 'e'}};
    const std::string s = composed(text);
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (static_cast<unsigned char>(s[i]) >= 0xC3 && i + 1 < s.size())
            if (const auto it = kFlat.find(s.substr(i, 2)); it != kFlat.end()) {
                out += it->second;
                ++i;
                continue;
            }
        out += s[i];
    }
    return lower(out);
}

bool isSep(char c) { return c == ' ' || c == '_' || c == '-' || c == '.' || c == ',' || c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}' || c == '+' || c == '&'; }

std::vector<std::string> words(const std::string& s) {
    std::vector<std::string> out;
    std::string w;
    for (char c : s + " ") {
        if (!isSep(c)) {
            w += c;
        } else if (!w.empty()) {
            out.push_back(w);
            w.clear();
        }
    }
    return out;
}

bool digits(const std::string& s) { return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c) != 0; }); }

// "100bpm", "bpm100" o "100" seguido de "bpm". 'used' = cuantas palabras ocupa.
double bpmAt(const std::vector<std::string>& w, size_t i, int& used) {
    const std::string a = lower(w[i]);
    double v = 0;
    used = 1;
    if (a.size() > 3 && a.ends_with("bpm") && digits(a.substr(0, a.size() - 3)))
        v = std::atof(a.c_str());
    else if (a.size() > 3 && a.starts_with("bpm") && digits(a.substr(3)))
        v = std::atof(a.c_str() + 3);
    else if (i + 1 < w.size() && ((digits(a) && lower(w[i + 1]) == "bpm") || (a == "bpm" && digits(w[i + 1])))) {
        v = std::atof(digits(a) ? a.c_str() : w[i + 1].c_str());
        used = 2;
    }
    return v >= 40 && v <= 250 ? v : 0;
}

bool ignored(const std::string& name) { return name.empty() || name[0] == '.' || name == "__MACOSX" || name == "Thumbs.db" || name == "desktop.ini"; }

}  // namespace

std::string composed(const std::string& s) {
    // Letra + acento combinado (U+0300..U+0327) -> la letra de Latin-1, que en UTF-8 es C3 y un byte.
    static const std::map<std::pair<char, int>, char> kPairs = [] {
        std::map<std::pair<char, int>, char> m;
        const auto put = [&](int mark, const char* letters, std::initializer_list<int> codes) {
            const char* c = letters;
            for (int code : codes) m[{*c++, mark}] = char(code - 0x40);
        };
        put(0x300, "AEIOUaeiou", {0xC0, 0xC8, 0xCC, 0xD2, 0xD9, 0xE0, 0xE8, 0xEC, 0xF2, 0xF9});
        put(0x301, "AEIOUYaeiouy", {0xC1, 0xC9, 0xCD, 0xD3, 0xDA, 0xDD, 0xE1, 0xE9, 0xED, 0xF3, 0xFA, 0xFD});
        put(0x302, "AEIOUaeiou", {0xC2, 0xCA, 0xCE, 0xD4, 0xDB, 0xE2, 0xEA, 0xEE, 0xF4, 0xFB});
        put(0x303, "ANOano", {0xC3, 0xD1, 0xD5, 0xE3, 0xF1, 0xF5});
        put(0x308, "AEIOUaeiouy", {0xC4, 0xCB, 0xCF, 0xD6, 0xDC, 0xE4, 0xEB, 0xEF, 0xF6, 0xFC, 0xFF});
        put(0x327, "Cc", {0xC7, 0xE7});
        return m;
    }();
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (i + 1 < s.size() && static_cast<unsigned char>(s[i]) == 0xCC && !out.empty())
            if (const auto it = kPairs.find({out.back(), 0x300 + (static_cast<unsigned char>(s[i + 1]) & 0x3F)}); it != kPairs.end()) {
                out.back() = char(0xC3);
                out += it->second;
                ++i;
                continue;
            }
        out += s[i];
    }
    return out;
}

bool sameName(const std::string& a, const std::string& b) {
    const auto file = [](const std::string& p) { return plain(p.substr(p.find_last_of("/\\") + 1)); };  // npos + 1 = 0
    return file(a) == file(b);
}

bool looksLikeLyrics(const std::string& fileName, const std::string& text) {
    if (lower(fileName).ends_with(".lrc")) return true;
    static const std::set<std::string> kOther = {"leeme", "readme", "read", "license", "licence", "licencia", "licenses", "info", "informacion", "creditos", "credits", "terms", "terminos",
                                                 "copyright", "changelog", "instrucciones", "instructions", "notas", "notes", "presets", "tracklist", "contrato", "eula", "about"};
    for (const std::string& w : words(plain(stemOf(fileName))))
        if (kOther.count(w)) return false;
    const std::string t = plain(text);
    for (const char* x : {"http://", "https://", "www.", "royalty", "all rights reserved", "todos los derechos", "licencia de uso", "license agreement"})
        if (t.find(x) != std::string::npos) return false;
    // Un verso es corto. Los textos corridos, no.
    size_t lines = 0, chars = 0, longest = 0, run = 0;
    for (char c : t + "\n") {
        if (c != '\n') { ++run; continue; }
        if (run > 1) ++lines, chars += run;
        longest = std::max(longest, run);
        run = 0;
    }
    return lines > 0 && chars / lines < 90 && longest < 400;
}

Kind kindInside(const std::string& utf8Path) {
    std::ifstream f(pathFromUtf8(utf8Path), std::ios::binary);
    char b[16] = {};
    f.read(b, sizeof b);
    const std::string t(b, size_t(f.gcount()));
    const auto at = [&](size_t i, const char* what) { return t.compare(i, std::strlen(what), what) == 0; };
    if (t.size() < 12) return Kind::Unknown;
    if ((at(0, "RIFF") || at(0, "RF64")) && at(8, "WAVE")) return Kind::Audio;
    if (at(0, "FORM") && at(8, "AIF")) return Kind::Audio;
    if (at(0, "fLaC") || at(0, "ID3") || (static_cast<unsigned char>(t[0]) == 0xFF && (static_cast<unsigned char>(t[1]) & 0xE6) == 0xE2)) return Kind::Audio;
    if (at(0, "MThd")) return Kind::Midi;
    if (at(0, "OggS") || at(4, "ftyp")) return Kind::Convert;
    return Kind::Unknown;
}

Kind kindOf(const std::string& fileName) {
    const size_t dot = fileName.rfind('.');
    const std::string e = dot == std::string::npos ? "" : lower(fileName.substr(dot + 1));
    static const std::map<std::string, Kind> kKinds = [] {
        std::map<std::string, Kind> m;
        for (const char* x : {"wav", "wave", "aif", "aiff", "aifc", "flac", "mp3"}) m[x] = Kind::Audio;
        for (const char* x : {"m4a", "aac", "ogg", "oga", "opus", "wma", "mp4", "m4v", "mov", "webm", "mkv", "3gp", "amr", "caf", "ac3", "mka", "avi", "mpg", "mpeg", "mp2", "m4b", "wv", "ape"}) m[x] = Kind::Convert;
        for (const char* x : {"mid", "midi"}) m[x] = Kind::Midi;
        for (const char* x : {"lrc", "txt"}) m[x] = Kind::Lyrics;
        m["surge"] = Kind::Project;
        m["zip"] = Kind::Zip;
        return m;
    }();
    const auto it = kKinds.find(e);
    return it == kKinds.end() ? Kind::Unknown : it->second;
}

bool naturalLess(const std::string& a, const std::string& b) {
    const std::string x = plain(a), y = plain(b);
    size_t i = 0, j = 0;
    while (i < x.size() && j < y.size()) {
        const auto isd = [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; };
        if (isd(x[i]) && isd(y[j])) {
            while (i < x.size() && x[i] == '0') ++i;
            while (j < y.size() && y[j] == '0') ++j;
            size_t p = i, q = j;
            while (p < x.size() && isd(x[p])) ++p;
            while (q < y.size() && isd(y[q])) ++q;
            if (p - i != q - j) return p - i < q - j;
            if (const int c = x.compare(i, p - i, y, j, q - j)) return c < 0;
            i = p;
            j = q;
        } else {
            if (x[i] != y[j]) return static_cast<unsigned char>(x[i]) < static_cast<unsigned char>(y[j]);
            ++i;
            ++j;
        }
    }
    const size_t restA = x.size() - i, restB = y.size() - j;
    return restA != restB ? restA < restB : a < b;
}

Scan scan(const std::vector<std::string>& utf8Paths, const std::atomic<bool>* cancel) {
    Scan out;
    std::set<std::string> seen;
    bool full = false;
    auto stop = [&] { return full || (cancel && cancel->load()); };
    auto add = [&](Found f) {
        if (!seen.insert(f.path + (f.zipped ? "|" + f.entry.name : "")).second) return;
        if (f.kind == Kind::Unknown) {
            ++out.skipped;
            return;
        }
        if (out.files.size() >= kMaxFiles) {
            if (!full) out.problems.push_back("Hay más de " + std::to_string(kMaxFiles) + " archivos: solo se cogen los primeros");
            full = true;
            return;
        }
        out.files.push_back(std::move(f));
    };
    auto addZip = [&](const fs::path& p, bool alone) {
        const std::string zip = pathToUtf8(p), label = pathToUtf8(p.filename());
        std::vector<ZipEntry> entries;
        std::string error;
        if (!zipList(p, entries, error)) {
            out.problems.push_back(label + ": " + error);
            return;
        }
        if (const auto songs = projectsInZip(entries); alone && !songs.empty() && !songs[0]->encrypted) {
            out.project = zip;
            return;
        }
        std::sort(entries.begin(), entries.end(), [](const ZipEntry& a, const ZipEntry& b) { return naturalLess(a.name, b.name); });
        bool locked = false, any = false;
        for (const ZipEntry& e : entries) {
            if (e.directory || stop()) continue;
            const size_t slash = e.name.rfind('/');
            const std::string name = slash == std::string::npos ? e.name : e.name.substr(slash + 1);
            if (ignored(name) || e.name.find("__MACOSX/") != std::string::npos) continue;
            const Kind k = kindOf(name);
            if (k != Kind::Audio && k != Kind::Convert && k != Kind::Midi) {
                ++out.skipped;
                continue;
            }
            any = true;
            if (e.encrypted) {
                locked = true;
                continue;
            }
            Found f{zip, name, label, k, e.size, true, e};
            add(std::move(f));
        }
        if (locked) out.problems.push_back(label + " tiene contraseña: descomprímelo y arrastra la carpeta");
        else if (!any) out.problems.push_back(label + " no tiene audio ni MIDI dentro");
    };
    for (const std::string& u : utf8Paths) {
        if (stop()) break;
        const fs::path p = pathFromUtf8(u);
        const std::string name = pathToUtf8(p.filename());
        std::error_code ec;
        const auto st = fs::status(p, ec);
        if (ec || !fs::exists(st)) {
            out.problems.push_back("No se encuentra " + (name.empty() ? u : name));
            continue;
        }
        if (!fs::is_directory(st)) {
            Kind k = kindOf(name);
            if (k == Kind::Project) {
                if (out.project.empty()) out.project = u;  // lo demas que venga pueden ser sus audios
                continue;
            }
            if (k == Kind::Zip) {
                const bool had = !out.project.empty();
                addZip(p, !had);
                if (!had && !out.project.empty()) return out;
                continue;
            }
            if (k == Kind::Unknown) k = kindInside(u);
            if (k == Kind::Unknown) {
                const std::string e = lower(pathToUtf8(p.extension()));
                out.problems.push_back(e == ".rar" || e == ".7z" ? name + ": descomprímelo y arrastra la carpeta" : name + ": no es un audio, un MIDI ni una letra que se pueda leer");
                continue;
            }
            add({u, name, "", k, uint64_t(fs::file_size(p, ec)), false, {}});
            continue;
        }
        // La carpeta de un proyecto de SURGE: se abre el proyecto en vez de importar sus audios uno a uno.
        std::vector<std::string> projects;
        for (fs::directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
            if (kindOf(pathToUtf8(it->path().filename())) == Kind::Project) projects.push_back(pathToUtf8(it->path()));
        if (projects.size() == 1) {
            out.project = projects[0];
            return out;
        }
        std::vector<std::pair<std::string, fs::path>> inside;  // ruta desde la carpeta, para ordenar
        ec.clear();
        for (fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
            if (cancel && cancel->load()) break;
            const std::string n = pathToUtf8(it->path().filename());
            std::error_code e2;
            if (ignored(n)) {
                if (it->is_directory(e2)) it.disable_recursion_pending();
                continue;
            }
            if (it->is_directory(e2) || !it->is_regular_file(e2)) continue;
            inside.emplace_back(pathToUtf8(it->path().lexically_relative(p)), it->path());
            if (inside.size() > 20000) break;
        }
        if (ec) out.problems.push_back("No se ha podido leer entera la carpeta " + name);
        std::sort(inside.begin(), inside.end(), [](const auto& a, const auto& b) { return naturalLess(a.first, b.first); });
        size_t any = 0;
        for (const auto& [rel, file] : inside) {
            if (stop()) break;
            const std::string n = pathToUtf8(file.filename());
            const Kind k = kindOf(n);
            if (k == Kind::Zip) {
                addZip(file, false);
                ++any;
                continue;
            }
            if (k != Kind::Audio && k != Kind::Convert && k != Kind::Midi) {
                ++out.skipped;
                continue;
            }
            ++any;
            add({pathToUtf8(file), n, name, k, uint64_t(fs::file_size(file, ec)), false, {}});
        }
        if (!any) out.problems.push_back("La carpeta " + name + " no tiene audio ni MIDI");
    }
    return out;
}

namespace {

// "LeadVox_Dbl02" -> "lead vox_dbl 02": minusculas, sin tildes y con las palabras pegadas ya sueltas.
std::string spaced(const std::string& name) {
    const std::string s = composed(name);
    std::string apart;
    for (size_t i = 0; i < s.size(); ++i) {
        const auto kind = [](char c) { return std::isdigit(static_cast<unsigned char>(c)) ? 1 : std::isupper(static_cast<unsigned char>(c)) ? 2 : std::islower(static_cast<unsigned char>(c)) ? 3 : 0; };
        const int a = i ? kind(s[i - 1]) : 0, b = kind(s[i]);
        if (a && b && ((a == 1) != (b == 1) || (a == 3 && b == 2))) apart += ' ';
        apart += s[i];
    }
    return plain(apart);
}

// Las palabras de un nombre: "LeadVox_Dbl02" -> lead, vox, dbl, 02. Asi se compara siempre con palabras enteras.
std::vector<std::string> nameWords(const std::string& fileName) { return words(spaced(stemOf(fileName))); }

}  // namespace

TrackRole roleFor(const std::string& fileName) {
    using List = std::initializer_list<const char*>;
    const std::vector<std::string> w = nameWords(fileName);
    std::string text = " ";
    for (const std::string& x : w) text += x + " ";
    const auto has = [&](List list) { return std::any_of(list.begin(), list.end(), [&](const char* k) { return text.find(std::string(" ") + k + " ") != std::string::npos; }); };  // palabras, o varias seguidas
    // Trozos que no engañan: vocals, leadvocal, kickdrum, baterías.
    const auto piece = [&](List list) {
        return std::any_of(list.begin(), list.end(), [&](const std::string k) { return std::any_of(w.begin(), w.end(), [&](const std::string& x) { return x.starts_with(k) || x.ends_with(k) || x.ends_with(k + "s"); }); });
    };
    // Una palabra, menos si lo que viene detrás dice que es otra cosa.
    const auto unless = [&](const char* word, List next) {
        for (size_t i = 0; i < w.size(); ++i)
            if (w[i] == word && (i + 1 == w.size() || std::none_of(next.begin(), next.end(), [&](const char* n) { return w[i + 1] == n; }))) return true;
        return false;
    };
    // El bajo de «Bajo la luna» no es un instrumento; el de «Bajo La menor», sí.
    const auto bassWord = [&] {
        for (size_t i = 0; i < w.size(); ++i) {
            if (w[i] != "bajo") continue;
            const auto at = [&](size_t k) { return i + k < w.size() ? w[i + k] : std::string(); };
            static const std::set<std::string> kUnder = {"el", "la", "los", "las", "un", "una", "unos", "unas", "mi", "mis", "tu", "tus", "su", "sus", "este", "esta", "ese", "esa", "cero", "presion", "agua", "tierra", "lluvia", "control", "llave"},
                                               kKey = {"menor", "mayor", "sostenido", "bemol", "m", "min", "maj"};
            if (!kUnder.count(at(1)) || kKey.count(at(2)) || at(2).starts_with("#")) return true;
        }
        return false;
    };
    const bool sings = piece({"vocal"}) || has({"voz", "voces", "vox", "voc", "vocs", "voice", "voices", "acapella", "acappella", "capella", "cappella", "cantante", "singer"});
    // "Instrumental sin voz", "No vocals": la palabra voz no manda.
    const bool without = has({"no vocal", "no vocals", "no voc", "no vocs", "no vox", "no voz", "no voice", "novocals", "sin voz", "sin voces", "sin vocal", "without vocals", "without vocal", "minus one"});
    const bool drum = piece({"drum", "bateria", "kick", "snare", "hihat", "cymbal", "breakbeat", "dembow"}) || std::any_of(w.begin(), w.end(), [](const std::string& x) { return x.starts_with("percus"); }) ||
                      has({"bombo", "bombos", "caja", "cajas", "redoble", "redobles", "hat", "hats", "hi hat", "hi hats", "hh", "ohh", "chh", "clap", "claps", "perc", "percs", "toms", "tom", "rim", "ride", "crash", "shaker", "platos", "palmas", "conga", "congas", "bongo", "bongos",
                           "timbal", "timbales", "cowbell", "guira"});
    const bool bass = has({"808", "808s", "sub", "subbass", "bass", "bajos", "reese"}) || bassWord();
    const bool noise = has({"fx", "sfx", "ambient", "ambience", "ambiente", "ambientes", "atmos", "riser", "risers", "impact", "noise", "sweep", "foley", "efectos", "transition", "transitions"});
    const bool backing = has({"backing track", "backing tracks", "background music"});
    const bool base = without || backing || piece({"instrumental"}) || has({"inst", "beat", "beats", "pista", "instru", "karaoke"}) || (has({"base", "bases"}) && !has({"a base de"}));
    const bool other = piece({"guitar", "guitarra", "piano", "synth", "violin"}) || has({"teclado", "teclados", "keys", "sinte", "sintes", "sintetizador", "pad", "pads", "cuerdas", "strings", "chelo", "cello", "trompeta", "trompetas", "trumpet", "brass", "metales", "saxo", "sax", "flauta", "flute",
                                                                                           "campana", "campanas", "bell", "bells", "pluck", "plucks", "arp", "arpegio", "organo", "organ", "melodia", "melody", "acordeon", "marimba", "armonica", "harmonica"});
    const bool played = drum || bass || noise || base || other;  // suena un instrumento: «coro» o «verso» dicen en qué parte
    const bool alone = std::all_of(w.begin(), w.end(), [](const std::string& x) { return digits(x) || x == "dub" || x == "l" || x == "r"; });

    if (piece({"adlib"}) || has({"ad lib", "ad libs"})) return TrackRole::Adlibs;
    if (!drum && !bass && (std::any_of(w.begin(), w.end(), [](const std::string& x) { return x.starts_with("doblad"); }) || has({"doble", "dobles", "double", "doubles", "doubled", "dbl", "dbls", "dubs", "overdub", "overdubs"}) || (has({"dub"}) && (sings || alone))))
        return TrackRole::Doubles;
    if (std::any_of(w.begin(), w.end(), [](const std::string& x) { return x.starts_with("armonia") || x.starts_with("armoniz") || x.starts_with("harmony") || x.starts_with("harmoni") ? !x.starts_with("harmonic") && !x.starts_with("harmoniu") : false; }) ||
        has({"coros", "choir", "choirs", "harm", "harms", "bgv", "bgvs", "bv", "bvs", "terceras"}) || (unless("tercera", {"toma", "version", "parte", "prueba", "mezcla", "vez", "grabacion", "idea", "pista"}) && !played) ||
        (has({"coro", "chorus", "backing", "background"}) && (!played || (sings && !without && !backing))))
        return TrackRole::Harmonies;
    if (has({"segunda voz", "segundas voces", "second vocal", "second vocals", "second voice", "second vox", "voz b"})) return TrackRole::SecondVocal;
    if (sings && !without) return TrackRole::LeadVocal;
    if (drum) return TrackRole::Drums;
    if (bass) return TrackRole::Bass;
    if (noise) return TrackRole::Ambience;
    if (base) return TrackRole::Instrumental;
    if (!other && has({"rap", "rapeo", "verso", "versos"})) return TrackRole::LeadVocal;
    return TrackRole::Other;
}

bool voiceAlone(const std::string& title) {
    std::string s = spaced(title), text = " ";
    for (const char* dash : {"\xE2\x80\x93", "\xE2\x80\x94"})   // los guiones largos de los titulos de video
        for (size_t at; (at = s.find(dash)) != std::string::npos;) s.replace(at, 3, "-");
    for (char c : s)
        if (std::isalnum(static_cast<unsigned char>(c))) text += c;
        else if (text.back() != ' ') text += ' ';
    if (text.back() != ' ') text += ' ';
    const auto has = [&](std::initializer_list<const char*> list) {
        return std::any_of(list.begin(), list.end(), [&](const char* k) { return text.find(std::string(" ") + k + " ") != std::string::npos; });
    };
    const bool dry = has({"sin instrumental", "sin la instrumental", "sin el instrumental", "sin instrumentales", "no instrumental", "without instrumental",
                          "sin musica", "sin la musica", "without music", "sin base", "sin el beat", "sin beat"});
    // Dice lo contrario: lleva la musica, o no lleva la voz.
    if (!dry && has({"instrumental", "instrumentales", "beat", "type beat"})) return false;
    if (has({"karaoke", "sin voz", "sin voces", "sin la voz", "no vocals", "no vocal", "no vox", "no voice", "without vocals", "without vocal",
             "minus one", "vocal mix", "vocal remix", "vocal version", "vocal edit"})) return false;
    if (dry || has({"a capella", "a cappella", "a capela", "a cappela", "vocals only", "vocal only", "only vocals", "only vocal", "voice only", "only voice",
                    "solo voz", "solo la voz", "solo voces", "solo vocal", "solo vocals", "solo vocales", "voz sola", "voces solas", "isolated vocals",
                    "isolated vocal", "isolated voice", "voz aislada", "vocal aislada", "vocales aisladas", "dry vocals", "dry vocal", "raw vocals", "voz seca",
                    "vocal stem", "vocals stem", "vocal stems", "vocals stems", "voice stem", "stem vocal", "stem vocals", "stem voz", "stem voces", "stem de voz",
                    "stem de la voz", "stems de voz", "voz stem", "pista de voz", "lead vocal", "lead vocals", "lead vox", "lead voice", "voz principal"})) return true;
    for (const std::string& w : words(text))   // acapella, acapela, acappella, accapella...
        if ((w.starts_with("acap") || w.starts_with("accap")) && w.find("pel") != std::string::npos) return true;
    // La palabra va sola entre guiones o parentesis, como la dejan los programas que separan: "Tema_(Vocals)", "Tema - Voz", "vocals", "vocals (1)".
    const size_t from = s.find_first_not_of("0123456789 ._-"), to = s.find_last_not_of("0123456789 ._-()");
    if (from == std::string::npos) return false;
    s = s.substr(from, to - from + 1);
    for (const std::string k : {"vocals", "vocales", "vocal", "voz", "voces", "vox"})
        for (size_t at = s.find(k); at != std::string::npos; at = s.find(k, at + 1)) {
            const size_t a = s.find_last_not_of(' ', at ? at - 1 : 0), b = s.find_first_not_of(' ', at + k.size());
            const char left = at == 0 || a == std::string::npos ? '-' : s[a], right = b == std::string::npos ? '-' : s[b];
            const bool sung = k == "vocal" && (left == '(' || left == '[');   // "(Vocal)" suele ser la version cantada
            if (std::strchr("-_([|", left) && std::strchr("-_)]|", right) && !sung) return true;
        }
    return false;
}

std::vector<std::string> trackNames(const std::vector<std::string>& fileNames) {
    std::vector<std::vector<std::string>> all;
    for (const std::string& f : fileNames) {
        std::vector<std::string> w = words(stemOf(f)), keep;
        for (size_t i = 0; i < w.size(); ++i) {
            int used = 1;
            if (bpmAt(w, i, used) > 0) {
                i += size_t(used) - 1;
                continue;
            }
            const std::string low = plain(w[i]);
            if (low == "stem" || low == "stems" || low == "mixdown" || low == "bounce" || low == "export") continue;
            keep.push_back(w[i]);
        }
        // Numero de orden delante ("01", "3"), si queda algo mas.
        if (keep.size() > 1 && digits(keep[0]) && keep[0].size() <= 3) keep.erase(keep.begin());
        all.push_back(std::move(keep));
    }
    auto common = [&](bool fromEnd) {
        if (all.size() < 2) return size_t(0);
        size_t n = 0;
        for (;; ++n)
            for (const auto& w : all) {
                if (w.size() <= n + 1) return n;  // siempre queda una palabra
                const auto& first = all[0];
                if (plain(fromEnd ? w[w.size() - 1 - n] : w[n]) != plain(fromEnd ? first[first.size() - 1 - n] : first[n])) return n;
            }
    };
    const auto whole = all;
    if (const size_t n = common(false))
        for (auto& w : all) w.erase(w.begin(), w.begin() + std::ptrdiff_t(n));
    if (const size_t n = common(true))
        for (auto& w : all) w.erase(w.end() - std::ptrdiff_t(n), w.end());
    std::vector<std::string> out;
    std::map<std::string, int> times;
    for (size_t i = 0; i < all.size(); ++i) {
        auto& w = all[i];
        // Despues de quitar el nombre de la cancion puede asomar el numero de orden: "Cancion_01_Voz".
        if (w.size() > 1 && digits(w[0]) && w[0].size() <= 3) w.erase(w.begin());
        // "Tema largo 1", "Tema largo 2": sin lo que se repite solo quedaria el numero. El 808 y sus hermanas si son un nombre.
        if (std::all_of(w.begin(), w.end(), [](const std::string& x) { return digits(x) && x != "808" && x != "909" && x != "707"; })) w = whole[i];
        std::string name;
        for (const std::string& x : w) name += (name.empty() ? "" : " ") + x;
        if (name.empty()) name = stemOf(fileNames[i]);
        if (std::islower(static_cast<unsigned char>(name[0]))) name[0] = char(std::toupper(static_cast<unsigned char>(name[0])));
        if (const int n = ++times[plain(name)]; n > 1) name += " " + std::to_string(n);
        out.push_back(name);
    }
    return out;
}

double tempoInName(const std::string& fileName, double measured) {
    const auto w = words(stemOf(fileName));
    int used = 1;
    for (size_t i = 0; i < w.size(); ++i)
        if (const double v = bpmAt(w, i, used); v > 0) return v;
    if (measured > 0)
        for (const std::string& x : w)
            if (digits(x) && x.size() <= 3)
                if (const double v = std::atof(x.c_str()); v >= 50 && v <= 200)
                    for (double k : {1.0, 2.0, 0.5})
                        if (std::fabs(measured * k / v - 1) < 0.01) return v;
    return 0;
}

namespace {

// "La menor", "Fa# menor", "Mi bemol mayor", "Fa#m". Una "la" o un "si" seguidos de "mayor" pueden ser una frase ("La mayor
// parte"): ahi solo cuenta si acaba el nombre, sigue un numero o va detras de "en".
bool spanishKey(const std::vector<std::string>& w, size_t i, int& key, bool& minor) {
    static constexpr std::pair<const char*, int> kNotes[] = {{"sol", 7}, {"do", 0}, {"re", 2}, {"mi", 4}, {"fa", 5}, {"la", 9}, {"si", 11}};
    const std::string x = lower(w[i]);
    for (const auto& [note, semitone] : kNotes) {
        const std::string n = note;
        if (!x.starts_with(n)) continue;
        std::string rest = x.substr(n.size());
        int k = semitone;
        bool altered = false;
        size_t next = i + 1;
        if (!rest.empty() && (rest[0] == '#' || rest[0] == 'b')) {
            k += rest[0] == '#' ? 1 : -1;
            rest.erase(0, 1);
            altered = true;
        } else if (rest.empty() && next < w.size() && (lower(w[next]) == "sostenido" || lower(w[next]) == "bemol")) {
            k += lower(w[next]) == "sostenido" ? 1 : -1;
            altered = true;
            ++next;
        }
        std::string mode = rest;
        if (rest.empty()) mode = next < w.size() ? lower(w[next++]) : "";
        else if (!altered) return false;  // "sola", "mimo", "dom"
        const bool m = mode == "menor" || mode == "m" || mode == "min";
        if (!m && mode != "mayor" && mode != "maj") return false;
        const bool ends = next >= w.size() || std::isdigit(static_cast<unsigned char>(w[next][0])) || (i > 0 && lower(w[i - 1]) == "en");
        if (!altered && !ends && (n == "la" || n == "mi" || n == "si")) return false;
        key = (k + 12) % 12;
        minor = m;
        return true;
    }
    return false;
}

}  // namespace

bool keyInName(const std::string& fileName, int& key, bool& minor) {
    const auto w = words(stemOf(fileName));
    for (size_t i = 0; i < w.size(); ++i) {
        if (spanishKey(w, i, key, minor)) return true;
        const std::string& x = w[i];
        static constexpr int kSemitone[7] = {9, 11, 0, 2, 4, 5, 7};  // A B C D E F G
        if (x[0] < 'A' || x[0] > 'G') continue;
        size_t p = 1;
        int k = kSemitone[x[0] - 'A'];
        bool sure = false;
        if (p < x.size() && (x[p] == '#' || x[p] == 'b')) {
            k += x[p] == '#' ? 1 : -1;
            ++p;
            sure = true;
        }
        const std::string rest = lower(x.substr(p));
        const std::string next = i + 1 < w.size() ? lower(w[i + 1]) : "";
        bool m = false;
        if (rest == "m" || rest == "min" || rest == "minor" || rest == "menor") {
            // "Am" si, "AM" no (es la radio o la hora).
            if (rest == "m" && x[p] == 'M') continue;
            m = sure = true;
        } else if (rest == "maj" || rest == "major" || rest == "mayor") {
            sure = true;
        } else if (rest.empty() && (next == "min" || next == "minor" || next == "menor" || next == "maj" || next == "major" || next == "mayor")) {
            m = next[1] == 'i' || next[1] == 'e';
            sure = true;
        } else if (!rest.empty()) {
            continue;
        }
        if (!sure) continue;  // una "A" o una "E" sueltas son palabras
        key = (k + 12) % 12;
        minor = m;
        return true;
    }
    return false;
}

bool sameLength(const std::vector<double>& seconds) {
    if (seconds.size() < 2) return false;
    const double longest = *std::max_element(seconds.begin(), seconds.end());
    if (longest < 15) return false;  // bucles y golpes sueltos
    const auto same = std::count_if(seconds.begin(), seconds.end(), [&](double v) { return longest - v <= std::max(0.15, longest * 0.005); });
    return same >= 2 && size_t(same) * 2 > seconds.size();
}

}  // namespace surge::import
