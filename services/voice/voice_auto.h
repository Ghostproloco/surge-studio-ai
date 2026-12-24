#pragma once
// Entrenar una voz de principio a fin (orden "auto" del trabajador, ai/worker/surge_voice/autovoice.py): lo que se le
// pide, lo que va contando y las preguntas que hace. El trabajador mide el ordenador, escucha los audios, limpia la voz,
// elige las mejores frases, entrena y guarda la voz; se puede parar en cualquier momento y seguir otro día.
//
// Lo elegido se guarda en entrenamiento.json (clave "auto"); el punto exacto en el que va, en auto.json, que escribe el
// trabajador. Sin interfaz ni procesos.
#include <map>
#include <string>
#include <vector>

#include "json.hpp"
#include "services/voice/voice_library.h"
#include "services/voice/voice_training.h"

namespace surge::voice {

// Qué hacer con la música y el ruido de un audio. Voice: ya es la voz sola, así que no hay nada que separar.
enum class Treat { Auto, Music, Noise, Keep, Voice };
constexpr int kTreats = 5;
// "Decide SURGE", "Quitar la música", "Quitar el ruido", "Dejarlo como está", "Ya es la voz sola".
const char* treatLabel(Treat t);

struct AutoSource {
    std::string path;   // lo que se añadió (vacío si era un clip del proyecto)
    std::string wav;    // copia en WAV dentro del entrenamiento, si hizo falta
    std::string id, title;
    Treat treat = Treat::Auto;
    bool byHand = false;  // lo ha elegido la persona en su lista: manda sobre la casilla de todos
    bool named = false;   // se ha marcado solo, porque su nombre ya dice que es la voz sola
    double seconds = 0;
    // Lo que cuenta el trabajador:
    std::string state, stateText, note;  // waiting | listening | ready | cleaning | done | enough | later | changed | failed
    std::string warn;                    // lo que tiene que saber quien mira la lista: "Suena música debajo: se le quita"
    double value = 0, good = 0, regular = 0;
    const std::string& file() const { return wav.empty() ? path : wav; }
    bool working() const { return state == "listening" || state == "cleaning"; }
};

struct AutoQuality {
    std::string id, label;  // fast | good | best
    double minutes = 0;     // voz limpia que busca
    double eta = -1;        // segundos en este ordenador (-1 = aún no se sabe)
};
std::vector<AutoQuality> autoQualities();
// Tiempos medidos (resultado de la orden cuando solo se le pide el plan).
void readQualityTimes(const nlohmann::json& result, std::vector<AutoQuality>& out);

// Lo que elige la persona antes de empezar.
struct AutoDraft {
    std::string name;
    std::string quality = "good";
    VoiceRights rights;
    bool alone = false;  // «Mis audios ya son la voz sola»: vale para todos, también para los que se añadan después
    std::vector<AutoSource> sources;
    double seconds() const;
    std::string freeId() const;  // identificador sin usar para un audio nuevo
    AutoSource& add(const std::string& path, const std::string& title, double seconds = 0);
    Treat treatOf(const AutoSource& s) const { return alone && !s.byHand ? Treat::Voice : s.treat; }   // lo que se le va a hacer
    // Hace falta lo que quita la música. 'coming': títulos de lo que aún está por bajar.
    bool needsSeparator(const std::vector<std::string>& coming = {}) const;
};
nlohmann::json draftToJson(const AutoDraft& d);
AutoDraft draftFromJson(const nlohmann::json& j);
// Lo primero que falta para poder empezar, o vacío. 'more': hay vídeos pendientes de bajar, así que audio va a haber.
std::string draftMissing(const AutoDraft& d, bool more = false);

// Permiso tal como lo pide el trabajador, con la huella del documento. 'folder': donde está el documento.
bool autoConsent(const AutoDraft& d, const fs::path& folder, nlohmann::json& out, std::string& error);
// 'answer': respuesta a la última pregunta (nulo si no hay). 'planOnly': medir y escuchar, sin entrenar.
// 'restart': lo ha pedido la persona; sin eso, un entrenamiento a medias no se empieza nunca de cero.
nlohmann::json makeAutoRequest(const Paths& p, const Training& t, const AutoDraft& d, const nlohmann::json& consent,
                               const fs::path& output, const std::string& version, const nlohmann::json& answer, bool planOnly, bool restart = false);
fs::path autoPauseFile(const Training& t);
fs::path autoCancelFile(const Training& t);
bool isGuided(const Training& t);
// Dónde se guardará la voz: se decide una vez y se apunta en el entrenamiento, para que al seguir otro día sea la misma.
fs::path autoOutput(Training& t, const fs::path& modelsDir);

struct AutoPhase {
    const char *id, *label;
};
extern const AutoPhase kAutoPhases[7];

// Cómo va: se actualiza con cada aviso del trabajador.
struct AutoStatus {
    int phase = 0;  // 1..7 (0 = todavía no ha empezado)
    std::string message, etaText;
    double phaseValue = 0, value = 0, eta = -1;
    double good = 0, goal = 0;  // segundos de voz limpia que hay y que se buscan
    int epoch = 0, epochs = 0;
    std::string preview, previewReal;
    std::vector<nlohmann::json> finished;  // vueltas terminadas desde la última vez que se recogieron
    // true si era un aviso de progreso ("auto"). Actualiza también el estado de cada audio.
    bool apply(const nlohmann::json& event, std::vector<AutoSource>& sources);
};
// Apunta una vuelta en el historial; si se repite (al seguir desde un guardado anterior) sustituye a la que hubiera.
void addEpoch(nlohmann::json& history, const nlohmann::json& epoch);
// Cuánto se ha acercado a la voz real tras cada vuelta (0 = como al empezar, 0,25 = un 25 % más cerca).
std::vector<float> learningCurve(const nlohmann::json& history);

// Lo que el trabajador ha dejado apuntado en la carpeta (auto.json) y la ventana necesita antes de lanzarlo otra vez.
struct AutoState {
    bool half = false;                // hay un entrenamiento a medias: se sigue donde iba, y lo que se añada entra después
    int epochs = 0;                   // vueltas que lleva
    std::string stems;                // lo contestado sobre quitar la música: "accept", "skip" o nada
    bool oldClean = false;            // alguna canción se limpió con el separador ligero: el bueno la deja mucho mejor
    bool again = false;               // se ha pedido empezar otra vez, y lo que estaba a medias aún sigue entero: se puede volver
    struct Known {
        nlohmann::json way;               // cómo se le pidió que lo tratara
        bool song = false;                // ya ha oído música en él
    };
    std::map<std::string, Known> audios;  // los que ya conoce
    bool knows(const std::string& path) const;
    bool changed(const std::string& path, Treat now) const;   // lo conoce, y ahora se le pide otra cosa
};
AutoState readAutoState(const fs::path& trainingDir);

// Lo que el trabajador no puede decidir solo.
struct AutoSpeaker {
    struct Sample {
        std::string path, title, at;
        double seconds = 0;
    };
    std::string id;
    double seconds = 0, tone = 0;
    int audios = 0;  // en cuántos suena
    bool chosen = false;
    std::vector<Sample> samples;
};
struct AutoQuestion {
    std::string what;  // "" = ninguna | speaker | more_audio | stems_model
    std::string message;
    std::vector<AutoSpeaker> speakers;
    bool canContinue = false;  // more_audio: se puede seguir con lo que hay
    bool songs = false;        // speaker: son canciones, y una misma persona sale en varios grupos: vienen todos marcados
    double usable = 0;         // more_audio: segundos que sirven
    double apart = 0;          // more_audio: los que se han dejado fuera por la voz que se eligió
    bool noStems = false;      // more_audio: se dijo de seguir sin quitar la música
    double megabytes = 0;      // stems_model: lo que ocupa la descarga
    explicit operator bool() const { return !what.empty(); }
};
bool parseQuestion(const nlohmann::json& event, AutoQuestion& out);
nlohmann::json questionToJson(const AutoQuestion& q);
// {"speaker": [...]} con las voces marcadas; nulo si no hay ninguna.
nlohmann::json speakerAnswer(const AutoQuestion& q);

// Cuando termina.
struct AutoDone {
    std::string output, message, preview, previewReal;
    std::vector<std::string> tips;
    std::vector<std::string> words;   // cómo canta, dicho en palabras
    bool learned = false;             // se le ha mirado cómo canta (con los audios que había puede no haber salido nada)
    double voiceSeconds = 0;
    int phrases = 0, epochs = 0, bestEpoch = 0;
    bool stopped = false;  // paró solo porque ya no mejoraba
    bool again = false;    // algún audio se quedó fuera por ser de otra voz: se puede volver a elegir
};
bool parseDone(const nlohmann::json& result, AutoDone& out);

}  // namespace surge::voice
