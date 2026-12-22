// La copia de lo que no se ha guardado: solo se ofrece si es más nueva que el proyecto, y nunca se confunde con la de otro.
#include <chrono>
#include <fstream>

#include "services/export/wav_writer.h"
#include "services/projects/recovery.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

static void put(const fs::path& f, const std::string& text) {
    std::error_code ec;
    fs::create_directories(f.parent_path(), ec);
    std::ofstream(f, std::ios::binary) << text;
}
static void older(const fs::path& f, int seconds) {
    fs::last_write_time(f, fs::file_time_type::clock::now() - std::chrono::seconds(seconds));
}

TEST(copia_automatica_mas_nueva_se_ofrece) {
    const fs::path d = tempDir("copia"), rec = d / "Recovery", song = d / pathFromUtf8("Mi canción") / pathFromUtf8("Mi canción.surge");
    std::string err;
    CHECK(!recovery::find(rec).ok);  // no hay nada
    put(song, "{\"guardado\":1}");
    older(song, 600);
    CHECK(recovery::write(rec, "{\"copia\":1}", pathToUtf8(song), "Mi canción", err));
    const auto c = recovery::find(rec);
    CHECK(c.ok);
    CHECK((c.project) == (pathToUtf8(song)));
    CHECK((c.name) == (std::string("Mi canción")));
    CHECK(c.made >= c.saved + 590 && c.made <= c.saved + 700);
    // Se guarda el proyecto después: la copia ya no pinta nada.
    older(rec / "autosave.surge", 60);
    put(song, "{\"guardado\":2}");
    CHECK(!recovery::find(rec).ok);
    CHECK(!fs::exists(rec / "autosave.surge") && !fs::exists(rec / "recovery.json"));
}

TEST(copia_automatica_de_otro_proyecto_no_se_confunde) {
    // El programa cae después de escribir la copia nueva y antes de apuntar de quién es: la nota que queda es la de antes.
    const fs::path d = tempDir("copia_otro"), rec = d / "Recovery", other = d / "Otra" / "Otra.surge";
    std::string err;
    put(other, "{}");
    older(other, 600);
    CHECK(recovery::write(rec, "{\"de\":\"otra\"}", pathToUtf8(other), "Otra", err));
    put(rec / "autosave.surge", "{\"de\":\"nueva\"}");
    auto c = recovery::find(rec);
    CHECK(c.ok && c.project.empty() && c.name.empty());  // se ofrece, pero sin decir que es de «Otra»: guardarla encima la perdería
    // Un proyecto que ya no está.
    CHECK(recovery::write(rec, "{}", pathToUtf8(d / "Borrada" / "Borrada.surge"), "", err));
    c = recovery::find(rec);
    CHECK(c.ok && c.project.empty());
    CHECK((c.name) == (std::string("Borrada")));
    // Nota rota, y nota de una versión anterior (sin huella).
    put(rec / "recovery.json", "{roto");
    CHECK(recovery::find(rec).ok);
    put(rec / "recovery.json", "{\"projectFile\": \"" + other.generic_string() + "\"}");
    CHECK((recovery::find(rec).name) == (std::string("Otra")));
}

TEST(copia_automatica_descartada_se_aparta) {
    const fs::path rec = tempDir("copia_fuera");
    std::string err;
    for (int i = 0; i < 13; ++i) put(rec / ("descartado_2020010" + std::to_string(i / 10) + std::to_string(i % 10) + ".surge"), std::to_string(i));
    CHECK(recovery::write(rec, "{\"lo\":\"mio\"}", "", "Sin guardar", err));
    recovery::discard(rec);
    int kept = 0;
    bool mine = false;
    for (const auto& e : fs::directory_iterator(rec)) {
        std::string text;
        readFileToString(e.path(), text, err);
        mine = mine || text == "{\"lo\":\"mio\"}";
        ++kept;
    }
    CHECK(mine && kept == 10);
    CHECK(!recovery::find(rec).ok);
}

TEST(copia_automatica_fecha_en_palabras) {
    std::tm t{};
    t.tm_year = 126, t.tm_mon = 0, t.tm_mday = 1, t.tm_hour = 0, t.tm_min = 5, t.tm_isdst = -1;
    const std::time_t now = std::mktime(&t);  // 1 de enero, a las 0:05
    CHECK((recovery::when(now - 120, now)) == (std::string("hoy a las 0:03")));
    CHECK((recovery::when(now - 600, now)) == (std::string("ayer a las 23:55")));
    CHECK((recovery::when(now - 86400 * 2, now)) == (std::string("el 30/12 a las 0:05")));
    CHECK(recovery::when(0, now).empty());
}

TEST(toma_a_medias_vuelve_a_su_sitio) {
    const fs::path d = tempDir("toma_medias"), rec = d / "Recovery", song = d / pathFromUtf8("Mi canción.surge");
    std::string err;
    CHECK(recovery::findTake(rec).lanes.empty());
    put(song, "{}");
    // Dos pistas; el corte llega con la toma abierta: la cabecera es la del último segundo escrito.
    WavStreamWriter voice, room;
    CHECK(voice.open(d / pathFromUtf8("Voz ñ.wav"), 1, 48000, err) && room.open(d / "Sala.wav", 2, 48000, err));
    const std::vector<float> block(48000 * 2, 0.25f);
    for (int i = 0; i < 5; ++i) CHECK(voice.append(block.data(), 48000) && room.append(block.data(), 48000));
    recovery::Take t;
    t.project = pathToUtf8(song), t.song = "Mi canción", t.start = 96000, t.latency = 512;
    t.punch = true, t.punchIn = 100000, t.punchOut = 200000;
    t.lanes = {{"id1", "Voz ñ", pathToUtf8(d / pathFromUtf8("Voz ñ.wav"))}, {"id2", "Sala", pathToUtf8(d / "Sala.wav")}, {"id3", "Vacía", pathToUtf8(d / "no está.wav")}};
    CHECK(recovery::writeTake(rec, t, err));
    recovery::Take r = recovery::findTake(rec);
    CHECK((r.lanes.size()) == (size_t(2)));  // la que no tiene audio no cuenta
    CHECK(r.project == t.project && r.song == t.song && r.start == 96000 && r.latency == 512 && r.sampleRate == 48000);
    CHECK(r.punch && !r.loop && r.punchIn == 100000 && r.punchOut == 200000);
    if (r.lanes.size() == 2) {
        CHECK(r.lanes[0].track == "id1" && r.lanes[0].name == "Voz ñ" && r.lanes[1].name == "Sala");
        for (const auto& l : r.lanes) CHECK(l.seconds >= 4 && l.seconds <= 5.01);
    }
    CHECK(r.made > 0);
    // La copia automática no se lleva la nota, y al revés tampoco.
    CHECK(recovery::write(rec, "{}", pathToUtf8(song), "Mi canción", err));
    older(rec / "autosave.surge", 60);
    put(song, "{\"guardado\":2}");
    CHECK(!recovery::find(rec).ok && !recovery::findTake(rec).lanes.empty());
    // El proyecto ya no está: la toma sigue valiendo, en una canción nueva.
    fs::remove(song);
    r = recovery::findTake(rec);
    CHECK(r.lanes.size() == 2 && r.project.empty() && r.song == "Mi canción");
    // Guardado, cerrado o rechazado: no se vuelve a ofrecer.
    recovery::clear(rec);
    CHECK(recovery::findTake(rec).lanes.empty());
    put(rec / "toma.json", "{roto");
    CHECK(recovery::findTake(rec).lanes.empty() && !fs::exists(rec / "toma.json"));
    voice.close(err), room.close(err);
}
