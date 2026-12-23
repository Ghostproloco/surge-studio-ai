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
#include "engine/timeline/clip_stretch.h"
#include "services/restore/clip_restore.h"
#include "services/util/paths.h"
#include "ui/app.h"
#include "ui/media/derived_request.h"
#include "ui/components/widgets.h"
#include "ui/mobile/phone.h"
#include "ui/theme/theme.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;

void App::restoreReset() {
    const int s = restore_.session + 1;
    DerivedAudio audio = std::move(restore_.audio);
    audio.reset();
    restore_ = RestoreUi();
    restore_.session = s;
    restore_.audio = std::move(audio);
}

void App::restoreOpen(const std::string& clipId, bool show) {
    Clip* c = project_.findClip(clipId);
    if (!c) return;
    if (c->midi) {
        if (show) toast("La restauración es para audio; este es un clip MIDI", kYellow, 5);
        return;
    }
    if (show) openWindow(&showRestore_);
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

void App::restoreSet(const std::string& clipId, ClipRestore d) {
    Clip* const c = project_.findClip(clipId);
    if (!c || !c->tune.empty() || !d.anything()) return;
    const bool first = c->restore.empty();
    d.sourceMediaId = first ? edit::stretchSource(*c) : c->restore.sourceMediaId;
    d.active = !first && c->restore.active;
    d.pending = !d.active;
    // Hasta que acabe el calculo sigue sonando lo de antes.
    if (!first) {
        d.restoredMediaId = c->restore.restoredMediaId;
        c->restore = d;
    } else {
        d.restoredMediaId = restore::restoreMediaId(d);
        edit::applyClipRestore(project_, clipId, d);
    }
}

void App::restoreApply() {
    const Clip* const c = project_.findClip(restore_.clipId);
    if (!c || !c->tune.empty() || !restore_.draft.anything()) return;
    beginEdit(c->restore.empty() ? "Restaurar clip" : "Ajustes de restauración");
    restoreSet(restore_.clipId, restore_.draft);
    endEdit();
}

bool App::restoring() const {
    for (const Track& t : project_.tracks)
        for (const Clip& c : t.clips) {
            if (c.restore.empty()) continue;
            const std::string want = restore::restoreMediaId(c.restore);
            if (!c.restore.pending && (c.restore.restoredMediaId == want || !c.tune.empty())) continue;   // ya suena lo pedido
            const auto m = pool_.get(c.restore.sourceMediaId);
            if (m && (m->buffer || !m->missing) && !restore_.audio.failed.count(want)) return true;   // sin su audio no acabaria nunca
        }
    return false;
}

void App::restoreEnsureRendered() {
    if (!hasProject_) return;
    bool changed = false;
    for (auto& tr : project_.tracks)
        for (auto& c : tr.clips) {
            if (c.restore.empty()) continue;
            const std::string want = restore::restoreMediaId(c.restore);
            // Sin guardar versiones sin uso: cada una es el archivo entero en memoria.
            DerivedRequest q{want, c.restore.sourceMediaId, "Restaurando", "_restaurado", "Restauración: no se pudo calcular", 0, {remote::Recipe::Restore, c, nullptr}, {}};
            q.done = [this, want](const restore::Report& r) { restore_.reports[want] = r; };
            if (!derivedReady(restore_.audio, std::move(q))) continue;
            if (c.restore.restoredMediaId != want && c.tune.empty()) {
                c.restore.restoredMediaId = want;
                if (c.restore.active) edit::setBaseMedia(c, want);
                changed = true;
            }
            if (std::exchange(c.restore.pending, false) && !c.restore.active) {
                edit::setClipRestoreActive(project_, c.id, true);
                changed = true;
            }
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
    if (!ui::beginTool("Restaurar audio###restore", &app.showRestore_, ImVec2(520 * s, 460 * s), ui::Icon::Wave)) {
        ImGui::End();
        return;
    }
    Project& P = app.project_;
    if (app.hasProject_ && !app.selectedClip_.empty() && app.selectedClip_ != R.clipId) app.restoreOpen(app.selectedClip_, false);
    Clip* c = (app.hasProject_ && !R.clipId.empty()) ? P.findClip(R.clipId) : nullptr;
    if (!c) {
        if (!phone::on()) ImGui::TextColored(ImColor(col(kCyan)), "Restaurar audio");
        ImGui::TextWrapped(
            phone::touch() ? "Limpia una grabación: ruido de fondo, clics y chasquidos, zumbido de la red eléctrica (50/60 Hz) "
                             "y picos recortados por saturación. Toca un clip de audio en «Pistas» y en «Más» elige «Restaurar audio»."
                           : "Limpia una grabación: ruido de fondo, clics y chasquidos, zumbido de la red eléctrica (50/60 Hz) "
                             "y picos recortados por saturación. Elige un clip en la Playlist (o clic derecho en el clip > Restaurar audio).");
        dimText("El archivo original nunca se modifica: se crea una versión nueva y puedes comparar (A/B).");
        ImGui::End();
        return;
    }
    const bool restored = !c->restore.empty();
    const bool tuned = !c->tune.empty();
    const std::string srcId = restored ? c->restore.sourceMediaId : edit::stretchSource(*c);
    auto src = app.pool_.get(srcId);
    ClipRestore& D = R.draft;

    ImGui::TextColored(ImColor(col(kCyan)), "%s", c->name.c_str());
    ImGui::SameLine();
    const std::string want = restored ? restore::restoreMediaId(c->restore) : std::string();
    if (!restored) {
        ImGui::TextDisabled("sin restaurar");
    } else if (R.audio.rendering.count(want)) {
        ImGui::TextColored(ImColor(col(kYellow)), "Calculando... %d %%",
                           int(100 * R.audio.progressOf(want)));
    } else if (R.audio.failed.count(want)) {
        ImGui::TextColored(ImColor(col(kRed)), "No se ha podido calcular");
        if (ui::smallButton("Volver a intentarlo")) R.audio.failed.erase(want);
    } else {
        ImGui::TextColored(ImColor(col(c->restore.active ? kGreen : kText2)),
                           c->restore.active ? "Suena: restaurado" : "Suena: original");
    }
    if (!src || !src->buffer) {
        ImGui::TextWrapped("El audio original de este clip no está disponible (aún cargando o no encontrado).");
        ImGui::End();
        return;
    }
    if (tuned) {
        ImGui::PushStyleColor(ImGuiCol_Text, col(kYellow));
        ImGui::TextWrapped(restored ? "Este clip está afinado sobre el audio restaurado. Para cambiar la restauración, "
                                      "quita antes la afinación (SURGE TUNE) y vuelve a afinar después."
                                    : "Este clip está afinado. Restaura antes de afinar: quita la afinación, "
                                      "restaura y vuelve a afinar (la afinación se calcula sobre el audio restaurado).");
        ImGui::PopStyleColor();
    }
    ImGui::Separator();
    ImGui::BeginDisabled(tuned);
    const int sr = src->buffer->sampleRate;
    // Lo que ocupa el nombre de cada mando, que va a su derecha.
    const auto slider = [&](const char* label) {
        if (phone::on()) return;  // alli va encima, y el mando ocupa todo el ancho
        const float room = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(label, nullptr, true).x - ImGui::GetStyle().ItemInnerSpacing.x;
        ImGui::SetNextItemWidth(std::clamp(room, 60 * s, 150 * s));
    };

    // ---- Ruido ----
    ui::checkbox("Reducir ruido de fondo", &D.noise);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Soplido, aire acondicionado, ventilador... (ruido constante)");
    if (D.noise) {
        ImGui::Indent();
        slider("Reducción máxima");
        ui::sliderFloat("Reducción máxima", &D.noiseDb, 3.0f, 30.0f, "%.0f dB");
        slider("Sensibilidad##ns");
        ui::sliderFloat("Sensibilidad##ns", &D.noiseSensitivity, 0.5f, 3.0f, "%.1f");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Más alta quita más ruido, pero puede apagar la voz o dejar ruido \"musical\".");
        // Perfil: automatico o el tramo del bucle (solo ruido) dentro de este clip.
        const int64_t loopA = std::max(P.loopStart, c->start), loopB = std::min(P.loopEnd, c->end());
        const bool loopOk = P.loopEnd > P.loopStart && loopB - loopA >= int64_t(sr / 5);
        bool fromLoop = D.profileLength > 0;
        if (ui::radio("Perfil automático", !fromLoop)) {
            D.profileStart = D.profileLength = 0;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Aprende el ruido de las partes más silenciosas");
        ImGui::BeginDisabled(!loopOk);
        if (ui::radio("Perfil del tramo en bucle", fromLoop && loopOk) && loopOk) {
            const edit::SourceRange r = edit::sourceRange(*c, loopA, loopB);
            D.profileStart = r.start;
            D.profileLength = r.length;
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
    ui::checkbox("Quitar clics y chasquidos", &D.clicks);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Chasquidos de boca, clics digitales, crujidos de vinilo (de hasta 2 ms)");
    if (D.clicks) {
        ImGui::Indent();
        slider("Sensibilidad##cs");
        ui::sliderFloat("Sensibilidad##cs", &D.clickSensitivity, 0.5f, 3.0f, "%.1f");
        ImGui::Unindent();
    }

    // ---- Zumbido ----
    {
        const char* items[] = {"No quitar zumbido", "Zumbido de 50 Hz (Europa)", "Zumbido de 60 Hz (America)"};
        int cur = D.humHz == 50 ? 1 : D.humHz == 60 ? 2 : 0;
        ImGui::SetNextItemWidth(std::min(230 * s, ImGui::GetContentRegionAvail().x));
        if (ui::combo("##hum", &cur, items, 3)) D.humHz = cur == 1 ? 50 : cur == 2 ? 60 : 0;
        ui::sameLineIfFits(ui::buttonWidth("Detectando..."));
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
            }, [&app](const std::string&) { app.restore_.detecting = false; });
        }
        ImGui::EndDisabled();
        if (D.humHz > 0) {
            ImGui::Indent();
            slider("Armónicos");
            ui::sliderInt("Armónicos", &D.humHarmonics, 1, 16);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Cuántos múltiplos de %d Hz se quitan (filtros muy estrechos)", D.humHz);
            ImGui::Unindent();
        }
    }

    // ---- Saturacion ----
    ui::checkbox("Reparar picos recortados", &D.declip);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Reconstruye los picos cortados de una grabación saturada. Funciona mejor con recortes leves "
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
        ui::sameLineIfFits(ui::buttonWidth("A/B: restaurado"));
        if (chipButton(c->restore.active ? "A/B: restaurado" : "A/B: original", c->restore.active, kCyan,
                       ImVec2(ImGui::CalcTextSize("A/B: restaurado").x + 16 * s, ImGui::GetFrameHeight()),
                       "Compara la versión restaurada con la original")) {
            app.beginEdit("Comparar restauración");
            c->restore.pending = false;
            edit::setClipRestoreActive(P, c->id, !c->restore.active);
            app.endEdit();
            c = P.findClip(R.clipId);
        }
        ui::sameLineIfFits(ui::buttonWidth("Quitar restauración"));
        if (ImGui::Button("Quitar restauración")) {
            app.beginEdit("Quitar restauración");
            edit::removeClipRestore(P, c->id);
            app.endEdit();
            c = P.findClip(R.clipId);
        }
    }
    ImGui::EndDisabled();
    if (c && !c->restore.empty()) {
        auto it = R.reports.find(c->restore.restoredMediaId);
        if (it != R.reports.end()) {
            const auto& rp = it->second;
            std::string txt = "Último cálculo:";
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
    dimText("Se procesa el archivo entero del clip. El original no se toca.");
    ImGui::End();
}

}  // namespace surge
