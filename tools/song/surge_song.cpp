// SURGE STUDIO AI - canciones cantadas desde la consola: de una letra y un estilo a la instrumental, la melodía con su
// letra y la petición para que la cante una voz entrenada.
//
//   surge_song letra.txt "trap triste con piano" CARPETA
//     Escribe en CARPETA: cancion.surge (el proyecto), melodia.mid, cantar.json (la orden «sing» del trabajador) y
//     escucha.wav (la instrumental con la melodía tocada por un instrumento).
//     --semilla N          otra canción con la misma letra (1 por defecto)
//     --voz grave|media|aguda     registro de la voz que la va a cantar (media por defecto)
//     --rango 98,139,233   lo mismo con sus notas grave, media y aguda en Hz
//     --modelo ARCHIVO     voz entrenada (.surgevoice o .pth) que irá en cantar.json; su permiso tiene que estar en regla
//     --perfil ARCHIVO     cómo canta quien la va a cantar, en JSON: su manera (el «manner» del manifiesto de su voz) o solo su ritmo («flow»)
//     --sin-ritmo          con el ritmo del estilo, aunque se sepa el suyo
//     --base CARPETA       modelos del motor de voz          --guia CARPETA   voz guía
//     --otra v1-2=7        otra melodía para esa línea (se puede repetir); el número es su semilla
//     --lineas v1-2,c1-1   cantar.json solo con esas líneas
//     --propuestas N       N canciones distintas, cada una en su subcarpeta
//     --leer               solo enseña cómo se lee la letra: partes, sílabas y acentos
//     --solo-plan          sin audio: proyecto, .mid y .json
//     --voces              coloca las voces ya cantadas que haya en CARPETA/voces (las que escribe la orden «sing» con ese
//                          cantar.json), con sus efectos y su nivel, y escribe cantada.wav en lugar de escucha.wav
//     --hilos N            hilos para la mezcla de la instrumental
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "engine/audio/media_decoder.h"
#include "engine/rendering/render_graph.h"
#include "services/export/exporter.h"
#include "services/midi/smf.h"
#include "services/projects/project_io.h"
#include "services/song/song.h"
#include "services/song/song_internal.h"
#include "services/util/paths.h"

#ifdef _WIN32
#include <windows.h>
// shellapi.h necesita windows.h antes
#include <shellapi.h>
#endif

using namespace surge;
using Clock = std::chrono::steady_clock;

namespace {

// En Windows los argumentos llegan en la página de códigos del sistema y se pierden las tildes: se leen en Unicode.
std::vector<std::string> arguments(int argc, char** argv) {
#ifdef _WIN32
    int n = 0;
    std::vector<std::string> v;
    if (wchar_t** w = CommandLineToArgvW(GetCommandLineW(), &n)) {
        for (int i = 0; i < n; ++i) v.push_back(pathToUtf8(std::filesystem::path(w[i])));
        LocalFree(w);
        SetConsoleOutputCP(CP_UTF8);
        return v;
    }
#endif
    return {argv, argv + argc};
}

double secondsSince(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

std::vector<std::string> split(const std::string& s, char at) {
    std::vector<std::string> v(1);
    for (char c : s) {
        if (c == at) v.emplace_back();
        else v.back() += c;
    }
    return v;
}

void showLyrics(const song::Lyrics& l) {
    for (const song::LyricSection& s : l.sections) {
        std::printf("[%s]%s\n", s.title.c_str(), s.proposed ? "  (propuesta)" : "");
        for (const song::Line& x : s.lines) std::printf("  %c %2d  %s\n", x.scheme, x.metric, song::spelled(x).c_str());
    }
}

void showNotices(const std::vector<song::Notice>& v) {
    for (const song::Notice& n : v) {
        std::printf("  Aviso: %s\n", n.text.c_str());
        if (n.fix.empty()) continue;
        for (const std::string& row : split(n.fix, '\n')) std::printf("         %s\n", row.c_str());
    }
}

void showSong(const song::Song& s) {
    const song::SongStats m = song::measure(s);
    std::printf("«%s» · %s\n  Forma:", s.title.c_str(), s.describe().c_str());
    for (const song::SongSection& x : s.sections) std::printf(" %s(%d)", x.name.c_str(), x.bars);
    std::printf("\n  Voces:");
    for (const song::VoicePart& p : s.parts) std::printf(" %s(%zu)", p.name.c_str(), p.lines.size());
    std::printf("\n  Voz de %s a %s · %.1f sílabas por segundo (la línea más rápida, %.1f) · acentos en parte fuerte %.0f %% · notas del acorde %.0f %%\n", midiNoteName(m.low).c_str(),
                midiNoteName(m.high).c_str(), m.rateMean, m.rateMax, m.stressStrong, m.chordStrong);
    if (!s.request.singer.flow.known()) return;
    const song::FlowGap g = song::flowGap(s, s.request.singer.flow);
    std::printf("  Escrita con el ritmo %s: queda a %.2f del suyo (0: igual; 1: nada que ver). Sitios del compás %.2f · acentos %.2f · huecos %.2f · entradas %.2f · tresillos %.2f\n",
                song::hasFlow(s.request) ? "de quien la canta" : "del estilo", g.mean(), g.places, g.leans, g.gaps, g.starts, g.triplets);
}

bool writeText(const std::filesystem::path& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f << text;
    if (f.good()) return true;
    std::fprintf(stderr, "No se pudo escribir %s. Comprueba que hay sitio y permiso.\n", pathToUtf8(path).c_str());
    return false;
}

struct Options {
    std::filesystem::path dir;
    voice::VoiceCard card;
    std::string baseDir, guideDir;
    std::vector<std::string> lines;
    bool audio = true, voices = false;
    beat::BuildOptions build;
};

// Las voces que ha dejado el cantante, a sus pistas.
bool addVoices(Project& p, MediaPool& pool, const song::SingJob& job, std::string& error) {
    song::Song s;
    if (!song::currentSong(p, s)) {
        error = "El proyecto no tiene ninguna canción.";
        return false;
    }
    std::vector<song::SungFile> files;
    for (const song::SingOutput& o : job.outputs) {
        const std::filesystem::path path = std::filesystem::absolute(pathFromUtf8(o.path));
        if (!std::filesystem::exists(path)) {
            std::printf("  Falta %s: esa voz no se pone.\n", pathToUtf8(path.filename()).c_str());
            continue;
        }
        auto item = std::make_shared<MediaItem>();
        item->buffer = decodeMedia(path, p.sampleRate, error, nullptr, &item->info);
        if (!item->buffer) return false;
        item->id = newId();
        item->path = pathToUtf8(path);
        item->name = pathToUtf8(path.filename());
        pool.add(item);
        files.push_back({o.part, item});
    }
    song::PlaceResult r;
    if (!song::placeVoices(p, s, job, files, song::planVoices(s, files, song::musicLoudness(p, pool)), r, error)) return false;
    for (const std::string& n : r.notes) std::printf("  %s\n", n.c_str());
    // La canción entera, a su nivel final.
    const MasterPlan plan = song::planSongMaster(p, pool);
    if (!plan.ok) {
        error = plan.error;
        return false;
    }
    std::printf("  Máster: la mezcla con la voz mide %.1f LUFS y queda a %.1f; el limitador baja %.1f dB como mucho.\n", plan.before.lufs, plan.lufsAfter, -plan.maxGrDb);
    return song::setSongMaster(p, plan);
}

bool make(const song::Song& s, const Options& o, const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    showSong(s);
    const auto t0 = Clock::now();
    beat::BuildOptions bo = o.build;
    if (!o.audio) bo.balance = bo.master = false;
    beat::BeatBuild b = beat::build(s.beat, bo);
    if (!b.ok) {
        std::fprintf(stderr, "%s\n", b.error.c_str());
        return false;
    }
    const song::Clash clash = song::countClashes(s, b.plan);
    std::printf("  Instrumental: %s · notas largas que chocan con ella: %d · melodía encima de la voz: %d notas\n", b.plan.describe().c_str(), clash.semitones, clash.leadOver);
    Project p = b.project;
    p.name = s.title;
    song::ApplyResult r;
    std::string error;
    if (!song::apply(p, s, {}, r, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return false;
    }
    if (!smf::writeFile(pathToUtf8(dir / "melodia.mid"), smf::exportFromProject(p, {r.trackId}), error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return false;
    }
    song::SingOptions so;
    so.outDir = pathToUtf8(dir / "voces");
    so.baseDir = o.baseDir;
    so.guideDir = o.guideDir;
    so.lines = o.lines;
    song::SingJob job;
    voice::VoiceCard card = o.card;
    const bool noVoice = card.path.empty();
    if (noVoice) card.path = "sin-voz", card.rights = {"own", "", "", "", "", true};
    if (!song::makeSingJob(s, card, so, job, error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return false;
    }
    if (noVoice) {
        job.request["model"] = "";
        std::printf("  cantar.json va sin voz: elige una con --modelo para poder cantarla.\n");
    }
    std::filesystem::create_directories(dir / "voces", ec);
    if (!writeText(dir / "cantar.json", job.request.dump(1))) return false;
    MediaPool pool;
    if (o.voices && !addVoices(p, pool, job, error)) {
        std::fprintf(stderr, "No se pudieron poner las voces: %s\n", error.c_str());
        return false;
    }
    if (!saveProjectFile(dir / "cancion.surge", p, pool, error)) {
        std::fprintf(stderr, "No se pudo guardar el proyecto: %s\n", error.c_str());
        return false;
    }
    if (o.audio) {
        TrackSlots slots;
        const auto graph = buildRenderGraph(p, pool, slots);
        const auto mix = renderOffline(*graph, 0, p.contentEnd() + graph->tailFrames);
        const char* const name = o.voices ? "cantada.wav" : "escucha.wav";
        error = "no hay memoria suficiente";
        if (!mix || !writeWav(dir / name, *mix, {}, error)) {
            std::fprintf(stderr, "No se pudo escribir %s: %s\n", name, error.c_str());
            return false;
        }
        const LevelReport l = measureLevels(*mix);
        std::printf("  %.1f LUFS · pico real %.2f dBTP\n", l.integratedLufs, l.truePeakDb);
    }
    std::printf("  Hecha en %.1f s. %s\n", secondsSince(t0), pathToUtf8(dir).c_str());
    return true;
}

int usage() {
    std::fprintf(stderr,
                 "Uso: surge_song letra.txt \"trap triste con piano\" CARPETA [--semilla N] [--voz grave|media|aguda] [--rango 98,139,233]\n"
                 "     [--modelo VOZ] [--perfil ARCHIVO] [--sin-ritmo] [--base CARPETA] [--guia CARPETA] [--otra v1-2=7] [--lineas v1-2,c1-1] [--propuestas N]\n"
                 "     [--leer] [--solo-plan] [--voces] [--hilos N]\n");
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args = arguments(argc, argv);
    std::vector<std::string> plain, others;
    Options o;
    voice::VoiceRange range;
    nlohmann::json manner;
    uint32_t seed = 1;
    int count = 1;
    bool onlyRead = false, flow = true;
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& a = args[i];
        const auto value = [&]() -> std::string { return i + 1 < args.size() ? args[++i] : std::string(); };
        if (a == "--semilla") seed = uint32_t(std::strtoul(value().c_str(), nullptr, 10));
        else if (a == "--voz") range = voice::rangeForRegister(value());
        else if (a == "--rango") {
            const std::vector<std::string> v = split(value(), ',');
            if (v.size() == 3) range = {std::atof(v[0].c_str()), std::atof(v[1].c_str()), std::atof(v[2].c_str())};
            if (!range.known()) return usage();
        } else if (a == "--perfil" || a == "--manera") {
            const std::string path = value();
            std::ifstream f(pathFromUtf8(path), std::ios::binary);
            manner = nlohmann::json::parse(f, nullptr, false);
            if (manner.is_object() && manner.contains("lines")) manner = {{"flow", manner}};
            if (const voice::SingerHabits h = voice::habitsFrom(manner); !h.known() && !h.flow.known()) {
                std::fprintf(stderr, "%s no es un perfil de canto. Tiene que ser el JSON de «manner» o el de «flow».\n", path.c_str());
                return 1;
            }
        } else if (a == "--sin-ritmo") flow = false;
        else if (a == "--modelo") o.card = voice::loadCard(pathFromUtf8(value()));
        else if (a == "--base") o.baseDir = value();
        else if (a == "--guia") o.guideDir = value();
        else if (a == "--otra") others.push_back(value());
        else if (a == "--lineas") o.lines = split(value(), ',');
        else if (a == "--propuestas") count = std::clamp(std::atoi(value().c_str()), 1, 16);
        else if (a == "--leer") onlyRead = true;
        else if (a == "--solo-plan") o.audio = false;
        else if (a == "--voces") o.voices = true;
        else if (a == "--hilos") o.build.threads = std::atoi(value().c_str());
        else if (a.rfind("--", 0) == 0) return usage();
        else plain.push_back(a);
    }
    if (plain.empty() || (!onlyRead && plain.size() != 3)) return usage();
    std::ifstream in(pathFromUtf8(plain[0]), std::ios::binary);
    if (!in) {
        std::fprintf(stderr, "No se pudo abrir %s. Comprueba el nombre del archivo.\n", plain[0].c_str());
        return 1;
    }
    const std::string text = song::decodeLyricsFile(std::string(std::istreambuf_iterator<char>(in), {}));
    if (onlyRead) {
        const song::Lyrics l = song::readLyrics(text);
        if (!l.ok()) {
            std::fprintf(stderr, "%s\n", l.error.c_str());
            return 1;
        }
        showLyrics(l);
        showNotices(l.notices);
        return 0;
    }
    std::string said;
    song::SongRequest r = song::requestFrom(text, plain[1], seed, &said);
    if (!range.known() && !o.card.path.empty()) range = o.card.range();
    if (manner.is_object()) o.card.info["manner"] = manner;
    r.singer = voice::habitsFrom(o.card.manner());
    r.ownFlow = r.ownFlow && flow;
    if (range.known()) r.voice = range;   // si no, lo que diga el estilo («con voz de mujer») o un registro medio
    std::printf("%s\n", said.c_str());
    const std::vector<song::SongRequest> ideas = count > 1 ? song::proposals(r, count) : std::vector<song::SongRequest>{r};
    for (size_t k = 0; k < ideas.size(); ++k) {
        song::Song s = song::compose(ideas[k]);
        if (!s.ok) {
            std::fprintf(stderr, "%s\n", s.error.c_str());
            return 1;
        }
        for (const std::string& x : others) {
            const std::vector<std::string> v = split(x, '=');
            if (!song::rewriteLine(s, v[0], v.size() > 1 ? uint32_t(std::strtoul(v[1].c_str(), nullptr, 10)) : 2u)) {
                std::fprintf(stderr, "No hay ninguna línea «%s» en la canción.\n", v[0].c_str());
                return 1;
            }
        }
        if (k == 0) showNotices(s.notices);
        std::filesystem::path dir = pathFromUtf8(plain[2]);
        if (ideas.size() > 1) dir /= std::to_string(k + 1);
        if (!make(s, o, dir)) return 1;
    }
    return 0;
}
