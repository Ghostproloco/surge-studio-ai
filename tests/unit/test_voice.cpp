// Pruebas del lado C++ de Voice Lab (v0.5): protocolo con el trabajador,
// instalacion del motor (con un lanzador de procesos simulado) y colocacion
// de la voz convertida en el proyecto. El trabajador de Python tiene sus
// propias pruebas en ai/worker/tests.
#include <fstream>
#include <string>
#include <vector>

#include "services/voice/voice_engine.h"
#include "services/voice/voice_library.h"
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
    auto py = voice::findPython(r.fn());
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
    auto p2 = voice::findPython(old.fn());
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
    bool pipFails = false, pipBroke = false, noPython = false;
    r.script = [&](const std::vector<std::string>& a, const std::function<void(const std::string&)>& out) {
        if (has(a, "venv")) {
            touch(voice::envPython(p));
            return 0;
        }
        if (has(a, "pip") && has(a, "--version")) {   // antes de nada se mira que el Python que hay funcione
            out(noPython ? "No Python at 'C:\\Python313\\python.exe'" : "pip 26.2");
            return noPython ? 103 : 0;
        }
        if (has(a, "pip")) {
            out("Collecting torch==2.16.0");
            out("Progress 0 of 100000000");
            out("Progress 50000000 of 100000000");
            if (pipBroke) out("Installing collected packages: torch");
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
    std::vector<std::string> lines;
    std::vector<double> at;
    CHECK(voice::installEngine(p, py, r.fn(), [&](int st, const std::string&, double v, const std::string& line) { steps.push_back(st), at.push_back(v), lines.push_back(line); },
                               nullptr, err));
    CHECK(std::is_sorted(at.begin(), at.end()));  // la barra no va hacia atrás, y mientras baja se mueve
    CHECK(std::count(lines.begin(), lines.end(), "Bajando 50 de 100 MB") == 1);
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
    // Si pip se para bajando, el motor que ya había sigue entero: no se pierde (y no se repite el venv).
    pipFails = true;
    r.calls.clear();
    CHECK(!voice::installEngine(p, py, r.fn(), nullptr, nullptr, err));
    CHECK(voice::readInstallState(p).installed && voice::readInstallState(p).outdated);
    CHECK(err.find("Progress") == std::string::npos);
    // Si se para cambiando los paquetes, queda como NO instalado.
    pipBroke = true;
    r.calls.clear();
    CHECK(!voice::installEngine(p, py, r.fn(), nullptr, nullptr, err));
    CHECK(err.find("Installing collected packages") != std::string::npos);
    CHECK(r.calls.size() == 2 && has(r.calls[0].args, "--version") && has(r.calls[1].args, "-r"));
    CHECK(!voice::readInstallState(p).installed);
    // Si el Python con el que se hizo ya no está, se hace otro y se instala: antes «Instalar» y «Reparar» fallaban siempre.
    pipFails = pipBroke = false, noPython = true;
    r.calls.clear();
    CHECK(voice::installEngine(p, py, r.fn(), nullptr, nullptr, err) && has(r.calls[1].args, "venv"));
    CHECK(voice::readInstallState(p).installed);
    // Sin Python valido no se lanza nada.
    voice::PythonFound none;
    none.error = "No se encontro Python";
    r.calls.clear();
    CHECK(!voice::installEngine(p, none, r.fn(), nullptr, nullptr, err));
    CHECK(r.calls.empty() && err == "No se encontro Python");
}

TEST(voz_avance_de_pip) {
    voice::PipMeter m(200e6);
    CHECK(!m.read("Collecting torch") && m.fraction() == 0);
    CHECK(m.read("Progress 0 of 1230000000") && m.read("Progress 100000000 of 1230000000"));
    CHECK(m.text() == "Bajando 100 de 1.230 MB" && std::abs(m.fraction() - 0.5) < 1e-9);
    CHECK(m.read("Progress 0 of 50000000") && std::abs(m.fraction() - 0.5) < 1e-9);  // empieza otro: lo de antes sigue contando
    CHECK(m.read("Progress 50000000 of 50000000") && std::abs(m.fraction() - 0.75) < 1e-9 && !m.installing());
    CHECK(!m.read("Installing collected packages: numpy, torch") && m.installing() && m.fraction() == 1.0);
    // Un pip viejo no sabe contar por dónde va: se vuelve a pedir sin eso.
    auto p = testPaths("voz_pip_viejo");
    touch(voice::envPython(p));
    FakeRunner r;
    r.script = [&](const std::vector<std::string>& a, const std::function<void(const std::string&)>& out) {
        if (!has(a, "raw")) return 0;
        out("option --progress-bar: invalid choice: 'raw' (choose from 'on', 'off')");
        return 2;
    };
    voice::PipMeter n(1e6);
    std::string err;
    CHECK(voice::pipInstall(p, r.fn(), {"-r", "lista.txt"}, n, nullptr, nullptr, err));
    CHECK(r.calls.size() == 2 && has(r.calls[1].args, "off") && has(r.calls[1].args, "lista.txt"));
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
    c.key = voice::KeyMode::Manual;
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

TEST(voz_pista_entera_en_una_sola_pista_nueva) {
    Project p;
    p.sampleRate = 48000;
    const std::string vozId = edit::addTrack(p, "Voz", TrackRole::LeadVocal).id;
    auto src = mediaFrom(sine(1, 48000, 48000, 220, 0.5f), "voz.wav");
    const std::string a = edit::addClip(p, vozId, *src, 0), b = edit::addClip(p, vozId, *src, 96000);
    p.findClip(b)->muted = true;
    p.findClip(b)->fadeOut = 300;
    auto conv = mediaFrom(sine(1, 48000, 48000, 330, 0.5f), "voz - Ric.wav");
    auto first = edit::addConvertedVoice(p, a, *conv, "Voz (Ric)", true);
    auto second = edit::addConvertedVoice(p, b, *conv, "no se usa", true, first.trackId);
    CHECK(p.tracks.size() == 2 && second.trackId == first.trackId && second.clipId != first.clipId);
    const Track& n = p.tracks[1];
    CHECK(n.clips.size() == 2 && n.clips[1].start == 96000 && n.clips[1].muted && n.clips[1].fadeOut == 300);
    CHECK(p.findTrack(vozId)->clips.size() == 2);  // la original no se toca
    // Nunca encima de la pista original ni en una que no existe.
    CHECK(edit::addConvertedVoice(p, a, *conv, "x", true, vozId).trackId.empty());
    CHECK(edit::addConvertedVoice(p, a, *conv, "x", true, "nada").trackId.empty());
    CHECK(p.findTrack(vozId)->clips.size() == 2 && p.tracks.size() == 2);
}

TEST(voz_modo_natural_estilos_y_varias_tomas) {
    auto p = testPaths("voz_natural");
    voice::ConvertParams c;
    c.model = "/m/a.surgevoice";
    c.embeddedIndex = true;
    json j = voice::makeConvertRequest(p, c, "/in.wav", "/out.wav", 48000);
    CHECK(j["mode"] == "natural" && j["transpose"] == "auto" && j["consonants"].get<double>() == 0.5);
    CHECK(!j.contains("voice_range"));
    c.key = voice::KeyMode::Semitones;
    c.voiceRange = {{"low", 80}, {"mid", 110}, {"high", 170}};
    j = voice::makeConvertRequest(p, c, "/in.wav", "/out.wav", 48000);
    CHECK(j["transpose"] == "auto_free" && j["voice_range"]["mid"].get<double>() == 110);

    // Los estilos se reconocen; en cuanto se toca algo, dejan de ser un estilo.
    CHECK(voice::voicePresets().size() == 4 && std::string(voice::voicePresets()[0].id) == "natural");
    for (const auto& v : voice::voicePresets()) {
        voice::applyPreset(v, c);
        CHECK(voice::matchPreset(c) == &v);
    }
    CHECK(!c.natural && c.indexRate == 0.75);  // el ultimo es el clasico: los valores de RVC
    j = voice::makeConvertRequest(p, c, "/in.wav", "/out.wav", 48000);
    CHECK(j["mode"] == "classic" && !j.contains("noise") && !j.contains("consonants"));
    c.protect = 0.1;
    CHECK(voice::matchPreset(c) == nullptr);
    voice::applyPreset(voice::voicePresets()[0], c);
    CHECK(voice::matchPreset(c) == &voice::voicePresets()[0]);

    // Varias tomas: ajustes comunes y, si hace falta, propios.
    voice::ConvertParams rap = c;
    voice::applyPreset(voice::voicePresets()[1], rap);
    j = voice::makeBatchRequest(p, c, {{"/1.wav", "/a.wav"}, {"/1.wav", "/b.wav", &rap}}, 48000);
    CHECK(!j.contains("input") && !j.contains("output") && j["items"].size() == 2);
    CHECK(!j["items"][0].contains("consonants") && j["items"][1]["consonants"].get<double>() == 0.7);
    CHECK(j["items"][1]["input"] == "/1.wav" && j["items"][1]["output"] == "/b.wav");

    std::vector<voice::Converted> got;
    CHECK(voice::parseConverted(json::parse(R"({"output":"/x.wav","transpose":-12,"peak":0.8,"input_seconds":3.5})"), got));
    CHECK(got.size() == 1 && got[0].transpose == -12 && got[0].inputSeconds == 3.5);
    CHECK(voice::parseConverted(json::parse(R"({"output":"/a","items":[{"output":"/a"},{"output":"/b","peak":1.2}]})"), got));
    CHECK(got.size() == 2 && got[1].output == "/b" && got[1].peak == 1.2);
    CHECK(!voice::parseConverted(json::parse(R"({"items":[{"output":3}]})"), got));
    CHECK(!voice::parseConverted(json::parse(R"({"items":[]})"), got));
    CHECK(!voice::parseConverted(json(), got));
}

TEST(voz_registro_de_la_toma_sin_motor) {
    // Media octava alrededor de 220 Hz, con pausas: el detector propio lee las notas y las reglas son las del motor.
    AudioBuffer b;
    b.allocate(2, 48000 * 6, 48000);
    double ph = 0;
    for (int64_t i = 0; i < b.frames; ++i) {
        const double t = double(i) / 48000, hz = 220.0 * std::pow(2.0, 0.25 * std::sin(t * 1.3));
        ph += hz / 48000;
        double v = 0;
        for (int k = 1; k <= 8; ++k) v += std::sin(2 * 3.14159265358979 * k * ph) / k;
        const float g = std::fmod(t, 1.5) < 1.2 ? 0.1f : 0.0f;
        b.channels[0][size_t(i)] = b.channels[1][size_t(i)] = float(v) * g;
    }
    const std::vector<double> notes = voice::sungNotes(b, 0, b.frames);
    CHECK(notes.size() > 700);  // 4,8 s con voz, a 200 valores por segundo
    const voice::VoiceRange low{90, 118, 170}, same{180, 221, 300};
    voice::PitchReport r = voice::reportPitch(notes, low);
    CHECK(std::abs(r.takeMid - 220) < 12 && r.voiceMid == 118);
    CHECK(r.octaves == -12 && r.semitones <= -9 && r.semitones >= -12);
    CHECK(voice::reportPitch(notes, same).octaves == 0 && voice::reportPitch(notes, same).semitones == 0);
    // Los mismos casos que comprueba el motor (test_natural.py, RangeTest): ambos deciden igual.
    struct { double hz; int octaves, semitones; } cases[] = {{240, -12, -12}, {130, 0, -1}, {62, 12, 11}, {440, -24, -22}, {170, 0, -6}};
    for (const auto& c : cases) {
        std::vector<double> take;
        for (int i = 0; i < 400; ++i) take.push_back(69 + 12 * std::log2(c.hz / 440) - 4 + 8.0 * i / 399);
        const voice::VoiceRange v{90, 120, 180};
        CHECK(voice::bestShift(take, v, 12) == c.octaves && std::abs(voice::bestShift(take, v, 1) - c.semitones) <= 2);
    }
    CHECK(voice::sungNotes(b, b.frames, 100).empty() && voice::sungNotes(b, -1, 100).empty());
    CHECK(voice::bestShift({}, low, 12) == 0 && voice::bestShift(notes, voice::VoiceRange(), 12) == 0);
    CHECK(voice::reportPitch({60, 61}, low).takeMid == 0);  // demasiado poco para decidir
}

TEST(voz_tono_automatico_explicado) {
    voice::PitchReport r{221.4, 118, -12, -11};
    CHECK(voice::explainKey(r, voice::KeyMode::Octaves, 0) ==
          "Tu toma está en torno a 221 Hz y la voz se entrenó alrededor de 118 Hz: se baja una octava.");
    CHECK(voice::explainKey(r, voice::KeyMode::Semitones, 0).find("se baja 11 semitonos.") != std::string::npos);
    // A mano y lejos de su registro: se avisa.
    CHECK(voice::explainKey(r, voice::KeyMode::Manual, 0).find("no se cambia el tono. Aun así queda aguda") != std::string::npos);
    CHECK(voice::explainKey(r, voice::KeyMode::Manual, -24).find("queda grave") != std::string::npos);
    // Modelo sin registro y toma sin nota.
    CHECK(voice::explainKey({200, 0, 0, 0}, voice::KeyMode::Octaves, 0).find("no dice en qué registro") != std::string::npos);
    CHECK(voice::explainKey(voice::PitchReport(), voice::KeyMode::Octaves, 0).find("No se ha encontrado voz") != std::string::npos);
}

TEST(voz_progreso_del_entrenamiento_y_calidad) {
    voice::WorkerEvent ev;
    CHECK(voice::parseWorkerLine(
        R"({"event":"step","epoch":2,"epochs":50,"step":3,"steps":10,"global_step":13,"sec_per_step":2.0,"eta":95.5})", ev));
    voice::TrainStep st;
    CHECK(voice::parseTrainStep(ev, st) && voice::etaSeconds(st) == 95.5);
    json h = json::array({{{"epoch", 1}, {"val_conv", 0.8}, {"val_start", 1.0}, {"best", true}, {"best_epoch", 1}},
                          {{"epoch", 2}, {"val_conv", 0.7}, {"val_start", 1.0}, {"best", true}, {"best_epoch", 2}}});
    auto q = voice::trainQuality(h);
    CHECK(q.known() && q.bestEpoch == 2 && q.best == 0.7 && q.start == 1.0 && q.sinceBest() == 0);
    CHECK(voice::qualityText(q) == "Se acerca un 30 % más a la voz real que al empezar.");
    for (int e = 3; e <= 8; ++e)
        h.push_back({{"epoch", e}, {"val_conv", 0.75}, {"val_start", 1.0}, {"best", false}, {"best_epoch", 2}});
    q = voice::trainQuality(h);
    CHECK(q.best == 0.7 && q.last == 0.75 && q.sinceBest() == 6);
    CHECK(voice::qualityText(q).find("Lleva 6 épocas sin mejorar") != std::string::npos);
    h.back()["stopped"] = true;
    CHECK(voice::qualityText(voice::trainQuality(h)).find("Ha parado solo") != std::string::npos);
    // Entrenamientos de versiones anteriores: sin esas medidas no se inventa nada.
    q = voice::trainQuality(json::array({{{"epoch", 1}, {"loss_mel", 20}}, {{"epoch", 2}, {"loss_mel", 19}}}));
    CHECK(!q.known() && voice::qualityText(q) == "2 épocas hechas");
    CHECK(voice::qualityText(voice::trainQuality(json())).empty());
}

TEST(voz_biblioteca_y_permiso) {
    fs::path dir = tempDir("voz_biblioteca"), otra = tempDir("voz_otra_carpeta");
    std::ofstream(otra / "Ana ñ.pth") << "pesos";
    std::ofstream(otra / "added_Ana ñ_v2.index") << "indice";
    std::ofstream(otra / "permiso firmado.PDF") << "firma";
    std::string err;
    fs::path in;
    CHECK(!voice::addVoice(otra / "permiso firmado.PDF", dir, in, err) && !err.empty());
    CHECK(voice::addVoice(otra / "Ana ñ.pth", dir, in, err));
    CHECK(fs::exists(otra / "Ana ñ.pth"));  // se copia, no se mueve
    fs::path again;
    CHECK(voice::addVoice(otra / "Ana ñ.pth", dir, again, err) && again != in);  // nunca se sobrescribe
    fs::remove(again);
    CHECK(voice::addVoice(in, dir, again, err) && again == in);  // ya estaba en la biblioteca

    auto list = voice::listVoices(dir);
    CHECK(list.size() == 1 && list[0].name == "Ana ñ" && !list[0].surgevoice && list[0].bytes == 5);
    CHECK(pathToUtf8(pathFromUtf8(list[0].index).filename()) == "Ana ñ.index");
    voice::VoiceCard c = list[0];
    CHECK(!c.rights.complete() && voice::rightsLabel(c.rights) == "Falta decir de quién es");
    c.rights.basis = "written_permission";
    CHECK(c.rights.missing() == "Escribe de quién es la voz");
    c.rights.owner = "Ana";
    CHECK(c.rights.missing() == "Pega o adjunta el permiso");
    CHECK(!voice::attachDocument(c, otra / "no existe.pdf", err));
    // La ventana del permiso ya ha apuntado la ruta del documento elegido: aun así hay que dejar una copia junto a la voz.
    c.rights.document = pathToUtf8(otra / "permiso firmado.PDF");
    CHECK(voice::attachDocument(c, otra / "permiso firmado.PDF", err));
    const std::string attached = c.rights.document;
    CHECK(pathFromUtf8(attached) == pathFromUtf8(attached).filename() && fs::is_regular_file(dir / pathFromUtf8(attached)));
    CHECK(voice::attachDocument(c, otra / "permiso firmado.PDF", err) && c.rights.document == attached);  // el mismo: sin copiarlo otra vez
    CHECK(c.rights.missing() == "Confirma que es cierto");
    c.rights.confirmed = true;
    CHECK(c.rights.complete() && voice::rightsLabel(c.rights) == "Con permiso de Ana");
    c.registerName = "aguda";
    c.info = {{"version", "v2"}, {"f0", true}, {"sample_rate", 40000}};
    CHECK(voice::saveCard(c, err));

    voice::VoiceCard back = voice::loadCard(in);
    CHECK(back.rights.complete() && back.rights.owner == "Ana" && back.info["sample_rate"] == 40000);
    CHECK(back.registerName == "aguda" && !back.rangeFromModel() && voice::registerOf(back.range()) == "aguda");
    // El permiso viaja con la voz: si alguien borra el documento, deja de estar completo.
    fs::remove(dir / pathFromUtf8(back.rights.document));
    CHECK(voice::loadCard(in).rights.missing() == "Pega o adjunta el permiso");
    // Si el archivo del modelo cambia, lo leido antes ya no vale; lo declarado por la persona se conserva.
    std::ofstream(in) << "otros pesos distintos";
    back = voice::loadCard(in);
    CHECK(back.info.is_null() && back.rights.owner == "Ana");
    // Una ficha rota no impide ver la voz.
    std::ofstream(voice::cardFile(in)) << "{roto";
    CHECK(voice::loadCard(in).name == "Ana ñ" && !voice::loadCard(in).rights.complete());
    CHECK(voice::listVoices(dir / "no existe").empty());
}

// El permiso llegó en un mensaje: se pega tal cual y vale como documento.
TEST(voz_permiso_pegado) {
    fs::path dir = tempDir("voz_permiso_pegado");
    std::ofstream(dir / "Ana ñ.pth") << "pesos";
    voice::VoiceCard c = voice::loadCard(dir / "Ana ñ.pth");
    c.rights.basis = "written_permission";
    c.rights.owner = "Ana Núñez";
    c.rights.confirmed = true;
    std::string err;
    for (const char* little : {"", "   \n ", "vale", "ok, úsala", "....................................", "[10:32, 12/3/2024] Ana Núñez: no", "12/3/24, 10:32 - María López: vale", "https://youtu.be/dQw4w9WgXcQ", "ana.nunez.lopez@correo.com",
                               "♥♥♥♥♥♥♥♥♥♥♥♥♥♥♥♥♥♥♥♥", "24-12-2026 10:32 600111222333"}) {
        if (voice::messageEnough(little)) std::printf("  «%s»\n", little);
        CHECK(!voice::messageEnough(little) && !voice::attachMessage(c, little, err) && err == "Muy corto: pega el mensaje donde te da permiso");
        CHECK(c.rights.document.empty() && !c.rights.complete());
    }
    CHECK(voice::rightsLabel(c.rights) == "Falta el permiso");
    // Lo que falta se dice según lo que ya se ha pegado: nada, algo corto, o todo.
    CHECK(voice::permissionHint(c.rights.missing(), " \n") == "Pega o adjunta el permiso");
    CHECK(voice::permissionHint(c.rights.missing(), "Sí, úsala") == "Muy corto: pega el mensaje donde te da permiso");
    CHECK(voice::permissionHint("Confirma que es cierto", "vale") == "Confirma que es cierto");
    for (const char* said : {"Sí, puedes usar mi voz", "Te doy mi permiso", "[10:32, 12/3/2024] Ana Núñez: puedes usar mi voz", "De: ana@correo.com\nAsunto: la voz\nClaro, úsala en el tema"}) {
        if (!voice::messageEnough(said)) std::printf("  «%s»\n", said);
        CHECK(voice::messageEnough(said));
    }
    const std::string said = "De: Ana Núñez\nPara: el estudio\nPuedes usar mi voz en los coros de «Noche» ♥";
    CHECK(voice::messageEnough(said) && voice::attachMessage(c, said, err));
    CHECK(c.rights.complete() && c.rights.document == "Ana ñ.pth.permiso.txt" && voice::saveCard(c, err));
    std::string body;
    CHECK(readFileToString(dir / pathFromUtf8(c.rights.document), body, err));
    CHECK(body.find(said) != std::string::npos );   // ni una letra cambiada
    // Va con la voz, y como cualquier otro documento: sin él, el permiso ya no está.
    CHECK(voice::loadCard(dir / "Ana ñ.pth").rights.complete());
    CHECK(voice::attachMessage(c, said + " y en directo", err) && c.rights.document != "Ana ñ.pth.permiso.txt");   // otro mensaje no pisa el de antes
    fs::remove(dir / "Ana ñ.pth.permiso.txt");
    CHECK(voice::loadCard(dir / "Ana ñ.pth").rights.missing() == "Pega o adjunta el permiso");
}

// ZIP sin comprimir con un solo archivo, como los que escribe el motor.
static void writeStored(const fs::path& f, const std::string& name, const std::string& body) {
    std::string h = {'P', 'K', 3, 4, 20, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    for (int k = 0; k < 2; ++k)
        for (int i = 0; i < 4; ++i) h.push_back(char(body.size() >> (8 * i)));
    for (size_t n : {name.size(), size_t(0)})
        for (int i = 0; i < 2; ++i) h.push_back(char(n >> (8 * i)));
    std::ofstream(f, std::ios::binary) << h << name << body;
}

TEST(voz_ficha_desde_el_manifiesto) {
    fs::path dir = tempDir("voz_manifiesto");
    const json man = {{"format", "surgevoice"},
                      {"name", "Mía"},
                      {"consent", {{"own_voice", true}, {"confirmed_at", "2026-12-01"}}},
                      {"range", {{"low", 90}, {"mid", 120}, {"high", 200}}},
                      {"rvc", {{"version", "v2"}, {"sample_rate", 48000}}},
                      {"files", {{"model.index", {{"bytes", 3}}}}}};
    writeStored(dir / "Mía.surgevoice", "manifest.json", man.dump());
    voice::VoiceCard c = voice::loadCard(dir / "Mía.surgevoice");
    CHECK(c.info["sample_rate"] == 48000 && c.rangeFromModel() && c.hasIndex() && c.error().empty());
    CHECK(c.rights.complete() && voice::rightsLabel(c.rights) == "Tu voz");
    // Las versiones anteriores dejaban usar una voz ajena sin documento: ahora se pide.
    json old = man;
    old["consent"] = {{"authorized", true}};
    writeStored(dir / "Ajena.surgevoice", "manifest.json", old.dump());
    CHECK(voice::loadCard(dir / "Ajena.surgevoice").rights.missing() == "Escribe de quién es la voz");
    // Una voz entrenada con permiso en otro ordenador lo lleva declarado dentro: guardar su ficha no se lo quita, aunque el documento se quedara allí.
    json given = man;
    given["consent"] = {{"basis", "written_permission"}, {"voice_owner", "Ana"}, {"confirmed", true}, {"date", "2026-12-20T10:00:00"}, {"document", "permiso.txt"}, {"document_sha256", std::string(64, 'a')}};
    writeStored(dir / "Traida.surgevoice", "manifest.json", given.dump());
    voice::VoiceCard t = voice::loadCard(dir / "Traida.surgevoice");
    CHECK(t.rights.complete() && voice::rightsLabel(t.rights) == "Con permiso de Ana");
    std::string err;
    t.rights.note = "Coros";
    CHECK(voice::saveCard(t, err));
    t = voice::loadCard(dir / "Traida.surgevoice");
    CHECK(t.rights.complete() && t.rights.note == "Coros" && t.rights.document == "permiso.txt");
    // Pero otro documento, que no es el que declara, tiene que estar.
    t.rights.document = "otro.pdf";
    CHECK(voice::saveCard(t, err));
    CHECK(voice::loadCard(dir / "Traida.surgevoice").rights.missing() == "Pega o adjunta el permiso");
    // Lo que no es un .surgevoice se dice; lo que no se entiende se le pregunta al motor.
    std::ofstream(dir / "Rota.surgevoice") << "PK no soy un zip, solo texto suficiente para la cabecera";
    CHECK(!voice::loadCard(dir / "Rota.surgevoice").error().empty());
    std::ofstream(dir / "Vacia.surgevoice") << "";
    CHECK(!voice::loadCard(dir / "Vacia.surgevoice").error().empty());
    writeStored(dir / "Otro orden.surgevoice", "model.safetensors", "pesos");
    CHECK(voice::loadCard(dir / "Otro orden.surgevoice").info.is_null());
    writeStored(dir / "Otra cosa.surgevoice", "manifest.json", "{\"format\":\"otro\"}");
    CHECK(!voice::loadCard(dir / "Otra cosa.surgevoice").error().empty());
}

TEST(voz_registro_del_modelo) {
    voice::VoiceCard c;
    CHECK(!c.range().known() && voice::registerOf(c.range()).empty());
    c.registerName = "grave";
    CHECK(c.range().known() && voice::registerOf(c.range()) == "grave" && voice::registerOf(voice::rangeForRegister("media")) == "media");
    c.info = {{"range", {{"low", 190.0}, {"mid", 230.0}, {"high", 420.0}}}};  // manda lo que dice el modelo
    CHECK(c.rangeFromModel() && voice::registerOf(c.range()) == "aguda");
    c.info["range"] = {{"low", 300}, {"mid", 100}, {"high", 50}};  // imposible: se ignora
    CHECK(!c.rangeFromModel() && voice::registerOf(c.range()) == "grave");
    voice::VoiceRange r;
    CHECK(!voice::parseRange(json::parse(R"({"low":"a","mid":1,"high":2})"), r) && !voice::parseRange(json(), r));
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
    CHECK(voice::trainingStatusText(a) == "Sin audio todavía");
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
    CHECK(voice::trainingStatusText(a) == "Audio añadido; falta preparar el dataset");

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
    CHECK(voice::trainingStatusText(back) == "En pausa en la época 2 de 50");
    touch(a.dir / "checkpoints" / "latest.pt");
    CHECK(voice::hasCheckpoint(back));
    CHECK(voice::listTrainings(root).size() == 2);
    // Una carpeta sin entrenamiento.json valido se ignora.
    fs::create_directories(root / "basura");
    std::ofstream(root / "basura" / voice::kTrainingFile) << "{no es json";
    CHECK(voice::listTrainings(root).size() == 2);
    CHECK(!voice::loadTraining(root / "basura", back, err));
    CHECK(voice::listTrainings(docs / "no existe").empty());
    // Los de la carpeta de antes salen junto a los de la de ahora, y cada uno una sola vez.
    const fs::path other = tempDir("voz_train_otra");
    voice::Training c;
    CHECK(voice::createTraining(other, "Otra voz", "", "40k", json::object(), c, err));
    CHECK(voice::listTrainings(std::vector<fs::path>{other, root}).size() == 3 && voice::listTrainings(std::vector<fs::path>{root, root}).size() == 2);
    // Un nombre que ya está en la otra carpeta tampoco vale: las dos voces se guardarían en el mismo archivo.
    voice::Training again;
    CHECK(voice::createTraining(root, "Otra voz", "", "40k", json::object(), again, err, {other}));
    CHECK(pathToUtf8(again.dir.filename()) == "Otra voz (2)");
}
