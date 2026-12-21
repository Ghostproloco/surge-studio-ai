#pragma once
// SURGE PRODUCER · API de herramientas (1.6).
//
// Lista blanca tipada de lo que un asistente (reglas o modelo de lenguaje) puede pedir. Cada herramienta tiene
// parametros con tipo, rango u opciones; una llamada se valida entera antes de convertirse en pasos de comandos
// internos (los de la paleta Ctrl+K). Lo que no esta en la lista, o trae valores fuera de rango, se rechaza y se
// explica: nunca se ejecuta texto de un modelo como orden del sistema, ni se abren archivos o rutas que el modelo
// escriba. Los pasos se muestran como plan y la interfaz los ejecuta al confirmar, en un solo paso de deshacer.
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
};

struct ToolSpec {
    std::string name;         // "track_set_volume" (letras, numeros y _: valido para cualquier proveedor)
    std::string description;  // en espanol, para el modelo y para la ayuda
    std::vector<ToolParam> params;
    bool changesProject = true;
    bool destructive = false;  // borra algo (se puede deshacer, pero se marca en el plan)
};

const std::vector<ToolSpec>& toolCatalog();
// Acepta "track_set_volume" y "track.set_volume".
const ToolSpec* findTool(const std::string& name);

// Catalogo como JSON en el formato de herramientas de las API compatibles con OpenAI
// ([{"type":"function","function":{"name","description","parameters":{JSON Schema}}}]).
std::string toolCatalogJson();

// Una llamada {"tool": nombre, "args": {...}} (texto JSON) -> pasos. false con el motivo si no es valida.
bool toolCallToSteps(const std::string& callJson, const ProducerContext& ctx, std::vector<ProducerStep>& out,
                     std::string& error);

// Respuesta de un modelo -> plan. Acepta el JSON {"reply": "...", "steps": [{"tool","args"}...]} (tambien dentro de
// texto o de un bloque ```json), o una lista de llamadas. Cada llamada invalida va a 'problems' y no se ejecuta.
// Como mucho kMaxModelSteps pasos.
constexpr int kMaxModelSteps = 24;
// En el esquema de respuesta: menos pasos, para que un modelo pequeno no entre en bucle repitiendo uno.
constexpr int kSchemaMaxSteps = 12;
ProducerPlan planFromModelText(const std::string& text, const ProducerContext& ctx);

// JSON Schema de la respuesta {"steps":[...],"reply":"..."} con cada herramienta y sus argumentos, y los nombres de
// pista y de bus del proyecto como listas cerradas. Los servidores que lo admiten (llama.cpp, LM Studio, Ollama)
// restringen la generacion a el: el modelo no puede escribir herramientas ni pistas que no existen.
std::string toolResponseSchema(const ProducerContext& ctx);

// Instrucciones del sistema para el modelo: que puede hacer, formato de respuesta y estado del proyecto
// (nombres de pistas, papel, volumen, panorama, silencio, tempo). Nunca audio ni rutas de archivos.
std::string producerSystemPrompt(const ProducerContext& ctx);

}  // namespace surge
