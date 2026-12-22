#pragma once
// Luces y respuesta al clic de toda la interfaz, enganchadas una sola vez.
//  App::rebuildFonts -> addSprites / Build / bakeSprites      App::init -> install
//  App::frame        -> beginFrame ... endFrame (lo ultimo)   main.cpp  -> decorate(ImGui::GetDrawData())
#include "imgui.h"
#include "ui/fx/light.h"

namespace surge::fx {

struct FxConfig {
    int click = 2;        // 0 nada, 1 discreto (onda y brillo), 2 completo (con chispas)
    bool windows = true;  // apertura animada de ventanas y menus
    bool touch = false;   // el puntero es un dedo: sin brillo al pasar
};

struct Stats {
    int items = 0, anims = 0, sparks = 0, vtx = 0;
    float us = 0;  // tiempo propio en este fotograma
};

// Cuantos fotogramas hacen falta: ninguno, 30 por segundo (luz de ambiente) o los de la pantalla.
enum class Need { Rest = 0, Ambient = 1, Smooth = 2 };

LightEngine& light();
FxConfig& config();
const Stats& stats();

void addSprites(ImFontAtlas* atlas);   // antes de construir el atlas de letras
void bakeSprites(ImFontAtlas* atlas);  // justo despues de Build()

void install();
bool systemReducedMotion();  // el sistema (Windows o el navegador) pide menos movimiento
void beginFrame(const LightInput& in, float uiScale);
void endFrame();
void decorate(ImDrawData* data);  // tras ImGui::Render(): sombras y borde de luz, cada uno en su capa
Need need();

// Formas con luz.
void nextIsField();             // el proximo control es un campo o un deslizador: anillo al usarlo, sin onda
void additive(ImDrawList* dl);  // suma de luz (en el tema claro no hace nada)
void normal(ImDrawList* dl);
void glow(ImDrawList* dl, ImVec2 a, ImVec2 b, float radius, ImU32 color, float rounding = -1);  // halo exterior (-1: 6 px)
void glowDot(ImDrawList* dl, ImVec2 c, float radius, ImU32 color);
void rgbBorder(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, float thickness, float glowIn, float glowOut, float alpha);
void gradientV(ImDrawList* dl, ImVec2 a, ImVec2 b, unsigned top, unsigned bottom, float rounding, float alpha = 1.0f);

// Dibujos propios dentro de un lienzo (clips, notas, almohadillas): misma respuesta que un boton.
void item(ImDrawList* dl, ImGuiID id, ImVec2 a, ImVec2 b, float rounding, unsigned color, bool hovered, bool clicked);
void tintItem(unsigned color);  // color de la luz del ultimo control (p. ej. verde en Play, rojo en Grabar)
float hoverOf(ImGuiID id);      // 0..1, con transicion
float pressOf(ImGuiID id);

}  // namespace surge::fx
