#include "engine/timeline/history.h"

#include <algorithm>

namespace surge {

static const std::string kEmpty;

void History::push(const Project& before, const std::string& label) {
    undo_.push_back({before, label, ++last_});
    while (undo_.size() > limit_) undo_.pop_front();
    redo_.clear();
}

bool History::undo(Project& current, std::string* label) {
    if (undo_.empty()) return false;
    Entry e = std::move(undo_.back());
    undo_.pop_back();
    if (label) *label = e.label;
    redo_.push_back({current, e.label, e.id});
    current = std::move(e.state);
    return true;
}

bool History::has(uint64_t id) const {
    return std::any_of(undo_.begin(), undo_.end(), [&](const Entry& e) { return e.id == id; });
}

bool History::cancelLast(Project& current) {
    if (undo_.empty()) return false;
    current = std::move(undo_.back().state);
    undo_.pop_back();
    return true;
}

bool History::redo(Project& current, std::string* label) {
    if (redo_.empty()) return false;
    Entry e = std::move(redo_.back());
    redo_.pop_back();
    if (label) *label = e.label;
    undo_.push_back({current, e.label, e.id});
    current = std::move(e.state);
    return true;
}

void History::clear() {
    undo_.clear();
    redo_.clear();
}

void History::setName(const std::string& name) {
    for (auto* list : {&undo_, &redo_})
        for (Entry& e : *list) e.state.name = name;
}

const std::string& History::undoLabel() const { return undo_.empty() ? kEmpty : undo_.back().label; }
const std::string& History::redoLabel() const { return redo_.empty() ? kEmpty : redo_.back().label; }

std::deque<std::string> History::labels() const {
    std::deque<std::string> out;
    for (auto& e : undo_) out.push_back(e.label);
    return out;
}

}  // namespace surge
