#include "engine/timeline/midi_edit.h"

#include <algorithm>
#include <cmath>

namespace surge::midi {

static void sanitize(MidiNote& n) {
    n.start = std::max<int64_t>(0, n.start);
    n.length = std::max<int64_t>(kMinNoteLength, n.length);
    n.pitch = std::clamp(n.pitch, 0, 127);
    n.velocity = std::clamp(n.velocity, 1, 127);
}

static std::vector<int> valid(const Clip& c, const std::vector<int>& idx) {
    std::vector<int> out;
    for (int i : idx)
        if (i >= 0 && i < int(c.notes.size()) && std::find(out.begin(), out.end(), i) == out.end()) out.push_back(i);
    return out;
}

int addNote(Clip& c, MidiNote n) {
    sanitize(n);
    c.notes.push_back(n);
    return int(c.notes.size()) - 1;
}

int deleteNotes(Clip& c, std::vector<int> idx) {
    idx = valid(c, idx);
    std::sort(idx.rbegin(), idx.rend());
    for (int i : idx) c.notes.erase(c.notes.begin() + i);
    return int(idx.size());
}

bool moveNotes(Clip& c, const std::vector<int>& idx0, int64_t dt, int dpitch) {
    const auto idx = valid(c, idx0);
    if (idx.empty()) return false;
    int64_t minStart = INT64_MAX;
    int minP = 127, maxP = 0;
    for (int i : idx) {
        minStart = std::min(minStart, c.notes[size_t(i)].start);
        minP = std::min(minP, c.notes[size_t(i)].pitch);
        maxP = std::max(maxP, c.notes[size_t(i)].pitch);
    }
    dt = std::max(dt, -minStart);
    dpitch = std::clamp(dpitch, -minP, 127 - maxP);
    if (dt == 0 && dpitch == 0) return false;
    for (int i : idx) {
        c.notes[size_t(i)].start += dt;
        c.notes[size_t(i)].pitch += dpitch;
    }
    return true;
}

bool resizeNotes(Clip& c, const std::vector<int>& idx0, int64_t dlen) {
    const auto idx = valid(c, idx0);
    bool any = false;
    for (int i : idx) {
        MidiNote& n = c.notes[size_t(i)];
        const int64_t l = std::max<int64_t>(kMinNoteLength, n.length + dlen);
        any = any || l != n.length;
        n.length = l;
    }
    return any;
}

bool setVelocity(Clip& c, const std::vector<int>& idx0, int velocity) {
    const auto idx = valid(c, idx0);
    velocity = std::clamp(velocity, 1, 127);
    bool any = false;
    for (int i : idx) {
        any = any || c.notes[size_t(i)].velocity != velocity;
        c.notes[size_t(i)].velocity = velocity;
    }
    return any;
}

bool paintVelocity(Clip& c, const std::vector<int>& only, int64_t t0, float v0, int64_t t1, float v1, int64_t near) {
    if (t1 < t0) std::swap(t0, t1), std::swap(v0, v1);
    bool any = false;
    for (int i : only.empty() ? allNotes(c) : valid(c, only)) {
        MidiNote& n = c.notes[size_t(i)];
        if (n.start < t0 - near || n.start > t1 + near) continue;
        const double at = t1 > t0 ? std::clamp(double(n.start - t0) / double(t1 - t0), 0.0, 1.0) : 1.0;
        const int v = std::clamp(int(std::lround(double(v0) + (double(v1) - double(v0)) * at)), 1, 127);
        any = any || n.velocity != v;
        n.velocity = v;
    }
    return any;
}

bool addVelocity(Clip& c, const std::vector<int>& idx0, int delta) {
    const auto idx = valid(c, idx0);
    bool any = false;
    for (int i : idx) {
        int& v = c.notes[size_t(i)].velocity;
        const int nv = std::clamp(v + delta, 1, 127);
        any = any || nv != v;
        v = nv;
    }
    return any;
}

// Punto de rejilla mas cercano (rejilla de la linea temporal, con origen absoluto 0).
static int64_t snapAbs(int64_t abs, int64_t grid) {
    const double q = std::floor(double(abs) / double(grid) + 0.5);
    return int64_t(q) * grid;
}

int quantizeNotes(Clip& c, const std::vector<int>& idx0, int64_t grid, float strength, bool ends) {
    if (grid <= 0) return 0;
    strength = std::clamp(strength, 0.0f, 1.0f);
    const auto idx = valid(c, idx0);
    const int64_t org = clipOrigin(c);
    int changed = 0;
    for (int i : idx) {
        MidiNote& n = c.notes[size_t(i)];
        const MidiNote before = n;
        const int64_t a = org + n.start;
        const int64_t endAbs = a + n.length;
        const int64_t qa = a + int64_t(std::llround(double(snapAbs(a, grid) - a) * strength));
        n.start = std::max<int64_t>(0, qa - org);
        // Sin 'ends' la nota conserva su duracion (se mueve entera).
        if (ends) {
            const int64_t e = endAbs + int64_t(std::llround(double(snapAbs(endAbs, grid) - endAbs) * strength));
            n.length = std::max<int64_t>(kMinNoteLength, e - (org + n.start));
            if (n.length < grid / 2 && strength >= 1.0f) n.length = std::max<int64_t>(kMinNoteLength, grid);
        }
        if (!(n == before)) ++changed;
    }
    return changed;
}

std::vector<int> notesInRect(const Clip& c, int64_t t0, int64_t t1, int p0, int p1) {
    if (t1 < t0) std::swap(t0, t1);
    if (p1 < p0) std::swap(p0, p1);
    std::vector<int> out;
    for (int i = 0; i < int(c.notes.size()); ++i) {
        const MidiNote& n = c.notes[size_t(i)];
        if (n.pitch < p0 || n.pitch > p1) continue;
        if (n.start + n.length <= t0 || n.start >= t1) continue;
        out.push_back(i);
    }
    return out;
}

int noteAt(const Clip& c, int64_t t, int pitch) {
    for (int i = int(c.notes.size()) - 1; i >= 0; --i) {
        const MidiNote& n = c.notes[size_t(i)];
        if (n.pitch == pitch && t >= n.start && t < n.start + n.length) return i;
    }
    return -1;
}

std::vector<int> allNotes(const Clip& c) {
    std::vector<int> out(c.notes.size());
    for (size_t i = 0; i < out.size(); ++i) out[i] = int(i);
    return out;
}

std::vector<AbsNote> audibleNotes(const Clip& c) {
    std::vector<AbsNote> out;
    const int64_t org = clipOrigin(c), cEnd = c.end();
    for (const MidiNote& n : c.notes) {
        const int64_t s = org + n.start;
        if (s < c.start || s >= cEnd || n.length <= 0) continue;
        out.push_back({s, std::min(cEnd, s + n.length), n.pitch, n.velocity, n.text});
    }
    std::sort(out.begin(), out.end(), [](const AbsNote& a, const AbsNote& b) {
        return a.start != b.start ? a.start < b.start : a.pitch < b.pitch;
    });
    return out;
}

void fitClipToNotes(Clip& c, int64_t minLength) {
    int64_t e = c.start + std::max<int64_t>(1, minLength);
    const int64_t org = clipOrigin(c);
    for (const MidiNote& n : c.notes) e = std::max(e, org + n.start + n.length);
    c.length = e - c.start;
}

}  // namespace surge::midi
