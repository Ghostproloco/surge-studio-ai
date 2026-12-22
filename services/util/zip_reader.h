#pragma once
// Leer archivos ZIP: la lista de lo que hay dentro y sacar un archivo a disco. Codigo propio, sin dependencias.
// Admite ZIP64 (mas de 4 GB), sin comprimir y DEFLATE; comprueba el CRC. Con contrasena no.

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "services/util/paths.h"

namespace surge {

struct ZipEntry {
    std::string name;  // ruta dentro del ZIP, UTF-8, con '/'
    uint64_t size = 0, packed = 0, offset = 0;
    uint32_t crc = 0;
    uint16_t method = 0;  // 0 sin comprimir, 8 DEFLATE
    bool directory = false, encrypted = false;
};

// Falso con el motivo en 'error' si no es un ZIP o esta danado.
bool zipList(const fs::path& zip, std::vector<ZipEntry>& out, std::string& error);

// Escribe la entrada en 'dest' (que no debe existir). Si algo falla o se cancela, no deja nada a medias.
bool zipExtract(const fs::path& zip, const ZipEntry& entry, const fs::path& dest, std::string& error,
                const std::atomic<bool>* cancel = nullptr, std::atomic<uint64_t>* written = nullptr);

}  // namespace surge
