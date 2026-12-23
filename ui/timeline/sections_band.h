#pragma once
// Banda de partes de la cancion (intro, verso, estribillo...) encima de la regla de la Playlist. Cada marcador del
// proyecto empieza una parte que llega hasta el siguiente. Una parte se mueve, se duplica o se borra con todo lo que
// tiene dentro, en todas las pistas (engine/timeline/edit_time.h).

#include <cstdint>
#include <string>
#include <vector>

#include "imgui.h"

namespace surge {

class App;
struct Project;

namespace sections {

struct Block {
    std::string id, name;
    int64_t from = 0, to = 0;
    unsigned color = 0;
};
std::vector<Block> list(const Project& p);  // en orden

struct View {
    float headX = 0, laneX0 = 0, laneX1 = 0;  // la cabecera y el carril
    float y0 = 0, y1 = 0;                     // la banda
    float bottom = 0;                         // hasta donde bajan las lineas de separacion
    double viewStart = 0, spp = 1;
    bool hovered = false;                     // el raton esta sobre la Playlist
};
// Dibuja la banda y atiende el raton encima de ella.
void draw(App& app, ImDrawList* dl, const View& v);

// Empieza una parte en 'pos' con ese nombre ("Verso" pasa a ser "Verso 2" si ya hay uno). Si ahi ya empezaba otra, le
// cambia el nombre.
void create(App& app, int64_t pos, const std::string& name);
// Pregunta el nombre de una parte nueva en 'pos'. La Playlist tiene que estar a la vista.
void ask(App& app, int64_t pos);

}  // namespace sections
}  // namespace surge
