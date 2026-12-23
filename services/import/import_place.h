#pragma once
// Pone en la cancion los audios que se acaban de abrir: cada uno en su pista o todos seguidos en una, con el tempo y el
// tono ajustados. Sin interfaz: lo usa la ventana «Importar».

#include <memory>
#include <string>
#include <vector>

#include "dsp/analysis/tempo_key.h"
#include "engine/timeline/project.h"

namespace surge::import {

struct Ready {
    std::shared_ptr<const MediaItem> media;
    std::string name;  // de la pista
    TrackRole role = TrackRole::Other;
    analysis::TempoResult tempo;
    bool keyKnown = false;
    int key = 0;  // 0 = Do
    bool minor = false;
};

// Por debajo no se oye un ritmo claro (una voz sola, un ambiente): no se toca el tempo por su cuenta.
constexpr float kSureTempo = 0.35f;
inline bool sure(const analysis::TempoResult& t) { return t.ok && t.confidence >= kSureTempo; }
constexpr float kSureKey = 0.30f;

// Lo medido junto con el tempo escrito en el nombre ("Loop 95 BPM.wav"; 0 = no lo dice), que manda.
analysis::TempoResult withNamedTempo(const analysis::TempoResult& measured, double inName);
// El tempo del grupo lo dice quien lo lleva: la instrumental o la bateria; si no, los demas instrumentos; y una voz, solo si no hay nada mas. Pistas de una
// misma cancion: la medida mas segura de ellas. Si no, el tempo que mas se repite.
analysis::TempoResult groupTempo(const std::vector<Ready>& items);
// La tonalidad del grupo, igual: la de la instrumental; si no, la que mas se repite entre los acordes y el bajo (una tonalidad y su relativa cuentan
// juntas); y si solo hay voces, la de la principal. Una voz con sus dobles es una sola.
bool groupKey(const std::vector<Ready>& items, int& key, bool& minor);

// Semitonos (-5..+6) que llevan una tonalidad a la otra. Una tonalidad y su relativa (La menor / Do mayor) tienen las
// mismas notas: entre ellas, 0.
int semitonesBetween(int fromKey, bool fromMinor, int toKey, bool toMinor);

enum class Layout { Tracks, OneAfterAnother };
enum class Follow { Nothing, SongToAudio, AudioToSong };

struct Plan {
    Layout layout = Layout::Tracks;
    Follow tempo = Follow::Nothing;
    double bpm = 0;          // SongToAudio: el tempo que coge la cancion
    bool matchKey = false;   // lo melodico sube o baja hasta la tonalidad de la cancion (si se sabe)
    std::string songKey;     // tonalidad que coge la cancion ("Am"); vacia = la que tenga
    int64_t at = 0;
    std::string trackId;     // OneAfterAnother: en esta pista de audio; vacia = una nueva
};

struct Placed {
    std::vector<std::string> clips, tracks;  // en el orden de los archivos; las pistas, sin repetir
    int fitted = 0;   // audios estirados para ir a tempo
    int tuned = 0;    // subidos o bajados de tono
    int unsure = 0;   // sin ritmo claro: van a su velocidad
};
Placed place(Project& p, const std::vector<Ready>& items, const Plan& plan);

}  // namespace surge::import
