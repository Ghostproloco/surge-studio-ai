#pragma once
// Cambiar la tonalidad de la cancion solo cambia lo que dice. Aqui se mira que se ha quedado en la de antes, para ofrecer moverlo. Sin ImGui, para
// poder probarlo.

#include <algorithm>
#include <cmath>
#include <string>

#include "dsp/instruments/instrument.h"
#include "dsp/pitch/pitch.h"
#include "engine/timeline/project.h"

namespace surge::ui {

struct KeyMove {
    bool notes = false;  // hay notas en la de antes
    bool audio = false;  // o audios, que tambien suenan en un tono
    bool heard = false;  // la de antes la puso el programa al oirlos: puede que solo se este corrigiendo
    bool tune = false;   // hay un autotune que corrige a otra
    int semitones = 0;   // lo que hay que mover la musica (-5 a 6); 0 si no hace falta o no se sabe de donde viene
    int from = -1, to = -1, tuneKey = 0;
    pitch::Scale old = pitch::Scale::Minor, now = pitch::Scale::Minor, tuneScale = pitch::Scale::Minor;  // tuneKey y tuneScale: a la que corrige ese autotune
    bool sameMode() const { return (old == pitch::Scale::Major) == (now == pitch::Scale::Major); }  // de menor a mayor no se pasa subiendo ni bajando
    bool moves() const { return semitones != 0 && (notes || (audio && sameMode())); }   // de do mayor a la menor son las mismas notas: con un audio, ahi se corrige
    bool any() const { return tune || moves(); }
};

// 'was': la tonalidad en la que esta la musica.
inline KeyMove keyMove(const Project& p, const std::string& was) {
    KeyMove m;
    if (!pitch::parseKey(p.key, m.to, m.now)) return m;
    if (pitch::parseKey(was, m.from, m.old)) {
        const int up = ((m.to - m.from) % 12 + 12) % 12;
        m.semitones = up > 6 ? up - 12 : up;
    }
    m.heard = m.from >= 0 && p.heardKey == was;
    for (const Track& t : p.tracks) {
        const bool melodic = t.isInstrument() && t.role != TrackRole::Drums && !isDrumMap(t.instrument.type) && t.instrument.type != InstrumentType::Fx;
        m.notes |= melodic && std::any_of(t.clips.begin(), t.clips.end(), [](const Clip& c) { return !c.notes.empty(); });
        m.audio |= !t.isInstrument() && t.role != TrackRole::Drums && !t.clips.empty() && m.from >= 0;
        for (const Effect& e : t.inserts) {
            if (e.type != FxType::Tune) continue;
            const int key = int(std::lround(e.params[size_t(fxp::TuneKey)])), scale = int(std::lround(e.params[size_t(fxp::TuneScale)]));
            if (scale == int(pitch::Scale::Chromatic) || (key == m.to && scale == int(m.now))) continue;
            m.tune = true, m.tuneKey = key, m.tuneScale = pitch::Scale(scale);
        }
    }
    return m;
}

}  // namespace surge::ui
