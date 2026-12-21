#pragma once
#include <cmath>
#include <memory>

#include "engine/audio/audio_buffer.h"
#include "engine/timeline/project.h"
#include "services/util/paths.h"

namespace surgetest {

inline std::shared_ptr<surge::AudioBuffer> sine(int channels, int64_t frames, int sr, double hz, float amp) {
    auto b = std::make_shared<surge::AudioBuffer>();
    b->allocate(channels, frames, sr);
    for (int c = 0; c < channels; ++c)
        for (int64_t i = 0; i < frames; ++i)
            b->channels[size_t(c)][size_t(i)] = amp * float(std::sin(2.0 * 3.14159265358979 * hz * double(i) / sr + c * 0.5));
    return b;
}

inline std::shared_ptr<surge::AudioBuffer> constant(int channels, int64_t frames, int sr, float v) {
    auto b = std::make_shared<surge::AudioBuffer>();
    b->allocate(channels, frames, sr);
    for (auto& ch : b->channels)
        for (auto& x : ch) x = v;
    return b;
}

inline std::shared_ptr<surge::MediaItem> mediaFrom(std::shared_ptr<surge::AudioBuffer> b, const std::string& name) {
    auto m = std::make_shared<surge::MediaItem>();
    m->id = surge::newId();
    m->name = name;
    m->path = "/tmp/" + name;
    m->buffer = b;
    m->info.ok = true;
    m->info.sampleRate = b->sampleRate;
    m->info.channels = b->numChannels();
    m->info.frames = b->frames;
    return m;
}

inline surge::fs::path tempDir(const std::string& sub) {
    auto d = surge::fs::temp_directory_path() / "surge_tests" / surge::pathFromUtf8(sub);
    std::error_code ec;
    surge::fs::remove_all(d, ec);
    surge::fs::create_directories(d, ec);
    return d;
}

}  // namespace surgetest
