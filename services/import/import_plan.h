#pragma once
// Que hay en lo que se ha soltado en el programa (archivos, carpetas, ZIP) y como conviene ponerlo en la cancion: orden,
// nombre y tipo de cada pista, tempo y tonalidad escritos en el nombre. Sin interfaz ni audio.

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "engine/timeline/project.h"
#include "services/util/zip_reader.h"

namespace surge::import {

enum class Kind {
    Audio,    // lo lee el programa: WAV, AIFF, FLAC, MP3
    Convert,  // audio o video que antes hay que pasar a WAV: M4A, OGG, OPUS, MP4...
    Midi,
    Lyrics,   // .lrc, .txt
    Project,  // .surge
    Zip,
    Unknown
};
Kind kindOf(const std::string& fileName);
Kind kindInside(const std::string& utf8Path);  // por como empieza el archivo: para los que vienen sin extension

// Un Mac escribe «Canción» como una o y un acento sueltos. Junto, que es como se ve bien y como se compara.
std::string composed(const std::string& utf8);
bool sameName(const std::string& a, const std::string& b);  // el mismo archivo, sin mirar mayusculas, tildes ni carpetas

// Un .txt que venia con los audios: ¿es una letra o un LEEME, una licencia, unos creditos?
bool looksLikeLyrics(const std::string& fileName, const std::string& text);

struct Found {
    std::string path;  // en disco, UTF-8; si viene de un ZIP, la del ZIP
    std::string name;  // nombre del archivo, sin carpeta
    std::string from;  // carpeta o ZIP soltado del que sale; vacio si se solto suelto
    Kind kind = Kind::Unknown;
    uint64_t bytes = 0;
    bool zipped = false;
    ZipEntry entry;    // solo si zipped
};

struct Scan {
    std::vector<Found> files;           // en orden natural dentro de cada carpeta ("2" antes que "10"), sin repetir
    std::string project;                // un proyecto de SURGE (o su carpeta, o su ZIP): se abre, y 'files' son los audios que venian con el
    int skipped = 0;                    // archivos de otro tipo
    std::vector<std::string> problems;  // lo que no se ha podido leer, en frases
};
constexpr size_t kMaxFiles = 500;
Scan scan(const std::vector<std::string>& utf8Paths, const std::atomic<bool>* cancel = nullptr);

bool naturalLess(const std::string& a, const std::string& b);

// Tipo de pista por las palabras del nombre: "Vox_Dbl_L.wav" -> Dobles.
TrackRole roleFor(const std::string& fileName);

// El titulo (sin extension) dice que es la voz sola, sin instrumental: "Tema (acapella)", "vocals only", "Tema - Voz". Con "instrumental" o "sin voz", no.
bool voiceAlone(const std::string& title);

// Nombres de pista para un grupo de archivos: sin numero de orden, sin el tempo y sin lo que se repite en todos.
// {"01_MiCancion_Voz_100bpm.wav", "02_MiCancion_Bajo_100bpm.wav"} -> {"Voz", "Bajo"}
std::vector<std::string> trackNames(const std::vector<std::string>& fileNames);

// "Loop 95 BPM.wav" -> 95; 0 si no lo dice. Con el tempo medido, un numero suelto tambien vale si es ese mismo ritmo
// ("Beat 140.wav" que mide 70 o 140).
double tempoInName(const std::string& fileName, double measured = 0);
bool keyInName(const std::string& fileName, int& key, bool& minor);  // "Guitar_F#m_90bpm.wav" -> 6, true

// Pistas de una misma cancion: casi todas duran lo mismo (segundos; <= 0 = sin medir).
bool sameLength(const std::vector<double>& seconds);

}  // namespace surge::import
