#pragma once
// El teléfono: si se maneja con el dedo, cómo se reparte la pantalla y las piezas que usan las ventanas para caber en ella. El
// teléfono entero (barras, pestañas y herramientas) lo dibuja App::drawPhone (ui/mobile/phone_shell.cpp).
#include <functional>
#include <string>
#include <vector>

#include "imgui.h"
#include "ui/components/widgets.h"
#include "ui/mobile/phone_layout.h"

namespace surge {
class App;
}

namespace surge::phone {

enum class Tab { Tracks, Mix, Create, More };
enum class Menu { None, Clip, Track, Section, Lane };  // lo que pide la tira de abajo y abre la Playlist

struct State {
    bool touch = false;  // se maneja con el dedo: todo lo que se pulsa mide 44 px
    bool on = false;     // y la pantalla es de teléfono: una cosa a la vez
    Insets in;
    bool bars = true;  // hay una canción abierta, y con ella el transporte y la barra de abajo
    Layout at;
    Tab tab = Tab::Tracks;
    std::vector<bool*> open;   // las herramientas abiertas, en el orden en que se abrieron: se ve la última
    float notice = 0;          // lo que ocupan los avisos
    bool bare = false;         // la ventana que viene es una pestaña: sin título ni ✕
    float strip = 0;           // lo que le quita por abajo la tira de lo elegido
    Menu menu = Menu::None;
    bool several = false;      // tocar un clip lo suma a los elegidos
    bool inside = false;       // tirar de un clip mueve su audio por dentro
    std::string section, point;  // la parte y el punto de automatización elegidos con el dedo
    const char* sheet = nullptr;  // la hoja que piden las barras: «##cancion» o «##tempo»
    std::function<float(const Box&, float)> tools;  // en la barra del título, a la izquierda de 'x': deshacer y, tumbado, el transporte. Devuelve dónde empieza
    bool blank = true;            // aún no hay nada en la canción
};
State& state();
inline bool on() { return state().on; }
inline bool touch() { return state().touch; }

void install();           // engancha los menús, los globos y las preguntas
void measure();           // cada fotograma: qué pantalla hay
void style(float scale);  // medidas de dedo, sobre el estilo del tema

// Una ventana a pantalla completa, con su título y su ✕ arriba. La usan ui::beginTool y ui::beginPanel.
bool begin(const char* name, bool* open, ui::Icon icon, ImGuiWindowFlags flags = 0);
// Una franja fija de la pantalla (barras y tiras). Entre begin y ImGui::End.
void beginBar(const char* name, const Box& at, unsigned color, bool scrolls = false);  // 'scrolls': y sin fondo
// Un botón de una barra: el dibujo y, debajo, su nombre. Se pulsa todo el hueco.
bool barButton(const char* id, ui::Icon icon, const char* label, ImVec2 at, ImVec2 size, bool on = false, bool disabled = false, unsigned color = 0);
// Una fila de una lista: dibujo, título y una frase. 'mark': 0 nada, 1 abre algo (›), 2 y 3, interruptor apagado y encendido.
bool row(const char* id, ui::Icon icon, unsigned color, const char* title, const char* text, int mark = 0, bool disabled = false);
// Una tarjeta grande de las de empezar.
bool card(const char* id, ui::Icon icon, unsigned color, const char* title, const char* text, ImVec2 size, bool disabled = false);
void heading(const char* text);

}  // namespace surge::phone
