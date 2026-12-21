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
};

// Carpetas primero, luego archivos de audio compatibles; orden alfabetico
// sin distinguir mayusculas. Omite archivos ocultos.
std::vector<DirEntry> listAudioDirectory(const fs::path& dir, std::string& error);

// Raices sugeridas: carpeta personal, Musica, Escritorio, unidades (Windows).
std::vector<DirEntry> suggestedRoots();

}  // namespace surge
