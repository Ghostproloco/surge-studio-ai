#pragma once
// El dedo y la interfaz. Los controles dicen aquí cómo se tocan, y lo que saca ui/mobile/touch de los dedos se convierte en lo que
// entiende Dear ImGui: el ratón, desplazar la ventana que haya debajo o mover un lienzo.
#include <vector>

#include "imgui.h"
#include "ui/mobile/touch.h"

union SDL_Event;
struct SDL_Window;

namespace surge::finger {

using touch::Under;

// ---- Lo dicen los controles, en cada fotograma ----
// Ese trozo de la ventana que se está dibujando se toca así. 'from': de dónde se coge (el tirador de un deslizador): se mueve lo
// que se mueve el dedo, y no salta hasta él.
void area(ImVec2 a, ImVec2 b, Under how, ImGuiID id = 0, const ImVec2* from = nullptr);
void item(Under how, const ImVec2* from = nullptr);  // el último control
void field();                                        // lo avisa ImGui: un campo, un número que se arrastra o un deslizador
void showField();                                    // ha salido el teclado: el campo en el que se escribe tiene que quedar a la vista

// ---- Lo que hace el dedo, para los lienzos ----
struct Move {
    float dx = 0, dy = 0, zoom = 1, x = 0, y = 0;  // desplazar, y acercar alrededor de (x, y)
    bool any() const { return dx != 0 || dy != 0 || zoom != 1; }
};
Move canvas(ImGuiID id);                           // lo de este fotograma, si el dedo se apoyó en ese lienzo
bool held();                                       // lo que se está cogiendo viene de mantener pulsado
bool down();                                       // hay un dedo apoyado que aún no se sabe qué quiere
const std::vector<touch::Key>& keys(ImGuiID id);   // los dedos que hay sobre esas teclas

// ---- La entrada (apps/desktop/main.cpp) ----
void feed(const SDL_Event& ev, SDL_Window* window);
void lost();   // el sistema se queda con los dedos: una llamada, un gesto suyo
void ignore(float y0, float y1, double seconds);  // esa franja acaba de moverse sola: lo que se toque ahora iba para otra cosa
void step();   // antes de cada fotograma
bool idle();

}  // namespace surge::finger
