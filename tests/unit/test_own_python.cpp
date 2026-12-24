// El Python que trae SURGE para los motores de IA: se comprueba, no deja restos y no toca nada mas.
#include <fstream>
#include <string>

#include "services/util/download.h"
#include "services/util/sha256.h"
#include "services/util/zip_writer.h"
#include "services/voice/own_python.h"
#include "services/voice/voice_engine.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

namespace {

struct Shop {   // la tienda de donde se baja, sin internet
    fs::path file;
    voice::PythonPackage what{"9.9.9", "https://ejemplo.invalid/python.nupkg", "", 0};
    int visits = 0;
    std::string refuse;
    voice::Downloader fn() {
        return [this](const std::string& url, const fs::path& to, uint64_t bytes, const std::function<void(double)>& told, const std::atomic<bool>* cancel, std::string& error) {
            ++visits;
            CHECK(url == what.url && bytes == what.bytes);
            if (!refuse.empty()) return error = refuse, false;
            if (cancel && cancel->load()) return error = "Cancelado", false;
            std::error_code ec;
            fs::copy_file(file, to, ec);
            if (told) told(1);
            return !ec;
        };
    }
};
Shop shop(const fs::path& dir, const std::string& extra = {}) {
    Shop s;
    s.file = dir / "tienda.zip";
    {
        ZipWriter w(s.file);
        CHECK(w.add("python.nuspec", "papeles") && w.add("tools/python.exe", "MZ") && w.add("tools/Lib/os.py", "import sys") && w.add(".signature.p7s", "firma"));
        if (!extra.empty()) CHECK(w.add(extra, "x"));
        CHECK(w.finish());
    }
    std::string err;
    s.what.sha256 = sha256File(s.file, err);
    s.what.bytes = fs::file_size(s.file);
    return s;
}
size_t inside(const fs::path& d) {
    std::error_code ec;
    size_t n = 0;
    for (auto it = fs::directory_iterator(d, ec); it != fs::directory_iterator(); it.increment(ec)) ++n;
    return n;
}

}  // namespace

TEST(python_propio_se_comprueba_y_no_deja_restos) {
    const fs::path d = tempDir("python_propio"), data = d / pathFromUtf8("Datos de Íñigo");
    Shop s = shop(d);
    std::string err;
    double seen = 0;
    CHECK(voice::getOwnPython(data, s.what, s.fn(), [&](double v) { seen = std::max(seen, v); }, nullptr, err) && err.empty() && seen > 0.99);
    const fs::path exe = voice::ownPythonExe(data, "9.9.9");
    CHECK(fs::exists(exe) && fs::exists(exe.parent_path() / "Lib" / "os.py") && !fs::exists(exe.parent_path() / "python.nuspec"));
    CHECK(inside(data / "Python") == 1 && inside(exe.parent_path()) == 2);
    CHECK(voice::getOwnPython(data, s.what, s.fn(), {}, nullptr, err) && s.visits == 1);   // ya esta: no se baja otra vez

    // Lo que no es lo que se esperaba no se instala, y no queda nada a medias.
    const fs::path other = d / "otro";
    Shop fake = shop(d);
    fake.what.sha256[0] = fake.what.sha256[0] == 'a' ? 'b' : 'a';
    CHECK(!voice::getOwnPython(other, fake.what, fake.fn(), {}, nullptr, err) && err.find("huella") != std::string::npos && inside(other / "Python") == 0);
    std::atomic<bool> stop{true};
    CHECK(!voice::getOwnPython(other, s.what, s.fn(), {}, &stop, err) && err == "Cancelado" && inside(other / "Python") == 0);
    s.refuse = "No se ha podido conectar";
    CHECK(!voice::getOwnPython(other, s.what, s.fn(), {}, nullptr, err) && err == s.refuse && inside(other / "Python") == 0);
    Shop sly = shop(d, "tools/../../fuera.txt");
    CHECK(!voice::getOwnPython(other, sly.what, sly.fn(), {}, nullptr, err) && !fs::exists(other / "fuera.txt") && inside(other / "Python") == 0);
}

TEST(python_propio_crea_el_entorno_del_motor) {
    const fs::path d = tempDir("python_propio_motor");
    voice::Paths p = voice::makePaths(d / "VoiceEngine", d);
    const std::string exe = pathToUtf8(voice::ownPythonExe(d));
    std::vector<std::string> ran;
    const voice::ProcessRunner run = [&](const std::vector<std::string>& args, const std::function<void(const std::string&)>& onLine, const std::atomic<bool>*, int& code, int) {
        ran = args;
        code = 1;
        if (args.back() == "--version" && args[0] == exe) onLine("Python 3.13.17"), code = 0;
        if (args.size() > 3 && args[2] == "venv") {
            std::error_code ec;
            fs::create_directories(voice::envPython(p).parent_path(), ec);
            std::ofstream(voice::envPython(p)) << "x";
            code = 0;
        }
        return true;
    };
    int pip = 0;   // lo que contesta el pip del entorno
    const voice::ProcessRunner live = [&](const std::vector<std::string>& args, const std::function<void(const std::string&)>& onLine, const std::atomic<bool>* cancel, int& code, int ms) {
        if (args.size() == 4 && args[2] == "pip") {
            onLine("pip 26.2 from site-packages");   // el de verdad siempre dice algo, haya quien lo escuche o no
            code = pip;
            return true;
        }
        return run(args, onLine, cancel, code, ms);
    };
    // En este ordenador no hay ninguno: se trae, y el entorno se hace con el.
    voice::PythonFound none;
    none.error = "No se encontró Python en este equipo.";
    std::string err;
    CHECK(!none.usable() && !voice::ensureEnv(p, none, run, {}, nullptr, err) && err == none.error);
    none.fetch = [&](const voice::LineSink&, const std::atomic<bool>*, std::string& why, fs::path&) { return why = "Comprueba internet.", false; };
    CHECK(none.usable() && !voice::ensureEnv(p, none, run, {}, nullptr, err) && err == "No se ha podido traer Python. Comprueba internet.");
    none.fetch = [&](const voice::LineSink& line, const std::atomic<bool>*, std::string&, fs::path& at) {
        at = voice::ownPythonExe(d);
        fs::create_directories(at.parent_path());
        std::ofstream(at) << "MZ";
        if (line) line("Trayendo Python");
        return true;
    };
    CHECK(voice::ensureEnv(p, none, run, {}, nullptr, err) && ran[0] == exe);
    // Con el entorno ya hecho se mira que funcione, y no se toca nada.
    ran.clear();
    std::ofstream(p.marker()) << "{}";
    std::ofstream(p.env / "torch") << "x";
    CHECK(voice::ensureEnv(p, none, live, {}, nullptr, err) && ran.empty() && fs::exists(p.env / "torch"));
    pip = -1;   // no ha contestado a tiempo: el ordenador va cargado
    CHECK(voice::ensureEnv(p, none, live, {}, nullptr, err) && ran.empty() && fs::exists(p.env / "torch") && fs::exists(p.marker()));
    pip = 103;  // el Python con el que se hizo ya no esta: sin otro no se borra, y con otro se hace de nuevo y deja de constar como instalado
    voice::PythonFound no;
    no.error = "No hay Python.";
    CHECK(!voice::ensureEnv(p, no, live, {}, nullptr, err) && err == no.error && fs::exists(p.env / "torch"));
    CHECK(voice::ensureEnv(p, none, live, {}, nullptr, err) && ran[0] == exe && !fs::exists(p.env / "torch") && !fs::exists(p.marker()));
    // La vez siguiente se encuentra, y va antes que el del sistema.
    const voice::PythonFound found = voice::findPython(run, d);
    CHECK(found.ok && found.version == "3.13" && found.cmd == std::vector<std::string>{exe});
    // Se va con el ultimo motor que lo usa, no antes.
    fs::create_directories(d / "MusicEngine" / "env");
    CHECK(voice::uninstallEngine(p, err) && fs::exists(voice::ownPythonExe(d)));
    p.root = d / "MusicEngine";
    CHECK(voice::uninstallEngine(p, err) && !fs::exists(d / "Python"));
}

TEST(python_propio_fijado) {
    const voice::PythonPackage& p = voice::ownPythonPackage();
    CHECK(p.url.rfind("https://api.nuget.org/", 0) == 0 && p.url.find(p.version) != std::string::npos && p.sha256.size() == 64 && p.bytes > 10000000);
    // El de verdad: SURGE_TEST_PYTHON es el .nupkg ya bajado, o "internet" para traerlo como lo hace el programa (solo en Windows).
    const char* const real = std::getenv("SURGE_TEST_PYTHON");
    if (!real) return;
    const fs::path d = tempDir("python_de_verdad");
    std::string err;
    const voice::Downloader copy = [&](const std::string&, const fs::path& to, uint64_t bytes, const std::function<void(double)>&, const std::atomic<bool>*, std::string&) {
        fs::copy_file(pathFromUtf8(real), to);
        return fs::file_size(to) == bytes;
    };
    CHECK(voice::getOwnPython(d, p, std::string(real) == "internet" ? voice::Downloader(downloadFile) : copy, {}, nullptr, err));
    if (!err.empty()) std::printf("    %s\n", err.c_str());
    CHECK(fs::exists(voice::ownPythonExe(d)) && fs::exists(voice::ownPythonExe(d).parent_path() / "Lib" / "venv" / "__init__.py"));
}
