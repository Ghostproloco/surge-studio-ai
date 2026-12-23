#pragma once
// SURGE PRODUCER · Entender lo que se pide (1.12).
//
// La persona escribe deprisa o dicta: con faltas, sin tildes, con palabras pegadas y a medias. Aquí se convierte eso en órdenes de la paleta. Son
// reglas propias, al instante y sin red. Lo que falta se pregunta, con botones; lo que no se conoce se dice, y entonces la propuesta se confirma
// siempre. Recuerda la conversación: «un poco más», «lo mismo en los coros», «te has pasado», «no, mejor baja el beat».
//
// Piezas: lexicon.h (las palabras), language_words.cpp (de letras a palabras: faltas, dictado, números), language_read.cpp (trozos, pistas,
// cantidades y conversación) y las reglas por temas: language_mix.cpp, language_voice.cpp, language_music.cpp y language_project.cpp.
#include <optional>
#include <string>
#include <vector>

#include "services/producer/producer.h"

namespace surge::lang {

// Un botón: lo que se lee en él y lo que se pide al pulsarlo.
struct Option {
    std::string label, request;
};
struct Question {
    std::string text;
    std::vector<Option> options;
};

// Algo ya entendido. Se guarda para poder seguir hablando de ello.
struct Act {
    enum class Kind : int { Other, Volume, Send, Tone, Fx, NoFx, Pan, Mute, Chain, Section, Tempo, Master, Compose, Music, Pitch, Heard, Voices };   // Heard: se preguntó algo; Voices: dobles o coros nuevos
    Kind kind = Kind::Other;
    std::vector<std::string> ids;   // pistas ("@master": la mezcla entera)
    double value = 0;               // lo que se ha movido, o el valor si 'absolute'
    bool absolute = false;
    std::string what, how;          // efecto, cualidad, parte...
    std::string said;               // lo que se le pidió a la instrumental o a la canción
    size_t from = 0;                // primer paso suyo en la propuesta
};

struct Reply {
    enum class Kind { Plan, Yes, No };  // Yes: «sí, dale», hacer lo que se había propuesto. No: descartarlo
    Kind kind = Kind::Plan;
    ProducerPlan plan;
    std::optional<Question> ask;
    std::vector<std::string> fixes;   // "boz → voz": se enseñan en gris, para que se vea lo que ha entendido
    std::vector<std::string> doubts;  // palabras que nadie ha sabido explicar
    bool lost = false;                // hay un trozo del que no se ha entendido nada
    bool vague = false;               // lo que se pregunta es lo de siempre: solo se ha sabido de qué pista o de qué parte habla, o ni eso
    std::vector<Option> others;       // con alguna palabra sin explicar: otras cosas que podía querer decir
    bool extends = false;             // sigue la propuesta que había («y baja el beat») o la corrige: la sustituye entera
    bool instead = false;             // se ha pedido otra cosa y falta un dato: lo propuesto se queda sin hacer, y un «sí» es para esto
    // Se puede hacer sin preguntar. Con una palabra sin explicar, una corrección a ojo o algo a medias, no.
    bool sure = true;
};

class Talk {
public:
    // 'pending': hay una propuesta a la espera de respuesta. «sí» la hace, «no» la descarta y «un poco más» la cambia.
    Reply say(const std::string& request, const ProducerContext& ctx, bool pending = false);
    void done(uint64_t step = 0);   // lo último propuesto se ha hecho; 'step': su paso del historial
    // Algo hecho sin pedirlo con palabras, con un botón: cuenta para «¿qué has cambiado?».
    void also(const std::string& track, const std::string& what, uint64_t step);
    void told(const std::string& what) { said_ = what; }   // lo que se le ha contado sin pasar por aquí, para «¿eso qué es?»
    void dropped();   // no se ha hecho: «un poco más» ya no habla de ello
    void forget() { auto kept = std::move(story_); *this = {}, story_ = std::move(kept); }   // se borra la conversación, no lo que se ha hecho
    void leave();     // se cambia de canción: lo hecho era de la otra
    std::vector<uint64_t> steps() const;   // los pasos del historial que ha dado, del primero al último
    std::vector<Option> next() const;   // cómo seguir con lo último: «un poco más», «otra»

private:
    friend class Reader;
    std::vector<Act> last_, proposed_;
    std::vector<ProducerStep> steps_;                          // los pasos de lo propuesto
    std::vector<ProducerStep> run_;                            // y como se van a dar: ver Reader::afterMix
    std::vector<ProducerStep> did_;                            // los pasos de lo último que sí se ha hecho: «otra vez», «no, ponlo otra vez»
    std::vector<Act> shelved_;                                 // lo que se acaba de rechazar, y sus pasos: «bueno, sí, hazlo»
    std::vector<ProducerStep> shelvedSteps_;
    struct Deed {
        std::string track, text;
        uint64_t step = 0;   // si se deshace, ya no cuenta
    };
    std::vector<Deed> story_;   // lo que se ha hecho, para «¿qué le has hecho a la voz?»
    std::string said_;          // lo último que se ha contestado o preguntado, para «no entiendo» y «¿eso qué es?»
    // De lo último que se preguntó: sus botones («sí», «la segunda»), la petición con un hueco para la pista («la guitarra»), de qué pistas y de qué iba.
    std::vector<Option> offered_;
    std::string blank_, topic_;
    std::vector<std::string> asked_;
    bool question_ = false;                                                // y si era una pregunta, o solo botones debajo de una explicación
    std::optional<Act> heard_;                                             // lo último que se preguntó de la canción, para «arréglalo»
    bool undone_ = false;                                                  // lo último fue deshacer: «no, déjalo, sí me gustaba» lo rehace
    std::vector<Deed> deeds(const ProducerContext& ctx) const;             // de lo hecho, lo que sigue hecho
    // Lo más parecido que se sabe hacer en esta canción (similar.h). En cada botón pone lo que haría. 'skip': lo que ya se ha propuesto.
    std::vector<Option> alike(const std::string& request, const ProducerContext& ctx, const std::vector<std::string>& skip, size_t most, float least) const;
    Reply aside(const std::string& request, const ProducerContext& ctx) const;   // qué contestaría a eso, sin haberlo dicho
    std::string chosen(const std::string& request, bool pending) const;   // lo que se ha contestado, como petición entera; "" si no es una respuesta
};

std::string presetText(const std::string& key);   // para qué se masteriza: "Spotify y YouTube"
// Con qué empezar, según lo que haya en la canción: peticiones de verdad, para la ventana.
std::vector<std::string> examples(const ProducerContext& ctx);

}  // namespace surge::lang
