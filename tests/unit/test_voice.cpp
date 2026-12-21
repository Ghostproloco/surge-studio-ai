// Pruebas del lado C++ de Voice Lab (v0.5): protocolo con el trabajador,
// instalacion del motor (con un lanzador de procesos simulado) y colocacion
// de la voz convertida en el proyecto. El trabajador de Python tiene sus
// propias pruebas en ai/worker/tests.
#include <fstream>
#include <string>
#include <vector>

#include "services/voice/voice_engine.h"
#include "services/voice/voice_training.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;
using json = nlohmann::json;

namespace {

struct Call {
    std::vector<std::string> args;
};

// Lanzador simulado: registra cada llamada y responde con 'script'.
struct FakeRunner {
    std::vector<Call> calls;
    std::function<int(const std::vector<std::string>&, const std::function<void(const std::string&)>&)> script;
    voice::ProcessRunner fn() {
        return [this](const std::vector<std::string>& a, const std::function<void(const std::string&)>& onLine,
                      const std::atomic<bool>*, int& code, int) {
            calls.push_back({a});
            code = script(a, onLine);
            return code != 999;  // 999 = no se pudo lanzar
        };
    }
};

bool has(const std::vector<std::string>& v, const std::string& s) {
    for (auto& x : v)
        if (x == s) return true;
    return false;
}

void touch(const fs::path& p) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream(p) << "x";
}

voice::Paths testPaths(const std::string& name) {
    fs::path d = tempDir(name);
    fs::path app = d / "app";
    touch(app / "ai_worker" / "voice_worker.py");
    std::ofstream(app / "ai_worker" / "requirements.txt") << "torch==2.16.0\n";
    return voice::makePaths(d / "VoiceEngine", app);
}

}  // namespace

TEST(voz_version_de_python) {
    int a = 0, b = 0;
    CHECK(voice::parsePythonVersion("Python 3.13.1", a, b) && a == 3 && b == 13);
    CHECK(voice::parsePythonVersion("algo\nPython 3.12.0rc1\n", a, b) && b == 12);
    CHECK(!voice::parsePythonVersion("command not found", a, b));
}

TEST(voz_busca_python_compatible) {
    FakeRunner r;
    r.script = [](const std::vector<std::string>& a, const std::function<void(const std::string&)>& out) {
        const std::string exe = a[0] + (a.size() > 2 ? a[1] : "");
#ifdef _WIN32
        if (exe == "py-3.13") {
#else
        if (exe == "python3.13") {
#endif
            out("Python 3.13.2");
            return 0;
        }
        return 999;
    };
    auto py = voice::findSystemPython(r.fn());
    CHECK(py.ok);
    CHECK(py.version == "3.13");

    FakeRunner old;
    old.script = [](const std::vector<std::string>& a, const std::function<void(const std::string&)>& out) {
        if (a[0] == "python3" || a[0] == "python") {
            out("Python 3.9.7");
            return 0;
        }
        return 999;
    };
    auto p2 = voice::findSystemPython(old.fn());
    CHECK(!p2.ok);
    CHECK(p2.error.find("3.9") != std::string::npos);
}

TEST(voz_lineas_del_trabajador) {
    voice::WorkerEvent ev;
    CHECK(voice::parseWorkerLine(R"({"event": "progress", "stage": "Convirtiendo", "value": 1.7})", ev));
    CHECK(ev.event == "progress" && ev.stage == "Convirtiendo");
    CHECK_NEAR(ev.value, 1.0, 1e-9);  // se limita a 0..1
    CHECK(voice::parseWorkerLine(R"({"event": "error", "message": "Modelo da\u00f1ado"})", ev));
    CHECK(ev.message == "Modelo da\xc3\xb1" "ado");
    CHECK(!voice::parseWorkerLine("Traceback (most recent call last):", ev));
    CHECK(!voice::parseWorkerLine("{no es json", ev));
    CHECK(!voice::parseWorkerLine(R"({"sin": "evento"})", ev));
}

TEST(voz_ejecuta_trabajador_y_recoge_resultado) {
    auto p = testPaths("voz_worker");
    FakeRunner r;
    json seen;
    r.script = [&](const std::vector<std::string>& a, const std::function<void(const std::string&)>& out) {
        std::ifstream f(surge::pathFromUtf8(a.back()));
        seen = json::parse(f, nullptr, false);
        out("aviso de una biblioteca");
        out(R"({"event": "progress", "stage": "Detectando la entonacion", "value": 0.25})");
        out(R"({"event": "result", "frames": 48000, "device": "cpu"})");
        return 0;
    };
    std::vector<double> prog;
    auto res = voice::runWorker(p, r.fn(), "convert", {{"model", "/m/voz ñ.pth"}},
                                [&](const voice::WorkerEvent& e) { prog.push_back(e.value); }, nullptr);
    CHECK(res.ok);
    CHECK(res.result.value("frames", 0) == 48000);
    CHECK(!res.result.contains("event"));
    CHECK(prog.size() == 1 && prog[0] == 0.25);
    CHECK(res.log.find("aviso") != std::string::npos);
    CHECK(seen.value("model", std::string()) == "/m/voz ñ.pth");
    const auto& a = r.calls[0].args;
    CHECK(a[0] == pathToUtf8(voice::envPython(p)) && a[1] == "-I" && a[3] == "convert");
    std::error_code ec;
    CHECK(!fs::exists(pathFromUtf8(a[4]), ec));  // la peticion temporal se borra

    // Error del trabajador: se devuelve su mensaje.
    r.script = [](const std::vector<std::string>&, const std::function<void(const std::string&)>& out) {
        out(R"({"event": "error", "message": "No es un modelo de voz RVC"})");
        return 1;
    };
    res = voice::runWorker(p, r.fn(), "inspect", json::object(), nullptr, nullptr);
    CHECK(!res.ok && res.error == "No es un modelo de voz RVC");
    // Salida sin resultado y codigo 0: no se da por buena.
    r.script = [](const std::vector<std::string>&, const std::function<void(const std::string&)>&) { return 0; };
    res = voice::runWorker(p, r.fn(), "check", json::object(), nullptr, nullptr);
    CHECK(!res.ok);
    // Cancelado.
    std::atomic<bool> cancel{true};
    r.script = [](const std::vector<std::string>&, const std::function<void(const std::string&)>&) { return -1; };
    res = voice::runWorker(p, r.fn(), "convert", json::object(), nullptr, &cancel);
    CHECK(!res.ok && res.cancelled);
    // No se pudo lanzar.
    r.script = [](const std::vector<std::string>&, const std::function<void(const std::string&)>&) { return 999; };
    res = voice::runWorker(p, r.fn(), "check", json::object(), nullptr, nullptr);
    CHECK(!res.ok && res.error.find("entorno") != std::string::npos);
}

TEST(voz_instalacion_del_motor) {
    auto p = testPaths("voz_install");
    voice::PythonFound py;
    py.ok = true;
    py.cmd = {"python3.13"};
    py.version = "3.13";
    FakeRunner r;
    bool pipFails = false;
    r.script = [&](const std::vector<std::string>& a, const std::function<void(const std::string&)>& out) {
        if (has(a, "venv")) {
            touch(voice::envPython(p));
            return 0;
        }
        if (has(a, "pip")) {
            out("Collecting torch==2.16.0");
            return pipFails ? 1 : 0;
        }
        if (has(a, "fetch-base")) {
            out(R"({"event": "progress", "stage": "Descargando RMVPE", "value": 0.5})");
            out(R"({"event": "result", "base": {"ready": true}})");
            return 0;
        }
        if (has(a, "check")) {
            out(R"({"event": "result", "python": "3.13.2", "torch": "2.16.0", "device": "cpu", "base": {"ready": true}})");
            return 0;
        }
        return 1;
    };
    CHECK(!voice::readInstallState(p).installed);
    std::vector<int> steps;
    std::string err;
    CHECK(voice::installEngine(p, py, r.fn(), [&](int st, const std::string&, double, const std::string&) { steps.push_back(st); },
                               nullptr, err));
    CHECK(r.calls.size() == 4);
    CHECK(has(r.calls[0].args, "venv"));
    CHECK(has(r.calls[1].args, "--only-binary=:all:") && has(r.calls[1].args, "-r"));
    CHECK(has(r.calls[2].args, "fetch-base") && has(r.calls[3].args, "check"));
    CHECK(steps.front() == 1 && steps.back() == 4);
    auto st = voice::readInstallState(p);
    CHECK(st.installed && !st.outdated && st.torch == "2.16.0" && st.device == "cpu");
    // Otra lista de paquetes (nueva version del programa): hay que actualizar.
    std::ofstream(p.requirements) << "torch==2.17.0\n";
    CHECK(voice::readInstallState(p).outdated);
    // Un fallo de pip deja el motor como NO instalado (sin marca) y no repite el venv.
    pipFails = true;
    r.calls.clear();
    CHECK(!voice::installEngine(p, py, r.fn(), nullptr, nullptr, err));
    CHECK(err.find("Collecting torch") != std::string::npos);
    CHECK(r.calls.size() == 1 && has(r.calls[0].args, "pip"));
    CHECK(!voice::readInstallState(p).installed);
    // Sin Python valido no se lanza nada.
    voice::PythonFound none;
    none.error = "No se encontro Python";
    r.calls.clear();
    CHECK(!voice::installEngine(p, none, r.fn(), nullptr, nullptr, err));
    CHECK(r.calls.empty() && err == "No se encontro Python");
}

TEST(voz_desinstalar_solo_su_carpeta) {
    auto p = testPaths("voz_uninstall");
    touch(p.root / "env" / "x");
    std::string err;
    CHECK(voice::uninstallEngine(p, err));
    std::error_code ec;
    CHECK(!fs::exists(p.root, ec));
    voice::Paths bad = p;
    bad.root = tempDir("voz_otra_carpeta");
    touch(bad.root / "importante.txt");
    CHECK(!voice::uninstallEngine(bad, err));
    CHECK(fs::exists(bad.root / "importante.txt", ec));
}

TEST(voz_peticion_e_indices) {
    auto p = testPaths("voz_req");
    voice::ConvertParams c;
    c.model = "/m/a.pth";
    c.transpose = 40;
    c.protect = 0.9;
    c.indexRate = 0.6;
    json j = voice::makeConvertRequest(p, c, "/in.wav", "/out.wav", 44100);
    CHECK(j["transpose"].get<double>() == 24.0);
    CHECK(j["protect"].get<double>() == 0.5);
    CHECK(j["index_rate"].get<double>() == 0.0);  // sin indice
    CHECK(j["out_sr"].get<int>() == 44100);
    c.index = "/m/a.index";
    CHECK(voice::makeConvertRequest(p, c, "/in.wav", "/out.wav", 48000)["index_rate"].get<double>() == 0.6);
    c.index.clear();
    c.embeddedIndex = true;  // .surgevoice con el indice dentro
    CHECK(voice::makeConvertRequest(p, c, "/in.wav", "/out.wav", 48000)["index_rate"].get<double>() == 0.6);

    fs::path d = tempDir("voz_indices");
    touch(d / "Mi Voz.pth");
    touch(d / "added_IVF256_Flat_nprobe_1_mi voz_v2.index");
    touch(d / "otra.index");
    CHECK(pathToUtf8(pathFromUtf8(voice::guessIndexFor(d / "Mi Voz.pth")).filename()) ==
          "added_IVF256_Flat_nprobe_1_mi voz_v2.index");
    fs::path d2 = tempDir("voz_indices2");
    touch(d2 / "x.pth");
    touch(d2 / "unico.index");
    CHECK(pathToUtf8(pathFromUtf8(voice::guessIndexFor(d2 / "x.pth")).filename()) == "unico.index");
    touch(d2 / "segundo.index");
    CHECK(voice::guessIndexFor(d2 / "x.pth").empty());

    CHECK(voice::convertedFileName("Voz - toma 1", "Ric", 3) == "Voz - toma 1 - Ric (+3).wav");
    CHECK(voice::convertedFileName("Voz", "Ric", -12) == "Voz - Ric (-12).wav");
    CHECK(voice::convertedFileName("", "", 0) == "Voz - convertida.wav");
    CHECK(voice::convertedFileName("Voz principal.wav", "Ric", 0) == "Voz principal - Ric.wav");
    CHECK(voice::convertedFileName("Coro.FLAC", "Ric", 0) == "Coro - Ric.wav");
    CHECK(voice::convertedFileName("v1.2 final", "Ric", 0) == "v1.2 final - Ric.wav");
}

TEST(voz_convertida_en_pista_nueva) {
    Project p;
    p.sampleRate = 48000;
    auto& a = edit::addTrack(p, "Base", TrackRole::Instrumental);
    const std::string baseId = a.id;
    auto& t = edit::addTrack(p, "Voz", TrackRole::LeadVocal);
    t.volumeDb = -3;
    t.pan = 0.25f;
    const std::string vozId = t.id;
    edit::addEffect(t.inserts, FxType::Compressor);
    edit::addTrack(p, "Coros", TrackRole::Other);
    auto src = mediaFrom(sine(1, 48000, 48000, 220, 0.5f), "voz.wav");
    std::string cid = edit::addClip(p, vozId, *src, 96000);
    Clip* c = p.findClip(cid);
    c->offset = 1000;
    c->length = 30000;
    c->gainDb = 2;
    c->fadeIn = 500;
    c->fadeOut = 40000;  // mayor que la duracion: se limita
    auto conv = mediaFrom(sine(2, 30000, 48000, 330, 0.5f), "voz - Ric.wav");
    auto placed = edit::addConvertedVoice(p, cid, *conv, "Voz (Ric)", true);
    CHECK(!placed.trackId.empty());
    CHECK(p.tracks.size() == 4);
    CHECK(p.tracks[1].id == vozId && p.tracks[2].id == placed.trackId);  // justo debajo
    CHECK(p.tracks[0].id == baseId && p.tracks[3].name == "Coros");
    const Track& n = p.tracks[2];
    CHECK(n.name == "Voz (Ric)" && n.volumeDb == -3 && n.pan == 0.25f && n.role == TrackRole::LeadVocal);
    CHECK(n.inserts.size() == 1 && n.inserts[0].id != p.tracks[1].inserts[0].id);  // efectos clonados
    CHECK(p.tracks[1].mute && !n.mute);
    const Clip& nc = n.clips[0];
    CHECK(nc.id == placed.clipId && nc.start == 96000 && nc.offset == 0 && nc.length == 30000);
    CHECK(nc.gainDb == 2 && nc.fadeIn == 500 && nc.fadeOut == 30000);
    CHECK(nc.mediaId == conv->id);
    // Clip inexistente: no cambia nada.
    CHECK(edit::addConvertedVoice(p, "nada", *conv, "x", true).trackId.empty());
    CHECK(p.tracks.size() == 4);
}

// ---------------------------------------------------------------- fase 6

TEST(voz_eventos_pasan_al_llamador) {
    auto p = testPaths("voz_eventos");
    FakeRunner r;
    r.script = [](const std::vector<std::string>&, const std::function<void(const std::string&)>& out) {
        out(R"({"event": "progress", "stage": "Preparando", "value": 0.0, "device": "cpu"})");
        out(R"({"event": "step", "epoch": 1, "epochs": 2, "step": 1, "steps": 3, "global_step": 1, "sec_per_step": 2.5, "loss_mel": 20.5, "loss_kl": 3.0, "loss_fm": 9.0, "loss_gen": 3.5, "loss_disc": 5.0})");
        out(R"({"event": "epoch", "epoch": 1, "loss_mel": 20.1, "val_mel": 0.61, "lr": 0.0001})");
        out(R"({"event": "result", "status": "paused", "device": "cpu"})");
        return 0;
    };
    std::vector<voice::WorkerEvent> seen;
    auto res = voice::runWorker(p, r.fn(), "train", json::object(), [&](const voice::WorkerEvent& e) { seen.push_back(e); },
                                nullptr);
    CHECK(res.ok && res.result.value("status", std::string()) == "paused");
    CHECK(seen.size() == 3);
    voice::TrainStep st;
    CHECK(!voice::parseTrainStep(seen[0], st));
    CHECK(voice::parseTrainStep(seen[1], st));
    CHECK(st.epoch == 1 && st.epochs == 2 && st.step == 1 && st.steps == 3 && st.globalStep == 1);
    CHECK_NEAR(st.secPerStep, 2.5, 1e-9);
    CHECK_NEAR(st.lossMel, 20.5, 1e-9);
    CHECK_NEAR(st.lossDisc, 5.0, 1e-9);
    // Quedan 2 pasos de esta epoca y 3 de la siguiente: 5 x 2,5 s.
    CHECK_NEAR(voice::etaSeconds(st), 12.5, 1e-9);
    CHECK(voice::isEpochEvent(seen[2]) && !voice::isEpochEvent(seen[1]));
    // Eventos de paso incompletos no se aceptan.
    voice::WorkerEvent bad;
    CHECK(voice::parseWorkerLine(R"({"event": "step", "epoch": "1", "epochs": 2})", bad));
    CHECK(!voice::parseTrainStep(bad, st));
    CHECK(voice::parseWorkerLine(R"({"event": "step", "epoch": 1, "epochs": 0, "step": 1, "steps": 1, "global_step": 1})", bad));
    CHECK(!voice::parseTrainStep(bad, st));
    voice::TrainStep none;
    CHECK(voice::etaSeconds(none) < 0);
}

TEST(voz_duraciones_legibles) {
    CHECK(voice::formatDuration(-1) == "-");
    CHECK(voice::formatDuration(45) == "45 s");
    CHECK(voice::formatDuration(90) == "1 min 30 s");
    CHECK(voice::formatDuration(12 * 60) == "12 min");
    CHECK(voice::formatDuration(2 * 3600 + 5 * 60 + 10) == "2 h 05 min");
}

TEST(voz_carpeta_de_entrenamiento) {
    auto p = testPaths("voz_train_paths");
    fs::path docs = tempDir("voz_train_docs");
    fs::path root = voice::trainingsRoot(docs);
    CHECK(pathToUtf8(root.filename()) == "Entrenamientos de voz");
    json consent = {{"own_voice", true}};
    voice::Training a, b;
    std::string err;
    CHECK(!voice::createTraining(root, "x", "", "22k", consent, a, err));
    CHECK(voice::createTraining(root, "  Mi voz: ñ/1 ", "RICJURAM", "40k", consent, a, err));
    CHECK(pathToUtf8(a.dir.filename()) == "Mi voz_ ñ_1");  // nombre de carpeta limpio
    CHECK(a.name() == "Mi voz: ñ/1");                     // el nombre se conserva
    CHECK(fs::is_directory(a.dir / "fuentes") && fs::is_directory(a.dir / "checkpoints") && fs::is_directory(a.dir / "export"));
    CHECK(voice::createTraining(root, "Mi voz: ñ/1", "", "48k", consent, b, err));
    CHECK(a.dir != b.dir);  // nombre unico
    CHECK(voice::trainingStatusText(a) == "Sin audio todavia");
    CHECK(!voice::hasCheckpoint(a));

    // Fuentes: solo WAV de fuentes/, en orden, con nombres numerados.
    fs::path t1 = voice::sourceTarget(a, "Toma 1.flac");
    CHECK(pathToUtf8(t1.filename()) == "001_Toma 1.wav");
    touch(t1);
    touch(voice::sourcesDir(a) / "notas.txt");
    fs::path t2 = voice::sourceTarget(a, "Voz?final.wav");
    CHECK(pathToUtf8(t2.filename()) == "002_Voz_final.wav");
    touch(t2);
    auto src = voice::listSources(a);
    CHECK(src.size() == 2 && src[0] == t1 && src[1] == t2);
    CHECK(voice::trainingStatusText(a) == "Audio anadido; falta preparar el dataset");

    json d = voice::makeDatasetRequest(p, a);
    CHECK(d["inputs"].size() == 2 && d["inputs"][0].get<std::string>() == pathToUtf8(t1));
    CHECK(d["sample_rate"].get<std::string>() == "40k");
    CHECK(d["run_dir"].get<std::string>() == pathToUtf8(a.dir));
    CHECK(d["base_dir"].get<std::string>() == pathToUtf8(p.base));

    voice::TrainParams tp;
    tp.epochs = 5000;
    tp.batchSize = 0;
    tp.resume = true;
    json t = voice::makeTrainRequest(p, a, tp);
    CHECK(t["epochs"].get<int>() == 2000 && t["batch_size"].get<int>() == 1 && t["resume"].get<bool>());
    CHECK(t["pause_file"].get<std::string>() == pathToUtf8(voice::pauseFile(a)));
    CHECK(voice::pauseFile(a).parent_path() == a.dir / "checkpoints");

    json x = voice::makeExportRequest(a, docs / "Modelos de voz" / "v.surgevoice", "0.6.0");
    CHECK(x["creator"].get<std::string>() == "RICJURAM");
    CHECK(x["consent"].value("own_voice", false));
    CHECK(x["export_dir"].get<std::string>() == pathToUtf8(a.dir / "export"));

    // Guardar y volver a leer; la lista incluye los dos.
    a.meta["status"] = "paused";
    a.meta["params"]["epochs"] = 50;
    a.meta["history"] = json::array({{{"epoch", 1}}, {{"epoch", 2}}});
    CHECK(voice::saveTraining(a, err));
    voice::Training back;
    CHECK(voice::loadTraining(a.dir, back, err));
    CHECK(voice::trainingStatusText(back) == "En pausa en la epoca 2 de 50");
    touch(a.dir / "checkpoints" / "latest.pt");
    CHECK(voice::hasCheckpoint(back));
    CHECK(voice::listTrainings(root).size() == 2);
    // Una carpeta sin entrenamiento.json valido se ignora.
    fs::create_directories(root / "basura");
    std::ofstream(root / "basura" / voice::kTrainingFile) << "{no es json";
    CHECK(voice::listTrainings(root).size() == 2);
    CHECK(!voice::loadTraining(root / "basura", back, err));
    CHECK(voice::listTrainings(docs / "no existe").empty());
}
