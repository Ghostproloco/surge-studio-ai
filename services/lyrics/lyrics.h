#pragma once
// Letras (fase 8): lectura y escritura de .lrc y texto plano, y linea que toca en cada
// momento. Sin interfaz.

#include <cstdint>
#include <string>
#include <vector>

#include "engine/timeline/project.h"

namespace surge::lyrics {

// Lee una letra en formato LRC ("[mm:ss.xx] texto", varias marcas por linea, [offset:ms])
// o texto plano (lineas sin tiempo). Ignora las etiquetas de datos ([ar:], [ti:], ...).
// Si todas las lineas tienen tiempo se ordenan por tiempo. 'title' recibe [ti:] si existe.
std::vector<LyricLine> parse(const std::string& text, int sampleRate, std::string* title = nullptr);

// "[mm:ss.xx]" (centesimas; minutos sin limite).
std::string formatTime(int64_t samples, int sampleRate);
// LRC: las lineas con tiempo llevan su marca; las demas van como texto.
std::string toLrc(const std::vector<LyricLine>& lines, int sampleRate, const std::string& title = "");
// Solo el texto, una linea por linea.
std::string toText(const std::vector<LyricLine>& lines);

// Linea que suena en 'pos': la ultima con tiempo <= pos (en el orden de la letra). -1 si
// ninguna ha empezado.
int lineAt(const std::vector<LyricLine>& lines, int64_t pos);
// Siguiente linea con texto a partir de 'from' (incluida). -1 si no hay.
int nextWithText(const std::vector<LyricLine>& lines, int from);

}  // namespace surge::lyrics
