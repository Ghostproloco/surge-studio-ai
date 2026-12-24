// Del plan al proyecto: pistas, buses, efectos, automatizacion y marcadores; niveles medidos y master.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <thread>
#include <tuple>

#include "dsp/analysis/loudness.h"
#include "engine/rendering/render_graph.h"
#include "engine/timeline/edit_time.h"
#include "json.hpp"
#include "services/beat/beat_internal.h"
#include "services/export/exporter.h"
#include "services/jobs/job_manager.h"
#include "services/mastering/mastering.h"

namespace surge::beat {

using namespace fxp;

namespace {

// Aire que queda en la mezcla antes del master.
constexpr float kHeadroomDb = -6.0f;
constexpr float kFaderMin = -40.0f, kFaderMax = 6.0f;

int64_t atSample(double samplesPerBeat, int tick) { return int64_t(double(tick) * samplesPerBeat / kTicksPerBeat + 0.5); }

// La tonalidad como la escribe la barra de arriba ("Fm", "Bb"): es la lista en la que la busca para ensenarla.
std::string projectKey(int key, pitch::Scale s) {
    static const char* major[12] = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
    static const char* minor[12] = {"Cm", "C#m", "Dm", "Ebm", "Em", "Fm", "F#m", "Gm", "G#m", "Am", "Bbm", "Bm"};
    const int k = ((key % 12) + 12) % 12;
    return s == pitch::Scale::Major || s == pitch::Scale::MajorPentatonic ? major[k] : minor[k];
}

uint32_t partColor(Part p) {
    switch (p) {
        case Part::Kick: return 0xF87171;
        case Part::Bass: return 0xF5BB4B;
        case Part::Snare: return 0xFB7185;
        case Part::Hats: return 0xF2A93B;
        case Part::Perc: return 0xF28C38;
        case Part::Chords: return 0x34D399;
        case Part::Pad: return 0x2EC4B6;
        case Part::Arp: return 0x3FB8FF;
        case Part::Lead: return 0x8965FF;
        case Part::Counter: return 0xC084FC;
        case Part::Fx: return 0x7C8AA5;
        default: return 0x9CA5B8;
    }
}
TrackRole partRole(Part p) {
    switch (p) {
        case Part::Kick:
        case Part::Snare:
        case Part::Hats:
        case Part::Perc: return TrackRole::Drums;
        case Part::Bass: return TrackRole::Bass;
        case Part::Fx:
        case Part::Ambience: return TrackRole::Ambience;
        default: return TrackRole::Instrumental;
    }
}

Effect makeFx(FxType type, std::initializer_list<std::pair<int, float>> set) {
    Effect e;
    e.id = newId();
    e.type = type;
    e.params = fxDefaults(type);
    for (const auto& [i, v] : set) e.params[size_t(i)] = fxClampParam(type, i, v);
    return e;
}

struct Buses {
    std::string drums, music, reverb, delay;
};

// Los cuatro buses de la instrumental. 'kick' mueve el compresor de la musica en los generos que respiran.
Buses addBuses(Project& p, const BeatPlan& plan, const std::string& kick) {
    const GenreDef& g = genreDef(plan.request.genre);
    const MixDef& m = g.mix;
    Buses b;
    auto bus = [&](const char* name, uint32_t color, std::vector<Effect> chain) {
        Bus x;
        x.id = newId();
        x.name = name;
        x.color = color;
        x.inserts = std::move(chain);
        p.buses.push_back(x);
        return x.id;
    };
    const bool dusty = g.genre == Genre::LoFi || g.genre == Genre::BoomBap;
    if (std::any_of(plan.parts.begin(), plan.parts.end(), [](const PartPlan& x) { return x.inDrumBus; })) {
        std::vector<Effect> c = {makeFx(FxType::Compressor, {{CompThr, -20.0f}, {CompRatio, 1.0f + 0.5f * m.drumGlue}, {CompAtk, 14.0f}, {CompRel, 110.0f}, {CompKnee, 8.0f}, {CompMakeup, 0.6f * m.drumGlue}}),
                                 makeFx(FxType::Saturation, {{SatDrive, dusty ? 7.0f : 3.0f}, {SatType, 1}, {SatOut, dusty ? -2.0f : -0.8f}, {SatMix, dusty ? 70.0f : 50.0f}})};
        if (g.genre == Genre::LoFi) c.push_back(makeFx(FxType::Eq, {{EqLpf, 11000.0f}, {EqHsF, 6000.0f}, {EqHsG, -1.5f}}));
        b.drums = bus("Batería", 0xF87171, c);
    }
    // El bus de musica deja un hueco para la voz alrededor de 2,6 kHz. Donde se juntan muchos instrumentos en el mismo
    // registro (afrobeat, lo-fi) tambien se vacia un poco ese registro.
    const bool afro = g.genre == Genre::Afrobeat, lofi = g.genre == Genre::LoFi;
    std::vector<Effect> c = {makeFx(FxType::Eq, {{EqP1F, lofi ? 620.0f : 320.0f}, {EqP1G, afro ? -2.5f : (lofi ? -2.0f : -0.5f)}, {EqP1Q, 0.8f}, {EqP2F, 2600.0f}, {EqP2G, -1.5f}, {EqP2Q, 0.7f}, {EqHsF, 10000.0f}, {EqHsG, m.airDb}, {EqLpf, g.genre == Genre::LoFi ? 9500.0f : 20000.0f}})};
    if (dusty) c.push_back(makeFx(FxType::Saturation, {{SatDrive, 5.0f}, {SatType, 1}, {SatOut, -1.5f}, {SatMix, 60.0f}}));
    if (m.pump > 0 && !kick.empty()) {
        Effect e = makeFx(FxType::Compressor, {{CompThr, -22.0f}, {CompRatio, 1.0f / (1.0f - m.pump / 18.0f)}, {CompAtk, 2.0f}, {CompRel, float(std::clamp(60000.0 / plan.bpm * 0.38, 90.0, 260.0))}, {CompKnee, 6.0f}});
        e.sidechain = kick;
        c.push_back(e);
    }
    b.music = bus("Música", 0x34D399, c);
    b.reverb = bus("Reverb", 0x3FB8FF, {makeFx(FxType::Reverb, {{RevSize, m.reverbSize}, {RevDamp, m.reverbDamp}, {RevPre, 24.0f}, {RevWidth, 100.0f}, {RevLowCut, 240.0f}, {RevHighCut, 9000.0f}, {RevMix, 100.0f}})});
    p.buses.back().volumeDb = m.reverbDb + 7.0f;
    b.delay = bus("Delay", 0x8965FF, {makeFx(FxType::Delay, {{DlySync, float(m.delaySync)}, {DlyFb, 32.0f}, {DlyPing, 1.0f}, {DlyLowCut, 320.0f}, {DlyHighCut, 4200.0f}, {DlyMix, 100.0f}})});
    p.buses.back().volumeDb = -3.0f;
    return b;
}

// Proyecto aparte con solo la instrumental. Los faders quedan a 0 dB (los pone balance()).
Project makeProject(const BeatPlan& plan, int sampleRate) {
    Project p;
    p.id = newId();
    p.name = plan.describe();
    p.sampleRate = sampleRate;
    p.bpm = plan.bpm;
    p.timeSigNum = plan.num;
    p.timeSigDen = plan.den;
    p.key = projectKey(plan.key, plan.scale);
    const double spb = p.samplesPerBeat();
    const int bar = plan.barTicks();
    for (const PartPlan& part : plan.parts) {
        Track& t = edit::addInstrumentTrack(p, part.name, part.type);
        t.instrument.params = part.params;
        t.color = partColor(part.part);
        t.role = partRole(part.part);
        t.pan = part.pan;
        for (size_t i = 0; i < plan.sections.size(); ++i) {
            if (part.notes[i].empty()) continue;
            const SectionPlan& s = plan.sections[i];
            const int64_t from = atSample(spb, s.firstBar * bar), to = atSample(spb, (s.firstBar + s.bars) * bar);
            const std::string id = edit::addMidiClip(p, t.id, from, to - from, s.name);
            Clip* c = p.findClip(id);
            for (const Note& n : part.notes[i]) {
                const int64_t a = atSample(spb, s.firstBar * bar + n.start) - from, b = atSample(spb, s.firstBar * bar + n.start + n.length) - from;
                c->notes.push_back({a, std::max<int64_t>(1, b - a), n.pitch, n.velocity});
            }
        }
        for (const FxSpec& f : part.chain) {
            Effect e;
            e.id = newId();
            e.type = f.type;
            e.params = f.params;
            t.inserts.push_back(e);
        }
        for (const AutoLane& a : part.automation) {
            std::vector<AutoPoint> pts;
            for (const auto& [tick, v] : a.points) pts.push_back({atSample(spb, tick), v});
            if (a.target.empty()) {
                t.volumeAuto = pts;
            } else if (a.target == "pan") {
                t.paramAuto.push_back({"pan", pts});
            } else {
                const size_t slash = a.target.find('/');
                const size_t k = size_t(std::atoi(a.target.c_str()));
                if (k < t.inserts.size()) t.paramAuto.push_back({"fx/" + t.inserts[k].id + "/" + a.target.substr(slash + 1), pts});
            }
        }
    }
    auto trackOf = [&](Part x) -> std::string {
        for (size_t k = 0; k < plan.parts.size(); ++k)
            if (plan.parts[k].part == x) return p.tracks[k].id;
        return {};
    };
    const Buses b = addBuses(p, plan, trackOf(Part::Kick));
    for (size_t k = 0; k < plan.parts.size(); ++k) {
        const PartPlan& part = plan.parts[k];
        Track& t = p.tracks[k];
        const bool music = part.part == Part::Chords || part.part == Part::Pad || part.part == Part::Arp || part.part == Part::Lead || part.part == Part::Counter;
        t.outputBus = part.inDrumBus ? b.drums : (music ? b.music : std::string());
        if (part.reverbDb > kAutoMinDb) t.sends.push_back({b.reverb, part.reverbDb, false});
        if (part.delayDb > kAutoMinDb) t.sends.push_back({b.delay, part.delayDb, false});
        for (size_t f = 0; f < part.chain.size(); ++f)
            if (part.chain[f].key != Part::Count) t.inserts[f].sidechain = trackOf(part.chain[f].key);
    }
    for (const SectionPlan& s : plan.sections) p.markers.push_back({newId(), s.name, atSample(spb, s.firstBar * bar)});
    return p;
}

// ---- Niveles ----
struct Solo {
    double lufs = -200, peakDb = -200;
};
// La pista 'k' sola, sin buses ni envios ni lo que le hace el bombo, en su tramo con mas notas.
Solo measureSolo(const Project& p, const BeatPlan& plan, size_t k, const std::atomic<bool>* cancel) {
    Project q;
    q.sampleRate = p.sampleRate;
    q.bpm = p.bpm;
    q.timeSigNum = p.timeSigNum;
    q.timeSigDen = p.timeSigDen;
    q.tracks.push_back(p.tracks[k]);
    Track& t = q.tracks[0];
    t.outputBus.clear();
    t.sends.clear();
    t.volumeAuto.clear();
    t.paramAuto.clear();
    t.volumeDb = 0;
    t.pan = 0;
    std::erase_if(t.inserts, [](const Effect& e) { return !e.sidechain.empty(); });
    // La seccion mas fuerte: estribillo antes que verso, y dentro la que mas toca.
    int best = -1;
    double score = -1;
    for (size_t i = 0; i < plan.sections.size(); ++i) {
        const auto& v = plan.parts[k].notes[i];
        if (v.empty()) continue;
        double energy = 0;
        for (const Note& n : v) energy += double(n.velocity) * n.velocity;
        const double s = energy / plan.sections[i].bars * (1.0 + 0.2 * plan.sections[i].level);
        if (s > score) {
            score = s;
            best = int(i);
        }
    }
    Solo r;
    if (best < 0) return r;
    const double spb = p.samplesPerBeat();
    const SectionPlan& s = plan.sections[size_t(best)];
    // Hasta ocho compases (dieciseis segundos como mucho) desde donde empieza a tocar.
    const int firstTick = plan.parts[k].notes[size_t(best)].front().start / plan.barTicks() * plan.barTicks();
    const int64_t from = atSample(spb, s.firstBar * plan.barTicks() + firstTick);
    const int64_t to = std::min(atSample(spb, (s.firstBar + s.bars) * plan.barTicks()), from + std::min<int64_t>(atSample(spb, 8 * plan.barTicks()), int64_t(16) * p.sampleRate));
    TrackSlots slots;
    MediaPool pool;
    const auto graph = buildRenderGraph(q, pool, slots);
    ExportProgress ep;
    if (cancel && cancel->load()) return r;
    const auto buf = renderOffline(*graph, from, to, &ep);
    if (!buf) return r;
    const LevelReport l = measureLevels(*buf);
    r.lufs = l.integratedLufs;
    r.peakDb = l.samplePeakDb;
    return r;
}

float halfDb(double v) { return float(std::floor(v * 2.0 + 0.5) * 0.5); }

// Hilos para medir y mezclar. En la version web no hay: todo se hace en el que llama.
int workers(int asked) {
#ifdef SURGE_NO_THREADS
    (void)asked;
    return 1;
#else
    return asked > 0 ? std::min(asked, 16) : std::clamp(int(std::thread::hardware_concurrency()) / 2, 1, 4);
#endif
}

// Hace las tareas 0..n-1 entre los hilos que toquen. El que llama tambien trabaja.
void shareOut(size_t n, int threads, const std::function<void(size_t)>& job) {
    std::atomic<size_t> next{0};
    auto work = [&] {
        for (size_t k = next++; k < n; k = next++) job(k);
    };
    std::vector<std::thread> pool;
    for (size_t i = 1; i < std::min(size_t(std::max(1, threads)), n); ++i) pool.emplace_back(work);
    work();
    for (std::thread& t : pool) t.join();
}

// 'only': las unicas partes cuyo nivel hace falta (vacio: todas). El bombo se mide siempre: los compresores le escuchan.
bool balance(Project& p, const BeatPlan& plan, const std::vector<Part>& only, int threads, const std::atomic<bool>* cancel, std::atomic<double>* progress, double upTo) {
    std::vector<size_t> todo;
    for (size_t k = 0; k < p.tracks.size(); ++k) {
        const Part x = plan.parts[k].part;
        if (only.empty() || x == Part::Kick || std::find(only.begin(), only.end(), x) != only.end()) todo.push_back(k);
    }
    std::vector<Solo> solo(p.tracks.size());
    std::atomic<size_t> done{0};
    shareOut(todo.size(), threads, [&](size_t i) {
        if (cancel && cancel->load()) return;
        solo[todo[i]] = measureSolo(p, plan, todo[i], cancel);
        if (progress) progress->store(0.02 + (upTo - 0.02) * double(++done) / double(todo.size()));
    });
    if (cancel && cancel->load()) return false;
    double kickPeak = -200;
    for (size_t k = 0; k < solo.size(); ++k) {
        if (plan.parts[k].part == Part::Kick) kickPeak = solo[k].peakDb;
        if (solo[k].lufs < -90) continue;
        p.tracks[k].volumeDb = std::clamp(halfDb(plan.parts[k].targetLufs + kHeadroomDb - solo[k].lufs), kFaderMin, kFaderMax);
    }
    // Los compresores que escuchan al bombo (antes de su fader) se ajustan a su pico: 18 dB por debajo.
    if (kickPeak > -60) {
        auto fix = [&](std::vector<Effect>& chain) {
            for (Effect& e : chain)
                if (!e.sidechain.empty()) e.params[CompThr] = fxClampParam(e.type, CompThr, float(kickPeak - 18.0));
        };
        for (Track& t : p.tracks) fix(t.inserts);
        for (Bus& b : p.buses) fix(b.inserts);
    }
    return true;
}

// Por donde cortar la cancion para calcularla a trozos y que salga igual que de un tiron. Cada trozo se empieza a calcular
// antes de su sitio, para que le lleguen las colas y los compresores de lo anterior. Las dos cosas, al empezar un compas y
// mejor donde no haya ninguna nota a medias (casi siempre, al cambiar de parte o de acorde): un colchon cogido por la
// mitad suena con otra fase.
struct Pieces {
    std::vector<int64_t> at, from;  // donde empieza cada uno, y desde donde se calcula
};
Pieces pieces(const Project& p, int64_t end, size_t n) {
    const double bar = p.samplesPerBar(), slack = p.sampleRate / 50.0;
    const int bars = int(double(end) / bar) + 1;
    std::vector<int> held(size_t(bars) + 1, 0);  // notas que cruzan el principio de cada compas
    for (const Track& t : p.tracks)
        for (const Clip& c : t.clips)
            for (const MidiNote& x : c.notes) {
                const double a = double(c.start + x.start) + slack, b = double(c.start + x.start + x.length) - slack;
                for (int k = int(a / bar) + 1; k <= bars && k * bar < b; ++k) ++held[size_t(k)];
            }
    Pieces out{{0}, {0}};
    for (size_t k = 1; k < n; ++k) {
        const double want = double(end) * double(k) / double(n) / bar, room = double(end) / double(n) / bar / 4.0;
        int best = std::clamp(int(want + 0.5), 0, bars);
        for (int j = std::max(1, int(std::ceil(want - room))); j <= std::min(bars, int(want + room)); ++j) {
            const int d = held[size_t(j)] - held[size_t(best)];
            if (d < 0 || (d == 0 && std::fabs(j - want) < std::fabs(best - want))) best = j;
        }
        const int64_t at = std::min(end, int64_t(best * bar + 0.5));
        if (at <= out.at.back() || at >= end) continue;  // muy corta: no hay compases para todos
        int from = std::max(0, int((double(at) - 2.5 * p.sampleRate) / bar));
        for (int j = from - 1; j >= std::max(0, best - 9) && held[size_t(from)] > 0; --j)
            if (held[size_t(j)] < held[size_t(from)]) from = j;
        out.at.push_back(at);
        out.from.push_back(int64_t(from * bar + 0.5));
    }
    return out;
}

// La cancion entera, para medirla, calcular el master y poder oirla. Va a trozos en varios hilos; cada uno entra con un
// fundido de 10 ms sobre el final del que va delante. Los trozos dependen de la cancion y no de los hilos: el master sale
// igual en cualquier equipo.
std::shared_ptr<AudioBuffer> mixdown(const Project& p, int threads, const std::atomic<bool>* cancel, std::atomic<double>* progress, double from, double upTo) {
    MediaPool pool;
    int64_t end = p.contentEnd();
    {
        TrackSlots slots;
        end += buildRenderGraph(p, pool, slots)->tailFrames;
    }
    const Pieces cut = pieces(p, end, 4 * size_t(std::max(1.0, double(end) / p.sampleRate / 80.0 + 0.5)));
    const size_t n = cut.at.size();
    const int64_t fade = p.sampleRate / 100;
    std::vector<std::vector<float>> before(n * 2);  // lo que trae cada trozo justo antes de su sitio
    auto out = std::make_shared<AudioBuffer>();
    out->allocate(2, end, p.sampleRate);
    std::vector<ExportProgress> ep(n);
    const ProgressMirror mirror([&] {
        double sum = 0;
        for (ExportProgress& e : ep) {
            if (cancel && cancel->load()) e.cancel.store(true);
            sum += std::min(1.0, e.fraction.load() / 0.8);
        }
        if (progress) progress->store(from + (upTo - from) * sum / double(n));
    });
    std::atomic<bool> bad{false};
    shareOut(n, threads, [&](size_t k) {
        if (cancel && cancel->load()) return;
        const int64_t a = cut.at[k], b = k + 1 < n ? cut.at[k + 1] : end, early = a - cut.from[k];
        TrackSlots slots;
        MediaPool none;
        const auto x = renderOffline(*buildRenderGraph(p, none, slots), a - early, b, &ep[k]);
        if (!x) {
            bad.store(true);
            return;
        }
        for (size_t c = 0; c < 2; ++c) {
            const auto here = x->channels[c].begin() + long(early);
            std::copy(here, x->channels[c].end(), out->channels[c].begin() + long(a));
            before[2 * k + c].assign(here - long(std::min(early, fade)), here);
        }
    });
    if (bad.load() || (cancel && cancel->load())) return nullptr;
    for (size_t k = 1; k < n; ++k)
        for (size_t c = 0; c < 2; ++c) {
            const std::vector<float>& v = before[2 * k + c];
            float* y = out->channels[c].data() + cut.at[k] - int64_t(v.size());
            for (size_t i = 0; i < v.size(); ++i) y[i] += (v[i] - y[i]) * (float(i) + 0.5f) / float(v.size());
        }
    return out;
}

// Lo que se oye de una idea antes de elegirla: la mezcla pasada por el master que le ha tocado. Una cancion se corta
// donde deja de oirse; un bucle dura sus compases justos y lleva sus colas al principio, como cuando se repite.
std::shared_ptr<AudioBuffer> asHeard(const AudioBuffer& mix, const BeatPlan& plan, double samplesPerBeat, const std::vector<Effect>& chain, const std::atomic<bool>* cancel) {
    const int64_t bars = std::min(mix.frames, atSample(samplesPerBeat, plan.bars() * plan.barTicks()));
    if (plan.request.loop && bars > 0) {
        AudioBuffer twice;  // dos vueltas: a la segunda los compresores ya vienen de la primera
        twice.allocate(2, bars * 2, mix.sampleRate);
        for (size_t c = 0; c < 2; ++c) {
            std::vector<float>& y = twice.channels[c];
            for (int64_t i = 0; i < mix.frames; ++i) y[size_t(i % bars)] += mix.channels[c][size_t(i)];
            std::copy(y.begin(), y.begin() + long(bars), y.begin() + long(bars));
        }
        const std::shared_ptr<AudioBuffer> x = applyChain(twice, chain, plan.bpm, nullptr, cancel);
        if (!x || x->frames < bars * 2) return nullptr;
        for (auto& ch : x->channels) ch.erase(ch.begin(), ch.begin() + long(bars)), ch.resize(size_t(bars));
        x->frames = bars;
        return x;
    }
    const std::shared_ptr<AudioBuffer> x = applyChain(mix, chain, plan.bpm, nullptr, cancel);
    if (!x) return nullptr;
    int64_t last = x->frames;
    const auto quiet = [&](int64_t i) { return std::fabs(x->channels[0][size_t(i)]) < 3e-4f && std::fabs(x->channels[1][size_t(i)]) < 3e-4f; };
    while (last > bars && quiet(last - 1)) --last;
    for (auto& ch : x->channels) ch.resize(size_t(last));
    x->frames = last;
    return x;
}

}  // namespace

std::vector<float> wavePeaks(const AudioBuffer& a, int columns) {
    std::vector<float> v(size_t(std::max(0, columns)));
    for (size_t k = 0; k < v.size(); ++k) {
        const int64_t from = a.frames * int64_t(k) / int64_t(v.size()), to = a.frames * int64_t(k + 1) / int64_t(v.size());
        for (const std::vector<float>& ch : a.channels)
            for (int64_t i = from; i < to; ++i) v[k] = std::max(v[k], std::fabs(ch[size_t(i)]));
    }
    return v;
}

namespace {

// Lo que tardo la ultima vez en este equipo: cada pista que se mide y cada segundo de musica que se mezcla.
std::atomic<double> g_perTrack{0.6}, g_perSecond{0.10};

double secondsSince(std::chrono::steady_clock::time_point t) { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); }

}  // namespace

bool hasNotes(const BeatPlan& p) {
    return std::any_of(p.parts.begin(), p.parts.end(), [](const PartPlan& x) { return x.part == Part::Bass || x.part == Part::Chords || x.part == Part::Pad || x.part == Part::Arp || x.part == Part::Lead || x.part == Part::Counter; });
}

BeatPlan skeleton(const BeatPlan& p) {
    BeatPlan s = p;
    const auto drum = [](const PartPlan& x) { return x.part == Part::Kick || x.part == Part::Snare || x.part == Part::Hats || x.part == Part::Perc; };
    // Sin batería (un corrido, «solo a piano») se le da entera: con el bajo y los acordes solos la red se iba del tempo (133,45 pidiendo 134), y así va clavada.
    if (std::none_of(p.parts.begin(), p.parts.end(), drum)) return s;
    if (!p.find(Part::Chords) && !p.find(Part::Pad) && !p.find(Part::Arp) && !p.find(Part::Lead) && !p.find(Part::Counter)) {   // «solo batería», «sin melodía»: los acordes no se han pedido
        std::erase_if(s.parts, [&](const PartPlan& x) { return !drum(x) && x.part != Part::Bass; });
        return s;
    }
    std::erase_if(s.parts, [&](const PartPlan& x) { return !drum(x); });
    int loop = 0;
    for (const int t : p.chordTicks) loop += t;
    if (p.chords.empty() || loop <= 0) return s;
    PartPlan pad;
    pad.part = Part::Pad;
    pad.name = "Acordes guía";
    // Con un sonido que se sostiene: con uno que se apaga, o sin ninguno (en un dembow no hay ni colchón ni acordes), solo se le oía el acorde en la mitad de los compases.
    if (const PartPlan* const like = p.find(Part::Pad)) pad.type = like->type, pad.params = like->params, pad.preset = like->preset;
    else if (const InstrumentPreset* const warm = findInstrumentPreset("pad_calido")) pad.type = warm->type, pad.params = warm->params, pad.preset = warm->key;
    pad.targetLufs = -20;
    for (const SectionPlan& sec : p.sections) {
        std::vector<Note> notes;
        const int end = sec.bars * p.barTicks();
        for (int at = 0, i = 0; at < end; i = (i + 1) % int(p.chords.size())) {   // el ciclo de acordes empieza con cada parte
            const int length = std::min(p.chordTicks[size_t(i)], end - at);
            const compose::Chord& c = p.chords[size_t(i)];
            const int root = c.bass >= 0 ? c.bass : c.root;
            notes.push_back({at, length, 48 + root - (root > 7 ? 12 : 0), 84});                              // la raíz, grave
            for (const int pc : compose::chordPitchClasses(c)) notes.push_back({at, length, 60 + pc, 76});   // y el acorde apretado, por el do central
            at += length;
        }
        pad.notes.push_back(std::move(notes));
    }
    // En una balada la batería no entra hasta el estribillo, y con el colchón solo no hay tempo que seguir en un minuto: ahí, el acorde se toca en cada tiempo. Las entradas de
    // unos segundos se quedan como están, que así se han medido.
    PartPlan pulse;
    pulse.part = Part::Chords;
    pulse.name = "Pulso guía";
    if (const InstrumentPreset* const piano = findInstrumentPreset("piano_cola")) pulse.type = piano->type, pulse.params = piano->params, pulse.preset = piano->key;
    pulse.targetLufs = -20;
    pulse.notes.resize(p.sections.size());
    std::vector<bool> bare;
    for (size_t i = 0; i < p.sections.size(); ++i) {
        size_t hits = 0;
        for (const PartPlan& x : s.parts) hits += i < x.notes.size() ? x.notes[i].size() : 0;
        bare.push_back(hits < size_t(p.sections[i].bars));
    }
    const double second = p.bpm / 60 * kTicksPerBeat;
    bool any = false;
    for (size_t i = 0; i < bare.size();) {
        size_t j = i;
        double length = 0;
        for (; j < bare.size() && bare[j]; ++j) length += p.sections[j].bars * p.barTicks() / second;
        for (size_t k = i; k < j && length > 12; ++k)
            for (const Note& n : pad.notes[k])
                for (int t = n.start; t < n.start + n.length; t += kTicksPerBeat) pulse.notes[k].push_back({t, std::min(kTicksPerBeat * 15 / 16, n.start + n.length - t), n.pitch, t % p.barTicks() == 0 ? 100 : 80}), any = true;
        i = std::max(j, i + 1);
    }
    s.parts.push_back(std::move(pad));
    if (any) s.parts.push_back(std::move(pulse));
    return s;
}

Project sketch(const BeatPlan& p, int sampleRate) { return makeProject(p, sampleRate); }

double estimateBuildSeconds(const BeatRequest& r, const BuildOptions& o) {
    const BeatPlan plan = compose(r);
    const double tracks = double(o.only.empty() ? plan.parts.size() : std::min(o.only.size() + 1, plan.parts.size()));
    double s = 0.2;
    if (o.balance) s += tracks * g_perTrack.load();
    if (o.master && o.only.empty()) s += plan.seconds() * g_perSecond.load();
    return s;
}

BeatBuild build(const BeatRequest& r, const BuildOptions& o, const std::atomic<bool>* cancel, std::atomic<double>* progress) {
    BeatBuild b;
    auto stop = [&] { return cancel && cancel->load(); };
    auto fail = [&](const char* why) {
        b.error = why;
        return b;
    };
    if (o.sampleRate < 8000 || o.sampleRate > 384000) return fail("La frecuencia de muestreo del proyecto no es válida. Revísala en Ajustes.");
    b.plan = compose(r);
    if (b.plan.parts.empty()) return fail("Con todo lo que has quitado no queda nada que suene. Deja al menos la batería, el bajo o la melodía.");
    b.project = makeProject(b.plan, o.sampleRate);
    if (progress) progress->store(0.02);
    const bool master = o.master && o.only.empty();
    auto t0 = std::chrono::steady_clock::now();
    if (o.balance) {
        if (!balance(b.project, b.plan, o.only, workers(o.threads), cancel, progress, master ? 0.25 : 0.98)) return fail("Creación cancelada.");
        if (o.only.empty()) g_perTrack.store(secondsSince(t0) / double(b.plan.parts.size()));
    }
    if (stop()) return fail("Creación cancelada.");
    for (Sound s : b.plan.missing) b.notes.push_back(std::string("No ha quedado sitio para «") + soundName(s) + "» en esta idea.");
    const bool listen = o.listen && o.only.empty();
    std::shared_ptr<AudioBuffer> mix;
    if (master || listen) {
        t0 = std::chrono::steady_clock::now();
        mix = mixdown(b.project, workers(o.threads), cancel, progress, 0.25, 0.80);
        if (!mix || stop()) return fail("Creación cancelada.");
    }
    if (master) {
        MasterSettings ms;
        ms.targetLufs = o.targetLufs;
        ms.ceilingDb = o.ceilingDb;
        ms.tonal = false;  // el color de cada genero ya esta en su mezcla
        ms.glue = true;
        std::atomic<double> mp{0};
        MasterPlan plan;
        {
            const ProgressMirror mirror([&] {
                if (progress) progress->store(0.80 + (listen ? 0.15 : 0.19) * mp.load());
            });
            plan = planMaster(*mix, ms, b.plan.bpm, cancel, &mp);
        }
        if (stop()) return fail("Creación cancelada.");
        if (!plan.ok) return fail("No se pudo masterizar la instrumental. Prueba a crearla sin master.");
        MasteringInfo& info = b.project.mastering;
        info.active = true;
        info.preset = "streaming";
        info.targetLufs = ms.targetLufs;
        info.ceilingDb = ms.ceilingDb;
        info.tonal = ms.tonal;
        info.glue = ms.glue;
        info.lufsBefore = plan.before.lufs;
        info.tpBefore = plan.before.truePeakDb;
        info.lufsAfter = b.lufs = plan.lufsAfter;
        info.tpAfter = b.truePeakDb = plan.truePeakAfter;
        info.maxGrDb = plan.maxGrDb;
        info.notes = plan.notes;
        for (Effect e : plan.chain) {
            e.id = newId();
            info.fxIds.push_back(e.id);
            b.project.masterInserts.push_back(std::move(e));
        }
        if (b.plan.seconds() > 5) g_perSecond.store(secondsSince(t0) / b.plan.seconds());
    }
    if (listen) {
        b.audio = asHeard(*mix, b.plan, b.project.samplesPerBeat(), b.project.masterInserts, cancel);
        if (!b.audio || stop()) return fail("Creación cancelada.");
    }
    b.project.beat.recipe = requestToText(b.plan.request);
    for (size_t k = 0; k < b.plan.parts.size(); ++k) b.project.beat.tracks.emplace_back(partKey(b.plan.parts[k].part), b.project.tracks[k].id);
    for (const Bus& x : b.project.buses) b.project.beat.busIds.push_back(x.id);
    for (const Marker& m : b.project.markers) b.project.beat.markerIds.push_back(m.id);
    b.ok = true;
    if (progress) progress->store(1.0);
    return b;
}

// ---- Meterla en el proyecto ----
namespace {

struct Placer {
    Project& p;                         // copia de trabajo
    const BeatBuild& b;
    double k;                           // muestras de la instrumental -> muestras de este proyecto
    int64_t start;
    std::map<std::string, std::string> ids;  // identificadores de la instrumental -> los de este proyecto

    int64_t at(int64_t pos) const { return start + int64_t(double(pos) * k + 0.5); }
    std::string fresh(const std::string& old) {
        auto it = ids.find(old);
        if (it != ids.end()) return it->second;
        return ids[old] = newId();
    }
    std::string mapped(const std::string& old) const {
        auto it = ids.find(old);
        return it == ids.end() ? std::string() : it->second;
    }
    std::vector<Clip> clips(const Track& src) {
        std::vector<Clip> out;
        for (Clip c : src.clips) {
            c.id = newId();
            const int64_t a = at(c.start), e = at(c.end());
            for (MidiNote& n : c.notes) {
                const int64_t na = at(c.start + n.start) - a, nb = at(c.start + n.start + n.length) - a;
                n.start = na;
                n.length = std::max<int64_t>(1, nb - na);
            }
            c.start = a;
            c.length = e - a;
            out.push_back(std::move(c));
        }
        return out;
    }
    std::vector<Effect> chain(const std::vector<Effect>& src) {
        std::vector<Effect> out = src;
        for (Effect& e : out) {
            e.id = fresh(e.id);
            if (!e.sidechain.empty()) e.sidechain = mapped(e.sidechain);
        }
        return out;
    }
    // Copia entera de una pista con todo lo suyo. Sus identificadores nuevos ya estan en 'ids'.
    Track track(const Track& src) {
        Track t = src;
        t.id = mapped(src.id);
        t.clips = clips(src);
        t.inserts = chain(src.inserts);
        for (AutoPoint& a : t.volumeAuto) a.pos = at(a.pos);
        for (ParamLane& l : t.paramAuto) {
            for (AutoPoint& a : l.points) a.pos = at(a.pos);
            if (l.target.rfind("fx/", 0) == 0) {
                const size_t s = l.target.find('/', 3);
                l.target = "fx/" + mapped(l.target.substr(3, s - 3)) + l.target.substr(s);
            }
        }
        for (Send& s : t.sends) s.busId = mapped(s.busId);
        if (!t.outputBus.empty()) t.outputBus = mapped(t.outputBus);
        return t;
    }
};

const PartPlan* planOf(const BeatPlan& p, const std::string& key) {
    for (const PartPlan& x : p.parts)
        if (key == partKey(x.part)) return &x;
    return nullptr;
}

// ---- Lo que ha tocado la persona ----
// 'was': como lo dejó el programa. 'mine': como está. 'next': como lo pone ahora el programa, que se queda además con lo que cambia de 'was' a 'mine'.
bool alike(float a, float b) { return std::fabs(a - b) < 0.02f; }

void keepEffects(const std::vector<Effect>& was, const std::vector<Effect>& mine, std::vector<Effect>& next, bool threshold) {
    const auto measured = [&](const Effect& e, size_t k) { return !threshold && !e.sidechain.empty() && k == size_t(CompThr); };   // no se sabe cuál puso
    const auto same = [&](const Effect& a, const Effect& b) {
        for (size_t k = 0; k < a.params.size(); ++k)
            if (!measured(a, k) && !alike(a.params[k], b.params[k])) return false;
        return a.enabled == b.enabled;
    };
    // De cada efecto del programa, cuál es ahora: el que sigue igual o, si no, el primero de su clase.
    std::vector<int> now(was.size(), -1), heir(was.size(), -1);
    std::vector<char> taken(mine.size(), 0), used(next.size(), 0);
    for (const bool exact : {true, false})
        for (size_t i = 0; i < was.size(); ++i)
            for (size_t j = 0; j < mine.size() && now[i] < 0; ++j)
                if (!taken[j] && mine[j].type == was[i].type && (!exact || same(was[i], mine[j]))) now[i] = int(j), taken[j] = 1;
    for (size_t i = 0; i < was.size(); ++i)
        for (size_t k = 0; k < next.size() && heir[i] < 0; ++k)
            if (!used[k] && next[k].type == was[i].type) heir[i] = int(k), used[k] = 1;
    std::vector<Effect> out;
    for (size_t j = 0; j < mine.size(); ++j) {
        const auto i = std::find(now.begin(), now.end(), int(j));
        if (i == now.end()) {   // lo ha añadido la persona
            out.push_back(mine[j]);
            continue;
        }
        const size_t w = size_t(i - now.begin());
        if (heir[w] < 0) continue;   // al sonido de ahora ya no le hace falta
        Effect e = next[size_t(heir[w])];
        for (size_t k = 0; k < e.params.size(); ++k)
            if (!measured(was[w], k) && !alike(was[w].params[k], mine[j].params[k])) e.params[k] = mine[j].params[k];
        if (was[w].enabled != mine[j].enabled) e.enabled = mine[j].enabled;
        out.push_back(std::move(e));
    }
    for (size_t k = 0; k < next.size(); ++k)   // los que estrena van en su orden; los que quitó la persona no vuelven
        if (!used[k]) out.insert(out.begin() + long(std::min(k, out.size())), next[k]);
    if (out.size() > size_t(kMaxInserts)) out.resize(size_t(kMaxInserts));
    next = std::move(out);
}

// El nombre acaba en el de un instrumento: lo puso el programa.
bool namesSound(const std::string& name) {
    static const std::string dot = " · ";
    const size_t at = name.rfind(dot);
    if (at == std::string::npos) return false;
    for (int k = 0; k < int(InstrumentType::Count); ++k)
        for (const InstrumentPreset& q : instrumentPresets(InstrumentType(k)))
            if (name.compare(at + dot.size(), std::string::npos, q.name) == 0) return true;
    return false;
}

// 'bus': de un bus de 'was' al que es en el proyecto.
void keepTouches(const Track& was, const Track& mine, Track& next, const std::map<std::string, std::string>& bus, bool faders, bool threshold, bool sameInstrument) {
    const auto here = [&](const std::string& id) {
        const auto it = bus.find(id);
        return it == bus.end() ? std::string() : it->second;
    };
    if (faders) next.volumeDb = std::clamp(next.volumeDb + mine.volumeDb - was.volumeDb, -60.0f, kFaderMax);
    if (!alike(mine.pan, was.pan)) next.pan = std::clamp(next.pan + mine.pan - was.pan, -1.0f, 1.0f);
    const bool own = !(mine.instrument.type == was.instrument.type && std::equal(mine.instrument.params.begin(), mine.instrument.params.end(), was.instrument.params.begin(), alike));   // le ha puesto otro
    if (mine.name != was.name && ((own && sameInstrument) || !namesSound(mine.name))) next.name = mine.name;   // «Arpegio · Piano» no vale si vuelve a ser una guitarra
    if (mine.color != was.color) next.color = mine.color;
    if (mine.role != was.role) next.role = mine.role;
    if (mine.outputBus != here(was.outputBus)) next.outputBus = mine.outputBus;
    next.polarityInvert = mine.polarityInvert;
    if (sameInstrument && own) next.instrument = mine.instrument;
    keepEffects(was.inserts, mine.inserts, next.inserts, threshold);
    std::erase_if(next.paramAuto, [&](const ParamLane& l) {   // la automatización de un efecto que ya no está
        return l.target.rfind("fx/", 0) == 0 && std::none_of(next.inserts.begin(), next.inserts.end(), [&](const Effect& e) { return l.target.rfind("fx/" + e.id + "/", 0) == 0; });
    });
    std::vector<Send> sends;
    const auto find = [](const std::vector<Send>& v, const std::string& id) { return std::find_if(v.begin(), v.end(), [&](const Send& x) { return x.busId == id; }); };
    std::vector<Send> put = was.sends;
    for (Send& x : put) x.busId = here(x.busId);
    for (Send x : next.sends) {
        const auto w = find(put, x.busId), m = find(mine.sends, x.busId);
        if (w != put.end() && m == mine.sends.end()) continue;   // lo quitó la persona
        if (w != put.end()) x.levelDb = std::clamp(x.levelDb + m->levelDb - w->levelDb, kAutoMinDb, kAutoMaxDb), x.preFader = m->preFader;
        else if (m != mine.sends.end()) x = *m;
        sends.push_back(x);
    }
    for (const Send& x : mine.sends)
        if (find(put, x.busId) == put.end() && find(sends, x.busId) == sends.end() && sends.size() < size_t(kMaxSends)) sends.push_back(x);
    next.sends = std::move(sends);
}

// Las notas van por partes de la canción: donde el programa escribiría lo mismo que antes, se queda lo que haya, con lo retocado a mano. 'fresh' son las de ahora.
// Las dos empiezan en 'start' y van al mismo tempo.
std::vector<Clip> keepNotes(const Project& p, const std::vector<Clip>& mine, std::vector<Clip> fresh, const PartPlan& was, const BeatPlan& before, const PartPlan& now, const BeatPlan& after, int64_t start) {
    const double tick = p.samplesPerBeat() / kTicksPerBeat;
    const auto edge = [&](const BeatPlan& x, size_t i) { return start + atSample(tick * kTicksPerBeat, (i < x.sections.size() ? x.sections[i].firstBar : x.bars()) * x.barTicks()); };
    // De qué parte de antes sale cada una. Si se ha quitado o metido alguna, las demás siguen en su orden.
    const bool same = before.sections.size() == after.sections.size() && std::equal(before.sections.begin(), before.sections.end(), after.sections.begin(), [](const SectionPlan& a, const SectionPlan& b) { return a.kind == b.kind && a.bars == b.bars; });
    std::vector<int> from(after.sections.size(), -1);
    size_t next = 0;
    bool any = false, all = same;
    for (size_t i = 0; i < from.size(); ++i) {
        for (size_t j = same ? i : next; j < (same ? i + 1 : before.sections.size()); ++j)
            if (before.sections[j].kind == after.sections[i].kind && before.sections[j].bars == after.sections[i].bars && was.notes[j] == now.notes[i]) {
                from[i] = int(j), next = j + 1, any = true;
                break;
            }
        all = all && from[i] >= 0;
    }
    if (all) return mine;
    if (!any) return fresh;
    std::vector<Clip> out;
    const int64_t slack = p.sampleRate / 100, soft = p.sampleRate / 200;   // un clip que cruza se corta un pelo antes: una nota adelantada va con lo que viene
    const auto take = [&](const std::vector<Clip>& list, int64_t a, int64_t b, int64_t by) {
        for (const Clip& c : list) {
            const int64_t x = c.start >= a - slack ? c.start : a - soft, y = c.end() <= b + slack ? c.end() : b - soft;
            if (y - x < std::min(slack, c.length) || c.start > b - slack || c.end() < a + slack) continue;
            Clip k = c;
            if (std::any_of(out.begin(), out.end(), [&](const Clip& o) { return o.id == c.id; })) k.id = newId();
            k.offset += x - c.start, k.start = x + by, k.length = y - x;
            out.push_back(std::move(k));
        }
    };
    for (size_t i = 0; i < from.size();) {
        if (from[i] < 0) {
            take(fresh, edge(after, i), edge(after, i + 1), 0);
            ++i;
            continue;
        }
        size_t z = i + 1;   // las que van seguidas, de una vez: así no se corta lo que las une
        while (z < from.size() && from[z] == from[z - 1] + 1) ++z;
        const size_t a = size_t(from[i]), b = size_t(from[z - 1]) + 1;
        take(mine, a == 0 && i == 0 ? INT64_MIN / 4 : edge(before, a), b == before.sections.size() && z == from.size() ? INT64_MAX / 4 : edge(before, b), edge(after, i) - edge(before, a));
        i = z;
    }
    return out;
}
// La automatización que ha tocado la persona se queda, si las partes no han cambiado de sitio. 'start': donde empieza la instrumental.
void keepLanes(const Track& was, const Track& mine, Track& next, int sampleRate, int64_t start) {
    const auto same = [&](const std::vector<AutoPoint>& a, const std::vector<AutoPoint>& b) {
        return std::equal(a.begin(), a.end(), b.begin(), b.end(), [&](const AutoPoint& x, const AutoPoint& y) { return std::llabs(x.pos + start - y.pos) < sampleRate / 50 && std::fabs(x.db - y.db) <= 0.02f + 0.001f * std::fabs(x.db); });
    };
    if (!same(was.volumeAuto, mine.volumeAuto)) next.volumeAuto = mine.volumeAuto;
    // La de un efecto se reconoce por su clase y su ajuste: el efecto en sí puede ser otro.
    const auto keyOf = [](const Track& t, const std::string& target) {
        if (target.rfind("fx/", 0) != 0) return target;
        const size_t s = target.find('/', 3);
        for (const Effect& e : t.inserts)
            if (target.compare(3, s - 3, e.id) == 0) return std::string(fxInfo(e.type).key) + target.substr(s);
        return std::string();
    };
    const auto find = [&](Track& t, const std::string& key) { return std::find_if(t.paramAuto.begin(), t.paramAuto.end(), [&](const ParamLane& l) { return keyOf(t, l.target) == key; }); };
    Track old = was;
    for (const ParamLane& l : mine.paramAuto) {
        const std::string key = keyOf(mine, l.target);
        const auto put = find(old, key);
        if (key.empty() || (put != old.paramAuto.end() && same(put->points, l.points))) continue;
        if (const auto to = find(next, key); to != next.paramAuto.end()) {
            to->points = l.points;
        } else {
            ParamLane x = l;
            if (key != l.target)
                for (const Effect& e : next.inserts)
                    if (std::string(fxInfo(e.type).key) + l.target.substr(l.target.find('/', 3)) == key) x.target = "fx/" + e.id + l.target.substr(l.target.find('/', 3));
            if (key == l.target || std::any_of(next.inserts.begin(), next.inserts.end(), [&](const Effect& e) { return x.target.rfind("fx/" + e.id + "/", 0) == 0; })) next.paramAuto.push_back(std::move(x));
        }
    }
}

// ---- Las partes que hay de verdad ----
// En la canción se puede haber quitado, repetido o movido una parte con sus herramientas, que no saben de instrumentales. Mandan las marcas.
struct Stands {
    int64_t start = 0;
    std::vector<SectionKind> kinds;
    std::vector<int> bars;
    std::vector<std::string> markers, names;   // en orden, como las partes
};
// Como se llame: los nombres que pone el programa, los que ofrece el menú de la banda («Pre-estribillo», «Drop», «Instrumental») y los que escribe la gente
// («ESTRIBILLO final», «2ª estrofa»). Sin mirar tildes, mayúsculas ni guiones. Un nombre largo no es el de una parte: es una nota puesta ahí.
bool kindOf(const std::string& name, SectionKind& out) {
    using enum SectionKind;
    static const std::pair<const char*, SectionKind> words[] = {{"preestribillo", PreChorus}, {"precoro", PreChorus}, {"prehook", PreChorus}, {"pre", PreChorus}, {"intro", Intro}, {"introduccion", Intro}, {"entrada", Intro}, {"verso", Verse}, {"versos", Verse}, {"estrofa", Verse},
                                                               {"estribillo", Chorus}, {"coro", Chorus}, {"hook", Chorus}, {"drop", Chorus}, {"instrumental", Chorus}, {"puente", Bridge}, {"bridge", Bridge}, {"solo", Bridge}, {"interludio", Bridge}, {"break", Bridge},
                                                               {"final", Outro}, {"outro", Outro}, {"cierre", Outro}};
    std::vector<std::string> said;
    std::string word;
    for (const char c : plainWords(name) + " ") {
        if (c >= 'a' && c <= 'z') word += c;
        else if (!word.empty()) said.push_back(std::exchange(word, {}));
    }
    if (said.size() > 4) return false;
    for (size_t i = 0; i < said.size(); ++i)   // «Pre estribillo» es una sola
        if (said[i] == "pre" && i + 1 < said.size() && (said[i + 1] == "estribillo" || said[i + 1] == "coro" || said[i + 1] == "hook")) return out = PreChorus, true;
    for (const std::string& x : said)
        for (const auto& [key, k] : words)
            if (x == key) return out = k, true;
    return false;
}
// El nombre es de la persona si no es el que le pondría el programa.
bool ownName(const std::string& name, SectionKind k) {
    const std::string word = sectionName(k);
    return name.rfind(word, 0) != 0 || name.find_first_not_of(" 0123456789", word.size()) != std::string::npos;
}
// false si no se leen como compases enteros de partes conocidas, desde la primera hasta donde acaba la instrumental.
bool standing(const Project& p, Stands& out) {
    int64_t from = INT64_MAX, end = 0;
    for (const auto& [part, id] : p.beat.tracks)
        if (const Track* t = isAiPart(part) ? nullptr : p.findTrack(id))   // el audio de la IA lleva su cola: no dice dónde acaba la última parte
            for (const Clip& c : t->clips) from = std::min(from, c.start), end = std::max(end, c.end());
    const double bar = p.samplesPerBar();
    const int64_t slack = p.sampleRate / 50;
    std::vector<Marker> marks = p.markers;
    std::stable_sort(marks.begin(), marks.end(), [](const Marker& a, const Marker& b) { return a.position < b.position; });
    std::vector<std::pair<int64_t, SectionKind>> at;
    for (const Marker& m : marks)
        if (SectionKind k; m.position > from - int64_t(bar * 64) && m.position < end - slack && kindOf(m.name, k)) at.push_back({m.position, k}), out.markers.push_back(m.id), out.names.push_back(m.name);
    if (at.empty() || at[0].first > from + slack) return false;
    out.start = at[0].first;
    for (size_t i = 0; i < at.size(); ++i) {
        const double n = double((i + 1 < at.size() ? at[i + 1].first : end) - at[i].first) / bar;
        const int whole = i + 1 < at.size() ? int(std::lround(n)) : int(std::ceil(n - 0.02));   // la última puede acabar antes de que acabe su compás
        if (whole < 1 || whole > 64 || (i + 1 < at.size() && std::fabs(n - whole) > 0.02)) return false;
        out.kinds.push_back(at[i].second);
        out.bars.push_back(whole);
    }
    return true;
}
// La receta, con esas partes. Si no se pueden leer, como estaba.
bool adoptForm(const Project& p, BeatRequest& r, Stands& now) {
    now = {};
    if (r.loop || !standing(p, now)) return false;
    const std::vector<SectionPlan> was = planForm(r, genreDef(r.genre), r.bpm > 0 ? r.bpm : p.bpm);
    if (std::equal(was.begin(), was.end(), now.kinds.begin(), now.kinds.end(), [](const SectionPlan& a, SectionKind b) { return a.kind == b; }) &&
        std::equal(was.begin(), was.end(), now.bars.begin(), now.bars.end(), [](const SectionPlan& a, int b) { return a.bars == b; })) return true;
    r.sections = now.kinds;
    r.sectionBars = now.bars;
    r.heldForm = true;
    r.addSections.clear();
    r.dropSections.clear();
    r.startWithChorus = false;
    return true;
}

bool sameSound(const PartPlan& x, const PartPlan& y) { return x.preset == y.preset && x.params == y.params && x.chain == y.chain; }

bool masterIsOurs(const Project& p) {
    if (p.masterInserts.empty()) return true;
    if (!p.mastering.active || p.beat.empty()) return false;
    return std::all_of(p.masterInserts.begin(), p.masterInserts.end(), [&](const Effect& e) {
        return std::find(p.mastering.fxIds.begin(), p.mastering.fxIds.end(), e.id) != p.mastering.fxIds.end();
    });
}

std::string tempoText(double v) {
    char s[32];
    std::snprintf(s, sizeof s, v == double(int(v)) ? "%.0f" : "%.1f", v);
    return s;
}

}  // namespace

bool apply(Project& dst, const BeatBuild& b, const ApplyOptions& o, ApplyResult& out, std::string& error) {
    out = ApplyResult{};
    if (!b.ok || b.project.tracks.empty()) {
        error = b.error.empty() ? "La instrumental no está terminada. Vuelve a crearla." : b.error;
        return false;
    }
    Project p = dst;
    const bool again = !p.beat.empty() && std::any_of(p.beat.tracks.begin(), p.beat.tracks.end(), [&](const auto& x) { return p.findTrack(x.second); });
    // Un cambio parcial solo tiene sentido sobre una instrumental puesta.
    const bool partial = again && !o.only.empty();
    const bool other = std::any_of(p.tracks.begin(), p.tracks.end(), [&](const Track& t) {
        return !t.clips.empty() && std::none_of(p.beat.tracks.begin(), p.beat.tracks.end(), [&](const auto& x) { return x.second == t.id; });
    });
    if (o.setTempoAndKey && !partial) {
        if (other && std::fabs(p.bpm - b.project.bpm) > 0.01)
            out.notes.push_back("El tempo del proyecto pasa de " + tempoText(p.bpm) + " a " + tempoText(b.project.bpm) + " BPM.");
        p.bpm = b.project.bpm;
        p.timeSigNum = b.project.timeSigNum;
        p.timeSigDen = b.project.timeSigDen;
        p.key = b.project.key;
    } else if (!partial) {
        // Se queda con el tempo del proyecto; lo que no se puede adaptar (compas y tono) se dice.
        if (p.timeSigNum * b.project.timeSigDen != b.project.timeSigNum * p.timeSigDen)
            out.notes.push_back("La instrumental va a " + std::to_string(b.project.timeSigNum) + "/" + std::to_string(b.project.timeSigDen) + " y el proyecto a " +
                                std::to_string(p.timeSigNum) + "/" + std::to_string(p.timeSigDen) + ": los compases no van a coincidir.");
        int key = 0;
        pitch::Scale scale = pitch::Scale::Minor;
        if (!p.key.empty() && pitch::parseKey(p.key, key, scale) && projectKey(key, scale) != b.project.key)
            out.notes.push_back("La instrumental está en " + b.plan.keyText() + " y el proyecto en otra tonalidad (" + p.key + "). Pídela en esa si quieres que casen.");
    }
    if (hasAi(p)) soundAi(p, false);   // su audio es de la de antes: suenan las notas nuevas
    BeatRequest recipe;
    Stands parts;   // las que hay ahora en la canción
    const bool read = again && requestFromText(p.beat.recipe, recipe), stands = read && adoptForm(dst, recipe, parts);
    int64_t start = again ? p.beat.start : std::max<int64_t>(0, o.at);
    if (stands && std::llabs(parts.start - start) > p.sampleRate / 50) start = parts.start;   // se ha metido tiempo delante
    if (!again) {
        const double bar = p.samplesPerBar();
        start = int64_t(std::floor(double(start) / bar + 0.5) * bar + 0.5);
    }
    Placer pl{p, b, p.samplesPerBeat() / b.project.samplesPerBeat(), start, {}};

    // Pistas que ya estaban, por parte.
    std::map<std::string, std::string> old;
    if (again)
        for (const auto& [part, id] : p.beat.tracks)
            if (p.findTrack(id)) old[part] = id;
    // Que cambia de verdad en una parte: se compara con lo que puso la receta anterior y no con la pista, porque la
    // persona puede haberle tocado el sonido y eso se respeta.
    // Con otra idea se empieza de cero; con un cambio de la misma, lo suyo se queda.
    BeatPlan before;
    Project put;   // las pistas y los buses como los dejó el programa
    const bool known = read && recipe.seeds.idea == b.plan.request.seeds.idea;
    if (known) {
        before = compose(recipe);
        put = makeProject(before, p.sampleRate);
        const auto heard = [&](std::vector<Effect>& chain) {
            for (Effect& e : chain)
                if (!e.sidechain.empty() && recipe.faders.threshold < 0) e.params[CompThr] = recipe.faders.threshold;
        };
        for (Track& t : put.tracks) heard(t.inserts);
        for (Bus& x : put.buses) heard(x.inserts);
    }
    // Lo que hay en las pistas vale para la que viene si sigue puesto como dice la receta. Con partes movidas que ya no se sabe leer, esas notas son de otra forma.
    int64_t last = 0;
    for (const auto& [part, id] : p.beat.tracks)
        if (const Track* t = isAiPart(part) ? nullptr : p.findTrack(id))
            for (const Clip& c : t->clips) last = std::max(last, c.end());
    const double bars = double(last - start) / p.samplesPerBar();
    const bool placed = known && (stands || (bars > before.bars() - 1.1 && bars < before.bars() + 0.1));
    std::map<std::string, float> faders(recipe.faders.db.begin(), recipe.faders.db.end());
    auto wanted = [&](const std::string& key) { return !partial || std::any_of(o.only.begin(), o.only.end(), [&](Part x) { return key == partKey(x); }); };

    // Buses: se reutilizan los que haya (puede haber otras pistas del proyecto mandando a su reverb).
    const size_t need = b.project.buses.size();
    std::vector<std::string> have;
    if (again)
        for (const std::string& id : p.beat.busIds)
            if (p.findBus(id)) have.push_back(id);
    if (p.buses.size() + need > size_t(kMaxBuses) + have.size()) {
        error = "No caben los buses de la instrumental: el proyecto ya tiene " + std::to_string(p.buses.size()) + " de " + std::to_string(kMaxBuses) + ". Quita alguno que no uses.";
        return false;
    }
    if (p.tracks.size() + b.project.tracks.size() > size_t(kMaxTracks) + old.size()) {
        error = "No caben más pistas en el proyecto. Quita alguna que no uses y vuelve a intentarlo.";
        return false;
    }
    for (const Bus& x : b.project.buses) {
        auto same = std::find_if(have.begin(), have.end(), [&](const std::string& id) { return p.findBus(id)->name == x.name; });
        if (same != have.end()) pl.ids[x.id] = *same;
    }
    std::map<std::string, std::string> busNow;   // de los de 'put' a los del proyecto
    for (const Bus& x : put.buses)
        for (const std::string& id : have)
            if (p.findBus(id)->name == x.name) busNow.emplace(x.id, id);
    for (const Track& t : b.project.tracks) {
        const auto it = std::find_if(b.project.beat.tracks.begin(), b.project.beat.tracks.end(), [&](const auto& q) { return q.second == t.id; });
        const std::string key = it == b.project.beat.tracks.end() ? std::string() : it->first;
        pl.ids[t.id] = old.count(key) ? old[key] : newId();
    }
    for (const Bus& x : b.project.buses) {
        Bus n = x;
        const bool existed = pl.ids.count(x.id) > 0;
        n.id = pl.fresh(x.id);
        n.inserts = pl.chain(x.inserts);
        if (!existed) {
            p.buses.push_back(n);
            continue;
        }
        if (partial) continue;
        Bus& mine = *p.findBus(n.id);
        if (const auto was = std::find_if(put.buses.begin(), put.buses.end(), [&](const Bus& q) { return q.name == x.name; }); was != put.buses.end()) {
            n.volumeDb = std::clamp(n.volumeDb + mine.volumeDb - was->volumeDb, -60.0f, kFaderMax);
            n.pan = std::clamp(n.pan + mine.pan - was->pan, -1.0f, 1.0f);
            n.mute = mine.mute;
            n.outputBus = mine.outputBus;
            keepEffects(was->inserts, mine.inserts, n.inserts, recipe.faders.threshold < 0);
        }
        mine = std::move(n);
    }

    // Pistas: en el sitio de las que habia o al final.
    size_t where = p.tracks.size();
    for (size_t k = 0; k < p.tracks.size(); ++k)
        if (std::any_of(old.begin(), old.end(), [&](const auto& x) { return x.second == p.tracks[k].id; })) {
            where = k;
            break;
        }
    BeatInfo info;
    std::vector<Track> fresh;
    for (const Track& src : b.project.tracks) {
        const auto it = std::find_if(b.project.beat.tracks.begin(), b.project.beat.tracks.end(), [&](const auto& q) { return q.second == src.id; });
        const std::string key = it->first;
        const std::string id = pl.mapped(src.id);
        info.tracks.emplace_back(key, id);
        Track* was = old.count(key) ? p.findTrack(id) : nullptr;
        if (was && !wanted(key)) continue;           // no se pide cambiarla: ni se toca
        const PartPlan *x = planOf(before, key), *y = planOf(b.plan, key);
        const bool same = x && y && sameSound(*x, *y);
        if (was && partial && same) {
            // Mismo sonido: solo cambian las notas. El fader, los efectos y lo que haya retocado la persona se quedan;
            // si se pide mas o menos nivel, el fader se mueve desde donde este.
            if (x->notes != y->notes) was->clips = placed ? keepNotes(p, was->clips, pl.clips(src), *x, before, *y, b.plan, start) : pl.clips(src);
            was->volumeDb = std::clamp(was->volumeDb + y->targetLufs - x->targetLufs, kFaderMin, kFaderMax);
            if (faders.count(key)) faders[key] += y->targetLufs - x->targetLufs;
            ++out.replaced;
            out.trackIds.push_back(id);
            continue;
        }
        // La que ha borrado la persona no vuelve si no la pide.
        const bool erased = known && !was && std::any_of(p.beat.tracks.begin(), p.beat.tracks.end(), [&](const auto& q) { return q.first == key; });
        if (erased && std::none_of(o.back.begin(), o.back.end(), [&](Part q) { return key == partKey(q); })) continue;
        Track t = pl.track(src);
        const bool still = placed && was && x && before.bpm == b.plan.bpm && before.barTicks() == b.plan.barTicks() && std::fabs(p.bpm - b.plan.bpm) < 0.01;
        if (still) t.clips = keepNotes(p, was->clips, std::move(t.clips), *x, before, *y, b.plan, start);   // con otro sonido o con más cuerpo, las notas son las que tenga
        if (was && x) {
            const bool fader = faders.count(key) > 0;
            Track& first = put.tracks[size_t(x - before.parts.data())];
            if (fader) first.volumeDb = faders[key];
            const bool sound = x->preset == y->preset && x->params == y->params;
            keepTouches(first, *was, t, busNow, fader, recipe.faders.threshold < 0, sound);
            if (still && before.sections == b.plan.sections) keepLanes(first, *was, t, p.sampleRate, start);
            if (!fader && sound) t.volumeDb = std::clamp(was->volumeDb + y->targetLufs - x->targetLufs, kFaderMin, kFaderMax);   // de antes de apuntarlos: con el mismo sonido, el suyo vale
        }
        faders[key] = src.volumeDb;
        if (was) {
            t.mute = was->mute;
            t.solo = was->solo;
            t.height = was->height;
            *was = std::move(t);
            ++out.replaced;
        } else {
            if (partial && !wanted(key)) {
                info.tracks.pop_back();
                continue;
            }
            fresh.push_back(std::move(t));
            ++out.added;
        }
        out.trackIds.push_back(id);
    }
    // Las que ya no hacen falta.
    for (const auto& [key, id] : old) {
        const bool still = planOf(b.plan, key) != nullptr;
        if (still || !wanted(key)) {
            if (!still) info.tracks.emplace_back(key, id);
            continue;
        }
        edit::removeTrack(p, id);
        ++out.removed;
    }
    std::stable_partition(info.tracks.begin(), info.tracks.end(), [](const auto& x) { return isAiPart(x.first); });   // delante, donde están sus pistas
    where = std::min(where, p.tracks.size());
    if (!old.empty() && !partial) {
        // Todas juntas y en orden, en el sitio de la primera.
        std::vector<Track> all;
        for (const auto& x : info.tracks) {
            auto f = std::find_if(fresh.begin(), fresh.end(), [&](const Track& t) { return t.id == x.second; });
            if (f != fresh.end()) {
                all.push_back(std::move(*f));
                continue;
            }
            auto q = std::find_if(p.tracks.begin(), p.tracks.end(), [&](const Track& t) { return t.id == x.second; });
            if (q == p.tracks.end()) continue;
            const size_t at = size_t(q - p.tracks.begin());
            all.push_back(std::move(*q));
            p.tracks.erase(q);
            if (at < where) --where;
        }
        fresh = std::move(all);
    }
    where = std::min(where, p.tracks.size());
    p.tracks.insert(p.tracks.begin() + long(where), std::make_move_iterator(fresh.begin()), std::make_move_iterator(fresh.end()));

    // Marcadores de las partes.
    if (!partial) {
        const auto in = [](const std::vector<std::string>& v, const std::string& id) { return std::find(v.begin(), v.end(), id) != v.end(); };
        if (again) std::erase_if(p.markers, [&](const Marker& m) { return in(p.beat.markerIds, m.id) || in(parts.markers, m.id); });   // también las de las partes repetidas
        // Mientras las partes sean las mismas, cada una se sigue llamando como se llama. Si dos se llaman igual (repetidas), se numeran otra vez, menos las que la persona haya
        // llamado de otra manera («Drop»).
        const bool apart = std::set<std::string>(parts.names.begin(), parts.names.end()).size() == parts.names.size();
        const bool named = stands && parts.kinds.size() == b.plan.sections.size() && std::equal(parts.kinds.begin(), parts.kinds.end(), b.plan.sections.begin(), [](SectionKind k, const SectionPlan& s) { return k == s.kind; });
        for (size_t i = 0; i < b.project.markers.size(); ++i) {
            const Marker& m = b.project.markers[i];
            const Marker n{newId(), named && (apart || ownName(parts.names[i], parts.kinds[i])) ? parts.names[i] : m.name, pl.at(m.position)};
            info.markerIds.push_back(n.id);
            p.markers.push_back(n);
        }
        std::stable_sort(p.markers.begin(), p.markers.end(), [](const Marker& x, const Marker& y) { return x.position < y.position; });
        for (const Bus& x : b.project.buses) info.busIds.push_back(pl.mapped(x.id));
    } else {
        info.markerIds = p.beat.markerIds;
        info.busIds = p.beat.busIds;
    }

    // El master solo se toca si esta vacio o si lo puso una instrumental anterior.
    if (o.useMaster && !partial && b.project.mastering.active) {
        if (masterIsOurs(p)) {
            p.masterInserts.clear();
            p.mastering = b.project.mastering;
            p.mastering.fxIds.clear();
            for (Effect e : b.project.masterInserts) {
                e.id = newId();
                p.mastering.fxIds.push_back(e.id);
                p.masterInserts.push_back(std::move(e));
            }
        } else {
            out.notes.push_back("El master ya tenía efectos y no se ha tocado. Si suena demasiado fuerte o flojo, vuelve a masterizar.");
        }
    }
    BeatRequest now = b.plan.request;
    now.faders = {};
    for (const auto& [key, id] : info.tracks)
        if (faders.count(key)) now.faders.db.emplace_back(key, faders[key]);
    now.faders.threshold = recipe.faders.threshold;
    for (const Track& t : b.project.tracks)
        for (const Effect& e : t.inserts)
            if (!e.sidechain.empty()) now.faders.threshold = e.params[CompThr];
    for (const Bus& x : b.project.buses)
        for (const Effect& e : x.inserts)
            if (!e.sidechain.empty()) now.faders.threshold = e.params[CompThr];
    info.recipe = requestToText(now);
    info.start = start;
    if (std::any_of(info.tracks.begin(), info.tracks.end(), [](const auto& x) { return isAiPart(x.first); })) info.aiRecipe = p.beat.aiRecipe, info.aiKey = p.beat.aiKey, info.aiOwn = p.beat.aiOwn;
    p.beat = std::move(info);
    dst = std::move(p);
    return true;
}

bool retime(Project& p, double bpm) {
    BeatRequest r;
    const bool same = !aiOld(p);   // su audio se mueve con lo demas (y se estira fuera): sigue siendo esta
    if (!currentRequest(p, r) || !edit::scaleTempo(p, bpm)) return false;
    p.beat.recipe = requestToText(atTempo(r, bpm));
    if (hasAi(p) && same) p.beat.aiRecipe = p.beat.recipe;
    return true;
}

bool rekey(Project& p, int key, int mode, int by, const MediaPool* pool) {
    BeatRequest r;
    if (!currentRequest(p, r)) return false;
    const bool same = pool && !aiOld(p);
    const BeatPlan was = compose(r);
    const BeatRequest to = inKey(r, key, mode);
    const bool major = to.mode == 1, turn = major != (was.scale == pitch::Scale::Major);
    const int way = by ? by : semitonesTo(was.key, to.key);
    if (way == 0 && !turn) return false;
    const double tick = p.samplesPerBeat() / kTicksPerBeat;
    // El grado del acorde que suena ahí.
    const auto chordAbove = [&](int64_t at) {
        const double t = double(at - p.beat.start) / tick + 20;   // una nota adelantada va con el acorde que viene
        const SectionPlan* s = &was.sections.front();
        for (const SectionPlan& x : was.sections)
            if (double(x.firstBar) * was.barTicks() <= t) s = &x;
        int loop = 0;
        for (int n : was.chordTicks) loop += n;
        double left = std::fmod(std::max(0.0, t - double(s->firstBar) * was.barTicks()), double(std::max(1, loop)));
        size_t k = 0;
        while (k + 1 < was.chords.size() && left >= was.chordTicks[k]) left -= was.chordTicks[k++];
        return was.chords[k].root - was.key;
    };
    for (Track& t : p.tracks) {
        const InstrumentType type = t.instrument.type;
        if (!t.isInstrument() || isDrumMap(type) || type == InstrumentType::Fx || t.role == TrackRole::Drums || t.id == p.song.melodyId) continue;
        // Un bajo que se queda por debajo de lo que da su instrumento deja de oírse: entonces va entero una octava más arriba.
        int octave = 0;
        if (std::any_of(p.beat.tracks.begin(), p.beat.tracks.end(), [&](const auto& x) { return x.second == t.id && x.first == partKey(Part::Bass); })) {
            int low = 127;
            for (const Clip& c : t.clips)
                for (const MidiNote& n : c.notes) low = std::min(low, n.pitch);
            if (const PartPlan* const x = was.find(Part::Bass); x && low + way < rangeOf(x->preset).lo) octave = 12;
        }
        for (Clip& c : t.clips)
            for (MidiNote& n : c.notes) n.pitch = std::clamp(n.pitch + way + octave + (turn ? turnStep(n.pitch - was.key, chordAbove(c.start - c.offset + n.start), major) : 0), 0, 127);
    }
    p.beat.recipe = requestToText(to);
    if (hasAi(p)) {
        if (same && !turn && moveAi(p, *pool, way)) aiMoved(p, way);
        else soundAi(p, false);
    }
    p.key = aiSounds(p) && !p.beat.aiKey.empty() ? p.beat.aiKey : projectKey(to.key, major ? pitch::Scale::Major : pitch::Scale::Minor);
    return true;
}

namespace {

// Las partes repetidas siguen la cuenta: «Verso 2», «Estribillo 3», «Verso 3», «Estribillo 4». 'mine': las que ya estaban.
void numberCopies(Project& q, const std::vector<std::string>& mine) {
    std::stable_sort(q.markers.begin(), q.markers.end(), [](const Marker& a, const Marker& b) { return a.position < b.position; });
    const auto split = [](const std::string& s) {
        const size_t n = s.find_last_not_of("0123456789");
        return n == std::string::npos || n + 1 >= s.size() || s.size() - n > 4 || s[n] != ' ' ? std::pair<std::string, int>(s, 0) : std::pair<std::string, int>(s.substr(0, n), std::stoi(s.substr(n + 1)));
    };
    const auto old = [&](const Marker& m) { return std::find(mine.begin(), mine.end(), m.id) != mine.end(); };
    std::map<std::string, int> last;
    for (const Marker& m : q.markers)
        if (const auto [name, n] = split(m.name); old(m)) last[name] = std::max(last[name], n);
    for (size_t i = 0; i < q.markers.size(); ++i) {
        Marker& m = q.markers[i];
        const auto [name, n] = split(m.name);
        if (old(m) || n == 0) continue;
        const std::string was = std::exchange(m.name, name + " " + std::to_string(++last[name]));
        const int64_t end = i + 1 < q.markers.size() ? q.markers[i + 1].position : INT64_MAX;
        for (Track& t : q.tracks)
            for (Clip& c : t.clips)
                if (c.name == was && c.start >= m.position && c.start < end) c.name = m.name;
    }
}

}  // namespace

bool fitToVoice(Project& p, int64_t to, std::string& text) {
    BeatRequest r;
    if (!requestFromText(p.beat.recipe, r) || std::none_of(p.beat.tracks.begin(), p.beat.tracks.end(), [&](const auto& x) { return p.findTrack(x.second); })) return text = "No hay ninguna instrumental hecha aquí.", false;
    const double bar = p.samplesPerBar();
    // Se trabaja sin lo demás de la canción: solo cambia la instrumental.
    const auto ours = [&](const Track& t) { return std::any_of(p.beat.tracks.begin(), p.beat.tracks.end(), [&](const auto& x) { return x.second == t.id; }); };
    Project q = p;
    q.song = {};
    q.lyrics.clear();
    for (Track& t : q.tracks)
        if (!ours(t)) t.clips.clear(), t.volumeAuto.clear(), t.paramAuto.clear();
    Stands now;
    if (!standing(q, now)) {   // un bucle, o partes que no se leen: se toma entera como una sola
        now = {};
        now.start = p.beat.start;
        now.kinds = {SectionKind::Chorus};
        now.bars = {std::max(1, int(std::lround(double(q.contentEnd() - p.beat.start) / bar)))};
    }
    std::erase_if(q.markers, [&](const Marker& m) { return std::find(now.markers.begin(), now.markers.end(), m.id) == now.markers.end(); });
    if (to <= now.start) return text = "La voz acaba antes de que empiece la instrumental.", false;
    const bool ending = now.kinds.size() > 1 && now.kinds.back() == SectionKind::Outro;
    const int need = std::max(1, int(std::ceil(double(to - now.start) / bar - 0.3)));   // la última sílaba puede apagarse ya en el final
    const auto body = [&] {
        int n = 0;
        for (size_t i = 0; i + (ending ? 1 : 0) < now.bars.size(); ++i) n += now.bars[i];
        return n;
    };
    const int first = body();
    // Dónde empieza cada parte y dónde acaba la última. En muestras y no en compases: al repetir, un redondeo dejaría un marcador en el trozo de al lado.
    std::vector<int64_t> edge{now.start};
    for (int n = 0; edge.size() <= now.bars.size();) {
        n += now.bars[edge.size() - 1];
        edge.push_back(now.start + int64_t(std::llround(double(n) * bar)));
    }
    for (int64_t& x : edge)
        for (const Marker& m : q.markers)
            if (std::llabs(m.position - x) < int64_t(bar / 8)) x = m.position;
    // Falta música: se repite desde el último verso, o la última parte, las veces que haga falta.
    while (body() < need) {
        const size_t last = now.bars.size() - (ending ? 1 : 0);
        size_t k = last - 1;
        for (size_t i = last; i-- > 0 && last - i <= 3;)
            if (now.kinds[i] == SectionKind::Verse) {
                k = i;
                break;
            }
        const int64_t longer = edge[last] - edge[k];
        if (edit::duplicateTime(q, edge[k], edge[last], edge[last]).empty()) return text = "No he podido alargarla.", false;
        const std::vector<SectionKind> kinds(now.kinds.begin() + long(k), now.kinds.begin() + long(last));
        const std::vector<int> bars(now.bars.begin() + long(k), now.bars.begin() + long(last));
        std::vector<int64_t> starts(edge.begin() + long(k), edge.begin() + long(last));
        for (int64_t& x : starts) x += longer;
        for (size_t i = last; i < edge.size(); ++i) edge[i] += longer;
        now.kinds.insert(now.kinds.begin() + long(last), kinds.begin(), kinds.end());
        now.bars.insert(now.bars.begin() + long(last), bars.begin(), bars.end());
        edge.insert(edge.begin() + long(last), starts.begin(), starts.end());
        if (now.bars.size() > 60) return text = "La voz es demasiado larga para repetir tanto la instrumental.", false;
    }
    // Y lo que sobra se quita. Las frases van de cuatro en cuatro compases.
    const size_t close = now.bars.size() - (ending ? 1 : 0);
    int cut = 0;
    int64_t to2 = edge[close];
    for (size_t i = 0; i < close; ++i) {
        if (cut + now.bars[i] < need) {
            cut += now.bars[i];
            continue;
        }
        const int phrase = now.bars[i] % 4 == 0 ? 4 : now.bars[i] % 2 == 0 ? 2 : 1, keep = std::min(now.bars[i], (need - cut + phrase - 1) / phrase * phrase);
        to2 = keep == now.bars[i] ? edge[i + 1] : edge[i] + int64_t(std::llround(double(keep) * bar));
        cut += keep;
        break;
    }
    // El final se queda con sus últimos cuatro compases: con más, seguiría sonando un buen rato sin voz.
    const int64_t from2 = edge[close] + (ending && now.bars.back() > 4 ? int64_t(std::llround(double(now.bars.back() - 4) * bar)) : 0);
    if (cut == first && from2 == edge[close]) return text = "La instrumental ya dura lo que la voz.", false;
    for (Marker& m : q.markers)
        if (ending && m.position == edge[close]) m.position = from2;
    if (to2 < from2 && !edit::deleteTime(q, to2, from2)) return text = "No he podido acortarla.", false;
    if (r.loop) {   // deja de ser un bucle: ahora es una canción de tantas partes
        r.loop = false, r.bars = 0, r.seconds = 0, r.heldForm = true;
        r.sections.clear(), r.sectionBars.clear(), q.markers.clear();
        for (int n = 0; r.sections.size() < now.bars.size() && n < cut;) {
            const size_t i = r.sections.size();
            r.sections.push_back(now.kinds[i]), r.sectionBars.push_back(std::min(now.bars[i], cut - n));
            q.markers.push_back({newId(), std::string(sectionName(now.kinds[i])) + " " + std::to_string(i + 1), edge[i]});
            n += now.bars[i];
        }
        now.markers = p.beat.markerIds;   // la de «Bucle» se va
        const bool same = hasAi(p) && !aiOld(p);   // su audio se corta y se repite con lo demas
        p.beat.recipe = requestToText(r);
        if (same) p.beat.aiRecipe = p.beat.recipe;
        p.loopEnabled = false;
    }
    numberCopies(q, now.markers);
    for (Track& t : p.tracks)
        if (ours(t)) t = *q.findTrack(t.id);
    std::erase_if(p.markers, [&](const Marker& m) { return std::find(now.markers.begin(), now.markers.end(), m.id) != now.markers.end(); });
    p.markers.insert(p.markers.end(), q.markers.begin(), q.markers.end());
    std::stable_sort(p.markers.begin(), p.markers.end(), [](const Marker& a, const Marker& b) { return a.position < b.position; });
    p.beat.markerIds.clear();
    for (const Marker& m : q.markers) p.beat.markerIds.push_back(m.id);
    const int seconds = int(std::lround(double(q.contentEnd() - now.start) / p.sampleRate));
    char length[16];
    std::snprintf(length, sizeof length, "%d:%02d", seconds / 60, seconds % 60);
    text = std::string(cut <= first ? "Acortada" : "Alargada") + ": la instrumental dura ahora " + length + ", lo que la voz" + (ending ? " y su final." : ".");
    return true;
}

std::vector<Part> changedParts(const BeatRequest& before, const BeatRequest& after) {
    const BeatPlan a = compose(before), b = compose(after);
    if (a.bpm != b.bpm || a.num != b.num || a.key != b.key || a.scale != b.scale || a.sections != b.sections) return {};
    std::vector<Part> out;
    int same = 0;
    for (int k = 0; k < int(Part::Count); ++k) {
        const PartPlan *x = a.find(Part(k)), *y = b.find(Part(k));
        if (!x && !y) continue;
        if (x && y && sameSound(*x, *y) && x->notes == y->notes && x->targetLufs == y->targetLufs) {
            ++same;
            continue;
        }
        out.push_back(Part(k));
    }
    return same ? out : std::vector<Part>{};
}

bool sameBeat(const BeatRequest& before, const BeatRequest& after) {
    const BeatPlan a = compose(before), b = compose(after);
    return a.bpm == b.bpm && a.num == b.num && a.key == b.key && a.scale == b.scale && a.sections == b.sections &&
           std::equal(a.parts.begin(), a.parts.end(), b.parts.begin(), b.parts.end(), [](const PartPlan& x, const PartPlan& y) {
               return x.part == y.part && sameSound(x, y) && x.notes == y.notes && x.targetLufs == y.targetLufs && x.automation == y.automation;
           });
}

// Si se han borrado todas sus pistas (para poner otra música), la instrumental ya no está, aunque quede apuntado cómo se hizo.
bool currentRequest(const Project& p, BeatRequest& out) {
    const bool there = p.beat.tracks.empty() || std::any_of(p.beat.tracks.begin(), p.beat.tracks.end(), [&](const auto& x) { return p.findTrack(x.second) != nullptr; });
    if (!there || p.beat.empty() || !requestFromText(p.beat.recipe, out)) return false;
    Stands now;
    adoptForm(p, out, now);
    return true;
}

bool formChanged(const Project& p) {
    BeatRequest was, now;
    return requestFromText(p.beat.recipe, was) && currentRequest(p, now) && !(was == now);
}

// ---- La receta en texto ----
namespace {

template <class E>
nlohmann::json listOf(const std::vector<E>& v) {
    nlohmann::json j = nlohmann::json::array();
    for (E x : v) j.push_back(int(x));
    return j;
}
template <class E>
void readList(const nlohmann::json& j, const char* key, std::vector<E>& v) {
    v.clear();
    if (!j.contains(key) || !j[key].is_array()) return;
    for (const auto& x : j[key])
        if (x.is_number_integer() && x.get<int>() >= 0 && x.get<int>() < int(E::Count) && v.size() < 64) v.push_back(E(x.get<int>()));
}
// Los instrumentos se guardan por nombre: si un dia cambia el orden de la lista, la receta sigue valiendo.
nlohmann::json soundsOf(const std::vector<Sound>& v) {
    nlohmann::json j = nlohmann::json::array();
    for (Sound s : v) j.push_back(soundName(s));
    return j;
}
void readSounds(const nlohmann::json& list, std::vector<Sound>& v) {
    v.clear();
    if (!list.is_array()) return;
    for (const auto& x : list)
        for (int s = 0; x.is_string() && s < int(Sound::Count); ++s)
            if (x.get<std::string>() == soundName(Sound(s))) v.push_back(Sound(s));
}
Mood moodFrom(const std::string& k) {
    for (int m = 1; m < int(Mood::Count); ++m)
        if (k == moodKey(Mood(m))) return Mood(m);
    return Mood::None;
}

}  // namespace

std::string requestToText(const BeatRequest& r) {
    nlohmann::json j;
    j["version"] = 1;
    j["texto"] = r.text;
    j["genero"] = genreKey(r.genre);
    j["ambiente"] = {moodKey(r.mood), moodKey(r.mood2)};
    j["tempo"] = r.bpm;
    j["tono"] = r.key;
    j["modo"] = r.mode;
    j["segundos"] = r.seconds;
    j["compases"] = r.bars;
    j["fijo"] = {r.fixedBpm, r.fixedKey, r.fixedMode};
    j["paleta"] = r.palette;
    j["energia"] = r.energy;
    j["densidad"] = r.density;
    j["grave"] = r.bass;
    j["brillo"] = r.bright;
    j["epoca"] = r.year;
    j["sin"] = {r.noMelody, r.noDrums, r.noBass};
    j["glide"] = r.glide;
    if (r.only) j["solo"] = true;
    j["con"] = soundsOf(r.want);
    j["quitar"] = soundsOf(r.avoid);
    for (const BeatSeat& x : r.seats) j["sitios"].push_back({partKey(x.part), soundName(x.sound), x.as});
    for (const BeatTouch& x : r.touches) j["retoques"].push_back({partKey(x.part), moodKey(x.mood), x.energy, x.density, x.bass, x.bright, x.seed});
    for (const BeatSpot& x : r.spots) {
        nlohmann::json who = nlohmann::json::array();
        for (Part k : x.parts) who.push_back(partKey(k));
        j["quienSuena"].push_back({int(x.where), x.nth, int(x.who), who, soundsOf(x.sounds)});
    }
    j["partes"] = listOf(r.sections);
    if (!r.sectionBars.empty()) j["compasesPartes"] = r.sectionBars;
    if (r.heldForm) j["partesFijas"] = true;
    if (!r.sung.empty()) j["voz"] = r.sung;
    j["masPartes"] = listOf(r.addSections);
    j["menosPartes"] = listOf(r.dropSections);
    j["empiezaEstribillo"] = r.startWithChorus;
    j["bucle"] = r.loop;
    j["acordes"] = r.progression;
    if (!r.faders.db.empty()) {
        for (const auto& [part, db] : r.faders.db) j["faders"][part] = std::round(double(db) * 100) / 100;
        j["umbral"] = std::round(double(r.faders.threshold) * 100) / 100;
    }
    j["semillas"] = {r.seeds.idea, r.seeds.harmony, r.seeds.melody, r.seeds.drums, r.seeds.bass, r.seeds.form, r.seeds.sound};
    return j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

bool requestFromText(const std::string& text, BeatRequest& out) {
    try {
        const nlohmann::json j = nlohmann::json::parse(text);
        BeatRequest r;
        if (!j.is_object() || j.value("version", 0) != 1 || !genreFromKey(j.value("genero", ""), r.genre)) return false;
        r.text = j.value("texto", "");
        const auto mood = j.at("ambiente"), fixed = j.at("fijo"), none = j.at("sin"), seeds = j.at("semillas");
        r.mood = moodFrom(mood.at(0).get<std::string>());
        r.mood2 = moodFrom(mood.at(1).get<std::string>());
        r.bpm = std::clamp(j.value("tempo", 0.0), 0.0, 400.0);
        r.key = std::clamp(j.value("tono", -1), -1, 11);
        r.mode = std::clamp(j.value("modo", 0), 0, 2);
        r.seconds = std::clamp(j.value("segundos", 0.0), 0.0, 600.0);
        r.bars = std::clamp(j.value("compases", 0), 0, 400);
        r.fixedBpm = fixed.at(0).get<bool>();
        r.fixedKey = fixed.at(1).get<bool>();
        r.fixedMode = fixed.at(2).get<bool>();
        r.palette = std::clamp(j.value("paleta", -1), -1, 63);
        r.energy = std::clamp(j.value("energia", 0), -2, 2);
        r.density = std::clamp(j.value("densidad", 0), -2, 2);
        r.bass = std::clamp(j.value("grave", 0), -2, 2);
        r.bright = std::clamp(j.value("brillo", 0), -2, 2);
        r.year = j.value("epoca", 0);
        r.noMelody = none.at(0).get<bool>();
        r.noDrums = none.at(1).get<bool>();
        r.noBass = none.at(2).get<bool>();
        r.glide = j.value("glide", false);
        r.only = j.value("solo", false);
        readSounds(j.value("con", nlohmann::json()), r.want);
        readSounds(j.value("quitar", nlohmann::json()), r.avoid);
        if (j.contains("sitios") && j["sitios"].is_array())
            for (const auto& x : j["sitios"]) {
                BeatSeat seat{Part::Count, Sound::Count, x.at(2).get<std::string>()};
                for (int k = 0; k < int(Part::Count); ++k)
                    if (x.at(0).get<std::string>() == partKey(Part(k))) seat.part = Part(k);
                for (int k = 0; k < int(Sound::Count); ++k)
                    if (x.at(1).get<std::string>() == soundName(Sound(k))) seat.sound = Sound(k);
                if (seat.part != Part::Count && seat.sound != Sound::Count && r.seats.size() < 12) r.seats.push_back(seat);
            }
        const auto partFrom = [](const nlohmann::json& name) {
            for (int k = 0; k < int(Part::Count); ++k)
                if (name.is_string() && name.get<std::string>() == partKey(Part(k))) return Part(k);
            return Part::Count;
        };
        if (j.contains("retoques") && j["retoques"].is_array())
            for (const auto& x : j["retoques"]) {
                const auto at = [&](size_t k) { return std::clamp(x.at(k).get<int>(), -2, 2); };
                const BeatTouch t{partFrom(x.at(0)), moodFrom(x.at(1).get<std::string>()), at(2), at(3), at(4), at(5), x.at(6).get<uint32_t>()};
                if (t.part != Part::Count && r.touches.size() < size_t(Part::Count)) r.touches.push_back(t);
            }
        if (j.contains("quienSuena") && j["quienSuena"].is_array())
            for (const auto& x : j["quienSuena"]) {
                BeatSpot s;
                s.where = SectionKind(std::clamp(x.at(0).get<int>(), 0, int(SectionKind::Count) - 1));
                s.nth = std::clamp(x.at(1).get<int>(), -1, 64);
                s.who = BeatSpot::Who(std::clamp(x.at(2).get<int>(), 0, 2));
                for (const auto& k : x.at(3))
                    if (const Part part = partFrom(k); part != Part::Count) s.parts.push_back(part);
                readSounds(x.at(4), s.sounds);
                if ((!s.parts.empty() || !s.sounds.empty()) && r.spots.size() < 64) r.spots.push_back(std::move(s));
            }
        readList(j, "partes", r.sections);
        r.heldForm = j.value("partesFijas", false);
        for (const auto& [key, to, top] : {std::tuple{"compasesPartes", &r.sectionBars, size_t(64)}, std::tuple{"voz", &r.sung, size_t(4096)}})
            if (j.contains(key) && j[key].is_array())
                for (const auto& x : j[key])
                    if (x.is_number_integer() && x.get<int64_t>() >= 0 && x.get<int64_t>() < 100000000 && to->size() < top) to->push_back(x.get<int>());
        readList(j, "masPartes", r.addSections);
        readList(j, "menosPartes", r.dropSections);
        r.startWithChorus = j.value("empiezaEstribillo", false);
        r.loop = j.value("bucle", false);
        r.progression = j.value("acordes", "");
        if (j.contains("faders") && j["faders"].is_object()) {
            for (const auto& [part, db] : j["faders"].items())
                if (db.is_number() && r.faders.db.size() < 64) r.faders.db.emplace_back(part, db.get<float>());
            r.faders.threshold = j.value("umbral", 0.0f);
        }
        uint32_t* const s[] = {&r.seeds.idea, &r.seeds.harmony, &r.seeds.melody, &r.seeds.drums, &r.seeds.bass, &r.seeds.form, &r.seeds.sound};
        for (size_t k = 0; k < 7; ++k) *s[k] = seeds.at(k).get<uint32_t>();
        out = std::move(r);
        return true;
    } catch (const nlohmann::json::exception&) {
        return false;
    }
}

}  // namespace surge::beat
