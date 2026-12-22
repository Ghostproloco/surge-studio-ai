// Un proyecto en un ZIP (ida y vuelta) y la lista de proyectos que hace sitio sin llevarse el audio de otra canción.
#include <cstdlib>
#include <fstream>

#include "json.hpp"
#include "services/import/import_plan.h"
#include "services/projects/project_io.h"
#include "services/projects/project_shelf.h"
#include "services/projects/project_zip.h"
#include "services/export/wav_writer.h"
#include "services/util/zip_writer.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

static std::string slurp(const fs::path& f) {
    std::string s, err;
    readFileToString(f, s, err);
    return s;
}
static void put(const fs::path& f, const std::string& text) {
    std::error_code ec;
    fs::create_directories(f.parent_path(), ec);
    std::ofstream(f, std::ios::binary) << text;
}

TEST(zip_escrito_se_lee_igual) {
    const fs::path d = tempDir("zip_escrito"), zip = d / pathFromUtf8("Canción ñ.zip");
    std::string big;
    for (uint32_t i = 0, r = 9; i < 300000; ++i) big += char((r = r * 1664525u + 1013904223u) >> 24);
    put(d / "audio.wav", big);
    {
        ZipWriter w(zip, 400000);
        CHECK(w.add("Canción/letra.txt", "hola"));
        CHECK(w.add("Canción/vacío.txt", ""));
        CHECK(w.addFile("Canción/Audio/toma ñ.wav", d / "audio.wav"));
        CHECK(!fs::exists(zip));  // hasta el final no está
        CHECK(w.finish());
        if (!w.error().empty()) std::printf("    %s\n", w.error().c_str());
    }
    CHECK((fs::file_size(zip)) < (uint64_t(big.size() + 1000)));  // lo que ocupa de verdad, no lo previsto
    std::vector<ZipEntry> in;
    std::string err;
    CHECK(zipList(zip, in, err));
    CHECK((in.size()) == (size_t(3)));
    for (size_t i = 0; i < in.size() && in.size() == 3; ++i) {
        CHECK(zipExtract(zip, in[i], d / ("fuera" + std::to_string(i)), err));
        CHECK((slurp(d / ("fuera" + std::to_string(i)))) == (i == 0 ? std::string("hola") : i == 1 ? std::string() : big));
    }
    if (in.size() == 3) CHECK((in[2].name) == (std::string("Canción/Audio/toma ñ.wav")));
    // Sin terminar, o si falta un archivo, no queda nada.
    {
        ZipWriter w(d / "medio.zip");
        CHECK(w.add("x", "y"));
        CHECK(!w.addFile("no", d / "no existe.wav"));
        CHECK(!w.error().empty() && !w.finish());
    }
    std::atomic<bool> cancel{true};
    {
        ZipWriter w(d / "medio.zip");
        CHECK(!w.addFile("a", d / "audio.wav", &cancel));
    }
    CHECK(!fs::exists(d / "medio.zip") && !fs::exists(d / "medio.zip.part"));
    CHECK((slurp(d / "audio.wav")) == (big));
#ifndef _WIN32
    // Lo abren también las herramientas de los demás.
    if (std::system("command -v unzip >/dev/null 2>&1") == 0) CHECK((std::system(("unzip -tqq '" + zip.string() + "' >/dev/null 2>&1").c_str())) == (0));
#endif
}

TEST(proyecto_en_un_zip_ida_y_vuelta) {
    const fs::path d = tempDir("proyecto_zip");
    std::string err;
    Project p;
    p.name = "Mi canción";
    p.bpm = 93.5;
    MediaPool pool;
    const auto wav = sine(1, 4800, 48000, 440, 0.4f);
    // Dos audios con el mismo nombre en carpetas distintas, y uno que ya no está.
    for (const char* where : {"a", "b", "perdido"}) {
        const auto m = mediaFrom(wav, "toma.wav");
        const fs::path f = d / "fuera" / where / "toma.wav";
        m->path = pathToUtf8(f);
        m->name = std::string("toma ") + where;
        fs::create_directories(f.parent_path());
        if (std::string(where) != "perdido") CHECK(writeWav(f, *wav, {}, err));
        pool.add(m);
        edit::addClip(p, edit::addTrack(p, where, TrackRole::Other).id, *m, 0);
    }
    const auto unused = mediaFrom(wav, "sobra.wav");
    pool.add(unused);
    const Packed z = packProject(p, pool, d / "x.zip");
    CHECK(z.ok);
    CHECK((z.missing.size()) == (size_t(1)));
    CHECK((z.bytes) == (uint64_t(fs::file_size(d / "x.zip"))));
    CHECK((slurp(d / "x.zip").find("proyecto_zip")) == (std::string::npos));  // ni rastro de las rutas de este ordenador
    std::vector<ZipEntry> in;
    CHECK(zipList(d / "x.zip", in, err));
    CHECK((in.size()) == (size_t(3)));  // la canción y sus dos audios; el que no se usa no va
    CHECK(projectInZip(in) != nullptr);
    // Al importarlo se reconoce como proyecto, no como audios sueltos.
    const auto scan = import::scan({pathToUtf8(d / "x.zip")});
    CHECK(!scan.project.empty());

    // Se abre en otro sitio, dos veces, sin pisarse.
    const fs::path one = unpackProject(d / "x.zip", d / "otro PC", err), two = unpackProject(d / "x.zip", d / "otro PC", err);
    CHECK(!one.empty() && !two.empty() && one != two);
    Project q;
    std::vector<MediaRef> media;
    CHECK(loadProjectFile(one, q, media, err));
    CHECK((q.name) == (p.name));
    CHECK_NEAR(q.bpm, 93.5, 1e-9);
    int found = 0;
    for (const MediaRef& m : media) {
        if (m.resolvedPath.empty()) continue;
        ++found;
        CHECK(m.resolvedPath.find("otro PC") != std::string::npos);
        CHECK(probeMedia(pathFromUtf8(m.resolvedPath)).ok);
    }
    CHECK((found) == (2));
}

TEST(zip_que_no_es_un_proyecto) {
    const auto entry = [](const char* name) {
        ZipEntry e;
        e.name = name;
        return e;
    };
    CHECK(!projectInZip({entry("voz.wav"), entry("bajo.wav")}));
    CHECK(!projectInZip({entry("a.surge"), entry("b.surge")}));  // dos sueltas
    CHECK(!projectInZip({entry("__MACOSX/x/._x.surge"), entry("voz.wav")}));
    const std::vector<ZipEntry> deep = {entry("X/Revisions/vieja.surge"), entry("X/X.SURGE"), entry("X/Audio/a.wav")};
    CHECK(projectInZip(deep) == &deep[1]);

    // Un ZIP malicioso no escribe fuera de la carpeta del proyecto.
    const fs::path d = tempDir("zip_malo");
    {
        ZipWriter w(d / "malo.zip");
        CHECK(w.add("X/X.surge", "{}") && w.add("X/../../fuera.txt", "no") && w.add("X/Audio/bien.txt", "si") && w.finish());
    }
    std::string err;
    const fs::path file = unpackProject(d / "malo.zip", d / "dentro" / "mas", err);
    CHECK(!file.empty());
    CHECK((slurp(file.parent_path() / "Audio" / "bien.txt")) == (std::string("si")));
    CHECK(!fs::exists(d / "fuera.txt") && !fs::exists(d / "dentro" / "fuera.txt") && !fs::exists(d / "dentro" / "mas" / "fuera.txt"));
}

TEST(borrar_un_proyecto_no_toca_el_audio_de_otro) {
    const fs::path d = tempDir("estanteria"), projects = d / "Proyectos", common = projects / "Grabaciones";
    const auto song = [&](const std::string& name, std::vector<fs::path> audio) {
        nlohmann::json j;
        j["media"] = nlohmann::json::array();
        for (const fs::path& a : audio) j["media"].push_back({{"path", relativeGeneric(a, projects / name)}, {"absolutePath", pathToUtf8(a)}});
        put(projects / name / (name + ".surge"), j.dump());
    };
    for (const char* n : {"solo", "compartido", "suelto", "abierto"}) put(common / (std::string(n) + ".wav"), std::string(1000, 'x'));
    put(projects / "Uno" / "Audio" / "propio.wav", std::string(500, 'x'));
    song("Uno", {common / "solo.wav", common / "compartido.wav", projects / "Uno" / "Audio" / "propio.wav"});
    song("Dos", {common / "compartido.wav"});
    // Una revisión de «Dos» usa un audio que la canción de ahora ya no lleva.
    put(projects / "Dos" / "Revisions" / "1.surge", R"({"media":[{"path":"../Grabaciones/solo2.wav","absolutePath":""}]})");
    put(common / "solo2.wav", std::string(1000, 'x'));

    ProjectShelf shelf;
    shelf.read(projects, {common});
    CHECK((shelf.items().size()) == (size_t(2)));
    const std::set<std::string> keep = {pathToUtf8(common / "abierto.wav")};
    std::string err;
    CHECK(!shelf.remove(0, keep, err));  // sin saber qué usan los demás no se borra nada
    CHECK((shelf.looseBytes(keep)) == (uint64_t(0)));
    while (shelf.measureNext()) {}
    size_t one = shelf.items()[0].name == "Uno" ? 0 : 1, count = 0;
    CHECK((shelf.looseBytes(keep, &count)) == (uint64_t(1000)));  // «suelto»
    CHECK((count) == (size_t(1)));
    CHECK((shelf.items()[one].uses.size()) == (size_t(3)));
    // Al borrar «Uno» se recupera lo suyo y «solo»; «compartido» se queda.
    const uint64_t all = shelf.items()[one].bytes;
    CHECK((all - shelf.frees(one, keep)) == (uint64_t(1000)));
    CHECK(shelf.remove(one, keep, err));
    CHECK(!fs::exists(projects / "Uno") && !fs::exists(common / "solo.wav"));
    CHECK(fs::exists(common / "compartido.wav") && fs::exists(common / "solo2.wav") && fs::exists(common / "suelto.wav") && fs::exists(common / "abierto.wav"));
    CHECK((shelf.items().size()) == (size_t(1)));
    shelf.removeLoose(keep);
    CHECK(!fs::exists(common / "suelto.wav") && fs::exists(common / "abierto.wav") && fs::exists(common / "compartido.wav") && fs::exists(common / "solo2.wav"));
}

TEST(proyectos_borrar_uno_no_deja_mudo_a_otro) {
    const fs::path root = fs::temp_directory_path() / "surge_estante", projects = root / "Proyectos", common = root / "Importados";
    fs::remove_all(root);
    const auto put = [](const fs::path& p, const std::string& text) {
        fs::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary) << text;
    };
    const auto song = [&](const fs::path& file, const std::vector<fs::path>& audio) {
        nlohmann::json j;
        j["media"] = nlohmann::json::array();
        for (const fs::path& a : audio) j["media"].push_back({{"path", relativeGeneric(a, file.parent_path())}, {"absolutePath", pathToUtf8(a)}});
        put(file, j.dump());
    };
    const auto open = [&](ProjectShelf& s) { s.read(projects, {common}); while (s.measureNext()) {} };
    const auto at = [](const ProjectShelf& s, const char* name) { for (size_t i = 0; i < s.items().size(); ++i) if (s.items()[i].name == name) return i; return size_t(99); };
    std::string err;
    const fs::path voice = projects / "Maqueta" / "Audio" / "Recordings" / "voz.wav", other = projects / "Maqueta" / "Audio" / "Recordings" / "otra.wav";
    put(voice, std::string(3000, 'v'));
    put(other, std::string(1000, 'v'));

    // «Guardar como…»: la copia sigue usando la voz que está en la carpeta de la primera.
    song(projects / "Maqueta" / "Maqueta.surge", {voice, other});
    song(projects / "Maqueta final" / "Maqueta final.surge", {voice});
    ProjectShelf shelf;
    open(shelf);
    size_t k = at(shelf, "Maqueta");
    CHECK(shelf.items()[k].bytes - shelf.frees(k, {}) == 3000);
    CHECK(shelf.remove(k, {}, err));
    CHECK(fs::exists(voice) && !fs::exists(other) && !fs::exists(projects / "Maqueta" / "Maqueta.surge"));
    CHECK(shelf.looseBytes({}) == 0);
    // Y cuando ya no la usa nadie, se puede quitar.
    k = at(shelf, "Maqueta final");
    CHECK(shelf.remove(k, {}, err) && !fs::exists(voice));

    // La canción abierta, sin guardar todavía, también cuenta.
    song(projects / "Uno" / "Uno.surge", {});
    put(projects / "Uno" / "Audio" / "a.wav", std::string(500, 'a'));
    open(shelf);
    const std::set<std::string> keep = {pathToUtf8(projects / "Uno" / "Audio" / "a.wav")};
    CHECK(shelf.looseBytes(keep) == 0 && shelf.looseBytes({}) == 500);
    CHECK(shelf.remove(at(shelf, "Uno"), keep, err) && fs::exists(projects / "Uno" / "Audio" / "a.wav"));

    // La recuperada vive en la carpeta de la dañada: borrar la dañada no se la lleva.
    const fs::path rota = projects / "Rota" / "Rota.surge", buena = projects / "Rota" / "Rota (recuperada).surge", audio = projects / "Rota" / "Audio" / "bajo.wav", take = projects / "Rota" / "Audio" / "toma.wav";
    put(rota, "{basura");
    put(audio, std::string(700, 'b'));
    put(take, std::string(900, 't'));
    song(buena, {audio});
    open(shelf);
    CHECK(shelf.looseBytes(keep) == 0);  // con una canción que no se puede leer no se sabe qué sobra
    CHECK(shelf.remove(at(shelf, "Rota"), keep, err));
    CHECK(!fs::exists(rota) && fs::exists(buena) && fs::exists(audio) && fs::exists(take));
    // Las tomas que no se quisieron salen como audios sin usar.
    open(shelf);
    size_t n = 0;
    CHECK(shelf.looseBytes(keep, &n) == 900 && n == 1);
    shelf.removeLoose(keep);
    CHECK(!fs::exists(take) && fs::exists(audio) && fs::exists(projects / "Uno" / "Audio" / "a.wav"));
    fs::remove_all(root);
}
