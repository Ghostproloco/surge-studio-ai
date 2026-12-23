#pragma once
// Listado de carpetas para el navegador de archivos. Solo recorre las
// carpetas que el usuario abre; nunca indexa el disco entero.

#include <cstdint>
#include <string>
#include <vector>

#include "services/util/paths.h"

namespace surge {

struct DirEntry {
    std::string name;   // UTF-8
    std::string path;   // UTF-8 absoluta
    bool isDir = false;
    uint64_t size = 0;
    std::string from;   // de findAudio(): la canción a la que pertenece
};

// Carpetas primero, luego archivos de audio compatibles; orden alfabetico
// sin distinguir mayusculas. Omite archivos ocultos.
std::vector<DirEntry> listAudioDirectory(const fs::path& dir, std::string& error);

// Todos los audios de 'root', los últimos primero: lo grabado, lo importado y lo exportado, con la canción de la que son. Lo que calcula el
// programa (afinado, limpiado, estirado) no sale. En el navegador, donde no hay carpetas que enseñar.
std::vector<DirEntry> findAudio(const fs::path& root, size_t most = 400);

// Raices sugeridas: carpeta personal, Musica, Escritorio, unidades (Windows).
std::vector<DirEntry> suggestedRoots();

}  // namespace surge
