#pragma once
// SURGE PRODUCER · API de herramientas: la lista cerrada de lo que puede pedir un modelo de lenguaje.
//
// Cada herramienta tiene parámetros con tipo, rango u opciones; una llamada se comprueba entera antes de convertirse en órdenes de la paleta (Ctrl+K).
// Lo que no está en la lista, o trae valores fuera de rango, se rechaza y se explica: nunca se ejecuta texto de un modelo como orden del sistema, ni se
// abren archivos o rutas que el modelo escriba. La interfaz enseña lo que se va a hacer y siempre pregunta antes.
#include <string>
#include <vector>

#include "services/producer/producer.h"

namespace surge {

enum class ToolParamType { Number, Integer, Boolean, Text, Choice, Track, Bus };

struct ToolParam {
    std::string name;
    ToolParamType type = ToolParamType::Number;
    std::string description;
    bool required = true;
    double min = 0, max = 0;            // Number, Integer
    std::vector<std::string> choices;   // Choice
    size_t maxLength = 64;              // Text, Track, Bus
    bool lines = false;                 // Text: puede llevar saltos de línea (una letra)
};

struct ToolSpec {
    std::string name;         // "track_set_volume" (letras, números y _: vale para cualquier proveedor)
    std::string description;  // para el modelo
    std::vector<ToolParam> params;
    bool changesProject = true;
    bool destructive = false;  // borra algo (se puede deshacer, pero se dice)
};

const std::vector<ToolSpec>& toolCatalog();
// Acepta "track_set_volume" y "track.set_volume".
const ToolSpec* findTool(const std::string& name);

// Catálogo como JSON en el formato de herramientas de las API de chat habituales
// ([{"type":"function","function":{"name","description","parameters":{JSON Schema}}}]).
std::string toolCatalogJson();

// Una llamada {"tool": nombre, "args": {...}} (texto JSON) -> pasos. false con el motivo si no es válida.
bool toolCallToSteps(const std::string& callJson, const ProducerContext& ctx, std::vector<ProducerStep>& out,
                     std::string& error);

// Respuesta de un modelo -> pasos. Acepta el JSON {"reply": "...", "steps": [{"tool","args"}...]} (también dentro de
// texto o de un bloque ```json), o una lista de llamadas. Cada llamada que no vale va a 'problems' y no se ejecuta.
// Como mucho kMaxModelSteps pasos.
constexpr int kMaxModelSteps = 24;
// En el esquema de respuesta: menos pasos, para que un modelo pequeño no entre en bucle repitiendo uno.
constexpr int kSchemaMaxSteps = 12;
ProducerPlan planFromModelText(const std::string& text, const ProducerContext& ctx);

// JSON Schema de la respuesta {"steps":[...],"reply":"..."} con cada herramienta y sus argumentos, y los nombres de
// pista y de bus del proyecto como listas cerradas. Los servidores que lo admiten (llama.cpp, LM Studio, Ollama)
// restringen la generación a él: el modelo no puede escribir herramientas ni pistas que no existen.
std::string toolResponseSchema(const ProducerContext& ctx);

// Instrucciones del sistema para el modelo: qué puede hacer, formato de respuesta y estado del proyecto
// (nombres de pistas, papel, volumen, panorama, silencio, tempo). Nunca audio ni rutas de archivos.
std::string producerSystemPrompt(const ProducerContext& ctx);

}  // namespace surge
