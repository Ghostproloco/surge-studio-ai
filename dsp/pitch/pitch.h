#pragma once
// SURGE TUNE: deteccion de tono, notas, escalas y curva de correccion.
//
// Todo es codigo propio a partir de algoritmos publicados:
// - Deteccion: YIN (de Cheveigne y Kawahara, 2002) sobre la senal diezmada
//   y refinado del periodo a la frecuencia original con interpolacion parabolica.
// - Tonalidad: perfiles de Krumhansl-Kessler correlacionados con el
//   histograma de clases de altura (duracion de cada nota).
//
// Sin estado global. Las clases reservan su memoria en el constructor:
// Detector::detect() no reserva (se puede usar en el hilo de audio).

#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace surge::pitch {

constexpr float kMinHz = 65.0f;    // ~Do2: voces graves
constexpr float kMaxHz = 1000.0f;  // ~Si5: voces agudas

inline double hzToMidi(double hz) { return 69.0 + 12.0 * std::log2(hz / 440.0); }
inline double midiToHz(double m) { return 440.0 * std::pow(2.0, (m - 69.0) / 12.0); }

// Periodo maximo (muestras) que se detecta a esta frecuencia de muestreo.
int maxPeriodFor(int sampleRate);
// Salto entre analisis (~5 ms).
int hopFor(int sampleRate);

// Detector YIN para una ventana.
class Detector {
public:
    explicit Detector(int sampleRate);
    struct Result {
        float period = 0.0f;   // muestras (0 = sin tono)
        float hz = 0.0f;
        float clarity = 0.0f;  // 1 - minimo de la diferencia normalizada (1 = periodico perfecto)
        float rms = 0.0f;
        bool voiced = false;
    };
    int sampleRate() const { return sr_; }
    int windowSize() const { return win_; }  // muestras que lee detect()
    int maxPeriod() const { return maxP_; }
    // x: windowSize() muestras consecutivas.
    Result detect(const float* x);

    // Umbrales (publicos para las pruebas).
    static constexpr float kYinThreshold = 0.15f;
    static constexpr float kVoicedClarity = 0.70f;
    static constexpr float kGateRms = 0.0018f;  // ~ -55 dBFS

private:
    int sr_, dec_, maxP_, minP_, win_;
    int wd_, tauMinD_, tauMaxD_, integD_;
    std::vector<float> xd_, d_;
};

// Pista de tono de un audio: un analisis cada 'hop' muestras; el analisis k
// esta centrado en la muestra k*hop.
struct Track {
    int sampleRate = 48000;
    int hop = 240;
    std::vector<float> midi;     // altura (MIDI con decimales); 0 = sin tono
    std::vector<float> clarity;
    std::vector<float> rms;
    size_t size() const { return midi.size(); }
    bool voiced(size_t k) const { return k < midi.size() && midi[k] > 0.0f; }
    double timeOf(size_t k) const { return double(k) * hop / sampleRate; }
};

// Analiza un audio mono completo. 'progress' (0..1) puede devolver false para cancelar
// (entonces devuelve una pista vacia).
Track analyze(const float* mono, int64_t frames, int sampleRate,
              const std::function<bool(float)>& progress = nullptr);

// Corrige saltos de octava aislados y quita islas de tono muy cortas (se llama desde analyze()).
void cleanTrack(Track& t);

// ---- Notas ----
struct Note {
    int first = 0, last = 0;  // analisis (inclusive)
    float center = 0.0f;      // altura central detectada (mediana)
    float target = 0.0f;      // altura a la que se quiere llevar (MIDI con decimales)
    int frames() const { return last - first + 1; }
};
// Divide los tramos con tono en notas (cambios estables de mas de ~0,7 semitonos).
std::vector<Note> segmentNotes(const Track& t);

// ---- Escalas y tonalidad ----
enum class Scale { Chromatic, Major, Minor, HarmonicMinor, MajorPentatonic, MinorPentatonic, Count };
const char* scaleName(Scale s);
// Bit i = la clase de altura i (0 = Do) pertenece a la escala en esa tonalidad.
uint16_t scaleMask(Scale s, int key);
// Nota de la escala mas cercana (entera). Con mascara vacia devuelve round(midi).
float nearestInScale(float midi, int key, Scale s);
const char* pitchClassName(int pc);  // "Do", "Do#", ...
std::string noteName(float midi);    // "La4", "Do#3"
std::string keyName(int key, Scale s);  // "La menor"
// Lee "La menor", "Do# mayor", "Am", "C#", "F#m"... false si no se entiende.
bool parseKey(const std::string& text, int& key, Scale& scale);

struct KeyGuess {
    int key = 0;
    Scale scale = Scale::Major;
    float score = 0.0f;  // correlacion (-1..1)
    bool ok = false;     // hay notas suficientes
};
KeyGuess detectKey(const Track& t, const std::vector<Note>& notes);

// Pone como objetivo de cada nota la nota de la escala mas cercana a su centro.
void snapNotes(std::vector<Note>& notes, int key, Scale s);

// ---- Curva de correccion (editor) ----
struct Correction {
    float amount = 1.0f;          // 0..1: cuanto se acerca el centro de cada nota a su objetivo
    float flatten = 0.0f;         // 0..1: cuanto se aplana el movimiento dentro de la nota (vibrato, deriva)
    float transitionMs = 40.0f;   // suavizado del cambio entre notas
};
// Desplazamiento en semitonos por analisis (0 donde no hay tono).
std::vector<float> correctionCurve(const Track& t, const std::vector<Note>& notes, const Correction& c);

}  // namespace surge::pitch
