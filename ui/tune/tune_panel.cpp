// SURGE TUNE: editor de afinacion nota a nota (fase 7).
//
// Flujo: se analiza la region del clip (altura y notas), el usuario mueve las notas y
// cada cambio se guarda en el clip (con deshacer). El audio afinado es un derivado de
// esos datos: su id depende del contenido (tune::tuneMediaId) y se calcula en segundo
// plano cuando falta. Mientras tanto el clip sigue sonando con la version anterior.
// Al guardar el proyecto, las versiones en uso se escriben en Audio/Edited.

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "dsp/analysis/peak_cache.h"
#include "services/projects/project_io.h"
#include "services/tune/clip_tune.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "services/util/paths.h"
#include "ui/theme/theme.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;

namespace {

// Region que analiza el editor: la afinada si el clip ya lo esta; si no, el tramo del clip.
void regionOf(const Clip& c, std::string& media, int64_t& off, int64_t& len) {
    if (!c.tune.empty()) {
        media = c.tune.sourceMediaId;
        off = c.tune.sourceOffset;
        len = c.tune.length;
    } else {
        media = c.mediaId;
        off = c.offset;
        len = c.length;
    }
}

bool regionMatches(const App::TuneUi& t, const std::string& media, int64_t off, int64_t len) {
    return t.track && t.anMedia == media && t.anOffset == off && t.anLength == len;
}

}  // namespace

// Medios en uso por el proyecto (los que suenan, los originales y las versiones afinadas
// o restauradas).
std::set<std::string> referencedMedia(const Project& p) {
    std::set<std::string> r;
    for (auto& t : p.tracks)
        for (auto& c : t.clips) {
            r.insert(c.mediaId);
            if (!c.tune.empty()) {
                r.insert(c.tune.sourceMediaId);
                r.insert(c.tune.tunedMediaId);
            }
            if (!c.restore.empty()) {
                r.insert(c.restore.sourceMediaId);
                r.insert(c.restore.restoredMediaId);
            }
        }
    return r;
}

namespace {

std::string centsText(float midi) {
    const float r = std::round(midi);
    const int cents = int(std::lround((midi - r) * 100.0f));
    char buf[64];
    std::snprintf(buf, sizeof buf, "%s %+d cents", pitch::noteName(r).c_str(), cents);
    return buf;
}

}  // namespace

// ---------------------------------------------------------------------------
// Estado y trabajos
// ---------------------------------------------------------------------------

void App::tuneReset() {
    const int s = tune_.session + 1;
    tune_ = TuneUi();
    tune_.session = s;
}

void App::tuneOpen(const std::string& clipId, bool show) {
    Clip* c = project_.findClip(clipId);
    if (!c) return;
    if (c->midi) {
        if (show) toast("SURGE TUNE afina audio; las notas MIDI se editan en el piano roll", kYellow, 5);
        return;
    }
    auto src = pool_.get(c->tune.empty() ? c->mediaId : c->tune.sourceMediaId);
    if (!src || !src->buffer) {
        if (show) toast("El audio de este clip aun no esta disponible", kYellow, 5);
        return;
    }
    if (tune_.clipId != clipId) {
        tune_.clipId = clipId;
        tune_.sel.clear();
        tune_.fitPending = true;
        tune_.interacting = tune_.dragging = false;
    }
    if (show) {
        showTune_ = true;
        ImGui::SetWindowFocus("SURGE TUNE###tune");
    }
}

void App::tuneAnalyze() {
    Clip* c = project_.findClip(tune_.clipId);
    if (!c) return;
    std::string media;
    int64_t off = 0, len = 0;
    regionOf(*c, media, off, len);
    auto src = pool_.get(media);
    if (!src || !src->buffer || len <= 0) return;
    tune_.analyzing = true;
    tune_.error.clear();
    auto prog = std::make_shared<std::atomic<float>>(0.0f);
    tune_.anProgress = prog;
    const int session = tune_.session;
    AudioBufferPtr buf = src->buffer;
    jobs_.submit("SURGE TUNE: analizando " + src->name,
                 [this, buf, media, off, len, session, prog](Job& job) -> std::function<void()> {
                     auto an = std::make_shared<tune::Analysis>();
                     const bool ok = tune::analyzeRegion(*buf, off, len, *an, [&](float f) {
                         prog->store(f);
                         job.progress.store(f);
                         return !job.cancel.load();
                     });
                     return [this, an, ok, media, off, len, session]() {
                         if (session != tune_.session) return;
                         tune_.analyzing = false;
                         tune_.anMedia = media;
                         tune_.anOffset = off;
                         tune_.anLength = len;
                         tune_.track = std::make_shared<const pitch::Track>(std::move(an->track));
                         tune_.detected = an->notes;
                         tune_.keyGuess = an->key;
                         tune_.fitPending = true;
                         tune_.sel.clear();
                         if (!ok) {
                             tune_.error = "Analisis cancelado";
                             return;
                         }
                         ClipTune d;
                         d.sourceMediaId = media;
                         d.sourceOffset = off;
                         d.length = len;
                         int key = 0;
                         pitch::Scale sc = pitch::Scale::Major;
                         if (pitch::parseKey(project_.key, key, sc)) {
                             d.key = key;
                             d.scale = int(sc);
                         } else if (an->key.ok) {
                             d.key = an->key.key;
                             d.scale = int(an->key.scale);
                         }
                         d.notes = tune::toTuneNotes(an->notes);
                         tune_.draft = d;
                         if (an->notes.empty()) tune_.error = "No se han encontrado notas con tono en este clip.";
                     };
                 });
}

void App::tuneCommit(const ClipTune& next, const std::string& label) {
    Clip* c = project_.findClip(tune_.clipId);
    if (!c) return;
    if (c->tune.empty()) {
        // Primera afinacion: la region es la analizada; empieza sonando el original y pasa a
        // la version afinada en cuanto esta calculada (sin silencios).
        if (!regionMatches(tune_, c->mediaId, c->offset, c->length)) return;
        ClipTune t = next;
        t.sourceMediaId = c->mediaId;
        t.sourceOffset = tune_.anOffset;
        t.length = tune_.anLength;
        t.active = false;
        t.tunedMediaId = tune::tuneMediaId(t);
        beginEdit(label);
        c = project_.findClip(tune_.clipId);
        c->tune = t;
        tune_.activateOnRender.insert(c->id);
        endEdit();
        return;
    }
    beginEdit(label);
    c = project_.findClip(tune_.clipId);
    ClipTune& t = c->tune;
    t.key = next.key;
    t.scale = next.scale;
    t.amount = next.amount;
    t.flatten = next.flatten;
    t.transitionMs = next.transitionMs;
    t.notes = next.notes;
    endEdit();  // el id afinado se actualiza cuando termina el calculo (tuneEnsureRendered)
}

void App::tuneEnsureRendered() {
    if (!hasProject_) return;
    bool changed = false;
    for (auto& tr : project_.tracks)
        for (auto& c : tr.clips) {
            if (c.tune.empty()) continue;
            const std::string want = tune::tuneMediaId(c.tune);
            auto m = pool_.get(want);
            if (m && m->buffer) {
                if (c.tune.tunedMediaId != want) {
                    c.tune.tunedMediaId = want;
                    if (c.tune.active) c.mediaId = want;
                    changed = true;
                }
                if (!c.tune.active && tune_.activateOnRender.erase(c.id) > 0) {
                    edit::setClipTuneActive(project_, c.id, true);
                    changed = true;
                }
                continue;
            }
            if (tune_.rendering.count(want) || tune_.failed.count(want)) continue;
            auto src = pool_.get(c.tune.sourceMediaId);
            if (!src || !src->buffer) continue;
            // Lanzar el calculo.
            auto prog = std::make_shared<std::atomic<float>>(0.0f);
            tune_.rendering.insert(want);
            tune_.renderProgress[want] = prog;
            std::shared_ptr<const pitch::Track> track =
                regionMatches(tune_, c.tune.sourceMediaId, c.tune.sourceOffset, c.tune.length) ? tune_.track : nullptr;
            AudioBufferPtr buf = src->buffer;
            ClipTune tu = c.tune;
            const std::string name = src->name;
            const int session = tune_.session;
            jobs_.submit("SURGE TUNE: calculando " + name,
                         [this, buf, tu, track, want, name, session, prog](Job& job) -> std::function<void()> {
                             auto out = tune::renderTuned(*buf, tu, track.get(), [&](float f) {
                                 prog->store(f);
                                 job.progress.store(f);
                                 return !job.cancel.load();
                             });
                             AudioBufferPtr res = out;
                             auto peaks = res ? std::make_shared<PeakCache>(res) : nullptr;
                             const bool cancelled = job.cancel.load();
                             return [this, res, peaks, want, name, session, cancelled]() {
                                 if (session != tune_.session) return;
                                 tune_.rendering.erase(want);
                                 tune_.renderProgress.erase(want);
                                 if (!res) {
                                     if (!cancelled) {
                                         tune_.failed.insert(want);
                                         toast("SURGE TUNE: no se pudo calcular la afinacion de " + name, kRed, 8);
                                     }
                                     return;
                                 }
                                 auto item = pool_.get(want);
                                 if (!item) {
                                     item = std::make_shared<MediaItem>();
                                     item->id = want;
                                     pool_.add(item);
                                 }
                                 item->name = pathToUtf8(pathFromUtf8(name).stem()) + "_afinado.wav";
                                 item->buffer = res;
                                 item->peaks = peaks;
                                 item->info.ok = true;
                                 item->info.sampleRate = res->sampleRate;
                                 item->info.channels = res->numChannels();
                                 item->info.frames = res->frames;
                                 item->missing = false;
                                 item->error.clear();
                                 item->derived = true;
                                 item->pendingWrite = true;
                                 // Liberar versiones viejas que ya no usa el proyecto (si deshaces
                                 // hasta ellas se vuelven a calcular).
                                 tune_.derivedOrder.erase(
                                     std::remove(tune_.derivedOrder.begin(), tune_.derivedOrder.end(), want),
                                     tune_.derivedOrder.end());
                                 tune_.derivedOrder.push_back(want);
                                 const auto used = referencedMedia(project_);
                                 int unused = 0;
                                 for (auto& id : tune_.derivedOrder)
                                     if (!used.count(id) && id != want) ++unused;
                                 for (auto it = tune_.derivedOrder.begin(); unused > 6 && it != tune_.derivedOrder.end();) {
                                     if (!used.count(*it) && *it != want) {
                                         auto old = pool_.get(*it);
                                         if (old && old->derived && old->pendingWrite) pool_.remove(*it);
                                         it = tune_.derivedOrder.erase(it);
                                         --unused;
                                     } else {
                                         ++it;
                                     }
                                 }
                                 republish();
                             };
                         });
        }
    if (changed) {
        dirty_ = true;
        republish();
    }
}

void App::tuneFlushPending(const std::string& projectDirUtf8) {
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
            toast("No se pudo escribir el audio afinado: " + err + ". Se volvera a calcular al abrir.", kYellow, 8);
        }
    }
}

// ---------------------------------------------------------------------------
// Ventana
// ---------------------------------------------------------------------------

void drawTune(App& app) {
    auto& T = app.tune_;
    const float s = app.uiScale();
    app.tuneFocused_ = false;
    ImGui::SetNextWindowSize(ImVec2(900 * s, 420 * s), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("SURGE TUNE###tune", &app.showTune_)) {
        ImGui::End();
        return;
    }
    app.tuneFocused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    Project& P = app.project_;

    // Sigue al clip elegido en la Playlist.
    if (app.hasProject_ && !T.dragging && !app.selectedClip_.empty() && app.selectedClip_ != T.clipId)
        app.tuneOpen(app.selectedClip_, false);

    Clip* c = (app.hasProject_ && !T.clipId.empty()) ? P.findClip(T.clipId) : nullptr;
    if (!c) {
        ImGui::TextColored(ImColor(col(kVioletHi)), "SURGE TUNE");
        ImGui::TextWrapped(
            "Afinacion nota a nota de una voz grabada. Elige un clip de voz en la Playlist "
            "(o clic derecho en el clip > Afinar con SURGE TUNE).");
        ImGui::TextDisabled("Funciona con voces solas (monofonicas). Un acorde o una mezcla no se afinan bien.");
        ImGui::End();
        return;
    }

    std::string media;
    int64_t off = 0, len = 0;
    regionOf(*c, media, off, len);
    auto src = app.pool_.get(media);
    if (!src || !src->buffer) {
        ImGui::TextWrapped("El audio original de \"%s\" no esta disponible (aun cargando o no encontrado).",
                           c->name.c_str());
        ImGui::End();
        return;
    }
    if (!T.analyzing && !regionMatches(T, media, off, len)) app.tuneAnalyze();
    if (T.analyzing || !regionMatches(T, media, off, len)) {
        ImGui::Text("Analizando la voz de \"%s\"...", c->name.c_str());
        ImGui::ProgressBar(T.anProgress ? T.anProgress->load() : 0.0f, ImVec2(300 * s, 0));
        ImGui::End();
        return;
    }

    const int sr = src->buffer->sampleRate;
    const pitch::Track& tr = *T.track;
    const bool tuned = !c->tune.empty();
    if (!T.interacting) T.work = tuned ? c->tune : T.draft;
    ClipTune& W = T.work;
    // Proteccion: notas fuera del analisis (datos de otra version) no se dibujan ni editan.
    const int nFrames = int(tr.size());

    auto commit = [&](const std::string& label) {
        app.tuneCommit(W, label);
        T.interacting = false;
    };
    auto targetIndices = [&]() {
        std::vector<int> idx;
        if (!T.sel.empty())
            for (int i : T.sel) {
                if (i >= 0 && i < int(W.notes.size())) idx.push_back(i);
            }
        else
            for (int i = 0; i < int(W.notes.size()); ++i) idx.push_back(i);
        return idx;
    };

    // ---- Barra superior ----
    ImGui::TextColored(ImColor(col(kVioletHi)), "%s", c->name.c_str());
    ImGui::SameLine();
    const std::string want = tuned ? tune::tuneMediaId(c->tune) : std::string();
    if (!tuned) {
        ImGui::TextDisabled("sin afinar: mueve una nota o usa \"Notas a la escala\"");
    } else if (T.rendering.count(want)) {
        auto it = T.renderProgress.find(want);
        ImGui::TextColored(ImColor(col(kYellow)), "Calculando... %d %%",
                           int(100 * (it != T.renderProgress.end() ? it->second->load() : 0.0f)));
    } else if (T.failed.count(want)) {
        ImGui::TextColored(ImColor(col(kRed)), "Error al calcular");
    } else {
        ImGui::TextColored(ImColor(col(c->tune.active ? kGreen : kText2)), c->tune.active ? "Suena: afinado" : "Suena: original");
    }

    ImGui::SetNextItemWidth(70 * s);
    if (ImGui::BeginCombo("##tkey", pitch::pitchClassName(W.key))) {
        for (int k = 0; k < 12; ++k)
            if (ImGui::Selectable(pitch::pitchClassName(k), k == W.key)) {
                W.key = k;
                if (tuned) commit("Tonalidad de afinacion");
                else T.draft.key = k;
            }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(150 * s);
    if (ImGui::BeginCombo("##tscale", pitch::scaleName(pitch::Scale(W.scale)))) {
        for (int k = 0; k < int(pitch::Scale::Count); ++k)
            if (ImGui::Selectable(pitch::scaleName(pitch::Scale(k)), k == W.scale)) {
                W.scale = k;
                if (tuned) commit("Escala de afinacion");
                else T.draft.scale = k;
            }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!T.keyGuess.ok);
    if (ImGui::Button("Detectar")) {
        W.key = T.keyGuess.key;
        W.scale = int(T.keyGuess.scale);
        if (tuned) commit("Tonalidad detectada");
        else {
            T.draft.key = W.key;
            T.draft.scale = W.scale;
        }
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", T.keyGuess.ok ? ("Parece " + pitch::keyName(T.keyGuess.key, T.keyGuess.scale) +
                                                 " (estimacion por las notas cantadas; comprueba con tu oido)").c_str()
                                              : "Hacen falta mas notas para estimar la tonalidad");
    ImGui::SameLine();
    ImGui::BeginDisabled(W.notes.empty());
    if (ImGui::Button(T.sel.empty() ? "Notas a la escala" : "Elegidas a la escala")) {
        for (int i : targetIndices())
            W.notes[size_t(i)].target = pitch::nearestInScale(W.notes[size_t(i)].center, W.key, pitch::Scale(W.scale));
        commit("Ajustar a la escala");
    }
    ImGui::SameLine();
    if (ImGui::Button(T.sel.empty() ? "Restablecer" : "Restablecer elegidas")) {
        for (int i : targetIndices()) W.notes[size_t(i)].target = W.notes[size_t(i)].center;
        commit("Restablecer notas");
    }
    ImGui::EndDisabled();
    if (tuned) {
        ImGui::SameLine();
        if (chipButton(c->tune.active ? "A/B: afinado" : "A/B: original", c->tune.active, kViolet,
                       ImVec2(ImGui::CalcTextSize("A/B: original").x + 16 * s, ImGui::GetFrameHeight()),
                       "Compara la version afinada con la original")) {
            app.beginEdit("Comparar afinacion");
            edit::setClipTuneActive(P, c->id, !c->tune.active);
            T.activateOnRender.erase(c->id);
            app.endEdit();
            c = P.findClip(T.clipId);
        }
        ImGui::SameLine();
        if (ImGui::Button("Quitar afinacion")) {
            app.beginEdit("Quitar afinacion");
            edit::removeClipTune(P, c->id);
            T.activateOnRender.erase(c->id);
            app.endEdit();
            ImGui::End();
            return;  // la region cambia: se vuelve a analizar
        }
    }

    // Parametros globales (se aplican al soltar).
    auto slider = [&](const char* label, float* v, float lo, float hi, const char* fmt, float mul, const char* what) {
        float x = *v * mul;
        ImGui::SetNextItemWidth(130 * s);
        if (ImGui::SliderFloat(label, &x, lo, hi, fmt)) {
            *v = x / mul;
            T.interacting = true;
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) commit(what);
        else if (ImGui::IsItemDeactivated()) T.interacting = false;
    };
    slider("Cantidad", &W.amount, 0, 100, "%.0f %%", 100.0f, "Cantidad de afinacion");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Cuanto se acerca el centro de cada nota a su objetivo");
    ImGui::SameLine();
    slider("Aplanar", &W.flatten, 0, 100, "%.0f %%", 100.0f, "Aplanar vibrato");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Reduce el movimiento dentro de cada nota (vibrato, deriva). 0 = natural");
    ImGui::SameLine();
    slider("Transicion", &W.transitionMs, 0, 300, "%.0f ms", 1.0f, "Transicion entre notas");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Suavidad del paso de una nota a otra");
    ImGui::SameLine();
    if (ImGui::Button("Ver todo")) T.fitPending = true;
    ImGui::SameLine();
    helpMarker(
        "Arrastra una nota arriba o abajo para cambiar su altura (se ajusta a semitonos; con Alt, libre).\n"
        "Doble clic en una nota: a la nota de la escala mas cercana.\n"
        "Flechas arriba/abajo: +-1 semitono (Alt: +-10 cents). Ctrl/Mayus + clic: elegir varias.\n"
        "Rueda: subir/bajar. Mayus + rueda: desplazar. Ctrl + rueda: zoom. Clic en la regla: mover el cursor.\n"
        "Linea gris: altura cantada. Linea violeta: altura tras la correccion.\n"
        "El calculo se hace en segundo plano; mientras tanto suena la version anterior.");
    if (!T.error.empty()) ImGui::TextColored(ImColor(col(kYellow)), "%s", T.error.c_str());

    // ---- Lienzo ----
    ImVec2 avail = ImGui::GetContentRegionAvail();
    avail.y = std::max(avail.y, 120 * s);
    ImGui::BeginChild("##tunecanvas", avail, false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const float gutter = 46 * s, ruler = 18 * s;
    const float x0 = p0.x + gutter, y0 = p0.y + ruler;
    const float w = std::max(50.0f, avail.x - gutter), h = std::max(50.0f, avail.y - ruler);
    const double D = double(len) / sr;
    const double hopSec = double(tr.hop) / sr;

    if (T.fitPending) {
        float lo = 1e9f, hi = -1e9f;
        for (size_t k = 0; k < tr.size(); ++k)
            if (tr.voiced(k)) {
                lo = std::min(lo, tr.midi[k]);
                hi = std::max(hi, tr.midi[k]);
            }
        for (auto& n : W.notes) {
            lo = std::min(lo, n.target);
            hi = std::max(hi, n.target);
        }
        if (lo > hi) {
            lo = 48;
            hi = 72;
        }
        const float range = std::max(12.0f, hi - lo + 4.0f);
        T.rowH = std::clamp(h / range, 6.0f * s, 28.0f * s);
        T.topMidi = (hi + lo) * 0.5f + h / T.rowH * 0.5f;
        T.secPerPx = std::max(1e-4, D / w);
        T.viewStart = 0;
        T.fitPending = false;
    }
    auto xOf = [&](double sec) { return x0 + float((sec - T.viewStart) / T.secPerPx); };
    auto yOf = [&](float midi) { return y0 + (T.topMidi - midi) * T.rowH; };
    auto secOfX = [&](float x) { return T.viewStart + double(x - x0) * T.secPerPx; };

    dl->PushClipRect(p0, ImVec2(p0.x + avail.x, p0.y + avail.y), true);
    dl->AddRectFilled(p0, ImVec2(p0.x + avail.x, p0.y + avail.y), col(kBg));
    // Filas de notas (las de la escala, mas claras).
    const uint16_t mask = pitch::scaleMask(pitch::Scale(W.scale), W.key);
    const int nHi = int(std::ceil(T.topMidi)) + 1;
    const int nLo = int(std::floor(T.topMidi - h / T.rowH)) - 1;
    dl->PushClipRect(ImVec2(p0.x, y0), ImVec2(p0.x + avail.x, y0 + h), true);
    for (int n = nLo; n <= nHi; ++n) {
        const float ya = yOf(n + 0.5f), yb = yOf(n - 0.5f);
        if (yb < y0 || ya > y0 + h) continue;
        const int pc = ((n % 12) + 12) % 12;
        const bool in = (mask >> pc) & 1;
        dl->AddRectFilled(ImVec2(x0, std::max(ya, y0)), ImVec2(x0 + w, std::min(yb, y0 + h)),
                          col(in ? kBg2 : kBg, in ? 1.0f : 0.6f));
        if (pc == 0) dl->AddLine(ImVec2(x0, yb), ImVec2(x0 + w, yb), col(kBorder));
        if (T.rowH >= 11 * s || pc == 0) {
            const std::string nm = pitch::noteName(float(n));
            dl->AddText(ImVec2(p0.x + 4 * s, (ya + yb) * 0.5f - ImGui::GetFontSize() * 0.5f),
                        col(in ? kText2 : kTextOff), nm.c_str());
        }
    }
    dl->PopClipRect();
    // Fuera del tramo del clip (tras dividirlo): sombreado.
    const double clipA = double(edit::clipSourceOffset(*c) - off) / sr, clipB = clipA + double(c->length) / sr;
    if (clipA > T.viewStart) dl->AddRectFilled(ImVec2(x0, y0), ImVec2(std::min(xOf(clipA), x0 + w), y0 + h), col(0x000000, 0.45f));
    if (xOf(clipB) < x0 + w) dl->AddRectFilled(ImVec2(std::max(xOf(clipB), x0), y0), ImVec2(x0 + w, y0 + h), col(0x000000, 0.45f));
    // Regla (segundos).
    dl->AddRectFilled(p0, ImVec2(p0.x + avail.x, y0), col(kPanel));
    {
        const double steps[] = {0.1, 0.25, 0.5, 1, 2, 5, 10, 30, 60};
        double step = 60;
        for (double st : steps)
            if (st / T.secPerPx >= 70 * s) {
                step = st;
                break;
            }
        for (double t = std::floor(T.viewStart / step) * step; t <= secOfX(x0 + w); t += step) {
            const float x = xOf(t);
            if (x < x0) continue;
            dl->AddLine(ImVec2(x, y0 - 5 * s), ImVec2(x, y0), col(kText2));
            char b[32];
            std::snprintf(b, sizeof b, step < 1 ? "%.2f s" : "%.0f s", t);
            dl->AddText(ImVec2(x + 3 * s, p0.y + 1 * s), col(kText2), b);
        }
    }
    dl->PushClipRect(ImVec2(x0, y0), ImVec2(x0 + w, y0 + h), true);

    // Curva cantada.
    std::vector<ImVec2> pts;
    auto flush = [&](unsigned color, float thick) {
        if (pts.size() >= 2) dl->AddPolyline(pts.data(), int(pts.size()), col(color, 0.85f), 0, thick);
        pts.clear();
    };
    const size_t kA = size_t(std::max(0.0, std::floor(T.viewStart / hopSec) - 1));
    const size_t kB = std::min(tr.size(), size_t(std::ceil(secOfX(x0 + w) / hopSec) + 2));
    for (size_t k = kA; k < kB; ++k) {
        if (!tr.voiced(k)) {
            flush(kText2, 1.5f * s);
            continue;
        }
        pts.push_back(ImVec2(xOf(tr.timeOf(k)), yOf(tr.midi[k])));
    }
    flush(kText2, 1.5f * s);
    // Curva corregida (en cache mientras no cambian los datos).
    const std::string ck = tune::tuneMediaId(W) + "/" + std::to_string(nFrames);
    if (ck != T.curveKey) {
        T.curve = tune::shiftCurve(tr, W);
        T.curveKey = ck;
    }
    for (size_t k = kA; k < kB && k < T.curve.size(); ++k) {
        if (!tr.voiced(k)) {
            flush(kViolet, 2.0f * s);
            continue;
        }
        pts.push_back(ImVec2(xOf(tr.timeOf(k)), yOf(tr.midi[k] + T.curve[k])));
    }
    flush(kViolet, 2.0f * s);

    // Notas.
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    int hover = -1;
    for (int i = 0; i < int(W.notes.size()); ++i) {
        const TuneNote& n = W.notes[size_t(i)];
        if (n.first < 0 || n.last >= nFrames) continue;
        const float xa = xOf(n.first * hopSec - hopSec * 0.5), xb = xOf(n.last * hopSec + hopSec * 0.5);
        if (xb < x0 || xa > x0 + w) continue;
        const bool selected = T.sel.count(i) > 0;
        if (std::fabs(n.target - n.center) > 0.02f)
            dl->AddRect(ImVec2(xa, yOf(n.center + 0.4f)), ImVec2(xb, yOf(n.center - 0.4f)), col(kText2, 0.5f),
                        3 * s, 0, 1.0f);
        const ImVec2 ra(xa, yOf(n.target + 0.42f)), rb(xb, yOf(n.target - 0.42f));
        dl->AddRectFilled(ra, rb, col(selected ? kVioletHi : kViolet, selected ? 0.55f : 0.32f), 3 * s);
        dl->AddRect(ra, rb, col(selected ? kText : kVioletHi, 0.9f), 3 * s, 0, selected ? 2.0f : 1.0f);
        if (xb - xa > 44 * s && rb.y - ra.y >= ImGui::GetFontSize()) {
            const std::string nm = pitch::noteName(std::round(n.target));
            dl->AddText(ImVec2(xa + 4 * s, (ra.y + rb.y) * 0.5f - ImGui::GetFontSize() * 0.5f), col(kText), nm.c_str());
        }
        const bool inX = mouse.x >= xa && mouse.x <= xb;
        if (inX && ((mouse.y >= ra.y && mouse.y <= rb.y) ||
                    (mouse.y >= yOf(n.center + 0.4f) && mouse.y <= yOf(n.center - 0.4f))))
            hover = i;
    }

    // Cursor de reproduccion.
    const int64_t pos = app.engine_.position();
    const double playSec = double(pos - c->start + edit::clipSourceOffset(*c) - off) / sr;
    if (playSec >= 0 && playSec <= D) {
        const float x = xOf(playSec);
        dl->AddLine(ImVec2(x, y0), ImVec2(x, y0 + h), col(kCyan), 1.5f * s);
        if (app.engine_.isPlaying() && !T.dragging && (x > x0 + w || x < x0))
            T.viewStart = std::max(0.0, playSec - 0.05 * w * T.secPerPx);
    }
    dl->PopClipRect();
    dl->PopClipRect();

    // ---- Interaccion ----
    ImGui::SetCursorScreenPos(p0);
    ImGui::InvisibleButton("##tunehit", ImVec2(avail.x, avail.y));
    const bool hovered = ImGui::IsItemHovered();
    ImGuiIO& io = ImGui::GetIO();
    if (hovered && hover >= 0 && !T.dragging) {
        const TuneNote& n = W.notes[size_t(hover)];
        ImGui::SetTooltip("Cantada: %s\nObjetivo: %s", centsText(n.center).c_str(), centsText(n.target).c_str());
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
        if (mouse.y < y0) {
            const double sec = std::clamp(secOfX(mouse.x), 0.0, D);
            app.seek(std::max<int64_t>(0, c->start + int64_t(sec * sr) - (edit::clipSourceOffset(*c) - off)));
        } else if (hover >= 0) {
            if (io.KeyCtrl || io.KeyShift) {
                if (!T.sel.erase(hover)) T.sel.insert(hover);
            } else if (!T.sel.count(hover)) {
                T.sel = {hover};
            }
            if (T.sel.count(hover)) {
                T.dragging = true;
                T.interacting = true;
                T.dragStartY = mouse.y;
                T.dragOrig.clear();
                for (auto& n : W.notes) T.dragOrig.push_back(n.target);
            }
        } else if (!io.KeyCtrl && !io.KeyShift) {
            T.sel.clear();
        }
    }
    if (hovered && hover >= 0 && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        T.dragging = false;
        TuneNote& n = W.notes[size_t(hover)];
        n.target = pitch::nearestInScale(n.center, W.key, pitch::Scale(W.scale));
        commit("Nota a la escala");
    }
    if (T.dragging) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const float delta = -(mouse.y - T.dragStartY) / T.rowH;
            for (int i : T.sel)
                if (i >= 0 && i < int(W.notes.size()) && size_t(i) < T.dragOrig.size()) {
                    const float v = T.dragOrig[size_t(i)] + delta;
                    W.notes[size_t(i)].target = std::clamp(io.KeyAlt ? v : std::round(v), 24.0f, 108.0f);
                }
        } else {
            T.dragging = false;
            bool moved = false;
            for (size_t i = 0; i < W.notes.size() && i < T.dragOrig.size(); ++i)
                moved = moved || W.notes[i].target != T.dragOrig[i];
            if (moved) commit("Mover nota");
            else T.interacting = false;
        }
    }
    if (hovered && (io.MouseWheel != 0 || io.MouseWheelH != 0)) {
        if (io.KeyCtrl) {
            const double at = secOfX(mouse.x);
            T.secPerPx = std::clamp(T.secPerPx * std::pow(0.85, double(io.MouseWheel)), 1e-4, std::max(1e-3, D / 100));
            T.viewStart = at - double(mouse.x - x0) * T.secPerPx;
        } else if (io.KeyShift || io.MouseWheelH != 0) {
            const float wv = io.MouseWheelH != 0 ? -io.MouseWheelH : io.MouseWheel;
            T.viewStart -= double(wv) * 80 * s * T.secPerPx;
        } else {
            T.topMidi += io.MouseWheel * 2.0f;
        }
    }
    T.viewStart = std::clamp(T.viewStart, 0.0, std::max(0.0, D - w * T.secPerPx));
    T.topMidi = std::clamp(T.topMidi, 30.0f, 110.0f);
    // Teclado (solo con la ventana activa y notas elegidas).
    if (app.tuneFocused_ && !T.sel.empty() && !T.dragging && !io.WantTextInput) {
        float step = 0;
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true)) step = io.KeyAlt ? 0.1f : 1.0f;
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true)) step = io.KeyAlt ? -0.1f : -1.0f;
        if (step != 0) {
            for (int i : T.sel)
                if (i >= 0 && i < int(W.notes.size()))
                    W.notes[size_t(i)].target = std::clamp(W.notes[size_t(i)].target + step, 24.0f, 108.0f);
            commit("Mover nota");
        }
    }
    ImGui::EndChild();
    ImGui::End();
}

}  // namespace surge
