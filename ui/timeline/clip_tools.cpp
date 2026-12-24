#include "ui/timeline/clip_tools.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

#include "dsp/analysis/peak_cache.h"
#include "dsp/analysis/tempo_key.h"
#include "dsp/pitch/pitch.h"
#include "engine/timeline/clip_grid.h"
#include "engine/timeline/edit_time.h"
#include "engine/timeline/midi_edit.h"
#include "services/beat/beat.h"
#include "services/import/import_place.h"
#include "services/import/import_plan.h"
#include "services/export/join_clips.h"
#include "services/export/wav_writer.h"
#include "services/projects/project_io.h"
#include "services/stretch/clip_render.h"
#include "services/util/paths.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"

namespace surge::clips {

using namespace surge::theme;
using namespace surge::ui;

namespace {

using import::kSureTempo;  // por debajo no se cambia nada solo: se pregunta el tempo

std::map<std::string, analysis::TempoResult> g_tempo;  // medidas de esta sesion, por id del medio original
std::set<std::string> g_measuring;

int hop(const App& app) { return pitch::hopFor(app.project_.sampleRate); }

int64_t sourceFrames(const App& app, const Clip& c) {
    if (c.midi) return 0;
    if (!c.stretch.empty()) return c.stretch.sourceFrames;
    const auto m = app.pool_.get(edit::stretchSource(c));
    return m && m->buffer ? m->buffer->frames : 0;
}

edit::StretchSettings settingsOf(const App& app, const Clip& c) {
    edit::StretchSettings s = c.midi ? edit::StretchSettings{} : edit::stretchSettings(c);
    if (!c.midi && c.stretch.empty()) {
        const int t = edit::trackIndexOfClip(app.project_, c.id);
        if (t >= 0) s.mode = stretch::modeForRole(app.project_.tracks[size_t(t)].role);
    }
    return s;
}

// Clips cambiados, en un solo paso de deshacer. Se escriben en su sitio: quien tenga una referencia a uno la conserva.
using Changes = std::vector<std::pair<std::string, Clip>>;
int commit(App& app, const std::string& label, Changes changes) {
    if (changes.empty()) return 0;
    app.beginEdit(label);
    for (auto& [id, next] : changes)
        if (Clip* c = app.project_.findClip(id)) *c = std::move(next);
    app.endEdit();
    return int(changes.size());
}

// Cuanto se puede multiplicar la duracion de todos a la vez.
double allowed(const App& app, const std::vector<std::string>& ids, double factor) {
    double lo = edit::kStretchMin, hi = edit::kStretchMax;
    for (const auto& id : ids)
        if (const Clip* c = app.project_.findClip(id); c && !c->midi) {
            const double r = edit::stretchSettings(*c).ratio;
            lo = std::max(lo, edit::kStretchMin / r);
            hi = std::min(hi, edit::kStretchMax / r);
        }
    return std::clamp(factor, lo, std::max(lo, hi));
}

std::vector<float> monoOf(const AudioBuffer& b) {  // solo lo que mira detectTempo
    std::vector<float> m(size_t(std::min<int64_t>(b.frames, int64_t(b.sampleRate) * 151)), 0.0f);
    const float k = 1.0f / float(std::max(1, b.numChannels()));
    for (const auto& ch : b.channels)
        for (size_t i = 0; i < m.size(); ++i) m[i] += ch[i] * k;
    return m;
}

std::string bpmText(double v) {
    char b[32];
    std::snprintf(b, sizeof b, std::fabs(v - std::round(v)) < 0.05 ? "%.0f" : "%.1f", v);
    return b;
}

std::string plural(size_t n, const char* one, const char* many) { return n == 1 ? "1 " + std::string(one) : std::to_string(n) + " " + many; }

double beatOf(const Project& p) { return p.samplesPerBeat() * (4.0 / std::max(1, p.timeSigDen)); }

// Pone el clip con la cuadricula de la cancion, que ya va a su tempo.
void align(Clip& c, const analysis::TempoResult& r, const Project& p) {
    const double down = r.firstDownbeat * p.sampleRate * edit::stretchSettings(c).ratio;
    c.start += edit::alignToGrid(c.start, c.start - edit::clipSourceOffset(c), down, beatOf(p), p.samplesPerBar(), p.sampleRate);
}

void applyTempo(App& app, const std::vector<std::string>& ids, double forced) {
    const Project& P = app.project_;
    // Los clips que empiezan juntos y duran lo mismo son pistas de una cancion: todos con la medida mas segura.
    std::map<std::pair<int64_t, int64_t>, analysis::TempoResult> best;
    auto keyOf = [&](const Clip& c) { return std::pair(c.start, sourceFrames(app, c)); };
    for (const auto& id : ids)
        if (const Clip* c = P.findClip(id); c && !c->midi)
            if (const auto it = g_tempo.find(edit::stretchSource(*c)); it != g_tempo.end() && it->second.ok)
                if (auto& b = best[keyOf(*c)]; !b.ok || it->second.confidence > b.confidence) b = it->second;
    Changes changes;
    std::string unsure, from;
    size_t same = 0;
    for (const auto& id : ids) {
        const Clip* c = P.findClip(id);
        if (!c || c->midi) continue;
        const auto& r = best[keyOf(*c)];
        if (forced <= 0 && (!r.ok || r.confidence < kSureTempo)) {
            unsure = c->name;
            continue;
        }
        const double bpm = forced > 0 ? forced : r.bpm;
        auto s = settingsOf(app, *c);
        s.ratio = edit::tempoRatio(bpm, P.bpm);
        Clip n = *c;
        edit::stretchClip(n, s, sourceFrames(app, *c), hop(app));
        if (forced <= 0 && !s.reverse) align(n, r, P);
        from = bpmText(bpm);
        if (n.start == c->start && edit::stretchSettings(n) == edit::stretchSettings(*c)) {
            ++same;
            continue;
        }
        changes.push_back({id, std::move(n)});
    }
    const std::string here = bpmText(P.bpm) + " BPM";
    if (const int n = commit(app, "Ajustar al tempo", std::move(changes)); n > 0)
        app.toast((n == 1 ? "Clip ajustado de " : std::to_string(n) + " clips ajustados de ") + from + " a " + here, kGreen, 4);
    else if (same)
        app.toast("Ya va a " + here, kText2, 3);
    if (!unsure.empty())
        app.toast("No se oye un ritmo claro en \"" + unsure + "\": escribe sus BPM en el Inspector", kYellow, 7);
}

// Mide el tempo de los medios que falten y despues sigue con 'then' (hilo de interfaz).
void measureTempo(App& app, const std::vector<std::string>& ids, std::function<void()> then) {
    std::map<std::string, std::shared_ptr<const AudioBuffer>> todo;
    for (const auto& id : ids)
        if (const Clip* c = app.project_.findClip(id); c && !c->midi) {
            const std::string& src = edit::stretchSource(*c);
            if (g_measuring.count(src)) return;  // ya se esta midiendo: el aviso llega al acabar
            if (g_tempo.count(src)) continue;
            if (const auto m = app.pool_.get(src); m && m->buffer) todo[src] = m->buffer;
        }
    if (todo.empty()) return then();
    for (const auto& [id, b] : todo) g_measuring.insert(id);
    app.jobs_.submit("Midiendo el tempo", [todo, then = std::move(then)](Job& job) -> std::function<void()> {
        auto found = std::make_shared<std::map<std::string, analysis::TempoResult>>();
        size_t i = 0;
        for (const auto& [id, b] : todo) {
            const auto mono = monoOf(*b);
            (*found)[id] = analysis::detectTempo(mono.data(), int64_t(mono.size()), b->sampleRate, [&](float p) {
                job.progress.store((double(i) + p) / double(todo.size()));
                return !job.cancel.load();
            });
            ++i;
        }
        return [found, then, cancelled = job.cancel.load()] {
            for (const auto& [id, r] : *found) {
                g_measuring.erase(id);
                if (!cancelled) g_tempo[id] = r;
            }
            if (!cancelled) then();
        };
    }, [todo](const std::string&) {
        for (const auto& [id, b] : todo) g_measuring.erase(id);
    });
}

fs::path outputDir(const App& app) {
    if (!app.projectDir().empty()) return pathFromUtf8(app.projectDir()) / "Audio" / "Unidos";
    return (app.settings_.projectsDir.empty() ? defaultDocumentsDirectory() : pathFromUtf8(app.settings_.projectsDir)) / "Grabaciones";
}

// Un clip MIDI con todas las notas de los elegidos en esa pista.
bool joinMidi(Track& t, const std::set<std::string>& ids, std::string& made) {
    int64_t start = INT64_MAX, end = 0;
    std::vector<midi::AbsNote> notes;
    Clip out;
    for (const Clip& c : t.clips) {
        if (!ids.count(c.id)) continue;
        if (out.id.empty() || c.start < start) {
            const std::string keep = c.id;
            out = c;
            out.id = keep;
        }
        start = std::min(start, c.start);
        end = std::max(end, c.end());
        if (!c.muted)
            for (midi::AbsNote n : midi::audibleNotes(c)) {
                n.velocity = std::clamp(int(std::lround(n.velocity * std::pow(10.0, c.gainDb / 20.0))), 1, 127);
                notes.push_back(n);
            }
    }
    if (out.id.empty()) return false;
    out.id = newId();
    out.start = start;
    out.length = end - start;
    out.offset = 0;
    out.gainDb = 0;
    out.muted = false;
    out.notes.clear();
    for (const auto& n : notes) out.notes.push_back({n.start - start, n.end - n.start, n.pitch, n.velocity});
    std::erase_if(t.clips, [&](const Clip& c) { return ids.count(c.id) > 0; });
    made = out.id;
    t.clips.push_back(std::move(out));
    std::stable_sort(t.clips.begin(), t.clips.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
    return true;
}

float peakOf(const AudioBuffer& b, int64_t from, int64_t length) {
    float p = 0;
    const int64_t a = std::clamp<int64_t>(from, 0, b.frames), z = std::clamp<int64_t>(from + length, a, b.frames);
    for (const auto& ch : b.channels)
        for (int64_t i = a; i < z; ++i) p = std::max(p, std::fabs(ch[size_t(i)]));
    return p;
}

}  // namespace

// ---------------------------------------------------------------- Duracion, tono y sentido

int change(App& app, const std::string& label, const std::function<void(edit::StretchSettings&, bool)>& set) {
    Changes changes;
    bool waiting = false;
    for (const auto& id : app.selectedClipIds()) {
        const Clip* c = app.project_.findClip(id);
        auto s = settingsOf(app, *c);
        set(s, c->midi);
        Clip n = *c;
        const int64_t frames = sourceFrames(app, *c);
        if (!c->midi && frames <= 0) waiting = true;
        if (edit::stretchClip(n, s, frames, hop(app))) changes.push_back({id, std::move(n)});
    }
    if (changes.empty() && waiting) app.toast("El audio de ese clip no está cargado", kYellow, 4);
    return commit(app, label, std::move(changes));
}

std::map<std::string, Clip> stretched(const App& app, double& factor, int64_t anchor) {
    const auto ids = app.selectedClipIds();
    factor = allowed(app, ids, factor);
    std::map<std::string, Clip> out;
    for (const auto& id : ids) {
        const Clip* c = app.project_.findClip(id);
        auto s = settingsOf(app, *c);
        s.ratio *= factor;
        Clip n = *c;
        if (!edit::stretchClip(n, s, sourceFrames(app, *c), hop(app))) continue;
        n.start = std::max<int64_t>(0, anchor + std::llround(double(c->start - anchor) * factor));
        out[id] = std::move(n);
    }
    return out;
}

void resize(App& app, double factor, int64_t anchor) {
    Changes changes;
    for (auto& [id, c] : stretched(app, factor, anchor)) changes.push_back({id, std::move(c)});
    commit(app, changes.size() > 1 ? "Estirar clips" : "Estirar clip", std::move(changes));
}

void rememberTempo(const std::string& mediaId, const analysis::TempoResult& tempo) { g_tempo[mediaId] = tempo; }

void fitTempo(App& app, double bpm) { fitTempo(app, app.selectedClipIds(), bpm); }

void fitTempo(App& app, const std::vector<std::string>& clipIds, double bpm) {
    std::vector<std::string> ids;
    for (const auto& id : clipIds)
        if (const Clip* c = app.project_.findClip(id); c && !c->midi) ids.push_back(id);
    if (ids.empty()) {
        app.toast("Elige un clip de audio", kText2, 3);
        return;
    }
    if (bpm > 0)
        applyTempo(app, ids, bpm);
    else
        measureTempo(app, ids, [&app, ids] { applyTempo(app, ids, 0); });
}

static edit::Source sourceOf(const App& app, const Clip& c) {
    const std::string& src = edit::stretchSource(c);
    const auto it = g_tempo.find(src);
    const auto m = app.pool_.get(src);
    const int64_t frames = sourceFrames(app, c);  // 0 si aun se esta cargando
    const double named = m ? import::tempoInName(m->name) : 0;
    return {frames > 0 ? frames : c.offset + c.length, it != g_tempo.end() && import::sure(it->second) ? it->second.bpm : named, named > 0};
}
edit::Paces paces(const App& app) {
    edit::Paces p = edit::paces(app.project_, [&](const Clip& c) { return sourceOf(app, c); });
    // La que ha tocado la IA se hizo al tempo de la canción: va con ella, sin preguntar.
    std::vector<std::string> unknown;
    for (std::string& id : p.unknown) {
        const int k = edit::trackIndexOfClip(app.project_, id);
        const auto& beat = app.project_.beat.tracks;
        const bool hers = k >= 0 && std::any_of(beat.begin(), beat.end(), [&](const auto& x) { return x.second == app.project_.tracks[size_t(k)].id && beat::isAiPart(x.first); });
        (hers ? p.follow : unknown).push_back(std::move(id));
    }
    p.unknown = std::move(unknown);
    return p;
}
void alignAlone(App& app) {
    Clip* one = nullptr;
    for (Track& t : app.project_.tracks)
        for (Clip& c : t.clips) {
            if (one || c.midi) return;   // hay algo mas: moverlo solo lo descuadraria
            one = &c;
        }
    if (!one) return;
    if (const auto it = g_tempo.find(edit::stretchSource(*one)); it != g_tempo.end() && it->second.ok) align(*one, it->second, app.project_);
}
bool correctsTempo(const App& app, double bpm, const edit::Paces& pace) {
    return edit::correctsTempo(app.project_, bpm, pace, [&](const Clip& c) { return sourceOf(app, c); });
}

void scaleAudio(App& app, double factor, const std::vector<std::string>& ids) {
    size_t stuck = 0;
    for (const std::string& id : ids) {
        Clip* const c = app.project_.findClip(id);
        if (!c || c->midi) continue;
        auto s = settingsOf(app, *c);
        s.ratio *= factor;
        if (std::fabs(s.ratio - 1) < 1e-6) s.ratio = 1;  // de vuelta en su tempo: otra vez el original
        if (s.ratio < edit::kStretchMin || s.ratio > edit::kStretchMax || !edit::stretchClip(*c, s, sourceFrames(app, *c), hop(app))) ++stuck;
    }
    if (stuck) app.toast(plural(stuck, "clip no se puede estirar tanto", "clips no se pueden estirar tanto") + ": sigue igual", kYellow, 5);
}

void adoptTempo(App& app) { adoptTempo(app, app.selectedClip_); }

void adoptTempo(App& app, const std::string& id, const std::string& key, bool alone) {
    const Clip* c = app.project_.findClip(id);
    if (!c || c->midi) {
        app.toast("Elige un clip de audio", kText2, 3);
        return;
    }
    measureTempo(app, {id}, [&app, id, key, alone] {
        Clip* c = app.project_.findClip(id);
        if (!c) return;
        const auto it = g_tempo.find(edit::stretchSource(*c));
        if (it == g_tempo.end() || !it->second.ok || it->second.confidence < kSureTempo) {
            app.toast("No se oye un ritmo claro en \"" + c->name + "\": escribe tú el tempo de la canción", kYellow, 7);
            return;
        }
        // El clip suena como esta (si estaba estirado, cuenta su velocidad de ahora) y sigue en su compas; lo demas se mueve con el tempo.
        double bpm = it->second.bpm / edit::stretchSettings(*c).ratio;
        while (bpm > 200) bpm /= 2;
        while (bpm < 50) bpm *= 2;
        const std::string label = "Tempo de la canción";
        app.beginEdit(label);
        const Clip keep = *c;
        edit::scaleTempo(app.project_, bpm);
        app.project_.bpm = bpm;
        if (Clip* now = app.project_.findClip(id)) {
            const int64_t start = now->start;
            *now = keep;
            now->start = start;
            align(*now, it->second, app.project_);
        }
        if (!key.empty()) app.project_.key = key;
        if (alone) app.project_.heardBpm = bpm, app.project_.heardKey = key;   // no lo ha elegido nadie
        app.endEdit();
        const std::string text = "La canción va ahora a " + bpmText(bpm) + " BPM" + (key.empty() ? "" : " y en " + key) + ", como \"" + keep.name + "\"";
        if (!alone) return app.toast(text, kGreen, 5);
        app.offer(text, {{"Deshacer", [&app, label] {
            if (app.history_.undoLabel() == label) app.undo();
        }}}, kGreen, 9);
        app.toasts_.back().tag = "deshacer";  // se quita solo en cuanto se haga otra cosa
    });
}

void scaleAudio(App& app, double factor) {
    const int stuck = stretch::scaleAudio(app.project_, app.pool_, factor);
    if (stuck) app.toast(plural(size_t(stuck), "clip no se puede estirar tanto", "clips no se pueden estirar tanto") + ": sigue igual", kYellow, 5);
}

// ---------------------------------------------------------------- Repetir, normalizar y unir

int64_t repeatEvery(const App& app) {
    const Project& P = app.project_;
    int64_t from = INT64_MAX, to = 0;
    for (const auto& id : app.selectedClipIds())
        if (const Clip* c = P.findClip(id)) {
            from = std::min(from, c->start);
            to = std::max(to, c->end());
        }
    if (to <= from) return 0;
    return edit::repeatPeriod(to - from, beatOf(P), P.samplesPerBar(), app.snapGrid());
}

void repeat(App& app, int times) {
    const auto ids = app.selectedClipIds();
    const int64_t period = repeatEvery(app);
    if (ids.empty() || period <= 0 || times <= 0) return;
    app.beginEdit(times == 1 ? "Duplicar" : "Repetir " + std::to_string(times) + " veces");
    app.setClipSelection(edit::repeatClips(app.project_, ids, times, period));
    app.endEdit();
}

void normalize(App& app, float peakDb) {
    Changes changes;
    size_t silent = 0;
    for (const auto& id : app.selectedClipIds()) {
        const Clip* c = app.project_.findClip(id);
        if (c->midi) continue;
        const Shown v = shown(app, *c);
        if (!v.media || !v.media->buffer) continue;
        const auto r = v.fromSource ? edit::sourceRange(*c, c->start, c->end()) : edit::SourceRange{c->offset, c->length};
        const float peak = peakOf(*v.media->buffer, r.start, r.length);
        if (peak < 1e-5f) {
            ++silent;
            continue;
        }
        Clip n = *c;
        n.gainDb = std::clamp(peakDb - 20.0f * std::log10(peak), -60.0f, 24.0f);
        if (std::fabs(n.gainDb - c->gainDb) >= 0.005f) changes.push_back({id, std::move(n)});
    }
    if (const int n = commit(app, "Normalizar", std::move(changes)); n > 0)
        app.toast(plural(size_t(n), "clip normalizado", "clips normalizados") + ": su pico queda a " + formatDb(peakDb) + " dB", kGreen, 4);
    else
        app.toast(silent ? "Ahí solo hay silencio" : "Ya está a ese nivel", kText2, 3);
}

void consolidate(App& app) {
    struct Work {
        std::vector<join::Part> parts;
        std::vector<std::shared_ptr<MediaItem>> media;  // uno por parte
        std::string error;
    };
    const auto ids = app.selectedClipIds();
    std::string problem;
    auto work = std::make_shared<Work>();
    work->parts = join::prepare(app.project_, app.pool_, ids, problem);
    if (!problem.empty()) {
        app.toast(problem, kYellow, 6);
        return;
    }
    std::map<std::string, std::set<std::string>> midiIds;
    for (const Track& t : app.project_.tracks)
        for (const Clip& c : t.clips)
            if (c.midi && std::find(ids.begin(), ids.end(), c.id) != ids.end()) midiIds[t.id].insert(c.id);
    if (!midiIds.empty()) {
        std::vector<std::string> made;
        app.beginEdit("Unir clips");
        for (auto& [track, set] : midiIds)
            if (std::string id; joinMidi(*app.project_.findTrack(track), set, id)) made.push_back(id);
        app.setClipSelection(made);
        app.endEdit();
    }
    if (work->parts.empty()) {
        if (midiIds.empty()) app.toast("Elige los clips que quieres unir", kText2, 3);
        return;
    }
    const fs::path dir = outputDir(app);
    const std::string pid = app.project_.id, stamp = timestampForFilename();
    app.jobs_.submit("Uniendo clips", [&app, work, dir, pid, stamp](Job& job) -> std::function<void()> {
        const size_t n = work->parts.size();
        for (size_t i = 0; i < n && work->error.empty() && !job.cancel.load(); ++i) {
            const auto b = join::render(work->parts[i]);
            if (!b) {
                work->error = "no se pudo calcular el audio";
                break;
            }
            std::error_code ec;
            fs::create_directories(dir, ec);
            const fs::path f = dir / pathFromUtf8(sanitizeFileName(work->parts[i].name + "_unido_" + stamp + (n > 1 ? "_" + std::to_string(i + 1) : "")) + ".wav");
            if (!writeWav(f, *b, WavWriteOptions{WavFormat::Float32, false}, work->error)) break;
            auto m = std::make_shared<MediaItem>();
            m->id = newId();
            m->path = pathToUtf8(f);
            m->name = pathToUtf8(f.filename());
            m->info.ok = true;
            m->info.sampleRate = b->sampleRate;
            m->info.channels = b->numChannels();
            m->info.frames = b->frames;
            m->info.format = "wav";
            m->buffer = b;
            m->peaks = std::make_shared<PeakCache>(m->buffer);
            work->media.push_back(std::move(m));
            job.progress.store(float(i + 1) / float(n));
        }
        return [&app, work, pid, cancelled = job.cancel.load()] {
            if (cancelled || !app.hasProject_ || app.project_.id != pid) return;
            if (!work->error.empty()) {
                app.toast("No se han podido unir: " + work->error, kRed, 8);
                return;
            }
            std::vector<std::string> made;
            app.beginEdit("Unir clips");
            for (size_t i = 0; i < work->media.size(); ++i) {
                app.pool_.add(work->media[i]);
                made.push_back(join::replace(app.project_, work->parts[i], *work->media[i]));
                if (!made.back().empty()) continue;
                app.history_.cancelLast(app.project_);
                app.endEdit();
                app.toast("Los clips han cambiado mientras se unían: vuelve a pedirlo", kYellow, 5);
                return;
            }
            app.setClipSelection(made);
            app.endEdit();
            platform::persistStorage();
            app.toast(made.size() == 1 ? "Unidos en un solo clip" : std::to_string(made.size()) + " clips nuevos, uno por pista", kGreen, 4);
        };
    });
}

// ---------------------------------------------------------------- Dibujo

Shown shown(const App& app, const Clip& c) {
    if (c.midi) return {};
    const auto ready = [&](const std::string& id) {
        auto m = id.empty() ? nullptr : app.pool_.get(id);
        return m && (m->buffer || (m->missing && !m->derived)) ? m : nullptr;
    };
    if (auto m = ready(c.mediaId)) return {m, false, -1};
    if (c.stretch.empty() && c.tune.empty() && c.restore.empty()) return {app.pool_.get(c.mediaId), false, -1};
    // Todavia se esta calculando alguna version: se ensena el audio del que sale.
    Shown v;
    const float p[3] = {app.restore_.audio.progressOf(c.restore.restoredMediaId), app.stretch_.progressOf(c.stretch.stretchedMediaId),
                        app.tune_.audio.progressOf(c.tune.tunedMediaId)};
    v.progress = std::max({p[0], p[1], p[2]});
    v.fromSource = true;
    v.media = ready(edit::stretchSource(c));
    if (!v.media) v.media = ready(c.restore.sourceMediaId);
    if (!v.media) v.media = app.pool_.get(edit::stretchSource(c));
    if (v.media && v.media->missing) v.progress = -1;  // sin el original no hay nada que calcular
    return v;
}

// ---------------------------------------------------------------- Menu del clip

namespace {
struct Step {
    const char* text;
    int semitones;
};
constexpr Step kSteps[] = {{"Subir una octava", 12}, {"Subir un semitono", 1}, {"Bajar un semitono", -1}, {"Bajar una octava", -12}};
}  // namespace

void menu(App& app, const Clip& c) {
    const size_t n = app.selectedClipIds().size();
    // Repetir y unir crean clips: despues de hacerlo 'c' ya no vale.
    const bool isMidi = c.midi, stretched = !c.stretch.empty(), reversed = c.stretch.reverse;
    if (app.beginSubmenu("Tiempo y tono")) {
        if (ImGui::MenuItem("Al doble de velocidad")) change(app, "Al doble de velocidad", [](auto& s, bool) { s.ratio /= 2; });
        if (ImGui::MenuItem("A la mitad de velocidad")) change(app, "A la mitad de velocidad", [](auto& s, bool) { s.ratio *= 2; });
        if (!isMidi && ImGui::MenuItem("Ajustar al tempo de la canción")) fitTempo(app);
        if (!isMidi && ImGui::MenuItem("Poner la canción al tempo de este clip")) adoptTempo(app);
        ImGui::Separator();
        for (const Step& st : kSteps)
            if (ImGui::MenuItem(st.text)) change(app, st.text, [&](auto& s, bool) { s.semitones += st.semitones; });
        ImGui::Separator();
        if (ImGui::MenuItem("Al revés", nullptr, reversed)) change(app, "Al revés", [](auto& s, bool) { s.reverse = !s.reverse; });
        if (!isMidi && ImGui::MenuItem("Volver al original", nullptr, false, stretched))
            change(app, "Quitar tiempo y tono", [](auto& s, bool) { s = {}; });
        app.endSubmenu();
    }
    if (app.beginSubmenu("Repetir")) {
        for (int k : {1, 3, 7, 15})
            if (ImGui::MenuItem((std::to_string(k + 1) + " veces en total").c_str())) repeat(app, k);
        app.endSubmenu();
    }
    if (!isMidi && ImGui::MenuItem(n > 1 ? "Normalizar cada clip" : "Normalizar")) normalize(app);
    if (n > 1 || !isMidi) {
        if (ImGui::MenuItem(n > 1 ? "Unir en un solo clip" : "Convertir en un audio nuevo")) consolidate(app);
        if (n == 1) ImGui::SetItemTooltip("Un archivo nuevo con lo que suena de este clip: su ganancia, sus fundidos y su afinación quedan dentro");
    }
}

// ---------------------------------------------------------------- Inspector

void inspector(App& app, const Clip& c) {
    const float s = app.uiScale(), w = ImGui::GetContentRegionAvail().x, gap = ImGui::GetStyle().ItemSpacing.x;
    // Botones a partes iguales: en cada fila, los que quepan enteros.
    const auto share = [&](std::initializer_list<const char*> labels) {
        float need = 0;
        for (const char* l : labels) need = std::max(need, ImGui::CalcTextSize(l).x + 8 * s);
        const float n = std::clamp(std::floor((w + gap) / (need + gap)), 1.0f, float(labels.size()));
        return std::floor((w - (n - 1) * gap) / n);
    };
    ImGui::Spacing();
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted("Tiempo y tono");
    ImGui::PopFont();
    ImGui::PushID("tiempo");
    if (c.midi) {
        const float b4 = (w - 3 * gap) / 4;
        for (int i = 3; i >= 0; --i) {  // de grave a agudo
            const Step& st = kSteps[i];
            char text[8];
            std::snprintf(text, sizeof text, "%+d", st.semitones);
            if (i != 3) ImGui::SameLine();
            if (ImGui::Button(text, ImVec2(b4, 0))) change(app, st.text, [&](auto& x, bool) { x.semitones += st.semitones; });
            ImGui::SetItemTooltip("%s", st.text);
        }
        const float b3 = share({"Más rápido", "Más lento", "Al revés"});
        if (ImGui::Button("Más rápido", ImVec2(b3, 0))) change(app, "Al doble de velocidad", [](auto& x, bool) { x.ratio /= 2; });
        ImGui::SetItemTooltip("Al doble de velocidad: dura la mitad");
        sameLineIfFits(b3);
        if (ImGui::Button("Más lento", ImVec2(b3, 0))) change(app, "A la mitad de velocidad", [](auto& x, bool) { x.ratio *= 2; });
        ImGui::SetItemTooltip("A la mitad de velocidad: dura el doble");
        sameLineIfFits(b3);
        if (ImGui::Button("Al revés", ImVec2(b3, 0))) change(app, "Al revés", [](auto& x, bool) { x.reverse = true; });
        ImGui::PopID();
        return;
    }
    const auto now = settingsOf(app, c);
    // Los mandos solo cambian el clip al soltarlos: cada valor es un audio nuevo.
    static std::string g_id;
    static float g_speed = 100, g_pitch = 0;
    static bool g_held = false;
    if (g_id != c.id || !g_held) {
        g_id = c.id;
        g_speed = float(100.0 / now.ratio);
        g_pitch = float(now.semitones);
    }
    g_held = false;
    auto row = [&](const char* label) {
        const float at = std::min(130 * s, ImGui::GetWindowWidth() * 0.44f);  // como el resto del Inspector
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", fitText(label, at - ImGui::GetStyle().WindowPadding.x - 4 * s).c_str());
        ImGui::SameLine(at);
        ImGui::SetNextItemWidth(-1);
    };
    row("Velocidad");
    barSlider("##vel", &g_speed, 25.0f, 400.0f, 100.0f, "%.1f %%", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetItemTooltip("200 %%: dura la mitad. 50 %%: dura el doble. Ctrl + clic para escribir.\nTambién: Alt y arrastrar el borde del clip.");
    g_held |= ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit()) change(app, "Velocidad del clip", [v = double(g_speed)](auto& x, bool midi) { if (!midi) x.ratio = 100.0 / v; });
    row("Tono");
    ImGui::BeginDisabled(now.mode == 2);
    barSlider("##tono", &g_pitch, -24.0f, 24.0f, 0.0f, ImGui::GetContentRegionAvail().x > ImGui::CalcTextSize("-24.0 semitonos").x ? "%+.1f semitonos" : "%+.1f st", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemActive() && !ImGui::GetIO().WantTextInput) g_pitch = std::round(g_pitch);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(now.mode == 2 ? "En modo Cinta el tono lo da la velocidad" : "Semitonos enteros. Ctrl + clic para escribir decimales.");
    g_held |= ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit()) change(app, "Tono del clip", [v = double(g_pitch)](auto& x, bool midi) { if (!midi) x.semitones = v; });

    int mode = now.mode;
    static const char* const kModes[] = {"Ritmo", "Voz", "Cinta"};
    if (segmented("modo", &mode, kModes, 3)) change(app, "Tipo de estirado", [mode](auto& x, bool midi) { if (!midi) x.mode = mode; });
    ImGui::SetItemTooltip("Ritmo: baterías y canciones enteras, conserva los golpes.\nVoz: voces y melodías, conserva el timbre.\nCinta: como un vinilo, más rápido es más agudo.");

    const float b2 = share({"Ajustar al tempo", "Del derecho"});
    if (ImGui::Button("Ajustar al tempo", ImVec2(b2, 0))) fitTempo(app);
    ImGui::SetItemTooltip("Mide el tempo del audio y lo pone a %s BPM, con su primer tiempo en el compás", bpmText(app.project_.bpm).c_str());
    sameLineIfFits(b2);
    if (ImGui::Button(now.reverse ? "Del derecho" : "Al revés", ImVec2(b2, 0))) change(app, "Al revés", [](auto& x, bool midi) { if (!midi) x.reverse = !x.reverse; });

    row("Tempo del audio");
    const std::string& src = edit::stretchSource(c);
    const auto it = g_tempo.find(src);
    static std::string g_bpmFor;
    static float g_bpm = 0;
    if (g_bpmFor != src) {
        g_bpmFor = src;
        g_bpm = 0;
    }
    if (g_measuring.count(src)) {
        ImGui::TextDisabled("midiendo...");
    } else {
        float v = g_bpm > 0 ? g_bpm : it != g_tempo.end() && it->second.ok ? float(it->second.bpm) : 0.0f;
        // El número escrito vale al salir del cuadro: el teclado de un móvil acaba con «Listo», no con Intro.
        static float typed = 0;
        if (ImGui::InputFloat("##bpm", &v, 0, 0, v > 0 ? "%.1f BPM" : "¿BPM?")) typed = v;
        if (ImGui::IsItemDeactivatedAfterEdit() && typed >= 20 && typed <= 400) {
            g_bpm = typed;
            fitTempo(app, typed);
        }
        if (ImGui::IsItemActivated()) typed = 0;
        ImGui::SetItemTooltip("Si lo sabes, escríbelo y pulsa Intro: el clip pasa a ir a %s BPM", bpmText(app.project_.bpm).c_str());
    }
    if (!c.stretch.empty()) {
        if (const Shown v = shown(app, c); v.progress >= 0) {
            ImGui::ProgressBar(v.progress, ImVec2(-1, 6 * s), "");
            ImGui::TextDisabled("Calculando el audio nuevo: %.0f %%", double(v.progress) * 100);
        }
        if (ImGui::Button("Volver al original", ImVec2(-1, 0))) change(app, "Quitar tiempo y tono", [](auto& x, bool midi) { if (!midi) x = {}; });
    }
    ImGui::PopID();
}

}  // namespace surge::clips
