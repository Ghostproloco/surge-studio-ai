#pragma once
// Controles propios dibujados con ImDrawList: iconos vectoriales
// originales, fader, potenciometro de panorama y medidor de nivel.

#include <string>

#include "imgui.h"

namespace surge::ui {

enum class Icon {
    Play, Pause, Stop, Record, ToStart, Back, Forward, Loop, Metronome, Undo, Redo,
    Save, Export, Folder, File, Plus, Mic, Wave, Spark, Search, Gear, Up, Trash, Scissors,
    Copy, Mixer, Playlist, Monitor, Warning, Check, Cross, Keys
};

void drawIcon(ImDrawList* dl, Icon icon, ImVec2 center, float size, ImU32 color);

// Boton cuadrado con icono. 'active' lo pinta resaltado; 'disabled' lo atenua
// y no responde (con 'tooltip' explicando el motivo).
bool iconButton(const char* id, Icon icon, float size, bool active = false, bool disabled = false,
                const char* tooltip = nullptr, unsigned activeColor = 0x8965FF);

// Boton de texto pequeno tipo "chip" (M, S, ...).
bool chipButton(const char* label, bool active, unsigned activeColor, ImVec2 size, const char* tooltip = nullptr);

// Fader vertical en dB (-inf..+6). Devuelve true mientras cambia.
// 'started' se pone a true en el fotograma en que empieza el arrastre.
bool faderDb(const char* id, float* db, ImVec2 size, bool* started = nullptr);
float faderPosFromDb(float db);
float faderDbFromPos(float pos);

// Potenciometro de panorama -1..1. Doble clic = centro.
bool panKnob(const char* id, float* pan, float diameter, bool* started = nullptr);

// Medidor estereo vertical con retencion de pico (valores en dBFS).
void levelMeter(ImVec2 size, float dbL, float dbR, float holdL, float holdR, bool clip);

void helpMarker(const char* text);
void pendingBadge(const char* text);  // etiqueta "pendiente" para funciones no implementadas
std::string formatDb(float db);

}  // namespace surge::ui
