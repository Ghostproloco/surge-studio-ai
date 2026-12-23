// Inspector: propiedades del clip o de la pista seleccionados.
#include <algorithm>
#include <cmath>
#include <cstring>

#include "engine/timeline/midi_edit.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/mobile/phone.h"
#include "ui/theme/theme.h"
#include "ui/timeline/clip_tools.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;

namespace {
// Donde empiezan los valores. En un panel estrecho, o con las letras grandes, se recorta antes el nombre que el valor.
float column(const App& app) { return std::min(130 * app.uiScale(), ImGui::GetWindowWidth() * 0.44f); }
void field(const App& app, const char* name) {
    const std::string shown = fitText(name, column(app) - ImGui::GetStyle().WindowPadding.x - 4 * app.uiScale());
    ImGui::TextDisabled("%s", shown.c_str());
    if (shown != name) ImGui::SetItemTooltip("%s", name);
    ImGui::SameLine(column(app));
}

// Un campo numerico que registra deshacer al empezar a editar.
bool editFloat(App& app, const char* label, float* v, float speed, float mn, float mx, const char* fmt,
               const char* undoLabel) {
    alignLabel();
    field(app, label);
    ImGui::SetNextItemWidth(-1);
    float tmp = *v;
    bool changed = ImGui::DragFloat((std::string("##") + label).c_str(), &tmp, speed, mn, mx, fmt,
                                    ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemActivated()) app.beginEdit(undoLabel);
    if (changed) {
        *v = tmp;
        app.endEdit();
    }
    return changed;
}

// 'more' = detalle que sale al pasar el raton; si el valor no cabe, tambien sale entero ahi.
void infoRow(App& app, const char* k, const std::string& v, const std::string& more = "") {
    field(app, k);
    const std::string shown = fitText(v.c_str(), ImGui::GetContentRegionAvail().x);
    ImGui::TextUnformatted(shown.c_str());
    if (!more.empty())
        ImGui::SetItemTooltip("%s", more.c_str());
    else if (shown != v)
        ImGui::SetItemTooltip("%s", v.c_str());
}

// Si no cabe entero, su texto acaba en puntos y sale al pasar por encima.
bool fitButton(const char* label) {
    const std::string shown = fitText(label, ImGui::GetContentRegionAvail().x - 2 * ImGui::GetStyle().FramePadding.x);
    const bool hit = ImGui::Button((shown + "###" + label).c_str());
    if (shown != label) ImGui::SetItemTooltip("%s", label);
    return hit;
}
}  // namespace

static void midiClipInspector(App& app, Clip& c) {
    const double sr = app.project_.sampleRate;
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted("Clip MIDI");
    ImGui::PopFont();
    ImGui::SameLine();
    ImGui::TextDisabled("%s", fitText(c.name.c_str(), ImGui::GetContentRegionAvail().x).c_str());
    ImGui::Separator();
    float startSec = float(double(c.start) / sr);
    if (editFloat(app, "Posición (s)", &startSec, 0.001f, 0.0f, 36000.0f, "%.3f", "Mover clip"))
        c.start = std::max<int64_t>(0, int64_t(std::llround(startSec * sr)));
    infoRow(app, "Musical", app.formatBarsBeats(c.start));
    infoRow(app, "Duración", formatTime(double(c.length) / sr));
    infoRow(app, "Notas", std::to_string(midi::audibleNotes(c).size()) + " suenan de " + std::to_string(c.notes.size()));
    editFloat(app, "Ganancia (dB)", &c.gainDb, 0.05f, -60.0f, 0.0f, "%+.2f dB", "Ganancia de clip");
    ImGui::SetItemTooltip("Escala la velocidad de todas las notas del clip");
    clips::inspector(app, c);
    ImGui::Spacing();
    const std::string id = c.id;
    if (ImGui::Button("Abrir piano roll")) app.pianoOpen(id);
    sameLineIfFits(buttonWidth("Exportar .mid"));
    if (ImGui::Button("Exportar .mid")) app.exportMidi(id);
}

static void clipInspector(App& app, Clip& c) {
    if (c.midi) {
        midiClipInspector(app, c);
        return;
    }
    const double sr = app.project_.sampleRate;
    auto media = app.pool_.get(c.mediaId);
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted("Clip");
    ImGui::PopFont();
    ImGui::SameLine();
    ImGui::TextDisabled("%s", fitText(c.name.c_str(), ImGui::GetContentRegionAvail().x).c_str());
    ImGui::Separator();

    float startSec = float(double(c.start) / sr);
    if (editFloat(app, "Posición (s)", &startSec, 0.001f, 0.0f, 36000.0f, "%.3f", "Mover clip"))
        c.start = std::max<int64_t>(0, int64_t(std::llround(startSec * sr)));
    infoRow(app, "Musical", app.formatBarsBeats(c.start));
    infoRow(app, "Duración", formatTime(double(c.length) / sr), std::to_string(c.length) + " muestras");
    infoRow(app, "Desplaz. origen", formatTime(double(c.offset) / sr));
    editFloat(app, "Ganancia (dB)", &c.gainDb, 0.05f, -60.0f, 24.0f, "%+.2f dB", "Ganancia de clip");
    float fi = float(double(c.fadeIn) / sr * 1000.0), fo = float(double(c.fadeOut) / sr * 1000.0);
    const float maxMs = float(double(c.length) / sr * 1000.0);
    if (editFloat(app, "Fundido entrada", &fi, 1.0f, 0.0f, maxMs, "%.0f ms", "Fundido"))
        c.fadeIn = std::clamp<int64_t>(int64_t(fi / 1000.0 * sr), 0, c.length - c.fadeOut);
    if (editFloat(app, "Fundido salida", &fo, 1.0f, 0.0f, maxMs, "%.0f ms", "Fundido"))
        c.fadeOut = std::clamp<int64_t>(int64_t(fo / 1000.0 * sr), 0, c.length - c.fadeIn);
    bool muted = c.muted;
    alignLabel();
    field(app, "Silenciado");
    if (ui::checkbox("##cm", &muted)) {
        app.beginEdit("Silenciar clip");
        c.muted = muted;
        app.endEdit();
    }
    const std::string id = c.id;
    clips::inspector(app, c);
    if (!app.project_.findClip(id)) return;
    // Tomas grabadas sobre este mismo tramo.
    const auto alts = edit::takeAlternatives(app.project_, c.id);
    if (alts.size() > 1) {
        ImGui::Separator();
        dimText("Tomas en este tramo (suena la marcada)");
        std::string choose;
        for (const auto& id : alts) {
            const Clip* o = app.project_.findClip(id);
            if (!o) continue;
            std::string lbl = "Toma " + std::to_string(o->takeNo) + "  (" + formatTime(double(o->length) / sr) + ")";
            ImGui::PushID(id.c_str());
            if (ui::radio(lbl.c_str(), !o->muted) && o->muted) choose = id;
            ImGui::PopID();
        }
        Track* ow = nullptr;
        app.project_.findClip(c.id, &ow);
        if (ow) {
            const bool on = app.takeLanes_.count(ow->id) > 0;
            if (fitButton(on ? "Ocultar carriles de tomas" : "Carriles de tomas (comping)")) {
                if (on)
                    app.takeLanes_.erase(ow->id);
                else
                    app.takeLanes_.insert(ow->id);
            }
        }
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("Comping: en los carriles de tomas, arrastra sobre una toma para que suene en ese tramo, o "
                            "pulsa un trozo para elegirlo. Las tomas no elegidas se conservan.");
        ImGui::PopTextWrapPos();
        if (!choose.empty()) {
            app.beginEdit("Elegir toma");
            edit::chooseTake(app.project_, choose);
            app.selectedClip_ = choose;
            app.multiSel_.clear();
            app.endEdit();
        }
    }
    ImGui::Separator();
    // El archivo que se muestra es el original, no una version calculada (restaurada, estirada o afinada).
    media = app.pool_.get(c.restore.empty() ? edit::stretchSource(c) : c.restore.sourceMediaId);
    dimText("Archivo original (nunca se modifica)");
    if (media) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(fitPath(media->path, 1e6f).c_str());
        ImGui::PopTextWrapPos();
        if (media->info.ok) {
            std::string fmt = media->info.format;
            std::transform(fmt.begin(), fmt.end(), fmt.begin(), [](unsigned char ch) { return char(std::toupper(ch)); });
            char khz[24];
            std::snprintf(khz, sizeof khz, media->info.sampleRate % 1000 ? "%.1f kHz" : "%.0f kHz", media->info.sampleRate / 1000.0);
            const int ch = media->info.channels;
            const std::string how = std::string(khz) + ", " + (ch == 1 ? "mono" : ch == 2 ? "estéreo" : std::to_string(ch) + " canales");
            infoRow(app, "Formato", how, fmt + ", " + how);
            ImGui::PushTextWrapPos(0);
            if (media->info.sampleRate != int(sr)) dimText("Pasado a %.10g kHz al importar; el archivo no se toca.", sr / 1000.0);
            ImGui::PopTextWrapPos();
        }
        ImGui::PushTextWrapPos(0);
        if (media->missing) ImGui::TextColored(vec(kRed), "No encontrado: %s", media->error.c_str());
        ImGui::PopTextWrapPos();
    }
    ImGui::Separator();
    ImGui::PushTextWrapPos(0);
    if (!c.tune.empty())
        ImGui::TextColored(vec(kVioletHi), "Afinado con SURGE TUNE (%zu notas, suena %s)", c.tune.notes.size(),
                           c.tune.active ? "afinado" : "el original");
    if (fitButton(c.tune.empty() ? "Afinar con SURGE TUNE" : "Editar afinación")) app.tuneOpen(c.id);
    if (!c.restore.empty())
        ImGui::TextColored(vec(kCyan), "Restaurado (suena %s)", c.restore.active ? "lo restaurado" : "el original");
    ImGui::PopTextWrapPos();
    if (fitButton(c.restore.empty() ? "Restaurar audio" : "Editar restauración")) app.restoreOpen(c.id);
}

static void trackInspector(App& app, Track& t) {
    const float s = app.uiScale();
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted("Pista");
    ImGui::PopFont();
    ImGui::Separator();
    static char nameBuf[128];
    static std::string lastId;
    if (lastId != t.id || !ImGui::IsAnyItemActive()) {
        std::snprintf(nameBuf, sizeof nameBuf, "%s", t.name.c_str());
        lastId = t.id;
    }
    alignLabel();
    field(app, "Nombre");
    ImGui::SetNextItemWidth(-1);
    ImGui::PushID(t.id.c_str());
    const bool enter = ImGui::InputText("##tn", nameBuf, sizeof nameBuf, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::PopID();
    const auto rename = [&app, id = t.id, text = std::string(nameBuf)] {  // puede llegar con otra pista ya elegida
        Track* const x = app.project_.findTrack(id);
        if (!x || text.empty() || x->name == text) return;
        app.beginEdit("Renombrar pista");
        x->name = text;
        app.endEdit();
    };
    if (ImGui::IsItemDeactivated()) app.typing({});
    if (enter || ImGui::IsItemDeactivatedAfterEdit()) rename();
    else if (ImGui::IsItemActive() && t.name != nameBuf) app.typing(rename);
    alignLabel();
    field(app, "Tipo");
    ImGui::SetNextItemWidth(-1);
    if (ui::beginCombo("##role", trackRoleName(t.role))) {
        for (int r = 0; r < int(TrackRole::Count); ++r)
            if (ImGui::Selectable(trackRoleName(TrackRole(r)), t.role == TrackRole(r))) {
                app.beginEdit("Tipo de pista");
                t.role = TrackRole(r);
                t.color = trackRoleColor(t.role);
                app.endEdit();
            }
        ImGui::EndCombo();
    }
    alignLabel();
    field(app, "Color");
    unsigned color = t.color;
    const bool colChanged = colorSquare("##col", &color);
    if (ImGui::IsItemActivated() || (colChanged && phone::touch())) app.beginEdit("Color de pista");
    if (colChanged) {
        t.color = color;
        app.dirty_ = true;
    }
    editFloat(app, "Volumen (dB)", &t.volumeDb, 0.05f, -120.0f, 6.0f, "%+.2f dB", "Volumen");
    float panPct = t.pan * 100.0f;
    if (editFloat(app, "Panorama", &panPct, 0.5f, -100.0f, 100.0f, "%.0f", "Panorama")) t.pan = panPct / 100.0f;
    float hgt = t.height;
    if (editFloat(app, "Altura", &hgt, 0.5f, 40.0f, 400.0f, "%.0f px", "Altura de pista")) t.height = hgt;
    alignLabel();
    field(app, "Estado");
    const ImVec2 bs(std::min(tap(34 * s), std::floor((ImGui::GetContentRegionAvail().x - 2 * ImGui::GetStyle().ItemSpacing.x) / 3)), tap(20 * s));
    if (chipButton("M", t.mute, kYellow, bs, "Silenciar")) {
        app.beginEdit("Mute");
        t.mute = !t.mute;
        app.endEdit();
    }
    ImGui::SameLine();
    if (chipButton("S", t.solo, kGreen, bs, "Solo")) {
        app.beginEdit("Solo");
        t.solo = !t.solo;
        app.endEdit();
    }
    ImGui::SameLine();
    if (chipButton("Ø", t.polarityInvert, kCyan, bs, "Invertir polaridad")) {
        app.beginEdit("Polaridad");
        t.polarityInvert = !t.polarityInvert;
        app.endEdit();
    }
    infoRow(app, "Clips", std::to_string(t.clips.size()));
    {
        alignLabel();
        field(app, "Automatización");
        const bool shown = app.autoLanes_.count(t.id) > 0;
        AutoTargetInfo cur;
        if (!automationTargetInfo(t, app.autoTargetOf(t.id), cur)) automationTargetInfo(t, "", cur);
        const auto* cp = automationPoints(t, cur.target);
        alignLabel();
        ImGui::Text("%zu puntos", cp ? cp->size() : size_t(0));
        // En un panel estrecho, el botón que no quepa entero baja, debajo de su columna.
        const auto next = [&](const char* label) {
            ImGui::SameLine();
            if (ImGui::GetContentRegionAvail().x < buttonWidth(label)) ImGui::NewLine(), ImGui::SetCursorPosX(column(app));
        };
        next(shown ? "Ocultar" : "Editar");
        if (ui::smallButton(shown ? "Ocultar##auto" : "Editar##auto")) {
            if (shown)
                app.autoLanes_.erase(t.id);
            else
                app.autoLanes_.insert(t.id);
        }
        if (cp && !cp->empty()) {
            next("Borrar");
            if (ui::smallButton("Borrar##auto")) {
                app.beginEdit("Borrar automatización");
                edit::clearLane(t, cur.target);
                app.endEdit();
            }
        }
        ImGui::SetNextItemWidth(-1);
        if (ui::beginCombo("##autotarget", cur.label.c_str(), ImGuiComboFlags_HeightLarge)) {
            for (const AutoTargetInfo& ti : automationTargets(t)) {
                const auto* pts = automationPoints(t, ti.target);
                const bool has = pts && !pts->empty();
                if (ImGui::Selectable((ti.label + (has ? "  *" : "") + "##" + ti.target).c_str(), ti.target == cur.target)) {
                    app.autoTarget_[t.id] = ti.target;
                    app.autoLanes_.insert(t.id);
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("Qué dibuja el carril de automatización: volumen, panorama o un parámetro de un efecto "
                              "de la pista (* = ya tiene puntos)");
        if (ImGui::IsItemHovered() || shown)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped(phone::touch() ? "%s: en «Pistas», toca para poner puntos y arrástralos." : "%s: clic para añadir o arrastrar puntos; doble clic, clic derecho o mantener el dedo para borrar.",
                               cur.label.c_str());
            ImGui::PopStyleColor();
        }
    }
    if (t.isInstrument()) {
        ImGui::Separator();
        drawInstrumentEditor(app, t);
        if (!app.project_.findTrack(t.id)) return;
    } else {
        alignLabel();
        field(app, "Grabación");
        bool armed = t.armed;
        if (ui::checkbox("Armada##arm", &armed)) app.armTrack(t.id, armed);
        ImGui::SetItemTooltip("Ctrl+R empieza a grabar en las pistas armadas");
        // Entrada de la pista (1.3): con varias pistas armadas cada una graba la suya.
        alignLabel();
        field(app, "Entrada");
        const int avail = std::max(1, app.engine_.inputChannels());
        int f0 = 0, n0 = 1;
        trackInputRoute(t, app.settings_.inputMode, avail, f0, n0);
        const std::string cur = t.inputChannel < 0 ? "Según Ajustes (" + inputRouteName(f0, n0) + ")" : inputRouteName(f0, n0);
        ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, 230 * app.uiScale()));
        ImGui::BeginDisabled(app.rec_.active);
        if (ui::beginCombo("##input", cur.c_str())) {
            auto pick = [&](int ch, bool st) {
                app.beginEdit("Entrada de la pista");
                t.inputChannel = ch;
                t.inputStereo = st;
                app.endEdit();
            };
            if (ImGui::Selectable("Según Ajustes", t.inputChannel < 0)) pick(-1, false);
            for (int c = 0; c < avail; ++c)
                if (ImGui::Selectable(inputRouteName(c, 1).c_str(), t.inputChannel == c && !t.inputStereo))
                    pick(c, false);
            for (int c = 0; c + 1 < avail; c += 2)
                if (ImGui::Selectable(inputRouteName(c, 2).c_str(), t.inputChannel == c && t.inputStereo))
                    pick(c, true);
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        if (app.engine_.inputActive()) {
            sameLineIfFits(ImGui::CalcTextSize("16 canales").x);
            ImGui::TextDisabled("%d canales", avail);
        }
    }
    ImGui::Separator();
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted("Efectos SURGE");
    ImGui::PopFont();
    dimText("En orden de procesado, antes del fader.");
    drawFxChain(app, t.inserts, "insp", false, true);
    if (!app.project_.findTrack(t.id)) return;
    ImGui::Spacing();
    ImGui::TextDisabled("Salida y envíos");
    drawTrackRouting(app, t, false);
}

void drawInspector(App& app) {
    if (!beginPanel(phone::on() ? "Ajustes###inspector" : "Inspector###inspector", &app.showInspector_, phone::on() ? Icon::Mixer : Icon::Search)) {
        ImGui::End();
        return;
    }
    Track* owner = nullptr;
    if (Clip* c = app.project_.findClip(app.selectedClip_, &owner)) {
        const size_t nSel = app.selectedClipIds().size();
        if (nSel > 1) {
            ImGui::TextColored(vec(kVioletHi), "%zu clips seleccionados", nSel);
            dimText("Los cambios de abajo afectan solo al clip activo.");
            ImGui::Spacing();
        }
        clipInspector(app, *c);
        ImGui::Spacing();
        ImGui::Spacing();
        if (owner) trackInspector(app, *owner);
    } else if (Track* t = app.project_.findTrack(app.selectedTrack_)) {
        trackInspector(app, *t);
    } else {
        ImGui::PushFont(fonts().semibold);
        ImGui::TextUnformatted("Proyecto");
        ImGui::PopFont();
        ImGui::Separator();
        const double sr = app.project_.sampleRate;
        infoRow(app, "Nombre", app.project_.name);
        infoRow(app, "Frecuencia", std::to_string(app.project_.sampleRate) + " Hz");
        char b[64];
        std::snprintf(b, sizeof b, "%.2f BPM, %d/%d", app.project_.bpm, app.project_.timeSigNum, app.project_.timeSigDen);
        infoRow(app, "Tempo", b);
        infoRow(app, "Tonalidad", app.project_.key.empty() ? "-" : app.project_.key);
        infoRow(app, "Duración", formatTime(double(app.project_.contentEnd()) / sr));
        infoRow(app, "Archivo", app.projectFile_.empty() ? "(sin guardar)" : fitPath(app.projectFile_, 1e6f));
        ImGui::Spacing();
        ImGui::PushTextWrapPos(0);
        dimText("Selecciona una pista o un clip para ver sus propiedades.");
        ImGui::PopTextWrapPos();
        ImGui::Separator();
        ImGui::TextDisabled("Marcadores");
        if (ImGui::Button("Añadir marcador en el cursor")) {
            app.beginEdit("Marcador");
            app.project_.markers.push_back({newId(), "Marcador " + std::to_string(app.project_.markers.size() + 1),
                                            app.engine_.position()});
            app.endEdit();
        }
        for (size_t i = 0; i < app.project_.markers.size(); ++i) {
            auto& m = app.project_.markers[i];
            ImGui::PushID(int(i));
            if (ui::smallButton("Ir")) app.seek(m.position);
            ImGui::SameLine();
            ImGui::Text("%s  %s", formatTime(double(m.position) / sr).c_str(), m.name.c_str());
            ImGui::SameLine();
            if (ui::smallButton("x")) {
                app.beginEdit("Eliminar marcador");
                app.project_.markers.erase(app.project_.markers.begin() + long(i));
                app.endEdit();
                ImGui::PopID();
                break;
            }
            ImGui::PopID();
        }
    }
    ImGui::End();
}

}  // namespace surge
