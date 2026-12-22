#include <chrono>

#include "services/jobs/job_manager.h"
#include "services/util/failure.h"

namespace surge {

JobManager::~JobManager() {
    cancelAll();
    waitAll();
}

static void run(Job& job, const JobManager::Work& work) {
    job.why = attempt([&] { job.onUi = work(job); });
    job.progress.store(1.0);
    job.finished.store(true, std::memory_order_release);
}

int JobManager::submit(const std::string& label, Work work, Failed failed) {
    auto job = std::make_unique<Job>();
    Job* raw = job.get();
    raw->label = label;
    raw->onFail = std::move(failed);
    {
        std::lock_guard<std::mutex> lk(mutex_);
        raw->id = nextId_++;
        jobs_.push_back(std::move(job));
    }
#ifndef SURGE_NO_THREADS
    raw->thread = std::thread([raw, work = std::move(work)] { run(*raw, work); });
#else
    raw->pending = std::move(work);
#endif
    return raw->id;
}

int JobManager::submitSteps(const std::string& label, Step step, std::function<void()> done, Failed failed) {
#ifndef SURGE_NO_THREADS
    return submit(label, [step = std::move(step), done = std::move(done)](Job& job) {
        while (step(job)) {}
        return done;
    }, std::move(failed));
#else
    const int id = submit(label, nullptr, std::move(failed));
    std::lock_guard<std::mutex> lk(mutex_);
    jobs_.back()->step = std::move(step);
    jobs_.back()->onUi = std::move(done);
    return id;
#endif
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

void JobManager::poll([[maybe_unused]] double slice) {
#ifdef SURGE_NO_THREADS
    // Como mucho un trabajo entero por fotograma; si no hay ninguno esperando, un rato del que va a pasos.
    {
        Job* next = nullptr;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            for (auto& j : jobs_)
                if (j->pending || (j->step && !next)) {
                    next = j.get();
                    if (j->pending) break;
                }
            if (next && next->framesWaited++ < 1) next = nullptr;
        }
        if (next && next->pending) {
            const Work work = std::move(next->pending);
            next->pending = nullptr;
            run(*next, work);
        } else if (next) {
            using Clock = std::chrono::steady_clock;
            const auto from = Clock::now();
            bool more = false;
            next->why = attempt([&] {
                do more = next->step(*next);
                while (more && std::chrono::duration<double>(Clock::now() - from).count() < slice);
            });
            if (!more || !next->why.empty()) {
                next->step = nullptr;
                next->progress.store(1.0);
                next->finished.store(true, std::memory_order_release);
            }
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
        // Si falla lo de uno, lo de los demas se hace igual.
        std::string why = j->why;
        if (why.empty() && j->onUi) why = attempt(j->onUi);
        if (why.empty()) continue;
        if (j->onFail) attempt([&] { j->onFail(why); });
        if (onFailure && !j->cancel.load()) onFailure(j->label, why);  // lo cancelado ya no le importa a nadie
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
    for (size_t guard = 0; guard < list.size() * 2 + 2 && busy(); ++guard) poll(1e9);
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
