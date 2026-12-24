// La IA de música, por el lado de C++: cómo se le pide, cómo se instala (con un lanzador de procesos simulado), cómo se juzga lo que devuelve y cómo
// convive en el proyecto con las pistas de SURGE. La red tiene sus propias pruebas en ai/worker/tests/test_music.py.
#include <numbers>
#include <cmath>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#include "dsp/analysis/loudness.h"
#include "services/beat/beat.h"
#include "services/beat/beat_internal.h"
#include "services/music_ai/music_engine.h"
#include "services/music_ai/music_judge.h"
#include "services/music_ai/music_prompt.h"
#include "services/projects/project_io.h"
#include "services/stretch/clip_render.h"
#include "services/util/gpu_detect.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;
using json = nlohmann::json;
using beat::BeatPlan;
using musicai::Stem;

namespace {

BeatPlan planOf(const std::string& phrase, uint32_t seed = 3) { return beat::compose(beat::parseRequest(phrase, nullptr, seed).request); }
bool holds(const std::string& text, const std::string& what) { return text.find(what) != std::string::npos; }

// Una base de mentira: un golpe en cada tiempo y un acorde que cambia cada compás. 'shift': segundos que llega tarde; 'up': semitonos.
AudioBuffer fake(const BeatPlan& p, double seconds, double shift = 0, int up = 0, double tempo = 1, uint32_t seed = 1) {
    AudioBuffer b;
    b.allocate(2, int64_t(seconds * 48000), 48000);
    const double beat = 60.0 / p.bpm / tempo;
    const int chords[4][3] = {{57, 60, 64}, {53, 57, 60}, {48, 52, 55}, {55, 59, 62}};
    uint32_t r = seed;
    for (int64_t i = 0; i < b.frames; ++i) {
        const double t = double(i) / 48000 - shift, in = std::fmod(std::max(0.0, t), beat);
        const int bar = int(std::max(0.0, t) / (beat * 4)) % 4;
        r = r * 1664525u + 1013904223u;
        const double noise = double(int32_t(r)) / 2147483648.0;
        double v = t < 0 ? 0 : 0.5 * std::exp(-in * 40) * noise + 0.4 * std::exp(-in * 18) * std::sin(2 * std::numbers::pi * 60 * in);
        for (int n : chords[bar]) v += 0.07 * std::sin(2 * std::numbers::pi * 440 * std::pow(2.0, (n + up - 69) / 12.0) * t);
        b.channels[0][size_t(i)] = b.channels[1][size_t(i)] = float(v);
    }
    return b;
}

}  // namespace

TEST(ia_musica_pide_lo_que_suena) {
    const BeatPlan p = planOf("trap oscuro a 140 en fa menor con campanas");
    const std::string c = musicai::caption(p);
    CHECK(holds(c, "trap instrumental"));
    CHECK(holds(c, "ark and moody"));
    CHECK(holds(c, "bell"));
    CHECK(holds(c, "808"));
    CHECK(holds(c, "no vocals"));
    CHECK(musicai::keyName(p) == "F minor");
    CHECK(musicai::meter(p) == "4");
    CHECK(c[0] >= 'A' && c[0] <= 'Z');
    // Lo que se quita no se pide.
    CHECK(!holds(musicai::caption(planOf("trap oscuro sin batería")), "hi-hats"));
    CHECK(holds(musicai::caption(planOf("trap oscuro sin batería")), "no drums"));
    CHECK(musicai::meter(planOf("corrido tumbado")) == std::to_string(planOf("corrido tumbado").num));
}

TEST(ia_musica_pide_en_ingles_todos_los_generos) {
    // La red aprendió en inglés: ni una palabra en español, ni un instrumento sin nombre, en ningún género.
    for (int g = 0; g < int(beat::Genre::Count); ++g)
        for (uint32_t seed = 1; seed <= 12; ++seed) {
            beat::BeatRequest r;
            r.genre = beat::Genre(g);
            r.seeds = beat::BeatSeeds::from(seed);
            const BeatPlan p = beat::compose(r);
            const std::string c = musicai::caption(p);
            CHECK(c.size() > 80);
            CHECK(c.size() < 700);   // le caben 256 palabras
            for (unsigned char ch : c) CHECK(ch < 128);
            CHECK(!holds(c, "  "));
            CHECK(!holds(c, ", ,"));
            if (musicai::hasStem(p, Stem::Music)) CHECK(holds(c, " melody") || holds(c, " chords") || holds(c, " arpeggio") || holds(c, "pad"));
            CHECK(holds(musicai::tags(p), "[Instrumental]"));
        }
}

TEST(ia_musica_etiqueta_las_partes) {
    const std::string t = musicai::tags(planOf("reggaetón de 2 minutos y medio"));
    CHECK(t.rfind("[Intro]", 0) == 0);
    CHECK(holds(t, "[Chorus]"));
    CHECK(holds(t, "[Verse 1]"));
    CHECK(holds(t, "[Verse 2]"));
    CHECK(holds(t, "[Outro]"));
}

TEST(ia_musica_cada_parte_en_su_familia) {
    for (int k = 0; k < int(beat::Part::Count); ++k) {
        const beat::Part p = beat::Part(k);
        int in = 0;
        for (const Stem s : {Stem::Drums, Stem::Bass, Stem::Music}) in += musicai::inStem(p, s);
        CHECK(in == (p == beat::Part::Fx || p == beat::Part::Ambience ? 0 : 1));   // los efectos no se vuelven a tocar
        CHECK(musicai::inStem(p, Stem::All));
    }
    const BeatPlan p = planOf("trap oscuro");
    CHECK(holds(musicai::caption(p, Stem::Drums), "isolated drums"));
    CHECK(!holds(musicai::caption(p, Stem::Drums), "808 bass"));
    CHECK(!holds(musicai::caption(p, Stem::Music), "hi-hats"));
}

TEST(ia_musica_juzga_el_tempo_y_los_acordes) {
    const BeatPlan p = planOf("trap a 120 en la menor");
    const AudioBuffer base = fake(p, 16);
    const auto same = musicai::judge(base, base, p);
    CHECK(same.score >= 99);
    CHECK(same.chords > 0.99);
    // Con otros golpes de ruido encima, sigue siendo ella.
    CHECK(musicai::judge(fake(p, 16, 0, 0, 1, 77), base, p).score >= 95);
    // A otro tempo no vale: es lo que más pesa.
    const auto fast = musicai::judge(fake(p, 16, 0, 0, 1.07), base, p);
    CHECK(fast.beat < 0.6);
    CHECK(fast.score < 60);
    // Otros acordes.
    const auto other = musicai::judge(fake(p, 16, 0, 3), base, p);
    CHECK(other.beat > 0.9);
    CHECK(other.chords < 0.5);
    CHECK(other.score < same.score - 15);
    // Un pelín tarde: se dice cuánto, y no se castiga como ir a otro tempo.
    const auto late = musicai::judge(fake(p, 16, 0.021), base, p);
    CHECK_NEAR(late.lateMs, 21, 4);
    CHECK(late.score > 80);
}

TEST(ia_musica_oye_silencios_y_saturacion) {
    const BeatPlan p = planOf("trap a 120 en la menor");
    const AudioBuffer base = fake(p, 16);
    AudioBuffer hole = base;
    for (auto& ch : hole.channels) std::fill(ch.begin() + 48000 * 5, ch.begin() + 48000 * 9, 0.0f);
    const auto quiet = musicai::judge(hole, base, p);
    CHECK_NEAR(quiet.silence, 4, 0.2);
    CHECK(quiet.score < musicai::judge(base, base, p).score - 25);
    AudioBuffer loud = base;
    for (auto& ch : loud.channels)
        for (float& x : ch) x = std::clamp(x * 20, -1.0f, 1.0f);
    CHECK(musicai::judge(loud, base, p).clipped);
    CHECK(!musicai::judge(base, base, p).clipped);
    // Sin nada que oír no se rompe.
    CHECK(musicai::judge(AudioBuffer(), base, p).score == 0);
}

TEST(ia_musica_iguala_el_nivel) {
    const BeatPlan p = planOf("trap a 120");
    const AudioBuffer base = fake(p, 8);
    AudioBuffer soft = base;
    for (auto& ch : soft.channels)
        for (float& x : ch) x *= 0.1f;
    musicai::matchLevel(soft, base, 0.0);
    CHECK_NEAR(integratedLoudness(soft), integratedLoudness(base), 0.3);
    for (auto& ch : soft.channels) ch[1000] = 9.0f;   // un pico enorme: manda el techo
    musicai::matchLevel(soft, base, -1.0);
    CHECK(soft.peakAbs() <= std::pow(10.0f, -1.0f / 20) + 1e-4f);
}

TEST(ia_musica_un_bucle_no_salta_al_repetirse) {
    // Dos vueltas que no son iguales, como las toca la red: una senoide cuya nota no cabe entera en la vuelta.
    const int64_t n = 48000;
    AudioBuffer laps = *sine(2, 2 * n, 48000, 220.37, 0.5f);
    const std::vector<float> before = laps.channels[0];
    musicai::loopOnce(laps, n);
    CHECK(laps.frames == n && int64_t(laps.channels[0].size()) == n);
    const std::vector<float>& x = laps.channels[0];
    const float most = 0.5f * 2 * 3.1416f * 220.37f / 48000 * 1.05f;   // lo que cambia esa nota de una muestra a la siguiente
    CHECK(std::fabs(x[0] - x[size_t(n - 1)]) < most);                    // el final enlaza con el principio
    for (size_t i = 1; i < x.size(); ++i) CHECK(std::fabs(x[i] - x[i - 1]) < most * 1.6f);
    CHECK(x[100] == before[size_t(n + 100)] && x[size_t(n - 100)] == before[size_t(n - 100)]);
    CHECK(musicai::lapsFor(13.7) == 2 && musicai::lapsFor(3) == 2 && musicai::lapsFor(2) == 3 && musicai::lapsFor(1.2) == 5);   // la red no baja de cinco segundos
    CHECK(musicai::loopTwice(*sine(2, 1000, 48000, 440, 0.5f), 3)->frames == 3000);
    const auto twice = musicai::loopTwice(*sine(1, 1000, 48000, 440, 0.5f));
    CHECK(twice->frames == 2000 && twice->channels.size() == 2 && twice->channels[1][5] == twice->channels[0][1005]);
}

TEST(ia_musica_la_peticion_al_motor) {
    const fs::path dir = tempDir("ia_peticion");
    const voice::Paths paths = musicai::makePaths(dir / "MusicEngine", dir / "app");
    CHECK(paths.worker == dir / "app" / "ai_worker" / "music_worker.py");
    CHECK(paths.who == "motor de música");
    const BeatPlan p = planOf("trap a 140 en fa menor");
    musicai::Order o = musicai::orderFor(p);
    o.seeds = {5, 0xFFFFFFFFu};
    o.base = "/x/base.wav";
    o.strength = 0.8;
    o.follow = true;
    json j = musicai::makeRequest(paths, o, dir / "sale", "salida");
    CHECK(j["bpm"] == 140.0);
    CHECK(j["key"] == "F minor");
    CHECK(j["seeds"].size() == 2);
    CHECK(j["seeds"][1] == 0x7FFFFFFF);   // la red no admite negativos
    CHECK(j["base"]["follow"] == true);
    CHECK(!j.contains("part"));
    CHECK_NEAR(j["seconds"].get<double>(), p.seconds(), 1e-9);
    o.from = 3, o.to = 9;
    CHECK(!musicai::makeRequest(paths, o, dir / "sale", "salida").contains("part"));   // sin la que hay no hay trozo que rehacer
    o.old = "/x/ia.wav";
    j = musicai::makeRequest(paths, o, dir / "sale", "salida");
    CHECK(j["part"]["to"] == 9.0);
    std::vector<musicai::Made> made;
    CHECK(musicai::parseMade({{"files", {{{"path", "a.wav"}, {"seed", 5}}}}}, made) && made.size() == 1 && made[0].seed == 5);
    CHECK(!musicai::parseMade({{"files", json::array()}}, made));
    CHECK(!musicai::parseMade({{"files", {{{"seed", 5}}}}}, made));
    // Más música o más versiones, más tiempo; con tarjeta, menos.
    musicai::Order longer = o;
    longer.seconds *= 2;
    CHECK(musicai::estimate(longer, false, 0) > musicai::estimate(o, false, 0));
    CHECK(musicai::estimate(o, true, 0) < musicai::estimate(o, false, 0) / 3);
}

namespace {

void write(const fs::path& p, const std::string& text) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream(p, std::ios::binary) << text;
}

// Un ordenador de mentira: crea el entorno, "instala" y "baja" la red.
struct Computer {
    voice::Paths p;
    std::vector<std::vector<std::string>> calls;
    std::string failAt;   // la orden que falla
    explicit Computer(const std::string& name) {
        const fs::path dir = tempDir(name);
        p = musicai::makePaths(dir / "MusicEngine", dir / "app");
        for (const char* f : {"music_worker.py", "requirements-music.txt", "requirements-music-torch.txt", "requirements-music-cuda.txt"}) write(dir / "app" / "ai_worker" / f, std::string(f) + " v1");
    }
    void download(const std::string& model) {
        json marks = json::object();
        std::ifstream in(p.base / "comprobado.json");
        if (in) marks = json::parse(in, nullptr, false);
        std::vector<std::string> files = {"text/model.safetensors", "text/tokenizer.json", "sound.safetensors", "silence.pt", "normal.safetensors"};
        if (model == "large") files = {"text/model.safetensors", "text/tokenizer.json", "sound.safetensors", "silence.pt", "large-1.safetensors", "large-2.safetensors", "large-words.safetensors", "large-tokenizer.safetensors", "large-detokenizer.safetensors"};
        if (model == "planner") files = {"planner/model.safetensors", "planner/tokenizer.json"};
        for (const std::string& f : files) write(p.base / f, "peso"), marks[f] = "4:123";
        write(p.base / "comprobado.json", marks.dump());
    }
    voice::ProcessRunner run() {
        return [this](const std::vector<std::string>& a, const std::function<void(const std::string&)>& out, const std::atomic<bool>*, int& code, int) {
            calls.push_back(a);
            const auto is = [&](const std::string& s) { return std::find(a.begin(), a.end(), s) != a.end(); };
            code = 0;
            if (!failAt.empty() && std::any_of(a.begin(), a.end(), [&](const std::string& x) { return x.find(failAt) != std::string::npos; })) {
                out(R"({"event": "error", "message": "No ha salido"})");
                code = 1;
            } else if (is("venv")) {
                write(voice::envPython(p), "python");
            } else if (is("get")) {
                std::ifstream f(pathFromUtf8(a.back()));
                download(json::parse(f)["model"]);
                out(R"x({"event": "progress", "stage": "Bajando la IA de música (1.0 de 6.3 GB)", "value": 0.5, "left": 600})x");
                out(R"({"event": "result"})");
            } else if (is("check")) {
                out(R"({"event": "result", "torch": "2.16.0", "python": "3.13.1", "device": "cuda", "gpu": "GeForce RTX 3060", "vram": 12.0})");
            }
            return true;
        };
    }
};

const voice::PythonFound kPython{true, {"python3.13"}, "3.13", "", {}};

}  // namespace

TEST(ia_musica_se_instala_aparte) {
    Computer pc("ia_instalar");
    CHECK(!musicai::readState(pc.p).installed);
    std::vector<std::string> said;
    std::vector<double> at;
    std::string error;
    CHECK(musicai::install(pc.p, kPython, pc.run(), {"normal", "planner"}, [&](int, const std::string& t, double f, const std::string&) { said.push_back(t), at.push_back(f); }, nullptr, error));
    CHECK(error.empty());
    CHECK(std::is_sorted(at.begin(), at.end()));
    CHECK(at.back() == 1.0);
    CHECK(std::any_of(said.begin(), said.end(), [](const std::string& s) { return holds(s, "quedan unos 10 min"); }));
    // PyTorch como siempre; lo demás, solo lo que está en la lista con su huella.
    int alone = 0;
    for (const auto& a : pc.calls)
        for (const std::string& x : a) alone += x == "--no-deps";
    CHECK(alone == 1);
    const musicai::State s = musicai::readState(pc.p);
    CHECK(s.installed && !s.outdated);
    CHECK(s.device == "cuda" && s.gpu == "GeForce RTX 3060");
    CHECK(s.has("normal") && s.has("planner") && !s.has("large"));   // la que toca y la que compone
    CHECK(musicai::bestModel(s) == "normal");
    // La grande se baja aparte, y con 12 GB de tarjeta es la que se usa.
    CHECK(musicai::addModel(pc.p, pc.run(), "large", nullptr, nullptr, error));
    CHECK(musicai::bestModel(musicai::readState(pc.p)) == "large");
    // Con otra lista de paquetes hay que actualizar; la red ya bajada vale.
    write(pc.p.requirements, "otra lista");
    CHECK(musicai::readState(pc.p).outdated);
    CHECK(musicai::readState(pc.p).has("normal"));
    // Un archivo que falta o está a medias no cuenta.
    write(pc.p.base / "normal.safetensors", "pe");
    CHECK(!musicai::readState(pc.p).has("normal"));
    CHECK(voice::uninstallEngine(pc.p, error));
    std::error_code ec;
    CHECK(!fs::exists(pc.p.root, ec));
}

// En un PC sin Python: se trae uno y se sigue, sin pedir nada.
TEST(ia_musica_se_instala_sin_python) {
    Computer pc("ia_sin_python");
    voice::PythonFound none;
    none.error = "No se encontró Python en este equipo.";
    std::string error;
    CHECK(!musicai::install(pc.p, none, pc.run(), {"normal"}, nullptr, nullptr, error) && error == none.error);
    int brought = 0;
    none.fetch = [&](const voice::LineSink& line, const std::atomic<bool>*, std::string&, fs::path& exe) {
        ++brought;
        if (line) line("Trayendo Python 3.13.17: 50 %");
        exe = pc.p.root / "python.exe";
        return true;
    };
    std::vector<std::string> lines;
    error.clear();
    CHECK(musicai::install(pc.p, none, pc.run(), {"normal"}, [&](int, const std::string&, double, const std::string& l) { lines.push_back(l); }, nullptr, error) && error.empty());
    CHECK(brought == 1 && musicai::readState(pc.p).installed);
    CHECK(std::any_of(lines.begin(), lines.end(), [](const std::string& l) { return holds(l, "Trayendo Python"); }));
}

TEST(tarjetas_nvidia_que_ya_no_valen) {
    for (const char* n : {"NVIDIA GeForce GTX 470", "NVIDIA GeForce GTX 750 Ti", "NVIDIA GeForce GTX 1060 6GB", "GeForce GTX1050", "NVIDIA GeForce GT 1030", "NVIDIA GeForce GT 710", "NVIDIA GeForce MX150", "NVIDIA GeForce MX350", "NVIDIA GeForce 940MX", "NVIDIA TITAN Xp",
                          "NVIDIA TITAN V", "Quadro P2000", "Quadro M1200", "NVIDIA Tesla K80"}) {
        if (!tooOldForCuda(n)) std::printf("  %s\n", n);
        CHECK(tooOldForCuda(n));
    }
    for (const char* n : {"NVIDIA GeForce GTX 1650", "NVIDIA GeForce GTX 1660 Ti", "NVIDIA GeForce RTX 2060", "NVIDIA GeForce RTX 3060", "NVIDIA GeForce RTX 4070 Laptop GPU", "NVIDIA GeForce RTX 5090", "NVIDIA TITAN RTX", "NVIDIA GeForce MX450", "Quadro RTX 4000", "NVIDIA RTX A2000",
                          "Quadro T1000", "NVIDIA T600", "Tesla T4", "NVIDIA H100", "", "una tarjeta"}) {
        if (tooOldForCuda(n)) std::printf("  %s\n", n);
        CHECK(!tooOldForCuda(n));
    }
}

TEST(ia_musica_si_falla_no_queda_a_medias) {
    for (const char* step : {"venv", "requirements-music-torch.txt", "requirements-music.txt", "get", "check"}) {
        Computer pc("ia_falla");
        pc.failAt = step;
        std::string error;
        CHECK(!musicai::install(pc.p, kPython, pc.run(), {"normal"}, nullptr, nullptr, error));
        CHECK(!error.empty());
        CHECK(!musicai::readState(pc.p).installed);
    }
    Computer pc("ia_sin_python");
    std::string error;
    CHECK(!musicai::install(pc.p, {false, {}, "", "No se encontró Python en este equipo.", {}}, pc.run(), {"normal"}, nullptr, nullptr, error));
    CHECK(holds(error, "Python"));
    CHECK(pc.calls.empty());
}

// ---- En el proyecto ----

namespace {

struct Placed {
    Project p;
    MediaPool pool;
    beat::BeatBuild build;
};
beat::BeatBuild quick(const beat::BeatRequest& r) {
    beat::BuildOptions o;
    o.balance = o.master = false;
    return beat::build(r, o);
}
Placed placed(const std::string& phrase) {
    Placed x;
    x.build = quick(beat::parseRequest(phrase, nullptr, 3).request);
    beat::ApplyResult r;
    std::string error;
    CHECK(beat::apply(x.p, x.build, {}, r, error));
    return x;
}
beat::AiAudio audioFor(Placed& x, const std::string& part = "ia") {
    const auto m = mediaFrom(sine(2, int64_t(x.build.plan.seconds() * 48000) + 48000, 48000, 220, 0.3f), "ia.wav");
    x.pool.add(m);
    return {m->id, "IA · Instrumental", part, m->buffer->frames};
}
int sounding(const Project& p, bool ai) {
    int n = 0;
    for (const auto& [part, id] : p.beat.tracks)
        if (const Track* const t = p.findTrack(id); t && beat::isAiPart(part) == ai) n += !t->mute;
    return n;
}

}  // namespace

TEST(ia_musica_convive_con_las_pistas) {
    Placed x = placed("trap a 140 en fa menor");
    const size_t before = x.p.tracks.size();
    // Una que la persona ya había callado.
    const std::string own = x.p.beat.tracks[2].second;
    x.p.findTrack(own)->mute = true;
    const Project was = x.p;
    std::string error;
    CHECK(!beat::hasAi(x.p));
    CHECK(beat::putAi(x.p, {audioFor(x)}, error));
    CHECK(x.p.tracks.size() == before + 1);
    CHECK(beat::hasAi(x.p) && beat::aiSounds(x.p) && !beat::aiOld(x.p));
    CHECK(sounding(x.p, false) == 0 && sounding(x.p, true) == 1);
    const Track& t = x.p.tracks[0];   // delante de las suyas
    CHECK(t.name == "IA · Instrumental" && t.clips.size() == 1 && t.clips[0].start == x.p.beat.start);
    CHECK(double(t.clips[0].length) > x.build.plan.bars() * x.p.samplesPerBar() + 40000);   // con su cola...
    CHECK(!beat::formChanged(x.p));                                                          // ...que no cuenta como otra parte
    beat::BeatRequest now;
    CHECK(beat::currentRequest(x.p, now) && !now.heldForm && beat::compose(now).bars() == x.build.plan.bars());
    // Volver a las de SURGE: suenan todas menos la que estaba callada.
    beat::soundAi(x.p, false);
    CHECK(sounding(x.p, true) == 0 && sounding(x.p, false) == int(before) - 1);
    CHECK(x.p.findTrack(own)->mute);
    beat::soundAi(x.p, true);
    CHECK(sounding(x.p, false) == 0);
    // Quitarla deja la canción como estaba.
    beat::removeAi(x.p);
    CHECK(x.p.tracks.size() == before);
    CHECK(x.p.beat == was.beat);
    for (size_t k = 0; k < before; ++k) CHECK(x.p.tracks[k].mute == was.tracks[k].mute);
    // Sin instrumental no hay a qué ponérsela.
    Project empty;
    CHECK(!beat::putAi(empty, {audioFor(x)}, error) && !error.empty());
}

TEST(ia_musica_un_bucle_dura_sus_compases) {
    Placed x = placed("trap a 140, bucle de 4 compases");
    std::string error;
    CHECK(beat::putAi(x.p, {audioFor(x)}, error));
    CHECK_NEAR(double(x.p.tracks[0].clips[0].length), 4 * x.p.samplesPerBar(), 1.0);
}

TEST(ia_musica_otra_version_hereda_lo_retocado) {
    Placed x = placed("trap a 140");
    std::string error;
    CHECK(beat::putAi(x.p, {audioFor(x)}, error));
    x.p.tracks[0].volumeDb = -3.5f;
    const std::string id = x.p.tracks[0].id;
    const size_t n = x.p.tracks.size();
    CHECK(beat::putAi(x.p, {audioFor(x)}, error));
    CHECK(x.p.tracks.size() == n);
    CHECK(x.p.tracks[0].id == id && x.p.tracks[0].volumeDb == -3.5f);
    CHECK(sounding(x.p, false) == 0);
}

TEST(ia_musica_baja_cuando_canta_la_voz) {
    Placed x = placed("trap a 140 en fa menor");
    Track voice;
    voice.id = newId();
    voice.name = "Voz";
    voice.role = TrackRole::LeadVocal;
    x.p.tracks.push_back(voice);
    Effect duck;
    duck.id = newId();
    duck.type = FxType::Compressor;
    duck.params = fxDefaults(FxType::Compressor);
    duck.sidechain = voice.id;
    CHECK(!x.p.beat.busIds.empty());
    x.p.findBus(x.p.beat.busIds.back())->inserts.push_back(duck);
    std::string error;
    CHECK(beat::putAi(x.p, {audioFor(x)}, error));
    int heard = 0;
    for (const Effect& e : x.p.tracks[0].inserts) heard += e.sidechain == voice.id && e.id != duck.id;
    CHECK(heard == 1);
    CHECK(beat::putAi(x.p, {audioFor(x)}, error));   // otra versión: el mismo, no dos
    CHECK(x.p.tracks[0].inserts.size() == 1);
}

TEST(ia_musica_solo_a_piano) {
    const beat::BeatPlan p = beat::compose(beat::parseRequest("una balada triste solo a piano", nullptr, 3).request);
    const std::string c = musicai::caption(p, musicai::Stem::All);
    CHECK(c.find("solo ") != std::string::npos && c.find("piano") != std::string::npos);
    CHECK(c.find("no drums") != std::string::npos && c.find("no bass") != std::string::npos);
    CHECK(!musicai::hasStem(p, musicai::Stem::Drums) && !musicai::hasStem(p, musicai::Stem::Bass) && musicai::hasStem(p, musicai::Stem::Music));
}

TEST(ia_musica_por_familias) {
    Placed x = placed("trap a 140 en fa menor");
    std::string error;
    CHECK(beat::putAi(x.p, {audioFor(x, "ia_bateria")}, error));
    for (const auto& [part, id] : x.p.beat.tracks) {
        const bool drums = part == "bombo" || part == "caja" || part == "charles" || part == "percusion";
        if (!beat::isAiPart(part)) CHECK(x.p.findTrack(id)->mute == drums);   // el bajo y la melodía siguen siendo los de SURGE
    }
}

TEST(ia_musica_un_cambio_la_deja_de_antes) {
    Placed x = placed("trap a 140 en fa menor");
    std::string error;
    beat::ApplyResult r;
    CHECK(beat::putAi(x.p, {audioFor(x)}, error));
    beat::BeatRequest now;
    CHECK(beat::currentRequest(x.p, now));
    // «Cambia solo la melodía»: suenan las notas nuevas y la de la IA se queda, callada, por si se deshace o se pide otra.
    const beat::BeatRequest next = beat::parseRequest("cambia solo la melodía", &now, 9).request;
    beat::ApplyOptions o;
    o.only = beat::changedParts(now, next);
    CHECK(!o.only.empty());
    CHECK(beat::apply(x.p, quick(next), o, r, error));
    CHECK(beat::hasAi(x.p) && !beat::aiSounds(x.p) && beat::aiOld(x.p));
    CHECK(sounding(x.p, false) == int(x.build.plan.parts.size()));
    CHECK(beat::isAiPart(x.p.beat.tracks[0].first));
    // Otra instrumental entera: la de la IA se va, y ninguna pista se queda callada.
    CHECK(beat::putAi(x.p, {audioFor(x)}, error));
    CHECK(beat::apply(x.p, quick(beat::parseRequest("reggaetón a 95", nullptr, 4).request), {}, r, error));
    CHECK(!beat::hasAi(x.p) && x.p.beat.aiRecipe.empty() && x.p.beat.hushed.empty());
    for (const Track& t : x.p.tracks) CHECK(!t.mute);
}

TEST(ia_musica_con_el_tempo_y_el_tono) {
    Placed x = placed("trap a 140 en fa menor");
    std::string error;
    CHECK(beat::putAi(x.p, {audioFor(x)}, error));
    Project faster = x.p;
    CHECK(beat::retime(faster, 150));
    CHECK(beat::aiSounds(faster) && !beat::aiOld(faster));   // el audio se estira con la canción
    Project higher = x.p;
    CHECK(beat::rekey(higher, 7, 2));
    CHECK(!beat::aiSounds(higher) && beat::aiOld(higher));   // sin su audio a mano no puede cambiar de tono: vuelven las notas
    CHECK(sounding(higher, false) == int(x.build.plan.parts.size()));
}

// Si a la IA le sale en otro tono, el de la cancion es ese mientras suene ella. Al volver a la de SURGE, a otra version o al quitarla, el de siempre.
TEST(ia_musica_que_sale_en_otro_tono) {
    Placed x = placed("trap a 140 en fa menor");
    std::string error;
    Project& p = x.p;
    CHECK(p.key == "Fm");
    const beat::AiAudio one = audioFor(x), two = audioFor(x);
    CHECK(beat::putAi(p, {one}, error, {"Am", true}) && p.key == "Am" && beat::aiSounds(p));
    beat::soundAi(p, false);
    CHECK(p.key == "Fm");
    beat::soundAi(p, true);
    CHECK(p.key == "Am");
    // Se guarda y se abre igual.
    const fs::path f = tempDir("ia_otro_tono") / "cancion.surge";
    Project back;
    std::vector<MediaRef> media;
    CHECK(saveProjectFile(f, p, x.pool, error) && loadProjectFile(f, back, media, error) && back.beat.aiKey == "Am" && back.beat.aiOwn && back.beat == p.beat && back.key == "Am");
    CHECK(beat::rekey(p, 7, 2, 2, &x.pool) && p.key == "Bm" && beat::aiSounds(p));   // un tono arriba, cada una desde el suyo
    beat::soundAi(p, false);
    CHECK(p.key == "Gm");
    beat::soundAi(p, true);
    CHECK(beat::putAi(p, {two}, error) && p.key == "Gm" && p.beat.aiKey.empty() && !p.beat.aiOwn);   // otra versión, en el tono pedido y con las notas de SURGE
    CHECK(beat::putAi(p, {one}, error, {"Am", true}) && p.key == "Am");
    beat::removeAi(p);
    CHECK(p.key == "Gm" && p.beat.aiKey.empty());
    // Un tono puesto a mano no se toca.
    CHECK(beat::putAi(p, {one}, error, {"Am", true}));
    p.key = "C";
    beat::soundAi(p, false);
    CHECK(p.key == "C");
}

// Con su audio a mano, el audio de la IA sube y baja con la cancion, y sigue siendo la version de ahora.
TEST(ia_musica_cambia_de_tono_con_la_cancion) {
    Placed x = placed("trap a 140 en fa menor");
    const beat::AiAudio audio = audioFor(x);
    std::string error;
    CHECK(beat::putAi(x.p, {audio}, error));
    const auto clip = [](const Project& p) { return p.findTrack(p.beat.tracks.front().second)->clips.front(); };
    const Clip was = clip(x.p);
    const auto up = [&](Project& p, int key, int by) { return beat::rekey(p, key, 2, by, &x.pool) && beat::aiSounds(p) && !beat::aiOld(p); };
    Project p = x.p;
    CHECK(up(p, 7, 2) && clip(p).stretch.semitones == 2);
    CHECK(clip(p).start == was.start && clip(p).length == was.length && clip(p).stretch.sourceFrames == audio.frames && clip(p).mediaId != was.mediaId);
    CHECK(sounding(p, false) == sounding(x.p, false));   // debajo siguen calladas las mismas
    CHECK(up(p, 0, 5) && clip(p).stretch.semitones == -5);   // 7 arriba es lo mismo que 5 abajo, y se estropea menos
    CHECK(up(p, 5, 5) && clip(p).mediaId == was.mediaId);    // de vuelta en su tono, el original
    CHECK(up(p, 5, 12) && clip(p).mediaId == was.mediaId);   // una octava es el mismo tono
    // El tempo y el tono a la vez, en cualquier orden.
    CHECK(beat::retime(p, 150) && stretch::scaleAudio(p, x.pool, 140.0 / 150) == 0 && up(p, 4, -1));
    CHECK(clip(p).stretch.semitones == -1 && std::fabs(clip(p).stretch.ratio - 140.0 / 150) < 1e-9);
    // De menor a mayor no hay manera: vuelven los instrumentos.
    Project major = x.p;
    CHECK(beat::rekey(major, 5, 1, 0, &x.pool) && !beat::aiSounds(major) && beat::aiOld(major) && clip(major).mediaId == was.mediaId);
    // Y una que ya no era la de ahora no se vuelve a dar por buena.
    Project old = x.p;
    old.beat.aiRecipe = beat::requestToText(beat::parseRequest("trap a 141 en fa menor", nullptr, 3).request);
    CHECK(beat::aiOld(old) && beat::rekey(old, 7, 2, 2, &x.pool) && beat::aiOld(old) && !beat::aiSounds(old));
}

TEST(ia_musica_las_versiones_van_por_el_mismo_sitio) {
    // La de la IA dura unos segundos más. Al cambiar de una a otra se guardaba la fracción: a los dos minutos, la canción saltaba tres segundos.
    AudioBuffer base, ia;
    base.sampleRate = 48000, base.frames = 48000 * 150;
    ia.sampleRate = 44100, ia.frames = 44100 * 154;
    const double at = musicai::samePlace(120.0 / 150, base, ia);
    CHECK(std::abs(at * 154 - 120) < 1e-6);
    CHECK(std::abs(musicai::samePlace(at, ia, base) * 150 - 120) < 1e-6);
    CHECK(musicai::samePlace(1.0, ia, base) == 1.0);   // en la cola que solo tiene la IA: al final
    CHECK(musicai::samePlace(0.5, AudioBuffer(), ia) == 0.0);
}

TEST(ia_musica_se_guarda_con_la_cancion) {
    Placed x = placed("trap a 140 en fa menor");
    std::string error;
    CHECK(beat::putAi(x.p, {audioFor(x)}, error));
    const fs::path f = tempDir("ia_guardar") / "cancion.surge";
    CHECK(saveProjectFile(f, x.p, x.pool, error));
    Project back;
    std::vector<MediaRef> media;
    CHECK(loadProjectFile(f, back, media, error));
    CHECK(back.beat == x.p.beat);
    CHECK(beat::aiSounds(back) && !beat::aiOld(back));
    beat::soundAi(back, false);
    CHECK(sounding(back, false) == int(x.build.plan.parts.size()));
}
