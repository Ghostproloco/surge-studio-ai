#pragma once
// Lo que se exporta de una cancion y lo que le falta para sonar entera. Un clip sin su audio no da error: suena en silencio, y asi saldria al exportar.

#include <string>
#include <vector>

#include "engine/timeline/project.h"

namespace surge {

struct Unready {
    std::vector<std::string> coming;  // se estan cargando o calculando
    std::vector<std::string> gone;    // no se encuentran
    bool empty() const { return coming.empty() && gone.empty(); }
};

// Entre dos puntos, y solo lo que suena: ni pistas ni clips en silencio.
Unready unready(const Project& p, const MediaPool& pool, int64_t start, int64_t end);

// La mezcla de antes de masterizar: sin los efectos ni el volumen del master.
Project withoutMaster(Project p);
// La cancion con una sola pista (o uno solo de sus clips) y las que le hacen falta aunque no suenen: las que mueven un sidechain.
Project onlyTrack(Project p, const std::string& trackId, const std::string& clipId = {});
// Hay un bus que responde a lo que pasa por el: un compresor, una saturacion. Para que una pista suelta le deba lo mismo que en la mezcla, su grafo lleva
// al lado el de la cancion entera (RenderGraph::whole), y asi las pistas sumadas dan la mezcla.
bool busesReact(const Project& p);

}  // namespace surge
