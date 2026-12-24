#include "services/music_ai/music_judge.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>

#include "dsp/analysis/loudness.h"
#include "dsp/util/fft.h"

namespace surge::musicai {

namespace {

constexpr int kSize = 2048;   // 43 ms a 48 kHz
constexpr int kHop = 256;     // 5,3 ms: lo que hace falta para oir si un golpe llega tarde
constexpr int kBands = 24;
constexpr int kNoteSize = 8192, kNoteHop = 4096;   // para distinguir dos notas graves vecinas (13 Hz) hace falta oir mas rato
constexpr double kPi = 3.14159265358979323846;

struct Heard {
    std::vector<float> hits;                          // cuanto entra de nuevo en cada paso
    std::vector<std::array<float, 12>> notes;         // cuanto suena cada nota, cada 'noteStep' segundos
    std::vector<float> level;                         // dB de cada paso
    double highs = 0, total = 0;
    double step = 0, noteStep = 0;                    // segundos por paso
};

std::vector<float> hann(int n) {
    std::vector<float> w(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) w[size_t(i)] = float(0.5 - 0.5 * std::cos(2 * kPi * i / n));
    return w;
}

// De 130 a 2100 Hz, donde estan los acordes: por debajo manda el 808 y por encima, los platos.
std::vector<std::array<float, 12>> notesOf(const AudioBuffer& a) {
    std::vector<std::array<float, 12>> out;
    if (a.channels.empty() || a.frames < kNoteSize) return out;
    const dsp::Fft fft(kNoteSize);
    const std::vector<float> window = hann(kNoteSize);
    std::vector<std::pair<int, int>> bins;
    for (int k = 1; k < kNoteSize / 2; ++k) {
        const double hz = double(k) * a.sampleRate / kNoteSize, note = 69 + 12 * std::log2(hz / 440.0);
        if (hz > 130 && hz < 2100 && std::fabs(note - std::round(note)) < 0.35) bins.emplace_back(k, (int(std::lround(note)) % 12 + 12) % 12);
    }
    const float *l = a.channel(0), *r = a.channel(a.numChannels() > 1 ? 1 : 0);
    std::vector<std::complex<float>> x(static_cast<size_t>(kNoteSize));
    for (int64_t at = 0; at + kNoteSize <= a.frames; at += kNoteHop) {
        for (int i = 0; i < kNoteSize; ++i) x[size_t(i)] = 0.5f * (l[at + i] + r[at + i]) * window[size_t(i)];
        fft.forward(x.data());
        std::array<float, 12> c{};
        for (const auto& [k, p] : bins) c[size_t(p)] += std::sqrt(std::norm(x[size_t(k)]));
        out.push_back(c);
    }
    return out;
}

Heard listen(const AudioBuffer& a) {
    Heard h;
    h.step = double(kHop) / a.sampleRate;
    if (a.channels.empty() || a.frames < kSize) return h;
    h.notes = notesOf(a);
    h.noteStep = double(kNoteHop) / a.sampleRate;
    const dsp::Fft fft(kSize);
    const std::vector<float> window = hann(kSize);
    std::array<int, kBands + 1> edge{};
    for (int b = 0; b <= kBands; ++b) edge[size_t(b)] = std::clamp(int(40.0 * std::pow(16000.0 / 40.0, double(b) / kBands) * kSize / a.sampleRate), 1, kSize / 2 - 1);
    const float *l = a.channel(0), *r = a.channel(a.numChannels() > 1 ? 1 : 0);
    const int64_t steps = (a.frames - kSize) / kHop + 1;
    std::vector<std::complex<float>> x(static_cast<size_t>(kSize));
    std::array<float, kBands> last{};
    const int hi = std::min(kSize / 2 - 1, int(4000.0 * kSize / a.sampleRate));
    h.hits.reserve(size_t(steps));
    h.level.reserve(size_t(steps));
    for (int64_t n = 0; n < steps; ++n) {
        double power = 0;
        for (int i = 0; i < kSize; ++i) {
            const float v = 0.5f * (l[n * kHop + i] + r[n * kHop + i]);
            power += double(v) * v;
            x[size_t(i)] = v * window[size_t(i)];
        }
        fft.forward(x.data());
        float hit = 0;
        for (int b = 0; b < kBands; ++b) {
            float e = 0;
            for (int k = edge[size_t(b)]; k < std::max(edge[size_t(b)] + 1, edge[size_t(b) + 1]); ++k) e += std::norm(x[size_t(k)]);
            const float db = std::log10(e + 1e-4f);
            if (n > 0) hit += std::max(0.0f, db - last[size_t(b)]);
            last[size_t(b)] = db;
        }
        h.hits.push_back(hit);
        h.level.push_back(float(10 * std::log10(power / kSize + 1e-12)));
        for (int k = 1; k < kSize / 2; ++k) {
            const double e = std::norm(x[size_t(k)]);
            h.total += e;
            if (k > hi) h.highs += e;
        }
    }
    // Un golpe es lo que sobresale de lo que hay alrededor (200 ms), no el siseo de fondo.
    const int around = std::max(1, int(0.1 / h.step));
    std::vector<double> sum(h.hits.size() + 1, 0.0);
    for (size_t i = 0; i < h.hits.size(); ++i) sum[i + 1] = sum[i] + h.hits[i];
    std::vector<float> out(h.hits.size());
    for (int i = 0; i < int(h.hits.size()); ++i) {
        const int from = std::max(0, i - around), to = std::min(int(h.hits.size()), i + around + 1);
        out[size_t(i)] = std::max(0.0f, h.hits[size_t(i)] - 1.3f * float((sum[size_t(to)] - sum[size_t(from)]) / (to - from)));
    }
    h.hits = std::move(out);
    return h;
}

// Cuanto de los golpes cae a menos de 25 ms de una fusa o de un tresillo, corrido 'by' segundos. Al azar saldria la mitad: por eso se compara con la base.
double onGrid(const Heard& h, double beat, double by) {
    double in = 0, all = 0;
    for (size_t i = 0; i < h.hits.size(); ++i) {
        const double t = double(i) * h.step + 0.5 * kSize / kHop * h.step - by;
        const double off = std::fabs(std::remainder(t, beat / 4));
        all += h.hits[i];
        in += h.hits[i] * std::max(0.0, 1 - off / 0.03);
    }
    return all > 0 ? in / all : 0;
}

double likeness(const std::vector<double>& a, const std::vector<double>& b) {
    const size_t n = std::min(a.size(), b.size());
    double ma = 0, mb = 0, ab = 0, aa = 0, bb = 0;
    for (size_t i = 0; i < n; ++i) ma += a[i], mb += b[i];
    if (n == 0) return 0;
    ma /= double(n), mb /= double(n);
    for (size_t i = 0; i < n; ++i) ab += (a[i] - ma) * (b[i] - mb), aa += (a[i] - ma) * (a[i] - ma), bb += (b[i] - mb) * (b[i] - mb);
    return aa > 0 && bb > 0 ? ab / std::sqrt(aa * bb) : 0;
}

// Los golpes en cada semicorchea.
std::vector<double> pattern(const Heard& h, double beat, double by) {
    std::vector<double> out(size_t(double(h.hits.size()) * h.step / (beat / 4)) + 2, 0.0);
    for (size_t i = 0; i < h.hits.size(); ++i) {
        const double at = (double(i) * h.step + 0.5 * kSize / kHop * h.step - by) / (beat / 4);
        const long k = std::lround(at);
        if (k >= 0 && size_t(k) < out.size() && std::fabs(at - double(k)) < 0.4) out[size_t(k)] += h.hits[i];
    }
    return out;
}

double percentile(std::vector<float> v, double q) {
    if (v.empty()) return -200;
    const size_t at = std::min(v.size() - 1, size_t(q * double(v.size() - 1)));
    std::nth_element(v.begin(), v.begin() + long(at), v.end());
    return v[at];
}

}  // namespace

const std::vector<Freedom>& freedoms() {
    static const std::vector<Freedom> k = {
        {"fiel", "Fiel", "Las mismas notas y los mismos golpes, con mejor sonido.", 0.65},
        {"equilibrada", "Equilibrada", "La misma canción tocada de nuevo: cambia detalles y sonidos.", 0.8},
        {"libre", "Libre", "Se queda con el ritmo y los acordes, y lo demás lo inventa.", 0.9},
        {"inventada", "La inventa ella", "Inventa la suya con el tempo, el tono y las partes que pides: su melodía, sus acordes y su sonido.", 1.0},
    };
    return k;
}

Verdict judge(const AudioBuffer& heard, const AudioBuffer& base, const beat::BeatPlan& plan) {
    Verdict v;
    const Heard a = listen(heard), b = listen(base);
    if (a.hits.empty() || b.hits.empty() || plan.bpm <= 0) {
        v.notes.push_back("No se ha podido oír");
        return v;
    }
    const double beat = 60.0 / plan.bpm;
    // Donde cae la rejilla en la base (deberia ser en cero) y en la version.
    const auto place = [&](const Heard& h, double& late) {
        double best = -1;
        for (double by = -0.045; by <= 0.0451; by += 0.003)
            if (const double g = onGrid(h, beat, by); g > best + 1e-9) best = g, late = by;
        return best;
    };
    double lateBase = 0, late = 0;
    const double gb = place(b, lateBase), ga = place(a, late);
    v.lateMs = 1000 * (late - lateBase);
    // Lo que se gana sobre el azar (un triangulo de 30 ms en una semicorchea), contra lo que gana la base.
    const double chance = std::min(0.6, 0.03 / (beat / 4));
    v.beat = gb > chance + 0.02 ? std::clamp((ga - chance) / (gb - chance), 0.0, 1.0) : 1.0;
    v.rhythm = std::max(0.0, likeness(pattern(a, beat, late), pattern(b, beat, lateBase)));

    // Los acordes, cada dos tiempos: las notas que mas suenan, contra las de la base.
    const double span = beat * 2;
    double sum = 0, weight = 0;
    for (int k = 0;; ++k) {
        const size_t from = size_t(k * span / a.noteStep), to = size_t((k + 1) * span / a.noteStep);
        if (to > a.notes.size() || to > b.notes.size() || to <= from) break;
        std::vector<double> x(12), y(12);
        for (size_t i = from; i < to; ++i)
            for (size_t p = 0; p < 12; ++p) x[p] += a.notes[i][p], y[p] += b.notes[i][p];
        double loud = 0;
        for (const double e : y) loud += e;
        sum += loud * std::max(0.0, likeness(x, y));
        weight += loud;
    }
    v.chords = weight > 0 ? sum / weight : 1;

    // Callada donde la base suena.
    const double quiet = -50, loudBase = percentile(b.level, 0.9);
    double run = 0;
    for (size_t i = 0; i < std::min(a.level.size(), b.level.size()); ++i) {
        run = a.level[i] < quiet && b.level[i] > loudBase - 25 ? run + a.step : 0;
        v.silence = std::max(v.silence, run);
    }
    v.highsDb = 10 * std::log10((a.highs / std::max(1e-12, a.total) + 1e-9) / (b.highs / std::max(1e-12, b.total) + 1e-9));
    int stuck = 0;
    for (const auto& ch : heard.channels) {
        int in = 0;
        for (const float x : ch) {
            in = std::fabs(x) > 0.999f ? in + 1 : 0;
            stuck = std::max(stuck, in);
        }
    }
    v.clipped = stuck > 8;

    // Lo primero, que se pueda cantar encima: a tempo y con sus acordes. El sonido se puede arreglar despues; un golpe a destiempo, no.
    double points = 45 * v.beat + 15 * std::min(1.0, v.rhythm) + 30 * std::min(1.0, v.chords) + 10 * std::clamp(1 + v.highsDb / 18, 0.0, 1.0);
    points -= std::min(40.0, 12 * std::max(0.0, v.silence - 0.8)) + (v.clipped ? 10 : 0) + std::min(10.0, std::max(0.0, std::fabs(v.lateMs) - 12) * 0.5);
    v.score = int(std::lround(std::clamp(points, 0.0, 100.0)));

    if (v.beat < 0.55) v.notes.push_back("Se va de tempo");
    else if (v.beat > 0.8) v.notes.push_back("A tempo");
    if (v.chords < 0.45) v.notes.push_back("Cambia los acordes");
    else if (v.chords > 0.7) v.notes.push_back("Mismos acordes");
    if (v.rhythm < 0.35 && v.beat >= 0.55) v.notes.push_back("Otro ritmo");
    if (v.silence > 1.5) v.notes.push_back("Se calla a ratos");
    if (v.highsDb < -9) v.notes.push_back("Suena apagada");
    if (v.clipped) v.notes.push_back("Satura");
    return v;
}

void matchLevel(AudioBuffer& heard, const AudioBuffer& base, double ceilingDb) {
    const double now = integratedLoudness(heard), want = integratedLoudness(base);
    if (now < -69 || want < -69) return;
    double gain = std::pow(10.0, (want - now) / 20);
    const double peak = heard.peakAbs() * gain, top = std::pow(10.0, ceilingDb / 20);
    if (peak > top) gain *= top / peak;
    for (auto& ch : heard.channels)
        for (float& x : ch) x = float(x * gain);
}

int lapsFor(double seconds) { return std::clamp(int(std::ceil(5.5 / std::max(0.5, seconds))), 2, 8); }

std::shared_ptr<AudioBuffer> loopTwice(const AudioBuffer& lap, int laps) {
    const auto out = std::make_shared<AudioBuffer>();
    out->allocate(2, lap.frames * laps, lap.sampleRate);
    for (size_t c = 0; c < 2 && !lap.channels.empty(); ++c) {
        const std::vector<float>& x = lap.channels[std::min(c, lap.channels.size() - 1)];
        for (int k = 0; k < laps; ++k) std::copy_n(x.begin(), lap.frames, out->channels[c].begin() + k * lap.frames);
    }
    return out;
}

void loopOnce(AudioBuffer& laps, int64_t frames) {
    const int64_t half = frames / 2, fade = std::min<int64_t>(half, laps.sampleRate * 3 / 100);
    for (auto& ch : laps.channels) {
        ch.resize(size_t(frames * 2), 0.0f);
        for (int64_t i = 0; i < half; ++i) {
            const float k = i < half - fade ? 0.0f : float(i - (half - fade)) / float(fade);
            ch[size_t(i)] = ch[size_t(i + frames)] * std::sqrt(1 - k) + ch[size_t(i)] * std::sqrt(k);
        }
        ch.resize(size_t(frames));
    }
    laps.frames = frames;
}

void loopMiddle(AudioBuffer& laps, int64_t frames) {
    const int64_t fade = std::min<int64_t>(frames / 4, laps.sampleRate * 3 / 100);
    for (auto& ch : laps.channels) {
        ch.resize(size_t(std::max<int64_t>(int64_t(ch.size()), frames * 2)), 0.0f);
        std::vector<float> y(ch.begin() + frames, ch.begin() + frames * 2);
        for (int64_t i = 0; i < fade; ++i) {   // al volver a empezar viene lo que venía: el final acaba como acababa la vuelta de antes
            const float k = float(i + 1) / float(fade);
            float& end = y[size_t(frames - fade + i)];
            end = end * std::sqrt(1 - k) + ch[size_t(frames - fade + i)] * std::sqrt(k);
        }
        ch = std::move(y);
    }
    laps.frames = frames;
}

double samePlace(double at, const AudioBuffer& was, const AudioBuffer& now) {
    if (was.frames <= 0 || now.frames <= 0 || was.sampleRate <= 0 || now.sampleRate <= 0) return 0;
    return std::clamp(at * (double(was.frames) / was.sampleRate) / (double(now.frames) / now.sampleRate), 0.0, 1.0);
}

}  // namespace surge::musicai
