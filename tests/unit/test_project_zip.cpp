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

static const ZipEntry* onlySong(const std::vector<ZipEntry>& in) {
    const std::vector<const ZipEntry*> v = projectsInZip(in);
    return v.size() == 1 ? v[0] : nullptr;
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
        if (std::string(where) == "perdido") m->buffer = nullptr;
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
    CHECK(onlySong(in) != nullptr);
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

TEST(proyecto_en_un_zip_los_nombres_no_chocan_en_windows) {
    const fs::path d = tempDir("zip_mayusculas");
    std::string err;
    Project p;
    p.name = "Tema";
    MediaPool pool;
    for (const char* name : {"a/Kick.wav", "b/kick.wav", "c/KICK.wav"}) {
        const auto wav = sine(1, 480, 48000, 440, 0.4f);
        const auto m = mediaFrom(wav, name);
        const fs::path f = d / name;
        fs::create_directories(f.parent_path());
        CHECK(writeWav(f, *wav, {}, err));
        m->path = pathToUtf8(f);
        pool.add(m);
        edit::addClip(p, edit::addTrack(p, name, TrackRole::Drums).id, *m, 0);
    }
    CHECK(packProject(p, pool, d / "x.zip").ok);
    std::vector<ZipEntry> in;
    CHECK(zipList(d / "x.zip", in, err));
    std::set<std::string> low;
    for (const ZipEntry& e : in) {
        std::string n = e.name;
        std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        low.insert(n);
    }
    CHECK(in.size() == 4 && low.size() == 4);
}

TEST(zip_que_no_es_un_proyecto) {
    const auto entry = [](const char* name) {
        ZipEntry e;
        e.name = name;
        return e;
    };
    CHECK(!onlySong({entry("voz.wav"), entry("bajo.wav")}));
    CHECK(!onlySong({entry("a.surge"), entry("b.surge")}));  // dos sueltas
    CHECK(!onlySong({entry("__MACOSX/x/._x.surge"), entry("voz.wav")}));
    const std::vector<ZipEntry> deep = {entry("X/Revisions/vieja.surge"), entry("X/X.SURGE"), entry("X/Audio/a.wav")};
    CHECK(onlySong(deep) == &deep[1]);
    // Hecho a mano, por orden alfabético: las copias de seguridad van delante de la canción.
    const std::vector<ZipEntry> byHand = {entry("Tema/Audio/a.wav"), entry("Tema/Backups/Tema_1.surge"), entry("Tema/Backups/Tema_2.surge"), entry("Tema/Backups/Tema_3.surge"), entry("Tema/Tema.surge")};
    CHECK(onlySong(byHand) == &byHand[4]);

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

// La carpeta donde se guardan las canciones, en un ZIP: salen todas, cada una con lo suyo.
TEST(varias_canciones_en_un_zip) {
    const fs::path d = tempDir("zip_varias"), zip = d / "canciones.zip";
    const auto song = [](const char* name) { return std::string("{\"format\":\"surge-project\",\"version\":1,\"name\":\"") + name + "\"}"; };
    {
        ZipWriter w(zip);
        CHECK(w.add("Mis canciones/Verano/Verano.surge", song("Verano")) && w.add("Mis canciones/Verano/Audio/voz.wav", "aaaa"));
        CHECK(w.add("Mis canciones/Verano/Backups/Verano_1.surge", song("copia")) && w.add("Mis canciones/Verano/Backups/Verano_2.surge", song("copia")));
        CHECK(w.add("Mis canciones/Otra/Noche/Noche.surge", song("Noche")) && w.add("Mis canciones/Otra/Noche/Audio/voz.wav", "bbbb"));
        CHECK(w.add("__MACOSX/Mis canciones/Verano/._Verano.surge", "x"));
        CHECK(w.finish());
    }
    std::vector<ZipEntry> in;
    std::string err;
    CHECK(zipList(zip, in, err));
    const std::vector<const ZipEntry*> songs = projectsInZip(in);
    CHECK(songs.size() == 2 && songs[0]->name == "Mis canciones/Otra/Noche/Noche.surge" && songs[1]->name == "Mis canciones/Verano/Verano.surge");
    CHECK(unpackProject(zip, d / "fuera", err).empty() && err.find("2 proyectos") != std::string::npos);   // hay que decir cuál
    err.clear();
    for (const ZipEntry* e : songs) {
        const fs::path f = unpackProject(zip, d / "fuera", err, nullptr, nullptr, e->name);
        CHECK(!f.empty() && err.empty());
        CHECK(slurp(f.parent_path() / "Audio" / "voz.wav") == (e == songs[0] ? "bbbb" : "aaaa"));
        CHECK(fs::exists(f.parent_path() / "Backups" / "Verano_1.surge") == (e == songs[1]));   // sus copias, con ella
    }
    // Arrastrado al programa, es para abrirlo, no un montón de audios.
    CHECK(surge::import::scan({pathToUtf8(zip)}).project == pathToUtf8(zip));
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

TEST(proyecto_en_un_zip_con_audios_que_no_estan_en_el_disco) {
    // Una toma que no cupo en el disco solo está en la memoria: tiene que ir en el ZIP igual.
    const fs::path d = tempDir("zip_memoria");
    std::string err;
    Project p;
    p.name = "Tema";
    MediaPool pool;
    const auto wav = sine(1, 4800, 48000, 440, 0.4f);
    const auto take = mediaFrom(wav, "toma 1.wav"), usb = mediaFrom(wav, "coro.wav"), stretched = mediaFrom(wav, "estirado.wav");
    take->path = pathToUtf8(d / "no" / "toma 1.wav"), take->pendingWrite = true;
    usb->path = pathToUtf8(d / "usb quitado" / "coro.wav");
    stretched->derived = stretched->pendingWrite = true;
    for (const auto& m : {take, usb, stretched}) {
        pool.add(m);
        edit::addClip(p, edit::addTrack(p, m->name, TrackRole::LeadVocal).id, *m, 0);
    }
    const Packed z = packProject(p, pool, d / "x.zip");
    CHECK(z.ok && z.missing.empty());
    std::vector<ZipEntry> in;
    CHECK(zipList(d / "x.zip", in, err));
    CHECK(in.size() == 3);  // la canción, la toma y el coro; lo calculado se vuelve a calcular
    size_t left = 0;
    for (const auto& e : fs::directory_iterator(d)) left += e.path().filename() != "x.zip";
    CHECK(left == 0);  // sin restos al lado
    const fs::path file = unpackProject(d / "x.zip", d / "otro", err);
    Project q;
    std::vector<MediaRef> media;
    CHECK(!file.empty() && loadProjectFile(file, q, media, err));
    for (const MediaRef& m : media)
        if (!m.resolvedPath.empty()) CHECK(probeMedia(pathFromUtf8(m.resolvedPath)).frames == 4800);
}

TEST(proyecto_en_un_zip_ya_hecho_con_nombres_que_chocan) {
    const fs::path d = tempDir("zip_choca");
    std::string err;
    Project p;
    p.name = "Tema";
    MediaPool pool;
    const auto one = mediaFrom(sine(1, 4800, 48000, 440, 0.4f), "Kick.wav"), two = mediaFrom(sine(1, 9600, 48000, 440, 0.4f), "kick.wav");
    for (const auto& m : {one, two}) {
        CHECK(writeWav(d / m->name, *m->buffer, {}, err));
        m->path = "Audio/Originals/" + m->name;
        pool.add(m);
        edit::addClip(p, edit::addTrack(p, m->name, TrackRole::Drums).id, *m, 0);
    }
    nlohmann::json j = nlohmann::json::parse(serializeProject(p, pool, {}));
    for (auto& m : j["media"]) m["path"] = m["absolutePath"], m["absolutePath"] = "";
    {
        ZipWriter w(d / "x.zip");
        CHECK(w.add("Tema/Tema.surge", j.dump()));
        CHECK(w.addFile("Tema/Audio/Originals/Kick.wav", d / "Kick.wav") && w.addFile("Tema/Audio/Originals/kick.wav", d / "kick.wav") && w.finish());
    }
    const fs::path file = unpackProject(d / "x.zip", d / "otro", err);
    Project q;
    std::vector<MediaRef> media;
    CHECK(!file.empty() && loadProjectFile(file, q, media, err));
    CHECK(media.size() == 2);
    std::set<std::string> names;
    for (const MediaRef& m : media) {
        CHECK(probeMedia(pathFromUtf8(m.resolvedPath)).frames == (m.id == one->id ? 4800 : 9600));  // cada clip, con el suyo
        std::string n = m.resolvedPath;
        std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        names.insert(n);
    }
    CHECK(names.size() == 2);
}

// En el navegador se listan las canciones de cualquier carpeta: con la 1.0 se podía elegir otra, y las de siempre dejaban de verse (y sus audios
// parecían de nadie).
TEST(proyectos_de_cualquier_carpeta) {
    const fs::path home = fs::temp_directory_path() / "surge_estante_web", docs = home / "SURGE STUDIO AI", all = docs / "Proyectos", now = all / "Trap", common = docs / "Importados";
    fs::remove_all(home);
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
    for (const char* n : {"uno", "dos", "tres", "suelta", "nadie"}) put(common / (std::string(n) + ".wav"), std::string(1000, 'x'));
    song(all / "Uno" / "Uno.surge", {common / "uno.wav"});
    song(all / "Uno" / "Backups" / "Uno_1.surge", {});
    song(now / "Dos" / "Dos.surge", {common / "dos.wav"});
    song(home / "Audio" / "Backups" / "Tres" / "Tres.surge", {common / "tres.wav"});  // se llama como una carpeta de copias, y no lo es
    song(all / "Suelta.surge", {common / "suelta.wav"});
    song(home / ".config" / "surge-studio-ai" / "Recovery" / "autosave.surge", {});
    ProjectShelf shelf;
    const auto open = [&] { shelf.read(now, {common, now / "Grabaciones"}, home); while (shelf.measureNext()) {} };
    open();
    std::set<std::string> names;
    for (const auto& i : shelf.items()) names.insert(i.name);
    CHECK((names == std::set<std::string>{"Uno", "Dos", "Tres", "Suelta"}) && shelf.items().size() == 4);
    size_t count = 0;
    CHECK(shelf.looseBytes({}, &count) == 1000 && count == 1);   // solo «nadie»
    // Una canción suelta en la carpeta de todas: al borrarla se va ella, y no la carpeta.
    const auto at = [&](const char* name) { size_t i = 0; while (i < shelf.items().size() && shelf.items()[i].name != name) ++i; return i; };
    std::string err;
    CHECK(shelf.remove(at("Suelta"), {}, err));
    CHECK(!fs::exists(all / "Suelta.surge") && fs::exists(all / "Uno" / "Uno.surge") && fs::exists(now / "Dos" / "Dos.surge") && fs::exists(common / "uno.wav"));
    // Aunque sea la única que queda.
    fs::remove_all(home);
    put(common / "toma.wav", std::string(1000, 'x'));
    song(home / "Sola.surge", {});
    put(home / ".config" / "ajustes.json", "{}");
    open();
    CHECK(shelf.items().size() == 1 && shelf.remove(0, {}, err));
    CHECK(!fs::exists(home / "Sola.surge") && fs::exists(common / "toma.wav") && fs::exists(home / ".config" / "ajustes.json"));
    fs::remove_all(home);
}
