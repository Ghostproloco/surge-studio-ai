// «Canción desde la letra»: el dibujo de la ventana. Lo que hace cada botón está en song_run.cpp.
//
// Dos caras: «Crear otra» (letra, estilo y quién la canta) y «La canción» (la que hay en el proyecto, línea a línea: cómo va,
// oírla, otra toma, otra melodía, cambiar la letra, pedir un cambio). Los botones no guardan nada aparte: los del estilo
// escriben en la frase, y los de la canción cambian su petición.
#include <algorithm>
#include <cmath>

#include "imgui_internal.h"
#include "services/beat/beat_phrase.h"
#include "services/lyrics/lyrics.h"
#include "services/media/links.h"
#include "services/util/paths.h"
#include "ui/beat/beat_ui.h"
#include "ui/components/widgets.h"
#include "ui/mobile/phone.h"
#include "ui/fx/fx.h"
#include "ui/platform/file_dialogs.h"
#include "ui/song/song_ui.h"
#include "ui/theme/theme.h"
#include "ui/voice_lab/voice_ui.h"

namespace surge {

using namespace ui;
using namespace theme;
using namespace beatui;
using song::Song;
using song::SongRequest;
using song::SungLine;
using Stage = SongUi::Stage;

namespace {

bool blank(const std::string& t) { return t.find_first_not_of(" \t\r\n") == std::string::npos; }
std::string count(int n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); }
// "+2 semitonos", "su altura"
std::string heightText(int st) { return st == 0 ? "La suya" : (st > 0 ? "+" : "\u2212") + count(std::abs(st), "semitono", "semitonos"); }

// Texto apagado que ocupa lo que haga falta.
void small(const std::string& text, unsigned color = kTextOff) {
    ImGui::PushStyleColor(ImGuiCol_Text, vec(color));
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

// Coloca lo siguiente pegado a la derecha de esta línea.
void toRight(float width) {
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - width));
}

// ---- Quién la canta y cómo -------------------------------------------------------------------------------------------

// Una opción con todas sus posibilidades a la vista. Devuelve la pulsada, o -1. 'on' = -1: ninguna (son varias a la vez).
int row(const char* label, const char* id, int on, const char* const items[], int n, float s, const char* tip) {
    const float w = ImGui::GetContentRegionAvail().x, x = 84 * s;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    if (w > (phone::touch() ? 460 : 300) * s) {   // el nombre, a media altura de sus botones
        const float lh = ImGui::GetTextLineHeight(), h = tap(30 * s);
        ImGui::GetWindowDrawList()->AddText(ImVec2(a.x, a.y + (h - lh) * 0.5f), col(kText), label);
        ImGui::Dummy(ImVec2(x - 8 * s, h));
        if (tip) ImGui::SetItemTooltip("%s", tip);
        ImGui::SetCursorScreenPos(ImVec2(a.x + x, a.y));
    } else {
        ImGui::TextUnformatted(label);
        if (tip) ImGui::SetItemTooltip("%s", tip);
    }
    // Estrecha: «Como el estilo» se queda en «Estilo» en vez de cortarse.
    const char* list[4];
    std::copy_n(items, std::min(n, 4), list);
    if (std::string(items[0]) == "Como el estilo" && ImGui::GetContentRegionAvail().x / 4 < ImGui::CalcTextSize(items[0]).x + 12 * s) list[0] = "Estilo";
    int v = on;
    return segmented(id, &v, list, std::min(n, 4)) ? v : -1;
}

float tuneAt(int step) {
    constexpr float k[] = {-1.0f, 0.1f, 0.35f, 0.9f};
    return k[std::clamp(step, 0, 3)];
}
int tuneStep(float tune) { return tune < 0 ? 0 : tune < 0.22f ? 1 : tune < 0.65f ? 2 : 3; }

// Las notas que hay que dar: entre cuáles va, si se llega dicho con palabras, y las dos puntas para probarlas.
void reachLine(App& app, const Song& now) {
    int low = 127, high = 0;
    for (const SungLine& l : now.parts.empty() ? std::vector<SungLine>() : now.parts[0].lines)
        for (const auto& v : l.notes)
            for (const song::SungNote& q : v)
                if (l.delivery != song::Delivery::Spoken) low = std::min(low, q.pitch), high = std::max(high, q.pitch);
    small(song::reach(now), kText2);
    if (high == 0) return;
    if (ui::smallButton("Oír la más alta")) songui::playNote(app, high);
    sameLineIfFits(buttonWidth("Oír la más grave"));
    if (ui::smallButton("Oír la más grave")) songui::playNote(app, low);
}

// Cambia 'r' y dice si ha cambiado. Las mismas filas valen para la que se va a crear y para la que ya hay. 'self': la canta la persona.
bool voiceRows(App& app, SongRequest& r, const Song& now, bool self) {
    const float s = app.uiScale();
    constexpr const char* says[] = {"Como el estilo", "Cantada", "Melódica", "Rapeada"};
    constexpr const char* back[] = {"Como el estilo", "Sin coros", "Pocos", "Muchos"};
    constexpr const char* tune[] = {"Como el estilo", "Natural", "Suave", "Marcado"};
    constexpr const char* pace[] = {"Suelta", "Normal", "Apretada"};
    constexpr const char* accent[] = {"Latino", "De España"};
    const SongRequest before = r;
    if (self) {
        const auto& who = song::singers();
        const char* names[4];
        for (size_t i = 0; i < 4; ++i) names[i] = who[i].name;
        if (const int v = row("Tu voz", "tuvoz", song::singerOf(r.voice), names, 4, s, "La canción se hace a la altura de quien la va a cantar"); v >= 0) r.voice = who[size_t(v)].range;
        if (now.ok) reachLine(app, now), ImGui::Dummy(ImVec2(0, 3 * s));
    }
    if (const int v = row("Estrofas", "estrofas", int(r.verse), says, 4, s, "Cómo se dice la letra de las estrofas. «Melódica» es rap con melodía."); v >= 0) r.verse = song::Delivery(v);
    if (const int v = row("Estribillo", "estribillo", int(r.chorus), says, 4, s, "Cómo se dice la letra del estribillo"); v >= 0) r.chorus = song::Delivery(v);
    const bool same = r.doubles == r.harmonies && r.harmonies == r.adlibs;
    if (const int v = row("Coros", "coros", same ? r.doubles + 1 : -1, back, 4, s, self ? "Cuántas voces de apoyo. Su melodía va en otra pista, callada, para que las oigas y las grabes. Los dobles son tu misma melodía, cantada otra vez." : "Dobles, segundas voces y adornos, cantados también por la voz"); v >= 0) r.doubles = r.harmonies = r.adlibs = v - 1;
    if (self) {   // el autotune es un efecto de su pista: hasta que no la hay, no hay a qué ponérselo
        constexpr const char* mine[] = {"Sin él", "Suave", "Marcado"};
        if (const int at = &r != &app.sg_->asked && &now == &app.sg_->now.song ? songui::tuneVoice(app) : -1; at >= 0)
            if (const int v = row("Autotune", "autotune", at, mine, 3, s, "Se lo pone a la pista de tu voz, en el tono de la canción"); v >= 0 && v != at) songui::tuneVoice(app, v);
    } else if (const int v = row("Autotune", "autotune", tuneStep(r.tune), tune, 4, s, "Cuánto se nota la afinación. «Natural» deja los pequeños deslices de una voz de verdad."); v >= 0) r.tune = tuneAt(v);
    const voice::VoiceCard* const c = self ? nullptr : songui::singer(app);
    if (c && c->hasManner()) {
        constexpr const char* own[] = {"La suya", "La del estilo"};
        std::string tip = "La suya: con su vibrato, sus ataques y la velocidad a la que canta, medidos al entrenarla.";
        for (const std::string& w : c->mannerWords()) tip += "\n" + w;
        if (const int v = row("Manera", "manera", r.ownWay ? 0 : 1, own, 2, s, tip.c_str()); v >= 0) r.ownWay = v == 0;
    }
    if (c && c->hasFlow()) {
        constexpr const char* flow[] = {"El suyo", "El del estilo"};
        const int now = song::hasFlow(r) ? 0 : 1;
        if (const int v = row("Ritmo", "suritmo", now, flow, 2, s, "El suyo: dice tus palabras como en sus canciones, entrando, apoyándose y respirando donde lo hace la persona.\nEl del estilo: como se suele cantar ese género.");
            v >= 0 && v != now) songui::setFlow(app, r, v == 0);
    }
    if (c && app.vl_.manner.model == c->path) {
        small("Mirando cómo canta la persona de esta voz... " + std::to_string(int(100 * app.vl_.manner.value->load())) + " %");
    } else if (c && app.voiceCanLearnManner(c->path)) {
        small(c->hasManner() ? "Va con el ritmo del estilo: el de esta persona aún no se ha mirado." : "Esta voz canta con la manera del estilo: aún no se ha mirado cómo canta la persona.");
        if (ui::smallButton(c->hasManner() ? "Que copie también su ritmo" : "Mirar cómo canta")) app.voiceLearnManner(std::string(c->path));
        ImGui::SetItemTooltip("Se mide en las frases con las que se entrenó. Son unos minutos y no la entrena otra vez.");
    }
    if (const int v = row("Letra", "ritmo", r.pace + 1, pace, 3, s, "Suelta: más aire entre las palabras. Apretada: más sílabas por compás."); v >= 0) r.pace = v - 1;
    if (const int v = row("Acento", "acento", int(r.accent), accent, 2, s, "De España distingue la zeta: «corazón», «cielo»"); v >= 0) r.accent = song::Accent(v);

    const bool roomy = ImGui::GetContentRegionAvail().x > 300 * s;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Altura");
    ImGui::SetItemTooltip("La canción entera más aguda o más grave, voz y música. La melodía es la misma.");
    ImGui::SameLine(ImGui::GetCursorStartPos().x + (roomy ? 84 * s : 60 * s));
    if (iconButton("##baja", Icon::Back, tap(27 * s), false, r.transpose <= -SongRequest::kMaxTranspose, "Un semitono más grave")) --r.transpose;
    ImGui::SameLine(0, 6 * s);
    const std::string h = heightText(r.transpose);
    ImGui::AlignTextToFramePadding();
    const float x = ImGui::GetCursorPosX(), w = 104 * s;
    ImGui::SetCursorPosX(x + std::max(0.0f, (w - ImGui::CalcTextSize(h.c_str()).x) * 0.5f));
    ImGui::TextUnformatted(h.c_str());
    ImGui::SameLine(x + w + 6 * s);
    if (iconButton("##sube", Icon::Forward, tap(27 * s), false, r.transpose >= SongRequest::kMaxTranspose, "Un semitono más aguda")) ++r.transpose;
    if (const auto [low, high] = song::sungRange(now); now.ok && high > 0) {   // lo que se canta, y no hasta dónde podría llegar
        const std::string t = "De " + song::noteName(low) + " a " + song::noteName(high);
        ImGui::SameLine(0, 10 * s);
        ImGui::AlignTextToFramePadding();
        if (ImGui::GetContentRegionAvail().x > ImGui::CalcTextSize(t.c_str()).x) ImGui::TextDisabled("%s", t.c_str());
        else ImGui::NewLine();
    }
    if (!self) songui::polishRow(app);
    return !(r == before);
}

// Lo que impide cantar, con el botón que lo arregla.
void voiceProblem(App& app) {
    const auto& vl = app.vl_;
    const float s = app.uiScale();
    const std::string why = songui::blocked(app);
    if (why.empty()) {
        const auto& t = app.sg_->tools;
        if (t.known && !t.ready)
            small(t.message.empty() || t.megabytes < 1 ? std::string("La primera vez se prepara la voz guía, que enseña a la tuya cómo va la melodía.")
                                                       : "La primera vez se baja la voz guía, que enseña a la tuya cómo va la melodía: " + std::to_string(int(std::lround(t.megabytes))) + " MB.");
        return;
    }
    voiceui::note(kYellow, why + ".");
    if (vl.installing) return;
    if (!vl.install.installed || vl.install.outdated) {
        if (ImGui::Button(vl.install.outdated ? "Actualizar el motor de voz" : "Instalar el motor de voz")) app.openVoiceLab("motor"), app.voiceAskInstall("");
        ImGui::SameLine(0, 8 * s);
        ImGui::TextDisabled("Mientras, la canción se puede crear sin cantar");
    } else if (const voice::VoiceCard* c = voiceui::current(app); c && !c->rights.complete()) {
        if (ImGui::Button("Decir de quién es")) app.voiceAskRights(c->path);
    } else if (!c) {
        if (ImGui::Button("Entrenar una voz")) app.openVoiceLab("entrenar");
    }
}

// ---- Crear -------------------------------------------------------------------------------------------------------------

constexpr const char* kStyles[] = {"Trap triste con autotune", "Reggaetón romántico con piano", "Balada de piano", "Pop alegre con muchos coros"};

// La forma de la canción: sus partes, a escala.
void form(App& app, const Song& d, float h) {
    const float s = app.uiScale(), w = ImGui::GetContentRegionAvail().x;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(w, h));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float r = 5 * s;
    if (!d.ok || d.bars() <= 0) {
        dl->AddRectFilled(a, ImVec2(a.x + w, a.y + h), col(kText, 0.04f), r);
        return;
    }
    for (const song::SongSection& x : d.sections) {
        const float x0 = a.x + w * float(x.firstBar) / float(d.bars()), x1 = a.x + w * float(x.firstBar + x.bars) / float(d.bars()) - 2 * s;
        const unsigned c = sectionColor(x.kind);
        dl->AddRectFilled(ImVec2(x0, a.y), ImVec2(x1, a.y + h), col(c, x.lyric < 0 ? 0.13f : 0.34f), r);
        const ImVec2 ts = ImGui::CalcTextSize(x.name.c_str());
        const std::string t = ts.x + 8 * s < x1 - x0 ? x.name : fitText(x.name.c_str(), x1 - x0 - 8 * s);
        if (x1 - x0 > 26 * s) dl->AddText(ImVec2(x0 + 5 * s, a.y + (h - ts.y) * 0.5f), col(mix(kText, c, 0.15f), x.lyric < 0 ? 0.65f : 1.0f), t.c_str());
        if (ImGui::IsMouseHoveringRect(ImVec2(x0, a.y), ImVec2(x1, a.y + h)) && ImGui::IsWindowHovered())
            ImGui::SetTooltip("%s: %d compases%s", x.name.c_str(), x.bars, x.lyric < 0 ? ", sin voz" : "");
    }
}

// Lo que conviene saber de la letra: palabras dudosas, líneas que no caben, tildes que faltan. Con su arreglo a un toque.
void notices(App& app, float maxHeight) {
    auto& sg = *app.sg_;
    const float s = app.uiScale();
    const std::vector<song::Notice>& all = sg.draft.ok ? sg.draft.notices : sg.letter.notices;
    if (all.empty()) return;
    int fixes = 0;
    for (const song::Notice& n : all) fixes += n.fix.empty() ? 0 : 1;
    heading(count(int(all.size()), "cosa que conviene mirar", "cosas que conviene mirar").c_str());
    std::string next;
    bool every = false;
    if (fixes > 1) {
        toRight(ImGui::CalcTextSize("Arreglar todo").x + (phone::touch() ? 22 : 14) * s);
        every = ui::smallButton("Arreglar todo");
    }
    if (phone::on()) ImGui::BeginChild("##avisos", ImVec2(0, 0), ImGuiChildFlags_AutoResizeY);
    else ImGui::BeginChild("##avisos", ImVec2(0, maxHeight));
    for (size_t i = 0; i < all.size(); ++i) {
        const song::Notice& n = all[i];
        ImGui::PushID(int(i));
        const bool bad = n.kind == song::NoticeKind::Unreadable || n.kind == song::NoticeKind::TooLong;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        drawIcon(ImGui::GetWindowDrawList(), bad ? Icon::Warning : n.fix.empty() ? Icon::Check : Icon::Spark, ImVec2(p.x + 7 * s, p.y + ImGui::GetTextLineHeight() * 0.5f), 13 * s, col(bad ? kYellow : n.fix.empty() ? kText2 : kCyan));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 20 * s);
        ImGui::PushStyleColor(ImGuiCol_Text, vec(bad ? kText : kText2));
        ImGui::TextWrapped("%s", n.text.c_str());
        ImGui::PopStyleColor();
        if (!n.fix.empty()) {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 20 * s);
            if (ui::smallButton("Arreglar")) next = song::withLyricLine(sg.lyrics, n.source, n.fix);
            ImGui::SameLine(0, 8 * s);
            if (phone::touch()) ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", fitText(("«" + n.fix + "»").c_str(), ImGui::GetContentRegionAvail().x).c_str());
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    if (every) {
        // De abajo arriba: cada arreglo parte una línea en dos y mueve las que tiene debajo.
        std::map<int, const song::Notice*, std::greater<>> fixes;
        for (const song::Notice& n : all)
            if (!n.fix.empty()) fixes.emplace(n.source, &n);
        next = sg.lyrics;
        for (const auto& [row, n] : fixes) next = song::withLyricLine(next, row, n->fix);
    }
    if (!next.empty()) sg.lyrics = next;
}

void openLyrics(App& app) {
    if (platform::kIsWeb) return app.lyr_.pickedAt = -1000, platform::webPickLyricsFile();  // llega por App::onDropFiles
    const auto r = platform::openLyricsFile();
    if (!r.available) {
        app.pathPromptTitle_ = "Escribe la ruta completa del archivo con la letra (.txt o .lrc)";
        app.pathPromptCallback_ = [&app](const std::string& p) { songui::takeLyricsFile(app, p); };
        app.showPathPrompt_ = true;
    } else if (r.accepted && !r.paths.empty()) {
        songui::takeLyricsFile(app, r.paths.front());
    }
}

// Lo que haya copiado, a la letra: si ya había algo, debajo.
void pasteLyrics(App& app) {
    platform::askClipboard([&app](const std::string& text) {
        if (blank(text)) return app.toast("No hay ninguna letra copiada. Cópiala en la otra app y vuelve.", kYellow, 6);
        std::string& now = app.sg_->lyrics;
        const std::string before = now;
        now = blank(now) ? text : now + "\n\n" + text;
        if (!blank(before)) app.offer("La letra copiada se ha puesto debajo de la que había.", {{"Quitarla", [&app, before] { app.sg_->lyrics = before; }}}, kGreen, 8);
    });
}

void lyricsColumn(App& app, float height) {
    auto& sg = *app.sg_;
    const float s = app.uiScale();
    const float top = ImGui::GetCursorPosY();
    heading("La letra");
    const std::string project = app.hasProject_ ? lyrics::toText(app.project_.lyrics) : std::string();
    const bool offer = !blank(project) && blank(sg.lyrics);
    const bool mark = sg.letter.ok() && !sg.letter.marked && !blank(sg.lyrics);
    const auto width = [&](const char* t) { return ImGui::CalcTextSize(t).x + 14 * s; };
    if (phone::on()) {  // en su propia fila, y pegar, a la vista
        if (ui::smallButton("Pegar")) pasteLyrics(app);
        ImGui::SameLine();
    } else
    toRight(width("Abrir archivo...") + (offer ? width("La del proyecto") + 6 * s : 0) + (mark ? width("Marcar las partes") + 6 * s : 0));
    if (offer) {
        if (ui::smallButton("La del proyecto")) sg.lyrics = project;
        ImGui::SetItemTooltip("La letra que ya tiene tu proyecto en el apuntador");
        if (phone::on()) sameLineIfFits(buttonWidth("Abrir archivo..."));
        else ImGui::SameLine(0, 6 * s);
    }
    if (mark) {
        if (ui::smallButton("Marcar las partes")) {
            const std::string before = std::exchange(sg.lyrics, song::withMarks(sg.lyrics, sg.letter));
            app.offer("Ya se ve qué es cada parte. Cambia los nombres si quieres otra cosa.", {{"Quitar los nombres", [&app, before] { app.sg_->lyrics = before; }}}, kGreen, 12);
        }
        ImGui::SetItemTooltip("Escribe en la letra cuál es cada estrofa y cuál el estribillo, para que lo puedas cambiar");
        if (phone::on()) sameLineIfFits(buttonWidth("Abrir archivo..."));
        else ImGui::SameLine(0, 6 * s);
    }
    if (ui::smallButton("Abrir archivo...")) openLyrics(app);
    const size_t warn = (sg.draft.ok ? sg.draft.notices : sg.letter.notices).size();
    const float notes = blank(sg.lyrics) || warn == 0 ? 0 : std::min(118.0f, 24.0f + 40.0f * float(warn)) * s;
    const float used = ImGui::GetCursorPosY() - top, below = 56 * s + (notes > 0 ? notes + 30 * s : 0);
    if (ImGui::IsWindowAppearing() && mayFocus() && blank(sg.lyrics)) ImGui::SetKeyboardFocusHere();
    inputMultiline("##letra", &sg.lyrics, ImVec2(-1, std::max((phone::on() ? 190 : 90) * s, height - used - below)),
                   "Escribe o pega aquí la letra, una línea por verso.\n\nSi quieres, marca las partes:\n[Verso]\n[Estribillo]\n[Puente]\n\nLo que pongas entre (paréntesis) lo cantan los coros.");
    form(app, sg.draft, 22 * s);
    if (blank(sg.lyrics)) {
        ImGui::TextDisabled("Aquí verás las partes de la canción");
    } else {
        std::string t = count(sg.letter.lines(), "línea", "líneas") + ", " + count(sg.letter.syllables(), "sílaba", "sílabas");
        if (sg.draft.ok) t += ". Dura " + clock(sg.draft.seconds()) + " a " + bpmText(sg.draft.bpm) + " BPM";
        ImGui::TextDisabled("%s", fitText(t.c_str(), ImGui::GetContentRegionAvail().x).c_str());
    }
    if (notes > 0) notices(app, notes);
}

void styleColumn(App& app) {
    auto& sg = *app.sg_;
    const float s = app.uiScale();
    heading("Cómo la quieres");
    if (inputPhrase("##estilo", &sg.style, ImVec2(-1, 46 * s), "El estilo, con tus palabras") && sg.mine) songui::read(app, true);
    const float at = ImGui::GetCursorScreenPos().y;
    if (blank(sg.style)) {
        bool first = true;
        for (const char* e : kStyles) {
            if (!first) flow(chipWidth(e, s), 6 * s);
            first = false;
            if (chip(e, false, kViolet, s)) sg.style = e;
        }
    } else {
        understood(sg.styleRead, s);
        if (!sg.styleNote.empty()) small(sg.styleNote, kText2);
        const float used = ImGui::GetCursorScreenPos().y - at, room = 54 * s;  // hueco fijo: los botones de abajo no bailan
        if (used < room) ImGui::Dummy(ImVec2(0, room - used - ImGui::GetStyle().ItemSpacing.y));
    }
    const beat::BeatRequest& r = sg.styleRead.request;
    bool named = false;
    for (const beat::PhrasePart& p : beat::phraseParts(sg.style)) named = named || p.facet == beat::Facet::Genre || p.facet == beat::Facet::Artist;
    bool first = true;
    for (int g = 0; g < int(beat::Genre::Count); ++g) {
        const char* const n = beatui::genreName(beat::Genre(g));
        if (!first) flow(chipWidth(n, s), 6 * s);
        first = false;
        if (chip(n, named && r.genre == beat::Genre(g), genreColor(beat::Genre(g)), s)) sg.style = beat::withGenre(sg.style, beat::Genre(g));
    }
    ImGui::Dummy(ImVec2(0, 1 * s));
    first = true;
    for (const MoodLook& m : moods()) {
        if (!first) flow(chipWidth(m.name, s), 6 * s);
        first = false;
        const bool on = !blank(sg.style) && (r.mood == m.mood || r.mood2 == m.mood);
        if (chip(m.name, on, m.color, s)) sg.style = beat::withMood(sg.style, on ? beat::Mood::None : m.mood);
    }
    ImGui::Dummy(ImVec2(0, 5 * s));

    heading("Quién la canta");
    if (platform::kIsWeb) {
        small("Aquí se hacen la música y la melodía, y la cantas tú. La voz entrenada canta en el programa de Windows: guarda el proyecto y ábrelo allí.", kText2);
    } else {
        const char* const who[] = {"Una voz entrenada", "La canto yo"};
        int w = sg.sing ? 0 : 1;
        if (segmented("quien", &w, who, 2)) sg.sing = w == 0;
        if (sg.sing) {
            voiceui::voicePicker(app);
            voiceProblem(app);
        } else {
            const bool choirs = std::any_of(sg.draft.parts.begin(), sg.draft.parts.end(), [&](const song::VoicePart& v) { return &v != &sg.draft.parts[0] && v.role != song::VoiceRole::Double && !v.lines.empty(); });
            small("Te dejo la melodía en una pista, con cada sílaba en su nota, para que la oigas y grabes encima. " + std::string(choirs ? "La de los coros va en otra, callada. " : "") + "La letra sale en el apuntador.", kText2);
        }
    }
    ImGui::Dummy(ImVec2(0, 5 * s));

    heading("Cómo canta");
    SongRequest q = sg.asked;
    if (voiceRows(app, q, sg.draft, platform::kIsWeb || !sg.sing)) {
        const SongRequest& was = sg.asked;
        auto& k = sg.pick;
        if (q.accent != was.accent) k.accent = int(q.accent);
        if (q.verse != was.verse) k.verse = int(q.verse);
        if (q.chorus != was.chorus) k.chorus = int(q.chorus);
        if (q.doubles != was.doubles || q.harmonies != was.harmonies || q.adlibs != was.adlibs) k.backing = q.doubles < 0 ? 3 : q.doubles;
        if (q.tune != was.tune) k.tune = q.tune < 0 ? 3 : tuneStep(q.tune) - 1;
        if (q.pace != was.pace) k.pace = q.pace;
        if (q.ownWay != was.ownWay) k.way = q.ownWay;
        if (q.ownFlow != was.ownFlow) k.flow = q.ownFlow;
        if (q.voice.mid != was.voice.mid) k.who = song::singerOf(q.voice);
        k.transpose += q.transpose - was.transpose;
        songui::read(app, true);
    }
    if (app.hasProject_ && hasOwnMaterial(app.project_)) {
        ui::checkbox("Al tempo de lo que ya tengo", &sg.toSong);
        ImGui::SetItemTooltip("Tu proyecto ya tiene algo grabado: la canción se hace a %s BPM%s y no se le cambia el tempo.", bpmText(app.project_.bpm).c_str(), app.project_.key.empty() ? "" : " y en su tono");
    }
}

void createFooter(App& app) {
    auto& sg = *app.sg_;
    const float s = app.uiScale();
    if (blank(sg.lyrics)) sg.mine = false;
    if (!phone::on()) ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 6 * s);
    ImGui::AlignTextToFramePadding();
    ImGui::BeginDisabled(blank(sg.lyrics));
    ui::checkbox("La letra es mía o tengo permiso para usarla", &sg.mine);
    ImGui::EndDisabled();
    const bool voice = sg.sing && songui::blocked(app).empty() && songui::singer(app);
    const char* const label = voice ? "Crear y cantar" : "Crear la canción";
    const bool ready = sg.draft.ok && sg.mine && !blank(sg.lyrics) && !songui::busy(sg);
    std::string t;
    if (songui::busy(sg)) t = "Espera a que termine lo de antes";
    else if (blank(sg.lyrics)) t = "Falta la letra";
    else if (!sg.draft.ok) t = sg.draft.error;
    else if (!sg.mine) t = "Falta marcar la casilla";
    else if (sg.now.has) t = "Cambia la canción que hay por esta";
    else if (!app.project_.beat.empty()) t = "Cambia la instrumental que hay por la suya";
    else if (!voice) t = "Unos " + std::to_string(std::max(1, int(std::ceil(sg.musicSeconds)))) + " s";
    if (phone::on()) {  // a todo lo ancho, y en el propio botón, por qué no se puede todavía
        ImGui::BeginDisabled(!ready);
        if (primaryButton((ready ? std::string(label) + "###crear" : fitText(t.c_str(), ImGui::GetContentRegionAvail().x - 34 * s) + "###crear").c_str(), ImVec2(-1, 0))) songui::create(app);
        ImGui::EndDisabled();
        return;
    }
    const float bw = 170 * s, left = ImGui::GetContentRegionAvail().x;
    // Si no caben los dos en la misma línea, el botón baja.
    if (ImGui::GetItemRectSize().x + bw + 30 * s < left) ImGui::SameLine();
    const float room = ImGui::GetContentRegionAvail().x - bw - 14 * s;
    const std::string shown = fitText(t.c_str(), std::max(0.0f, room));
    if (room > 40 * s) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + room - ImGui::CalcTextSize(shown.c_str()).x);
        ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, vec(sg.draft.ok || blank(sg.lyrics) ? kText2 : kYellow));
        ImGui::TextUnformatted(shown.c_str());
        ImGui::PopStyleColor();
        if (shown != t) ImGui::SetItemTooltip("%s", t.c_str());
        ImGui::SameLine(0, 14 * s);
    }
    ImGui::BeginDisabled(!ready);
    if (primaryButton(label, ImVec2(bw, 36 * s))) songui::create(app);
    ImGui::EndDisabled();
}

void creating(App& app) {
    auto& sg = *app.sg_;
    const float s = app.uiScale(), gap = 18 * s, foot = 50 * s;
    songui::read(app);
    const ImVec2 av = ImGui::GetContentRegionAvail();
    if (av.x > 720 * s) {
        const float w = std::floor((av.x - gap) * 0.47f), h = av.y - foot;
        ImGui::BeginChild("##letra", ImVec2(w, h));
        lyricsColumn(app, h);
        ImGui::EndChild();
        ImGui::SameLine(0, gap);
        ImGui::BeginChild("##estilo", ImVec2(0, h));
        styleColumn(app);
        ImGui::EndChild();
        createFooter(app);
        return;
    }
    // En el teléfono, el botón de crear se queda abajo (escribiendo, el teclado ya quita bastante sitio).
    const float fixed = !phone::on() ? 0 : phone::state().in.keyboard > 0 ? 0.0f : 2 * tap(0) + 2 * ImGui::GetStyle().ItemSpacing.y;
    ImGui::BeginChild("##todo", ImVec2(0, -fixed));
    lyricsColumn(app, 330 * s);
    ImGui::Dummy(ImVec2(0, 6 * s));
    styleColumn(app);
    if (!phone::on()) createFooter(app);
    ImGui::EndChild();
    if (fixed > 0) createFooter(app);
    (void)sg;
}

// ---- Lo que se está haciendo -------------------------------------------------------------------------------------------

void stageBar(App& app, const voice::SingProgress& w) {
    auto& sg = *app.sg_;
    if (!songui::busy(sg)) return;
    const float s = app.uiScale(), h = 58 * s, wd = ImGui::GetContentRegionAvail().x;
    std::string title, sub, line;
    double v = sg.progress->load();
    {
        const std::lock_guard<std::mutex> lk(sg.watch->m);
        line = sg.watch->line;
        title = sg.watch->text;
    }
    switch (sg.stage) {
        case Stage::Music: title = "Haciendo la música"; break;
        case Stage::Guide:
            if (title.empty()) title = "Preparando la voz guía";
            sub = line.empty() ? "Solo la primera vez" : line;
            break;
        case Stage::Singing:
            title = w.stage.empty() ? "Preparando la voz" : w.stage;
            v = w.value;
            sub = std::to_string(w.done()) + " de " + count(w.total(), "línea", "líneas");
            if (w.eta > 0) sub += ". Quedan " + links::roughTime(w.eta);
            if (!sg.queue.empty()) sub += ". Después, " + count(int(sg.queue.size()), "línea más", "líneas más");
            break;
        case Stage::Mixing: title = "Poniendo la voz en su sitio con la música"; break;
        case Stage::Idle: break;
    }
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + wd, a.y + h);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    fx::gradientV(dl, a, b, mix(kPanelHi, kViolet, 0.16f), mix(kPanel, kPink, 0.06f), 12 * s);
    fx::rgbBorder(dl, a, b, 12 * s, 1.3f * s, 3 * s, 6 * s, 0.75f);
    progressRing(dl, ImVec2(a.x + 31 * s, a.y + h * 0.5f), 17 * s, 3.4f * s, v > 0.003 ? v : -1.0);
    // Los pasos: música, voz y mezcla.
    const float bw = 88 * s, lh = ImGui::GetTextLineHeight();
    float right = b.x - bw - 24 * s;
    if (sg.withVoice && wd > 620 * s) {
        const int now = sg.stage == Stage::Music ? 0 : sg.stage == Stage::Mixing ? 2 : 1;
        constexpr const char* steps[] = {"Música", "Voz", "Mezcla"};
        for (int i = 2; i >= 0; --i) {
            const ImVec2 ts = ImGui::CalcTextSize(steps[i]);
            right -= ts.x + 30 * s;
            const unsigned c = i < now ? kGreen : i == now ? kVioletHi : kTextOff;
            const ImVec2 m(right + 9 * s, a.y + h * 0.5f);
            if (i < now) drawIcon(dl, Icon::Check, m, 13 * s, col(c));
            else dl->AddCircleFilled(m, (i == now ? 4.5f : 3.5f) * s, col(c));
            dl->AddText(ImVec2(right + 20 * s, a.y + (h - ts.y) * 0.5f), col(i == now ? kText : c), steps[i]);
        }
    }
    const float x = a.x + 62 * s;
    ImGui::PushFont(fonts().semibold);
    dl->AddText(ImVec2(x, sub.empty() ? a.y + (h - lh) * 0.5f : a.y + 11 * s), col(kText), fitText(title.c_str(), right - x - 10 * s).c_str());
    ImGui::PopFont();
    if (!sub.empty()) dl->AddText(ImVec2(x, a.y + 31 * s), col(kText2), fitText(sub.c_str(), right - x - 10 * s).c_str());
    ImGui::SetCursorScreenPos(ImVec2(b.x - bw - 12 * s, a.y + (h - tap(30 * s)) * 0.5f));
    const bool stopping = sg.cancel->load();
    ImGui::BeginDisabled(stopping);
    if (ImGui::Button(stopping ? "Parando..." : "Cancelar", ImVec2(bw, tap(30 * s)))) songui::cancel(app);
    ImGui::EndDisabled();
    ImGui::SetCursorScreenPos(ImVec2(a.x, b.y));
    ImGui::Dummy(ImVec2(wd, 3 * s));
}

// ---- La canción que hay ------------------------------------------------------------------------------------------------

using Act = std::function<void()>;   // lo que se pulsa se hace al acabar de dibujar: cambia la canción que se está dibujando

// Por dónde va, en pulsos de la canción.
double headTick(App& app) {
    const auto& n = app.sg_->now;
    return double(app.engine_.position() - n.start) / app.project_.sampleRate * n.song.bpm / 60.0 * beat::kTicksPerBeat;
}
void seekTick(App& app, double tick) {
    const auto& n = app.sg_->now;
    app.seek(n.start + int64_t(std::max(0.0, n.song.secondsOf(int(tick))) * app.project_.sampleRate));
}
// Lo que acaba de cambiar se ilumina y se va apagando (1: recién cambiado, 0: ya no).
float changedLight(App& app, const std::string& line) {
    const auto& sg = *app.sg_;
    const double age = ImGui::GetTime() - sg.changedAt, last = 1.8;
    if (age >= last || !sg.changed.count(line)) return 0;
    app.animating_ = true;
    if (app.reducedMotion()) return 0.6f;
    const float t = float(age / last);
    return (1 - t) * (1 - t * 0.4f);
}

// La melodía entera sobre las partes de la canción: lo cantado, encendido; lo que falta, apagado.
void strip(App& app, const voice::SingProgress& w, float h) {
    auto& sg = *app.sg_;
    const Song& d = sg.now.song;
    const float s = app.uiScale(), wd = ImGui::GetContentRegionAvail().x;
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + wd, a.y + h);
    ImGui::InvisibleButton("##melodia", ImVec2(wd, h));
    const bool over = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const double total = std::max(1, d.ticks());
    const auto X = [&](double tick) { return a.x + wd * float(tick / total); };
    dl->AddRectFilled(a, b, col(kBg, 0.55f), 10 * s);
    const float bar = 19 * s, y0 = a.y + bar + 7 * s, y1 = b.y - 7 * s;
    dl->PushClipRect(a, b, true);
    for (const song::SongSection& x : d.sections) {
        const float x0 = X(double(x.firstBar) * d.barTicks()), x1 = X(double(x.firstBar + x.bars) * d.barTicks()) - 1.5f * s;
        const unsigned c = sectionColor(x.kind);
        fx::gradientV(dl, ImVec2(x0, a.y), ImVec2(x1, b.y), mix(kBg, c, x.lyric < 0 ? 0.10f : 0.22f), mix(kBg, c, 0.04f), 7 * s);
        dl->AddRectFilled(ImVec2(x0, a.y), ImVec2(x1, a.y + bar), col(c, x.lyric < 0 ? 0.20f : 0.42f), 7 * s, ImDrawFlags_RoundCornersTop);
        if (x1 - x0 > 28 * s) dl->AddText(ImVec2(x0 + 6 * s, a.y + 2 * s), col(kText, 0.92f), fitText(x.name.c_str(), x1 - x0 - 10 * s).c_str());
    }
    int low = 127, high = 0;
    for (const song::VoicePart& p : d.parts)
        for (const SungLine& l : p.lines)
            for (const auto& y : l.notes)
                for (const song::SungNote& n : y) low = std::min(low, n.pitch), high = std::max(high, n.pitch);
    const float step = (y1 - y0) / float(std::max(8, high - low + 1));
    const double head = headTick(app);
    const voice::VoiceCard* const card = songui::singer(app);
    const unsigned mineColor = card ? voiceui::voiceColor(card->name) : kVioletHi;
    for (size_t k = d.parts.size(); k-- > 0;) {   // la principal, la última: queda encima
        const song::VoicePart& p = d.parts[k];
        for (const SungLine& l : p.lines) {
            const auto it = sg.stage == Stage::Singing || sg.stage == Stage::Mixing ? w.lines.find(l.id) : w.lines.end();
            const bool now = it != w.lines.end() && it->second.state == voice::SingProgress::State::Singing;
            const bool todo = sg.now.pending.count(l.id) != 0 && !sg.own.voice.lines.count(l.id) && !(it != w.lines.end() && it->second.state == voice::SingProgress::State::Done);
            const unsigned c = k == 0 ? mineColor : mix(mineColor, kCyan, 0.55f);
            const float alpha = (k == 0 ? 1.0f : 0.40f) * (todo ? 0.42f : 0.95f), lit = k == 0 || p.id == "coros" ? changedLight(app, l.id) : 0;
            for (const auto& y : l.notes)
                for (const song::SungNote& n : y) {
                    const float yy = y1 - (float(n.pitch - low) + 1) * step;
                    const bool hot = k == 0 && head >= n.start && head < n.end() && app.engine_.isPlaying();
                    const ImVec2 p0(X(n.start), yy), p1(std::max(X(n.end()) - 0.6f, X(n.start) + 1.2f), yy + std::max(2.2f * s, step * 0.86f));
                    dl->AddRectFilled(p0, p1, col(hot || now ? mix(c, 0xFFFFFF, 0.55f) : mix(c, kCyan, 0.85f * lit), hot || now ? 1.0f : std::max(alpha, lit)), 1.6f * s);
                    if (hot || lit > 0) {
                        fx::additive(dl);
                        fx::glowDot(dl, ImVec2((p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f), 15 * s, hot ? col(c, 0.55f) : col(kCyan, 0.40f * lit));
                        fx::normal(dl);
                    }
                }
        }
    }
    if (head >= 0 && head <= total) {
        const float x = X(head);
        fx::additive(dl);
        fx::glow(dl, ImVec2(x, a.y), ImVec2(x + 1, b.y), 7 * s, col(kVioletHi, 0.35f), 0);
        fx::normal(dl);
        dl->AddLine(ImVec2(x, a.y), ImVec2(x, b.y), col(kText, 0.95f), 1.5f * s);
    }
    dl->PopClipRect();
    dl->AddRect(a, b, col(kBorder), 10 * s);
    const double under = std::clamp(double(ImGui::GetIO().MousePos.x - a.x) / std::max(1.0f, wd), 0.0, 1.0) * total;
    if (ImGui::IsItemActive()) seekTick(app, under);
    if (over) {
        const SungLine* at = nullptr;
        for (const SungLine& l : d.parts[0].lines)
            if (!l.empty() && under >= l.start() && under < l.end()) at = &l;
        ImGui::SetTooltip("%s%s%s", clock(d.secondsOf(int(under))).c_str(), at ? "  " : "", at ? at->line.text.c_str() : "");
    }
}

struct LineLook {
    bool todo, queued, singing, done, failed;
    bool mine, redo;   // lo ha grabado la persona; y hay que volver a grabarlo
    const char* polish;   // qué ha hecho con él la IA que repasa la voz: "Repasado por la IA". nullptr: nada
    bool better;          // y si suena lo repasado
    double value;
    std::string message;
};

// Un verso: cómo va, su texto y lo que se puede hacer con él.
void lineRow(App& app, const SungLine& l, const LineLook& k, bool here, bool choir, Act& act) {
    auto& sg = *app.sg_;
    const Song& d = sg.now.song;
    const bool touch = phone::touch();   // más alto, con el verso entero en dos líneas si hace falta y un lápiz para cambiarlo
    const float s = app.uiScale(), w = ImGui::GetContentRegionAvail().x, ic = (touch ? 40 : 24) * s;
    ImGui::PushID(l.id.c_str());
    const bool editing = sg.editingId == l.id;
    const bool can = !songui::blocked(app).empty() ? false : songui::singer(app) != nullptr;
    const int buttons = (can ? 3 : 2) + (touch ? 1 : 0);
    const bool voiced = can || !d.sungBy.empty();   // si la canta la persona, no hay nada pendiente de cantar
    const SongUi::Rewrite* const wait = songui::rewritten(sg, l.line.source);
    const std::string text = wait ? wait->now : choir ? "(" + l.line.text + ")" : l.line.text;
    const float lines = w - (ic + 3 * s) * float(buttons) - 36 * s;
    const float h = touch ? std::max(46 * s, ImGui::CalcTextSize(text.c_str(), nullptr, false, lines).y + 14 * s) : 31 * s;
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    const float bx = b.x - (ic + 3 * s) * float(buttons) - 4 * s;
    const auto edit = [&] {
        sg.editingId = l.id;
        sg.editingText = wait ? wait->now : song::lyricLine(d.request.lyrics, l.line.source);
        sg.editingFocus = true;
    };
    if (editing) {
        ImGui::SetCursorScreenPos(ImVec2(a.x + (touch ? 2 : 26) * s, a.y + (touch ? 1 : 2) * s));
        ImGui::SetNextItemWidth(touch ? w - 4 * s : bx - a.x - 40 * s);
        if (sg.editingFocus) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputTextEx("##verso", nullptr, sg.editingText.data(), int(sg.editingText.capacity()) + 1, ImVec2(0, 0), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackResize,
                                              [](ImGuiInputTextCallbackData* c) {
                                                  auto* t = static_cast<std::string*>(c->UserData);
                                                  if (c->EventFlag == ImGuiInputTextFlags_CallbackResize) t->resize(size_t(c->BufTextLen)), c->Buf = t->data();
                                                  return 0;
                                              },
                                              &sg.editingText);
        // Con el dedo, el cursor al final y sin nada elegido: se viene a corregir una palabra, y la primera letra no puede borrar el verso.
        if (touch && ImGui::IsItemActivated())
            if (ImGuiInputTextState* const st = ImGui::GetInputTextState(ImGui::GetItemID())) st->ClearSelection();
        const bool left = !sg.editingFocus && ImGui::IsItemDeactivated();
        sg.editingFocus = false;
        if (sg.editingText != (wait ? wait->now : song::lyricLine(d.request.lyrics, l.line.source)))
            app.typing([&app, source = l.line.source, now = sg.editingText] { app.sg_->editingId.clear(), songui::rewrite(app, source, now); }, true);
        if (enter || left) {   // salir haciendo clic en otro sitio también vale; con Escape vuelve a decir lo de antes
            sg.editingId.clear();
            act = [&app, source = l.line.source, now = sg.editingText] { songui::rewrite(app, source, now); };
        }
        ImGui::SetCursorScreenPos(ImVec2(a.x, b.y));
        ImGui::Dummy(ImVec2(w, 0));
        ImGui::PopID();
        return;
    }
    ImGui::SetNextItemAllowOverlap();
    const bool hit = ImGui::InvisibleButton("##v", ImVec2(w, h));
    const bool over = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenOverlappedByItem);
    const float hv = fx::hoverOf(ImGui::GetItemID());
    if (over && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && ImGui::GetIO().MousePos.x < bx) {
        edit();
    } else if (hit) {
        act = [&app, at = l.start()] { seekTick(app, at); };
    }
    if (over && ImGui::GetIO().MousePos.x < bx) {
        std::string tip = touch ? "El lápiz cambia su letra." : "Doble clic para cambiar su letra.";
        if (k.failed) tip = "No ha salido: " + (k.message.empty() ? std::string("vuelve a pedirla") : k.message) + "\n" + tip;
        else if (wait) tip = "Se cambia en cuanto acabe lo que está haciendo.\n" + tip;
        else if (k.redo) tip = "La grabaste con otra melodía, o con otras palabras: hay que volver a grabarla.\n" + tip;
        else if (k.mine) tip = "La tienes grabada.\n" + tip;
        else if (k.todo && voiced) tip = "Aún no la ha cantado la voz.\n" + tip;
        if (l.edited) tip = "Su melodía la has escrito tú: no se cambia sola.\n" + tip;
        if (k.polish) tip = std::string(k.polish) + (k.better ? ".\n" : ": se queda como lo cantó la voz.\n") + tip;
        ImGui::SetItemTooltip("%s", tip.c_str());
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (here) dl->AddRectFilled(a, b, col(kViolet, 0.20f), 7 * s);
    else if (hv > 0) dl->AddRectFilled(a, b, col(kText, 0.05f * hv), 7 * s);
    if (const float lit = changedLight(app, l.id); lit > 0) dl->AddRectFilled(a, b, col(kCyan, 0.20f * lit), 7 * s);
    const ImVec2 dot(a.x + 13 * s, a.y + h * 0.5f);
    if (k.singing) {   // se va llenando según la canta
        fx::gradientV(dl, a, ImVec2(a.x + w * float(std::clamp(k.value, 0.02, 1.0)), b.y), col(kViolet) ? mix(kPanelHi, kViolet, 0.55f) : kViolet, mix(kPanel, kPink, 0.35f), 7 * s);
        progressRing(dl, dot, 7 * s, 2.2f * s, -1.0);  // al paso de cualquier trabajo largo: el ordenador, para cantar
    } else if (k.failed) {
        drawIcon(dl, Icon::Warning, dot, 15 * s, col(kYellow));
    } else if (k.queued || wait) {
        progressRing(dl, dot, 6 * s, 2 * s, 0.25);
    } else if (k.redo) {
        drawIcon(dl, Icon::Warning, dot, 15 * s, col(kYellow));
    } else if (k.mine) {
        drawIcon(dl, Icon::Mic, dot, 13 * s, col(kGreen));
    } else if (!voiced) {
        dl->AddCircleFilled(dot, 2.5f * s, col(kTextOff, 0.8f));
    } else if (k.todo) {
        dl->AddCircle(dot, 5.5f * s, col(kText2, 0.8f), 0, 1.5f * s);
    } else if (k.better) {
        drawIcon(dl, Icon::Spark, dot, 15 * s, col(kVioletHi));
    } else {
        drawIcon(dl, Icon::Check, dot, 14 * s, col(kGreen));
    }
    const std::string t = clock(d.secondsOf(l.start()));
    const float tw = ImGui::CalcTextSize("0:00").x, ty = a.y + (h - ImGui::GetTextLineHeight()) * 0.5f;
    ImGui::PushFont(here ? fonts().semibold : fonts().regular);
    const ImU32 ink = col(here ? kText : choir ? kText2 : mix(kText2, kText, 0.75f + 0.25f * hv));
    if (touch) dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(a.x + 28 * s, a.y + (h - ImGui::CalcTextSize(text.c_str(), nullptr, false, lines).y) * 0.5f), ink, text.c_str(), nullptr, lines + 6 * s);
    else dl->AddText(ImVec2(a.x + 28 * s, ty), ink, fitText(text.c_str(), bx - a.x - 44 * s - tw).c_str());
    ImGui::PopFont();
    if (!touch) dl->AddText(ImVec2(bx - tw - 8 * s, ty), col(kTextOff), t.c_str());
    const auto button = [&](int i, const char* id, Icon icon, const char* tip, bool off) {
        ImGui::SetCursorScreenPos(ImVec2(bx + (ic + 3 * s) * float(i), a.y + (h - ic) * 0.5f));
        return iconButton(id, icon, ic, false, off, tip);
    };
    const std::string id = l.id;
    int i = 0;
    if (button(i++, "##oir", Icon::Play, "Oírla desde aquí", false)) act = [&app, id] { songui::hear(app, id); };
    const bool off = sg.stage == Stage::Music || sg.stage == Stage::Guide;
    if (touch && button(i++, "##letra", Icon::Pencil, "Cambiar su letra", false)) edit();
    if (can && button(i++, "##toma", Icon::Redo, "Otra toma: las mismas notas, cantadas otra vez", off)) act = [&app, id] { songui::again(app, id, false); };
    if (button(i++, "##otra", Icon::Spark, choir ? "Este lo cantan los coros: su melodía va con los acordes" : "Otra melodía para este verso. En un estribillo cambia en todas sus vueltas.", off || choir)) act = [&app, id] { songui::again(app, id, true); };
    ImGui::SetCursorScreenPos(ImVec2(a.x, b.y));
    ImGui::Dummy(ImVec2(w, 0));
    ImGui::PopID();
}

void lineList(App& app, const voice::SingProgress& w, Act& act) {
    auto& sg = *app.sg_;
    const Song& d = sg.now.song;
    const float s = app.uiScale();
    if (!sg.whole && !sg.wholeLeft.empty() && sg.wholeOf == d.request.lyrics) sg.whole = true, sg.wholeText = std::exchange(sg.wholeLeft, {});   // se quedó a medias
    if (sg.whole) {   // la letra entera
        heading("La letra entera");
        const ImVec2 av = ImGui::GetContentRegionAvail();
        inputMultiline("##entera", &sg.wholeText, ImVec2(-1, std::max(120 * s, (phone::on() ? 320 * s : av.y) - 68 * s)));
        small("Los versos que no cambies se quedan con su melodía y su voz.", kText2);
        const bool same = blank(sg.wholeText) || sg.wholeText == d.request.lyrics;
        const auto apply = [&app, text = sg.wholeText] { app.sg_->whole = false, songui::changeLyrics(app, text); };
        ImGui::BeginDisabled(same || songui::busy(sg));
        if (primaryButton("Aplicar", ImVec2(120 * s, tap(30 * s)))) act = apply;
        ImGui::EndDisabled();
        if (!same) app.typing([] {}, true);   // hay algo sin guardar, pero solo entra con «Aplicar»: si se cierra el programa, la caja vuelve como estaba
        ImGui::SameLine(0, 8 * s);
        if (ImGui::Button("Dejarla como estaba", ImVec2(0, tap(30 * s)))) sg.whole = false;
        return;
    }
    const bool polished = sg.polish.state == song::PolishState::Polished && !phone::on();
    const bool some = polished && std::any_of(sg.polish.lines.begin(), sg.polish.lines.end(), [&](const auto& x) { return x.second == song::PolishWhy::Good && !sg.now.pending.count(x.first); });
    const auto legend = [&] {   // qué quiere decir esa estrella
        const ImVec2 p = ImGui::GetCursorScreenPos();
        drawIcon(ImGui::GetWindowDrawList(), Icon::Spark, ImVec2(p.x + 13 * s, p.y + ImGui::GetTextLineHeight() * 0.5f), 13 * s, col(kVioletHi));
        ImGui::SetCursorScreenPos(ImVec2(p.x + 28 * s, p.y));
        ImGui::TextDisabled("Repasado por la IA");
    };
    const bool room = ImGui::GetContentRegionAvail().x > ImGui::CalcTextSize("Verso a verso Repasado por la IA Cambiar la letra entera").x + 70 * s;
    heading("Verso a verso");
    if (some && room) ImGui::SameLine(0, 8 * s), legend();
    toRight(ImGui::CalcTextSize("Cambiar la letra entera").x + (phone::touch() ? 22 : 14) * s);
    if (ui::smallButton("Cambiar la letra entera")) sg.whole = true, sg.wholeText = d.request.lyrics;
    if (phone::touch()) {  // con el dedo no hay globos que lo expliquen
        const struct {
            Icon icon;
            const char* text;
        } keys[] = {{Icon::Play, "Oírlo"}, {Icon::Pencil, "Cambiar la letra"}, {Icon::Spark, "Otra melodía"}};
        ImDrawList* const dl = ImGui::GetWindowDrawList();
        const float lh = ImGui::GetTextLineHeight();
        bool first = true;
        for (const auto& k : keys) {
            const float w = 20 * s + ImGui::CalcTextSize(k.text).x;
            if (!first) flow(w, 16 * s);
            first = false;
            const ImVec2 p = ImGui::GetCursorScreenPos();
            drawIcon(dl, k.icon, ImVec2(p.x + 7 * s, p.y + lh * 0.5f), 13 * s, col(kText2));
            dl->AddText(ImVec2(p.x + 20 * s, p.y), col(kText2), k.text);
            ImGui::Dummy(ImVec2(w, lh));
        }
    }
    if (some && !room) legend();
    ImGui::BeginChild("##versos", ImVec2(0, 0), phone::on() ? ImGuiChildFlags_AutoResizeY : 0);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 1 * s));
    const double head = headTick(app);
    const bool playing = app.engine_.isPlaying();
    int section = -1;
    std::string heard;
    for (const SungLine* const each : songui::verses(d)) {
        const SungLine& l = *each;
        if (l.section != section && l.section >= 0 && l.section < int(d.sections.size())) {
            if (section >= 0) ImGui::Dummy(ImVec2(0, 5 * s));
            section = l.section;
            const song::SongSection& x = d.sections[size_t(section)];
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float lh = ImGui::GetTextLineHeight();
            dl->AddRectFilled(ImVec2(p.x + 4 * s, p.y + 2 * s), ImVec2(p.x + 8 * s, p.y + lh + 1 * s), col(sectionColor(x.kind)), 2 * s);
            ImGui::PushFont(fonts().semibold);
            dl->AddText(ImVec2(p.x + 16 * s, p.y + 1 * s), col(mix(sectionColor(x.kind), kText, 0.45f)), x.name.c_str());
            ImGui::PopFont();
            ImGui::Dummy(ImVec2(1, lh + 5 * s));
        }
        LineLook k{};
        const auto it = sg.stage == Stage::Singing || sg.stage == Stage::Mixing ? w.lines.find(l.id) : w.lines.end();
        using State = voice::SingProgress::State;
        k.queued = std::any_of(sg.queue.begin(), sg.queue.end(), [&](const SongUi::Ask& q) { return q.line == l.id; });
        k.todo = sg.now.pending.count(l.id) != 0;
        k.mine = sg.own.voice.lines.count(l.id) != 0;
        k.redo = sg.own.redo.count(l.id) != 0;   // también si lo de antes está callado y ya no cuenta como grabado
        if (const auto q = sg.polish.lines.find(l.id); polished && q != sg.polish.lines.end()) k.polish = song::polishWhy(q->second), k.better = q->second == song::PolishWhy::Good;
        if (it != w.lines.end()) {
            k.singing = it->second.state == State::Singing;
            k.failed = it->second.state == State::Failed;
            k.done = it->second.state == State::Done;
            k.todo = !k.done;
            k.value = it->second.value;
            k.message = it->second.message;
        }
        const int from = l.start(), to = l.end();
        const bool here = head >= from - 40 && head < to + beat::kTicksPerBeat / 2 && (playing || head > from);
        const bool choir = d.find(l.id) == nullptr || d.find(l.id)->empty();
        lineRow(app, l, k, here && heard.empty(), choir, act);
        if (here && heard.empty()) {
            heard = l.id;
            // Mientras suena, la lista la sigue; si se tiene el ratón encima, no se mueve sola.
            if (playing && heard != sg.heardLine && !phone::on() && !ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)) ImGui::SetScrollHereY(0.4f);
        }
    }
    if (!heard.empty()) sg.heardLine = heard;
    ImGui::PopStyleVar();
    ImGui::EndChild();
}

struct Quick {
    const char *label, *phrase;
};
constexpr Quick kQuick[] = {{"Más lenta", "más lenta"}, {"Más rápida", "más rápida"}, {"Más triste", "más triste"}, {"Más alegre", "más alegre"}, {"Más oscura", "más oscura"}, {"Más energía", "con más energía"},
                            {"Con piano", "con piano"}, {"Con guitarra", "con guitarra"}, {"Con 808", "con 808"}, {"Otra música", "cambia los sonidos"}};

// La canta la persona, y no una voz entrenada.
bool bySelf(App& app) {
    const auto& sg = *app.sg_;
    return sg.now.song.sungBy.empty() && (!sg.own.voice.tracks.empty() || !sg.sing || !songui::singer(app) || !songui::blocked(app).empty());
}

// Lo que lleva grabado la persona, lo que tiene que volver a grabar y las melodías que la acompañan.
void ownVoice(App& app, Act& act) {
    const auto& sg = *app.sg_;
    const Project& p = app.project_;
    const float s = app.uiScale();
    const Track *const guide = p.findTrack(p.song.melodyId), *const choir = p.findTrack(p.song.choirId);
    const std::vector<song::VoicePart>& parts = sg.now.song.parts;
    const bool any = !sg.own.voice.lines.empty(),
               lacks = !choir && bySelf(app) && std::any_of(parts.begin(), parts.end(), [&](const song::VoicePart& v) { return &v != &parts[0] && v.role != song::VoiceRole::Double && !v.lines.empty(); });
    if (!any && !choir && !lacks && sg.own.redo.empty()) return;
    heading("Tu voz");
    if (any) {
        const int all = int(songui::verses(sg.now.song).size()), have = std::min(all, int(sg.own.voice.lines.size()));
        small(have == all ? std::string("Tienes grabados todos los versos.") : "Tienes grabados " + std::to_string(have) + " de " + count(all, "verso", "versos") + ".", kText2);
    }
    if (!sg.own.redo.empty()) {
        const std::string id = sg.own.redo.begin()->first;
        voiceui::note(kYellow, sg.own.redo.size() == 1 ? "Hay un verso que tienes que volver a grabar: lo que dice o su melodía ha cambiado." : "Hay " + std::to_string(sg.own.redo.size()) + " versos que tienes que volver a grabar: lo que dicen o su melodía ha cambiado. Están marcados en la lista.");
        if (ui::smallButton("Ir al primero")) act = [&app, id] { songui::hear(app, id); };
        sameLineIfFits(buttonWidth("Así me vale"));
        if (ui::smallButton("Así me vale")) act = [&app] { app.sg_->own.redo.clear(); };
    }
    const auto toggle = [&](const Track* t, const char* label, const char* tip) {
        if (!t) return;
        bool on = !t->mute;
        if (ui::checkbox(label, &on)) act = [&app, id = t->id, on, name = std::string(label)] {
            app.beginEdit(name);
            if (Track* const x = app.project_.findTrack(id)) x->mute = !on;
            app.endEdit();
        };
        ImGui::SetItemTooltip("%s", tip);
    };
    if (any) toggle(guide, "Oír la melodía de guía", "El sinte que toca tus notas. Para grabar viene bien; con tu voz puesta, sobra.");
    toggle(choir, "Oír la melodía de los coros", "Va en su propia pista: enciéndela para aprendértelos y grábalos en otra.");
    if (lacks) {
        if (ui::smallButton("Poner la melodía de los coros")) act = [&app] { songui::addChoirs(app); };
        ImGui::SetItemTooltip("Los coros los cantas tú. Con esto tienes su melodía en una pista, callada, para aprendértelos y grabarlos.");
    }
    ImGui::Dummy(ImVec2(0, 5 * s));
}

void changesColumn(App& app, Act& act) {
    auto& sg = *app.sg_;
    const float s = app.uiScale();
    const bool busy = songui::busy(sg);
    // Lo último que ha salido mal, o lo que conviene oír.
    if (!sg.error.empty()) {
        voiceui::note(kRed, sg.error);
        if (ui::smallButton("Entendido")) sg.error.clear();
        ImGui::Dummy(ImVec2(0, 4 * s));
    }
    const voice::SungRange& r = sg.range;
    if (r.known && r.suggest != 0 && !busy) {
        const int n = std::abs(r.suggest);
        const double part = r.suggest < 0 ? r.above : r.below;
        voiceui::note(kCyan, std::to_string(int(std::lround(part * 100))) + " % de la canción queda más " + (r.suggest < 0 ? "aguda" : "grave") + " que lo que practicó esta voz al entrenarse. " +
                                 (r.suggest < 0 ? "Bajándola " : "Subiéndola ") + count(n, "semitono", "semitonos") + " sonaría más natural.");
        const std::string t = std::string(r.suggest < 0 ? "Bajarla " : "Subirla ") + std::to_string(n) + " y cantarla otra vez";
        if (ImGui::Button(t.c_str()))
            act = [&app, st = r.suggest] {
                SongRequest q = app.sg_->now.song.request;
                q.transpose = std::clamp(q.transpose + st, -SongRequest::kMaxTranspose, SongRequest::kMaxTranspose);
                songui::change(app, q, "Cambiar la altura", true);
            };
        ImGui::Dummy(ImVec2(0, 4 * s));
    }
    const bool self = bySelf(app);
    const std::vector<std::string>& hand = self ? sg.now.selfEdits : sg.now.edits;
    const size_t edits = std::min<size_t>(hand.size(), 3);
    for (size_t i = 0; i < edits; ++i) voiceui::note(self ? kText2 : kYellow, hand[i]);
    if (hand.size() > edits) small("Y " + count(int(hand.size() - edits), "aviso más de la melodía cambiada a mano.", "avisos más de la melodía cambiada a mano."));
    for (const std::string& t : sg.warnings) voiceui::note(kYellow, t);
    if (edits > 0 || !sg.warnings.empty()) ImGui::Dummy(ImVec2(0, 4 * s));
    ownVoice(app, act);

    heading("Pídele un cambio");
    bool space = false;
    if (inputPhrase("##cambio", &sg.change, ImVec2(-1, 46 * s), "Más lenta, con piano, sin coros...", &space) && !blank(sg.change)) {
        act = [&app, text = sg.change] { app.sg_->change.clear(), songui::request(app, text); };   // si está trabajando, se hace en cuanto acabe
    }
    if (space) app.togglePlay();
    if (!sg.waiting.empty() && beatui::waiting(sg.waiting, s)) sg.waiting.clear();
    bool first = true;
    for (const Quick& q : kQuick) {
        if (!first) flow(chipWidth(q.label, s), 6 * s);
        first = false;
        if (chip(q.label, false, kViolet, s)) act = [&app, p = q.phrase] { songui::request(app, p); };
    }
    ImGui::Dummy(ImVec2(0, 5 * s));
    ImGui::BeginDisabled(busy);
    heading("Cómo canta");
    SongRequest q = sg.now.song.request;
    if (voiceRows(app, q, sg.now.song, bySelf(app))) act = [&app, q] { songui::change(app, q, "Cambiar cómo canta", false); };
    if (const voice::VoiceCard* const c = bySelf(app) ? nullptr : songui::singer(app); c && c->hasManner() && q.ownWay && sg.now.song.sungBy == c->path && !song::sungOwnWay(sg.now.song, c->path)) {
        small("Está cantada con la manera del estilo, de antes de saber cómo canta esta persona.");   // y sus versos sueltos también, para que peguen
        if (ui::smallButton("Cantarla a su manera")) act = [&app] { songui::againAll(app); };
        ImGui::SetItemTooltip("Las mismas notas, cantadas otra vez de principio a fin.");
    }
    ImGui::EndDisabled();
    ImGui::Dummy(ImVec2(0, 5 * s));
    if (const auto music = beatui::ai::songBox(app, true); music && !act) act = music;
    if (!platform::kIsWeb && sg.sing && sg.own.voice.tracks.empty()) voiceProblem(app);   // a quien la canta no le hace falta el motor de voz
    small("La instrumental y la melodía son tuyas y se tocan como cualquier pista: el piano roll cambia la melodía nota a nota.");
    if (!sg.now.song.sungBy.empty()) small("Lleva una voz hecha con IA: al distribuirla (DistroKid y demás) hay que marcarlo.");
}

void songHeader(App& app, Act& act) {
    auto& sg = *app.sg_;
    const Song& d = sg.now.song;
    const float s = app.uiScale(), h = 58 * s, wd = ImGui::GetContentRegionAvail().x;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const bool on = app.engine_.playRequested();
    // El botón de oír, grande y redondo.
    const float r = 23 * s;
    const ImVec2 c(a.x + r + 3 * s, a.y + h * 0.5f);
    ImGui::SetCursorScreenPos(ImVec2(c.x - r, c.y - r));
    if (ImGui::InvisibleButton("##oir", ImVec2(2 * r, 2 * r)))
        act = [&app, on] {
            const double head = headTick(app);
            if (!on && (head < 0 || head >= app.sg_->now.song.ticks() - 10)) seekTick(app, 0);
            on ? app.pause() : app.play();
        };
    ImGui::SetItemTooltip(on ? "Pausa (Espacio)" : "Oír la canción (Espacio)");
    const float hv = fx::hoverOf(ImGui::GetItemID());
    fx::additive(dl);
    fx::glowDot(dl, c, (r + 12 * s), col(kViolet, 0.25f + 0.25f * hv));
    fx::normal(dl);
    dl->AddCircleFilled(c, r, col(mix(kViolet, 0xFFFFFF, 0.10f + 0.12f * hv)), 48);
    drawIcon(dl, on ? Icon::Pause : Icon::Play, c, 19 * s, col(textOnAccent()));

    const bool voice = !platform::kIsWeb, wide = wd > 640 * s;
    const float vw = voice && wide ? 330 * s : 0, x = c.x + r + 14 * s, room = a.x + wd - vw - 14 * s - x;
    ImFont* const tf = fonts().title;
    const float ts = std::floor(tf->FontSize * ImGui::GetIO().FontGlobalScale * 0.70f), lh = ImGui::GetTextLineHeight(), ty = a.y + (h - ts - lh - 4 * s) * 0.5f;
    ImGui::PushFont(tf);
    const std::string title = fitText(d.title.empty() ? "Canción" : d.title.c_str(), room / 0.70f);
    ImGui::PopFont();
    dl->AddText(tf, ts, ImVec2(x, ty), col(kText), title.c_str());
    dl->AddText(ImVec2(x, ty + ts + 4 * s), col(kText2), fitText(d.describe().c_str(), room).c_str());
    if (vw > 0) {
        ImGui::SetCursorScreenPos(ImVec2(a.x + wd - vw, a.y));
        ImGui::BeginChild("##quien", ImVec2(vw, h));
        voiceui::voicePicker(app);
        ImGui::EndChild();
    }
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + h));
    ImGui::Dummy(ImVec2(wd, 4 * s));
    if (voice && !wide) voiceui::voicePicker(app);
}

// El botón siguiente, al lado; en el teléfono, si no cabe, debajo.
void beside(const char* label, float s) { phone::on() ? sameLineIfFits(buttonWidth(label)) : ImGui::SameLine(0, 8 * s); }

void songActions(App& app, Act& act) {
    auto& sg = *app.sg_;
    const Song& d = sg.now.song;
    const float s = app.uiScale(), h = tap(32 * s);
    const int left = int(sg.now.pending.size()), total = int(songui::verses(d).size());
    const bool can = songui::blocked(app).empty() && songui::singer(app);
    if (can && left > 0) {
        const voice::VoiceCard& c = *songui::singer(app);
        // Si se compuso para otra voz, se dice antes de cantarla y no después.
        const voice::SungRange fit = left >= total ? song::fitTo(d, c.range()) : voice::SungRange{};
        if (fit.suggest != 0) {
            voiceui::note(kCyan, "Está " + count(std::abs(fit.suggest), "semitono", "semitonos") + " más " + (fit.suggest < 0 ? "aguda" : "grave") + " que donde canta bien «" + c.name + "». La melodía es la misma: solo cambia de altura, con su música.");
            if (primaryButton("Ajustarla a su voz y cantarla###cantar", ImVec2(0, h)))
                act = [&app, range = c.range(), by = fit.suggest] {
                    SongRequest q = app.sg_->now.song.request;
                    if (range.low == q.voice.low && range.mid == q.voice.mid && range.high == q.voice.high) q.transpose = std::clamp(q.transpose + by, -SongRequest::kMaxTranspose, SongRequest::kMaxTranspose);
                    else songui::forSinger(app, q, true);
                    songui::change(app, q, "Ajustar a la voz", true);
                };
            beside("Cantarla así", s);
            if (ImGui::Button("Cantarla así", ImVec2(0, h))) act = [&app] { songui::sing(app); };
        } else {
            const std::string t = left >= total ? "Cantarla entera" : "Cantar lo que falta (" + std::to_string(left) + ")";
            if (primaryButton((t + "###cantar").c_str(), ImVec2(0, h))) act = [&app] { songui::sing(app); };
        }
        sameLineIfFits(buttonWidth("Otra versión"));
    }
    if (ImGui::Button("Otra versión", ImVec2(0, h))) ImGui::OpenPopup("##version");
    if (ImGui::BeginPopup("##version")) {
        if (can && left == 0) {
            if (ImGui::MenuItem("Las mismas notas, cantadas otra vez")) act = [&app] { songui::againAll(app); };
            ImGui::SetItemTooltip("La canción entera, con la voz como está ahora: si la has entrenado mejor o ya sabe cómo canta la persona, se nota.");
        }
        if (ImGui::MenuItem("Otra melodía con la misma música"))
            act = [&app] {
                SongRequest q = app.sg_->now.song.request;
                q.seeds = song::SongSeeds::from(songui::nextSeed(*app.sg_));
                songui::forSinger(app, q, false);
                songui::change(app, q, "Otra melodía", false);
            };
        if (ImGui::MenuItem("Otra música y otra melodía"))
            act = [&app] {
                auto& u = *app.sg_;
                const beat::BeatRequest music = song::musicOf(u.now.song);
                SongRequest q = song::withMusic(u.now.song, beat::parseRequest("otra parecida", &music, songui::nextSeed(u)).request);
                q.seeds = song::SongSeeds::from(songui::nextSeed(u));
                songui::forSinger(app, q, false);
                songui::change(app, q, "Otra versión", false);
            };
        ImGui::EndPopup();
    }
    ImGui::SetItemTooltip("La misma letra y el mismo estilo, con otra idea. Con Ctrl+Z vuelves a la de antes.");
    beside("Melodía nota a nota", s);
    if (ImGui::Button("Melodía nota a nota", ImVec2(0, h)))
        act = [&app] {
            if (const Track* t = app.project_.findTrack(app.project_.song.melodyId); t && !t->clips.empty()) {
                app.selectedTrack_ = t->id;
                app.pianoOpen(t->clips.front().id);
                app.showSong_ = false;   // taparía el piano roll
                app.offer("Aquí está la melodía, con cada sílaba en su nota. Lo que cambies se canta así.", {{"Volver a la canción", [&app] { app.openSong(); }}}, kVioletHi, 14);
            } else {
                app.toast("La pista de la melodía ya no está en el proyecto", kYellow, 5);
            }
        };
    ImGui::SetItemTooltip("Abre la melodía en el piano roll, con cada sílaba en su nota. Lo que cambies allí se canta así.");
    if (!can || left > 0) return;
    ImGui::SameLine(0, 12 * s);
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, vec(kGreen));
    ImGui::TextUnformatted(fitText("Cantada entera", ImGui::GetContentRegionAvail().x).c_str());
    ImGui::PopStyleColor();
}

void current(App& app, const voice::SingProgress& w) {
    auto& sg = *app.sg_;
    const float s = app.uiScale(), gap = 18 * s;
    Act act;
    const bool wide = ImGui::GetContentRegionAvail().x > 720 * s;
    if (!wide) ImGui::BeginChild("##cancion");  // con su propio desplazamiento: recién hecha, se ve desde arriba
    songHeader(app, act);
    strip(app, w, wide ? 116 * s : 96 * s);
    ImGui::Dummy(ImVec2(0, 2 * s));
    if (songui::busy(sg)) stageBar(app, w);
    else songActions(app, act);
    if (const auto a = songui::polishCard(app); a && !act) act = a;
    ImGui::Dummy(ImVec2(0, 4 * s));
    const ImVec2 av = ImGui::GetContentRegionAvail();
    if (wide) {
        const float x = std::floor((av.x - gap) * 0.54f);
        ImGui::BeginChild("##izquierda", ImVec2(x, 0));
        lineList(app, w, act);
        ImGui::EndChild();
        ImGui::SameLine(0, gap);
        ImGui::BeginChild("##derecha");
        changesColumn(app, act);
        ImGui::EndChild();
    } else {
        if (phone::on()) ImGui::BeginChild("##izquierda", ImVec2(0, 0), ImGuiChildFlags_AutoResizeY);  // todo en el mismo desplazamiento
        else ImGui::BeginChild("##izquierda", ImVec2(0, 360 * s));
        lineList(app, w, act);
        ImGui::EndChild();
        changesColumn(app, act);
        ImGui::EndChild();
    }
    if (act) act();
}

}  // namespace

void songui::window(App& app) {
    auto& sg = *app.sg_;
    const float s = app.uiScale();
    loadDraft(app);
    look(app);
    if (sg.front) ImGui::SetNextWindowFocus(), sg.front = false;
    if (!beginTool("Canción desde la letra", &app.showSong_, ImVec2(1100 * s, 790 * s), Icon::Mic)) {
        ImGui::End();
        return;
    }
    if (ImGui::IsWindowAppearing()) {
        if (!busy(sg)) sg.tools = {};   // puede haber cambiado desde la última vez
        if (!sg.now.has) sg.tab = 0;
    }
    checkTools(app);
    voice::SingProgress w;
    if (sg.stage == Stage::Singing || sg.stage == Stage::Mixing) {
        const std::lock_guard<std::mutex> lk(sg.watch->m);
        w = sg.watch->sing;
    }
    if (sg.now.has) {
        const char* const tabs[] = {"La canción", "Crear otra"};
        segmented("modo", &sg.tab, tabs, 2, phone::on() ? 0 : std::min(320 * s, ImGui::GetContentRegionAvail().x));
        ImGui::Dummy(ImVec2(0, 2 * s));
    }
    if (sg.now.has && sg.tab == 0) {
        current(app, w);
    } else {
        stageBar(app, w);
        if (!sg.error.empty()) {
            voiceui::note(kRed, sg.error);
            if (ImGui::SmallButton("Entendido")) sg.error.clear();
        }
        creating(app);
    }
    if (const double t = ImGui::GetTime(); t > sg.saveAt) sg.saveAt = t + 2, saveDraft(app);
    ImGui::End();
}

}  // namespace surge
