#include "services/voice/voice_engine.h"
#include "dsp/pitch/pitch.h"
#include "services/util/download.h"
#include "services/voice/own_python.h"
#include "services/voice/voice_compute.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <deque>
#include <system_error>
#include <thread>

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

PythonFound findPython(const ProcessRunner& run, const fs::path& dataRoot) {
    PythonFound r;
    std::vector<std::vector<std::string>> cands;
    std::error_code ec;
    if (!dataRoot.empty() && fs::exists(ownPythonExe(dataRoot), ec)) cands.push_back({pathToUtf8(ownPythonExe(dataRoot))});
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
    r.error = seen.empty() ? "No se encontró Python en este equipo."
                           : "Se encontró Python " + seen + ", pero hace falta 3.12, 3.13 o 3.14.";
    if (!dataRoot.empty() && ownPythonFits())
        r.fetch = [dataRoot](const LineSink& onLine, const std::atomic<bool>* cancel, std::string& error, fs::path& exe) {
            const PythonPackage& p = ownPythonPackage();
            exe = ownPythonExe(dataRoot);
            return getOwnPython(dataRoot, p, downloadFile, [&](double v) {
                if (onLine) onLine("Trayendo Python " + p.version + ": " + std::to_string(int(v * 100)) + " %");
            }, cancel, error);
        };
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
    if (!writeFileAtomic(req, request.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), err)) {
        r.error = "No se pudo escribir la petición: " + err;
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
                                          r.error = ev.message.empty() ? "Error en el " + p.who : ev.message;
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
        r.error = "No se pudo iniciar el " + p.who + " (falta el entorno de Python: reinstálalo).";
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
    const auto said = [&](const char* w) { return r.error.find(w) != std::string::npos || r.log.find(w) != std::string::npos; };
    if (said("Visual C++ Redistributable") || said("WinError 126]") || said("WinError 1114]"))
        r.error = "A este Windows le faltan las librerías de Visual C++ de Microsoft, o son antiguas. Instálalas y vuelve a intentarlo.";
    if (r.error.empty())
        r.error = code == -1 ? "El " + p.who + " se detuvo (tiempo agotado o cerrado a la fuerza)."
                             : "El " + p.who + " terminó con el código " + std::to_string(code) + ".";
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

constexpr int kNoBasePython = 103;    // lo que contesta el Python de un entorno cuando el que se uso para hacerlo ya no esta
constexpr int kSecondLookMs = 3000;

bool ensureEnv(const Paths& p, const PythonFound& py, const ProcessRunner& run, const LineSink& onLine,
               const std::atomic<bool>* cancel, std::string& error) {
    std::error_code ec;
    if (fs::exists(envPython(p), ec)) {
        // Si SURGE se cerro mientras se creaba, queda un Python sin pip; y si se hizo con uno que luego se desinstalo, ya no arranca. Con eso
        // no se puede instalar nada: se hace de nuevo.
        for (int turn = 0; turn < 2; ++turn) {
            int code = -1;
            const bool ran = run({pathToUtf8(envPython(p)), "-m", "pip", "--version"}, [](const std::string&) {}, cancel, code, 60 * 1000);
            if (ran && code == 0) return true;
            if (cancel && cancel->load()) return error = "Cancelado", false;
            if (ran && code == -1) return true;   // no ha contestado en un minuto: el ordenador va cargado, y no es motivo para borrar un motor de varios GB
            if (ran && code == kNoBasePython) break;
            if (turn == 0) std::this_thread::sleep_for(std::chrono::milliseconds(kSecondLookMs));   // un tropiezo (el antivirus, sin memoria) no es un motor roto
        }
        if (!py.usable()) return error = py.error.empty() ? "El Python del motor no funciona." : py.error, false;   // sin con que rehacerlo, no se borra
        fs::remove(p.marker(), ec);   // con el se van sus paquetes: que no diga que sigue instalado
        fs::remove_all(p.env, ec);
    }
    std::vector<std::string> args = py.cmd;
    if (!py.ok) {
        fs::path exe;
        if (!py.fetch) return error = py.error, false;
        if (!py.fetch(onLine, cancel, error, exe)) return error = error == "Cancelado" ? error : "No se ha podido traer Python. " + error, false;
        args = {pathToUtf8(exe)};
    }
    fs::create_directories(p.root, ec);
    std::string last;
    int code = -1;
    args.insert(args.end(), {"-m", "venv", pathToUtf8(p.env)});
    const bool ran = run(args, [&](const std::string& line) {
        if (!line.empty()) last = line;
        if (onLine) onLine(last);
    }, cancel, code, 10 * 60 * 1000);
    if (ran && code == 0 && fs::exists(envPython(p), ec)) return true;
    error = (cancel && cancel->load()) ? "Cancelado" : "No se pudo crear el entorno de Python. " + last;
    fs::remove_all(p.env, ec);  // a medias no sirve, y la proxima vez pareceria que ya esta
    return false;
}

bool runEnvPython(const Paths& p, const ProcessRunner& run, const std::vector<std::string>& args, const LineSink& onLine,
                  const std::atomic<bool>* cancel, std::string& error) {
    std::string last;
    int code = -1;
    std::vector<std::string> cmd = {pathToUtf8(envPython(p))};
    cmd.insert(cmd.end(), args.begin(), args.end());
    // Lo que dice pip esta en ingles y es para programadores. La causa sale antes que la ultima linea, que dice lo mismo sin internet
    // que cuando de verdad no hay version para ese ordenador.
    bool offline = false, full = false, denied = false;
    const bool ran = run(cmd, [&](const std::string& line) {
        const auto has = [&](const char* w) { return line.find(w) != std::string::npos; };
        offline = offline || has("connection broken by") || has("Retrying (Retry(") || has("ProxyError") || has("CERTIFICATE_VERIFY_FAILED");
        full = full || has("No space left") || has("Errno 28") || has("WinError 112");
        denied = denied || has("Errno 13") || has("WinError 5]") || has("WinError 32]");
        const bool meter = line.rfind("Progress ", 0) == 0;
        if (!line.empty() && !meter) last = line;
        if (onLine) onLine(meter ? line : last);
    }, cancel, code, 0);
    if (ran && code == 0) return true;
    error = (cancel && cancel->load()) ? "Cancelado"
            : full    ? "No queda sitio en el disco. Libera espacio y vuelve a intentarlo."
            : offline ? "No se ha podido conectar con pypi.org. Comprueba internet y vuelve a intentarlo."
            : denied  ? "El sistema no deja escribir en la carpeta del " + p.who + ". Cierra otras ventanas de SURGE y vuelve a intentarlo."
                      : last;
    return false;
}

bool PipMeter::read(const std::string& line) {
    installing_ = installing_ || line.rfind("Installing collected packages", 0) == 0;
    long long got = 0, of = 0;
    if (std::sscanf(line.c_str(), "Progress %lld of %lld", &got, &of) != 2) return false;
    if (double(got) < now_) before_ += now_;   // empieza otro paquete
    now_ = double(got), size_ = double(of);
    return true;
}

double PipMeter::fraction() const { return installing_ ? 1.0 : std::min(1.0, (before_ + now_) / std::max(1.0, expected_)); }

std::string PipMeter::text() const {
    const auto mb = [](double bytes) {
        std::string s = std::to_string(static_cast<long long>(bytes / 1e6 + 0.5));
        for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(size_t(i), ".");
        return s;
    };
    return "Bajando " + mb(now_) + (size_ > 0 ? " de " + mb(size_) : std::string()) + " MB";
}

bool pipInstall(const Paths& p, const ProcessRunner& run, const std::vector<std::string>& args, PipMeter& meter,
                const std::function<void(const std::string&, double)>& onLine, const std::atomic<bool>* cancel, std::string& error) {
    bool old = false;   // un pip de antes de la 24.1 no sabe contar por donde va
    for (const char* bar : {"raw", "off"}) {
        std::vector<std::string> all = {"-m", "pip", "install", "--disable-pip-version-check", "--no-input", "--progress-bar", bar, "--only-binary=:all:"};
        all.insert(all.end(), args.begin(), args.end());
        if (runEnvPython(p, run, all, [&](const std::string& line) {
                old = old || line.find("invalid choice: 'raw'") != std::string::npos;
                const bool counts = meter.read(line);
                if (onLine) onLine(counts ? meter.text() : line, meter.fraction());
            }, cancel, error)) return true;
        if (!old) return false;
    }
    return false;
}

bool installEngine(const Paths& p, const PythonFound& py, const ProcessRunner& run,
                   const std::function<void(int, const std::string&, double, const std::string&)>& onStep,
                   const std::atomic<bool>* cancel, std::string& error, const std::string& flavorKeyStr) {
    std::error_code ec;
    const Flavor flavor = flavorFromKey(flavorKeyStr);
    const fs::path reqFile = requirementsFor(p, flavor);
    if (!py.usable()) {
        error = py.error;
        return false;
    }
    if (!fs::exists(p.worker, ec) || !fs::exists(reqFile, ec)) {
        error = "Faltan los archivos del motor (ai_worker) junto al programa.";
        return false;
    }
    fs::create_directories(p.root, ec);
    auto keepLast = [&](int step, const std::string& text, double frac) {
        return [&, step, text, frac](const std::string& line) {
            if (onStep) onStep(step, text, frac, line);
        };
    };
    // 1. Entorno virtual. Si ya lo hay, se mira que funcione: con uno roto, «Instalar» y «Reparar» fallaban siempre.
    {
        const std::string t = fs::exists(envPython(p), ec) ? "Comprobando el entorno de Python" : "Creando el entorno de Python aislado";
        if (onStep) onStep(1, t, 0.0, "");
        if (!ensureEnv(p, py, run, keepLast(1, t, 0.0), cancel, error)) return false;
    }
    // 2. Paquetes fijados, solo binarios oficiales de PyPI.
    {
        const std::string t = flavor == Flavor::Cuda ? "Instalando PyTorch para GPU NVIDIA y paquetes de audio (descarga muy grande)"
                                                     : "Instalando PyTorch y paquetes de audio (descarga grande)";
        if (onStep) onStep(2, t, 0.05, "");
        PipMeter meter(flavor == Flavor::Cuda ? 2.4e9 : 0.25e9);
        // pip lo baja todo antes de tocar nada: mientras baja, el motor que ya hubiera sigue entero y vale. Desde que empieza a
        // cambiar paquetes, y hasta la comprobacion final, queda como no instalado.
        const bool ok = pipInstall(p, run, {"-r", pathToUtf8(reqFile)}, meter, [&](const std::string& line, double v) {
            if (meter.installing()) fs::remove(p.marker(), ec);
            if (onStep) onStep(2, t, 0.05 + 0.5 * v, line);
        }, cancel, error);
        if (!ok) {
            if (error != "Cancelado") error = "No se han podido instalar los paquetes. " + error;
            return false;
        }
        fs::remove(p.marker(), ec);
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
        error = "Los modelos base no están listos.";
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
    if (!writeFileAtomic(p.marker(), marker.dump(2, ' ', false, nlohmann::json::error_handler_t::replace), err)) {
        error = err;
        return false;
    }
    if (onStep) onStep(4, "Motor instalado", 1.0, "");
    return true;
}

bool uninstallEngine(const Paths& p, std::string& error) {
    // Proteccion: solo se borra una carpeta que se llama como la del motor.
    const std::string name = pathToUtf8(p.root.filename());
    if (name != "VoiceEngine" && name != "voice-engine" && name != "MusicEngine" && name != "music-engine") {
        error = "Carpeta inesperada; no se borra nada.";
        return false;
    }
    std::error_code ec;
    fs::remove_all(p.root, ec);
    if (ec) {
        error = "No se pudo borrar " + pathToUtf8(p.root) + ": " + ec.message();
        return false;
    }
    dropOwnPython(p.root.parent_path());
    return true;
}

// Ajustes de una toma, tal como los entiende el trabajador.
static json convertSettings(const ConvertParams& c) {
    json j = {{"mode", c.natural ? "natural" : "classic"},
              {"index_rate", c.index.empty() && !c.embeddedIndex ? 0.0 : std::clamp(c.indexRate, 0.0, 1.0)},
              {"protect", std::clamp(c.protect, 0.0, 0.5)},
              {"rms_mix", std::clamp(c.rmsMix, 0.0, 1.0)},
              {"speaker", std::max(0, c.speaker)}};
    if (c.key == KeyMode::Manual)
        j["transpose"] = std::clamp(c.transpose, -24.0, 24.0);
    else
        j["transpose"] = c.key == KeyMode::Octaves ? "auto" : "auto_free";
    if (c.natural) {
        j["consonants"] = std::clamp(c.consonants, 0.0, 1.0);
        j["syllables"] = std::clamp(c.syllables, 0.0, 1.0);
        j["noise"] = std::clamp(c.noise, 0.0, 1.0);
    }
    return j;
}

json makeConvertRequest(const Paths& p, const ConvertParams& c, const std::string& input, const std::string& output,
                        int outRate) {
    json j = convertSettings(c);
    j.update({{"base_dir", pathToUtf8(p.base)},
              {"model", c.model},
              {"index", c.index},
              {"input", input},
              {"output", output},
              {"out_sr", outRate},
              {"device", "auto"},
              {"seed", 0}});
    if (c.voiceRange.is_object()) j["voice_range"] = c.voiceRange;
    return j;
}

json makeBatchRequest(const Paths& p, const ConvertParams& c, const std::vector<ConvertItem>& items, int outRate) {
    json j = makeConvertRequest(p, c, "", "", outRate);
    j.erase("input");
    j.erase("output");
    j["items"] = json::array();
    for (const ConvertItem& it : items) {
        json one = it.own ? convertSettings(*it.own) : json::object();
        one["input"] = it.input;
        one["output"] = it.output;
        j["items"].push_back(one);
    }
    return j;
}

static double number(const json& j, const char* key) {
    return j.is_object() && j.contains(key) && j[key].is_number() ? j[key].get<double>() : 0.0;
}

bool parseConverted(const json& result, std::vector<Converted>& out) {
    out.clear();
    if (!result.is_object()) return false;
    const json list = result.contains("items") ? result["items"] : json::array({result});
    if (!list.is_array()) return false;
    for (const json& j : list) {
        if (!j.is_object() || !j.contains("output") || !j["output"].is_string()) return false;
        out.push_back({j["output"].get<std::string>(), number(j, "transpose"), number(j, "peak"), number(j, "input_seconds")});
    }
    return !out.empty();
}

const std::vector<VoicePreset>& voicePresets() {
    static const std::vector<VoicePreset> k = {
        {"natural", "Natural", "Equilibrado. Lo mejor para casi todo.", true, 0.5, 0.33, 0.25, 0.5, 0.5, 0.4},
        {"rap", "Rap", "Dicción clara: más de las consonantes de tu toma y de la fuerza de cada sílaba.", true, 0.4, 0.33, 0.15, 0.7,
         0.7, 0.4},
        {"canto", "Canto", "Notas largas y estables.", true, 0.5, 0.33, 0.25, 0.4, 0.35, 0.3},
        {"clasico", "Clásico", "RVC sin mejoras, para comparar.", false, 0.75, 0.33, 0.25, 0.5, 0.5, 0.66666},
    };
    return k;
}

void applyPreset(const VoicePreset& v, ConvertParams& c) {
    c.natural = v.natural;
    c.indexRate = v.indexRate;
    c.protect = v.protect;
    c.rmsMix = v.rmsMix;
    c.consonants = v.consonants;
    c.syllables = v.syllables;
    c.noise = v.noise;
}

const VoicePreset* matchPreset(const ConvertParams& c) {
    auto same = [](double a, double b) { return std::abs(a - b) < 0.005; };
    for (const VoicePreset& v : voicePresets()) {
        if (v.natural != c.natural || !same(v.indexRate, c.indexRate) || !same(v.protect, c.protect) || !same(v.rmsMix, c.rmsMix)) continue;
        if (!v.natural || (same(v.consonants, c.consonants) && same(v.syllables, c.syllables) && same(v.noise, c.noise))) return &v;
    }
    return nullptr;
}

std::vector<double> sungNotes(const AudioBuffer& audio, int64_t offset, int64_t frames) {
    std::vector<double> notes;
    frames = std::min(frames, audio.frames - offset);
    if (offset < 0 || frames <= 0 || audio.channels.empty()) return notes;
    std::vector<float> mono(size_t(frames), 0.0f);
    const float g = 1.0f / float(audio.channels.size());
    for (const auto& ch : audio.channels)
        for (int64_t i = 0; i < frames; ++i) mono[size_t(i)] += g * ch[size_t(offset + i)];
    const pitch::Track t = pitch::analyze(mono.data(), frames, audio.sampleRate);
    for (size_t k = 0; k < t.size(); ++k)
        if (t.voiced(k)) notes.push_back(t.midi[k]);
    return notes;
}

static double percentile(const std::vector<double>& sorted, double q) {
    const double at = q * double(sorted.size() - 1);
    const size_t i = size_t(at);
    return i + 1 < sorted.size() ? sorted[i] + (at - double(i)) * (sorted[i + 1] - sorted[i]) : sorted.back();
}

int bestShift(const std::vector<double>& notes, const VoiceRange& voice, int step) {
    if (notes.empty() || !voice.known() || step < 1) return 0;
    std::vector<double> sorted = notes;
    std::sort(sorted.begin(), sorted.end());
    const double lo = pitch::hzToMidi(voice.low), mid = pitch::hzToMidi(voice.mid), hi = pitch::hzToMidi(voice.high);
    const double centre = percentile(sorted, 0.5);
    int best = 0;
    double bestCost = 0;
    // De menos a más: ante la duda, lo que menos cambie la toma.
    for (int m = 0; m <= 24; m += step)
        for (const int k : {-m, m}) {
            double outside = 0;
            for (const double v : sorted) outside += std::max(lo - 2 - v - k, 0.0) + std::max(v + k - hi - 3, 0.0);
            const double cost = outside / double(sorted.size()) + 0.25 * std::abs(centre + k - mid);
            if ((m == 0) || cost < bestCost - 0.25) best = k, bestCost = cost;
        }
    return best;
}

PitchReport reportPitch(std::vector<double> notes, const VoiceRange& voice) {
    PitchReport r;
    r.voiceMid = voice.known() ? voice.mid : 0;
    if (notes.size() < 100) return r;  // menos de medio segundo de voz con nota
    r.octaves = bestShift(notes, voice, 12);
    r.semitones = bestShift(notes, voice, 1);
    std::sort(notes.begin(), notes.end());
    r.takeMid = pitch::midiToHz(percentile(notes, 0.5));
    return r;
}

std::string explainKey(const PitchReport& r, KeyMode key, double transpose) {
    const std::string take = "Tu toma está en torno a " + std::to_string(int(std::lround(r.takeMid))) + " Hz";
    const int st = key == KeyMode::Manual ? int(std::lround(transpose)) : key == KeyMode::Octaves ? r.octaves : r.semitones;
    auto move = [](int n) -> std::string {
        if (n == 0) return "no se cambia el tono";
        const std::string way = n > 0 ? "se sube " : "se baja ";
        const int m = std::abs(n);
        if (m == 12) return way + "una octava";
        if (m == 24) return way + "dos octavas";
        return way + std::to_string(m) + (m == 1 ? " semitono" : " semitonos");
    };
    if (r.takeMid <= 0) return "No se ha encontrado voz con nota en la toma.";
    if (r.voiceMid <= 0) return take + ". Este modelo no dice en qué registro se entrenó: elige abajo cómo es la voz.";
    std::string s = take + " y la voz se entrenó alrededor de " + std::to_string(int(std::lround(r.voiceMid))) + " Hz: " + move(st) + ".";
    // Lejos de su registro cualquier voz clonada pierde naturalidad: se avisa con lo que queda de distancia.
    const double off = 12.0 * std::log2(r.takeMid / r.voiceMid) + st;
    if (std::abs(off) > 8)
        s += off > 0 ? " Aun así queda aguda para esta voz y puede sonar forzada." : " Aun así queda grave para esta voz y puede sonar forzada.";
    return s;
}

fs::path stemsModelDir(const Paths& p) { return p.root / "stems"; }

bool stemsModelPresent(const Paths& p) {
    std::error_code ec;
    const auto f = stemsModelDir(p) / kStemsModelFile;
    return fs::is_regular_file(f, ec) && (long long)fs::file_size(f, ec) == kStemsModelBytes;
}

bool vocalsModelsPresent(const Paths& p) {
    std::error_code ec;
    return std::all_of(std::begin(kVocalsFiles), std::end(kVocalsFiles), [&](const char* f) {
        return fs::is_regular_file(stemsModelDir(p) / f, ec) && fs::is_regular_file(stemsModelDir(p) / (std::string(f) + ".json"), ec);
    });
}

json makeSeparateRequest(const Paths& p, const std::string& input, const std::string& outDir,
                         const std::string& baseName, bool twoStems) {
    return {{"input", input},
            {"out_dir", outDir},
            {"base_name", baseName.empty() ? std::string("Pista") : baseName},
            {"mode", twoStems ? "2" : "4"},
            {"model_dir", pathToUtf8(stemsModelDir(p))},
            {"separator", twoStems && vocalsModelsPresent(p) ? "best" : "light"},  // solo sabe voz y lo demás, pero mucho más limpias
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
        if (lower(pathToUtf8(f.stem())) == stem) return pathToUtf8(f);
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
