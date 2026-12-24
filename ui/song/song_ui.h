#pragma once
// Ventana «Canción desde la letra»: de la letra y una frase con el estilo a una canción con su música, su melodía y la voz
// entrenada cantándola, cada cosa en su pista.
//
// La canción vive en el proyecto (Project::song). Aquí está lo que se escribe, lo que se está haciendo ahora y lo último
// que se ha leído del proyecto. Reparto: song_panel.cpp dibuja; song_run.cpp hace (crear, cantar, otras tomas).
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "services/beat/beat.h"
#include "services/song/song.h"
#include "services/song/song_polish.h"
#include "services/voice/voice_sing.h"
#include "ui/app.h"

namespace surge {

struct SongUi {
    std::string band;                    // en cuanto acabe de cantar, que la IA toque la música de esta canción (su Project::id)
    bool bandSure = false;               // aunque las haga SURGE: ha elegido una idea tocada por la IA
    // ---- Lo que se escribe ----
    std::string lyrics, style;           // la letra, y la frase del estilo: los botones escriben en ella
    bool mine = false;                   // ha dicho que la letra es suya o que puede usarla
    bool sing = true;                    // la canta la voz entrenada; si no, la persona
    bool toSong = true;                  // al tempo de lo que ya hay grabado
    // Lo elegido con los botones. -1: lo que diga la frase o pida el género.
    struct Choices {
        int accent = -1, verse = -1, chorus = -1;
        int backing = -1;                // 0 sin coros, 1 pocos, 2 muchos, 3 "según el género" pulsado a mano
        int tune = -1;                   // 0 natural, 1 suave, 2 marcado, 3 "según el género" pulsado a mano
        int pace = -2;                   // -1 suelta, 0 normal, 1 apretada
        int transpose = 0;               // semitonos
        int who = -1;                    // de quién es la voz, si la canta la persona: su sitio en song::singers()
        int way = -1;                    // 0 con la manera del estilo, 1 con la suya
        int flow = -1;                   // y el ritmo: 0 el del estilo, 1 el suyo
        bool operator==(const Choices&) const = default;
    } pick;
    song::SongRequest said;              // lo que decía la frase la última vez: si cambia, manda sobre el botón
    song::SongRequest asked;             // la petición de verdad: la frase con los botones encima
    uint32_t seed = 0;

    // Lo leído de lo escrito. Se rehace un momento después de dejar de teclear.
    std::string askedKey = "?", readKey = "?";
    double readAt = 0;
    song::Lyrics letter;                 // la letra, partida en líneas y sílabas
    song::Song draft;                    // la canción tal como saldría
    beat::ParsedRequest styleRead;       // lo entendido de la frase, para enseñarlo
    std::string styleNote;               // "No has dicho el estilo: la hago pop..."
    double musicSeconds = 0;             // lo que tardará la instrumental en este equipo
    std::string saved;                   // borrador que ya está en el disco
    double saveAt = 0;
    bool loaded = false;

    // ---- Lo que se está haciendo ----
    enum class Stage { Idle, Music, Guide, Singing, Mixing };
    Stage stage = Stage::Idle;
    bool withVoice = false;              // detrás de la música viene la voz (para enseñar los pasos)
    std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<double>> progress = std::make_shared<std::atomic<double>>(0.0);
    struct Watch {                       // lo que cuentan los trabajos de voz, desde su hilo
        std::mutex m;
        std::string text, line;
        voice::SingProgress sing;
    };
    std::shared_ptr<Watch> watch = std::make_shared<Watch>();
    std::string error;                   // lo último que ha salido mal: se queda a la vista
    struct Ask {
        std::string line;
        bool melody = false;             // otra melodía; si no, otra toma de la misma
    };
    std::vector<Ask> queue;              // lo pedido mientras cantaba

    // ---- La voz guía ----
    voice::SingTools tools;
    bool checking = false;

    // ---- La canción que hay en el proyecto ----
    struct Now {
        uint64_t stamp = 0;
        double lookAt = 0;
        bool has = false;
        song::Song song;
        int64_t start = 0;               // muestra en la que empieza
        std::set<std::string> pending;   // líneas por cantar con la voz elegida
        std::vector<std::string> edits;  // lo cambiado a mano en la melodía que no se puede cantar tal cual
        std::vector<std::string> selfEdits;   // y lo que de eso le importa a quien la canta por su cuenta
    } now;
    int tab = 0;                         // 0 la canción, 1 crear otra
    bool front = false;                  // ponerse delante de las demás
    bool tell = false;                   // lo ha pedido el asistente: el resultado se cuenta también allí
    std::string change;                  // "más lenta", "con piano"
    std::string waiting, waitingFor;     // lo pedido mientras trabajaba, y en qué proyecto
    std::shared_ptr<const beat::BeatRequest> waitingMusic;  // y la instrumental elegida, si era eso
    struct Rewrite {                     // un verso reescrito que aún no está en la canción: se ve ya con sus palabras nuevas
        int source = -1;                 // línea de la letra
        std::string was, now;
        bool sent = false;               // ya se está haciendo
    };
    std::vector<Rewrite> rewrites;
    std::set<std::string> changed;       // versos que acaban de cambiar, para señalarlos un momento
    double changedAt = -10;
    std::vector<std::string> warnings;   // de la última vez que se cantó
    // Lo que ya se ha contestado para el cambio que viene.
    struct Said {
        bool reform = false;             // que vuelva a la forma de la letra
        bool voice = false;              // qué hacer con lo que ya ha grabado
        int semitones = 0;               // que suba o baje también
        bool silence = false;            // que se calle lo que ya no valga: se va a grabar otra vez
        bool choirs = false;             // que ponga la melodía de los coros, si no está
        int by = 0;                      // el tono que se pide subir o bajar, si se ha dicho cuánto
        song::KeyMove key;               // lo que cambia de tono: la canción se mueve entera antes de hacer lo demás
    } answered;
    // La voz que ha grabado o traído la persona, y la melodía de guía, que suena encima de ella si no se calla.
    struct Own {
        std::string project;             // de qué canción es lo de aquí
        uint64_t stamp = 0;              // lo último que se miró
        double lookAt = 0;
        song::OwnVoice voice;
        std::set<std::string> known;     // los versos que ya tenía la última vez que se ofreció callar la guía
        std::map<std::string, std::string> redo;   // los que hay que volver a grabar, y qué audio tenían
    } own;
    // La voz entrenada, repasada por la IA de música para que no suene a robot (song_polish.cpp). Va por detrás: mientras, se sigue trabajando.
    struct Polish {
        bool asked = false, making = false;  // en la cola, y haciéndose
        bool install = false;                // pedido sin tener la IA: en cuanto esté instalada
        bool after = false;                  // acaba de cantar: si se repasa siempre, ahora
        bool again = false;                  // otra pasada, también a lo que ya lo está
        bool tell = false;                   // lo ha pedido el asistente: se le contesta allí
        bool alone = false;                  // no lo ha pedido nadie, va detrás de cantar
        bool quiet = false, back = false;    // lo que se está parando: sin decir nada, y otra vez a la cola
        std::string project;                 // para qué canción
        std::string error;
        double since = 0;                    // cuándo empezó, para decir lo que queda
        std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
        std::shared_ptr<std::atomic<double>> progress = std::make_shared<std::atomic<double>>(0.0);
        std::shared_ptr<App::VoiceProgress> prog;
        std::function<void()> land;          // ya está, y espera a que se acabe de grabar para entrar
        // Lo que hay en la canción
        song::PolishState state = song::PolishState::None;
        std::map<std::string, song::PolishWhy> lines;   // cómo está cada verso repasado
        int all = 0, left = 0, missed = 0;   // versos cantados, los que aún no se han repasado y en los que no ha mejorado
        double seconds = 0;                  // lo que dura lo que falta; si no falta nada, todo
    } polish;
    voice::SungRange range;
    std::string editingId, editingText;  // línea que se está reescribiendo
    bool editingFocus = false;
    bool whole = false;                  // la letra entera, en una caja
    std::string wholeText;
    std::string wholeLeft, wholeOf;      // la que se quedó a medias al cerrarse el programa, y la letra que tenía entonces la canción
    std::string heardLine;               // la que suena, para seguirla en la lista
    std::string seen;                    // proyecto que se miró la última vez: lo de aquí arriba es suyo
    bool shown = false;                  // la ventana estaba abierta en el fotograma anterior
};

namespace songui {

void window(App& app);

// ---- song_run.cpp ----
// Cada fotograma, esté o no la ventana: en cuanto termina, hace el cambio que se quedó esperando.
void tick(App& app);
// La voz elegida, si puede cantar (permiso en regla y sin errores); si no, nullptr.
const voice::VoiceCard* singer(App& app);
// Por qué no se puede cantar ahora mismo, o vacío. No cuenta que falte la voz guía: esa se pone al cantar.
std::string blocked(App& app);
// Relee lo escrito si hace falta ('now': sin esperar a que deje de teclear).
void read(App& app, bool now = false);
// Relee la canción del proyecto si ha cambiado.
void look(App& app, bool now = false);
// Lo que hay que saber para cambiarla o cantarla sin haber abierto la ventana: el motor, las voces y la canción que hay. 'tell': cómo acabe se
// cuenta en la conversación del asistente, y la ventana solo sale si va a hacer falta (la primera vez hay que bajar la voz guía).
void ready(App& app);
void prepare(App& app, bool tell);
// Mira si está la voz guía.
void checkTools(App& app);
// Lo escrito, convertido en una canción nueva. Si hay voz, después la canta.
void create(App& app);
// Otra letra para la canción que hay: las líneas que no cambian se quedan como están.
void changeLyrics(App& app, const std::string& lyrics);
// Un verso con otras palabras. Si está trabajando, se apunta y se hace en cuanto acabe.
void rewrite(App& app, int source, const std::string& text);
// El verso de esa línea de la letra que está por cambiar, o nullptr.
const SongUi::Rewrite* rewritten(const SongUi& sg, int source);
// La petición, con lo que se sabe ahora de cómo canta la voz elegida. 'other': y con su registro, aunque se hubiera escrito para otra.
void forSinger(App& app, song::SongRequest& r, bool other);
// Que vaya con el ritmo de la voz elegida, o con el del estilo. false: esa voz no lo trae.
bool setFlow(App& app, song::SongRequest& r, bool own);
// Cambia la canción que hay por otra petición. 'label' es el nombre del paso de deshacer.
void change(App& app, const song::SongRequest& r, const std::string& label, bool thenSing);
void changePhrase(App& app, const std::string& text);
// Un cambio con palabras, ahora o en cuanto acabe lo que está haciendo.
void request(App& app, const std::string& text);
// La misma canción con otra instrumental (una idea elegida en «Crear una instrumental»), ahora o en cuanto acabe lo que está haciendo.
void changeMusic(App& app, const beat::BeatRequest& music, bool byAi = false);   // 'byAi': la idea elegida la tocaba la IA, así que esta también
// Canta esas líneas, o todas las que falten.
void sing(App& app, std::vector<std::string> lines = {});
// Otra toma de una línea, u otra melodía para ella.
void again(App& app, const std::string& line, bool melody);
// Otra toma de la canción entera, con la voz elegida: por si se ha entrenado mejor, o ha aprendido cómo canta la persona, después de cantarla.
void againAll(App& app);
// Suena desde un poco antes de ese verso.
void hear(App& app, const std::string& line);
// Pone la pista con la melodía de los coros, callada: en las canciones de antes no está, y se puede haber quitado.
void addChoirs(App& app);
// Callar la melodía de guía, o que vuelva a sonar. Se deshace.
void muteGuide(App& app, bool mute);
// Si suena encima de la voz de la persona: para avisar antes de sacar la canción.
bool guideOver(const App& app);
// El autotune de la voz de la persona, que es un efecto de su pista: 0 ninguno, 1 suave, 2 marcado. Con 'step' < 0 solo dice cuál tiene (-1: no hay voz).
int tuneVoice(App& app, int step = -1);
// Suena esa nota un momento, para probar si se llega.
void playNote(App& app, int midi);
void cancel(App& app);
// ---- song_polish.cpp: «Que suene más natural» ----
// La IA de música repasa lo que falte, contando lo que no mejoró ('again': todo, otra pasada). Sin instalar, abre su ventana y lo hace al terminar. 'alone': no lo ha
// pedido nadie, va detrás de cantar: solo lo nuevo.
void polish(App& app, bool again = false, bool tell = false, bool alone = false);
void polishCancel(App& app);
void polishSound(App& app, bool polished);   // oír lo repasado o lo de antes. Se deshace
bool polishing(const App& app);              // está con ello, o es lo siguiente: las instrumentales esperan
void polishAside(App& app);                  // la voz necesita la tarjeta: se para, y se vuelve a hacer detrás
void polishForget(App& app, bool all = true);   // lo que estuviera repasando ya no vale. 'all': ni lo que espera a que se instale la IA
void polishLook(App& app);                   // cómo está lo que hay
void polishTick(App& app);
std::function<void()> polishCard(App& app);  // el botón, cómo va, y elegir cuál se oye
void polishRow(App& app);                    // «Repasarla con la IA: No | Sí»
// Un archivo de letra (.txt, .lrc) que se abre o se suelta con esta ventana delante.
bool takeLyricsFile(App& app, const std::string& path);
uint32_t nextSeed(SongUi& sg);
bool busy(const SongUi& sg);
// Los versos en su orden: los de la voz principal y los que solo cantan los coros (los que van entre paréntesis).
std::vector<const song::SungLine*> verses(const song::Song& s);
void saveDraft(App& app);
void loadDraft(App& app);

}  // namespace songui
}  // namespace surge
