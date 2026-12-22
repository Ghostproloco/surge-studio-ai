#pragma once
// Archivos MIDI estandar (SMF, .mid): lectura de formatos 0 y 1 y escritura en formato 1.
// Implementacion propia segun la especificacion publica "Standard MIDI Files 1.0".
//
// Solo se conservan las notas (con canal, velocidad y letra), los nombres de pista, el tempo y
// el compas. Controladores, inflexion de tono y sysex se leen y se descartan.

#include <cstdint>
#include <string>
#include <vector>

#include "engine/timeline/project.h"

namespace surge::smf {

struct Note {
    int64_t tick = 0;
    int64_t lenTicks = 0;
    int pitch = 60;
    int velocity = 100;
    int channel = 0;  // 0..15 (9 = percusion General MIDI)
    std::string text{};  // silaba que se canta (evento de letra FF 05, en UTF-8)
};

struct Track {
    std::string name;
    std::vector<Note> notes;  // ordenadas por inicio
};

struct Tempo {
    int64_t tick = 0;
    double bpm = 120.0;
};

struct File {
    int format = 1;
    int ppq = 960;  // pulsos por negra
    int tsNum = 4, tsDen = 4;
    std::vector<Tempo> tempos;  // ordenados; vacio = 120
    std::vector<Track> tracks;
    double firstBpm() const { return tempos.empty() ? 120.0 : tempos.front().bpm; }
};

bool read(const std::vector<uint8_t>& data, File& out, std::string& error);
bool readFile(const std::string& pathUtf8, File& out, std::string& error);
std::vector<uint8_t> write(const File& f);
bool writeFile(const std::string& pathUtf8, const File& f, std::string& error);

// ---- Conversion con el proyecto ----
// Importa: una pista de instrumento (SURGE Synth) por cada pista y canal con notas, con un
// clip que empieza en el compas de la primera nota a partir de 'at'. Las posiciones se pasan
// por pulsos (negras) al tempo del proyecto: la musica queda en su sitio de la rejilla aunque
// el archivo tenga otro tempo (los cambios de tempo del archivo no se reproducen).
// Devuelve los ids de las pistas creadas.
std::vector<std::string> importToProject(const File& f, Project& p, int64_t at, const std::string& baseName);
// Exporta las notas que suenan de los clips MIDI (no silenciados) de las pistas de
// instrumento indicadas (vacio = todas), al tempo y compas del proyecto. Una pista SMF por
// pista del proyecto; la pista 0 lleva el tempo.
File exportFromProject(const Project& p, const std::vector<std::string>& trackIds = {});
// Igual pero solo con un clip (posiciones desde el inicio del clip).
File exportClip(const Project& p, const std::string& clipId);

}  // namespace surge::smf
