#pragma once
// Utilidades de rutas y archivos.
// Todas las rutas que circulan por la aplicacion como texto van en UTF-8;
// la conversion a std::filesystem::path se hace aqui para que los nombres
// con tildes, enes o espacios funcionen igual en Windows y en Linux.

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace surge {

namespace fs = std::filesystem;

fs::path pathFromUtf8(std::string_view utf8);
std::string pathToUtf8(const fs::path& p);

// Escritura atomica: escribe en "<destino>.tmp", vacia a disco y reemplaza.
// Si algo falla, el archivo anterior queda intacto. Devuelve false y rellena
// 'error' con un mensaje comprensible.
bool writeFileAtomic(const fs::path& target, std::string_view data, std::string& error);

// Reemplaza 'target' por 'tmp' de forma atomica (MoveFileEx en Windows).
bool replaceFileAtomic(const fs::path& tmp, const fs::path& target, std::string& error);

bool readFileToString(const fs::path& p, std::string& out, std::string& error);

// Ruta relativa de 'p' respecto a 'base' en formato generico ('/'), o vacia
// si no se puede expresar.
std::string relativeGeneric(const fs::path& p, const fs::path& base);

// Devuelve una ruta que no existe todavia anadiendo " (2)", " (3)"...
fs::path uniquePath(const fs::path& desired);

// Fecha y hora local "AAAA-MM-DD_HH-MM-SS" para nombres de archivo.
std::string timestampForFilename();
// Fecha y hora ISO-8601 local para metadatos.
std::string timestampIso();

// Identificador unico (128 bits aleatorios en hexadecimal).
std::string newId();

// Formato de tiempo "m:ss.mmm".
std::string formatTime(double seconds);
// Huella rapida de un archivo (tamano y fecha): cambia si se vuelve a guardar. 0 si no se puede leer.
uint64_t fileStamp(const fs::path& file);

}  // namespace surge
