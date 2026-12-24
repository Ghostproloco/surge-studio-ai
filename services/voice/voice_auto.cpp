#include "services/voice/voice_auto.h"

#include <algorithm>
#include <cmath>
#include <set>

#include "services/import/import_plan.h"
#include "services/projects/project_io.h"
#include "services/util/sha256.h"

namespace surge::voice {

using json = nlohmann::json;

namespace {

std::string str(const json& j, const char* key) {
    return j.is_object() && j.contains(key) && j[key].is_string() ? j[key].get<std::string>() : std::string();
}
double num(const json& j, const char* key, double other = 0) {
    if (!j.is_object() || !j.contains(key) || !j[key].is_number()) return other;
    const double v = j[key].get<double>();
    return std::isfinite(v) ? v : other;
}
bool flag(const json& j, const char* key) { return j.is_object() && j.contains(key) && j[key].is_boolean() && j[key].get<bool>(); }
const json& list(const json& j, const char* key) {
    static const json none = json::array();
    return j.is_object() && j.contains(key) && j[key].is_array() ? j[key] : none;
}

constexpr const char* kTreatKeys[kTreats] = {"auto", "music", "noise", "keep", "voice"};

// Lo mismo, dicho al trabajador: qué quitar de ese audio.
json wayOf(Treat t) {
    const bool all = t == Treat::Auto || t == Treat::Music || t == Treat::Voice;
    json j = {{"music", t == Treat::Auto ? "auto" : t == Treat::Music ? "yes" : "no"},
              {"noise", all ? "auto" : t == Treat::Noise ? "yes" : "no"},
              {"echo", t == Treat::Keep ? "no" : "auto"}};
    if (t == Treat::Voice) j["alone"] = true;
    return j;
}

}  // namespace

const AutoPhase kAutoPhases[7] = {{"measure", "Medir"},  {"analyze", "Escuchar"}, {"clean", "Limpiar"}, {"pick", "Elegir"},
                                  {"dataset", "Preparar"}, {"train", "Entrenar"},   {"export", "Guardar"}};

const char* treatLabel(Treat t) {
    constexpr const char* names[kTreats] = {"Decide SURGE", "Quitar la música", "Quitar el ruido", "Dejarlo como está", "Ya es la voz sola"};
    return names[size_t(t)];
}

std::vector<AutoQuality> autoQualities() { return {{"fast", "Rápida", 5, -1}, {"good", "Buena", 15, -1}, {"best", "La mejor", 40, -1}}; }

void readQualityTimes(const json& result, std::vector<AutoQuality>& out) {
    for (const auto& q : list(result, "qualities"))
        for (auto& o : out)
            if (o.id == str(q, "id")) o.minutes = num(q, "minutes", o.minutes), o.eta = num(q, "eta_seconds", -1);
}

double AutoDraft::seconds() const {
    double t = 0;
    for (const auto& s : sources) t += s.seconds;
    return t;
}

std::string AutoDraft::freeId() const {
    int n = 0;
    for (const auto& s : sources)
        if (s.id.size() > 1 && s.id[0] == 'a') n = std::max(n, std::atoi(s.id.c_str() + 1));
    return "a" + std::to_string(n + 1);
}

AutoSource& AutoDraft::add(const std::string& path, const std::string& title, double secs) {
    AutoSource s;
    s.path = path, s.id = freeId(), s.title = title, s.seconds = secs;
    if (s.named = import::voiceAlone(title); s.named) s.treat = Treat::Voice;
    return sources.emplace_back(std::move(s));
}

bool AutoDraft::needsSeparator(const std::vector<std::string>& coming) const {
    return std::any_of(sources.begin(), sources.end(), [&](const auto& s) { return treatOf(s) == Treat::Auto || treatOf(s) == Treat::Music; }) ||
           (!alone && std::any_of(coming.begin(), coming.end(), [](const auto& t) { return !import::voiceAlone(t); }));
}

json draftToJson(const AutoDraft& d) {
    json src = json::array();
    for (const auto& s : d.sources) {
        json j = {{"path", s.path}, {"id", s.id}, {"title", s.title}, {"treat", kTreatKeys[size_t(s.treat)]}, {"seconds", s.seconds}};
        if (!s.wav.empty()) j["wav"] = s.wav;
        if (s.byHand) j["by_hand"] = true;
        if (s.named) j["named"] = true;
        if (!s.state.empty()) j.update({{"state", s.state}, {"state_text", s.stateText}, {"note", s.note}, {"warn", s.warn}, {"value", s.value}, {"good", s.good}, {"regular", s.regular}});
        src.push_back(std::move(j));
    }
    json out = {{"name", d.name}, {"quality", d.quality}, {"rights", rightsToJson(d.rights)}, {"sources", src}};
    if (d.alone) out["alone"] = true;
    return out;
}

AutoDraft draftFromJson(const json& j) {
    AutoDraft d;
    d.name = str(j, "name");
    const std::string q = str(j, "quality");
    for (const auto& o : autoQualities())
        if (o.id == q) d.quality = q;
    if (j.is_object() && j.contains("rights")) d.rights = rightsFromJson(j["rights"]);
    d.alone = flag(j, "alone");
    for (const auto& s : list(j, "sources")) {
        AutoSource a;
        a.path = str(s, "path"), a.wav = str(s, "wav"), a.id = str(s, "id"), a.title = str(s, "title");
        for (size_t i = 0; i < size_t(kTreats); ++i)
            if (str(s, "treat") == kTreatKeys[i]) a.treat = Treat(i);
        a.named = flag(s, "named"), a.byHand = flag(s, "by_hand") || (a.treat != Treat::Auto && !a.named);   // antes no se apuntaba: lo distinto era a mano
        a.seconds = num(s, "seconds"), a.value = num(s, "value"), a.good = num(s, "good"), a.regular = num(s, "regular");
        a.state = str(s, "state"), a.stateText = str(s, "state_text"), a.note = str(s, "note"), a.warn = str(s, "warn");
        if (a.id.empty()) a.id = d.freeId();
        if (!a.path.empty() || !a.wav.empty()) d.sources.push_back(std::move(a));
    }
    return d;
}

std::string draftMissing(const AutoDraft& d, bool more) {
    if (d.name.find_first_not_of(" \t") == std::string::npos) return "Ponle un nombre a la voz";
    if (d.rights.basis == "open_license") return "Para entrenar una voz hace falta que sea tuya o tener permiso por escrito";
    if (const std::string m = d.rights.missing(); !m.empty()) return m;
    if (d.sources.empty() && !more) return "Añade al menos un audio";
    return {};
}

bool autoConsent(const AutoDraft& d, const fs::path& folder, json& out, std::string& error) {
    if (error = d.rights.missing(); !error.empty()) return false;
    if (d.rights.basis != "own" && d.rights.basis != "written_permission") {
        error = "Para entrenar una voz hace falta que sea tuya o tener permiso por escrito";
        return false;
    }
    const bool own = d.rights.basis == "own";
    const std::string owner = own || d.rights.owner.empty() ? d.name : d.rights.owner;
    out = {{"basis", d.rights.basis}, {"voice_owner", owner}, {"confirmed", true}, {"date", d.rights.date.empty() ? timestampIso() : d.rights.date}};
    if (own || d.rights.document.empty()) return true;
    const fs::path doc = folder / pathFromUtf8(d.rights.document);
    const std::string sha = sha256File(doc, error);
    if (sha.empty()) {
        error = "No se encuentra el documento del permiso. Pega otra vez el mensaje o adjunta el archivo.";
        return false;
    }
    out["document"] = {{"path", pathToUtf8(doc)}, {"sha256", sha}};
    return true;
}

fs::path autoPauseFile(const Training& t) { return t.dir / "pausa.flag"; }
fs::path autoCancelFile(const Training& t) { return t.dir / "cancelar.flag"; }
bool isGuided(const Training& t) { return t.meta.is_object() && t.meta.contains("auto") && t.meta["auto"].is_object(); }

fs::path autoOutput(Training& t, const fs::path& modelsDir) {
    if (const std::string known = str(t.meta, "output"); !known.empty()) return pathFromUtf8(known);
    // El nombre de la carpeta ya es único entre los entrenamientos; el número solo hace falta si hay una voz traída de fuera.
    const fs::path out = uniquePath(modelsDir / pathFromUtf8(pathToUtf8(t.dir.filename()) + ".surgevoice"));
    t.meta["output"] = pathToUtf8(out);
    return out;
}

json makeAutoRequest(const Paths& p, const Training& t, const AutoDraft& d, const json& consent, const fs::path& output,
                     const std::string& version, const json& answer, bool planOnly, bool restart) {
    json src = json::array();
    for (const auto& s : d.sources) {
        if (s.file().empty()) continue;
        json j = {{"path", s.file()}, {"id", s.id}, {"title", s.title}};
        j.update(wayOf(d.treatOf(s)));
        src.push_back(std::move(j));
    }
    json r = {{"run_dir", pathToUtf8(t.dir)},
              {"name", d.name},
              {"quality", d.quality},
              {"sources", src},
              {"consent", consent},
              {"base_dir", pathToUtf8(p.base)},
              {"stems_dir", pathToUtf8(stemsModelDir(p))},
              {"sample_rate", t.meta.value("sample_rate", std::string("40k"))},
              {"mode", "natural"},
              {"creator", t.meta.value("creator", std::string())},
              {"app_version", version},
              {"output", pathToUtf8(output)},
              {"export_dir", pathToUtf8(t.dir / "export")},
              {"pause_file", pathToUtf8(autoPauseFile(t))},
              {"cancel_file", pathToUtf8(autoCancelFile(t))}};
    if (answer.is_object() && !answer.empty()) r["answer"] = answer;
    if (planOnly) r["stop_after"] = "analyze";
    if (restart) r["restart"] = true;
    return r;
}

static std::string plainPath(std::string p) {   // en Windows da igual la barra y la mayúscula
    for (char& c : p) c = c == '\\' ? '/' : char(std::tolower(static_cast<unsigned char>(c)));
    return p;
}

bool AutoState::knows(const std::string& path) const { return audios.count(plainPath(path)) > 0; }

bool AutoState::changed(const std::string& path, Treat now) const {
    const auto it = audios.find(plainPath(path));
    if (it == audios.end() || !it->second.way.is_object() || it->second.way == wayOf(now)) return false;
    // Si ya ha oído música, decir que es la voz sola (o dejar de decirlo) no cambia nada: sigue siendo una canción. Como en _same_work, de autovoice.py.
    const json& way = it->second.way;
    const bool same = now == Treat::Voice ? way == wayOf(Treat::Auto) || way == wayOf(Treat::Music) : now == Treat::Auto && way == wayOf(Treat::Voice);
    return !it->second.song || !same;
}

AutoState readAutoState(const fs::path& dir) {
    AutoState out;
    std::string text, err;
    if (!readFileToString(dir / "auto.json", text, err)) return out;
    const json j = json::parse(text, nullptr, false);
    if (!j.is_object()) return out;
    const auto part = [&](const char* k) { return j.contains(k) && j[k].is_object() ? j[k] : json::object(); };
    const json train = part("train");
    std::error_code ec;
    // Si se ha pedido empezar otra vez, ya no hay nada a medias, aunque los archivos de antes sigan ahí hasta que se prepare lo nuevo.
    const bool begun = !(j.contains("trained") && j["trained"].is_object()) && flag(part("dataset"), "done") && num(train, "global_step") > 0 && fs::exists(dir / "checkpoints" / "latest.pt", ec);
    out.half = begun && !flag(j, "restart");
    out.again = begun && flag(j, "restart");
    if (train.contains("last") && train["last"].is_object()) out.epochs = int(num(train["last"], "epoch"));
    out.stems = str(part("accepted"), "stems_model");
    for (const auto& s : list(j, "sources")) {
        auto& known = out.audios[plainPath(str(s, "path"))];
        if (s.is_object() && s.contains("opts")) known.way = s.contains("as") ? s["as"] : s["opts"];   // "as": con qué se hizo de verdad
        known.song = s.is_object() && s.contains("report") && s["report"].is_object() && s["report"].contains("music") && s["report"]["music"].is_object();
        const json cut = list(s, "sep");
        // Si el original ya no está, no se puede limpiar otra vez: vale lo que hay.
        out.oldClean = out.oldClean || (str(s, "with") != "roformer" && fs::exists(pathFromUtf8(str(s, "path")), ec) && std::any_of(cut.begin(), cut.end(), [](const json& b) { return b.is_boolean() && b.get<bool>(); }));
    }
    return out;
}

bool AutoStatus::apply(const json& ev, std::vector<AutoSource>& sources) {
    if (str(ev, "event") != "auto") return false;
    phase = std::clamp(int(num(ev, "phase_index")), 0, 7);
    message = str(ev, "message");
    etaText = str(ev, "eta_text");
    phaseValue = std::clamp(num(ev, "phase_value"), 0.0, 1.0);
    value = std::clamp(num(ev, "value"), 0.0, 1.0);
    eta = num(ev, "eta_seconds", -1);
    good = num(ev, "good_seconds"), goal = num(ev, "goal_seconds");
    for (const auto& s : list(ev, "sources"))
        for (auto& o : sources) {
            if (o.id != str(s, "id")) continue;
            o.state = str(s, "state"), o.stateText = str(s, "state_text"), o.note = str(s, "note"), o.warn = str(s, "warn");
            o.value = num(s, "value"), o.good = num(s, "good_seconds"), o.regular = num(s, "regular_seconds");
            if (const double t = num(s, "seconds"); t > 0) o.seconds = t;
        }
    if (ev.contains("train") && ev["train"].is_object()) {
        const json& t = ev["train"];
        epoch = int(num(t, "epoch")), epochs = int(num(t, "epochs", epochs));
        if (const auto f = str(t, "preview"); !f.empty()) preview = f;
        if (const auto f = str(t, "preview_real"); !f.empty()) previewReal = f;
        // Al acabar una vuelta llega su medida; los avisos de cada paso llevan "step".
        if (epoch > 0 && t.contains("val_conv") && !t.contains("step")) finished.push_back(t);
    }
    return true;
}

void addEpoch(json& history, const json& epoch) {
    json keep = json::array();
    const int n = int(num(epoch, "epoch"));
    if (history.is_array())
        for (const auto& e : history)
            if (int(num(e, "epoch")) < n) keep.push_back(e);
    keep.push_back(epoch);
    history = std::move(keep);
}

std::vector<float> learningCurve(const json& history) {
    std::vector<float> out;
    if (!history.is_array()) return out;
    for (const auto& e : history) {
        const double start = num(e, "val_start"), v = num(e, "val_conv", -1);
        if (start > 0 && v >= 0) out.push_back(float(1.0 - v / start));
    }
    return out;
}

bool parseQuestion(const json& ev, AutoQuestion& out) {
    if (str(ev, "event") != "need") return false;
    out = {};
    out.what = str(ev, "what");
    out.message = str(ev, "message");
    out.canContinue = flag(ev, "can_continue");
    out.usable = num(ev, "usable_seconds");
    out.apart = num(ev, "apart_seconds");
    out.noStems = flag(ev, "no_stems");
    out.songs = flag(ev, "songs");
    out.megabytes = num(ev, "download_mb");
    for (const auto& s : list(ev, "speakers")) {
        AutoSpeaker a;
        a.id = str(s, "id"), a.seconds = num(s, "seconds"), a.tone = num(s, "tone_hz");
        a.chosen = flag(s, "chosen_before") || (out.songs && flag(s, "new"));   // con canciones se quitan las que sobran: lo recién añadido viene marcado
        a.audios = s.contains("audios") ? int(num(s, "audios")) : int(list(s, "sources").size());
        for (const auto& m : list(s, "samples")) a.samples.push_back({str(m, "path"), str(m, "title"), str(m, "at"), num(m, "seconds")});
        if (!a.id.empty()) out.speakers.push_back(std::move(a));
    }
    // Lo normal es que casi todos sean de la misma persona: se quitan los que no, en vez de ir marcando uno a uno.
    if (out.songs && !flag(ev, "answered") && std::none_of(out.speakers.begin(), out.speakers.end(), [](const AutoSpeaker& s) { return s.chosen; }))
        for (auto& s : out.speakers) s.chosen = true;
    if (out.what != "speaker" && out.what != "more_audio" && out.what != "stems_model") out.what.clear();
    if (out.what == "speaker" && out.speakers.empty()) out.what.clear();
    return bool(out);
}

json questionToJson(const AutoQuestion& q) {
    if (!q) return nullptr;
    json sp = json::array();
    for (const auto& s : q.speakers) {
        json m = json::array();
        for (const auto& x : s.samples) m.push_back({{"path", x.path}, {"title", x.title}, {"at", x.at}, {"seconds", x.seconds}});
        sp.push_back({{"id", s.id}, {"seconds", s.seconds}, {"tone_hz", s.tone}, {"chosen_before", s.chosen}, {"audios", s.audios}, {"samples", m}});
    }
    return {{"event", "need"}, {"what", q.what}, {"message", q.message}, {"can_continue", q.canContinue},
            {"usable_seconds", q.usable}, {"apart_seconds", q.apart}, {"no_stems", q.noStems}, {"songs", q.songs}, {"answered", true}, {"download_mb", q.megabytes}, {"speakers", sp}};
}

json speakerAnswer(const AutoQuestion& q) {
    json ids = json::array();
    for (const auto& s : q.speakers)
        if (s.chosen) ids.push_back(s.id);
    if (ids.empty()) return nullptr;
    return {{"speaker", ids}};
}

bool parseDone(const json& r, AutoDone& out) {
    if (str(r, "status") != "done" || str(r, "output").empty()) return false;
    out = {};
    out.output = str(r, "output"), out.message = str(r, "message");
    out.preview = str(r, "preview"), out.previewReal = str(r, "preview_real");
    for (const auto& t : list(r, "tips"))
        if (t.is_string()) out.tips.push_back(t.get<std::string>());
    out.learned = r.contains("manner");
    for (const auto& w : list(r, "manner"))
        if (w.is_string() && out.words.size() < 8) out.words.push_back(w.get<std::string>());
    out.voiceSeconds = num(r, "voice_seconds");
    out.phrases = int(num(r, "phrases")), out.epochs = int(num(r, "epochs")), out.bestEpoch = int(num(r, "best_epoch"));
    out.stopped = flag(r, "stopped_early"), out.again = flag(r, "can_choose_again");
    return true;
}

}  // namespace surge::voice
