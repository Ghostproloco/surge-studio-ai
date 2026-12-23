// Exportar por trozos: lo mismo que de una vez, sin guardar la mezcla, y sin dejar restos si se para a medias.
#include <cmath>
#include <cstring>

#include "dsp/analysis/loudness.h"
#include "engine/rendering/render_graph.h"
#include "services/export/exporter.h"
#include "services/export/ready.h"
#include "services/export/flac_writer.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

namespace {

std::shared_ptr<AudioBuffer> noise(int channels, int64_t frames, int sr, uint32_t r, float amp = 0.8f) {
    auto b = std::make_shared<AudioBuffer>();
    b->allocate(channels, frames, sr);
    for (auto& ch : b->channels)
        for (float& x : ch) x = amp * (float((r = r * 1664525u + 1013904223u) >> 16) / 32768.0f - 1.0f);
    return b;
}

std::string bytesOf(const fs::path& f) {
    std::string s, err;
    readFileToString(f, s, err);
    return s;
}

// Una pista con reverberación y compresor (los dos tienen memoria) y una batería sintetizada.
struct Song {
    Project p;
    MediaPool pool;
    Song() {
        const auto m = mediaFrom(noise(2, 48000 * 2, 48000, 5), "ruido.wav");
        pool.add(m);
        Track& t = edit::addTrack(p, "voz", TrackRole::LeadVocal);
        edit::addClip(p, t.id, *m, 0);
        for (FxType type : {FxType::Compressor, FxType::Reverb}) edit::addEffect(p.tracks[0].inserts, type);
        edit::addEffect(p.masterInserts, FxType::Limiter);
    }
    std::unique_ptr<RenderGraph> graph() const {
        TrackSlots slots;
        return buildRenderGraph(p, pool, slots);
    }
};

}  // namespace

TEST(true_peak_por_tramos_es_el_mismo) {
    const auto b = noise(2, 9001, 48000, 3);
    // Referencia: cada punto intermedio calculado a mano.
    double c[3][2 * kTpHalf];
    truePeakCoeffs(c);
    double want = 0;
    for (const auto& ch : b->channels)
        for (int64_t i = 0; i < b->frames; ++i) {
            want = std::max(want, double(std::fabs(ch[size_t(i)])));
            for (auto& row : c) {
                double s = 0;
                for (int k = 0; k < 2 * kTpHalf; ++k) {
                    const int64_t at = i + k - (kTpHalf - 1);
                    if (at >= 0 && at < b->frames) s += row[k] * double(ch[size_t(at)]);
                }
                want = std::max(want, std::fabs(s));
            }
        }
    const double once = truePeak4x(*b);
    CHECK_NEAR(once, linToDb(want), 1e-4);
    for (int64_t step : {int64_t(1), int64_t(7), int64_t(256), int64_t(4097)}) {
        TruePeakMeter m(2);
        for (int64_t pos = 0; pos < b->frames; pos += step) {
            const float* ch[2] = {b->channel(0) + pos, b->channel(1) + pos};
            m.process(ch, std::min(step, b->frames - pos));
        }
        CHECK((m.finish()) == (once));
    }
}

TEST(medidas_por_tramos_son_las_mismas) {
    const auto b = noise(2, 48000 * 3 + 17, 48000, 11, 0.3f);
    const LevelReport once = measureLevels(*b);
    LevelMeter m(48000, 2);
    for (int64_t pos = 0; pos < b->frames; pos += 1000) {
        const float* ch[2] = {b->channel(0) + pos, b->channel(1) + pos};
        m.process(ch, std::min<int64_t>(1000, b->frames - pos));
    }
    const LevelReport parts = m.finish();
    CHECK((parts.samplePeakDb) == (once.samplePeakDb));
    CHECK((parts.truePeakDb) == (once.truePeakDb));
    CHECK_NEAR(parts.rmsDb, once.rmsDb, 1e-9);
    CHECK_NEAR(parts.integratedLufs, once.integratedLufs, 1e-9);
    CHECK(once.integratedLufs > -30 && once.integratedLufs < -5);
    // Un valor imposible se cuenta y no estropea lo demás.
    b->channels[1][500] = NAN;
    const LevelReport bad = measureLevels(*b);
    CHECK(bad.hasNonFinite && bad.samplePeakDb > -12 && bad.truePeakDb < -199);
    CHECK(measureLevels(AudioBuffer{}).silent);
}

TEST(la_misma_mezcla_dos_veces_sale_igual) {
    // Con el mismo grafo: la segunda no puede empezar con la reverberación de la primera.
    const Song s;
    const auto g = s.graph();
    const auto a = renderOffline(*g, 0, 48000), b = renderOffline(*g, 0, 48000);
    CHECK(a && b);
    if (!a || !b) return;
    float diff = 0;
    for (size_t c = 0; c < 2; ++c)
        for (size_t i = 0; i < 48000; ++i) diff = std::max(diff, std::fabs(a->channels[c][i] - b->channels[c][i]));
    CHECK((diff) == (0.0f));
}

TEST(exportar_a_pasos_escribe_lo_mismo) {
    const Song s;
    const fs::path dir = tempDir("export_pasos");
    for (int kind = 0; kind < 4; ++kind) {
        ExportRequest req;
        req.end = s.p.contentEnd();
        req.flac = kind == 1;
        req.normalize = kind >= 2;
        req.normalizeTargetDb = -2;
        if (kind == 3) req.sampleRate = 44100;
        req.wav.format = kind == 0 ? WavFormat::Pcm16 : WavFormat::Pcm24;
        const std::string ext = req.flac ? ".flac" : ".wav", n = std::to_string(kind);
        req.path = dir / ("una" + n + ext);
        const auto g1 = s.graph();
        const ExportResult once = exportMix(*g1, req);
        CHECK(once.ok && once.verify.allOk());
        if (!once.verify.allOk()) std::printf("    %d: %s %s\n", kind, once.error.c_str(), once.verify.detail.c_str());
        if (req.normalize) CHECK_NEAR(once.levels.samplePeakDb, -2, 0.02);
        // Sin guardar la mezcla entre pasada y pasada: se calcula otra vez y sale exactamente la misma.
        req.path = dir / ("pasos" + n + ext);
        req.keepMix = false;
        const auto g2 = s.graph();
        MixExport x(*g2, req);
        double last = 0;
        int steps = 0;
        bool back = false;
        while (x.step()) {
            back = back || x.fraction() < last;
            last = x.fraction();
            ++steps;
        }
        CHECK(!back && steps > 40 && x.fraction() == 1);
        CHECK(x.result().ok && x.result().verify.allOk());
        const std::string a = bytesOf(dir / ("una" + n + ext)), b = bytesOf(req.path);
        CHECK(!a.empty() && a == b);
    }
}

TEST(exportar_no_acaba_con_segundos_de_silencio) {
    // Un golpe corto en una muestra larga que suena entera: la cola se calcula por lo alto, y el archivo acababa con diez segundos mudos.
    Project p;
    MediaPool pool;
    const auto shot = std::make_shared<AudioBuffer>();
    shot->allocate(1, 48000 * 3, 48000);
    for (int64_t i = 0; i < 48000; ++i) shot->channels[0][size_t(i)] = 0.5f * std::sin(float(i) * 0.05f) * (1 - float(i) / 48000);
    const auto m = mediaFrom(shot, "golpe.wav");
    pool.add(m);
    Track& t = edit::addInstrumentTrack(p, "golpe", InstrumentType::Sampler);
    t.instrument.sampleMediaId = m->id;
    t.instrument.params[size_t(instp::SaOneShot)] = 1;
    Clip c;
    c.id = newId(), c.midi = true, c.start = 0, c.length = 48000 * 2;
    c.notes.push_back({0, 4800, 60, 100});
    t.clips.push_back(c);
    TrackSlots slots;
    const auto g = buildRenderGraph(p, pool, slots);
    CHECK(g->tailFrames > 48000 * 8);
    const fs::path dir = tempDir("export_cola");
    for (int kind = 0; kind < 3; ++kind) {
        ExportRequest req;
        req.end = p.contentEnd() + g->tailFrames;
        req.flac = kind == 1;
        req.wav.format = WavFormat::Pcm16;
        if (kind == 2) req.sampleRate = 44100;
        req.path = dir / (kind == 1 ? "x.flac" : "x" + std::to_string(kind) + ".wav");
        const ExportResult whole = exportMix(*g, req);
        CHECK(whole.verify.seconds > 10);  // sin decir dónde acaba la canción, entero
        req.music = p.contentEnd();
        const ExportResult r = exportMix(*g, req);
        CHECK(r.ok && r.verify.allOk());
        CHECK_NEAR(r.verify.seconds, 2.0, 0.1);
        CHECK_NEAR(r.levels.samplePeakDb, whole.levels.samplePeakDb, 0.05);
    }
    // Y si después del final suena algo, llega hasta que se apaga, con el hueco de en medio en su sitio.
    p.tracks[0].clips[0].notes[0].start = int64_t(48000 * 1.9);
    const auto late = buildRenderGraph(p, pool, slots);
    ExportRequest req;
    req.end = p.contentEnd() + late->tailFrames;
    req.music = p.contentEnd();
    req.path = dir / "tarde.wav";
    const ExportResult r = exportMix(*late, req);
    CHECK(r.verify.allOk());
    CHECK_NEAR(r.verify.seconds, 2.9, 0.12);
}

TEST(exportar_y_parar_a_medias_no_deja_nada) {
    const Song s;
    const auto g = s.graph();
    const fs::path dir = tempDir("export_parar");
    for (int kind = 0; kind < 3; ++kind) {
        ExportRequest req;
        req.end = s.p.contentEnd();
        req.flac = kind == 1;
        req.normalize = kind == 2;
        req.path = dir / "x.wav";
        for (double until : {0.3, 0.951}) {  // calculando, y ya comprobando lo escrito
            {
                MixExport x(*g, req);
                while (x.fraction() < until) CHECK(x.step());
            }
            CHECK(fs::is_empty(dir));
        }
    }
    // Lo que había con ese nombre sigue intacto.
    std::string err;
    writeFileAtomic(dir / "x.wav", "lo de antes", err);
    ExportRequest req;
    req.end = s.p.contentEnd();
    req.path = dir / "x.wav";
    ExportProgress p;
    p.cancel = true;
    const ExportResult r = exportMix(*g, req, &p);
    CHECK(!r.ok && !r.error.empty());
    CHECK((bytesOf(dir / "x.wav")) == (std::string("lo de antes")));
    // Una carpeta que no existe: se dice antes de calcular nada.
    req.path = dir / "no" / "existe" / "x.wav";
    CHECK(!exportMix(*g, req).ok);
}

TEST(wav_con_menos_audio_del_prometido) {
    const fs::path f = tempDir("wav_corto") / "x.wav";
    std::string err;
    auto s = openWav(f, {2, 48000, 5000}, {}, err);
    CHECK(s != nullptr);
    const auto b = sine(2, 3000, 48000, 440, 0.5f);
    const float* ch[2] = {b->channel(0), b->channel(1)};
    CHECK(s && s->write(ch, 1000, err) && s->write(ch, 2000, err) && s->finish(err));
    MediaInfo info = probeMedia(f);
    CHECK((info.frames) == (int64_t(3000)));
    CHECK(!openFlac(f, {2, 48000, 5}, {WavFormat::Float32, false, 1}, err) && !err.empty());
}

TEST(exportar_sabe_que_audio_falta) {
    Project p;
    p.sampleRate = 48000;
    MediaPool pool;
    const auto media = [&](const char* id, bool here, bool missing) {
        auto m = std::make_shared<MediaItem>();
        m->id = id, m->missing = missing;
        if (here) {
            auto b = std::make_shared<AudioBuffer>();
            b->allocate(1, 48000, 48000);
            m->buffer = b;
        }
        pool.add(m);
    };
    media("lista", true, false), media("cargando", false, false), media("perdida", false, true);
    const auto clip = [&](const char* name, const char* id, int64_t at) {
        Track t;
        t.id = name, t.name = name;
        Clip c;
        c.id = c.name = name, c.mediaId = id, c.start = at, c.length = 48000;
        t.clips.push_back(c);
        p.tracks.push_back(t);
    };
    clip("base", "lista", 0), clip("voz", "cargando", 0), clip("coro", "perdida", 48000), clip("nada", "no existe", 96000);
    Unready r = unready(p, pool, 0, 200000);
    CHECK(r.coming == std::vector<std::string>{"voz"} && r.gone == (std::vector<std::string>{"coro", "nada"}));
    CHECK(unready(p, pool, 50000, 90000).coming.empty() && unready(p, pool, 50000, 90000).gone.size() == 1);  // solo lo que suena ahí
    p.tracks[1].mute = true;
    p.tracks[2].clips[0].muted = true;
    CHECK(unready(p, pool, 0, 90000).empty());
    p.tracks[1].mute = false, p.tracks[1].solo = true;
    CHECK(unready(p, pool, 0, 200000).gone.empty() && unready(p, pool, 0, 200000).coming.size() == 1);
    p.tracks[1].solo = false;
    // Un clip estirado que aún se está calculando: no está perdido si está su original.
    Clip& c = p.tracks[0].clips[0];
    c.mediaId = c.stretch.stretchedMediaId = "estirado", c.stretch.sourceMediaId = "lista", c.stretch.ratio = 1.5;
    r = unready(p, pool, 0, 40000);
    CHECK((r.coming == std::vector<std::string>{"base", "voz"}) && r.gone.empty());
    c.stretch.sourceMediaId = "perdida";
    CHECK(unready(p, pool, 0, 40000).gone == std::vector<std::string>{"base"});
}

namespace {
// Batería por un bus que comprime y satura, música por otro, envío a una reverb y un bajo que se aparta del bombo: como las que hace el programa.
struct Band {
    Project p;
    MediaPool pool;
    std::vector<std::string> ids;
    Band() {
        p.sampleRate = 48000;
        const std::string drums = edit::addBus(p, "Batería"), music = edit::addBus(p, "Música"), hall = edit::addBus(p, "Reverb");
        const auto bus = [&](const std::string& id) -> std::vector<Effect>& { return p.findBus(id)->inserts; };
        edit::addEffect(bus(drums), FxType::Compressor), edit::addEffect(bus(drums), FxType::Saturation);
        bus(drums)[0].params[size_t(fxp::CompThr)] = -30, bus(drums)[1].params[size_t(fxp::SatDrive)] = 12;
        edit::addEffect(bus(music), FxType::Eq), edit::addEffect(bus(music), FxType::Compressor);
        bus(music)[1].params[size_t(fxp::CompThr)] = -28;
        edit::addEffect(bus(hall), FxType::Reverb);
        uint32_t seed = 3;
        for (const char* name : {"Bombo", "Caja", "Bajo", "Piano"}) {
            const auto m = mediaFrom(noise(2, 48000 + 9000 * seed, 48000, seed, 0.5f), name);
            pool.add(m);
            ++seed;
            const std::string id = edit::addTrack(p, name, TrackRole::Other).id;
            ids.push_back(id);
            edit::addClip(p, id, *m, 7000 * int64_t(seed));
            edit::setTrackOutput(p, id, ids.size() < 3 ? drums : music);
        }
        p.findTrack(ids[1])->volumeDb = -6, p.findTrack(ids[3])->pan = 0.4f;
        edit::setSend(p, ids[1], hall, -8, false);
        edit::setSidechain(p, edit::addEffect(p.findTrack(ids[2])->inserts, FxType::Compressor), ids[0]);
        edit::addEffect(p.masterInserts, FxType::Limiter);
        p.masterInserts[0].params[size_t(fxp::LimGain)] = 9;
        p.masterVolumeDb = -3;
    }
    // Lo que queda al restarle a la mezcla sin máster la suma de las pistas, en dB por debajo de ella.
    double left(bool whole, bool master) const {
        const Project mix = withoutMaster(p), from = master ? p : mix;
        TrackSlots all;
        const std::shared_ptr<const RenderGraph> g = buildRenderGraph(mix, pool, all);
        const auto want = renderOffline(*g, 0, 100000);
        std::vector<double> sum(200000);
        for (const std::string& id : ids) {
            TrackSlots own;
            const auto one = buildRenderGraph(onlyTrack(from, id), pool, own);
            if (whole) one->whole = g;
            const auto b = renderOffline(*one, 0, 100000);
            for (size_t i = 0; i < 100000; ++i) sum[i] += b->channels[0][i], sum[100000 + i] += b->channels[1][i];
        }
        double rest = 0, power = 0;
        for (size_t i = 0; i < 100000; ++i)
            for (size_t c = 0; c < 2; ++c) {
                const double w = want->channels[c][i], d = sum[c * 100000 + i] - w;
                rest += d * d, power += w * w;
            }
        return 10 * std::log10(rest / power + 1e-30);
    }
};
}  // namespace

TEST(exportar_las_pistas_sumadas_dan_la_mezcla_sin_master) {
    const Band b;
    CHECK(busesReact(b.p));
    CHECK(b.left(true, false) < -90);
    // Con el máster, o sin la mezcla al lado, no la dan: cada una pasa sola por lo que comprime.
    CHECK(b.left(false, false) > -40);
    CHECK(b.left(false, true) > -20);
    // La pista sola lleva consigo la que la mueve, callada, y nada más.
    const Project bass = onlyTrack(b.p, b.ids[2]);
    CHECK(bass.tracks.size() == 2 && bass.findTrack(b.ids[0])->mute && !bass.findTrack(b.ids[2])->mute);
    CHECK(onlyTrack(b.p, b.ids[3]).tracks.size() == 1);
    Project muted = b.p;  // y suena igual que con las demás calladas
    for (Track& t : muted.tracks) t.mute = t.id != b.ids[2];
    TrackSlots one, all;
    CHECK(renderOffline(*buildRenderGraph(bass, b.pool, one), 0, 60000)->channels == renderOffline(*buildRenderGraph(muted, b.pool, all), 0, 60000)->channels);
    Project plain = b.p;
    for (Bus& x : plain.buses) std::erase_if(x.inserts, [](const Effect& e) { return e.type != FxType::Eq && e.type != FxType::Reverb; });
    CHECK(!busesReact(plain));
}

TEST(exportar_un_clip_solo_de_su_pista) {
    Band b;
    Track& t = b.p.tracks[3];
    t.clips.push_back(t.clips[0]);
    t.clips[1].id = "otro", t.clips[1].muted = true;
    const Project one = onlyTrack(b.p, b.ids[3], "otro");
    CHECK(one.tracks.size() == 1 && one.tracks[0].clips.size() == 1 && one.tracks[0].clips[0].id == "otro" && !one.tracks[0].clips[0].muted);
}
