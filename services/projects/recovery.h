#pragma once
// La copia automatica de lo que aun no se ha guardado, y la toma que se este grabando. Viven en su propia carpeta, nunca encima
// del proyecto, y la copia solo sirve mientras sea mas nueva que el.

#include <cstdint>
#include <ctime>
#include <string>
#include <vector>

#include "services/util/file_lock.h"
#include "services/util/paths.h"

namespace surge::recovery {

// Donde escribe esta ventana del programa: "Recovery" o, si ya la usa otra, "Recovery-2"... Lo que dejo la que no se cerro bien se
// aparta nada mas empezar en 'pending', y de ahi no se mueve hasta que la persona conteste: ni la copia automatica de otra cancion
// ni cerrar el programa lo pueden pisar.
class Desk {
public:
    void open(const fs::path& config);
    const fs::path& dir() const { return dir_; }
    fs::path pending() const { return dir_ / "pendiente"; }

private:
    fs::path dir_;
    FileLock lock_;
};
void setAside(const fs::path& from, const fs::path& to);

struct Copy {
    bool ok = false;
    std::string file;       // la copia (.surge), UTF-8
    std::string project;    // el proyecto del que salio; vacio si nunca se guardo o ya no esta
    std::string name;       // como se llama la cancion
    std::time_t made = 0;   // cuando se hizo la copia
    std::time_t saved = 0;  // cuando se guardo el proyecto por ultima vez (0 = nunca)
    bool away = false;      // su carpeta no esta ahora: un disco sin conectar
};

bool write(const fs::path& dir, const std::string& surge, const std::string& project, const std::string& name, std::string& error);

// La copia que hay que ofrecer. Si el proyecto se guardo despues, ya no pinta nada: se quita.
Copy find(const fs::path& dir);

void clear(const fs::path& dir, bool recording = false);  // la copia y la nota de la toma; grabando, la nota se queda
void discard(const fs::path& dir);  // no la quiere: se aparta con su fecha (se quedan las 10 ultimas)

// Donde va una toma. Se apunta al empezar a grabarla, por si el programa o el navegador se cierran antes de acabar: el audio ya
// esta en su WAV, y con esto vuelve a su sitio.
struct Take {
    struct Lane {
        std::string track, name, file;  // pista (id y nombre) y WAV, UTF-8
        double seconds = 0;             // al leerla: lo que se llego a grabar
    };
    std::vector<Lane> lanes;
    std::string project, song;  // archivo del proyecto (vacio si no se habia guardado) y nombre de la cancion
    int sampleRate = 48000;
    int64_t start = -1;         // donde empezo
    int64_t latency = 0;        // compensacion aplicada, en muestras
    bool loop = false, punch = false;
    int64_t loopStart = 0, loopEnd = 0, punchIn = 0, punchOut = 0;  // pinchazo: solo cambia [punchIn, punchOut)
    std::time_t made = 0;       // al leerla: la ultima vez que se escribio
    bool away = false;          // al leerla: falta la carpeta de algun WAV (un disco sin conectar); su nota no se toca
};
bool writeTake(const fs::path& dir, const Take& t, std::string& error);
Take findTake(const fs::path& dir);  // sin pistas si no hay nada que recuperar; los WAV pueden ir con la ruta desde 'dir'
void clearTake(const fs::path& dir);

std::time_t dateOf(const fs::path& file);  // cuando se escribio; 0 si no esta

// "hoy a las 18:04", "ayer a las 9:12", "el 21/12 a las 18:04".
std::string when(std::time_t t, std::time_t now = 0);

}  // namespace surge::recovery
