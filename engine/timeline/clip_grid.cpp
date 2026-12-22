#include "engine/timeline/clip_grid.h"

#include <algorithm>
#include <cmath>

namespace surge::edit {

int64_t snapMove(int64_t start, int64_t delta, double grid, double magnet) {
    const double raw = double(start) + double(delta);
    if (grid <= 1) return std::max<int64_t>(0, std::llround(raw));
    const double line = std::round(raw / grid) * grid;
    const bool onGrid = std::fabs(double(start) - std::round(double(start) / grid) * grid) <= 1;
    const double steps = double(start) + std::round(double(delta) / grid) * grid;
    const double toLine = std::fabs(raw - line);
    const bool stick = onGrid || (toLine < magnet && toLine < std::fabs(raw - steps));
    return std::max<int64_t>(0, std::llround(stick ? line : steps));
}

int64_t alignToGrid(int64_t clipStart, int64_t fileStart, double down, double beat, double bar, int sampleRate) {
    if (beat <= 0 || bar <= 0) return 0;
    const double phase = std::fabs(down - std::round(down / beat) * beat);
    const bool loop = phase < 0.035 * sampleRate;
    const double unit = loop ? beat : bar, at = double(fileStart) + (loop ? 0 : down);
    int64_t shift = std::llround(std::round(at / unit) * unit - at);
    while (clipStart + shift < 0) shift += std::llround(unit);
    return shift;
}

double tempoRatio(double from, double to) {
    if (from <= 0 || to <= 0) return 1;
    double k = from / to;
    while (k > 1.4142135623730951) k /= 2;
    while (k < 0.7071067811865476) k *= 2;
    return k;
}

int64_t repeatPeriod(int64_t length, double beat, double bar, double grid) {
    const double n = double(length);
    if (n <= 0 || beat <= 0 || bar <= 0) return std::max<int64_t>(0, length);
    const double tail = n >= bar ? std::min(beat, n / 4) : 0.1 * n;
    const double unit = n >= 0.75 * bar ? bar : grid > 1 ? grid : beat;
    return std::llround(std::max(1.0, std::ceil((n - tail) / unit - 1e-9)) * unit);
}

std::vector<std::string> repeatClips(Project& p, const std::vector<std::string>& ids, int times, int64_t period) {
    std::vector<std::string> made;
    const ClipClipboard cb = copyClips(p, ids);
    if (cb.empty() || period <= 0) return made;
    int64_t first = INT64_MAX;
    int top = INT32_MAX;
    for (const std::string& id : ids) {
        const Clip* c = p.findClip(id);
        if (!c) continue;
        first = std::min(first, c->start);
        top = std::min(top, trackIndexOfClip(p, id));
    }
    for (int n = 1; n <= times; ++n) {
        const auto now = pasteClips(p, cb, top, first + period * n);
        made.insert(made.end(), now.begin(), now.end());
    }
    return made;
}

}  // namespace surge::edit
