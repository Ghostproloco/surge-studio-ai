// SURGE PRODUCER · modelo de lenguaje local. Ver local_llm.h.
#include "services/producer/local_llm.h"

#include <algorithm>
#include <chrono>
#include <cstring>

#include "json.hpp"

#if defined(__EMSCRIPTEN__)
#define SURGE_NO_SOCKETS 1
#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
#endif

namespace surge {

using json = nlohmann::ordered_json;  // conserva el orden de las claves del esquema

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

}  // namespace

bool parseLoopbackUrl(const std::string& urlIn, LoopbackUrl& out, std::string& error) {
    std::string url = urlIn;
    while (!url.empty() && url.back() == ' ') url.pop_back();
    while (!url.empty() && url.front() == ' ') url.erase(url.begin());
    for (unsigned char c : url)
        if (c < 0x21 || c > 0x7E) {
            error = "La direccion tiene espacios o caracteres no validos";
            return false;
        }
    const std::string l = lower(url);
    if (l.rfind("http://", 0) != 0) {
        error = "Solo se admite http:// a tu propio ordenador (127.0.0.1 o localhost)";
        return false;
    }
    std::string rest = url.substr(7);
    const size_t slash = rest.find('/');
    std::string authority = slash == std::string::npos ? rest : rest.substr(0, slash);
    std::string path = slash == std::string::npos ? "" : rest.substr(slash);
    if (authority.find('@') != std::string::npos || path.find('?') != std::string::npos || path.find('#') != std::string::npos) {
        error = "La direccion no puede llevar usuario, consulta ni fragmento";
        return false;
    }
    std::string host, portText;
    if (!authority.empty() && authority[0] == '[') {
        const size_t close = authority.find(']');
        if (close == std::string::npos) {
            error = "Direccion IPv6 mal escrita";
            return false;
        }
        host = authority.substr(1, close - 1);
        const std::string after = authority.substr(close + 1);
        if (!after.empty()) {
            if (after[0] != ':') {
                error = "Direccion mal escrita";
                return false;
            }
            portText = after.substr(1);
        }
    } else {
        const size_t colon = authority.find(':');
        host = authority.substr(0, colon);
        if (colon != std::string::npos) portText = authority.substr(colon + 1);
    }
    host = lower(host);
    if (host == "localhost" || host == "127.0.0.1") {
        out.host = "127.0.0.1";
    } else if (host == "::1") {
        out.host = "::1";
    } else {
        error = "Por privacidad solo se conecta a tu propio ordenador (127.0.0.1, localhost o [::1]), no a '" +
                host.substr(0, 60) + "'";
        return false;
    }
    out.port = 80;
    if (!portText.empty()) {
        if (portText.size() > 5 || !std::all_of(portText.begin(), portText.end(), [](char c) { return c >= '0' && c <= '9'; })) {
            error = "Puerto no valido";
            return false;
        }
        out.port = std::stoi(portText);
        if (out.port < 1 || out.port > 65535) {
            error = "Puerto no valido";
            return false;
        }
    }
    while (!path.empty() && path.back() == '/') path.pop_back();
    if (path.find("..") != std::string::npos) {
        error = "Ruta no valida";
        return false;
    }
    out.basePath = path;
    return true;
}

std::string localLlmEndpoint(const LoopbackUrl& u, const std::string& what) {
    std::string base = u.basePath;
    // ".../v1/chat/completions" escrito entero: se usa su raiz.
    for (const char* suffix : {"/chat/completions", "/models"}) {
        const std::string s = suffix;
        if (base.size() >= s.size() && base.compare(base.size() - s.size(), s.size(), s) == 0) base.erase(base.size() - s.size());
    }
    if (base.size() < 3 || base.compare(base.size() - 3, 3, "/v1") != 0) base += "/v1";
    return base + "/" + what;
}

#if defined(SURGE_NO_SOCKETS)

bool loopbackHttp(const LoopbackUrl&, const std::string&, const std::string&, const std::string&, int,
                  const std::atomic<bool>*, LocalHttpResult&, std::string& error) {
    error = "El modelo local no esta disponible en la version web";
    return false;
}

#else

namespace {

#if defined(_WIN32)
using Sock = SOCKET;
const Sock kBad = INVALID_SOCKET;
void closeSock(Sock s) { closesocket(s); }
bool wouldBlock() {
    const int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS;
}
struct NetInit {
    bool ok = false;
    NetInit() {
        WSADATA d;
        ok = WSAStartup(MAKEWORD(2, 2), &d) == 0;
    }
    ~NetInit() {
        if (ok) WSACleanup();
    }
};
void setNonBlocking(Sock s) {
    u_long on = 1;
    ioctlsocket(s, FIONBIO, &on);
}
#else
using Sock = int;
const Sock kBad = -1;
void closeSock(Sock s) { ::close(s); }
bool wouldBlock() { return errno == EINPROGRESS || errno == EWOULDBLOCK || errno == EAGAIN || errno == EINTR; }
struct NetInit {
    bool ok = true;
};
void setNonBlocking(Sock s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
#endif

// Espera a poder leer o escribir, en tramos de 100 ms para atender la cancelacion. 1 listo, 0 plazo, -1 error.
int waitSock(Sock s, bool write, std::chrono::steady_clock::time_point deadline, const std::atomic<bool>* cancel) {
    for (;;) {
        if (cancel && cancel->load()) return -2;
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) return 0;
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        fd_set set;
        FD_ZERO(&set);
        FD_SET(s, &set);
        timeval tv{};
        const long ms = long(std::min<long long>(left, 100));
        tv.tv_sec = ms / 1000;
        tv.tv_usec = (ms % 1000) * 1000;
        const int r = select(int(s) + 1, write ? nullptr : &set, write ? &set : nullptr, nullptr, &tv);
        if (r > 0) return 1;
        if (r < 0 && !wouldBlock()) return -1;
    }
}

bool decodeChunked(const std::string& in, std::string& out) {
    size_t p = 0;
    out.clear();
    for (;;) {
        const size_t eol = in.find("\r\n", p);
        if (eol == std::string::npos) return false;
        const std::string sizeText = in.substr(p, eol - p);
        char* end = nullptr;
        const unsigned long n = std::strtoul(sizeText.c_str(), &end, 16);
        if (end == sizeText.c_str()) return false;
        p = eol + 2;
        if (n == 0) return true;
        if (p + n > in.size()) return false;
        out.append(in, p, n);
        p += n + 2;
    }
}

}  // namespace

bool loopbackHttp(const LoopbackUrl& u, const std::string& method, const std::string& path, const std::string& body,
                  int timeoutMs, const std::atomic<bool>* cancel, LocalHttpResult& out, std::string& error) {
    // Segunda comprobacion: aunque alguien construya un LoopbackUrl a mano, solo se conecta a loopback.
    if (u.host != "127.0.0.1" && u.host != "::1") {
        error = "Solo se permite conectar a 127.0.0.1 o ::1";
        return false;
    }
    if (method != "GET" && method != "POST") {
        error = "Metodo no permitido";
        return false;
    }
    static NetInit net;
    if (!net.ok) {
        error = "No se pudo iniciar la red del sistema";
        return false;
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    const bool v6 = u.host == "::1";
    Sock s = socket(v6 ? AF_INET6 : AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == kBad) {
        error = "No se pudo crear el socket";
        return false;
    }
    setNonBlocking(s);
    int rc;
    if (v6) {
        sockaddr_in6 a{};
        a.sin6_family = AF_INET6;
        a.sin6_port = htons(uint16_t(u.port));
        a.sin6_addr = in6addr_loopback;
        rc = connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a);
    } else {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(uint16_t(u.port));
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        rc = connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a);
    }
    const std::string where = (v6 ? "[::1]:" : "127.0.0.1:") + std::to_string(u.port);
    if (rc != 0) {
        if (!wouldBlock()) {
            closeSock(s);
            error = "No hay ningun servidor escuchando en " + where;
            return false;
        }
        const int w = waitSock(s, true, deadline, cancel);
        int soErr = 0;
        socklen_t len = sizeof soErr;
        if (w == 1) getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soErr), &len);
        if (w != 1 || soErr != 0) {
            closeSock(s);
            error = w == -2 ? "Cancelado" : w == 0 ? "El servidor de " + where + " no contesta" : "No hay ningun servidor escuchando en " + where;
            return false;
        }
    }
    std::string req = method + " " + path + " HTTP/1.1\r\nHost: " + (v6 ? "[::1]" : "127.0.0.1") + ":" + std::to_string(u.port) +
                      "\r\nUser-Agent: SURGE-STUDIO-AI\r\nAccept: application/json\r\nConnection: close\r\n";
    if (method == "POST") req += "Content-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
    req += "\r\n";
    if (method == "POST") req += body;
    size_t sent = 0;
    while (sent < req.size()) {
        const int n = int(send(s, req.data() + sent, int(std::min<size_t>(req.size() - sent, 65536)), 0));
        if (n > 0) {
            sent += size_t(n);
            continue;
        }
        if (n < 0 && wouldBlock() && waitSock(s, true, deadline, cancel) == 1) continue;
        closeSock(s);
        error = cancel && cancel->load() ? "Cancelado" : "No se pudo enviar la peticion a " + where;
        return false;
    }
    std::string raw;
    char buf[16384];
    for (;;) {
        const int w = waitSock(s, false, deadline, cancel);
        if (w != 1) {
            closeSock(s);
            error = w == -2 ? "Cancelado" : w == 0 ? "El modelo tarda demasiado (mas de " + std::to_string(timeoutMs / 1000) + " s)" : "Error de red";
            return false;
        }
        const int n = int(recv(s, buf, sizeof buf, 0));
        if (n == 0) break;
        if (n < 0) {
            if (wouldBlock()) continue;
            break;
        }
        raw.append(buf, size_t(n));
        if (raw.size() > kLocalLlmMaxResponse) {
            closeSock(s);
            error = "La respuesta del servidor es demasiado grande";
            return false;
        }
        // Con Content-Length no hace falta esperar a que cierre.
        const size_t hdrEnd = raw.find("\r\n\r\n");
        if (hdrEnd != std::string::npos) {
            const std::string h = lower(raw.substr(0, hdrEnd));
            const size_t cl = h.find("\r\ncontent-length:");
            if (cl != std::string::npos && raw.size() >= hdrEnd + 4 + std::strtoul(h.c_str() + cl + 17, nullptr, 10)) break;
        }
    }
    closeSock(s);
    const size_t hdrEnd = raw.find("\r\n\r\n");
    if (raw.empty()) {
        error = "El servidor de " + where + " ha cerrado la conexion sin responder (puede haberse caido: mira su ventana)";
        return false;
    }
    if (raw.rfind("HTTP/1.", 0) != 0 || hdrEnd == std::string::npos || raw.size() < 12) {
        error = "El servidor de " + where + " no habla HTTP";
        return false;
    }
    out.status = std::atoi(raw.c_str() + 9);
    const std::string headers = lower(raw.substr(0, hdrEnd));
    std::string payload = raw.substr(hdrEnd + 4);
    const size_t cl = headers.find("\r\ncontent-length:");
    if (headers.find("transfer-encoding: chunked") != std::string::npos) {
        std::string dec;
        if (!decodeChunked(payload, dec)) {
            error = "Respuesta incompleta del servidor";
            return false;
        }
        payload.swap(dec);
    } else if (cl != std::string::npos) {
        const size_t n = std::strtoul(headers.c_str() + cl + 17, nullptr, 10);
        if (payload.size() < n) {
            error = "Respuesta incompleta del servidor";
            return false;
        }
        payload.resize(n);
    }
    out.body = std::move(payload);
    return true;
}

#endif

namespace {

std::string serverError(const LocalHttpResult& r) {
    json j = json::parse(r.body, nullptr, false);
    std::string msg;
    if (j.is_object() && j.contains("error")) {
        const json& e = j["error"];
        if (e.is_string()) msg = e.get<std::string>();
        else if (e.is_object() && e.contains("message") && e["message"].is_string()) msg = e["message"].get<std::string>();
    }
    if (msg.empty()) msg = r.body.substr(0, 200);
    if (msg.size() > 300) msg = msg.substr(0, 300) + "...";
    return "El servidor respondio " + std::to_string(r.status) + (msg.empty() ? "" : ": " + msg);
}

}  // namespace

bool localLlmChat(const LocalLlmConfig& cfg, const std::string& system, const std::string& user, std::string& reply,
                  std::string& error, const std::atomic<bool>* cancel) {
    LoopbackUrl u;
    if (!parseLoopbackUrl(cfg.url, u, error)) return false;
    json req = {{"messages", json::array({{{"role", "system"}, {"content", system}}, {{"role", "user"}, {"content", user}}})},
                {"temperature", 0.1},
                {"max_tokens", std::clamp(cfg.maxTokens, 64, 8192)},
                {"stream", false}};
    if (!cfg.model.empty()) req["model"] = cfg.model;
    const std::string path = localLlmEndpoint(u, "chat/completions");
    const int timeoutMs = std::clamp(cfg.timeoutSec, 5, 600) * 1000;
    LocalHttpResult r;
    std::vector<json> formats;
    if (cfg.jsonMode) {
        json schema = cfg.responseSchema.empty() ? json() : json::parse(cfg.responseSchema, nullptr, false);
        if (!schema.is_discarded() && schema.is_object()) {
            formats.push_back({{"type", "json_schema"}, {"json_schema", {{"name", "surge_plan"}, {"strict", true}, {"schema", schema}}}});
            formats.push_back({{"type", "json_object"}, {"schema", schema}});
        }
        formats.push_back({{"type", "json_object"}});
    }
    formats.push_back(json());  // sin response_format
    for (size_t i = 0; i < formats.size(); ++i) {
        json body = req;
        if (!formats[i].is_null()) body["response_format"] = formats[i];
        if (!loopbackHttp(u, "POST", path, body.dump(-1, ' ', false, json::error_handler_t::replace), timeoutMs, cancel, r, error))
            return false;
        // Formato no admitido por este servidor: siguiente. (Hay servidores que lo dicen con un 500.)
        const std::string lb = lower(r.body.substr(0, 4000));
        const bool aboutFormat = lb.find("response_format") != std::string::npos || lb.find("json_schema") != std::string::npos ||
                                 lb.find("schema") != std::string::npos || lb.find("grammar") != std::string::npos;
        if ((r.status == 400 || r.status == 422 || (r.status >= 500 && aboutFormat)) && i + 1 < formats.size()) continue;
        break;
    }
    if (r.status == 404) {
        error = "El servidor no tiene " + path + " (necesita la API compatible con OpenAI)";
        return false;
    }
    if (r.status != 200) {
        error = serverError(r);
        return false;
    }
    json j = json::parse(r.body, nullptr, false);
    if (!j.is_object() || !j.contains("choices") || !j["choices"].is_array() || j["choices"].empty() ||
        !j["choices"][0].is_object() || !j["choices"][0].contains("message") || !j["choices"][0]["message"].is_object()) {
        error = "Respuesta del modelo con formato desconocido";
        return false;
    }
    const json& msg = j["choices"][0]["message"];
    // Llamadas nativas a herramientas: se pasan al mismo formato que el texto.
    if (msg.contains("tool_calls") && msg["tool_calls"].is_array() && !msg["tool_calls"].empty()) {
        json steps = json::array();
        for (const json& tc : msg["tool_calls"])
            if (tc.is_object() && tc.contains("function") && tc["function"].is_object()) steps.push_back(tc["function"]);
        json o = {{"steps", steps}};
        if (msg.contains("content") && msg["content"].is_string()) o["reply"] = msg["content"];
        reply = o.dump();
        return true;
    }
    if (!msg.contains("content") || !msg["content"].is_string()) {
        error = "El modelo no ha devuelto texto";
        return false;
    }
    reply = msg["content"].get<std::string>();
    return true;
}

bool localLlmModels(const LocalLlmConfig& cfg, std::vector<std::string>& models, std::string& error) {
    LoopbackUrl u;
    if (!parseLoopbackUrl(cfg.url, u, error)) return false;
    LocalHttpResult r;
    if (!loopbackHttp(u, "GET", localLlmEndpoint(u, "models"), "", 8000, nullptr, r, error)) return false;
    if (r.status != 200) {
        error = serverError(r);
        return false;
    }
    json j = json::parse(r.body, nullptr, false);
    models.clear();
    if (j.is_object() && j.contains("data") && j["data"].is_array())
        for (const json& m : j["data"])
            if (m.is_object() && m.contains("id") && m["id"].is_string() && models.size() < 200) models.push_back(m["id"].get<std::string>().substr(0, 200));
    return true;
}

}  // namespace surge
