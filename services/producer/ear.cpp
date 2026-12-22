#include "services/producer/ear.h"

#include <algorithm>
#include <cmath>
#include <complex>

#include "dsp/effects/fx_processor.h"
#include "dsp/restore/restore.h"
#include "engine/rendering/render_graph.h"
#include "services/export/exporter.h"

namespace surge::ear {
namespace {

constexpr int kWindow = 2048, kHop = 1024;
using Cf = std::complex<float>;

double powerDb(double p) { return p > 1e-20 ? 10 * std::log10(p) : -200.0; }

const std::vector<float>& window() {
    static const std::vector<float> w = [] {
        std::vector<float> v(kWindow);
        for (int i = 0; i < kWindow; ++i) v[size_t(i)] = float(0.5 - 0.5 * std::cos(2 * 3.14159265358979 * i / kWindow));
        return v;
    }();
    return w;
}

}  // namespace

// ------------------------------------------------------------------------------------------------------------------ Tomar notas

struct Ear::State {
    KBiquad shelf[2], cut[2];
    double both = 0, mono = 0;    // lo que va del tramo de 100 ms
    int filled = 0, block = 4800;
    std::vector<Cf> wait, fft;    // izquierda y derecha en un número complejo: una sola transformada para las dos
    std::vector<int> octave;      // a qué octava va cada raya; -1: a ninguna
    Heard out;
};

Ear::Ear(int rate) : s_(new State) {
    State& s = *s_;
    s.out.rate = rate;
    s.out.hop = kHop;
    s.block = std::max(1, rate / 10);
    for (int c = 0; c < 2; ++c) kWeighting(rate, s.shelf[c], s.cut[c]);
    s.wait.assign((kWindow - kHop) / 2, Cf{});   // la ventana, centrada en su tramo
    s.fft.resize(kWindow);
    s.octave.assign(kWindow / 2 + 1, -1);
    for (int k = 1; k <= kWindow / 2; ++k)
        if (const int o = int(std::floor(std::log2(double(k) * rate / kWindow / 63.0) + 0.5)); o >= 0 && o < kOctaves) s.octave[size_t(k)] = o;
}
Ear::~Ear() = default;

void Ear::hear(const float* l, const float* r, int frames) {
    State& s = *s_;
    for (int i = 0; i < frames; ++i) {
        const double a = s.cut[0].process(s.shelf[0].process(l[i])), b = s.cut[1].process(s.shelf[1].process(r[i]));
        s.both += a * a + b * b;
        s.mono += 0.5 * (a + b) * (a + b);
        if (++s.filled < s.block) continue;
        s.out.power.push_back(float(s.both / s.block));
        s.out.mono.push_back(float(s.mono / s.block));
        s.both = s.mono = 0;
        s.filled = 0;
    }
    for (int i = 0; i < frames; ++i) s.wait.emplace_back(l[i], r[i]);
    size_t at = 0;
    for (; at + kWindow <= s.wait.size(); at += kHop) {
        for (int i = 0; i < kWindow; ++i) s.fft[size_t(i)] = s.wait[at + size_t(i)] * window()[size_t(i)];
        restore::fft(s.fft.data(), kWindow, false);
        std::array<float, kOctaves> band{};
        const float scale = 2.0f / float(kWindow) / float(kWindow);
        for (int k = 1; k <= kWindow / 2; ++k)
            if (const int o = s.octave[size_t(k)]; o >= 0) band[size_t(o)] += scale * (std::norm(s.fft[size_t(k)]) + std::norm(s.fft[size_t(kWindow - k)]));
        s.out.band.push_back(band);
    }
    s.wait.erase(s.wait.begin(), s.wait.begin() + long(at));
}

Heard Ear::finish() { return std::move(s_->out); }

double lufs(const std::vector<float>& power, double from, double to) {
    // Bloques de 400 ms cada 100 ms, con las dos compuertas de la norma: -70 LUFS y 10 LU por debajo de la media.
    const size_t a = size_t(std::clamp(from * 10, 0.0, double(power.size()))), z = size_t(std::clamp(to * 10, 0.0, double(power.size())));
    std::vector<double> blocks;
    double sum = 0;
    for (size_t i = a; i + 4 <= z; ++i) {
        const double p = (double(power[i]) + double(power[i + 1]) + double(power[i + 2]) + double(power[i + 3])) / 4;
        if (powerDb(p) - 0.691 > -70) blocks.push_back(p), sum += p;
    }
    if (blocks.empty()) return -200;
    const double gate = 0.1 * sum / double(blocks.size());
    double loud = 0;
    int n = 0;
    for (const double p : blocks)
        if (p > gate) loud += p, ++n;
    return n ? powerDb(loud / n) - 0.691 : -200;
}

// ---------------------------------------------------------------------------------------------------------- Cuánto se entiende la voz

Clarity clarity(const Heard& voice, const Heard& rest, double voiceDb) {
    static constexpr double kMatters[6] = {0.0617, 0.1671, 0.2373, 0.2648, 0.2142, 0.0549};   // de 250 Hz a 8 kHz
    static constexpr size_t kFirst = 2;
    Clarity c;
    const size_t n = std::min(voice.band.size(), rest.band.size());
    std::vector<float> loud(n);
    for (size_t i = 0; i < n; ++i)
        for (size_t k = 0; k < 6; ++k) loud[i] += voice.band[i][k + kFirst];
    const float top = n ? *std::max_element(loud.begin(), loud.end()) : 0.0f;
    if (top < 1e-10f) return c;
    const double gain = std::pow(10.0, voiceDb / 10), dt = double(voice.hop) / voice.rate;
    double sum = 0, octave[6] = {}, from = -1, last = 0;
    size_t count = 0;
    const auto close = [&] {
        if (from >= 0 && last - from > 1.0) c.lost.push_back({from, last});
        from = -1;
    };
    for (size_t i = 0; i < n; ++i) {
        if (loud[i] < top * 1e-3f) continue;   // ahí no canta
        double here = 0;
        for (size_t k = 0; k < 6; ++k) {
            const double over = powerDb(double(voice.band[i][k + kFirst]) * gain) - powerDb(double(rest.band[i][k + kFirst])), q = std::clamp((over + 15) / 30, 0.0, 1.0);
            here += kMatters[k] * q;
            octave[k] += q;
        }
        sum += here;
        ++count;
        if (here >= 0.30) continue;
        const double t = double(i) * dt;
        if (from >= 0 && t - last > 0.6) close();
        if (from < 0) from = t;
        last = t;
    }
    close();
    if (double(count) * dt < 1.0) return c;   // menos de un segundo de voz no dice nada
    c.ok = true;
    c.index = sum / double(count);
    c.worst = int(std::min_element(octave + 1, octave + 5) - octave) + int(kFirst);   // las que llevan las palabras
    return c;
}

Colour colour(const Heard& h) {
    double e[kOctaves] = {};
    for (const auto& b : h.band)
        for (size_t k = 0; k < size_t(kOctaves); ++k) e[k] += double(b[k]);
    const auto level = [&](int k) { return powerDb(e[k]) - 3.0 * (4 - k); };
    const double middle = (level(3) + level(4) + level(5)) / 3;
    return {(level(0) + level(1)) / 2 - middle, (level(6) + level(7)) / 2 - middle};
}

// --------------------------------------------------------------------------------------------------------------- La canción entera

std::vector<std::string> voices(const Project& p) {
    std::vector<std::string> out;
    for (const Track& t : p.tracks)
        if (isVocalRole(t.role) && !t.isInstrument() && !t.mute && std::any_of(t.clips.begin(), t.clips.end(), [](const Clip& c) { return !c.muted; })) out.push_back(t.id);
    return out;
}

struct Listener::State {
    struct Line {   // una de las mezclas que suenan a la vez
        std::shared_ptr<RenderGraph> graph;
        std::unique_ptr<OfflineMix> mix;
        std::vector<float> l = std::vector<float>(OfflineMix::kBlock), r = l;
        void open(const Project& p, const MediaPool& pool) {
            TrackSlots slots;
            graph = buildRenderGraph(p, pool, slots);
        }
        void start(int64_t end) {
            if (graph) mix = std::make_unique<OfflineMix>(*graph, 0, end);
        }
        int read() { return mix ? mix->read(l.data(), r.data()) : 0; }
    };
    State(int rate, double bpm) : ctx{bpm}, mixEar(rate), voiceEar(rate), restEar(rate), meter(rate, 2) {}
    Line plain, voice;
    Line master;   // solo si el máster lleva un complemento de fuera
    // El máster se pone encima de lo que ya se está oyendo, para no hacer la mezcla dos veces.
    std::vector<std::pair<std::unique_ptr<FxProcessor>, FxParams>> chain;
    FxContext ctx;
    float gain = 1;
    int64_t end = 0, at = 0;
    Ear mixEar, voiceEar, restEar;
    LevelMeter meter;
};

Listener::Listener(const Project& p, const MediaPool& pool) : s_(new State(p.sampleRate, p.bpm)) {
    State& s = *s_;
    if (p.contentEnd() <= 0) return;
    Project q = p;
    for (Track& t : q.tracks) t.solo = false;
    if (std::any_of(q.masterInserts.begin(), q.masterInserts.end(), [](const Effect& e) { return e.type == FxType::Plugin && e.enabled; })) {
        s.master.open(q, pool);
    } else {
        for (const Effect& e : q.masterInserts)
            if (auto fx = e.enabled ? createFxProcessor(e.type, p.sampleRate) : nullptr) fx->reset(), s.chain.emplace_back(std::move(fx), e.params);
    }
    s.gain = float(std::pow(10.0, double(q.masterVolumeDb) / 20));
    q.masterInserts.clear();
    q.masterVolumeDb = 0;
    s.plain.open(q, pool);
    if (const std::vector<std::string> v = voices(q); !v.empty()) {
        for (Track& t : q.tracks) t.mute = std::find(v.begin(), v.end(), t.id) == v.end();
        s.voice.open(q, pool);
    }
    s.end = p.contentEnd() + s.plain.graph->tailFrames;
    for (State::Line* x : {&s.plain, &s.voice, &s.master}) x->start(s.end);
}
Listener::~Listener() = default;

double Listener::progress() const { return s_->end > 0 ? double(s_->at) / double(s_->end) : 1.0; }

bool Listener::step() {
    State& s = *s_;
    const int n = s.plain.read();
    if (n <= 0) return false;
    if (s.voice.mix) {   // lo demás es lo que queda al quitar la voz: así cuenta también lo que se aparta para dejarle sitio
        s.voice.read();
        s.voiceEar.hear(s.voice.l.data(), s.voice.r.data(), n);
        for (int i = 0; i < n; ++i) s.voice.l[size_t(i)] = s.plain.l[size_t(i)] - s.voice.l[size_t(i)], s.voice.r[size_t(i)] = s.plain.r[size_t(i)] - s.voice.r[size_t(i)];
        s.restEar.hear(s.voice.l.data(), s.voice.r.data(), n);
    }
    if (s.master.mix) {
        s.master.read();
    } else {
        for (auto& [fx, params] : s.chain) fx->process(s.plain.l.data(), s.plain.r.data(), n, params, s.ctx);
        for (int i = 0; i < n; ++i) s.plain.l[size_t(i)] *= s.gain, s.plain.r[size_t(i)] *= s.gain;
    }
    const State::Line& out = s.master.mix ? s.master : s.plain;
    const float* const both[2] = {out.l.data(), out.r.data()};
    s.meter.process(both, n);
    s.mixEar.hear(both[0], both[1], n);
    s.at += n;
    return true;
}

Song Listener::finish() {
    State& s = *s_;
    Song out;
    out.sung = s.voice.mix != nullptr;
    out.level = s.meter.finish();
    out.mix = s.mixEar.finish();
    out.voice = s.voiceEar.finish();
    out.rest = s.restEar.finish();
    return out;
}

}  // namespace surge::ear
