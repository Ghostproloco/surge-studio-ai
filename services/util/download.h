#pragma once
// Bajar un archivo por HTTPS. Solo lo usa el programa con direcciones que lleva escritas, y quien llama comprueba despues la huella de lo que llega.

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

#include "services/util/paths.h"

namespace surge {

// 'bytes': lo que tiene que ocupar. Escribe en 'to' segun llega, sin tenerlo en memoria. false con el motivo en 'error' ("Cancelado" si se ha
// cancelado) y sin dejar nada en el disco. Fuera de Windows no hace falta y siempre dice que no.
bool downloadFile(const std::string& url, const fs::path& to, uint64_t bytes, const std::function<void(double)>& onProgress,
                  const std::atomic<bool>* cancel, std::string& error);

}  // namespace surge
