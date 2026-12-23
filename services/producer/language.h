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
    enum class Kind : int { Other, Volume, Send, Tone, Fx, NoFx, Pan, Mute, Chain, Section, Tempo, Master, Compose, Music, Pitch, Heard };   // Heard: se preguntó algo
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
    bool extends = false;             // sigue la propuesta que había («y baja el beat») o la corrige: la sustituye entera
    bool instead = false;             // se ha pedido otra cosa y falta un dato: lo propuesto se queda sin hacer, y un «sí» es para esto
    // Se puede hacer sin preguntar. Con una palabra sin explicar, una corrección a ojo o algo a medias, no.
    bool sure = true;
};

class Talk {
public:
    // 'pending': hay una propuesta a la espera de respuesta. «sí» la hace, «no» la descarta y «un poco más» la cambia.
    Reply say(const std::string& request, const ProducerContext& ctx, bool pending = false);
    void done();      // lo último propuesto se ha hecho
    void dropped();   // no se ha hecho: «un poco más» ya no habla de ello
    void forget() { *this = {}; }
    std::vector<Option> next() const;   // cómo seguir con lo último: «un poco más», «otra»

private:
    friend class Reader;
    std::vector<Act> last_, proposed_;
    std::vector<ProducerStep> steps_;                          // los pasos de lo propuesto
    std::vector<std::pair<std::string, std::string>> story_;   // lo que se ha hecho: pista y frase, para «¿qué le has hecho a la voz?»
    // De lo último que se preguntó: sus botones («sí», «la segunda»), la petición con un hueco para la pista («la guitarra»), de qué pistas y de qué iba.
    std::vector<Option> offered_;
    std::string blank_, topic_;
    std::vector<std::string> asked_;
    bool question_ = false;                                                // y si era una pregunta, o solo botones debajo de una explicación
    std::optional<Act> heard_;                                             // lo último que se preguntó de la canción, para «arréglalo»
    std::string chosen(const std::string& request, bool pending) const;   // lo que se ha contestado, como petición entera; "" si no es una respuesta
};

std::string presetText(const std::string& key);   // para qué se masteriza: "Spotify y YouTube"
// Con qué empezar, según lo que haya en la canción: peticiones de verdad, para la ventana.
std::vector<std::string> examples(const ProducerContext& ctx);

}  // namespace surge::lang
