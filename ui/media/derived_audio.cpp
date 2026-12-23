#include "ui/media/derived_audio.h"

#include <algorithm>

#include "dsp/analysis/peak_cache.h"
#include "engine/timeline/clip_stretch.h"
#include "services/export/wav_writer.h"
#include "services/projects/project_io.h"
#include "services/util/paths.h"
#include "ui/app.h"
#include "ui/heavy.h"
#include "ui/media/derived_request.h"
#include "ui/platform/file_dialogs.h"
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
    // Cada trabajador del navegador tiene su copia del programa y del audio: de uno en uno.
    if (platform::kIsWeb && !(restore_.audio.rendering.empty() && stretch_.rendering.empty() && tune_.audio.rendering.empty())) return false;
    auto prog = std::make_shared<std::atomic<float>>(0.0f);
    d.rendering.insert(q.id);
    d.progress[q.id] = prog;
    const std::string name = src->name;
    heavy::derived(*this, q.label + " " + name, q.how, src->buffer, prog, [this, &d, q, name, session = d.session](const remote::Derived& made, std::shared_ptr<PeakCache> peaks, bool cancelled) {
        if (session != d.session) return;
        d.rendering.erase(q.id);
        d.progress.erase(q.id);
        const AudioBufferPtr& res = made.audio;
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
        if (q.done) q.done(made.report);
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
    }, [this, &d, id = q.id, session = d.session](const std::string&) {
        if (session != d.session) return;
        d.rendering.erase(id), d.progress.erase(id), d.failed.insert(id);
        retry_ = [&d, id] { d.failed.erase(id); };
    });
    return false;
}

void App::stretchEnsureRendered() {
    if (!hasProject_) return;
    for (const auto& t : project_.tracks)
        for (const auto& c : t.clips) {
            if (c.stretch.empty()) continue;
            DerivedRequest q{c.stretch.stretchedMediaId, c.stretch.sourceMediaId, "Estirando", "_estirado",
                             "No se pudo estirar", 3, {remote::Recipe::Stretch, c, nullptr}, {}};
            derivedReady(stretch_, std::move(q));
        }
}

// El audio de la cancion que no esta en ningun archivo: una toma que no cupo al grabarla, o uno que ya no esta en su sitio (se ha cambiado de
// nombre la carpeta, se ha quitado el USB) pero sigue en la memoria. Se escribe dentro de la cancion que se guarda, cada uno en su archivo.
// Y en el navegador, lo que se ha quedado en la carpeta de paso, que no se guarda. Devuelve los que no se han podido escribir, y en 'why' por que.
std::vector<std::string> App::bringMediaBack(const std::string& projectDirUtf8, std::string& why) {
    std::error_code ec;
    const fs::path home = pathFromUtf8(projectDirUtf8), dir = home / "Audio" / "Originals", canonHome = fs::weakly_canonical(home, ec);
    const auto inside = [&](const fs::path& p) {
        const std::string rel = relativeGeneric(fs::weakly_canonical(p, ec), canonHome);
        return !rel.empty() && rel.rfind("..", 0) != 0;
    };
    std::vector<std::string> homeless;
    size_t back = 0;
    std::set<std::string> ids;
    for (const std::string& id : mediaInUse(project_)) ids.insert(id);
    for (const auto& [id, m] : pool_.items())
        if (m->pendingWrite && !m->derived) ids.insert(id);
    for (const std::string& id : ids) {
        const auto m = pool_.get(id);
        if (!m || !m->buffer || m->path.empty()) continue;
        const fs::path now = pathFromUtf8(m->path);
        const bool there = fs::exists(now, ec);
        if (m->derived) {  // derivedFlushPending lo escribe otra vez
            if (!there) m->pendingWrite = true;
            continue;
        }
        if (there && !m->pendingWrite) {
            if (!platform::kIsWeb || m->path.rfind(platform::kArrivals, 0) != 0) continue;
            fs::create_directories(dir, ec);
            const fs::path to = uniquePath(dir / now.filename());
            fs::rename(now, to, ec);
            if (!ec) m->path = pathToUtf8(to);
            else homeless.push_back(m->name), why = ec.message();
            continue;
        }
        // Una toma a medias sigue en su archivo si es de esta cancion. Lo demas, en uno libre: se escribe ya, para que el siguiente no elija el mismo.
        const bool own = there && inside(now);
        fs::create_directories(own ? now.parent_path() : dir, ec);
        const fs::path to = own ? now : uniquePath(dir / pathFromUtf8(sanitizeFileName(pathToUtf8(now.stem())) + ".wav"));
        std::string e;
        if (!writeWav(to, *m->buffer, WavWriteOptions{WavFormat::Float32, false}, e)) {
            homeless.push_back(m->name);
            why = e;
            continue;
        }
        back += m->pendingWrite ? 0 : 1;
        m->path = pathToUtf8(to);
        m->pendingWrite = false;
        m->stamp = fileStamp(to);
    }
    if (back) toast((back == 1 ? std::string("Un audio ya no estaba en su sitio: se ha guardado otra vez") : std::to_string(back) + " audios ya no estaban en su sitio: se han guardado otra vez") + " con la canción.", kYellow, 10);
    return homeless;
}

void App::derivedFlushPending(const std::string& projectDirUtf8) {
    const auto used = referencedMedia(project_);
    const fs::path dir = pathFromUtf8(projectDirUtf8) / "Audio" / "Edited";
    bool made = false;
    for (auto& [id, m] : pool_.items()) {
        if (!m->pendingWrite || !m->buffer || !m->derived || !used.count(id)) continue;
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
            toast("No se pudo escribir " + m->name + ": " + err + ". Se volverá a calcular al abrir.", kYellow, 8);
        }
    }
}

}  // namespace surge
