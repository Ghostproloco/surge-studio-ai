#include "ui/media/derived_audio.h"

#include <algorithm>

#include "dsp/analysis/peak_cache.h"
#include "engine/timeline/clip_stretch.h"
#include "services/export/wav_writer.h"
#include "services/projects/project_io.h"
#include "services/stretch/clip_render.h"
#include "services/util/paths.h"
#include "ui/app.h"
#include "ui/theme/theme.h"

namespace surge {

using namespace surge::theme;
namespace fs = std::filesystem;

// Medios en uso por el proyecto: los que suenan, los originales y las versiones calculadas.
std::set<std::string> referencedMedia(const Project& p) {
    std::set<std::string> r;
    for (const auto& t : p.tracks)
        for (const auto& c : t.clips) {
            r.insert(c.mediaId);
            if (!c.tune.empty()) r.insert({c.tune.sourceMediaId, c.tune.tunedMediaId});
            if (!c.restore.empty()) r.insert({c.restore.sourceMediaId, c.restore.restoredMediaId});
            if (!c.stretch.empty()) r.insert({c.stretch.sourceMediaId, c.stretch.stretchedMediaId});
        }
    return r;
}

bool App::derivedReady(DerivedAudio& d, DerivedRequest q) {
    const auto have = pool_.get(q.id);
    if (have && have->buffer) return true;
    if (have && !have->missing && !have->path.empty()) return false;  // se esta leyendo del disco
    if (d.rendering.count(q.id) || d.failed.count(q.id)) return false;
    const auto src = pool_.get(q.sourceId);
    if (!src || !src->buffer) return false;  // aun se esta cargando o calculando
    auto prog = std::make_shared<std::atomic<float>>(0.0f);
    d.rendering.insert(q.id);
    d.progress[q.id] = prog;
    const std::string name = src->name;
    jobs_.submit(q.label + " " + name, [this, &d, q, prog, name, buf = src->buffer, session = d.session](Job& job) -> std::function<void()> {
        AudioBufferPtr res = q.render(*buf, [&](float f) {
            prog->store(f);
            job.progress.store(f);
            return !job.cancel.load();
        });
        auto peaks = res ? std::make_shared<PeakCache>(res) : nullptr;
        const bool cancelled = job.cancel.load();
        return [this, &d, q, name, res, peaks, session, cancelled]() {
            if (session != d.session) return;
            d.rendering.erase(q.id);
            d.progress.erase(q.id);
            if (!res) {
                if (cancelled) return;
                d.failed.insert(q.id);
                toast(q.failed + " " + name, kRed, 8);
                return;
            }
            auto item = pool_.get(q.id);
            if (!item) {
                item = std::make_shared<MediaItem>();
                item->id = q.id;
                pool_.add(item);
            }
            item->name = pathToUtf8(pathFromUtf8(name).stem()) + q.suffix + ".wav";
            item->buffer = res;
            item->peaks = peaks;
            item->info.ok = true;
            item->info.sampleRate = res->sampleRate;
            item->info.channels = res->numChannels();
            item->info.frames = res->frames;
            item->missing = false;
            item->error.clear();
            item->derived = item->pendingWrite = true;
            if (q.done) q.done();
            // Las versiones viejas que ya no usa el proyecto ocupan memoria: si se deshace hasta ellas, se recalculan.
            std::erase(d.order, q.id);
            d.order.push_back(q.id);
            const auto used = referencedMedia(project_);
            size_t unused = 0;
            for (auto it = d.order.end(); it != d.order.begin();) {
                --it;
                if (*it == q.id || used.count(*it) || ++unused <= q.keepUnused) continue;
                const auto old = pool_.get(*it);
                if (old && old->derived && old->pendingWrite) pool_.remove(*it);
                it = d.order.erase(it);
            }
            republish();
        };
    }, [&d, id = q.id, session = d.session](const std::string&) {
        if (session == d.session) d.rendering.erase(id), d.progress.erase(id), d.failed.insert(id);
    });
    return false;
}

void App::stretchEnsureRendered() {
    if (!hasProject_) return;
    for (const auto& t : project_.tracks)
        for (const auto& c : t.clips) {
            if (c.stretch.empty()) continue;
            DerivedRequest q{c.stretch.stretchedMediaId, c.stretch.sourceMediaId, "Estirando", "_estirado",
                             "No se pudo estirar", 3, {}, {}};
            q.render = [s = c.stretch](const AudioBuffer& b, const std::function<bool(float)>& progress) {
                return stretch::renderClip(b, s, progress);
            };
            derivedReady(stretch_, std::move(q));
        }
}

void App::derivedFlushPending(const std::string& projectDirUtf8) {
    const auto used = referencedMedia(project_);
    const fs::path dir = pathFromUtf8(projectDirUtf8) / "Audio" / "Edited";
    bool made = false;
    for (auto& [id, m] : pool_.items()) {
        if (!m->derived || !m->pendingWrite || !m->buffer || !used.count(id)) continue;
        std::error_code ec;
        if (!made) {
            fs::create_directories(dir, ec);
            made = true;
        }
        // El nombre lleva el id de contenido: el mismo nombre siempre es el mismo audio.
        const std::string stem = pathToUtf8(pathFromUtf8(m->name).stem());
        const fs::path f = dir / pathFromUtf8(sanitizeFileName(stem + "_" + id.substr(id.size() > 5 ? 5 : 0)) + ".wav");
        std::string err;
        if (writeWav(f, *m->buffer, WavWriteOptions{WavFormat::Float32, false}, err)) {
            m->path = pathToUtf8(f);
            m->pendingWrite = false;
        } else {
            toast("No se pudo escribir " + m->name + ": " + err + ". Se volvera a calcular al abrir.", kYellow, 8);
        }
    }
}

}  // namespace surge
