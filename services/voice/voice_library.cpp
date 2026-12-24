#include "services/voice/voice_library.h"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdint>
#include <fstream>
#include <sstream>

#include "services/util/sha256.h"
#include "services/voice/voice_engine.h"

namespace surge::voice {

using json = nlohmann::json;

namespace {

std::string lowerExtension(const fs::path& p) {
    std::string e = pathToUtf8(p.extension());
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return e;
}

std::string text(const json& j, const char* key) {
    return j.is_object() && j.contains(key) && j[key].is_string() ? j[key].get<std::string>() : std::string();
}

fs::path beside(const fs::path& model, const std::string& suffix) {
    return model.parent_path() / pathFromUtf8(pathToUtf8(model.filename()) + suffix);
}

// Tamaño y fecha: si cambian, el modelo es otro y lo leído por el motor ya no vale.
std::string stamp(const fs::path& model) {
    std::error_code ec;
    const auto size = fs::file_size(model, ec);
    if (ec) return {};
    const auto when = fs::last_write_time(model, ec);
    return std::to_string(size) + "-" + (ec ? std::string("0") : std::to_string(static_cast<long long>(when.time_since_epoch().count())));
}

}  // namespace

static const char* const kNoPermission = "Pega o adjunta el permiso";
static const char* const kShortMessage = "Muy corto: pega el mensaje donde te da permiso";

std::string permissionHint(const std::string& missing, const std::string& pasted) {
    return missing == kNoPermission && pasted.find_first_not_of(" \t\r\n") != std::string::npos && !messageEnough(pasted) ? kShortMessage : missing;
}

std::string VoiceRights::missing() const {
    if (basis != "own" && basis != "written_permission" && basis != "open_license") return "Di de quién es esta voz";
    if (basis != "own" && owner.empty()) return "Escribe de quién es la voz";
    if (basis == "written_permission" && document.empty()) return kNoPermission;
    if (!confirmed) return "Confirma que es cierto";
    return {};
}

json rightsToJson(const VoiceRights& r) {
    const bool own = r.basis == "own";   // de la voz propia no hay nadie más que apuntar
    json j = {{"basis", r.basis}, {"voice_owner", own ? std::string() : r.owner}, {"confirmed", r.confirmed}, {"date", r.date}};
    if (!own && !r.document.empty()) j["document"] = r.document;
    if (!r.note.empty()) j["note"] = r.note;
    return j;
}

VoiceRights rightsFromJson(const json& j) {
    VoiceRights r;
    if (!j.is_object()) return r;
    r.basis = text(j, "basis");
    r.owner = text(j, "voice_owner");
    r.date = text(j, "date");
    r.document = text(j, "document");
    r.note = text(j, "note");
    r.confirmed = j.contains("confirmed") && j["confirmed"].is_boolean() && j["confirmed"].get<bool>();
    return r;
}

VoiceRights rightsFromConsent(const json& consent) {
    VoiceRights r = rightsFromJson(consent);
    if (!consent.is_object() || !r.basis.empty()) return r;
    auto yes = [&](const char* key) { return consent.contains(key) && consent[key].is_boolean() && consent[key].get<bool>(); };
    if (yes("own_voice"))
        r.basis = "own";
    else if (yes("authorized"))
        r.basis = "written_permission";  // antes no se pedia el documento: hay que completarlo
    r.confirmed = r.basis == "own";
    r.date = text(consent, "confirmed_at");
    return r;
}

std::string rightsLabel(const VoiceRights& r) {
    if (!r.complete()) return r.basis == "written_permission" ? "Falta el permiso" : "Falta decir de quién es";
    if (r.basis == "own") return "Tu voz";
    if (r.basis == "open_license") return "Licencia abierta de " + r.owner;
    return "Con permiso de " + r.owner;
}

bool parseRange(const json& j, VoiceRange& out) {
    if (!j.is_object()) return false;
    VoiceRange r;
    double* to[] = {&r.low, &r.mid, &r.high};
    const char* keys[] = {"low", "mid", "high"};
    for (int i = 0; i < 3; ++i) {
        if (!j.contains(keys[i]) || !j[keys[i]].is_number()) return false;
        *to[i] = j[keys[i]].get<double>();
    }
    if (!r.known()) return false;
    out = r;
    return true;
}

json rangeToJson(const VoiceRange& r) { return {{"low", r.low}, {"mid", r.mid}, {"high", r.high}}; }

VoiceRange rangeForRegister(const std::string& reg) {
    if (reg == "grave") return {80, 110, 170};
    if (reg == "media") return {120, 165, 260};
    if (reg == "aguda") return {160, 220, 380};
    return {};
}

std::string registerOf(const VoiceRange& r) {
    if (!r.known()) return {};
    return r.mid < 135 ? "grave" : r.mid < 190 ? "media" : "aguda";
}

VoiceRange VoiceCard::range() const {
    VoiceRange r;
    if (info.is_object() && info.contains("range") && parseRange(info["range"], r)) return r;
    return rangeForRegister(registerName);
}

bool VoiceCard::rangeFromModel() const {
    VoiceRange r;
    return info.is_object() && info.contains("range") && parseRange(info["range"], r);
}

json VoiceCard::manner() const {
    return info.is_object() && info.contains("manner") && info["manner"].is_object() ? info["manner"] : json();
}

std::vector<std::string> VoiceCard::mannerWords() const {
    std::vector<std::string> out;
    if (!hasManner()) return out;
    const json& m = info["manner"];   // sin copiarlo: se pide en cada fotograma
    if (const auto words = m.find("words"); words != m.end() && words->is_array())
        for (const json& w : *words)
            if (w.is_string() && out.size() < 8 && w.get_ref<const std::string&>().size() < 240) out.push_back(w.get<std::string>());
    return out;
}

// Una frase de su ritmo. false si no se entiende: la voz puede venir de otra persona y traer cualquier cosa.
static bool phraseFrom(const json& j, SingerHabits::Phrase& p) {
    if (!j.is_object()) return false;
    const auto whole = [&](const char* k, int other) { return j.contains(k) && j[k].is_number_integer() ? int(std::clamp<int64_t>(j[k].get<int64_t>(), -1000, 1000)) : other; };
    const auto list = [&](const char* k, size_t most) {
        std::vector<int> v;
        if (const auto x = j.find(k); x != j.end() && x->is_array() && x->size() <= most)
            for (const json& i : *x) v.push_back(i.is_number_integer() ? int(std::clamp<int64_t>(i.get<int64_t>(), -1000, 1000)) : INT_MIN);
        return v;
    };
    const auto rising = [](const std::vector<int>& v) { return std::adjacent_find(v.begin(), v.end(), [](int a, int b) { return a >= b; }) == v.end(); };
    const std::string say = text(j, "say");
    p.say = say == "sung" ? 0 : say == "melodic" ? 1 : say == "spoken" ? 2 : -1;
    p.bpm = j.contains("bpm") && j["bpm"].is_number() ? j["bpm"].get<double>() : 0;
    p.grid = whole("grid", 0), p.num = whole("num", 4), p.at = list("at", 18), p.on = list("on", 18);
    if (p.say < 0 || !(p.bpm >= 80 && p.bpm < 160) || (p.grid != 3 && p.grid != 4) || (p.num != 3 && p.num != 4) || p.at.size() < 3 || p.on.empty() || !rising(p.at) || !rising(p.on)) return false;
    if (p.at[0] < -1000 || p.on[0] < 0 || size_t(p.on.back()) >= p.at.size() || p.at.back() - p.at[0] > 4 * p.num * p.grid) return false;
    p.one = j.contains("one") && j["one"].is_boolean() && j["one"].get<bool>();
    if (p.one ? 2 * p.at[0] < -3 * p.grid || 2 * p.at[0] > 5 * p.grid : p.at[0] < 0 || p.at[0] >= p.grid) return false;
    p.end = std::clamp(whole("end", 0), p.at.back() + 1, p.at.back() + p.num * p.grid);
    const double bars = j.contains("bars") && j["bars"].is_number() ? j["bars"].get<double>() : 0;
    p.bars = bars > 0 && bars <= 8 ? bars : 0;
    return true;
}

bool VoiceCard::hasFlow() const {
    if (!hasManner()) return false;
    const json& m = info["manner"];   // sin copiarlo: se pide en cada fotograma
    const auto f = m.find("flow");
    if (f == m.end() || !f->is_object() || !f->contains("lines") || !(*f)["lines"].is_array()) return false;
    SingerHabits::Phrase p;
    return std::any_of((*f)["lines"].begin(), (*f)["lines"].end(), [&](const json& x) { return phraseFrom(x, p); });
}

SingerHabits habitsFrom(const json& m) {
    SingerHabits h;
    const auto num = [](const json& j, const char* k, double lo, double hi) {
        const double v = j.is_object() && j.contains(k) && j[k].is_number() ? j[k].get<double>() : 0.0;
        return std::isfinite(v) ? std::clamp(v, lo, hi) : 0.0;
    };
    const auto part = [](const json& j, const char* k) { return j.is_object() && j.contains(k) && j[k].is_object() ? j[k] : json(); };
    if (const json f = part(m, "flow"); num(f, "v", 0, 9) == 1 && f.contains("lines") && f["lines"].is_array()) {   // vale solo, sin lo demás
        SingerHabits::Phrase p;
        for (const json& x : f["lines"])
            if (h.flow.lines.size() < 96 && phraseFrom(x, p)) h.flow.lines.push_back(p);
        if (h.flow.known())
            h.flow.songs = int(num(f, "songs", 0, 1e6)), h.flow.n = int(num(f, "n", 0, 1e6)), h.flow.tight = num(f, "tight", 0, 1), h.flow.tempo = num(f, "tempo", 0, 160),
            h.flow.triplet = num(f, "triplet", 0, 1), h.flow.early = num(f, "early", 0, 1), h.flow.late = num(f, "late", 0, 1);
    }
    if (num(m, "seconds", 0, 1e6) <= 0) return h;
    h.seconds = num(m, "seconds", 0, 1e6);
    h.sungSeconds = num(m, "sung_seconds", 0, 1e6);
    if (const json r = part(m, "range"); r.is_object()) {
        h.low = num(r, "low", 0, 127), h.from = num(r, "from", 0, 127), h.to = num(r, "to", 0, 127), h.high = num(r, "high", 0, 127);
        h.top = num(r, "top", 0, 127), h.bottom = num(r, "bottom", 0, 127);
    }
    if (!(h.low >= 24 && h.from >= h.low && h.to >= h.from && h.high >= h.to)) h.low = h.from = h.to = h.high = h.top = h.bottom = h.sungSeconds = 0;   // sin registro, lo cantado no cuenta
    h.talk = num(part(m, "talk"), "mid", 0, 127);
    h.spoken = num(part(m, "kind"), "spoken", 0, 1);
    const json p = part(m, "pace");
    const auto pace = [&](const char* k) { const json x = part(p, k); return SingerHabits::Pace{num(x, "rate", 0, 12), num(x, "fast", 0, 14), int(num(x, "n", 0, 1e6))}; };
    h.sung = pace("sung"), h.melodic = pace("melodic"), h.rap = pace("spoken");
    const json t = part(m, "tunes");
    h.same = num(t, "same", 0, 1), h.wide = std::min(1.0, num(t, "third", 0, 1) + num(t, "leap", 0, 1)), h.melisma = num(t, "melisma_end", 0, 1), h.moves = int(num(t, "n", 0, 1e6));
    if (t.is_object() && t.contains("shapes") && t["shapes"].is_array())
        for (const json& s : t["shapes"]) {
            if (!s.is_array() || s.size() != 2 || !s[0].is_array() || s[0].size() != 5 || !s[1].is_number() || h.shapes.size() >= 4) continue;
            std::array<float, 6> v{};
            bool fine = true;
            for (size_t i = 0; i < 5; ++i) fine = fine && s[0][i].is_number(), v[i] = fine ? std::clamp(s[0][i].get<float>(), -12.0f, 12.0f) : 0.0f;
            v[5] = std::clamp(s[1].get<float>(), 0.0f, 1.0f);
            if (fine) h.shapes.push_back(v);
        }
    return h;
}

json habitsToJson(const SingerHabits& h) {
    json out;
    if (h.known()) {
        const auto pace = [](const SingerHabits::Pace& p) { return json{{"rate", p.rate}, {"fast", p.fast}, {"n", p.n}}; };
        json shapes = json::array();
        for (const auto& s : h.shapes) shapes.push_back(json::array({json::array({s[0], s[1], s[2], s[3], s[4]}), s[5]}));
        out = {{"seconds", h.seconds}, {"sung_seconds", h.sungSeconds}, {"range", {{"low", h.low}, {"from", h.from}, {"to", h.to}, {"high", h.high}, {"top", h.top}, {"bottom", h.bottom}}},
               {"talk", {{"mid", h.talk}}}, {"kind", {{"spoken", h.spoken}}}, {"pace", {{"sung", pace(h.sung)}, {"melodic", pace(h.melodic)}, {"spoken", pace(h.rap)}}},
               {"tunes", {{"same", h.same}, {"third", h.wide}, {"melisma_end", h.melisma}, {"n", h.moves}, {"shapes", shapes}}}};
    }
    if (!h.flow.known()) return out;
    json lines = json::array();
    constexpr const char* say[] = {"sung", "melodic", "spoken"};
    for (const SingerHabits::Phrase& p : h.flow.lines) {
        lines.push_back({{"say", say[p.say]}, {"bpm", p.bpm}, {"grid", p.grid}, {"num", p.num}, {"one", p.one}, {"at", p.at}, {"on", p.on}, {"end", p.end}});
        if (p.bars > 0) lines.back()["bars"] = p.bars;
    }
    out["flow"] = {{"v", 1}, {"songs", h.flow.songs}, {"n", h.flow.n}, {"tight", h.flow.tight}, {"tempo", h.flow.tempo}, {"triplet", h.flow.triplet}, {"early", h.flow.early}, {"late", h.flow.late}, {"lines", std::move(lines)}};
    return out;
}

std::string VoiceCard::error() const { return text(info, "error"); }

bool VoiceCard::hasIndex() const {
    if (!index.empty()) return true;
    return info.is_object() && info.contains("index") && info["index"].is_object() && info["index"].value("embedded", false);
}

json readManifestInfo(const fs::path& model) {
    // El formato guarda el manifiesto primero y sin comprimir (docs/VOICE_LAB.md): basta la cabecera local del ZIP.
    const json broken = {{"error", "El archivo .surgevoice está dañado"}};
    std::ifstream f(model, std::ios::binary);
    unsigned char h[30];
    if (!f.read(reinterpret_cast<char*>(h), sizeof h)) return broken;
    auto u16 = [&](int i) { return uint32_t(h[i]) | uint32_t(h[i + 1]) << 8; };
    auto u32 = [&](int i) { return u16(i) | u16(i + 2) << 16; };
    if (u32(0) != 0x04034b50u) return broken;
    const uint32_t flags = u16(6), method = u16(8), size = u32(18), nameLen = u16(26), extra = u16(28);
    std::string name(nameLen, '\0');
    if (nameLen > 64 || !f.read(name.data(), nameLen)) return {};
    if (name != "manifest.json" || method != 0 || (flags & 9) != 0 || size == 0 || size > (1u << 20) || u32(22) != size) return {};
    f.seekg(extra, std::ios::cur);
    std::string body(size, '\0');
    if (!f.read(body.data(), size)) return broken;
    const json man = json::parse(body, nullptr, false);
    if (!man.is_object() || text(man, "format") != "surgevoice") return broken;
    const json rvc = man.value("rvc", json::object());
    if (!rvc.is_object() || !rvc.contains("sample_rate") || !rvc["sample_rate"].is_number_integer()) return {};
    json info = {{"version", text(rvc, "version")}, {"sample_rate", rvc["sample_rate"]}, {"speakers", 1}, {"f0", true}};
    for (const char* k : {"range", "manner"})
        if (man.contains(k) && man[k].is_object()) info[k] = man[k];
    if (man.contains("files") && man["files"].is_object() && man["files"].contains("model.index")) info["index"] = {{"embedded", true}};
    for (const char* k : {"name", "creator", "created_at", "app", "consent", "training"})
        if (man.contains(k)) info["surgevoice"][k] = man[k];
    return info;
}

fs::path cardFile(const fs::path& model) { return beside(model, ".ficha.json"); }
fs::path sampleFile(const fs::path& model) { return beside(model, ".muestra.wav"); }

static void readSavedCard(const fs::path& model, VoiceCard& c) {
    std::error_code ec;
    std::string body, err;
    if (!fs::exists(cardFile(model), ec) || !readFileToString(cardFile(model), body, err)) return;
    const json j = json::parse(body, nullptr, false);
    if (!j.is_object()) return;
    if (!text(j, "name").empty()) c.name = text(j, "name");
    c.rights = rightsFromJson(j.value("rights", json()));
    c.registerName = text(j, "register");
    if (!rangeForRegister(c.registerName).known()) c.registerName.clear();
    const std::string ix = text(j, "index");
    if (!c.surgevoice && j.contains("index")) {  // "" = se eligió usarlo sin índice
        if (ix.empty())
            c.index.clear();
        else if (fs::exists(model.parent_path() / pathFromUtf8(ix), ec))
            c.index = pathToUtf8(model.parent_path() / pathFromUtf8(ix));
    }
    if (j.contains("info") && j["info"].is_object() && text(j, "stamp") == stamp(model)) c.info = j["info"];
}

VoiceCard loadCard(const fs::path& model) {
    VoiceCard c;
    c.path = pathToUtf8(model);
    c.name = pathToUtf8(model.stem());
    c.surgevoice = lowerExtension(model) == ".surgevoice";
    std::error_code ec;
    const auto size = fs::file_size(model, ec);
    c.bytes = ec ? 0 : size;
    if (!c.surgevoice) c.index = guessIndexFor(model);
    if (fs::exists(sampleFile(model), ec)) c.sample = pathToUtf8(sampleFile(model));
    readSavedCard(model, c);
    if (c.surgevoice && c.info.is_null()) c.info = readManifestInfo(model);
    // Las voces entrenadas en SURGE ya llevan dentro lo que se declaró al entrenarlas.
    VoiceRights inside;
    if (c.info.is_object() && c.info.contains("surgevoice") && c.info["surgevoice"].is_object()) inside = rightsFromConsent(c.info["surgevoice"].value("consent", json()));
    if (c.rights.basis.empty()) return c.rights = inside, c;
    // El documento tiene que seguir ahí: sin él, el permiso no está completo. Salvo que sea el que la propia voz declara: ese se quedó con quien la entrenó.
    if (auto& doc = c.rights.document; !doc.empty() && !fs::exists(model.parent_path() / pathFromUtf8(doc), ec) && !(inside.basis == c.rights.basis && inside.document == doc)) doc.clear();
    return c;
}

bool saveCard(const VoiceCard& c, std::string& error) {
    const fs::path model = pathFromUtf8(c.path);
    json j = {{"format", 1}, {"name", c.name}, {"rights", rightsToJson(c.rights)}};
    if (!c.registerName.empty()) j["register"] = c.registerName;
    if (!c.surgevoice) j["index"] = c.index.empty() ? std::string() : pathToUtf8(pathFromUtf8(c.index).filename());
    if (c.info.is_object()) {
        j["info"] = c.info;
        j["stamp"] = stamp(model);
    }
    if (writeFileAtomic(cardFile(model), j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace), error)) return true;
    error = "No se pudo guardar la ficha de la voz: " + error;
    return false;
}

std::vector<VoiceCard> listVoices(const fs::path& dir) {
    std::vector<VoiceCard> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string x = lowerExtension(it->path());
        std::error_code e2;
        if ((x == ".pth" || x == ".surgevoice") && it->is_regular_file(e2)) out.push_back(loadCard(it->path()));
    }
    std::sort(out.begin(), out.end(), [](const VoiceCard& a, const VoiceCard& b) {
        std::string x = a.name, y = b.name;
        for (std::string* s : {&x, &y})
            std::transform(s->begin(), s->end(), s->begin(), [](unsigned char c) { return char(std::tolower(c)); });
        return x != y ? x < y : a.path < b.path;
    });
    return out;
}

bool addVoice(const fs::path& model, const fs::path& dir, fs::path& out, std::string& error) {
    const std::string x = lowerExtension(model);
    if (x != ".pth" && x != ".surgevoice") {
        error = "Ese archivo no es un modelo de voz (.surgevoice o .pth)";
        return false;
    }
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        error = "No se pudo crear la carpeta de voces: " + ec.message();
        return false;
    }
    if (fs::equivalent(model.parent_path(), dir, ec) && !ec) {  // ya está en la biblioteca
        out = model;
        return true;
    }
    out = uniquePath(dir / model.filename());
    fs::copy_file(model, out, fs::copy_options::none, ec);
    if (ec) {
        error = "No se pudo copiar " + pathToUtf8(model.filename()) + ": " + ec.message();
        return false;
    }
    if (x == ".pth") {
        const std::string ix = guessIndexFor(model);
        if (!ix.empty()) {
            // El índice toma el nombre del modelo: así se reconoce como suyo.
            const fs::path to = uniquePath(dir / pathFromUtf8(pathToUtf8(out.stem()) + ".index"));
            fs::copy_file(pathFromUtf8(ix), to, fs::copy_options::none, ec);
        }
    }
    return true;
}

bool attachDocument(VoiceCard& c, const fs::path& document, std::string& error) {
    std::error_code ec;
    if (!fs::is_regular_file(document, ec) || ec) {
        error = "No se encuentra el documento";
        return false;
    }
    // Al volver a entrenar la misma voz el permiso suele ser el mismo: una copia basta. Solo cuenta si ya está al lado de la
    // voz: un documento recién elegido llega con su ruta entera, y ese hay que copiarlo.
    if (const fs::path have = pathFromUtf8(c.rights.document); !have.empty() && have == have.filename()) {
        const fs::path now = pathFromUtf8(c.path).parent_path() / have;
        std::string e1, e2;
        if (fs::is_regular_file(now, ec) && sha256File(now, e1) == sha256File(document, e2) && e1.empty() && e2.empty()) return true;
    }
    const fs::path to = uniquePath(beside(pathFromUtf8(c.path), ".permiso" + pathToUtf8(document.extension())));
    fs::copy_file(document, to, fs::copy_options::none, ec);
    if (ec) {
        error = "No se pudo copiar el documento: " + ec.message();
        return false;
    }
    c.rights.document = pathToUtf8(to.filename());
    return true;
}

bool messageEnough(const std::string& message) {
    int letters = 0;
    std::istringstream lines(message);
    for (std::string line; std::getline(lines, line);) {
        // "[10:32, 12/3/2024] Ana: ", "12/3/24, 10:32 - Ana: ": lo que dice va detrás
        const size_t name = line.rfind('[', 0) == 0 ? line.find(']') : !line.empty() && std::isdigit(static_cast<unsigned char>(line[0])) ? line.find(" - ") : std::string::npos;
        if (const size_t says = name == std::string::npos ? name : line.find(": ", name); says != std::string::npos) line.erase(0, says + 2);
        std::istringstream words(line);
        for (std::string w; words >> w;) {
            if (w.find("://") != std::string::npos || w.rfind("www.", 0) == 0 || w.find('@') != std::string::npos) continue;
            letters += int(std::count_if(w.begin(), w.end(), [](unsigned char c) { return std::isalpha(c) || (c >= 0xC3 && c <= 0xED && c != 0xE2); }));   // una letra con tilde son dos bytes, y cuenta el primero
        }
    }
    return letters >= 12;
}

bool writePermission(const fs::path& to, const std::string& message, std::string& error) {
    return writeFileAtomic(to, "Permiso por escrito. Guardado en SURGE STUDIO AI: " + timestampIso() + "\n\nEl mensaje, tal como se ha pegado:\n\n" + message + "\n", error);
}

bool attachMessage(VoiceCard& c, const std::string& message, std::string& error) {
    if (!messageEnough(message)) return error = kShortMessage, false;
    const fs::path to = uniquePath(beside(pathFromUtf8(c.path), ".permiso.txt"));
    std::string why;
    if (!writePermission(to, message, why)) return error = "No se pudo guardar el permiso: " + why, false;
    c.rights.document = pathToUtf8(to.filename());
    return true;
}

}  // namespace surge::voice
