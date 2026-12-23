#pragma once
// Un Python para los motores de IA, en la carpeta de datos de SURGE. Es el paquete oficial de la Python Software Foundation en nuget.org, de una version fija y
// con su huella comprobada. No se registra en el sistema, no toca el PATH ni el Python que tenga la persona, y se borra con el ultimo motor que lo use.
// Solo en Windows: en los demas sistemas ya viene uno.

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

#include "services/util/paths.h"

namespace surge::voice {

struct PythonPackage {
    std::string version, url, sha256;
    uint64_t bytes = 0;
};
const PythonPackage& ownPythonPackage();

bool ownPythonFits();                                       // hay paquete para este sistema
fs::path ownPythonExe(const fs::path& dataRoot, const std::string& version = ownPythonPackage().version);

using Downloader = std::function<bool(const std::string& url, const fs::path& to, uint64_t bytes, const std::function<void(double)>& onProgress,
                                      const std::atomic<bool>* cancel, std::string& error)>;
// Lo baja, comprueba la huella y lo deja listo. Si se corta, no queda nada a medias. Con el ya puesto no hace nada.
bool getOwnPython(const fs::path& dataRoot, const PythonPackage& what, const Downloader& download, const std::function<void(double)>& onProgress,
                  const std::atomic<bool>* cancel, std::string& error);
// PyTorch necesita las librerias de Visual C++ de Microsoft, que no vienen con Windows ni con el: casi todos los PC las tienen ya, porque las ponen los juegos y
// otros programas. Se mira antes de bajar gigas. Se pueden instalar gratis desde su pagina; SURGE no lo hace por nadie.
enum class VisualC { Fine, Old, Missing };
VisualC visualC();
inline constexpr const char* kVisualCUrl = "https://aka.ms/vs/17/release/vc_redist.x64.exe";

// Lo borra si en 'dataRoot' ya no queda ningun motor (una carpeta con su entorno "env") que lo use.
void dropOwnPython(const fs::path& dataRoot);

}  // namespace surge::voice
