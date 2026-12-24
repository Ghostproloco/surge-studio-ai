#include "services/voice/voice_training.h"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <system_error>

#include "services/projects/project_io.h"

namespace surge::voice {

using json = nlohmann::json;

fs::path trainingsRoot(const fs::path& documents) { return documents / "Entrenamientos de voz"; }

static std::string lowerExt(const fs::path& p) {
    std::string e = pathToUtf8(p.extension());
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return e;
}

bool saveTraining(const Training& t, std::string& error) {
    return writeFileAtomic(t.dir / kTrainingFile, t.meta.dump(1, ' ', false, nlohmann::json::error_handler_t::replace), error);
}

bool loadTraining(const fs::path& dir, Training& out, std::string& error) {
    std::string text;
    if (!readFileToString(dir / kTrainingFile, text, error)) return false;
    json j = json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object() || j.value("format", 0) != 1) {
        error = "entrenamiento.json no es válido";
        return false;
    }
    out.dir = dir;
    out.meta = std::move(j);
    return true;
}

bool createTraining(const fs::path& root, const std::string& name, const std::string& creator,
                    const std::string& sampleRate, const json& consent, Training& out, std::string& error, const std::vector<fs::path>& others) {
    if (sampleRate != "40k" && sampleRate != "48k" && sampleRate != "32k") {
        error = "Frecuencia no admitida";
        return false;
    }
    std::string trimmed = name;
    while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back()))) trimmed.pop_back();
    while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.front()))) trimmed.erase(0, 1);
    if (trimmed.size() > 80) trimmed.resize(80);
    std::string clean = trimmed.empty() ? std::string("Mi voz") : sanitizeFileName(trimmed);
    std::error_code ec;
    fs::create_directories(root, ec);
    if (ec) {
        error = "No se pudo crear " + pathToUtf8(root) + ": " + ec.message();
        return false;
    }
    fs::path dir = uniquePath(root / pathFromUtf8(clean));
    for (int n = 2; std::any_of(others.begin(), others.end(), [&](const fs::path& o) { return fs::exists(o / dir.filename(), ec); }); ++n)
        dir = uniquePath(root / pathFromUtf8(clean + " (" + std::to_string(n) + ")"));
    for (const char* sub : {"fuentes", "checkpoints", "export"}) {
        fs::create_directories(dir / sub, ec);
        if (ec) {
            error = "No se pudo crear la carpeta del entrenamiento: " + ec.message();
            return false;
        }
    }
    out.dir = dir;
    out.meta = {{"format", 1},
                {"name", trimmed.empty() ? clean : trimmed},
                {"creator", creator},
                {"sample_rate", sampleRate},
                {"consent", consent},
                {"created_at", timestampIso()},
                {"sources", json::array()},
                {"report", nullptr},
                {"params", {{"epochs", 200}, {"batch_size", 4}, {"save_every", 5}, {"natural", true}, {"automatic", true}}},
                {"history", json::array()},
                {"status", "new"},
                {"exports", json::array()}};
    return saveTraining(out, error);
}

std::vector<Training> listTrainings(const std::vector<fs::path>& roots) {
    std::vector<std::pair<fs::file_time_type, Training>> found;
    std::error_code ec;
    for (size_t i = 0; i < roots.size(); ++i) {
        if (!fs::is_directory(roots[i], ec) || std::find(roots.begin(), roots.begin() + std::ptrdiff_t(i), roots[i]) != roots.begin() + std::ptrdiff_t(i)) continue;
        for (auto& e : fs::directory_iterator(roots[i], ec)) {
            if (!e.is_directory(ec)) continue;
            Training t;
            std::string err;
            if (!loadTraining(e.path(), t, err)) continue;
            auto when = fs::last_write_time(e.path() / kTrainingFile, ec);
            found.emplace_back(when, std::move(t));
        }
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<Training> out;
    for (auto& f : found) out.push_back(std::move(f.second));
    return out;
}

fs::path sourcesDir(const Training& t) { return t.dir / "fuentes"; }
fs::path pauseFile(const Training& t) { return t.dir / "checkpoints" / "pausa.flag"; }

bool hasCheckpoint(const Training& t) {
    std::error_code ec;
    return fs::is_regular_file(t.dir / "checkpoints" / "latest.pt", ec);
}

std::vector<fs::path> listSources(const Training& t) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(sourcesDir(t), ec))
        if (e.is_regular_file(ec) && lowerExt(e.path()) == ".wav") out.push_back(e.path());
    std::sort(out.begin(), out.end());
    return out;
}

fs::path sourceTarget(const Training& t, const std::string& label) {
    std::string stem = sanitizeFileName(pathToUtf8(pathFromUtf8(label).stem()));
    if (stem.size() > 60) stem.resize(60);
    const size_t n = listSources(t).size() + 1;
    char num[16];
    std::snprintf(num, sizeof num, "%03zu_", n);
    return uniquePath(sourcesDir(t) / pathFromUtf8(num + stem + ".wav"));
}

json makeDatasetRequest(const Paths& p, const Training& t) {
    json inputs = json::array();
    for (auto& f : listSources(t)) inputs.push_back(pathToUtf8(f));
    return {{"run_dir", pathToUtf8(t.dir)},
            {"inputs", inputs},
            {"sample_rate", t.meta.value("sample_rate", std::string("40k"))},
            {"base_dir", pathToUtf8(p.base)},
            {"device", "auto"}};
}

json makeTrainRequest(const Paths& p, const Training& t, const TrainParams& tp) {
    return {{"run_dir", pathToUtf8(t.dir)},
            {"base_dir", pathToUtf8(p.base)},
            {"mode", tp.natural ? "natural" : "classic"},
            {"auto", tp.automatic},
            {"epochs", std::clamp(tp.epochs, 1, 2000)},
            {"batch_size", std::clamp(tp.batchSize, 1, 32)},
            {"save_every", std::clamp(tp.saveEvery, 1, 100)},
            {"resume", tp.resume},
            {"pause_file", pathToUtf8(pauseFile(t))},
            {"seed", 1234},
            {"device", "auto"}};
}

json makeExportRequest(const Training& t, const fs::path& output, const std::string& appVersion) {
    return {{"run_dir", pathToUtf8(t.dir)},
            {"name", t.name()},
            {"creator", t.meta.value("creator", std::string())},
            {"consent", t.meta.contains("consent") ? t.meta["consent"] : json::object()},
            {"app_version", appVersion},
            {"output", pathToUtf8(output)},
            {"export_dir", pathToUtf8(t.dir / "export")}};
}

static double num(const json& j, const char* k) {
    return j.contains(k) && j[k].is_number() ? j[k].get<double>() : 0.0;
}

bool parseTrainStep(const WorkerEvent& ev, TrainStep& out) {
    if (ev.event != "step" || !ev.data.is_object()) return false;
    const json& j = ev.data;
    for (const char* k : {"epoch", "epochs", "step", "steps", "global_step"})
        if (!j.contains(k) || !j[k].is_number_integer()) return false;
    out = TrainStep();
    out.epoch = j["epoch"].get<int>();
    out.epochs = j["epochs"].get<int>();
    out.step = j["step"].get<int>();
    out.steps = j["steps"].get<int>();
    out.globalStep = j["global_step"].get<int>();
    out.secPerStep = num(j, "sec_per_step");
    out.lossMel = num(j, "loss_mel");
    out.lossKl = num(j, "loss_kl");
    out.lossFm = num(j, "loss_fm");
    out.lossGen = num(j, "loss_gen");
    out.lossDisc = num(j, "loss_disc");
    out.eta = j.contains("eta") && j["eta"].is_number() ? j["eta"].get<double>() : -1.0;
    return out.epochs > 0 && out.steps > 0;
}

bool isEpochEvent(const WorkerEvent& ev) {
    return ev.event == "epoch" && ev.data.is_object() && ev.data.contains("epoch") && ev.data["epoch"].is_number_integer();
}

double etaSeconds(const TrainStep& s) {
    if (s.eta >= 0) return s.eta;
    if (s.secPerStep <= 0 || s.steps <= 0 || s.epochs <= 0) return -1;
    const double left = double(s.epochs - s.epoch) * s.steps + double(s.steps - s.step);
    return std::max(0.0, left) * s.secPerStep;
}

std::string formatDuration(double seconds) {
    if (seconds < 0) return "-";
    const long s = long(std::lround(seconds));
    char b[48];
    if (s < 60)
        std::snprintf(b, sizeof b, "%ld s", s);
    else if (s < 600)
        std::snprintf(b, sizeof b, "%ld min %02ld s", s / 60, s % 60);
    else if (s < 3600)
        std::snprintf(b, sizeof b, "%ld min", (s + 30) / 60);
    else
        std::snprintf(b, sizeof b, "%ld h %02ld min", s / 3600, (s % 3600) / 60);
    return b;
}

TrainQuality trainQuality(const json& history) {
    TrainQuality q;
    if (!history.is_array()) return q;
    for (const json& e : history) {
        if (!e.is_object()) continue;
        q.epoch = std::max(q.epoch, e.value("epoch", 0));
        const double v = num(e, "val_conv");
        if (q.start <= 0) q.start = num(e, "val_start");
        if (v > 0) q.last = v;
        const int b = e.contains("best_epoch") && e["best_epoch"].is_number_integer() ? e["best_epoch"].get<int>() : 0;
        if (b > 0) {
            q.bestEpoch = b;
            if (e.contains("best") && e["best"].is_boolean() && e["best"].get<bool>() && v > 0) q.best = v;
        }
        q.stopped = e.contains("stopped") && e["stopped"].is_boolean() && e["stopped"].get<bool>();
    }
    if (q.best <= 0) q.bestEpoch = 0;
    return q;
}

std::string qualityText(const TrainQuality& q) {
    if (!q.known()) return q.epoch > 0 ? std::to_string(q.epoch) + (q.epoch == 1 ? " época hecha" : " épocas hechas") : std::string();
    const int pct = int(std::lround(100.0 * q.improvement()));
    std::string s;
    if (pct <= 0)
        s = "Todavía no mejora la voz de partida";
    else
        s = "Se acerca un " + std::to_string(pct) + " % más a la voz real que al empezar";
    const int n = q.sinceBest();
    if (q.stopped) return s + ". Ha parado solo: ya no mejoraba.";
    if (n >= 5) return s + ". Lleva " + std::to_string(n) + " épocas sin mejorar.";
    return s + ".";
}

fs::path previewFile(const Training& t) { return t.dir / "checkpoints" / "preview.wav"; }
fs::path previewRealFile(const Training& t) { return t.dir / "checkpoints" / "preview_real.wav"; }

std::string trainingStatusText(const Training& t) {
    const std::string st = t.meta.value("status", std::string("new"));
    const int done = t.meta.contains("history") && t.meta["history"].is_array() ? int(t.meta["history"].size()) : 0;
    const int total = t.meta.contains("params") ? t.meta["params"].value("epochs", 0) : 0;
    char b[120];
    if (st == "trained") {
        std::snprintf(b, sizeof b, "Entrenado: %d épocas", done);
        return b;
    }
    if (st == "paused" || st == "stopped") {
        std::snprintf(b, sizeof b, "%s en la época %d de %d", st == "paused" ? "En pausa" : "Detenido", done, total);
        return b;
    }
    if (st == "dataset") return "Dataset listo";
    return listSources(t).empty() ? "Sin audio todavía" : "Audio añadido; falta preparar el dataset";
}

}  // namespace surge::voice
