// Ayudas musicales del compositor: acordes, escala local y notas.
#include <algorithm>
#include <cstdlib>

#include "services/beat/beat_internal.h"

namespace surge::beat {

namespace {
int pc(int pitch) { return ((pitch % 12) + 12) % 12; }
}  // namespace

int Ctx::loopTicks() const {
    int t = 0;
    for (int d : plan.chordTicks) t += d;
    return std::max(t, bar);
}

int Ctx::chordIndexAt(int tick) const {
    if (plan.chords.empty()) return 0;
    int t = tick % loopTicks();
    for (size_t i = 0; i < plan.chordTicks.size(); ++i) {
        if (t < plan.chordTicks[i]) return int(i);
        t -= plan.chordTicks[i];
    }
    return int(plan.chords.size()) - 1;
}

int Ctx::chordStart(int index) const {
    int t = 0;
    for (int i = 0; i < index && i < int(plan.chordTicks.size()); ++i) t += plan.chordTicks[size_t(i)];
    return t;
}

bool chordHas(const Chord& c, int pitch) {
    for (int p : compose::chordPitchClasses(c))
        if (p == pc(pitch)) return true;
    return false;
}

bool Ctx::allowed(int pitch, const Chord& c) const { return inScale(pitch) || chordHas(c, pitch); }

// La escala que se usa ENCIMA de un acorde. Si el acorde trae una nota de fuera (la sensible del V en menor, la sexta
// bemol del iv prestado), esa nota sustituye a su vecina del mismo nombre: las dos a la vez chocan.
uint32_t localMask(const Ctx& c, const Chord& ch) {
    uint32_t m = c.mask;
    const std::vector<int> iv = compose::chordIntervals(ch.quality);
    for (int i : iv) {
        const int p = pc(ch.root + i);
        if ((c.mask >> p) & 1u) continue;
        // Tercera y septima mayores y quinta aumentada suben la nota de la escala; lo demas la baja.
        const bool raised = i == 4 || i == 11 || i == 8;
        const int twin = pc(raised ? p - 1 : p + 1);
        if (!chordHas(ch, twin)) m &= ~(1u << twin);
        m |= 1u << p;
    }
    return m;
}

int nearestChordTone(const Chord& c, int pitch, int lo, int hi) {
    int best = pitch, bestD = 1000;
    for (int p = lo; p <= hi; ++p) {
        if (!chordHas(c, p)) continue;
        const int d = std::abs(p - pitch) * 2 + (p > pitch ? 1 : 0);  // en empate, la de abajo
        if (d < bestD) {
            bestD = d;
            best = p;
        }
    }
    return best;
}

int maskStep(uint32_t mask, int pitch, int steps) {
    if ((mask & 0xFFFu) == 0) return pitch + steps * 2;
    int p = pitch;
    // Si la nota no esta en la escala, el primer paso la lleva dentro.
    const int dir = steps >= 0 ? 1 : -1;
    int n = std::abs(steps);
    while (n > 0) {
        p += dir;
        if ((mask >> pc(p)) & 1u) --n;
    }
    return p;
}
int scaleStep(const Ctx& c, int pitch, int steps) { return maskStep(c.mask, pitch, steps); }

int maskSnap(uint32_t mask, int pitch) {
    for (int d = 0; d < 12; ++d) {
        if ((mask >> pc(pitch - d)) & 1u) return pitch - d;
        if ((mask >> pc(pitch + d)) & 1u) return pitch + d;
    }
    return pitch;
}
int snapToScale(const Ctx& c, int pitch) { return maskSnap(c.mask, pitch); }

void addNote(std::vector<Note>& v, int start, int length, int pitch, int vel, bool chromatic) {
    if (start < 0 || length <= 0) return;
    Note n;
    n.start = start;
    n.length = length;
    n.pitch = std::clamp(pitch, 0, 127);
    n.velocity = std::clamp(vel, 1, 127);
    n.chromatic = chromatic;
    v.push_back(n);
}

PartPlan& partOf(BeatPlan& p, Part part) {
    for (PartPlan& x : p.parts)
        if (x.part == part) return x;
    PartPlan n;
    n.part = part;
    n.notes.resize(p.sections.size());
    p.parts.push_back(std::move(n));
    return p.parts.back();
}
bool hasPart(const BeatPlan& p, Part part) { return p.find(part) != nullptr; }
const PartPlan* BeatPlan::find(Part p) const {
    for (const PartPlan& x : parts)
        if (x.part == p) return &x;
    return nullptr;
}

}  // namespace surge::beat
