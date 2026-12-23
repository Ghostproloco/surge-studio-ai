// SURGE · Composicion (1.7): acordes, bajo, bateria y melodia por reglas en pistas de instrumento.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "dsp/instruments/instrument.h"
#include "services/compose/compose.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/mobile/phone.h"
#include "ui/theme/theme.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;
using compose::PartKind;

void App::composeSync() {
    auto& C = compose_;
    if (C.projectKey == project_.key) return;
    C.projectKey = project_.key;
    int k = 0;
    pitch::Scale sc = pitch::Scale::Major;
    if (compose::keyFromProject(project_, k, sc)) {
        const bool wasMinor = compose::isMinorScale(C.s.scale);
        C.s.key = k;
        C.s.scale = sc;
        // Si cambia el modo, el preajuste elegido se vuelve a escribir en el modo nuevo.
        if (C.preset >= 0 && wasMinor != compose::isMinorScale(sc)) {
            const auto& pr = compose::progressionPresets()[size_t(C.preset)];
            std::snprintf(C.prog, sizeof C.prog, "%s", compose::isMinorScale(sc) ? pr.minor : pr.major);
        }
    }
}

namespace {

// Comienzo del compas donde esta el cursor.
int64_t barAtCursor(const App& app) {
    const double bar = app.project_.samplesPerBar();
    return int64_t(std::floor(double(std::max<int64_t>(0, app.engine_.position())) / bar) * bar);
}

// La pista que uso la ultima vez esta parte, si sigue existiendo y no tiene nada en [at, at+len).
std::string reusableTrack(const App& app, const std::string& id, int64_t at, int64_t len) {
    const Track* t = app.project_.findTrack(id);
    if (!t || !t->isInstrument()) return {};
    for (const Clip& c : t->clips)
        if (c.start < at + len && c.end() > at) return {};
    return id;
}

bool addOne(App& app, PartKind kind, int64_t at, std::string& error) {
    auto& C = app.compose_;
    const int k = int(kind);
    C.s.progression = C.prog;
    std::string replace;
    if (C.replaceLast && app.project_.findClip(C.lastClip[k])) replace = C.lastClip[k];
    std::vector<compose::Chord> chords;
    if (!compose::parseProgression(C.s.progression, C.s.key, C.s.scale, chords, error)) return false;
    const int64_t len = compose::gridOf(app.project_).at(double(compose::partBars(C.s, chords.size()) *
                                                               compose::gridOf(app.project_).beatsPerBar));
    const std::string track = replace.empty() ? reusableTrack(app, C.trackId[k], at, len) : std::string();
    compose::PartResult r;
    if (!compose::addPartToProject(app.project_, kind, C.s, at, track, replace, r, error)) return false;
    C.trackId[k] = r.trackId;
    C.lastClip[k] = r.clipId;
    app.selectedTrack_ = r.trackId;
    return true;
}

}  // namespace

bool App::composePart(PartKind kind, std::string& error) {
    if (!hasProject_) {
        error = "Abre o crea un proyecto primero";
        return false;
    }
    composeSync();
    std::vector<compose::Chord> chords;
    if (!compose::parseProgression(compose_.prog, compose_.s.key, compose_.s.scale, chords, error)) return false;
    beginEdit(std::string("Componer: ") + compose::partKindName(kind));
    const bool ok = addOne(*this, kind, barAtCursor(*this), error);
    if (!ok) {
        // Se vuelve al estado de antes y se quita el paso de deshacer.
        if (editGroup_ == 0) history_.cancelLast(project_);
        return false;
    }
    endEdit();
    return true;
}

bool App::composeAll(std::string& error) {
    if (!hasProject_) {
        error = "Abre o crea un proyecto primero";
        return false;
    }
    composeSync();
    std::vector<compose::Chord> chords;
    if (!compose::parseProgression(compose_.prog, compose_.s.key, compose_.s.scale, chords, error)) return false;
    bool any = false;
    for (bool b : compose_.part) any = any || b;
    if (!any) {
        error = "Marca al menos una parte";
        return false;
    }
    beginEdit("Componer");
    const int64_t at = barAtCursor(*this);
    for (int k = 0; k < int(PartKind::Count); ++k)
        if (compose_.part[k] && !addOne(*this, PartKind(k), at, error)) {
            if (editGroup_ == 0) history_.cancelLast(project_);
            return false;
        }
    endEdit();
    return true;
}

void drawCompose(App& app) {
    auto& C = app.compose_;
    const float s = app.uiScale();
    if (!ui::beginTool("Composición###compose", &app.showCompose_, ImVec2(640 * s, 700 * s), ui::Icon::Keys)) {
        ImGui::End();
        return;
    }
    if (!phone::on()) ImGui::TextColored(vec(kViolet), "Composición por reglas");
    if (phone::on()) ImGui::TextWrapped("Acordes, bajo, batería y melodía hechos por reglas de armonía y ritmo, en el compás donde está el cursor. Luego se retocan nota a nota.");
    else ImGui::TextWrapped("Crea acordes, bajo, batería y melodía en pistas de instrumento, en el compás donde está el "
                       "cursor. Son reglas de armonía y ritmo (no un modelo entrenado): todo se puede editar después "
                       "en el piano roll y cada cosa se deshace con Ctrl+Z.");
    if (!app.hasProject_) {
        ImGui::TextDisabled("Abre o crea un proyecto.");
        ImGui::End();
        return;
    }
    app.composeSync();
    // En el teléfono, el botón de crear se queda abajo: no hay que recorrerlo todo para llegar a él.
    const bool ph = phone::on();
    const auto create = [&] {
        if (!ui::primaryButton("Crear las partes marcadas", ImVec2(-1, 0))) return;
        std::string err;
        if (!app.composeAll(err)) app.toast(err, kRed, 6);
        else app.toast("Partes creadas: dale al play", kGreen, 4);
    };
    if (ph) ImGui::BeginChild("##partes", ImVec2(0, -(tap(0) + ImGui::GetStyle().ItemSpacing.y)));
    ImGui::Separator();

    // ---- Tonalidad y progresion ----
    ImGui::TextColored(vec(kCyan), "Armonía");
    {
        ImGui::SetNextItemWidth(90 * s);
        if (ui::beginCombo(ph ? "Tonalidad##tonica" : "##tonica", pitch::pitchClassName(C.s.key))) {
            for (int k = 0; k < 12; ++k)
                if (ImGui::Selectable(pitch::pitchClassName(k), k == C.s.key)) C.s.key = k;
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        int minor = compose::isMinorScale(C.s.scale) ? 1 : 0;
        ImGui::SetNextItemWidth(110 * s);
        const char* modes[] = {"mayor", "menor"};
        if (ui::combo(ph ? "Modo" : "Tonalidad", &minor, modes, 2)) {
            C.s.scale = minor ? pitch::Scale::Minor : pitch::Scale::Major;
            if (C.preset >= 0) {
                const auto& pr = compose::progressionPresets()[size_t(C.preset)];
                std::snprintf(C.prog, sizeof C.prog, "%s", minor ? pr.minor : pr.major);
            }
        }
        if (!app.project_.key.empty()) {
            if (!ph) ImGui::SameLine();
            ImGui::TextDisabled("(la del proyecto: %s)", app.project_.key.c_str());
        }
    }
    const auto& presets = compose::progressionPresets();
    const bool minorKey = compose::isMinorScale(C.s.scale);
    ImGui::SetNextItemWidth(260 * s);
    if (ui::beginCombo("Progresión", C.preset >= 0 ? presets[size_t(C.preset)].name : "Escrita a mano")) {
        for (size_t i = 0; i < presets.size(); ++i) {
            char label[160];
            std::snprintf(label, sizeof label, "%s   %s", presets[i].name, minorKey ? presets[i].minor : presets[i].major);
            if (ImGui::Selectable(label, int(i) == C.preset)) {
                C.preset = int(i);
                std::snprintf(C.prog, sizeof C.prog, "%s", minorKey ? presets[i].minor : presets[i].major);
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetNextItemWidth(ph ? ImGui::GetContentRegionAvail().x - 40 * s : 260 * s);
    if (ImGui::InputText(titled("Acordes"), C.prog, sizeof C.prog)) C.preset = -1;
    ImGui::SameLine();
    helpMarker("Con grados: I V vi IV, i VI III VII, ii7 V7 Imaj7, bVII, IV/I (mayúscula = mayor, minúscula = "
               "menor). O con nombres: Am F C G, Lam Fa Do Sol, C/E, F#m7, Bbmaj7, Dsus4.");
    {
        std::vector<compose::Chord> chords;
        std::string err;
        if (compose::parseProgression(C.prog, C.s.key, C.s.scale, chords, err)) {
            std::string names;
            for (const auto& c : chords) names += (names.empty() ? "" : "  ") + compose::chordNameSpanish(c);
            ImGui::TextColored(vec(kGreen), "%s: %s", pitch::keyName(C.s.key, C.s.scale).c_str(), names.c_str());
            ImGui::TextDisabled("%d compases", compose::partBars(C.s, chords.size()));
        } else {
            ImGui::TextColored(vec(kRed), "%s", err.c_str());
        }
    }
    ImGui::SetNextItemWidth(120 * s);
    ui::sliderInt("Compases por acorde", &C.s.barsPerChord, 1, 4);
    sameLineIfFits(160 * s);
    ImGui::SetNextItemWidth(120 * s);
    ui::sliderInt("Repeticiones", &C.s.repeats, 1, 8);

    // ---- Partes ----
    ImGui::Separator();
    auto partHeader = [&](PartKind k, unsigned color, const char* text) {
        ui::checkbox((std::string("##part") + compose::partKindKey(k)).c_str(), &C.part[int(k)]);
        ImGui::SameLine();
        alignLabel();
        ImGui::TextColored(vec(color), "%s", text);
    };
    auto partButton = [&](PartKind k) {
        ImGui::SameLine();
        ImGui::PushID(int(k));
        const bool replace = C.replaceLast && app.project_.findClip(C.lastClip[int(k)]);
        if (ui::smallButton(replace ? "Sustituir" : "Crear")) {
            std::string err;
            if (!app.composePart(k, err)) app.toast(err, kRed, 6);
            else app.toast(std::string(compose::partKindName(k)) + (replace ? " cambiada" : " creada"), kGreen, 3);
        }
        ImGui::PopID();
    };

    partHeader(PartKind::Chords, kGreen, "Acordes (SURGE Synth, sonido de pad)");
    partButton(PartKind::Chords);
    ImGui::Indent();
    {
        int r = int(C.s.chordRhythm);
        ImGui::SetNextItemWidth(240 * s);
        if (ui::beginCombo("Ritmo##acordes", compose::chordRhythmName(C.s.chordRhythm))) {
            for (int i = 0; i < int(compose::ChordRhythm::Count); ++i)
                if (ImGui::Selectable(compose::chordRhythmName(compose::ChordRhythm(i)), i == r))
                    C.s.chordRhythm = compose::ChordRhythm(i);
            ImGui::EndCombo();
        }
    }
    ImGui::Unindent();

    partHeader(PartKind::Bass, kBlue, "Bajo (SURGE Synth, sonido de bajo)");
    partButton(PartKind::Bass);
    ImGui::Indent();
    {
        ImGui::SetNextItemWidth(240 * s);
        if (ui::beginCombo("Estilo##bajo", compose::bassStyleName(C.s.bassStyle))) {
            for (int i = 0; i < int(compose::BassStyle::Count); ++i)
                if (ImGui::Selectable(compose::bassStyleName(compose::BassStyle(i)), i == int(C.s.bassStyle)))
                    C.s.bassStyle = compose::BassStyle(i);
            ImGui::EndCombo();
        }
    }
    ImGui::Unindent();

    partHeader(PartKind::Drums, kRed, "Batería (SURGE Drums)");
    partButton(PartKind::Drums);
    ImGui::Indent();
    {
        ImGui::SetNextItemWidth(240 * s);
        if (ui::beginCombo("Estilo##bateria", compose::drumStyleName(C.s.drumStyle))) {
            for (int i = 0; i < int(compose::DrumStyle::Count); ++i) {
                char label[96];
                std::snprintf(label, sizeof label, "%s  (~%d bpm)", compose::drumStyleName(compose::DrumStyle(i)),
                              compose::drumStyleBpm(compose::DrumStyle(i)));
                if (ImGui::Selectable(label, i == int(C.s.drumStyle))) C.s.drumStyle = compose::DrumStyle(i);
            }
            ImGui::EndCombo();
        }
        const int bpm = compose::drumStyleBpm(C.s.drumStyle);
        if (std::lround(app.project_.bpm) != bpm) {
            char b[48];
            std::snprintf(b, sizeof b, "Tempo a %d bpm", bpm);
            sameLineIfFits(buttonWidth(b));
            if (ui::smallButton(b)) app.setTempo(bpm);
        }
        ui::checkbox("Redobles cada 4 compases", &C.s.drums.fills);
        sameLineIfFits(160 * s);
        ImGui::SetNextItemWidth((ph ? 160 : 110) * s);
        float sw = C.s.drums.swing * 100.0f;
        if (ui::sliderFloat("Swing", &sw, 0, 100, "%.0f %%")) C.s.drums.swing = sw / 100.0f;
        if (ph) sameLineIfFits(140 * s);
        ImGui::SetNextItemWidth((ph ? 140 : 110) * s);
        float hu = C.s.drums.humanize * 100.0f;
        if (ui::sliderFloat("Humanizar", &hu, 0, 100, "%.0f %%")) C.s.drums.humanize = hu / 100.0f;
        sameLineIfFits(170 * s);
        int seed = int(C.s.drums.seed);
        ImGui::SetNextItemWidth((phone::touch() ? 170 : 90) * s);
        if (ImGui::InputInt(titled("Variación##bat"), &seed)) C.s.drums.seed = uint32_t(std::clamp(seed, 1, 99999));
    }
    ImGui::Unindent();

    partHeader(PartKind::Melody, kVioletHi, "Melodía (SURGE Synth, sonido lead)");
    partButton(PartKind::Melody);
    ImGui::Indent();
    {
        ImGui::SetNextItemWidth(160 * s);
        float d = C.s.melody.density * 100.0f;
        if (ui::sliderFloat("Notas", &d, 0, 100, d < 34 ? "pocas" : d < 67 ? "normal" : "muchas")) C.s.melody.density = d / 100.0f;
        sameLineIfFits(170 * s);
        int seed = int(C.s.melody.seed);
        ImGui::SetNextItemWidth((phone::touch() ? 170 : 90) * s);
        if (ImGui::InputInt(titled("Variación##mel"), &seed)) C.s.melody.seed = uint32_t(std::clamp(seed, 1, 99999));
        sameLineIfFits(buttonWidth("Otra melodía"));
        if (ui::smallButton("Otra melodía")) {
            C.s.melody.seed = C.s.melody.seed % 99999 + 1;
            const bool keep = C.replaceLast;
            C.replaceLast = app.project_.findClip(C.lastClip[int(PartKind::Melody)]) != nullptr;
            std::string err;
            if (!app.composePart(PartKind::Melody, err)) app.toast(err, kRed, 6);
            C.replaceLast = keep;
        }
        int lo = C.s.melody.low, hi = C.s.melody.high;
        ImGui::SetNextItemWidth(220 * s);
        if (ImGui::DragIntRange2(titled("Registro"), &lo, &hi, 0.2f, 36, 96, "%d", "%d")) {
            C.s.melody.low = std::clamp(lo, 36, 84);
            C.s.melody.high = std::clamp(hi, C.s.melody.low + 12, 96);
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%s a %s", pitch::noteName(float(C.s.melody.low)).c_str(), pitch::noteName(float(C.s.melody.high)).c_str());
    }
    ImGui::Unindent();

    ImGui::Separator();
    ui::checkbox("Sustituir lo último generado (en lugar de añadir otro clip)", &C.replaceLast);
    ImGui::TextDisabled("Se pone en el compás %s.", app.formatBarsBeats(barAtCursor(app)).c_str());
    if (ph) ImGui::EndChild();
    create();
    ImGui::End();
}

}  // namespace surge
