#include <chrono>
#include "services/jobs/job_manager.h"

namespace surge {

JobManager::~JobManager() {
    cancelAll();
    waitAll();
}

int JobManager::submit(const std::string& label, Work work) {
    auto job = std::make_unique<Job>();
    Job* raw = job.get();
    raw->label = label;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        raw->id = nextId_++;
        jobs_.push_back(std::move(job));
    }
#ifndef SURGE_NO_THREADS
    raw->thread = std::thread([raw, work = std::move(work)] {
        std::function<void()> cont;
        try {
            cont = work(*raw);
        } catch (...) {
            cont = nullptr;
        }
        raw->onUi = std::move(cont);
        raw->progress.store(1.0);
        raw->finished.store(true, std::memory_order_release);
    });
#else
    raw->pending = std::move(work);
#endif
    return raw->id;
}

ProgressMirror::ProgressMirror(std::function<void()> tick) {
#ifndef SURGE_NO_THREADS
    thread_ = std::thread([this, tick = std::move(tick)] {
        while (!done_.load()) {
            tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        }
        tick();
    });
#else
    (void)tick;
#endif
}

ProgressMirror::~ProgressMirror() {
#ifndef SURGE_NO_THREADS
    done_.store(true);
    if (thread_.joinable()) thread_.join();
#endif
}

void JobManager::poll() {
#ifdef SURGE_NO_THREADS
    // Ejecuta como mucho un trabajo pendiente por fotograma.
    {
        Job* next = nullptr;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            for (auto& j : jobs_)
                if (j->pending) {
                    if (j->framesWaited++ >= 1) next = j.get();
                    break;
                }
        }
        if (next) {
            auto work = std::move(next->pending);
            next->pending = nullptr;
            std::function<void()> cont;
            try {
                cont = work(*next);
            } catch (...) {
                cont = nullptr;
            }
            next->onUi = std::move(cont);
            next->progress.store(1.0);
            next->finished.store(true, std::memory_order_release);
        }
    }
#endif
    std::vector<std::unique_ptr<Job>> done;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        for (auto it = jobs_.begin(); it != jobs_.end();) {
            if ((*it)->finished.load(std::memory_order_acquire)) {
                done.push_back(std::move(*it));
                it = jobs_.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (auto& j : done) {
#ifndef SURGE_NO_THREADS
        if (j->thread.joinable()) j->thread.join();
#endif
        if (j->onUi) j->onUi();
    }
}

void JobManager::cancelAll() {
    std::lock_guard<std::mutex> lk(mutex_);
    for (auto& j : jobs_) j->cancel.store(true);
}

void JobManager::waitAll() {
    std::vector<Job*> list;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        for (auto& j : jobs_) list.push_back(j.get());
    }
#ifndef SURGE_NO_THREADS
    for (Job* j : list)
        if (j->thread.joinable()) j->thread.join();
    poll();
#else
    // Sin hilos: se ejecuta todo lo pendiente ahora mismo.
    for (size_t guard = 0; guard < list.size() * 2 + 2 && busy(); ++guard) poll();
#endif
}

std::vector<JobManager::View> JobManager::active() const {
    std::lock_guard<std::mutex> lk(mutex_);
    std::vector<View> v;
    for (auto& j : jobs_) v.push_back({j->id, j->label, j->progress.load()});
    return v;
}

bool JobManager::busy() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return !jobs_.empty();
}

}  // namespace surge
