#pragma once
// Buscador de ordenes (Ctrl+K). Sin ImGui, para poder probarlo.
//  - Se busca por palabras, en cualquier orden, sin tildes y sin terminarlas: "anadir ef", "pista volum".
//  - Lo ultimo puede ser el valor: "volumen de pista -3" es track.set_volume con -3.
//  - El identificador tambien vale: "track.set_volume -3".
#include <string>
#include <vector>

namespace surge::ui {

struct CommandText {
    std::string name;     // identificador estable, p. ej. "track.create"
    std::string label;    // lo que hace, en espanol
    std::string argHint;  // vacio si no admite valor
};

struct CommandHit {
    int index = 0;      // posicion en la lista original
    std::string value;  // valor escrito detras ("" si no hay)
    int score = 0;
};

// 'recent': identificadores usados hace poco, el ultimo primero (van delante si no se ha escrito nada).
std::vector<CommandHit> searchCommands(const std::string& query, const std::vector<CommandText>& all,
                                       const std::vector<std::string>& recent = {});

// Valores que se pueden elegir de una lista: "eq|reverb|delay" -> tres. Vacio si el valor es libre.
std::vector<std::string> commandOptions(const std::string& argHint);

// Otras palabras con las que se busca lo mismo: «cortar» un clip es dividirlo, y lo del «micrófono» esta en los ajustes de audio.
const char* commandAlso(const std::string& name);

// Tecla que hace lo mismo, o "" si no hay.
const char* commandShortcut(const std::string& name);

}  // namespace surge::ui
