#include <algorithm>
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

int JobManager::submitSteps(const std::string& label, Step step, std::function<void()> done, Failed failed, [[maybe_unused]] bool waits) {
#ifndef SURGE_NO_THREADS
    return submit(label, [step = std::move(step), done = std::move(done)](Job& job) {
        while (step(job)) {}
        return done;
    }, std::move(failed));
#else
    const int id = submit(label, nullptr, std::move(failed));
    std::lock_guard<std::mutex> lk(mutex_);
    jobs_.back()->step = std::move(step);
    jobs_.back()->idle = waits;
    jobs_.back()->onUi = std::move(done);
    return id;
#endif
}

#ifdef SURGE_NO_THREADS
static std::vector<std::function<void()>*> g_mirrors;  // de fuera adentro
void (*onPulse)() = nullptr;

void pulse() {
    static int calls = 0;
    static auto last = std::chrono::steady_clock::time_point();
    if (++calls & 7) return;
    const auto now = std::chrono::steady_clock::now();
    if (now - last < std::chrono::milliseconds(80)) return;
    last = now;
    for (auto it = g_mirrors.rbegin(); it != g_mirrors.rend(); ++it) (**it)();
    if (onPulse) onPulse();
}
#endif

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
    tick_ = std::move(tick);
    g_mirrors.push_back(&tick_);
#endif
}

ProgressMirror::~ProgressMirror() {
#ifndef SURGE_NO_THREADS
    done_.store(true);
    if (thread_.joinable()) thread_.join();
#else
    std::erase(g_mirrors, &tick_);
    tick_();
#endif
}

void JobManager::poll([[maybe_unused]] double slice) {
#ifdef SURGE_NO_THREADS
    // Como mucho un trabajo entero por fotograma; si no hay ninguno esperando, un rato del que va a pasos.
    {
        // A los que esperan a otro se les pregunta una vez, y no quitan el turno a nadie.
        const auto ask = [](Job& j, const auto& go) {
            bool more = false;
            j.why = attempt([&] { more = go(); });
            if (more && j.why.empty()) return;
            j.step = nullptr;
            j.progress.store(1.0);
            j.finished.store(true, std::memory_order_release);
        };
        Job* next = nullptr;
        std::vector<Job*> waiting;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            for (auto& j : jobs_) {
                if (j->step && j->idle) waiting.push_back(j.get());
                else if ((j->pending && !(next && next->pending)) || (j->step && !next)) next = j.get();
            }
            if (next && next->framesWaited++ < 1) next = nullptr;
        }
        for (Job* j : waiting) {
            j->idle = false;
            ask(*j, [&] { return j->step(*j); });
        }
        if (next && next->pending) {
            const Work work = std::move(next->pending);
            next->pending = nullptr;
            run(*next, work);
        } else if (next) {
            using Clock = std::chrono::steady_clock;
            const auto from = Clock::now();
            ask(*next, [&] {
                bool more = true;
                while (more && !next->idle && std::chrono::duration<double>(Clock::now() - from).count() < slice) more = next->step(*next);
                return more;
            });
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

bool JobManager::working() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return std::any_of(jobs_.begin(), jobs_.end(), [](const auto& j) { return !j->idle; });
}

}  // namespace surge
