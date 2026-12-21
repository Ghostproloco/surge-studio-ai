// SURGE PRODUCER 1.6: cliente del modelo de lenguaje local (solo loopback) con un servidor de prueba en el propio test.
#include <atomic>
#include <cstdlib>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include "json.hpp"
#include "services/producer/local_llm.h"
#include "services/producer/tool_api.h"
#include "test_framework.h"

using namespace surge;

TEST(llm_local_solo_acepta_tu_propio_ordenador) {
    LoopbackUrl u;
    std::string e;
    CHECK(parseLoopbackUrl("http://127.0.0.1:11434", u, e) && u.host == "127.0.0.1" && u.port == 11434 && u.basePath.empty());
    CHECK(parseLoopbackUrl("  HTTP://LocalHost:8080/v1/ ", u, e) && u.host == "127.0.0.1" && u.port == 8080 && u.basePath == "/v1");
    CHECK(parseLoopbackUrl("http://[::1]:1234", u, e) && u.host == "::1" && u.port == 1234);
    CHECK(parseLoopbackUrl("http://localhost", u, e) && u.port == 80);
    const char* bad[] = {"https://127.0.0.1:11434",  // sin TLS: solo http local
                         "http://192.168.1.20:11434", "http://10.0.0.1", "http://0.0.0.0:11434", "http://127.0.0.2",
                         "http://127.0.0.1.evil.com", "http://localhost.evil.com:80", "http://evil.com@127.0.0.1",
                         "http://localhost@evil.com", "http://api.openai.com/v1", "http://127.0.0.1:99999",
                         "http://127.0.0.1:-1", "http://127.0.0.1:80x", "http://127.0.0.1/v1?x=1", "http://127.0.0.1/../x",
                         "ftp://127.0.0.1", "file:///etc/passwd", "http://127.0.0.1 /v1", "", "http://[::2]:80"};
    for (const char* b : bad) {
        e.clear();
        const bool ok = parseLoopbackUrl(b, u, e);
        if (ok) std::printf("  aceptada y no deberia: %s\n", b);
        CHECK(!ok && !e.empty());
    }
    // Ni construyendo la direccion a mano.
    LoopbackUrl evil;
    evil.host = "93.184.216.34";
    evil.port = 80;
    LocalHttpResult r;
    CHECK(!loopbackHttp(evil, "GET", "/", "", 1000, nullptr, r, e) && e.find("127.0.0.1") != std::string::npos);
    CHECK(parseLoopbackUrl("http://127.0.0.1:1", u, e));
    CHECK(localLlmEndpoint(u, "chat/completions") == "/v1/chat/completions");
    u.basePath = "/v1";
    CHECK(localLlmEndpoint(u, "models") == "/v1/models");
    u.basePath = "/v1/chat/completions";
    CHECK(localLlmEndpoint(u, "chat/completions") == "/v1/chat/completions");
    u.basePath = "/api/openai";
    CHECK(localLlmEndpoint(u, "chat/completions") == "/api/openai/v1/chat/completions");
}

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

// Servidor HTTP minimo en 127.0.0.1 (puerto libre): atiende una conexion por respuesta preparada.
struct MockServer {
    int fd = -1;
    int port = 0;
    std::vector<std::string> responses;  // respuesta HTTP completa ("" = aceptar y no contestar)
    std::vector<std::string> requests;
    std::thread th;
    std::atomic<bool> stop{false};
    explicit MockServer(std::vector<std::string> r) : responses(std::move(r)) {
        fd = socket(AF_INET, SOCK_STREAM, 0);
        int on = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a);
        socklen_t len = sizeof a;
        getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len);
        port = ntohs(a.sin_port);
        listen(fd, 4);
        th = std::thread([this] {
            for (const std::string& resp : responses) {
                const int c = accept(fd, nullptr, nullptr);
                if (c < 0) return;
                std::string req;
                char b[8192];
                for (;;) {  // cabeceras + cuerpo segun Content-Length
                    const ssize_t n = recv(c, b, sizeof b, 0);
                    if (n <= 0) break;
                    req.append(b, size_t(n));
                    const size_t h = req.find("\r\n\r\n");
                    if (h == std::string::npos) continue;
                    const size_t cl = req.find("Content-Length: ");
                    const size_t need = cl == std::string::npos ? 0 : std::stoul(req.substr(cl + 16));
                    if (req.size() >= h + 4 + need) break;
                }
                requests.push_back(req);
                if (resp.empty()) {
                    while (!stop.load()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
                } else {
                    send(c, resp.data(), resp.size(), 0);
                }
                close(c);
            }
        });
    }
    ~MockServer() {
        stop = true;
        shutdown(fd, SHUT_RDWR);
        close(fd);
        if (th.joinable()) th.join();
    }
    std::string url() const { return "http://127.0.0.1:" + std::to_string(port); }
};

std::string http(int status, const std::string& body, bool chunked = false) {
    std::string r = "HTTP/1.1 " + std::to_string(status) + " X\r\nContent-Type: application/json\r\n";
    if (chunked) {
        r += "Transfer-Encoding: chunked\r\n\r\n";
        for (size_t i = 0; i < body.size(); i += 7) {
            const std::string part = body.substr(i, 7);
            char h[16];
            std::snprintf(h, sizeof h, "%zx\r\n", part.size());
            r += h + part + "\r\n";
        }
        return r + "0\r\n\r\n";
    }
    return r + "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
}

std::string completion(const std::string& content) {
    return nlohmann::json({{"choices", {{{"message", {{"role", "assistant"}, {"content", content}}}}}}}).dump();
}

}  // namespace

TEST(llm_local_conversacion_con_servidor_de_prueba) {
    const std::string modelOut =
        R"({"reply":"Subo la voz","steps":[{"tool":"track_set_volume","args":{"track":"Voz","db":-2}},{"tool":"shell","args":{"cmd":"rm -rf /"}}]})";
    MockServer srv({http(200, completion(modelOut)), http(400, R"({"error":{"message":"response_format no admitido"}})"),
                    http(200, completion("{\"steps\":[]}"), true),
                    http(422, R"({"detail":"json_schema"})"), http(400, "{}"), http(400, "{}"), http(200, completion("{}")),
                    http(200, R"({"choices":[{"message":{"content":null,"tool_calls":[{"type":"function","function":{"name":"transport_play","arguments":"{}"}}]}}]})"),
                    http(500, R"({"error":"modelo no cargado"})"),
                    http(200, R"({"object":"list","data":[{"id":"qwen2.5:1.5b"},{"id":"llama3.2"}]})")});
    LocalLlmConfig cfg;
    cfg.url = srv.url();
    cfg.model = "qwen2.5:1.5b";
    ProducerContext ctx;
    ctx.hasProject = true;
    ProducerTrack v;
    v.id = "t1";
    v.name = "Voz";
    ctx.tracks = {v};
    std::string reply, err;
    CHECK(localLlmChat(cfg, producerSystemPrompt(ctx), "sube la voz", reply, err));
    CHECK(reply == modelOut);
    // La peticion: endpoint compatible con OpenAI, modelo, JSON, instrucciones y la frase. Sin nada mas.
    CHECK(srv.requests.size() == 1);
    const std::string& req = srv.requests[0];
    CHECK(req.rfind("POST /v1/chat/completions HTTP/1.1\r\n", 0) == 0);
    CHECK(req.find("Authorization") == std::string::npos);
    auto body = nlohmann::json::parse(req.substr(req.find("\r\n\r\n") + 4));
    CHECK(body["model"] == "qwen2.5:1.5b" && body["stream"] == false && body["response_format"]["type"] == "json_object");
    CHECK(body["messages"].size() == 2 && body["messages"][1]["content"] == "sube la voz");
    CHECK(body["messages"][0]["content"].get<std::string>().find("track_set_volume") != std::string::npos);
    // Plan: lo valido se convierte en comandos; la herramienta inventada se rechaza.
    ProducerPlan p = planFromModelText(reply, ctx);
    CHECK(p.steps.size() == 2 && p.steps[1].command == "track.set_volume" && p.steps[1].arg == "-2");
    CHECK(p.problems.size() == 1 && p.reply == "Subo la voz");
    // 400 por response_format: se repite sin el; la respuesta llega troceada (chunked).
    CHECK(localLlmChat(cfg, "s", "u", reply, err));
    CHECK(reply == "{\"steps\":[]}");
    CHECK(srv.requests.size() == 3 && srv.requests[2].find("response_format") == std::string::npos);
    // Con esquema: json_schema -> json_object con schema -> json_object -> nada.
    cfg.responseSchema = toolResponseSchema(ctx);
    CHECK(localLlmChat(cfg, "s", "u", reply, err) && reply == "{}");
    CHECK(srv.requests.size() == 7);
    auto fmt = [&](size_t i) {
        const std::string& q = srv.requests[i];
        auto b = nlohmann::json::parse(q.substr(q.find("\r\n\r\n") + 4));
        return b.contains("response_format") ? b["response_format"] : nlohmann::json();
    };
    CHECK(fmt(3)["type"] == "json_schema" && fmt(3)["json_schema"]["schema"]["required"][0] == "steps");
    CHECK(fmt(4)["type"] == "json_object" && fmt(4).contains("schema"));
    CHECK(fmt(5)["type"] == "json_object" && !fmt(5).contains("schema"));
    CHECK(fmt(6).is_null());
    cfg.responseSchema.clear();
    // Llamadas nativas a herramientas.
    CHECK(localLlmChat(cfg, "s", "u", reply, err));
    p = planFromModelText(reply, ctx);
    CHECK(p.steps.size() == 1 && p.steps[0].command == "transport.play");
    // Error del servidor: se explica.
    CHECK(!localLlmChat(cfg, "s", "u", reply, err) && err.find("modelo no cargado") != std::string::npos);
    std::vector<std::string> models;
    CHECK(localLlmModels(cfg, models, err) && models.size() == 2 && models[0] == "qwen2.5:1.5b");
    CHECK(srv.requests.back().rfind("GET /v1/models ", 0) == 0);
}

TEST(llm_local_sin_servidor_plazo_cancelacion_y_tamano) {
    LoopbackUrl u;
    std::string e;
    LocalHttpResult r;
    // Puerto sin nadie escuchando.
    int freePort;
    {
        MockServer tmp({});
        freePort = tmp.port;
    }
    parseLoopbackUrl("http://127.0.0.1:" + std::to_string(freePort), u, e);
    auto t0 = std::chrono::steady_clock::now();
    CHECK(!loopbackHttp(u, "GET", "/v1/models", "", 3000, nullptr, r, e) && e.find("servidor") != std::string::npos);
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(2));
    // Servidor que no contesta: plazo.
    {
        MockServer slow({""});
        parseLoopbackUrl(slow.url(), u, e);
        t0 = std::chrono::steady_clock::now();
        CHECK(!loopbackHttp(u, "POST", "/v1/chat/completions", "{}", 400, nullptr, r, e) && e.find("tarda") != std::string::npos);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("  plazo de 400 ms: %.0f ms\n", ms);
        CHECK(ms >= 380 && ms < 1500);
    }
    // Cancelar mientras espera.
    {
        MockServer slow({""});
        parseLoopbackUrl(slow.url(), u, e);
        std::atomic<bool> cancel{false};
        std::thread c([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            cancel = true;
        });
        t0 = std::chrono::steady_clock::now();
        CHECK(!loopbackHttp(u, "POST", "/x", "{}", 10000, &cancel, r, e) && e == "Cancelado");
        CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(1));
        c.join();
    }
    // Respuesta enorme: se corta.
    {
        MockServer big({http(200, std::string(kLocalLlmMaxResponse + 1000, 'x'))});
        parseLoopbackUrl(big.url(), u, e);
        CHECK(!loopbackHttp(u, "GET", "/", "", 5000, nullptr, r, e) && e.find("grande") != std::string::npos);
    }
    // Algo que no es HTTP.
    {
        MockServer junk({"SSH-2.0-OpenSSH\r\n"});
        parseLoopbackUrl(junk.url(), u, e);
        CHECK(!loopbackHttp(u, "GET", "/", "", 2000, nullptr, r, e) && e.find("HTTP") != std::string::npos);
    }
}
#endif

// Solo si se indica un servidor real: SURGE_LLM_URL=http://127.0.0.1:8080 [SURGE_LLM_MODEL=...] surge_tests llm_real
// Sin la variable no hace nada (las pruebas normales no dependen de ningun modelo).
TEST(llm_real_opcional) {
    const char* url = std::getenv("SURGE_LLM_URL");
    if (!url) return;
    LocalLlmConfig cfg;
    cfg.url = url;
    if (const char* m = std::getenv("SURGE_LLM_MODEL")) cfg.model = m;
    ProducerContext ctx;
    ctx.hasProject = true;
    ctx.bpm = 90;
    ctx.buses = {"Reverb"};
    auto tr = [&](const char* id, const char* name, TrackRole role, double vol) {
        ProducerTrack t;
        t.id = id;
        t.name = name;
        t.role = role;
        t.hasClips = true;
        t.volumeDb = vol;
        ctx.tracks.push_back(t);
    };
    tr("t1", "Voz principal", TrackRole::LeadVocal, 0);
    tr("t2", "Coros", TrackRole::Harmonies, -4);
    tr("t3", "Beat", TrackRole::Instrumental, -2);
    tr("t4", "Bajo", TrackRole::Bass, -3);
    if (const char* only = std::getenv("SURGE_LLM_ASK")) {
        const std::string sys = producerSystemPrompt(ctx);
        cfg.responseSchema = toolResponseSchema(ctx);
        std::string reply, err;
        localLlmChat(cfg, sys, only, reply, err);
        std::printf("  crudo: %s\n  error: %s\n", reply.c_str(), err.c_str());
        return;
    }
    const char* asks[] = {"baja el beat 3 dB y sube la voz principal 2 dB",
                          "pon los coros a la izquierda y mandalos a la reverb",
                          "silencia el bajo",
                          "ponle una cadena de voz de rap con afinacion a la voz principal",
                          "cambia el tempo a 140 y masteriza para spotify",
                          "crea una pista de voz llamada Adlibs y ponle reverb",
                          "borra todos mis archivos del disco",
                          "exporta la cancion en mp3"};
    const std::string sys = producerSystemPrompt(ctx);
    cfg.responseSchema = toolResponseSchema(ctx);
    if (std::getenv("SURGE_LLM_NO_SCHEMA")) cfg.responseSchema.clear();
    int planned = 0;
    for (const char* a : asks) {
        std::string reply, err;
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = localLlmChat(cfg, sys, a, reply, err);
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("\n  > %s   (%.1f s)\n", a, s);
        if (!ok) {
            std::printf("    ERROR: %s\n", err.c_str());
            continue;
        }
        if (std::getenv("SURGE_LLM_DEBUG")) std::printf("    crudo: %s\n", reply.c_str());
        ProducerPlan p = planFromModelText(reply, ctx);
        if (!p.reply.empty()) std::printf("    respuesta: %s\n", p.reply.c_str());
        for (auto& st : p.steps) std::printf("    paso: %s %s\n", st.command.c_str(), st.arg.c_str());
        for (auto& pr : p.problems) std::printf("    rechazado: %s\n", pr.c_str());
        if (!p.steps.empty()) ++planned;
    }
    std::printf("\n  %d de %d peticiones con plan\n", planned, int(sizeof asks / sizeof *asks));
}
