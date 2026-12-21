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
    return raw->id;
}

void JobManager::poll() {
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
        if (j->thread.joinable()) j->thread.join();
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
    for (Job* j : list)
        if (j->thread.joinable()) j->thread.join();
    poll();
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
