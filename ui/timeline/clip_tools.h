#pragma once
// Herramientas de los clips elegidos: duracion, tono, sentido, tempo, repetir, normalizar y unir en uno solo. Las usan
// el menu del clip, el inspector, los comandos y la Playlist (al tirar de un borde). Todas se deshacen.

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "dsp/analysis/tempo_key.h"
#include "engine/timeline/clip_grid.h"
#include "engine/timeline/clip_stretch.h"

namespace surge {

class App;
struct MediaItem;

namespace clips {

// Aplica 'set' a cada clip elegido (parte de sus ajustes de ahora; un clip MIDI parte de cero). Devuelve cuantos cambian.
int change(App& app, const std::string& label, const std::function<void(edit::StretchSettings&, bool midi)>& set);
// Como quedarian los elegidos si todo durase 'factor' veces lo de ahora sin mover lo que esta en 'anchor'. 'factor'
// vuelve con lo que de verdad se puede.
std::map<std::string, Clip> stretched(const App& app, double& factor, int64_t anchor);
void resize(App& app, double factor, int64_t anchor);  // y asi se quedan

// Estira los audios elegidos para que vayan al tempo de la cancion. 'bpm': el del audio; 0 = se mide.
void fitTempo(App& app, double bpm = 0);
void fitTempo(App& app, const std::vector<std::string>& ids, double bpm = 0);
// Al reves: la cancion coge el tempo del clip elegido, y el primer tiempo del clip cae en un compas.
void adoptTempo(App& app);
// Igual con un clip concreto y, si se da, tambien su tonalidad ("Am"). 'alone': lo ha decidido el programa al importar el
// primer audio, asi que el aviso ofrece deshacerlo.
void adoptTempo(App& app, const std::string& clipId, const std::string& key = {}, bool alone = false);
// El tempo de un medio ya medido (al importarlo), para no medirlo otra vez.
void rememberTempo(const std::string& mediaId, const analysis::TempoResult& tempo);
// Todo el audio de la cancion dura 'factor' veces mas (el tempo cambia con el audio). Entre beginEdit y endEdit.
void scaleAudio(App& app, double factor);
void scaleAudio(App& app, double factor, const std::vector<std::string>& ids);  // solo esos clips
edit::Paces paces(const App& app);  // cuales van con el tempo de la cancion
void alignAlone(App& app);  // el unico audio de la cancion: su primer golpe, en un compas
bool correctsTempo(const App& app, double bpm, const edit::Paces& pace);  // quien escribe ese tempo esta corrigiendo lo que midio el programa
void repeat(App& app, int times);
int64_t repeatEvery(const App& app);  // cada cuanto caen las copias de lo elegido
void normalize(App& app, float peakDb = -1.0f);
// Un solo clip nuevo por pista con lo que suena de los elegidos (ganancia, fundidos, afinacion...), sin efectos de pista.
void consolidate(App& app);

void menu(App& app, const Clip& c);
void inspector(App& app, const Clip& c);

// Audio que se dibuja de un clip. Mientras se calcula su version nueva se dibuja el original, en su sitio.
struct Shown {
    std::shared_ptr<MediaItem> media;
    bool fromSource = false;  // las posiciones salen de edit::sourceRange
    float progress = -1;      // 0..1 mientras se calcula
};
Shown shown(const App& app, const Clip& c);

}  // namespace clips
}  // namespace surge
