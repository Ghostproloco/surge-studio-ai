#pragma once
// Exportacion a MP3 con LAME (fase 10).
//
// LAME (LGPL 2) no se enlaza con el programa: se carga en tiempo de ejecucion como
// biblioteca aparte (libmp3lame-0.dll junto al .exe en Windows; libmp3lame.so.0 en Linux;
// lame.js y lame.wasm junto a la pagina en la web), asi se puede sustituir por otra version,
// como pide la LGPL. Si no esta, el MP3 se desactiva y la app dice por que.

#include <string>

#include "engine/audio/audio_buffer.h"
#include "services/export/audio_sink.h"
#include "services/util/paths.h"

namespace surge {

struct Mp3Options {
    int bitrateKbps = 320;  // CBR
    bool vbr = false;       // VBR (calidad 'vbrQuality')
    int vbrQuality = 0;     // 0 = la mejor (V0)
    std::string title;      // etiqueta ID3 (vacio = sin titulo)
};

// Carpeta del programa (donde va la biblioteca en Windows). Llamar antes del primer uso.
void mp3SetSearchDir(const std::string& dirUtf8);
// true si se pudo cargar LAME. 'why' explica el motivo si no. En la web la primera vez dice que no: se esta bajando.
bool mp3Available(std::string* why = nullptr);
// "LAME 3.100" o vacio.
std::string mp3EncoderVersion();
// Frecuencia con la que se escribira el MP3 (32/44,1/48 kHz; las demas se convierten a 44,1 o 48 kHz).
int mp3OutputRate(int inputRate);

bool writeMp3(const fs::path& path, const AudioBuffer& buf, const Mp3Options& opt, std::string& error);
// Lo mismo por trozos. nullptr si no se puede.
std::unique_ptr<AudioSink> openMp3(const fs::path& path, const AudioShape& shape, const Mp3Options& opt, std::string& error);

}  // namespace surge
