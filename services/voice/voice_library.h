#pragma once
// Biblioteca de voces de Voice Lab: la ficha que acompaña a cada modelo.
//
// Junto a "Mi voz.surgevoice" se guarda "Mi voz.surgevoice.ficha.json" con de quién es la voz, en qué se basa el permiso,
// el registro (grave, media, aguda) si el modelo no lo dice, y los datos leídos por el motor para no volver a leerlos.
// Si hay permiso por escrito se copia al lado ("Mi voz.surgevoice.permiso.pdf") para que viaje con la voz.
// Los modelos no se modifican nunca. No dibuja nada.
#include <string>
#include <vector>

#include "json.hpp"
#include "services/util/paths.h"

namespace surge::voice {

// De quién es la voz y por qué se puede usar.
struct VoiceRights {
    std::string basis;     // "own" | "written_permission" | "open_license" | "" (sin declarar)
    std::string owner;     // de quién es la voz
    std::string date;      // cuándo se declaró
    std::string document;  // permiso guardado junto a la voz (nombre de archivo)
    std::string note;      // para qué se dio el permiso, si se quiere apuntar
    bool confirmed = false;
    // Falta algo para poder usarla: "" = todo en orden. Una voz ajena necesita nombre y el permiso: un documento, o el mensaje donde lo da.
    std::string missing() const;
    bool complete() const { return missing().empty(); }
};
nlohmann::json rightsToJson(const VoiceRights& r);
VoiceRights rightsFromJson(const nlohmann::json& j);
// Declaracion guardada dentro de un .surgevoice (formato nuevo o el de las versiones anteriores).
VoiceRights rightsFromConsent(const nlohmann::json& consent);
// Lo que falta, con el permiso a medio pegar: un mensaje demasiado corto no es lo mismo que ninguno. 'missing' es lo que ha dicho missing().
std::string permissionHint(const std::string& missing, const std::string& pasted);
// "Tu voz", "Con permiso de Ana", "Licencia abierta", "Falta el permiso", "Falta decir de quién es".
std::string rightsLabel(const VoiceRights& r);

// Tramo en el que canta o habla una voz, en Hz (5 %, mitad y 95 % de lo que suena).
struct VoiceRange {
    double low = 0, mid = 0, high = 0;
    bool known() const { return low > 20 && mid >= low && high >= mid && high < 3000; }
};
bool parseRange(const nlohmann::json& j, VoiceRange& out);
nlohmann::json rangeToJson(const VoiceRange& r);
// Registro elegido a mano para un modelo que no lo dice: "grave" | "media" | "aguda".
VoiceRange rangeForRegister(const std::string& reg);
// "grave" por debajo de 135 Hz, "media" hasta 190 y "aguda" por encima (nota central al hablar o cantar).
std::string registerOf(const VoiceRange& r);

struct VoiceCard {
    std::string path;  // modelo (.surgevoice o .pth), UTF-8
    std::string name;
    std::string index;        // índice que lo acompaña (.pth); vacío si va dentro o no hay
    std::string sample;       // WAV de muestra junto al modelo, o vacío
    std::string registerName; // elegido a mano; vacío = el del modelo o desconocido
    VoiceRights rights;
    nlohmann::json info;      // lo que ha leído el motor (comando inspect); nulo si aún no se ha leído
    unsigned long long bytes = 0;
    bool surgevoice = false;
    VoiceRange range() const;       // el del modelo o, si no lo dice, el elegido a mano
    bool rangeFromModel() const;
    std::string error() const;      // motivo por el que el modelo no se puede usar, o vacío
    bool hasIndex() const;
};

// Datos de un .surgevoice leidos de su manifiesto, sin abrir el motor (que ya comprueba las huellas al cargar la voz).
// Misma forma que la respuesta de "inspect". Nulo si hay que preguntarselo al motor; {"error"} si no es un .surgevoice.
nlohmann::json readManifestInfo(const fs::path& model);
fs::path cardFile(const fs::path& model);
// Muestra que se puede escuchar en la biblioteca ("Mi voz.surgevoice.muestra.wav").
fs::path sampleFile(const fs::path& model);
VoiceCard loadCard(const fs::path& model);
bool saveCard(const VoiceCard& c, std::string& error);
// Voces de la carpeta, por nombre. Los archivos que no son modelos se ignoran.
std::vector<VoiceCard> listVoices(const fs::path& dir);
// Copia un modelo (y su índice, si lo hay) a la biblioteca con un nombre libre. Nunca mueve ni sobrescribe.
bool addVoice(const fs::path& model, const fs::path& dir, fs::path& out, std::string& error);
// Copia el documento del permiso junto al modelo y lo apunta en la ficha (sin guardarla).
bool attachDocument(VoiceCard& c, const fs::path& document, std::string& error);
// Lo mismo cuando el permiso llego en un mensaje o un correo: se pega tal cual y se guarda en un .txt junto al modelo, con la fecha.
bool attachMessage(VoiceCard& c, const std::string& message, std::string& error);
// Es un mensaje, y no un "vale" suelto. Solo cuentan las letras de lo que dice: ni la cabecera que pone WhatsApp al copiar, ni enlaces, ni emojis.
bool messageEnough(const std::string& message);
bool writePermission(const fs::path& to, const std::string& message, std::string& error);

}  // namespace surge::voice
