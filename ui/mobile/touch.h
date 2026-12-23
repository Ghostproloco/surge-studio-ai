#pragma once
// El dedo. De dónde se apoya, cuánto se mueve y cuánto aguanta sale lo que quiere la persona: tocar, desplazar (y que siga
// solo un poco), coger algo y llevarlo, acercar con dos dedos o mantener pulsado. Solo matemática, sin pantalla: tiene pruebas.
// Lo que hay debajo del dedo lo dice la interfaz (ui/mobile/finger.*).
#include <cstdint>
#include <deque>
#include <functional>
#include <vector>

namespace surge::touch {

enum class Under {
    Page,    // lo normal: tocar es tocar, y deslizar desplaza
    SlideX,  // un deslizador: de lado lo mueve; arriba y abajo, desplaza
    SlideY,  // un volumen vertical: al revés
    Grab,    // es suyo desde que se apoya el dedo: una regla, un tirador, un mando
    Canvas,  // un lienzo (la canción, las notas): se desplaza hacia todos lados, y manteniendo pulsado se coge lo que haya
    Ruler,   // una regla: de lado se recorre, y manteniendo pulsado se marca un trozo
    Keys     // teclas que se tocan con varios dedos a la vez: cada uno va por su cuenta
};

struct Act {
    enum Kind {
        Point,    // el dedo se ha apoyado aquí: que la interfaz mire qué hay debajo
        Press,    // coger. Un toque es coger y soltar seguidos
        Drag,     // llevar lo cogido
        Release,  // soltar
        Tap,      // un toque en un deslizador: no lo mueve
        Hold,     // se ha mantenido pulsado sin moverse
        Pan,      // desplazar 'dx', 'dy'
        Zoom,     // acercar: 'dx' es el factor
        Leave     // ya no hay nada bajo el dedo
    } kind;
    float x = 0, y = 0, dx = 0, dy = 0;
};

// Un dedo sobre unas teclas.
struct Key {
    int64_t id = 0;
    float x = 0, y = 0;
};

class Fingers {
public:
    static constexpr float kSlop = 10;       // hasta aquí el dedo ha resbalado: sigue siendo un toque
    static constexpr double kHold = 0.42;    // quieto este rato, es mantener pulsado
    static constexpr double kFling = 0.325;  // en este rato, lo que se ha lanzado va a un tercio de su velocidad
    static constexpr double kStill = 0.07;   // quieto este rato antes de levantarlo, no se lanza nada

    void down(int64_t id, float x, float y, double t) { queue_.push_back({Event::Down, id, x, y, t}); }
    void move(int64_t id, float x, float y, double t) { queue_.push_back({Event::Move, id, x, y, t}); }
    void up(int64_t id, double t) { queue_.push_back({Event::Up, id, 0, 0, t}); }
    void lost(double t) { queue_.push_back({Event::Lost, 0, 0, 0, t}); }  // el sistema se queda con los dedos: lo que hubiera a medias no cuenta

    // Una vez por fotograma. 'under' dice qué hay en un punto; se le pregunta un fotograma después de Act::Point.
    const std::vector<Act>& step(double t, const std::function<Under(float x, float y)>& under);

    bool idle() const { return queue_.empty() && fingers_.empty() && vx_ == 0 && vy_ == 0 && leave_ == 0; }
    bool waiting() const { return state_ == State::Waiting; }  // apoyado, y aún no se sabe qué quiere
    Under under() const { return what_; }  // lo que hay donde se apoyó
    int count() const { return int(fingers_.size()); }
    const std::vector<Key>& keys() const { return keys_; }

private:
    enum class State { Idle, Waiting, Holding, Scrolling, Two, Keys, Spent };
    struct Event {
        enum Kind { Down, Move, Up, Lost } kind;
        int64_t id;
        float x, y;
        double t;
    };
    struct Spot {
        double t;
        float x, y;
    };
    void put(Act::Kind k, float x, float y, float dx = 0, float dy = 0) { acts_.push_back({k, x, y, dx, dy}); }
    bool take(const Event& e);  // true: hace falta un fotograma antes de seguir
    void moved(double t);
    void lifted(double t);
    void scrollFrom(float x, float y);
    void middle(float& x, float& y, float& gap) const;

    State state_ = State::Idle;
    std::deque<Event> queue_;
    std::vector<Key> fingers_, keys_;
    std::vector<Act> acts_;
    std::vector<Spot> trail_;                 // por dónde ha pasado hace un momento: da la velocidad al soltar
    Under what_ = Under::Page;
    bool known_ = true, caught_ = false;      // 'caught': el dedo ha parado algo que se movía solo, y eso no es tocar
    bool lockX_ = false, lockY_ = false;      // solo de lado, solo de arriba abajo
    float x0_ = 0, y0_ = 0, x_ = 0, y_ = 0;   // dónde se apoyó y dónde está
    float seenX_ = 0, seenY_ = 0, gap_ = 0;   // lo que ya se ha contado
    float vx_ = 0, vy_ = 0;                   // lo que sigue solo, en píxeles por segundo
    double t0_ = 0, last_ = 0;
    int leave_ = 0;                           // fotogramas que faltan para decir que ya no hay dedo
};

}  // namespace surge::touch
