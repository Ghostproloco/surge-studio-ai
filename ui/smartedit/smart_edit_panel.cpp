// SURGE · Edicion inteligente (1.8): quitar silencios, bajar respiraciones, dividir por golpes (y cuantizar),
// recortar hasta el primer golpe y alinear dobles con la voz guia. Ventana, acciones y vista previa.
//
// Todo trabaja sobre clips de audio: divide, quita, mueve o cambia la ganancia de clips (se deshace con
// Ctrl+Z). Alinear crea un audio nuevo (carpeta Audio/Alineados del proyecto) y el original sigue en el disco.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "engine/rendering/render_graph.h"
#include "services/export/exporter.h"
#include "services/export/wav_writer.h"
#include "services/jobs/job_manager.h"
#include "services/projects/project_io.h"
#include "services/smartedit/smart_edit.h"
#include "services/util/paths.h"
#include "services/vocal/vocal_analysis.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;
using smartedit::Range;

namespace {

constexpr double kPreMs = 3.0;  // margen antes de cada golpe al dividir (no cortar el ataque)

std::string plural(size_t n, const char* one, const char* many) {
    return std::to_string(n) + " " + (n == 1 ? one : many);
}

// Audio del clip tal como suena (sin ganancia ni fundidos), mezclado a mono.
bool clipMono(const App& app, const Clip& c, std::vector<float>& out, int& sr) {
    auto m = app.pool_.get(c.mediaId);
    if (!m || !m->buffer || c.midi) return false;
    sr = m->buffer->sampleRate;
    out = smartedit::monoOf(*m->buffer, c.offset, c.length);
    return true;
}

int64_t mediaFramesOf(const App& app, const std::string& mediaId) {
    auto m = app.pool_.get(mediaId);
    return m && m->buffer ? m->buffer->frames : 0;
}

smartedit::SilenceOptions silenceOptions(const App::SmartEditUi& S) {
    smartedit::SilenceOptions o;
    o.thresholdDb = S.silAuto ? 0.0f : std::min(-1.0f, S.silDb);
    o.minSilenceMs = S.silMinMs;
    o.preMs = S.silPreMs;
    o.postMs = S.silPostMs;
    return o;
}

smartedit::TransientOptions transientOptions(const App::SmartEditUi& S) {
    smartedit::TransientOptions o;
    o.sensitivity = S.sens;
    o.minGapMs = S.minGapMs;
    return o;
}

// Clips con varias tomas del mismo grupo: dividirlos rompe el comping.
bool isMultiTake(const Track& t, const Clip& c) {
    if (c.takeGroup.empty()) return false;
    for (const Clip& o : t.clips)
        if (o.id != c.id && o.takeGroup == c.takeGroup) return true;
    return false;
}

fs::path outputDir(const App& app, const char* sub) {
    if (!app.projectDir().empty()) return pathFromUtf8(app.projectDir()) / "Audio" / sub;
    return (app.settings_.projectsDir.empty() ? defaultDocumentsDirectory() : pathFromUtf8(app.settings_.projectsDir)) /
           "Grabaciones";
}

void say(App& app, const std::string& text, unsigned color) {
    app.smart_.status = text;
    app.smart_.statusColor = color;
    app.toast(text, color, 5);
}

}  // namespace

std::vector<std::string> App::smartTargets(std::string& error) const {
    std::vector<std::string> ids;
    auto okClip = [&](const Track& t, const Clip& c) { return !c.midi && !t.isInstrument() && !isMultiTake(t, c); };
    bool skippedTakes = false;
    // Seleccion (en ordenes de PRODUCER, solo la de la pista seleccionada).
    for (const auto& id : selectedClipIds()) {
        Track* owner = nullptr;
        const Clip* c = const_cast<Project&>(project_).findClip(id, &owner);
        if (!c || !owner) continue;
        if (smart_.fromCommand && owner->id != selectedTrack_) continue;
        if (okClip(*owner, *c)) ids.push_back(id);
        else if (isMultiTake(*owner, *c)) skippedTakes = true;
    }
    if (ids.empty()) {
        if (const Track* t = project_.findTrack(selectedTrack_)) {
            for (const Clip& c : t->clips) {
                if (okClip(*t, c)) ids.push_back(c.id);
                else if (isMultiTake(*t, c)) skippedTakes = true;
            }
            if (ids.empty() && !skippedTakes)
                error = t->isInstrument() ? "'" + t->name + "' es una pista de instrumento: esto es para audio"
                                          : "'" + t->name + "' no tiene clips de audio";
        } else {
            error = "Selecciona un clip de audio o una pista";
        }
    }
    if (ids.empty() && skippedTakes)
        error = "Los clips con varias tomas no se dividen (romperia el comping): elige la toma o aplana el comping antes";
    return ids;
}

void App::smartPreview(const std::string& clipId) {
    auto& S = smart_;
    S.previewClip.clear();
    S.colMin.clear();
    S.colMax.clear();
    S.sound.clear();
    S.breaths.clear();
    S.hits.clear();
    S.breathsReady = false;
    const Clip* c = project_.findClip(clipId);
    if (!c) return;
    std::vector<float> x;
    int sr = 0;
    if (!clipMono(*this, *c, x, sr)) return;
    S.previewClip = clipId;
    S.previewLen = int64_t(x.size());
    const int cols = 600;
    S.colMin.assign(cols, 0.0f);
    S.colMax.assign(cols, 0.0f);
    for (int k = 0; k < cols; ++k) {
        const size_t a = size_t(double(k) / cols * double(x.size())), b = size_t(double(k + 1) / cols * double(x.size()));
        float lo = 0, hi = 0;
        for (size_t i = a; i < b && i < x.size(); ++i) lo = std::min(lo, x[i]), hi = std::max(hi, x[i]);
        S.colMin[size_t(k)] = lo;
        S.colMax[size_t(k)] = hi;
    }
    S.sound = smartedit::soundRegions(x.data(), int64_t(x.size()), sr, silenceOptions(S), &S.usedThr);
    S.hits = smartedit::transients(x.data(), int64_t(x.size()), sr, transientOptions(S));
    // Respiraciones: analisis de voz completo, en segundo plano.
    auto data = std::make_shared<std::vector<float>>(std::move(x));
    const std::string pid = project_.id;
    jobs_.submit("Buscando respiraciones", [this, data, sr, clipId, pid](Job& job) -> std::function<void()> {
        auto br = std::make_shared<std::vector<Range>>(smartedit::breaths(data->data(), int64_t(data->size()), sr, &job.cancel));
        return [this, br, clipId, pid]() {
            if (!hasProject_ || project_.id != pid || smart_.previewClip != clipId) return;
            smart_.breaths = *br;
            smart_.breathsReady = true;
        };
    });
}

bool App::smartStripSilence(std::string& error, std::string& done) {
    const auto ids = smartTargets(error);
    if (ids.empty()) return false;
    beginEdit("Quitar silencios");
    size_t pieces = 0, touched = 0;
    double removedSec = 0;
    for (const auto& id : ids) {
        const Clip* c = project_.findClip(id);
        std::vector<float> x;
        int sr = 0;
        if (!c || !clipMono(*this, *c, x, sr)) continue;
        const auto keep = smartedit::soundRegions(x.data(), int64_t(x.size()), sr, silenceOptions(smart_));
        if (keep.empty()) continue;  // todo silencio: no se toca (mejor que borrar un clip entero sin avisar)
        int64_t kept = 0;
        for (auto& r : keep) kept += r.length();
        if (keep.size() == 1 && keep[0].start == 0 && keep[0].end == int64_t(x.size())) continue;
        removedSec += double(int64_t(x.size()) - kept) / sr;
        const auto out = smartedit::keepRegions(project_, id, keep, int64_t(0.005 * sr));
        pieces += out.size();
        ++touched;
    }
    endEdit();
    if (touched == 0) {
        error = "No hay silencios que quitar con estos ajustes";
        return false;
    }
    char b[200];
    std::snprintf(b, sizeof b, "Silencios quitados: %.1f s en %s (quedan %s)", removedSec,
                  plural(touched, "clip", "clips").c_str(), plural(pieces, "trozo", "trozos").c_str());
    done = b;
    if (!smart_.previewClip.empty()) smartPreview(smart_.previewClip);
    return true;
}

void App::smartNext() {
    if (smart_.running || smart_.queue.empty()) return;
    auto f = std::move(smart_.queue.front());
    smart_.queue.erase(smart_.queue.begin());
    f();
}

bool App::smartBreaths(float db, bool remove, std::string& error, const std::vector<std::string>* given) {
    const auto ids = given ? *given : smartTargets(error);
    if (ids.empty()) return false;
    if (smart_.running) {
        const bool fc = smart_.fromCommand;
        smart_.queue.push_back([this, ids, db, remove, fc]() {
            std::string e;
            smart_.fromCommand = fc;
            if (!smartBreaths(db, remove, e, &ids)) {
                say(*this, e, kYellow);
                if (fc) producerSay("No pude tocar las respiraciones: " + e, kRed);
            }
            smart_.fromCommand = false;
            smartNext();
        });
        return true;
    }
    struct Item {
        std::string id;
        int64_t start, offset, length;
        std::vector<float> x;
        int sr;
    };
    auto items = std::make_shared<std::vector<Item>>();
    for (const auto& id : ids) {
        const Clip* c = project_.findClip(id);
        Item it{id, 0, 0, 0, {}, 0};
        if (!c || !clipMono(*this, *c, it.x, it.sr)) continue;
        it.start = c->start;
        it.offset = c->offset;
        it.length = c->length;
        items->push_back(std::move(it));
    }
    auto& S = smart_;
    S.running = true;
    S.runningWhat = "buscando respiraciones";
    S.progress = std::make_shared<std::atomic<double>>(0.0);
    S.cancel = std::make_shared<std::atomic<bool>>(false);
    auto prog = S.progress;
    auto cancel = S.cancel;
    const std::string pid = project_.id;
    const bool fromCmd = S.fromCommand;
    jobs_.submit("Respiraciones", [=, this](Job& job) -> std::function<void()> {
        auto found = std::make_shared<std::vector<std::vector<Range>>>();
        for (size_t i = 0; i < items->size(); ++i) {
            if (job.cancel.load()) cancel->store(true);
            if (cancel->load()) break;
            auto& it = (*items)[i];
            found->push_back(smartedit::breaths(it.x.data(), int64_t(it.x.size()), it.sr, cancel.get()));
            prog->store(double(i + 1) / double(items->size()));
            job.progress.store(prog->load());
        }
        return [this, items, found, cancel, pid, db, remove, fromCmd]() {
            smart_.running = false;
            struct Next {
                App* a;
                ~Next() { a->smartNext(); }
            } next{this};
            auto fail = [&](const std::string& e) {
                say(*this, e, kYellow);
                if (fromCmd) producerSay("No pude tocar las respiraciones: " + e, kRed);
            };
            if (!hasProject_ || project_.id != pid || cancel->load()) return fail("Cancelado");
            size_t total = 0, changed = 0;
            beginEdit(remove ? "Quitar respiraciones" : "Bajar respiraciones");
            for (size_t i = 0; i < found->size() && i < items->size(); ++i) {
                const auto& it = (*items)[i];
                const Clip* c = project_.findClip(it.id);
                // Si el clip ha cambiado mientras se buscaba, no se toca.
                if (!c || c->start != it.start || c->offset != it.offset || c->length != it.length) continue;
                total += (*found)[i].size();
                changed += size_t(smartedit::attenuateRanges(project_, it.id, (*found)[i], db, remove,
                                                             int64_t(0.01 * it.sr)));
            }
            endEdit();
            if (changed == 0) return fail(total ? "Los clips han cambiado mientras se buscaba" : "No se han encontrado respiraciones");
            char b[160];
            if (remove)
                std::snprintf(b, sizeof b, "%s quitadas", plural(changed, "respiracion", "respiraciones").c_str());
            else
                std::snprintf(b, sizeof b, "%s bajadas %.0f dB", plural(changed, "respiracion", "respiraciones").c_str(), -db);
            say(*this, b, kGreen);
            if (fromCmd) producerSay(b, kGreen);
            if (!smart_.previewClip.empty()) smartPreview(smart_.previewClip);
        };
    }, [this](const std::string&) { smart_.running = false; });
    return true;
}

bool App::smartSplit(bool quantize, std::string& error, std::string& done) {
    const auto ids = smartTargets(error);
    if (ids.empty()) return false;
    const double grid = double(snapStep());
    if (quantize && grid <= 1.0) {
        error = "Elige una rejilla (Ajuste) para cuantizar";
        return false;
    }
    beginEdit(quantize ? "Dividir por golpes y cuantizar" : "Dividir por golpes");
    size_t hits = 0, clips = 0;
    int moved = 0;
    for (const auto& id : ids) {
        const Clip* c = project_.findClip(id);
        std::vector<float> x;
        int sr = 0;
        if (!c || !clipMono(*this, *c, x, sr)) continue;
        const auto tr = smartedit::transients(x.data(), int64_t(x.size()), sr, transientOptions(smart_));
        if (tr.empty()) continue;
        const auto pre = int64_t(kPreMs * sr / 1000.0);
        const auto pieces = smartedit::splitAt(project_, id, tr, pre, int64_t(0.002 * sr));
        hits += tr.size();
        ++clips;
        if (quantize) {
            // El primer trozo solo se cuantiza si empieza con un golpe.
            std::vector<std::string> q(pieces.begin() + (tr.front() <= pre ? 0 : 1), pieces.end());
            moved += smartedit::quantizeSlices(project_, q, pre, grid, smart_.quantStrength,
                                               [this](const std::string& m) { return mediaFramesOf(*this, m); },
                                               int64_t(0.002 * sr));
        }
    }
    endEdit();
    if (clips == 0) {
        error = "No se han encontrado golpes (sube la sensibilidad)";
        return false;
    }
    done = plural(hits, "golpe", "golpes") + " en " + plural(clips, "clip", "clips") +
           (quantize ? ", " + std::to_string(moved) + " movidos a la rejilla" : "");
    if (!smart_.previewClip.empty() && project_.findClip(smart_.previewClip)) smartPreview(smart_.previewClip);
    return true;
}

bool App::smartTrimStart(std::string& error, std::string& done) {
    const auto ids = smartTargets(error);
    if (ids.empty()) return false;
    beginEdit("Recortar hasta el primer golpe");
    int n = 0;
    for (const auto& id : ids) {
        const Clip* c = project_.findClip(id);
        std::vector<float> x;
        int sr = 0;
        if (!c || !clipMono(*this, *c, x, sr)) continue;
        const auto tr = smartedit::transients(x.data(), int64_t(x.size()), sr, transientOptions(smart_));
        const auto pre = int64_t(kPreMs * sr / 1000.0);
        if (tr.empty() || tr.front() <= pre) continue;
        if (edit::trimClipStart(project_, id, c->start + tr.front() - pre, mediaFramesOf(*this, c->mediaId))) ++n;
    }
    endEdit();
    if (n == 0) {
        error = "Nada que recortar: los clips ya empiezan en su primer golpe";
        return false;
    }
    done = plural(size_t(n), "clip recortado", "clips recortados") + " hasta su primer golpe";
    return true;
}

bool App::smartAlign(const std::string& guideTrackId, std::string& error, const std::vector<std::string>* given) {
    auto& S = smart_;
    if (S.running) {
        const auto q = given ? *given : smartTargets(error);
        if (q.empty()) return false;
        const bool fc = S.fromCommand;
        S.queue.push_back([this, q, guideTrackId, fc]() {
            std::string e;
            smart_.fromCommand = fc;
            if (!smartAlign(guideTrackId, e, &q)) {
                say(*this, e, kYellow);
                if (fc) producerSay("No pude alinear: " + e, kRed);
            }
            smart_.fromCommand = false;
            smartNext();
        });
        return true;
    }
    const Track* guide = project_.findTrack(guideTrackId);
    if (!guide || guide->isInstrument()) {
        error = "Elige la pista guia (la voz principal)";
        return false;
    }
    auto ids = given ? *given : smartTargets(error);
    if (ids.empty()) return false;
    struct Item {
        std::string id;
        int64_t start, offset, length;
        std::shared_ptr<AudioBuffer> dub;
    };
    auto items = std::make_shared<std::vector<Item>>();
    size_t skipped = 0;
    for (const auto& id : ids) {
        Track* owner = nullptr;
        const Clip* c = project_.findClip(id, &owner);
        if (!c || !owner || owner->id == guideTrackId) continue;
        if (!c->tune.empty() || !c->restore.empty()) {
            ++skipped;  // dependen del audio de partida: primero se quita la afinacion o la restauracion
            continue;
        }
        auto m = pool_.get(c->mediaId);
        if (!m || !m->buffer) continue;
        auto d = std::make_shared<AudioBuffer>();
        d->allocate(m->buffer->numChannels(), c->length, m->buffer->sampleRate);
        for (int ch = 0; ch < d->numChannels(); ++ch)
            for (int64_t i = 0; i < c->length; ++i) {
                const int64_t k = c->offset + i;
                d->channels[size_t(ch)][size_t(i)] = k >= 0 && k < m->buffer->frames ? m->buffer->channels[size_t(ch)][size_t(k)] : 0.0f;
            }
        items->push_back({id, c->start, c->offset, c->length, d});
    }
    if (items->empty()) {
        error = skipped ? "Esos clips estan afinados o restaurados: quita la afinacion o la restauracion para alinearlos"
                        : "Elige un doble que no este en la pista guia";
        return false;
    }
    syncPluginStates(*this);
    Project solo = vocal::rawSoloProject(project_, guideTrackId);
    TrackSlots tmp;
    std::shared_ptr<RenderGraph> graph = buildRenderGraph(solo, pool_, tmp);
    S.running = true;
    S.runningWhat = "alineando";
    S.progress = std::make_shared<std::atomic<double>>(0.0);
    S.cancel = std::make_shared<std::atomic<bool>>(false);
    auto prog = S.progress;
    auto cancel = S.cancel;
    const fs::path dir = outputDir(*this, "Alineados");
    const std::string pid = project_.id, guideName = guide->name, stamp = timestampForFilename();
    const bool fromCmd = S.fromCommand;
    smartedit::AlignOptions opt;
    opt.strength = S.alignStrength;
    opt.maxShiftMs = S.alignMaxMs;
    jobs_.submit("Alineando dobles", [=, this](Job& job) -> std::function<void()> {
        struct Out {
            std::string id, path;
            std::shared_ptr<AudioBuffer> audio;
            double before = 0, after = 0;
        };
        auto outs = std::make_shared<std::vector<Out>>();
        auto err = std::make_shared<std::string>();
        for (size_t i = 0; i < items->size(); ++i) {
            if (job.cancel.load()) cancel->store(true);
            if (cancel->load()) break;
            const auto& it = (*items)[i];
            ExportProgress ep;
            auto raw = renderOffline(*graph, it.start, it.start + it.length, &ep);
            if (!raw) {
                *err = "No se pudo renderizar la guia";
                break;
            }
            const auto g = smartedit::monoOf(*raw, 0, it.length);
            std::atomic<double> p{0};
            auto r = smartedit::align(g.data(), it.length, *it.dub, opt, cancel.get(), &p);
            prog->store(double(i + 1) / double(items->size()));
            job.progress.store(prog->load());
            if (!r.ok) {
                if (!cancel->load()) *err = r.error;
                break;
            }
            std::error_code ec;
            fs::create_directories(dir, ec);
            const fs::path f = dir / pathFromUtf8(sanitizeFileName("Alineado con " + guideName + "_" + stamp + "_" +
                                                                   std::to_string(i + 1)) + ".wav");
            std::string we;
            if (!writeWav(f, *r.audio, WavWriteOptions{WavFormat::Float32, false}, we)) {
                *err = "No se pudo guardar " + pathToUtf8(f) + ": " + we;
                break;
            }
            outs->push_back({it.id, pathToUtf8(f), r.audio, r.beforeMs, r.afterMs});
        }
        return [this, items, outs, err, cancel, pid, fromCmd, guideName]() {
            smart_.running = false;
            struct Next {
                App* a;
                ~Next() { a->smartNext(); }
            } next{this};
            auto fail = [&](const std::string& e) {
                say(*this, e, kYellow);
                if (fromCmd) producerSay("No pude alinear: " + e, kRed);
            };
            if (!hasProject_ || project_.id != pid || cancel->load()) return fail("Cancelado");
            if (outs->empty()) return fail(err->empty() ? "No se ha alineado nada" : *err);
            beginEdit("Alinear dobles");
            double b = 0, a = 0;
            size_t n = 0;
            for (const auto& o : *outs) {
                Clip* c = project_.findClip(o.id);
                const Item* src = nullptr;
                for (const auto& it : *items)
                    if (it.id == o.id) src = &it;
                if (!c || !src || c->start != src->start || c->offset != src->offset || c->length != src->length) continue;
                auto m = std::make_shared<MediaItem>();
                m->id = newId();
                m->path = o.path;
                m->name = pathToUtf8(pathFromUtf8(o.path).filename());
                m->info.ok = true;
                m->info.sampleRate = o.audio->sampleRate;
                m->info.channels = o.audio->numChannels();
                m->info.frames = o.audio->frames;
                m->info.format = "wav";
                m->buffer = o.audio;
                m->peaks = std::make_shared<PeakCache>(m->buffer);
                pool_.add(m);
                c->mediaId = m->id;
                c->offset = 0;
                c->stretch = ClipStretch{};  // el audio alineado ya lleva dentro el estirado
                b += o.before;
                a += o.after;
                ++n;
            }
            endEdit();
            platform::persistStorage();
            if (n == 0) return fail("Los clips han cambiado mientras se alineaban");
            char msg[220];
            std::snprintf(msg, sizeof msg, "%s con '%s': desfase medio %.0f ms -> %.0f ms", plural(n, "clip alineado", "clips alineados").c_str(),
                          guideName.c_str(), b / double(n), a / double(n));
            say(*this, msg, kGreen);
            if (fromCmd) producerSay(msg, kGreen);
        };
    }, [this](const std::string&) { smart_.running = false; });
    return true;
}

// ---------------------------------------------------------------- Ventana

void drawSmartEdit(App& app) {
    auto& S = app.smart_;
    const float s = app.uiScale();
    if (!ui::beginTool("Edicion inteligente###smartedit", &app.showSmartEdit_, ImVec2(660 * s, 720 * s), ui::Icon::Scissors)) {
        ImGui::End();
        return;
    }
    ImGui::TextColored(vec(kViolet), "Edicion inteligente");
    ImGui::TextWrapped("Trabaja con los clips de audio seleccionados (o con todos los de la pista seleccionada). "
                       "Divide, quita, mueve o baja trozos de clip: todo se deshace con Ctrl+Z. Nada sale del ordenador.");
    if (!app.hasProject_) {
        ImGui::TextDisabled("Abre o crea un proyecto.");
        ImGui::End();
        return;
    }
    std::string err;
    const auto ids = app.smartTargets(err);
    if (ids.empty()) {
        ImGui::TextColored(vec(kYellow), "%s", err.c_str());
    } else {
        const Clip* c = app.project_.findClip(ids.front());
        ImGui::Text("%s: %s%s", ids.size() == 1 ? "Clip" : "Clips", c ? c->name.c_str() : "",
                    ids.size() > 1 ? (" y " + std::to_string(ids.size() - 1) + " mas").c_str() : "");
        ImGui::SameLine();
        if (ImGui::SmallButton("Analizar")) app.smartPreview(ids.front());
    }
    // ---- Vista previa ----
    if (!S.previewClip.empty() && app.project_.findClip(S.previewClip) && !S.colMin.empty()) {
        const float w = ImGui::GetContentRegionAvail().x, h = 90 * s;
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), col(kPanelHi), 4 * s);
        const double len = double(std::max<int64_t>(1, S.previewLen));
        auto xAt = [&](int64_t smp) { return p0.x + float(double(smp) / len) * w; };
        // Silencio (lo que no es sonido) en oscuro.
        int64_t prev = 0;
        for (const auto& r : S.sound) {
            if (r.start > prev) dl->AddRectFilled(ImVec2(xAt(prev), p0.y), ImVec2(xAt(r.start), p0.y + h), col(currentPalette().light ? kText2 : 0x000000, currentPalette().light ? 0.25f : 0.38f));
            prev = r.end;
        }
        if (prev < S.previewLen) dl->AddRectFilled(ImVec2(xAt(prev), p0.y), ImVec2(p0.x + w, p0.y + h), col(currentPalette().light ? kText2 : 0x000000, currentPalette().light ? 0.25f : 0.38f));
        for (const auto& r : S.breaths)
            dl->AddRectFilled(ImVec2(xAt(r.start), p0.y), ImVec2(xAt(r.end), p0.y + h), col(kCyan, 0.25f));
        const int cols = int(S.colMin.size());
        for (int k = 0; k < cols; ++k) {
            const float x = p0.x + (float(k) + 0.5f) / float(cols) * w;
            const float mid = p0.y + h * 0.5f;
            dl->AddLine(ImVec2(x, mid - S.colMax[size_t(k)] * h * 0.48f), ImVec2(x, mid - S.colMin[size_t(k)] * h * 0.48f),
                        col(kViolet, 0.85f), std::max(1.0f, w / float(cols)));
        }
        for (int64_t t : S.hits) dl->AddLine(ImVec2(xAt(t), p0.y), ImVec2(xAt(t), p0.y + h), col(kYellow, 0.9f), 1.0f);
        ImGui::Dummy(ImVec2(w, h));
        ImGui::TextDisabled("Oscuro = silencio que se quitaria (umbral %.0f dBFS) · Azul = respiraciones%s · Lineas = golpes (%zu)",
                            S.usedThr, S.breathsReady ? (" (" + std::to_string(S.breaths.size()) + ")").c_str() : " (buscando...)",
                            S.hits.size());
    }
    ImGui::Separator();
    const bool busy = S.running;
    auto act = [&](bool ok, const std::string& e, const std::string& done) {
        if (ok && !done.empty()) say(app, done, kGreen);
        else if (!ok) say(app, e, kYellow);
    };

    // ---- Silencios ----
    ImGui::TextColored(vec(kCyan), "Silencios");
    ImGui::Checkbox("Umbral automatico", &S.silAuto);
    if (!S.silAuto) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(160 * s);
        ImGui::SliderFloat("Umbral", &S.silDb, -80.0f, -10.0f, "%.0f dBFS");
    }
    ImGui::SetNextItemWidth(160 * s);
    ImGui::SliderFloat("Silencio minimo", &S.silMinMs, 50.0f, 2000.0f, "%.0f ms");
    ImGui::SameLine();
    helpMarker("Los silencios mas cortos se dejan (pausas entre palabras).");
    ImGui::SetNextItemWidth(160 * s);
    ImGui::SliderFloat("Margen antes", &S.silPreMs, 0.0f, 200.0f, "%.0f ms");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(160 * s);
    ImGui::SliderFloat("Margen despues", &S.silPostMs, 0.0f, 500.0f, "%.0f ms");
    ImGui::BeginDisabled(ids.empty());
    if (ImGui::Button("Quitar silencios")) {
        std::string e, d;
        act(app.smartStripSilence(e, d), e, d);
    }
    ImGui::EndDisabled();
    ImGui::Separator();

    // ---- Respiraciones ----
    ImGui::TextColored(vec(kCyan), "Respiraciones");
    ImGui::SetNextItemWidth(160 * s);
    ImGui::SliderFloat("Bajarlas", &S.breathDb, -30.0f, -3.0f, "%.0f dB");
    ImGui::BeginDisabled(ids.empty() || busy);
    if (ImGui::Button("Bajar respiraciones")) {
        std::string e;
        S.fromCommand = false;
        if (!app.smartBreaths(S.breathDb, false, e)) say(app, e, kYellow);
    }
    ImGui::SameLine();
    if (ImGui::Button("Quitar respiraciones")) {
        std::string e;
        S.fromCommand = false;
        if (!app.smartBreaths(0, true, e)) say(app, e, kYellow);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    helpMarker("Tramos sin tono de 120 a 900 ms entre frases, por encima del ruido y por debajo de la voz (el detector de Voz "
               "inteligente). Cada respiracion pasa a ser un trozo de clip con su ganancia y fundidos de 10 ms.");
    ImGui::Separator();

    // ---- Golpes (transitorios) ----
    ImGui::TextColored(vec(kCyan), "Golpes (transitorios)");
    ImGui::SetNextItemWidth(160 * s);
    ImGui::SliderFloat("Sensibilidad", &S.sens, 0.0f, 1.0f, "%.2f");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(160 * s);
    ImGui::SliderFloat("Separacion minima", &S.minGapMs, 20.0f, 500.0f, "%.0f ms");
    ImGui::BeginDisabled(ids.empty());
    if (ImGui::Button("Dividir en cada golpe")) {
        std::string e, d;
        act(app.smartSplit(false, e, d), e, d);
    }
    ImGui::SameLine();
    char qlabel[96];
    std::snprintf(qlabel, sizeof qlabel, "Dividir y cuantizar (%s)", snapModeName(app.snap_));
    if (ImGui::Button(qlabel)) {
        std::string e, d;
        act(app.smartSplit(true, e, d), e, d);
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110 * s);
    float pct = S.quantStrength * 100.0f;
    if (ImGui::SliderFloat("Fuerza", &pct, 10.0f, 100.0f, "%.0f %%")) S.quantStrength = pct / 100.0f;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("100 %% = justo en la rejilla; menos = solo se acerca");
    if (ImGui::Button("Recortar el principio hasta el primer golpe")) {
        std::string e, d;
        act(app.smartTrimStart(e, d), e, d);
    }
    ImGui::EndDisabled();
    ImGui::Separator();

    // ---- Alinear dobles ----
    ImGui::TextColored(vec(kCyan), "Alinear dobles");
    {
        const Track* g = app.project_.findTrack(S.guideTrack);
        if (!g)
            for (const auto& t : app.project_.tracks)
                if (t.role == TrackRole::LeadVocal && !t.isInstrument()) {
                    S.guideTrack = t.id;
                    g = &t;
                    break;
                }
        ImGui::SetNextItemWidth(220 * s);
        if (ui::beginCombo("Pista guia", g ? g->name.c_str() : "(elige la voz principal)")) {
            for (const auto& t : app.project_.tracks) {
                if (t.isInstrument() || t.clips.empty()) continue;
                if (ImGui::Selectable(t.name.c_str(), t.id == S.guideTrack)) S.guideTrack = t.id;
            }
            ImGui::EndCombo();
        }
        ImGui::SetNextItemWidth(160 * s);
        ImGui::SliderFloat("Cuanto", &S.alignStrength, 0.1f, 1.0f, "%.2f");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(160 * s);
        ImGui::SliderFloat("Desfase maximo", &S.alignMaxMs, 30.0f, 250.0f, "%.0f ms");
        ImGui::BeginDisabled(ids.empty() || busy || !g);
        if (ImGui::Button("Alinear con la guia")) {
            std::string e;
            S.fromCommand = false;
            if (!app.smartAlign(S.guideTrack, e)) say(app, e, kYellow);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        helpMarker("Compara el espectro de la guia y del doble cada 10 ms (DTW) y mueve el doble en el tiempo para que "
                   "sus silabas caigan con las de la guia. No cambia el tono. Crea un audio nuevo (Audio/Alineados); el "
                   "original sigue en el disco y Ctrl+Z vuelve a el.");
    }
    if (busy) {
        ImGui::ProgressBar(S.progress ? float(S.progress->load()) : 0.0f, ImVec2(-90 * s, 0), S.runningWhat.c_str());
        ImGui::SameLine();
        if (ImGui::Button("Cancelar") && S.cancel) S.cancel->store(true);
    }
    if (!S.status.empty()) ImGui::TextColored(vec(S.statusColor), "%s", S.status.c_str());
    ImGui::End();
}

}  // namespace surge
