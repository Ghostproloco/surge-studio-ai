#pragma once
// Interno de services/song: lectura de palabras, ritmos de cada género y piezas del compositor. La interfaz usa song.h.
#include <algorithm>
#include <array>
#include <map>
#include <string>
#include <vector>

#include "services/beat/beat_internal.h"
#include "services/song/song.h"

namespace surge::song {

using beat::Genre;
using beat::mixSeed;
using beat::SectionKind;
using compose::Chord;
using compose::Rng;

// ---- Letras y texto ----
using Text = std::u32string;
Text toText32(const std::string& utf8);
std::string toUtf8(const Text& t);
char32_t lowerOf(char32_t c);          // minúscula, también con tilde
char32_t upperOf(char32_t c);
char32_t plainOf(char32_t c);          // minúscula sin tilde ni diéresis (la eñe se queda)
bool isLetter(char32_t c);             // letra latina, con o sin tilde
bool isDigit(char32_t c);
bool isUpper(char32_t c);
bool isVowelLetter(char32_t c);        // a e i o u, con o sin tilde
Text lowered(const Text& t);
std::string plainText(const std::string& utf8);   // minúsculas, sin tildes ni signos y con un espacio entre palabras
std::string trimmed(const std::string& s);
int takeRepeat(std::string& line);     // quita un «(x2)» del final de una línea y dice cuántas veces se canta
std::vector<std::string> rowsOf(const std::string& text);   // las líneas de un texto, también las vacías

// ---- Palabras ----
// Una sílaba suelta, antes de juntarla con las vecinas.
struct ReadSyl {
    std::string text;
    std::vector<std::string> onset, nucleus, coda;
    float weight = 0;
    bool stretch = false;
};
struct ReadWord {
    std::string text;                  // como se canta
    std::vector<ReadSyl> syl;
    bool pause = false;                // detrás hay coma, punto...
    bool foreign = false;
};

bool isVowelPhone(const std::string& p);     // a e i o u
bool isGlidePhone(const std::string& p);     // j w

// Parte una palabra escrita en español. 'stress' fuerza la sílaba tónica (-1: según las reglas, contando desde el
// final con valores negativos menores: -2 la última, -3 la penúltima).
ReadWord splitSpanish(const Text& word, Accent accent, int stress = -1);
// Cuánto pesa el acento de una palabra al cantarla: 0 átona .. 1 palabra con contenido.
float wordWeight(const std::string& lowerWord);
// Un trozo sin espacios de la letra ("24/7", "BMW", "baby", "corazón,") en las palabras que se cantan. 'english': la
// palabra de al lado es inglesa ("come on"). 'caps': toda la línea va en mayúsculas.
std::vector<ReadWord> readToken(const Text& token, const Text& next, bool english, bool caps, Accent accent, int source, std::vector<Notice>* notices);
// Si es una palabra inglesa del diccionario que no se confunde con una española.
bool clearlyEnglish(const Text& token);
// Pone la tilde que falta («corazon», «tu me miras»), si no hay duda. 'next' es la palabra de detrás ("" al acabar la línea).
bool restoreAccent(Text& word, const Text& next);
// "veintitrés mil" ... El género de "uno" depende de lo que se cuenta.
std::string numberWords(long long n, bool feminine, bool beforeNoun);
// Primera entrada mal escrita del diccionario, o vacío. Para las pruebas.
std::string dictionaryProblem();

// ---- Cómo se canta cada género ----
struct FlowDef {
    Genre genre;
    Delivery verse, chorus;
    float rateVerse, rateChorus, rateMax;   // sílabas por segundo: cómodas en verso y estribillo, y el tope
    std::array<float, 16> strong;           // fuerza de cada semicorchea del compás para una sílaba acentuada (12 en 3/4)
    float repeat;                           // gusto por repetir nota (0 canto, 1 rap)
    float leap;                             // gusto por los saltos
    float melisma;                          // parte de los finales de frase con adorno
    float triplet;                          // parte de las melodías que van en tresillos
    float penta;                            // cuánto se evitan los grados que no son de la pentatónica
    SingStyle style;
    int doubles, harmonies, adlibs;         // 0 ninguna, 1 pocas, 2 muchas
    const char* adlibWords;                 // "ey|yeah|uh"
    std::array<const char*, 4> verseTunes, chorusTunes;   // melodía de cada cuatro líneas: "a?b.a?c."
    int fillBars;                           // compases sin voz detrás del estribillo (interludio del género)
};
const FlowDef& flowDef(Genre g);
// El género, cantado por quien lo canta: sílabas por segundo, manera de decir, saltos y adornos se acercan a lo que se le ha medido a esa
// voz, tanto más cuanto más se le ha oído. Sin perfil es el género tal cual.
FlowDef flowFor(const SongRequest& r);
// Cómo se dice una parte con esta petición.
Delivery deliveryOf(const SongRequest& r, const FlowDef& f, SectionKind k, Delivery asked);
// Un pulso cuenta como parte fuerte si es negra o uno de los acentos propios del género.
constexpr float kStrong = 0.56f;

// ---- Forma ----
struct LineSlot {
    int line = 0;                  // en su parte de la letra
    int bar = 0, bars = 2;         // desde el principio de la parte; 0 compases: medio (dos líneas cortas en uno)
    bool half = false;             // la segunda mitad de ese compás
};
struct FormPart {
    SectionKind kind = SectionKind::Verse;
    std::string name;
    int lyric = -1, bars = 8;
    std::vector<LineSlot> lines;
};
// Compases que ya tenía una línea (0: es nueva), para no mover la canción entera al cambiar unas palabras o el tempo.
struct HeldLine {
    double bars = 0;
    bool same = false;             // dice lo mismo que antes
    bool firm = false;             // y al mismo tempo: cabe seguro
};
struct HeldForm {
    std::vector<std::vector<HeldLine>> lines;          // por parte de la letra; una lista vacía: no hay nada que conservar
    std::vector<int> bars;                             // y lo que duraba esa parte entera (0: es nueva)
    std::map<SectionKind, int> silent;                 // lo que duraban la entrada, el final y las partes sin voz
    int again = -1;                                    // ¿volvía al final el estribillo que la letra solo trae una vez? -1: no se sabe
};
HeldForm heldForm(const SongRequest& r, const Lyrics& l, const FlowDef& f, const Song& was, double bpm);
// Partes y compases que pide esta letra a este tempo. Añade a 'notices' las líneas que no caben con holgura.
std::vector<FormPart> planSong(const SongRequest& r, const Lyrics& l, const FlowDef& f, double bpm, int num, int den, const HeldForm& held, std::vector<Notice>& notices);
// Qué línea de antes es cada una de ahora: la que decía lo mismo en la misma parte o, si han cambiado sus palabras, la que
// ocupaba su sitio. Las que no estaban no salen.
std::map<std::string, const SungLine*> twinsOf(const Song& now, const Song& was);
size_t lineNumber(const std::string& id);   // "v1-3" -> 2
// ¿Suena igual en las dos canciones, aunque en una vaya más tarde? 'shift': pulsos que se ha movido.
bool sungAlike(const Song& a, const std::string& lineA, const Song& b, const std::string& lineB, int& shift);
// Sílabas que cuenta una línea a efectos de tiempo (las comas y las alargadas ocupan).
double lineWeight(const Line& l);
double rateOf(const SongRequest& r, const FlowDef& f, SectionKind k, Delivery d);   // sílabas por segundo cómodas
// Dónde partir una línea larga: índice de la primera sílaba de la segunda mitad (0: no se puede).
int splitPoint(const Line& l);

// ---- Ritmo ----
// El carácter rítmico de una melodía: se elige con la semilla y lo comparten todas las líneas que la cantan.
struct Groove {
    uint32_t seed = 1;
    int start = 0;                 // dónde le gusta empezar (pasos; negativo: anacrusa)
    float pace = 1;                // más apretada (<1) o más suelta (>1)
    bool triplet = false;
    bool echo = false;             // la segunda mitad repite el dibujo de la primera
    float drag = 1;                // cuánto alarga las acentuadas
};
struct RhythmIn {
    const Line* line = nullptr;
    int perBar = 16, perBeat = 4;  // pasos por compás y por pulso
    int earliest = 0;              // primer paso en el que puede empezar (negativo si cabe una anacrusa)
    int latest = 15;               // último paso en el que puede empezar una sílaba
    double pace = 2;               // pasos por sílaba cómodos
    double steady = 1.25;          // cuánto insiste en esa velocidad (más al cantar: notas largas de verdad)
    double hold = 0;               // cuánto se quedan las acentuadas (el estribillo las sostiene)
    const float* strong = nullptr;
    Groove groove;
    const std::vector<int>* model = nullptr;        // dónde empieza cada sílaba de la melodía que se imita
    int modelStress = -1000;                        // y dónde cae su último acento
    double grip = 1;                                // cuánto se agarra a ella (0: solo mandan las palabras)
    int least = 1;                                  // los pasos que dura como poco una sílaba
    double together = 1e9;                          // y los que puede haber como mucho entre dos de la misma palabra
};
// Paso en el que empieza cada sílaba. Vacío si no caben. 'score': lo bueno que es el reparto (media por sílaba).
std::vector<int> placeSyllables(const RhythmIn& in, double* score = nullptr);
int lastStress(const Line& l);     // índice de la última sílaba acentuada
// Una frase de la persona puesta en el hueco de un verso, en pasos de su rejilla.
struct PhraseSteps {
    std::vector<int> at;           // dónde le cae cada sílaba
    std::vector<float> lean;       // 2: ahí se apoya; 1: ahí cae una sílaba; 0.5: un sitio suyo que se puede dejar vacío
    float strong = 0.9f;           // lo que vale para un acento un sitio en el que se apoya
};
// Lo mismo, con el ritmo de esa frase: otras palabras, dichas donde ella diría las suyas.
std::vector<int> followPhrase(const RhythmIn& in, const PhraseSteps& her, double* score = nullptr);

// ---- El ritmo de la persona (song_person.cpp) ----
// Una frase suya, contada al tempo de esta canción: en pulsos como los de las notas, desde el uno de su compás.
struct OwnPhrase {
    Delivery say = Delivery::Sung;
    std::vector<int> at;           // dónde cae cada sílaba (negativo: anacrusa)
    std::vector<float> lean;       // como en PhraseSteps
    int end = 0;                   // cuándo se calla
    int beat = 960, bar = 3840;    // lo que duran su pulso y su compás
    int next = 0;                  // dónde está el uno de la que le sigue (0: no se sabe)
    int takes = 3840;              // lo que ocupa con el descanso de detrás: hasta la siguiente o, si no se sabe, a ojo
    int step = 240;                // 320: va en tresillos
    bool one = true;               // se sabe cuál es el uno; si no, se puede correr por pulsos enteros
    double haste = 0;              // cuánto más deprisa que ella sale, en octavas (0: igual)
};
struct OwnFlow {
    std::vector<OwnPhrase> lines;
    double weight = 0;             // 0..1: cuánto manda, según las frases que se le hayan oído
    float lean = 0.9f;             // lo fuerte que es para un acento el sitio en el que se apoya, si no es de los fuertes del compás
    bool known() const { return !lines.empty(); }
    std::array<double, 3> triplet{};                 // de cada manera de decir (cantada, melódica, rapeada), la parte de sus frases en tresillos
};
OwnFlow ownFlow(const voice::SingerHabits::Flow& f, double bpm, int num);
// Cuánto le dura un verso de n sílabas con el descanso de detrás, en pulsos. 0: no se sabe.
double spanFor(const OwnFlow& own, Delivery d, double n);
// El género, inclinado hacia ella: dónde se apoya dentro del compás.
FlowDef leaning(FlowDef f, const OwnFlow& own, int bar);
// Lo lejos que queda el ritmo de una canción del de una persona diciendo versos de ese largo: 0, igual; 1, nada en común.
struct FlowGap {
    double places = 0;             // en qué sitios del compás caen las sílabas
    double leans = 0;              // y las que se acentúan
    double gaps = 0;               // cuánto hay de cada una a la siguiente
    double starts = 0;             // dónde entra cada frase
    double triplets = 0;           // cuántas van en tresillos
    int lines = 0;
    double mean() const { return (places + leans + gaps + starts + triplets) / 5; }
};
FlowGap flowGap(const Song& s, const voice::SingerHabits::Flow& f);

// ---- Melodía ----
// Los acordes de la canción, contados desde el principio de cada parte.
struct Harmony {
    std::vector<Chord> chords;
    std::vector<int> ticks;
    int key = 0;
    bool major = false;
    uint32_t mask = 0;                 // notas de la tonalidad
    int loop() const;
    int indexAt(int tick) const;       // tick desde el principio de la parte
    // El acorde de una nota es el que suena mientras dura casi toda ella: la que se adelanta al compás ya es del siguiente.
    int indexFor(int start, int length) const { return indexAt(start + std::max(0, length / 2 - 1)); }
    uint32_t maskOver(int chord) const;   // las que se pueden cantar encima de ese acorde
};
// Cómo casa una nota con un acorde: 1 es suya, 0.5 un color que le va, 0 choca.
float fitOf(const Chord& c, int pitch, bool major);

// Una nota por poner.
struct Slot {
    int start = 0, length = 0;         // pulsos desde el principio de la parte
    float weight = 0;                  // acento de la sílaba
    float strong = 0;                  // fuerza de su sitio en el compás
    bool wordEnd = false, stress = false, breath = false;   // breath: delante hay un silencio
    bool lastStress = false;
};
enum class Cadence : int { Open, Closed };
// El dibujo de una melodía.
struct Shape {
    uint32_t seed = 1;
    std::array<float, 5> contour{};    // altura (-1..1) al 0, 25, 50, 75 y 100 % de la frase
    float center = 60, span = 5;       // notas MIDI
    int lo = 48, hi = 72;
    Cadence cadence = Cadence::Closed;
    float repeat = 0.4f, leap = 0.4f, penta = 0.2f;
    float tick = 0.0005f;              // segundos de un pulso
    float keep = 1;                    // cuánto pesa parecerse al modelo (menos, si los acordes ya no son los suyos)
    bool spoken = false;
};
// Una nota por hueco. 'model' (vacío o del mismo tamaño): la nota a la que se quiere parecer (-1: libre). 'score' recibe
// la puntuación media por nota.
std::vector<int> drawMelody(const std::vector<Slot>& slots, const Harmony& h, const Shape& s, const std::vector<int>& model, double* score = nullptr);
// Lo que tiene de pegadiza una frase (más es mejor): variedad justa, un solo punto alto, dibujo claro.
double hookScore(const std::vector<Slot>& slots, const std::vector<int>& pitches, bool chorus, bool spoken);

// ---- Composición ----
// Lo que hace falta para escribir una línea, sacado de la canción (vale también para una abierta de un proyecto).
struct Stage {
    const Song& s;
    const OwnFlow own;                 // el ritmo de quien canta, si se ha pedido y se sabe
    const FlowDef f;
    Harmony h;
    int bar = 3840;                    // pulsos por compás
    explicit Stage(const Song& song);
    int ticksOf(double seconds) const { return int(seconds * s.bpm * beat::kTicksPerBeat / 60.0 + 0.5); }
    double secondsOf(int ticks) const { return double(ticks) / beat::kTicksPerBeat * 60.0 / s.bpm; }
    int swung(int tick) const;         // con el mismo balanceo que la batería
    int sectionStart(int section) const { return s.sections[size_t(section)].firstBar * bar; }
    const Chord& chordAt(int section, int tick) const { return h.chords[size_t(h.indexAt(tick - sectionStart(section)))]; }
    const Chord& chordFor(int section, int start, int length) const { return h.chords[size_t(h.indexFor(start - sectionStart(section), length))]; }
    float strongAt(int section, int tick, bool triplet) const;   // fuerza de ese sitio del compás
};
// Los adornos que ya tenía una línea que no ha cambiado (ninguno si iba sola), para que tampoco cambien.
struct HeldAdlibs {
    std::vector<SungLine> lines;
    int from = 0, next = 0;        // dónde empezaba el hueco de la línea, y la línea siguiente
};
using Adlibs = std::map<std::string, HeldAdlibs>;
// Los que tenía 'was'. 'same': cada línea de ahora que no ha cambiado, con la que era. 'shift': semitonos que se ha movido la canción.
Adlibs holdAdlibs(const Song& was, const std::map<std::string, const SungLine*>& same, int shift = 0);
// Dobles, coros y adornos a partir de la voz principal, y los huecos que deja libres la instrumental.
void writeBackings(Song& s, const Adlibs& held = {});
// Lo mismo después de tocar alguna línea de 'was': las que siguen igual conservan sus adornos.
void refreshBackings(Song& s, const Song& was);
int midiOf(double hz);

// Una nota de la voz de apoyo o del adorno: cuánto dura una sílaba cantada deprisa pero clara.
constexpr double kShortest = 0.11;     // segundos

// ---- La canción en la línea de tiempo (song_project.cpp) ----
// Una frase donde está ahora, en muestras. 'lines': qué verso es, o cuáles pueden ser si se repite (las vueltas de un estribillo).
struct SungSpan {
    std::vector<std::string> lines;
    int64_t from = 0, to = 0;
};
// En orden. Si se han quitado, repetido o movido partes con las herramientas de la canción, salen de las notas de la guía, que llevan su letra.
std::vector<SungSpan> phrasesNow(const Project& p, const Song& s);
std::string labelOf(const Syllable& s);    // lo que se lee en la nota: "bai-" si la palabra sigue
std::string shortText(const Line& l);
double ticksToSamples(const Project& p, double bpm);
bool sungHere(const Project& p, const Track& t, const Clip& c);   // lo ha cantado el programa, y no la persona
// La voz de la persona, partida entre frase y frase cerca de 'at' (song_recorded.cpp).
void cutOwnVoice(Project& p, const std::vector<int64_t>& at, const MediaPool* pool);

}  // namespace surge::song
