// Entrenar una voz de principio a fin: lo que se pide al trabajador, lo que cuenta y lo que pregunta.
#include <fstream>

#include "services/util/sha256.h"
#include "services/voice/voice_auto.h"
#include "test_framework.h"

using namespace surge;
using namespace surge::voice;
using nlohmann::json;

static fs::path workFolder(const char* name) {
    const fs::path d = fs::temp_directory_path() / pathFromUtf8(std::string("surge_auto_") + name);
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d, ec);
    return d;
}

TEST(huella_sha256_con_los_ejemplos_de_la_norma) {
    CHECK(sha256("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    // Un millón de «a», a trozos de tamaño raro: el relleno y los restos tienen que cuadrar.
    Sha256 s;
    const std::string part(997, 'a');
    size_t left = 1000000;
    while (left > 0) {
        const size_t n = std::min(left, part.size());
        s.update(part.data(), n);
        left -= n;
    }
    CHECK(s.hex() == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    const fs::path d = workFolder("huella");
    std::ofstream(d / "permiso ñ.pdf", std::ios::binary) << "abc";
    std::string err;
    CHECK(sha256File(d / "permiso ñ.pdf", err) == sha256("abc") && err.empty());
    CHECK(sha256File(d / "no está.pdf", err).empty() && !err.empty());
}

static AutoDraft sample() {
    AutoDraft d;
    d.name = "Lucía";
    d.rights.basis = "own";
    d.rights.confirmed = true;
    d.rights.date = "2026-12-22T10:00:00";
    AutoSource a;
    a.path = "/audios/entrevista.wav", a.id = "a1", a.title = "Entrevista", a.seconds = 600;
    AutoSource b;
    b.path = "/audios/directo.mp3", b.wav = "/voz/fuentes/directo.wav", b.id = "a2", b.title = "Directo", b.treat = Treat::Music, b.seconds = 1200;
    d.sources = {a, b};
    return d;
}

TEST(voz_guiada_lo_elegido_va_y_vuelve) {
    AutoDraft d = sample();
    CHECK(draftMissing(d).empty() && d.seconds() == 1800 && d.freeId() == "a3");
    d.sources[0].state = "failed", d.sources[0].note = "No se puede leer.";
    const AutoDraft r = draftFromJson(json::parse(draftToJson(d).dump()));
    CHECK(r.name == "Lucía" && r.quality == "good" && r.rights.basis == "own" && r.rights.confirmed);
    CHECK(r.sources.size() == 2 && r.sources[1].treat == Treat::Music && r.sources[1].file() == "/voz/fuentes/directo.wav");
    CHECK(r.sources[0].state == "failed" && r.sources[0].note == "No se puede leer." && r.sources[1].state.empty());
    // Lo que no se entiende no rompe nada.
    CHECK(draftFromJson(json()).sources.empty() && draftFromJson(json::parse(R"({"quality":"loca","sources":[1,{"id":"x"}]})")).quality == "good");
    // Qué falta, en orden.
    AutoDraft m;
    CHECK(draftMissing(m) == "Ponle un nombre a la voz");
    m.name = "  ";
    CHECK(draftMissing(m) == "Ponle un nombre a la voz");
    m.name = "Ana";
    CHECK(draftMissing(m) == "Di de quién es esta voz");
    m.rights.basis = "written_permission";
    CHECK(draftMissing(m) == "Escribe de quién es la voz");
    m.rights.owner = "Ana";
    CHECK(draftMissing(m) == "Pega o adjunta el permiso");
    m.rights.document = "permiso.pdf";
    CHECK(draftMissing(m) == "Confirma que es cierto");
    m.rights.confirmed = true;
    CHECK(draftMissing(m) == "Añade al menos un audio" && draftMissing(m, true).empty());
    m.rights.basis = "open_license";
    CHECK(!draftMissing(m).empty() && draftMissing(m) != "Añade al menos un audio");
}

TEST(voz_guiada_permiso_con_la_huella_del_documento) {
    AutoDraft d = sample();
    json c;
    std::string err;
    CHECK(autoConsent(d, "/nada", c, err));
    CHECK(c["basis"] == "own" && c["voice_owner"] == "Lucía" && c["confirmed"] == true && c["date"] == "2026-12-22T10:00:00" && !c.contains("document"));
    d.rights.basis = "written_permission";
    d.rights.owner = "Ana Pérez";
    CHECK(!autoConsent(d, "/nada", c, err) && err == "Pega o adjunta el permiso");
    const fs::path dir = workFolder("permiso");
    d.rights.document = "permiso.pdf";
    CHECK(!autoConsent(d, dir, c, err) && err.find("documento") != std::string::npos);
    std::ofstream(dir / "permiso.pdf", std::ios::binary) << "abc";
    CHECK(autoConsent(d, dir, c, err));
    CHECK(c["voice_owner"] == "Ana Pérez" && c["document"]["sha256"] == sha256("abc") && c["document"]["path"] == pathToUtf8(dir / "permiso.pdf"));
    // Si al final es la voz propia, lo escrito para la otra persona no viaja ni se guarda.
    d.rights.basis = "own";
    CHECK(autoConsent(d, dir, c, err) && c["voice_owner"] == "Lucía" && !c.contains("document"));
    const json kept = rightsToJson(d.rights);
    CHECK(kept["voice_owner"] == "" && !kept.contains("document"));
    d.rights.basis = "open_license";
    CHECK(!autoConsent(d, dir, c, err));
}

TEST(voz_guiada_peticion_al_trabajador) {
    const fs::path root = workFolder("peticion");
    Training t;
    std::string err;
    CHECK(createTraining(root / "Entrenamientos", "Lucía", "", "40k", json::object(), t, err));
    CHECK(!isGuided(t));
    const AutoDraft d = sample();
    t.meta["auto"] = draftToJson(d);
    CHECK(isGuided(t));
    const Paths p = makePaths(root / "motor", root);
    json c;
    CHECK(autoConsent(d, t.dir, c, err));
    // La voz se guarda siempre en el mismo sitio, también al seguir otro día, y sin pisar una traída de fuera.
    fs::create_directories(root / "Voces");
    std::ofstream(root / "Voces" / "Lucía.surgevoice") << "otra";
    const fs::path out = autoOutput(t, root / "Voces");
    CHECK(pathToUtf8(out.filename()) == "Lucía (2).surgevoice");
    std::ofstream(out) << "ya hecha";
    CHECK(autoOutput(t, root / "Voces") == out);
    const json r = makeAutoRequest(p, t, d, c, out, "1.10", nullptr, false);
    CHECK(r["run_dir"] == pathToUtf8(t.dir) && r["quality"] == "good" && r["mode"] == "natural" && r["consent"]["basis"] == "own");
    CHECK(r["output"] == pathToUtf8(out) && !r.contains("answer") && !r.contains("stop_after"));
    CHECK(r["sources"].size() == 2 && r["sources"][0]["music"] == "auto" && r["sources"][1]["music"] == "yes");
    CHECK(r["sources"][1]["path"] == "/voz/fuentes/directo.wav" && r["sources"][1]["id"] == "a2");
    AutoDraft k = d;
    k.sources[0].treat = Treat::Keep;
    k.sources[1].treat = Treat::Noise;
    k.sources.push_back({});  // un clip que aún no se ha escrito no se manda
    const json q = makeAutoRequest(p, t, k, c, out, "1.10", {{"more_audio", "continue"}}, true);
    CHECK(q["sources"].size() == 2 && q["sources"][0]["music"] == "no" && q["sources"][0]["noise"] == "no" && q["sources"][0]["echo"] == "no");
    CHECK(q["sources"][1]["music"] == "no" && q["sources"][1]["noise"] == "yes");
    CHECK(q["answer"]["more_audio"] == "continue" && q["stop_after"] == "analyze");
}

// «Mis audios ya son la voz sola, sin instrumental»: para todos, y lo elegido a mano en uno manda en ese.
TEST(voz_guiada_audios_que_ya_son_la_voz_sola) {
    AutoDraft d;
    d.add("/a/cancion.mp3", "Canción", 200);
    d.add("/a/cancion (acapella).wav", "Canción (acapella)");
    CHECK(d.sources[0].id == "a1" && d.sources[1].id == "a2" && d.sources[0].seconds == 200 && d.sources[0].path == "/a/cancion.mp3");
    // Uno que ya lo dice en su nombre se marca solo, y se sabe que ha sido por eso.
    CHECK(d.treatOf(d.sources[0]) == Treat::Auto && !d.sources[0].named && d.treatOf(d.sources[1]) == Treat::Voice && d.sources[1].named && !d.sources[1].byHand);
    CHECK(d.needsSeparator());
    // La casilla vale para todos, también para lo que se añada después y para lo que aún está por bajar.
    d.alone = true;
    d.add("/a/otra.wav", "Otra");
    for (const auto& s : d.sources) CHECK(d.treatOf(s) == Treat::Voice);
    CHECK(!d.needsSeparator() && !d.needsSeparator({"Un vídeo cualquiera"}));
    // Lo elegido a mano manda en ese audio, aunque sea «Decide SURGE».
    d.sources[0].treat = Treat::Auto, d.sources[0].byHand = true;
    d.sources[2].treat = Treat::Keep, d.sources[2].byHand = true;
    CHECK(d.treatOf(d.sources[0]) == Treat::Auto && d.treatOf(d.sources[2]) == Treat::Keep && d.needsSeparator());
    // Se guarda y vuelve igual.
    AutoDraft r = draftFromJson(json::parse(draftToJson(d).dump()));
    CHECK(r.alone && r.sources.size() == 3 && r.sources[1].named && !r.sources[1].byHand && r.sources[0].byHand && !r.sources[0].named);
    CHECK(r.treatOf(r.sources[0]) == Treat::Auto && r.treatOf(r.sources[1]) == Treat::Voice && r.treatOf(r.sources[2]) == Treat::Keep);
    // Sin la casilla cada uno vuelve a lo suyo, y lo que está por bajar cuenta según su título.
    r.alone = false;
    CHECK(r.treatOf(r.sources[1]) == Treat::Voice && r.treatOf(r.sources[2]) == Treat::Keep);
    r.sources.erase(r.sources.begin());
    CHECK(!r.needsSeparator() && !r.needsSeparator({"Tema - vocals only"}) && r.needsSeparator({"Tema - vocals only", "Tema"}));
    // Un borrador de antes: sin casilla, y lo que no fuera «Decide SURGE» se había elegido a mano.
    const AutoDraft old = draftFromJson(json::parse(R"x({"name":"Ana","sources":[{"path":"/a.wav","treat":"auto","title":"Tema (acapella)"},{"path":"/b.wav","treat":"noise"},{"path":"/c.wav","treat":"lo que sea"}]})x"));
    CHECK(!old.alone && !old.sources[0].byHand && old.treatOf(old.sources[0]) == Treat::Auto && old.sources[1].byHand && old.sources[2].treat == Treat::Auto);
    CHECK(std::string(treatLabel(Treat::Voice)) == "Ya es la voz sola" && std::string(treatLabel(Treat::Auto)) == "Decide SURGE");

    // Al trabajador: no hay música que quitar; del ruido y del eco decide él.
    Training t;
    t.meta = json::object();
    const json q = makeAutoRequest(Paths(), t, d, json(), "/v.surgevoice", "1", json(), false)["sources"];
    CHECK(q[1] == json::parse(R"x({"path":"/a/cancion (acapella).wav","id":"a2","title":"Canción (acapella)","music":"no","noise":"auto","echo":"auto","alone":true})x"));
    CHECK(q[0]["music"] == "auto" && !q[0].contains("alone") && q[2]["music"] == "no" && q[2]["echo"] == "no" && !q[2].contains("alone"));
    // Lo que cuenta de cada uno: si suena música debajo, se ve en su fila y se recuerda al volver a abrir.
    AutoStatus st;
    CHECK(st.apply(json::parse(R"({"event":"auto","phase_index":2,"sources":[{"id":"a2","state":"ready","state_text":"Escuchado","warn":"Suena música debajo: se le quita"}]})"), d.sources));
    CHECK(d.sources[1].warn == "Suena música debajo: se le quita" && draftFromJson(draftToJson(d)).sources[1].warn == d.sources[1].warn);
}

TEST(voz_guiada_cambiar_la_casilla_a_medias_se_nota) {
    const fs::path dir = workFolder("casilla");
    std::string err;
    CHECK(writeFileAtomic(dir / "auto.json", R"({"sources":[
        {"path":"/a/voz.wav","opts":{"music":"auto","noise":"auto","echo":"auto"},"report":{"music":null}},
        {"path":"/a/tema.wav","opts":{"music":"auto","noise":"auto","echo":"auto"},"report":{"music":{"db":-3.0,"share":1.0}}},
        {"path":"/a/sola.wav","opts":{"music":"no","noise":"auto","echo":"auto","alone":true},"report":{"music":null}},
        {"path":"/a/marcada.wav","opts":{"music":"no","noise":"auto","echo":"auto","alone":true},"as":{"music":"yes","noise":"auto","echo":"auto"},"report":{"music":{"db":-3.0,"share":1.0}}},
        {"path":"/a/antiguo.wav"}]})", err));
    const AutoState a = readAutoState(dir);
    CHECK(a.knows("/a/voz.wav") && !a.changed("/a/voz.wav", Treat::Auto) && a.changed("/a/voz.wav", Treat::Voice) && a.changed("/a/voz.wav", Treat::Noise));
    // En esa ya se oyó música: marcarla como voz sola no cambia nada, sigue siendo una canción.
    CHECK(!a.changed("/a/tema.wav", Treat::Voice) && !a.changed("/a/tema.wav", Treat::Auto) && a.changed("/a/tema.wav", Treat::Keep));
    CHECK(!a.changed("/A/sola.wav", Treat::Voice) && a.changed("/a/sola.wav", Treat::Auto));
    // Se hizo con «Quitar la música» y luego se marcó como voz sola: volver a lo de antes tampoco es un cambio.
    CHECK(!a.changed("/a/marcada.wav", Treat::Voice) && !a.changed("/a/marcada.wav", Treat::Music) && a.changed("/a/marcada.wav", Treat::Auto));
    CHECK(!a.changed("/a/antiguo.wav", Treat::Voice) && !a.changed("/a/no esta.wav", Treat::Voice) && !a.changed("", Treat::Voice));
}

TEST(voz_guiada_progreso_y_curva) {
    AutoDraft d = sample();
    AutoStatus st;
    CHECK(!st.apply(json::parse(R"({"event":"progress","value":0.5})"), d.sources) && !st.apply(json(), d.sources));
    CHECK(st.apply(json::parse(R"({"event":"auto","phase":"clean","phase_index":3,"phases":7,"phase_value":0.4,"value":0.2,"eta_seconds":5400,
        "eta_text":"Quedan como mucho 1 hora y 30 minutos.","message":"Limpiando «Directo».","good_seconds":120,"goal_seconds":900,
        "sources":[{"id":"a2","state":"cleaning","state_text":"Limpiando","seconds":1201,"value":0.3,"good_seconds":80,"regular_seconds":10,"note":"Lleva música."}]})"),
                   d.sources));
    CHECK(st.phase == 3 && st.phaseValue == 0.4 && st.eta == 5400 && st.good == 120 && st.goal == 900 && st.finished.empty());
    CHECK(d.sources[1].working() && d.sources[1].seconds == 1201 && d.sources[1].good == 80 && d.sources[1].note == "Lleva música.");
    CHECK(d.sources[0].state.empty() && !d.sources[0].working());
    // Todavía sin medir: no se inventa un tiempo.
    CHECK(st.apply(json::parse(R"({"event":"auto","phase_index":1,"value":0,"eta_seconds":null,"eta_text":"Calculando cuánto va a tardar."})"), d.sources));
    CHECK(st.eta < 0 && st.etaText == "Calculando cuánto va a tardar.");
    // Los pasos no son vueltas terminadas, aunque repitan la última medida.
    CHECK(st.apply(json::parse(R"({"event":"auto","phase_index":6,"train":{"epoch":2,"epochs":80,"step":5,"val_conv":0.5,"val_start":0.6}})"), d.sources));
    CHECK(st.epoch == 2 && st.epochs == 80 && st.finished.empty());
    CHECK(st.apply(json::parse(R"({"event":"auto","phase_index":6,"train":{"epoch":2,"epochs":80,"val_conv":0.45,"val_start":0.6,"best_epoch":2,
        "preview":"/v/preview.wav","preview_real":"/v/preview_real.wav"}})"), d.sources));
    CHECK(st.finished.size() == 1 && st.preview == "/v/preview.wav" && st.previewReal == "/v/preview_real.wav");
    json h = json::array();
    addEpoch(h, json::parse(R"({"epoch":1,"val_conv":0.6,"val_start":0.6,"best_epoch":1})"));
    addEpoch(h, st.finished[0]);
    addEpoch(h, json::parse(R"({"epoch":3,"val_conv":0.9,"val_start":0.6,"best_epoch":2})"));
    addEpoch(h, json::parse(R"({"epoch":3,"val_conv":0.42,"val_start":0.6,"best_epoch":3})"));  // se repitió al seguir otro día
    CHECK(h.size() == 3);
    const auto c = learningCurve(h);
    CHECK(c.size() == 3 && std::abs(c[0]) < 1e-6 && std::abs(c[1] - 0.25f) < 1e-5 && std::abs(c[2] - 0.3f) < 1e-5);
    CHECK(learningCurve(json()).empty());
}

TEST(voz_guiada_preguntas_y_respuestas) {
    AutoQuestion q;
    CHECK(parseQuestion(json::parse(R"({"event":"need","what":"speaker","multiple":true,"message":"Se oyen 2 voces distintas.","speakers":[
        {"id":"voz_1","seconds":400,"tone_hz":120,"chosen_before":false,"samples":[{"path":"/m/1.wav","title":"Entrevista","at":"1:20","seconds":6.5}]},
        {"id":"voz_2","seconds":90,"tone_hz":210,"chosen_before":true,"samples":[]}]})"), q));
    CHECK(q && q.speakers.size() == 2 && q.speakers[0].samples[0].at == "1:20" && q.speakers[1].chosen);
    CHECK(speakerAnswer(q)["speaker"] == json::array({"voz_2"}));
    q.speakers[1].chosen = false;
    CHECK(speakerAnswer(q).is_null());
    q.speakers[0].chosen = q.speakers[1].chosen = true;
    // Se guarda por si se cierra el programa con la pregunta en pantalla.
    AutoQuestion r;
    CHECK(parseQuestion(json::parse(questionToJson(q).dump()), r) && r.speakers.size() == 2 && r.speakers[0].samples.size() == 1);
    CHECK(speakerAnswer(r)["speaker"].size() == 2);
    CHECK(parseQuestion(json::parse(R"({"event":"need","what":"more_audio","message":"Solo hay 2 min.","usable_seconds":120,"can_continue":true})"), q));
    CHECK(q.canContinue && q.usable == 120 && q.speakers.empty());
    CHECK(parseQuestion(json::parse(R"({"event":"need","what":"stems_model","message":"Hace falta descargar...","download_mb":80})"), q) && q.megabytes == 80);
    CHECK(!parseQuestion(json::parse(R"({"event":"need","what":"otra cosa"})"), q) && !q);
    // Al añadir canciones, los grupos nuevos vienen marcados y los que ya se quitaron siguen quitados.
    CHECK(parseQuestion(json::parse(R"({"event":"need","what":"speaker","songs":true,"message":"x","speakers":[{"id":"C","seconds":80,"chosen_before":false,"new":true},{"id":"A","seconds":90,"chosen_before":true},{"id":"B","seconds":40,"chosen_before":false}]})"), q));
    CHECK(q.speakers[0].chosen && q.speakers[1].chosen && !q.speakers[2].chosen);
    CHECK(parseQuestion(json::parse(questionToJson(q).dump()), q) && q.speakers[0].chosen && !q.speakers[2].chosen);
    // Con canciones vienen todas marcadas, para quitar las que no; y lo que se quita sigue quitado al volver a abrir.
    CHECK(parseQuestion(json::parse(R"({"event":"need","what":"speaker","songs":true,"message":"x","speakers":[{"id":"A","seconds":90,"sources":["1","2"]},{"id":"B","seconds":40,"sources":["3"]}]})"), q));
    CHECK(q.songs && q.speakers[0].chosen && q.speakers[1].chosen && q.speakers[0].audios == 2);
    q.speakers[0].chosen = q.speakers[1].chosen = false;
    CHECK(parseQuestion(json::parse(questionToJson(q).dump()), r) && r.songs && !r.speakers[0].chosen && !r.speakers[1].chosen && r.speakers[0].audios == 2);
    // Falta voz por algo que se contestó antes.
    CHECK(parseQuestion(json::parse(R"({"event":"need","what":"more_audio","message":"x","usable_seconds":50,"apart_seconds":300,"no_stems":true})"), q));
    CHECK(q.apart == 300 && q.noStems && !q.canContinue);
    CHECK(!parseQuestion(json::parse(R"({"event":"need","what":"speaker","speakers":[]})"), q) && !parseQuestion(json(), q));
    CHECK(questionToJson(AutoQuestion{}).is_null());
}

TEST(voz_guiada_final_y_tiempos) {
    AutoDone f;
    CHECK(parseDone(json::parse(R"({"status":"done","output":"/v/Lucía.surgevoice","message":"Tu voz está lista.","voice_seconds":812,"phrases":190,
        "epochs":44,"best_epoch":38,"stopped_early":true,"preview":"/p.wav","tips":["Con más audio saldría mejor.",3]})"), f));
    CHECK(f.output == "/v/Lucía.surgevoice" && f.stopped && f.bestEpoch == 38 && f.tips.size() == 1 && f.preview == "/p.wav" && f.previewReal.empty());
    CHECK(!parseDone(json::parse(R"({"status":"paused"})"), f) && !parseDone(json(), f) && !parseDone(json::parse(R"({"status":"done"})"), f));
    auto q = autoQualities();
    CHECK(q.size() == 3 && q[1].id == "good" && q[1].eta < 0);
    readQualityTimes(json::parse(R"({"status":"plan","qualities":[{"id":"fast","minutes":5,"eta_seconds":3600},{"id":"best","minutes":40,"eta_seconds":36000},{"id":"x"}]})"), q);
    CHECK(q[0].eta == 3600 && q[1].eta < 0 && q[2].eta == 36000);
}

TEST(voz_a_medias_no_se_empieza_de_cero) {
    const fs::path dir = workFolder("a medias");
    std::error_code ec;
    fs::create_directories(dir / "checkpoints", ec);
    std::string err;
    CHECK(!readAutoState(dir).half && readAutoState(dir).stems.empty());   // recién creada
    const auto put = [&](const std::string& text) { return writeFileAtomic(dir / "auto.json", text, err); };
    CHECK(put(R"({"dataset":{"done":true},"train":{"global_step":120,"last":{"epoch":12}},"trained":null,"accepted":{"stems_model":"skip"},"sources":[{"path":"C:\\Cosas\\Uno.wav"}]})"));
    CHECK(!readAutoState(dir).half);   // sin punto de control no hay nada que seguir
    CHECK(writeFileAtomic(dir / "checkpoints" / "latest.pt", "x", err));
    const AutoState a = readAutoState(dir);
    CHECK(a.half && a.epochs == 12 && a.stems == "skip" && a.knows("c:/cosas/UNO.wav") && !a.knows("C:/Cosas/Dos.wav"));
    CHECK(put(R"({"dataset":{"done":true},"train":{"global_step":120},"trained":{"goal":600}})") && !readAutoState(dir).half);   // terminada
    CHECK(put(R"({"dataset":{"done":false},"train":null})") && !readAutoState(dir).half);
    CHECK(put("esto no es json") && !readAutoState(dir).half);
    // Pedido «empezar otra vez», ya no hay nada a medias, aunque se pause antes de llegar a borrar lo de antes.
    CHECK(put(R"({"dataset":{"done":true},"train":{"global_step":120},"restart":false})") && readAutoState(dir).half);
    CHECK(put(R"({"dataset":{"done":true},"train":{"global_step":120},"restart":true})") && !readAutoState(dir).half && readAutoState(dir).again);
    CHECK(put(R"({"dataset":{"done":true},"train":{"global_step":0},"restart":true})") && !readAutoState(dir).again);   // sin nada que recuperar
    // Con qué se limpió: la 1.14 no lo apuntaba, y siempre era el ligero. Lo que no lleva música da igual.
    const auto cleaned = [&](const char* first, const char* second) {
        const auto one = [&](const char* name, const char* rest) { return "{\"path\":" + json(pathToUtf8(dir / name)).dump() + rest + "}"; };
        return put("{\"sources\":[" + one("a.wav", first) + "," + one("b.wav", second) + "]}") && readAutoState(dir).oldClean;
    };
    CHECK(!cleaned(",\"sep\":[false,true]", ""));   // el original ya no está: no se puede limpiar otra vez
    std::ofstream(dir / "a.wav") << "x";
    std::ofstream(dir / "b.wav") << "x";
    CHECK(cleaned(",\"sep\":[false,true]", ""));
    CHECK(!cleaned(",\"sep\":[false,true],\"with\":\"roformer\"", ",\"sep\":[false],\"with\":\"htdemucs\""));
    // Empezar otra vez solo viaja si se ha pedido.
    AutoDraft d;
    Training t;
    t.meta = json::object();
    CHECK(!makeAutoRequest(Paths(), t, d, json(), dir, "1", json(), false).contains("restart"));
    CHECK(makeAutoRequest(Paths(), t, d, json(), dir, "1", json(), false, true).value("restart", false));
}
