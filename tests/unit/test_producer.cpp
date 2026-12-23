// SURGE PRODUCER: la mezcla automática y las piezas sueltas. Lo que entiende, en test_producer_language.cpp.
#include <cmath>
#include <cstdio>
#include <random>

#include "dsp/analysis/loudness.h"
#include "engine/rendering/render_graph.h"
#include "services/export/exporter.h"
#include "services/producer/producer.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

TEST(producer_normaliza_tildes_y_signos) {
    CHECK(producerNormalize("¿Súbele 2,5 dB a la VOZ?") == "subele 2,5 db a la voz");
    CHECK(producerNormalize("Añade compresión, ¡ya!") == "anade compresion, ya");
    CHECK(producerNormalize("Do# menor") == "do# menor");
}

namespace {
std::shared_ptr<AudioBuffer> fakeBeat(double sec, float level) {
    const int sr = 48000;
    auto b = std::make_shared<AudioBuffer>();
    b->allocate(2, int64_t(sec * sr), sr);
    std::mt19937 rng(3);
    std::normal_distribution<float> nd(0.0f, 1.0f);
    for (int64_t i = 0; i < b->frames; ++i) {
        const double t = double(i) / sr;
        const double ph = std::fmod(t, 0.5);
        const double kick = std::exp(-ph * 18.0) * std::sin(2 * 3.14159265 * 55 * ph);
        const double hat = (std::fmod(t, 0.25) < 0.03 ? 0.15 * nd(rng) : 0.0);
        const double pad = 0.12 * std::sin(2 * 3.14159265 * 220 * t) + 0.08 * std::sin(2 * 3.14159265 * 330 * t);
        b->channels[0][size_t(i)] = float(level * (kick + hat + pad));
        b->channels[1][size_t(i)] = float(level * (kick + hat * 0.8 + pad));
    }
    return b;
}
std::shared_ptr<AudioBuffer> fakeVoice(double sec, float level, double hz) {
    const int sr = 48000;
    auto b = std::make_shared<AudioBuffer>();
    b->allocate(1, int64_t(sec * sr), sr);
    double ph = 0;
    for (int64_t i = 0; i < b->frames; ++i) {
        const double t = double(i) / sr;
        const double f = hz * (1.0 + 0.01 * std::sin(2 * 3.14159265 * 5 * t));
        ph += 2 * 3.14159265 * f / sr;
        const double syl = std::fmod(t, 0.6) < 0.45 ? 1.0 : 0.05;  // silabas
        double v = 0;
        for (int h = 1; h <= 8; ++h) v += std::sin(ph * h) / h;
        b->channels[0][size_t(i)] = float(level * syl * v * 0.5);
    }
    return b;
}
double soloLufs(const Project& p, const MediaPool& pool, const std::string& id) {
    Project s = autoMixSoloProject(p, id);
    s.tracks.erase(std::remove_if(s.tracks.begin(), s.tracks.end(), [&](const Track& t) { return t.id != id; }), s.tracks.end());
    // Se respeta el fader: se vuelve a poner el planificado.
    s.tracks[0].volumeDb = p.findTrack(id)->volumeDb;
    TrackSlots slots;
    auto g = buildRenderGraph(s, pool, slots);
    auto out = renderOffline(*g, 0, p.contentEnd(), nullptr);
    return measureLevels(*out).integratedLufs;
}
}  // namespace

TEST(producer_mezcla_automatica_niveles_por_papel) {
    Project p;
    MediaPool pool;
    auto mb = mediaFrom(fakeBeat(8.0, 0.9f), "beat.wav");
    auto mv = mediaFrom(fakeVoice(8.0, 0.08f, 180.0), "voz.wav");   // voz muy baja
    auto mh = mediaFrom(fakeVoice(8.0, 0.6f, 270.0), "coro.wav");   // coro muy alto
    pool.add(mb);
    pool.add(mv);
    pool.add(mh);
    const std::string tb = edit::addTrack(p, "Beat", TrackRole::Instrumental).id;
    const std::string tv = edit::addTrack(p, "Voz", TrackRole::LeadVocal).id;
    const std::string th = edit::addTrack(p, "Coro 1", TrackRole::Harmonies).id;
    const std::string th2 = edit::addTrack(p, "Coro 2", TrackRole::Harmonies).id;
    edit::addClip(p, tb, *mb, 0);
    edit::addClip(p, tv, *mv, 0);
    edit::addClip(p, th, *mh, 0);
    edit::addClip(p, th2, *mh, 0);
    edit::addEffect(p.findTrack(th2)->inserts, FxType::Eq);  // ya tiene efectos: no se le pone cadena

    AutoMixPrep prep = prepareAutoMix(p);
    CHECK(prep.ok);
    CHECK(prep.measure.size() == 4);
    CHECK(prep.planned.findTrack(tv)->inserts.size() == 4);   // cadena de voz
    CHECK(prep.planned.findTrack(th)->inserts.size() == 4);
    CHECK(prep.planned.findTrack(th2)->inserts.size() == 1);  // respetada
    CHECK(prep.planned.findTrack(tb)->inserts.empty());
    CHECK(prep.planned.buses.size() == 1);
    CHECK(prep.planned.findTrack(tv)->sends.size() == 1);
    CHECK(prep.planned.findTrack(tb)->sends.empty());
    CHECK(prep.planned.findTrack(th)->pan < 0 && prep.planned.findTrack(th2)->pan > 0);  // coros abiertos

    std::map<std::string, double> lufs;
    for (const auto& id : prep.measure) {
        Project s = autoMixSoloProject(prep.planned, id);
        TrackSlots slots;
        auto g = buildRenderGraph(s, pool, slots);
        auto out = renderOffline(*g, 0, s.contentEnd(), nullptr);
        lufs[id] = measureLevels(*out).integratedLufs;
    }
    finishAutoMix(prep, lufs);
    for (const auto& n : prep.notes) std::printf("  [info] %s\n", n.c_str());
    // Tras el ajuste, cada pista sola queda en su objetivo (dentro de lo que permite el fader).
    const double lb = soloLufs(prep.planned, pool, tb), lv = soloLufs(prep.planned, pool, tv), lh = soloLufs(prep.planned, pool, th);
    std::printf("  [info] beat %.2f, voz %.2f, coro %.2f LUFS\n", lb, lv, lh);
    // La voz pedia +10 dB: todas bajan lo mismo y se mantiene el equilibrio entre papeles.
    const double tb0 = autoMixTargetLufs(TrackRole::Instrumental);
    CHECK_NEAR(lv - lb, autoMixTargetLufs(TrackRole::LeadVocal) - tb0, 0.3);
    CHECK_NEAR(lh - lb, autoMixTargetLufs(TrackRole::Harmonies) - tb0, 0.3);
    CHECK(lv > lb);  // la voz por encima del beat
    float maxFader = -100;
    for (const Track& t : prep.planned.tracks) maxFader = std::max(maxFader, t.volumeDb);
    CHECK_NEAR(maxFader, 0.0, 0.05);

    // Aplicar al proyecto real: lo planificado llega; una pista borrada mientras tanto se ignora.
    Project real = p;
    real.tracks.erase(real.tracks.begin() + 3);
    CHECK(applyAutoMix(real, prep).empty());
    CHECK(real.buses.size() == 1);
    CHECK(real.findTrack(tv)->inserts.size() == 4);
    CHECK_NEAR(real.findTrack(tv)->volumeDb, prep.planned.findTrack(tv)->volumeDb, 1e-6);
    CHECK(real.findTrack(tv)->sends.size() == 1 && real.findBus(real.findTrack(tv)->sends[0].busId));
    CHECK(real.tracks.size() == 3);

    // Lo que se cambia mientras se mide no se pisa: esa pista se queda como la ha dejado la persona, y se dice.
    Project touched = p;
    edit::addEffect(touched.findTrack(tb)->inserts, FxType::Delay);
    touched.findTrack(tb)->pan = 0.4f;
    touched.masterVolumeDb = -3;
    const auto kept = applyAutoMix(touched, prep);
    CHECK(kept.size() == 1 && kept[0].find(touched.findTrack(tb)->name) != std::string::npos);
    CHECK(touched.findTrack(tb)->inserts.size() == 1 && touched.findTrack(tb)->pan == 0.4f && touched.masterVolumeDb == -3);
    CHECK(touched.findTrack(tv)->inserts.size() == 4);
}

TEST(producer_papel_deducido_del_nombre) {
    CHECK(guessRoleFromName("Voz principal") == TrackRole::LeadVocal);
    CHECK(guessRoleFromName("Lead Vox") == TrackRole::LeadVocal);
    CHECK(guessRoleFromName("Beat final (master)") == TrackRole::Instrumental);
    CHECK(guessRoleFromName("Coros 2") == TrackRole::Harmonies);
    CHECK(guessRoleFromName("adlibs") == TrackRole::Adlibs);
    CHECK(guessRoleFromName("808") == TrackRole::Bass);
    CHECK(guessRoleFromName("Grabacion 3") == TrackRole::Other);
    // Sin papel asignado, la mezcla lo deduce y lo guarda.
    Project p;
    MediaPool pool;
    auto m = mediaFrom(fakeVoice(2.0, 0.3f, 200.0), "toma.wav");
    pool.add(m);
    const std::string id = edit::addTrack(p, "Voz", TrackRole::Other).id;
    edit::addClip(p, id, *m, 0);
    AutoMixPrep prep = prepareAutoMix(p);
    CHECK(prep.ok && prep.planned.findTrack(id)->role == TrackRole::LeadVocal);
    CHECK(prep.planned.findTrack(id)->inserts.size() == 4);
    applyAutoMix(p, prep);
    CHECK(p.findTrack(id)->role == TrackRole::LeadVocal);
}

TEST(producer_mezcla_automatica_sin_audio_da_error) {
    Project p;
    edit::addTrack(p, "Voz", TrackRole::LeadVocal);
    AutoMixPrep prep = prepareAutoMix(p);
    CHECK(!prep.ok);
    CHECK(!prep.error.empty());
}

// Crear una pista por el nombre del instrumento: con tildes o sin ellas, en plural, a medias o por su sonido.
TEST(producer_instrumento_por_su_nombre) {
    const auto find = [](const char* words) -> std::string {
        InstrumentType t = InstrumentType::Synth;
        const InstrumentPreset* s = nullptr;
        if (!findInstrument(words, t, s)) return "-";
        return std::string(instrumentInfo(t).key) + "/" + (s ? s->key : "");
    };
    const std::pair<const char*, const char*> k[] = {
        {"synth", "synth/"}, {"SURGE Synth", "synth/"}, {"sampler", "sampler/"}, {"drums", "drums/"}, {"SURGE Drums", "drums/"},
        {"piano de fieltro", "piano/piano_fieltro"}, {"Órgano", "keys/organo_suave"}, {"cuerdas", "ensemble/cuerdas"}, {"piano", "piano/piano_cola"}, {"viento", "wind/flauta"}, {"arpa", "plucked/arpa"}, {"silbido", "wind/silbido"},
        {"batería", "drums/"}, {"sintetizador", "synth/"}, {"sinte", "synth/"}, {"bajo", "plucked/bajo_electrico"}, {"violín", "ensemble/cuerdas"},
        {"", "-"}, {"theremin", "-"}, {"saxofón", "-"}, {"piano de theremin", "-"}, {"de la", "-"}};
    for (const auto& [words, want] : k) {
        if (find(words) != want) std::printf("  «%s» -> %s\n", words, find(words).c_str());
        CHECK(find(words) == want);
    }
    const auto type = [&](const char* w) { return find(w).substr(0, find(w).find('/')); };
    CHECK(type("piano") == "piano" && type("808") == "bass808" && type("flauta") == "wind" && type("campanas") == "keys" && type("guitarra") == "plucked");
    CHECK(type("cuerdas") == "ensemble" && type("coro") == "ensemble" && type("trompetas") == "wind" && type("acordeón") == "wind" && type("kit trap") == "kit");
    // Todos los sonidos se encuentran por el nombre que se ve en el menu.
    for (int i = 0; i < int(InstrumentType::Count); ++i)
        for (const InstrumentPreset& q : instrumentPresets(InstrumentType(i))) {
            InstrumentType t = InstrumentType::Synth;
            const InstrumentPreset* s = nullptr;
            const bool ok = findInstrument(q.name, t, s);
            if (!ok || s != &q) std::printf("  «%s» lleva a %s\n", q.name, s ? s->key : "nada");
            CHECK(ok && s && s->params == q.params);
        }
}
