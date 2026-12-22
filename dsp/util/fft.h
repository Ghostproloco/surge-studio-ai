#pragma once
// FFT compleja radix-2 en el sitio con los giros y el orden de bits ya calculados. Mismo convenio que restore::fft
// (directa con exp(-i), inversa sin escalar), varias veces mas rapida: aquella recalcula los giros en cada mariposa.
// Una instancia se puede usar desde varios hilos a la vez (no guarda estado); transformar no reserva memoria.

#include <complex>
#include <vector>

namespace surge::dsp {

class Fft {
public:
    explicit Fft(int size);  // potencia de 2 (>= 2)
    int size() const { return n_; }
    void forward(std::complex<float>* x) const { run(reinterpret_cast<float*>(x), 1.0f); }
    void inverse(std::complex<float>* x) const { run(reinterpret_cast<float*>(x), -1.0f); }

private:
    void run(float* d, float sign) const;
    int n_;
    std::vector<int> swaps_;       // parejas de indices que se intercambian (orden de bits invertido)
    std::vector<float> twiddles_;  // para cada mitad h = 2, 4, ... n/2: h parejas (cos, -sin) seguidas
};

}  // namespace surge::dsp
