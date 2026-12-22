#include "services/voice/voice_sing.h"

#include <algorithm>
#include <fstream>

#include "services/util/paths.h"

namespace surge::voice {

using json = nlohmann::json;

namespace {

double num(const json& j, const char* key, double other = 0) {
    const auto it = j.find(key);
    return it != j.end() && it->is_number() ? it->get<double>() : other;
}
std::string text(const json& j, const char* key) {
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}
const json* list(const json& j, const char* key) {
    const auto it = j.find(key);
    return it != j.end() && it->is_array() ? &*it : nullptr;
}

}  // namespace

fs::path guideDir(const Paths& p) { return p.root / "guia"; }

SingTools parseSingTools(const json& r) {
    SingTools t;
    if (!r.is_object() || !r.contains("ready")) return t;
    t.known = true;
    t.ready = r["ready"].is_boolean() && r["ready"].get<bool>();
    const json *missing = list(r, "missing"), *files = list(r, "files"), *args = list(r, "install_args");
    t.packages = missing && !missing->empty();
    t.files = files && !files->empty();
    t.megabytes = std::max(0.0, (t.packages ? num(r, "install_mb") : 0) + (t.files ? num(r, "download_mb") : 0));
    t.message = text(r, "message");
    if (args)
        for (const json& a : *args)
            if (a.is_string()) t.installArgs.push_back(a.get<std::string>());
    return t;
}

bool installSinger(const Paths& p, const ProcessRunner& run, const SingStep& onStep, const std::atomic<bool>* cancel,
                   SingTools& out, std::string& error) {
    const auto say = [&](const std::string& t, double v, const std::string& line = {}) {
        if (onStep) onStep(t, v, line);
    };
    const json where = {{"guide_dir", pathToUtf8(guideDir(p))}};
    const auto check = [&] {
        const WorkerResult r = runWorker(p, run, "sing-check", where, nullptr, cancel, 90 * 1000);
        if (r.ok) out = parseSingTools(r.result);
        else error = r.cancelled ? "Cancelado" : r.error;
        return r.ok && out.known;
    };
    error.clear();
    say("Mirando qué falta", 0.02);
    if (!check()) {
        if (error.empty()) error = "El motor de voz no ha contestado. Repáralo en Voice Lab, pestaña Motor.";
        return false;
    }
    if (out.packages) {
        const std::string what = "Instalando las piezas para cantar";
        say(what, 0.05);
        if (!runEnvPython(p, run, out.installArgs, [&](const std::string& l) { say(what, 0.08, l); }, cancel, error)) {
            if (error != "Cancelado") error = "No se han podido instalar las piezas para cantar. " + error;
            return false;
        }
    }
    if (out.files) {
        const WorkerResult r = runWorker(p, run, "sing-get", where,
                                         [&](const WorkerEvent& e) {
                                             if (e.event == "progress") say(e.stage, 0.12 + 0.84 * std::clamp(e.value, 0.0, 1.0));
                                         },
                                         cancel);
        if (!r.ok) {
            error = r.cancelled ? "Cancelado" : r.error;
            return false;
        }
    }
    say("Comprobando que está todo", 0.97);
    if (!check()) return false;
    if (!out.ready) error = out.message.empty() ? "Algo ha quedado sin instalar. Vuelve a intentarlo." : out.message;
    return out.ready;
}

void SingProgress::expect(const json& request) {
    lines.clear();
    const json* parts = list(request, "parts");
    if (!parts) return;
    for (const json& p : *parts) {
        const std::string part = text(p, "id");
        if (const json* all = list(p, "lines"))
            for (const json& l : *all)
                if (const std::string id = text(l, "id"); !id.empty()) lines[id].parts[part] = 0;
    }
}

bool SingProgress::feed(const WorkerEvent& e) {
    if (e.event == "progress") {
        if (!e.stage.empty()) stage = e.stage;
        value = std::clamp(e.value, 0.0, 1.0);
        if (e.data.contains("eta") && e.data["eta"].is_number()) eta = std::max(0.0, e.data["eta"].get<double>());
        return true;
    }
    if (e.event != "line") return false;
    const std::string id = text(e.data, "id"), part = text(e.data, "part"), state = text(e.data, "state");
    if (id.empty()) return false;
    Line& l = lines[id];
    double& mine = l.parts[part];
    if (state == "error") {
        l.state = State::Failed;
        if (l.message.empty()) l.message = e.message;
        mine = 1;
    } else if (state == "done") {
        mine = 1;
    } else {
        mine = std::max(mine, std::clamp(e.value, 0.0, 0.99));
        now = id;
    }
    double sum = 0;
    bool all = true;
    for (const auto& [_, v] : l.parts) sum += v, all = all && v >= 1;
    l.value = sum / double(l.parts.size());
    if (l.state != State::Failed) l.state = all ? State::Done : State::Singing;
    return true;
}

int SingProgress::done() const {
    return int(std::count_if(lines.begin(), lines.end(), [](const auto& x) { return x.second.value >= 1; }));
}

std::vector<std::string> SingProgress::failed() const {
    std::vector<std::string> out;
    for (const auto& [id, l] : lines)
        if (l.state == State::Failed) out.push_back(id);
    return out;
}

bool parseSung(const json& r, SungResult& out) {
    out = SungResult();
    if (!r.is_object()) return false;
    if (const json* parts = list(r, "parts"))
        for (const json& p : *parts) {
            SungTrack t{text(p, "id"), text(p, "output"), num(p, "seconds"), num(p, "peak")};
            if (!t.part.empty() && !t.path.empty()) out.parts.push_back(std::move(t));
        }
    if (const json* all = list(r, "warnings"))
        for (const json& w : *all)
            if (w.is_string()) out.warnings.push_back(w.get<std::string>());
    out.failed = int(num(r, "failed"));
    out.elapsed = num(r, "elapsed");
    out.device = text(r, "device");
    if (const auto it = r.find("range"); it != r.end() && it->is_object()) {
        out.range.known = true;
        out.range.above = std::clamp(num(*it, "above_share"), 0.0, 1.0);
        out.range.below = std::clamp(num(*it, "below_share"), 0.0, 1.0);
        out.range.suggest = std::clamp(int(num(*it, "suggest_semitones")), -24, 24);
    }
    return !out.parts.empty();
}

}  // namespace surge::voice
