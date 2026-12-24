// Audio desde enlaces: la lista de la ventana frente a los avisos del trabajador.
#include "services/media/links.h"
#include "test_framework.h"

using namespace surge;
using nlohmann::json;

static const char* kPasted = R"({"event":"links","links":[
    {"id":"1","url":"https://www.youtube.com/watch?v=aaaaaaaaaaa","key":"youtube:aaaaaaaaaaa","site":"YouTube","kind":"video"},
    {"id":"2","url":"https://www.youtube.com/playlist?list=PL1","key":"youtube:list:PL1","site":"YouTube","kind":"playlist"}],
    "repeated":[{"text":"youtu.be/aaaaaaaaaaa","url":"x"}],"rejected":[{"text":"hola.exe","code":"bad_link","message":"Eso no es un enlace."}]})";

TEST(enlaces_pegar_mirar_y_no_repetir) {
    links::List l;
    CHECK(l.apply(json::parse(kPasted), "p1"));
    CHECK(l.links.size() == 2 && l.links[0].id == "p1:1" && l.links[0].state == links::State::Looking);
    CHECK(l.repeated == 1 && l.refused.size() == 1 && l.refused[0].why == "Eso no es un enlace.");
    // Pegar otra vez lo mismo no lo duplica.
    CHECK(l.apply(json::parse(kPasted), "p2"));
    CHECK(l.links.size() == 2 && l.repeated == 4);
    CHECK(l.apply(json::parse(R"({"event":"item","id":"1","state":"info","kind":"video","title":"Mi maqueta","channel":"Ana","seconds":204.2})"), "p1"));
    CHECK(l.links[0].state == links::State::Ready && l.links[0].title == "Mi maqueta");
    CHECK(links::stateText(l.links[0]) == "3:24 · Ana");
    // De una lista se elige: lo no disponible no se puede marcar.
    CHECK(l.apply(json::parse(R"({"event":"item","id":"2","state":"info","kind":"playlist","title":"Ensayos","items":[
        {"n":1,"title":"Uno","url":"https://y/1","seconds":60},{"n":2,"title":"Dos","url":"https://y/2","seconds":61},
        {"n":3,"title":"Privado","url":"","available":false,"reason":"Es privado"}]})"), "p1"));
    CHECK(l.links[1].isList() && l.links[1].videos.size() == 3 && !l.links[1].videos[2].chosen);
    CHECK(l.pending().size() == 1);  // una lista no se baja entera
    l.links[1].videos[0].chosen = false;
    CHECK(l.takeChosen("p1:2") == 1);
    CHECK(l.links.size() == 2 && l.links[1].title == "Dos" && l.links[1].state == links::State::Ready && l.links[1].id == "v1");
    CHECK(l.pending().size() == 2 && l.takeChosen("no existe") == 0);
    // Avisos de otra tanda o sin sentido no tocan nada.
    CHECK(!l.apply(json::parse(R"({"event":"item","id":"1","state":"done"})"), "p9"));
    CHECK(!l.apply(json::parse(R"({"event":"item","id":"p1:1","state":"loquesea"})")));
    CHECK(!l.apply(json::parse("[1]")) && !l.apply(json()));
}

TEST(enlaces_bajar_con_permiso_y_progreso) {
    links::List l;
    l.apply(json::parse(kPasted), "p1");
    l.apply(json::parse(R"({"event":"item","id":"1","state":"info","title":"Mi maqueta","seconds":204})"), "p1");
    // Sin declarar los derechos no hay declaracion que enviar.
    CHECK(links::rightsJson({0, false}).is_null() && links::rightsJson({-1, true}).is_null() && links::rightsJson({3, true}).is_null());
    const json r = l.request(l.pending(), {1, true}, "/voces", 90, "/tmp/c");
    CHECK(r["links"].size() == 1 && r["links"][0]["id"] == "p1:1" && r["links"][0]["title"] == "Mi maqueta");
    CHECK(r["links"][0]["rights"]["basis"] == "written_permission" && r["links"][0]["rights"]["confirmed"] == true);
    CHECK(r["out_dir"] == "/voces" && r["max_minutes"] == 90 && r["cancel_file"] == "/tmp/c");
    CHECK(l.links[0].state == links::State::Waiting && l.pending().empty());
    // Con identificadores propios los avisos llegan sin tanda.
    CHECK(l.apply(json::parse(R"({"event":"item","id":"p1:1","state":"info","title":"Mi maqueta"})")));
    CHECK(l.links[0].state == links::State::Waiting);
    CHECK(l.apply(json::parse(R"({"event":"item","id":"p1:1","state":"downloading","value":0.4,"mb":3.2,"mb_total":8.13,"speed":2.4,"eta":2})")));
    CHECK(links::stateText(l.links[0]) == "Bajando 3,2 de 8,1 MB · 2,4 MB/s · faltan unos segundos");
    CHECK(l.apply(json::parse(R"({"event":"progress","stage":"Bajando 1 de 1","value":0.36,"eta":130})")));
    CHECK(l.stage == "Bajando 1 de 1" && l.eta == 130);
    CHECK(l.apply(json::parse(R"({"event":"item","id":"p1:1","state":"done","path":"/voces/a.wav","original":"/voces/a (original).m4a",
        "sample_rate":44100,"channels":2,"seconds":204.4,"peak":1.12,"warnings":["algo"]})")));
    CHECK(l.links[0].state == links::State::Done && l.links[0].peak > 1.1 && l.links[0].warnings.size() == 1);
    CHECK(links::stateText(l.links[0]) == "Listo · 3:24 · 44,1 kHz estéreo");
    CHECK(l.count(links::State::Done) == 1 && l.pending().empty());
}

TEST(enlaces_fallos_cancelar_y_reintentar) {
    links::List l;
    l.apply(json::parse(kPasted), "p1");
    l.links[1].state = links::State::Downloading;
    l.finishLook("p1", "Sin internet.", false);
    CHECK(l.links[1].state == links::State::Downloading);  // lo que se está bajando sigue
    l.links[1].state = links::State::Looking;
    l.finishLook("p9", "Otra tanda.", false);
    CHECK(l.links[1].state == links::State::Looking);
    l.finishLook("p1", "Sin internet.", false);
    CHECK(l.links[0].state == links::State::Failed && l.links[0].message == "Sin internet.");
    CHECK(l.pending().size() == 2);  // que falle al mirar no impide intentar bajarlo
    l.request({"p1:1"}, {0, true}, "/v", 180, "/c");
    CHECK(l.apply(json::parse(R"({"event":"item","id":"p1:1","state":"error","code":"private","message":"Es privado.","retry":"no"})")));
    CHECK(links::stateText(l.links[0]) == "Es privado." && l.links[0].retry == "no");
    // Lo que no tiene arreglo no se vuelve a pedir ni cuenta como pendiente.
    CHECK(l.pending() == std::vector<std::string>{"p1:2"});
    CHECK(l.request({"p1:1", "p1:2"}, {0, true}, "/v", 180, "/c")["links"].size() == 1);
    CHECK(l.count(links::State::Waiting) == 1 && l.links[0].state == links::State::Failed);
    l.finishGet("", true);
    CHECK(l.count(links::State::Cancelled) == 1 && links::stateText(l.links[1]) == "Cancelado");
    CHECK(l.pending().size() == 1);  // lo cancelado se puede volver a bajar
    l.remove("p1:1");
    CHECK(l.links.size() == 1 && l.find("p1:1") == nullptr);
}

TEST(enlaces_sin_bajar_vuelven_a_la_lista) {
    links::List l;
    l.apply(json::parse(kPasted), "p1");
    l.apply(json::parse(R"({"event":"item","id":"1","state":"info","title":"Tema","seconds":204})"), "p1");
    l.links[0].state = links::State::Failed, l.links[0].retry = "now";
    const json kept = json::parse(l.kept().dump());
    CHECK(kept.size() == l.links.size() && kept[0]["title"] == "Tema" && kept[1]["look"] == true);  // el segundo aún no se había mirado
    links::List back;
    back.restore(kept);
    CHECK(back.links.size() == 1 && back.links[0].title == "Tema" && back.links[0].seconds == 204 && back.links[0].url == l.links[0].url);
    CHECK(back.pending().size() == 1);  // se baja al darle a seguir, sin hacer nada más
    CHECK(back.request(back.pending(), {1, true}, "/v", 180, "/c")["links"].size() == 1);
    back.restore(kept);
    CHECK(back.links.size() == 1);  // no se repite
    // Lo ya bajado no se guarda, y como lo apuntaba la versión de prueba (solo la dirección) también vale.
    back.links[0].state = links::State::Done;
    CHECK(back.kept().empty());
    links::List old;
    old.restore(json::parse(R"(["https://www.youtube.com/watch?v=aaaaaaaaaaa", 3, ""])"));
    CHECK(old.links.size() == 1 && old.pending().size() == 1);
}

TEST(enlaces_herramientas_y_tiempos) {
    const links::Tools t = links::parseTools(json::parse(R"({"ready":false,"missing":["yt-dlp"],"message":"Faltan","stale":true,
        "install_args":["-m","pip","install"],"update":{"available":true,"mb":3.2,"args":["-m"],"rollback_args":["-m","x"]}})"));
    CHECK(t.known && !t.ready && t.stale && t.installArgs.size() == 3 && t.update && t.rollbackArgs.size() == 2);
    CHECK(!links::parseTools(json()).known);
    CHECK(links::mmss(204.6) == "3:25" && links::mmss(3725) == "1:02:05" && links::mmss(-3) == "0:00");
    CHECK(links::roughTime(5) == "unos segundos" && links::roughTime(47) == "50 s" && links::roughTime(610) == "10 min");
    CHECK(links::roughTime(4900) == "1 h 20 min" && links::roughTime(7200) == "2 h" && links::roughTime(90000) == "1 día 1 h");
    CHECK(links::roughTime(-1).empty());
}
