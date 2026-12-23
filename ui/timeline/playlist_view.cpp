// Playlist: linea temporal multipista con formas de onda reales.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <utility>

#include "imgui_internal.h"
#include "engine/timeline/clip_grid.h"
#include "engine/timeline/edit_time.h"
#include "engine/timeline/midi_edit.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/theme/theme.h"
#include "ui/fx/fx.h"
#include "ui/mobile/finger.h"
#include "ui/mobile/phone.h"
#include "ui/timeline/clip_tools.h"
#include "ui/timeline/sections_band.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;

namespace {

constexpr float kClipHeader = 16.0f;                // alto de la cabecera de un clip (con la interfaz al 100 %)
constexpr float kFadeHandleY = kClipHeader + 6.0f;  // centro de los tiradores de fundido: justo debajo, sin pisar el nombre
constexpr float kRepeatW = 24.0f;                   // esquina de arriba a la derecha de un clip: tirar de ella lo repite
constexpr float kRepeatMin = 64.0f;                 // ancho minimo del clip para que salga

enum class DragKind { None, Header, Move, TrimL, TrimR, StretchL, StretchR, Repeat, Slip, FadeIn, FadeOut, Scrub, LoopSel, PunchSel, HScroll, Marquee, AutoPoint, Comp };

struct DragState {
    DragKind kind = DragKind::None;
    std::string clipId;
    std::string trackId;
    Clip orig;
    std::string origTrack;
    float mouseX0 = 0, mouseY0 = 0;
    bool moved = false;
    Project before;
    int64_t loopAnchor = 0;
    double viewStart0 = 0;
    // Mover en grupo y seleccion con recuadro.
    std::vector<std::string> groupIds;
    int origTrackIndex = 0;
    bool collapseOnRelease = false;  // clic sin arrastrar sobre un clip ya seleccionado
    double marqueeSmp0 = 0;
    float marqueeY0 = 0, scrollY0 = 0;
    std::vector<std::string> selBefore;
    int autoIndex = -1;  // punto de automatizacion arrastrado
    int takeNo = 0;      // comping: carril de toma pulsado
    double smp0 = 0;     // muestra que habia bajo el raton al pulsar
    // Alt al empezar elige que hace el gesto (copiar, estirar); solo quita el iman si se suelta y se vuelve a pulsar.
    bool altAtStart = false;
    bool copy = false;                     // se arrastra una copia
    std::map<std::string, Clip> shape;     // estirando: como quedaria cada clip (el proyecto no cambia hasta soltar)
    double factor = 1;                     // estirando: duracion nueva / la de ahora
    int64_t anchor = 0;                    // estirando: lo que no se mueve
    int times = 0;                         // repitiendo: copias
    bool held = false;                     // con el dedo: viene de mantener pulsado. Si se suelta sin moverlo, sale su menu
    bool again = false;                    // y ese clip ya estaba elegido
};

DragState g_drag;
int64_t g_at = 0;   // donde se ha mantenido pulsada la regla
int g_point = -1;   // el punto de automatizacion tocado
std::string g_renameTrack;
char g_renameBuf[128];

float fadeEnv(const Clip& c, int64_t rel) {
    float e = 1.0f;
    if (c.fadeIn > 0 && rel < c.fadeIn) {
        float x = float(rel) / float(c.fadeIn);
        e *= 0.5f - 0.5f * std::cos(x * 3.14159265f);
    }
    int64_t fromEnd = c.length - rel;
    if (c.fadeOut > 0 && fromEnd <= c.fadeOut) {
        float x = float(fromEnd) / float(c.fadeOut);
        e *= 0.5f - 0.5f * std::cos(x * 3.14159265f);
    }
    return e;
}

}  // namespace

// 'fromSource': el audio del clip se esta calculando y se dibuja el original en su sitio (edit::sourceRange).
static void drawWaveform(ImDrawList* dl, const MediaItem& m, const Clip& c, float x0, float y0, float x1, float y1,
                         double spp, double viewStart, float laneX0, float visL, float visR, unsigned color,
                         bool fromSource = false) {
    if (!m.peaks || !m.buffer) return;
    const int nch = m.buffer->numChannels();
    const float gain = std::pow(10.0f, c.gainDb / 20.0f);
    const float chH = (y1 - y0) / float(nch);
    const bool lt = currentPalette().light;
    // Punta mas viva y nucleo mas denso. En el tema claro la onda se oscurece para que se vea (contraste >= 3:1).
    const unsigned tip = lt ? mix(color, 0x000000, 0.46f) : mix(color, 0xFFFFFF, 0.34f);
    const unsigned core = lt ? mix(color, 0x000000, 0.30f) : mix(color, kBg2, 0.12f);
    const ImU32 cTip = col(tip, 0.96f), cCore = col(core, 0.90f), cRed = col(kRed);
    const float px0 = std::max(std::floor(x0), visL), px1 = std::min(std::ceil(x1), visR);
    const ImVec2 w = ImGui::GetIO().Fonts->TexUvWhitePixel;
    struct Col {
        float ya, yb;
        bool clip;
    };
    static std::vector<Col> cs;
    for (int ch = 0; ch < nch; ++ch) {
        const float mid = y0 + chH * (ch + 0.5f);
        const float amp = chH * 0.47f;
        cs.clear();
        float first = px0;
        for (float px = px0; px < px1; px += 1.0f) {
            const double t0 = viewStart + double(px - laneX0) * spp;
            const double t1 = t0 + spp;
            const int64_t rel0 = int64_t(std::floor(t0)) - c.start, rel1 = int64_t(std::ceil(t1)) - c.start;
            if (rel1 <= 0 || rel0 >= c.length) {
                if (cs.empty()) first = px + 1;
                continue;
            }
            int64_t s0 = std::max<int64_t>(0, rel0), s1 = std::min<int64_t>(c.length, std::max(rel1, rel0 + 1));
            if (fromSource) {
                const auto r = edit::sourceRange(c, c.start + s0, c.start + s1);
                s0 = r.start;
                s1 = r.start + std::max<int64_t>(1, r.length);
            } else {
                s0 += c.offset;
                s1 += c.offset;
            }
            float mn, mx;
            m.peaks->range(ch, s0, s1, mn, mx);
            const float env = gain * fadeEnv(c, std::clamp<int64_t>((rel0 + rel1) / 2, 0, c.length - 1));
            const bool clipped = std::max(std::fabs(mn), std::fabs(mx)) * gain >= 0.999f;
            float ya = mid - std::clamp(mx * env, -1.0f, 1.0f) * amp;
            float yb = mid - std::clamp(mn * env, -1.0f, 1.0f) * amp;
            if (yb - ya < 1.2f) {
                const float cy = (ya + yb) * 0.5f;
                ya = cy - 0.6f;
                yb = cy + 0.6f;
            }
            cs.push_back({ya, yb, clipped});
        }
        // Tres vertices por columna (punta, centro, punta), compartidos con la siguiente: silueta continua,
        // con degradado y menos vertices que una linea por columna.
        const int n = int(cs.size());
        for (int i0 = 0; i0 < n - 1; i0 += 4096) {
            const int m0 = std::min(n - i0, 4097);
            dl->PrimReserve((m0 - 1) * 12, m0 * 3);
            const unsigned b0 = dl->_VtxCurrentIdx;
            for (int i = 0; i < m0; ++i) {
                const Col& k = cs[size_t(i0 + i)];
                const float x = first + float(i0 + i) + 0.5f;
                const ImU32 t = k.clip ? cRed : cTip;
                dl->PrimWriteVtx(ImVec2(x, k.ya), w, t);
                dl->PrimWriteVtx(ImVec2(x, std::clamp(mid, k.ya, k.yb)), w, cCore);
                dl->PrimWriteVtx(ImVec2(x, k.yb), w, t);
            }
            for (int i = 0; i + 1 < m0; ++i) {
                const unsigned a = b0 + unsigned(i) * 3;
                for (unsigned q : {a, a + 3, a + 1, a + 1, a + 3, a + 4, a + 1, a + 4, a + 2, a + 2, a + 4, a + 5}) dl->PrimWriteIdx(ImDrawIdx(q));
            }
        }
    }
}

// Menu de un clip. Tras una orden que crea o quita clips no se vuelve a tocar 'c': puede haber cambiado de sitio.
static void clipMenu(App& app) {
    Project& P = app.project_;
    const Clip* c = P.findClip(app.selectedClip_);
    if (!c) return;
    const std::string id = c->id;
    const size_t n = app.selectedClipIds().size();
    if (n > 1)
        ImGui::TextDisabled("%zu clips seleccionados", n);
    else
        ImGui::TextDisabled("%s", c->name.c_str());
    ImGui::Separator();
    if (ImGui::MenuItem("Copiar", ui::keys("Ctrl+C"))) app.copySelection(false);
    if (ImGui::MenuItem("Cortar", ui::keys("Ctrl+X"))) return app.copySelection(true);
    if (ImGui::MenuItem("Pegar en el cursor", ui::keys("Ctrl+V"), false, app.hasClipboard())) return app.pasteClipboard();
    if (ImGui::MenuItem("Duplicar", ui::keys("Ctrl+D"))) return app.duplicateSelection();
    if (ImGui::MenuItem("Dividir en el cursor", ui::keys("S"))) return app.splitAtPlayhead();
    ImGui::Separator();
    clips::menu(app, *c);
    c = P.findClip(id);
    if (!c) return;
    ImGui::Separator();
    if (ImGui::MenuItem(c->muted ? "Activar clip" : "Silenciar clip", ui::keys("M"))) {
        app.beginEdit("Silenciar clip");
        P.findClip(id)->muted = !c->muted;
        app.endEdit();
    }
    if (ImGui::MenuItem("Ganancia a 0 dB", nullptr, false, c->gainDb != 0)) {
        app.beginEdit("Ganancia de clip");
        P.findClip(id)->gainDb = 0;
        app.endEdit();
    }
    if (ImGui::MenuItem("Usar como zona de bucle")) {
        app.beginEdit("Zona de bucle");
        P.loopStart = c->start;
        P.loopEnd = c->end();
        P.loopEnabled = true;
        app.endEdit();
    }
    if (ImGui::MenuItem("Usar como región de pinchazo")) app.setPunchRange(c->start, c->end(), true);
    if (!c->takeGroup.empty()) {
        Track* ow = nullptr;
        P.findClip(id, &ow);
        const bool on = app.takeLanes_.count(ow->id) > 0;
        if (ImGui::MenuItem("Carriles de tomas (comping)", nullptr, on)) {
            if (on)
                app.takeLanes_.erase(ow->id);
            else
                app.takeLanes_.insert(ow->id);
        }
    }
    ImGui::Separator();
    if (c->midi) {
        if (ImGui::MenuItem("Abrir piano roll")) app.pianoOpen(id);
        if (ImGui::MenuItem("Exportar como archivo .mid...")) app.exportMidi(id);
    } else {
        if (ImGui::MenuItem(c->tune.empty() ? "Afinar con SURGE TUNE" : "Editar afinación (SURGE TUNE)")) app.tuneOpen(id);
        if (ImGui::MenuItem(c->restore.empty() ? "Restaurar audio (ruido, clics...)" : "Editar restauración")) app.restoreOpen(id);
        if (ImGui::MenuItem("Separar pistas (voz, batería, bajo...)")) app.stemsOpen(id);
        if (ImGui::MenuItem("Analizar nivel y sonoridad")) {
            std::string r;
            app.runCommand("audio.analyze", r);
            app.toast(r, kCyan, 10);
        }
    }
    ImGui::Separator();
    if (phone::touch()) {
        auto& T = phone::state();
        ImGui::MenuItem("Elegir varios al tocarlos", nullptr, &T.several);
        ImGui::MenuItem("Sus bordes estiran en vez de cortar", nullptr, &app.stretchEdges_);
        if (!c->midi) ImGui::MenuItem("Mover el audio por dentro al arrastrar", nullptr, &T.inside);
        if (ImGui::MenuItem("Un paso a la izquierda")) app.nudgeSelection(-1, false);
        if (ImGui::MenuItem("Un paso a la derecha")) app.nudgeSelection(1, false);
        ImGui::Separator();
    }
    if (ImGui::MenuItem("Eliminar", ui::keys("Supr"))) app.deleteSelection();
}

void drawPlaylist(App& app) {
    const float s = app.uiScale();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    bool open = beginPanel("Playlist###playlist", &app.showPlaylist_, Icon::Playlist, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                                                                            ImGuiWindowFlags_NoNavInputs);
    ImGui::PopStyleVar();
    if (!open) {
        ImGui::End();
        return;
    }
    Project& P = app.project_;
    const double sr = P.sampleRate;
    // Con el dedo todo es mas grande, y sin barra de herramientas: lo que se puede hacer sale abajo, segun lo elegido.
    const bool touch = phone::touch(), ph = phone::on(), land = phone::state().at.land;

    // ---- Barra de herramientas ----
    // En una ventana acoplada el contenido empieza bajo la pestana.
    const ImVec2 base = ImGui::GetCursorPos();
    ImGui::SetCursorPos(ImVec2(base.x + 8 * s, base.y + 6 * s));
    const float tb = ImGui::GetFrameHeight();
    if (!touch) {
    if (iconButton("addtrack", Icon::Plus, tb, false, false, "Nueva pista de audio")) app.addTrack(TrackRole::Other);
    ImGui::SameLine();
    if (iconButton("addvocal", Icon::Mic, tb, false, false, "Nueva pista vocal")) app.addTrack(TrackRole::LeadVocal, "Voz principal");
    ImGui::SameLine();
    if (iconButton("addinst", Icon::Keys, tb, false, false, "Nueva pista de instrumento: elige cuál y con qué sonido")) ImGui::OpenPopup("##instrumentos");
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8 * s, 8 * s));
    if (ImGui::BeginPopup("##instrumentos")) {
        app.instrumentMenu();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    ImGui::SameLine();
    if (iconButton("import", Icon::Folder, tb, false, false, "Importar audio (Ctrl+I)")) app.requestImportDialog();
    ImGui::SameLine();
    if (iconButton("split", Icon::Scissors, tb, false, app.selectedClip_.empty() && app.selectedTrack_.empty(),
                   "Dividir en el cursor (S)"))
        app.splitAtPlayhead();
    ImGui::SameLine();
    if (iconButton("dup", Icon::Copy, tb, false, app.selectedClip_.empty() && app.selectedTrack_.empty(),
                   "Duplicar (Ctrl+D)"))
        app.duplicateSelection();
    ImGui::SameLine();
    if (iconButton("del", Icon::Trash, tb, false, app.selectedClip_.empty() && app.selectedTrack_.empty(),
                   "Eliminar selección (Supr) - reversible"))
        app.deleteSelection();
    ImGui::SameLine();
    if (iconButton("stretch", Icon::Stretch, tb, app.stretchEdges_, false,
                   "Estirar: al tirar del borde de un clip cambia su duración sin cortarlo.\nSin este botón: Alt + arrastrar el borde."))
        app.stretchEdges_ = !app.stretchEdges_;
    ImGui::SameLine();
    ImGui::TextDisabled("  |  ");
    ImGui::SameLine();
    if (ImGui::Button("-", ImVec2(tb, tb))) app.spp_ = std::min(app.spp_ * 1.5, sr * 4);
    ImGui::SetItemTooltip("Alejar (Ctrl + rueda)");
    ImGui::SameLine();
    if (ImGui::Button("+", ImVec2(tb, tb))) app.spp_ = std::max(app.spp_ / 1.5, 0.05);
    ImGui::SetItemTooltip("Acercar (Ctrl + rueda). Se puede llegar a ver muestras individuales.");
    ImGui::SameLine();
    if (ImGui::Button("Ajustar", ImVec2(0, tb))) app.fitPending_ = true;
    ImGui::SetItemTooltip("Ver todo el proyecto (F)");
    ImGui::SameLine();
    ui::checkbox("Seguir", &app.followPlayhead_);
    ImGui::SameLine();
    if (const double shown = app.spp_ * std::max(1.0f, ImGui::GetWindowWidth() - 190 * s) / sr; shown < 1)
        ImGui::TextDisabled("  en pantalla: %.0f ms", shown * 1000);
    else
        ImGui::TextDisabled("  en pantalla: %d:%02d", int(shown) / 60, int(shown) % 60);
    }
    // Recien abierto el programa, la Playlist aun no tiene su ancho: se repite hasta que deja de cambiar.
    static float widthBefore = 0;
    const bool settled = widthBefore == ImGui::GetWindowWidth() && !ImGui::IsWindowAppearing();
    static bool whole = false;  // se ve la canción entera: al girar el teléfono, también
    if (ph && whole && widthBefore > 0 && widthBefore != ImGui::GetWindowWidth()) app.fitPending_ = true;
    widthBefore = ImGui::GetWindowWidth();
    if (app.fitPending_) {
        if (settled) app.fitPending_ = false;
        else app.animating_ = true;
        const int64_t end = std::max<int64_t>(P.contentEnd(), int64_t(sr) * 10);
        app.spp_ = std::max(1.0, double(end) / std::max(200.0f, ImGui::GetWindowWidth() - (ph ? 116 : 230) * s) * 1.05);
        app.viewStart_ = 0;
    }

    // ---- Lienzo ----
    ImGui::SetCursorPos(touch ? base : ImVec2(base.x, base.y + 6 * s + tb + 6 * s));
    ImVec2 origin = ImGui::GetCursorScreenPos();
    ImVec2 avail = ImGui::GetContentRegionAvail();
    if (touch && !ph) avail.y -= phone::state().strip;
    if (avail.x < 50 || avail.y < 50) {
        ImGui::End();
        return;
    }
    const float headerW = ph ? 98 * s : touch ? 212 * s : std::min(210 * s, std::max(120 * s, avail.x * 0.3f)), bandH = (touch ? 34 : 22) * s;  // arriba: partes de la cancion
    const float rulerH = (touch ? 34 : 30) * s + bandH, hbarH = ph && land ? 0 : (touch ? 46 : 30) * s;                       // abajo: vista general (minimapa)
    const float laneX0 = origin.x + headerW, laneX1 = origin.x + avail.x;
    const float laneW = laneX1 - laneX0;
    const float rulerY0 = origin.y + bandH;
    const float tracksY0 = origin.y + rulerH, tracksY1 = origin.y + avail.y - hbarH;
    ImGui::SetNextItemAllowOverlap();  // los botones M/S dibujados encima tienen prioridad
    ImGui::InvisibleButton("##canvas", avail, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool canvasHovered = ImGui::IsItemHovered();
    const ImGuiID canvasId = ImGui::GetItemID();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;

    auto xOf = [&](double smp) { return float(laneX0 + (smp - app.viewStart_) / app.spp_); };
    auto smpAt = [&](float x) { return app.viewStart_ + double(x - laneX0) * app.spp_; };

    // Seguimiento del cursor de reproduccion.
    const int64_t playPos = app.engine_.position();
    static double lastPlaying = -10;  // al parar vuelve al principio de lo que sonaba, y la vista con el
    static bool away = false;         // la persona se ha ido con el dedo a mirar otra parte: no se la trae de vuelta
    if (app.engine_.isPlaying()) lastPlaying = ImGui::GetTime();
    else away = false;
    const finger::Move finger = finger::canvas(canvasId);
    if (finger.any()) {
        app.viewStart_ -= double(finger.dx) * app.spp_;
        app.scrollY_ -= finger.dy;
        if (finger.zoom != 1) {  // alrededor de los dos dedos
            const float ax = std::max(finger.x, laneX0);
            const double anchor = smpAt(ax);
            app.spp_ = std::clamp(app.spp_ / double(finger.zoom), 0.05, sr * 4);
            app.viewStart_ = anchor - double(ax - laneX0) * app.spp_;
        }
        if (finger.dx != 0 || finger.zoom != 1) away = true;
    }
    if (app.followPlayhead_ && !away && !finger::down() && ImGui::GetTime() - lastPlaying < 0.4 && g_drag.kind == DragKind::None) {
        float px = xOf(double(playPos));
        if (px > laneX0 + laneW * 0.92f || px < laneX0) app.viewStart_ = double(playPos) - laneW * 0.08 * app.spp_;
    }

    // Rueda: vertical, Mayus = horizontal, Ctrl = zoom en el raton.
    if (canvasHovered && io.MouseWheel != 0.0f) {
        if (io.KeyCtrl) {
            double anchor = smpAt(std::max(mouse.x, laneX0));
            double factor = std::pow(0.8, io.MouseWheel);
            app.spp_ = std::clamp(app.spp_ * factor, 0.05, sr * 4);
            app.viewStart_ = anchor - double(std::max(mouse.x, laneX0) - laneX0) * app.spp_;
        } else if (io.KeyShift) {
            app.viewStart_ -= double(io.MouseWheel) * 80.0 * s * app.spp_;
        } else {
            app.scrollY_ -= io.MouseWheel * 60.0f * s;
        }
    }
    if (canvasHovered && io.MouseWheelH != 0.0f) app.viewStart_ -= double(io.MouseWheelH) * 80.0 * s * app.spp_;
    app.viewStart_ = std::max(0.0, app.viewStart_);
    whole = app.viewStart_ < 1 && double(P.contentEnd()) < double(laneW) * app.spp_;

    float totalH = 0;
    const float takeLaneH = (touch ? 44 : 26) * s;
    const auto heightOf = [&](const Track& t) { return (touch ? std::max(t.height, ph && land ? 70.0f : 84.0f) : t.height) * s; };
    for (auto& t : P.tracks) {
        totalH += heightOf(t);
        if (app.takeLanes_.count(t.id)) totalH += float(edit::trackTakeNumbers(t).size()) * takeLaneH;
    }
    // Lo que acaba de entrar, a la vista. En el teléfono, si sale un aviso o la tira de botones, la pista elegida no se queda detrás.
    static float lastRoom = 0;
    const float room = tracksY1 - tracksY0;
    if (!app.revealTrack_.empty() || (ph && room < lastRoom - 1 && g_drag.kind == DragKind::None)) {
        const bool asked = !app.revealTrack_.empty();
        const std::string id = asked ? app.revealTrack_ : app.selectedTrack_;
        float top = 0;
        for (const auto& t : P.tracks) {
            const float h = heightOf(t) + (app.takeLanes_.count(t.id) ? float(edit::trackTakeNumbers(t).size()) * takeLaneH : 0);
            const bool seen = top + h > app.scrollY_ && top < app.scrollY_ + lastRoom;
            if (t.id == id && (asked || seen)) app.scrollY_ = std::min(std::max(app.scrollY_, top + h + 8 * s - room), top);
            top += h;
        }
        app.revealTrack_.clear();
    }
    lastRoom = room;
    app.scrollY_ = std::clamp(app.scrollY_, 0.0f, std::max(0.0f, totalH - room + 40 * s));

    // Fondo.
    dl->AddRectFilled(origin, ImVec2(laneX1, origin.y + avail.y), col(kBg));
    dl->AddRectFilled(ImVec2(origin.x, tracksY0), ImVec2(laneX0, tracksY1), col(kBg2));

    // Rejilla.
    const double spBar = P.samplesPerBar();
    const double spBeat = P.samplesPerBeat() * (4.0 / std::max(1, P.timeSigDen));
    const float pxBar = float(spBar / app.spp_), pxBeat = float(spBeat / app.spp_);
    int barStep = 1;
    while (pxBar * barStep < 64 * s) barStep *= 2;
    dl->PushClipRect(ImVec2(laneX0, origin.y), ImVec2(laneX1, tracksY1), true);
    {
        int64_t firstBar = int64_t(std::floor(app.viewStart_ / spBar));
        for (int64_t b = std::max<int64_t>(0, firstBar);; ++b) {
            float x = xOf(double(b) * spBar);
            if (x > laneX1) break;
            bool major = (b % barStep) == 0;
            if (major || pxBar > 12 * s)
                dl->AddLine(ImVec2(x, tracksY0), ImVec2(x, tracksY1), col(kBorder, major ? 0.9f : 0.45f));
            if (pxBeat > 14 * s)
                for (int k = 1; k < P.timeSigNum; ++k) {
                    float xb = xOf(double(b) * spBar + k * spBeat);
                    dl->AddLine(ImVec2(xb, tracksY0), ImVec2(xb, tracksY1), col(kBorder, 0.22f));
                }
        }
    }
    // Region de loop.
    if (P.loopEnd > P.loopStart) {
        float a = xOf(double(P.loopStart)), b = xOf(double(P.loopEnd));
        dl->AddRectFilled(ImVec2(a, tracksY0), ImVec2(b, tracksY1), col(kCyan, P.loopEnabled ? 0.06f : 0.025f));
    }
    // Region de pinchazo (1.3): bordes rojos sobre las pistas armadas.
    if (P.punchEnabled && P.punchOut > P.punchIn) {
        float a = xOf(double(P.punchIn)), b = xOf(double(P.punchOut));
        dl->AddRectFilled(ImVec2(a, tracksY0), ImVec2(b, tracksY1), col(kRed, 0.045f));
        dl->AddLine(ImVec2(a, tracksY0), ImVec2(a, tracksY1), col(kRed, 0.55f), 1.0f);
        dl->AddLine(ImVec2(b, tracksY0), ImVec2(b, tracksY1), col(kRed, 0.55f), 1.0f);
    }
    dl->PopClipRect();

    // ---- Pistas y clips ----
    std::string hoverTrack;
    float y = tracksY0 - app.scrollY_;
    // Centro de las asas de fundido (en el borde de abajo de la cabecera): ahi se dibujan y ahi se tocan. Sin fundido,
    // un poco hacia dentro para no tapar el borde de recortar.
    auto fadeHandles = [&](const Clip& c) {
        return std::pair(xOf(double(c.start + c.fadeIn)) + (c.fadeIn ? 0.0f : 7.2f * s),
                         xOf(double(c.end() - c.fadeOut)) - (c.fadeOut ? 0.0f : 7.2f * s));
    };
    struct HitClip {
        std::string clipId, trackId;
        float x0, x1, y0, y1;
    };
    std::vector<HitClip> hits;
    // Con el dedo, los bordes y los fundidos del clip elegido llevan un tirador de 44, que se coge sin mantener pulsado.
    struct Grip {
        DragKind kind;
        ImRect r;
        HitClip clip;
    };
    std::vector<Grip> grips;
    // Carriles de tomas (comping): uno por numero de toma, debajo de la pista.
    struct TakeLaneHit {
        std::string trackId;
        int takeNo;
        float y0, y1;
    };
    std::vector<TakeLaneHit> takeHits;
    struct AutoLane {
        std::string trackId;
        float y0, y1;
        AutoTargetInfo ti;  // parametro del carril ("" = volumen)
    };
    std::vector<AutoLane> autoLanes;
    std::vector<std::pair<std::string, std::pair<float, float>>> rows;
    for (size_t ti = 0; ti < P.tracks.size(); ++ti) {
        Track& t = P.tracks[ti];
        const float h = heightOf(t);
        const float ry0 = y, ry1 = y + h;
        y += h;
        rows.push_back({t.id, {ry0, ry1}});
        if (app.takeLanes_.count(t.id)) {
            const auto nums = edit::trackTakeNumbers(t);
            for (size_t li = 0; li < nums.size(); ++li) {
                const float ly0 = y, ly1 = y + takeLaneH;
                y += takeLaneH;
                takeHits.push_back({t.id, nums[li], ly0, ly1});
                if (ly1 < tracksY0 || ly0 > tracksY1) continue;
                dl->PushClipRect(ImVec2(origin.x, tracksY0), ImVec2(laneX1, tracksY1), true);
                dl->AddRectFilled(ImVec2(origin.x, ly0), ImVec2(laneX0, ly1), col(kBg2));
                dl->AddRectFilled(ImVec2(origin.x, ly0), ImVec2(origin.x + 4 * s, ly1), col(t.color, 0.5f));
                const std::string lt = "Toma " + std::to_string(nums[li]);
                dl->AddText(ImVec2(origin.x + 22 * s, ly0 + (takeLaneH - ImGui::GetTextLineHeight()) / 2),
                            col(kText2), lt.c_str());
                dl->AddRectFilled(ImVec2(laneX0, ly0), ImVec2(laneX1, ly1), col(kBg, 0.6f));
                dl->AddLine(ImVec2(origin.x, ly1 - 1), ImVec2(laneX1, ly1 - 1), col(kBorder, 0.6f));
                dl->PopClipRect();
                dl->PushClipRect(ImVec2(laneX0, std::max(tracksY0, ly0)), ImVec2(laneX1, std::min(tracksY1, ly1)), true);
                for (const Clip& c : t.clips) {
                    if (c.takeGroup.empty() || c.takeNo != nums[li] || c.length <= 0) continue;
                    const float cx0 = xOf(double(c.start)), cx1 = xOf(double(c.end()));
                    if (cx1 < laneX0 || cx0 > laneX1) continue;
                    const float cy0 = ly0 + 2 * s, cy1 = ly1 - 3 * s;
                    dl->AddRectFilled(ImVec2(cx0, cy0), ImVec2(cx1, cy1), c.muted ? col(kPanel) : col(t.color, 0.55f), 2.0f);
                    if (const auto w = clips::shown(app, c); w.media)
                        drawWaveform(dl, *w.media, c, cx0, cy0, cx1, cy1, app.spp_, app.viewStart_, laneX0, laneX0,
                                     laneX1, c.muted ? kTextOff : mix(t.color, 0xFFFFFF, 0.45f), w.fromSource);
                    dl->AddRect(ImVec2(cx0, cy0), ImVec2(cx1, cy1), c.muted ? col(kBorder) : col(kText, 0.85f), 2.0f, 0,
                                c.muted ? 1.0f : 1.5f);
                }
                dl->PopClipRect();
            }
        }
        if (ry1 < tracksY0 || ry0 > tracksY1) continue;
        const bool sel = app.selectedTrack_ == t.id;
        // Cabecera.
        dl->PushClipRect(ImVec2(origin.x, tracksY0), ImVec2(laneX0, tracksY1), true);
        dl->AddRectFilled(ImVec2(origin.x, ry0), ImVec2(laneX0, ry1), col(sel ? kPanelHi : kPanel));
        dl->AddRectFilled(ImVec2(origin.x, ry0), ImVec2(origin.x + 4 * s, ry1), col(t.color));
        dl->AddLine(ImVec2(origin.x, ry1 - 1), ImVec2(laneX0, ry1 - 1), col(kBorder));
        // Cabecera estrecha (movil): los botones bajan a la segunda linea y el nombre usa todo el ancho.
        const bool narrowHeader = laneX0 - origin.x < 190 * s || touch;
        ImGui::PushFont(fonts().semibold);
        // El nombre no se monta sobre los botones A / M / S.
        dl->PushClipRect(ImVec2(origin.x, ry0), ImVec2(narrowHeader ? laneX0 - 4 * s : laneX0 - 114 * s, ry1), true);
        dl->AddText(ImVec2(origin.x + 12 * s, ry0 + 7 * s), col(t.mute ? kTextOff : kText), fitText(t.name.c_str(), laneX0 - (narrowHeader ? 4 : 114) * s - origin.x - 12 * s).c_str());
        dl->PopClipRect();
        ImGui::PopFont();
        if (!narrowHeader)
            dl->AddText(ImVec2(origin.x + 12 * s, ry0 + 8 * s + ImGui::GetTextLineHeight()), col(kText2),
                        trackRoleName(t.role));
        dl->PopClipRect();
        // Botones M / S sobre la cabecera.
        const ImVec2 bsz((ph ? 38 : touch ? 44 : 22) * s, (touch ? 36 : 18) * s);
        ImVec2 bp = narrowHeader ? ImVec2(origin.x + (touch ? 10 : 12) * s, ry0 + (touch ? 9 : 12) * s + ImGui::GetTextLineHeight())
                                 : ImVec2(laneX0 - 4 * bsz.x - 22 * s, ry0 + 7 * s);
        if (bp.y >= tracksY0 && bp.y + bsz.y <= tracksY1 && bp.y + bsz.y <= ry1 - 10 * s) {
            ImGui::SetCursorScreenPos(bp);
            ImGui::PushID(t.id.c_str());
            const bool autoOn = app.autoLanes_.count(t.id) > 0;
            if (!ph) {
            if (chipButton("A", autoOn || !t.volumeAuto.empty() || !t.paramAuto.empty(), autoOn ? kCyan : kTextOff, bsz,
                           "Automatización de volumen: mostrar/ocultar y editar")) {
                if (autoOn)
                    app.autoLanes_.erase(t.id);
                else
                    app.autoLanes_.insert(t.id);
            }
            ImGui::SameLine(0, 4 * s);
            }
            if (chipButton("M", t.mute, kYellow, bsz, "Silenciar (M)")) {
                app.beginEdit("Mute");
                t.mute = !t.mute;
                app.endEdit();
            }
            ImGui::SameLine(0, 4 * s);
            if (chipButton("S", t.solo, kGreen, bsz, "Solo")) {
                app.beginEdit("Solo");
                t.solo = !t.solo;
                app.endEdit();
            }
            if (!ph) {
                ImGui::SameLine(0, 4 * s);
                if (chipButton("R", t.armed, kRed, bsz, "Armar para grabar (puedes armar varias: cada una graba su entrada)")) app.armTrack(t.id, !t.armed);
            } else if (t.armed) {
                dl->AddCircleFilled(ImVec2(laneX0 - 8 * s, ry0 + 14 * s), 3.5f * s, col(kRed));
            }
            ImGui::PopID();
        }
        // Medidor horizontal en la cabecera (pista armada con entrada: nivel de entrada, en rojo).
        int slot = app.slots_.find(t.id);
        if (t.armed && app.engine_.inputActive() && h > 50 * s) {
            const float db = app.trackInputDb(t);
            const float n = std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
            const float mx0 = origin.x + 12 * s, mx1 = laneX0 - 12 * s, my = ry1 - 9 * s;
            if (my > tracksY0 && my < tracksY1) {
                dl->AddRectFilled(ImVec2(mx0, my), ImVec2(mx1, my + 4 * s), col(kBg), 2.0f);
                dl->AddRectFilled(ImVec2(mx0, my), ImVec2(mx0 + (mx1 - mx0) * n, my + 4 * s),
                                  col(db > -0.5f ? kRed : (db > -6 ? kYellow : kGreen)), 2.0f);
            }
        } else if (slot >= 0 && h > 50 * s) {
            const MeterState& ms = app.trackMeters_[slot];
            float db = std::max(ms.db[0], ms.db[1]);
            float n = std::clamp((db + 60.0f) / 66.0f, 0.0f, 1.0f);
            float mx0 = origin.x + 12 * s, mx1 = laneX0 - 12 * s, my = ry1 - 9 * s;
            if (my > tracksY0 && my < tracksY1) {
                dl->AddRectFilled(ImVec2(mx0, my), ImVec2(mx1, my + 4 * s), col(kBg), 2.0f);
                dl->AddRectFilled(ImVec2(mx0, my), ImVec2(mx0 + (mx1 - mx0) * n, my + 4 * s),
                                  col(db > 0 ? kRed : (db > -6 ? kYellow : kGreen)), 2.0f);
            }
        }

        // Carril.
        dl->PushClipRect(ImVec2(laneX0, tracksY0), ImVec2(laneX1, tracksY1), true);
        dl->AddLine(ImVec2(laneX0, ry1 - 1), ImVec2(laneX1, ry1 - 1), col(kBorder, 0.6f));
        if (sel) dl->AddRectFilled(ImVec2(laneX0, ry0), ImVec2(laneX1, ry1 - 1), col(kViolet, 0.035f));
        HitClip held;
        // Los clips silenciados (tomas alternativas) debajo: el que suena queda encima y es el que se toca.
        std::vector<const Clip*> order;
        order.reserve(t.clips.size());
        for (const Clip& c : t.clips) order.push_back(&c);
        std::stable_partition(order.begin(), order.end(), [](const Clip* c) { return c->muted; });
        for (const Clip* cp : order) {
            const auto shape = g_drag.shape.find(cp->id);  // se esta estirando: se dibuja como quedaria
            const Clip& c = shape == g_drag.shape.end() ? *cp : shape->second;
            float cx0 = xOf(double(c.start)), cx1 = xOf(double(c.end()));
            if (cx1 < laneX0 || cx0 > laneX1) continue;
            cx1 = std::max(cx1, cx0 + 2.0f);
            const float cy0 = ry0 + 2 * s, cy1 = ry1 - 3 * s;
            hits.push_back({c.id, t.id, cx0, cx1, cy0, cy1});
            const bool csel = app.isClipSelected(c.id);
            const auto wave = clips::shown(app, c);
            const auto& media = wave.media;
            const bool missing = !c.midi && (!media || media->missing);
            const bool loading = media && !media->missing && !media->buffer;
            unsigned base = missing ? kRed : t.color;
            unsigned bg = mix(kBg2, base, c.muted ? 0.08f : 0.20f);
            const bool lt = currentPalette().light;
            const float rr = std::min(6 * s, (cx1 - cx0) * 0.5f);
            const float hh = kClipHeader * s;
            const ImGuiID clipFx = ImGui::GetID(c.id.c_str());
            if (csel && fx::light().brightness() > 0) {
                fx::additive(dl);
                fx::glow(dl, ImVec2(cx0, cy0), ImVec2(cx1, cy1), 12 * s, col(base, lt ? 0.35f : 0.55f), rr);
                fx::normal(dl);
            }
            // Cuerpo con degradado (mas claro junto a la cabecera) y cabecera con canto de luz.
            fx::gradientV(dl, ImVec2(cx0, cy0), ImVec2(cx1, cy1), mix(bg, base, c.muted ? 0.02f : (lt ? 0.05f : 0.16f)), bg, rr);
            const unsigned hd = mix(kPanelHi, base, c.muted ? 0.2f : (lt ? 0.42f : 0.60f));
            dl->AddRectFilled(ImVec2(cx0, cy0), ImVec2(cx1, cy0 + hh), col(hd), rr, ImDrawFlags_RoundCornersTop);
            if (cx1 - cx0 > 2 * rr + 2)
                dl->AddRectFilled(ImVec2(cx0 + rr, cy0 + 1), ImVec2(cx1 - rr, cy0 + 2), col(0xFFFFFF, lt ? 0.55f : 0.22f));
            dl->PushClipRect(ImVec2(std::max(cx0, laneX0), cy0), ImVec2(std::min(cx1, laneX1), cy1), true);
            std::string label = c.name;
            if (c.gainDb != 0) label += "  " + formatDb(c.gainDb) + " dB";
            if (!c.stretch.empty()) {
                char what[48];
                if (std::fabs(c.stretch.ratio - 1) > 5e-4) {
                    std::snprintf(what, sizeof what, "  %.0f %%", 100 / c.stretch.ratio);
                    label += what;
                }
                if (c.stretch.semitones != 0 && c.stretch.mode != 2) {
                    std::snprintf(what, sizeof what, "  %+.4g st", c.stretch.semitones);
                    label += what;
                }
                if (c.stretch.reverse) label += "  al revés";
            }
            if (c.muted) label += c.takeGroup.empty() ? "  (silenciado)" : "  (toma alternativa)";
            else if (!c.takeGroup.empty() && edit::takeAlternatives(P, c.id).size() > 1) label += "  [tomas]";
            dl->AddText(ImVec2(std::max(cx0, laneX0) + 7 * s, cy0 + 1.5f * s), col(kText, c.muted ? 0.5f : 0.95f),
                        label.c_str());
            if (c.midi) {
                // Vista de las notas: el rango de alturas del clip ocupa el alto disponible.
                const auto notes = midi::audibleNotes(c);
                if (notes.empty()) {
                    dl->AddText(ImVec2(std::max(cx0, laneX0) + 5 * s, cy0 + hh + 4 * s), col(kText2),
                                touch ? "Sin notas: tócalo dos veces" : "Clip MIDI vacío: doble clic para abrir el piano roll");
                } else {
                    int lo = 127, hi = 0;
                    for (auto& n : notes) {
                        lo = std::min(lo, n.pitch);
                        hi = std::max(hi, n.pitch);
                    }
                    lo = std::max(0, lo - 2);
                    hi = std::min(127, hi + 2);
                    const float ny0 = cy0 + hh + 3 * s, ny1 = cy1 - 3 * s;
                    const float rowH = std::max(1.5f, (ny1 - ny0) / float(hi - lo + 1));
                    const unsigned nc = c.muted ? kTextOff : mix(base, lt ? 0x000000 : 0xFFFFFF, 0.35f);
                    for (auto& n : notes) {
                        const float x0 = xOf(double(n.start)), x1 = std::max(x0 + 1.5f, xOf(double(n.end)));
                        if (x1 < laneX0 || x0 > laneX1) continue;
                        const float y = ny1 - float(n.pitch - lo + 1) * rowH;
                        dl->AddRectFilled(ImVec2(x0, y), ImVec2(x1, y + std::max(1.5f, rowH - 1)), col(nc));
                    }
                }
            } else if (missing) {
                dl->AddText(ImVec2(std::max(cx0, laneX0) + 5 * s, cy0 + hh + 4 * s), col(kRed),
                            "Medio ausente: el clip se conserva");
            } else if (loading) {
                dl->AddText(ImVec2(std::max(cx0, laneX0) + 5 * s, cy0 + hh + 4 * s), col(kText2), "Cargando audio...");
            } else if (media) {
                drawWaveform(dl, *media, c, cx0, cy0 + hh + 1, cx1, cy1 - 1, app.spp_, app.viewStart_, laneX0, laneX0,
                             laneX1, c.muted ? kTextOff : base, wave.fromSource);
            }
            if (wave.progress >= 0 && shape == g_drag.shape.end()) {
                // Su audio nuevo se esta calculando: hasta que acabe no suena.
                const float xa = std::max(cx0, laneX0), xb = std::min(cx1, laneX1), yb = cy1 - 2;
                dl->AddRectFilled(ImVec2(xa, cy0 + hh), ImVec2(xb, cy1), col(kBg, 0.35f));
                dl->AddRectFilled(ImVec2(cx0, yb - 3 * s), ImVec2(cx0 + (cx1 - cx0) * std::clamp(wave.progress, 0.02f, 1.0f), yb), col(fx::light().off() ? kCyan : fx::light().colorAt(0)), 1.5f * s);
                char pc[24];
                std::snprintf(pc, sizeof pc, "Calculando %.0f %%", double(wave.progress) * 100);
                dl->AddText(ImVec2(xa + 7 * s, yb - 5 * s - ImGui::GetTextLineHeight()), col(kText), pc);
            }
            // Curvas de fundido.
            // La misma curva que aplica el render (coseno), con la zona quitada en sombra.
            auto fadeCurve = [&](float xa, float xb, bool in) {
                const int m = std::clamp(int((xb - xa) / 6.0f), 4, 32);
                const float yt = cy0 + hh, yb = cy1 - 1;
                ImVec2 pts[33];
                for (int i = 0; i <= m; ++i) {
                    const float t = float(i) / float(m), e = 0.5f - 0.5f * std::cos((in ? t : 1 - t) * 3.14159265f);
                    pts[i] = ImVec2(xa + (xb - xa) * t, yb - (yb - yt) * e);
                    if (i) dl->AddQuadFilled(ImVec2(pts[i - 1].x, yt), ImVec2(pts[i].x, yt), pts[i], pts[i - 1], col(kBg, 0.40f));
                }
                dl->AddPolyline(pts, m + 1, col(kText, 0.85f), 0, 1.4f * s);
            };
            if (c.fadeIn > 0) fadeCurve(cx0, xOf(double(c.start + c.fadeIn)), true);
            if (c.fadeOut > 0) fadeCurve(xOf(double(c.end() - c.fadeOut)), cx1, false);
            dl->PopClipRect();
            // Borde: el seleccionado lleva la luz de la aplicacion; el resto, su color.
            auto edge = [&] {
                if (csel && fx::light().brightness() > 0) {
                    dl->AddRect(ImVec2(cx0, cy0), ImVec2(cx1, cy1), col(lt ? 0x000000 : 0xFFFFFF, 0.35f), rr, 0, 2.6f * s);
                    fx::rgbBorder(dl, ImVec2(cx0, cy0), ImVec2(cx1, cy1), rr, 2.0f * s, 0, 0, 1.0f);
                } else {
                    dl->AddRect(ImVec2(cx0, cy0), ImVec2(cx1, cy1), col(csel ? kText : mix(base, kBg, 0.15f), csel ? 1.0f : 0.8f), rr, 0, csel ? 2.0f * s : 1.0f);
                }
            };
            const bool chov = canvasHovered && mouse.x >= std::max(cx0, laneX0) && mouse.x <= cx1 && mouse.y >= cy0 && mouse.y <= cy1;
            fx::item(dl, clipFx, ImVec2(cx0, cy0), ImVec2(cx1, cy1), rr, base, chov, chov && ImGui::IsMouseClicked(ImGuiMouseButton_Left));
            if (const float a = std::max(fx::hoverOf(clipFx), csel ? 1.0f : 0.0f); !touch && a > 0.01f && cx1 - cx0 > kRepeatMin * s && cx1 <= laneX1 + kRepeatW * s) {
                const ImVec2 q(cx1 - kRepeatW * 0.55f * s, cy0 + hh * 0.5f);
                dl->AddRectFilled(ImVec2(cx1 - kRepeatW * s, cy0 + 1), ImVec2(cx1 - 1, cy0 + hh), col(hd, 0.9f * a), rr, ImDrawFlags_RoundCornersTopRight);
                drawIcon(dl, Icon::Repeat, q, 11 * s, col(kText, a));
            }
            if (touch && csel && app.selectedClipIds().size() == 1 && !app.autoLanes_.count(t.id)) {
                edge();
                held = hits.back();  // sus tiradores, encima de todos los demas
                continue;
            }
            if (c.midi) {  // sin fundidos
                edge();
                continue;
            }
            // Asas de fundido.
            const float hs = 4 * s;
            const auto [fiX, foX] = fadeHandles(c);
            // Aparecen al pasar el raton o al seleccionar, bajo la cabecera: ya no tapan la primera letra del nombre.
            const float show = std::max(fx::hoverOf(clipFx), csel ? 1.0f : 0.0f);
            auto handle = [&](float x, bool set) {
                const float al = set ? 1.0f : show;
                if (al <= 0.01f) return;
                dl->AddCircleFilled(ImVec2(x, cy0 + kFadeHandleY * s), hs * 1.25f, col(kBg, 0.75f * al), 16);
                dl->AddCircleFilled(ImVec2(x, cy0 + kFadeHandleY * s), hs * 0.85f, col(kText, al), 16);
            };
            edge();
            handle(fiX, c.fadeIn > 0);
            handle(foX, c.fadeOut > 0);
        }
        if (const Clip* c = held.clipId.empty() ? nullptr : P.findClip(held.clipId)) {
            const float x0 = held.x0, x1 = held.x1, y0 = held.y0 + kClipHeader * s, y1 = held.y1;
            const float mid = (y0 + y1) * 0.5f, reach = std::min(22 * s, (y1 - y0) * 0.5f), half = std::min(17 * s, (y1 - y0) * 0.36f), in = std::clamp((x1 - x0 - 48 * s) * 0.5f, 0.0f, 14 * s);
            // Los bordes: un asa a caballo, casi toda por fuera para no tapar lo que se corta. En un clip estrecho, toda; y si por ese lado
            // se acaba la pantalla, se mete hacia dentro solo si al clip le queda por donde cogerlo.
            const float spare = std::max(0.0f, x1 - x0 - 48 * s - 2 * in);
            const auto side = [&](float edge, bool left) {
                if (edge < laneX0 - 2 || edge > laneX1 + 2) return;
                ImRect r(edge - (left ? 44 * s - in : in), mid - reach, edge + (left ? in : 44 * s - in), mid + reach);  // y no a todo lo alto: por encima y por debajo se sigue desplazando
                if (r.Min.x < laneX0) r.Max.x += std::min(laneX0 - r.Min.x, spare), r.Min.x = laneX0;
                if (r.Max.x > laneX1) r.Min.x -= std::min(r.Max.x - laneX1, spare), r.Max.x = laneX1;
                if (r.GetWidth() < 10 * s) return;
                const float x = edge + (left ? -1 : 1) * (7 * s - in * 0.5f);
                const ImVec2 a(x - 7 * s, mid - half), b(x + 7 * s, mid + half);
                dl->AddRectFilled(a, b, col(kText), 7 * s);
                dl->AddRect(a, b, col(kBg, 0.7f), 7 * s, 0, 1.5f * s);
                if (app.stretchEdges_) drawIcon(dl, Icon::Stretch, ImVec2(x, mid), 11 * s, col(kBg));
                else dl->AddLine(ImVec2(x, mid - half * 0.4f), ImVec2(x, mid + half * 0.4f), col(kBg, 0.8f), 2 * s);
                grips.push_back({left ? app.stretchEdges_ ? DragKind::StretchL : DragKind::TrimL : app.stretchEdges_ ? DragKind::StretchR : DragKind::TrimR, r, held});
            };
            side(x0, true);
            side(x1, false);
            // Y los fundidos, arriba y mas adentro.
            const auto fade = [&](float x, DragKind k) {
                if (x < laneX0 || x > laneX1) return;
                dl->AddCircleFilled(ImVec2(x, y0 + 8 * s), 8 * s, col(kBg, 0.8f), 24);
                dl->AddCircleFilled(ImVec2(x, y0 + 8 * s), 6 * s, col(kText), 24);
                grips.push_back({k, ImRect(x - 22 * s, held.y0 - 6 * s, x + 22 * s, y0 + 16 * s), held});
            };
            if (!c->midi && x1 - x0 > 130 * s) {
                fade(std::max(xOf(double(c->start + c->fadeIn)), x0 + 30 * s), DragKind::FadeIn);
                fade(std::min(xOf(double(c->end() - c->fadeOut)), x1 - 30 * s), DragKind::FadeOut);
            }
        }
        // Grabacion en curso: zona roja desde el inicio de la toma hasta el cursor.
        if (app.isRecordingTrack(t.id)) {
            const int64_t rs = app.engine_.recordStartPosition();
            const int64_t cur = app.engine_.position();
            if (rs >= 0) {
                int64_t from = (app.rec_.take.loop && cur < rs) ? app.rec_.take.loopStart : rs;
                if (app.rec_.take.punch) from = std::max(from, app.rec_.take.punchIn);
                const int64_t to = app.rec_.take.punch ? std::min(cur, app.rec_.take.punchOut) : cur;
                const float rx0 = std::max(laneX0, xOf(double(from))), rx1 = std::min(laneX1, xOf(double(to)));
                if (rx1 > rx0) {
                    dl->AddRectFilled(ImVec2(rx0, ry0 + 2 * s), ImVec2(rx1, ry1 - 3 * s), col(kRed, 0.22f), 3.0f);
                    dl->AddRect(ImVec2(rx0, ry0 + 2 * s), ImVec2(rx1, ry1 - 3 * s), col(kRed, 0.8f), 3.0f);
                    // Encima puede haber otro clip con su nombre: el rotulo lleva fondo, y espera a caber.
                    const char* now = "Grabando...";
                    const ImVec2 ts = ImGui::CalcTextSize(now);
                    if (rx1 - rx0 > ts.x + 12 * s) {
                        dl->AddRectFilled(ImVec2(rx0, ry0 + 2 * s), ImVec2(rx0 + ts.x + 12 * s, ry0 + 5 * s + ts.y), col(kRed), 3.0f);
                        dl->AddText(ImVec2(rx0 + 6 * s, ry0 + 3 * s), col(textOnAccent()), now);
                    }
                }
            }
        }
        // Fundidos cruzados automaticos: una X sobre la zona solapada (misma regla que el render).
        if (P.autoCrossfades) {
            const Clip* prev = nullptr;
            for (const Clip& c : t.clips) {
                if (c.muted || c.length <= 0) continue;
                if (prev && c.start < prev->end() && c.end() > prev->end() && c.start > prev->start) {
                    const float x0 = xOf(double(c.start)), x1 = xOf(double(prev->end()));
                    const float y0 = ry0 + 2 * s + 15 * s, y1 = ry1 - 3 * s;
                    if (x1 >= laneX0 && x0 <= laneX1) {
                        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), col(kBg, 0.35f));
                        dl->AddLine(ImVec2(x0, y0), ImVec2(x1, y1), col(kCyan, 0.9f), 1.5f);
                        dl->AddLine(ImVec2(x0, y1), ImVec2(x1, y0), col(kCyan, 0.9f), 1.5f);
                    }
                }
                prev = &c;
            }
        }
        // Automatizacion de volumen visible: capa sobre el carril, encima de los clips.
        if (app.autoLanes_.count(t.id)) {
            const float ay0 = ry0 + 4 * s, ay1 = ry1 - 5 * s;
            AutoTargetInfo ti;
            if (!automationTargetInfo(t, app.autoTargetOf(t.id), ti)) automationTargetInfo(t, "", ti);
            autoLanes.push_back({t.id, ay0, ay1, ti});
            dl->AddRectFilled(ImVec2(laneX0, ry0), ImVec2(laneX1, ry1 - 1), col(kBg, 0.55f));
            auto yOf = [&](float v) { return ay1 - autoNormOf(ti, v) * (ay1 - ay0); };
            const float y0db = yOf(ti.target.empty() ? 0.0f : ti.def);
            dl->AddLine(ImVec2(laneX0, y0db), ImVec2(laneX1, y0db), col(kText2, 0.25f));
            const unsigned ac = ti.target.empty() ? kYellow : kCyan;
            const std::vector<AutoPoint>* lanePts = automationPoints(t, ti.target);
            if (!lanePts || lanePts->empty()) {
                dl->AddLine(ImVec2(laneX0, y0db), ImVec2(laneX1, y0db), col(ac, 0.6f), 1.5f);
                dl->AddText(ImVec2(laneX0 + 8 * s, ay1 - ImGui::GetTextLineHeight()), col(kText2),
                            (ti.label + (touch ? ": toca para poner puntos" : ": toca o haz clic para añadir puntos (parámetro: Inspector)")).c_str());
            } else {
                const auto& pts = *lanePts;
                float px = laneX0, py = yOf(pts.front().db);
                for (const AutoPoint& a : pts) {
                    const float x = xOf(double(a.pos)), yy = yOf(a.db);
                    if (x >= laneX0) dl->AddLine(ImVec2(px, py), ImVec2(x, yy), col(ac), 2.0f);
                    px = std::max(x, laneX0);
                    py = yy;
                    if (x > laneX1) break;
                }
                if (px < laneX1) dl->AddLine(ImVec2(px, py), ImVec2(laneX1, py), col(ac), 2.0f);
                for (const AutoPoint& a : pts) {
                    const float x = xOf(double(a.pos));
                    if (x < laneX0 - 8 * s || x > laneX1 + 8 * s) continue;
                    const float r = (touch ? 7.5f : 4.5f) * s;
                    dl->AddCircleFilled(ImVec2(x, yOf(a.db)), r, col(ac));
                    dl->AddCircle(ImVec2(x, yOf(a.db)), r, col(kBg), 0, 1.5f);
                }
                dl->AddText(ImVec2(laneX0 + 8 * s, ay1 - ImGui::GetTextLineHeight()), col(kText2),
                            (ti.label + " (automatización)").c_str());
            }
        }
        dl->PopClipRect();
        if (canvasHovered && mouse.y >= ry0 && mouse.y < ry1 && mouse.y >= tracksY0) hoverTrack = t.id;
    }

    // Estado vacio.
    if (P.tracks.empty()) {
        const char* msg = touch ? "Aún no hay nada. Pulsa «Pista» para añadir una, o «Crear» para empezar por la letra o por una instrumental." : "Arrastra aquí audios, carpetas o un ZIP, o pulsa Importar";
        const float room = touch ? laneW - 40 * s : 0;
        const ImVec2 ts = ImGui::CalcTextSize(msg, nullptr, false, room > 0 ? room : -1);
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(laneX0 + (laneW - ts.x) / 2, tracksY0 + (ph ? 40 : 80) * s), col(kText2), msg, nullptr, room);
    }

    // ---- Regla ----
    dl->AddRectFilled(ImVec2(origin.x, rulerY0), ImVec2(laneX1, tracksY0), col(kPanel));
    dl->AddLine(ImVec2(origin.x, tracksY0 - 1), ImVec2(laneX1, tracksY0 - 1), col(kBorder));
    dl->PushClipRect(ImVec2(laneX0, rulerY0), ImVec2(laneX1, tracksY0), true);
    if (P.loopEnd > P.loopStart) {
        float a = xOf(double(P.loopStart)), b = xOf(double(P.loopEnd));
        dl->AddRectFilled(ImVec2(a, tracksY0 - 7 * s), ImVec2(b, tracksY0 - 1), col(kCyan, P.loopEnabled ? 0.8f : 0.3f), 2.0f);
    }
    if (P.punchOut > P.punchIn) {
        float a = xOf(double(P.punchIn)), b = xOf(double(P.punchOut));
        dl->AddRectFilled(ImVec2(a, rulerY0 + 1), ImVec2(b, rulerY0 + 6 * s), col(kRed, P.punchEnabled ? 0.85f : 0.3f), 2.0f);
    }
    {
        int64_t firstBar = int64_t(std::floor(app.viewStart_ / spBar));
        firstBar -= firstBar % barStep;
        ImGui::PushFont(fonts().mono);
        for (int64_t b = std::max<int64_t>(0, firstBar);; b += barStep) {
            float x = xOf(double(b) * spBar);
            if (x > laneX1) break;
            dl->AddLine(ImVec2(x, rulerY0 + (tracksY0 - rulerY0) * 0.45f), ImVec2(x, tracksY0 - 1), col(kText2));
            char lbl[24];
            std::snprintf(lbl, sizeof lbl, "%lld", (long long)(b + 1));
            dl->AddText(ImVec2(x + 3 * s, rulerY0 + 2 * s), col(kText2), lbl);
        }
        ImGui::PopFont();
    }
    dl->PopClipRect();
    // Cabecera de la regla: tiempo bajo el raton.
    dl->AddRectFilled(ImVec2(origin.x, rulerY0), ImVec2(laneX0, tracksY0), col(kPanel));
    if (canvasHovered && mouse.x > laneX0 && !touch) {
        int64_t ms = std::max<int64_t>(0, int64_t(smpAt(mouse.x)));
        std::string tt = formatTime(double(ms) / sr) + "   " + app.formatBarsBeats(ms);
        ImGui::PushFont(fonts().mono);
        dl->AddText(ImVec2(origin.x + 10 * s, rulerY0 + 7 * s), col(kText2), tt.c_str());
        ImGui::PopFont();
    }

    // ---- Cursor de reproduccion ----
    {
        float px = xOf(double(playPos));
        if (px >= laneX0 && px <= laneX1) {
            const bool on = app.engine_.isPlaying(), lt = currentPalette().light;
            const auto& L = fx::light();
            const float br = L.brightness();
            const unsigned pc = app.rec_.active ? kRed : !on ? kText : L.off() ? kGreen : L.colorAt(px / (1500 * s));
            dl->PushClipRect(ImVec2(laneX0, rulerY0), ImVec2(laneX1, tracksY1), true);
            if (on && br > 0) {
                fx::additive(dl);
                const float tw = 90 * s, gw = (7 + 6 * L.level()) * s, ya = tracksY0;
                dl->AddRectFilledMultiColor(ImVec2(px - tw, ya), ImVec2(px, tracksY1), col(pc, 0), col(pc, 0.18f * br), col(pc, 0.18f * br), col(pc, 0));  // estela
                dl->AddRectFilledMultiColor(ImVec2(px - gw, rulerY0), ImVec2(px, tracksY1), col(pc, 0), col(pc, 0.42f * br), col(pc, 0.42f * br), col(pc, 0));
                dl->AddRectFilledMultiColor(ImVec2(px, rulerY0), ImVec2(px + gw, tracksY1), col(pc, 0.42f * br), col(pc, 0), col(pc, 0), col(pc, 0.42f * br));
                fx::glowDot(dl, ImVec2(px, rulerY0 + 5 * s), (16 + 8 * L.pulse()) * s, col(pc, 0.7f * br));
                fx::normal(dl);
            }
            const unsigned core = on ? mix(pc, lt ? 0x000000 : 0xFFFFFF, lt ? 0.15f : 0.45f) : pc;
            dl->AddRectFilled(ImVec2(px - 0.9f * s, rulerY0), ImVec2(px + 0.9f * s, tracksY1), col(core));
            dl->AddTriangleFilled(ImVec2(px - 6 * s, rulerY0), ImVec2(px + 6 * s, rulerY0), ImVec2(px, rulerY0 + 9 * s), col(core));
            dl->PopClipRect();
        }
    }

    // ---- Barra de desplazamiento horizontal ----
    const double total = std::max<double>(double(P.contentEnd()) * 1.15, app.viewStart_ + laneW * app.spp_) + sr * 5;
    // Vista general (1.4): toda la cancion con los clips de cada pista, marcadores, bucle y cabezal; el
    // rectangulo es lo que se ve arriba. Arrastrar = desplazar; clic fuera del rectangulo = saltar ahi.
    const float sbY = tracksY1 + 2 * s;
    const float sbY1 = std::max(sbY, sbY + hbarH - 4 * s);
    if (hbarH <= 0) dl->PushClipRect(ImVec2(0, 0), ImVec2(0, 0));
    dl->AddRectFilled(ImVec2(laneX0, sbY), ImVec2(laneX1, sbY1), col(kBg2), 3.0f);
    auto ovX = [&](double smp) { return laneX0 + float(std::clamp(smp / total, 0.0, 1.0)) * laneW; };
    {
        dl->PushClipRect(ImVec2(laneX0, sbY), ImVec2(laneX1, sbY1), true);
        if (P.loopEnabled && P.loopEnd > P.loopStart)
            dl->AddRectFilled(ImVec2(ovX(double(P.loopStart)), sbY), ImVec2(ovX(double(P.loopEnd)), sbY1), col(kGreen, 0.12f));
        const int nt = std::max<int>(1, int(P.tracks.size()));
        const float rowH = std::max(1.0f, (sbY1 - sbY - 4 * s) / float(nt));
        for (int ti = 0; ti < int(P.tracks.size()); ++ti) {
            const Track& t = P.tracks[size_t(ti)];
            const float ry = sbY + 2 * s + rowH * float(ti);
            for (const Clip& c : t.clips) {
                const float x0 = ovX(double(c.start)), x1 = std::max(x0 + 1.0f, ovX(double(c.start + c.length)));
                dl->AddRectFilled(ImVec2(x0, ry), ImVec2(x1, ry + std::max(1.0f, rowH - 1.0f)),
                                  col(t.color, c.muted || t.mute ? 0.25f : 0.75f));
            }
        }
        for (const auto& b : sections::list(P)) {
            const float x = ovX(double(b.from));
            dl->AddRectFilled(ImVec2(x, sbY), ImVec2(ovX(double(b.to)), sbY1), col(b.color, 0.14f));
            dl->AddLine(ImVec2(x, sbY), ImVec2(x, sbY1), col(b.color, 0.9f));
        }
        const float px = ovX(double(app.engine_.position()));
        dl->AddLine(ImVec2(px, sbY), ImVec2(px, sbY1), col(app.engine_.isPlaying() ? kGreen : kText), 1.0f);
        dl->PopClipRect();
    }
    const float thumb0 = laneX0 + float(app.viewStart_ / total) * laneW;
    const float thumb1 = laneX0 + float(std::min(1.0, (app.viewStart_ + laneW * app.spp_) / total)) * laneW;
    const bool sbHover = canvasHovered && mouse.y >= sbY && mouse.x >= laneX0;
    {
        const bool hot = sbHover || g_drag.kind == DragKind::HScroll;
        const ImVec2 a0(thumb0, sbY), a1(std::max(thumb1, thumb0 + 12 * s), sbY1);
        dl->AddRectFilled(a0, a1, col(kViolet, hot ? 0.22f : 0.12f), 3.0f);
        dl->AddRect(a0, a1, col(hot ? kViolet : kText2, hot ? 1.0f : 0.6f), 3.0f, 0, 1.5f);
    }
    if (!ph) dl->AddText(ImVec2(origin.x + 8 * s, sbY + (hbarH - 4 * s - ImGui::GetTextLineHeight()) / 2), col(kText2), "Vista general");
    if (hbarH <= 0) dl->PopClipRect();

    // ---- Como se toca cada cosa con el dedo ----
    // Un lienzo entero, salvo la regla (de lado mueve el cursor), la vista general y los tiradores.
    if (touch || io.MouseSource == ImGuiMouseSource_TouchScreen) {
        using finger::Under;
        finger::area(origin, ImVec2(laneX1, tracksY1), Under::Canvas, canvasId);
        finger::area(ImVec2(laneX0, rulerY0), ImVec2(laneX1, tracksY0), Under::Ruler, canvasId);
        if (hbarH > 0) finger::area(ImVec2(laneX0, sbY), ImVec2(laneX1, sbY1), Under::Grab, canvasId);
        dl->PushClipRect(ImVec2(laneX0, tracksY0), ImVec2(laneX1, tracksY1), true);
        for (const Grip& g : grips) finger::area(g.r.Min, g.r.Max, Under::Grab, canvasId);
        for (const AutoLane& al : autoLanes)
            if (const Track* t = P.findTrack(al.trackId))
                if (const auto* pts = automationPoints(*t, al.ti.target))
                    for (const AutoPoint& a : *pts) {
                        const ImVec2 c(xOf(double(a.pos)), al.y1 - autoNormOf(al.ti, a.db) * (al.y1 - al.y0));
                        if (c.x > laneX0 && c.x < laneX1) finger::area(ImVec2(c.x - 20 * s, c.y - 20 * s), ImVec2(c.x + 20 * s, c.y + 20 * s), Under::Grab, canvasId);
                    }
        dl->PopClipRect();
    }
    // ---- Partes de la cancion ----
    sections::draw(app, dl, {origin.x, laneX0, laneX1, origin.y, rulerY0, tracksY1, app.viewStart_, app.spp_, canvasHovered});

    // Las dos cosas que no dependen de lo elegido van en las esquinas: añadir una pista y verlo todo.
    if (touch) {
        dl->AddRectFilled(origin, ImVec2(laneX0, tracksY0), col(kPanel));
        const float cw = hbarH > 0 ? headerW : headerW * 0.5f;
        if (phone::barButton("anadir", Icon::Plus, hbarH > 0 ? ph ? "Pista" : "Añadir una pista" : nullptr, origin, ImVec2(cw, rulerH), false, false, kViolet)) ImGui::OpenPopup("##anadir");
        const ImVec2 at = hbarH > 0 ? ImVec2(origin.x, tracksY1) : ImVec2(origin.x + cw, origin.y);
        if (hbarH > 0) dl->AddRectFilled(at, ImVec2(laneX0, origin.y + avail.y), col(kPanel));
        if (phone::barButton("ajustar", Icon::Stretch, nullptr, at, ImVec2(cw, hbarH > 0 ? hbarH : rulerH))) app.fitPending_ = true;
        dl->AddLine(ImVec2(laneX0 - 1, origin.y), ImVec2(laneX0 - 1, origin.y + avail.y), col(kBorder));
        if (ImGui::BeginPopup("##anadir")) {
            if (ImGui::MenuItem("Una para mi voz")) app.voiceReady();
            if (ImGui::MenuItem("Una de audio, vacía")) app.addTrack(TrackRole::Other);
            if (ImGui::MenuItem("Importar un audio")) app.requestImportDialog();
            if (app.beginSubmenu("Un instrumento")) {
                app.instrumentMenu();
                app.endSubmenu();
            }
            ImGui::EndPopup();
        }
    }

    // ---- Interaccion ----
    // Automatizacion visible bajo el raton: tiene prioridad sobre los clips.
    const AutoLane* autoLane = nullptr;
    int autoHoverPt = -1;
    if (canvasHovered && mouse.x >= laneX0 && mouse.y >= tracksY0 && mouse.y < tracksY1) {
        for (const AutoLane& al : autoLanes)
            if (mouse.y >= al.y0 - 4 * s && mouse.y <= al.y1 + 4 * s) autoLane = &al;
    }
    auto autoYOf = [&](const AutoLane& al, float v) { return al.y1 - autoNormOf(al.ti, v) * (al.y1 - al.y0); };
    auto laneValue = [&](const AutoLane& al, float y) { return autoValueOfNorm(al.ti, (al.y1 - y) / (al.y1 - al.y0)); };
    auto laneText = [&](const AutoLane& al, float v) -> std::string {
        if (al.ti.target.empty()) return v <= kAutoMinDb ? "Silencio" : formatDb(v) + " dB";
        char b[64];
        if (al.ti.target == "pan") {
            const int pc = int(std::lround(std::fabs(v) * 100.0f));
            if (pc == 0) return "Centro";
            std::snprintf(b, sizeof b, "%s %d", v < 0 ? "Izquierda" : "Derecha", pc);
        } else {
            std::snprintf(b, sizeof b, std::fabs(v) >= 100.0f ? "%.0f %s" : "%.2f %s", v, al.ti.unit.c_str());
        }
        return al.ti.label + ": " + b;
    };
    if (autoLane) {
        const Track* at0 = P.findTrack(autoLane->trackId);
        const std::vector<AutoPoint>* hp = at0 ? automationPoints(*at0, autoLane->ti.target) : nullptr;
        if (at0 && hp) {
            float bestD = (touch ? 26 : 9) * s;
            for (size_t i = 0; i < hp->size(); ++i) {
                const AutoPoint& a = (*hp)[i];
                const float d = std::hypot(xOf(double(a.pos)) - mouse.x, autoYOf(*autoLane, a.db) - mouse.y);
                if (d < bestD) {
                    bestD = d;
                    autoHoverPt = int(i);
                }
            }
        }
        if (autoHoverPt >= 0 || g_drag.kind == DragKind::AutoPoint) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (g_drag.kind == DragKind::None && !touch) {
            const float v = laneValue(*autoLane, mouse.y);
            const float shown = autoHoverPt >= 0 && hp ? (*hp)[size_t(autoHoverPt)].db : v;
            ImGui::SetTooltip("%s", laneText(*autoLane, shown).c_str());
        }
    }
    auto clipUnderMouse = [&]() -> const HitClip* {
        for (auto it = hits.rbegin(); it != hits.rend(); ++it)
            if (mouse.x >= it->x0 && mouse.x <= it->x1 && mouse.y >= it->y0 && mouse.y <= it->y1) return &*it;
        return nullptr;
    };
    const Grip* grip = nullptr;
    if (canvasHovered && mouse.x >= laneX0 && mouse.y >= tracksY0 && mouse.y < tracksY1)
        for (const Grip& g : grips)
            if (g.r.Contains(mouse)) grip = &g;
    const HitClip* hc = grip ? &grip->clip : (!autoLane && canvasHovered && mouse.x >= laneX0 && mouse.y >= tracksY0 && mouse.y < tracksY1)
                            ? clipUnderMouse()
                            : nullptr;
    const float edge = 6 * s;
    DragKind hoverKind = DragKind::None;
    if (hc) {
        const Clip* c = P.findClip(hc->clipId);
        const auto [fiX, foX] = fadeHandles(*c);
        const bool handleRow = !c->midi && std::fabs(mouse.y - (hc->y0 + kFadeHandleY * s)) < 8 * s;
        if (grip)
            hoverKind = grip->kind;
        else if (touch)
            hoverKind = phone::state().inside && !c->midi ? DragKind::Slip : DragKind::Move;
        else if (handleRow && std::fabs(mouse.x - fiX) < 8 * s)
            hoverKind = DragKind::FadeIn;
        else if (handleRow && std::fabs(mouse.x - foX) < 8 * s)
            hoverKind = DragKind::FadeOut;
        else if (hc->x1 - hc->x0 > kRepeatMin * s && hc->x1 - mouse.x < kRepeatW * s && mouse.y < hc->y0 + kClipHeader * s)
            hoverKind = DragKind::Repeat;
        else if (mouse.x - hc->x0 < edge)
            hoverKind = io.KeyAlt || app.stretchEdges_ ? DragKind::StretchL : DragKind::TrimL;
        else if (hc->x1 - mouse.x < edge)
            hoverKind = io.KeyAlt || app.stretchEdges_ ? DragKind::StretchR : DragKind::TrimR;
        else if (io.KeyAlt && io.KeyCtrl && !c->midi)
            hoverKind = DragKind::Slip;
        else
            hoverKind = DragKind::Move;
    }
    DragKind cursorKind = g_drag.kind != DragKind::None ? g_drag.kind : hoverKind;
    if (cursorKind == DragKind::TrimL || cursorKind == DragKind::TrimR || cursorKind == DragKind::FadeIn ||
        cursorKind == DragKind::FadeOut || cursorKind == DragKind::StretchL || cursorKind == DragKind::StretchR ||
        cursorKind == DragKind::Repeat || cursorKind == DragKind::Slip)
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    else if (cursorKind == DragKind::Move && (g_drag.kind == DragKind::Move || io.KeyAlt))
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    if (g_drag.kind == DragKind::None && hc && !touch) {
        if (hoverKind == DragKind::Repeat)
            ImGui::SetTooltip("Tira hacia la derecha para repetir el clip");
        else if (hoverKind == DragKind::StretchL || hoverKind == DragKind::StretchR)
            ImGui::SetTooltip("Estirar: cambia la duración sin cortar nada");
    }

    // Destino para archivos soltados desde el sistema.
    if (canvasHovered && mouse.x >= laneX0) {
        app.dropTrack_ = hoverTrack;
        app.dropPos_ = app.snapPosition(int64_t(std::max(0.0, smpAt(mouse.x))));
        app.dropTime_ = ImGui::GetTime();
    }

    if (canvasHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        g_drag = DragState();
        g_drag.mouseX0 = mouse.x;
        g_drag.mouseY0 = mouse.y;
        g_drag.smp0 = smpAt(mouse.x);
        g_drag.held = finger::held();
        if (mouse.y >= rulerY0) phone::state().section.clear();
        if (sbHover) {
            g_drag.kind = DragKind::HScroll;
            g_drag.viewStart0 = app.viewStart_;
            if (mouse.x < thumb0 || mouse.x > thumb1) {
                app.viewStart_ = std::max(0.0, double(mouse.x - laneX0) / laneW * total - laneW * app.spp_ / 2);
                g_drag.viewStart0 = app.viewStart_;
            }
        } else if (mouse.y < rulerY0) {
            // Banda de partes: la atiende sections::draw.
        } else if (mouse.y < tracksY0 && mouse.x >= laneX0) {
            if (io.KeyShift || g_drag.held) {
                g_drag.kind = DragKind::LoopSel;
                g_drag.before = P;
                g_drag.loopAnchor = app.snapPosition(int64_t(smpAt(mouse.x)));
            } else if (io.KeyAlt) {
                g_drag.kind = DragKind::PunchSel;
                g_drag.before = P;
                g_drag.loopAnchor = app.snapPosition(int64_t(std::max(0.0, smpAt(mouse.x))));
            } else {
                g_drag.kind = DragKind::Scrub;
                app.seek(app.snapPosition(int64_t(std::max(0.0, smpAt(mouse.x)))));
            }
        } else if (const TakeLaneHit* th = [&]() -> const TakeLaneHit* {
                       for (auto& l : takeHits)
                           if (mouse.y >= l.y0 && mouse.y < l.y1 && mouse.y >= tracksY0 && mouse.y < tracksY1) return &l;
                       return nullptr;
                   }();
                   th && mouse.x >= laneX0) {
            // Comping: clic en un trozo = esa toma en ese trozo; arrastrar = esa toma en el tramo marcado.
            g_drag.kind = DragKind::Comp;
            g_drag.trackId = th->trackId;
            g_drag.takeNo = th->takeNo;
            g_drag.marqueeY0 = th->y0;
            g_drag.scrollY0 = th->y1;
            app.selectedTrack_ = th->trackId;
        } else if (mouse.x < laneX0 && !hoverTrack.empty()) {
            app.selectedTrack_ = hoverTrack;
            app.selectedClip_.clear();
            if (g_drag.held) {
                g_drag.kind = DragKind::Header;
                g_drag.trackId = hoverTrack;
            } else if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                g_renameTrack = hoverTrack;
                std::snprintf(g_renameBuf, sizeof g_renameBuf, "%s", P.findTrack(hoverTrack)->name.c_str());
                ImGui::OpenPopup("##rename");
            }
        } else if (autoLane) {
            // Automatizacion: clic sobre un punto = arrastrarlo; doble clic = borrarlo;
            // clic en otro sitio = punto nuevo (y se puede arrastrar en el mismo gesto).
            Track* at = P.findTrack(autoLane->trackId);
            if (at) {
                app.selectedTrack_ = at->id;
                if (autoHoverPt >= 0 && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    app.beginEdit("Borrar punto de automatización");
                    edit::removeLanePoint(*at, autoLane->ti.target, autoHoverPt);
                    app.endEdit();
                } else {
                    g_drag.kind = DragKind::AutoPoint;
                    g_drag.trackId = at->id;
                    g_drag.before = P;
                    // -2 = punto nuevo pendiente: se crea al soltar o al empezar a arrastrar
                    // (asi una pulsacion larga en el movil abre el menu sin dejar un punto).
                    g_drag.autoIndex = autoHoverPt >= 0 ? autoHoverPt : -2;
                }
            }
        } else if (hc && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && P.findClip(hc->clipId) &&
                   P.findClip(hc->clipId)->midi) {
            app.selectClip(hc->clipId, false);
            app.pianoOpen(hc->clipId);
        } else if (hc) {
            const bool additive = (io.KeyCtrl || io.KeyShift || (phone::state().several && !grip && !g_drag.held)) && hoverKind != DragKind::Slip;
            g_drag.selBefore = app.selectedClipIds();
            // Con el dedo, tocar otra vez el que ya estaba elegido pone ahi el cursor: es donde se va a cortar o a pegar.
            g_drag.again = touch && !g_drag.held && !grip && !additive && g_drag.selBefore.size() == 1 && app.selectedClip_ == hc->clipId;
            if (additive) {
                app.selectClip(hc->clipId, true);
            } else if (app.isClipSelected(hc->clipId) && app.selectedClipIds().size() > 1) {
                // Ya forma parte de la seleccion: se arrastra el grupo; un clic sin mover lo deja solo.
                app.selectedClip_ = hc->clipId;
                app.selectedTrack_ = hc->trackId;
                g_drag.collapseOnRelease = true;
            } else {
                app.selectClip(hc->clipId, false);
            }
            if (additive && !app.isClipSelected(hc->clipId)) {
                g_drag = DragState();  // se acaba de quitar de la seleccion: no se arrastra
                goto afterClick;
            }
            g_drag.groupIds = app.selectedClipIds();
            g_drag.origTrackIndex = edit::trackIndexOfClip(P, hc->clipId);
            g_drag.kind = hoverKind;
            g_drag.clipId = hc->clipId;
            g_drag.orig = *P.findClip(hc->clipId);
            g_drag.origTrack = hc->trackId;
            g_drag.before = P;
            g_drag.altAtStart = io.KeyAlt;
            g_drag.copy = hoverKind == DragKind::Move && io.KeyAlt;
            if (hoverKind == DragKind::StretchL || hoverKind == DragKind::StretchR) {
                // El otro lado de lo elegido se queda quieto.
                const bool left = hoverKind == DragKind::StretchL;
                g_drag.anchor = left ? 0 : INT64_MAX;
                for (const auto& id : g_drag.groupIds)
                    if (const Clip* c = P.findClip(id)) g_drag.anchor = left ? std::max(g_drag.anchor, c->end()) : std::min(g_drag.anchor, c->start);
            }
        } else if (mouse.x >= laneX0 && mouse.y >= tracksY0 && mouse.y < tracksY1 &&
                   ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && P.findTrack(hoverTrack) &&
                   P.findTrack(hoverTrack)->isInstrument()) {
            // Doble clic en el carril de una pista de instrumento: clip MIDI nuevo de un compas.
            app.newMidiClip(hoverTrack, int64_t(std::max(0.0, smpAt(mouse.x))));
        } else if (mouse.x >= laneX0 && mouse.y >= tracksY0 && mouse.y < tracksY1) {
            // Zona vacia: clic = mover el cursor; arrastrar = seleccionar con un recuadro.
            const bool additive = io.KeyCtrl || io.KeyShift;
            g_drag.selBefore = additive ? app.selectedClipIds() : std::vector<std::string>();
            if (!additive) app.clearClipSelection();
            if (!hoverTrack.empty()) app.selectedTrack_ = hoverTrack;
            g_drag.kind = DragKind::Marquee;
            g_drag.collapseOnRelease = !additive;  // si no se arrastra, el clic mueve el cursor
            g_drag.marqueeSmp0 = smpAt(mouse.x);
            g_drag.marqueeY0 = mouse.y;
            g_drag.scrollY0 = app.scrollY_;
        }
    }
afterClick:
    if (!io.KeyAlt) g_drag.altAtStart = false;
    const bool snapOff = io.KeyAlt && !g_drag.altAtStart;
    if (g_drag.kind != DragKind::None && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        // Esc: todo como estaba antes de pulsar.
        if (g_drag.moved && !g_drag.clipId.empty() && g_drag.shape.empty() && g_drag.kind != DragKind::Repeat) {
            app.history_.cancelLast(P);
            app.endEdit();
        }
        if (g_drag.kind == DragKind::Marquee || g_drag.copy) app.setClipSelection(g_drag.selBefore);
        g_drag = DragState();
    }

    if (g_drag.kind != DragKind::None && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const float dx = mouse.x - g_drag.mouseX0;
        const int64_t dSmp = int64_t(std::llround(smpAt(mouse.x) - g_drag.smp0));  // cuenta tambien lo que se ha desplazado la vista
        // Un dedo resbala al tocar: hasta 11 píxeles es un toque.
        const bool byFinger = io.MouseSource == ImGuiMouseSource_TouchScreen;
        const bool movedEnough = std::fabs(dx) > (byFinger ? 11 : 2) || std::fabs(mouse.y - g_drag.mouseY0) > (byFinger ? 11 : 3);
        switch (g_drag.kind) {
            case DragKind::HScroll:
                app.viewStart_ = std::max(0.0, g_drag.viewStart0 + double(dx) / laneW * total);
                break;
            case DragKind::Scrub:
                if (mouse.x >= laneX0) app.seek(app.snapPosition(int64_t(std::max(0.0, smpAt(mouse.x)))));
                break;
            case DragKind::AutoPoint: {
                Track* at = P.findTrack(g_drag.trackId);
                if (!at) break;
                if (!movedEnough && !g_drag.moved) break;
                if (!g_drag.moved) {
                    app.history_.push(g_drag.before, g_drag.autoIndex == -2 ? "Punto de automatización" : "Mover punto de automatización");
                    g_drag.moved = true;
                }
                const AutoLane* al = nullptr;
                for (const AutoLane& l : autoLanes)
                    if (l.trackId == at->id) al = &l;
                if (!al) break;
                if (g_drag.autoIndex == -2)
                    g_drag.autoIndex = edit::setLanePoint(*at, al->ti.target, app.snapPosition(int64_t(std::max(0.0, smpAt(mouse.x)))),
                                                          laneValue(*al, mouse.y));
                std::vector<AutoPoint>* lp = automationPoints(*at, al->ti.target, false);
                if (!lp || g_drag.autoIndex < 0 || g_drag.autoIndex >= int(lp->size())) break;
                auto& pts = *lp;
                const size_t i = size_t(g_drag.autoIndex);
                int64_t pos = app.snapPosition(int64_t(std::max(0.0, smpAt(mouse.x))));
                // El punto no adelanta a sus vecinos (el orden se conserva).
                if (i > 0) pos = std::max(pos, pts[i - 1].pos + 1);
                if (i + 1 < pts.size()) pos = std::min(pos, pts[i + 1].pos - 1);
                pts[i].pos = std::max<int64_t>(0, pos);
                pts[i].db = laneValue(*al, mouse.y);
                ImGui::SetTooltip("%s", laneText(*al, pts[i].db).c_str());
                app.endEdit();
                break;
            }
            case DragKind::Marquee: {
                if (!movedEnough && !g_drag.moved) break;
                g_drag.moved = true;
                // Recuadro en coordenadas de pantalla (sigue al contenido si se desplaza la vista).
                const float ax = xOf(g_drag.marqueeSmp0), ay = g_drag.marqueeY0 - (app.scrollY_ - g_drag.scrollY0);
                const float x0 = std::min(ax, mouse.x), x1 = std::max(ax, mouse.x);
                const float y0 = std::min(ay, mouse.y), y1 = std::max(ay, mouse.y);
                std::vector<std::string> ids = g_drag.selBefore;
                for (auto& h : hits)
                    if (h.x1 >= x0 && h.x0 <= x1 && h.y1 >= y0 && h.y0 <= y1 &&
                        std::find(ids.begin(), ids.end(), h.clipId) == ids.end())
                        ids.push_back(h.clipId);
                app.setClipSelection(ids);
                dl->PushClipRect(ImVec2(laneX0, tracksY0), ImVec2(laneX1, tracksY1), true);
                dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), col(kViolet, 0.12f));
                dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), col(kVioletHi, 0.9f));
                dl->PopClipRect();
                break;
            }
            case DragKind::LoopSel: {
                int64_t b = app.snapPosition(int64_t(std::max(0.0, smpAt(mouse.x))));
                if (b != g_drag.loopAnchor && (movedEnough || g_drag.moved)) {
                    if (!g_drag.moved) {
                        app.history_.push(g_drag.before, "Zona de bucle");
                        g_drag.moved = true;
                    }
                    P.loopStart = std::min(b, g_drag.loopAnchor);
                    P.loopEnd = std::max(b, g_drag.loopAnchor);
                    P.loopEnabled = true;
                    app.endEdit();
                }
                break;
            }
            case DragKind::Comp: {
                if (std::fabs(mouse.x - g_drag.mouseX0) > 4 * s) g_drag.moved = true;
                if (g_drag.moved) {
                    const float x0 = std::min(mouse.x, g_drag.mouseX0), x1 = std::max(mouse.x, g_drag.mouseX0);
                    dl->PushClipRect(ImVec2(laneX0, tracksY0), ImVec2(laneX1, tracksY1), true);
                    dl->AddRectFilled(ImVec2(x0, g_drag.marqueeY0), ImVec2(x1, g_drag.scrollY0), col(kCyan, 0.18f));
                    dl->AddRect(ImVec2(x0, g_drag.marqueeY0), ImVec2(x1, g_drag.scrollY0), col(kCyan, 0.9f));
                    dl->PopClipRect();
                }
                break;
            }
            case DragKind::PunchSel: {
                int64_t b = app.snapPosition(int64_t(std::max(0.0, smpAt(mouse.x))));
                if (b != g_drag.loopAnchor) {
                    if (!g_drag.moved) {
                        app.history_.push(g_drag.before, "Región de pinchazo");
                        g_drag.moved = true;
                    }
                    P.punchIn = std::min(b, g_drag.loopAnchor);
                    P.punchOut = std::max(b, g_drag.loopAnchor);
                    P.punchEnabled = true;
                    app.endEdit();
                }
                break;
            }
            case DragKind::StretchL:
            case DragKind::StretchR: {
                if (!movedEnough && !g_drag.moved) break;
                g_drag.moved = true;
                const bool left = g_drag.kind == DragKind::StretchL;
                const int64_t was = left ? g_drag.orig.start : g_drag.orig.end();
                const int64_t now = snapOff ? was + dSmp : app.snapPosition(was + dSmp, false);
                const double span = double(was - g_drag.anchor);
                g_drag.factor = std::fabs(span) < 1 ? 1 : std::max(1e-3, double(now - g_drag.anchor) / span);
                g_drag.shape = clips::stretched(app, g_drag.factor, g_drag.anchor);
                const auto it = g_drag.shape.find(g_drag.clipId);
                const Clip& c = it == g_drag.shape.end() ? g_drag.orig : it->second;
                const double bars = double(c.length) / spBar;
                if (c.midi)
                    ImGui::SetTooltip("%.2f compases  (%.0f %% de lo que duraba)", bars, g_drag.factor * 100);
                else
                    ImGui::SetTooltip("%.2f compases  (velocidad %.1f %%)", bars, 100 / edit::stretchSettings(c).ratio);
                break;
            }
            case DragKind::Repeat: {
                if (!movedEnough && !g_drag.moved) break;
                g_drag.moved = true;
                int64_t end = 0;
                for (const auto& id : g_drag.groupIds)
                    if (const Clip* c = P.findClip(id)) end = std::max(end, c->end());
                const int64_t period = clips::repeatEvery(app);
                g_drag.times = period > 0 ? int(std::clamp<int64_t>((dSmp + period / 2) / period, 0, 128)) : 0;
                dl->PushClipRect(ImVec2(laneX0, tracksY0), ImVec2(laneX1, tracksY1), true);
                for (const HitClip& h : hits) {
                    if (std::find(g_drag.groupIds.begin(), g_drag.groupIds.end(), h.clipId) == g_drag.groupIds.end()) continue;
                    const Clip* c = P.findClip(h.clipId);
                    const Track* t = P.findTrack(h.trackId);
                    for (int k = 1; k <= g_drag.times; ++k) {
                        const float a = xOf(double(c->start + period * k)), b = xOf(double(c->end() + period * k));
                        if (b < laneX0 || a > laneX1) continue;
                        const float r = std::min(6 * s, (b - a) * 0.5f);
                        dl->AddRectFilled(ImVec2(a, h.y0), ImVec2(b, h.y1), col(t->color, 0.22f), r);
                        dl->AddRectFilled(ImVec2(a, h.y0), ImVec2(b, h.y0 + kClipHeader * s), col(t->color, 0.35f), r, ImDrawFlags_RoundCornersTop);
                        dl->AddRect(ImVec2(a, h.y0), ImVec2(b, h.y1), col(t->color, 0.9f), r, 0, 1.4f * s);
                    }
                }
                dl->PopClipRect();
                if (g_drag.times)
                    ImGui::SetTooltip("x%d  (cada %.4g compases)", g_drag.times + 1, double(period) / spBar);
                else
                    ImGui::SetTooltip("Tira hacia la derecha");
                break;
            }
            default: {
                if (!movedEnough && !g_drag.moved) break;
                Track* owner = nullptr;
                Clip* c = P.findClip(g_drag.clipId, &owner);
                if (!c) break;
                auto media = c->midi ? nullptr : app.pool_.get(c->mediaId);
                // Un clip MIDI se puede alargar sin limite (no tiene medio). El de uno estirado puede estar calculandose.
                const int64_t mediaFrames = c->midi                      ? INT64_MAX / 4
                                            : media && media->buffer     ? media->buffer->frames
                                            : !c->stretch.empty() && c->tune.empty() ? edit::stretchedFrames(c->stretch.sourceFrames, c->stretch.ratio)
                                                                         : c->offset + c->length;
                if (g_drag.kind == DragKind::Slip && mediaFrames <= g_drag.orig.length) {
                    ImGui::SetTooltip("Este clip ya usa todo su audio: recórtalo y podrás moverlo por dentro");
                    break;
                }
                if (!g_drag.moved) {
                    const char* lbl = g_drag.copy                      ? "Copiar clip"
                                      : g_drag.kind == DragKind::Move  ? "Mover clip"
                                      : g_drag.kind == DragKind::TrimL ? "Recortar inicio"
                                      : g_drag.kind == DragKind::TrimR ? "Recortar final"
                                      : g_drag.kind == DragKind::Slip  ? "Mover el audio dentro del clip"
                                                                       : "Fundido";
                    app.history_.push(g_drag.before, lbl);
                    g_drag.moved = true;
                    if (g_drag.copy) {
                        // Se arrastran las copias; los originales se quedan en su sitio.
                        std::vector<std::string> copies;
                        std::string grabbed;
                        for (const auto& id : g_drag.groupIds) {
                            Track* t = nullptr;
                            const Clip* o = g_drag.before.findClip(id, &t);
                            if (!o) continue;
                            Clip n = *o;
                            n.id = newId();
                            copies.push_back(n.id);
                            if (id == g_drag.clipId) grabbed = n.id;
                            t->clips.push_back(std::move(n));
                        }
                        g_drag.groupIds = copies;
                        g_drag.clipId = grabbed;
                        app.setClipSelection(copies);
                    }
                }
                // Siempre se parte del estado original del clip.
                Clip saved = g_drag.orig;
                if (g_drag.kind == DragKind::Move) {
                    // Todo el grupo se mueve lo mismo que el clip agarrado (con ajuste a la cuadricula).
                    const int64_t delta = edit::snapMove(saved.start, dSmp, snapOff ? 0 : app.snapGrid(), 8 * s * app.spp_) - saved.start;
                    int trackDelta = 0;
                    if (!hoverTrack.empty()) {
                        for (size_t i = 0; i < P.tracks.size(); ++i)
                            if (P.tracks[i].id == hoverTrack) trackDelta = int(i) - g_drag.origTrackIndex;
                    }
                    P = g_drag.before;
                    edit::moveClips(P, g_drag.groupIds, delta, trackDelta);
                    int ti = edit::trackIndexOfClip(P, g_drag.clipId);
                    if (ti >= 0) app.selectedTrack_ = P.tracks[size_t(ti)].id;
                } else if (g_drag.kind == DragKind::TrimL) {
                    c->start = saved.start;
                    c->offset = saved.offset;
                    c->length = saved.length;
                    c->fadeIn = saved.fadeIn;
                    c->fadeOut = saved.fadeOut;
                    edit::trimClipStart(P, g_drag.clipId, app.snapPosition(saved.start + dSmp), mediaFrames);
                } else if (g_drag.kind == DragKind::TrimR) {
                    c->length = saved.length;
                    c->fadeIn = saved.fadeIn;
                    c->fadeOut = saved.fadeOut;
                    edit::trimClipEnd(P, g_drag.clipId, app.snapPosition(saved.end() + dSmp), mediaFrames);
                } else if (g_drag.kind == DragKind::Slip) {
                    c->offset = std::clamp<int64_t>(saved.offset - dSmp, 0, std::max<int64_t>(0, mediaFrames - saved.length));
                    ImGui::SetTooltip("El audio se mueve %+.3f s dentro del clip", double(saved.offset - c->offset) / sr);
                } else if (g_drag.kind == DragKind::FadeIn) {
                    c->fadeIn = std::clamp<int64_t>(saved.fadeIn + dSmp, 0, c->length - c->fadeOut);
                } else if (g_drag.kind == DragKind::FadeOut) {
                    c->fadeOut = std::clamp<int64_t>(saved.fadeOut - dSmp, 0, c->length - c->fadeIn);
                }
                app.endEdit();
                break;
            }
        }
        if (g_drag.moved && (g_drag.kind == DragKind::Move || g_drag.kind == DragKind::TrimL || g_drag.kind == DragKind::TrimR ||
                             g_drag.kind == DragKind::StretchL || g_drag.kind == DragKind::StretchR || g_drag.kind == DragKind::Repeat)) {
            // Desplazamiento automatico al arrastrar cerca de los bordes.
            const float near = (byFinger ? 34 : 20) * s;
            if (mouse.x > laneX1 - near) app.viewStart_ += 8 * s * app.spp_;
            if (mouse.x < laneX0 + near) app.viewStart_ = std::max(0.0, app.viewStart_ - 8 * s * app.spp_);
            if (byFinger && g_drag.kind == DragKind::Move) app.scrollY_ += mouse.y > tracksY1 - near ? 5 * s : mouse.y < tracksY0 + near * 0.6f ? -5 * s : 0;
        }
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        const bool still = g_drag.held && !g_drag.moved;  // se ha mantenido pulsado y ya esta: el menu de lo que haya debajo
        const int64_t at = int64_t(std::max(0.0, smpAt(g_drag.mouseX0)));
        if (still && g_drag.kind == DragKind::LoopSel) {
            g_at = app.snapPosition(at);
            ImGui::OpenPopup("##reglactx");
        } else if (still && (g_drag.kind == DragKind::Move || g_drag.kind == DragKind::Slip)) {
            ImGui::OpenPopup("##clipctx");
        } else if (still && (g_drag.kind == DragKind::Marquee || g_drag.kind == DragKind::Header)) {
            if (g_drag.kind == DragKind::Marquee) app.seek(app.snapPosition(at));  // «en el cursor» es ahi
            if (P.findTrack(app.selectedTrack_)) ImGui::OpenPopup("##trackctx");
        } else if (g_drag.again && !g_drag.moved && g_drag.kind == DragKind::Move) {
            app.seek(app.snapPosition(at));
        } else if (g_drag.collapseOnRelease && !g_drag.moved) {
            if (g_drag.kind == DragKind::Marquee)
                app.seek(app.snapPosition(int64_t(std::max(0.0, g_drag.marqueeSmp0))));
            else
                app.selectClip(g_drag.clipId, false);
        }
        if (touch && g_drag.kind == DragKind::AutoPoint && g_drag.autoIndex >= 0 && !g_drag.moved) {
            g_point = g_drag.autoIndex;
            ImGui::OpenPopup("##punto");
        }
        if (still && g_drag.kind == DragKind::AutoPoint) {
            ImGui::OpenPopup("##autoctx");
        } else if (g_drag.kind == DragKind::AutoPoint && g_drag.autoIndex == -2 && !g_drag.moved) {
            // Clic sin arrastrar: punto nuevo donde se pulso.
            Track* to = P.findTrack(g_drag.trackId);
            const AutoLane* al = nullptr;
            for (const AutoLane& l : autoLanes)
                if (to && l.trackId == to->id) al = &l;
            if (to && al) {
                app.beginEdit("Punto de automatización");
                edit::setLanePoint(*to, al->ti.target, app.snapPosition(int64_t(std::max(0.0, smpAt(g_drag.mouseX0)))),
                                   laneValue(*al, g_drag.mouseY0));
                app.endEdit();
            }
        }
        if (g_drag.kind == DragKind::Comp) {
            int64_t from = 0, to = 0;
            if (g_drag.moved) {
                const double a = std::max(0.0, smpAt(g_drag.mouseX0)), b = std::max(0.0, smpAt(mouse.x));
                from = app.snapPosition(int64_t(std::min(a, b)));
                to = app.snapPosition(int64_t(std::max(a, b)));
                if (to <= from) {
                    from = int64_t(std::min(a, b));
                    to = int64_t(std::max(a, b));
                }
            } else if (const Track* tt = P.findTrack(g_drag.trackId)) {
                for (const Clip& c : tt->clips)
                    if (!c.takeGroup.empty() && c.takeNo == g_drag.takeNo && c.start <= at && at < c.end()) {
                        from = c.start;
                        to = c.end();
                    }
            }
            if (to > from) {
                app.beginEdit("Comping: toma " + std::to_string(g_drag.takeNo));
                auto chosen = edit::compRange(P, g_drag.trackId, g_drag.takeNo, from, to, P.sampleRate / 100);
                if (!chosen.empty()) {
                    app.selectedClip_ = chosen.front();
                    app.multiSel_.clear();
                }
                app.endEdit();
                if (chosen.empty()) app.toast("La toma " + std::to_string(g_drag.takeNo) + " no tiene audio en ese tramo", kText2, 3);
            }
        }
        if (g_drag.moved && (g_drag.kind == DragKind::StretchL || g_drag.kind == DragKind::StretchR)) {
            const double factor = g_drag.factor;
            const int64_t anchor = g_drag.anchor;
            g_drag.shape.clear();
            if (std::fabs(factor - 1) > 1e-6) clips::resize(app, factor, anchor);
        }
        if (g_drag.moved && g_drag.kind == DragKind::Repeat && g_drag.times > 0) clips::repeat(app, g_drag.times);
        if (g_drag.kind == DragKind::Move && g_drag.moved) {
            // Reordenar los clips de la pista destino.
            for (auto& t : P.tracks)
                std::stable_sort(t.clips.begin(), t.clips.end(),
                                 [](const Clip& a, const Clip& b) { return a.start < b.start; });
        }
        g_drag = DragState();
    }

    // Menus contextuales.
    if (canvasHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && autoLane) {
        Track* at = P.findTrack(autoLane->trackId);
        if (at && autoHoverPt >= 0) {
            app.beginEdit("Borrar punto de automatización");
            edit::removeLanePoint(*at, autoLane->ti.target, autoHoverPt);
            app.endEdit();
        } else if (at) {
            app.selectedTrack_ = at->id;
            ImGui::OpenPopup("##autoctx");
        }
    } else if (canvasHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        if (hc) {
            if (!app.isClipSelected(hc->clipId)) app.selectClip(hc->clipId, false);
            app.selectedClip_ = hc->clipId;
            app.selectedTrack_ = hc->trackId;
            ImGui::OpenPopup("##clipctx");
        } else if (!hoverTrack.empty()) {
            app.selectedTrack_ = hoverTrack;
            app.selectedClip_.clear();
            ImGui::OpenPopup("##trackctx");
        }
    }
    // Los pide la tira de abajo del telefono.
    if (const phone::Menu m = std::exchange(phone::state().menu, phone::Menu::None); m == phone::Menu::Clip) ImGui::OpenPopup("##clipctx");
    else if (m == phone::Menu::Track) ImGui::OpenPopup("##trackctx");
    else if (m == phone::Menu::Lane) ImGui::OpenPopup("##autoctx");
    if (ImGui::BeginPopup("##reglactx")) {
        ImGui::TextDisabled("Compás %s", app.formatBarsBeats(g_at).c_str());
        const auto loop = [&](int bars) {
            app.beginEdit("Zona de bucle");
            P.loopStart = g_at, P.loopEnd = g_at + std::llround(bars * spBar), P.loopEnabled = true;
            app.endEdit();
        };
        if (ImGui::MenuItem("Repetir 4 compases desde aquí")) loop(4);
        if (ImGui::MenuItem("Repetir 8 compases desde aquí")) loop(8);
        if (ImGui::MenuItem("Grabar solo dentro del bucle (pinchazo)", nullptr, P.punchEnabled, P.loopEnd > P.loopStart && !app.rec_.active)) {
            if (P.punchEnabled) app.setPunchRange(P.punchIn, P.punchOut, false);
            else app.setPunchRange(P.loopStart, P.loopEnd, true);
        }
        if (ImGui::MenuItem("Empezar una parte aquí...")) sections::ask(app, g_at);
        if (ImGui::MenuItem("Insertar 4 compases vacíos")) {
            app.beginEdit("Insertar 4 compases");
            edit::insertTime(P, g_at, std::llround(4 * spBar));
            app.endEdit();
        }
        ImGui::TextDisabled("Para marcar otro trozo: mantén pulsado aquí y desliza.");
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("##punto")) {
        Track* t = P.findTrack(app.selectedTrack_);
        AutoTargetInfo ti;
        std::vector<AutoPoint>* pts = nullptr;
        if (t && (automationTargetInfo(*t, app.autoTargetOf(t->id), ti) || automationTargetInfo(*t, "", ti))) pts = automationPoints(*t, ti.target, false);
        if (!pts || g_point < 0 || g_point >= int(pts->size())) {
            ImGui::CloseCurrentPopup();
        } else {
            const float was = (*pts)[size_t(g_point)].db;
            AutoLane al{t->id, 0, 1, ti};
            ImGui::TextUnformatted(laneText(al, was).c_str());
            float v = autoNormOf(ti, was) * 100;
            ImGui::SetNextItemWidth(-1);
            const bool changed = ui::sliderFloat("##valor", &v, 0, 100, "");
            if (ImGui::IsItemActivated()) app.beginEdit("Mover punto de automatización");
            if (changed) (*pts)[size_t(g_point)].db = autoValueOfNorm(ti, v / 100), app.endEdit();
            if (ImGui::MenuItem("Borrar este punto")) {
                app.beginEdit("Borrar punto de automatización");
                edit::removeLanePoint(*t, ti.target, g_point);
                app.endEdit();
            }
        }
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("##autoctx")) {
        Track* at = P.findTrack(app.selectedTrack_);
        if (at) {
            AutoTargetInfo cur;
            if (!automationTargetInfo(*at, app.autoTargetOf(at->id), cur)) automationTargetInfo(*at, "", cur);
            ImGui::TextDisabled("%s de %s", cur.label.c_str(), at->name.c_str());
            ImGui::Separator();
            ImGui::TextDisabled(touch ? "Toca para poner puntos y arrástralos. Tócalos para verlos o borrarlos." : "Clic: añadir o arrastrar puntos. Doble clic o clic derecho: borrar.");
            if (app.beginSubmenu("Parámetro")) {
                // Con punto: ya tiene automatizacion.
                for (const AutoTargetInfo& ti : automationTargets(*at)) {
                    const auto* pts = automationPoints(*at, ti.target);
                    const bool has = pts && !pts->empty();
                    if (ImGui::MenuItem((ti.label + (has ? "  *" : "")).c_str(), nullptr, ti.target == cur.target))
                        app.autoTarget_[at->id] = ti.target;
                }
                app.endSubmenu();
            }
            const auto* cp = automationPoints(*at, cur.target);
            if (ImGui::MenuItem(("Borrar la automatización de " + cur.label).c_str(), nullptr, false, cp && !cp->empty())) {
                app.beginEdit("Borrar automatización");
                edit::clearLane(*at, cur.target);
                app.endEdit();
            }
            if (ImGui::MenuItem("Ocultar automatización")) app.autoLanes_.erase(at->id);
        }
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("##clipctx")) {
        clipMenu(app);
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("##trackctx")) {
        Track* t = P.findTrack(app.selectedTrack_);
        if (t) {
            ImGui::TextDisabled("%s", t->name.c_str());
            ImGui::Separator();
            if (ImGui::MenuItem("Renombrar...")) {
                g_renameTrack = t->id;
                std::snprintf(g_renameBuf, sizeof g_renameBuf, "%s", t->name.c_str());
                ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
                ImGui::OpenPopup("##rename");
                goto afterTrackCtx;
            }
            if (ImGui::MenuItem("Pegar aquí en el cursor", ui::keys("Ctrl+V"), false, app.hasClipboard())) app.pasteClipboard();
            if (ImGui::MenuItem("Seleccionar todos los clips", ui::keys("Ctrl+A"))) app.selectAllClips();
            if (ImGui::MenuItem("Duplicar pista")) {
                app.selectedClip_.clear();
                app.duplicateSelection();
            }
            if (ImGui::MenuItem("Subir")) {
                app.beginEdit("Mover pista");
                auto it = std::find_if(P.tracks.begin(), P.tracks.end(), [&](const Track& x) { return x.id == t->id; });
                edit::moveTrack(P, t->id, int(it - P.tracks.begin()) - 1);
                app.endEdit();
            }
            if (ImGui::MenuItem("Bajar")) {
                app.beginEdit("Mover pista");
                auto it = std::find_if(P.tracks.begin(), P.tracks.end(), [&](const Track& x) { return x.id == t->id; });
                edit::moveTrack(P, t->id, int(it - P.tracks.begin()) + 1);
                app.endEdit();
            }
            if (t->isInstrument()) {
                if (ImGui::MenuItem("Nuevo clip MIDI en el cursor")) app.newMidiClip(t->id, app.engine_.position());
                if (t->instrument.type == InstrumentType::Sampler && ImGui::MenuItem("Cargar muestra del Sampler..."))
                    app.loadSamplerSample(t->id);
                if (ImGui::MenuItem("Exportar sus notas como .mid...")) app.exportMidi("", t->id);
            } else if (app.beginSubmenu("Tipo de pista")) {
                for (int r = 0; r < int(TrackRole::Count); ++r)
                    if (ImGui::MenuItem(trackRoleName(TrackRole(r)), nullptr, t->role == TrackRole(r))) {
                        app.beginEdit("Tipo de pista");
                        t->role = TrackRole(r);
                        t->color = trackRoleColor(t->role);
                        app.endEdit();
                    }
                app.endSubmenu();
            }
            if (!t->isInstrument() && ImGui::MenuItem("Importar audio en esta pista...")) {
                std::string tid = t->id;
                app.selectedTrack_ = tid;
                ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
                app.requestImportDialog(app.selectedTrack_);
                goto afterTrackCtx;
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Eliminar pista")) {
                app.selectedClip_.clear();
                app.deleteSelection();
            }
        }
        ImGui::EndPopup();
    }
afterTrackCtx:
    // El nombre escrito vale con Intro, con el «Listo» del teclado del móvil y tocando fuera; con Escape, no.
    static bool renaming = false;
    const bool wasRenaming = std::exchange(renaming, ImGui::BeginPopup("##rename"));
    bool named = wasRenaming && !renaming;
    if (renaming) {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        if (touch) ImGui::SetNextItemWidth(-1);
        named = ImGui::InputText("##rn", g_renameBuf, sizeof g_renameBuf, ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) g_renameTrack.clear();
        else named |= ImGui::IsItemDeactivatedAfterEdit();
        if (touch) named |= primaryButton("Ponerle ese nombre", ImVec2(-1, 0));
        if (named) ImGui::CloseCurrentPopup(), renaming = false;
        ImGui::EndPopup();
    }
    if (named)
        if (Track* t = P.findTrack(g_renameTrack); t && g_renameBuf[0] && t->name != g_renameBuf) {
            app.beginEdit("Renombrar pista");
            t->name = g_renameBuf;
            app.endEdit();
        }

    // Arrastrar desde el Navegador.
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy(ImVec2(1, 1));
    if (ImGui::BeginDragDropTargetCustom(ImRect(origin, ImVec2(laneX1, origin.y + avail.y)), ImGui::GetID("##pldrop"))) {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("SURGE_FILE")) {
            std::string path(static_cast<const char*>(pl->Data), size_t(pl->DataSize));
            int64_t at = app.snapPosition(int64_t(std::max(0.0, smpAt(std::max(mouse.x, laneX0)))));
            app.importFiles({path}, hoverTrack, at, true);
        }
        ImGui::EndDragDropTarget();
    }
    if (touch && !ph) app.phoneStrip({origin.x, origin.y + avail.y, laneX1, origin.y + avail.y});
    ImGui::End();
}

}  // namespace surge
