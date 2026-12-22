#pragma once
// Cambia la frecuencia de muestreo de un canal con calidad de estudio, por trozos. Filtro sinc con ventana de Kaiser:
// plano hasta el 91 % de la banda (20 kHz a 44,1 kHz), mas de 100 dB de rechazo desde Nyquist, sin retraso.
// No es para el hilo de audio: reserva memoria.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace surge::dsp {

class Resampler {
public:
    Resampler(int inRate, int outRate);

    // Anade a 'out' lo que ya se puede calcular.
    void process(const float* in, size_t n, std::vector<float>& out);
    // Lo que falta. En total salen round(entrada * outRate / inRate) muestras.
    void finish(std::vector<float>& out);

private:
    void run(std::vector<float>& out, int64_t limit);

    int64_t up_ = 1, down_ = 1;  // outRate / inRate en su minima expresion
    int half_ = 0, taps_ = 0, phases_ = 0;
    bool exact_ = true;          // una fila de coeficientes por fase; si no, se interpola entre dos
    std::vector<float> coef_;
    std::vector<float> buf_;     // entrada que todavia hace falta
    int64_t base_ = 0;           // indice de la entrada de buf_[0]
    int64_t in_ = 0, out_ = 0;
};

// De una vez.
std::vector<float> resample(const std::vector<float>& in, int inRate, int outRate);

}  // namespace surge::dsp
