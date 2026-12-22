#pragma once
// Unir varios clips de una pista en un solo audio con lo que suena de ellos: ganancia, fundidos, cruces, afinacion,
// estirado. Sin nada de la pista (volumen, panorama, efectos), que sigue actuando igual sobre el clip nuevo: la cancion
// suena como antes.

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "engine/audio/audio_buffer.h"
#include "engine/rendering/render_graph.h"
#include "engine/timeline/project.h"

namespace surge::join {

struct Part {
    std::string trackId, name;
    std::vector<Clip> clips;  // como estaban al prepararlo
    int64_t start = 0, end = 0;
    bool mono = true;  // todas sus fuentes son mono: el resultado tambien
    std::shared_ptr<const RenderGraph> graph;
    bool empty() const { return clips.empty(); }
};

// Una parte por pista con clips de audio entre 'ids'. Si no se puede, ninguna, y 'problem' dice por que (un audio que
// todavia se calcula, u otro clip en medio, que quedaria tapado). En el hilo de interfaz: lee el proyecto y los medios.
//
// La mezcla queda identica, salvo una cosa: si se unen clips mono con clips estereo en una pista con el panorama movido,
// los mono pasan de la ley mono a la de balance (hasta 1,8 dB de diferencia en un lado con el panorama a un tercio).
std::vector<Part> prepare(const Project& p, const MediaPool& pool, const std::vector<std::string>& ids, std::string& problem);
// El audio de una parte. En cualquier hilo.
std::shared_ptr<AudioBuffer> render(const Part& part);

// Pone el clip nuevo en el sitio de los suyos y devuelve su id. Vacio si alguno ha cambiado desde prepare().
std::string replace(Project& p, const Part& part, const MediaItem& media);

}  // namespace surge::join
