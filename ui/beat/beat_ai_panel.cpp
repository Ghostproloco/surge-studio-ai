// IA de música: una red neuronal en el ordenador de la persona. De dos maneras: o vuelve a tocar la instrumental que compone SURGE (tempo, acordes, partes y melodía de
// SURGE; el sonido, de la IA), y entonces lo que devuelve se mide contra la base (services/music_ai/music_judge.h); o se inventa una con ese tempo, ese tono y esas
// partes, y entonces se escucha sola y se cuadra al compás (music_free.h). Se enseña primero lo mejor medido.
//
// Se instala aparte de las voces (ui/voice_lab), solo cuando la persona lo pide, y no manda nada a internet.
#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstring>

#include "dsp/analysis/tempo_key.h"
#include "services/voice/own_python.h"
#include "engine/audio/media_decoder.h"
#include "services/beat/beat_internal.h"
#include "services/music_ai/music_free.h"
#include "engine/rendering/render_graph.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "services/export/exporter.h"
#include "services/mastering/mastering.h"
#include "services/projects/project_io.h"
#include "services/settings/settings.h"
#include "services/util/gpu_detect.h"
#include "services/util/paths.h"
#include "services/util/sysinfo.h"
#include "services/voice/voice_compute.h"
#include "ui/beat/beat_ui.h"
#include "ui/components/widgets.h"
#include "ui/fx/fx.h"
#include "ui/mobile/phone.h"
#include "ui/platform/file_dialogs.h"
#include "ui/song/song_ui.h"
#include "ui/theme/theme.h"
#include "ui/voice_lab/voice_ui.h"

namespace surge {

using namespace ui;
using namespace theme;
using beat::BeatPlan;
using beat::BeatRequest;
using musicai::Stem;

namespace {

constexpr int kWave = 170;          // columnas de la onda de una tarjeta
constexpr int kNetRate = 48000;     // la frecuencia de la red
constexpr size_t kTakes = 4;        // las que se guardan de cada idea: una de dos minutos y medio ocupa unos 60 MB

const char* partOf(Stem s) {
    constexpr const char* k[] = {"ia", "ia_bateria", "ia_bajo", "ia_musica"};
    return k[size_t(s)];
}
std::string trackName(const std::string& part) {
    for (int k = 0; k < int(Stem::Count); ++k)
        if (part == partOf(Stem(k))) return std::string("IA · ") + (k ? musicai::stemName(Stem(k)) : "Instrumental");   // delante, lo que la distingue de las de SURGE
    return "IA · Instrumental";
}

// Todo lo que necesita el hilo de trabajo, sin tocar nada de la aplicación.
struct Turn {
    MusicAiUi::Ask ask;
    std::string projectId, recipe, title, model, device;
    BeatPlan plan;
    int rate = 48000;
    int64_t from = 0, frames = 0, bars = 0;                                // desde dónde, cuánto se toca y cuánto son sus compases (lo demás es la cola)
    std::shared_ptr<RenderGraph> mix;                                      // la de SURGE, sin máster
    std::vector<std::pair<Stem, std::shared_ptr<RenderGraph>>> stems;      // cada familia sola
    bool write = false;                                                    // la compone ella; si no, hace su versión de la de SURGE
    std::shared_ptr<RenderGraph> rest;                                     // lo que no se vuelve a tocar (efectos y ambiente)
    std::vector<Effect> master;
    AudioBufferPtr old;                                                    // la versión que hay, para rehacer un trozo
    voice::Paths paths;
    std::vector<AiTake> made;
    std::string error;
    double perSecond = 0;
    bool again = false;                                                    // si no sale bien ninguna, probar otra vez: en una tarjeta es un momento
    size_t notes = 0;                                                      // lo que tocaban los instrumentos de SURGE al pedirla, y si había algo grabado
    bool own = false;
};

// Huella de lo que tocan los instrumentos de SURGE: si cambia, alguien los ha retocado.
size_t notesOf(const Project& p) {
    size_t h = 14695981039346656037ull;
    const auto mix = [&](int64_t v) { h = (h ^ size_t(v)) * 1099511628211ull; };
    for (const auto& [part, id] : p.beat.tracks)
        if (const Track* const t = beat::isAiPart(part) ? nullptr : p.findTrack(id))
            for (const Clip& c : t->clips) {
                mix(c.start), mix(c.length), mix(c.offset);
                for (const MidiNote& n : c.notes) mix(n.start), mix(n.length), mix(n.pitch), mix(int64_t(n.velocity * 1000));
            }
    return h;
}

std::shared_ptr<AudioBuffer> render(const RenderGraph& g, int64_t from, int64_t frames, const std::atomic<bool>& cancel, const std::function<void(double)>& told) {
    ExportProgress ep;
    std::shared_ptr<AudioBuffer> out;
    {
        const ProgressMirror mirror([&] {
            if (cancel.load()) ep.cancel.store(true);
            told(std::min(1.0, ep.fraction.load() / 0.8));
        });
        out = renderOffline(g, from, from + frames, &ep);
    }
    return cancel.load() ? nullptr : out;
}

void toStereo(AudioBuffer& b, int64_t frames) {
    if (b.channels.size() == 1) b.channels.push_back(b.channels[0]);
    b.channels.resize(2);
    for (auto& ch : b.channels) ch.resize(size_t(frames), 0.0f);
    b.frames = frames;
}

// Después del último compás suena solo mientras se apaga. Si la canción acaba en seco y la red también, le da por meter una subida en el último medio segundo:
// por eso se le piden unos segundos más y se cortan aquí.
void quietEnd(AudioBuffer& b, int64_t bars) {
    int64_t last = std::min(bars, b.frames);
    for (const auto& ch : b.channels)
        for (int64_t i = b.frames - 1; i > last; --i)
            if (std::fabs(ch[size_t(i)]) > 1e-3f) last = i;
    const int64_t end = std::min(b.frames, last + b.sampleRate / 20), fade = std::min<int64_t>(std::max<int64_t>(1, end - bars), b.sampleRate * 3 / 2);
    for (auto& ch : b.channels) {
        ch.resize(size_t(end));
        for (int64_t i = std::max<int64_t>(0, end - fade); i < end; ++i) {
            const float k = float(end - i) / float(fade);
            ch[size_t(i)] *= k * k;
        }
    }
    b.frames = end;
}

// Lo que ha inventado, listo para la canción: a su tempo, con el primer compás en la muestra cero y al nivel de la mezcla de SURGE. Y lo que se le ha oído.
int beatsOf(const BeatPlan& p) { return std::max(1, p.barTicks() / beat::kTicksPerBeat); }
musicai::FreeVerdict judged(const Turn& t, const AudioBuffer& x, const AudioBuffer& mix, musicai::One one) {
    std::vector<std::pair<int, int>> hooks;
    for (const beat::SectionPlan& s : t.plan.sections)
        if (s.kind == beat::SectionKind::Chorus) hooks.emplace_back(s.firstBar, s.bars);
    return musicai::judgeFree(x, t.plan.bpm, beat::hasNotes(t.plan) ? t.plan.key : -1, compose::isMinorScale(t.plan.scale), beatsOf(t.plan), one, {musicai::chordsOf(t.plan), &mix, beat::hasTune(t.plan), std::move(hooks)});
}
musicai::FreeVerdict settle(const Turn& t, AudioBuffer& x, const AudioBuffer& mix, int laps, bool written) {
    const bool loop = laps > 1;
    const musicai::FreeVerdict v = judged(t, x, mix, written ? musicai::One::Start : musicai::One::Base);
    if (v.pulse.ok)
        if (const auto y = musicai::square(x, v.pulse, t.plan.bpm, beatsOf(t.plan), t.plan.bars() * laps, loop ? 0 : beat::kAiTail - 0.5)) x = std::move(*y);
    toStereo(x, t.frames * laps);
    if (loop) written ? musicai::loopMiddle(x, t.frames) : musicai::loopOnce(x, t.frames);
    musicai::matchLevel(x, mix, 0.0);
    if (!loop) quietEnd(x, t.bars);
    return v;
}

// "Fam Reb Lab Mib": los que se le han oído, que no siempre son los que se le dieron. Vacío si no se repiten claros.
std::string chordsHeard(const musicai::FreeVerdict& v, const BeatPlan& p) {
    std::vector<int> bars;
    for (const beat::SectionPlan& x : p.sections) bars.push_back(x.bars);
    const musicai::Harmony h = musicai::harmonyOf(v.chords, bars);
    if (h.agree < 0.6) return {};
    constexpr const char* from[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    constexpr const char* to[] = {"Do", "Do#", "Re", "Mib", "Mi", "Fa", "Fa#", "Sol", "Lab", "La", "Sib", "Si"};
    std::string out;
    for (const std::string& c : h.loop) {
        const bool minor = !c.empty() && c.back() == 'm';
        const std::string root = minor ? c.substr(0, c.size() - 1) : c;
        for (int k = 0; k < 12; ++k)
            if (root == from[k]) out += (out.empty() ? "" : " ") + std::string(to[k]) + (minor ? "m" : "");
    }
    return out;
}

// Lo que tarda: la base, la red y volver a dejarla al nivel de la canción.
void work(Turn& t, std::atomic<bool>& cancel, const std::function<void(const std::string&, double)>& told) {
    const auto fail = [&](const std::string& why) { t.error = cancel.load() ? "Cancelado" : why; };
    std::error_code ec;
    const fs::path in = t.paths.tmp / ("ia_" + newId()), out = t.paths.root / "tomas";
    fs::create_directories(in, ec);
    fs::create_directories(out, ec);
    struct Clean {
        fs::path dir;
        ~Clean() {
            std::error_code e;
            fs::remove_all(dir, e);
        }
    } const clean{in};

    told("Preparando la base", 0.0);
    const auto mix = render(*t.mix, t.from, t.frames, cancel, [&](double v) { told("Preparando la base", 0.06 * v); });
    if (!mix) return fail("No hay memoria para mezclar la base.");
    const std::shared_ptr<AudioBuffer> base = applyChain(*mix, t.master, t.plan.bpm, nullptr, &cancel);
    if (!base || cancel.load()) return fail("No se ha podido preparar la base.");

    std::vector<std::pair<Stem, std::shared_ptr<AudioBuffer>>> parts;   // lo que se le da a la red y contra lo que se mide
    const bool hers = t.ask.freedom == musicai::kInvented;
    if (t.stems.empty()) parts.emplace_back(Stem::All, std::make_shared<AudioBuffer>(*base));
    for (const auto& [stem, graph] : t.stems) {
        const auto one = render(*graph, t.from, t.frames, cancel, [&](double v) { told("Preparando la base", 0.06 + 0.02 * v); });
        if (!one) return fail("No hay memoria para mezclar la base.");
        parts.emplace_back(stem, one);
    }
    const auto rest = t.rest ? render(*t.rest, t.from, t.frames, cancel, [](double) {}) : nullptr;

    WavWriteOptions wo;
    wo.format = WavFormat::Float32;
    const bool part = t.ask.from >= 0 && t.old, loop = t.plan.request.loop && !part;
    std::string turn;
    const auto round = [&](bool write) {
        // De un bucle que compone ella se piden tres vueltas y se coge la de en medio: la primera entra y la última acaba.
        const int laps = loop ? musicai::lapsFor(double(t.frames) / t.rate) + (write ? 1 : 0) : 1;
        std::vector<uint32_t> seeds;
        for (int k = 0; k < t.ask.count; ++k) seeds.push_back((uint32_t(std::hash<std::string>{}(newId())) & 0x7FFFFFFFu) | 1u);
        std::vector<std::vector<musicai::Made>> made;
        double took = 0;
        for (size_t k = 0; k < parts.size(); ++k) {
            const auto& [stem, sound] = parts[k];
            if (part && !hers) musicai::matchLevel(*sound, *t.old, 0.0);   // lo nuevo sale al nivel de la base que se le da: que sea el de lo que hay alrededor
            const fs::path file = in / (std::string(musicai::stemKey(stem)) + ".wav");
            std::string why;
            if (!write) {
                const AudioBufferPtr net = atRate(loop ? AudioBufferPtr(musicai::loopTwice(*sound, laps)) : AudioBufferPtr(sound), kNetRate);
                if (!net || !writeWav(file, *net, wo, why)) return fail("No se ha podido preparar la base: " + why);
            }
            musicai::Order o = write ? musicai::ownOrder(t.plan) : hers ? musicai::looseOrder(t.plan, pathToUtf8(file)) : musicai::orderFor(t.plan, stem);
            o.model = t.model;
            o.device = t.device;
            o.seeds = seeds;
            if (!hers) {
                o.base = pathToUtf8(file);
                o.strength = musicai::freedoms()[size_t(t.ask.freedom)].strength;
                o.follow = true;
            } else if (part) o.base.clear();   // un trozo de la suya se guía por lo que hay alrededor
            o.seconds = double(t.frames) / t.rate * laps;
            if (part) {
                const fs::path had = in / "la_que_hay.wav";
                const AudioBufferPtr now = atRate(t.old, kNetRate);
                if (!now || !writeWav(had, *now, wo, why)) return fail("No se ha podido preparar la versión que hay: " + why);
                o.old = pathToUtf8(had), o.from = t.ask.from, o.to = t.ask.to;
            }
            const double lo = 0.1 + 0.82 * double(k) / double(parts.size()), hi = 0.1 + 0.82 * double(k + 1) / double(parts.size());
            const std::string what = parts.size() > 1 ? std::string(musicai::stemName(stem)) + " (" + std::to_string(k + 1) + " de " + std::to_string(parts.size()) + ")" : turn;
            const auto r = voice::runWorker(t.paths, voiceui::processRunner(), "make", musicai::makeRequest(t.paths, o, in, std::string("salida_") + musicai::stemKey(stem)),
                                            [&](const voice::WorkerEvent& ev) {
                                                if (ev.event == "progress") told(what.empty() ? ev.stage : what + ": " + ev.stage, lo + (hi - lo) * ev.value);
                                            },
                                            &cancel);
            std::vector<musicai::Made> got;
            if (!r.ok) return fail(r.error);
            if (!musicai::parseMade(r.result, got) || got.size() != seeds.size()) return fail("La IA no ha devuelto todas las versiones.");
            made.push_back(got);
            if (r.result.contains("took") && r.result["took"].is_number()) took += r.result["took"].get<double>();
        }
        t.perSecond = std::max(0.0, took - 15) / std::max(1.0, double(t.frames) / t.rate * laps * double(seeds.size() * parts.size()));

        // Cada versión: al nivel de lo que sustituye, y por el máster de la canción para oírla como va a sonar.
        for (size_t n = 0; n < seeds.size(); ++n) {
            told("Escuchando lo que ha tocado", 0.92 + 0.08 * double(n) / double(seeds.size()));
            AiTake take;
            take.seed = seeds[n];
            take.freedom = t.ask.freedom;
            take.model = t.model;
            take.tune = hers && !part && !write;
            AudioBuffer sum;
            sum.allocate(2, t.frames, t.rate);
            for (size_t k = 0; k < parts.size(); ++k) {
                std::string why;
                const auto raw = decodeMedia(pathFromUtf8(made[k][n].path), t.rate, why);
                if (!raw || cancel.load()) return fail("No se puede leer lo que ha tocado la IA: " + why);
                musicai::FreeVerdict free;
                if (hers && !part) free = settle(t, *raw, *mix, laps, write);
                else {
                    if (hers) free = judged(t, *raw, *mix, musicai::One::Base);   // con un trozo nuevo, se mira entera otra vez, y ya está cuadrada
                    toStereo(*raw, t.frames * laps);
                    if (loop) musicai::loopOnce(*raw, t.frames);
                    if (!part) musicai::matchLevel(*raw, parts[k].first == Stem::All ? *mix : *parts[k].second, 0.0);   // un trozo ya viene al nivel de lo demás
                    if (!part && !loop) quietEnd(*raw, t.bars);
                }
                if (hers) {
                    take.verdict.score = free.score, take.verdict.notes = free.notes, take.good = free.usable;
                    if (!free.asAsked) take.key = analysis::projectKeyName(free.heard, free.heardMinor), take.verdict.notes.push_back("Suena en " + beat::keyText(free.heard, free.heardMinor ? pitch::Scale::Minor : pitch::Scale::Major) + ", y no en " + t.plan.keyText());
                    if (const std::string heard = beat::hasNotes(t.plan) ? chordsHeard(free, t.plan) : std::string(); !heard.empty()) take.verdict.notes.push_back("Acordes que suenan: " + heard);
                }
                const std::string name = partOf(parts[k].first);
                for (size_t c = 0; c < 2; ++c)
                    for (int64_t i = 0; i < std::min(t.frames, raw->frames); ++i) sum.channels[c][size_t(i)] += raw->channels[c][size_t(i)];
                const fs::path file = out / (t.title + " " + std::to_string(take.seed) + " " + name + ".wav");
                WavWriteOptions keep;
                keep.format = WavFormat::Float32;
                if (!writeWav(file, *raw, keep, why)) return fail("No se ha podido guardar: " + why);
                take.pieces.push_back({name, pathToUtf8(file)});
            }
            for (size_t c = 0; rest && c < 2; ++c)
                for (int64_t i = 0; i < std::min(t.frames, rest->frames); ++i) sum.channels[c][size_t(i)] += rest->channels[c][size_t(i)];
            const auto heard = applyChain(sum, t.master, t.plan.bpm, nullptr, &cancel);
            if (!heard || cancel.load()) return fail("No se ha podido masterizar la versión.");
            if (!hers) take.verdict = musicai::judge(*heard, *base, t.plan);
            take.wave = beat::wavePeaks(*heard, kWave);
            take.heard = heard;
            t.made.push_back(std::move(take));
        }
    };
    round(t.write);
    // Lo que inventa cambia mucho de una vez a otra. Si no vale ninguna, otra tanda con la melodía de SURGE, que sale siempre, y se queda con las mejores.
    if (hers && !part && t.again && t.error.empty() && !cancel.load() && std::none_of(t.made.begin(), t.made.end(), [](const AiTake& x) { return x.good; })) {
        turn = "No ha salido bien: otra toma";
        round(false);
        if (!cancel.load()) t.error.clear();   // si esta falla, quedan las de antes
    }
    if (!t.error.empty()) return;
    std::stable_sort(t.made.begin(), t.made.end(), [](const AiTake& a, const AiTake& b) { return a.good != b.good ? a.good : a.verdict.score > b.verdict.score; });
    if (t.made.size() > size_t(t.ask.count)) t.made.resize(size_t(t.ask.count));
    told("Lista", 1.0);
}

// Las pistas de SURGE de ese proyecto, sin nada más: lo que la IA vuelve a tocar.
Project onlyBeat(const Project& whole) {
    Project p = whole;
    if (beat::hasAi(p)) beat::soundAi(p, false);
    p.song = {};
    for (Track& t : p.tracks) {
        t.solo = false;
        const bool ours = std::any_of(p.beat.tracks.begin(), p.beat.tracks.end(), [&](const auto& x) { return x.second == t.id && !beat::isAiPart(x.first); });
        if (!ours) t.clips.clear(), t.volumeAuto.clear(), t.paramAuto.clear(), t.mute = true;
    }
    p.masterInserts.clear();
    p.masterVolumeDb = 0;
    return p;
}

std::shared_ptr<RenderGraph> graphOf(const Project& p, const MediaPool& pool) {
    TrackSlots slots;
    return buildRenderGraph(p, pool, slots);
}
// Solo esas partes. 'none': las que no son de ninguna familia.
std::shared_ptr<RenderGraph> stemGraph(Project p, const MediaPool& pool, Stem s, bool none = false) {
    for (Track& t : p.tracks)
        for (const auto& [key, id] : p.beat.tracks) {
            if (id != t.id) continue;
            bool in = false, any = false;
            for (int k = 0; k < int(beat::Part::Count); ++k)
                if (key == beat::partKey(beat::Part(k))) {
                    in = musicai::inStem(beat::Part(k), s);
                    for (const Stem x : {Stem::Drums, Stem::Bass, Stem::Music}) any = any || musicai::inStem(beat::Part(k), x);
                }
            if (none ? any : !in) t.mute = true;
        }
    return graphOf(p, pool);
}

std::string modelFor(App& app) {
    const auto& m = app.bt_->ai;
    return app.settings_.musicModel != "auto" && m.state.has(app.settings_.musicModel) ? app.settings_.musicModel : musicai::bestModel(m.state);
}
bool onCard(App& app) { return app.bt_->ai.state.device == "cuda" && app.settings_.musicDevice != "cpu"; }

// "6,3 GB"
std::string gb(double v, int decimals = 1) {
    char b[24];
    std::snprintf(b, sizeof b, "%.*f GB", decimals, v);
    std::replace(b, b + std::strlen(b), '.', ',');
    return b;
}
double installGb(const MusicAiUi& m) { return musicai::gigabytes(m.large ? "large" : "normal") + musicai::kPlannerGb + musicai::kPackagesGb[m.cuda == 1 ? 1 : 0]; }
std::string left(double seconds) {
    const int m = int(std::lround(seconds / 60));
    return seconds < 50 ? "queda menos de un minuto" : m <= 1 ? "queda un minuto" : "quedan unos " + std::to_string(m) + " minutos";
}
std::string about(double seconds) {
    if (seconds < 75) return "menos de un minuto";
    const int m = int(std::ceil(seconds / 60));
    return m < 60 ? "unos " + std::to_string(m) + " minutos" : "más de una hora";
}

// "casi sin melodía": lo primero que se le ha oído mal
std::string wrongWith(const AiTake& t) {
    std::string n = t.verdict.notes.empty() ? "" : t.verdict.notes[0];
    if (!n.empty() && n[0] >= 'A' && n[0] <= 'Z') n[0] = char(n[0] - 'A' + 'a');
    return n;
}

std::string songKey(const App& app) { return app.project_.id + "\n" + app.project_.beat.recipe; }

void next(App& app);

void launch(App& app, const MusicAiUi::Ask& ask) {
    auto& bt = *app.bt_;
    auto& m = bt.ai;
    const auto t = std::make_shared<Turn>();
    t->ask = ask;
    t->paths = m.paths;
    t->model = modelFor(app);
    t->device = app.settings_.musicDevice;
    t->again = onCard(app);
    t->projectId = app.project_.id;
    AiState* state = nullptr;
    Project source;
    if (ask.idea) {
        BeatIdea* const d = bt.find(ask.idea);
        if (!d || !d->build) return next(app);
        state = &d->ai;
        source = d->build->project;
        t->plan = d->build->plan;
        t->title = d->plan.title;
        source.bpm = t->plan.bpm;
    } else {
        BeatRequest now;
        const bool here = app.hasProject_ && app.project_.id == ask.project;
        if (!here || !beat::currentRequest(app.project_, now)) {   // se ha abierto otra, o se ha quitado mientras esperaba
            m.song = AiState();
            if (here) app.toast("La IA no la ha tocado: la instrumental ya no está en la canción.", kYellow, 8);
            return next(app);
        }
        if (std::fabs(now.bpm - app.project_.bpm) > 0.01) now = beat::atTempo(now, app.project_.bpm);   // el tempo se puede haber cambiado arriba, a mano
        t->notes = notesOf(app.project_), t->own = beatui::hasOwnMaterial(app.project_);
        state = &m.song;
        syncPluginStates(app);
        source = app.project_;
        t->plan = beat::compose(now);
        t->title = t->plan.title;
        t->recipe = app.project_.beat.recipe;
        if (ask.from >= 0)   // un trozo de la versión que hay: hace falta su audio
            for (const auto& [part, id] : app.project_.beat.tracks)
                if (const Track* const tr = beat::isAiPart(part) ? app.project_.findTrack(id) : nullptr; tr && tr->clips.size() == 1)
                    if (const auto media = app.pool_.get(tr->clips[0].mediaId)) t->old = media->buffer;
    }
    t->rate = source.sampleRate;
    t->master = source.masterInserts;
    t->from = source.beat.start;
    t->bars = int64_t(double(t->plan.bars()) * t->plan.barTicks() / beat::kTicksPerBeat * 60.0 / t->plan.bpm * t->rate + 0.5);
    t->frames = t->old ? atRate(t->old, t->rate)->frames : t->bars + (t->plan.request.loop ? 0 : int64_t((beat::kAiTail - 0.5) * t->rate));
    const Project mine = onlyBeat(source);
    t->mix = graphOf(mine, app.pool_);
    t->write = ask.freedom == musicai::kInvented && ask.from < 0 && m.state.has(musicai::kPlanner);
    if (ask.stems && ask.from < 0 && ask.freedom != musicai::kInvented) {
        for (const Stem s : {Stem::Drums, Stem::Bass, Stem::Music})
            if (musicai::hasStem(t->plan, s)) t->stems.emplace_back(s, stemGraph(mine, app.pool_, s));
        t->rest = stemGraph(mine, app.pool_, Stem::All, true);
    }
    t->title = pathToUtf8(pathFromUtf8(sanitizeFileName(t->title)));
    *state = AiState();
    state->making = true;
    state->freedom = ask.freedom;
    state->since = ImGui::GetTime();
    state->stage = "Preparando la base";
    m.busy = ask.idea;
    const auto cancel = state->cancel;
    const auto progress = state->progress;
    const auto stage = std::make_shared<App::VoiceProgress>();
    m.prog = stage;
    const auto stop = [&app, ask](const std::string& why) {
        auto& ui = app.bt_->ai;
        ui.busy = -1;
        ui.prog.reset();
        AiState* const s = ask.idea ? (app.bt_->find(ask.idea) ? &app.bt_->find(ask.idea)->ai : nullptr) : &ui.song;
        const bool quiet = std::exchange(ui.quiet, false), back = std::exchange(ui.back, false) && why == "Cancelado" && s;
        if (s) *s = AiState(), s->error = why == "Cancelado" ? "" : why, s->asked = back;
        if (back) return void(ui.queue.insert(ui.queue.begin(), ask));   // se ha parado para que cante la voz: sigue la primera
        if (quiet && why == "Cancelado") return next(app);
        if (!why.empty() && why != "Cancelado") app.toast("La IA no ha podido tocarla: " + why, kRed, 12);
        if (!why.empty() && ask.tell) app.producerSay(why == "Cancelado" ? "La IA no la ha tocado: se canceló." : "La IA no ha podido tocarla: " + why, why == "Cancelado" ? kYellow : kRed), app.producerMissed();
        next(app);
    };
    app.jobs_.submit("La IA está tocando «" + t->plan.title + "»", [=, &app](Job& job) -> std::function<void()> {
        const ProgressMirror mirror([&] {   // al cerrar SURGE no se espera a que la red diga algo
            if (job.cancel.load()) cancel->store(true);
        });
        work(*t, *cancel, [&](const std::string& what, double v) {
            progress->store(v);
            job.progress.store(v);
            std::lock_guard<std::mutex> lk(stage->m);
            stage->text = what;
        });
        return [=, &app] {
            stop(t->error);
            if (!t->error.empty()) return;
            if (t->perSecond > 0) {
                app.settings_.musicPerSecond = t->perSecond;
                std::string err;
                saveSettings(app.settings_, err);
            }
            const std::string best = std::to_string(t->made.size()) + (t->made.size() == 1 ? " versión" : " versiones");
            if (t->ask.idea) {
                BeatIdea* const d = app.bt_->find(t->ask.idea);
                if (!d) return;
                const bool playing = app.previewPath_ == beatui::tagOf(*d) && app.engine_.previewActive();
                const AudioBufferPtr was = d->sound();
                d->takes.insert(d->takes.begin(), t->made.begin(), t->made.end());
                if (d->takes.size() > kTakes) d->takes.resize(kTakes);
                if (t->ask.freedom == musicai::kInvented && !t->made[0].good) {   // la que había sigue elegida
                    if (d->take >= 0) d->take = std::min(d->take + int(t->made.size()), int(d->takes.size()) - 1);
                    return app.toast("«" + d->plan.title + "»: la de la IA no ha salido bien (" + wrongWith(t->made[0]) + "). Sigue elegida la que había; la suya está en la tarjeta, y puedes pedirle otra.", kYellow, 12);
                }
                d->take = 0;
                if (was) d->lookAt = musicai::samePlace(playing ? app.engine_.previewProgress() : d->lookAt, *was, *d->sound());
                if (playing) app.previewBuffer(d->sound(), beatui::tagOf(*d), d->plan.request.loop, d->lookAt);
                return app.toast("«" + d->plan.title + "» ya " + (t->ask.freedom == musicai::kInvented ? "la ha hecho la IA: " : "está tocada por la IA: ") + best + (t->made[0].tune ? ", con la melodía de SURGE" : "") + ". Compárala con la de SURGE en su tarjeta.", kGreen, 9);
            }
            auto& ui = app.bt_->ai;
            if (app.project_.id != t->projectId || app.project_.beat.recipe != t->recipe) {
                const char* const late = "La IA ya ha terminado, pero la instrumental ha cambiado mientras tocaba. Vuelve a pedírsela.";
                if (t->ask.tell) app.producerSay(late, kYellow);
                return app.toast(late, kYellow, 10);
            }
            if (ui.songOf != songKey(app)) ui.songTakes.clear(), ui.songOf = songKey(app);
            ui.songTakes.insert(ui.songTakes.begin(), t->made.begin(), t->made.end());
            if (ui.songTakes.size() > kTakes) ui.songTakes.resize(kTakes);
            // Lo que se esté haciendo en la canción manda: a media toma, o con notas cambiadas mientras tocaba, la música no se cambia sola.
            const bool invented = t->ask.freedom == musicai::kInvented, own = beatui::hasOwnMaterial(app.project_);
            const bool poor = invented && t->ask.from < 0 && !ui.songTakes[0].good;
            const std::string why = poor                                                ? "no ha salido bien (" + wrongWith(ui.songTakes[0]) + ")"
                                    : app.rec_.active                                   ? "estás grabando"
                                    : notesOf(app.project_) != t->notes                 ? "has cambiado notas mientras la tocaba"
                                    : invented && own && !t->own                        ? "ya has puesto algo encima de la de SURGE"
                                    : invented && own && !ui.songTakes[0].key.empty()   ? "ha salido en otro tono que lo que tienes grabado"
                                                                                        : "";
            if (!why.empty()) {
                ui.songTake = -1;
                const std::string text = "Ya está la de la IA. No la he puesto porque " + why + ".";
                const auto put = [&app, key = ui.songOf] {
                    auto& now = app.bt_->ai;
                    if (now.songOf == key && key == songKey(app) && !now.songTakes.empty() && beatui::ai::use(app, now.songTakes[0], "La versión de la IA")) now.songTake = 0;
                    else app.toast("La instrumental ha cambiado: vuelve a pedírsela.", kYellow, 8);
                };
                if (poor) app.offer(text, {{"Que pruebe otra vez", [&app, tell = t->ask.tell] { beatui::ai::play(app, 0, musicai::kInvented, app.settings_.musicCount, tell); }},
                                           {"Que toque la de SURGE", [&app, tell = t->ask.tell] { beatui::ai::play(app, 0, 1, app.settings_.musicCount, tell); }}, {"Ponerla igual", put}}, kYellow, 60);
                else app.offer(text, {{"Ponerla", put}, {"Seguir con esta", [] {}}}, kViolet, 60);
                if (t->ask.tell) app.producerSay(text + " Está en «Crear una instrumental», en «Cambiar la que hay».", kText2);
                return;
            }
            ui.songTake = 0;
            if (!beatui::ai::use(app, ui.songTakes[0], t->ask.from >= 0 ? "Rehacer un trozo con la IA" : "Que suene de verdad")) return;
            const std::string done = t->ask.from >= 0 ? "Rehecho «" + t->ask.part + "»: lo demás está igual. Si no te gusta, deshaz o pídele otro."
                                     : t->ask.freedom == musicai::kInvented ? std::string(ui.songTakes[0].tune ? "Ya suena la de la IA, con la melodía de SURGE" + std::string(t->write ? ": la suya no salía bien" : "") : "Ya suena la que ha inventado la IA, a tu tempo y en tu tono") +
                                                                                 ". Las pistas de SURGE están debajo, calladas: dime «vuelve a la de SURGE» y suenan ellas."
                                                      : "Ya suena tocada por la IA. Las pistas de SURGE están debajo, calladas, con sus notas: dime «vuelve a la de SURGE» y suenan ellas.";
            app.toast(done, kGreen, 9);
            if (t->ask.tell) app.producerSay(done, kGreen);
        };
    }, stop);
}

// Delante, lo de la canción; luego, las ideas de la última vez que se pulsó «Crear».
void enqueue(App& app, const MusicAiUi::Ask& a) {
    auto& q = app.bt_->ai.queue;
    const auto turn = [&](const MusicAiUi::Ask& x) {
        const BeatIdea* const d = x.idea ? app.bt_->find(x.idea) : nullptr;
        return !x.idea ? INT_MAX : d ? d->batch : 0;
    };
    q.insert(std::find_if(q.begin(), q.end(), [&](const auto& x) { return turn(x) < turn(a); }), a);
}

void next(App& app) {
    auto& m = app.bt_->ai;
    if (m.busy >= 0 || m.installing || m.queue.empty() || !beatui::ai::waitsFor(app).empty()) return;
    const MusicAiUi::Ask a = m.queue.front();
    m.queue.erase(m.queue.begin());
    launch(app, a);
}

void checkPython(App& app) {
    auto& m = app.bt_->ai;
    if (m.pythonChecking || m.pythonChecked) return;
    m.pythonChecking = true;
    app.jobs_.submit("Buscando Python", [&app](Job&) -> std::function<void()> {
        const voice::PythonFound py = voice::findPython(voiceui::processRunner(), musicEngineDirectory().parent_path());
        return [&app, py] {
            auto& ui = app.bt_->ai;
            ui.python = py;
            ui.pythonChecked = true;
            ui.pythonChecking = false;
        };
    }, [&app](const std::string&) { app.bt_->ai.pythonChecking = false, app.bt_->ai.pythonChecked = true; });
}

void afterInstall(App& app, bool ok, const std::string& error) {
    auto& m = app.bt_->ai;
    const bool wrote = m.state.has(musicai::kPlanner), had = m.state.installed;
    m.installing = false;
    m.prog.reset();
    m.state = musicai::readState(m.paths);
    m.error = error == "Cancelado" ? "" : error;
    if (!ok) return app.toast(error == "Cancelado" ? "Instalación cancelada. Lo que ya se había bajado se guarda para la próxima." : "No se ha podido instalar la IA de música: " + error, error == "Cancelado" ? kText2 : kRed, 12);
    app.toast(had && !wrote && m.state.has(musicai::kPlanner) ? "Ya está la que compone: desde ahora, lo que inventa la IA lleva su melodía." : "IA de música instalada.", kGreen, 8);
    for (const auto& a : std::exchange(m.waiting, {})) {
        BeatIdea* const d = a.idea ? app.bt_->find(a.idea) : nullptr;
        if (a.idea ? !d : a.project != app.project_.id) continue;   // esa idea se ha quitado, o hay otra canción abierta
        (d ? d->ai : m.song).asked = true;
        enqueue(app, a);
    }
    if (!m.queue.empty()) app.openWindow(&app.showBeat_);
    next(app);
}

// Todo, o solo otra red ('only') con lo demás ya puesto.
void install(App& app, const std::vector<std::string>& nets, bool only) {
    auto& m = app.bt_->ai;
    if (m.installing || m.busy >= 0) return;
    if (beatui::ai::busy(app)) return app.toast("La IA está repasando la voz. Cuando acabe, vuelve a pulsarlo.", kYellow, 6);
    m.installing = true;
    m.error.clear();
    m.prog = std::make_shared<App::VoiceProgress>();
    m.cancel = std::make_shared<std::atomic<bool>>(false);
    const auto prog = m.prog;
    const auto cancel = m.cancel;
    const voice::Paths paths = m.paths;
    const voice::PythonFound py = m.python;
    const std::string flavor = m.cuda == 1 ? "cuda" : "cpu";
    app.jobs_.submit("Instalando la IA de música", [=, &app](Job& job) -> std::function<void()> {
        const auto told = [&](int step, const std::string& text, double fraction, const std::string& line) {
            std::lock_guard<std::mutex> lk(prog->m);
            prog->step = step;
            prog->text = text;
            prog->line = line;
            prog->frac = fraction;
            job.progress.store(fraction);
        };
        const ProgressMirror mirror([&] {
            if (job.cancel.load()) cancel->store(true);
        });
        std::string error;
        const bool ok = only ? musicai::addModel(paths, voiceui::processRunner(), nets.front(), told, cancel.get(), error)
                             : musicai::install(paths, py, voiceui::processRunner(), nets, told, cancel.get(), error, flavor);
        return [=, &app] { afterInstall(app, ok, error); };
    }, [&app](const std::string& why) { afterInstall(app, false, why); });
}

void progressOf(App& app, const AiState& s) {
    std::string text = s.stage;
    if (const auto& prog = app.bt_->ai.prog) {
        std::lock_guard<std::mutex> lk(prog->m);
        if (!prog->text.empty()) text = prog->text;
    }
    // Lo que queda, en cuanto se puede saber.
    const double done = s.progress->load(), gone = ImGui::GetTime() - s.since;
    if (done > 0.12 && done < 0.98 && gone > 8) text += " · " + left(gone * (1 - done) / done);
    voiceui::progress(text, done);
}

// "IA 1 · A tempo; Mismos acordes"
std::string verdictText(const AiTake& t) {
    std::string s = t.freedom == musicai::kInvented ? std::to_string(t.verdict.score) + " puntos de 100" + (t.good ? ": va a tempo, está en su tono y no se calla" : "") : "Se parece a la base un " + std::to_string(t.verdict.score) + " %";
    if (t.tune) s += "\nLa melodía es la de SURGE";
    for (const std::string& n : t.verdict.notes) s += "\n" + n;
    return s + "\n" + musicai::freedoms()[size_t(t.freedom)].name + (t.model == "large" ? " · red grande" : "");
}

}  // namespace

namespace beatui::ai {

bool look(App& app) {
    if (platform::kIsWeb) return false;
    auto& m = app.bt_->ai;
    if (m.read) return true;
    m.read = true;
    m.paths = musicai::makePaths(musicEngineDirectory(), pathFromUtf8(app.baseDir_));
    m.state = musicai::readState(m.paths);
    for (const GpuAdapter& g : listGpuAdapters())
        if (isNvidia(g) && (m.card.empty() || double(g.dedicatedVramBytes) / 1073741824.0 > m.cardGb)) m.card = g.name, m.cardGb = double(g.dedicatedVramBytes) / 1073741824.0;
    // Lo que tocó y no se usó. Lo que está en una canción tiene su copia en la carpeta de la canción.
    std::error_code ec;
    std::vector<fs::path> stale;
    for (const auto& e : fs::directory_iterator(m.paths.root / "tomas", ec))
        if (e.path().extension() == ".wav" && fs::file_time_type::clock::now() - fs::last_write_time(e.path(), ec) > std::chrono::hours(72)) stale.push_back(e.path());
    for (const fs::path& f : stale) fs::remove(f, ec);
    m.old = tooOldForCuda(m.card);
    m.cuda = m.card.empty() || m.old ? 0 : 1;
    m.large = m.cuda == 1 && m.cardGb > 11;
    return true;
}

bool ready(App& app) { return look(app) && app.bt_->ai.state.installed && !app.bt_->ai.state.outdated; }
bool busy(const App& app) { return app.bt_->ai.busy >= 0 || app.bt_->ai.installing || (app.sg_ && app.sg_->polish.making); }
Maker maker(App& app) {
    if (!look(app)) return Maker::Surge;
    const auto& m = app.bt_->ai;
    const Settings& st = app.settings_;
    if (st.musicAuto < 0 ? m.card.empty() || m.old : !st.musicAuto) return Maker::Surge;
    return st.musicFreedom == musicai::kInvented ? Maker::Ai : Maker::Both;
}
void setMaker(App& app, Maker m) {
    Settings& st = app.settings_;
    st.musicAuto = m != Maker::Surge;
    if (m == Maker::Ai) st.musicFreedom = musicai::kInvented;
    else if (m == Maker::Both && st.musicFreedom == musicai::kInvented) st.musicFreedom = 1;
    if (m == Maker::Surge) app.bt_->ai.waiting.clear();
    std::string err;
    saveSettings(st, err);
}
bool alone(App& app) { return ready(app) && maker(app) != Maker::Surge; }

void makerBox(App& app, const BeatRequest& asked) {
    if (platform::kIsWeb || phone::on() || !look(app)) return;
    auto& m = app.bt_->ai;
    const float s = app.uiScale();
    int who = int(maker(app));
    const char* const names[] = {"La IA", "SURGE + IA", "SURGE"};
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Quién la hace");
    ImGui::SameLine(0, 12 * s);
    if (segmented("quien_la_hace", &who, names, 3, std::min(330 * s, ImGui::GetContentRegionAvail().x))) setMaker(app, Maker(who));
    constexpr const char* says[] = {"Inventa la suya con el tempo, el tono y las partes que pides: su melodía, sus acordes y su sonido.",
                                     "SURGE compone las notas y la IA las toca. Debajo tienes cada nota para cambiarla.",
                                     "Al momento, con cada instrumento en su pista y cada nota a mano."};
    if (Maker(who) == Maker::Surge || ready(app)) {
        const bool lacks = Maker(who) == Maker::Ai && !m.state.has(musicai::kPlanner);
        std::string text = lacks ? "Hace su versión de la que compone SURGE: el bajo, el arpegio y los sonidos, suyos. Para que la componga ella, baja la parte que escribe la canción (" + gb(musicai::kPlannerGb) + ")." : says[who];
        if (Maker(who) != Maker::Surge) {
            if (const std::string key = app.bt_->readText + char('0' + who); m.timed != key) {   // la frase ya leída: 'asked' es de esa
                m.timed = key;
                m.length = beat::compose(asked).seconds() * (asked.loop ? Maker(who) == Maker::Ai ? 3 : 2 : 1);
            }
            musicai::Order o;
            o.model = modelFor(app);
            o.seconds = m.length;
            o.write = Maker(who) == Maker::Ai && !lacks;
            o.seeds.assign(size_t(app.settings_.musicCount), 1);
            text += " En tu PC: " + about(musicai::estimate(o, onCard(app), app.settings_.musicPerSecond) * (Maker(who) == Maker::Both && app.settings_.musicStems ? 3 : 1)) + " por idea.";
        }
        dimText("%s", text.c_str());
        if (lacks && !m.installing && sideButton("Bajarla")) install(app, {musicai::kPlanner}, true);
    } else if (m.installing) {
        double frac = 0;
        if (m.prog) {
            std::lock_guard<std::mutex> lk(m.prog->m);
            frac = m.prog->frac;
        }
        dimText("%s Se está instalando (%d %%): lo que pidas ahora lo hace al terminar.", says[who], int(100 * frac));
    } else {
        const double size = installGb(m);
        dimText("%s %s", says[who], m.state.outdated ? "Hay que actualizarla: la red ya bajada se aprovecha." : ("Se instala una vez: " + gb(size, 0) + ".").c_str());
        if (ui::smallButton(m.state.outdated ? "Actualizarla" : "Instalarla")) m.lean = false, app.openWindow(&app.showMusicAi_);
        ImGui::SetItemTooltip("%s", describe(app).c_str());
    }
    ImGui::Dummy(ImVec2(0, 3 * s));
}

std::string describe(App& app) {
    if (!look(app)) return "La IA de música va en la app de PC.";
    const auto& m = app.bt_->ai;
    if (m.card.empty()) return "Este equipo no tiene tarjeta NVIDIA: funciona, pero un minuto de música puede tardar 5 o 10 minutos.";
    const std::string card = m.card + (m.cardGb > 0.5 ? " (" + std::to_string(int(std::lround(m.cardGb))) + " GB)" : "");
    if (m.old) return card + ": es anterior a las que admite esta IA (de la GTX 16 y la RTX 20 en adelante). Irá con el procesador: un minuto de música puede tardar 5 o 10 minutos.";
    if (m.cardGb > 11) return card + ": sobrada, también para la red grande.";
    if (m.cardGb > 5.5 || m.cardGb < 0.5) return card + ": va bien con la red normal.";
    return card + ": va justa de memoria. Si no cabe, elige «Procesador».";
}

// Lo que se le ha pedido para la canción abierta y aún no está.
static bool coming(const App& app) {
    const auto& m = app.bt_->ai;
    const auto mine = [&](const std::vector<MusicAiUi::Ask>& v) { return std::any_of(v.begin(), v.end(), [&](const auto& a) { return !a.idea && a.project == app.project_.id; }); };
    return m.song.making || mine(m.queue) || mine(m.after);
}
bool hers(const App& app) { return (beat::hasAi(app.project_) && beat::aiSounds(app.project_)) || coming(app); }
int forget(App& app) {
    auto& m = app.bt_->ai;
    int way = -1;
    for (auto* const list : {&m.queue, &m.after}) {
        for (const auto& a : *list)
            if (!a.idea) way = a.freedom;
        std::erase_if(*list, [](const auto& a) { return !a.idea; });
    }
    if (m.song.making) way = m.song.freedom, m.quiet = true, m.back = false, m.song.cancel->store(true);
    else m.song.asked = false;
    return way;
}
std::string turned(App& app, bool was, int way, bool tell) {
    if (!was || (way < 0 && beat::aiSounds(app.project_))) return {};
    if (way < 0 && !alone(app)) return " El audio de la IA no puede hacer ese cambio: suenan los instrumentos de SURGE.";
    MusicAiUi::Ask a;
    a.freedom = way, a.count = app.project_.song.empty() ? 0 : 1, a.tell = tell, a.project = app.project_.id;
    app.bt_->ai.after = {a};
    return way < 0 ? " El audio de la IA no puede hacer ese cambio: la vuelve a tocar." : " La IA la toca ya con el cambio.";
}

std::string waitsFor(const App& app, bool voice) {
    if (!voice && app.sg_ && songui::polishing(app)) return "acabe de repasar la voz";   // es la misma red: tampoco con el procesador
    if (app.voiceTrainingNow() || !app.vt_.busy.empty()) return "acabe el entrenamiento de la voz";
    if (app.bt_->ai.state.device != "cuda" || app.settings_.musicDevice == "cpu") return {};   // con el procesador caben las dos
    if (app.sg_ && (app.sg_->stage == SongUi::Stage::Singing || app.sg_->stage == SongUi::Stage::Mixing)) return "acabe de cantar";
    if (app.vl_.converting || app.vl_.trying) return "acabe de cambiar la voz";
    return app.stems_.running ? "acabe de separar las pistas" : "";
}
void makeWay(App& app) {
    auto& m = app.bt_->ai;
    songui::polishAside(app);
    if (m.busy < 0 || !onCard(app)) return;
    const BeatIdea* const d = m.busy ? app.bt_->find(m.busy) : nullptr;
    const AiState* const s = m.busy ? (d ? &d->ai : nullptr) : &m.song;
    if (!s || !s->making || s->cancel->load()) return;
    m.back = true;
    s->cancel->store(true);
}

// Con qué manera se toca la que hay en la canción, si no se dice. La que inventó ella la vuelve a inventar; la de SURGE, con lo que la persona haya retocado, se toca tal como está.
static int wayOf(const App& app) {
    if (app.project_.beat.aiOwn && beat::hasAi(app.project_)) return musicai::kInvented;
    return app.settings_.musicFreedom == musicai::kInvented ? 1 : app.settings_.musicFreedom;
}

void play(App& app, int id, int freedom, int count, bool tell, bool alone) {
    if (!look(app)) return app.toast("La IA de música funciona en la app de PC, no en el navegador.", kYellow, 7);
    auto& bt = *app.bt_;
    MusicAiUi::Ask a;
    a.idea = id;
    a.project = app.project_.id;
    a.alone = alone;
    a.freedom = std::clamp(freedom >= 0 ? freedom : id || bt.changing ? app.settings_.musicFreedom : wayOf(app), 0, int(musicai::freedoms().size()) - 1);
    // La melodía de una canción con letra se escribió sobre los acordes de SURGE: si no se pide otra cosa, la IA toca esos.
    if (freedom < 0 && bt.changing && a.freedom == musicai::kInvented && !id && !app.project_.song.recipe.empty()) a.freedom = 1;
    a.count = std::clamp(count <= 0 ? app.settings_.musicCount : count, 1, 4);
    a.stems = app.settings_.musicStems;
    a.tell = tell;
    if (!id && bt.changing) {   // «hazme un trap que suene de verdad»: primero tiene que existir
        bt.ai.after = {a};
        return;
    }
    AiState* const s = id ? (bt.find(id) ? &bt.find(id)->ai : nullptr) : &bt.ai.song;
    if (!s || s->making || s->asked) return;
    if (!ready(app)) {   // se guarda lo pedido, y se hace en cuanto esté instalada
        auto& m = bt.ai;
        std::erase_if(m.waiting, [&](const auto& x) { return x.idea == a.idea; });
        m.waiting.push_back(a);
        m.lean = false;   // para esto hace falta también la que compone
        if (tell) app.producerSay("Para eso falta instalar la IA de música. En su ventana dice qué se baja y si tu equipo va a ir bien; al terminar, la toca sola.", kYellow);
        if (m.installing || app.showMusicAi_) return;
        if (!alone) return app.openWindow(&app.showMusicAi_);
        if (std::exchange(m.offered, true)) return;   // sin haberla pedido, se ofrece una vez y sin quitarle el teclado a nadie
        const double size = installGb(m);
        return app.offer("Para que la haga la IA falta instalarla: una vez, " + gb(size, 0) + ".", {{"Instalarla", [&app] { app.openWindow(&app.showMusicAi_); }}, {"Ahora no, que las haga SURGE", [&app] { setMaker(app, Maker::Surge); }}}, kViolet, 30);
    }
    s->asked = true;
    s->error.clear();
    const std::string wait = waitsFor(app);   // la tarjeta, de una en una
    if (!wait.empty()) {
        const std::string text = "La IA se pone en cuanto " + wait + ".";
        if (tell) app.producerSay(text + " Te aviso aquí.", kText2);
        else if (!alone) app.toast(text, kText2, 8);
    } else if (tell) {
        BeatRequest now;
        musicai::Order o;
        if (beat::currentRequest(app.project_, now)) o = musicai::orderFor(beat::compose(now));
        o.seeds.assign(size_t(a.count), 1);
        o.write = a.freedom == musicai::kInvented && app.bt_->ai.state.has(musicai::kPlanner);
        if (now.loop) o.seconds *= o.write ? 3 : 2;
        app.producerSay("La IA la está tocando. Tardará " + about(musicai::estimate(o, onCard(app), app.settings_.musicPerSecond) * (a.stems ? 3 : 1)) + ". Sigue con lo tuyo: te aviso aquí.", kText2);
    }
    enqueue(app, a);
    next(app);
}

void replay(App& app, double from, double to, const std::string& name) {
    auto& m = app.bt_->ai;
    if (!ready(app) || m.song.making || m.song.asked || to <= from) return;
    for (const auto& [part, id] : app.project_.beat.tracks)
        if (const Track* const t = beat::isAiPart(part) ? app.project_.findTrack(id) : nullptr; t && t->clips.size() == 1 && !app.pool_.get(t->clips[0].mediaId))
            return app.toast("El audio de la IA se está preparando. Vuelve a pedirlo en unos segundos.", kYellow, 7);   // se acaba de cambiar de tempo o de tono
    MusicAiUi::Ask a;
    a.count = 1;
    a.freedom = wayOf(app);   // como la que suena, que la manera no cambie a mitad de canción
    a.project = app.project_.id;
    if (a.freedom != musicai::kInvented && m.songOf == songKey(app) && m.songTake >= 0 && m.songTake < int(m.songTakes.size())) a.freedom = m.songTakes[size_t(m.songTake)].freedom;
    a.from = from, a.to = to, a.part = name;
    m.song.asked = true;
    if (const std::string wait = waitsFor(app); !wait.empty()) app.toast("La IA se pone en cuanto " + wait + ".", kText2, 8);
    enqueue(app, a);
    next(app);
}

bool use(App& app, const AiTake& t, const std::string& label) {
    std::error_code ec;
    const fs::path dir = !app.projectDir().empty() ? pathFromUtf8(app.projectDir()) / "Audio" / "Instrumental IA"
                                                   : (app.settings_.projectsDir.empty() ? defaultDocumentsDirectory() : pathFromUtf8(app.settings_.projectsDir)) / "Instrumentales IA";
    fs::create_directories(dir, ec);
    std::vector<beat::AiAudio> audio;
    std::vector<std::shared_ptr<MediaItem>> media;
    std::string error;
    for (const AiTake::Piece& p : t.pieces) {
        const fs::path from = pathFromUtf8(p.file), to = dir / from.filename();
        if (!fs::exists(to, ec) && !fs::copy_file(from, to, ec)) return app.toast("No se ha podido guardar en " + pathToUtf8(dir) + ". Mira si queda sitio en el disco.", kRed, 9), false;
        const auto m = std::make_shared<MediaItem>();
        m->id = newId();
        m->path = pathToUtf8(to);
        m->name = pathToUtf8(to.filename());
        m->buffer = decodeMedia(pathFromUtf8(m->path), app.project_.sampleRate, error, nullptr, &m->info);
        if (!m->buffer) return app.toast("No se puede leer la versión de la IA: " + error, kRed, 9), false;
        m->peaks = std::make_shared<PeakCache>(m->buffer);
        audio.push_back({m->id, trackName(p.part), p.part, m->buffer->frames});
        media.push_back(m);
    }
    Project copy = app.project_;
    // El autotune y el asistente tienen que ir en el tono que suena. Con algo grabado, el de la canción es el de lo grabado.
    const std::string key = beatui::hasOwnMaterial(app.project_) ? std::string() : t.key;
    if (!beat::putAi(copy, audio, error, {key, t.freedom == musicai::kInvented})) return app.toast(error, kRed, 9), false;
    for (const auto& m : media) app.pool_.add(m);
    if (!key.empty()) app.toast("Esta ha salido en otro tono, y se lo he puesto a la canción: " + key + ".", kText2, 9);
    else if (!t.key.empty()) app.toast("Esta ha salido en " + t.key + ", y lo que tienes puesto va en " + (copy.key.empty() ? std::string("otro tono") : copy.key) + ": juntas pueden desafinar. Prueba otra versión.", kYellow, 10);
    app.beginEdit(label);
    app.project_ = std::move(copy);
    app.endEdit();
    for (const auto& [part, id] : app.project_.beat.tracks)
        if (beat::isAiPart(part)) {   // elegida ella, y no una de las que se han callado
            app.selectedTrack_ = id;
            app.selectedClip_.clear();
            break;
        }
    platform::persistStorage();
    app.backupSoon();
    return true;
}

float rowHeight(App& app, const BeatIdea& d) {
    if (platform::kIsWeb || d.state != BeatIdea::State::Ready || !d.build) return 0;
    return 40 * app.uiScale();
}

static std::string queued(const App& app) {
    const std::string wait = waitsFor(app);
    return wait.empty() ? "En cola para la IA..." : "La IA se pone en cuanto " + wait + ".";
}

void row(App& app, BeatIdea& d, float width) {
    const float s = app.uiScale(), h = 30 * s, x0 = ImGui::GetCursorScreenPos().x, y = ImGui::GetCursorScreenPos().y;
    look(app);
    auto& waiting = app.bt_->ai.waiting;
    const bool saved = app.bt_->ai.installing && std::any_of(waiting.begin(), waiting.end(), [&](const auto& a) { return a.idea == d.id; });
    if (d.ai.making || d.ai.asked || saved) {
        const float bw = h;
        ImGui::BeginChild("##ia", ImVec2(width - bw - 8 * s, h + 6 * s), 0, ImGuiWindowFlags_NoScrollbar);
        if (d.ai.making) progressOf(app, d.ai);
        else ImGui::AlignTextToFramePadding(), ImGui::TextDisabled("%s", saved ? "La hace en cuanto se instale." : queued(app).c_str());
        ImGui::EndChild();
        ImGui::SameLine(0, 8 * s);
        if (iconButton("parar", Icon::Cross, bw, false, false, "Que no la toque")) {
            d.ai.cancel->store(true);
            if (!d.ai.making) {
                std::erase_if(app.bt_->ai.queue, [&](const auto& a) { return a.idea == d.id; });
                std::erase_if(waiting, [&](const auto& a) { return a.idea == d.id; });
                d.ai.asked = false;
            }
        }
        return;
    }
    const auto pick = [&](int k) {
        if (d.take == k) return;
        const bool playing = app.previewPath_ == tagOf(d) && app.engine_.previewActive();
        const double at = playing ? app.engine_.previewProgress() : d.lookAt;
        const AudioBufferPtr was = d.sound();
        d.take = k;
        d.lookAt = was && d.sound() ? musicai::samePlace(at, *was, *d.sound()) : 0;   // en el mismo punto: así se comparan de verdad
        if (playing) app.previewBuffer(d.sound(), tagOf(d), d.plan.request.loop, d.lookAt);
    };
    if (!d.takes.empty()) {
        if (chip("SURGE", d.take < 0, kText2, s, "Con los instrumentos de SURGE: cada nota se puede tocar.")) pick(-1);
        for (size_t k = 0; k < d.takes.size(); ++k) {
            ImGui::PushID(int(k));
            const std::string name = "IA " + std::to_string(k + 1);
            if (ImGui::GetItemRectMax().x + chipWidth(name.c_str(), s) + 6 * s < x0 + width - 140 * s || k == 0) {
                ImGui::SameLine(0, 6 * s);
                if (chip(name.c_str(), d.take == int(k), kViolet, s, verdictText(d.takes[k]).c_str())) pick(int(k));
            }
            ImGui::PopID();
        }
    }
    const bool hers = app.settings_.musicFreedom == musicai::kInvented;
    const char* const label = !d.takes.empty() ? "Otra más" : hers ? "Que la haga la IA" : "Que suene de verdad";
    const float bw = ImGui::CalcTextSize(label).x + 44 * s;
    ImGui::SetCursorScreenPos(ImVec2(x0 + width - bw, y));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10 * s);
    ImGui::PushStyleColor(ImGuiCol_Button, vec(kViolet, 0.22f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, vec(kViolet, 0.42f));
    if (ImGui::Button((std::string("     ") + label + "##tocar").c_str(), ImVec2(bw, h))) play(app, d.id);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar();
    drawIcon(ImGui::GetWindowDrawList(), Icon::Spark, ImVec2(x0 + width - bw + 17 * s, y + h * 0.5f), 15 * s, col(kVioletHi));
    if (ImGui::IsItemHovered()) {
        const musicai::Order o = musicai::orderFor(d.plan);
        std::string tip = hers ? "La IA de música hace una suya con lo que has pedido: mismo tempo, mismo tono y mismas partes, con su melodía, sus acordes y su sonido.\nSe hace en tu PC"
                               : "La IA de música la vuelve a tocar con sonido de producción: mismo tempo, mismos acordes, mismas partes.\nSe hace en tu PC";
        if (ready(app)) {
            musicai::Order n = o;
            n.seeds.assign(size_t(app.settings_.musicCount), 1);
            if (d.plan.request.loop) n.seconds *= 2;   // un bucle se toca dos veces, para que no salte al repetirse
            tip += ": " + about(musicai::estimate(n, onCard(app), app.settings_.musicPerSecond) * (app.settings_.musicStems ? 3 : 1)) + " para " + std::to_string(app.settings_.musicCount) +
                   (app.settings_.musicCount == 1 ? " versión." : " versiones.") + "\nClic derecho: cómo la toca.";
        } else {
            tip += ". Se instala una vez.";
        }
        ImGui::SetTooltip("%s", tip.c_str());
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) app.openWindow(&app.showMusicAi_);
    }
    if (!d.ai.error.empty() && d.takes.empty()) {
        ImGui::SetCursorScreenPos(ImVec2(x0, y + (h - ImGui::GetTextLineHeight()) * 0.5f));
        ImGui::TextColored(vec(kYellow), "%s", fitText(d.ai.error.c_str(), width - bw - 10 * s).c_str());
    }
}

std::function<void()> songBox(App& app, bool song) {
    auto& bt = *app.bt_;
    auto& m = bt.ai;
    const float s = app.uiScale();
    if (platform::kIsWeb || (song && phone::on())) return {};
    look(app);
    heading(song ? "La música, tocada por la IA" : "Tocada por la IA");
    Project& p = app.project_;
    std::function<void()> act;
    if (m.song.making || m.song.asked) {
        if (m.song.making) progressOf(app, m.song);
        else ImGui::TextDisabled("%s", queued(app).c_str());
        if (ImGui::Button("Cancelar##ia")) {
            m.song.cancel->store(true);
            if (!m.song.making) std::erase_if(m.queue, [](const auto& a) { return a.idea == 0; }), m.song.asked = false;
        }
        ImGui::Spacing();
        return act;
    }
    const auto versions = [&] {   // las que ha hecho para esta: se elige cuál suena
        if (m.songOf != songKey(app) || m.songTakes.empty() || (m.songTakes.size() == 1 && m.songTake == 0 && beat::hasAi(p))) return;
        for (size_t k = 0; k < m.songTakes.size(); ++k) {
            const std::string name = "IA " + std::to_string(k + 1);
            if (k) flow(chipWidth(name.c_str(), s), 6 * s);
            if (chip(name.c_str(), m.songTake == int(k) && beat::hasAi(p), kViolet, s, verdictText(m.songTakes[k]).c_str()) && (m.songTake != int(k) || !beat::hasAi(p))) act = [&app, k] {
                auto& ui = app.bt_->ai;
                if (k < ui.songTakes.size() && use(app, ui.songTakes[k], "Elegir otra versión de la IA")) ui.songTake = int(k);
            };
        }
    };
    if (!beat::hasAi(p)) {
        if (primaryButton("Que suene de verdad", ImVec2(190 * s, 34 * s))) act = [&app] { play(app, 0); };
        ImGui::SetItemTooltip("La IA de música la vuelve a tocar con sonido de producción, tal como la tienes ahora, con lo que hayas retocado.\nTus pistas se quedan debajo, calladas.");
        ImGui::SameLine(0, 10 * s);
        if (p.song.recipe.empty()) {   // con letra no: la melodía de la voz va con las notas de esta
            if (sideButton("Que invente otra")) act = [&app] { play(app, 0, musicai::kInvented); };
            ImGui::SetItemTooltip("La IA hace una suya con este tempo, este tono y estas partes: otra melodía, otro bajo y otros instrumentos.\nTus pistas se quedan debajo, calladas.");
            ImGui::SameLine(0, 10 * s);
        }
        if (sideButton("Cómo la toca...")) app.openWindow(&app.showMusicAi_);
        versions();
        ImGui::Spacing();
        return act;
    }
    const bool old = beat::aiOld(p);
    int which = beat::aiSounds(p) ? 1 : 0;
    const char* const both[] = {"SURGE", "IA"};
    if (segmented("quien", &which, both, 2, 170 * s)) act = [&app, which] {
        app.beginEdit(which ? "Que suene la IA" : "Que suenen los instrumentos de SURGE");
        beat::soundAi(app.project_, which == 1);
        app.endEdit();
    };
    ImGui::SetItemTooltip("Cuál de las dos suena. La otra se queda callada, sin perder nada.");
    ImGui::SameLine(0, 10 * s);
    if (ImGui::Button(old ? "Volver a tocarla" : "Otra versión##ia", ImVec2(0, tap(30 * s)))) act = [&app] { play(app, 0); };
    ImGui::SameLine(0, 6 * s);
    if (ImGui::Button("Quitar##ia", ImVec2(0, tap(30 * s)))) act = [&app] {
        app.beginEdit("Quitar la versión de la IA");
        beat::removeAi(app.project_);
        app.endEdit();
    };
    if (old) voiceui::note(kYellow, "Has cambiado la instrumental después: la IA toca la de antes.");
    versions();
    // Un trozo: solo si su audio está entero y en su sitio.
    int whole = 0, pieces = 0;
    for (const auto& [part, id] : p.beat.tracks)
        if (beat::isAiPart(part))
            if (const Track* const t = p.findTrack(id)) ++pieces, whole += beat::isWholeAi(part) && t->clips.size() == 1 && t->clips[0].offset == 0 && t->clips[0].start == p.beat.start;
    if (!song && !old && pieces == 1 && whole == 1 && bt.plan.sections.size() > 1) {
        dimText("Que toque otra vez solo:");
        const double bar = double(bt.plan.barTicks()) / beat::kTicksPerBeat * 60.0 / bt.plan.bpm;
        bool first = true;
        for (const beat::SectionPlan& x : bt.plan.sections) {
            // La que ha compuesto la IA no reparte las partes como la de SURGE: ahí se dice de qué a qué momento.
            const double from = x.firstBar * bar, to = (x.firstBar + x.bars) * bar;
            const std::string name = p.beat.aiOwn ? "de " + beatui::clock(from) + " a " + beatui::clock(to) : x.name;
            if (!first) flow(chipWidth(name.c_str(), s), 6 * s);
            first = false;
            if (chip((name + "##" + std::to_string(x.firstBar)).c_str(), false, sectionColor(x.kind), s, "Rehace este trozo y deja lo demás como está.")) act = [&app, from, to, name] { replay(app, from, to, name); };
        }
    }
    ImGui::Spacing();
    return act;
}

void tick(App& app) {
    auto& m = app.bt_->ai;
    if (m.seen != app.project_.id) {   // hay otra canción abierta: lo pedido para la de antes ya no vale
        m.seen = app.project_.id;
        for (auto* const list : {&m.queue, &m.after, &m.waiting}) std::erase_if(*list, [&](const auto& a) { return !a.idea && a.project != app.project_.id; });
        if (m.song.making) m.quiet = true, m.back = false, m.song.cancel->store(true);
        else m.song = AiState(), m.song.asked = std::any_of(m.queue.begin(), m.queue.end(), [](const auto& a) { return !a.idea; });
    }
    // Una canción con letra: en cuanto acaba de cantar, o si al final no canta, la IA se pone con su música. Si ya la ha tocado, no.
    if (auto* const sg = app.sg_.get(); sg && !sg->band.empty() && sg->stage == SongUi::Stage::Idle && sg->queue.empty()) {
        const bool sure = std::exchange(sg->bandSure, false);
        const std::string of = std::exchange(sg->band, {});
        const bool done = beat::aiSounds(app.project_) && !beat::aiOld(app.project_);
        if (of == app.project_.id && (alone(app) || sure) && !done && !coming(app)) {
            MusicAiUi::Ask a;
            a.freedom = -1, a.count = 1, a.alone = !sure, a.project = of;   // con una basta: se puede pedir otra
            m.after = {a};
        }
    }
    if (!m.after.empty() && !app.bt_->changing && !m.song.making) {
        BeatRequest now;
        const MusicAiUi::Ask a = m.after.front();
        m.after.clear();
        if (app.hasProject_ && app.project_.id == a.project && beat::currentRequest(app.project_, now)) play(app, 0, a.freedom, a.count, a.tell, a.alone);
    }
    if (!m.queue.empty()) next(app);
}

void window(App& app) {
    auto& m = app.bt_->ai;
    const float s = app.uiScale();
    if (!beginTool("IA de música", &app.showMusicAi_, ImVec2(620 * s, 520 * s), Icon::Spark)) {
        ImGui::End();
        return;
    }
    if (!look(app)) {
        ImGui::TextWrapped("La IA de música toca tus instrumentales con sonido de producción. Es una red de varios gigas que necesita la memoria y la tarjeta de un PC, así que va en la app de Windows, no en el navegador.");
        return ImGui::End();
    }
    ImGui::TextWrapped("Hace instrumentales: inventa la suya con lo que le pidas, o toca las que compone SURGE. Y repasa lo que canta tu voz entrenada, para que no suene a robot. Todo en tu PC: no se sube nada y no hay cuotas.");
    ImGui::Spacing();
    if (m.installing) {
        std::string text, line;
        double frac = 0;
        int step = 0;
        if (m.prog) {
            std::lock_guard<std::mutex> lk(m.prog->m);
            text = m.prog->text, line = m.prog->line, frac = m.prog->frac, step = m.prog->step;
        }
        voiceui::progress((step > 0 ? "Paso " + std::to_string(step) + " de 4: " : std::string()) + (text.empty() ? "Instalando" : text), frac, line);
        if (ImGui::Button("Cancelar la instalación")) m.cancel->store(true);
        dimText("Puedes seguir usando SURGE mientras tanto. Si se corta, sigue por donde iba.");
        return ImGui::End();
    }
    Settings& st = app.settings_;
    const Settings before = st;
    if (m.state.installed && !m.state.outdated) {
        voiceui::status(true, kYellow, m.state.device == "cuda" ? "Instalada: va con " + (m.state.gpu.empty() ? std::string("tu tarjeta NVIDIA") : m.state.gpu) + "."
                                                              : "Instalada: va con el procesador, sin tarjeta. Tarda bastante más.");
        if (!m.state.why.empty() && m.state.device != "cuda" && !m.card.empty()) voiceui::note(kYellow, m.state.why);
        voiceui::title("Quién la compone");
        int who = st.musicFreedom == musicai::kInvented ? 0 : 1;
        const char* const makers[] = {"La IA", "SURGE, y la IA la toca"};
        if (segmented("autor", &who, makers, 2)) st.musicFreedom = who == 0 ? musicai::kInvented : 1;
        if (st.musicFreedom != musicai::kInvented) {
            std::vector<const char*> names;
            for (int k = 0; k < musicai::kInvented; ++k) names.push_back(musicai::freedoms()[size_t(k)].name);
            segmented("libertad", &st.musicFreedom, names.data(), int(names.size()));
        }
        dimText("%s", musicai::freedoms()[size_t(st.musicFreedom)].about);
        if (st.musicFreedom == musicai::kInvented) dimText("En una canción con letra toca la de SURGE: la melodía está escrita sobre sus acordes.");
        int count = st.musicCount - 1;
        const char* const counts[] = {"1 versión", "2 versiones", "3 versiones", "4 versiones"};
        if (segmented("cuantas", &count, counts, 4)) st.musicCount = count + 1;
        dimText("Cada una sale distinta. Se escuchan todas, y la que va más a tempo y en su tono sale la primera.");
        bool always = alone(app);
        if (checkbox("Ponerse sola con cada idea nueva", &always)) st.musicAuto = always ? 1 : 0;
        dimText("Al pulsar «Crear», la IA se pone con cada idea sin que se lo pidas.");
        if (st.musicFreedom != musicai::kInvented) {
            checkbox("Cada familia en su pista (batería, bajo y música)", &st.musicStems);
            dimText("Para mezclarlas tú. Tarda el triple y suena menos a grupo que tocándolo todo junto.");
        }
        voiceui::title("La red");
        std::vector<const char*> nets = {"Automática"};
        std::vector<std::string> keys = {"auto"};
        for (const auto& x : musicai::models())
            if (m.state.has(x.key)) nets.push_back(x.name), keys.push_back(x.key);
        if (keys.size() > 2) {
            int which = 0;
            for (size_t k = 0; k < keys.size(); ++k)
                if (keys[k] == st.musicModel) which = int(k);
            if (segmented("red", &which, nets.data(), int(nets.size()))) st.musicModel = keys[size_t(which)];
        }
        for (const auto& x : musicai::models())
            if (!m.state.has(x.key)) {
                const std::string b = std::string("Bajar la red ") + (x.key == std::string("large") ? "grande" : "normal") + " (" + gb(x.gigabytes) + ")";
                if (ImGui::Button(b.c_str(), ImVec2(0, tap(30 * s)))) install(app, {x.key}, true);
                dimText("%s", app.sg_->polish.install && x.key == std::string("normal") ? "Es la que repasa la voz." : x.about);
            }
        if (!m.state.has(musicai::kPlanner)) {
            if (ImGui::Button(("Bajar la que compone (" + gb(musicai::kPlannerGb) + ")").c_str(), ImVec2(0, tap(30 * s)))) install(app, {musicai::kPlanner}, true);
            dimText("Escribe la canción antes de tocarla: con ella, la melodía es suya. Sin ella, la IA hace su versión de la de SURGE.");
        }
        const char* const devices[] = {"Automático", "Procesador", "Tarjeta NVIDIA"};
        int dev = st.musicDevice == "cpu" ? 1 : st.musicDevice == "cuda" ? 2 : 0;
        if (segmented("donde", &dev, devices, 3)) st.musicDevice = dev == 1 ? "cpu" : dev == 2 ? "cuda" : "auto";
        ImGui::Spacing();
        if (ui::smallButton("Reparar")) install(app, m.state.models, false);
        ImGui::SetItemTooltip("Vuelve a comprobar los paquetes y los archivos de la red, y baja lo que falte.");
        ImGui::SameLine();
        if (ui::smallButton("Desinstalar")) m.sureRemove = true;
        ImGui::SameLine();
        if (ui::smallButton("Abrir su carpeta")) platform::revealInFileManager(pathToUtf8(m.paths.root));
        checkPython(app);
    } else {
        checkPython(app);
        if (m.state.outdated) voiceui::status(false, kYellow, "La que hay es de otra versión de SURGE: hay que actualizarla. La red ya bajada se aprovecha.");
        voiceui::status(m.cuda == 1 && (m.cardGb > 5.5 || m.cardGb < 0.5), kYellow, describe(app));
        bool& voice = app.sg_->polish.install;   // la ha traído aquí «Que suene más natural»
        const auto later = [&] {
            if (voice) {
                if (sideButton("Ahora no")) voice = m.lean = app.showMusicAi_ = false;
            } else if (sideButton("Ahora no, que las haga SURGE")) setMaker(app, Maker::Surge), app.showMusicAi_ = false;
        };
        const bool leave = voice || !m.waiting.empty() || maker(app) != Maker::Surge;
        if (m.pythonChecked && !voiceui::needs(m.python, m.pythonChecked)) {
            if (leave) later();
            return ImGui::End();
        }
        voiceui::title("Qué se baja");
        if (voice || m.lean) {
            bool all = !m.lean;
            if (checkbox(("También la que compone instrumentales (" + gb(musicai::kPlannerGb) + " más)").c_str(), &all)) m.lean = !all;
            dimText("Para repasar la voz no hace falta. La puedes bajar cuando quieras.");
        }
        if (!m.lean && ((m.cuda == 1 && m.cardGb > 9) || m.large)) {
            int big = m.large ? 1 : 0;
            const char* const nets[] = {"Normal (6,3 GB)", "Grande (11,5 GB)"};
            if (segmented("cual", &big, nets, 2)) m.large = big == 1;
            dimText("%s", musicai::models()[size_t(big)].about);
        }
        const musicai::Model& net = *musicai::findModel(m.large && !m.lean ? "large" : "normal");
        const double packages = musicai::kPackagesGb[m.cuda == 1 ? 1 : 0], weights = net.gigabytes + (m.lean ? 0 : musicai::kPlannerGb), free = double(freeDiskBytes(m.paths.root)) / 1e9;
        ImGui::Bullet();
        if (m.lean) ImGui::TextWrapped("ACE-Step 1.5: la red que toca y canta (%s), de la página de sus autores y con la huella de cada archivo comprobada.", gb(net.gigabytes).c_str());
        else ImGui::TextWrapped("ACE-Step 1.5: la red que toca (%s) y la que compone (%s), de la página de sus autores y con la huella de cada archivo comprobada.", gb(net.gigabytes).c_str(), gb(musicai::kPlannerGb).c_str());
        ImGui::Bullet();
        ImGui::TextWrapped("PyTorch%s y sus paquetes (unos %s), en versiones fijadas y con un Python propio que no toca el tuyo.", m.cuda == 1 ? " para tarjetas NVIDIA" : "", gb(packages).c_str());
        if (m.pythonChecked && !m.python.ok) {
            ImGui::Bullet();
            ImGui::TextWrapped("Python %s (15 MB), de su paquete oficial, en la carpeta de SURGE. No toca nada de Windows.", voice::ownPythonPackage().version.c_str());
        }
        dimText("Va aparte de las voces: se instala y se quita sin tocarlas. Carpeta: %s", pathToUtf8(m.paths.root).c_str());
        voiceui::title("De quién es lo que hace");
        ImGui::TextWrapped("ACE-Step 1.5 tiene licencia MIT: puedes usar y vender lo que toque. Sus autores dicen que la entrenaron con música con licencia, de dominio público y hecha por ordenador.");
        if (ui::smallButton("Ver la página oficial")) platform::openUrl(musicai::kLicenseUrl);
        ImGui::Spacing();
        const bool fits = free <= 0 || free > weights + packages * 2.2;
        if (!fits) voiceui::note(kYellow, "En ese disco quedan " + std::to_string(int(free)) + " GB y hacen falta unos " + std::to_string(int(std::ceil(weights + packages * 2.2))) + ".");
        ImGui::BeginDisabled(!m.pythonChecked || !fits);
        if (primaryButton(((m.state.outdated ? "Actualizar (" : "Instalar (") + gb(weights + packages, 0) + ")").c_str(), ImVec2(190 * s, 36 * s))) install(app, m.lean ? std::vector<std::string>{net.key} : std::vector<std::string>{net.key, musicai::kPlanner}, false);
        ImGui::EndDisabled();
        if (!m.pythonChecked) ImGui::SameLine(), ImGui::AlignTextToFramePadding(), ImGui::TextDisabled("Buscando Python...");
        else if (leave) {
            ImGui::SameLine(0, 10 * s);
            later();
        }
    }
    if (!m.error.empty()) {
        voiceui::note(kRed, m.error);
        if (m.error.find("Visual C++") != std::string::npos && sideButton("Bajarlas de Microsoft")) platform::openUrl(voice::kVisualCUrl);
    }
    ImGui::Spacing();
    dimText("Si publicas la canción, di que lleva IA: DistroKid, Spotify y otras lo preguntan al subirla.");
    if (settingsText(before) != settingsText(st)) {
        std::string err;
        saveSettings(st, err);
    }
    if (m.sureRemove) ImGui::OpenPopup("Desinstalar la IA de música"), m.sureRemove = false;
    if (ImGui::BeginPopupModal("Desinstalar la IA de música", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Se borra su carpeta: la red y su Python.");
        ImGui::TextUnformatted("Tus canciones, con lo que ya ha tocado, y las voces no se tocan.");
        if (sideButton("Desinstalar", 120 * s)) {
            std::string err;
            if (voice::uninstallEngine(m.paths, err)) app.toast("IA de música desinstalada", kText2, 5);
            else app.toast(err, kRed, 8);
            m.state = musicai::readState(m.paths);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancelar", ImVec2(120 * s, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::End();
}

}  // namespace beatui::ai

}  // namespace surge
