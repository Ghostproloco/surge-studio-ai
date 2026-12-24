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
#include "services/music_ai/music_engine.h"
#include "services/music_ai/music_judge.h"
#include "ui/app.h"

namespace surge {

// Una version de la instrumental tocada por la IA de musica.
struct AiTake {
    uint32_t seed = 0;
    int freedom = 1;                     // musicai::freedoms()
    std::string model;
    musicai::Verdict verdict;
    bool good = true;                    // la inventada: va a tempo, está en su tono, no se calla y lleva melodía (musicai::FreeVerdict::usable)
    bool tune = false;                   // y la melodía es la de SURGE, con libertades: la suya no salía, o no la podía inventar
    struct Piece {
        std::string part;                // "ia", o una por familia: "ia_bateria", "ia_bajo", "ia_musica"
        std::string file;                // WAV al nivel de la mezcla de SURGE, lista para la cancion
    };
    std::vector<Piece> pieces;
    std::string key;                     // si ha salido en otro tono, cual ("Em"); vacio: el que se pidio
    AudioBufferPtr heard;                // por el master: como suena en la cancion
    std::vector<float> wave;
};

// Lo que se le ha pedido y como va.
struct AiState {
    bool asked = false, making = false;
    int freedom = -1;                    // con que manera la esta tocando
    double since = 0;                    // cuando empezo, para decir lo que queda
    std::string stage, error;
    std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<double>> progress = std::make_shared<std::atomic<double>>(0.0);
};

// Una idea. Su forma se ve en cuanto se pide; se oye cuando termina de hacerse.
struct BeatIdea {
    enum class State { Waiting, Making, Ready, Failed };
    int id = 0, batch = 0;               // y la vez que se pulso «Crear»: las de la ultima van por delante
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
    // ---- Tocada por la IA ----
    std::vector<AiTake> takes;           // la mejor, primero
    int take = -1;                       // la que se oye y se usa (-1: la de SURGE)
    AiState ai;
    const AudioBufferPtr& sound() const { return take >= 0 && take < int(takes.size()) ? takes[size_t(take)].heard : heard; }
    const std::vector<float>& shown() const { return take >= 0 && take < int(takes.size()) ? takes[size_t(take)].wave : wave; }
};

// «IA de música»: lo que hay instalado y lo que se le ha pedido.
struct MusicAiUi {
    bool read = false;                   // ya se ha mirado que hay
    voice::Paths paths;
    musicai::State state;
    bool pythonChecking = false, pythonChecked = false;
    voice::PythonFound python;
    // Instalar
    bool installing = false;
    std::shared_ptr<App::VoiceProgress> prog;
    std::shared_ptr<std::atomic<bool>> cancel;
    std::string error;
    int cuda = -1;                       // -1: segun la tarjeta que haya
    bool large = false, sureRemove = false;
    bool lean = false;                   // solo para repasar la voz (ui/song/song_polish.cpp): basta la red que canta, sin la que compone
    std::string card;                    // la tarjeta NVIDIA que ve el sistema, y su memoria
    double cardGb = 0;
    bool old = false;          // es NVIDIA, pero de antes de las que admite el motor
    // Tocar
    struct Ask {
        int idea = 0;                    // 0: la que hay en la cancion
        int count = 2, freedom = 1;
        bool stems = false;
        double from = -1, to = -1;       // solo ese trozo de la version que hay
        std::string part;                // como se llama ese trozo
        bool tell = false;               // lo ha pedido el asistente: se le contesta alli
        bool alone = false;              // no lo ha pedido nadie: va detras de cada instrumental nueva
        std::string project;             // si es para la cancion, para cual
    };
    std::vector<Ask> queue;              // de una en una
    std::vector<Ask> waiting;            // lo que se pidio antes de tenerla instalada
    std::vector<Ask> after;              // y lo que espera a que SURGE acabe de hacer o de cambiar la instrumental
    std::string timed = "?";             // la frase de la que se ha calculado lo que tarda, y cuantos segundos de musica son
    double length = 0;
    int busy = -1;                       // la idea que esta tocando (-1: ninguna)
    bool offered = false;                // ya se ha ofrecido instalarla sin que nadie la pida: con una vez basta
    bool quiet = false, back = false;    // lo que se esta parando: sin decir nada, y otra vez a la cola
    std::string seen;                    // la cancion abierta la ultima vez que se miro
    // ---- La que hay en la cancion ----
    AiState song;
    std::vector<AiTake> songTakes;       // las que se han hecho para ella
    int songTake = -1;
    std::string songOf;                  // para que receta de que proyecto
};

struct BeatUi {
    MusicAiUi ai;
    // ---- Crear ----
    std::string text;                    // la frase: los botones escriben en ella
    std::string readText = "?";          // la última que se leyó, y lo que se entendió
    beat::ParsedRequest read;
    double seconds = 0;                  // lo que tardará cada idea en este equipo
    int count = 2;                       // cuántas ideas
    std::vector<BeatIdea> ideas;         // las más nuevas, primero
    int nextId = 1, batch = 0;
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

// ---- La IA de musica (beat_ai_panel.cpp) ----
namespace ai {
// Mira que hay instalado (solo la primera vez). false si aqui no puede haberla (en el navegador).
bool look(App& app);
bool ready(App& app);
bool busy(const App& app);
enum class Maker { Ai, Both, Surge };                                     // la inventa la IA; SURGE la compone y la IA la toca; o solo SURGE
Maker maker(App& app);                                                    // lo elegido; sin haber elegido, la IA si hay una tarjeta que valga
void setMaker(App& app, Maker m);
bool alone(App& app);                                                     // cada una nueva la hace o la toca la IA sin pedirselo: elegida e instalada
void makerBox(App& app, const beat::BeatRequest& asked);                  // «Quién la hace»
// «Que suene de verdad»: la toca la IA. Sin instalar, abre la ventana que lo explica y lo hace al terminar. id 0: la que hay en la cancion.
// 'alone': no lo ha pedido nadie, va detras de una instrumental nueva; sin instalar solo se ofrece, y una vez.
void play(App& app, int id, int freedom = -1, int count = 0, bool tell = false, bool alone = false);
bool hers(const App& app);                                                // la musica de la cancion es cosa de la IA: suena la suya, la esta tocando o la tiene pedida
int forget(App& app);                                                     // lo que este haciendo para la cancion ya no vale. Con que manera iba (-1: con nada)
// Tras un cambio de tono o de tempo en una cancion que era cosa de la IA ('was', de 'hers'): si su audio no ha podido ir detras (de menor a mayor), o la estaba
// haciendo ('way', de 'forget'), la vuelve a tocar. Devuelve lo que hay que contar, o nada si sigue sonando.
std::string turned(App& app, bool was, int way, bool tell);
// A que espera para ponerse, si la tarjeta esta con la voz: "acabe de cantar". Vacio: a nada. 'voice': lo pregunta quien repasa la voz, que va antes que la musica.
std::string waitsFor(const App& app, bool voice = false);
void makeWay(App& app);                                                   // la voz necesita la tarjeta: lo que este tocando se para y se vuelve a hacer detras
void replay(App& app, double from, double to, const std::string& name);   // solo ese trozo de la version que hay (segundos)
float rowHeight(App& app, const BeatIdea& d);                             // lo que ocupa bajo una idea
void row(App& app, BeatIdea& d, float width);                             // versiones y boton
// En «Cambiar la que hay» y en la ventana de la cancion con letra. Lo que se pulse se devuelve, para hacerlo al acabar el dibujo.
std::function<void()> songBox(App& app, bool song = false);
void window(App& app);                                                    // «IA de música»
void tick(App& app);
bool use(App& app, const AiTake& t, const std::string& label);            // la pone en la cancion, junto a las pistas de SURGE
std::string describe(App& app);                                           // una frase: que hay y si va a ir bien
}  // namespace ai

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
