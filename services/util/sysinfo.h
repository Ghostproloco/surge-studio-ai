#pragma once
// Informacion real del sistema para la barra de estado y el monitor.

#include <cstdint>
#include <string>

#include "services/util/paths.h"

namespace surge {

struct SystemInfo {
    std::string os;
    int cpuThreads = 0;
    uint64_t totalRamBytes = 0;
};

SystemInfo querySystemInfo();
// Memoria residente del proceso en bytes (0 si no esta disponible).
uint64_t processMemoryBytes();
// Memoria que el programa todavia puede pedir (0 si no se sabe). En el navegador hay un tope de 2 GB.
uint64_t freeMemoryBytes();
// "" si caben 'bytes' mas; si no, por que no, para ensenarlo. Se mira ANTES de pedir un bloque grande.
std::string memoryShortage(uint64_t bytes);
// Espacio libre en la unidad de 'path' (0 si falla).
uint64_t freeDiskBytes(const fs::path& path);
std::string formatBytes(uint64_t b);

}  // namespace surge
