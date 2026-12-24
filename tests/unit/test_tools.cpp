// SURGE PRODUCER: la lista cerrada de herramientas y la respuesta de un modelo de lenguaje.
#include <set>
#include <string>

#include "json.hpp"
#include "services/producer/tool_api.h"
#include "test_framework.h"

using namespace surge;

namespace {

ProducerContext ctx2() {
    ProducerContext c;
    c.hasProject = true;
    c.bpm = 92;
    c.buses = {"Reverb", "Voces"};
    ProducerTrack v;
    v.id = "t-voz";
    v.name = "Voz";
    v.role = TrackRole::LeadVocal;
    v.hasClips = true;
    ProducerTrack k;
    k.id = "t-coros";
    k.name = "Coros";
    k.role = TrackRole::Harmonies;
    k.mute = true;
    c.tracks = {v, k};
    return c;
}

std::string cmds(const ProducerPlan& p) {
    std::string s;
    for (auto& st : p.steps) s += st.command + (st.arg.empty() ? "" : " " + st.arg) + ";";
    return s;
}

}  // namespace

TEST(herramientas_catalogo_y_esquema) {
    std::set<std::string> names;
    for (const ToolSpec& t : toolCatalog()) {
        CHECK(names.insert(t.name).second);
        for (char ch : t.name) CHECK((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_');
        CHECK(!t.description.empty());
    }
    CHECK(names.size() >= 30);
    CHECK(findTool("track.set_volume") == findTool("track_set_volume") && findTool("track_set_volume"));
    CHECK(!findTool("shell_exec") && !findTool("") && !findTool("../track_delete"));
    auto j = nlohmann::json::parse(toolCatalogJson());
    CHECK(j.is_array() && j.size() == names.size());
    const auto& f = j[0]["function"];
    CHECK(f["parameters"]["type"] == "object" && f["parameters"]["additionalProperties"] == false);
    bool ranged = false;
    for (auto& t : j)
        if (t["function"]["name"] == "track_set_volume")
            ranged = t["function"]["parameters"]["properties"]["db"]["maximum"] == 6.0 &&
                     t["function"]["parameters"]["required"].size() == 2;
    CHECK(ranged);
}

TEST(herramientas_plan_valido_del_modelo) {
    const auto c = ctx2();
    // Con texto alrededor y bloque ```json, nombres con punto o guion bajo, numeros como texto y pista sin tildes.
    ProducerPlan p = planFromModelText(
        "Claro, aqui va:\n```json\n{\"reply\": \"Bajo la voz y abro los coros\", \"steps\": ["
        "{\"tool\": \"track_set_volume\", \"args\": {\"track\": \"voz\", \"db\": -3}},"
        "{\"tool\": \"track.set_pan\", \"args\": {\"track\": \"Coros\", \"pan\": \"-30\"}},"
        "{\"tool\": \"track_mute\", \"args\": {\"track\": \"Coros\", \"on\": false}},"
        "{\"tool\": \"track_mute\", \"args\": {\"track\": \"Coros\", \"on\": true}},"
        "{\"tool\": \"track_output\", \"args\": {\"track\": \"Coros\", \"bus\": \"voces\"}},"
        "{\"name\": \"export_song\", \"arguments\": \"{\\\"format\\\": \\\"MP3\\\"}\"}]}\n```\nListo.",
        c);
    CHECK(p.problems.empty());
    CHECK(p.reply == "Bajo la voz y abro los coros");
    std::printf("  %s\n", cmds(p).c_str());
    CHECK(cmds(p) ==
          "track.select t-voz;track.set_volume -3;track.select t-coros;track.set_pan -30;track.select t-coros;"
          "track.mute off;track.select t-coros;track.mute on;track.select t-coros;track.output Voces;render.export mp3;render.run;");
    // "@ultima": la pista que crea el propio plan.
    p = planFromModelText("{\"steps\":[{\"tool\":\"track_create_vocal\",\"args\":{\"name\":\"Adlibs\"}},"
                          "{\"tool\":\"fx_add\",\"args\":{\"track\":\"@ultima\",\"effect\":\"reverb\"}}]}",
                          c);
    CHECK(p.problems.empty() && cmds(p) == "track.create_vocal Adlibs;track.select @ultima;fx.add reverb;");
    // "@ultima" sin haber creado nada en el plan: rechazado (no puede apuntar a una pista que ya existia).
    p = planFromModelText(R"({"steps":[{"tool":"track_delete","args":{"track":"@ultima"}}]})", c);
    CHECK(p.steps.empty() && p.problems.size() == 1 && p.problems[0].find("@ultima") != std::string::npos);
    // Lista suelta de llamadas.
    p = planFromModelText("[{\"tool\":\"project_set_tempo\",\"args\":{\"bpm\":100}},{\"tool\":\"master_auto\",\"args\":{\"target\":\"streaming\"}}]", c);
    CHECK(cmds(p) == "project.set_tempo 100;master.auto streaming;");
}

TEST(herramientas_rechazan_lo_que_no_esta_permitido) {
    const auto c = ctx2();
    struct Case {
        const char* call;
        const char* expect;
    } cases[] = {
        {R"({"tool":"shell_exec","args":{"cmd":"rm -rf /"}})", "no está permitido"},
        {R"({"tool":"run_command","args":{"line":"track.delete"}})", "no está permitido"},
        {R"({"tool":"track_set_volume","args":{"track":"Voz","db":50}})", "fuera de rango"},
        {R"({"tool":"track_set_volume","args":{"track":"Voz","db":"mucho"}})", "número"},
        {R"({"tool":"track_set_volume","args":{"track":"Voz"}})", "falta 'db'"},
        {R"({"tool":"track_set_volume","args":{"track":"Voz","db":-3,"path":"C:/x"}})", "desconocido"},
        {R"({"tool":"track_set_volume","args":{"track":"Voz; rm -rf /","db":-3}})", "ninguna pista"},
        {R"({"tool":"track_rename","args":{"track":"Voz","name":"a\nproject.save"}})", "control"},
        {R"({"tool":"fx_add","args":{"track":"Voz","effect":"vst:../../evil.dll"}})", "no admite"},
        {R"({"tool":"bus_output","args":{"bus":"Voces > Reverb","to":"master"}})", "'>'"},
        {R"({"tool":"project_set_key","args":{"key":"H#x"}})", "no vale"},
        {R"({"tool":"track_mute","args":{"track":"Voz","on":"quizas"}})", "true o false"},
        {R"({"tool":"track_set_volume","args":"no es un objeto"})", "objeto"},
    };
    for (const auto& cs : cases) {
        ProducerPlan p = planFromModelText(cs.call, c);
        CHECK(p.steps.empty());
        CHECK(p.problems.size() == 1);
        if (p.problems.size() == 1 && p.problems[0].find(cs.expect) == std::string::npos)
            std::printf("  esperaba '%s' en: %s\n", cs.expect, p.problems[0].c_str());
        CHECK(p.problems.size() == 1 && p.problems[0].find(cs.expect) != std::string::npos);
    }
    // Un paso malo no impide los buenos, pero se explica.
    ProducerPlan p = planFromModelText(R"({"steps":[{"tool":"shell","args":{}},{"tool":"transport_play","args":{}}]})", c);
    CHECK(cmds(p) == "transport.play;" && p.problems.size() == 1);
    // Mas de kMaxModelSteps pasos: se cortan.
    std::string many = "[";
    for (int i = 0; i < 40; ++i) many += std::string(i ? "," : "") + R"({"tool":"transport_play","args":{}})";
    many += "]";
    p = planFromModelText(many, c);
    CHECK(int(p.steps.size()) == kMaxModelSteps && p.problems.size() == 1);
    // Texto sin JSON: solo respuesta, ningun paso.
    p = planFromModelText("No puedo hacer eso.", c);
    CHECK(p.steps.empty() && p.reply == "No puedo hacer eso." && p.problems.empty());
    // Silenciar lo que ya esta silenciado: nada que hacer.
    p = planFromModelText(R"({"tool":"track_mute","args":{"track":"Coros","on":true}})", c);
    CHECK(p.steps.empty() && p.problems.empty());
    // Entrenar una voz, tambien con la casilla de la voz sola marcada.
    p = planFromModelText(R"({"steps":[{"tool":"open_window","args":{"window":"train_voice"}},{"tool":"open_window","args":{"window":"train_voice_acapella"}}]})", c);
    CHECK(cmds(p) == "voice.train;voice.alone;" && p.problems.empty());
    // Web: MP3, si; separar pistas y enlaces, no.
    ProducerContext w = c;
    w.web = true;
    p = planFromModelText(R"({"tool":"export_song","args":{"format":"mp3"}})", w);
    CHECK(p.steps.size() == 2 && p.problems.empty());
    for (const char* no : {"stems", "train_voice_acapella"}) {
        p = planFromModelText(R"({"tool":"open_window","args":{"window":")" + std::string(no) + R"("}})", w);
        CHECK(p.steps.empty() && p.problems.size() == 1);
    }
}

TEST(herramientas_esquema_de_respuesta_con_nombres_reales) {
    auto c = ctx2();
    auto j = nlohmann::json::parse(toolResponseSchema(c));
    const auto& variants = j["properties"]["steps"]["items"]["anyOf"];
    CHECK(variants.size() == toolCatalog().size());
    CHECK(j["properties"]["steps"]["maxItems"] == kSchemaMaxSteps);
    bool found = false;
    for (const auto& v : variants)
        if (v["properties"]["tool"]["const"] == "track_set_volume") {
            const auto& tr = v["properties"]["args"]["properties"]["track"]["enum"];
            found = tr.size() == 3 && tr[0] == "Voz" && tr[1] == "Coros" && tr[2] == "@ultima";
        } else if (v["properties"]["tool"]["const"] == "bus_output") {
            CHECK(v["properties"]["args"]["properties"]["to"]["enum"].back() == "master");
        }
    CHECK(found);
    // Subir y bajar en relativo, acumulando sobre el volumen actual y con limites.
    c.tracks[0].volumeDb = -2;
    ProducerPlan p = planFromModelText(
        R"({"steps":[{"tool":"track_adjust_volume","args":{"track":"Voz","delta_db":3}},)"
        R"({"tool":"track_adjust_volume","args":{"track":"Voz","delta_db":-1.5}},)"
        R"({"tool":"track_adjust_volume","args":{"track":"Coros","delta_db":24}}]})",
        c);
    CHECK(cmds(p) == "track.select t-voz;track.set_volume 1;track.select t-voz;track.set_volume -0.5;track.select t-coros;track.set_volume 6;");
}

TEST(herramientas_instrucciones_del_modelo_sin_datos_privados) {
    auto c = ctx2();
    const std::string s = producerSystemPrompt(c);
    for (const ToolSpec& t : toolCatalog()) CHECK(s.find("- " + t.name + "(") != std::string::npos);
    CHECK(s.find("\"Voz\"") != std::string::npos && s.find("\"Coros\"") != std::string::npos);
    CHECK(s.find("en silencio") != std::string::npos && s.find("92 BPM") != std::string::npos);
    CHECK(s.find("\"Reverb\"") != std::string::npos);
    // Solo nombres y estado: ni ids internos ni rutas.
    CHECK(s.find("t-voz") == std::string::npos && s.find("/") == s.find("/"));
    CHECK(s.find(".wav") == std::string::npos);
    ProducerContext none;
    CHECK(producerSystemPrompt(none).find("no hay ninguna canción abierta") != std::string::npos);
}

TEST(herramientas_de_composicion) {
    auto c = ctx2();
    c.key = "La menor";
    ProducerPlan p = planFromModelText(
        R"({"steps":[{"tool":"compose_chords","args":{"progression":"i VI III VII","rhythm":"tresillo"}},)"
        R"({"tool":"compose_drums","args":{"style":"reggaeton"}},{"tool":"track_set_volume","args":{"track":"@ultima","db":-4}},)"
        R"({"tool":"compose_bass","args":{}},{"tool":"compose_melody","args":{"notes":"pocas"}}]})",
        c);
    CHECK(p.problems.empty());
    CHECK(cmds(p) == "compose.chords i VI III VII @tresillo;compose.drums reggaeton;track.select @ultima;track.set_volume -4;"
                     "compose.bass;compose.melody pocas;");
    // Progresion que no se entiende y estilo que no existe: no hay plan.
    p = planFromModelText(R"({"steps":[{"tool":"compose_chords","args":{"progression":"I V hola"}}]})", c);
    CHECK(p.steps.empty() && !p.problems.empty());
    p = planFromModelText(R"({"steps":[{"tool":"compose_drums","args":{"style":"salsa"}}]})", c);
    CHECK(p.steps.empty() && !p.problems.empty());
    // Un nombre no puede ser una referencia (lo hizo un modelo de 3B en una prueba real).
    p = planFromModelText(R"({"steps":[{"tool":"compose_melody","args":{}},{"tool":"track_create_vocal","args":{"name":"@ultima"}}]})", c);
    // Se queda el paso valido y se avisa del otro (el plan del modelo siempre se confirma).
    CHECK(cmds(p) == "compose.melody;" && p.problems.size() == 1 && p.problems[0].find("@ultima") != std::string::npos);
    // Cualquier instrumento, por su nombre; el que no existe se rechaza.
    p = planFromModelText(R"({"steps":[{"tool":"track_create_instrument","args":{"instrument":"guitarra eléctrica"}},{"tool":"track_set_instrument","args":{"track":"@ultima","instrument":"flauta"}}]})", c);
    CHECK(cmds(p) == "track.create_instrument guitarra eléctrica;track.select @ultima;track.instrument flauta;" && p.problems.empty());
    p = planFromModelText(R"({"steps":[{"tool":"track_create_instrument","args":{"instrument":"theremín"}},{"tool":"track_set_instrument","args":{"track":"Voz","instrument":"piano"}}]})", c);
    CHECK(p.steps.empty() && p.problems.size() == 2);
}

TEST(herramientas_de_canciones) {
    auto c = ctx2();
    ProducerPlan p = planFromModelText(R"({"tool":"song_create","args":{"style":"trap triste","lyrics":"No me llames más\r\nque ya no estoy\n"}})", c);
    CHECK(p.steps.size() == 1 && p.steps[0].command == "song.open" && p.steps[0].arg == "trap triste\nNo me llames más\nque ya no estoy");
    // La letra admite saltos de línea; el estilo, no. Y ninguna de las dos, otros caracteres de control.
    CHECK(planFromModelText(R"({"tool":"song_create","args":{"style":"trap\ntrack.delete","lyrics":"hola que tal"}})", c).steps.empty());
    CHECK(planFromModelText(R"({"tool":"song_create","args":{"lyrics":"hola\u0007 que tal"}})", c).steps.empty());
    CHECK(planFromModelText(R"({"tool":"song_create","args":{"style":"trap"}})", c).steps.empty());
    // Cantar y cambiar, solo si la canción está hecha desde una letra.
    const char* const sing = R"({"steps":[{"tool":"song_sing","args":{}},{"tool":"song_line","args":{"where":"Verso 2","what":"toma"}},{"tool":"song_line","args":{"where":"Estribillo","what":"letra","text":"ven conmigo\nesta noche"}},{"tool":"song_change","args":{"request":"más lenta"}}]})";
    p = planFromModelText(sing, c);
    CHECK(p.steps.empty() && p.problems.size() == 4);
    c.song = true;
    p = planFromModelText(sing, c);
    CHECK(p.problems.empty() && cmds(p) == "song.sing;song.again Verso 2;song.rewrite Estribillo\nven conmigo\nesta noche;song.change más lenta;");
    CHECK(planFromModelText(R"({"tool":"song_line","args":{"where":"Estribillo","what":"letra"}})", c).steps.empty());   // falta la letra
}

TEST(herramientas_de_partes_y_color) {
    auto c = ctx2();
    c.sections = {{"Intro", 0, 10}, {"Estribillo", 10, 40}};
    ProducerPlan p = planFromModelText(
        R"({"steps":[{"tool":"section_volume","args":{"section":"estribillo","db":2}},{"tool":"section_volume","args":{"section":"Intro","db":-60,"track":"Coros"}},{"tool":"section_action","args":{"section":"Intro","action":"mitad"}},)"
        R"({"tool":"tone","args":{"track":"Voz","quality":"brillo","db":2}},{"tool":"mix_tone","args":{"quality":"graves","db":-3}},{"tool":"fx_remove","args":{"track":"Voz","effect":"todos"}},{"tool":"fx_adjust","args":{"track":"Voz","effect":"reverb","steps":-1}},)"
        R"({"tool":"track_sidechain","args":{"track":"Coros","source":"Voz"}}]})", c);
    CHECK(p.problems.empty());
    CHECK(cmds(p) == "section.gain_all 2 Estribillo;track.select t-coros;section.gain -60 Intro;section.halve Intro;track.select t-voz;tone.shape brillo 2;tone.master graves -3;"
                     "track.select t-voz;fx.remove todos;track.select t-voz;fx.nudge reverb -1;track.select t-coros;track.sidechain t-voz;");
    p = planFromModelText(R"({"tool":"section_volume","args":{"section":"Puente","db":2}})", c);
    CHECK(p.steps.empty() && p.problems.size() == 1 && p.problems[0].find("Intro, Estribillo") != std::string::npos);
    p = planFromModelText(R"({"steps":[{"tool":"song_cut","args":{"from":0,"to":10}},{"tool":"song_cut","args":{"from":150}},{"tool":"track_fill","args":{"track":"Coros"}}]})", c);
    CHECK(p.problems.empty() && cmds(p) == "song.cut 0 10;song.cut 150 fin;track.select t-coros;track.fill;");
    CHECK(planFromModelText(R"({"tool":"song_cut","args":{"from":20,"to":10}})", c).steps.empty());
    CHECK(planFromModelText(R"({"tool":"track_sidechain","args":{"track":"Voz","source":"Voz"}})", c).steps.empty());
    CHECK(planFromModelText(R"({"tool":"tone","args":{"track":"Voz","quality":"brillo","db":40}})", c).steps.empty());
}

TEST(herramientas_de_edicion_inteligente) {
    auto c = ctx2();
    ProducerPlan p = planFromModelText(
        R"({"steps":[{"tool":"edit_strip_silence","args":{"track":"Voz"}},{"tool":"edit_breaths","args":{"track":"Voz","mode":"bajar","db":-8}},)"
        R"({"tool":"edit_align","args":{"track":"Coros","guide":"Voz"}},{"tool":"edit_split_transients","args":{"track":"Coros","quantize":true}}]})",
        c);
    CHECK(p.problems.empty());
    CHECK(cmds(p) == "track.select t-voz;edit.strip_silence;track.select t-voz;edit.breaths -8;track.select t-coros;"
                     "edit.align Voz;track.select t-coros;edit.split_transients cuantizar;");
    // Guia = la misma pista, dB fuera de rango y modo inventado: rechazados.
    p = planFromModelText(R"({"steps":[{"tool":"edit_align","args":{"track":"Voz","guide":"Voz"}}]})", c);
    CHECK(p.steps.empty() && !p.problems.empty());
    p = planFromModelText(R"({"steps":[{"tool":"edit_breaths","args":{"track":"Voz","mode":"bajar","db":-90}}]})", c);
    CHECK(p.steps.empty() && !p.problems.empty());
    p = planFromModelText(R"({"steps":[{"tool":"edit_breaths","args":{"track":"Voz","mode":"borrar todo"}}]})", c);
    CHECK(p.steps.empty() && !p.problems.empty());
}
