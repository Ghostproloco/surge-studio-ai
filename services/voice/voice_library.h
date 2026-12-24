#pragma once
// Biblioteca de voces de Voice Lab: la ficha que acompaña a cada modelo.
//
// Junto a "Mi voz.surgevoice" se guarda "Mi voz.surgevoice.ficha.json" con de quién es la voz, en qué se basa el permiso,
// el registro (grave, media, aguda) si el modelo no lo dice, y los datos leídos por el motor para no volver a leerlos.
// Si hay permiso por escrito se copia al lado ("Mi voz.surgevoice.permiso.pdf") para que viaje con la voz.
// Los modelos no se modifican nunca. No dibuja nada.
#include <array>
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

// Cómo canta la persona de la voz, medido al entrenarla (ai/worker/surge_voice/manner.py, «manner» en el manifiesto). Aquí solo está lo que
// le hace falta a quien compone; lo demás (vibrato, pasos entre notas, ataques...) lo usa quien canta. Son medidas, no melodías suyas.
struct SingerHabits {
    struct Pace {
        double rate = 0, fast = 0;     // sílabas por segundo: las de siempre y las de sus frases rápidas
        int n = 0;                     // sílabas oídas
        bool operator==(const Pace&) const = default;
    };
    double seconds = 0, sungSeconds = 0;                       // lo que se le ha oído, y de eso, cantando
    double low = 0, from = 0, to = 0, high = 0, top = 0, bottom = 0;   // notas MIDI: dónde está el 5, 25, 75 y 95 % de lo cantado, techo y suelo
    double talk = 0;                   // nota central rapeando
    double spoken = 0;                 // parte de lo oído que va rapeado o hablado
    Pace sung, melodic, rap;
    double same = 0, wide = 0;         // de cada nota a la siguiente: parte que se repite y parte que salta una tercera o más
    double melisma = 0;                // finales de frase con más de una nota
    int moves = 0;                     // pasos oídos
    std::vector<std::array<float, 6>> shapes;                  // por dónde sube y baja una frase (cinco alturas en semitonos) y cuántas van así
    // Su ritmo: unas cuantas frases suyas de verdad, solo con el paso del compás en el que cae cada sílaba. Ni notas ni palabras.
    struct Phrase {
        int say = 0;                   // 0 cantada, 1 melódica, 2 rapeada
        double bpm = 0;                // el tempo en el que se cuenta (80..160)
        int grid = 4, num = 4;         // pasos por pulso (4 semicorcheas, 3 tresillos) y pulsos por compás
        bool one = true;               // se sabe cuál es el uno del compás; si no, solo vale el sitio dentro del pulso
        std::vector<int> at, on;       // el paso de cada sílaba, contado desde el uno, y en cuáles se apoya
        int end = 0;                   // en qué paso se calla
        double bars = 0;               // compases hasta la siguiente, si va seguida (0: no se sabe)
        bool operator==(const Phrase&) const = default;
    };
    struct Flow {
        int songs = 0, n = 0;          // de cuántas canciones y cuántas sílabas sale
        double tight = 0, tempo = 0;   // lo pegadas que van al compás, y a qué tempo canta más
        double triplet = 0, early = 0, late = 0;   // parte de sus frases en tresillos, que entran antes del uno y que entran tarde
        std::vector<Phrase> lines;
        bool known() const { return !lines.empty(); }
        bool operator==(const Flow&) const = default;
    } flow;
    bool known() const { return seconds > 0; }
    bool operator==(const SingerHabits&) const = default;
};
SingerHabits habitsFrom(const nlohmann::json& manner);         // lo que no se entienda se queda sin saber
nlohmann::json habitsToJson(const SingerHabits& h);            // con la misma forma, para guardarlo en la canción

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
    nlohmann::json manner() const;  // su perfil de canto, o nulo si la voz es de antes
    bool hasManner() const { return info.is_object() && info.contains("manner") && info["manner"].is_object(); }
    bool hasFlow() const;           // y su ritmo
    std::vector<std::string> mannerWords() const;   // lo mismo, dicho en palabras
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
