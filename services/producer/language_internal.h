#pragma once
// Interno de la capa de lenguaje: las palabras ya leídas, los trozos de la petición y el lector que los convierte en órdenes.
#include <functional>
#include <initializer_list>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "services/producer/language.h"
#include "services/producer/lexicon.h"

namespace surge::lang {

using Strs = std::vector<std::string>;

struct Token {
    std::string raw, w;          // sin tildes ni mayúsculas: como se escribió, y corregida
    size_t at = 0, end = 0;      // su sitio en la petición, en bytes
    Do verb = Do::None;
    bool order = false;          // forma de mandar: "sube", "ponle", "suba"
    bool infinitive = false;     // "subir", "ponerle"
    bool wish = false;           // forma de desear: "que suene", "que suba". "suena" y "sube" cuentan lo que pasa
    std::string clitic;          // "lo", "le", "selo"
    Kind kind = Kind::None;
    std::string val;
    double num = 0;
    bool sign = false;           // el número llevaba signo: "-6", "menos seis", "+2"
    bool fixed = false;          // no es lo que se escribió
    bool guess = false;          // y además se ha corregido por parecido, no por sonido: puede no ser
    bool is(const char* x) const { return w == x; }
    bool noun() const { return kind == Kind::Track || kind == Kind::Name; }
};

// Una petición en palabras. 'fixes' recibe lo corregido: "boz → voz".
std::vector<Token> readWords(const std::string& text, const ProducerContext& ctx, Strs* fixes = nullptr);
Strs splitWords(const std::string& s);
std::string sound(const std::string& w);   // cómo suena: "hazme" y "asme" son lo mismo
int distance(const std::string& a, const std::string& b, int limit);
std::string number(double v);              // "2", "1.5": para las órdenes
std::string spoken(double v);              // "1,5": para leerlo
bool chordName(std::string w);             // "vi", "V7", "F#m7", tal como se ha escrito
std::string decibels(double v);            // "+1,5 dB"
std::string inQuotes(const std::string& name);
bool measureWord(const std::string& w);     // "db", "bpm", "semitonos"...
std::string panText(double v);              // " al centro", " 30 a la izquierda"
std::string goalText(const std::string& command, const std::string& preset);
std::string clock(double seconds);         // "2:05"
std::string keyText(const std::string& key);      // "Am" -> "La menor"
const std::set<std::string>& callWords();        // "bro", "klk", "oye": se quitan de delante
class Clause;
bool loops(const Clause& c);                     // "en bucle", "loopéalo", "una y otra vez": para oírlo sin parar, no para copiarlo
bool ordinal(const std::string& w);             // "primer", "segunda", "ultimo"
std::string artistIn(const std::string& words, std::string* genre = nullptr);   // "bad bunny" -> "Bad Bunny"; "" si no se conoce

// Un trozo de la petición con una sola idea: "súbela un poco". Quien pregunta por una palabra la da por explicada: lo que nadie ha mirado sale
// después en Reply::doubts.
class Clause {
public:
    std::vector<Token> t;
    std::string join;            // lo que lo une al anterior: ",", "y", "pero", "luego"...
    bool question = false;       // pregunta algo, lleve o no los signos. Entonces no se cambia nada
    bool told = false;           // cuenta algo a lo que se refiere el siguiente: "la melodía me aburre | cámbiamela"

    void set(std::vector<Token> tokens);
    void set() { set(std::move(t)); }
    size_t size() const { return t.size(); }
    bool has(const char* phrase) const;                          // esas palabras seguidas
    bool any(std::initializer_list<const char*> phrases) const;
    bool verb(std::initializer_list<Do> what) const;
    const Token* first(Kind k) const;
    const Token* first(Kind k, const char* val) const;
    size_t find(const char* phrase) const;                       // posición de su primera palabra; size() si no está
    void see(size_t from, size_t to) const;                      // esas palabras ya están explicadas
    void done() const;                                           // y todas las que se conocen: la regla se queda con la frase entera
    std::vector<char> seen() const { return seen_; }
    void restore(std::vector<char> s) const { seen_ = std::move(s); }

private:
    std::string text_;           // " la voz mas alta "
    std::vector<size_t> pos_;    // dónde empieza cada palabra en text_
    mutable std::vector<char> seen_;
};

// Pistas que nombra un trozo.
struct Hit {
    Strs ids;
    size_t from = 0, to = 0;     // palabras que ocupa
    std::string noun;            // "voz", "bombo"...
    bool all = false;            // la canción entera
    bool missing() const { return ids.empty() && !all; }
};

struct Amount {
    bool has = false, absolute = false;
    bool word = false;           // dicho a ojo: "un poco", "mucho"
    double v = 0;
};

class Reader {
public:
    Reader(Talk& talk, const std::string& request, const ProducerContext& ctx, bool pending);
    Reply run();

private:
    using Rule = bool (Reader::*)(Clause&);
    enum class Aim { Any, Voice };   // a qué pista va lo que no nombra ninguna: a la elegida, o a la voz

    // ---- language_read.cpp ----
    void calls(std::vector<Token>& t);                           // "klk, bro, móntame...": a quién se llama no cambia lo que se pide
    std::vector<Clause> split(const std::vector<Token>& t) const;
    void relate();                                               // "cámbiamela", "pégalo", "hazme uno": lo que se nombró antes en la misma frase
    bool asks(const Clause& c) const;
    bool answer(const std::vector<Clause>& cl);
    void chorus(Clause& c) const;
    void resume(size_t n);                                       // sigue lo propuesto, con sus 'n' primeros actos
    void one(Clause& c);
    void answerAny(Clause& c);                                   // una pregunta que nadie ha contestado
    bool offTopic(const Clause& c, bool asked = true) const;     // no va de la canción. 'asked': solo si pide o pregunta algo
    bool foreign(const Clause& c) const;                         // se le hace a algo que no es de la canción: "me explota el corazón", "cuelga el cuadro"
    void finish();
    bool follow(Clause& c);
    bool inherit(Clause& c);
    bool lost(Clause& c);                                        // cierto si aún puede entenderse con lo que sigue: "los coros, bájalos"
    bool again(Act a, const Strs& ids, double times);            // lo mismo en otras pistas, o más (times)
    void undoLast(const std::string& text);

    std::string said(size_t from, size_t to) const;              // palabras de la petición tal como se escribieron
    std::string said(const Clause& c, size_t from, size_t to) const;
    std::vector<Hit> hits(const Clause& c) const;
    Strs group(const std::string& noun) const;
    bool targets(const Clause& c, Strs& ids, Aim aim = Aim::Any, bool whole = true);
    bool missing(const Clause& c, const std::string& noun);
    std::vector<Option> which(const Clause& c, const std::string& noun);   // la misma petición con cada pista
    Amount amount(const Clause& c) const;
    bool ownVerb(const Clause& c) const;                         // manda algo por sí mismo
    const Clause* next(int n = 1) const;

    void step(const std::string& command, const std::string& arg, const std::string& text);
    void select(const std::string& id);
    void act(Act::Kind k, const Strs& ids = {}, double value = 0, const std::string& what = {}, const std::string& how = {});
    void ask(const std::string& text, std::vector<Option> options = {});
    void say(const std::string& text);
    void note(const std::string& text);                          // algo que conviene saber, además de lo que se hace
    void unsure() { r_.sure = false; }
    void doubt(const std::string& word);
    ProducerTrack* track(const std::string& id);
    const ProducerTrack* track(const std::string& id) const { return const_cast<Reader*>(this)->track(id); }
    std::string name(const std::string& id) const;               // «Voz»
    std::string lead() const;                                    // la voz principal
    Strs byRole(std::initializer_list<TrackRole> roles) const;
    Strs backing() const;                                        // la música que viene junta en un archivo; vacío si son pistas de instrumentos
    bool vocal(const std::string& id) const;
    bool needProject();
    static std::vector<Option> starts();                         // por dónde empezar cuando no hay nada
    void startProject();                                         // lo que se pide es empezar: si no hay canción, se abre una

    // ---- language_mix.cpp: volumen, panorama, silencio, efectos, color ----
    int level(const Clause& c, bool* complaint = nullptr) const; // +1 más alto, -1 más bajo, 0 no habla de eso
    bool levels(Clause& c);
    bool balance(Clause& c);
    bool pan(Clause& c);
    bool muteSolo(Clause& c);
    bool clash(Clause& c);
    bool effects(Clause& c);
    bool tone(Clause& c);
    void volume(const Strs& ids, double v, bool absolute);
    void shiftKey(int by);
    void pitch(const Strs& ids, double semitones, const std::string& command);   // 'ids' vacío: toda la canción
    void send(const Strs& ids, double db, bool less = false);   // 'less': se pide menos, aunque no se sepa cuánta lleva
    void shape(const Strs& ids, const std::string& quality, double db);
    void addFx(const Strs& ids, const std::string& fx, double much = 0);   // 'much': -1 un poco, 2 bastante; 0 lo normal
    void moreFx(const Strs& ids, const std::string& fx, double steps);   // -1: menos
    void tuneTo(const Strs& ids, const std::string& how);        // autotune "strong", que se note, o "soft"; si ya lo lleva, se ajusta
    void dropFx(const Strs& ids, const std::string& fx);
    void bypass(const Strs& ids, const Strs& fx, bool off);
    bool lacksFx(const std::string& id, const std::string& fx) const;   // se sabe que esa pista no lo tiene

    // ---- language_voice.cpp: la voz grabada ----
    bool voice(Clause& c);
    bool noise(Clause& c);
    bool align(Clause& c);
    bool parts(Clause& c);
    bool chain(Clause& c);
    bool modelVoice(Clause& c);                                  // entrenar, convertir, mis voces
    Strs onlyVoices(Strs ids) const;
    void uneven();                                               // "a ratos grito y a ratos ni se me oye"
    bool intruder(Clause& c);                                    // un perro, un claxon, lo que se cuela de los cascos

    // ---- language_music.cpp: instrumentales, canciones con letra, partes, componer, instrumentos ----
    bool whole();                                                // peticiones que no se pueden partir: enlaces y letras
    bool newMusic(Clause& c);
    bool changeMusic(const Clause& c, bool strict = false);      // 'strict': solo si se entiende entera
    bool mood(Clause& c);                                        // "más oscura", sin decir de quién: de la música que hay
    bool otherMusic(Clause& c) { return changeMusic(c); }
    bool song(Clause& c);
    std::string songPart(const Clause& c) const;                 // "Verso 2", "Estribillo, línea 3"; "" si no habla de ninguna
    bool lyric();                                                // pedir una letra, una rima o cambiar un verso: la letra la pone la persona
    std::string beatWords(std::string text, bool tell = true);   // lo mismo con palabras que conoce quien hace las instrumentales
    bool sections(Clause& c);
    bool edges(Clause& c);
    bool cut(Clause& c);                                         // quitar un trozo de la canción: "los primeros 10 segundos"
    bool compose(Clause& c);
    bool instrument(Clause& c);                                  // "mete un piano"
    bool instrumentTrack(Clause& c);                             // "crea una pista de piano", "cambia el piano por una guitarra"
    std::string instrumentNamed(const Clause& c, size_t at) const;   // "guitarra eléctrica oscura"; "" si no hay ninguno así
    void composeStep(const std::string& part, const std::string& style, bool other);
    void chords(const Clause& c, const std::string& style);
    void sectionGain(const std::string& where, const Strs& ids, double db);   // sin pistas: la canción entera
    void timeGain(const Strs& ids, double db, double from, double to, const std::string& unit = {});   // en segundos (o compases); to < 0: hasta el final
    bool byTime(Clause& c);                                      // "a partir del minuto dos baja el beat", "para la música un segundo en el 1:20"
    bool snippet(Clause& c);                                     // "un cachito de 15 segundos del estribillo para una historia"
    bool range(const Clause& c, double& from, double& to, std::string& unit) const;   // "a partir del minuto dos", "los primeros ocho compases"
    std::string elsewhere(const std::string& where) const;       // todas las partes menos esas
    bool byParts(Clause& c);                                     // un efecto en una parte: se dice que va en toda la pista
    std::string sectionOf(const Clause& c, std::string* called = nullptr);   // sus nombres en la canción, separados por '|'

    // ---- language_project.cpp: proyecto, transporte, clips, ventanas, preguntas y lo que no se puede ----
    bool history(Clause& c);
    bool look(Clause& c);
    bool project(Clause& c);
    bool transport(Clause& c);
    bool record(Clause& c);
    bool tracks(Clause& c);
    bool clips(Clause& c);
    bool files(Clause& c);
    bool windows(Clause& c);
    bool goals(Clause& c);
    bool silent(Clause& c);                                      // "no se oye nada"
    bool moment(const Clause& c, double& seconds) const;         // "en el minuto 1:20", "en el segundo 10"
    bool facts(Clause& c);
    bool tempoNow(Clause& c);
    bool listen(Clause& c);
    bool cannot(Clause& c);
    bool smallTalk(Clause& c);
    bool key(const Clause& c, std::string& out) const;
    void goal(const std::string& command, const std::string& preset);
    void hear(const std::string& topic, const std::string& id, const std::string& about);   // escuchar para contestar; 'about': de qué iba, para «arréglalo»

    Talk& talk_;
    const std::string text_;
    const ProducerContext& ctx_;
    const bool pending_;
    Reply r_;
    std::vector<ProducerTrack> tracks_;     // como van a quedar
    std::vector<Act> acts_;
    std::vector<Clause> cl_;
    size_t i_ = 0;                          // el trozo que se está leyendo
    std::string sel_;                       // la pista elegida por la propuesta ("" si aún ninguna)
    size_t closed_ = 0;                     // pasos que ya son de algún acto
    Strs about_;                            // de qué pistas se viene hablando
    Strs strangers_;                        // palabras de delante que no se conocen: "zutano, sube la voz"
    std::string blank_, topic_;             // ver Talk
    bool complained_ = false;               // lo último era una queja ya arreglada: "se oye poco, súbela"
};

}  // namespace surge::lang
