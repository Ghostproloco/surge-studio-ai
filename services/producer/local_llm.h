#pragma once
// SURGE PRODUCER · modelo de lenguaje local opcional (1.6).
//
// Habla con un servidor que la persona tiene en SU ordenador (Ollama, llama.cpp server, LM Studio...) por la API
// compatible con OpenAI (/v1/chat/completions). Solo se conecta a 127.0.0.1, ::1 o localhost (que se resuelve a
// 127.0.0.1 sin DNS ni proxy): cualquier otra direccion se rechaza antes de abrir un socket. No sigue redirecciones.
//
// Lo que se envia: las instrucciones con la lista de herramientas, el estado del proyecto (nombres de pistas,
// volumenes, tempo) y la peticion escrita. Nunca audio, rutas de archivos ni claves. La respuesta del modelo solo se
// usa como texto para planFromModelText (tool_api.h): no se ejecuta nada que el modelo escriba.
//
// No existe en la version web.
#include <atomic>
#include <string>
#include <vector>

namespace surge {

struct LoopbackUrl {
    std::string host;  // "127.0.0.1" o "::1"
    int port = 0;
    std::string basePath;  // sin barra final ("" o "/v1"...)
};

// Solo http://127.0.0.1, http://localhost, http://[::1] con puerto opcional (80 por defecto) y ruta opcional.
bool parseLoopbackUrl(const std::string& url, LoopbackUrl& out, std::string& error);

struct LocalHttpResult {
    int status = 0;
    std::string body;
};

constexpr size_t kLocalLlmMaxResponse = 1024 * 1024;  // respuesta HTTP completa como mucho 1 MB

// Peticion HTTP/1.1 simple (Connection: close). Respeta el plazo total y 'cancel'. false si no hay respuesta.
bool loopbackHttp(const LoopbackUrl& u, const std::string& method, const std::string& path, const std::string& body,
                  int timeoutMs, const std::atomic<bool>* cancel, LocalHttpResult& out, std::string& error);

struct LocalLlmConfig {
    std::string url = "http://127.0.0.1:11434";  // Ollama; llama.cpp server suele ser :8080 y LM Studio :1234
    std::string model;                           // vacio: el que tenga cargado el servidor (Ollama lo exige)
    int timeoutSec = 120;
    int maxTokens = 1024;
    bool jsonMode = true;  // pide JSON; si el servidor no lo admite se repite sin pedirlo
    // JSON Schema de la respuesta (toolResponseSchema). Se prueba en este orden, pasando al siguiente si el servidor
    // contesta 400/422: response_format json_schema (OpenAI, llama.cpp, LM Studio, Ollama), json_object con schema
    // (llama-cpp-python), json_object, nada.
    std::string responseSchema;
};

// Una conversacion de un turno. 'reply' es el texto del modelo (o las llamadas a herramientas que haya devuelto,
// convertidas a {"steps":[...]}).
bool localLlmChat(const LocalLlmConfig& cfg, const std::string& system, const std::string& user, std::string& reply,
                  std::string& error, const std::atomic<bool>* cancel = nullptr);

// Modelos que ofrece el servidor (GET /v1/models). Sirve tambien para probar la conexion.
bool localLlmModels(const LocalLlmConfig& cfg, std::vector<std::string>& models, std::string& error);

// Ruta del endpoint: "/v1/chat/completions" o "/v1/models" bajo la ruta base de la URL.
std::string localLlmEndpoint(const LoopbackUrl& u, const std::string& what);

}  // namespace surge
