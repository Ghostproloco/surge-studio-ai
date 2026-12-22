#pragma once
// Un proyecto entero en un solo ZIP, la cancion y sus audios, para llevarselo a otro ordenador o guardar una copia aparte.

#include <atomic>
#include <string>
#include <vector>

#include "engine/timeline/project.h"
#include "services/util/paths.h"
#include "services/util/zip_reader.h"

namespace surge {

struct Packed {
    bool ok = false;
    std::string error;
    uint64_t bytes = 0;
    std::vector<std::string> missing;  // audios de la cancion que no se han encontrado y no van dentro
};

// No cambia nada del proyecto. En el ZIP no queda ninguna ruta de este ordenador.
Packed packProject(const Project& p, const MediaPool& pool, const fs::path& zip, const std::atomic<bool>* cancel = nullptr,
                   std::atomic<double>* progress = nullptr);

// La entrada .surge de la cancion si el ZIP es de un proyecto; nullptr si no lo es.
const ZipEntry* projectInZip(const std::vector<ZipEntry>& entries);

// Crea la carpeta del proyecto en 'parentDir' y saca ahi todo. Devuelve su archivo .surge, o vacio con el motivo en 'error'.
fs::path unpackProject(const fs::path& zip, const fs::path& parentDir, std::string& error, const std::atomic<bool>* cancel = nullptr,
                       std::atomic<double>* progress = nullptr);

}  // namespace surge
