// SURGE PRODUCER (fase 10): interprete de ordenes en espanol y mezcla automatica.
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

namespace {

ProducerContext ctx3() {
    ProducerContext c;
    c.hasProject = true;
    c.tracks = {{"t1", "Voz principal", TrackRole::LeadVocal, false, true, false, false, 0.0f, 0.0f},
                {"t2", "Beat", TrackRole::Instrumental, false, true, false, false, -3.0f, 0.0f},
                {"t3", "Coro final", TrackRole::Harmonies, false, true, false, false, 0.0f, 0.0f},
                {"t4", "Adlibs", TrackRole::Adlibs, false, true, true, false, -2.0f, 0.0f}};
    c.selectedTrack = "t2";
    return c;
}

std::string dump(const ProducerPlan& p) {
    std::string s;
    for (const auto& st : p.steps) s += st.command + "(" + st.arg + ") ";
    for (const auto& pr : p.problems) s += "[!" + pr + "] ";
    return s;
}

// Comprueba que el plan es exactamente esa secuencia de "comando(arg)".
void expectPlan(const char* text, const std::string& want, const ProducerContext& c) {
    ProducerPlan p = producerInterpret(text, c);
    std::string got;
    for (const auto& st : p.steps) got += st.command + "(" + st.arg + ") ";
    if (!got.empty()) got.pop_back();
    if (got != want) std::printf("  \"%s\"\n    esperado: %s\n    obtenido: %s\n", text, want.c_str(), dump(p).c_str());
    CHECK(got == want);
    for (const auto& st : p.steps) CHECK(!st.text.empty());
}

}  // namespace

TEST(producer_normaliza_tildes_y_signos) {
    CHECK(producerNormalize("¿Súbele 2,5 dB a la VOZ?") == "subele 2,5 db a la voz");
    CHECK(producerNormalize("Añade compresión, ¡ya!") == "anade compresion, ya");
    CHECK(producerNormalize("Do# menor") == "do# menor");
}

TEST(producer_volumen_relativo_absoluto_y_varias_pistas) {
    auto c = ctx3();
    expectPlan("sube la voz 2 dB", "track.select(t1) track.set_volume(2)", c);
    expectPlan("Bájale 3 dB al beat", "track.set_volume(-6)", c);  // el beat ya esta seleccionado y en -3
    expectPlan("pon el volumen del coro final a -8", "track.select(t3) track.set_volume(-8)", c);
    expectPlan("sube la voz y el coro 1,5 dB", "track.select(t1) track.set_volume(2) track.select(t3) track.set_volume(1.5)", c);
    expectPlan("baja el master 2 db", "mixer.master_volume(-2)", c);
    expectPlan("sube todas las voces 1 dB",
               "track.select(t1) track.set_volume(1) track.select(t3) track.set_volume(1) track.select(t4) track.set_volume(-1)", c);
    // El fader no pasa de +6 dB: se avisa.
    ProducerPlan p = producerInterpret("sube la voz 10 db", c);
    CHECK(p.steps.size() == 2 && p.steps[1].arg == "6");
    CHECK(p.problems.size() == 1);
}

TEST(producer_efectos_reverb_por_envio_y_cadena_de_voz) {
    auto c = ctx3();
    expectPlan("ponle reverb a la voz", "track.select(t1) track.send_reverb(-14)", c);
    expectPlan("añade compresor y de-esser a la voz", "track.select(t1) fx.add(compressor) fx.add(deesser)", c);
    expectPlan("ponle autotune al coro final", "track.select(t3) fx.add(tune)", c);
    expectPlan("procesa la voz", "track.select(t1) fx.vocal_chain()", c);
    expectPlan("pon un limitador en el master", "fx.master_limiter()", c);
    expectPlan("ponle delay a la voz y al coro", "track.select(t1) fx.add(delay) track.select(t3) fx.add(delay)", c);
    // "bajo" es el instrumento, no "bajar".
    ProducerContext c2 = c;
    c2.tracks.push_back({"t5", "808", TrackRole::Bass, false, true, false, false, 0.0f, 0.0f});
    expectPlan("silencia el bajo", "track.select(t5) track.mute()", c2);
    expectPlan("sube el bajo 2 db", "track.select(t5) track.set_volume(2)", c2);
}

TEST(producer_crear_pistas_con_nombre_y_seguir_con_ellas) {
    auto c = ctx3();
    expectPlan("Crea una pista de voz llamada Puente Final y ponle reverb", "track.create_vocal(Puente Final) track.send_reverb(-14)", c);
    expectPlan("añade una pista de sinte", "track.create_synth()", c);
    expectPlan("crea 2 pistas de coros", "track.create_vocal(Coros) track.create_vocal(Coros)", c);
    // "anade reverb a la pista de voz" no crea una pista.
    expectPlan("añade reverb a la pista de voz", "track.select(t1) track.send_reverb(-14)", c);
}

TEST(producer_master_exportar_tempo_tonalidad_y_transporte) {
    auto c = ctx3();
    expectPlan("masteriza para Spotify", "master.auto(streaming)", c);
    expectPlan("masterízalo fuerte para el club", "master.auto(loud)", c);
    expectPlan("exporta en mp3", "render.export(mp3) render.run()", c);
    expectPlan("exporta la canción en wav de 16 bits", "render.export(wav16) render.run()", c);
    expectPlan("pon el tempo a 95", "project.set_tempo(95)", c);
    expectPlan("la tonalidad es la menor", "project.set_key(Am)", c);
    expectPlan("tonalidad do sostenido menor", "project.set_key(C#m)", c);
    expectPlan("cambia la tonalidad a F#m", "project.set_key(F#m)", c);
    expectPlan("reproduce desde el principio", "transport.seek(0) transport.play()", c);
    expectPlan("para", "transport.stop()", c);
    expectPlan("ve al 1:20", "transport.seek(1:20)", c);
    expectPlan("deshaz", "history.undo()", c);
    expectPlan("panea el coro final a la izquierda 30", "track.select(t3) track.set_pan(-30)", c);
    expectPlan("quita el silencio de los adlibs", "track.select(t4) track.mute()", c);
    expectPlan("silencia los adlibs", "", c);  // ya estan silenciados: nada que hacer
    expectPlan("separa la voz del beat", "view.stems()", c);
    expectPlan("guarda el proyecto", "project.save()", c);
    expectPlan("renombra el beat como Beat Final", "track.rename(Beat Final)", c);
}

TEST(producer_produccion_completa_y_combinaciones) {
    auto c = ctx3();
    expectPlan("produce la canción", "producer.auto(streaming)", c);
    expectPlan("mezcla la canción y masteriza para Apple", "producer.auto(apple)", c);
    expectPlan("mézclalo sin mastering", "producer.auto(none)", c);
    expectPlan("sube la voz 1 dB, ponle reverb y exporta en mp3",
               "track.select(t1) track.set_volume(1) track.send_reverb(-14) render.export(mp3) render.run()", c);
    ProducerPlan p = producerInterpret("mezcla la canción y masteriza para Apple", c);
    CHECK(p.steps.size() == 1 && p.steps[0].text.find("Apple") != std::string::npos);
}

TEST(producer_explica_lo_que_no_puede) {
    auto c = ctx3();
    ProducerPlan p = producerInterpret("haz que suene como un disco de oro", c);
    CHECK(p.steps.empty());
    CHECK(!p.problems.empty() || !p.reply.empty());
    p = producerInterpret("ayuda", c);
    CHECK(p.steps.empty() && !p.reply.empty());
    ProducerContext none;
    p = producerInterpret("sube la voz 2 dB", none);
    CHECK(p.steps.empty() && !p.problems.empty());
    // Web: sin MP3 ni separacion.
    ProducerContext w = c;
    w.web = true;
    p = producerInterpret("exporta en mp3", w);
    CHECK(p.steps.empty() && !p.problems.empty());
    // Sin pista de ese papel: lo dice.
    p = producerInterpret("sube la bateria 2 dB", c);
    CHECK(p.steps.empty() && !p.problems.empty());
    // Proyecto vacio: no se puede producir.
    ProducerContext e;
    e.hasProject = true;
    p = producerInterpret("produce la cancion", e);
    CHECK(p.steps.empty() && !p.problems.empty());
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
    applyAutoMix(real, prep.planned);
    CHECK(real.buses.size() == 1);
    CHECK(real.findTrack(tv)->inserts.size() == 4);
    CHECK_NEAR(real.findTrack(tv)->volumeDb, prep.planned.findTrack(tv)->volumeDb, 1e-6);
    CHECK(real.findTrack(tv)->sends.size() == 1 && real.findBus(real.findTrack(tv)->sends[0].busId));
    CHECK(real.tracks.size() == 3);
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
    applyAutoMix(p, prep.planned);
    CHECK(p.findTrack(id)->role == TrackRole::LeadVocal);
}

TEST(producer_mezcla_automatica_sin_audio_da_error) {
    Project p;
    edit::addTrack(p, "Voz", TrackRole::LeadVocal);
    AutoMixPrep prep = prepareAutoMix(p);
    CHECK(!prep.ok);
    CHECK(!prep.error.empty());
}

TEST(producer_voz_inteligente) {
    const ProducerContext c = ctx3();
    expectPlan("analiza la voz", "track.select(t1) vocal.analyze()", c);
    expectPlan("analiza la voz principal", "track.select(t1) vocal.analyze()", c);
    expectPlan("cadena de voz para reggaeton con afinacion", "track.select(t1) vocal.chain(urbano afinar)", c);
    expectPlan("procesa la voz estilo pop", "track.select(t1) vocal.chain(pop)", c);
    expectPlan("cadena de voz para el coro estilo rnb", "track.select(t3) vocal.chain(rnb)", c);
    // Sin estilo sigue siendo la cadena basica de siempre.
    expectPlan("cadena de voz en la voz principal", "track.select(t1) fx.vocal_chain()", c);
    // "analiza" sin voz sigue midiendo el clip.
    expectPlan("analiza el clip", "audio.analyze()", c);
}

TEST(producer_dobles_y_armonias) {
    const ProducerContext c = ctx3();
    expectPlan("ponle dobles a la voz", "track.select(t1) vocal.parts(dobles)", c);
    expectPlan("haz una armonia a la tercera", "track.select(t1) vocal.parts(tercera)", c);
    expectPlan("crea dobles en el coro", "track.select(t3) vocal.parts(dobles)", c);
    // Cada orden es un paso; la segunda hereda la pista de la primera.
    expectPlan("ponle dobles al coro y una armonia a la quinta", "track.select(t3) vocal.parts(dobles) vocal.parts(quinta)",
               c);
    expectPlan("armonia una tercera abajo", "track.select(t1) vocal.parts(tercera-abajo)", c);
    expectPlan("ponle armonias", "track.select(t1) vocal.parts(tercera)", c);
    // Duplicar una pista sigue siendo duplicar.
    expectPlan("duplica la voz principal", "track.select(t1) track.duplicate()", c);
}

TEST(producer_composicion_por_frases) {
    auto c = ctx3();
    expectPlan("haz una batería de reggaetón", "compose.drums(reggaeton)", c);
    expectPlan("hazme un beat de trap", "compose.drums(trap)", c);
    expectPlan("crea acordes I V vi IV", "compose.chords(I V vi IV)", c);
    expectPlan("pon unos acordes de pop en arpegio", "compose.chords(I V vi IV @arpegio)", c);
    expectPlan("ponle una melodía tranquila", "compose.melody(pocas)", c);
    expectPlan("crea acordes y una linea de bajo y luego una bateria de house",
               "compose.chords() compose.bass() compose.drums(house)", c);
    expectPlan("compón una canción de reggaeton", "compose.all(reggaeton)", c);
    expectPlan("haz otra melodia", "compose.melody(otra)", c);
    // Con la tonalidad del proyecto en menor, los grados en minusculas se leen en menor.
    c.key = "La menor";
    expectPlan("crea la progresion i vi iii vii", "compose.chords(i VI III VII)", c);
    expectPlan("haz acordes lam fa do sol", "compose.chords(lam fa do sol)", c);
    expectPlan("haz unos acordes tristes", "compose.chords(VI III VII i)", c);
    // "en la menor" no es el acorde La.
    expectPlan("haz acordes en la menor", "compose.chords()", c);
    // No se confunde con otras ordenes.
    expectPlan("pon el bajo a -3 dB", "", c);
    expectPlan("crea una pista de batería", "track.create(Bateria)", c);  // pista de audio, como antes
    expectPlan("crea una pista de caja de ritmos", "track.create_drums()", c);
    expectPlan("abre la composicion", "view.compose()", c);
}

TEST(producer_edicion_por_frases) {
    auto c = ctx3();
    expectPlan("quita los silencios de la voz", "track.select(t1) edit.strip_silence()", c);
    expectPlan("baja las respiraciones de la voz 8 dB", "track.select(t1) edit.breaths(-8)", c);
    expectPlan("baja las respiraciones de la voz", "track.select(t1) edit.breaths(-10)", c);
    expectPlan("quita las respiraciones de los adlibs", "track.select(t4) edit.breaths(quitar)", c);
    expectPlan("divide el beat por golpes y cuantizalo", "edit.split_transients(cuantizar)", c);
    expectPlan("trocea el beat", "edit.split_transients()", c);
    // Alinear: guia = la voz principal; sin nombrar, los dobles, armonias y adlibs.
    expectPlan("alinea los coros con la voz principal",
               "track.select(t3) edit.align(Voz principal) track.select(t4) edit.align(Voz principal)", c);
    expectPlan("alinea los adlibs con la voz principal", "track.select(t4) edit.align(Voz principal)", c);
    // "silencia" es otra cosa.
    expectPlan("silencia el beat", "track.mute()", c);
    expectPlan("abre la edicion inteligente", "view.smartedit()", c);
}

TEST(producer_plantillas_por_frases) {
    auto c = ctx3();
    expectPlan("empieza un proyecto de podcast", "project.template(podcast)", c);
    expectPlan("usa la plantilla de voz sobre beat", "project.template(voz)", c);
    expectPlan("plantilla para mezclar stems", "project.template(stems)", c);
    expectPlan("nuevo proyecto para hacer un beat desde cero", "project.template(beat)", c);
    // Crear una pista o preparar el proyecto no son plantillas.
    expectPlan("crea una pista de voz llamada Coro", "track.create_vocal(Coro)", c);
    expectPlan("crea una pista nueva en el proyecto", "track.create()", c);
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
        {"", "-"}, {"theremin", "-"}, {"piano de theremin", "-"}, {"de la", "-"}};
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
