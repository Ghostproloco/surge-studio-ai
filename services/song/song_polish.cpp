// Repasar con la IA de música la voz ya cantada: ver song_polish.h.
#include "services/song/song_polish.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <complex>
#include <set>

#include "dsp/analysis/loudness.h"
#include "dsp/pitch/psola.h"
#include "dsp/util/fft.h"
#include "engine/timeline/clip_stretch.h"
#include "services/restore/clip_restore.h"
#include "services/song/song_internal.h"

namespace surge::song {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kLead = 4.0, kTail = 3.0;    // segundos callados que se le dejan delante y detrás
constexpr double kApart = 5.0, kNear = 1.5;   // más que eso entre dos versos no hace falta dárselo entero, y menos ya no es un silencio
constexpr double kReach = 1.6;                // lo que puede llegar lo suyo más allá de sus notas: aire por delante, la cola por detrás

// ---- Dónde está cada cosa ----

const Track* leadTrack(const Project& p) {
    for (const auto& [part, id] : p.song.tracks)
        if (part == "principal")
            if (const Track* const t = p.findTrack(id); t && !t->isInstrument()) return t;
    return nullptr;
}
// El audio del que parte un clip, sin contar lo que se le haya hecho después.
const std::string& baseOf(const Clip& c) { return c.restore.empty() ? edit::stretchSource(c) : c.restore.sourceMediaId; }
void setBase(Clip& c, const std::string& id) {
    if (c.restore.empty()) return edit::setBaseMedia(c, id);
    c.restore.sourceMediaId = id;
    c.restore.restoredMediaId = restore::restoreMediaId(c.restore);
    edit::setBaseMedia(c, c.restore.active ? c.restore.restoredMediaId : id);
}
const SungPolish* polishOf(const Project& p, const std::string& media) {
    const auto x = std::find_if(p.song.polish.begin(), p.song.polish.end(), [&](const SungPolish& v) { return v.from == media || v.to == media; });
    return x == p.song.polish.end() ? nullptr : &*x;
}

// Dónde suena ahora cada verso y qué trozo de qué audio es. Lo que no suena, o lo ha grabado la persona, no sale.
struct Placed {
    const SungLine* line = nullptr;
    const Clip* clip = nullptr;
    std::string media;             // el cantado, suene ese o el repasado
    const SungPolish* polish = nullptr;
    int64_t from = 0, to = 0;      // muestras de ese audio
    int64_t lo = 0, hi = 0;        // hasta dónde llega el clip
};
std::vector<Placed> placed(const Project& p, const Song& s) {
    std::vector<Placed> out;
    const Track* const t = leadTrack(p);
    if (!t || !s.ok || s.parts.empty()) return out;
    for (const SungSpan& f : phrasesNow(p, s)) {
        Placed x;
        for (const std::string& id : f.lines)
            if (const SungLine* const l = s.find(id); l && !l->empty()) {
                x.line = l;
                break;
            }
        if (!x.line) continue;   // solo lo cantan los coros
        int64_t most = (f.to - f.from) / 2;
        for (const Clip& c : t->clips) {
            const int64_t over = std::min(f.to, c.end()) - std::max(f.from, c.start);
            if (c.muted || !sungHere(p, *t, c) || over <= most) continue;
            most = over, x.clip = &c;
        }
        if (!x.clip) continue;
        x.media = baseOf(*x.clip);
        if ((x.polish = polishOf(p, x.media))) x.media = x.polish->from;
        const edit::SourceRange r = edit::sourceRange(*x.clip, f.from, f.to), all = edit::sourceRange(*x.clip, x.clip->start, x.clip->end());
        x.from = r.start, x.to = r.start + r.length, x.lo = all.start, x.hi = all.start + all.length;
        out.push_back(std::move(x));
    }
    return out;
}

// Si ese trozo del audio es el de ese verso.
bool sameVerse(const PolishSpan& v, int64_t from, int64_t to) { return 2 * (std::min(v.to, to) - std::max(v.from, from)) > std::min(v.to - v.from, to - from); }
// Lo que se sabe de un verso que ya se ha repasado, o se ha probado. nullptr: aún no.
const PolishSpan* triedOf(const Placed& x) {
    if (!x.polish) return nullptr;
    const auto v = std::find_if(x.polish->spans.begin(), x.polish->spans.end(), [&](const PolishSpan& q) { return sameVerse(q, x.from, x.to); });
    return v == x.polish->spans.end() ? nullptr : &*v;
}

std::string spoken(const Line& l) {
    if (std::none_of(l.text.begin(), l.text.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) return l.text;
    std::string out;
    for (const std::string& w : l.words) out += (out.empty() ? "" : " ") + w;
    return out.empty() ? l.text : out;
}

const char* tagOf(beat::SectionKind k) {
    constexpr const char* t[] = {"Intro", "Verse", "Pre-Chorus", "Chorus", "Bridge", "Outro"};
    return t[std::clamp(int(k), 0, int(beat::SectionKind::Count) - 1)];
}

// ---- Oír ----

std::vector<float> monoOf(const AudioBuffer& a) {
    std::vector<float> x(static_cast<size_t>(std::max<int64_t>(0, a.frames)), 0.0f);
    for (const auto& ch : a.channels)
        for (size_t i = 0; i < x.size() && i < ch.size(); ++i) x[i] += ch[i] / float(a.numChannels());
    return x;
}

constexpr int kRate = 100;       // trozos por segundo
constexpr int kBands = 64;
using Bands = std::array<float, kBands>;
constexpr float kFloor = -120.0f;

// Lo que se oye cada 10 ms: la energía por bandas (como las reparte el oído, en dB), la de su banda más fuerte y el volumen.
struct Sound {
    std::vector<Bands> bands;
    std::vector<float> top, level;
    size_t size() const { return bands.size(); }
};
Sound soundOf(const std::vector<float>& x, int rate) {
    constexpr int kSize = 4096;
    Sound s;
    const int64_t n = int64_t(x.size()), hop = rate / kRate;
    const dsp::Fft fft(kSize);
    std::vector<float> window(kSize);
    for (int i = 0; i < kSize; ++i) window[size_t(i)] = float(0.5 - 0.5 * std::cos(2 * kPi * i / kSize));
    const auto mel = [](double hz) { return 2595 * std::log10(1 + hz / 700); };
    const auto hz = [](double m) { return 700 * (std::pow(10.0, m / 2595) - 1); };
    std::array<double, kBands + 2> edge{};
    const double low = mel(70), high = mel(std::min(14000.0, 0.45 * rate));
    for (int b = 0; b < kBands + 2; ++b) edge[size_t(b)] = hz(low + (high - low) * b / (kBands + 1)) * kSize / rate;
    std::vector<std::complex<float>> f(kSize);
    std::vector<double> power(kSize / 2 + 1);
    for (int64_t at = 0; at < n; at += hop) {
        double sum = 0;
        for (int64_t i = at - hop / 2; i < at + hop - hop / 2; ++i)
            if (i >= 0 && i < n) sum += double(x[size_t(i)]) * x[size_t(i)];
        s.level.push_back(float(10 * std::log10(sum / double(hop) + 1e-12)));
        for (int i = 0; i < kSize; ++i) {
            const int64_t k = at - kSize / 2 + i;
            f[size_t(i)] = k >= 0 && k < n ? x[size_t(k)] * window[size_t(i)] : 0.0f;
        }
        fft.forward(f.data());
        for (int k = 0; k <= kSize / 2; ++k) power[size_t(k)] = std::norm(f[size_t(k)]) / (kSize * 0.25);
        Bands v{};
        float top = kFloor;
        for (int b = 0; b < kBands; ++b) {
            const double a = edge[size_t(b)], c = edge[size_t(b) + 1], d = edge[size_t(b) + 2];
            double e = 0, w = 0;
            for (int k = std::max(1, int(a)); k <= std::min(kSize / 2, int(d) + 1); ++k) {
                const double g = std::max(0.0, k <= c ? (k - a) / (c - a) : (d - k) / (d - c));
                e += g * power[size_t(k)], w += g;
            }
            v[size_t(b)] = float(10 * std::log10((w > 0 ? e / w : power[size_t(std::lround(c))]) / kSize + 1e-12));
            top = std::max(top, v[size_t(b)]);
        }
        s.bands.push_back(v);
        s.top.push_back(top);
    }
    return s;
}

struct Heard {
    std::vector<float> x;
    Sound sound;
    pitch::Track pitch;
    float full = -120;   // lo más fuerte que canta
    int rate = 48000;
    bool ok = false;
};
constexpr float kQuiet = 45;   // dB por debajo de lo más fuerte: ahí ya no canta nadie
Heard hear(const AudioBuffer& a, const std::function<bool(double)>& go) {
    Heard h;
    h.rate = a.sampleRate;
    h.x = monoOf(a);
    h.sound = soundOf(h.x, h.rate);
    for (const float v : h.sound.level) h.full = std::max(h.full, v);
    if (go && !go(0.3)) return h;
    h.pitch = pitch::analyze(h.x.data(), int64_t(h.x.size()), h.rate, [&](float v) { return !go || go(0.3 + 0.7 * double(v)); });
    h.ok = h.pitch.size() > 0 || h.x.empty();
    return h;
}

// La forma del sonido en esos trozos: qué parte de la energía va en cada banda, sin contar lo fuerte que canta cada uno.
Bands shapeOf(const Sound& s, const std::vector<int>& at, int late) {
    std::array<double, kBands> sum{};
    double n = 0;
    for (const int k : at) {
        const int i = k + late;
        if (i < 0 || i >= int(s.size())) continue;
        for (size_t b = 0; b < kBands; ++b) sum[b] += std::pow(10.0, double(s.bands[size_t(i)][b] - s.top[size_t(i)]) / 10);
        ++n;
    }
    Bands out{};
    double mean = 0;
    for (size_t b = 0; b < kBands; ++b) out[b] = float(10 * std::log10(sum[b] / std::max(1.0, n) + 1e-9)), mean += out[b] / kBands;
    for (float& v : out) v = float(v - mean);
    return out;
}
double apart(const Bands& a, const Bands& b) {
    double e = 0;
    for (size_t k = 0; k < kBands; ++k) e += double(a[k] - b[k]) * (a[k] - b[k]);
    return std::sqrt(e / kBands);
}

// Cuánto va una voz por detrás de la otra diciendo lo mismo, en milisegundos: con qué retraso se parecen más, trozo a trozo.
double lateness(const Sound& a, const Sound& b, const std::vector<int>& at) {
    constexpr int kMost = 16;
    std::array<double, 2 * kMost + 1> cost{};
    for (int d = -kMost; d <= kMost; ++d) {
        double ma = 0, mb = 0, n = 0;
        for (const int k : at)
            if (const int i = k + d; i >= 0 && i < int(b.size()))
                for (size_t q = 0; q < kBands; ++q) ma += a.bands[size_t(k)][q], mb += b.bands[size_t(i)][q], ++n;
        if (n < 1) return 0;
        const double lift = (ma - mb) / n;
        double e = 0;
        for (const int k : at)
            if (const int i = k + d; i >= 0 && i < int(b.size())) {
                const float deep = a.top[size_t(k)] - 45;
                for (size_t q = 0; q < kBands; ++q) e += std::fabs(std::max(a.bands[size_t(k)][q], deep) - std::max(float(b.bands[size_t(i)][q] + lift), deep));
            }
        cost[size_t(d + kMost)] = e / n;
    }
    const int i = int(std::min_element(cost.begin(), cost.end()) - cost.begin());
    double off = 0;
    if (i > 0 && i < 2 * kMost) {
        const double l = cost[size_t(i) - 1], m = cost[size_t(i)], r = cost[size_t(i) + 1], den = l - 2 * m + r;
        if (den > 1e-9) off = std::clamp(0.5 * (l - r) / den, -0.5, 0.5);
    }
    return (i - kMost + off) * 1000.0 / kRate;
}

// El corrector de afinación que lleva una voz (0..1), por lo clavadas y lo quietas que están sus notas. Los números son los de entrenar (manner.py, TUNED): de pasar por el
// corrector las curvas de cantantes de verdad.
double tunedness(const pitch::Track& t) {
    constexpr std::array<double, 8> tune = {0, .2, .4, .6, .75, .85, .95, 1.0}, offs = {.190, .105, .050, .032, .024, .020, .017, .015}, stills = {.110, .105, .090, .070, .048, .034, .018, .014};
    std::vector<double> center, still, weight;
    for (const pitch::Note& n : pitch::segmentNotes(t)) {
        if (n.frames() < 28) continue;   // 140 ms
        const int cut = n.frames() / 5;
        std::vector<double> v;
        for (int k = n.first + cut; k <= n.last - cut; ++k) v.push_back(t.midi[size_t(k)]);
        std::vector<double> sorted = v;
        std::nth_element(sorted.begin(), sorted.begin() + long(sorted.size() / 2), sorted.end());
        center.push_back(sorted[sorted.size() / 2]);
        weight.push_back(std::min(120, n.frames()));
        const double m = double(v.size() - 1) / 2;
        double sum = 0, xy = 0, xx = 0, e = 0;
        for (const double q : v) sum += q / double(v.size());
        for (size_t k = 0; k < v.size(); ++k) xy += (double(k) - m) * (v[k] - sum), xx += (double(k) - m) * (double(k) - m);
        for (size_t k = 0; k < v.size(); ++k) {
            const double q = v[k] - sum - (double(k) - m) * (xx > 0 ? xy / xx : 0);
            e += q * q / double(v.size());
        }
        still.push_back(std::sqrt(e));
    }
    if (center.size() < 6) return 0;
    std::complex<double> c;   // el diapasón: respecto a qué están afinadas
    for (size_t k = 0; k < center.size(); ++k) c += weight[k] * std::polar(1.0, 2 * kPi * center[k]);
    const double ref = std::arg(c) / (2 * kPi);
    const auto median = [](std::vector<double> v) { return std::nth_element(v.begin(), v.begin() + long(v.size() / 2), v.end()), v[v.size() / 2]; };
    std::vector<double> off;
    for (const double m : center) off.push_back(std::fabs(m - ref - std::round(m - ref)));
    const double o = std::max(1e-3, 1.4826 * median(off)), q = std::max(1e-3, median(still));
    double best = 1e9, out = 0;
    for (int i = 0; i <= 100; ++i) {
        const double x = i / 100.0;
        size_t k = 1;
        while (k + 1 < tune.size() && tune[k] < x) ++k;
        const double w = (x - tune[k - 1]) / (tune[k] - tune[k - 1]);
        const double a = std::log((offs[k - 1] + w * (offs[k] - offs[k - 1])) / o), b = std::log((stills[k - 1] + w * (stills[k] - stills[k - 1])) / q);
        if (const double e = a * a + 0.7 * b * b; e < best) best = e, out = x;
    }
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------
// Qué se le da
// ---------------------------------------------------------------------------------------------------------------------

PolishPlan polishPlan(const Project& p, const Song& s, PolishScope scope) {
    PolishPlan out;
    out.bpm = s.bpm, out.key = s.key, out.scale = s.scale;
    const std::vector<Placed> all = placed(p, s);
    const std::vector<std::string> owed = pendingLines(s);   // lo que ya no dice o no canta eso se canta otra vez antes de repasarlo
    const double rate = p.sampleRate, bar = std::max(0.5, s.secondsOf(s.barTicks()));
    std::map<beat::SectionKind, std::set<int>> verses;
    for (const SungLine& l : s.parts.empty() ? std::vector<SungLine>() : s.parts[0].lines)
        if (!l.empty() && l.section >= 0 && size_t(l.section) < s.sections.size()) verses[s.sections[size_t(l.section)].kind].insert(l.section);
    std::set<std::pair<std::string, int64_t>> seen;   // un trozo repetido en la línea de tiempo es el mismo audio
    std::map<std::pair<double, int>, int> sungAt;     // a qué tempo y a cuántos semitonos de los de ahora está cantado: lo que mueve un clip no cambia su audio
    for (const Placed& x : all) {
        const SungLine& l = *x.line;
        if (std::find(owed.begin(), owed.end(), l.id) != owed.end() || !seen.insert({x.media, x.from / (p.sampleRate / 10)}).second) continue;
        if (const PolishSpan* const v = triedOf(x); v && scope != PolishScope::All && (v->why == 0 || scope == PolishScope::New)) continue;
        PolishLine q;
        q.id = l.id, q.text = spoken(l.line), q.delivery = l.delivery, q.section = l.section, q.media = x.media;
        if (std::none_of(q.text.begin(), q.text.end(), [](unsigned char c) { return std::isalnum(c) || c > 127; })) continue;
        if (l.section >= 0 && size_t(l.section) < s.sections.size()) q.kind = s.sections[size_t(l.section)].kind;
        q.part = tagOf(q.kind);
        if (const auto& same = verses[q.kind]; q.kind == beat::SectionKind::Verse && same.size() > 1) q.part += " " + std::to_string(1 + std::distance(same.begin(), same.find(l.section)));
        q.from = double(x.from) / rate, q.to = double(x.to) / rate;
        q.lo = std::max(double(x.lo) / rate, q.from - kReach), q.hi = std::min(double(x.hi) / rate, q.to + kReach);
        // Lo del verso de al lado no es suyo, se repase o no.
        for (const Placed& y : all) {
            if (y.media != x.media || y.line == x.line) continue;
            if (y.to <= x.from) q.lo = std::max(q.lo, double(y.to) / rate);
            if (y.from >= x.to) q.hi = std::min(q.hi, double(y.from) / rate);
        }
        const ClipStretch& moved = x.clip->stretch;
        ++sungAt[{moved.empty() ? s.bpm : s.bpm * moved.ratio, moved.empty() ? 0 : int(std::lround(moved.mode == 2 ? 12 * std::log2(moved.ratio) : -moved.semitones))}];
        out.lines.push_back(std::move(q));
    }
    if (out.lines.empty()) return out;
    const auto most = std::max_element(sungAt.begin(), sungAt.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first;
    out.bpm = most.first, out.key = ((s.key + most.second) % 12 + 12) % 12;
    // Uno detrás de otro, a la misma distancia que en su audio. Los huecos largos se acortan en compases enteros.
    out.lines[0].at = std::min(kLead, out.lines[0].from);
    for (size_t i = 1; i < out.lines.size(); ++i) {
        const PolishLine& a = out.lines[i - 1];
        PolishLine& b = out.lines[i];
        double gap = a.media == b.media && b.from >= a.to ? b.from - a.to : 2.0;
        while (gap > kApart && gap - bar > kNear) gap -= bar;
        b.at = a.time(a.to) + gap;
    }
    const PolishLine& last = out.lines.back();
    out.seconds = std::max(5.2, last.time(last.to) + kTail);   // la red no hace menos de cinco segundos
    return out;
}

std::shared_ptr<AudioBuffer> polishBase(const PolishPlan& plan, const std::map<std::string, AudioBufferPtr>& voices) {
    if (plan.empty()) return nullptr;
    const auto rateOf = voices.find(plan.lines[0].media);
    if (rateOf == voices.end() || !rateOf->second) return nullptr;
    const int rate = rateOf->second->sampleRate;
    auto out = std::make_shared<AudioBuffer>();
    out->allocate(1, int64_t(std::ceil(plan.seconds * rate)), rate);
    std::vector<float>& y = out->channels[0];
    std::map<std::string, std::vector<float>> mono;
    for (const PolishLine& l : plan.lines) {
        const auto v = voices.find(l.media);
        if (v == voices.end() || !v->second || v->second->sampleRate != rate) return nullptr;
        if (!mono.count(l.media)) mono[l.media] = monoOf(*v->second);
        const std::vector<float>& x = mono[l.media];
        const int64_t a = std::max<int64_t>(0, std::llround(l.lo * rate)), b = std::min<int64_t>(int64_t(x.size()), std::llround(l.hi * rate)), to = std::llround(l.time(double(a) / rate) * rate);
        const int64_t fade = rate / 100;
        for (int64_t i = a; i < b; ++i) {
            const int64_t k = to + i - a;
            if (k < 0 || k >= out->frames) continue;
            const float v = x[size_t(i)] * std::min({1.0f, float(i - a) / float(fade), float(b - i) / float(fade)});
            if (std::fabs(v) > std::fabs(y[size_t(k)])) y[size_t(k)] = v;   // al aire de uno se le puede echar encima el del otro: se queda el que se oye
        }
    }
    return out;
}

double voiceHeight(const AudioBuffer& voice) {
    const std::vector<float> x = monoOf(voice);
    const pitch::Track t = pitch::analyze(x.data(), int64_t(x.size()), voice.sampleRate);
    std::vector<float> v;
    for (const float m : t.midi)
        if (m > 0) v.push_back(m);
    if (v.size() < 40) return 0;
    std::nth_element(v.begin(), v.begin() + long(v.size() / 2), v.end());
    return pitch::midiToHz(double(v[v.size() / 2]));
}

musicai::Order polishOrder(const Song& s, const PolishPlan& plan, double hz, const std::string& base) {
    // La descripción de quien canta: lo demás lo lleva el propio audio.
    constexpr const char* styles[] = {"trap", "reggaeton", "reggaeton", "Dominican dembow", "drill", "boom bap hip-hop", "R&B", "afrobeats", "corrido", "house", "pop", "lo-fi", "ballad"};
    static_assert(std::size(styles) == size_t(beat::Genre::Count));
    const auto mood = [&]() -> const char* {
        switch (s.beat.mood) {
            case beat::Mood::Dark: return "dark and emotional";
            case beat::Mood::Sad: return "sad and emotional";
            case beat::Mood::Romantic: return "tender and romantic";
            case beat::Mood::Happy: return "joyful and bright";
            case beat::Mood::Aggressive: return "intense and powerful";
            case beat::Mood::Chill: return "relaxed and smooth";
            case beat::Mood::Epic: return "powerful and epic";
            case beat::Mood::Party: return "energetic and fun";
            case beat::Mood::Dreamy: return "soft and dreamy";
            default: return "heartfelt";
        }
    };
    int rapped = 0;
    for (const PolishLine& l : plan.lines) rapped += l.delivery == Delivery::Spoken;
    const bool rap = 2 * rapped > int(plan.lines.size());
    musicai::Order o;
    // Hombre o mujer, por la altura a la que canta: por debajo de 165 Hz, hombre; hasta 215, un tenor.
    o.caption = std::string("A cappella solo ") + (hz <= 0 ? "" : hz < 165 ? "male " : hz < 215 ? "male tenor " : "female ") + "vocal " + (rap ? "rapping" : "singing") + " in Spanish, " + (rap ? "rhythmic " : "melodic ") +
                styles[std::clamp(int(s.beat.genre), 0, int(beat::Genre::Count) - 1)] + " lead vocal, " + mood() + ", expressive, clear diction, dry close studio recording, no instruments, no backing vocals";
    if (plan.lines[0].at > 2.5) o.tags = "[Intro]";
    int part = -1;
    for (const PolishLine& l : plan.lines) {
        if (l.section != part) o.tags += (o.tags.empty() ? "[" : "\n\n[") + l.part + "]", part = l.section;
        o.tags += "\n" + l.text;
    }
    o.tags += "\n\n[Outro]";
    constexpr const char* names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    o.key = std::string(names[size_t((plan.key % 12 + 12) % 12)]) + (plan.scale == pitch::Scale::Major || plan.scale == pitch::Scale::MajorPentatonic ? " major" : " minor");
    o.meter = s.den == 8 ? "6" : std::to_string(s.num);
    o.bpm = plan.bpm;
    o.seconds = plan.seconds;
    o.language = "es";
    o.base = base;
    o.strength = kPolishStrength;
    o.follow = true;
    return o;
}

// ---------------------------------------------------------------------------------------------------------------------
// Quién decide
// ---------------------------------------------------------------------------------------------------------------------

int PolishResult::good() const {
    return int(std::count_if(verdicts.begin(), verdicts.end(), [](const PolishVerdict& v) { return v.good(); }));
}

std::vector<double> polishSeen(const PolishPlan& plan, const std::vector<musicai::Made::Verse>& verses) {
    if (verses.size() != plan.lines.size()) return {};
    std::map<std::string, double> sum;
    const auto key = [](const std::string& t) {
        std::string k;
        for (unsigned char c : t)
            if (std::isalnum(c) || c > 127) k += char(std::tolower(c));
        return k;
    };
    for (size_t i = 0; i < verses.size(); ++i) sum[key(plan.lines[i].text)] += verses[i].seen;
    std::vector<double> out;
    for (const PolishLine& l : plan.lines) out.push_back(std::min(1.0, sum[key(l.text)]));
    return out;
}

namespace {

// Los trozos del verso en los que canta, en el audio que se le da.
struct Verse {
    std::vector<int> on;       // de 10 ms
    int first = 0, last = 0;   // y su tramo entero
};

// Lo que hace falta para poner un verso de una versión.
struct Judged {
    PolishVerdict verdict;
    double gain = 1;
};

Judged judge(const PolishLine& l, const Verse& v, const Heard& was, const Heard& now, double seen) {
    Judged j;
    PolishVerdict& r = j.verdict;
    r.id = l.id, r.seen = seen;
    if (v.on.empty()) return j;   // nada que comparar: tampoco sonaba
    r.lateMs = lateness(was.sound, now.sound, v.on);
    const int late = int(std::lround(r.lateMs * kRate / 1000));
    r.voiceDb = apart(shapeOf(was.sound, v.on, 0), shapeOf(now.sound, v.on, late));
    // La melodía, cada 5 ms. Rapeando no hay notas que clavar: basta con que la voz suba y baje igual.
    const double near = l.delivery == Delivery::Spoken ? 1.0 : 0.5;
    const auto step = [&](const pitch::Track& t, int k) { return int(std::lround(double(k) * t.sampleRate / kRate / std::max(1, t.hop))); };
    int sang = 0, both = 0, right = 0, octave = 0;
    for (int k = step(was.pitch, v.first); k < step(was.pitch, v.last); ++k) {
        if (k < 0 || !was.pitch.voiced(size_t(k))) continue;
        ++sang;
        const int i = k + step(now.pitch, late), at = int(double(i) * now.pitch.hop / now.pitch.sampleRate * kRate);
        if (i < 0 || !now.pitch.voiced(size_t(i)) || at >= int(now.sound.size()) || now.sound.level[size_t(at)] < now.full - kQuiet) continue;   // un zumbido de fondo también tiene nota
        ++both;
        const double d = double(now.pitch.midi[size_t(i)] - was.pitch.midi[size_t(k)]), o = d - 12 * std::round(d / 12);
        right += std::fabs(d) < near, octave += std::fabs(d) > 6 && std::fabs(o) < near;
    }
    r.sung = sang ? double(both) / sang : 1;
    // Unas pocas a una octava justa son del que mide, y no de quien canta.
    r.tune = both ? double(right + (10 * octave < both ? octave : 0)) / both : sang ? 0 : 1;
    double a = 0, b = 0;
    for (const int k : v.on) {
        a += std::pow(10.0, double(was.sound.level[size_t(k)]) / 10);
        if (const int i = k + late; i >= 0 && i < int(now.sound.size())) b += std::pow(10.0, double(now.sound.level[size_t(i)]) / 10);
    }
    j.gain = b > 0 ? std::clamp(std::sqrt(a / b), 0.25, 4.0) : 0;
    // Los topes salen de lo medido con voces de verdad: ver docs/MUSIC_AI.md, «Cuando repasa la voz».
    r.why = r.sung < 0.8 || (seen >= 0 && seen < 0.3) || b <= 0 ? PolishWhy::Missing : r.tune < 0.8 ? PolishWhy::Tune : std::fabs(r.lateMs) >= 40 ? PolishWhy::Late : r.voiceDb >= 5 ? PolishWhy::Voice : PolishWhy::Good;
    return j;
}
// En un solo verso la forma del sonido baila: con todos juntos se sabe mejor si sigue siendo la misma voz. Hacen falta unos segundos cantados.
constexpr int kWhole = 8 * kRate;
constexpr double kOther = 4;

// Otra vez el autotune: lo repasado, llevado a las notas que cantaba. 'amount' 1: clavado a ellas.
std::vector<float> tuned(const Heard& was, const Heard& now, const std::vector<std::pair<int, int>>& where, double amount) {
    std::vector<float> want(now.pitch.size(), 0.0f);
    for (const auto& [a, b] : where) {
        float last = 0;
        for (int k = std::max(0, a); k < std::min(b, int(now.pitch.size())); ++k) {
            if (now.pitch.voiced(size_t(k)) && was.pitch.voiced(size_t(k)))
                if (const float d = was.pitch.midi[size_t(k)] - now.pitch.midi[size_t(k)]; std::fabs(d) < 1.5f) last = d * float(amount);
            want[size_t(k)] = last;
        }
    }
    std::vector<float> out(want.size());
    for (int k = 0; k < int(want.size()); ++k) {   // 25 ms: sin escalones de uno a otro
        float sum = 0, n = 0;
        for (int i = std::max(0, k - 2); i <= std::min(int(want.size()) - 1, k + 2); ++i) sum += want[size_t(i)], ++n;
        out[size_t(k)] = sum / n;
    }
    const float* in[1] = {now.x.data()};
    std::vector<float> y(now.x.size());
    float* const to[1] = {y.data()};
    if (now.x.empty() || !pitch::renderShift(in, 1, int64_t(now.x.size()), now.rate, now.pitch, out, to)) return now.x;
    return y;
}

}  // namespace

PolishResult polishJudge(const PolishPlan& plan, const AudioBuffer& base, const std::vector<AudioBufferPtr>& takes, const std::vector<std::vector<double>>& seen, const std::function<bool(double)>& progress) {
    PolishResult out;
    const int n = int(plan.lines.size()), rate = base.sampleRate;
    if (!n || takes.empty()) return out;
    const double each = 0.95 / double(takes.size() + 1);
    const Heard was = hear(base, [&](double v) { return !progress || progress(each * v); });
    if (!was.ok) return out;
    std::vector<Heard> now;
    for (size_t t = 0; t < takes.size(); ++t) {
        now.push_back(hear(*takes[t], [&](double v) { return !progress || progress(each * (double(t) + 1 + v)); }));
        if (!now.back().ok) return out;
    }
    const std::vector<float>&level = was.sound.level, &top = was.sound.top;
    const int frames = int(level.size());
    const float loud = *std::max_element(top.begin(), top.end());
    const auto frame = [&](double s) { return std::clamp(int(std::lround(s * kRate)), 0, frames); };

    // Dónde acaba lo de un verso y empieza lo del siguiente: en lo más callado que haya entre los dos.
    std::vector<int> cut(size_t(n) + 1);
    cut[0] = frame(plan.lines[0].time(plan.lines[0].lo)), cut[size_t(n)] = frame(plan.lines[size_t(n) - 1].time(plan.lines[size_t(n) - 1].hi));
    for (int i = 1; i < n; ++i) {
        const PolishLine &a = plan.lines[size_t(i) - 1], &b = plan.lines[size_t(i)];
        const int from = frame(a.time(a.to)), to = std::max(from + 1, frame(b.at) - 2);
        float least = 1e9f;
        for (int k = from; k < std::min(to, frames); ++k) least = std::min(least, level[size_t(k)]);
        std::vector<int> quiet;
        for (int k = from; k < std::min(to, frames); ++k)
            if (level[size_t(k)] < least + 1) quiet.push_back(k);
        cut[size_t(i)] = quiet.empty() ? from : quiet[quiet.size() / 2];
    }

    // Cada verso, en cada versión.
    std::vector<Verse> verses;
    std::vector<std::vector<Judged>> all(takes.size());
    for (int i = 0; i < n; ++i) {
        const PolishLine& l = plan.lines[size_t(i)];
        Verse v;
        v.first = std::max(cut[size_t(i)], frame(l.at - 0.08)), v.last = std::min(cut[size_t(i) + 1], frame(l.time(l.to) + 0.1));
        for (int k = v.first; k < v.last; ++k)
            if (top[size_t(k)] > loud - 35) v.on.push_back(k);
        for (size_t t = 0; t < takes.size(); ++t) {
            all[t].push_back(judge(l, v, was, now[t], t < seen.size() && seen[t].size() == size_t(n) ? seen[t][size_t(i)] : -1));
            all[t].back().verdict.take = int(t);
        }
        verses.push_back(std::move(v));
    }
    for (size_t t = 0; t < takes.size(); ++t) {
        std::vector<int> on, late;
        for (int i = 0; i < n; ++i) {
            const int d = int(std::lround(all[t][size_t(i)].verdict.lateMs * kRate / 1000));
            for (const int k : all[t][size_t(i)].verdict.good() ? verses[size_t(i)].on : std::vector<int>())
                if (k + d >= 0 && k + d < int(now[t].sound.size())) on.push_back(k), late.push_back(k + d);
        }
        if (int(on.size()) < kWhole || apart(shapeOf(was.sound, on, 0), shapeOf(now[t].sound, late, 0)) < kOther) continue;
        for (Judged& j : all[t])
            if (j.verdict.good()) j.verdict.why = PolishWhy::Voice;
    }
    // Manda la versión con más versos buenos, para que suene a una sola toma; en los que falla ella, otra.
    size_t main = 0;
    const auto good = [&](size_t t) { return std::count_if(all[t].begin(), all[t].end(), [](const Judged& j) { return j.verdict.good(); }); };
    for (size_t t = 1; t < takes.size(); ++t)
        if (good(t) > good(main)) main = t;
    std::vector<Judged> chosen = all[main];
    for (int i = 0; i < n; ++i)
        for (size_t t = 0; t < takes.size(); ++t)
            if (!chosen[size_t(i)].verdict.good() && all[t][size_t(i)].verdict.good()) chosen[size_t(i)] = all[t][size_t(i)];

    // El autotune marcado se pierde al volver a cantarla: si lo llevaba, se le pone otra vez.
    if (const double heard = tunedness(was.pitch); heard >= 0.6) out.tuned = heard;
    if (out.tuned > 0)
        for (size_t t = 0; t < takes.size(); ++t) {
            std::vector<std::pair<int, int>> where;
            const auto step = [&](int k) { return int(std::lround(double(k) * now[t].rate / kRate / std::max(1, now[t].pitch.hop))); };
            for (int i = 0; i < n; ++i)
                if (chosen[size_t(i)].verdict.good() && chosen[size_t(i)].verdict.take == int(t)) where.push_back({step(cut[size_t(i)]), step(cut[size_t(i) + 1])});
            if (!where.empty()) now[t].x = tuned(was, now[t], where, std::clamp((out.tuned - 0.35) / 0.5, 0.0, 1.0));
        }
    if (progress && !progress(0.97)) return out;

    // Donde la voz callaba, calla: lo que suene ahí es de la red. Con 150 ms de margen a cada lado.
    std::vector<float> mask(size_t(frames), 0.0f), soft(size_t(frames), 0.0f);
    for (int k = 0; k < frames; ++k)
        if (level[size_t(k)] > was.full - kQuiet)
            for (int i = std::max(0, k - 15); i <= std::min(frames - 1, k + 15); ++i) mask[size_t(i)] = 1;
    for (int k = 0; k < frames; ++k) soft[size_t(k)] = 0.25f * mask[size_t(std::max(0, k - 1))] + 0.5f * mask[size_t(k)] + 0.25f * mask[size_t(std::min(frames - 1, k + 1))];

    out.audio = std::make_shared<AudioBuffer>();
    out.audio->allocate(1, base.frames, rate);
    std::vector<float>& y = out.audio->channels[0];
    y = was.x;
    const double hop = double(rate / kRate);
    const int64_t half = rate / 125;   // 8 ms a cada lado de la unión
    for (int i = 0; i < n; ++i) {
        const Judged& j = chosen[size_t(i)];
        if (!j.verdict.good()) continue;
        const std::vector<float>& x = now[size_t(j.verdict.take)].x;
        const int64_t a = int64_t(cut[size_t(i)] * hop), b = int64_t(cut[size_t(i) + 1] * hop);
        for (int64_t k = std::max<int64_t>(0, a - half); k < std::min(int64_t(y.size()), b + half); ++k) {
            const float in = std::clamp(float(k - (a - half)) / float(2 * half), 0.0f, 1.0f), off = std::clamp(float(b + half - k) / float(2 * half), 0.0f, 1.0f);
            const double at = double(k) / hop;
            const size_t m = std::min(size_t(at), size_t(frames - 1)), next = std::min(m + 1, size_t(frames - 1));
            const float g = soft[m] + float(at - double(m)) * (soft[next] - soft[m]);
            const float v = k < int64_t(x.size()) ? x[size_t(k)] * g * float(j.gain) : 0.0f, w = std::min(in, off);
            y[size_t(k)] += w * (v - y[size_t(k)]);
        }
    }
    for (int i = 0; i < n; ++i) {
        PolishVerdict v = chosen[size_t(i)].verdict;
        v.from = cut[size_t(i)] / double(kRate), v.to = cut[size_t(i) + 1] / double(kRate);
        out.verdicts.push_back(std::move(v));
    }
    if (progress) progress(1);
    return out;
}

// ---------------------------------------------------------------------------------------------------------------------
// En la canción
// ---------------------------------------------------------------------------------------------------------------------

std::shared_ptr<AudioBuffer> polishedVoice(const PolishPlan& plan, const PolishResult& r, const std::string& media, const AudioBuffer& sung, const AudioBuffer* had) {
    auto out = std::make_shared<AudioBuffer>(had && had->frames == sung.frames && had->sampleRate == sung.sampleRate ? *had : sung);
    if (!r.audio || r.audio->sampleRate != sung.sampleRate) return out;
    const std::vector<float>& x = r.audio->channels[0];
    const int64_t half = sung.sampleRate / 125;
    for (size_t i = 0; i < plan.lines.size() && i < r.verdicts.size(); ++i) {
        const PolishLine& l = plan.lines[i];
        const PolishVerdict& v = r.verdicts[i];
        if (l.media != media || !v.good()) continue;
        const int64_t shift = std::llround((l.from - l.at) * sung.sampleRate), a = std::llround(v.from * sung.sampleRate), b = std::llround(v.to * sung.sampleRate);
        for (int64_t k = std::max<int64_t>(0, a - half); k < std::min(int64_t(x.size()), b + half); ++k) {
            const int64_t to = k + shift;
            if (to < 0 || to >= out->frames) continue;
            const float w = std::min(std::clamp(float(k - (a - half)) / float(half), 0.0f, 1.0f), std::clamp(float(b + half - k) / float(half), 0.0f, 1.0f));
            for (auto& ch : out->channels) ch[size_t(to)] += w * (x[size_t(k)] - ch[size_t(to)]);
        }
    }
    return out;
}

int putPolish(Project& p, const PolishPlan& plan, const PolishResult& r, const std::vector<PolishedVoice>& voices) {
    const Track* const lead = leadTrack(p);
    if (!lead) return 0;
    int moved = 0;
    for (const PolishedVoice& v : voices) {
        const SungPolish* const old = polishOf(p, v.media);
        const std::string was = old ? old->to : std::string();
        int here = 0;
        for (Clip& c : p.findTrack(lead->id)->clips)
            if (!c.midi && (baseOf(c) == v.media || (!was.empty() && baseOf(c) == was))) setBase(c, v.audio->id), ++here;
        if (!here) continue;
        moved += here;
        SungPolish next{v.media, v.audio->id, old ? old->spans : std::vector<PolishSpan>()};
        const double rate = p.sampleRate;
        for (size_t i = 0; i < plan.lines.size() && i < r.verdicts.size(); ++i) {
            const PolishLine& l = plan.lines[i];
            if (l.media != v.media) continue;
            const PolishSpan s{std::llround(l.from * rate), std::llround(l.to * rate), int(r.verdicts[i].why)};
            const auto same = [&](const PolishSpan& x) { return sameVerse(x, s.from, s.to); };
            // Si esta pasada no lo mejora y la de antes sí, se queda la de antes.
            if (s.why != 0 && std::any_of(next.spans.begin(), next.spans.end(), [&](const PolishSpan& x) { return same(x) && x.why == 0; })) continue;
            std::erase_if(next.spans, same);
            next.spans.push_back(s);
        }
        std::sort(next.spans.begin(), next.spans.end(), [](const PolishSpan& a, const PolishSpan& b) { return a.from < b.from; });
        std::erase_if(p.song.polish, [&](const SungPolish& x) { return x.from == v.media; });
        p.song.polish.push_back(std::move(next));
        p.song.media.push_back(v.audio->id);   // es del programa, como el cantado: si se vuelve a cantar, se va con él
    }
    if (!moved) return 0;
    soundPolish(p, true);   // se repasa un verso con la de antes puesta: que no se quede mitad y mitad
    // De lo que ya no está en la canción no hace falta acordarse.
    std::erase_if(p.song.polish, [&](const SungPolish& x) { return std::none_of(lead->clips.begin(), lead->clips.end(), [&](const Clip& c) { return !c.midi && (baseOf(c) == x.from || baseOf(c) == x.to); }); });
    return moved;
}

PolishState polishState(const Project& p) {
    const Track* const lead = leadTrack(p);
    bool before = false;
    for (const Clip& c : lead ? lead->clips : std::vector<Clip>())
        if (const SungPolish* const x = c.midi || c.muted ? nullptr : polishOf(p, baseOf(c))) {
            if (baseOf(c) == x->to) return PolishState::Polished;
            before = true;
        }
    return before ? PolishState::Before : PolishState::None;
}

int soundPolish(Project& p, bool polished) {
    const Track* const lead = leadTrack(p);
    if (!lead) return 0;
    int n = 0;
    for (Clip& c : p.findTrack(lead->id)->clips)
        if (const SungPolish* const x = c.midi ? nullptr : polishOf(p, baseOf(c)))
            if (const std::string& want = polished ? x->to : x->from; baseOf(c) != want) setBase(c, want), ++n;
    return n;
}

std::map<std::string, PolishWhy> polishedLines(const Project& p, const Song& s) {
    std::map<std::string, PolishWhy> out;
    if (p.song.polish.empty()) return out;
    for (const Placed& x : placed(p, s))
        if (const PolishSpan* const v = triedOf(x)) out[x.line->id] = PolishWhy(std::clamp(v->why, 0, int(PolishWhy::Voice)));
    return out;
}

const char* polishWhy(PolishWhy w) {
    switch (w) {
        case PolishWhy::Good: return "Repasado por la IA";
        case PolishWhy::Missing: return "La IA no lo decía entero";
        case PolishWhy::Tune: return "La IA se iba de la melodía";
        case PolishWhy::Late: return "La IA iba a destiempo";
        default: return "Con la IA sonaba a otra voz";
    }
}

}  // namespace surge::song
