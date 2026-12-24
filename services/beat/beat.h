#pragma once
// SURGE · Instrumentales a peticion.
//
// De una frase en espanol ("trap oscuro a 140 en fa menor con campanas") a una instrumental completa dentro del
// proyecto: pistas de instrumento con sus clips MIDI por secciones, efectos, envios, automatizacion, marcadores y
// master. Todo se puede tocar despues en el piano roll y el mezclador, y suena igual en directo que exportado porque
// lo toca el mismo renderizador.
//
// Todo son reglas propias (armonia, ritmo, forma y mezcla de cada genero) y sonidos calculados: ni modelos entrenados
// ni muestras ni bucles de nadie. Con la misma peticion y la misma semilla sale siempre lo mismo.
//
// Orden normal de uso (ver LEEME):
//   ParsedRequest q = beat::parseRequest(texto, &anterior, semilla);     // rapido, hilo de interfaz
//   BeatBuild b = beat::build(q.request, opciones, &cancelar, &progreso); // segundos, hilo de trabajo
//   beat::apply(proyecto, b, error);                                       // rapido, dentro de un paso de deshacer
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "dsp/analysis/tempo_key.h"
#include "dsp/pitch/pitch.h"
#include "engine/audio/audio_buffer.h"
#include "engine/timeline/project.h"
#include "services/compose/compose.h"

namespace surge::beat {

enum class Genre : int {
    Trap, Reggaeton, Perreo, Dembow, Drill, BoomBap, RnB, Afrobeat, Corrido, House, Pop, LoFi, Ballad, Count
};
const char* genreKey(Genre g);   // "trap", "reggaeton", "perreo"... (estable)
const char* genreName(Genre g);  // "Trap", "Reggaetón clásico", "Reggaetón actual (perreo)"...
const char* genreAbout(Genre g); // una frase de lo que lo caracteriza, para la interfaz
bool genreFromKey(const std::string& key, Genre& out);
// Tempo habitual (minimo, normal, maximo).
void genreTempo(Genre g, int& lo, int& mid, int& hi);

enum class Mood : int { None, Dark, Sad, Romantic, Happy, Aggressive, Chill, Epic, Party, Dreamy, Count };
const char* moodKey(Mood m);
const char* moodName(Mood m);

// Instrumentos que se pueden pedir ("con campanas") o quitar ("sin piano").
enum class Sound : int {
    Bell, MusicBox, Celesta, Piano, ElectricPiano, Organ, Marimba, Kalimba, Vibes, SteelDrum,
    NylonGuitar, SteelGuitar, ElectricGuitar, Requinto, TwelveString, BajoSexto, Harp,
    Strings, Pizzicato, Choir, Voices, Pad,
    Flute, PanFlute, Whistle, Trumpet, Trombone, Charcheta, Tuba, Accordion,
    SynthLead, Pluck, SuperSaw,
    Bass808, SubBass, SynthBass, ElectricBass, DoubleBass, Tololoche, LogDrum, Reese,
    Congas, Bongos, Timbales, Guira, Shaker, Tambourine, Cowbell, Claps, Snaps, Rim, Toms, OpenHats,
    AirHorn, Siren, Vinyl, Rain, Risers,
    Count
};
const char* soundName(Sound s);

enum class SectionKind : int { Intro, Verse, PreChorus, Chorus, Bridge, Outro, Count };
const char* sectionName(SectionKind k);  // "Intro", "Verso", "Preestribillo", "Estribillo", "Puente", "Final"

enum class Part : int { Kick, Bass, Snare, Hats, Perc, Chords, Pad, Arp, Lead, Counter, Fx, Ambience, Count };
const char* partKey(Part p);  // "bombo", "bajo", "caja"... (estable, se guarda en el proyecto)

// Una semilla por decision: cambiar solo una cambia solo esa parte y deja las demas nota por nota.
struct BeatSeeds {
    uint32_t idea = 1;     // paleta de sonidos y progresion de partida (que "cancion" es)
    uint32_t harmony = 1, melody = 1, drums = 1, bass = 1, form = 1, sound = 1;
    static BeatSeeds from(uint32_t seed);
    bool operator==(const BeatSeeds&) const = default;
};

// «Sin piano, con guitarra»: la guitarra se sienta en el sitio del piano y toca lo mismo. Mientras los demás no cambien de instrumento, 'want' y 'avoid'
// se quedan como estaban, para que ninguno se mueva; si se vuelven a repartir los sonidos, los sitios pasan a esas listas.
struct BeatSeat {
    Part part = Part::Lead;
    Sound sound = Sound::Piano;
    std::string as;                      // el sonido para el que se escribieron esas notas
    bool operator==(const BeatSeat&) const = default;
};

// Lo que se pide solo para una parte: «la batería, más agresiva», y todo lo demás como estaba. Se suma a lo que lleva la instrumental entera.
struct BeatTouch {
    Part part = Part::Kick;
    Mood mood = Mood::None;              // None: el de todos
    int energy = 0, density = 0, bass = 0, bright = 0;
    uint32_t seed = 0;                   // otra versión de sus notas, con los mismos acordes (0: la que le toca)
    bool operator==(const BeatTouch&) const = default;
};
// Quién suena en una parte de la canción: «sin batería en los versos», «solo piano en la intro», «con batería en la intro».
struct BeatSpot {
    enum Who : int { Quiet, Only, Also };
    SectionKind where = SectionKind::Verse;
    int nth = 0;                         // 0: en todas las de su clase; 1, 2...: solo en esa; -1: en la última
    Who who = Quiet;
    std::vector<Part> parts;
    std::vector<Sound> sounds;           // los que se nombran por su instrumento
    bool operator==(const BeatSpot&) const = default;
};

// Los faders como los dejo el programa la ultima vez ("bombo" -> dB), que salen de medir y no de la receta: con ellos se sabe que ha cambiado la persona.
// Son un apunte: dos peticiones iguales lo siguen siendo con otros.
struct BeatFaders {
    std::vector<std::pair<std::string, float>> db;
    float threshold = 0;                 // y el umbral de los compresores que escuchan al bombo
    bool operator==(const BeatFaders&) const { return true; }
};

struct BeatRequest {
    std::string text;                    // lo que se escribio (la ultima vez)
    Genre genre = Genre::Trap;
    Mood mood = Mood::None, mood2 = Mood::None;
    double bpm = 0;                      // 0: el del genero
    int key = -1;                        // -1: la que mejor vaya; 0 = Do
    int mode = 0;                        // 0: segun genero y ambiente; 1 mayor; 2 menor
    double seconds = 0;                  // 0: la duracion habitual
    int bars = 0;                        // compases pedidos ("16 compases"); manda sobre los segundos
    // Lo que pidio la persona y no se toca al pedir cambios ("mas triste" no cambia el tempo si dijo 140).
    bool fixedBpm = false, fixedKey = false, fixedMode = false;
    int palette = -1;                    // idea de sonidos ya elegida (-1: elegirla)
    int energy = 0;                      // -2 muy tranquila .. +2 a tope
    int density = 0;                     // -2 pocas notas .. +2 muchas
    int bass = 0;                        // -2 .. +2: peso del grave
    int bright = 0;                      // -2 oscuro .. +2 brillante
    int year = 0;                        // decada pedida (1990, 2000...); 0 = actual
    bool noMelody = false, noDrums = false, noBass = false;
    bool only = false;                   // "solo a piano", "solo guitarra y 808": los de 'want' y ninguno mas
    bool glide = false;                  // pidio expresamente glides en el 808
    std::vector<Sound> want, avoid;
    std::vector<BeatSeat> seats;         // los que han cambiado de instrumento sin cambiar de notas
    std::vector<BeatTouch> touches;      // una por parte
    std::vector<BeatSpot> spots;         // en orden: el último manda
    std::vector<SectionKind> sections;   // forma pedida entera; vacia: la del genero
    std::vector<int> sectionBars;        // compases de cada una de 'sections' (vacio: los de costumbre)
    bool heldForm = false;               // 'sections' y 'sectionBars' son los que ya habia: ha cambiado el tempo y la forma se queda (keepForm)
    std::vector<int> sung;               // donde canta una voz, para dejarle sitio: pulsos desde el principio, de dos en dos (desde, hasta)
    std::vector<SectionKind> addSections, dropSections;  // "con puente", "sin intro"
    bool startWithChorus = false;
    bool loop = false;                   // "un loop de 8 compases": una vuelta sola, sin intro ni final, para repetirla
    std::string progression;             // acordes pedidos ("i VI III VII"); vacio: los elige
    BeatSeeds seeds;
    BeatFaders faders;
    bool operator==(const BeatRequest&) const = default;
};
// Texto (JSON) para guardar la receta en el proyecto y poder pedir cambios otro dia.
std::string requestToText(const BeatRequest& r);
bool requestFromText(const std::string& text, BeatRequest& out);

// ---- Entender la peticion ----
enum class RequestKind : int {
    Nothing,   // no hay nada que hacer (o no se ha entendido nada)
    New,       // una instrumental nueva
    Another,   // otra idea con lo mismo ("otra", "otra parecida")
    Change     // la anterior con cambios ("mas triste", "cambia solo la melodia")
};
struct ParsedRequest {
    RequestKind kind = RequestKind::Nothing;
    BeatRequest request;
    std::vector<std::string> understood;  // "Género: trap", "Tempo: 140 BPM"...
    std::vector<std::string> notUnderstood;  // palabras que no se han entendido, tal cual
    std::vector<std::string> warnings;    // avisos (artista nombrado, tempo raro...)
    std::vector<Sound> missing;           // instrumentos pedidos que no van a sonar (lo llena compose/build)
    bool hadPrevious = false;             // habia una instrumental a la que pedir cambios
    int semitones = 0;                    // "sube un tono": cuánto, y hacia dónde. Si solo se dice el tono al que va, 0
    bool tempo = false;                   // se pide un tempo, o que sea mas rapida o mas lenta. (Un ambiente tambien lo mueve un poco, sin pedirlo.)
    std::vector<Part> named;              // en un cambio: las partes que se piden por su nombre ("ponle otra vez el piano", "con bateria")
    int count = 1;                        // cuantas propuestas pide ("hazme tres opciones"): para proposals()
    std::string summary() const;          // un parrafo listo para ensenar
};
// 'previous' es la peticion de la instrumental que hay ahora (nullptr si no hay). 'seed' decide la idea cuando es
// nueva u otra; en un cambio se conservan las semillas salvo las de lo que se pide cambiar.
// Si una frase dicha al asistente es para la instrumental, o es una orden de mezcla, de proyecto o de componer una pista
// suelta («sube la voz 2 dB», «hazme una batería de trap») y la tiene que atender otro.
bool isForBeat(const std::string& text, const BeatRequest* previous = nullptr);
ParsedRequest parseRequest(const std::string& text, const BeatRequest* previous = nullptr, uint32_t seed = 1);

// Un cambio de tempo ("mas rapida", "a 150") conserva las partes, su orden y sus compases. 'after' es lo que ha entendido parseRequest a partir de
// 'before'. Si ademas se pide otra forma ("que dure 3 minutos", "cambia la estructura"), manda lo que se pide. Con otro genero la forma es la suya, salvo
// con 'anyGenre': hay algo grabado encima que la necesita.
void keepForm(const BeatRequest& before, BeatRequest& after, bool anyGenre = false);
// La misma, a otro tempo: es lo que queda al acelerar o frenar la cancion entera.
BeatRequest atTempo(const BeatRequest& r, double bpm);
// La misma, en otro tono: las mismas notas, movidas. 'mode': 1 mayor, 2 menor, 0 el que tenga.
BeatRequest inKey(const BeatRequest& r, int key, int mode = 0);

// ---- La base para una voz que ya esta grabada ----
// A una voz sola se le mide mal el tempo, y la medida no sabe cuando se equivoca. Lo que no falla es oirla entera y por mitades: si las tres veces sale lo
// mismo (o el doble, o la mitad), es ese; si no, solo se sabe por donde puede ir.
struct VoicePace {
    bool sure = false;
    double bpm = 0;                      // si es seguro
    std::vector<double> maybe;           // si no: lo mas probable, primero
    double beatAt = 0;                   // segundos hasta un tiempo del compas, si es seguro
};
// Las sílabas que se notan de una voz sola: cuándo entran y cuánto se apoya en ellas (las fuertes, y más las que se alargan).
struct VoiceHit {
    double at = 0, length = 0;           // segundos
    double weight = 0;
    bool phrase = false;                 // empieza una frase
};
std::vector<VoiceHit> voiceHits(const float* mono, int64_t frames, int sampleRate);
// Con ellas y su tempo, dónde caen los tiempos: donde más se apoya.
struct VoiceBeat {
    bool ok = false;                     // false: no canta a ese tempo, o hay muy poco que oír
    double at = 0, barAt = 0;            // segundos hasta un tiempo, y hasta el uno más cercano a donde entra
    bool sure = false;                   // false: otra semicorchea los pone casi igual de bien
    double other = 0;                    // esa otra
};
VoiceBeat voiceBeat(const std::vector<VoiceHit>& hits, double bpm, int beatsPerBar = 4);
// La forma de una base para una voz que canta 'bars' compases: una entrada corta (o de 'entry' compases), partes para lo que dura la voz y un final. Devuelve
// cuántos dura la entrada.
int formForVoice(BeatRequest& r, int bars, int entry = 0);
VoicePace voicePace(const analysis::TempoResult& whole, const analysis::TempoResult& firstHalf, const analysis::TempoResult& secondHalf);
// El mismo tempo, o su doble o su mitad si es lo que se lleva en ese genero: una balada a 68 se oye tambien a 136.
double paceFor(double bpm, Genre g);

// Semillas para ofrecer varias propuestas de la misma peticion: ideas distintas de verdad (paleta, progresion,
// melodia y ritmo), no la misma con dos notas cambiadas.
std::vector<BeatRequest> proposals(const BeatRequest& r, int count);

// ---- Composicion ----
constexpr int kTicksPerBeat = 960;

struct Note {
    int start = 0, length = 0;  // pulsos de kTicksPerBeat desde el inicio de la seccion
    int pitch = 60;
    int velocity = 100;
    bool chromatic = false;     // fuera de la tonalidad a proposito (paso, dominante, glide)
    bool operator==(const Note&) const = default;
};
struct SectionPlan {
    SectionKind kind = SectionKind::Verse;
    std::string name;    // "Verso 2"
    int firstBar = 0, bars = 8;
    int level = 2;       // 0..3: intensidad
    int nth = 0;         // cuantas de su clase van antes
    int cut = 0;         // pulsos de silencio de bateria y bajo al final (el corte antes de lo que viene)
    bool fill = false;   // relleno de bateria al final
    bool operator==(const SectionPlan&) const = default;
};
// Automatizacion de una pista en pulsos desde el principio de la cancion.
struct AutoLane {
    std::string target;                     // "" volumen (dB), "pan", o "<n>/<clave>": efecto n de la cadena
    std::vector<std::pair<int, float>> points;
    bool operator==(const AutoLane&) const = default;
};
struct FxSpec {
    FxType type = FxType::Eq;
    FxParams params{};
    Part key = Part::Count;                 // sidechain de esa parte; Count: ninguno
    bool operator==(const FxSpec&) const = default;
};
struct PartPlan {
    Part part = Part::Lead;
    std::string name;                       // nombre de la pista: "Melodía · Campana de cristal"
    InstrumentType type = InstrumentType::Keys;
    InstParams params{};
    std::string preset;
    std::vector<std::vector<Note>> notes;   // una lista por seccion
    std::vector<FxSpec> chain;
    std::vector<AutoLane> automation;
    float pan = 0, reverbDb = -60, delayDb = -60;
    float targetLufs = -20;                 // a que nivel debe quedar sonando sola
    bool inDrumBus = false;
};
struct BeatPlan {
    BeatRequest request;                    // con lo que faltaba ya decidido (tempo, tono, duracion)
    std::string idea;                       // la paleta de sonidos: "Campanas oscuras"
    std::string title;                      // el nombre que se ensena: el de la paleta o, si lo que nombra no suena, lo que se oye
    double bpm = 140;
    int num = 4, den = 4;
    int key = 0;
    pitch::Scale scale = pitch::Scale::Minor;
    std::vector<compose::Chord> chords;     // el ciclo de acordes
    std::vector<int> chordTicks;            // lo que dura cada uno
    std::vector<SectionPlan> sections;
    std::vector<PartPlan> parts;
    std::vector<Sound> missing;             // pedidos que no tienen sitio en este genero
    int barTicks() const { return kTicksPerBeat * 4 * num / den; }
    int bars() const { return sections.empty() ? 0 : sections.back().firstBar + sections.back().bars; }
    double seconds() const { return double(bars()) * barTicks() / kTicksPerBeat * 60.0 / bpm; }
    const PartPlan* find(Part p) const;
    std::string describe() const;           // "Trap oscuro · 140 BPM · Fa menor · 2:30 · Campanas oscuras"
    std::string keyText() const;            // "Sib menor" (con bemoles o sostenidos segun la armadura)
    std::string chordsText() const;         // "Fam Reb Lab Mib"
};
// Compone (milisegundos). Funcion pura.
BeatPlan compose(const BeatRequest& r);

// Lo minimo de un plan para que otra persona (o la IA de musica) invente encima: la bateria (tempo, golpes, partes y cortes) y un colchon que sostiene todos los
// acordes en todos los compases. Sin melodia, contramelodia, arpegios, bajo ni efectos.
BeatPlan skeleton(const BeatPlan& p);
bool hasNotes(const BeatPlan& p);   // lleva algo con tono: con solo batería, no se puede hablar de su tono ni de sus acordes

// ---- Al proyecto ----
// El plan en un proyecto aparte, con los faders a cero y sin medir nada ni masterizar.
Project sketch(const BeatPlan& p, int sampleRate);
struct BuildOptions {
    int sampleRate = 48000;
    bool balance = true;       // mide cada pista sola y ajusta su fader al nivel del genero
    bool master = true;        // pone el master con services/mastering
    double targetLufs = -14.0, ceilingDb = -1.0;
    int threads = 0;           // hilos para medir y mezclar (0: la mitad de los nucleos, como mucho 4)
    std::vector<Part> only;    // en un cambio parcial, las partes que cambian (changedParts): solo se miden esas y el
                               // master se queda como esta. Tarda una parte de lo que tarda crearla entera
    bool listen = false;       // deja en BeatBuild::audio como suena, para oirla antes de meterla en el proyecto
};
struct BeatBuild {
    bool ok = false;
    std::string error;         // en espanol, para ensenar tal cual
    BeatPlan plan;
    Project project;           // un proyecto aparte con solo la instrumental (se puede renderizar o guardar)
    double lufs = -200, truePeakDb = -200;  // del master (solo si master)
    std::vector<std::string> notes;         // avisos
    // Con 'listen': la instrumental entera, estereo y a la frecuencia pedida (unos 23 MB por minuto). Un bucle trae las
    // colas del final puestas en el principio: repetido no se nota donde se une.
    std::shared_ptr<AudioBuffer> audio;
};
// Los picos (0..1) de un audio repartido en 'columns' trozos iguales, para dibujar su onda.
std::vector<float> wavePeaks(const AudioBuffer& a, int columns);
// Compone, mezcla y masteriza en un proyecto aparte. Tarda unos segundos: en un hilo de trabajo. 'progress' va de 0 a 1.
BeatBuild build(const BeatRequest& r, const BuildOptions& o = {}, const std::atomic<bool>* cancel = nullptr,
                std::atomic<double>* progress = nullptr);
// Segundos que tardara build() en este equipo (aproximado: usa lo que tardo la ultima vez).
double estimateBuildSeconds(const BeatRequest& r, const BuildOptions& o = {});

struct ApplyOptions {
    int64_t at = 0;                 // donde empieza (muestras; se ajusta al compas)
    std::vector<Part> only;         // vacio: todo. Si no, solo cambia esas partes y no toca las demas pistas
    std::vector<Part> back;         // vuelven aunque la persona haya borrado su pista: las ha pedido ahora
    bool setTempoAndKey = true;     // pone tempo, compas y tonalidad en el proyecto
    bool useMaster = true;          // si el master esta vacio (o lo puso la instrumental anterior), pone el suyo
};
struct ApplyResult {
    std::vector<std::string> trackIds;
    int added = 0, replaced = 0, removed = 0;
    std::vector<std::string> notes;  // avisos: "El tempo del proyecto pasa de 120 a 140 BPM"
};
// Mete la instrumental en el proyecto; si ya habia una puesta por aqui, la sustituye. La llamada la envuelve la
// interfaz en UN paso de deshacer (beginEdit/endEdit). Si devuelve false no ha cambiado nada.
// Si es la misma con cambios (y no otra idea), lo que la persona haya tocado en la mezcla de sus pistas y sus buses se conserva: volumen, panorama,
// silencio, efectos y envios, como diferencia respecto a lo que puso el programa.
bool apply(Project& p, const BeatBuild& b, const ApplyOptions& o, ApplyResult& out, std::string& error);
// La instrumental a otro tono, con lo que cada pista tenga puesto a mano: las notas de los instrumentos se mueven 'by' semitonos (0: por el camino más
// corto); la batería y los efectos, igual. De menor a mayor, o al revés, cambian las que hacen falta. Lo grabado no se toca. false si no hay instrumental o ya
// está en ese tono.
// El audio de la IA, si es el de ahora, sube o baja con las notas ('pool': donde está). De mayor a menor no puede ir, ni sin su audio a mano: entonces se calla y
// vuelven los instrumentos.
bool rekey(Project& p, int key, int mode, int by = 0, const MediaPool* pool = nullptr);
int semitonesTo(int from, int to);   // el camino más corto entre dos tonos: de -5 a 6
// La instrumental dura lo que la voz, que acaba en 'to' (muestras): se quitan sus partes de sobra, o se repiten, y el final se queda. No toca lo demás de la
// canción. 'text': lo que ha hecho o, si no se puede, por qué.
bool fitToVoice(Project& p, int64_t to, std::string& text);
// La cancion entera a otro tempo: la instrumental, con sus partes y sus compases, y todo lo demas en su sitio del compas. El audio grabado se mueve pero no
// se estira: eso va aparte (clips::scaleAudio). false si no hay instrumental o el tempo no vale.
bool retime(Project& p, double bpm);

// ---- La version de la IA de musica ----
// La instrumental tocada por la IA (services/music_ai) es audio: entra en pistas propias, al lado de las de SURGE, que se quedan calladas debajo con sus notas.
// Se puede volver a ellas cuando se quiera, y si cambia la receta suenan ellas: el audio es de la de antes.
struct AiAudio {
    std::string mediaId, name;      // el audio, ya en el proyecto (MediaPool), y como se llama la pista
    std::string part = "ia";        // "ia" (entera), "ia_bateria", "ia_bajo", "ia_musica"
    int64_t frames = 0;             // lo que dura, a la frecuencia del proyecto
};
constexpr double kAiTail = 4;        // segundos que puede sonar despues del ultimo compas
// Pone esas pistas (quitando las que hubiera) y calla las de SURGE de las mismas partes. false si no hay instrumental o no caben.
// Como ha salido. 'key': el tono ("Gm"), si no es el que se pidio: el de la cancion es entonces ese mientras suene ella, y vuelve a ser el de la receta con la de SURGE.
// 'own': la ha inventado ella, y no son las notas de SURGE.
struct AiHow {
    std::string key;
    bool own = false;
};
bool putAi(Project& p, const std::vector<AiAudio>& audio, std::string& error, const AiHow& how = {});
bool isAiPart(const std::string& part);
bool isWholeAi(const std::string& part);   // la instrumental entera en una pista
bool hasAi(const Project& p);        // hay una version de la IA
bool aiSounds(const Project& p);     // y es la que suena
bool aiOld(const Project& p);        // la receta ha cambiado desde que la toco
void soundAi(Project& p, bool ai);   // que suene ella (true) o la de SURGE
void removeAi(Project& p);
void aiMoved(Project& p, int semitones);   // su audio se ha movido con todo lo demas, y la receta tambien: sigue siendo la de ahora

// Que partes cambian entre dos peticiones (para ApplyOptions::only). Vacio: hay que cambiarlo todo.
std::vector<Part> changedParts(const BeatRequest& before, const BeatRequest& after);
// Si con las dos sale exactamente la misma: no hay nada que cambiar.
bool sameBeat(const BeatRequest& before, const BeatRequest& after);
// La receta de la instrumental que hay en el proyecto, si la hay, con las partes que tiene ahora: si se ha quitado, repetido o movido alguna con las
// herramientas de partes, lo que se le pida despues va sobre esas.
bool currentRequest(const Project& p, BeatRequest& out);
bool formChanged(const Project& p);  // y si no son las que puso la receta

}  // namespace surge::beat
