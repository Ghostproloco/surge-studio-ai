#pragma once
// Ventana «Crear una instrumental»: lo que recuerda mientras el programa está abierto. Nada de esto se guarda: lo que se
// queda en la canción es la instrumental elegida, con su receta (Project::beat).
#include <array>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "services/beat/beat.h"
#include "ui/app.h"

namespace surge {

// Una idea. Su forma se ve en cuanto se pide; se oye cuando termina de hacerse.
struct BeatIdea {
    enum class State { Waiting, Making, Ready, Failed };
    int id = 0;
    State state = State::Waiting;
    beat::BeatRequest request;
    beat::BeatPlan plan;
    bool toSong = false;                 // hecha al tempo de la canción que ya hay
    std::shared_ptr<beat::BeatBuild> build;
    AudioBufferPtr heard;                // a la frecuencia de la tarjeta de sonido
    std::vector<float> shape, wave;      // la forma que se saca de sus notas, y su onda de verdad
    float grown = 0;                     // 0..1: el paso de una a otra
    double lookAt = 0;                   // dónde se dejó de oír (0..1)
    double readyAt = -10;                // cuándo acabó de hacerse
    std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<double>> progress = std::make_shared<std::atomic<double>>(0.0);
    std::string error;
};

struct BeatUi {
    // ---- Crear ----
    std::string text;                    // la frase: los botones escriben en ella
    std::string readText = "?";          // la última que se leyó, y lo que se entendió
    beat::ParsedRequest read;
    double seconds = 0;                  // lo que tardará cada idea en este equipo
    int count = 2;                       // cuántas ideas
    std::vector<BeatIdea> ideas;         // las más nuevas, primero
    int nextId = 1;
    float headRoom = 0;                  // lo que ocupan los ejemplos bajo la frase
    std::map<std::string, int> named;    // cuántas ideas han salido con cada nombre
    bool toSong = true;                  // al tempo de la canción, cuando ya hay algo grabado
    bool atCursor = false;
    uint32_t seed = 0;                   // 0: aún sin elegir
    // La voz que ya está grabada, sin música todavía: a qué tempo va y en qué tono canta, para hacerle la base encima. Se oye una vez cada una.
    struct Singer {
        std::string of;                  // qué voz y dónde: si cambia, se vuelve a oír
        bool listening = false, known = false;
        beat::VoicePace pace;
        std::vector<beat::VoiceHit> hits;   // sus sílabas, para saber dónde se apoya
        bool voice = true;               // false: no suena a nadie cantando
        double from = 0;                 // segundo de la canción desde el que se ha oído
        int key = -1, mode = 0;          // -1: no está claro
        std::vector<std::function<void()>> then;   // lo que espera a saberlo
    } singer;
    // Un compás de cada género, para dibujarlo en su botón.
    struct Pattern {
        bool ready = false;
        int steps = 16;
        std::array<std::array<float, 16>, 3> hits{};
        double bpm = 120;
    };
    std::array<Pattern, size_t(beat::Genre::Count)> patterns;

    // ---- Cambiar la que hay ----
    int tab = 0;
    int face = 0;                        // en el teléfono, lo que se ve: pedirla, las ideas o la que hay
    bool sawBeat = false;
    std::string change, readChange = "?";
    beat::ParsedRequest changeRead;
    bool changing = false;               // se está rehaciendo
    std::string waiting, waitingFor;     // lo pedido mientras tanto, y en qué proyecto
    std::string changingWhat;
    std::shared_ptr<std::atomic<bool>> changeCancel;
    std::shared_ptr<std::atomic<double>> changeProgress;
    std::string planRecipe = "?";        // receta de la que se ha sacado 'plan'
    beat::BeatPlan plan;

    // ---- En el navegador, donde la página se puede cerrar sola: la frase y las recetas de las ideas ----
    bool loaded = false;
    std::string saved;
    double saveAt = 0;

    BeatIdea* find(int id);
};

namespace beatui {

void window(App& app);
bool making(const App& app);      // se está haciendo una idea, o rehaciendo la instrumental que hay
void saveDraft(App& app);
void loadDraft(App& app);         // y ofrece volver a las ideas que se quedaron sin usar
// Cada fotograma, esté o no la ventana: en cuanto termina un cambio, hace el que se quedó esperando.
void tick(App& app);
// Mueve la voz una semicorchea antes (-1) o después (1), o las que se pidan, y ofrece seguir. 'said': qué ha pasado.
bool nudgeVoice(App& app, int steps, std::string& said);
// La base que hay dura lo que la voz.
bool lastAsVoice(App& app, std::string& said);
// «Al terminar: más lenta», con su botón de quitar. true si se ha pulsado.
bool waiting(const std::string& what, float s);
// Lo que se está oyendo: "idea:<n>".
std::string tagOf(const BeatIdea& d);

// ---- Piezas que comparte con «Canción desde la letra» ----
const char* genreName(beat::Genre g);
unsigned genreColor(beat::Genre g);
struct MoodLook {
    beat::Mood mood;
    const char* name;
    unsigned color;
};
const std::vector<MoodLook>& moods();
unsigned sectionColor(beat::SectionKind k);
// Hay algo en el proyecto que no es de la instrumental ni de la canción hecha con ella: entonces manda el tempo que ya tiene.
bool hasOwnMaterial(const Project& p);
// Una voz (o varias) sin nada debajo: el tempo del proyecto puede no ser el suyo. Vacío: no es el caso. Si lo es, la pista que hay que oír.
std::string loneVoice(const Project& p);
std::string bpmText(double bpm);
std::string clock(double seconds);  // "2:12"
// Coloca el siguiente control en esta línea si cabe y, si no, en la de abajo.
void flow(float width, float gap);
float chipWidth(const char* label, float s);
bool chip(const char* label, bool on, unsigned color, float s, const char* tip = nullptr);
void heading(const char* text);
// Etiquetas con lo que se ha entendido y, en amarillo, lo que no.
void understood(const beat::ParsedRequest& q, float s);

}  // namespace beatui
}  // namespace surge
