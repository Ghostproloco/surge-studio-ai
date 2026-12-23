#pragma once
// SURGE PRODUCER · Lo más parecido que ya sabe hacer.
//
// Cuando una petición no se entiende, o solo se ha reconocido de qué pista habla, se buscan las que más se le parecen entre unas dos mil que se sabe
// hacer (known_phrases.inc) y se ofrecen con botones. Todo aquí dentro, sin red. Se comparan palabras y trozos de palabra, así que aguanta faltas y
// maneras de hablar que no se conocen: «esa guitarra me ta dando dolor de cabeza» se parece a «la guitarra me molesta».
#include <string>
#include <vector>

namespace surge::lang {

struct Similar {
    std::string phrase;   // ya con las pistas y las partes que se han nombrado en la petición
    float score = 0;      // 0..1
};
// De más a menos parecida. No sabe nada de la canción: quien llama comprueba que ahí se pueda hacer.
std::vector<Similar> similar(const std::string& request, size_t most = 16);

}  // namespace surge::lang
