// 1.4 (resto): medidor de sonoridad en directo del mezclador y plantillas de la pantalla de inicio.
#include <chrono>
#include <cmath>
#include <set>
#include <vector>

#include "dsp/analysis/live_loudness.h"
#include "dsp/analysis/loudness.h"
#include "engine/rendering/renderer.h"
#include "services/projects/project_io.h"
#include "services/compose/compose.h"
#include "services/projects/templates.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

namespace {

// Pasa el buffer estereo por el medidor en bloques como los de la tarjeta.
void feed(LiveLoudness& m, const AudioBuffer& b, int block = 512) {
    for (int64_t i = 0; i < b.frames; i += block) {
        const int n = int(std::min<int64_t>(block, b.frames - i));
        m.process(b.channel(0) + i, b.channel(b.numChannels() > 1 ? 1 : 0) + i, n);
    }
}

std::shared_ptr<AudioBuffer> stereoSine(int64_t frames, double hz, float amp, double phase = 0.0) {
    auto b = std::make_shared<AudioBuffer>();
    b->allocate(2, frames, 48000);
    for (int c = 0; c < 2; ++c)
        for (int64_t i = 0; i < frames; ++i)
            b->channels[size_t(c)][size_t(i)] = amp * float(std::sin(2.0 * 3.14159265358979 * hz * double(i) / 48000 + phase));
    return b;
}

}  // namespace

TEST(sonoridad_en_directo_igual_que_la_medida_de_exportacion) {
    // Tono de 1 kHz a -20 dBFS en L y R: -20 LUFS (BS.1770), y lo mismo que mide la exportacion.
    auto b = stereoSine(48000 * 10, 1000.0, 0.1f);
    LiveLoudness m;
    m.setSampleRate(48000);
    feed(m, *b);
    const double offline = integratedLoudness(*b);
    CHECK_NEAR(offline, -20.0, 0.15);
    CHECK_NEAR(m.integrated(), offline, 0.05);
    CHECK_NEAR(m.momentary(), offline, 0.05);
    CHECK_NEAR(m.shortTerm(), offline, 0.05);
    CHECK(m.blocksGated() > 90);

    // Programa con una parte fuerte y otra 25 dB mas baja: la compuerta relativa deja fuera la baja,
    // igual que la medida de exportacion.
    auto p = stereoSine(48000 * 12, 440.0, 0.3f);
    for (int c = 0; c < 2; ++c)
        for (int64_t i = 48000 * 6; i < p->frames; ++i) p->channels[size_t(c)][size_t(i)] *= 0.056f;
    LiveLoudness g;
    g.setSampleRate(48000);
    feed(g, *p, 333);
    CHECK_NEAR(g.integrated(), integratedLoudness(*p), 0.1);
    // Al final suena la parte baja: la momentanea y el corto plazo la siguen.
    CHECK(g.momentary() < g.integrated() - 20.0);
    CHECK(g.shortTerm() < g.integrated() - 20.0);
}

TEST(sonoridad_en_directo_silencio_reinicio_y_frecuencias) {
    LiveLoudness m;
    m.setSampleRate(44100);
    CHECK(m.momentary() <= -199.0);  // sin datos
    auto s = constant(2, 44100 * 2, 44100, 0.0f);
    feed(m, *s);
    CHECK(m.integrated() <= -199.0);   // silencio: bajo la compuerta absoluta
    CHECK(m.momentary() <= -199.0);
    // 44,1 kHz: el mismo tono da la misma sonoridad.
    auto b = std::make_shared<AudioBuffer>();
    b->allocate(2, 44100 * 5, 44100);
    for (int c = 0; c < 2; ++c)
        for (int64_t i = 0; i < b->frames; ++i)
            b->channels[size_t(c)][size_t(i)] = 0.1f * float(std::sin(2.0 * 3.14159265358979 * 1000.0 * double(i) / 44100));
    feed(m, *b);
    // Lo mismo que mide la exportacion sobre el silencio seguido del tono (los bloques de la entrada del
    // tono cuentan igual en las dos).
    auto both = constant(2, s->frames + b->frames, 44100, 0.0f);
    for (int c = 0; c < 2; ++c)
        for (int64_t i = 0; i < b->frames; ++i) both->channels[size_t(c)][size_t(s->frames + i)] = b->channels[size_t(c)][size_t(i)];
    CHECK_NEAR(m.integrated(), integratedLoudness(*both), 0.05);
    m.resetIntegrated();
    CHECK(m.integrated() <= -199.0);
    CHECK(m.truePeakDb() <= -199.0);
    // La momentanea no se reinicia: sigue midiendo la ventana.
    CHECK(m.momentary() > -25.0);
    // Un NaN no envenena la medida.
    std::vector<float> bad(4410, std::nanf(""));
    m.process(bad.data(), bad.data(), int(bad.size()));
    feed(m, *b);
    CHECK(std::isfinite(m.integrated()));
}

TEST(true_peak_en_directo_entre_muestras) {
    // Seno a fs/4 con fase de 45 grados: las muestras valen +-0,707 (pico de muestra -3 dB) pero la onda
    // llega a 1,0 entre muestras (true peak ~0 dBTP).
    auto b = stereoSine(48000, 12000.0, 1.0f, 3.14159265358979 / 4);
    LiveLoudness m;
    m.setSampleRate(48000);
    feed(m, *b, 256);
    CHECK_NEAR(m.samplePeakDb(), -3.01, 0.05);
    CHECK_NEAR(m.truePeakDb(), truePeak4x(*b), 0.05);
    CHECK(m.truePeakDb() > -0.5);
}

TEST(sonoridad_en_directo_desde_el_renderizador) {
    Project p;
    p.sampleRate = 48000;
    MediaPool pool;
    auto media = mediaFrom(stereoSine(48000 * 6, 1000.0, 0.1f), "tono.wav");
    pool.add(media);
    const std::string tid = edit::addTrack(p, "Tono", TrackRole::Other).id;
    edit::addClip(p, tid, *media, 0);
    TrackSlots slots;
    auto g = buildRenderGraph(p, pool, slots);
    Renderer r;
    r.setSampleRate(48000);
    Meters meters;
    std::vector<float> L(1024), R(1024);
    for (int64_t pos = 0; pos < 48000 * 5; pos += 1024) r.render(*g, pos, 1024, L.data(), R.data(), &meters);
    // Clip estereo al centro: balance 0 dB, el mismo nivel en la salida.
    CHECK_NEAR(meters.lufsIntegrated.load(), -20.0, 0.3);
    CHECK_NEAR(meters.lufsMomentary.load(), meters.lufsIntegrated.load(), 0.1);
    CHECK_NEAR(meters.truePeakMaxDb.load(), -20.0, 0.2);
    meters.loudnessReset.store(true);
    r.render(*g, 0, 1024, L.data(), R.data(), &meters);
    CHECK(!meters.loudnessReset.load());
    CHECK(meters.lufsIntegrated.load() <= -199.0f);  // menos de 400 ms desde el reinicio
    // La exportacion (sin medidores) no pasa por el medidor.
    r.render(*g, 0, 1024, L.data(), R.data(), nullptr);
}

TEST(sonoridad_en_directo_rapida) {
    auto b = stereoSine(48000 * 60, 1000.0, 0.2f);
    LiveLoudness m;
    m.setSampleRate(48000);
    const auto t0 = std::chrono::steady_clock::now();
    feed(m, *b, 512);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("  [medida] 60 s estereo por el medidor en directo: %.1f ms (%.2f %% de una CPU)\n", ms,
                ms / 600.0);
    CHECK(ms < 3000.0);  // muy por debajo del tiempo real incluso sin optimizar
}

TEST(plantillas_de_proyecto) {
    using namespace templates;
    std::set<std::string> keys;
    for (int i = 0; i < int(Kind::Count); ++i) {
        Kind k = Kind(i);
        keys.insert(info(k).key);
        Kind back;
        CHECK(fromKey(info(k).key, back) && back == k);
        CHECK(fromKey(info(k).name, back) && back == k);

        Project p;
        p.sampleRate = 48000;
        const std::string sel = apply(p, k);
        CHECK(!sel.empty() && p.findTrack(sel) != nullptr);
        CHECK(p.tracks.size() >= 3);
        // Envios y salidas apuntan a buses que existen.
        for (const Track& t : p.tracks) {
            for (const Send& s : t.sends) CHECK(p.findBus(s.busId) != nullptr);
            if (!t.outputBus.empty()) CHECK(p.findBus(t.outputBus) != nullptr);
        }
        // Se guarda y se vuelve a abrir igual, y se puede renderizar.
        MediaPool pool;
        const auto dir = tempDir(std::string("plantilla_") + info(k).key);
        const std::string json = serializeProject(p, pool, dir);
        Project q;
        std::vector<MediaRef> media;
        std::string err;
        CHECK(deserializeProject(json, dir, q, media, err));
        CHECK(q.tracks.size() == p.tracks.size() && q.buses.size() == p.buses.size());
        TrackSlots slots;
        auto g = buildRenderGraph(q, pool, slots);
        CHECK(g != nullptr);
        Renderer r;
        r.setSampleRate(48000);
        std::vector<float> L(512), R(512);
        r.render(*g, 0, 512, L.data(), R.data(), nullptr);
        for (float v : L) CHECK(std::isfinite(v));
    }
    CHECK(keys.size() == size_t(Kind::Count));
    Kind k;
    CHECK(fromKey("Pódcast", k) && k == Kind::Podcast);
    CHECK(!fromKey("cancion entera", k));

    // Voz sobre un beat: cadena vocal en las voces, reverb y delay por envios.
    Project p;
    apply(p, Kind::VocalOverBeat);
    int vocals = 0, withChain = 0;
    for (const Track& t : p.tracks)
        if (t.role == TrackRole::LeadVocal || t.role == TrackRole::Doubles || t.role == TrackRole::Adlibs) {
            ++vocals;
            withChain += t.inserts.size() >= 4 ? 1 : 0;
            CHECK(!t.sends.empty());
        }
    CHECK(vocals == 3 && withChain == 3);
    CHECK(p.buses.size() == 2);
    // Beat desde cero: instrumentos SURGE.
    Project b;
    apply(b, Kind::BeatFromScratch);
    int inst = 0;
    for (const Track& t : b.tracks) inst += t.isInstrument() ? 1 : 0;
    CHECK(inst == 4);
    CHECK(b.tracks[0].instrument.type == InstrumentType::Drums);
    // Composicion pone sus partes en las pistas de la plantilla (mismo nombre) sin crear otras.
    for (int part = 0; part < int(compose::PartKind::Count); ++part) {
        std::string tid;
        for (const Track& t : b.tracks)
            if (t.name == compose::partKindName(compose::PartKind(part))) tid = t.id;
        CHECK(!tid.empty());
        compose::Settings cs;
        compose::PartResult r;
        std::string err;
        CHECK(compose::addPartToProject(b, compose::PartKind(part), cs, 0, tid, "", r, err));
        CHECK(!r.newTrack && r.trackId == tid);
    }
    CHECK(b.tracks.size() == 4);
    // Stems: bateria, bajo y otros salen por el bus Musica.
    Project s;
    apply(s, Kind::StemsMix);
    int toBus = 0;
    for (const Track& t : s.tracks) toBus += t.outputBus.empty() ? 0 : 1;
    CHECK(toBus == 3);
}

TEST(recientes_hace_cuanto) {
    using templates::relativeAge;
    CHECK(relativeAge(-5) == "hace un momento");
    CHECK(relativeAge(30) == "hace un momento");
    CHECK(relativeAge(5 * 60) == "hace 5 min");
    CHECK(relativeAge(3 * 3600 + 10) == "hace 3 h");
    CHECK(relativeAge(30 * 3600) == "ayer");
    CHECK(relativeAge(4 * 86400) == "hace 4 dias");
    CHECK(relativeAge(21 * 86400) == "hace 3 semanas");
    CHECK(relativeAge(70 * 86400) == "hace 2 meses");
    CHECK(relativeAge(400 * 86400) == "hace mas de un ano");
}
