// Las órdenes de la paleta que usa el asistente para mezclar con palabras: quitar o ajustar efectos, dar color, las partes de la canción, sus bordes, el
// tempo y el tono de todo, medir e igualar. Cada una se puede escribir también a mano (Ctrl+K) y se deshace.
#include <cmath>
#include <cstdlib>
#include <sstream>

#include "dsp/analysis/tempo_key.h"
#include "engine/timeline/edit_time.h"
#include "services/beat/beat.h"
#include "services/export/exporter.h"
#include "services/producer/mix_moves.h"
#include "ui/app.h"
#include "ui/beat/beat_ui.h"
#include "ui/platform/file_dialogs.h"
#include "ui/song/song_ui.h"
#include "ui/theme/theme.h"
#include "ui/timeline/clip_tools.h"
#include "ui/timeline/sections_band.h"

namespace surge {

using namespace surge::theme;

namespace {

using Strs = std::vector<std::string>;

Strs split(const std::string& s, char by) {
    Strs v;
    std::istringstream in(s);
    for (std::string x; std::getline(in, x, by);)
        if (!x.empty()) v.push_back(x);
    return v;
}
bool number(const std::string& s, double& out) {
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end != s.c_str() && std::isfinite(out);
}
// "-2 Estribillo|Estribillo 2": el número y lo demás.
bool numberFirst(const std::string& a, double& v, std::string& rest) {
    const size_t sp = a.find(' ');
    rest = sp == std::string::npos ? std::string() : a.substr(sp + 1);
    return number(a.substr(0, sp), v);
}
std::string dB(double v) {
    char b[24];
    std::snprintf(b, sizeof b, "%+.1f dB", v);
    for (char& c : b)
        if (c == '.') c = ',';
    return b;
}

// Las partes que se nombran, separadas por '|', en su sitio de la canción.
std::vector<sections::Block> partsOf(const App& app, const std::string& names, std::string& error) {
    std::vector<sections::Block> v;
    const Strs asked = split(names, '|');
    for (const sections::Block& b : sections::list(app.project_))
        if (std::find(asked.begin(), asked.end(), b.name) != asked.end()) v.push_back(b);
    if (v.empty()) error = names.empty() ? "Di qué parte: Intro, Verso, Estribillo..." : "No hay ninguna parte que se llame «" + names + "»";
    return v;
}
std::vector<moves::Span> spans(const std::vector<sections::Block>& v) {
    std::vector<moves::Span> out;
    for (const sections::Block& b : v) out.push_back({b.from, b.to});
    return out;
}
bool drums(const Track& t) { return t.role == TrackRole::Drums || (t.isInstrument() && isDrumMap(t.instrument.type)); }
bool noTone(const Track& t) { return drums(t) || (t.isInstrument() && t.instrument.type == InstrumentType::Fx); }   // en las transiciones cada nota es otro efecto, no un tono

}  // namespace

bool App::producerMeasure(const std::string& label, const Project& planned, const std::vector<std::string>& ids, std::function<void(const Measured&)> done) {
    struct Work {
        struct Item {
            std::string id;
            std::shared_ptr<RenderGraph> graph;
            int64_t end;
        };
        std::vector<Item> items;
        size_t at = 0;
        int64_t read = 0;
        std::unique_ptr<OfflineMix> mix;
        std::unique_ptr<LevelMeter> meter;
        std::vector<float> l = std::vector<float>(OfflineMix::kBlock), r = l;
        Measured out;
        bool cancelled = false;
    };
    auto w = std::make_shared<Work>();
    for (const std::string& id : ids) {
        const Project solo = id.empty() ? planned : autoMixSoloProject(planned, id);
        TrackSlots tmp;
        std::shared_ptr<RenderGraph> g = buildRenderGraph(solo, pool_, tmp);
        const int64_t end = solo.contentEnd() + g->tailFrames;
        if (solo.contentEnd() > 0) w->items.push_back({id, std::move(g), end});
    }
    if (w->items.empty()) return false;
    producer_.autoRunning = true;
    producer_.cancel = std::make_shared<std::atomic<bool>>(false);
    const auto cancel = producer_.cancel;
    const std::string projectId = project_.id;
    jobs_.submitSteps(label, [w, cancel](Job& job) {
        if (job.cancel.load() || cancel->load()) return w->cancelled = true, false;
        Work::Item& it = w->items[w->at];
        if (!w->mix) {
            w->mix = std::make_unique<OfflineMix>(*it.graph, 0, it.end);
            w->meter = std::make_unique<LevelMeter>(it.graph->sampleRate, 2);
            w->read = 0;
        }
        const int n = w->mix->read(w->l.data(), w->r.data());
        const float* ch[2] = {w->l.data(), w->r.data()};
        w->meter->process(ch, n);
        w->read += n;
        job.progress.store((double(w->at) + double(w->read) / double(it.end)) / double(w->items.size()));
        if (n > 0) return true;
        w->out[it.id] = w->meter->finish();
        w->mix.reset();
        it.graph.reset();
        return ++w->at < w->items.size();
    }, [this, w, done, projectId] {
        producer_.autoRunning = false;
        if (w->cancelled || !hasProject_ || project_.id != projectId) return producerHalt();   // ya se ha dicho al pararlo
        done(w->out);
    }, [this](const std::string&) { producer_.autoRunning = false; });
    return true;
}

// Al mismo volumen que las demás, o que otra. Se mide lo que suena de verdad, con sus efectos.
static bool level(App& app, const std::string& arg, std::string& r) {
    std::string ref;
    Strs ids = split(arg, '|');
    if (!ids.empty() && ids[0][0] == '=') ref = ids[0].substr(1), ids[0] = ref;
    std::erase_if(ids, [&](const std::string& id) { return !app.project_.findTrack(id); });
    if (ids.size() < 2 || (!ref.empty() && ids[0] != ref)) return r = "Para igualar hacen falta dos pistas", false;
    const bool ok = app.producerMeasure("Midiendo las pistas", app.project_, ids, [&app, ids, ref](const App::Measured& m) {
        Project& P = app.project_;
        const auto heard = [&](const std::string& id) {   // lo fuerte que suena ahora, con su fader
            const auto it = m.find(id);
            const Track* t = P.findTrack(id);
            return it == m.end() || !t || it->second.integratedLufs < -70 ? -200.0 : it->second.integratedLufs + double(t->volumeDb);
        };
        double target = 0;
        int n = 0;
        for (const std::string& id : ids)
            if (heard(id) > -100 && (ref.empty() || id == ref)) target += heard(id), ++n;
        if (!n) return app.producerSay("No se oye nada en esas pistas: no hay qué igualar.", kYellow);
        target /= n;
        for (const std::string& id : ids)   // nadie puede pasar de +6 dB: si hace falta, bajan todas
            if (heard(id) > -100 && ref.empty()) target = std::min(target, heard(id) - double(P.findTrack(id)->volumeDb) + 6.0);
        Strs lines;
        app.beginEdit("Igualar el volumen");
        for (const std::string& id : ids) {
            Track* t = P.findTrack(id);
            if (heard(id) < -100 || id == ref) continue;
            const float to = std::clamp(float(target - m.at(id).integratedLufs), -60.0f, 6.0f), by = to - t->volumeDb;
            lines.push_back(t->name + ": " + (std::fabs(by) < 0.1f ? std::string("ya estaba bien") : dB(by)));
            t->volumeDb = to;
        }
        app.endEdit();
        app.producerSay(ref.empty() ? "Ya suenan igual de fuerte:" : "Ya suena igual de fuerte que «" + P.findTrack(ref)->name + "»:", kGreen, lines);
    });
    if (!ok) return r = "Esas pistas están vacías", false;
    return r = "Midiendo...", true;
}

// Cuál suena más fuerte: todas las que suenan, de más a menos.
static bool ranking(App& app, std::string& r) {
    Strs ids;
    const bool solo = std::any_of(app.project_.tracks.begin(), app.project_.tracks.end(), [](const Track& t) { return t.solo; });
    for (const Track& t : app.project_.tracks)
        if (!t.clips.empty() && !t.mute && (!solo || t.solo)) ids.push_back(t.id);
    if (!app.producerMeasure("Midiendo las pistas", app.project_, ids, [&app, ids](const App::Measured& m) {
            std::vector<std::pair<double, std::string>> loud;
            for (const std::string& id : ids)
                if (const Track* t = app.project_.findTrack(id); t && m.count(id) && m.at(id).integratedLufs > -70) loud.push_back({m.at(id).integratedLufs + double(t->volumeDb), "«" + t->name + "»"});
            if (loud.empty()) return app.producerSay("No suena ninguna pista.", kYellow);
            std::stable_sort(loud.begin(), loud.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            Strs lines;
            for (size_t i = 0; i < std::min<size_t>(loud.size(), 8); ++i) {
                const std::string v = dB(loud[i].first);
                lines.push_back(loud[i].second + ": " + v.substr(0, v.size() - 3) + " LUFS");
            }
            if (loud.size() > 8) lines.push_back("Y " + std::to_string(loud.size() - 8) + " más, por debajo");
            app.producerSay(loud.size() == 1 ? "Solo suena " + loud[0].second + "." : "La que más fuerte suena es " + loud[0].second + ". De más a menos:", 0, lines);
        }))
        return r = "No suena ninguna pista", false;
    return r = "Midiendo...", true;
}

// Lo que se contesta con una medida suelta: en qué tono está, a qué tempo va, a cuánto suena una pista. La canción entera la escucha producerListen.
static bool listen(App& app, const std::string& topic, std::string& r) {
    if (topic == "pistas") return ranking(app, r);
    const Track* t = topic == "pista" ? app.project_.findTrack(app.selectedTrack_) : nullptr;
    if (topic == "tono" || topic == "tempo") {
        struct Work {
            std::shared_ptr<RenderGraph> graph;
            std::unique_ptr<OfflineMix> mix;
            std::vector<float> l = std::vector<float>(OfflineMix::kBlock), r = l, mono;
            int64_t end = 0;
            analysis::TempoResult tempo;
            analysis::MixKey key;
            bool measured = false, cancelled = false;
        };
        const auto w = std::make_shared<Work>();
        TrackSlots tmp;
        const int rate = app.project_.sampleRate;
        w->end = std::min(app.project_.contentEnd(), int64_t(180) * rate);
        if (w->end <= 0) return r = "La canción está vacía", false;
        w->graph = buildRenderGraph(app.project_, app.pool_, tmp);
        w->mix = std::make_unique<OfflineMix>(*w->graph, 0, w->end);
        auto& P = app.producer_;
        P.autoRunning = true;
        P.cancel = std::make_shared<std::atomic<bool>>(false);
        app.jobs_.submitSteps("Escuchando la canción", [w, rate, cancel = P.cancel](Job& job) {
            if (job.cancel.load() || cancel->load()) return w->cancelled = true, false;
            const int64_t n = int64_t(w->mono.size());
            if (const int got = w->mix ? w->mix->read(w->l.data(), w->r.data()) : 0; got > 0) {
                for (int i = 0; i < got; ++i) w->mono.push_back(0.5f * (w->l[size_t(i)] + w->r[size_t(i)]));
                job.progress.store(0.7 * double(n) / double(w->end));
                return true;
            }
            w->mix.reset();
            if (!w->measured) return w->tempo = analysis::detectTempo(w->mono.data(), n, rate), job.progress.store(0.85), w->measured = true;
            w->key = analysis::detectMixKey(w->mono.data(), n, rate, &w->tempo);
            return false;
        }, [&app, w] {
            app.producer_.autoRunning = false;
            if (w->cancelled) return;
            std::string text = "No oigo claro en qué tono está.";
            int k = 0;
            pitch::Scale scale = pitch::Scale::Major;
            if (w->key.ok && w->key.confidence > 0.25f && pitch::parseKey(analysis::projectKeyName(w->key.key, w->key.minor), k, scale)) text = "Suena en " + pitch::keyName(k, scale) + ".";
            if (w->tempo.ok && w->tempo.confidence > 0.25f) text += " Va a " + std::to_string(int(std::lround(w->tempo.bpm))) + " BPM.";
            app.producerSay(text, 0);
        }, [&app](const std::string&) { app.producer_.autoRunning = false; });
        return r = "Escuchando...", true;
    }
    if (!t) return r = "Elige antes una pista", false;
    const std::string id = t->id;
    const bool ok = app.producerMeasure("Escuchando «" + t->name + "»", app.project_, {id}, [&app, id](const App::Measured& m) {
        const LevelReport& x = m.at(id);
        const Track* const tr = app.project_.findTrack(id);
        if (!tr) return;
        const std::string lufs = dB(x.integratedLufs + double(tr->volumeDb));
        app.producerSay(x.silent ? "«" + tr->name + "» no suena: está en silencio." : "«" + tr->name + "» suena a " + lufs.substr(0, lufs.size() - 3) + " LUFS.", 0);
    });
    if (!ok) return r = "«" + t->name + "» está vacía", false;
    return r = "Escuchando...", true;
}

// Qué pista suena más fuerte: se miden las que se oyen, con sus efectos, su fader y el de su bus. La canción entera se haría esperar: de cada una, un trozo
// del estribillo, o desde donde empieza a sonar. Entre todas, unos cuatro minutos de música.
static bool loudest(App& app, std::string& r) {
    const bool solo = std::any_of(app.project_.tracks.begin(), app.project_.tracks.end(), [](const Track& t) { return t.solo; });
    Strs ids;
    for (const Track& t : app.project_.tracks)
        if (!t.mute && (t.solo || !solo) && !t.clips.empty()) ids.push_back(t.id);
    Project p = app.project_;
    const int64_t each = p.sampleRate * std::clamp<int64_t>(240 / std::max<int64_t>(int64_t(ids.size()), 1), 20, 60), end = p.contentEnd();
    const auto parts = sections::list(p);
    bool part = false;
    for (const std::string& id : ids) {
        Track& t = *p.findTrack(id);
        std::erase_if(t.clips, [](const Clip& c) { return c.muted; });
        if (t.clips.empty()) continue;
        const auto by = [](const Clip& a, const Clip& b) { return a.start < b.start; };
        const int64_t first = std::min_element(t.clips.begin(), t.clips.end(), by)->start;
        int64_t from = first;
        for (const sections::Block& b : parts)
            if (from == first && (b.name.rfind("Estribillo", 0) == 0 || b.name.rfind("Coro", 0) == 0) && std::any_of(t.clips.begin(), t.clips.end(), [&](const Clip& c) { return c.start < b.from + each / 4 && c.end() > b.from + each / 2; })) from = b.from;
        part = part || from > first || end - from > each;
        Strs all;
        for (const Clip& c : t.clips) all.push_back(c.id);
        for (const std::string& c : all) edit::splitClip(p, c, from + each), edit::splitClip(p, c, from);
        std::erase_if(t.clips, [&](const Clip& c) { return c.start < from || c.start >= from + each; });
        for (Clip& c : t.clips) c.start -= from;
    }
    const bool ok = !ids.empty() && app.producerMeasure("Midiendo las pistas", p, ids, [&app, part](const App::Measured& m) {
        std::vector<std::pair<double, std::string>> v;
        for (const auto& [id, x] : m) {
            const Track* const t = app.project_.findTrack(id);
            if (!t || x.silent || x.integratedLufs <= -70) continue;
            double at = x.integratedLufs + double(t->volumeDb);
            const Bus* b = app.project_.findBus(t->outputBus);
            for (int deep = 0; b && deep < 8; ++deep, b = app.project_.findBus(b->outputBus)) at += b->mute ? -200.0 : double(b->volumeDb);   // y el volumen de los buses por los que pasa
            if (at > -70) v.push_back({at, t->name});
        }
        if (v.empty()) return app.producerSay("No suena ninguna pista.", kYellow);
        std::sort(v.rbegin(), v.rend());
        Strs lines;
        for (const auto& [lufs, name] : v) lines.push_back(name + ": " + dB(lufs).substr(0, dB(lufs).size() - 3) + " LUFS");
        app.producerSay("La que más suena es «" + v[0].second + "»." + (v.size() > 1 ? " La que menos, «" + v.back().second + "»." : "") + (part ? " He medido un trozo de cada una." : ""), 0, lines);
    });
    return r = ok ? "Midiendo..." : "No hay ninguna pista que suene", ok;
}

void App::producerCommands() {
    const auto needProject = [this](std::string& r) { return hasProject_ || (r = "No hay ninguna canción abierta", false); };
    const auto needTrack = [this, needProject](std::string& r) { return needProject(r) && (project_.findTrack(selectedTrack_) || (r = "Elige antes una pista", false)); };
    // Un arreglo en un paso de deshacer; si no se puede, no queda ninguno.
    const auto apply = [this](const std::string& label, std::string& r, const std::function<moves::Result()>& f) {
        beginEdit(label);
        const moves::Result x = f();
        r = x.text;
        if (x.ok) endEdit();
        else if (editGroup_ == 0) history_.cancelLast(project_);
        return x.ok;
    };
    using Do = std::function<moves::Result(const std::string& track, const std::string& arg)>;
    const auto onTrack = [=, this](const char* name, const char* label, const char* hint, const char* step, Do f) {
        commands_.push_back({name, label, hint, [=, this](const std::string& a, std::string& r) { return needTrack(r) && apply(step, r, [&] { return f(selectedTrack_, a); }); }});
    };
    const auto onProject = [=, this](const char* name, const char* label, const char* hint, const char* step, std::function<moves::Result(const std::string&)> f) {
        commands_.push_back({name, label, hint, [=](const std::string& a, std::string& r) { return needProject(r) && apply(step, r, [&] { return f(a); }); }});
    };
    const auto say = [](bool ok, const std::string& text) { return moves::Result{ok, text}; };

    // ---- Efectos y color ----
    onTrack("fx.remove", "Quitar un efecto de la pista", "eq|compressor|deesser|gate|reverb|delay|saturation|limiter|tune|todos", "Quitar efecto", [this](auto& id, auto& a) { return moves::removeFx(project_, id, a.empty() ? "todos" : a); });
    onTrack("fx.bypass", "Apagar o encender un efecto de la pista, sin quitarlo", "reverb on|off", "Apagar efecto", [this](auto& id, auto& a) {
        const Strs w = split(a, ' ');
        return moves::bypassFx(project_, id, w.empty() ? "todos" : w[0], w.size() < 2 || w[1] != "off");
    });
    onTrack("fx.nudge", "Más o menos de un efecto que ya tiene la pista", "reverb 1|-1", "Ajustar efecto", [=, this](auto& id, auto& a) {
        const Strs w = split(a, ' ');
        double n = 0;
        return w.size() == 2 && number(w[1], n) ? moves::nudgeFx(project_, id, w[0], std::clamp(n, -6.0, 6.0)) : say(false, "Escribe el efecto y cuánto: «reverb 1», «delay -1»");
    });
    onTrack("fx.set", "Cambiar un ajuste de un efecto de la pista", "tune speed 0", "Ajustar efecto", [=, this](auto& id, auto& a) {
        const Strs w = split(a, ' ');
        double n = 0;
        if (w.size() != 3 || !number(w[2], n)) return say(false, "Escribe el efecto, el ajuste y el valor: «tune speed 0»");
        moves::Result r = moves::setFx(project_, id, w[0], w[1], float(n));
        // Un autotune en otro tono que la canción lleva la voz a notas que no son, y más cuanto más se note: se pone en el suyo.
        if (r.ok && w[0] == "tune" && w[1] == "speed")
            if (Track* const t = project_.findTrack(id))
                for (Effect& e : t->inserts)
                    if (e.type == FxType::Tune && int(e.params[fxp::TuneScale]) != int(pitch::Scale::Chromatic)) {
                        Effect right = e;
                        if (moves::tuneToSong(project_, right) && right.params != e.params) e = right, r.text += " Estaba en otro tono: lo he puesto en el de la canción.";
                    }
        return r;
    });
    onTrack("fx.copy", "Poner en la pista los efectos de otra", "pista", "Copiar efectos", [=, this](auto& id, auto& a) {
        for (const Track& t : project_.tracks)
            if (t.id == a || t.name == a) return moves::copyFx(project_, std::string(t.id), id);
        return say(false, "No hay ninguna pista «" + a + "»");
    });
    const char* const colors = "brillo|agudos|presencia|dureza|medios|caja|barro|cuerpo|graves|pegada|telefono|agua|normal + dB";
    const auto shaped = [this, say](const std::string& id, const std::string& a) {
        const Strs w = split(a, ' ');
        double db = 0;
        const bool filter = !w.empty() && (w[0] == "telefono" || w[0] == "agua" || w[0] == "normal");
        if (w.empty() || (!filter && (w.size() < 2 || !number(w[1], db) || db == 0))) return say(false, "Escribe la cualidad y los dB: «brillo 2», «graves -3»");
        return moves::shape(project_, id, w[0], std::clamp(db, -12.0, 12.0));
    };
    onTrack("tone.shape", "Dar o quitar brillo, cuerpo, graves... a la pista", colors, "Color del sonido", shaped);
    onProject("tone.master", "Dar o quitar brillo, cuerpo, graves... a toda la mezcla", colors, "Color de la mezcla", [shaped](auto& a) { return shaped({}, a); });
    onTrack("track.tune_key", "Poner el autotune de la pista en el tono de la canción", "", "Tono del autotune", [=, this](auto& id, auto&) {
        int key = 0;
        pitch::Scale scale = pitch::Scale::Minor;
        if (!pitch::parseKey(project_.key, key, scale)) return say(false, "La canción no tiene puesto el tono");
        int n = 0;
        for (Effect& e : project_.findTrack(id)->inserts)
            if (e.type == FxType::Tune) e.params[fxp::TuneKey] = float(key), e.params[fxp::TuneScale] = float(int(scale)), ++n;
        return say(n > 0, n ? "Autotune en " + pitch::keyName(key, scale) : "La pista no tiene autotune");
    });
    onTrack("track.repair", "Limpiar lo grabado en la pista: ruido de fondo, clics o golpes rotos", "ruido|clics|picos", "Limpiar lo grabado", [=, this](auto& id, auto& a) {
        bool ClipRestore::*const what = a == "ruido" ? &ClipRestore::noise : a == "clics" ? &ClipRestore::clicks : a == "picos" ? &ClipRestore::declip : nullptr;
        if (!what) return say(false, "Escribe qué quitar: ruido, clics o picos");
        const Track t = *project_.findTrack(id);
        int n = 0;
        std::string lost;   // sin su audio no hay nada que limpiar
        for (const Clip& c : t.clips) {
            if (c.mediaId.empty() || !c.tune.empty()) continue;
            const auto m = pool_.get(c.restore.empty() ? edit::stretchSource(c) : c.restore.sourceMediaId);
            if (!m || (m->missing && !m->buffer)) {
                lost = c.name;
                continue;
            }
            ClipRestore d = c.restore;
            d.*what = true;
            restoreSet(c.id, d);
            ++n;
        }
        if (!lost.empty()) toast("«" + lost + "» no se puede limpiar: no se encuentra su audio.", kYellow, 8);
        return say(n > 0, n ? "Limpiando «" + t.name + "»" : !lost.empty() ? "No encuentro el audio de «" + t.name + "»" : "No hay nada que limpiar en «" + t.name + "»: es de un instrumento, o ya está afinada nota a nota");
    });
    onTrack("track.sidechain", "Que la pista (u otras) baje cada vez que suene otra", "Bombo [id|id]", "Apartar una pista de otra", [=, this](auto& id, auto& a) {
        for (const Track& t : project_.tracks) {
            if (a.rfind(t.id, 0) != 0 && t.name != a) continue;
            const std::string source = t.id;
            const Strs who = a.size() > source.size() && a.rfind(source, 0) == 0 ? split(a.substr(source.size() + 1), '|') : Strs{id};
            moves::Result r = say(false, "Faltan las pistas");
            for (const std::string& x : who)
                if (r = moves::duck(project_, x, source); !r.ok) return r;
            return r;
        }
        return say(false, "No hay ninguna pista «" + a + "»");
    });
    onProject("track.nudge_volume", "Subir o bajar varias pistas a la vez", "-2 id|id", "Volumen", [=, this](auto& a) {
        double db = 0;
        std::string rest;
        if (!numberFirst(a, db, rest)) return say(false, "Escribe los dB y las pistas");
        int n = 0;
        for (const std::string& id : split(rest, '|'))
            if (Track* t = project_.findTrack(id)) t->volumeDb = std::clamp(t->volumeDb + float(db), -60.0f, 6.0f), ++n;
        return say(n > 0, n ? dB(db) + " en " + std::to_string(n) + (n == 1 ? " pista" : " pistas") : "No están esas pistas");
    });
    onTrack("track.instrument", "Cambiar el instrumento de la pista", "guitarra, piano, 808...", "Cambiar instrumento", [this](auto& id, auto& a) { return moves::setInstrument(project_, id, a); });

    // ---- Clips ----
    commands_.push_back({"track.select_clips", "Elegir todos los clips de la pista, o de varias", "[id|id]", [=, this](const std::string& a, std::string& r) {
        if (a.empty() ? !needTrack(r) : !needProject(r)) return false;
        Strs ids;
        for (const std::string& id : a.empty() ? Strs{selectedTrack_} : split(a, '|'))
            if (const Track* t = project_.findTrack(id))
                for (const Clip& c : t->clips) ids.push_back(c.id);
        if (ids.empty()) return r = "Ahí no hay nada", false;
        setClipSelection(ids);
        return r = std::to_string(ids.size()) + (ids.size() == 1 ? " clip elegido" : " clips elegidos"), true;
    }});
    onProject("clip.move", "Mover en el tiempo los clips elegidos: cuánto, o a qué segundo", "30 ms | -1 tiempos | 2 compases | a 40 s", "Mover clips", [=, this](auto& a) {
        double n = 0;
        std::string unit;
        const bool to = a.rfind("a ", 0) == 0;
        if (!numberFirst(to ? a.substr(2) : a, n, unit) || (n == 0 && !to)) return say(false, "Escribe cuánto: «30 ms», «-1 tiempos», «2 compases», «a 40 s»");
        const double one = unit == "compases" ? project_.samplesPerBar() : unit == "tiempos" ? project_.samplesPerBeat() : unit == "s" ? project_.sampleRate : project_.sampleRate / 1000.0;
        const Strs ids = selectedClipIds();
        int64_t by = int64_t(std::llround(n * one)), first = INT64_MAX;
        for (const std::string& id : ids) first = std::min(first, project_.findClip(id)->start);
        if (to && !ids.empty()) by -= first;
        if (by == 0) return say(false, "Ya está ahí");
        if (!edit::moveClips(project_, ids, by)) return say(false, "No se puede mover más: ya está al principio, o no hay clips elegidos");
        return say(true, by < 0 ? "Adelantado" : "Retrasado");
    });
    onTrack("track.fill", "Repetir la pista hasta el final de la canción", "", "Repetir hasta el final", [this](auto& id, auto&) { return moves::fill(project_, id); });

    // ---- Tempo y tono de la canción entera ----
    commands_.push_back({"project.speed", "Que la canción entera vaya más rápida o más lenta, sin cambiar el tono", "bpm", [=, this](const std::string& a, std::string& r) {
        double v = 0;
        if (!needProject(r)) return false;
        if (!number(a, v) || v < 40 || v > 300) return r = "Indica un tempo entre 40 y 300", false;
        const double was = project_.bpm;
        setTempo(v, 2);
        return r = "De " + std::to_string(int(std::lround(was))) + " a " + std::to_string(int(std::lround(v))) + " BPM", project_.bpm != was;
    }});
    commands_.push_back({"project.transpose", "Subir o bajar el tono de toda la canción, menos la batería", "semitonos", [=, this](const std::string& a, std::string& r) {
        double v = 0;
        if (!needProject(r)) return false;
        if (!number(a, v) || std::lround(v) == 0 || std::fabs(v) > 12) return r = "Indica de -12 a 12 semitonos", false;
        const int n = int(std::lround(v));
        if (song::Song s; song::currentSong(project_, s)) {   // una canción desde la letra se mueve entera, con su receta: si no, su melodía parecería cambiada a mano
            const int key = ((s.key + n) % 12 + 12) % 12;
            beginEdit("Tono de la canción");
            const bool ok = song::rekey(project_, pool_, {n, key, s.scale == pitch::Scale::Major, false, true}, {n, false});
            endEdit();
            return r = !ok ? "No se ha podido cambiar el tono" : (n > 0 ? "Subida " : "Bajada ") + std::to_string(std::abs(n)) + (std::abs(n) == 1 ? " semitono" : " semitonos"), ok;
        }
        const Strs was = selectedClipIds();
        Strs ids;
        for (const Track& t : project_.tracks)
            if (!noTone(t))
                for (const Clip& c : t.clips) ids.push_back(c.id);
        if (ids.empty()) return r = "No hay nada que cambiar de tono", false;
        const bool same = beat::hasAi(project_) && !beat::aiOld(project_);   // el audio de la IA se mueve con lo demás: sigue siendo la de ahora
        beginEdit("Tono de la canción");
        ++editGroup_;
        setClipSelection(ids);
        clips::change(*this, "Tono", [n](auto& s, bool) { s.semitones += n; });
        setClipSelection(was);
        --editGroup_;
        int k = 0;
        pitch::Scale scale = pitch::Scale::Major;
        const auto turn = [n](int key) { return ((key + n) % 12 + 12) % 12; };
        if (pitch::parseKey(project_.key, k, scale)) project_.key = analysis::projectKeyName(turn(k), scale != pitch::Scale::Major);
        for (Track& t : project_.tracks)   // el autotune sigue a la canción
            for (Effect& e : t.inserts)
                if (e.type == FxType::Tune) e.params[fxp::TuneKey] = float(turn(int(std::lround(e.params[fxp::TuneKey]))));
        if (beat::BeatRequest q; beat::currentRequest(project_, q) && q.key >= 0) project_.beat.recipe = beat::requestToText(beat::inKey(q, turn(q.key)));
        if (same) beat::aiMoved(project_, n);
        endEdit();
        return r = (n > 0 ? "Subida " : "Bajada ") + std::to_string(std::abs(n)) + (std::abs(n) == 1 ? " semitono" : " semitonos"), true;
    }});

    // ---- Las partes de la canción ----
    const auto part = [=, this](const char* name, const char* label, std::function<bool(const sections::Block&, std::string&)> f) {
        commands_.push_back({name, label, "Estribillo", [=, this](const std::string& a, std::string& r) {
            if (!needProject(r)) return false;
            const auto v = partsOf(*this, a, r);
            return !v.empty() && f(v[0], r);
        }});
    };
    part("section.go", "Ir a una parte de la canción", [this](const sections::Block& b, std::string& r) { return seek(b.from), r = b.name, true; });
    part("section.loop", "Repetir en bucle una parte de la canción", [this](const sections::Block& b, std::string& r) {
        beginEdit("Bucle: " + b.name);
        project_.loopStart = b.from, project_.loopEnd = b.to, project_.loopEnabled = true;
        endEdit();
        if (engine_.position() < b.from || engine_.position() >= b.to) seek(b.from);
        return r = b.name + " en bucle", true;
    });
    const auto copy = [this](const sections::Block& b, int64_t at, std::string& r) {
        beginEdit("Repetir: " + b.name);
        const Strs ids = edit::duplicateTime(project_, b.from, b.to, at);
        setClipSelection(ids);
        endEdit();
        return r = b.name + " repetida", true;
    };
    part("section.repeat", "Repetir una parte de la canción a continuación", [copy](const sections::Block& b, std::string& r) { return copy(b, b.to, r); });
    part("section.copy", "Repetir una parte de la canción al final", [copy, this](const sections::Block& b, std::string& r) { return copy(b, std::max(b.to, project_.contentEnd()), r); });
    part("section.delete", "Quitar una parte de la canción y juntar lo demás", [this](const sections::Block& b, std::string& r) {
        beginEdit("Quitar: " + b.name);
        r = sections::remove(project_, b);
        endEdit();
        return true;
    });
    part("section.halve", "Dejar una parte de la canción en la mitad", [this](const sections::Block& b, std::string& r) {
        const double bar = project_.samplesPerBar(), bars = std::round(double(b.to - b.from) / bar);
        if (bars < 2) return r = b.name + " ya es muy corta", false;
        beginEdit("Acortar: " + b.name);
        edit::deleteTime(project_, b.from + int64_t(std::llround(std::ceil(bars / 2) * bar)), b.to);
        endEdit();
        return r = b.name + " a la mitad", true;
    });
    // "2 Estribillo|Estribillo 2": en la pista elegida, o en todas las que suenan ahí.
    const auto gains = [=, this](const std::string& id, const std::string& a) {
        double db = 0;
        std::string names, error;
        if (!numberFirst(a, db, names)) return say(false, "Escribe los dB y la parte: «2 Estribillo»");
        const auto v = partsOf(*this, names, error);
        return v.empty() ? say(false, error) : moves::gain(project_, id, spans(v), std::clamp(db, -60.0, 12.0));
    };
    onTrack("section.gain", "Subir o bajar la pista en una parte de la canción", "2 Estribillo", "Volumen por partes", gains);
    onTrack("section.restore", "Que la pista vuelva a sonar en las partes en las que se calló (sin parte: en todas)", "Verso|Verso 2", "Volver a oírla en esa parte", [=, this](auto& id, auto& a) {
        std::string error;
        std::vector<moves::Span> where;
        if (a.empty()) where = spans(sections::list(project_));
        else where = spans(partsOf(*this, a, error));
        if (where.empty() && a.empty()) where.push_back({0, project_.contentEnd()});
        if (where.empty()) return say(false, error);
        if (Track* const t = project_.findTrack(id); t && t->mute) t->mute = false;
        const moves::Result m = moves::restore(project_, id, where);
        return say(true, m.ok ? "Vuelve a sonar" : "Ya sonaba ahí");
    });
    onProject("section.gain_all", "Subir o bajar una parte entera de la canción", "2 Estribillo", "Volumen por partes", [gains](auto& a) { return gains({}, a); });
    onProject("section.solo", "Que en una parte de la canción suenen solo unas pistas", "id|id Puente", "Una parte con menos pistas", [=, this](auto& a) {
        const size_t sp = a.find(' ');
        const Strs keep = split(a.substr(0, sp), '|');
        std::string error;
        const auto v = sp == std::string::npos ? std::vector<sections::Block>() : partsOf(*this, a.substr(sp + 1), error);
        if (v.empty()) return say(false, error.empty() ? "Escribe las pistas y la parte" : error);
        int n = 0;
        for (const Track& t : project_.tracks)
            if (std::find(keep.begin(), keep.end(), t.id) == keep.end()) n += moves::gain(project_, std::string(t.id), spans(v), -60).ok;
        return n ? say(true, "Las demás callan en " + v[0].name) : say(false, "Ahí ya no suena nada más");
    });
    const auto gap = [=, this](const std::string& id, const std::string& a) {   // un tiempo de silencio justo antes
        std::string error;
        std::vector<moves::Span> v = spans(partsOf(*this, a, error));
        for (moves::Span& s : v) s = {std::max<int64_t>(0, s.from - int64_t(project_.samplesPerBeat())), s.from};
        return v.empty() ? say(false, error) : moves::gain(project_, id, v, -60);
    };
    onTrack("section.drop", "Callar la pista un tiempo antes de una parte", "Estribillo", "Silencio antes de una parte", gap);
    onProject("section.drop_all", "Un tiempo de silencio antes de una parte", "Estribillo", "Silencio antes de una parte", [gap](auto& a) { return gap({}, a); });
    onProject("section.ramp", "Que una parte entre más baja y vaya subiendo", "-12 0 Verso", "Subida por partes", [=, this](auto& a) {
        double from = 0, to = 0;
        std::string rest, names, error;
        if (!numberFirst(a, from, rest) || !numberFirst(rest, to, names)) return say(false, "Escribe de cuánto a cuánto y la parte: «-12 0 Verso»");
        const auto v = partsOf(*this, names, error);
        return v.empty() ? say(false, error) : moves::ramp(project_, {}, spans(v)[0], std::clamp(from, -40.0, 6.0), std::clamp(to, -40.0, 6.0));
    });

    // ---- Cómo empieza y acaba ----
    const auto seconds = [](const std::string& a, double def) {
        double v = 0;
        return number(a, v) ? std::clamp(v, 0.2, 60.0) : def;
    };
    onProject("song.fade_in", "Que la canción entre poco a poco (por defecto 3)", "segundos", "Entrada poco a poco", [=, this](auto& a) { return moves::fadeIn(project_, seconds(a, 3)); });
    onProject("song.fade_out", "Que la canción se vaya apagando al final (por defecto 6)", "segundos", "Final poco a poco", [=, this](auto& a) { return moves::fadeOut(project_, seconds(a, 6)); });
    onProject("song.trim_start", "Quitar el silencio del principio de la canción", "", "Quitar silencio del principio", [this](auto&) { return moves::trimStart(project_, pool_); });
    onProject("song.trim_end", "Quitar el silencio del final de la canción", "", "Quitar silencio del final", [this](auto&) { return moves::trimEnd(project_, pool_); });

    onProject("song.cut", "Quitar un trozo de la canción, en todas las pistas, y juntar lo demás", "segundos segundos|fin", "Quitar un trozo", [=, this](auto& a) {
        double from = 0, to = 0;
        std::string rest;
        const bool tail = numberFirst(a, from, rest) && rest == "fin";
        if (!tail && (!number(rest, to) || to <= from)) return say(false, "Escribe desde qué segundo y hasta cuál: «60 80», o «150 fin»");
        const int64_t s = int64_t(std::llround(from * project_.sampleRate)), e = tail ? project_.contentEnd() : int64_t(std::llround(to * project_.sampleRate));
        if (s >= project_.contentEnd() || !edit::deleteTime(project_, s, e)) return say(false, "Ahí no hay nada que quitar");
        return say(true, "Quitado");
    });

    // ---- La canción hecha desde la letra ----
    const auto sung = [this](const char* name, const char* label, const char* hint, std::function<bool(const std::string&, std::string&)> f) {
        commands_.push_back({name, label, hint, [this, f](const std::string& a, std::string& r) {
            if (!hasProject_ || project_.song.empty()) return r = "Esta canción no está hecha desde una letra", false;
            songui::prepare(*this, producer_.stepping);
            return f(a, r);
        }});
    };
    const auto again = [this](bool melody) {
        return [this, melody](const std::string& a, std::string& r) {
            const Strs lines = song::findLines(sg_->now.song, a);
            if (lines.empty()) return r = "No encuentro eso en la letra: " + a, false;
            if (const std::string why = songui::blocked(*this); !melody && !why.empty()) return r = why, false;
            for (const std::string& id : lines) songui::again(*this, id, melody);
            return r = (melody ? "Buscando otra melodía" : "Cantando otra vez") + std::string(": ") + a, true;
        };
    };
    sung("song.again", "Cantar otra vez unos versos: otra toma", "Verso 2 | Verso 2, línea 3", again(false));
    sung("song.melody", "Otra melodía para unos versos", "Estribillo | Verso 1, línea 2", again(true));
    sung("song.rewrite", "Cambiar la letra de unos versos", "Verso 2 (y debajo, la letra nueva)", [this](const std::string& a, std::string& r) {
        const size_t line = a.find('\n');
        const std::string where = a.substr(0, line), text = line == std::string::npos ? std::string() : a.substr(line + 1);
        const std::string next = text.empty() ? std::string() : song::lyricsWith(sg_->now.song, where, text);
        if (next.empty()) return r = text.empty() ? "Falta la letra nueva" : "No encuentro eso en la letra: " + where, false;
        songui::changeLyrics(*this, next);
        return r = "Letra cambiada: " + where, true;
    });

    commands_.push_back({"project.untitled", "Empezar una canción nueva, sin nombre todavía", "", [this](const std::string&, std::string& r) {
        if (!hasProject_) newUntitledProject();
        return r = "Canción nueva", hasProject_;
    }});

    commands_.push_back({"project.save_as", "Guardar como: la canción con otro nombre (la de antes se queda)", "nombre, opcional", [=, this](const std::string& a, std::string& r) {
        if (!needProject(r)) return false;
        if (a.empty()) return producer_.stepping ? (r = "Falta el nombre", false) : (askSaveAs(), true);
        if (!saveProjectAs(settings_.projectsDir, a)) return r = "No se ha podido guardar", false;
        return r = "Guardada como «" + a + "»", true;
    }});

    // ---- Medir y escuchar ----
    commands_.push_back({"producer.level", "Poner varias pistas igual de fuertes, midiéndolas", "id|id", [=, this](const std::string& a, std::string& r) { return needProject(r) && level(*this, a, r); }});
    commands_.push_back({"producer.listen", "Escuchar la canción y decir qué está bien y qué no", "todo|voz|volumen|recortes|movil|tono|tempo|pista|pistas", [=, this](const std::string& a, std::string& r) {
        if (!needProject(r)) return false;
        if (!producer_.stepping) {   // desde el buscador: como si se le pidiera en la conversación, que es donde contesta
            if (producer_.running || producer_.thinking) return r = "El asistente todavía está con otra cosa", false;
            showProducer_ = true;
            producerDrop();
            producerPropose({{{"producer.listen", a.empty() ? "todo" : a, "Escuchar la canción"}}, {}, {}}, "", "", {}, false, true);
            return r = "Escuchando...", true;
        }
        const Track* const t = a == "pista" ? project_.findTrack(selectedTrack_) : nullptr;
        const bool voice = t && isVocalRole(ear::roleOf(*t)) && !t->isInstrument();
        if (a == "tono" || a == "tempo" || a == "pistas" || (a == "pista" && !voice)) return listen(*this, a, r);
        r = "Escuchando...";
        return producerListen(voice ? "voz" : a.empty() ? "todo" : a, r);
    }});

    // ---- El aspecto ----
    const auto named = [](const char* name, const char* label, const char* hint, std::vector<std::pair<const char*, const char*>> keys, std::function<void(const std::string&)> put) {
        return Command{name, label, hint, [keys = std::move(keys), put = std::move(put), hint](const std::string& a, std::string& r) {
            const std::string want = producerNormalize(a);
            for (const auto& [word, key] : keys)
                if (want == word) return put(key), r = std::string("Puesto: ") + word, true;
            return r = std::string("Elige uno: ") + hint, false;
        }};
    };
    commands_.push_back(named("view.theme", "Cambiar el tema: oscuro, claro o de alto contraste", "oscuro|claro|carbon|violeta|oceano|contraste",
                              {{"oscuro", "midnight"}, {"claro", "light"}, {"carbon", "carbon"}, {"violeta", "violet"}, {"oceano", "ocean"}, {"contraste", "contrast"}}, [this](const std::string& k) { settings_.theme = k, styleRebuild_ = true; }));
    commands_.push_back(named("view.accent", "Cambiar el color de los botones", "violeta|cian|azul|verde|rosa|ambar|tema",
                              {{"violeta", "violet"}, {"cian", "cyan"}, {"azul", "blue"}, {"verde", "green"}, {"rosa", "pink"}, {"ambar", "amber"}, {"tema", ""}}, [this](const std::string& k) { settings_.accent = k, styleRebuild_ = true; }));
    commands_.push_back({"view.size", "Hacer más grandes o más pequeñas las letras y los botones", "+|-", [this](const std::string& a, std::string& r) {
        static constexpr float sizes[] = {0.85f, 1.0f, 1.15f, 1.25f, 1.5f, 1.75f, 2.0f};
        float to = settings_.uiScale;
        if (a == "-") {
            for (const float x : sizes)
                if (x < settings_.uiScale - 0.01f) to = x;
        } else {
            for (size_t i = std::size(sizes); i-- > 0;)
                if (sizes[i] > settings_.uiScale + 0.01f) to = sizes[i];
        }
        if (to == settings_.uiScale) return r = a == "-" ? "Más pequeño ya no se leería" : "Más grande ya no cabría", false;
        settings_.uiScale = to, fontRebuild_ = true;
        return r = "Tamaño: " + std::to_string(int(to * 100 + 0.5f)) + " %", true;
    }});

    // ---- Ventanas que no tenían orden ----
    const auto window = [this](const char* name, const char* label, bool App::*shown) {
        commands_.push_back({name, label, "", [this, shown, label](const std::string&, std::string& r) { return openWindow(&(this->*shown)), r = label, true; }});
    };
    window("view.playlist", "Mostrar la Playlist: la lista de pistas", &App::showPlaylist_);
    window("view.mixer", "Mostrar el mezclador", &App::showMixer_);
    window("view.inspector", "Mostrar el Inspector", &App::showInspector_);
    window("view.browser", "Mostrar el navegador de archivos", &App::showBrowser_);
    window("view.history", "Mostrar el historial y las revisiones", &App::showHistory_);

    // ---- Un trozo de la canción por su tiempo ----
    // "80 81 s id|id": de dónde a dónde, en segundos o en compases, y qué pistas. "fin": hasta el final. Sin pistas: todas.
    struct Stretch {
        moves::Span at;
        Strs ids;
    };
    const auto stretch = [this](const std::string& a, Stretch& out) {
        const Strs w = split(a, ' ');
        double from = 0, to = 0;
        if (w.size() < 2 || !number(w[0], from) || (w[1] != "fin" && !number(w[1], to))) return false;
        const double one = w.size() > 2 && w[2] == "compases" ? project_.samplesPerBar() : project_.sampleRate;
        out.at = {int64_t(std::llround(from * one)) + (from < 0 ? project_.contentEnd() : 0), w[1] == "fin" ? project_.contentEnd() : int64_t(std::llround(to * one))};   // negativo: contando desde el final
        if (w.size() > 3) out.ids = split(w[3], '|');
        out.at.from = std::max<int64_t>(out.at.from, 0);
        return out.at.to > out.at.from;
    };
    onProject("time.gain", "Subir, bajar o callar unas pistas en un trozo de la canción", "-60 80 81 s [id|id]", "Volumen de un trozo", [=, this](auto& a) {
        double db = 0;
        std::string rest;
        Stretch s;
        if (!numberFirst(a, db, rest) || !stretch(rest, s)) return say(false, "Escribe los dB, desde qué segundo y hasta cuál: «-3 60 80 s», o «-60 120 fin s»");
        moves::Result r = say(false, "Esas pistas ya no están");
        bool any = false;
        for (const std::string& id : s.ids.empty() ? Strs{""} : s.ids)
            if (id.empty() || project_.findTrack(id)) r = moves::gain(project_, id, {s.at}, std::clamp(db, -60.0, 12.0)), any = any || r.ok;
        return any ? say(true, db <= -40 ? "En silencio en ese trozo" : dB(db) + " en ese trozo") : r;
    });
    onProject("time.erase", "Borrar lo que hay en unas pistas entre dos momentos, sin mover lo demás", "45 fin s id|id", "Borrar un trozo", [=, this](auto& a) {
        Stretch s;
        if (!stretch(a, s) || s.ids.empty()) return say(false, "Escribe desde qué segundo, hasta cuál y en qué pista");
        const int64_t soft = project_.sampleRate / 100;   // 10 ms, para que el corte no suene
        int n = 0;
        for (const std::string& id : s.ids) {
            Strs inside;
            if (const Track* const t = project_.findTrack(id))
                for (const Clip& c : t->clips)
                    if (c.end() > s.at.from && c.start < s.at.to) inside.push_back(c.id);
            for (const std::string& c : inside) {
                const std::string after = edit::splitClip(project_, c, s.at.to), cut = edit::splitClip(project_, c, s.at.from);
                if (Clip* const k = project_.findClip(after); k && !k->midi) k->fadeIn = std::min(soft, k->length);
                if (Clip* const k = cut.empty() ? nullptr : project_.findClip(c); k && !k->midi) k->fadeOut = std::min(soft, k->length);
                n += edit::removeClip(project_, cut.empty() ? c : cut);
            }
        }
        return say(n > 0, n ? "Borrado" : "Ahí no hay nada que borrar");
    });
    onProject("time.cut", "Quitar un trozo de la canción en todas las pistas y juntar lo demás, por compases o por segundos", "0 8 compases", "Quitar un trozo", [=, this](auto& a) {
        Stretch s;
        if (!stretch(a, s)) return say(false, "Escribe desde dónde y hasta dónde: «0 8 compases», o «60 80 s»");
        return s.at.from < project_.contentEnd() && edit::deleteTime(project_, s.at.from, s.at.to) ? say(true, "Quitado") : say(false, "Ahí no hay nada que quitar");
    });
    onProject("time.loop", "Repetir en bucle un trozo de la canción", "60 75 | 0 fin | 0 16 compases", "Bucle", [=, this](auto& a) {
        Stretch s;
        if (!stretch(a, s)) return say(false, "Escribe desde qué segundo y hasta cuál: «60 75»");
        project_.loopStart = s.at.from, project_.loopEnd = s.at.to, project_.loopEnabled = true;
        if (engine_.position() < s.at.from || engine_.position() >= s.at.to) seek(s.at.from);
        return say(true, "En bucle");
    });
    onProject("section.open", "Que la canción empiece con una parte, o con sus primeros compases", "4 Estribillo (0: entera)", "Empezar con una parte", [=, this](auto& a) {
        double bars = 0;
        std::string names, error;
        if (!numberFirst(a, bars, names)) return say(false, "Escribe cuántos compases y la parte: «4 Estribillo»");
        const auto v = partsOf(*this, names, error);
        if (v.empty()) return say(false, error);
        const int64_t to = bars > 0 ? std::min(v[0].to, v[0].from + int64_t(std::llround(bars * project_.samplesPerBar()))) : v[0].to;
        const int64_t room = sections::makeRoom(project_, v[0]);   // si la voz entra antes de su compás, que quepa
        if (edit::duplicateTime(project_, v[0].from + room, to + room, room).empty()) return say(false, "Ahí no hay nada que copiar");
        return say(true, "Ahora empieza con " + v[0].name);
    });

    onProject("section.move", "Cambiar de sitio una parte de la canción", "Puente|antes|Estribillo 2", "Mover una parte", [=, this](auto& a) {
        const Strs w = split(a, '|');
        std::string error = "Escribe la parte, «antes» o «despues», y la otra: «Puente|antes|Estribillo 2»";
        const auto v = w.size() == 3 ? partsOf(*this, w[0], error) : std::vector<sections::Block>(), to = v.empty() ? v : partsOf(*this, w[2], error);
        if (to.empty()) return say(false, error);
        const int64_t dest = w[1] == "despues" ? to[0].to : to[0].from, room = dest == 0 ? sections::makeRoom(project_, v[0]) : 0;
        return edit::moveTime(project_, v[0].from + room, v[0].to + room, dest + room) ? say(true, v[0].name + ", en su sitio nuevo") : say(false, "Ya está ahí");
    });

    // ---- Tomas, grupos y preguntas ----
    onTrack("take.choose", "Elegir qué toma suena", "número de la toma", "Elegir la toma", [=, this](auto& id, auto& a) {
        const Track* const t = project_.findTrack(id);
        const Clip* const seen = project_.findClip(selectedClip_);
        std::string group = seen && std::any_of(t->clips.begin(), t->clips.end(), [&](const Clip& c) { return c.id == seen->id; }) ? seen->takeGroup : std::string();
        if (group.empty())
            for (const Clip& c : t->clips)
                if (!c.takeGroup.empty()) group = c.takeGroup;   // las últimas que se grabaron
        if (group.empty()) return say(false, "En «" + t->name + "» no hay varias tomas entre las que elegir");
        const int want = std::atoi(a.c_str());
        int most = 0;
        Strs those;
        for (const Clip& c : t->clips)
            if (c.takeGroup == group) {
                most = std::max(most, c.takeNo);
                if (c.takeNo == want) those.push_back(c.id);
            }
        if (those.empty()) return say(false, "Ahí hay " + std::to_string(most) + (most == 1 ? " toma" : " tomas") + ": dime un número del 1 al " + std::to_string(most));
        for (const std::string& c : those) edit::chooseTake(project_, c);
        selectedClip_ = those[0];
        return say(true, "Suena la toma " + std::to_string(want));
    });
    onTrack("take.delete", "Borrar la última toma grabada en la pista; vuelve a sonar la de antes", "", "Borrar la última toma", [=, this](auto& id, auto&) {
        const Track* const t = project_.findTrack(id);
        // La del grupo que se está mirando: al grabar, la toma nueva queda elegida.
        const Clip* const seen = project_.findClip(selectedClip_);
        const bool here = seen && !seen->takeGroup.empty() && std::any_of(t->clips.begin(), t->clips.end(), [&](const Clip& c) { return c.id == seen->id; });
        const Clip* last = nullptr;
        for (const Clip& c : t->clips)
            if (!c.takeGroup.empty() && (!here || c.takeGroup == seen->takeGroup) && (!last || c.takeNo > last->takeNo || (c.takeNo == last->takeNo && c.start > last->start))) last = &c;
        if (!last) return say(false, "En «" + t->name + "» no hay ninguna toma grabada");
        const std::string gone = last->id, name = last->name;
        Strs left = edit::takeAlternatives(project_, gone);
        std::erase(left, gone);
        edit::removeClip(project_, gone);
        if (!left.empty()) edit::chooseTake(project_, left.back());
        selectedClip_ = left.empty() ? std::string() : left.back();
        return say(true, "Borrada: " + name);
    });
    onProject("bus.group", "Llevar varias pistas a un mismo bus, para subirlas y bajarlas juntas", "id|id", "Agrupar pistas", [=, this](auto& a) {
        std::vector<Track*> v;
        for (const std::string& id : split(a, '|'))
            if (Track* const t = project_.findTrack(id)) v.push_back(t);
        if (v.size() < 2) return say(false, "Para agrupar hacen falta dos pistas");
        const auto all = [&](auto f) { return std::all_of(v.begin(), v.end(), f); };
        const Bus* const b = project_.findBus(v[0]->outputBus);
        const std::string in = b && all([&](const Track* t) { return t->outputBus == b->id; }) ? b->id : "";   // si ya van a un bus con más pistas, el nuevo cuelga de él
        if (!in.empty() && size_t(std::count_if(project_.tracks.begin(), project_.tracks.end(), [&](const Track& t) { return t.outputBus == in; })) == v.size()) return say(false, "Ya van juntas, en el bus «" + b->name + "»");
        std::string name = all([](const Track* t) { return isVocalRole(t->role); }) ? "Voces" : all([](const Track* t) { return drums(*t); }) ? "Batería" : "Grupo";
        if (std::any_of(project_.buses.begin(), project_.buses.end(), [&](const Bus& x) { return x.name == name; })) name = v[0]->name + " y " + (v.size() == 2 ? v[1]->name : "otras " + std::to_string(v.size() - 1));
        const std::string bus = edit::addBus(project_, name);
        if (bus.empty()) return say(false, "No caben más buses");
        if (!in.empty()) edit::setBusOutput(project_, bus, in);
        for (const Track* t : v) edit::setTrackOutput(project_, t->id, bus);
        return say(true, "Juntas en el bus «" + project_.findBus(bus)->name + "»");
    });
    commands_.push_back({"transport.bar", "Ir a un compás", "número", [=, this](const std::string& a, std::string& r) {
        double n = 0;
        if (!needProject(r)) return false;
        if (!number(a, n) || n < 1) return r = "Escribe el número del compás", false;
        return seek(int64_t(std::llround((std::floor(n) - 1) * project_.samplesPerBar()))), r = "Compás " + a, true;
    }});
    commands_.push_back({"producer.loudest", "Decir qué pista suena más fuerte, midiéndolas", "", [=, this](const std::string&, std::string& r) { return needProject(r) && loudest(*this, r); }});
    commands_.push_back({"project.where", "Decir dónde está guardada la canción", "", [=, this](const std::string&, std::string& r) {
        if (!needProject(r)) return false;
        std::string text = platform::kIsWeb ? "«" + project_.name + "» se guarda en este navegador, y en ningún otro sitio. Para tenerla fuera, dime «guárdala en un ZIP»."
                           : projectFile_.empty() ? "Todavía no la has guardado. Dime «guárdala como Verano» y la guardo en " + settings_.projectsDir + "."
                                                  : "La canción está guardada aquí: " + projectFile_;
        if (!projectFile_.empty()) text += dirty_ ? "\nLo último que has cambiado todavía no: dime «guarda»." : "\nY está todo guardado, hasta lo último.";
        const auto out = std::find_if(export_.results.rbegin(), export_.results.rend(), [](const ExportResult& x) { return x.ok; });
        if (out != export_.results.rend() && !platform::kIsWeb) text += "\nLo último que has exportado: " + pathToUtf8(out->path);
        return producerSay(text, 0), r = "Dicho", true;
    }});

    // ---- El nombre, otra canción, la carpeta, empezar de cero y cerrar ----
    onProject("project.rename", "Cambiar el nombre de la canción", "nombre", "Cambiar el nombre", [=, this](auto& a) {
        if (a.empty() || a.size() > 200) return say(false, "Escribe el nombre nuevo");
        if (a == project_.name) return say(false, "Ya se llama así");
        project_.name = a;
        return say(true, "Ahora se llama «" + a + "»");
    });
    commands_.push_back({"project.open_recent", "Abrir una de las últimas canciones por su nombre", "nombre", [this](const std::string& a, std::string& r) {
        const std::string want = producerNormalize(a);
        for (const std::string& file : settings_.recentProjects)
            if ((!hasProject_ || file != projectFile_) && producerNormalize(pathToUtf8(pathFromUtf8(file).stem())) == want) return switchProject(std::string(file)), r = "Abrir «" + a + "»", true;
        return r = "No veo ninguna que se llame «" + a + "» entre las últimas", false;
    }});
    commands_.push_back({"project.folder", "Abrir la carpeta de la canción, o la de lo último que se ha exportado", "", [=, this](const std::string&, std::string& r) {
        if (!needProject(r)) return false;
        if (platform::kIsWeb) return r = "En el navegador no hay carpeta: descarga la canción para tenerla fuera", false;
        const auto out = std::find_if(export_.results.rbegin(), export_.results.rend(), [](const ExportResult& x) { return x.ok; });
        const std::string dir = out != export_.results.rend() ? pathToUtf8(out->path.parent_path()) : projectFile_.empty() ? settings_.projectsDir : projectDir();
        platform::revealInFileManager(dir);
        return r = "Abierta: " + dir, true;
    }});
    onProject("mixer.reset", "Dejar la mezcla de cero: sin efectos ni mastering y con los volúmenes a 0 dB. Lo grabado no se toca", "", "Mezcla de cero", [=, this](auto&) {
        Strs ours;   // lo que ha hecho el programa ya viene equilibrado: sin sus volúmenes no sonaría a nada
        for (const auto& [part, id] : project_.beat.tracks) ours.push_back(id);
        for (const auto& [part, id] : project_.song.tracks) ours.push_back(id);
        int n = 0, kept = 0;
        for (Track& t : project_.tracks) {
            if (std::find(ours.begin(), ours.end(), t.id) != ours.end()) {
                ++kept;
                continue;
            }
            const std::string id = t.id;
            const bool fx = moves::removeFx(project_, id, "todos").ok;
            Track& now = *project_.findTrack(id);
            n += fx || now.volumeDb != 0 || now.pan != 0;
            now.volumeDb = now.pan = 0;
        }
        n += project_.masterVolumeDb != 0 || project_.mastering.active;
        project_.masterVolumeDb = 0;
        ++editGroup_;
        masteringRemove();
        --editGroup_;
        return n ? say(true, std::string("Mezcla de cero") + (kept ? ". Lo que ha hecho el programa se queda como estaba" : "")) : say(false, kept ? "No hay nada que quitar: la música de SURGE ya viene equilibrada, y esa no la toco" : "No hay efectos ni volúmenes que quitar");
    });
    commands_.push_back({"producer.undo_all", "Deshacer todo lo que ha hecho el asistente en esta canción", "", [=, this](const std::string&, std::string& r) {
        if (!needProject(r)) return false;
        const std::vector<uint64_t> steps = producer_.talk.steps();
        const auto left = [&] { return std::any_of(steps.begin(), steps.end(), [&](uint64_t s) { return history_.has(s); }); };
        int mine = 0, yours = 0;
        while (left() && history_.canUndo()) {
            const uint64_t top = history_.topId();
            const bool own = std::find(steps.begin(), steps.end(), top) != steps.end();
            size_t n = 1;   // mezclar y masterizar son dos pasos de un solo cambio
            for (const ProducerMsg& m : producer_.log)
                if (own && m.undoTop == top) n = std::max<size_t>(1, m.undoSteps);
            ++(own ? mine : yours);
            for (; n > 0 && history_.canUndo(); --n) undo();
        }
        if (!mine) return r = "No queda ningún cambio mío que deshacer", false;
        r = "Deshecho: " + std::to_string(mine) + (mine == 1 ? " cambio" : " cambios");
        if (yours) producerSay(yours == 1 ? "Para llegar ahí he deshecho también un cambio tuyo que iba en medio. Con «rehaz» vuelve." : "Para llegar ahí he deshecho también " + std::to_string(yours) + " cambios tuyos que iban en medio. Con «rehaz» vuelven, de uno en uno.", 0);
        return true;
    }});
    commands_.push_back({"app.quit", "Cerrar el programa (con cambios sin guardar, pregunta antes)", "", [this](const std::string&, std::string& r) {
        if (platform::kIsWeb) return r = "Se cierra con la pestaña del navegador", false;
        requestQuit();
        return r = "Cerrar el programa", true;
    }});

    // ---- Voces solo en una parte, y grabar solo un trozo ----
    onProject("vocal.parts_in", "Que los dobles o los coros que se acaban de crear suenen solo en unas partes", "Estribillo|Estribillo 2", "Voces por partes", [=, this](auto& a) {
        std::string error;
        std::vector<moves::Span> in = spans(partsOf(*this, a, error)), out;
        if (in.empty()) return say(false, error);
        std::sort(in.begin(), in.end(), [](const moves::Span& x, const moves::Span& y) { return x.from < y.from; });
        int64_t at = 0;
        for (const moves::Span& s : in) {
            if (s.from > at) out.push_back({at, s.from});
            at = std::max(at, s.to);
        }
        if (at < project_.contentEnd()) out.push_back({at, project_.contentEnd()});
        int n = 0;
        for (const std::string& id : vocal_.partsTracks)
            if (project_.findTrack(id)) n += out.empty() || moves::gain(project_, id, out, -60).ok;
        return n ? say(true, "Suenan solo ahí") : say(false, "No hay voces recién creadas");
    });
    onProject("vocal.parts_level", "Subir o bajar los dobles o los coros que se acaban de crear", "-3", "Volumen de las voces nuevas", [=, this](auto& a) {
        double db = 0;
        if (!number(a, db) || db < -40 || db > 12) return say(false, "Escribe cuántos dB: «-3»");
        int n = 0;
        for (const std::string& id : vocal_.partsTracks)
            if (Track* t = project_.findTrack(id)) t->volumeDb = std::clamp(t->volumeDb + float(db), -60.0f, 6.0f), ++n;
        return n ? say(true, db < 0 ? "Más bajas" : "Más altas") : say(false, "No hay voces recién creadas");
    });
    commands_.push_back({"record.span", "Grabar solo un trozo de la canción en la pista elegida: empieza un poco antes y para solo", "45 65 (segundos)", [=, this](const std::string& a, std::string& r) {
        double from = 0, to = 0;
        std::string rest;
        if (!needTrack(r)) return false;
        if (!numberFirst(a, from, rest) || !number(rest, to) || from < 0 || to <= from) return r = "Escribe desde qué segundo y hasta cuál: «45 65»", false;
        if (rec_.active) return r = "Ya se está grabando", false;
        if (project_.loopEnabled) beginEdit("Bucle"), project_.loopEnabled = false, endEdit();   // en bucle grabaría vuelta tras vuelta
        if (!punchBack_) punchBack_ = Punch{project_.punchIn, project_.punchOut, project_.punchEnabled};   // la próxima vez que se grabe, sin límites: ver recordTick
        project_.punchIn = int64_t(std::llround(from * project_.sampleRate)), project_.punchOut = int64_t(std::llround(to * project_.sampleRate)), project_.punchEnabled = true;
        armTrack(selectedTrack_, true);
        toggleRecord();
        const bool asking = micWait_ > 0;   // en el navegador, mientras pide permiso, empieza después
        r = rec_.active ? "Grabando solo ese trozo" : asking ? "Permite el micrófono y empieza a grabar solo" : "No se pudo empezar a grabar";
        return rec_.active || asking;
    }});

    // ---- La IA de música ----
    commands_.push_back({"music_ai.play", "Que suene de verdad: la IA de música toca la instrumental, en tu PC", "inventada, libre, equilibrada o fiel; opcional", [=, this](const std::string& a, std::string& r) {
        if (platform::kIsWeb) return r = "La IA de música va en la app de PC, no en el navegador", false;
        beat::BeatRequest now;
        if (!bt_->changing && !needProject(r)) return false;
        if (!bt_->changing && !beat::currentRequest(project_, now)) return r = "Primero hace falta una instrumental de SURGE: pídele una, y luego que suene de verdad", false;
        int how = -1;
        for (size_t k = 0; k < musicai::freedoms().size(); ++k)
            if (a == musicai::freedoms()[k].key) how = int(k);
        const bool ready = beatui::ai::ready(*this), later = bt_->changing;
        beatui::ai::play(*this, 0, how, 0, producer_.stepping);
        r = later ? "En cuanto esté la instrumental, la toca la IA" : ready ? "La IA la está tocando. Te aviso cuando esté; mientras, puedes seguir" : "Falta instalar la IA de música: en esa ventana dice qué se baja y si tu equipo va a ir bien. Al terminar, la toca sola";
        return true;
    }});
    commands_.push_back({"music_ai.switch", "Elegir quién suena: la IA o los instrumentos de SURGE", "ia | surge", [=, this](const std::string& a, std::string& r) {
        if (!needProject(r)) return false;
        if (!beat::hasAi(project_)) return r = "La instrumental no tiene versión de la IA todavía. Pídeme «que suene de verdad»", false;
        const bool on = a.empty() ? !beat::aiSounds(project_) : a == "ia";
        if (on == beat::aiSounds(project_)) return r = on ? "Ya suena la de la IA" : "Ya suenan los instrumentos de SURGE", true;
        beginEdit(on ? "Que suene la IA" : "Que suenen los instrumentos de SURGE");
        beat::soundAi(project_, on);
        endEdit();
        r = on ? "Suena la versión de la IA; las pistas de SURGE, calladas debajo" : "Suenan los instrumentos de SURGE; la versión de la IA se queda callada";
        return true;
    }});
    commands_.push_back({"song.polish", "Que la voz entrenada suene más natural: la IA la repasa, con la misma melodía, la misma letra y la misma voz", "otra | antes | repasada; opcional", [=, this](const std::string& a, std::string& r) {
        if (platform::kIsWeb) return r = "La IA que repasa la voz va en el programa de Windows, no en el navegador", false;
        if (!needProject(r)) return false;
        songui::ready(*this);
        const auto& x = sg_->polish;
        if (project_.song.empty() || x.all == 0) return r = "Esto es para una canción que canta una voz entrenada, y aquí no hay ninguna cantada todavía", false;
        if (a == "antes" || a == "repasada") {
            if (x.state == song::PolishState::None) return r = "Esa voz aún no está repasada por la IA. Pídeme «que suene más natural»", false;
            songui::polishSound(*this, a == "repasada");
            return r = a == "antes" ? "Suena la de antes, sin repasar" : "Suena la repasada por la IA", true;
        }
        if (!producer_.stepping) openSong();   // desde el buscador: que se vea cómo va
        songui::polish(*this, a == "otra", producer_.stepping);
        r = x.making || x.asked ? "La IA repasa la voz. Te aviso cuando esté; mientras, puedes seguir" : x.install ? "Falta instalar la IA de música: en esa ventana dice qué se baja. Al terminar, la repasa sola" : "La voz ya va repasada";
        return true;
    }});
    commands_.push_back({"view.music_ai", "IA de música: instalarla y elegir cómo toca", "", [this](const std::string&, std::string& r) { return openWindow(&showMusicAi_), r = "Aquí la tienes", true; }});

    // ---- La voz y su base ----
    commands_.push_back({"beat.fit_voice", "Que la base dure lo mismo que la voz: quita lo que sobra detrás, o repite lo que falta", "", [this](const std::string&, std::string& r) { return beatui::lastAsVoice(*this, r); }});
    commands_.push_back({"voice.nudge", "Mover la voz un pelo: una semicorchea antes o después", "-1|1", [=, this](const std::string& a, std::string& r) {
        double n = 0;
        if (!needProject(r)) return false;
        if (!number(a, n) || std::lround(n) == 0 || std::fabs(n) > 16) return r = "Escribe -1 para una semicorchea antes, o 1 para una después", false;
        return beatui::nudgeVoice(*this, int(std::lround(n)), r);
    }});
}

}  // namespace surge
