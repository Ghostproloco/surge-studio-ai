// SURGE PRODUCER · Escuchar la canción, decir qué falla y arreglarlo con un botón. Las medidas y las reglas están en services/producer/ear.*.
#include <algorithm>
#include <cmath>

#include "services/producer/replies.h"
#include "ui/app.h"
#include "ui/heavy.h"
#include "ui/timeline/sections_band.h"

namespace surge {

namespace {

struct Hearing {
    std::string projectId, topic;
    uint64_t top = 0;                // el último paso de deshacer al empezar
    ear::Song song;
    std::map<std::string, vocal::Report> takes;
    std::vector<std::string> left;   // las tomas que faltan por mirar, la última primero
    std::map<std::string, double> share;   // qué parte del trabajo es cada una
    std::shared_ptr<std::atomic<bool>> cancel;
    std::shared_ptr<ear::Opinion> before;
};

void conclude(App& app, const Hearing& h) {
    std::vector<ear::Part> parts;
    const double rate = app.project_.sampleRate;
    for (const sections::Block& b : sections::list(app.project_)) parts.push_back({b.name, double(b.from) / rate, double(b.to) / rate});
    ear::Opinion o = ear::judge(app.project_, h.song, h.takes, parts);
    const std::string news = h.before ? ear::change(*h.before, o) + " " : "";
    o = ear::about(std::move(o), h.topic);
    app.producerSay(news + o.verdict, 0);
    std::string all = o.verdict;
    for (const ear::Finding& f : o.findings) all += "\n" + f.title + ". " + f.fix;
    app.producer_.talk.told(all);
    App::ProducerMsg& m = app.producer_.log.back();
    app.producer_.heard = m.id;
    m.project = h.projectId;
    m.topic = h.topic;
    m.heardTop = h.top;
    m.fixed.assign(o.findings.size(), 0);
    m.opinion = std::move(o);
}

void over(App& app) { app.producer_.autoRunning = false, app.producer_.whole.clear(); }

// Las grabaciones de voz, una detrás de otra: ruido, golpes, eses y tono se miran en la toma, sin sus efectos.
void hearTakes(App& app, const std::shared_ptr<Hearing>& h) {
    auto& P = app.producer_;
    if (h->cancel->load() || !app.hasProject_ || app.project_.id != h->projectId) {
        over(app);
        return app.producerHalt();   // ya se ha dicho al pararlo
    }
    if (h->left.empty()) {
        over(app);
        return conclude(app, *h);
    }
    const std::string id = h->left.back();
    h->left.pop_back();
    P.from += P.part, P.part = h->share[id];
    const Track* const t = app.project_.findTrack(id);
    int64_t from = INT64_MAX, to = 0;
    if (t)
        for (const Clip& c : t->clips)
            if (!c.muted) from = std::min(from, c.start), to = std::max(to, c.start + c.length);
    if (to <= from) return hearTakes(app, h);
    TrackSlots slots;
    const std::shared_ptr<RenderGraph> graph = buildRenderGraph(vocal::rawSoloProject(app.project_, id), app.pool_, slots);
    const double offset = double(from) / app.project_.sampleRate;
    heavy::voice(app, "Escuchando «" + t->name + "»", graph, from, to, nullptr, {}, h->cancel, std::make_shared<std::atomic<double>>(0.0), [&app, h, id, offset](std::shared_ptr<AudioBuffer>, std::shared_ptr<remote::VoiceHeard> heard) {
        if (heard && heard->report.ok) {
            vocal::Report& r = h->takes[id] = std::move(heard->report);
            for (vocal::Issue& i : r.issues)
                for (vocal::TimeRange& w : i.where) w.start += offset, w.end += offset;
        }
        hearTakes(app, h);
    }, [&app](const std::string&) { over(app); });
}

}  // namespace

bool App::producerListen(const std::string& topic, std::string& error) {
    auto& P = producer_;
    if (!hasProject_ || project_.contentEnd() <= 0) return error = "La canción está vacía: todavía no hay nada que escuchar", false;
    if (P.autoRunning) return error = "Ya la estoy escuchando", false;
    syncPluginStates(*this);
    const auto h = std::make_shared<Hearing>();
    h->projectId = project_.id;
    h->topic = topic;
    h->top = history_.topId();
    h->cancel = P.cancel = std::make_shared<std::atomic<bool>>(false);
    h->before = std::exchange(P.before, nullptr);
    if (topic != "volumen" && topic != "movil") {
        for (const std::string& id : ear::voices(project_)) {   // lo que canta el propio programa no trae ruido ni golpes
            const bool ours = std::any_of(project_.song.tracks.begin(), project_.song.tracks.end(), [&](const auto& x) { return x.second == id; });
            if (!ours) h->left.push_back(id);
        }
        std::stable_partition(h->left.begin(), h->left.end(), [&](const std::string& id) { return ear::roleOf(*project_.findTrack(id)) == TrackRole::LeadVocal; });
        if (h->left.size() > 3) h->left.resize(3);   // la principal y dos más: con veinte coros no acabaría nunca
        std::reverse(h->left.begin(), h->left.end());
    }
    P.autoRunning = true;
    // Una sola barra: la canción entera y, detrás, cada toma. Mirar un segundo de voz cuesta como la mitad de oír uno de la mezcla.
    double all = double(project_.contentEnd());
    for (const std::string& id : h->left) {
        int64_t n = 0;
        for (const Clip& c : project_.findTrack(id)->clips) n += c.muted ? 0 : c.length;
        all += h->share[id] = 0.5 * double(n);
    }
    for (auto& [id, n] : h->share) n /= all;
    P.whole = "Escuchando la canción", P.from = 0, P.part = double(project_.contentEnd()) / all;
    const auto listener = std::make_shared<ear::Listener>(project_, pool_);
    jobs_.submitSteps("Escuchando la canción", [listener, h](Job& job) {
        if (job.cancel.load()) h->cancel->store(true);
        if (h->cancel->load()) return false;
        job.progress.store(listener->progress());
        return listener->step();
    }, [this, listener, h] {
        if (!h->cancel->load()) h->song = listener->finish();
        hearTakes(*this, h);
    }, [this](const std::string&) { over(*this); });
    return true;
}

// Si se deshace, vuelve a estar sin arreglar.
bool App::producerDone(const ProducerMsg& m, size_t i) const { return m.fixed[i] != 0 && history_.has(m.fixed[i]); }

// El botón de un hallazgo, o el de arreglarlo todo ('which' < 0). Se hace al momento: se deshace igual que lo demás.
void App::producerFix(int id, int which, const std::vector<size_t>& only) {
    auto& P = producer_;
    const auto m = std::find_if(P.log.begin(), P.log.end(), [&](const ProducerMsg& x) { return x.id == id; });
    if (m == P.log.end() || P.running || P.thinking || !hasProject_ || m->project != project_.id || which >= int(m->opinion.findings.size())) return;
    producerDrop();   // lo que estuviera propuesto se queda sin hacer
    // Las cuentas son de cuando la escuchó: si se ha tocado algo más que sus propios arreglos, ya no valen.
    if (const uint64_t top = history_.topId(); top != m->heardTop && std::find(m->fixed.begin(), m->fixed.end(), top) == m->fixed.end()) {
        const std::string topic = m->topic;
        producerSay("La canción ha cambiado desde que la escuché. La escucho otra vez antes de tocar nada.", 0);
        return producerPropose({{{"producer.listen", topic, "Escuchar la canción"}}, {}, {}}, "", "", {}, false, true);
    }
    ProducerPlan plan;
    if (which >= 0) {
        plan.steps = m->opinion.findings[size_t(which)].steps;
    } else {
        ear::Opinion left = m->opinion;
        left.findings.clear();
        for (size_t i = 0; i < m->opinion.findings.size(); ++i) {
            if (producerDone(*m, i) || (!only.empty() && std::find(only.begin(), only.end(), i) == only.end())) continue;
            left.findings.push_back(m->opinion.findings[i]);
            if (!only.empty()) left.findings.back().taste = false;   // lo ha pedido por su nombre
        }
        plan.steps = ear::everything(project_, left);
    }
    if (plan.steps.empty()) return;
    P.fixing = {id, which};
    producerPropose(plan, which < 0 ? "arreglar la canción" : m->opinion.findings[size_t(which)].fix, "", {}, false, true);
}

void App::producerHeardNow() {
    auto& P = producer_;
    if (!P.heard || !hasProject_) return;
    const uint64_t top = history_.topId();
    for (auto it = P.log.rbegin(); it != P.log.rend(); ++it) {
        if (it->project != project_.id || !(it->heardTop == top || (top && std::find(it->fixed.begin(), it->fixed.end(), top) != it->fixed.end()))) continue;
        if (P.heard != it->id)
            for (ProducerMsg& m : P.log)
                if (m.id == P.heard || m.id == it->id) m.height = 0;
        P.heard = it->id;
        return;
    }
}

bool App::producerFixAsked(const std::string& request) {
    auto& P = producer_;
    if (!P.heard || P.hasPending || !hasProject_) return false;
    const auto m = std::find_if(P.log.begin(), P.log.end(), [&](const ProducerMsg& x) { return x.id == P.heard; });
    if (m == P.log.end() || m->project != project_.id) return false;
    const bool just = P.log.size() > 1 && P.log[P.log.size() - 2].id == P.heard;   // es la respuesta a lo que acaba de decir
    const std::vector<size_t> which = replies::pick(request, m->opinion.findings, just);
    if (which.empty()) return false;
    std::vector<size_t> left;
    std::string cannot;
    for (const size_t i : which) {
        if (producerDone(*m, i)) continue;
        const ear::Finding& f = m->opinion.findings[i];
        if (f.steps.empty()) cannot = f.title + ". " + f.why;
        else left.push_back(i);
    }
    if (left.empty()) return producerSay(cannot.empty() ? "Eso ya está arreglado." : "Eso no lo puedo arreglar yo. " + cannot, 0), true;
    if (left.size() == 1) producerFix(P.heard, int(left[0]));
    else producerFix(P.heard, -1, which.size() == m->opinion.findings.size() ? std::vector<size_t>() : left);
    return true;
}

// Lo que se pidió arreglar ya está, o no ha podido ser. Se apunta lo que sí, aunque se haya quedado a medias: si no, se haría dos veces.
// Después de arreglarlo todo se vuelve a escuchar, para decir qué ha cambiado.
void App::producerFixed() {
    auto& P = producer_;
    const auto [id, which] = std::exchange(P.fixing, {0, 0});
    const auto m = std::find_if(P.log.begin(), P.log.end(), [&, id = id](const ProducerMsg& x) { return x.id == id; });
    const ProducerMsg* const card = producerCard();
    if (!id || m == P.log.end() || !card) return;
    // Los pasos de la tarjeta que han salido bien, en su orden.
    std::vector<const ProducerStep*> made;
    size_t line = 0;
    std::string track;
    const uint64_t top = P.own ? P.own : history_.topId();
    for (const ProducerStep& s : P.pending.steps) {
        if (s.command == "track.select") track = s.arg;
        if (s.command == "track.select" || s.command == "track.select_clips") continue;
        if (line < card->ticks.size() && card->ticks[line] == 1) made.push_back(&s), P.talk.also(track, s.text, top);   // cuenta para «¿qué has cambiado?»
        ++line;
    }
    const bool mastered = std::any_of(made.begin(), made.end(), [](const ProducerStep* s) { return s->command == "master.auto"; });
    size_t done = 0;
    for (size_t i = 0; i < m->fixed.size(); ++i) {
        const std::vector<ProducerStep>& steps = m->opinion.findings[i].steps;
        if (steps.empty() || producerDone(*m, i) || (which >= 0 && int(i) != which)) continue;
        const bool all = std::all_of(steps.begin(), steps.end(), [&](const ProducerStep& s) {
            if (s.command == "track.select" || (s.command == "mixer.master_volume" && mastered)) return true;   // el tope ya lo pone el máster
            return std::any_of(made.begin(), made.end(), [&](const ProducerStep* x) { return x->command == s.command && x->arg == s.arg && x->text == s.text; });
        });
        if (all && top) m->fixed[i] = top, ++done;
    }
    m->height = 0;
    if (which >= 0 || !done || P.failed) return;
    P.before = std::make_shared<ear::Opinion>(m->opinion);
    producerPropose({{{"producer.listen", "todo", "Volver a escuchar la canción"}}, {}, {}}, "", "", {}, false, true);
}

}  // namespace surge
