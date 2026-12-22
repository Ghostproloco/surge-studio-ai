#pragma once
// Cantar una letra con la voz entrenada (lado C++ de ai/worker/surge_voice/commands_sing.py): qué falta por instalar, cómo
// va cada línea mientras se canta y qué ha salido. La petición la escribe services/song (makeSingJob). No dibuja nada.
#include <atomic>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "json.hpp"
#include "services/voice/voice_engine.h"

namespace surge::voice {

// Carpeta de la voz guía, junto a los modelos del motor.
fs::path guideDir(const Paths& p);

// Lo que contesta «sing-check».
struct SingTools {
    bool known = false, ready = false;
    bool packages = false;                 // faltan piezas de Python
    bool files = false;                    // falta la voz guía, entera o una parte
    double megabytes = 0;                  // lo que queda por bajar
    std::string message;                   // en español, para enseñarlo tal cual
    std::vector<std::string> installArgs;  // lo que se le pasa al Python del motor
};
SingTools parseSingTools(const nlohmann::json& result);

// Pone lo que falte (piezas de Python y voz guía) y lo comprueba. El motor de voz ya tiene que estar. Bloquea: llamar desde
// un trabajo en segundo plano. Si se corta a medias, la próxima vez sigue por donde iba.
using SingStep = std::function<void(const std::string& text, double fraction, const std::string& line)>;
bool installSinger(const Paths& p, const ProcessRunner& run, const SingStep& onStep, const std::atomic<bool>* cancel,
                   SingTools& out, std::string& error);

// Cómo va la canción mientras se canta. Se alimenta con los avisos del trabajador (feed), desde un solo hilo.
struct SingProgress {
    enum class State { Waiting, Singing, Done, Failed };
    struct Line {
        State state = State::Waiting;
        double value = 0;                  // 0..1, contando todas sus voces
        std::string message;               // por qué no ha salido
        std::map<std::string, double> parts;  // lo que lleva cada voz que la canta
    };
    std::string stage;                     // "Cantando con la voz entrenada"
    double value = 0, eta = -1;            // eta: segundos que faltan (-1: aún no se sabe)
    std::string now;                       // línea que se está cantando
    std::map<std::string, Line> lines;     // por identificador: "v1-3"
    // Apunta qué voces cantan cada línea, sacado de la petición: así «hecha» quiere decir hecha en todas.
    void expect(const nlohmann::json& request);
    // true si ha cambiado algo.
    bool feed(const WorkerEvent& e);
    int total() const { return int(lines.size()); }
    int done() const;                      // las que ya están en todas sus voces, y las que no han podido ser
    std::vector<std::string> failed() const;
};

// Resultado de «sing».
struct SungTrack {
    std::string part, path;
    double seconds = 0, peak = 0;
};
// Cuánto de lo cantado cae fuera de lo que la voz practicó al entrenarse, y cuánto habría que mover la canción.
struct SungRange {
    bool known = false;
    double above = 0, below = 0;           // fracción de lo cantado (0..1) por encima y por debajo
    int suggest = 0;                       // semitonos que la acercarían (0: déjala como está)
};
struct SungResult {
    std::vector<SungTrack> parts;
    std::vector<std::string> warnings;
    int failed = 0;
    double elapsed = 0;
    std::string device;
    SungRange range;
};
// false si el resultado no trae ninguna voz.
bool parseSung(const nlohmann::json& result, SungResult& out);

}  // namespace surge::voice
