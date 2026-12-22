#pragma once
// Ventana «Crear una instrumental»: lo que recuerda mientras el programa está abierto. Nada de esto se guarda: lo que se
// queda en la canción es la instrumental elegida, con su receta (Project::beat).
#include <array>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "services/beat/beat.h"
#include "ui/app.h"

namespace surge {

// Una idea. Su forma se ve en cuanto se pide; se oye cuando termina de hacerse.
struct BeatIdea {
    enum class State { Waiting, Making, Ready, Failed };
    int id = 0;
    State state = State::Waiting;
    beat::BeatRequest request;
    beat::BeatPlan plan;
    bool toSong = false;                 // hecha al tempo de la canción que ya hay
    std::shared_ptr<beat::BeatBuild> build;
    AudioBufferPtr heard;                // a la frecuencia de la tarjeta de sonido
    std::vector<float> shape, wave;      // la forma que se saca de sus notas, y su onda de verdad
    float grown = 0;                     // 0..1: el paso de una a otra
    double lookAt = 0;                   // dónde se dejó de oír (0..1)
    std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<double>> progress = std::make_shared<std::atomic<double>>(0.0);
    std::string error;
    bool used = false;
};

struct BeatUi {
    // ---- Crear ----
    std::string text;                    // la frase: los botones escriben en ella
    std::string readText = "?";          // la última que se leyó, y lo que se entendió
    beat::ParsedRequest read;
    double seconds = 0;                  // lo que tardará cada idea en este equipo
    int count = 2;                       // cuántas ideas
    std::vector<BeatIdea> ideas;         // las más nuevas, primero
    int nextId = 1;
    bool toSong = true;                  // al tempo de la canción, cuando ya hay algo grabado
    bool atCursor = false;
    uint32_t seed = 0;                   // 0: aún sin elegir
    // Un compás de cada género, para dibujarlo en su botón.
    struct Pattern {
        bool ready = false;
        int steps = 16;
        std::array<std::array<float, 16>, 3> hits{};
        double bpm = 120;
    };
    std::array<Pattern, size_t(beat::Genre::Count)> patterns;

    // ---- Cambiar la que hay ----
    int tab = 0;
    bool sawBeat = false;
    std::string change, readChange = "?";
    beat::ParsedRequest changeRead;
    bool changing = false;               // se está rehaciendo
    std::string changingWhat;
    std::shared_ptr<std::atomic<bool>> changeCancel;
    std::shared_ptr<std::atomic<double>> changeProgress;
    std::string planRecipe = "?";        // receta de la que se ha sacado 'plan'
    beat::BeatPlan plan;

    BeatIdea* find(int id);
};

namespace beatui {

void window(App& app);
// Lo que se está oyendo: "idea:<n>".
std::string tagOf(const BeatIdea& d);

}  // namespace beatui
}  // namespace surge
