#include "services/voice/voice_engine.h"
#include "services/voice/voice_compute.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <deque>
#include <system_error>

namespace surge::voice {

using json = nlohmann::json;

Paths makePaths(const fs::path& dataRoot, const fs::path& appDir) {
    Paths p;
    p.root = dataRoot;
    p.env = dataRoot / "env";
    p.base = dataRoot / "base";
    p.tmp = dataRoot / "tmp";
    p.worker = appDir / "ai_worker" / "voice_worker.py";
    p.requirements = appDir / "ai_worker" / "requirements.txt";
    return p;
}

fs::path envPython(const Paths& p) {
#ifdef _WIN32
    return p.env / "Scripts" / "python.exe";
#else
    return p.env / "bin" / "python3";
#endif
}

bool parsePythonVersion(const std::string& text, int& major, int& minor) {
    size_t pos = text.find("Python ");
    if (pos == std::string::npos) return false;
    int a = 0, b = 0;
    if (std::sscanf(text.c_str() + pos + 7, "%d.%d", &a, &b) != 2) return false;
    major = a;
    minor = b;
    return true;
}

PythonFound findSystemPython(const ProcessRunner& run) {
    PythonFound r;
    std::vector<std::vector<std::string>> cands;
#ifdef _WIN32
    for (int m = kPyMaxMinor; m >= kPyMinMinor; --m) cands.push_back({"py", "-3." + std::to_string(m)});
    cands.push_back({"python"});
#else
    for (int m = kPyMaxMinor; m >= kPyMinMinor; --m) cands.push_back({"python3." + std::to_string(m)});
    cands.push_back({"python3"});
    cands.push_back({"python"});
#endif
    std::string seen;
    for (auto& c : cands) {
        std::vector<std::string> args = c;
        args.push_back("--version");
        std::string out;
        int code = -1;
        if (!run(args, [&](const std::string& l) { out += l + "\n"; }, nullptr, code, 20000) || code != 0) continue;
        int ma = 0, mi = 0;
        if (!parsePythonVersion(out, ma, mi)) continue;
        if (ma == 3 && mi >= kPyMinMinor && mi <= kPyMaxMinor) {
            r.ok = true;
            r.cmd = c;
            r.version = std::to_string(ma) + "." + std::to_string(mi);
            return r;
        }
        if (seen.empty()) seen = std::to_string(ma) + "." + std::to_string(mi);
    }
    r.error = seen.empty() ? "No se encontro Python en este equipo."
                           : "Se encontro Python " + seen + ", pero hace falta 3.12, 3.13 o 3.14.";
    return r;
}

bool parseWorkerLine(const std::string& line, WorkerEvent& out) {
    if (line.empty() || line[0] != '{') return false;
    json j = json::parse(line, nullptr, false);
    if (j.is_discarded() || !j.is_object() || !j.contains("event") || !j["event"].is_string()) return false;
    out = WorkerEvent();
    out.event = j["event"].get<std::string>();
    if (j.contains("stage") && j["stage"].is_string()) out.stage = j["stage"].get<std::string>();
    if (j.contains("message") && j["message"].is_string()) out.message = j["message"].get<std::string>();
    if (j.contains("value") && j["value"].is_number()) out.value = std::clamp(j["value"].get<double>(), 0.0, 1.0);
    out.data = std::move(j);
    return true;
}

WorkerResult runWorker(const Paths& p, const ProcessRunner& run, const std::string& command, const json& request,
                       const std::function<void(const WorkerEvent&)>& onProgress, const std::atomic<bool>* cancel,
                       int timeoutMs) {
    WorkerResult r;
    std::error_code ec;
    fs::create_directories(p.tmp, ec);
    fs::path req = p.tmp / ("peticion_" + newId() + ".json");
    std::string err;
    if (!writeFileAtomic(req, request.dump(), err)) {
        r.error = "No se pudo escribir la peticion: " + err;
        return r;
    }
    std::deque<std::string> tail;
    bool gotResult = false;
    int code = -1;
    const bool launched = run({pathToUtf8(envPython(p)), "-I", pathToUtf8(p.worker), command, pathToUtf8(req)},
                              [&](const std::string& line) {
                                  WorkerEvent ev;
                                  if (parseWorkerLine(line, ev)) {
                                      if (ev.event == "result") {
                                          r.result = ev.data;
                                          r.result.erase("event");
                                          gotResult = true;
                                      } else if (ev.event == "error") {
                                          r.error = ev.message.empty() ? "Error en el motor de voz" : ev.message;
                                      } else if (onProgress) {
                                          onProgress(ev);  // progress, step, epoch...
                                      }
                                  } else if (!line.empty()) {
                                      tail.push_back(line);
                                      if (tail.size() > 12) tail.pop_front();
                                  }
                              },
                              cancel, code, timeoutMs);
    fs::remove(req, ec);
    for (auto& l : tail) r.log += l + "\n";
    if (!launched) {
        r.error = "No se pudo iniciar el motor de voz (falta el entorno de Python: reinstalalo).";
        return r;
    }
    if (cancel && cancel->load()) {
        r.cancelled = true;
        r.error = "Cancelado";
        return r;
    }
    if (code == 0 && gotResult) {
        r.ok = true;
        return r;
    }
    if (r.error.empty())
        r.error = code == -1 ? "El motor de voz se detuvo (tiempo agotado o cerrado a la fuerza)."
                             : "El motor de voz termino con el codigo " + std::to_string(code) + ".";
    return r;
}

static std::string readText(const fs::path& f) {
    std::string s, err;
    readFileToString(f, s, err);
    return s;
}

InstallState readInstallState(const Paths& p) {
    InstallState st;
    std::error_code ec;
    if (!fs::exists(envPython(p), ec)) return st;
    json j = json::parse(readText(p.marker()), nullptr, false);
    if (j.is_discarded() || !j.is_object()) return st;
    st.installed = true;
    st.flavor = j.value("flavor", std::string("cpu")) == "cuda" ? "cuda" : "cpu";
    st.outdated = j.value("requirements", std::string()) != readText(requirementsFor(p, flavorFromKey(st.flavor)));
    st.torch = j.value("torch", std::string());
    st.device = j.value("device", std::string());
    st.python = j.value("python", std::string());
    return st;
}

bool installEngine(const Paths& p, const PythonFound& py, const ProcessRunner& run,
                   const std::function<void(int, const std::string&, double, const std::string&)>& onStep,
                   const std::atomic<bool>* cancel, std::string& error, const std::string& flavorKeyStr) {
    std::error_code ec;
    const Flavor flavor = flavorFromKey(flavorKeyStr);
    const fs::path reqFile = requirementsFor(p, flavor);
    if (!py.ok) {
        error = py.error;
        return false;
    }
    if (!fs::exists(p.worker, ec) || !fs::exists(reqFile, ec)) {
        error = "Faltan los archivos del motor (ai_worker) junto al programa.";
        return false;
    }
    fs::create_directories(p.root, ec);
    fs::remove(p.marker(), ec);  // si algo falla a medias, queda como no instalado
    std::string last;
    auto keepLast = [&](int step, const std::string& text, double frac) {
        return [&, step, text, frac](const std::string& line) {
            if (!line.empty()) last = line;
            if (onStep) onStep(step, text, frac, last);
        };
    };
    int code = -1;
    // 1. Entorno virtual.
    if (!fs::exists(envPython(p), ec)) {
        const std::string t = "Creando el entorno de Python aislado";
        if (onStep) onStep(1, t, 0.0, "");
        std::vector<std::string> args = py.cmd;
        args.insert(args.end(), {"-m", "venv", pathToUtf8(p.env)});
        if (!run(args, keepLast(1, t, 0.0), cancel, code, 10 * 60 * 1000) || code != 0 || !fs::exists(envPython(p), ec)) {
            error = (cancel && cancel->load()) ? "Cancelado" : "No se pudo crear el entorno de Python. " + last;
            return false;
        }
    }
    // 2. Paquetes fijados, solo binarios oficiales de PyPI.
    {
        const std::string t = flavor == Flavor::Cuda ? "Instalando PyTorch para GPU NVIDIA y paquetes de audio (descarga muy grande)"
                                                     : "Instalando PyTorch y paquetes de audio (descarga grande)";
        if (onStep) onStep(2, t, 0.05, "");
        if (!run({pathToUtf8(envPython(p)), "-m", "pip", "install", "--disable-pip-version-check", "--no-input",
                  "--progress-bar", "off", "--only-binary=:all:", "-r", pathToUtf8(reqFile)},
                 keepLast(2, t, 0.05), cancel, code, 0) ||
            code != 0) {
            error = (cancel && cancel->load()) ? "Cancelado" : "La instalacion de paquetes fallo. " + last;
            return false;
        }
    }
    // 3. Modelos base (HuBERT y RMVPE) con huella SHA-256 verificada.
    {
        auto res = runWorker(p, run, "fetch-base", {{"base_dir", pathToUtf8(p.base)}},
                             [&](const WorkerEvent& ev) {
                                 if (onStep && ev.event == "progress") onStep(3, ev.stage, 0.6 + 0.35 * ev.value, "");
                             },
                             cancel);
        if (!res.ok) {
            error = res.cancelled ? "Cancelado" : "Descarga de modelos base: " + res.error;
            return false;
        }
    }
    // 4. Comprobacion final.
    if (onStep) onStep(4, "Comprobando el motor", 0.97, "");
    auto chk = runWorker(p, run, "check", {{"base_dir", pathToUtf8(p.base)}}, nullptr, cancel, 5 * 60 * 1000);
    if (!chk.ok) {
        error = "El motor no responde: " + chk.error + (chk.log.empty() ? "" : "\n" + chk.log);
        return false;
    }
    if (!chk.result.contains("base") || !chk.result["base"].value("ready", false)) {
        error = "Los modelos base no estan listos.";
        return false;
    }
    json marker = {{"version", "0.5.0"},
                   {"flavor", flavorKey(flavor)},
                   {"python", chk.result.value("python", std::string())},
                   {"torch", chk.result.value("torch", std::string())},
                   {"device", chk.result.value("device", std::string())},
                   {"installed_at", timestampIso()},
                   {"requirements", readText(reqFile)}};
    std::string err;
    if (!writeFileAtomic(p.marker(), marker.dump(2), err)) {
        error = err;
        return false;
    }
    if (onStep) onStep(4, "Motor instalado", 1.0, "");
    return true;
}

bool uninstallEngine(const Paths& p, std::string& error) {
    // Proteccion: solo se borra una carpeta que se llama como la del motor.
    const std::string name = pathToUtf8(p.root.filename());
    if (name != "VoiceEngine" && name != "voice-engine") {
        error = "Carpeta inesperada; no se borra nada.";
        return false;
    }
    std::error_code ec;
    fs::remove_all(p.root, ec);
    if (ec) {
        error = "No se pudo borrar " + pathToUtf8(p.root) + ": " + ec.message();
        return false;
    }
    return true;
}

json makeConvertRequest(const Paths& p, const ConvertParams& c, const std::string& input, const std::string& output,
                        int outRate) {
    return {{"base_dir", pathToUtf8(p.base)},
            {"model", c.model},
            {"index", c.index},
            {"input", input},
            {"output", output},
            {"out_sr", outRate},
            {"transpose", std::clamp(c.transpose, -24.0, 24.0)},
            {"index_rate", c.index.empty() && !c.embeddedIndex ? 0.0 : std::clamp(c.indexRate, 0.0, 1.0)},
            {"protect", std::clamp(c.protect, 0.0, 0.5)},
            {"rms_mix", std::clamp(c.rmsMix, 0.0, 1.0)},
            {"speaker", std::max(0, c.speaker)},
            {"device", "auto"},
            {"seed", 0}};
}

fs::path stemsModelDir(const Paths& p) { return p.root / "stems"; }

bool stemsModelPresent(const Paths& p) {
    std::error_code ec;
    const auto f = stemsModelDir(p) / kStemsModelFile;
    return fs::is_regular_file(f, ec) && (long long)fs::file_size(f, ec) == kStemsModelBytes;
}

json makeSeparateRequest(const Paths& p, const std::string& input, const std::string& outDir,
                         const std::string& baseName, bool twoStems) {
    return {{"input", input},
            {"out_dir", outDir},
            {"base_name", baseName.empty() ? std::string("Pista") : baseName},
            {"mode", twoStems ? "2" : "4"},
            {"model_dir", pathToUtf8(stemsModelDir(p))},
            {"device", "auto"}};
}

bool parseStemFiles(const json& result, std::vector<StemFile>& out) {
    out.clear();
    if (!result.is_object() || !result.contains("stems") || !result["stems"].is_array()) return false;
    for (auto& e : result["stems"]) {
        if (!e.is_object() || !e.contains("stem") || !e["stem"].is_string() || !e.contains("path") ||
            !e["path"].is_string() || e["path"].get<std::string>().empty())
            return false;
        StemFile f;
        f.stem = e["stem"].get<std::string>();
        f.path = e["path"].get<std::string>();
        f.label = e.contains("label") && e["label"].is_string() ? e["label"].get<std::string>() : f.stem;
        f.peak = e.contains("peak") && e["peak"].is_number() ? e["peak"].get<double>() : 0.0;
        out.push_back(std::move(f));
    }
    return !out.empty();
}

const char* stemRoleKey(const std::string& stem) {
    if (stem == "vocals") return "lead_vocal";
    if (stem == "drums") return "drums";
    if (stem == "bass") return "bass";
    if (stem == "accompaniment") return "instrumental";
    return "other";
}

static std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
    return s;
}

std::string guessIndexFor(const fs::path& model) {
    std::error_code ec;
    const std::string stem = lower(pathToUtf8(model.stem()));
    std::vector<fs::path> all;
    for (auto& e : fs::directory_iterator(model.parent_path(), ec)) {
        if (lower(pathToUtf8(e.path().extension())) == ".index") all.push_back(e.path());
    }
    std::sort(all.begin(), all.end());
    for (auto& f : all)
        if (!stem.empty() && lower(pathToUtf8(f.stem())).find(stem) != std::string::npos) return pathToUtf8(f);
    if (all.size() == 1) return pathToUtf8(all[0]);
    return "";
}

std::string convertedFileName(const std::string& clipName, const std::string& modelName, double transpose) {
    // El nombre del clip suele ser el del archivo: sin su extension de audio.
    std::string base = clipName;
    const auto dot = base.find_last_of('.');
    if (dot != std::string::npos && dot > 0) {
        std::string ext = base.substr(dot + 1);
        for (auto& c : ext) c = char(std::tolower((unsigned char)c));
        if (ext == "wav" || ext == "flac" || ext == "mp3" || ext == "ogg" || ext == "aif" || ext == "aiff")
            base.resize(dot);
    }
    std::string s = (base.empty() ? "Voz" : base) + " - " + (modelName.empty() ? "convertida" : modelName);
    const int st = int(std::lround(transpose));
    if (st != 0) s += st > 0 ? " (+" + std::to_string(st) + ")" : " (" + std::to_string(st) + ")";
    return s + ".wav";
}

}  // namespace surge::voice
