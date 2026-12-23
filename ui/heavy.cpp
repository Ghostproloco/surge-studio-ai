#include "ui/heavy.h"

#include <algorithm>
#include <stdexcept>

#include "services/export/exporter.h"
#include "services/util/failure.h"
#include "ui/app.h"
#include "ui/platform/file_dialogs.h"

namespace surge::heavy {

namespace {

#ifdef SURGE_NO_THREADS
double g_later = 0;  // el ultimo no llego a arrancar: hasta entonces, todo aqui

// Un encargo en marcha. look() mira como va, una vez por fotograma; falso cuando ya no hay nada que esperar.
struct Errand {
    int id = 0;
    Cancel cancel;
    std::function<void(double)> tell;
    double from = 0;  // por donde va la barra cuando empieza
    remote::Pack answer;
    bool stopped = false, never = false;  // despedido a medias; no ha llegado a arrancar
    ~Errand() { platform::workStop(id); }  // por si se rompe a medias; si ya se habia ido, nada

    bool look(Job& job) {
        if (job.cancel.load() && cancel) cancel->store(true);
        if (job.cancel.load() || (cancel && cancel->load())) {
            platform::workStop(id);
            stopped = true;
            return false;
        }
        double p = 0;
        std::string why;
        switch (platform::workState(id, p, why)) {
            case 0:
                p = from + (1 - from) * p;
                if (tell) tell(p);
                job.progress.store(p);
                job.idle = true;
                return true;
            case 1: platform::workTake(id, answer.text, answer.audio); return false;
            case -2:
                never = true;
                g_later = ImGui::GetTime() + 60;
                platform::workStop(id);
                return false;
            default: platform::workStop(id); throw Told(why);
        }
    }
};
using ErrandPtr = std::shared_ptr<Errand>;

ErrandPtr send(const std::string& kind, const std::string& text, int rate, Cancel cancel, std::function<void(double)> tell) {
    const int id = ImGui::GetTime() < g_later ? 0 : platform::workStart(kind, text, rate);
    if (!id) return nullptr;
    const auto e = std::make_shared<Errand>();
    e->id = id;
    e->cancel = std::move(cancel);
    e->tell = std::move(tell);
    return e;
}
std::function<void(double)> into(Progress p) {
    return [p](double v) { if (p) p->store(v); };
}
std::function<void(double)> into(std::shared_ptr<std::atomic<float>> p) {
    return [p](double v) { if (p) p->store(float(v)); };
}
void feed(const Errand& e, const AudioBuffer& b) {
    if (!platform::workFeed(e.id, b.channels[0].data(), b.channels.size() > 1 ? b.channels[1].data() : nullptr, int(b.frames))) throw std::bad_alloc();
}
using Audio = std::function<std::shared_ptr<const AudioBuffer>()>;

// Lo de siempre: se manda el audio y se espera. 'back' recibe la respuesta, o nada si se ha cancelado; 'here' lo hace aqui, si el
// trabajador no llega a arrancar. El audio se prepara ya dentro del trabajo: si no cabe, falla el y no quien lo pide.
void wait(App& app, const std::string& label, ErrandPtr e, Audio audio, std::function<void(const remote::Pack*)> back, std::function<void()> here, JobManager::Failed failed) {
    app.jobs_.submitSteps(label, [e, audio = std::move(audio), sent = false](Job& job) mutable {
        if (sent) return e->look(job);
        if (audio) feed(*e, *audio());
        platform::workGo(e->id);
        return job.idle = sent = true;
    }, [e, back = std::move(back), here = std::move(here)] {
        if (e->never) here();
        else back(e->stopped ? nullptr : &e->answer);
    }, std::move(failed), true);
}

// La mezcla de un tramo, a ratos: entre bloque y bloque se atiende la pantalla.
struct SlowMix {
    std::shared_ptr<RenderGraph> graph;
    int64_t from = 0, to = 0;
    std::unique_ptr<OfflineMix> source;
    std::shared_ptr<AudioBuffer> audio = std::make_shared<AudioBuffer>();
    int64_t at = 0;
    SlowMix(std::shared_ptr<RenderGraph> g, int64_t a, int64_t b) : graph(std::move(g)), from(a), to(b) {}
    bool step() {
        if (!source) {
            source = std::make_unique<OfflineMix>(*graph, from, to);
            audio->allocate(2, std::max<int64_t>(0, to - from), graph->sampleRate);
        }
        const int n = at < audio->frames ? source->read(audio->channels[0].data() + at, audio->channels[1].data() + at) : 0;
        at += n;
        return n > 0;
    }
    double done() const { return audio->frames ? double(at) / double(audio->frames) : 1.0; }
};

// Primero la mezcla, aqui; despues se manda lo que diga 'cook' y se espera.
void waitMix(App& app, const std::string& label, ErrandPtr e, std::shared_ptr<SlowMix> mix, double share, std::function<std::shared_ptr<AudioBuffer>()> cook, std::function<void(const remote::Pack*)> back,
             std::function<void()> here, JobManager::Failed failed) {
    e->from = share;
    app.jobs_.submitSteps(label, [e, mix, share, cook = std::move(cook), sent = false](Job& job) mutable {
        if (sent || job.cancel.load() || (e->cancel && e->cancel->load())) return e->look(job);
        if (mix->step()) {
            const double p = share * mix->done();
            e->tell(p);
            job.progress.store(p);
            return true;
        }
        feed(*e, *cook());
        platform::workGo(e->id);
        return sent = true;
    }, [e, back = std::move(back), here = std::move(here)] {
        if (e->never) here();
        else back(e->stopped ? nullptr : &e->answer);
    }, std::move(failed));
}
#endif

}  // namespace

void beat(App& app, const std::string& label, const beat::BeatRequest& r, const beat::BuildOptions& o, int columns, Cancel cancel, Progress progress,
          std::function<void(std::shared_ptr<remote::Beat>)> done, JobManager::Failed failed) {
    const int rate = app.engine_.isRunning() ? app.engine_.stats().sampleRate : o.sampleRate;
#ifdef SURGE_NO_THREADS
    app.autosaveTick(true);  // por si la pagina no vuelve: son muchos segundos
    if (const auto e = send("beat", remote::beatOrder(r, o, rate, columns).text, 0, cancel, into(progress))) {
        return wait(app, label, e, nullptr, [=](const remote::Pack* answer) {
            const auto b = std::make_shared<remote::Beat>();
            if (!answer) b->build.error = "Creación cancelada.";
            else if (!remote::beatAnswer(*answer, r, *b)) b->build.ok = false, b->build.error = "La instrumental no ha llegado bien. Vuelve a intentarlo.";
            done(b);
        }, [=, &app] { beat(app, label, r, o, columns, cancel, progress, done, failed); }, failed);
    }
#endif
    app.jobs_.submit(label, [=](Job& job) -> std::function<void()> {
        const auto b = std::make_shared<remote::Beat>();
        {
            const ProgressMirror mirror([&] {
                job.progress.store(progress->load());
                if (job.cancel.load()) cancel->store(true);
            });
            *b = remote::makeBeat(r, o, rate, columns, cancel.get(), progress.get());
        }
        job.progress.store(1.0);
        return [b, done] { done(b); };
    }, failed);
}

void master(App& app, const std::string& label, std::shared_ptr<RenderGraph> graph, int64_t end, const MasterSettings& s, double bpm, Cancel cancel, Progress progress,
            std::function<void(std::shared_ptr<MasterPlan>)> done, JobManager::Failed failed) {
#ifdef SURGE_NO_THREADS
    app.autosaveTick(true);
    if (const auto e = send("master", remote::masterOrder(s, bpm), graph->sampleRate, cancel, into(progress))) {
        const auto mix = std::make_shared<SlowMix>(graph, 0, end);
        return waitMix(app, label, e, mix, 0.35, [mix] { return mix->audio; }, [=](const remote::Pack* answer) {
            if (!answer) return done(nullptr);
            const auto plan = std::make_shared<MasterPlan>();
            if (!remote::masterAnswer(*answer, *plan)) plan->ok = false, plan->error = "El resultado no ha llegado bien. Vuelve a intentarlo.";
            done(plan);
        }, [=, &app] { master(app, label, graph, end, s, bpm, cancel, progress, done, failed); }, failed);
    }
#endif
    app.jobs_.submit(label, [=](Job& job) -> std::function<void()> {
        ExportProgress ep;
        std::atomic<double> last{0};
        std::shared_ptr<MasterPlan> plan;
        {
            const ProgressMirror mirror([&] {
                if (job.cancel.load()) cancel->store(true);
                if (cancel->load()) ep.cancel.store(true);
                const double f = 0.3 * ep.fraction.load() / 0.8 + 0.7 * last.load();
                progress->store(f);
                job.progress.store(f);
            });
            const auto mix = renderOffline(*graph, 0, end, &ep);
            if (mix && !cancel->load()) plan = std::make_shared<MasterPlan>(planMaster(*mix, s, bpm, cancel.get(), &last));
        }
        if (cancel->load()) plan.reset();
        return [plan, done] { done(plan); };
    }, failed);
}

void tempo(App& app, const std::string& label, std::shared_ptr<AudioBuffer> mono, bool wantKey, std::function<void(const remote::Heard&)> done, JobManager::Failed failed) {
#ifdef SURGE_NO_THREADS
    if (const auto e = send("tempo", remote::tempoOrder(wantKey), mono->sampleRate, nullptr, nullptr)) {
        return wait(app, label, e, [mono] { return mono; }, [=](const remote::Pack* answer) {
            remote::Heard h;
            if (answer) remote::tempoAnswer(*answer, h);
            done(h);
        }, [=, &app] { tempo(app, label, mono, wantKey, done, failed); }, failed);
    }
#endif
    app.jobs_.submit(label, [=](Job& job) -> std::function<void()> {
        std::atomic<double> p{0};
        std::atomic<bool> stop{false};
        remote::Heard h;
        {
            const ProgressMirror mirror([&] {
                job.progress.store(p.load());
                if (job.cancel.load()) stop.store(true);
            });
            h = remote::listen(*mono, wantKey, &stop, &p);
        }
        if (stop.load()) h = {};
        return [h, done] { done(h); };
    }, failed);
}

void derived(App& app, const std::string& label, const remote::Recipe& how, AudioBufferPtr source, std::shared_ptr<std::atomic<float>> progress,
             std::function<void(const remote::Derived&, std::shared_ptr<PeakCache>, bool cancelled)> done, JobManager::Failed failed) {
#ifdef SURGE_NO_THREADS
    if (const auto e = source->channels.size() > 2 ? nullptr : send("derived", remote::derivedOrder(how), source->sampleRate, nullptr, into(progress))) {
        return wait(app, label, e, [source] { return source; }, [=](const remote::Pack* answer) {
            remote::Derived d;
            if (answer) remote::derivedAnswer(*answer, d);
            done(d, d.audio ? std::make_shared<PeakCache>(d.audio) : nullptr, answer == nullptr);
        }, [=, &app] { derived(app, label, how, source, progress, done, failed); }, failed);
    }
#endif
    app.jobs_.submit(label, [=](Job& job) -> std::function<void()> {
        const remote::Derived d = remote::makeDerived(how, *source, [&](float f) {
            progress->store(f);
            job.progress.store(f);
            pulse();
            return !job.cancel.load();
        });
        const auto peaks = d.audio ? std::make_shared<PeakCache>(d.audio) : nullptr;
        return [d, peaks, done, cancelled = job.cancel.load()] { done(d, peaks, cancelled); };
    }, failed);
}

void notes(App& app, const std::string& label, AudioBufferPtr source, int64_t offset, int64_t length, std::shared_ptr<std::atomic<float>> progress,
           std::function<void(std::shared_ptr<tune::Analysis>)> done, JobManager::Failed failed) {
#ifdef SURGE_NO_THREADS
    if (const auto e = send("notes", "{}", source->sampleRate, nullptr, into(progress))) {
        return wait(app, label, e, [=] {
            const auto mono = std::make_shared<AudioBuffer>();
            mono->sampleRate = source->sampleRate, mono->frames = length;
            mono->channels = {tune::monoRegion(*source, offset, length)};
            return mono;
        }, [=](const remote::Pack* answer) {
            auto a = std::make_shared<tune::Analysis>();
            done(answer && remote::notesAnswer(*answer, *a) ? a : nullptr);
        }, [=, &app] { notes(app, label, source, offset, length, progress, done, failed); }, failed);
    }
#endif
    app.jobs_.submit(label, [=](Job& job) -> std::function<void()> {
        auto a = std::make_shared<tune::Analysis>();
        const bool ok = tune::analyzeRegion(*source, offset, length, *a, [&](float f) {
            progress->store(f);
            job.progress.store(f);
            pulse();
            return !job.cancel.load();
        });
        return [a = ok ? a : nullptr, done] { done(a); };
    }, failed);
}

void breaths(App& app, const std::string& label, std::vector<std::vector<float>> voices, int sampleRate, Cancel cancel, Progress progress,
             std::function<void(const remote::Breaths&)> done, JobManager::Failed failed) {
    std::vector<int64_t> lengths;
    for (const auto& v : voices) lengths.push_back(int64_t(v.size()));
    const auto each = std::make_shared<std::vector<std::vector<float>>>(std::move(voices));
    const auto together = [each, sampleRate] {
        const auto all = std::make_shared<AudioBuffer>();
        all->sampleRate = sampleRate;
        all->channels.resize(1);
        for (const auto& v : *each) all->channels[0].insert(all->channels[0].end(), v.begin(), v.end());
        all->frames = int64_t(all->channels[0].size());
        return all;
    };
#ifdef SURGE_NO_THREADS
    if (const auto e = send("breaths", remote::breathsOrder(lengths), sampleRate, cancel, into(progress))) {
        return wait(app, label, e, together, [=](const remote::Pack* answer) {
            remote::Breaths b;
            if (answer) remote::breathsAnswer(*answer, b);
            done(b);
        }, [=, &app] { breaths(app, label, *each, sampleRate, cancel, progress, done, failed); }, failed);
    }
#endif
    app.jobs_.submit(label, [=](Job& job) -> std::function<void()> {
        std::atomic<double> p{0};
        remote::Breaths b;
        {
            const ProgressMirror mirror([&] {
                if (progress) progress->store(p.load());
                job.progress.store(p.load());
                if (job.cancel.load() && cancel) cancel->store(true);
            });
            b = remote::hearBreaths(*together(), lengths, cancel ? cancel.get() : &job.cancel, &p);
        }
        return [b, done] { done(b); };
    }, failed);
}

void voice(App& app, const std::string& label, std::shared_ptr<RenderGraph> graph, int64_t from, int64_t to, std::shared_ptr<AudioBuffer> raw, const remote::VoiceAsk& q, Cancel cancel, Progress progress,
           std::function<void(std::shared_ptr<AudioBuffer> raw, std::shared_ptr<remote::VoiceHeard>)> done, JobManager::Failed failed) {
#ifdef SURGE_NO_THREADS
    if (const auto e = send("voice", remote::voiceOrder(q), raw ? raw->sampleRate : graph->sampleRate, cancel, into(progress))) {
        const auto mix = raw ? nullptr : std::make_shared<SlowMix>(graph, from, to);
        const auto audio = raw ? raw : mix->audio;   // el de la mezcla se va llenando
        const auto back = [=](const remote::Pack* answer) {
            const auto h = std::make_shared<remote::VoiceHeard>();
            if (q.known) h->report = *q.known;
            if (answer && !remote::voiceAnswer(*answer, *h)) h->report.ok = false, h->report.error = "El análisis no ha llegado bien. Vuelve a intentarlo.";
            done(audio, answer ? h : nullptr);
        };
        const auto here = [=, &app] { voice(app, label, graph, from, to, raw, q, cancel, progress, done, failed); };
        return raw ? wait(app, label, e, [raw] { return raw; }, back, here, failed) : waitMix(app, label, e, mix, 0.25, [audio] { return audio; }, back, here, failed);
    }
#endif
    app.jobs_.submit(label, [=](Job& job) -> std::function<void()> {
        ExportProgress ep;
        std::atomic<double> p{0};
        auto audio = raw;
        std::shared_ptr<remote::VoiceHeard> h;
        {
            const double share = raw ? 0 : 0.25;
            const ProgressMirror mirror([&] {
                if (job.cancel.load()) cancel->store(true);
                if (cancel->load()) ep.cancel.store(true);
                const double f = share * ep.fraction.load() / 0.8 + (1 - share) * 0.75 * p.load();
                if (progress) progress->store(f);
                job.progress.store(f);
            });
            if (!audio) audio = renderOffline(*graph, from, to, &ep);
            if (audio && !cancel->load()) h = std::make_shared<remote::VoiceHeard>(remote::hearVoice(*audio, q, cancel.get(), &p));
        }
        return [audio, h, done] { done(audio, h); };
    }, failed);
}

void parts(App& app, const std::string& label, std::shared_ptr<RenderGraph> graph, int64_t from, int64_t to, bool monoSource, const std::vector<vocal::PartKind>& kinds, const vocal::PartOptions& o, Cancel cancel,
           Progress progress, std::function<void(vocal::PartsResult&)> finish, std::function<void(std::shared_ptr<vocal::PartsResult>)> done, JobManager::Failed failed) {
#ifdef SURGE_NO_THREADS
    if (const auto e = send("parts", remote::partsOrder(kinds, o), graph->sampleRate, cancel, into(progress))) {
        const auto mix = std::make_shared<SlowMix>(graph, from, to);
        return waitMix(app, label, e, mix, 0.2, [mix, monoSource] { return vocal::consolidateMono(*mix->audio, monoSource); }, [=](const remote::Pack* answer) {
            const auto r = std::make_shared<vocal::PartsResult>();
            if (answer && !remote::partsAnswer(*answer, *r)) r->ok = false, r->error = "Las voces no han llegado bien. Vuelve a intentarlo.";
            if (r->ok) finish(*r);
            done(r);
        }, [=, &app] { parts(app, label, graph, from, to, monoSource, kinds, o, cancel, progress, finish, done, failed); }, failed);
    }
#endif
    app.jobs_.submit(label, [=](Job& job) -> std::function<void()> {
        ExportProgress ep;
        const auto r = std::make_shared<vocal::PartsResult>();
        {
            std::atomic<double> p{0};
            const ProgressMirror mirror([&] {
                if (job.cancel.load()) cancel->store(true);
                if (cancel->load()) ep.cancel.store(true);
                const double f = 0.2 * ep.fraction.load() / 0.8 + 0.75 * p.load();
                if (progress) progress->store(f);
                job.progress.store(f);
            });
            const auto raw = renderOffline(*graph, from, to, &ep);
            if (raw && !cancel->load()) *r = vocal::makeParts(*vocal::consolidateMono(*raw, monoSource), kinds, o, cancel.get(), &p);
            if (r->ok && !cancel->load()) finish(*r);
        }
        return [r, done] { done(r); };
    }, failed);
}

}  // namespace surge::heavy
