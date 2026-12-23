// SURGE PRODUCER: la mezcla automática y las piezas sueltas. Lo que entiende, en test_producer_language.cpp.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <random>
#include <tuple>

#include "dsp/analysis/loudness.h"
#include "dsp/effects/biquad.h"
#include "dsp/effects/fx_params.h"
#include "engine/rendering/render_graph.h"
#include "services/export/exporter.h"
#include "services/producer/ear.h"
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
constexpr double kPi = 3.14159265358979323846;

// Una voz con sus formantes y sus eses, y un instrumento lleno de armónicos: lo que hace falta para que la escucha diga si se entiende.
std::shared_ptr<AudioBuffer> sings(double sec, double level) {
    auto b = std::make_shared<AudioBuffer>();
    b->allocate(1, int64_t(sec * 48000), 48000);
    std::mt19937 rng(11);
    Biquad ess;
    ess.design(BqType::HighPass, 5200, 0.9, 0, 48000);
    static const double notes[] = {220, 262, 247, 220, 330, 294, 262, 247};
    double phase = 0;
    for (int64_t i = 0; i < b->frames; ++i) {
        const double t = double(i) / 48000, in = std::fmod(t, 0.6), hz = notes[size_t(t / 0.6) % 8] * (1 + 0.004 * std::sin(2 * kPi * 5.5 * t));
        phase += 2 * kPi * hz / 48000;
        const double open = std::clamp(std::min(in / 0.03, (0.45 - in) / 0.05), 0.0, 1.0);
        double v = 0;
        for (int h = 1; h <= 24 && open > 0; ++h) {
            const double at = hz * h;
            v += (1 / (1 + std::pow((at - 700) / 250, 2)) + 0.6 / (1 + std::pow((at - 1200) / 300, 2)) + 0.35 / (1 + std::pow((at - 2800) / 700, 2)) + 0.05) / std::sqrt(double(h)) * std::sin(phase * h);
        }
        const float hiss = ess.tick(float(rng() % 20001) / 10000.0f - 1.0f, 0);
        b->channels[0][size_t(i)] = float(level * (0.3 * open * v + (in > 0.47 && in < 0.56 ? 0.25 * double(hiss) : 0.0)));
    }
    return b;
}
std::shared_ptr<AudioBuffer> plays(double sec, double level, double hz, double bright = 1) {
    auto b = std::make_shared<AudioBuffer>();
    b->allocate(1, int64_t(sec * 48000), 48000);
    for (int64_t i = 0; i < b->frames; ++i) {
        const double t = double(i) / 48000, beat = std::fmod(t, 0.5);
        double v = 0;
        for (int h = 1; h <= 20 && hz * h < 9000; ++h) v += std::sin(2 * kPi * hz * h * t) / std::pow(double(h), 1.6 - 0.8 * bright);
        b->channels[0][size_t(i)] = float(level * 0.3 * v * std::exp(-beat * 2.5));
    }
    return b;
}

struct Song {
    Project p;
    MediaPool pool;
    std::string add(const char* name, TrackRole role, const std::shared_ptr<AudioBuffer>& audio, double db = 0) {
        const auto m = mediaFrom(audio, std::string(name) + ".wav");
        pool.add(m);
        const std::string id = edit::addTrack(p, name, role).id;
        edit::addClip(p, id, *m, 0);
        p.findTrack(id)->volumeDb = float(db);
        return id;
    }
    ear::Song hear() const {
        ear::Listener e(p, pool);
        while (e.step()) {}
        return e.finish();
    }
    double clear() const {
        const ear::Song s = hear();
        return ear::clarity(s.voice, s.rest).index;
    }
    // Lo mismo que App::producerAutoStart: preparar, medir cada cosa sola, ajustar y ponerlo.
    AutoMixPrep mix() {
        AutoMixPrep prep = prepareAutoMix(p);
        std::map<std::string, double> lufs;
        for (const std::string& id : prep.measure) {
            const Project solo = autoMixSoloProject(prep.planned, id);
            TrackSlots slots;
            const auto g = buildRenderGraph(solo, pool, slots);
            lufs[id] = measureLevels(*renderOffline(*g, 0, solo.contentEnd())).integratedLufs;
        }
        finishAutoMix(prep, lufs);
        applyAutoMix(p, prep);
        return prep;
    }
    float fader(const std::string& id) const { return p.findTrack(id)->volumeDb; }
};
// Una instrumental de SURGE con nueve instrumentos y tres voces cantadas, ya equilibradas.
struct Sung : Song {
    std::vector<std::string> beat, voices;
    explicit Sung(double voiceDb = 0) {
        static const struct { const char *part, *name; TrackRole role; double hz, bright, db; } k[] = {
            {"bombo", "Bombo", TrackRole::Drums, 55, 0, -4}, {"bajo", "Bajo", TrackRole::Bass, 82, 0.2, -5}, {"caja", "Caja", TrackRole::Drums, 190, 1, -14}, {"charles", "Charles", TrackRole::Drums, 3100, 1, -20},
            {"acordes", "Acordes", TrackRole::Instrumental, 220, 0.7, -13}, {"colchon", "Colchón", TrackRole::Instrumental, 330, 0.5, -17}, {"arpegio", "Arpegio", TrackRole::Instrumental, 440, 0.8, -15},
            {"melodia", "Melodía", TrackRole::Instrumental, 523, 0.8, -12}, {"contramelodia", "Contra", TrackRole::Instrumental, 392, 0.6, -18}};
        for (const auto& x : k) beat.push_back(add(x.name, x.role, plays(10, 0.5, x.hz, x.bright), x.db)), p.beat.tracks.emplace_back(x.part, beat.back());
        const auto take = sings(10, 0.6);
        for (const auto& [part, name, role, db] : {std::tuple{"principal", "Voz principal", TrackRole::LeadVocal, 0.0}, {"doble-izq", "Doble", TrackRole::Doubles, -9.0}, {"coro-alto", "Coro", TrackRole::Harmonies, -8.0}}) {
            voices.push_back(add(name, role, take, db + voiceDb));
            edit::addEffect(p.findTrack(voices.back())->inserts, FxType::Eq);
            p.song.tracks.emplace_back(part, voices.back());
        }
    }
    std::vector<float> faders(const std::vector<std::string>& ids) const {
        std::vector<float> v;
        for (const std::string& id : ids) v.push_back(fader(id) - fader(ids[0]));
        return v;
    }
};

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
    CHECK(prep.units.size() == 4 && prep.measure.size() == 12);   // cada pista, entera y por las dos zonas de las palabras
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
    const double lb = soloLufs(prep.planned, pool, tb), lv = soloLufs(prep.planned, pool, tv), lh = soloLufs(prep.planned, pool, th);
    std::printf("  [info] beat %.2f, voz %.2f, coro %.2f LUFS\n", lb, lv, lh);
    CHECK(lv > lb);  // la voz, que estaba enterrada, por encima del beat
    CHECK_NEAR(lh - lv, autoMixTargetLufs(TrackRole::Harmonies) - autoMixTargetLufs(TrackRole::LeadVocal), 0.4);   // y el coro, que gritaba, detrás de ella
    for (const Track& t : prep.planned.tracks) CHECK(t.volumeDb <= 6.0f);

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

// Una canción que ya suena bien se queda como está: nueve instrumentos y tres voces que hizo el propio programa.
TEST(producer_mezcla_automatica_respeta_lo_que_ya_estaba_equilibrado) {
    Sung s(-5);
    const Project was = s.p;
    const double before = s.clear();
    CHECK(before > 0.56);
    const AutoMixPrep prep = s.mix();
    CHECK(prep.units.size() == 2 && prep.measure.size() == 6);   // la instrumental y las voces, enteras: ni una pista suelta
    for (const Track& t : was.tracks) CHECK(s.fader(t.id) == t.volumeDb);
    CHECK(s.clear() >= before - 0.005);   // la voz estrena un poco de reverb: no la tapa
    CHECK(s.p.buses.empty() || !prep.planned.findTrack(s.voices[0])->sends.empty());
}

// Con la voz enterrada se la saca, moviendo cada grupo entero.
TEST(producer_mezcla_automatica_saca_la_voz_de_debajo) {
    for (const double low : {-12.0, -16.0}) {
        Sung s(low);
        const auto beat = s.faders(s.beat), voices = s.faders(s.voices);
        const double before = s.clear();
        s.mix();
        const double after = s.clear();
        std::printf("  [info] voz %.0f dB: se entendía %.0f y ahora %.0f\n", low, 100 * before, 100 * after);
        CHECK(before < 0.50 && after >= 0.54);
        const auto beatNow = s.faders(s.beat), voicesNow = s.faders(s.voices);
        for (size_t i = 0; i < beat.size(); ++i) CHECK_NEAR(beatNow[i], beat[i], 1e-3);
        for (size_t i = 0; i < voices.size(); ++i) CHECK_NEAR(voicesNow[i], voices[i], 1e-3);
        for (const Track& t : s.p.tracks) CHECK(t.volumeDb <= 6.0f);
        CHECK(s.hear().level.samplePeakDb < 0);   // y sin máster que ponga el tope, no sale rota
    }
}

// Nueve instrumentos sueltos, todos igual de fuertes: lo que manda es lo que suman, no cada uno.
TEST(producer_mezcla_automatica_muchos_instrumentos_no_tapan_la_voz) {
    Song s;
    s.add("Batería", TrackRole::Drums, plays(10, 0.7, 60, 0));
    s.add("Bajo", TrackRole::Bass, plays(10, 0.7, 82, 0.2));
    static const char* const names[] = {"Piano", "Guitarra", "Cuerdas", "Órgano", "Sinte", "Arpa", "Marimba"};
    for (size_t i = 0; i < 7; ++i) s.add(names[i], TrackRole::Other, plays(10, 0.5, 196 * std::pow(2, double(i) / 5), 0.8));
    const std::string voice = s.add("Voz", TrackRole::LeadVocal, sings(10, 0.6));
    const double before = s.clear();
    s.mix();
    const ear::Song now = s.hear();
    const double after = ear::clarity(now.voice, now.rest).index;
    std::printf("  [info] se entendía %.0f y ahora %.0f; pico %.1f\n", 100 * before, 100 * after, now.level.samplePeakDb);
    CHECK(before < 0.45 && after >= 0.54);
    CHECK(now.level.samplePeakDb < 0);
    CHECK(s.fader(voice) > s.fader(s.p.tracks[2].id) + 6);
}

// Cuatro pistas de una canción ya mezclada: se quedan como vienen entre ellas. Si una se ha ido de madre, solo se corrige esa.
TEST(producer_mezcla_automatica_pistas_importadas) {
    const auto load = [](Song& s, double piano) {
        s.add("Batería", TrackRole::Drums, plays(10, 0.7, 60, 0.1), -2);
        s.add("Bajo", TrackRole::Bass, plays(10, 0.7, 82, 0.2), -4);
        s.add("Piano", TrackRole::Other, plays(10, 0.5, 262, 0.7), -9 + piano);
        s.add("Voz", TrackRole::LeadVocal, sings(10, 0.6), -1);
    };
    Song good, loud;
    load(good, 0), load(loud, 15);
    good.mix();
    const auto apart = [](const Song& s, size_t a, size_t b) { return double(s.p.tracks[a].volumeDb - s.p.tracks[b].volumeDb); };
    CHECK_NEAR(apart(good, 0, 1), 2, 0.01);
    CHECK_NEAR(apart(good, 0, 2), 7, 0.01);
    CHECK(good.clear() >= 0.54 && good.hear().level.samplePeakDb < 0);
    const double before = loud.clear();
    loud.mix();
    std::printf("  [info] piano %+.1f respecto a la batería; se entendía %.0f y ahora %.0f\n", -apart(loud, 0, 2), 100 * before, 100 * loud.clear());
    CHECK_NEAR(apart(loud, 0, 1), 2, 0.01);
    CHECK(apart(loud, 0, 2) > 1 && apart(loud, 0, 2) < 12);
    CHECK(loud.clear() >= 0.54);
}

// Para medir una pista no se calculan las demás, pero suena igual: con su compresor movido por el bombo, y un grupo con sus buses.
TEST(producer_mezcla_automatica_mide_solo_lo_que_suena) {
    Sung s;
    Track& bass = *s.p.findTrack(s.beat[1]);
    edit::addEffect(bass.inserts, FxType::Compressor);
    bass.inserts.back().sidechain = s.beat[0];
    bass.inserts.back().params[fxp::CompThr] = -40;
    const std::string bus = edit::addBus(s.p, "Música");
    for (size_t i = 4; i < s.beat.size(); ++i) s.p.findTrack(s.beat[i])->outputBus = bus;
    s.p.findBus(bus)->volumeDb = -5;
    edit::addBus(s.p, "Otro");
    const auto render = [&](const Project& p) {
        TrackSlots slots;
        const auto g = buildRenderGraph(p, s.pool, slots);
        return renderOffline(*g, 0, s.p.contentEnd());
    };
    const auto apart = [](const AudioBuffer& a, const AudioBuffer& b) {
        float d = 0;
        for (size_t c = 0; c < 2; ++c)
            for (size_t i = 0; i < a.channels[c].size(); ++i) d = std::max(d, std::fabs(a.channels[c][i] - b.channels[c][i]));
        return double(d);
    };
    const auto muted = [&](const std::vector<std::string>& on) {
        Project p = s.p;
        for (Track& t : p.tracks) t.mute = std::find(on.begin(), on.end(), t.id) == on.end();
        return p;
    };
    const Project solo = autoMixSoloProject(s.p, s.beat[1]);
    Project whole = muted({s.beat[1]});
    whole.findTrack(s.beat[1])->volumeDb = 0;
    CHECK(apart(*render(solo), *render(whole)) < 1e-6);
    int kept = 0;
    for (const Track& t : solo.tracks) kept += !t.clips.empty();
    CHECK(kept == 2 && solo.buses.empty());   // el bajo y el bombo que lo mueve
    const AutoMixPrep prep = prepareAutoMix(s.p);
    const Project group = autoMixSoloProject(s.p, prep.measure[0]);
    CHECK(apart(*render(group), *render(muted(s.beat))) < 1e-6);
    CHECK(group.buses.size() == 1);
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
