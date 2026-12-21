#pragma once
// Trabajos en segundo plano (importacion, exportacion, analisis).
// Cada trabajo corre en su propio hilo y publica un progreso REAL
// (0..1) que la interfaz lee. Al terminar devuelve una funcion que se
// ejecuta en el hilo de interfaz (poll), unico lugar donde se toca el
// modelo del proyecto.
//
// Sin hilos (version web, SURGE_NO_THREADS): el trabajo se ejecuta en el
// hilo principal un fotograma despues de pedirlo, para que la interfaz
// llegue a mostrar que esta ocupada. No hay progreso intermedio en ese caso.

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
#ifndef SURGE_NO_THREADS
    std::thread thread;
#else
    std::function<std::function<void()>(Job&)> pending;
    int framesWaited = 0;
#endif
};

// Copia el progreso de una tarea a otra periodicamente (hilo auxiliar).
// Sin hilos no hace nada: el trabajo bloquea hasta terminar.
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
#endif
};

class JobManager {
public:
    using Work = std::function<std::function<void()>(Job&)>;
    ~JobManager();
    int submit(const std::string& label, Work work);
    // Ejecuta las continuaciones de los trabajos terminados (hilo de interfaz).
    void poll();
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

private:
    mutable std::mutex mutex_;
    std::vector<std::unique_ptr<Job>> jobs_;
    int nextId_ = 1;
};

}  // namespace surge
