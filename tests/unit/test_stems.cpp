// Separacion de pistas (fase 8): peticion al trabajador, lectura del resultado y
// colocacion de las partes en la linea temporal.
#include <cstdlib>
#include <fstream>

#include "engine/timeline/project.h"
#include "services/voice/voice_engine.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;
using json = nlohmann::json;

TEST(separar_peticion_y_resultado) {
    auto p = voice::makePaths("/datos/motor", "/app");
    json r = voice::makeSeparateRequest(p, "/tmp/in.wav", "/proy/Audio/Stems", "Cancion", false);
    CHECK(r["mode"] == "4" && r["input"] == "/tmp/in.wav" && r["out_dir"] == "/proy/Audio/Stems");
    CHECK(r["base_name"] == "Cancion" && r["device"] == "auto");
    CHECK(r["model_dir"].get<std::string>() == pathToUtf8(fs::path("/datos/motor") / "stems"));
    CHECK(voice::makeSeparateRequest(p, "a", "b", "", true)["mode"] == "2");
    CHECK(voice::makeSeparateRequest(p, "a", "b", "", true)["base_name"] == "Pista");

    std::vector<voice::StemFile> f;
    json ok = {{"stems",
                {{{"stem", "vocals"}, {"label", "Voz"}, {"path", "/s/a - Voz.wav"}, {"peak", 0.8}},
                 {{"stem", "drums"}, {"path", "/s/a - Bateria.wav"}}}}};
    CHECK(voice::parseStemFiles(ok, f));
    CHECK(f.size() == 2 && f[0].label == "Voz" && f[0].peak == 0.8 && f[1].label == "drums" && f[1].peak == 0.0);
    CHECK(!voice::parseStemFiles(json::object(), f));
    CHECK(!voice::parseStemFiles(json{{"stems", json::array()}}, f));
    CHECK(!voice::parseStemFiles(json{{"stems", {{{"stem", "vocals"}}}}}, f));
    CHECK(!voice::parseStemFiles(json{{"stems", {{{"stem", "vocals"}, {"path", ""}}}}}, f));
    CHECK(!voice::parseStemFiles(json{{"stems", "x"}}, f));

    CHECK(trackRoleFromString(voice::stemRoleKey("vocals")) == TrackRole::LeadVocal);
    CHECK(trackRoleFromString(voice::stemRoleKey("drums")) == TrackRole::Drums);
    CHECK(trackRoleFromString(voice::stemRoleKey("bass")) == TrackRole::Bass);
    CHECK(trackRoleFromString(voice::stemRoleKey("accompaniment")) == TrackRole::Instrumental);
    CHECK(trackRoleFromString(voice::stemRoleKey("other")) == TrackRole::Other);
}

TEST(separar_coloca_las_pistas_debajo) {
    Project p;
    p.sampleRate = 48000;
    edit::addTrack(p, "Base", TrackRole::Instrumental);
    auto& t = edit::addTrack(p, "Cancion", TrackRole::Instrumental);
    t.outputBus = "bus1";
    t.height = 120;
    edit::addEffect(t.inserts, FxType::Compressor);
    const std::string songId = t.id;
    edit::addTrack(p, "Final", TrackRole::Other);
    auto src = mediaFrom(sine(2, 96000, 48000, 220, 0.5f), "cancion.wav");
    const std::string cid = edit::addClip(p, songId, *src, 48000);
    Clip* c = p.findClip(cid);
    c->offset = 2000;
    c->length = 40000;
    c->gainDb = -2;
    c->fadeIn = 100;
    c->fadeOut = 50000;
    auto voz = mediaFrom(sine(2, 40000, 48000, 330, 0.5f), "cancion - Voz.wav");
    auto bat = mediaFrom(sine(2, 30000, 48000, 110, 0.5f), "cancion - Bateria.wav");  // mas corta
    std::vector<edit::StemToPlace> parts = {{voz.get(), "Cancion - Voz", TrackRole::LeadVocal},
                                            {bat.get(), "Cancion - Bateria", TrackRole::Drums}};
    auto placed = edit::addSeparatedStems(p, cid, parts, true);
    CHECK(placed.size() == 2);
    CHECK(p.tracks.size() == 5);
    CHECK(p.tracks[1].id == songId && p.tracks[2].id == placed[0].trackId && p.tracks[3].id == placed[1].trackId);
    CHECK(p.tracks[4].name == "Final");
    const Track& v = p.tracks[2];
    CHECK(v.name == "Cancion - Voz" && v.role == TrackRole::LeadVocal && v.color == trackRoleColor(TrackRole::LeadVocal));
    CHECK(v.outputBus == "bus1" && v.height == 120 && v.inserts.empty() && !v.mute);
    CHECK(v.clips.size() == 1 && v.clips[0].id == placed[0].clipId && v.clips[0].mediaId == voz->id);
    CHECK(v.clips[0].start == 48000 && v.clips[0].offset == 0 && v.clips[0].length == 40000);
    CHECK(v.clips[0].gainDb == -2 && v.clips[0].fadeIn == 100 && v.clips[0].fadeOut == 40000);
    CHECK(p.tracks[3].clips[0].length == 30000 && p.tracks[3].role == TrackRole::Drums);
    // Se silencia el clip original, no la pista.
    CHECK(p.findClip(cid)->muted && !p.tracks[1].mute);
    // Casos no validos: no cambian nada.
    CHECK(edit::addSeparatedStems(p, "nada", parts, true).empty());
    CHECK(edit::addSeparatedStems(p, cid, {}, true).empty());
    MediaItem empty;
    std::vector<edit::StemToPlace> bad = {{voz.get(), "a", TrackRole::Other}, {&empty, "b", TrackRole::Other}};
    CHECK(edit::addSeparatedStems(p, cid, bad, true).empty());
    CHECK(p.tracks.size() == 5);
}

TEST(separar_modelo_presente_por_tamano) {
    const fs::path root = fs::temp_directory_path() / ("surge_stems_" + std::to_string(std::rand()));
    auto p = voice::makePaths(root, "/app");
    CHECK(!voice::stemsModelPresent(p));
    fs::create_directories(voice::stemsModelDir(p));
    const fs::path f = voice::stemsModelDir(p) / voice::kStemsModelFile;
    { std::ofstream o(f, std::ios::binary); o << "corto"; }
    CHECK(!voice::stemsModelPresent(p));  // descarga a medias
    fs::resize_file(f, voice::kStemsModelBytes);
    CHECK(voice::stemsModelPresent(p));
    fs::remove_all(root);
}
