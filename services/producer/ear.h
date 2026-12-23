#pragma once
// SURGE PRODUCER · Escuchar la canción (1.12).
//
// Se oye la mezcla como va a salir y, a la vez, la voz sola y lo que la acompaña. De ahí salen medidas sencillas: cuánto se entiende la voz, si se
// rompe, dónde no suena nada, si el estribillo levanta, si en un móvil se pierde algo. Y de las medidas, lo que está bien y lo que no, con su arreglo.
// Son reglas propias, sin modelos: orientan, no sustituyen el oído. El audio pasa por trozos y no se guarda, así cabe en el navegador.
#include <array>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "dsp/analysis/loudness.h"
#include "engine/timeline/project.h"
#include "services/producer/producer.h"
#include "services/vocal/vocal_analysis.h"

namespace surge {
class MediaPool;
}

namespace surge::ear {

constexpr int kOctaves = 9;   // centradas en 63 Hz, 125 Hz... 16 kHz

// Lo que se apunta de una señal mientras suena.
struct Heard {
    int rate = 48000, hop = 1024;
    std::vector<std::array<float, kOctaves>> band;   // la potencia de cada octava, cada 'hop' muestras
    std::vector<float> power, mono;                  // lo fuerte que se oye (ponderación K) cada 100 ms: con los dos lados, y juntos en un altavoz
};

class Ear {
public:
    explicit Ear(int sampleRate);
    ~Ear();
    void hear(const float* l, const float* r, int frames);
    Heard finish();

private:
    struct State;
    std::unique_ptr<State> s_;
};

// LUFS de un tramo, en segundos (BS.1770).
double lufs(const std::vector<float>& power, double from = 0, double to = 1e9);

struct Moment {
    double from = 0, to = 0;   // segundos
};

// Cuánto se entiende la voz con lo demás sonando: índice de inteligibilidad por octavas (ANSI S3.5). 0, nada; desde 0,5 se sigue la letra.
struct Clarity {
    bool ok = false;
    double index = 0;
    int worst = 0;              // la octava en la que más la tapan
    std::vector<Moment> lost;   // dónde casi no se oye
};
Clarity clarity(const Heard& voice, const Heard& rest, double voiceDb = 0);

// Lo que sobran o faltan graves (63 y 125 Hz) y agudos (4 y 8 kHz) respecto a los medios (de 500 Hz a 2 kHz) y una caída de 3 dB por octava, la
// referencia del mastering.
struct Colour {
    double low = 0, high = 0;
};
Colour colour(const Heard& h);

// Lo fuerte que sale una señal por el altavoz de un móvil, en dB: por debajo de 200 Hz no da casi nada.
double onPhone(const Heard& h);
// La saturación que hace falta para que un bajo se oiga ahí sin que suba: le salen armónicos y su nota se queda igual de fuerte.
struct Grit {
    float drive = 0, output = 0;   // dB; con la mezcla al 45 %
};
constexpr float kGritMix = 45;
Grit grit(double peakDb, double hz, double need);   // el pico de su nota al llegar a la saturación, y los dB que tiene que ganar en el móvil

struct Song {
    Heard mix, voice, rest;     // la mezcla como va a salir; la voz y lo demás, sin el máster
    LevelReport level;          // de la mezcla
    bool sung = false;          // hay voz
    double bassOnPhone = -200;  // lo que se oye del bajo en un móvil, respecto a todo lo demás; -200: no hay bajo
    double bassDb = -200, bassHz = 50;   // el pico de sus notas, de media (como si el panorama no quitara nada), y por dónde andan
};

// Oye la canción entera, a pasos cortos. Los solos no cuentan: se escucha todo.
class Listener {
public:
    Listener(const Project& p, const MediaPool& pool);
    ~Listener();
    bool step();                // un trozo más; false: ya está
    double progress() const;
    Song finish();

private:
    struct State;
    std::unique_ptr<State> s_;
};
// Lo que es una pista: lo que pone en ella o, si no pone nada, lo que dice su nombre.
TrackRole roleOf(const Track& t);
// Las pistas de voz grabada (o cantada) que suenan, y las de bajo.
std::vector<std::string> voices(const Project& p);
std::vector<std::string> basses(const Project& p);

// ---- Qué está bien y qué no ----

enum class Level { Note, Warn, Bad };
struct Finding {
    std::string code;                  // "masked", "over", "noise"... una por cosa y pista
    Level level = Level::Note;
    std::string title, why;            // qué pasa y por qué importa
    std::vector<Moment> where;
    std::vector<ProducerStep> steps;   // cómo se arregla; vacío: eso no lo puede arreglar el programa
    std::string fix;                   // y lo que dice su botón
    double weight = 0;
    std::string track;
    bool taste = false;                // va en gustos: tiene su botón, pero «Arreglar todo» no lo toca
};
struct Opinion {
    std::string verdict;
    std::vector<std::string> good;
    std::vector<Finding> findings;     // lo más importante, primero
    double lufs = -200, peakDb = -200, clarity = -1, lift = 0;
    bool parted = false;               // hay estrofa y estribillo que comparar ('lift')
    double bassOnPhone = -200;         // como en Song
    std::vector<Finding> phone;        // lo que solo importa en un móvil: se dice si se pregunta por él
};
struct Part {
    std::string name;
    double from = 0, to = 0;
};
// 'takes': el análisis de cada toma de voz, por pista.
Opinion judge(const Project& p, const Song& s, const std::map<std::string, vocal::Report>& takes, const std::vector<Part>& parts);
// Todos los arreglos, en el orden en que hay que hacerlos: el mastering, al final.
std::vector<ProducerStep> everything(const Project& p, const Opinion& o);
// Solo lo que se ha preguntado: "voz", "volumen", "recortes" o "movil". Con "todo" se queda como está.
Opinion about(Opinion o, const std::string& topic);
// Qué ha cambiado después de arreglarla, en una frase.
std::string change(const Opinion& before, const Opinion& after);

}  // namespace surge::ear
