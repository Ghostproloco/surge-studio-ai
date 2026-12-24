#include "services/music_ai/music_engine.h"

#include <algorithm>
#include <cmath>

#include "services/projects/project_io.h"
#include "services/voice/voice_compute.h"

namespace surge::musicai {

using json = nlohmann::json;

namespace {

std::string readText(const fs::path& f) {
    std::string s, err;
    readFileToString(f, s, err);
    return s;
}
fs::path torchList(const voice::Paths& p, voice::Flavor f) {
    // En Linux el PyTorch de siempre ya trae CUDA.
#ifdef _WIN32
    if (f == voice::Flavor::Cuda) return p.requirements.parent_path() / "requirements-music-cuda.txt";
#else
    (void)f;
#endif
    return p.requirements.parent_path() / "requirements-music-torch.txt";
}
std::string wanted(const voice::Paths& p, voice::Flavor f) { return readText(torchList(p, f)) + readText(p.requirements); }

// Los archivos de una red, comprobados uno a uno al bajarlos ("comprobado.json": archivo -> "bytes:fecha"). Aqui se mira que sigan y midan lo mismo.
bool filesThere(const voice::Paths& p, const std::vector<std::string>& files) {
    const json j = json::parse(readText(p.base / "comprobado.json"), nullptr, false);
    if (!j.is_object()) return false;
    for (const std::string& f : files) {
        const auto it = j.find(f);
        if (it == j.end() || !it->is_string()) return false;
        std::error_code ec;
        const auto size = fs::file_size(p.base / pathFromUtf8(f), ec);
        if (ec || std::to_string(size) != it->get<std::string>().substr(0, it->get<std::string>().find(':'))) return false;
    }
    return !files.empty();
}
std::vector<std::string> filesOf(const std::string& model) {
    if (model == "planner") return {"planner/model.safetensors", "planner/tokenizer.json"};
    std::vector<std::string> f = {"text/model.safetensors", "text/tokenizer.json", "sound.safetensors", "silence.pt"};
    if (model == "large") f.insert(f.end(), {"large-1.safetensors", "large-2.safetensors", "large-words.safetensors", "large-tokenizer.safetensors", "large-detokenizer.safetensors"});
    else f.push_back("normal.safetensors");
    return f;
}

std::string text(const json& j, const char* key) { return j.is_object() && j.contains(key) && j[key].is_string() ? j[key].get<std::string>() : std::string(); }
double number(const json& j, const char* key) { return j.is_object() && j.contains(key) && j[key].is_number() ? j[key].get<double>() : 0.0; }

}  // namespace

const std::vector<Model>& models() {
    static const std::vector<Model> k = {
        {"normal", "Normal", "Va en casi cualquier tarjeta NVIDIA de los últimos años.", 6.3, 6},
        {"large", "Grande", "Suena mejor. Pide una tarjeta de 12 GB o más.", 11.5, 12},
    };
    return k;
}
const Model* findModel(const std::string& key) {
    for (const Model& m : models())
        if (key == m.key) return &m;
    return nullptr;
}

double gigabytes(const std::string& net) {
    const Model* const m = findModel(net);
    return m ? m->gigabytes : kPlannerGb;
}

voice::Paths makePaths(const fs::path& dataRoot, const fs::path& appDir) {
    voice::Paths p = voice::makePaths(dataRoot, appDir);
    p.base = dataRoot / "pesos";
    p.worker = appDir / "ai_worker" / "music_worker.py";
    p.requirements = appDir / "ai_worker" / "requirements-music.txt";
    p.who = "motor de música";
    return p;
}

bool State::has(const std::string& model) const { return std::find(models.begin(), models.end(), model) != models.end(); }

State readState(const voice::Paths& p) {
    State s;
    std::error_code ec;
    for (const char* m : {"normal", "large", "planner"})
        if (filesThere(p, filesOf(m))) s.models.push_back(m);
    if (!fs::exists(voice::envPython(p), ec)) return s;
    const json j = json::parse(readText(p.marker()), nullptr, false);
    if (!j.is_object()) return s;
    s.flavor = text(j, "flavor") == "cuda" ? "cuda" : "cpu";
    s.outdated = text(j, "requirements") != wanted(p, voice::flavorFromKey(s.flavor));
    s.torch = text(j, "torch");
    s.python = text(j, "python");
    s.device = text(j, "device");
    s.gpu = text(j, "gpu");
    s.why = text(j, "why");
    s.vramGb = number(j, "vram");
    s.installed = s.has("normal") || s.has("large");
    return s;
}

std::string bestModel(const State& s) {
    if (s.has("large") && (!s.has("normal") || (s.device == "cuda" && s.vramGb >= findModel("large")->vramGb - 1))) return "large";
    return "normal";
}

bool addModel(const voice::Paths& p, const voice::ProcessRunner& run, const std::string& model, const StepSink& onStep, const std::atomic<bool>* cancel, std::string& error, double from, double to) {
    const auto res = voice::runWorker(p, run, "get", {{"folder", pathToUtf8(p.base)}, {"model", model}}, [&](const voice::WorkerEvent& ev) {
        if (!onStep || ev.event != "progress") return;
        const int left = int(number(ev.data, "left"));
        onStep(3, ev.stage + (left > 90 ? " · quedan unos " + std::to_string((left + 59) / 60) + " min" : left > 0 ? " · queda menos de dos minutos" : ""), from + (to - from) * ev.value, "");
    }, cancel);
    if (!res.ok) error = res.cancelled ? "Cancelado" : res.error;
    return res.ok;
}

bool install(const voice::Paths& p, const voice::PythonFound& py, const voice::ProcessRunner& run, const std::vector<std::string>& nets, const StepSink& onStep, const std::atomic<bool>* cancel,
             std::string& error, const std::string& flavorName) {
    std::error_code ec;
    const voice::Flavor flavor = voice::flavorFromKey(flavorName);
    const fs::path torch = torchList(p, flavor);
    if (!py.usable()) {
        error = py.error;
        return false;
    }
    if (!fs::exists(p.worker, ec) || !fs::exists(p.requirements, ec) || !fs::exists(torch, ec)) {
        error = "Faltan los archivos del motor (ai_worker) junto al programa.";
        return false;
    }
    fs::create_directories(p.root, ec);
    const auto say = [&](int step, const std::string& what, double fraction) {
        if (onStep) onStep(step, what, fraction, "");
        return [&onStep, step, what, fraction](const std::string& line) {
            if (onStep) onStep(step, what, fraction, line);
        };
    };
    if (!voice::ensureEnv(p, py, run, say(1, "Creando el entorno de Python aislado", 0.0), cancel, error)) return false;
    // pip lo baja todo antes de tocar nada: mientras baja, el motor que ya hubiera sigue entero y vale. Desde que empieza a cambiar
    // paquetes, y hasta la comprobación final, queda como no instalado.
    const auto packages = [&](const fs::path& list, bool alone, const std::string& what, double from, double to, double bytes) {
        std::vector<std::string> args;
        if (alone) args.push_back("--no-deps");
        args.insert(args.end(), {"-r", pathToUtf8(list)});
        if (onStep) onStep(2, what, from, "");
        voice::PipMeter meter(bytes);
        const bool ok = voice::pipInstall(p, run, args, meter, [&](const std::string& line, double v) {
            if (meter.installing()) fs::remove(p.marker(), ec);
            if (onStep) onStep(2, what, from + (to - from) * v, line);
        }, cancel, error);
        if (ok) return fs::remove(p.marker(), ec), true;
        if (error != "Cancelado") error = "No se han podido instalar los paquetes. " + error;
        return false;
    };
    const bool card = flavor == voice::Flavor::Cuda;
    if (!packages(torch, false, card ? "Instalando PyTorch para tarjetas NVIDIA (unos 3 GB)" : "Instalando PyTorch", 0.02, 0.25, card ? 2.4e9 : 0.2e9)) return false;
    if (!packages(p.requirements, true, "Instalando lo que necesita la IA de música", 0.26, 0.29, 0.06e9)) return false;
    say(3, "Bajando la IA de música", 0.3);
    double all = 0, done = 0;
    for (const std::string& n : nets) all += gigabytes(n);
    for (const std::string& n : nets) {
        const double from = done / all, to = (done += gigabytes(n)) / all;
        if (!addModel(p, run, n, onStep, cancel, error, 0.3 + 0.65 * from, 0.3 + 0.65 * to)) return false;
    }

    say(4, "Comprobando el motor", 0.97);
    const auto chk = voice::runWorker(p, run, "check", {{"folder", pathToUtf8(p.base)}}, nullptr, cancel, 5 * 60 * 1000);
    if (!chk.ok) {
        error = chk.cancelled ? "Cancelado" : "El motor no responde: " + chk.error + (chk.log.empty() ? "" : "\n" + chk.log);
        return false;
    }
    const json marker = {{"version", 1}, {"flavor", voice::flavorKey(flavor)}, {"python", text(chk.result, "python")}, {"torch", text(chk.result, "torch")},
                         {"device", text(chk.result, "device")}, {"gpu", text(chk.result, "gpu")}, {"vram", number(chk.result, "vram")}, {"why", text(chk.result, "why")},
                         {"installed_at", timestampIso()}, {"requirements", wanted(p, flavor)}};
    if (!writeFileAtomic(p.marker(), marker.dump(2, ' ', false, json::error_handler_t::replace), error)) return false;
    say(4, "IA de música instalada", 1.0);
    return true;
}

Order orderFor(const beat::BeatPlan& plan, Stem stem) {
    Order o;
    o.caption = caption(plan, stem);
    o.tags = tags(plan);
    o.key = keyName(plan);
    o.meter = meter(plan);
    o.bpm = plan.bpm;
    o.seconds = plan.seconds();
    return o;
}

std::vector<std::vector<std::string>> chordsOf(const beat::BeatPlan& plan) {
    constexpr const char* names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    using compose::Quality;
    const auto triads = [&](const compose::Chord& c) {
        const auto name = [&](int up, bool minor) { return std::string(names[((c.root + up) % 12 + 12) % 12]) + (minor ? "m" : ""); };
        switch (c.quality) {
            case Quality::Minor: return std::vector<std::string>{name(0, true)};
            case Quality::Min7: return std::vector<std::string>{name(0, true), name(3, false)};
            case Quality::Maj7: return std::vector<std::string>{name(0, false), name(4, true)};
            case Quality::Dim: case Quality::Dim7: return std::vector<std::string>{name(0, true), name(3, true)};
            case Quality::HalfDim7: return std::vector<std::string>{name(0, true), name(3, true)};
            case Quality::Sus2: case Quality::Sus4: return std::vector<std::string>{name(0, false), name(0, true)};
            default: return std::vector<std::string>{name(0, false)};
        }
    };
    int loop = 0;
    for (const int n : plan.chordTicks) loop += n;
    std::vector<std::vector<std::string>> out;
    for (const beat::SectionPlan& s : plan.sections)   // el ciclo vuelve a empezar en cada parte
        for (int i = 0; i < s.bars; ++i) {
            std::vector<std::string> all;
            const int from = i * plan.barTicks(), to = from + plan.barTicks();
            for (int at = 0; loop > 0 && at < to; at += loop)
                for (size_t k = 0, t = size_t(at); k < plan.chords.size() && k < plan.chordTicks.size(); t += size_t(plan.chordTicks[k++]))
                    if (int(t) < to && int(t) + plan.chordTicks[k] > from)
                        for (std::string& x : triads(plan.chords[k]))
                            if (std::find(all.begin(), all.end(), x) == all.end()) all.push_back(std::move(x));
            out.push_back(std::move(all));
        }
    return out;
}

Order ownOrder(const beat::BeatPlan& plan) {
    // No se le da nada de SURGE. Lo que oye en una partitura es lo que toca: con la de SURGE sin su melodía, no pone ninguna (docs/MUSIC_AI.md).
    Order o = orderFor(plan);
    o.caption = story(plan);
    o.tags = shots(plan);
    o.write = true;
    o.fix = true;
    return o;
}

Order looseOrder(const beat::BeatPlan& plan, const std::string& base) {
    Order o = ownOrder(plan);
    o.write = false;
    // Se parte de la de SURGE casi hecha ruido, y su partitura manda en los cuatro primeros pasos: ahí quedan puestos el tempo, los acordes y la melodía. En los demás va suelta.
    o.base = base;
    o.strength = 0.9;
    o.follow = true;
    o.lead = 4;
    return o;
}

json makeRequest(const voice::Paths& p, const Order& o, const fs::path& outDir, const std::string& name) {
    json j = {{"folder", pathToUtf8(p.base)}, {"model", o.model}, {"device", voice::normalizeDevice(o.device)}, {"out", pathToUtf8(outDir)}, {"name", name},
              {"caption", o.caption}, {"tags", o.tags}, {"key", o.key}, {"meter", o.meter}, {"bpm", o.bpm}, {"seconds", o.seconds}, {"seeds", json::array()}};
    for (const uint32_t s : o.seeds) j["seeds"].push_back(s & 0x7FFFFFFFu);
    if (o.seeds.empty()) j["seeds"].push_back(1);
    if (!o.base.empty()) j["base"] = {{"path", o.base}, {"strength", std::clamp(o.strength, 0.3, 1.0)}, {"follow", o.follow}};
    if (!o.base.empty() && o.follow && o.lead > 0) j["base"]["lead"] = o.lead;
    if (!o.old.empty() && o.from >= 0 && o.to > o.from) j["part"] = {{"path", o.old}, {"from", o.from}, {"to", o.to}};
    if (o.write && o.base.empty()) j["write"] = true;
    if (o.fix) j["fix"] = true;
    if (!o.language.empty()) j["language"] = o.language;
    return j;
}

bool parseMade(const json& result, std::vector<Made>& out) {
    out.clear();
    if (!result.is_object() || !result.contains("files") || !result["files"].is_array()) return false;
    for (const json& f : result["files"]) {
        if (text(f, "path").empty()) return false;
        out.push_back({text(f, "path"), uint32_t(std::max(0.0, number(f, "seed"))), {}});
        if (const auto v = f.find("verses"); v != f.end() && v->is_array())
            for (const json& x : *v) out.back().verses.push_back({text(x, "text"), number(x, "from"), number(x, "to"), number(x, "seen")});
    }
    return !out.empty();
}

double estimate(const Order& o, bool gpu, double perSecond) {
    // Sin haberlo probado aun: en una tarjeta, lo que tarda en cargar; sin ella, medido en cuatro nucleos.
    const double each = perSecond > 0 ? perSecond : (gpu ? 0.15 : 3.2) + (o.write ? gpu ? 0.15 : 4.5 : 0), load = (gpu ? 25 : 45) + (o.write ? gpu ? 10 : 80 : 0);
    return load + each * o.seconds * double(std::max<size_t>(1, o.seeds.size()));
}

}  // namespace surge::musicai
