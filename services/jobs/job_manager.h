#pragma once
// Trabajos en segundo plano (importacion, exportacion, analisis).
// Cada trabajo corre en su propio hilo y publica un progreso REAL
// (0..1) que la interfaz lee. Al terminar devuelve una funcion que se
// ejecuta en el hilo de interfaz (poll), unico lugar donde se toca el
// modelo del proyecto.
//
// Sin hilos (version web, SURGE_NO_THREADS): el trabajo se ejecuta en el
// hilo principal un fotograma despues de pedirlo, para que la interfaz
// llegue a mostrar que esta ocupada. Solo hay progreso intermedio, y solo se
// puede cancelar a medias, en los que van a pasos (submitSteps).

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace surge {

struct Job {
    int id = 0;
    std::string label;
    std::atomic<double> progress{0.0};
    std::atomic<bool> cancel{false};
    std::atomic<bool> finished{false};
    std::function<void()> onUi;  // lo rellena el trabajo antes de terminar
    std::function<void(const std::string& why)> onFail;
    std::string why;             // por que no ha podido terminar ("" = ha terminado)
#ifndef SURGE_NO_THREADS
    std::thread thread;
#else
    std::function<std::function<void()>(Job&)> pending;
    std::function<bool(Job&)> step;
    int framesWaited = 0;
#endif
    bool idle = false;  // lo pone 'step': solo espera a algo de fuera, que no se le vuelva a preguntar hasta el fotograma siguiente
};

// Los bucles largos la llaman a menudo. Sin hilos nadie mas puede contar por donde van: copia el progreso (ProgressMirror) y avisa
// a 'onPulse', que en el trabajador del navegador se lo dice a la pagina. Con hilos no hace falta y no hace nada.
#ifdef SURGE_NO_THREADS
void pulse();
extern void (*onPulse)();
#else
inline void pulse() {}
#endif

// Copia el progreso de una tarea a otra periodicamente (hilo auxiliar). Sin hilos, cada vez que el trabajo da señales con pulse().
class ProgressMirror {
public:
    explicit ProgressMirror(std::function<void()> tick);
    ~ProgressMirror();
    ProgressMirror(const ProgressMirror&) = delete;
    ProgressMirror& operator=(const ProgressMirror&) = delete;

private:
#ifndef SURGE_NO_THREADS
    std::atomic<bool> done_{false};
    std::thread thread_;
#else
    std::function<void()> tick_;
#endif
};

class JobManager {
public:
    using Work = std::function<std::function<void()>(Job&)>;
    using Failed = std::function<void(const std::string& why)>;
    ~JobManager();
    // 'failed' se llama en el hilo de interfaz, en vez de la continuacion, si el trabajo se rompe a medias (sin memoria, un
    // archivo imposible): es donde se quitan las marcas de "en marcha".
    int submit(const std::string& label, Work work, Failed failed = nullptr);
    // Un trabajo largo a pasos cortos: 'step' hace un trozo y devuelve false cuando no queda nada (si ve 'cancel', tambien).
    using Step = std::function<bool(Job&)>;
    // 'waits': solo espera a algo de fuera (un trabajador). Asi, sin hilos, no hace cola con los que calculan.
    int submitSteps(const std::string& label, Step step, std::function<void()> done, Failed failed = nullptr, bool waits = false);
    // Un trabajo roto se cuenta siempre: que se ha quedado sin hacer y por que.
    std::function<void(const std::string& label, const std::string& why)> onFailure;
    // Ejecuta las continuaciones de los trabajos terminados (hilo de interfaz). Sin hilos, tambien trabaja: los que van a pasos
    // avanzan 'slice' segundos.
    void poll(double slice = 0.03);
    void cancelAll();
    void waitAll();
    // Instantanea para dibujar: etiqueta y progreso.
    struct View {
        int id;
        std::string label;
        double progress;
    };
    std::vector<View> active() const;
    bool busy() const;
    bool working() const;  // hay alguno que necesita este hilo (y no solo esperar a otro)

private:
    mutable std::mutex mutex_;
    std::vector<std::unique_ptr<Job>> jobs_;
    int nextId_ = 1;
};

}  // namespace surge
