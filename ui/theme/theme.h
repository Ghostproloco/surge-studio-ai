#pragma once
// Identidad visual de SURGE STUDIO AI: paleta oscura premium, tipografias
// Inter (texto) y JetBrains Mono (valores numericos), ambas SIL OFL 1.1.

#include <string>

#include "imgui.h"

namespace surge::theme {

// Paleta principal (0xRRGGBB).
constexpr unsigned kBg = 0x0B0D12;
constexpr unsigned kBg2 = 0x11141B;
constexpr unsigned kPanel = 0x171B24;
constexpr unsigned kPanelHi = 0x1D2330;
constexpr unsigned kBorder = 0x2A3140;
constexpr unsigned kText = 0xF3F5FA;
constexpr unsigned kText2 = 0x9CA5B8;
constexpr unsigned kTextOff = 0x626B7C;
constexpr unsigned kViolet = 0x8965FF;
constexpr unsigned kVioletHi = 0xA88AFF;
constexpr unsigned kBlue = 0x339DFF;
constexpr unsigned kCyan = 0x34D7EF;
constexpr unsigned kGreen = 0x3DDA92;
constexpr unsigned kRed = 0xFF455D;
constexpr unsigned kYellow = 0xF5BB4B;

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
