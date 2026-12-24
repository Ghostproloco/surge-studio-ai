#pragma once
// SURGE · Canciones cantadas: letra, forma y melodía.
//
// De una letra en español y un estilo («trap triste con guitarra») a una canción: la forma que pide ESA letra, una
// melodía cantable con la letra puesta en cada nota, dobles, coros y adornos, y la petición para que la voz entrenada la
// cante. La instrumental la hace services/beat; aquí se le dice qué partes y cuántos compases necesita la letra, se
// escribe la voz sobre sus acordes y se le marca dónde se canta para que su melodía calle ahí.
//
// Todo son reglas propias (prosodia del español, ritmo y dibujo melódico de cada género): ni modelos entrenados ni
// melodías de nadie. Con la misma letra, el mismo estilo y la misma semilla sale siempre lo mismo.
//
// Orden normal de uso (ver LEEME):
//   SongRequest r = song::requestFrom(letra, estilo, semilla);    // instantáneo, hilo de interfaz
//   Song s = song::compose(r);                                    // unas décimas de segundo
//   beat::BeatBuild b = beat::build(s.beat, ...);                 // segundos, hilo de trabajo
//   beat::apply(proyecto, b, ...); song::apply(proyecto, s, ...); // un solo paso de deshacer
//   song::makeSingJob(s, voz, ...);                               // petición «sing» para el trabajador de Python
//   song::placeVoices(proyecto, s, ...);                          // cuando ha terminado de cantar; otro paso de deshacer
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "json.hpp"
#include "services/beat/beat.h"
#include "services/mastering/mastering.h"
#include "services/voice/voice_library.h"
#include "services/voice/voice_sing.h"

namespace surge {
struct RenderGraph;
class MediaPool;
}

namespace surge::song {

// ---------------------------------------------------------------------------------------------------------------------
// La letra
// ---------------------------------------------------------------------------------------------------------------------

// Acento con el que se canta: con seseo (América) o distinguiendo la zeta (España).
enum class Accent : int { Latin, Spain, Count };
const char* accentKey(Accent a);   // "latino", "espana" (contrato con el trabajador)
const char* accentName(Accent a);  // "Latino", "De España"

// Cómo se dice la letra.
enum class Delivery : int { Auto, Sung, Melodic, Spoken, Count };
const char* deliveryKey(Delivery d);   // "auto", "cantado", "melodico", "hablado"
const char* deliveryName(Delivery d);  // "Según el género", "Cantado", "Rap melódico", "Rap hablado"
bool deliveryFromKey(const std::string& key, Delivery& out);

// Una sílaba tal y como se canta: si dos vocales de palabras seguidas se juntan (sinalefa), es una sola.
struct Syllable {
    std::string text;                 // como se escribe: "bai", "la en"
    std::vector<std::string> phones;  // sonidos, en el alfabeto del contrato (ver LEEME)
    int core = 0;                     // en 'phones': la vocal que se sostiene
    int word = 0;                     // palabra a la que pertenece su principio
    bool stress = false;              // acentuada
    bool joined = false;              // sinalefa: acaba en la palabra siguiente
    bool wordEnd = false;             // con ella acaba una palabra
    bool pause = false;               // detrás hay coma, punto...
    bool stretch = false;             // la persona la escribió alargada ("nooo")
    float weight = 0;                 // 0 átona .. 1 acento de una palabra importante
    bool operator==(const Syllable&) const = default;
};

// Lo que va entre paréntesis: "(ey)", "(no te vayas)". Lo cantan las voces de apoyo.
struct Aside {
    int after = -1;                   // sílaba de la línea tras la que va (-1: antes de empezar)
    std::string text;
    std::vector<Syllable> syllables;
    bool operator==(const Aside&) const = default;
};

struct Line {
    std::string text;                 // la línea sin marcas ni paréntesis
    std::vector<std::string> words;   // tal como se cantan ("24" -> "veinticuatro")
    std::vector<Syllable> syllables;
    std::vector<Aside> asides;
    int metric = 0;                   // sílabas métricas (aguda +1, esdrújula -1)
    int ending = 1;                   // 0 aguda, 1 llana, 2 esdrújula
    std::string rhyme;                // sonidos desde la última vocal acentuada
    std::string assonance;            // solo las vocales
    char scheme = '-';                // letra de la rima dentro de su parte ('-': suelta)
    int source = 0;                   // línea del texto original (empieza en 1)
    bool question = false;
    bool background = false;          // línea entera entre paréntesis: la cantan los coros
    bool stanzaEnd = false;           // detrás había una línea en blanco
    bool operator==(const Line&) const = default;
};

struct LyricSection {
    beat::SectionKind kind = beat::SectionKind::Verse;
    std::string title;                // "Verso 1", "Estribillo"
    Delivery delivery = Delivery::Auto;  // "[Verso 1 - rapeado]"
    bool proposed = false;            // no venía marcada: la propone el programa
    bool instrumental = false;        // parte pedida sin voz ("[Solo]")
    int sameAs = -1;                  // repite la letra de esa otra parte
    int times = 1;                    // "(x2)": las líneas ya vienen repetidas
    std::vector<Line> lines;
    bool operator==(const LyricSection&) const = default;
};

enum class NoticeKind : int {
    Info,       // algo que se ha entendido de una manera que conviene saber
    Guess,      // una palabra leída por aproximación
    Unreadable, // algo que no se puede cantar y se ha saltado
    TooLong,    // línea demasiado larga para el tempo
    Form,       // sobre las partes de la canción
    Accents     // faltaban tildes y se han puesto al cantar
};
struct Notice {
    NoticeKind kind = NoticeKind::Info;
    int source = 0;        // línea del texto original (0: ninguna en concreto)
    std::string text;      // qué pasa y qué se puede hacer
    std::string word;      // la palabra de la que habla, si es una
    std::string fix;       // la línea cambiada, si hay una propuesta
    bool operator==(const Notice&) const = default;
};

struct Lyrics {
    std::string title;         // si la letra lo decía
    std::vector<LyricSection> sections;
    std::vector<Notice> notices;
    bool marked = false;       // la letra traía sus partes marcadas
    std::string error;         // "" si se puede usar
    bool ok() const { return error.empty() && !sections.empty(); }
    int lines() const;
    int syllables() const;
    // La letra con sus partes marcadas ("[Verso 1]"), para enseñar la propuesta y que se pueda retocar.
    std::string toText() const;
};
// La letra que se leyó, con el nombre de cada parte escrito delante de la suya. Lo demás no se toca: el título, los acordes,
// las acotaciones y los paréntesis se quedan como estaban.
std::string withMarks(const std::string& lyrics, const Lyrics& read);
// Bytes de un archivo de texto (UTF-8, UTF-16 o el ANSI de Windows) a UTF-8.
std::string decodeLyricsFile(const std::string& bytes);
Lyrics readLyrics(const std::string& text, Accent accent = Accent::Latin);
// Una sola línea o palabra (para el piano roll: "¿cómo suena esto?").
Line readLine(const std::string& text, Accent accent = Accent::Latin, std::vector<Notice>* notices = nullptr);
// "te vi bai-LAN-do SO-la en_el": cómo se ha partido, para enseñarlo y para las pruebas.
std::string spelled(const Line& l);
// Una línea de la letra tal como se escribió (la primera es la 1), y la letra con esa línea cambiada.
std::string lyricLine(const std::string& lyrics, int source);
std::string withLyricLine(const std::string& lyrics, int source, const std::string& line);

// ---------------------------------------------------------------------------------------------------------------------
// La petición
// ---------------------------------------------------------------------------------------------------------------------

// Una semilla por decisión, como en la instrumental: cambiar una no mueve las demás.
struct SongSeeds {
    uint32_t rhythm = 1, melody = 1, parts = 1;
    static SongSeeds from(uint32_t seed);
    bool operator==(const SongSeeds&) const = default;
};

struct SongRequest {
    std::string lyrics;                       // la letra tal como la escribió la persona
    beat::BeatRequest beat;                   // el estilo (de beat::parseRequest); la forma la pone la letra
    Accent accent = Accent::Latin;
    Delivery verse = Delivery::Auto, chorus = Delivery::Auto;
    voice::VoiceRange voice;                  // registro de la voz entrenada (Hz); sin él, uno medio
    voice::SingerHabits singer;               // cómo canta la persona de esa voz, si se midió al entrenarla
    bool ownWay = true;                       // cantarla a su manera; si no, con la del estilo
    bool ownFlow = true;                      // escribirla con su ritmo (singer.flow); si no, con el del estilo
    Delivery heldVerse = Delivery::Auto, heldChorus = Delivery::Auto;   // al pasarla a otra voz (forVoice), cómo se decía: rapee o no quien venga
    SongSeeds seeds;
    static constexpr int kMaxTranspose = 12;
    int transpose = 0;                        // la persona quiere la voz más arriba o más abajo (semitonos)
    int pace = 0;                             // -1 más suelta y con más aire .. +1 más apretada
    // Voces de apoyo: -1 según el género y la parte; 0 ninguna; 1 pocas; 2 muchas.
    int doubles = -1, harmonies = -1, adlibs = -1;
    float tune = -1;                          // afinación dura (autotune) 0..1; -1: la del género
    int repeatChorus = -1;                    // repetir el estribillo al final si la letra es corta (-1 decide, 0 no, 1 sí)
    bool operator==(const SongRequest& o) const;
};
inline bool hasFlow(const SongRequest& r) { return r.ownFlow && r.singer.flow.known(); }   // ¿va con el ritmo de quien la canta?
// Lo que la frase del estilo dice de la voz ("rapeado", "con autotune", "sin coros", "con acento de España"). Añade lo
// entendido a 'said' y devuelve la frase sin esas palabras, que es la que se pasa a beat::parseRequest.
std::string readVoiceWords(const std::string& style, SongRequest& r, std::vector<std::string>& said);
int flowAsked(const std::string& phrase);   // ¿pide el ritmo de quien canta («con su flow», 1) o el del estilo («sin su flow», 0)? -1: no dice nada de eso
// Todo en uno: la letra y una frase con el estilo. 'summary' recibe lo que se ha entendido, para enseñarlo.
SongRequest requestFrom(const std::string& lyrics, const std::string& style, uint32_t seed, std::string* summary = nullptr);
// La misma canción para otra voz: su registro y su manera, y cada parte dicha como estaba (lo cantado no pasa a rapeado porque quien venga rapee).
SongRequest forVoice(SongRequest r, const voice::VoiceRange& range, const voice::SingerHabits& habits);
// Varias canciones distintas con la misma letra (otra idea de instrumental, otro ritmo y otra melodía).
std::vector<SongRequest> proposals(const SongRequest& r, int count);

// ---------------------------------------------------------------------------------------------------------------------
// La canción
// ---------------------------------------------------------------------------------------------------------------------

// Nota de la voz, en pulsos (beat::kTicksPerBeat por negra) desde el principio de la canción. Empieza donde suena la vocal.
struct SungNote {
    int start = 0, length = 0;
    int pitch = 60;
    int velocity = 96;
    int end() const { return start + length; }
    bool operator==(const SungNote&) const = default;
};

struct SungLine {
    std::string id;                            // "v1-3": parte y número
    int section = 0;                           // en Song::sections
    Line line;
    std::vector<std::vector<SungNote>> notes;  // una lista por sílaba; varias notas = adorno
    Delivery delivery = Delivery::Sung;
    int from = 0, to = 0;                      // el hueco que le toca (pulsos)
    int tune = -1;                             // las líneas con el mismo número comparten melodía
    uint32_t seed = 0;                         // 0: la de la canción; otra: "otra melodía para esta línea"
    int take = 0;                              // 0: la primera; 1, 2...: "otra toma" de la misma melodía
    bool triplet = false;                      // va en tresillos
    bool edited = false;                       // la persona ha tocado sus notas: no se cambian solas
    std::string sung;                          // huella de lo que se cantó la última vez ("": nunca)
    bool empty() const { return std::all_of(notes.begin(), notes.end(), [](const auto& v) { return v.empty(); }); }   // sin una sola nota
    int start() const;                         // primera nota
    int end() const;                           // final de la última
    bool operator==(const SungLine&) const = default;
};

struct SongSection {
    beat::SectionKind kind = beat::SectionKind::Verse;
    std::string name;
    int firstBar = 0, bars = 8;
    int lyric = -1;                            // en la letra; -1: sin voz
    bool operator==(const SongSection&) const = default;
};

enum class VoiceRole : int { Lead, Double, Harmony, Adlib, Count };
const char* voiceRoleKey(VoiceRole r);  // "lead", "double", "harmony", "adlib" (contrato)

struct VoicePart {
    std::string id;                            // "principal", "doble-izq", "coro-alto", "adornos"...
    std::string name;                          // "Voz principal"
    VoiceRole role = VoiceRole::Lead;
    float volumeDb = 0, pan = 0;               // respecto a la principal
    std::vector<SungLine> lines;               // su 'id' es el de la línea principal a la que acompañan
    std::string mix = {};                      // huella de la mezcla que le puso el programa ("": aún no tiene pista)
    bool operator==(const VoicePart&) const = default;
};

// Cómo tiene que cantar (0..1), para el trabajador.
struct SingStyle {
    float glide = 0.3f, vibrato = 0.3f, tune = 0.3f, energy = 0.6f, breath = 0.4f, loose = 0.2f;
    bool operator==(const SingStyle&) const = default;
};

// Una estrofa que se quitó de la letra: si vuelve con las mismas palabras, vuelve con su melodía.
struct GoneVerse {
    beat::SectionKind kind = beat::SectionKind::Verse;
    int bars = 8;
    int key = 0;
    pitch::Scale scale = pitch::Scale::Minor;
    std::vector<compose::Chord> chords;        // los acordes sobre los que se cantaba
    std::vector<int> chordTicks;
    std::vector<SungLine> lines;               // sus pulsos, contados desde el principio de la estrofa
    bool operator==(const GoneVerse&) const = default;
};
// Un verso que cantó la persona y está guardado en «Versos quitados»: en qué trozo de su audio, para devolverlo a su sitio si el verso vuelve.
struct KeptVoice {
    std::string words;                         // lo que dice, sin tildes ni signos. Vacío: lo que decía en una parte sin letra
    std::string part;                          // "Verso 1", "Intro"
    std::string track, media;                  // de qué pista salió, y su audio
    int64_t from = 0, to = 0;                  // entre qué dos muestras de ese audio
    int at = 0;                                // sin letra: a cuántos pulsos del principio de su parte
    std::vector<int> tune;                     // con qué melodía: dónde empieza cada sílaba, y su nota sin contar lo que suba el clip
    bool operator==(const KeptVoice&) const = default;
};
// Lo que se recortó de una grabación porque se montaba con la frase de al lado: del punto 'at' de su audio al 'to'. Vuelve en cuanto cabe.
struct VoiceCut {
    std::string media;
    int64_t at = 0, to = 0;
    bool operator==(const VoiceCut&) const = default;
};

struct Song {
    bool ok = false;
    std::string error;                         // en español, para enseñarlo tal cual
    SongRequest request;
    beat::BeatRequest beat;                    // la petición de la instrumental, con la forma de esta letra y sitio para la voz
    std::string title;                         // para nombrar el proyecto
    double bpm = 120;
    int num = 4, den = 4;
    int key = 0;
    pitch::Scale scale = pitch::Scale::Minor;
    std::vector<compose::Chord> chords;        // el ciclo de acordes, que empieza con cada parte
    std::vector<int> chordTicks;
    int low = 48, high = 67;                   // registro que se ha usado para esta voz (notas MIDI)
    std::vector<SongSection> sections;
    std::vector<VoicePart> parts;              // la primera es la voz principal
    SingStyle style;
    std::string sungBy;                        // archivo de la voz que la cantó la última vez ("": nadie)
    std::set<std::string> sungOwn;             // las voces que la cantaron a su manera: un verso suelto se canta igual que los demás suyos
    std::vector<Notice> notices;               // los de la letra y los de la canción
    std::vector<GoneVerse> gone;               // lo que se ha quitado, por si vuelve: la melodía de sus versos...
    std::vector<KeptVoice> kept;               // ...y dónde está la voz de la persona
    std::vector<VoiceCut> cuts;                // y lo que se le ha recortado
    int barTicks() const { return beat::kTicksPerBeat * 4 * num / den; }
    int bars() const { return sections.empty() ? 0 : sections.back().firstBar + sections.back().bars; }
    int ticks() const { return bars() * barTicks(); }
    double secondsOf(int tick) const { return double(tick) / beat::kTicksPerBeat * 60.0 / bpm; }
    double seconds() const { return secondsOf(ticks()); }
    const VoicePart* lead() const { return parts.empty() ? nullptr : &parts[0]; }
    const SungLine* find(const std::string& lineId, const std::string& part = "principal") const;
    SungLine* find(const std::string& lineId, const std::string& part = "principal");
    const compose::Chord& chordAt(int tick) const;  // acorde que suena en ese instante
    int sectionAt(int tick) const;             // índice, -1 si no hay
    std::string describe() const;              // "Trap triste · 140 BPM · Fa menor · 2:12 · 24 líneas"
    bool operator==(const Song& o) const;
};

// Compone la canción entera. Función pura.
Song compose(const SongRequest& r);
// Vuelve a componer con otra petición a partir de la canción que ya hay. Si la música de debajo no cambia (mismo tempo,
// tonalidad y acordes), las líneas que dicen lo mismo se quedan nota por nota y las que han cambiado de palabras siguen la
// melodía que había en su sitio: cambiar un verso no mueve los demás. Si cambia, se respetan las líneas que la persona ha
// tocado a mano o ha pedido cambiar.
Song recompose(const SongRequest& r, const Song& before);
// La instrumental calla donde canta la voz. Si con la melodía de ahora tampoco la pisa más que antes, la canción se queda con
// la que hay ('music') y no hace falta volver a hacerla. true si vale la que hay.
bool keepMusic(Song& s, const Song& before, const beat::BeatRequest& music);
// La música de la canción tal como ha quedado (tempo, tonalidad, modo y sonidos ya decididos): es a la que se le piden cambios
// con beat::parseRequest. Y la petición de la canción con esa música cambiada: la forma la sigue poniendo la letra, y la
// tonalidad que nadie ha pedido se vuelve a buscar para la voz.
beat::BeatRequest musicOf(const Song& s);
SongRequest withMusic(const Song& s, beat::BeatRequest music);
// "Otra melodía para esta línea": cambia solo sus notas (y las de sus dobles y coros). Con 'repeats', también donde esa
// misma frase vuelve a sonar (los demás estribillos). false si no existe la línea.
bool rewriteLine(Song& s, const std::string& lineId, uint32_t seed, bool repeats = false);
// Lleva las notas de esa línea a las demás veces que se canta la misma frase (los otros estribillos). Cuántas ha cambiado.
int copyToRepeats(Song& s, const std::string& lineId);
// "Otra toma de esta línea": la misma letra y las mismas notas, cantadas otra vez (con sus dobles y coros). Queda pendiente
// de cantar. false si no existe la línea.
bool anotherTake(Song& s, const std::string& lineId);
// Notas puestas a mano en una línea (una lista por sílaba). false si no casan con sus sílabas.
bool setLineNotes(Song& s, const std::string& lineId, const std::vector<std::vector<SungNote>>& notes);
// De qué líneas se habla: "Verso 2" (en todas sus vueltas), "Verso 2, línea 3", "Línea 3", "«que ya no estoy»" (lo que dice) o
// "Toda". Devuelve sus identificadores; vacío si no hay ninguna así.
std::vector<std::string> findLines(const Song& s, const std::string& where);
// La letra de la canción con eso cambiado por 'text'. Entre « » cambia solo esas palabras. Vacía si no está.
std::string lyricsWith(const Song& s, const std::string& where, const std::string& text);
// Si un cambio pedido a la instrumental ("más lenta", "en La menor", "con puente") obliga a volver a componer la voz.
bool needsNewVoice(const beat::BeatRequest& before, const beat::BeatRequest& after);

// ---------------------------------------------------------------------------------------------------------------------
// Medidas (para las pruebas, la consola y quien quiera enseñar un resumen)
// ---------------------------------------------------------------------------------------------------------------------
struct SongStats {
    int lines = 0, syllables = 0, notes = 0;
    double stressStrong = 0;      // % de sílabas acentuadas en parte fuerte (pulso o acento propio del género)
    double stressBeat = 0;        // % que caen justo en un pulso
    double weakDown = 0;          // % de átonas en el primer pulso del compás (cuantas menos, mejor)
    double chordStrong = 0;       // % de notas en pulso o largas que son del acorde
    double chordOrColor = 0;      // % que son del acorde o un color que casa con él (novena, sexta, séptima...)
    double rateMean = 0, rateMax = 0;  // sílabas por segundo (media cantando y peor línea)
    int low = 0, high = 0;        // ámbito
    double stepwise = 0;          // % de movimientos de nota repetida o de grado
    double bigLeaps = 0;          // % de saltos de más de una quinta
    int maxLeap = 0;              // mayor salto dentro de una línea
    int stillRun = 0;             // sílabas seguidas en la misma nota, en la línea cantada que más
    double verseCenter = 0, chorusCenter = 0;   // altura media (pesada por duración)
    double verseLong = 0, chorusLong = 0;       // la nota más larga de cada línea, de media (segundos)
    double tuneRepeat = 0;        // % de notas de versos con la misma melodía que coinciden con su modelo
    double chorusRepeat = 0;      // % del estribillo cuyo ritmo ya había sonado en él
    double restMin = 0, restMean = 0;  // silencio entre líneas (segundos)
    double melisma = 0;           // % de sílabas con más de una nota
};
SongStats measure(const Song& s);
// Choques de la voz con la instrumental: notas de la voz que se quedan 0,3 s o más a medio tono de otra que suena, sin ser
// del acorde ni un color suyo; y notas de la melodía de la instrumental que empiezan mientras se canta.
struct Clash {
    int semitones = 0;            // notas de la voz que chocan
    int leadOver = 0;             // notas de melodía o contramelodía encima de la voz
};
Clash countClashes(const Song& s, const beat::BeatPlan& plan);

// ---------------------------------------------------------------------------------------------------------------------
// El proyecto
// ---------------------------------------------------------------------------------------------------------------------
struct ApplyOptions {
    int64_t at = -1;            // donde empieza (muestras); -1: donde está la instrumental del proyecto, o el principio
    bool setLyrics = true;      // pone la letra con sus tiempos en el apuntador
    bool choirs = false;        // la canta la persona: los coros van en otra pista, callada, para oírlos y grabarlos encima. Si ya está, se pone al día
};
struct ApplyResult {
    std::string trackId;        // pista MIDI de la melodía
    std::vector<std::string> notes;
};
// Pone (o sustituye) la pista de la melodía con su letra. Llamarla dentro de un paso de deshacer. Si devuelve false no
// ha cambiado nada.
bool apply(Project& p, const Song& s, const ApplyOptions& o, ApplyResult& out, std::string& error);
// La canción que hay en el proyecto, con lo que la persona haya cambiado en el piano roll ya puesto ('warnings': ver readEdits).
bool currentSong(const Project& p, Song& out, std::vector<std::string>* warnings = nullptr);
// Compara la pista de la melodía con la canción: mete en 's' las notas cambiadas, marca esas líneas como tocadas y
// devuelve sus identificadores. 'warnings' avisa de lo que no se puede cantar tal cual: sílabas sin nota, dos notas a la vez.
std::vector<std::string> readEdits(const Project& p, Song& s, std::vector<std::string>* warnings = nullptr);
// Lo que hay que contar de eso. 'self': la canta la persona, y lo que solo le importa a una voz entrenada no se dice.
std::vector<std::string> handNotes(const Project& p, bool self);
// Guarda en el proyecto el estado de la canción (tras cantar o cambiar una línea).
void store(Project& p, const Song& s);
// Versos que ya no están donde dice la canción, porque se han quitado, repetido o movido partes en la línea de tiempo: sueltos no se pueden volver a
// cantar, que caerían encima de otros.
std::set<std::string> astray(const Project& p);
// Para antes de cortar la canción en 'at' (quitar, repetir o mover partes). La voz es un clip que la ocupa entera: aquí se parte ahí cerca, entre frase y
// frase, y así cada una se va con su parte aunque empiece antes de su compás. Suena igual. La que canta el programa se parte donde empieza cada parte. Con
// 'pool' se oye la de la persona, para cortarla donde de verdad calla.
void cutByParts(Project& p, const std::vector<int64_t>& at = {}, const MediaPool* pool = nullptr);
// Y después, en las uniones que hayan quedado: si se montan el aire de una frase y el de la siguiente, cada una llega hasta el hueco que hay entre las dos. Si
// se cruzaran de punta a punta, se apagaría la primera sílaba.
// Lo que se recorta queda apuntado (Song::cuts) y guardado en «Versos quitados», y vuelve cuando las frases dejan de montarse. Devuelve lo que hay que contar.
std::string joinByParts(Project& p, const std::vector<int64_t>& at, const MediaPool* pool = nullptr);
// Antes de quitar un trozo de la canción en la línea de tiempo: la voz de la persona que se va con él ('gone': de qué pista y qué clips) pasa a «Versos
// quitados», callada, y se apunta de qué verso es cada trozo. Devuelve lo que hay que contar; vacío si nada.
std::string keepCut(Project& p, const std::vector<std::pair<std::string, Clip>>& gone, const MediaPool* pool = nullptr);
// Quita de las pistas lo que ha cantado el programa y dice cuántos clips eran. Lo que haya grabado ahí la persona se queda.
size_t clearSung(Project& p);
// La canción ha cambiado de forma (una parte con más compases, un verso nuevo): lo ya cantado se va con su verso y sigue
// valiendo. El audio de las líneas que han cambiado o ya no están se quita de la pista. Antes de apply(), con la canción que
// hay en el proyecto y la nueva. Devuelve cuántas líneas cantadas se conservan (0: no había nada que mover). Es solo lo que ha
// cantado el programa: la voz de la persona la mueve putSong().
int moveSung(Project& p, const Song& was, Song& now);
// Muestra del proyecto en la que empieza la canción: la persona puede haber movido su melodía.
int64_t songStart(const Project& p, const Song& s);

// ---- La voz de la persona, encima de la canción (song_recorded.cpp) ----
// Lo que ha grabado o traído, que no es lo que canta el programa. La melodía de guía dice dónde empieza y acaba cada verso: así se sabe qué tiene cantado y,
// si la canción cambia, cada frase se va con el suyo.
struct OwnVoice {
    std::vector<std::string> tracks;           // en qué pistas, la que más versos tiene primero
    std::set<std::string> lines;               // los versos que tiene cantados
    std::set<std::string> heard;               // y de esos, los que suenan (los demás están en una pista callada)
};
// Con 'pool' se oye: un audio largo puede tener callados la mitad de los versos.
OwnVoice ownVoice(const Project& p, const Song& s, const MediaPool* pool = nullptr);

// Dónde suena la melodía de guía a la vez que esa voz, en segundos: es un sinte que toca las mismas notas, y con la voz puesta sobra.
std::vector<std::pair<double, double>> guideOver(const Project& p, const MediaPool* pool = nullptr);

// Lo que un cambio le haría a lo que ya tiene cantado.
struct Against {
    int recorded = 0;                          // versos cantados
    int lost = 0;                              // de esos, los que ya no están
    int words = 0;                             // los que dicen otra cosa
    int tune = 0;                              // los que dicen lo mismo con otra melodía
    int semitones = 0;                         // y si no, lo que sube o baja la canción entera (-6..+5)
};
Against against(const Song& before, const Song& after, const std::set<std::string>& recorded);
// Lo que se le pide a la música, sin mover lo que esa voz necesita si nadie lo ha nombrado: el tempo, el modo y los acordes. Devuelve si ha sujetado algo.
bool holdMusic(const Song& s, const beat::ParsedRequest& asked, beat::BeatRequest& music);
// Si con esa petición solo cambia el tempo, y a cuál.
bool onlyTempo(const Song& s, const SongRequest& r, double& bpm);
// Otro tono, y nada más: cuánto se mueve todo.
struct KeyMove {
    int by = 0;                                // semitonos
    int key = 0;                               // y a qué tono va
    bool major = false, turn = false;          // 'turn': además pasa de menor a mayor, o al revés
    bool named = false;                        // se ha pedido por su nombre
    bool any() const { return by != 0 || turn; }
};
// Lo que cambia de tono la canción con esa petición, si es la misma. 'r' se queda con lo demás que se pida, como si ya estuviera en él. 'by': cuánto y hacia
// dónde, si se ha dicho (ParsedRequest::semitones).
KeyMove otherKey(const Song& s, SongRequest& r, int by = 0);
bool sameRequest(const Song& s, const SongRequest& r);   // con esa petición no cambia nada
Song inKey(const Song& s, const KeyMove& k);             // las mismas notas, movidas. Función pura
struct KeyOptions {
    int voice = 0;                             // semitonos que se mueve la voz grabada (0: se queda en su tono)
    bool silence = false;                      // y si no va con la canción, que calle: se va a grabar otra vez
};
// La canción entera a otro tono sin volver a componerla: la música (beat::rekey), la melodía, los coros y la voz grabada, donde estén y con lo retocado a
// mano. false si no hay canción o no cambia nada.
// 'redo': los versos grabados que ya no valen, porque su melodía ha cambiado (de menor a mayor) o porque se van a grabar otra vez.
bool rekey(Project& p, const MediaPool& pool, const KeyMove& k, const KeyOptions& o = {}, std::vector<std::string>* redo = nullptr);
// La canción entera a otro tempo sin volver a componerla: ni una nota se mueve de su compás, y el audio que haya se estira. 'stuck': clips que no dan más de
// sí. Con las partes como estén, también si se han movido a mano.
bool retime(Project& p, const MediaPool& pool, double bpm, int* stuck = nullptr);
// Si las partes ya no son las de la letra, porque se han quitado, repetido o movido en la línea de tiempo.
bool reshaped(const Project& p);

// Poner la canción (nueva, o la que hay con cambios) en el proyecto, con su música si viene, y llevar con ella lo que ya estaba grabado.
struct PutOptions {
    std::vector<beat::Part> only;              // de la música, solo eso
    bool fresh = false;                        // es otra canción, y no la que había con cambios
    bool follow = true;                        // el proyecto toma su tempo y su tono
    bool back = false;                         // vuelve a la forma de la letra
    int semitones = 0;                         // lo que sube o baja también lo grabado
    KeyMove key;                               // lo que ha cambiado de tono: la canción de ahora ya viene en él, y la del proyecto se mueve primero (rekey)
    bool silence = false;                      // lo grabado que ya no vale (otra melodía, otras palabras) se calla
    bool choirs = false;                       // la canta la persona: que tenga la melodía de los coros (ApplyOptions)
};
struct OwnChange {
    bool moved = false;                        // cada frase se ha ido con su verso
    bool stretched = false;                    // y con el tempo
    bool silenced = false;
    std::vector<std::string> aside;            // los versos que ya no están: su voz queda aparte, callada
    std::vector<std::string> back;             // las partes que vuelven con su voz
    std::vector<std::string> bare;             // y las que vuelven sin ella
    std::vector<std::string> trimmed;          // los finales que se montan con lo de al lado
    std::vector<std::string> redo;             // los que hay que volver a grabar (sus líneas de ahora)
    std::vector<std::string> words, tune;      // y su texto: porque dicen otra cosa, o porque van con otra melodía
    int stuck = 0;                             // clips que no se han podido estirar tanto
    std::string text() const;                  // lo que hay que contarle a la persona; vacío si nada
};
struct PutResult {
    bool had = false;                          // había una canción y es la misma con cambios...
    Song was;                                  // ...que era esta
    std::vector<std::string> notes;
    OwnChange own;
};
// Llamarla dentro de un paso de deshacer. Si devuelve false no ha cambiado nada.
bool putSong(Project& p, Song& s, const beat::BeatBuild* music, const MediaPool& pool, const PutOptions& o, PutResult& out, std::string& error);

// ---- Cantar ----
struct SingOptions {
    std::string baseDir, guideDir;             // modelos del motor y voz guía
    std::string outDir;                        // carpeta de los WAV
    std::string guideVoice = "auto";
    std::string device = "auto", precision = "auto";
    int threads = 0;
    std::string cancelFile;
    int sampleRate = 48000;
    uint32_t seed = 1;
    std::vector<std::string> lines;            // vacío: todas; si no, solo esas (con sus dobles y coros)
    std::set<std::string> skip;                // voces que no se cantan: sus pistas se han borrado
};
struct SingOutput {
    std::string part;                          // id de la parte
    std::string path;                          // WAV que escribirá
};
struct SingJob {
    nlohmann::json request;                    // orden «sing» del trabajador
    std::vector<SingOutput> outputs;           // cada petición necesita una carpeta suya (SingOptions::outDir): se escriben todas o ninguna
    std::vector<std::string> lines;            // líneas que canta
    std::string voice;                         // archivo de la voz que las canta
    bool own = false;                          // a la manera de su dueño
    double origin = 0;                         // segundo de la canción en el que empieza el WAV (0 si es entera)
    double seconds = 0;
};
// Las voces entre las que elegir cuando canta la persona. Es lo mismo que decir «para voz de mujer» en el estilo.
struct Singer {
    const char *name, *who;                    // "De mujer", "una mujer"
    voice::VoiceRange range;
};
const std::vector<Singer>& singers();
int singerOf(const voice::VoiceRange& v);      // su sitio en la lista, o -1
// Si llega, con palabras: "Una mujer la canta cómoda. La nota más alta es un Sol4, en «Vuelve, que sin ti»."
std::string reach(const Song& s);
std::string noteName(int midi);                // "Do#3"
std::pair<int, int> sungRange(const Song& s);  // la nota más grave y la más aguda que se cantan de verdad (127 y 0 si va rapeada)
// ¿Le queda bien a esa voz? Las mismas cuentas que hace quien canta (singer.py), para decirlo antes de empezar.
voice::SungRange fitTo(const Song& s, const voice::VoiceRange& v);
// Prepara la petición. false si la voz no tiene el permiso en regla o no hay nada que cantar (el motivo, en 'error').
bool makeSingJob(const Song& s, const voice::VoiceCard& voice, const SingOptions& o, SingJob& out, std::string& error);
// Líneas que hay que (volver a) cantar: las que no se han cantado o han cambiado desde entonces (ellas, sus coros o sus
// adornos). Con 'voice', todas si las cantó otra voz.
std::vector<std::string> pendingLines(const Song& s, const std::string& voice = {});
void markSung(Song& s, const std::vector<std::string>& lines, const std::string& voice = {}, bool own = false);
bool sungOwnWay(const Song& s, const std::string& voice);   // lo que lleva cantado esa voz, ¿es a la manera de su dueño?
// Ha terminado de cantar 'sent' (que salió de 'base') y mientras tanto la canción ha cambiado: 'now'. Quita del trabajo las
// líneas que ya no casan (se han tocado, se han movido o no están) y las devuelve; las demás se pueden colocar. 'rewritten':
// las que estrenaban melodía, que entra a la vez que su voz si nadie las ha tocado.
std::vector<std::string> landSung(Song& now, const Song& base, const Song& sent, const std::vector<std::string>& rewritten, SingJob& job);
// Líneas que el cantante no ha podido hacer (lo dice en sus avisos): salen del trabajo antes de colocar las voces, así que
// su trozo de antes no se toca y siguen pendientes. Devuelve false si no queda ninguna cantada.
bool dropFailed(Song& s, SingJob& job, const std::vector<std::string>& failed);

// ---- Las voces cantadas, al proyecto ----
struct SungFile {
    std::string part;                          // id de la parte
    std::shared_ptr<MediaItem> media;          // el WAV ya importado
};
struct VoiceMix {
    std::string part;
    std::vector<Effect> chain;                 // cadena de services/vocal para este estilo (sin identificadores)
    float volumeDb = 0, pan = 0, reverbDb = -60, delayDb = -60;
    float musicDb = 0;                         // lo que hay que bajar la música para que la voz quepa por encima (solo la principal)
    double peakDb = -200;                      // pico habitual mientras canta, con su cadena y antes del fader (solo la principal)
    std::vector<std::string> notes;            // por qué cada ajuste
};
// Una mezcla lista para oírla y medirla. Se monta en el hilo de la interfaz, porque puede llevar complementos VST3; medirla tarda, y va en otro.
struct Mixdown {
    std::shared_ptr<RenderGraph> graph;
    int64_t from = 0, to = 0;
    double bpm = 120;
    MasterSettings master;
    std::string error;
};
// La música sola, sin las voces cantadas ni el máster: la instrumental de SURGE o la que haya puesto la persona, con sus volúmenes de ahora.
Mixdown musicMix(Project p, const MediaPool& pool);
double musicLoudness(const Mixdown& m, const std::atomic<bool>* cancel = nullptr, std::atomic<double>* progress = nullptr);   // LUFS
inline double musicLoudness(const Project& p, const MediaPool& pool) { return musicLoudness(musicMix(p, pool)); }
// Analiza las voces y decide su cadena, su nivel y sus envíos. Tarda unos segundos: en un hilo de trabajo. La voz se pone
// respecto a 'musicLufs' (musicLoudness).
std::vector<VoiceMix> planVoices(const Song& s, const std::vector<SungFile>& files, double musicLufs, const std::atomic<bool>* cancel = nullptr, std::atomic<double>* progress = nullptr);
struct PlaceResult {
    std::vector<std::string> trackIds;
    std::vector<std::string> notes;            // por qué cada ajuste
    std::vector<std::string> tell;             // lo que hay que decirle a la persona
};
// Crea las pistas de voz, con sus buses, silencia la melodía MIDI y hace que la música baje un poco mientras se canta. Si
// 'job' es solo de algunas líneas y las pistas ya están, cambia nada más esos trozos (lo de antes queda como toma anterior,
// para poder volver). 'mix' puede ir vacío si las pistas ya existen; si trae la de una que ya estaba y se ha cantado la
// canción entera, la sustituye, salvo que la persona la haya tocado. Llamarla dentro de un paso de deshacer. Si devuelve
// false no ha cambiado nada.
bool placeVoices(Project& p, Song& s, const SingJob& job, const std::vector<SungFile>& files, const std::vector<VoiceMix>& mix,
                 PlaceResult& out, std::string& error);
// El máster de la instrumental se midió sin nadie cantando: con la voz encima, la canción saldría más fuerte de la cuenta y
// el limitador trabajaría de más. Esto mide la mezcla con las voces ya puestas (con una copia del proyecto que ya las tenga; 'pool' debe tener sus
// audios) y prepara el suyo. Tarda unos segundos: en un hilo de trabajo.
Mixdown songMix(Project withVoices, const MediaPool& pool);
MasterPlan planSongMaster(const Mixdown& m, const std::atomic<bool>* cancel = nullptr, std::atomic<double>* progress = nullptr);
inline MasterPlan planSongMaster(const Project& withVoices, const MediaPool& pool) { return planSongMaster(songMix(withVoices, pool)); }
// Lo pone, dentro del mismo paso de deshacer que las voces. Un máster hecho a mano no se toca: entonces devuelve false.
bool setSongMaster(Project& p, const MasterPlan& plan);

// ---- En texto (para el proyecto) ----
std::string songToText(const Song& s);
bool songFromText(const std::string& text, Song& out);

}  // namespace surge::song
