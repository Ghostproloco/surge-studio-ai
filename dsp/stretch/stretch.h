#pragma once
// Estirar un audio en el tiempo sin cambiar el tono, y cambiar el tono sin cambiar la duracion. Codigo propio:
// - Ritmo: vocoder de fase con la fase bloqueada en cada pico del espectro (Laroche y Dolson, 1999) y la misma
//   rotacion en los dos canales. El audio se corta en cada golpe: ninguna ventana mezcla lo de antes con lo de despues,
//   el ataque sale calcado al original y en su sitio exacto, y lo que ya sonaba (bajo, acordes) sigue sin salto. Para
//   beats, instrumentos y mezclas.
// - Voz: solapado con busqueda de la mejor union (WSOLA). Para una voz o una melodia de una sola nota a la vez.
// - Cinta: remuestreo; el tono cambia con la velocidad, como un plato o una cinta.
//
// Trabaja por pasos cortos (Stretcher::step): en un hilo de fondo da progreso real y se puede cancelar; en la version
// web, que no tiene hilos, se hacen unos milisegundos en cada fotograma y la pagina no se congela.

#include <complex>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace surge::stretch {

using Progress = std::function<bool(float)>;       // 0..1; false = cancelar
using Channels = std::vector<std::vector<float>>;  // canales con el mismo numero de muestras

enum class Mode { Rhythm, Voice, Tape };

constexpr double kMinRatio = 0.25, kMaxRatio = 4.0;

struct Params {
    double ratio = 1.0;      // duracion nueva / duracion original
    double semitones = 0.0;  // cambio de tono con la misma duracion (con decimales); en Tape no se usa
    Mode mode = Mode::Rhythm;
    // Golpes del original (muestras, en orden), solo para Rhythm: smartedit::transients() los da.
    std::vector<int64_t> transients;
};

class Stretcher {
public:
    Stretcher(Channels input, int sampleRate, Params params);
    ~Stretcher();
    Stretcher(Stretcher&&) noexcept;
    Stretcher& operator=(Stretcher&&) noexcept;

    int64_t outputFrames() const { return outFrames_; }  // redondeo(muestras de entrada * ratio)
    // Hace un trozo del trabajo (una ventana: ~20 ms de audio). false cuando ya no queda nada.
    bool step();
    float progress() const;
    // El resultado, cuando step() ha devuelto false.
    Channels take();

    struct Stage;

private:
    std::vector<std::unique_ptr<Stage>> stages_;
    size_t current_ = 0;
    int64_t outFrames_ = 0;
    Channels audio_;
};

// Todo de una vez. Vacio si se cancela.
Channels process(Channels input, int sampleRate, const Params& params, const Progress& progress = nullptr);

}  // namespace surge::stretch
