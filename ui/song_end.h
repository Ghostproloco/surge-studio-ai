#pragma once
// Al acabar la cancion la reproduccion para sola, un poco despues de que se apague lo ultimo. Sin motor ni ImGui, para poder probarlo.

#include <cstdint>

namespace surge::ui {

class SongEnd {
public:
    struct Now {
        bool playing = false, looping = false, recording = false;
        int64_t at = 0, end = 0;  // el cursor y el final del ultimo clip, en muestras
        float peakDb = -120;      // lo que esta sonando
        double dt = 0;            // segundos desde la vez anterior
    };
    static constexpr double kQuiet = 0.8, kMost = 30;  // segundos en silencio que se esperan; y lo mas que se espera, por si algo no se apaga nunca

    bool step(const Now& n) {  // true: hay que parar
        if (!n.playing) return reset(false);
        if (n.at < n.end) return reset(true);
        // Quien le da a reproducir mas alla del final, o sin nada en la cancion (con el metronomo), no espera que pare.
        if (!inside_ || n.looping || n.recording) return reset(inside_);
        over_ += n.dt;
        quiet_ = n.peakDb < -60 ? quiet_ + n.dt : 0;
        return (quiet_ >= kQuiet || over_ >= kMost) && !reset(false);
    }

private:
    bool reset(bool inside) {
        inside_ = inside;
        quiet_ = over_ = 0;
        return false;
    }
    bool inside_ = false;  // ha pasado por la cancion desde que suena
    double quiet_ = 0, over_ = 0;
};

}  // namespace surge::ui
