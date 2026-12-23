// Pruebas del formato de proyecto, rutas e historial.
#include <chrono>
#include <map>

#include "engine/audio/media_decoder.h"
#include "engine/timeline/history.h"
#include "services/export/wav_writer.h"
#include "services/library/file_index.h"
#include "services/projects/project_io.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

static Project sampleProject(MediaPool& pool, const fs::path& audioFile) {
    Project p;
    p.id = newId();
    p.name = "Da otra vuelta (prueba sintética)";
    p.bpm = 90.15;
    p.key = "C#m";
    p.heardKey = "C#m";
    p.heardBpm = 90.15;
    p.sampleRate = 48000;
    auto buf = sine(2, 48000, 48000, 220, 0.5f);
    std::string err;
    writeWav(audioFile, *buf, {WavFormat::Pcm24, false, 1}, err);
    auto m = mediaFrom(buf, pathToUtf8(audioFile.filename()));
    m->path = pathToUtf8(audioFile);
    pool.add(m);
    Track& t = edit::addTrack(p, "Voz principal ñ", TrackRole::LeadVocal);
    t.volumeDb = -3.5f;
    t.pan = 0.25f;
    t.mute = true;
    std::string tid = t.id;
    std::string cid = edit::addClip(p, tid, *m, 4800);
    p.findClip(cid)->fadeIn = 100;
    p.findClip(cid)->takeGroup = "grupoX";
    p.findClip(cid)->takeNo = 2;
    p.findClip(cid)->gainDb = 2.0f;
    edit::setAutoPoint(*p.findTrack(tid), 48000, -3.0f);
    edit::setAutoPoint(*p.findTrack(tid), 96000, kAutoMinDb);
    edit::addTrack(p, "Instrumental", TrackRole::Instrumental);
    p.markers.push_back({newId(), "Estribillo", 480000});
    p.loopEnabled = true;
    p.autoCrossfades = false;
    p.loopStart = 10;
    p.loopEnd = 9999;
    return p;
}

TEST(proyecto_guardar_y_abrir_conserva_todo) {
    auto base = tempDir("proyecto");
    std::string err;
    fs::path file = createProjectFolder(base, "Mi canción: versión final?", err);
    CHECK(!file.empty());
    CHECK(fs::exists(file.parent_path() / "Audio" / "Originals"));
    CHECK(fs::exists(file.parent_path() / "Backups"));
    MediaPool pool;
    Project p = sampleProject(pool, file.parent_path() / "Audio" / "Originals" / pathFromUtf8("voz ñ.wav"));
    CHECK(saveProjectFile(file, p, pool, err));
    Project q;
    std::vector<MediaRef> media;
    CHECK(loadProjectFile(file, q, media, err));
    CHECK(q.name == p.name);
    CHECK(q.bpm == p.bpm);
    CHECK(q.key == "C#m");
    CHECK(q.heardKey == "C#m" && q.heardBpm == 90.15);   // sigue sin haberlos elegido nadie
    CHECK(q.tracks.size() == 2);
    CHECK(q.tracks[0].name == "Voz principal ñ");
    CHECK(q.tracks[0].role == TrackRole::LeadVocal);
    CHECK_NEAR(q.tracks[0].volumeDb, -3.5, 1e-6);
    CHECK_NEAR(q.tracks[0].pan, 0.25, 1e-6);
    CHECK(q.tracks[0].mute);
    CHECK(q.tracks[0].clips.size() == 1);
    CHECK(q.tracks[0].clips[0].start == 4800);
    CHECK(q.tracks[0].clips[0].fadeIn == 100);
    CHECK(q.markers.size() == 1 && q.markers[0].name == "Estribillo");
    CHECK(q.loopEnabled && q.loopEnd == 9999);
    CHECK(!q.autoCrossfades);
    CHECK(q.tracks[0].volumeAuto.size() == 2 && q.tracks[0].volumeAuto[1].pos == 96000 &&
          q.tracks[0].volumeAuto[0].db == -3.0f && q.tracks[0].volumeAuto[1].db == kAutoMinDb);
    CHECK(q.tracks[0].clips[0].takeGroup == "grupoX" && q.tracks[0].clips[0].takeNo == 2);
    CHECK(media.size() == 1);
    CHECK(!media.empty() && !media[0].resolvedPath.empty());
    CHECK(!media.empty() && media[0].relativePath == "Audio/Originals/voz ñ.wav");
}

TEST(proyecto_recuerda_lo_que_duraba_cada_audio) {
    // Sin sitio, el navegador se queda con el principio de una toma: al abrir hay que saber que falta el resto.
    const auto base = tempDir("proyecto_duraba");
    std::string err;
    const fs::path file = createProjectFolder(base, "Toma", err);
    MediaPool pool;
    const Project p = sampleProject(pool, file.parent_path() / "Audio" / "Originals" / "voz.wav");
    CHECK(saveProjectFile(file, p, pool, err));
    Project q;
    std::vector<MediaRef> media;
    CHECK(loadProjectFile(file, q, media, err));
    CHECK(media.size() == 1);
    if (media.empty()) return;
    CHECK(media[0].frames == pool.items().begin()->second->info.frames && media[0].frames > 0);
    CHECK(media[0].sampleRate == 48000);
}

TEST(los_audios_guardados_salen_con_su_cancion) {
    const auto root = tempDir("mis_audios");
    std::string err;
    int age = 0;
    const auto put = [&](const fs::path& rel) {
        fs::create_directories((root / rel).parent_path());
        CHECK(writeFileAtomic(root / rel, "RIFF", err));
        fs::last_write_time(root / rel, fs::file_time_type::clock::now() - std::chrono::hours(++age));
    };
    put(pathFromUtf8("Proyectos/Luna/Audio/Recordings/Voz_2.wav"));
    put(pathFromUtf8("Proyectos/Luna/Audio/Originals/base.mp3"));
    put(pathFromUtf8("Grabaciones/suelta.wav"));
    put(pathFromUtf8("Proyectos/Mañana/Exports/Mañana.flac"));
    put(pathFromUtf8("Proyectos/Luna/Audio/Edited/afinada.wav"));   // esto lo calcula el programa
    put(pathFromUtf8("Proyectos/Luna/.oculto/no.wav"));
    put(pathFromUtf8("Proyectos/Luna/Luna.surge"));
    const std::vector<DirEntry> all = findAudio(root);
    CHECK(all.size() == 4);
    if (all.size() != 4) return;
    CHECK(all[0].name == "Voz_2.wav" && all[0].from == "Luna");   // las últimas, primero
    CHECK(all[1].name == "base.mp3" && all[1].from == "Luna");
    CHECK(all[2].name == "suelta.wav" && all[2].from.empty());
    CHECK(all[3].from == "Mañana");
    CHECK(findAudio(root, 2).size() == 2);
    CHECK(findAudio(root / "no existe").empty());
}

TEST(guardar_no_se_cae_con_bytes_raros_en_un_nombre) {
    // Un nombre cortado a mitad de una letra con tilde, o que viene de un disco con otra codificación.
    auto base = tempDir("bytes-raros");
    MediaPool pool;
    Project p = sampleProject(pool, base / "voz.wav");
    p.name = "Canci\xC3";
    p.tracks[0].name = "Voz \xE9 principal";
    std::string err;
    const fs::path file = base / "rara.surge";
    CHECK(saveProjectFile(file, p, pool, err));
    Project q;
    std::vector<MediaRef> media;
    CHECK(loadProjectFile(file, q, media, err));
    CHECK(q.tracks.size() == p.tracks.size() && q.tracks[0].clips.size() == p.tracks[0].clips.size());
    CHECK(q.name.rfind("Canci", 0) == 0 && q.tracks[1].name == p.tracks[1].name);
}

TEST(proyecto_trasladado_resuelve_rutas_relativas) {
    auto base = tempDir("traslado");
    std::string err;
    fs::path file = createProjectFolder(base, "Origen", err);
    MediaPool pool;
    Project p = sampleProject(pool, file.parent_path() / "Audio" / "Originals" / "v.wav");
    CHECK(saveProjectFile(file, p, pool, err));
    fs::path moved = base / pathFromUtf8("Carpeta nueva con espacios");
    fs::rename(file.parent_path(), moved);
    Project q;
    std::vector<MediaRef> media;
    CHECK(loadProjectFile(moved / "Origen.surge", q, media, err));
    CHECK(media.size() == 1 && !media[0].resolvedPath.empty());
    CHECK(media.size() == 1 && media[0].resolvedPath.find("Carpeta nueva") != std::string::npos);
}

TEST(proyecto_medio_ausente_se_detecta) {
    auto base = tempDir("ausente");
    std::string err;
    fs::path file = createProjectFolder(base, "P", err);
    MediaPool pool;
    fs::path audio = base / "fuera.wav";
    Project p = sampleProject(pool, audio);
    CHECK(saveProjectFile(file, p, pool, err));
    fs::remove(audio);
    Project q;
    std::vector<MediaRef> media;
    CHECK(loadProjectFile(file, q, media, err));
    CHECK(media.size() == 1 && media[0].resolvedPath.empty());
    CHECK(q.tracks[0].clips.size() == 1);  // el clip se conserva para revincular
}

TEST(proyecto_danado_da_error_comprensible) {
    auto base = tempDir("danado");
    std::string err;
    writeFileAtomic(base / "x.surge", "{ esto no es json", err);
    Project q;
    std::vector<MediaRef> media;
    err.clear();
    CHECK(!loadProjectFile(base / "x.surge", q, media, err));
    CHECK(!err.empty());
    writeFileAtomic(base / "y.surge", "{\"format\":\"otra-cosa\"}", err);
    err.clear();
    CHECK(!loadProjectFile(base / "y.surge", q, media, err));
    writeFileAtomic(base / "z.surge", "{\"format\":\"surge-project\",\"version\":999}", err);
    err.clear();
    CHECK(!loadProjectFile(base / "z.surge", q, media, err));
    CHECK(err.find("más nueva") != std::string::npos);
    // Solo están rotos los dos primeros: el de una versión más nueva está bien, y del que no se deja leer no se sabe.
    for (const auto& [f, broken] : std::map<const char*, bool>{{"x.surge", true}, {"y.surge", true}, {"z.surge", false}, {"no-existe.surge", false}}) {
        bool damaged = !broken;
        CHECK(!loadProjectFile(base / f, q, media, err, &damaged));
        CHECK(damaged == broken);
    }
    for (const char* f : {"x.surge", "y.surge", "z.surge"}) {  // nada de jerga ni en ingles
        err.clear();
        loadProjectFile(base / f, q, media, err);
        CHECK(!err.empty() && err.find("json") == std::string::npos && err.find("exception") == std::string::npos);
    }
}

TEST(proyecto_danado_se_recupera_de_su_copia) {
    const auto dir = tempDir("danado_copia");
    const fs::path file = dir / pathFromUtf8("Mi canción.surge");
    MediaPool pool;
    Project p;
    std::string err;
    CHECK(lastGoodBackup(file).empty());
    for (const char* name : {"uno", "dos", "tres"}) {
        p.name = name;
        CHECK(saveProjectFile(file, p, pool, err));
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(dir / "Backups", ec)) fs::last_write_time(e.path(), e.last_write_time() - std::chrono::seconds(60));
    }
    writeFileAtomic(file, "{ roto", err);
    // La mas reciente tampoco se puede leer: vale la anterior. Y las de otra cancion no cuentan.
    writeFileAtomic(dir / "Backups" / pathFromUtf8("Mi canción_9999.surge"), "", err);
    writeFileAtomic(dir / "Backups" / "Otra_9999.surge", serializeProject(p, pool, dir), err);
    const fs::path copy = lastGoodBackup(file);
    Project q;
    std::vector<MediaRef> media;
    CHECK(!copy.empty() && loadProjectFile(copy, q, media, err));
    CHECK((q.name) == (std::string("dos")));
}

TEST(guardar_crea_copia_de_seguridad_y_rota) {
    auto base = tempDir("backups");
    std::string err;
    fs::path file = createProjectFolder(base, "B", err);
    MediaPool pool;
    Project p = sampleProject(pool, base / "a.wav");
    for (int i = 0; i < 5; ++i) CHECK(saveProjectFile(file, p, pool, err, 3));
    int n = 0;
    for (auto& e : fs::directory_iterator(file.parent_path() / "Backups"))
        if (e.path().extension() == ".surge") ++n;
    CHECK(n == 3);
    CHECK(!fs::exists(pathFromUtf8(pathToUtf8(file) + ".tmp")));
}

TEST(consolidar_copia_medios_sin_tocar_originales) {
    auto base = tempDir("consolidar");
    std::string err;
    fs::path file = createProjectFolder(base, "C", err);
    MediaPool pool;
    fs::path outside = base / pathFromUtf8("instrumental ñ.wav");
    Project p = sampleProject(pool, outside);
    auto sizeBefore = fs::file_size(outside);
    int copied = consolidateMedia(pool, file.parent_path(), err);
    CHECK(copied == 1);
    CHECK(fs::exists(outside));
    CHECK(fs::file_size(outside) == sizeBefore);
    auto m = pool.items().begin()->second;
    CHECK(m->path.find("Originals") != std::string::npos);
    CHECK(consolidateMedia(pool, file.parent_path(), err) == 0);  // idempotente
}

TEST(historial_guardada_con_otro_nombre) {
    // «Guardar como» no es una edición: deshacer lo de antes no le devuelve el nombre de la otra canción.
    Project p;
    p.name = "Tema";
    History h;
    h.push(p, "Subir el tempo");
    p.bpm = 140;
    p.name = "Tema corto";
    h.setName("Tema corto");
    const uint64_t step = h.topId();
    CHECK(step && h.has(step));
    CHECK(h.undo(p) && p.name == "Tema corto" && p.bpm != 140);
    CHECK(!h.has(step) && h.topId() == 0);   // cada paso tiene su número, y solo cuenta mientras está hecho
    CHECK(h.redo(p) && p.name == "Tema corto" && p.bpm == 140);
    CHECK(h.has(step) && h.topId() == step);
    h.clear();
    h.push(p, "Otra cosa");
    CHECK(h.topId() != step && !h.has(step));   // y no se repite, tampoco en otra canción
}

TEST(historial_deshacer_rehacer) {
    Project p;
    History h;
    h.push(p, "Crear pista");
    edit::addTrack(p, "A", TrackRole::Other);
    h.push(p, "Crear pista");
    edit::addTrack(p, "B", TrackRole::Other);
    CHECK(p.tracks.size() == 2);
    CHECK(h.undo(p));
    CHECK(p.tracks.size() == 1);
    CHECK(h.undo(p));
    CHECK(p.tracks.empty());
    CHECK(!h.undo(p));
    CHECK(h.redo(p));
    CHECK(h.redo(p));
    CHECK(p.tracks.size() == 2);
    h.push(p, "x");
    CHECK(!h.canRedo());
}

TEST(nombre_de_archivo_seguro) {
    CHECK(sanitizeFileName("a<b>c:d\"e/f\\g|h?i*j") == "a_b_c_d_e_f_g_h_i_j");
    CHECK(sanitizeFileName("  ") == "Proyecto");
    CHECK(sanitizeFileName("Canción ñ. ") == "Canción ñ");
}
