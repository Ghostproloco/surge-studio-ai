#include "services/tune/clip_tune.h"

#include <algorithm>
#include <cstdio>

#include "dsp/pitch/psola.h"

namespace surge::tune {

std::vector<float> monoRegion(const AudioBuffer& src, int64_t offset, int64_t length) {
    std::vector<float> mono(static_cast<size_t>(std::max<int64_t>(0, length)), 0.0f);
    const int ch = src.numChannels();
    if (ch <= 0 || length <= 0) return mono;
    const int64_t a = std::clamp<int64_t>(offset, 0, src.frames);
    const int64_t b = std::clamp<int64_t>(offset + length, 0, src.frames);
    const float g = 1.0f / float(ch);
    for (int c = 0; c < ch; ++c) {
        const float* x = src.channel(c);
        for (int64_t i = a; i < b; ++i) mono[size_t(i - offset)] += x[i] * g;
    }
    return mono;
}

bool analyzeRegion(const AudioBuffer& src, int64_t offset, int64_t length, Analysis& out,
                   const std::function<bool(float)>& progress) {
    out = Analysis{};
    if (length <= 0) return false;
    std::vector<float> mono = monoRegion(src, offset, length);
    bool cancelled = false;
    out.track = pitch::analyze(mono.data(), length, src.sampleRate, [&](float f) {
        if (progress && !progress(f)) {
            cancelled = true;
            return false;
        }
        return true;
    });
    if (cancelled) return false;
    out.notes = pitch::segmentNotes(out.track);
    out.key = pitch::detectKey(out.track, out.notes);
    return true;
}

std::vector<TuneNote> toTuneNotes(const std::vector<pitch::Note>& notes) {
    std::vector<TuneNote> r;
    r.reserve(notes.size());
    for (auto& n : notes) r.push_back({n.first, n.last, n.center, n.target});
    return r;
}

std::vector<pitch::Note> toPitchNotes(const std::vector<TuneNote>& notes) {
    std::vector<pitch::Note> r;
    r.reserve(notes.size());
    for (auto& n : notes) {
        pitch::Note p;
        p.first = n.first;
        p.last = n.last;
        p.center = n.center;
        p.target = n.target;
        r.push_back(p);
    }
    return r;
}

std::vector<float> shiftCurve(const pitch::Track& track, const ClipTune& tu) {
    pitch::Correction c;
    c.amount = tu.amount;
    c.flatten = tu.flatten;
    c.transitionMs = tu.transitionMs;
    // Notas fuera del analisis (proyecto de otra frecuencia, datos danados) se descartan.
    std::vector<pitch::Note> notes;
    for (auto& n : toPitchNotes(tu.notes))
        if (n.first >= 0 && n.last < int(track.size()) && n.first <= n.last) notes.push_back(n);
    return pitch::correctionCurve(track, notes, c);
}

std::string tuneMediaId(const ClipTune& tu) {
    uint64_t h = 1469598103934665603ull;  // FNV-1a de 64 bits
    auto mix = [&](const void* data, size_t n) {
        const auto* b = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
    };
    mix(tu.sourceMediaId.data(), tu.sourceMediaId.size());
    mix(&tu.sourceOffset, sizeof tu.sourceOffset);
    mix(&tu.length, sizeof tu.length);
    mix(&tu.amount, sizeof tu.amount);
    mix(&tu.flatten, sizeof tu.flatten);
    mix(&tu.transitionMs, sizeof tu.transitionMs);
    for (const TuneNote& n : tu.notes) {
        mix(&n.first, sizeof n.first);
        mix(&n.last, sizeof n.last);
        mix(&n.center, sizeof n.center);
        mix(&n.target, sizeof n.target);
    }
    char buf[32];
    std::snprintf(buf, sizeof buf, "tune-%016llx", static_cast<unsigned long long>(h));
    return buf;
}

std::shared_ptr<AudioBuffer> renderTuned(const AudioBuffer& src, const ClipTune& tu, const pitch::Track* track,
                                         const std::function<bool(float)>& progress) {
    const int64_t len = tu.length;
    const int ch = src.numChannels();
    if (len <= 0 || ch <= 0) return nullptr;
    // Progreso: analisis 0..0.3 (si hace falta), calculo 0.3..1.
    pitch::Track own;
    if (!track) {
        Analysis a;
        if (!analyzeRegion(src, tu.sourceOffset, len, a, [&](float f) { return !progress || progress(0.3f * f); }))
            return nullptr;
        own = std::move(a.track);
        track = &own;
    }
    std::vector<float> shift = shiftCurve(*track, tu);

    // Region de cada canal (con silencio si se sale del audio).
    std::vector<std::vector<float>> in(static_cast<size_t>(ch), std::vector<float>(static_cast<size_t>(len), 0.0f));
    const int64_t a = std::clamp<int64_t>(tu.sourceOffset, 0, src.frames);
    const int64_t b = std::clamp<int64_t>(tu.sourceOffset + len, 0, src.frames);
    for (int c = 0; c < ch; ++c)
        if (b > a) std::copy(src.channel(c) + a, src.channel(c) + b, in[size_t(c)].begin() + (a - tu.sourceOffset));

    auto out = std::make_shared<AudioBuffer>();
    out->allocate(ch, len, src.sampleRate);
    std::vector<const float*> ip(static_cast<size_t>(ch));
    std::vector<float*> op(static_cast<size_t>(ch));
    for (int c = 0; c < ch; ++c) {
        ip[size_t(c)] = in[size_t(c)].data();
        op[size_t(c)] = out->channels[size_t(c)].data();
    }
    const float base = track == &own ? 0.3f : 0.0f;
    if (!pitch::renderShift(ip.data(), ch, len, src.sampleRate, *track, shift, op.data(),
                            [&](float f) { return !progress || progress(base + (1.0f - base) * f); }))
        return nullptr;
    return out;
}

}  // namespace surge::tune
