// SURGE STUDIO AI - instrumentales a peticion desde la consola.
//
//   surge_beat "trap oscuro a 140 en fa menor con campanas" salida.wav
//     --semilla N        otra idea con la misma peticion (1 por defecto)
//     --cambio "..."     pide un cambio sobre lo anterior (se puede repetir)
//     --propuestas N     escribe N ideas distintas: salida_1.wav, salida_2.wav... (tambien vale pedirlo: "tres ideas de trap")
//     --pistas CARPETA   ademas, cada pista por separado (con su mezcla)
//     --proyecto CARPETA guarda el proyecto para abrirlo en SURGE STUDIO AI
//     --frecuencia HZ    48000 por defecto
//     --bits 16|24|32    24 por defecto (32 = coma flotante)
//     --hilos N          hilos para medir las pistas (la mitad de los nucleos por defecto)
//     --sin-master       la mezcla sin el master
//     --para-ia CARPETA  lo que se le da a la IA de musica: la base entera y por grupos, y la peticion en ingles (pedido.json)
//     --juzga ARCHIVO    puntua lo que ha devuelto la IA para esta misma peticion (se puede repetir). Con --solo-plan, la base es
//                        el archivo de salida, que ya tiene que estar hecho
//     --solo-plan        no escribe audio: ensena que se ha entendido y la forma
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "engine/audio/media_decoder.h"
#include "engine/rendering/render_graph.h"
#include "json.hpp"
#include "services/beat/beat.h"
#include "services/export/exporter.h"
#include "services/music_ai/music_judge.h"
#include "services/music_ai/music_prompt.h"
#include "services/projects/project_io.h"
#include "services/util/paths.h"

#ifdef _WIN32
#include <windows.h>
// shellapi.h necesita windows.h antes
#include <shellapi.h>
#endif

using namespace surge;
using Clock = std::chrono::steady_clock;

namespace {

// En Windows los argumentos llegan en la pagina de codigos del sistema y se pierden las tildes: se leen en Unicode.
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

void showPlan(const beat::BeatPlan& p) {
    std::printf("  %s\n  Acordes: %s\n  Forma:", p.describe().c_str(), p.chordsText().c_str());
    for (const auto& s : p.sections) std::printf(" %s(%d)", s.name.c_str(), s.bars);
    std::printf("\n");
    for (const auto& x : p.parts) {
        size_t n = 0;
        for (const auto& v : x.notes) n += v.size();
        std::printf("    %-34s %5zu notas\n", x.name.c_str(), n);
    }
}

// La cola que reserva el motor es el peor caso (unos diez segundos): se deja solo lo que se oye.
void trimTail(AudioBuffer& b, int64_t keepFrom) {
    int64_t last = keepFrom;
    for (const auto& ch : b.channels)
        for (int64_t i = b.frames - 1; i > last; --i)
            if (std::fabs(ch[size_t(i)]) > 2.5e-4f) last = i;
    const int64_t fade = b.sampleRate / 5, end = std::min(b.frames, last + fade);
    for (auto& ch : b.channels) {
        ch.resize(size_t(end));
        for (int64_t i = std::max<int64_t>(0, end - fade); i < end; ++i) ch[size_t(i)] *= float(end - 1 - i) / float(fade);
    }
    b.frames = end;
}

bool writeRange(const Project& p, const std::filesystem::path& path, WavFormat fmt, double& seconds, LevelReport& levels) {
    const auto t0 = Clock::now();
    TrackSlots slots;
    MediaPool pool;
    const auto graph = buildRenderGraph(p, pool, slots);
    const auto mix = renderOffline(*graph, 0, p.contentEnd() + graph->tailFrames);
    seconds = secondsSince(t0);
    std::string error = "no hay memoria suficiente";
    if (mix) {
        trimTail(*mix, p.contentEnd() / 2);
        levels = measureLevels(*mix);
        WavWriteOptions w;
        w.format = fmt;
        if (writeWav(path, *mix, w, error)) return true;
    }
    std::fprintf(stderr, "No se pudo escribir %s: %s\n", path.string().c_str(), error.c_str());
    return false;
}

bool saveTo(const Project& p, const std::string& folder) {
    const std::filesystem::path dir = pathFromUtf8(folder);
    std::filesystem::create_directories(dir);
    std::string err;
    MediaPool pool;
    if (saveProjectFile(dir / "instrumental.surge", p, pool, err)) return true;
    std::fprintf(stderr, "No se pudo guardar el proyecto: %s\n", err.c_str());
    return false;
}

std::string safeName(std::string s) {
    for (char& c : s)
        if (c == '/' || c == '\\' || c == ':' || (unsigned char)c < 32) c = '-';
    return s;
}

// Solo esa familia de instrumentos, sin el master: la mezcla de los grupos suma la cancion.
Project onlyStem(const beat::BeatBuild& b, musicai::Stem stem) {
    Project one = b.project;
    if (stem == musicai::Stem::All) return one;
    one.masterInserts.clear();
    for (Track& t : one.tracks) {
        t.solo = false;
        for (const auto& [key, id] : one.beat.tracks)
            for (int k = 0; k < int(beat::Part::Count); ++k)
                if (id == t.id && key == beat::partKey(beat::Part(k))) t.solo = musicai::inStem(beat::Part(k), stem);
    }
    return one;
}

bool forAi(const beat::BeatBuild& b, const std::string& folder) {
    const std::filesystem::path dir = pathFromUtf8(folder);
    std::filesystem::create_directories(dir);
    nlohmann::json j = {{"bpm", b.plan.bpm}, {"key", musicai::keyName(b.plan)}, {"meter", musicai::meter(b.plan)}, {"seconds", b.plan.seconds()}, {"tags", musicai::tags(b.plan)}};
    for (int k = 0; k < int(musicai::Stem::Count); ++k) {
        const auto stem = musicai::Stem(k);
        if (!musicai::hasStem(b.plan, stem)) continue;
        const Project one = onlyStem(b, stem);
        double s = 0;
        LevelReport l;
        if (!writeRange(one, dir / (std::string(musicai::stemKey(stem)) + ".wav"), WavFormat::Float32, s, l)) return false;
        j["caption"][musicai::stemKey(stem)] = musicai::caption(b.plan, stem);
    }
    std::string err;
    return writeFileAtomic(dir / "pedido.json", j.dump(1), err);
}

// Lo que ha hecho la IA, contra la base.
bool judgeAll(const std::vector<std::string>& judged, const std::filesystem::path& base_, const beat::BeatPlan& plan) {
    for (const std::string& f : judged) {
        std::string error;
        const auto base = decodeMedia(base_, 48000, error), heard = decodeMedia(pathFromUtf8(f), 48000, error);
        if (!base || !heard) {
            std::fprintf(stderr, "No se puede leer %s: %s\n", f.c_str(), error.c_str());
            return false;
        }
        const musicai::Verdict v = musicai::judge(*heard, *base, plan);
        std::printf("  %3d puntos · %s · tempo %.2f · golpes %.2f · acordes %.2f · tarde %+.0f ms · callada %.1f s · agudos %+.1f dB ·", v.score, pathToUtf8(pathFromUtf8(f).filename()).c_str(), v.beat,
                    v.rhythm, v.chords, v.lateMs, v.silence, v.highsDb);
        for (const std::string& n : v.notes) std::printf(" %s;", n.c_str());
        std::printf("\n");
    }
    return true;
}

int usage() {
    std::fprintf(stderr,
                 "Uso: surge_beat \"trap oscuro a 140 en fa menor con campanas\" salida.wav [--semilla N] [--cambio \"...\"]\n"
                 "     [--propuestas N] [--pistas CARPETA] [--proyecto CARPETA] [--frecuencia HZ] [--bits 16|24|32]\n"
                 "     [--hilos N] [--sin-master] [--solo-plan] [--para-ia CARPETA] [--juzga ARCHIVO]\n");
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args = arguments(argc, argv);
    std::string text, out, stems, projectDir, ai;
    std::vector<std::string> judged;
    std::vector<std::string> changes;
    uint32_t seed = 1;
    int count = 0;  // 0: las que pida la frase
    bool planOnly = false;
    beat::BuildOptions o;
    WavFormat fmt = WavFormat::Pcm24;
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& a = args[i];
        auto value = [&]() -> const char* { return i + 1 < args.size() ? args[++i].c_str() : ""; };
        if (a == "--semilla") seed = uint32_t(std::strtoul(value(), nullptr, 10));
        else if (a == "--cambio") changes.push_back(value());
        else if (a == "--propuestas") count = std::clamp(std::atoi(value()), 1, 16);
        else if (a == "--pistas") stems = value();
        else if (a == "--proyecto") projectDir = value();
        else if (a == "--para-ia") ai = value();
        else if (a == "--juzga") judged.push_back(value());
        else if (a == "--frecuencia") o.sampleRate = std::atoi(value());
        else if (a == "--bits") {
            const int b = std::atoi(value());
            fmt = b == 16 ? WavFormat::Pcm16 : (b == 32 ? WavFormat::Float32 : WavFormat::Pcm24);
        } else if (a == "--hilos") o.threads = std::atoi(value());
        else if (a == "--sin-master") o.master = false;
        else if (a == "--solo-plan") planOnly = true;
        else if (a.rfind("--", 0) == 0) return usage();
        else if (text.empty()) text = a;
        else out = a;
    }
    if (text.empty() || (out.empty() && !planOnly)) return usage();

    beat::ParsedRequest q = beat::parseRequest(text, nullptr, seed);
    std::printf("«%s»\n%s\n", text.c_str(), q.summary().c_str());
    if (q.kind == beat::RequestKind::Nothing) return 1;
    for (const std::string& c : changes) {
        const beat::BeatRequest before = beat::compose(q.request).request;
        q = beat::parseRequest(c, &before, seed + 17);
        std::printf("«%s»\n%s\n", c.c_str(), q.summary().c_str());
    }
    if (count == 0) count = q.count;
    const std::vector<beat::BeatRequest> ideas = count > 1 ? beat::proposals(q.request, count) : std::vector<beat::BeatRequest>{q.request};
    for (size_t k = 0; k < ideas.size(); ++k) {
        if (planOnly) {
            const beat::BeatPlan plan = beat::compose(ideas[k]);
            showPlan(plan);
            if (!judgeAll(judged, pathFromUtf8(out), plan)) return 1;
            if (projectDir.empty()) continue;
            beat::BuildOptions quick = o;
            quick.balance = quick.master = false;
            const beat::BeatBuild b = beat::build(ideas[k], quick);
            if (!b.ok || !saveTo(b.project, projectDir)) return 1;
            continue;
        }
        const auto t0 = Clock::now();
        const beat::BeatBuild b = beat::build(ideas[k], o);
        if (!b.ok) {
            std::fprintf(stderr, "%s\n", b.error.c_str());
            return 1;
        }
        const double made = secondsSince(t0);
        showPlan(b.plan);
        for (const std::string& n : b.notes) std::printf("  %s\n", n.c_str());
        std::filesystem::path path = pathFromUtf8(out);
        if (ideas.size() > 1) path.replace_filename(path.stem().string() + "_" + std::to_string(k + 1) + path.extension().string());
        double rendered = 0;
        LevelReport l;
        if (!writeRange(b.project, path, fmt, rendered, l)) return 1;
        std::printf("  Creada en %.1f s y exportada en %.1f s (%.0f s de música) · %.1f LUFS · pico real %.2f dBTP\n  %s\n", made, rendered, b.plan.seconds(), l.integratedLufs, l.truePeakDb, path.string().c_str());
        if (!stems.empty()) {
            std::filesystem::create_directories(pathFromUtf8(stems));
            for (size_t t = 0; t < b.project.tracks.size(); ++t) {
                Project one = b.project;
                one.masterInserts.clear();
                for (size_t j = 0; j < one.tracks.size(); ++j) one.tracks[j].solo = j == t;
                double s = 0;
                LevelReport lv;
                const std::string num = (t < 9 ? "0" : "") + std::to_string(t + 1) + " ";
                if (!writeRange(one, pathFromUtf8(stems) / pathFromUtf8(num + safeName(one.tracks[t].name) + ".wav"), fmt, s, lv)) return 1;
            }
        }
        if (!projectDir.empty() && !saveTo(b.project, projectDir)) return 1;
        if (!ai.empty() && !forAi(b, ai)) return 1;
        if (!judgeAll(judged, path, b.plan)) return 1;
    }
    return 0;
}
