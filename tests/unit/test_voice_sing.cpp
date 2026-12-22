// Cantar una letra (services/voice/voice_sing): qué falta por instalar, cómo va cada línea y qué ha salido. El cantante de
// verdad tiene sus pruebas en ai/worker/tests/test_commands_sing.py.
#include <functional>
#include <string>
#include <vector>

#include "services/voice/voice_sing.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;
using json = nlohmann::json;

namespace {

// El motor de mentira: contesta a cada orden con lo que se le diga y apunta en qué orden se le pidió.
struct Engine {
    std::vector<std::string> asked;                 // "sing-check", "pip", "sing-get"
    std::vector<json> checks;                       // lo que contesta cada "sing-check"; el último se repite
    std::vector<std::string> get{R"x({"event":"progress","stage":"Descargando la voz guía (74 de 148 MB)","value":0.5})x",
                                 R"({"event":"result","status":"done","ready":true})"};
    int pipCode = 0, getCode = 0;
    std::vector<std::string> pip;                   // con qué se llamó
    size_t next = 0;
    voice::ProcessRunner fn() {
        return [this](const std::vector<std::string>& a, const std::function<void(const std::string&)>& line,
                      const std::atomic<bool>*, int& code, int) {
            code = 0;
            if (a.size() >= 5 && a[3] == "sing-check") {
                asked.push_back("sing-check");
                json r = checks[std::min(next++, checks.size() - 1)];
                r["event"] = "result";
                line(r.dump());
            } else if (a.size() >= 5 && a[3] == "sing-get") {
                asked.push_back("sing-get");
                for (const std::string& l : get) line(l);
                code = getCode;
            } else {
                asked.push_back("pip");
                pip = a;
                line("Collecting ai-edge-litert==2.2.0");
                code = pipCode;
            }
            return true;
        };
    }
};

json state(bool packages, bool files) {
    json r = {{"ready", !packages && !files}, {"missing", json::array()}, {"files", json::array()}, {"install_mb", 0}, {"download_mb", 0},
              {"install_args", {"-m", "pip", "install", "-r", "requirements-guia.txt"}}, {"message", packages || files ? "Falta la voz guía" : "Todo listo para cantar letras."}};
    if (packages) r["missing"] = {"ai-edge-litert"}, r["install_mb"] = 20;
    if (files) r["files"] = json::array({{{"name", "acoustic.tflite"}, {"bytes", 1000}}}), r["download_mb"] = 148.3;
    return r;
}

voice::WorkerEvent event(const char* text) {
    voice::WorkerEvent e;
    CHECK(voice::parseWorkerLine(text, e));
    return e;
}

}  // namespace

TEST(cantar_dice_que_falta) {
    voice::SingTools t = voice::parseSingTools(state(true, true));
    CHECK(t.known && !t.ready && t.packages && t.files);
    CHECK_NEAR(t.megabytes, 168.3, 0.01);
    CHECK(t.installArgs.size() == 5);
    t = voice::parseSingTools(state(false, true));
    CHECK(!t.packages && t.files);
    CHECK_NEAR(t.megabytes, 148.3, 0.01);
    t = voice::parseSingTools(state(false, false));
    CHECK(t.ready);
    CHECK_NEAR(t.megabytes, 0, 1e-9);
    CHECK(!voice::parseSingTools(json::object()).known);
    CHECK(!voice::parseSingTools(json::array()).known);
    CHECK(voice::parseSingTools({{"ready", "si"}, {"missing", 3}, {"files", "x"}}).known);  // una respuesta rara no lo tumba
    CHECK(!voice::parseSingTools({{"ready", "si"}}).ready);
}

TEST(cantar_instala_solo_lo_que_falta) {
    const fs::path dir = tempDir("cantar_instala");
    const voice::Paths p = voice::makePaths(dir / "motor", dir);
    voice::SingTools out;
    std::string error;
    {   // de cero: piezas y voz guía
        Engine e;
        e.checks = {state(true, true), state(false, false)};
        double last = 0;
        bool forward = true, megas = false;
        CHECK(voice::installSinger(p, e.fn(), [&](const std::string& t, double v, const std::string&) { forward = forward && v >= last - 1e-9; last = v; megas = megas || t.find("74 de 148") != std::string::npos; }, nullptr, out, error));
        CHECK(error.empty() && out.ready && forward && megas);
        CHECK((e.asked == std::vector<std::string>{"sing-check", "pip", "sing-get", "sing-check"}));
        CHECK(e.pip.size() > 3 && e.pip.back() == "requirements-guia.txt");
    }
    {   // ya estaban las piezas: solo se baja la voz
        Engine e;
        e.checks = {state(false, true), state(false, false)};
        CHECK(voice::installSinger(p, e.fn(), nullptr, nullptr, out, error));
        CHECK((e.asked == std::vector<std::string>{"sing-check", "sing-get", "sing-check"}));
    }
    {   // estaba todo
        Engine e;
        e.checks = {state(false, false)};
        CHECK(voice::installSinger(p, e.fn(), nullptr, nullptr, out, error));
        CHECK((e.asked == std::vector<std::string>{"sing-check", "sing-check"}));
    }
    {   // pip falla: se explica y no se sigue
        Engine e;
        e.checks = {state(true, true)};
        e.pipCode = 1;
        CHECK(!voice::installSinger(p, e.fn(), nullptr, nullptr, out, error));
        CHECK(error.rfind("No se han podido instalar", 0) == 0);
        CHECK((e.asked == std::vector<std::string>{"sing-check", "pip"}));
    }
    {   // se corta la descarga: el motivo que da el trabajador, tal cual
        Engine e;
        e.checks = {state(false, true)};
        e.get = {R"({"event":"error","message":"No se ha podido descargar la voz guía: se ha cortado la conexión."})"};
        e.getCode = 1;
        CHECK(!voice::installSinger(p, e.fn(), nullptr, nullptr, out, error));
        CHECK(error.find("se ha cortado la conexión") != std::string::npos);
    }
    {   // baja, pero la comprobación dice que no está
        Engine e;
        e.checks = {state(false, true), state(false, true)};
        CHECK(!voice::installSinger(p, e.fn(), nullptr, nullptr, out, error));
        CHECK(!error.empty() && !out.ready);
    }
    {   // cancelado
        Engine e;
        e.checks = {state(true, true)};
        const std::atomic<bool> stop{true};
        CHECK(!voice::installSinger(p, e.fn(), nullptr, &stop, out, error));
        CHECK(error == "Cancelado");
    }
}

TEST(cantar_sigue_cada_linea_en_todas_sus_voces) {
    voice::SingProgress g;
    g.expect({{"parts", json::array({{{"id", "principal"}, {"lines", json::array({{{"id", "v1-1"}}, {{"id", "c1-1"}}})}}, {{"id", "coro-alto"}, {"lines", json::array({{{"id", "c1-1"}}})}}})}});
    CHECK(g.total() == 2 && g.done() == 0);
    CHECK(g.feed(event(R"({"event":"progress","stage":"Cantando con la voz entrenada","value":0.4,"eta":63})")));
    CHECK(g.stage == "Cantando con la voz entrenada");
    CHECK_NEAR(g.eta, 63, 1e-9);
    g.feed(event(R"({"event":"line","id":"c1-1","part":"principal","state":"singing","value":0.5})"));
    CHECK(g.now == "c1-1" && g.lines["c1-1"].state == voice::SingProgress::State::Singing);
    CHECK_NEAR(g.lines["c1-1"].value, 0.25, 1e-9);
    g.feed(event(R"({"event":"line","id":"c1-1","part":"principal","state":"done","value":1})"));
    CHECK(g.lines["c1-1"].state == voice::SingProgress::State::Singing && g.done() == 0);  // falta el coro
    g.feed(event(R"({"event":"line","id":"c1-1","part":"coro-alto","state":"done","value":1})"));
    CHECK(g.lines["c1-1"].state == voice::SingProgress::State::Done && g.done() == 1);
    // Una línea que falla en una de sus voces ha fallado, aunque las demás salgan.
    g.expect({{"parts", json::array({{{"id", "principal"}, {"lines", json::array({{{"id", "v1-1"}}})}}, {{"id", "doble-izq"}, {"lines", json::array({{{"id", "v1-1"}}})}}})}});
    g.feed(event(R"({"event":"line","id":"v1-1","part":"doble-izq","state":"error","value":0,"message":"No se ha podido cantar"})"));
    g.feed(event(R"({"event":"line","id":"v1-1","part":"principal","state":"done","value":1})"));
    CHECK(g.lines["v1-1"].state == voice::SingProgress::State::Failed && g.lines["v1-1"].message == "No se ha podido cantar");
    CHECK((g.failed() == std::vector<std::string>{"v1-1"}));
    CHECK(g.done() == 1);
    CHECK(!g.feed(event(R"({"event":"otra cosa"})")));
}

TEST(cantar_lee_lo_que_ha_salido) {
    voice::SungResult r;
    CHECK(voice::parseSung({{"status", "done"}, {"device", "cpu"}, {"elapsed", 212.4}, {"failed", 1}, {"warnings", {"La canción pide notas altas."}},
                            {"parts", json::array({{{"id", "principal"}, {"output", "/v/principal.wav"}, {"seconds", 84.7}, {"peak", 0.52}, {"lines", 8}}})},
                            {"range", {{"above_share", 0.28}, {"below_share", 0.0}, {"suggest_semitones", -4}}}}, r));
    CHECK(r.parts.size() == 1 && r.parts[0].part == "principal" && r.parts[0].path == "/v/principal.wav");
    CHECK(r.warnings.size() == 1 && r.failed == 1 && r.device == "cpu");
    CHECK(r.range.known && r.range.suggest == -4);
    CHECK_NEAR(r.range.above, 0.28, 1e-9);
    CHECK(!voice::parseSung({{"status", "done"}, {"parts", json::array()}}, r));
    CHECK(!r.range.known);
    CHECK(!voice::parseSung(json(), r));
}
