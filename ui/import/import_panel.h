#pragma once
// Importar: lo que se suelta en el programa, se elige en el selector o se trae de otra ventana. Un archivo suelto va
// directo a la cancion y despues se mira su tempo; varios, una carpeta o un ZIP abren la ventana «Importar» con la lista,
// lo que se ha medido de cada uno y como colocarlos. Todo entra en un solo paso de deshacer y los originales no se tocan.

#include <cstdint>
#include <string>
#include <vector>

namespace surge {

class App;

namespace importui {

// 'trackId' vacio = pistas nuevas; 'at' < 0 = donde esta el cursor; 'dropped' = 'at' es donde se han soltado.
void start(App& app, const std::vector<std::string>& paths, const std::string& trackId, int64_t at, bool dropped = false);
void tick(App& app);    // cada fotograma: abre los que esperan y mide
void window(App& app);  // cada fotograma, con proyecto o sin el
bool open();            // la ventana esta a la vista
void reset();           // se cierra el proyecto: lo que este a medias se descarta
void dropArrivals(const std::vector<std::string>& paths);  // lo ha traido la pagina y ya no lo quiere nadie

}  // namespace importui
}  // namespace surge
