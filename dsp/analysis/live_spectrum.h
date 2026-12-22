#pragma once
// Espectro en directo de la salida, para la interfaz (luces "con la musica" y, si se quiere, el
// ecualizador). El hilo de audio solo copia muestras a una cola circular: no reserva, no bloquea y, si la
// interfaz no lee, las muestras nuevas se descartan. La FFT se calcula en la interfaz.
#include <array>
#include <atomic>
#include <complex>
#include <cstdint>
#include <vector>

namespace surge {

class LiveSpectrum {
public:
    static constexpr int kFft = 2048;    // ~43 ms a 48 kHz
    static constexpr int kBands = 48;    // de 40 Hz a 16 kHz, repartidas por octavas
    static constexpr int kRing = 8192;   // potencia de dos

    LiveSpectrum();

    // Hilo de audio. 'stereo' = muestras intercaladas izquierda/derecha.
    void push(const float* stereo, int frames);

    // Interfaz. 'dt' = segundos desde la llamada anterior (caida de 60 dB/s).
    void update(int sampleRate, float dt);
    const std::array<float, kBands>& bandsDb() const { return db_; }  // dBFS de pico; -120 = silencio
    static float bandHz(int i);                                       // frecuencia central
    // 0..1 para dibujar: -66..-12 dBFS con inclinacion de 3,5 dB por octava respecto a 1 kHz.
    float unit(int band) const;
    // Mayor banda (0..1) entre dos frecuencias.
    float energy(float hz0, float hz1) const;

private:
    std::vector<float> ring_, win_, hann_;
    std::atomic<uint64_t> w_{0}, r_{0};
    int wpos_ = 0;
    std::vector<std::complex<float>> buf_;
    std::array<float, kBands> db_{};
};

}  // namespace surge
