#pragma once
// Restauracion de audio sin conexion (fase 8): reduccion de ruido, quitar clics,
// quitar zumbido de red y recuperar saturacion. Implementacion propia.
// Todas las funciones trabajan sobre un canal completo en memoria.

#include <complex>
#include <cstdint>
#include <functional>
#include <vector>

namespace surge::restore {

using Progress = std::function<bool(float)>;  // 0..1; false = cancelar

// FFT compleja radix-2 en el sitio ('n' potencia de 2). Inversa sin escalar.
void fft(std::complex<float>* x, int n, bool inverse);

// ---- Reduccion de ruido (sustraccion espectral con suelo) ----
constexpr int kNoiseFft = 2048;  // a 44,1/48 kHz; se escala con la frecuencia
int noiseFftSize(int sampleRate);
// Perfil de ruido: magnitud por banda (n/2+1). 'fromQuietest': percentil bajo de toda
// la senal (sin seleccionar nada); si no, media de la region (ruido solo).
std::vector<float> noiseProfile(const float* x, int64_t n, int sampleRate, bool fromQuietest);
struct NoiseParams {
    float reductionDb = 12.0f;  // atenuacion maxima del ruido
    float sensitivity = 1.0f;   // multiplica el perfil: mas alto = quita mas (y mas voz)
};
// 'out' puede ser 'in'. false si se cancela.
bool reduceNoise(const float* in, float* out, int64_t n, int sampleRate, const std::vector<float>& profile,
                 const NoiseParams& p, const Progress& progress = nullptr);

// ---- Quitar clics (deteccion por prediccion lineal e interpolacion LSAR) ----
struct ClickParams {
    float sensitivity = 1.0f;  // 0,5..3: mas alto = detecta clics mas pequenos
    float maxMs = 2.0f;        // un "clic" mas largo se deja (es un ataque, no un clic)
};
// Repara en el sitio. Devuelve los clics reparados (-1 si se cancela).
int removeClicks(float* x, int64_t n, int sampleRate, const ClickParams& p, const Progress& progress = nullptr);

// ---- Zumbido de red ----
// 50 o 60 Hz segun que componente sea mas fuerte (0 si no hay zumbido claro).
int detectHum(const float* x, int64_t n, int sampleRate);
struct HumParams {
    int baseHz = 50;     // 50 o 60
    int harmonics = 8;   // fundamental + armonicos
    float widthHz = 4.0f;
};
// Filtros de muesca sin desfase (ida y vuelta). 'out' puede ser 'in'.
void removeHum(const float* in, float* out, int64_t n, int sampleRate, const HumParams& p);

// ---- Saturacion (clipping) ----
struct ClipStats {
    int runs = 0;           // tramos saturados reparados
    int64_t samples = 0;
    float level = 0.0f;     // nivel al que estaba recortada
};
// Detecta tramos pegados al pico (>= 3 muestras seguidas del mismo signo en el maximo) y
// los reconstruye con un polinomio de grado 4 ajustado por minimos cuadrados a las muestras
// buenas de cada lado, con prudencia (se acerca al 85 % de la curva y nunca pasa de 1,4 veces
// el nivel de recorte). La salida puede superar 1.0: quien llama ajusta la ganancia.
// Devuelve las estadisticas (runs = -1 si se cancela).
ClipStats repairClipping(float* x, int64_t n, int sampleRate, const Progress& progress = nullptr);

// ---- Utilidades (expuestas para las pruebas) ----
// Coeficientes de prediccion a[1..order] (x[t] ~ sum a_k x[t-k]) por Levinson-Durbin.
std::vector<double> lpc(const float* x, int n, int order);
// Interpolacion LSAR: rellena x[missing] (indices ordenados) con el modelo 'a'.
void interpolateAR(float* x, int64_t n, const std::vector<int64_t>& missing, const std::vector<double>& a);

}  // namespace surge::restore
