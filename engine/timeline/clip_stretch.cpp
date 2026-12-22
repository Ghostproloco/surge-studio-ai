#include "engine/timeline/clip_stretch.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace surge::edit {

int64_t stretchedFrames(int64_t sourceFrames, double ratio) {
    return std::max<int64_t>(1, std::llround(double(sourceFrames) * ratio));
}

std::string stretchMediaId(const ClipStretch& s) {
    if (s.empty() || s.neutral()) return {};
    uint64_t h = 1469598103934665603ull;  // FNV-1a de 64 bits
    auto mix = [&](const void* data, size_t n) {
        const auto* b = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
    };
    const double semitones = s.mode == 2 ? 0.0 : s.semitones;  // en cinta el tono lo da la velocidad
    const int32_t mode = s.mode, reverse = s.reverse ? 1 : 0;
    mix(s.sourceMediaId.data(), s.sourceMediaId.size());
    mix(&s.ratio, sizeof s.ratio);
    mix(&semitones, sizeof semitones);
    mix(&mode, sizeof mode);
    mix(&reverse, sizeof reverse);
    char buf[32];
    std::snprintf(buf, sizeof buf, "stre-%016llx", static_cast<unsigned long long>(h));
    return buf;
}

StretchSettings stretchSettings(const Clip& c) {
    if (c.stretch.empty()) return {};
    return {c.stretch.ratio, c.stretch.semitones, c.stretch.mode, c.stretch.reverse};
}

const std::string& stretchSource(const Clip& c) {
    if (!c.stretch.empty()) return c.stretch.sourceMediaId;
    return c.tune.empty() ? c.mediaId : c.tune.sourceMediaId;
}

namespace {

double pitchOf(const StretchSettings& s) {
    return s.mode == 2 ? -12.0 * std::log2(s.ratio) : s.semitones;
}

// Pone en el clip (o en su afinacion) el medio que sale del estirado. Si esta afinado, su audio se calcula despues.
void setStretchedMedia(Clip& c, const std::string& id) {
    if (c.tune.empty()) {
        c.mediaId = id;
        return;
    }
    c.tune.sourceMediaId = id;
    c.tune.tunedMediaId = "tune-de-" + id;  // aun sin calcular: tuneEnsureRendered pone el suyo
    c.mediaId = c.tune.active ? c.tune.tunedMediaId : id;
}

}  // namespace

void setBaseMedia(Clip& c, const std::string& mediaId) {
    if (c.stretch.empty()) {
        setStretchedMedia(c, mediaId);
        return;
    }
    if (c.stretch.sourceMediaId == mediaId) return;
    c.stretch.sourceMediaId = mediaId;
    c.stretch.stretchedMediaId = stretchMediaId(c.stretch);
    setStretchedMedia(c, c.stretch.stretchedMediaId);
}

namespace {

bool stretchNotes(Clip& c, const StretchSettings& to) {
    // El tono se limita para todas a la vez: los acordes no se deforman contra el borde.
    int up = int(std::lround(to.semitones));
    for (const MidiNote& n : c.notes) up = std::clamp(up, -n.pitch, 127 - n.pitch);
    if (to.ratio == 1.0 && up == 0 && !to.reverse) return false;
    auto scaled = [&](int64_t v) { return int64_t(std::llround(double(v) * to.ratio)); };
    const int64_t from = c.offset, until = c.offset + c.length;
    c.offset = scaled(from);
    c.length = std::max<int64_t>(1, scaled(until) - c.offset);
    c.fadeIn = std::min(scaled(c.fadeIn), c.length);
    c.fadeOut = std::min(scaled(c.fadeOut), c.length - c.fadeIn);
    for (MidiNote& n : c.notes) {
        int64_t a = n.start, b = n.start + n.length;
        if (to.reverse) {  // el tramo que se ve es el que se da la vuelta: lo de fuera sigue fuera
            const int64_t x = from + until - b;
            b = from + until - a;
            a = x;
        }
        n.start = scaled(a);
        n.length = std::max<int64_t>(1, scaled(b) - n.start);
        n.pitch += up;
    }
    return true;
}

}  // namespace

bool applyClipStretch(Project& p, const std::string& clipId, const StretchSettings& next, int64_t sourceFrames,
                      int analysisHop) {
    Clip* c = p.findClip(clipId);
    return c && stretchClip(*c, next, sourceFrames, analysisHop);
}

bool stretchClip(Clip& clip, const StretchSettings& want, int64_t sourceFrames, int analysisHop) {
    Clip* const c = &clip;
    if (c->length <= 0) return false;
    StretchSettings next = want;
    if (!std::isfinite(next.ratio) || !std::isfinite(next.semitones)) return false;
    next.ratio = std::clamp(next.ratio, kStretchMin, kStretchMax);
    next.semitones = std::clamp(next.semitones, -kPitchMax, kPitchMax);
    next.mode = std::clamp(next.mode, 0, 2);
    if (c->midi) return stretchNotes(*c, next);
    const StretchSettings old = stretchSettings(*c);
    if (next == old) return false;

    ClipStretch s = c->stretch;
    if (s.empty()) {
        s.sourceMediaId = stretchSource(*c);
        s.sourceFrames = sourceFrames;
    }
    if (s.sourceMediaId.empty() || s.sourceFrames <= 0) return false;
    const int64_t before = stretchedFrames(s.sourceFrames, old.ratio), after = stretchedFrames(s.sourceFrames, next.ratio);
    const double k = double(after) / double(before);
    const bool turn = next.reverse != old.reverse;
    // Un tramo [a, a + n) del medio de antes, en el de ahora.
    auto map = [&](int64_t a, int64_t n, int64_t& start, int64_t& length) {
        const double from = turn ? double(before - a - n) : double(a);
        start = std::clamp<int64_t>(std::llround(from * k), 0, after - 1);
        length = std::clamp<int64_t>(std::llround((from + double(n)) * k) - start, 1, after - start);
    };
    if (c->tune.empty()) {
        map(c->offset, c->length, c->offset, c->length);
    } else {
        ClipTune& t = c->tune;
        const int64_t offset = clipSourceOffset(*c), oldLength = t.length;
        int64_t from = 0, length = 0;
        map(offset, c->length, from, length);
        map(t.sourceOffset, t.length, t.sourceOffset, t.length);
        // El redondeo no puede dejar el clip fuera de su region afinada.
        from = std::clamp(from, t.sourceOffset, t.sourceOffset + t.length - 1);
        c->length = std::min(length, t.sourceOffset + t.length - from);
        c->offset = t.active ? from - t.sourceOffset : from;
        // Las notas van en saltos de analisis: el k esta centrado en la muestra k * hop de la region.
        const double hop = std::max(1, analysisHop), up = pitchOf(next) - pitchOf(old);
        const int last = int(double(t.length) / hop);
        for (TuneNote& n : t.notes) {
            double a = (n.first - 0.5) * hop, b = (n.last + 0.5) * hop;
            if (turn) {
                const double x = double(oldLength) - b;
                b = double(oldLength) - a;
                a = x;
            }
            n.first = std::clamp(int(std::lround(a * k / hop + 0.5)), 0, last);
            n.last = std::clamp(int(std::lround(b * k / hop - 0.5)), n.first, last);
            n.center = float(n.center + up);
            n.target = std::clamp(float(n.target + up), 0.0f, 127.0f);
        }
        if (turn) std::reverse(t.notes.begin(), t.notes.end());
    }
    if (turn) std::swap(c->fadeIn, c->fadeOut);
    c->fadeIn = std::clamp<int64_t>(std::llround(double(c->fadeIn) * k), 0, c->length);
    c->fadeOut = std::clamp<int64_t>(std::llround(double(c->fadeOut) * k), 0, c->length - c->fadeIn);

    s.ratio = next.ratio;
    s.semitones = next.semitones;
    s.mode = next.mode;
    s.reverse = next.reverse;
    if (s.neutral()) {
        setStretchedMedia(*c, s.sourceMediaId);
        c->stretch = ClipStretch{};
    } else {
        s.stretchedMediaId = stretchMediaId(s);
        c->stretch = s;
        setStretchedMedia(*c, s.stretchedMediaId);
    }
    return true;
}

SourceRange sourceRange(const Clip& c, int64_t from, int64_t to) {
    const int64_t base = clipSourceOffset(c) - c.start;
    double a = double(from + base), b = double(to + base);
    if (!c.stretch.empty()) {
        const int64_t total = stretchedFrames(c.stretch.sourceFrames, c.stretch.ratio);
        if (c.stretch.reverse) {
            const double x = double(total) - b;
            b = double(total) - a;
            a = x;
        }
        const double k = double(c.stretch.sourceFrames) / double(total);
        a *= k;
        b *= k;
    }
    const int64_t start = std::max<int64_t>(0, std::llround(a));
    return {start, std::max<int64_t>(0, std::llround(b) - start)};
}

}  // namespace surge::edit
