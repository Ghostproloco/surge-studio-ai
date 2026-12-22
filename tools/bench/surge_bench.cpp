// SURGE STUDIO AI - medidas de rendimiento (1.9).
// Mide de verdad, en el ordenador donde se ejecuta, el motor de mezcla en tiempo real (bloque a bloque, como
// la tarjeta de sonido), la exportacion, abrir y guardar proyectos grandes, las formas de onda y los
// medidores. Todo con audio sintetico generado aqui: no lee ni escribe audios del usuario.
//
//   surge_bench            tabla en Markdown
//   surge_bench --quick    version corta (para comprobar que funciona)
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "dsp/analysis/live_loudness.h"
#include "dsp/analysis/peak_cache.h"
#include "dsp/effects/fx_params.h"
#include "dsp/effects/fx_processor.h"
#include "engine/rendering/renderer.h"
#include "services/compose/compose.h"
#include "services/export/exporter.h"
#include "services/projects/project_io.h"
#include "services/smartedit/smart_edit.h"
#include "services/util/sysinfo.h"

using namespace surge;
using Clock = std::chrono::steady_clock;

namespace {

std::string cpuName() {
    std::FILE* f = std::fopen("/proc/cpuinfo", "r");
    if (!f) return {};
    char line[512];
    std::string out;
    while (std::fgets(line, sizeof line, f))
        if (std::strncmp(line, "model name", 10) == 0) {
            const char* c = std::strchr(line, ':');
            if (c) out = c + 2;
            while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) out.pop_back();
            break;
        }
    std::fclose(f);
    return out;
}

double msSince(Clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

// "Musica" sintetica: acordes de senos con envolvente, ruido filtrado y golpes, para que los compresores,
// las puertas y el de-esser trabajen como con audio real.
std::shared_ptr<AudioBuffer> musicLike(int channels, double seconds, int sr, unsigned seed) {
    auto b = std::make_shared<AudioBuffer>();
    const int64_t n = int64_t(seconds * sr);
    b->allocate(channels, n, sr);
    std::mt19937 rng(seed);
    std::normal_distribution<float> nd(0.0f, 1.0f);
    const double f[4] = {110.0 * (1 + seed % 3), 164.8, 220.0, 329.6};
    float lp = 0;
    for (int64_t i = 0; i < n; ++i) {
        const double t = double(i) / sr;
        const double beat = std::fmod(t, 0.5);
        double v = 0;
        for (double fr : f) v += 0.12 * std::sin(2 * 3.14159265358979 * fr * t);
        v *= 0.6 + 0.4 * std::sin(2 * 3.14159265358979 * 0.25 * t);
        lp += 0.2f * (nd(rng) - lp);
        v += 0.05 * lp + (beat < 0.03 ? 0.5 * std::exp(-beat * 120) * nd(rng) : 0.0);
        for (int c = 0; c < channels; ++c) b->channels[size_t(c)][size_t(i)] = float(v * (c ? 0.97 : 1.0));
    }
    return b;
}

struct Scenario {
    std::string name;
    int audioTracks = 16;
    int vocalTracks = 4;      // de las de audio, con cadena vocal y envios
    int satOversampled = 0;   // saturacion con sobremuestreo en tantas pistas
    int instrumentTracks = 0; // pistas de instrumento con partes de Composicion
    double songSeconds = 180;
};

struct Built {
    Project p;
    MediaPool pool;
};

void build(const Scenario& sc, Built& out) {
    Project& p = out.p;
    p.sampleRate = 48000;
    p.bpm = 120;
    std::vector<std::shared_ptr<MediaItem>> media;
    for (int m = 0; m < 4; ++m) {
        auto it = std::make_shared<MediaItem>();
        it->id = newId();
        it->name = "sintetico" + std::to_string(m) + ".wav";
        it->path = "/sintetico/" + it->name;
        it->buffer = musicLike(m % 2 ? 1 : 2, 30.0, 48000, unsigned(m + 1));
        it->info.ok = true;
        it->info.sampleRate = 48000;
        it->info.channels = it->buffer->numChannels();
        it->info.frames = it->buffer->frames;
        out.pool.add(it);
        media.push_back(it);
    }
    const std::string rev = edit::addBus(p, "Reverb");
    const std::string dly = edit::addBus(p, "Delay");
    edit::addEffect(p.findBus(rev)->inserts, FxType::Reverb);
    edit::addEffect(p.findBus(dly)->inserts, FxType::Delay);
    const int64_t song = int64_t(sc.songSeconds * 48000);
    for (int t = 0; t < sc.audioTracks; ++t) {
        const bool vocal = t < sc.vocalTracks;
        Track& tr = edit::addTrack(p, "Pista " + std::to_string(t + 1), vocal ? TrackRole::LeadVocal : TrackRole::Instrumental);
        const std::string tid = tr.id;
        if (vocal) {
            edit::addVocalChain(tr.inserts);
        } else {
            edit::addEffect(tr.inserts, FxType::Eq);
            edit::addEffect(tr.inserts, FxType::Compressor);
        }
        if (t < sc.satOversampled) {
            edit::addEffect(tr.inserts, FxType::Saturation);
            tr.inserts.back().params[fxp::SatOs] = 2;  // 4x
        }
        tr.pan = float((t % 5) - 2) * 0.3f;
        if (vocal) {
            edit::setSend(p, tid, rev, -14.0f, false);
            edit::setSend(p, tid, dly, -18.0f, false);
        }
        // Clips de 30 s seguidos con un pequeno hueco, el audio cambia por pista.
        for (int64_t at = int64_t(t % 3) * 24000; at < song; at += 30 * 48000 + 24000) {
            const std::string cid = edit::addClip(p, tid, *media[size_t(t % 4)], at);
            (void)cid;
        }
    }
    for (int k = 0; k < sc.instrumentTracks; ++k) {
        compose::Settings cs;
        cs.repeats = 4;
        compose::PartResult r;
        std::string err;
        std::string track;
        const auto kind = compose::PartKind(k % 4);
        for (int64_t at = 0; at < song; at += int64_t(p.samplesPerBar() * 16)) {
            compose::addPartToProject(p, kind, cs, at, track, "", r, err);
            track = r.trackId;
        }
    }
    edit::addEffect(p.masterInserts, FxType::Eq);
    edit::addEffect(p.masterInserts, FxType::Compressor);
    edit::addEffect(p.masterInserts, FxType::TpLimiter);
}

struct RtResult {
    double loadPct = 0, avgMs = 0, p99Ms = 0, maxMs = 0, deadlineMs = 0;
    int overruns = 0;
    size_t blocks = 0;
};

// Como la tarjeta: bloques de 'block' muestras, uno tras otro, con medidores (igual que la reproduccion).
RtResult realtime(const Built& b, int block, double seconds) {
    TrackSlots slots;
    auto g = buildRenderGraph(b.p, b.pool, slots);
    Renderer r;
    r.setSampleRate(48000);
    Meters meters;
    std::vector<float> L(static_cast<size_t>(block)), R(static_cast<size_t>(block));
    const int64_t total = int64_t(seconds * 48000);
    std::vector<double> times;
    times.reserve(size_t(total / block + 1));
    // Calentamiento (primer bloque, reservas de los efectos).
    for (int i = 0; i < 8; ++i) r.render(*g, 0, block, L.data(), R.data(), &meters);
    r.reset();
    const auto all0 = Clock::now();
    for (int64_t pos = 0; pos < total; pos += block) {
        const auto t0 = Clock::now();
        r.render(*g, pos, block, L.data(), R.data(), &meters);
        times.push_back(msSince(t0));
    }
    const double allMs = msSince(all0);
    RtResult out;
    out.blocks = times.size();
    out.deadlineMs = 1000.0 * block / 48000.0;
    out.loadPct = 100.0 * allMs / (seconds * 1000.0);
    double sum = 0;
    for (double t : times) {
        sum += t;
        if (t > out.deadlineMs) ++out.overruns;
    }
    out.avgMs = sum / double(times.size());
    std::vector<double> sorted = times;
    std::sort(sorted.begin(), sorted.end());
    out.p99Ms = sorted[std::min(sorted.size() - 1, size_t(double(sorted.size()) * 0.99))];
    out.maxMs = sorted.back();
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    const bool quick = argc > 1 && std::strcmp(argv[1], "--quick") == 0;
    const SystemInfo si = querySystemInfo();
    std::printf("# Medidas de rendimiento de SURGE STUDIO AI\n\n");
    const std::string cpu = cpuName();
    std::printf("Equipo: %s, %s, %d hilos, %.1f GB de RAM. Motor de mezcla en un solo hilo (como en la app).\n",
                si.os.c_str(), cpu.empty() ? "CPU sin nombre" : cpu.c_str(), si.cpuThreads, double(si.totalRamBytes) / 1073741824.0);
    std::printf("Audio sintetico generado por el programa, 48 kHz.%s\n\n", quick ? " Version corta (--quick)." : "");

    std::vector<Scenario> scs = {
        {"Mezcla tipica: 16 pistas (4 voces con cadena vocal y envios), 2 buses, master con limitador", 16, 4, 0, 0, 180},
        {"Grande: 48 pistas (12 voces), 8 saturaciones con sobremuestreo 4x, 2 buses", 48, 12, 8, 0, 180},
        {"Instrumentos: 8 pistas de audio + 8 de instrumento (Composicion: acordes, bajo, bateria, melodia)", 8, 2, 0, 8, 180},
    };
    if (quick)
        for (auto& s : scs) s.songSeconds = 20;

    std::printf("## Motor en tiempo real (bloque a bloque, con medidores)\n\n");
    std::printf("| Escenario | Bufer | Carga media | Bloque medio | p99 | Maximo | Limite del bloque | Bloques tarde |\n");
    std::printf("|---|---|---|---|---|---|---|---|\n");
    std::vector<Built> built(scs.size());
    for (size_t i = 0; i < scs.size(); ++i) {
        build(scs[i], built[i]);
        for (int block : {256, 1024}) {
            const RtResult r = realtime(built[i], block, quick ? 10.0 : 60.0);
            std::printf("| %s | %d | %.1f %% | %.3f ms | %.3f ms | %.3f ms | %.2f ms | %d de %zu |\n", scs[i].name.c_str(), block,
                        r.loadPct, r.avgMs, r.p99Ms, r.maxMs, r.deadlineMs, r.overruns, r.blocks);
            std::fflush(stdout);
        }
    }

    std::printf("\n## Coste de cada efecto (estereo, bloques de 256)\n\n| Efecto | %% de un hilo por instancia |\n|---|---|\n");
    {
        auto src = musicLike(2, 10.0, 48000, 3);
        struct E {
            FxType t;
            const char* name;
            int os;
        };
        const E effects[] = {{FxType::Eq, "EQ parametrico", -1},       {FxType::Compressor, "Compresor", -1},
                             {FxType::DeEsser, "De-esser", -1},       {FxType::Gate, "Puerta", -1},
                             {FxType::Reverb, "Reverb", -1},          {FxType::Delay, "Delay", -1},
                             {FxType::Saturation, "Saturacion", 0},   {FxType::Saturation, "Saturacion 2x", 1},
                             {FxType::Saturation, "Saturacion 4x", 2}, {FxType::Limiter, "Limitador", -1},
                             {FxType::TpLimiter, "Limitador true peak", -1}, {FxType::Tune, "Afinacion automatica", -1}};
        std::vector<float> L(static_cast<size_t>(256)), R(static_cast<size_t>(256));
        for (const E& e : effects) {
            auto fx = createFxProcessor(e.t, 48000);
            FxParams prm = fxDefaults(e.t);
            if (e.os >= 0) prm[fxp::SatOs] = float(e.os);
            FxContext ctx;
            const auto t0 = Clock::now();
            for (int64_t i = 0; i + 256 <= src->frames; i += 256) {
                std::memcpy(L.data(), src->channel(0) + i, 256 * sizeof(float));
                std::memcpy(R.data(), src->channel(1) + i, 256 * sizeof(float));
                fx->process(L.data(), R.data(), 256, prm, ctx);
            }
            std::printf("| %s | %.2f %% |\n", e.name, msSince(t0) / 100.0);
        }
    }

    std::printf("\n## Exportacion (render completo, sin medidores)\n\n");
    std::printf("| Escenario | Duracion | Tiempo | Veces mas rapido que el tiempo real |\n|---|---|---|---|\n");
    for (size_t i = 0; i < scs.size(); ++i) {
        TrackSlots slots;
        auto g = buildRenderGraph(built[i].p, built[i].pool, slots);
        const auto t0 = Clock::now();
        auto out = renderOffline(*g, 0, int64_t(scs[i].songSeconds * 48000));
        const double ms = msSince(t0);
        std::printf("| %s | %.0f s | %.2f s | %.1fx |\n", scs[i].name.substr(0, scs[i].name.find(':')).c_str(), scs[i].songSeconds,
                    ms / 1000.0, scs[i].songSeconds * 1000.0 / ms);
        std::fflush(stdout);
    }

    std::printf("\n## Proyectos, formas de onda y medidores\n\n| Operacion | Tiempo |\n|---|---|\n");
    {
        const Built& big = built[1];
        size_t clips = 0;
        for (const Track& t : big.p.tracks) clips += t.clips.size();
        const fs::path dir = fs::temp_directory_path() / "surge_bench";
        std::error_code ec;
        fs::create_directories(dir, ec);
        auto t0 = Clock::now();
        std::string json;
        for (int k = 0; k < 10; ++k) json = serializeProject(big.p, big.pool, dir);
        std::printf("| Guardar (serializar) un proyecto de %zu pistas y %zu clips (%.0f KB) | %.2f ms |\n", big.p.tracks.size(), clips,
                    double(json.size()) / 1024.0, msSince(t0) / 10);
        t0 = Clock::now();
        for (int k = 0; k < 10; ++k) {
            Project q;
            std::vector<MediaRef> media;
            std::string err;
            deserializeProject(json, dir, q, media, err);
        }
        std::printf("| Abrir (leer) ese proyecto, sin cargar audio | %.2f ms |\n", msSince(t0) / 10);
        fs::remove_all(dir, ec);
    }
    {
        auto buf = musicLike(2, quick ? 60.0 : 600.0, 48000, 7);
        const auto t0 = Clock::now();
        PeakCache pc(buf);
        std::printf("| Forma de onda (cache de picos) de %.0f min estereo | %.0f ms |\n", (quick ? 60.0 : 600.0) / 60.0, msSince(t0));
        const auto t1 = Clock::now();
        float mn, mx;
        for (int px = 0; px < 2000; ++px) pc.range(0, int64_t(px) * buf->frames / 2000, int64_t(px + 1) * buf->frames / 2000, mn, mx);
        std::printf("| Dibujar 2000 columnas de esa forma de onda (toda la cancion) | %.3f ms |\n", msSince(t1));
    }
    {
        auto buf = musicLike(2, 60.0, 48000, 9);
        LiveLoudness m;
        m.setSampleRate(48000);
        const auto t0 = Clock::now();
        for (int64_t i = 0; i < buf->frames; i += 512) {
            const int n = int(std::min<int64_t>(512, buf->frames - i));
            m.process(buf->channel(0) + i, buf->channel(1) + i, n);
        }
        std::printf("| Sonoridad y true peak en directo, 60 s estereo | %.0f ms (%.2f %% de un hilo) |\n", msSince(t0), msSince(t0) / 600.0);
    }
    {
        auto guide = musicLike(1, 60.0, 48000, 11);
        auto dub = musicLike(1, 60.0, 48000, 11);
        const auto t0 = Clock::now();
        auto r = smartedit::align(guide->channel(0), guide->frames, *dub, smartedit::AlignOptions{}, nullptr, nullptr);
        std::printf("| Alinear un doble de 60 s (Edicion inteligente) | %.0f ms |\n", msSince(t0));
    }
    std::printf("\nUn bloque \"tarde\" es el que tarda mas que el audio que produce: en la tarjeta seria un corte.\n"
                "Las medidas dependen del equipo; en otro ordenador hay que ejecutar surge_bench alli.\n");
    return 0;
}
