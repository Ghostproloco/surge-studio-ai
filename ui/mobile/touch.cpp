#include "ui/mobile/touch.h"

#include <algorithm>
#include <cmath>

namespace surge::touch {

void Fingers::middle(float& x, float& y, float& gap) const {
    const Key &a = fingers_[0], &b = fingers_[1];
    x = (a.x + b.x) * 0.5f;
    y = (a.y + b.y) * 0.5f;
    gap = std::hypot(a.x - b.x, a.y - b.y);
}

void Fingers::scrollFrom(float x, float y) {
    state_ = State::Scrolling;
    seenX_ = x, seenY_ = y;
    trail_.clear();
}

void Fingers::moved(double t) {
    const float dx = x_ - x0_, dy = y_ - y0_;
    if (state_ == State::Waiting) {
        if (std::hypot(dx, dy) <= kSlop) return;
        const bool side = std::fabs(dx) > std::fabs(dy);
        if (side ? what_ == Under::SlideX || what_ == Under::Ruler : what_ == Under::SlideY) {
            put(Act::Press, x0_, y0_);
            seenX_ = dx, seenY_ = dy;  // lo que ha resbalado hasta decidirse no mueve el mando
            state_ = State::Holding;
            return;
        }
        const float tilt = what_ == Under::Canvas ? 2.2f : 1.0f;  // en un lienzo, solo si va claramente recto
        lockX_ = std::fabs(dx) >= tilt * std::fabs(dy), lockY_ = !lockX_ && std::fabs(dy) >= tilt * std::fabs(dx);
        put(Act::Leave, x_, y_);
        scrollFrom(x_, y_);
        return;
    }
    if (state_ == State::Holding) return put(Act::Drag, x_ - seenX_, y_ - seenY_);
    if (state_ != State::Scrolling) return;
    put(Act::Pan, x0_, y0_, lockY_ ? 0 : x_ - seenX_, lockX_ ? 0 : y_ - seenY_);
    seenX_ = x_, seenY_ = y_;
    trail_.push_back({t, x_, y_});
    while (trail_.size() > 2 && t - trail_.front().t > 0.1) trail_.erase(trail_.begin());
}

void Fingers::lifted(double t) {
    switch (state_) {
        case State::Waiting:
            if (what_ == Under::SlideX || what_ == Under::SlideY) put(Act::Tap, x0_, y0_);
            else if (!caught_) put(Act::Press, x0_, y0_), put(Act::Release, x0_, y0_);
            break;
        case State::Holding: put(Act::Release, x_ - seenX_, y_ - seenY_); break;
        case State::Scrolling:
            if (trail_.size() > 1 && t - trail_.back().t < kStill) {
                const Spot &a = trail_.front(), &b = trail_.back();
                const float dt = float(std::max(0.016, b.t - a.t));
                vx_ = lockY_ ? 0 : std::clamp((b.x - a.x) / dt, -5000.0f, 5000.0f);
                vy_ = lockX_ ? 0 : std::clamp((b.y - a.y) / dt, -5000.0f, 5000.0f);
                last_ = t;
            }
            break;
        default: break;
    }
}

bool Fingers::take(const Event& e) {
    if (e.kind == Event::Lost) {
        if (state_ == State::Holding) put(Act::Release, x_ - seenX_, y_ - seenY_);
        fingers_.clear(), keys_.clear();
        state_ = State::Idle;
        leave_ = 1;
        return false;
    }
    const auto it = std::find_if(fingers_.begin(), fingers_.end(), [&](const Key& f) { return f.id == e.id; });
    if (e.kind == Event::Down) {
        if (it != fingers_.end()) return false;
        fingers_.push_back({e.id, e.x, e.y});
        if (state_ == State::Keys) return keys_.push_back(fingers_.back()), false;
        if (fingers_.size() == 1) {
            caught_ = std::hypot(vx_, vy_) > 60;
            vx_ = vy_ = 0;
            state_ = State::Waiting;
            known_ = lockX_ = lockY_ = false;
            x0_ = x_ = e.x, y0_ = y_ = e.y, t0_ = e.t;
            seenX_ = seenY_ = 0;
            leave_ = 0;
            put(Act::Point, e.x, e.y);
            return true;
        }
        if (fingers_.size() == 2 && (state_ == State::Waiting || state_ == State::Scrolling)) {
            if (state_ == State::Waiting) put(Act::Leave, x_, y_);
            state_ = State::Two;
            middle(seenX_, seenY_, gap_);
        }
        return false;
    }
    if (it == fingers_.end()) return false;
    if (e.kind == Event::Move) {
        it->x = e.x, it->y = e.y;
        if (state_ == State::Keys) {
            for (Key& k : keys_)
                if (k.id == e.id) k = *it;
        } else if (state_ == State::Two && it - fingers_.begin() < 2) {
            float x, y, gap;
            middle(x, y, gap);
            put(Act::Pan, x0_, y0_, x - seenX_, y - seenY_);
            if (gap_ > 1 && gap > 1) put(Act::Zoom, x, y, gap / gap_);
            seenX_ = x, seenY_ = y, gap_ = gap;
        } else if (it == fingers_.begin()) {
            x_ = e.x, y_ = e.y;
            moved(e.t);
        }
        return false;
    }
    // Se levanta uno.
    const bool first = it == fingers_.begin();
    fingers_.erase(it);
    std::erase_if(keys_, [&](const Key& k) { return k.id == e.id; });
    if (state_ == State::Two && fingers_.size() < 2) {  // sigue desplazando con el que queda
        lockX_ = lockY_ = false;
        if (!fingers_.empty()) x_ = fingers_[0].x, y_ = fingers_[0].y;
        scrollFrom(x_, y_);
    } else if (state_ == State::Two) {
        middle(seenX_, seenY_, gap_);
    } else if (first && state_ != State::Keys) {
        lifted(e.t);
        state_ = State::Spent;
    }
    if (fingers_.empty()) state_ = State::Idle, leave_ = 3;  // antes, que la interfaz acabe de atender el toque
    return false;
}

const std::vector<Act>& Fingers::step(double t, const std::function<Under(float, float)>& under) {
    acts_.clear();
    if (!known_) {
        known_ = true;
        what_ = under(x0_, y0_);
        if (what_ == Under::Grab) put(Act::Press, x0_, y0_), state_ = State::Holding;
        else if (what_ == Under::Keys) keys_ = fingers_, state_ = State::Keys;
    }
    while (!queue_.empty()) {
        const Event e = queue_.front();
        queue_.pop_front();
        if (take(e)) break;
    }
    if (state_ == State::Waiting && known_ && t - t0_ >= kHold) {
        put(Act::Hold, x0_, y0_);
        if (what_ != Under::Page) {  // en un deslizador también: hay quien apoya el dedo, piensa y luego lo mueve
            put(Act::Press, x0_, y0_);
            seenX_ = seenY_ = 0;
            state_ = State::Holding;
        } else {
            state_ = State::Spent;
        }
    }
    if (fingers_.empty() && (vx_ != 0 || vy_ != 0)) {
        const float dt = float(std::clamp(t - last_, 0.0, 0.05)), k = std::exp(-dt / float(kFling));
        put(Act::Pan, x0_, y0_, vx_ * dt, vy_ * dt);
        vx_ *= k, vy_ *= k;
        last_ = t;
        if (std::hypot(vx_, vy_) < 20) vx_ = vy_ = 0;
    }
    if (leave_ > 0 && fingers_.empty() && --leave_ == 0) put(Act::Leave, x_, y_);
    return acts_;
}

}  // namespace surge::touch
