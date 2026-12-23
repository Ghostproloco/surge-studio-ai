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

bool opensWindow(const std::string& name);   // esa orden solo abre una ventana

// 'recent': identificadores usados hace poco, el ultimo primero (van delante si no se ha escrito nada).
std::vector<CommandHit> searchCommands(const std::string& query, const std::vector<CommandText>& all,
                                       const std::vector<std::string>& recent = {});

// Valores que se pueden elegir de una lista: "eq|reverb|delay" -> tres. Vacio si el valor es libre.
std::vector<std::string> commandOptions(const std::string& argHint);

// Sin valor tambien se hace. Lo dice la pista ("[veces]", "dB, opcional") o la propia orden ("por defecto streaming", "umbral opcional").
bool valueOptional(const CommandText& c);
// El que se usa si no se escribe ninguno: "streaming", "-10". Vacio si la orden no lo dice.
std::string defaultValue(const CommandText& c);

// Lo que se puede elegir cuando a una orden le falta el valor. La primera fila es la que hace Intro; sin filas, el valor hace falta.
struct CommandValue {
    std::string text, note, line;  // lo que se lee, lo que va en gris y lo que se ejecuta
};
std::vector<CommandValue> commandValues(const CommandText& c, const std::string& typed);

// Otras palabras con las que se busca lo mismo: «cortar» un clip es dividirlo, y lo del «micrófono» esta en los ajustes de audio.
const char* commandAlso(const std::string& name);

// Tecla que hace lo mismo, o "" si no hay.
const char* commandShortcut(const std::string& name);

}  // namespace surge::ui
