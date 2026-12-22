#include "services/stretch/clip_render.h"

#include <algorithm>

#include "dsp/stretch/stretch.h"
#include "services/smartedit/smart_edit.h"

namespace surge::stretch {

std::shared_ptr<AudioBuffer> renderClip(const AudioBuffer& source, const ClipStretch& s,
                                        const std::function<bool(float)>& progress) {
    const int channels = source.numChannels();
    if (channels <= 0 || source.frames <= 0) return nullptr;
    Channels in(static_cast<size_t>(channels));
    for (int c = 0; c < channels; ++c) {
        in[size_t(c)].assign(source.channel(c), source.channel(c) + source.frames);
        if (s.reverse) std::reverse(in[size_t(c)].begin(), in[size_t(c)].end());
    }
    Params p;
    p.ratio = s.ratio;
    p.semitones = s.semitones;
    p.mode = s.mode == 1 ? Mode::Voice : s.mode == 2 ? Mode::Tape : Mode::Rhythm;
    const bool works = p.ratio != 1.0 || (p.semitones != 0.0 && p.mode != Mode::Tape);
    if (works && p.mode == Mode::Rhythm) {
        std::vector<float> mono(static_cast<size_t>(source.frames), 0.0f);
        for (const auto& x : in)
            for (size_t i = 0; i < mono.size(); ++i) mono[i] += x[i] / float(channels);
        p.transients = smartedit::transients(mono.data(), source.frames, source.sampleRate, {});
    }
    Channels out = works ? process(std::move(in), source.sampleRate, p, progress) : std::move(in);
    if (out.empty() || out[0].empty()) return nullptr;
    auto r = std::make_shared<AudioBuffer>();
    r->sampleRate = source.sampleRate;
    r->frames = int64_t(out[0].size());
    r->channels = std::move(out);
    return r;
}

int modeForRole(TrackRole role) {
    switch (role) {
        case TrackRole::LeadVocal:
        case TrackRole::SecondVocal:
        case TrackRole::Doubles:
        case TrackRole::Harmonies:
        case TrackRole::Adlibs: return 1;
        default: return 0;
    }
}

}  // namespace surge::stretch
