#pragma once
// Identidad visual de SURGE STUDIO AI: paleta oscura premium, tipografias
// Inter (texto) y JetBrains Mono (valores numericos), ambas SIL OFL 1.1.

#include <string>
#include <vector>

#include "imgui.h"

namespace surge::theme {

// Paleta activa (0xRRGGBB). Desde la 1.4 son variables: el tema elegido (setPalette) las rellena y toda la
// interfaz las lee al dibujar. Valores iniciales = SURGE Midnight (paleta 2.0).
inline unsigned kBg = 0x090B10;       // fondo profundo
inline unsigned kBg2 = 0x10131A;      // area de trabajo
inline unsigned kPanel = 0x151923;
inline unsigned kPanelHi = 0x1B202C;  // panel elevado
inline unsigned kBorder = 0x282F3E;
inline unsigned kBorderHi = 0x414B60; // borde activo
inline unsigned kText = 0xF3F6FC;
inline unsigned kText2 = 0xA3ACC0;
inline unsigned kTextOff = 0x79849C;
inline unsigned kViolet = 0x8A63FF;   // acento (violeta SURGE salvo que se elija otro)
inline unsigned kVioletHi = 0xA78BFF;
inline unsigned kBlue = 0x3E94FF;
inline unsigned kCyan = 0x32D8E9;
inline unsigned kGreen = 0x34D995;
inline unsigned kRed = 0xFF4664;
inline unsigned kYellow = 0xF5B950;   // ambar
inline unsigned kPink = 0xEA69B0;     // rosa vocal

struct Palette {
    const char* key;
    const char* name;
    bool light;
    unsigned bg, bg2, panel, panelHi, border, borderHi, text, text2, textOff;
    unsigned accent, accentHi, blue, cyan, green, red, yellow, pink;
};
// Temas disponibles: midnight, carbon, violet, ocean, light, contrast.
const std::vector<Palette>& palettes();
// Colores de acento que se pueden elegir ("" = el del tema).
struct Accent {
    const char* key;
    const char* name;
    unsigned color;
};
const std::vector<Accent>& accents();
// Aplica un tema. 'contrast' 0..1 acerca los textos secundarios y los bordes al texto principal.
// Devuelve la clave aplicada (la de midnight si 'key' no existe).
std::string setPalette(const std::string& key, const std::string& accentKey, float contrast);
const Palette& currentPalette();
// Fondo de los visores (reloj del transporte) y texto sobre el color de acento.
unsigned displayBg();
unsigned textOnAccent();

ImU32 col(unsigned rgb, float alpha = 1.0f);
ImVec4 vec(unsigned rgb, float alpha = 1.0f);
// Mezcla lineal entre dos colores RGB.
unsigned mix(unsigned a, unsigned b, float t);

struct Fonts {
    ImFont* regular = nullptr;
    ImFont* semibold = nullptr;
    ImFont* title = nullptr;    // semibold grande (pantalla de inicio)
    ImFont* mono = nullptr;     // numeros del transporte y medidores
    ImFont* monoLarge = nullptr;
};

Fonts& fonts();

// Carga las fuentes desde 'assetsDir/fonts' con el tamano escalado.
// Si faltan los archivos usa la fuente interna de Dear ImGui.
void loadFonts(const std::string& assetsDir, float scale);
void applyStyle(float scale);

}  // namespace surge::theme
