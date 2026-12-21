// Restauracion de clips (fase 8): ruido de fondo, clics, zumbido de red y saturacion.
//
// Como SURGE TUNE: los ajustes se guardan en el clip (con deshacer) y el audio restaurado
// es un derivado de ellos (id por contenido, restore::restoreMediaId) que se calcula en
// segundo plano. Mientras tanto el clip sigue sonando como antes. Al guardar el proyecto
// se escribe en Audio/Edited; el original nunca se modifica.

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "dsp/analysis/peak_cache.h"
#include "services/restore/clip_restore.h"
#include "services/util/paths.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/theme/theme.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;

void App::restoreReset() {
    const int s = restore_.session + 1;
    restore_ = RestoreUi();
    restore_.session = s;
}

void App::restoreOpen(const std::string& clipId, bool show) {
    Clip* c = project_.findClip(clipId);
    if (!c) return;
    if (c->midi) {
        if (show) toast("La restauracion es para audio; este es un clip MIDI", kYellow, 5);
        return;
    }
    if (show) showRestore_ = true;
    if (restore_.clipId == clipId) return;
    restore_.clipId = clipId;
    if (!c->restore.empty()) {
        restore_.draft = c->restore;
    } else {
        restore_.draft = ClipRestore();
        restore_.draft.noise = true;
        restore_.draft.clicks = true;
    }
}

void App::restoreApply() {
    Clip* c = project_.findClip(restore_.clipId);
    if (!c || !c->tune.empty() || !restore_.draft.anything()) return;
    ClipRestore d = restore_.draft;
    if (c->restore.empty()) {
        // Primera vez: empieza sonando el original y pasa a lo restaurado al terminar.
        d.sourceMediaId = c->mediaId;
        d.active = false;
        d.restoredMediaId = restore::restoreMediaId(d);
        beginEdit("Restaurar clip");
        edit::applyClipRestore(project_, c->id, d);
        restore_.activateOnRender.insert(c->id);
        endEdit();
        return;
    }
    // Ya restaurado: se cambian los ajustes; el medio en uso se cambia al terminar el calculo.
    d.sourceMediaId = c->restore.sourceMediaId;
    d.restoredMediaId = c->restore.restoredMediaId;
    d.active = c->restore.active;
    beginEdit("Ajustes de restauracion");
    c = project_.findClip(restore_.clipId);
    c->restore = d;
    if (!d.active) restore_.activateOnRender.insert(c->id);
    endEdit();
}

void App::restoreEnsureRendered() {
    if (!hasProject_) return;
    bool changed = false;
    for (auto& tr : project_.tracks)
        for (auto& c : tr.clips) {
            if (c.restore.empty()) continue;
            const std::string want = restore::restoreMediaId(c.restore);
            auto m = pool_.get(want);
            if (m && m->buffer) {
                if (c.restore.restoredMediaId != want && c.tune.empty()) {
                    c.restore.restoredMediaId = want;
                    if (c.restore.active) c.mediaId = want;
                    changed = true;
                }
                if (!c.restore.active && restore_.activateOnRender.erase(c.id) > 0) {
                    edit::setClipRestoreActive(project_, c.id, true);
                    changed = true;
                }
                continue;
            }
            if (restore_.rendering.count(want) || restore_.failed.count(want)) continue;
            auto src = pool_.get(c.restore.sourceMediaId);
            if (!src || !src->buffer) continue;
            auto prog = std::make_shared<std::atomic<float>>(0.0f);
            restore_.rendering.insert(want);
            restore_.renderProgress[want] = prog;
            AudioBufferPtr buf = src->buffer;
            ClipRestore r = c.restore;
            const std::string name = src->name;
            const int session = restore_.session;
            jobs_.submit("Restaurando " + name, [this, buf, r, want, name, session, prog](Job& job) -> std::function<void()> {
                auto rep = std::make_shared<restore::Report>();
                std::shared_ptr<AudioBuffer> out = restore::renderRestored(*buf, r, rep.get(), [&](float f) {
                    prog->store(f);
                    job.progress.store(f);
                    return !job.cancel.load();
                });
                AudioBufferPtr res = out;
                auto peaks = res ? std::make_shared<PeakCache>(res) : nullptr;
                const bool cancelled = job.cancel.load();
                return [this, res, peaks, rep, want, name, session, cancelled]() {
                    if (session != restore_.session) return;
                    restore_.rendering.erase(want);
                    restore_.renderProgress.erase(want);
                    if (!res) {
                        if (!cancelled) {
                            restore_.failed.insert(want);
                            toast("Restauracion: no se pudo calcular " + name, kRed, 8);
                        }
                        return;
                    }
                    auto item = pool_.get(want);
                    if (!item) {
                        item = std::make_shared<MediaItem>();
                        item->id = want;
                        pool_.add(item);
                    }
                    item->name = pathToUtf8(pathFromUtf8(name).stem()) + "_restaurado.wav";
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
                    restore_.reports[want] = *rep;
                    // Liberar versiones restauradas viejas sin uso (ocupan todo el archivo en
                    // memoria); si se deshace hasta ellas, se vuelven a calcular.
                    const auto used = referencedMedia(project_);
                    std::vector<std::string> drop;
                    for (auto& [id, it] : pool_.items())
                        if (id != want && id.rfind("rest-", 0) == 0 && it->derived && it->pendingWrite && !used.count(id))
                            drop.push_back(id);
                    for (auto& id : drop) pool_.remove(id);
                    republish();
                };
            });
        }
    if (changed) {
        dirty_ = true;
        republish();
    }
}

// ---------------------------------------------------------------------------
// Ventana
// ---------------------------------------------------------------------------

void drawRestore(App& app) {
    auto& R = app.restore_;
    const float s = app.uiScale();
    ImGui::SetNextWindowSize(ImVec2(520 * s, 460 * s), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Restaurar audio###restore", &app.showRestore_)) {
        ImGui::End();
        return;
    }
    Project& P = app.project_;
    if (app.hasProject_ && !app.selectedClip_.empty() && app.selectedClip_ != R.clipId) app.restoreOpen(app.selectedClip_, false);
    Clip* c = (app.hasProject_ && !R.clipId.empty()) ? P.findClip(R.clipId) : nullptr;
    if (!c) {
        ImGui::TextColored(ImColor(col(kCyan)), "Restaurar audio");
        ImGui::TextWrapped(
            "Limpia una grabacion: ruido de fondo, clics y chasquidos, zumbido de la red electrica (50/60 Hz) "
            "y picos recortados por saturacion. Elige un clip en la Playlist (o clic derecho en el clip > Restaurar audio).");
        ImGui::TextDisabled("El archivo original nunca se modifica: se crea una version nueva y puedes comparar (A/B).");
        ImGui::End();
        return;
    }
    const bool restored = !c->restore.empty();
    const bool tuned = !c->tune.empty();
    const std::string srcId = restored ? c->restore.sourceMediaId : (tuned ? c->tune.sourceMediaId : c->mediaId);
    auto src = app.pool_.get(srcId);
    ClipRestore& D = R.draft;

    ImGui::TextColored(ImColor(col(kCyan)), "%s", c->name.c_str());
    ImGui::SameLine();
    const std::string want = restored ? restore::restoreMediaId(c->restore) : std::string();
    if (!restored) {
        ImGui::TextDisabled("sin restaurar");
    } else if (R.rendering.count(want)) {
        auto it = R.renderProgress.find(want);
        ImGui::TextColored(ImColor(col(kYellow)), "Calculando... %d %%",
                           int(100 * (it != R.renderProgress.end() ? it->second->load() : 0.0f)));
    } else if (R.failed.count(want)) {
        ImGui::TextColored(ImColor(col(kRed)), "Error al calcular");
    } else {
        ImGui::TextColored(ImColor(col(c->restore.active ? kGreen : kText2)),
                           c->restore.active ? "Suena: restaurado" : "Suena: original");
    }
    if (!src || !src->buffer) {
        ImGui::TextWrapped("El audio original de este clip no esta disponible (aun cargando o no encontrado).");
        ImGui::End();
        return;
    }
    if (tuned) {
        ImGui::PushStyleColor(ImGuiCol_Text, col(kYellow));
        ImGui::TextWrapped(restored ? "Este clip esta afinado sobre el audio restaurado. Para cambiar la restauracion, "
                                      "quita antes la afinacion (SURGE TUNE) y vuelve a afinar despues."
                                    : "Este clip esta afinado. Restaura antes de afinar: quita la afinacion, "
                                      "restaura y vuelve a afinar (la afinacion se calcula sobre el audio restaurado).");
        ImGui::PopStyleColor();
    }
    ImGui::Separator();
    ImGui::BeginDisabled(tuned);
    const int sr = src->buffer->sampleRate;
    const float labelW = 150 * s;

    // ---- Ruido ----
    ImGui::Checkbox("Reducir ruido de fondo", &D.noise);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Soplido, aire acondicionado, ventilador... (ruido constante)");
    if (D.noise) {
        ImGui::Indent();
        ImGui::SetNextItemWidth(labelW);
        ImGui::SliderFloat("Reduccion maxima", &D.noiseDb, 3.0f, 30.0f, "%.0f dB");
        ImGui::SetNextItemWidth(labelW);
        ImGui::SliderFloat("Sensibilidad##ns", &D.noiseSensitivity, 0.5f, 3.0f, "%.1f");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Mas alta quita mas ruido, pero puede apagar la voz o dejar ruido \"musical\".");
        // Perfil: automatico o el tramo del bucle (solo ruido) dentro de este clip.
        const int64_t loopA = std::max(P.loopStart, c->start), loopB = std::min(P.loopEnd, c->end());
        const bool loopOk = P.loopEnd > P.loopStart && loopB - loopA >= int64_t(sr / 5);
        bool fromLoop = D.profileLength > 0;
        if (ImGui::RadioButton("Perfil automatico (las partes mas silenciosas)", !fromLoop)) {
            D.profileStart = D.profileLength = 0;
        }
        ImGui::BeginDisabled(!loopOk);
        if (ImGui::RadioButton("Perfil del tramo en bucle", fromLoop && loopOk) && loopOk) {
            D.profileStart = c->offset + (loopA - c->start);
            D.profileLength = loopB - loopA;
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Marca como bucle (en la regla de la Playlist) un tramo de este clip donde solo haya ruido, "
                              "de al menos 0,2 s.");
        if (fromLoop)
            ImGui::TextDisabled("Perfil: %.2f s desde %.2f s del archivo", double(D.profileLength) / sr,
                                double(D.profileStart) / sr);
        ImGui::Unindent();
    }

    // ---- Clics ----
    ImGui::Checkbox("Quitar clics y chasquidos", &D.clicks);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Chasquidos de boca, clics digitales, crujidos de vinilo (de hasta 2 ms)");
    if (D.clicks) {
        ImGui::Indent();
        ImGui::SetNextItemWidth(labelW);
        ImGui::SliderFloat("Sensibilidad##cs", &D.clickSensitivity, 0.5f, 3.0f, "%.1f");
        ImGui::Unindent();
    }

    // ---- Zumbido ----
    {
        const char* items[] = {"No quitar zumbido", "Zumbido de 50 Hz (Europa)", "Zumbido de 60 Hz (America)"};
        int cur = D.humHz == 50 ? 1 : D.humHz == 60 ? 2 : 0;
        ImGui::SetNextItemWidth(230 * s);
        if (ImGui::Combo("##hum", &cur, items, 3)) D.humHz = cur == 1 ? 50 : cur == 2 ? 60 : 0;
        ImGui::SameLine();
        ImGui::BeginDisabled(R.detecting);
        if (ImGui::Button(R.detecting ? "Detectando..." : "Detectar")) {
            R.detecting = true;
            AudioBufferPtr buf = src->buffer;
            const int session = R.session;
            const std::string clipId = c->id;
            app.jobs_.submit("Detectando zumbido", [&app, buf, session, clipId](Job&) -> std::function<void()> {
                const int hz = restore::detectHumIn(*buf);
                return [&app, hz, session, clipId]() {
                    if (session != app.restore_.session) return;
                    app.restore_.detecting = false;
                    if (app.restore_.clipId == clipId) app.restore_.draft.humHz = hz;
                    app.toast(hz ? "Zumbido de red detectado: " + std::to_string(hz) + " Hz"
                                 : std::string("No se oye zumbido de red en este clip"),
                              hz ? kCyan : kText2, 6);
                };
            });
        }
        ImGui::EndDisabled();
        if (D.humHz > 0) {
            ImGui::Indent();
            ImGui::SetNextItemWidth(labelW);
            ImGui::SliderInt("Armonicos", &D.humHarmonics, 1, 16);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Cuantos multiplos de %d Hz se quitan (filtros muy estrechos)", D.humHz);
            ImGui::Unindent();
        }
    }

    // ---- Saturacion ----
    ImGui::Checkbox("Reparar saturacion (picos recortados)", &D.declip);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Reconstruye los picos cortados de una grabacion saturada. Funciona mejor con recortes leves "
                          "o moderados; escucha el resultado con A/B.");

    ImGui::Spacing();
    const bool same = restored && [&] {
        ClipRestore a = c->restore, b = D;
        b.sourceMediaId = a.sourceMediaId;
        return restore::restoreMediaId(a) == restore::restoreMediaId(b);
    }();
    ImGui::BeginDisabled(!D.anything() || same);
    if (ImGui::Button(restored ? "Aplicar cambios" : "Restaurar", ImVec2(160 * s, 0))) app.restoreApply();
    ImGui::EndDisabled();
    if (restored) {
        ImGui::SameLine();
        if (chipButton(c->restore.active ? "A/B: restaurado" : "A/B: original", c->restore.active, kCyan,
                       ImVec2(ImGui::CalcTextSize("A/B: restaurado").x + 16 * s, ImGui::GetFrameHeight()),
                       "Compara la version restaurada con la original")) {
            app.beginEdit("Comparar restauracion");
            edit::setClipRestoreActive(P, c->id, !c->restore.active);
            R.activateOnRender.erase(c->id);
            app.endEdit();
            c = P.findClip(R.clipId);
        }
        ImGui::SameLine();
        if (ImGui::Button("Quitar restauracion")) {
            app.beginEdit("Quitar restauracion");
            edit::removeClipRestore(P, c->id);
            R.activateOnRender.erase(c->id);
            app.endEdit();
            c = P.findClip(R.clipId);
        }
    }
    ImGui::EndDisabled();
    if (c && !c->restore.empty()) {
        auto it = R.reports.find(c->restore.restoredMediaId);
        if (it != R.reports.end()) {
            const auto& rp = it->second;
            std::string txt = "Ultimo calculo:";
            if (c->restore.clicks) txt += " " + std::to_string(rp.clicks) + " clics reparados.";
            if (c->restore.declip)
                txt += " " + std::to_string(rp.clipRuns) + " tramos recortados (" +
                       std::to_string(int(1000.0 * double(rp.clipSamples) / sr)) + " ms).";
            if (c->restore.noise) txt += " Ruido reducido hasta " + std::to_string(int(c->restore.noiseDb)) + " dB.";
            if (c->restore.humHz) txt += " Zumbido de " + std::to_string(c->restore.humHz) + " Hz.";
            ImGui::TextWrapped("%s", txt.c_str());
        }
    }
    ImGui::Spacing();
    ImGui::TextDisabled("Se procesa el archivo entero del clip. El original no se toca.");
    ImGui::End();
}

}  // namespace surge
