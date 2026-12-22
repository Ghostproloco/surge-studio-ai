// Playlist: linea temporal multipista con formas de onda reales.
#include <algorithm>
#include <cmath>
#include <cstring>

#include "imgui_internal.h"
#include "engine/timeline/midi_edit.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/theme/theme.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;

namespace {

enum class DragKind { None, Move, TrimL, TrimR, FadeIn, FadeOut, Scrub, LoopSel, PunchSel, HScroll, Marquee, AutoPoint, Comp };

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
};

DragState g_drag;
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

static void drawWaveform(ImDrawList* dl, const MediaItem& m, const Clip& c, float x0, float y0, float x1, float y1,
                         float clipLeft, double spp, double viewStart, float laneX0, float visL, float visR,
                         unsigned color) {
    if (!m.peaks || !m.buffer) return;
    const int nch = m.buffer->numChannels();
    const float gain = std::pow(10.0f, c.gainDb / 20.0f);
    const float chH = (y1 - y0) / float(nch);
    const ImU32 wcol = col(color, 0.92f);
    const ImU32 ccol = col(kRed, 0.95f);
    const float px0 = std::max(std::floor(x0), visL), px1 = std::min(std::ceil(x1), visR);
    for (int ch = 0; ch < nch; ++ch) {
        const float mid = y0 + chH * (ch + 0.5f);
        const float amp = chH * 0.47f;
        dl->AddLine(ImVec2(px0, mid), ImVec2(px1, mid), col(color, 0.25f));
        for (float px = px0; px < px1; px += 1.0f) {
            const double t0 = viewStart + double(px - laneX0) * spp;
            const double t1 = t0 + spp;
            const int64_t rel0 = int64_t(std::floor(t0)) - c.start, rel1 = int64_t(std::ceil(t1)) - c.start;
            if (rel1 <= 0 || rel0 >= c.length) continue;
            const int64_t s0 = c.offset + std::max<int64_t>(0, rel0);
            const int64_t s1 = c.offset + std::min<int64_t>(c.length, std::max(rel1, rel0 + 1));
            float mn, mx;
            m.peaks->range(ch, s0, s1, mn, mx);
            const float env = gain * fadeEnv(c, std::clamp<int64_t>((rel0 + rel1) / 2, 0, c.length - 1));
            const bool clipped = std::max(std::fabs(mn), std::fabs(mx)) * gain >= 0.999f;
            float ya = mid - std::clamp(mx * env, -1.0f, 1.0f) * amp;
            float yb = mid - std::clamp(mn * env, -1.0f, 1.0f) * amp;
            if (yb - ya < 1.0f) yb = ya + 1.0f;
            dl->AddLine(ImVec2(px + 0.5f, ya), ImVec2(px + 0.5f, yb), clipped ? ccol : wcol);
        }
    }
    (void)clipLeft;
}

void drawPlaylist(App& app) {
    const float s = app.uiScale();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    bool open = ImGui::Begin("Playlist###playlist", &app.showPlaylist_, ImGuiWindowFlags_NoScrollbar |
                                                                            ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    if (!open) {
        ImGui::End();
        return;
    }
    Project& P = app.project_;
    const double sr = P.sampleRate;

    // ---- Barra de herramientas ----
    // En una ventana acoplada el contenido empieza bajo la pestana.
    const ImVec2 base = ImGui::GetCursorPos();
    ImGui::SetCursorPos(ImVec2(base.x + 8 * s, base.y + 6 * s));
    const float tb = ImGui::GetFrameHeight();
    if (iconButton("addtrack", Icon::Plus, tb, false, false, "Nueva pista de audio")) app.addTrack(TrackRole::Other);
    ImGui::SameLine();
    if (iconButton("addvocal", Icon::Mic, tb, false, false, "Nueva pista vocal")) app.addTrack(TrackRole::LeadVocal, "Voz principal");
    ImGui::SameLine();
    if (iconButton("addinst", Icon::Keys, tb, false, false, "Nueva pista de instrumento (SURGE Synth)"))
        app.addInstrumentTrack(InstrumentType::Synth);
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
                   "Eliminar seleccion (Supr) - reversible"))
        app.deleteSelection();
    ImGui::SameLine();
    ImGui::TextDisabled("  |  ");
    ImGui::SameLine();
    if (ImGui::Button("-", ImVec2(tb, tb))) app.spp_ = std::min(app.spp_ * 1.5, sr * 4);
    ImGui::SetItemTooltip("Alejar (Ctrl + rueda)");
    ImGui::SameLine();
    if (ImGui::Button("+", ImVec2(tb, tb))) app.spp_ = std::max(app.spp_ / 1.5, 0.05);
    ImGui::SetItemTooltip("Acercar (Ctrl + rueda). Se puede llegar a ver muestras individuales.");
    ImGui::SameLine();
    if (ImGui::Button("Ajustar", ImVec2(0, tb))) {
        int64_t end = std::max<int64_t>(P.contentEnd(), int64_t(sr) * 10);
        app.spp_ = std::max(1.0, double(end) / std::max(200.0f, ImGui::GetWindowWidth() - 230 * s) * 1.05);
        app.viewStart_ = 0;
    }
    ImGui::SetItemTooltip("Ver todo el proyecto (F)");
    ImGui::SameLine();
    ImGui::Checkbox("Seguir", &app.followPlayhead_);
    ImGui::SameLine();
    ImGui::TextDisabled("  %.1f muestras/px", app.spp_);

    // ---- Lienzo ----
    ImGui::SetCursorPos(ImVec2(base.x, base.y + 6 * s + tb + 6 * s));
    ImVec2 origin = ImGui::GetCursorScreenPos();
    ImVec2 avail = ImGui::GetContentRegionAvail();
    if (avail.x < 50 || avail.y < 50) {
        ImGui::End();
        return;
    }
    const float headerW = std::min(210 * s, std::max(120 * s, avail.x * 0.3f)), rulerH = 30 * s, hbarH = 30 * s;  // abajo: vista general (minimapa)
    const float laneX0 = origin.x + headerW, laneX1 = origin.x + avail.x;
    const float laneW = laneX1 - laneX0;
    const float tracksY0 = origin.y + rulerH, tracksY1 = origin.y + avail.y - hbarH;
    ImGui::SetNextItemAllowOverlap();  // los botones M/S dibujados encima tienen prioridad
    ImGui::InvisibleButton("##canvas", avail, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool canvasHovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;

    auto xOf = [&](double smp) { return float(laneX0 + (smp - app.viewStart_) / app.spp_); };
    auto smpAt = [&](float x) { return app.viewStart_ + double(x - laneX0) * app.spp_; };

    // Seguimiento del cursor de reproduccion.
    const int64_t playPos = app.engine_.position();
    if (app.followPlayhead_ && app.engine_.isPlaying() && g_drag.kind == DragKind::None) {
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
    // Pellizco: zoom alrededor del centro de los dos dedos.
    if (app.pinchZoom_ != 1.0f) {
        if (app.pinchX_ >= laneX0 && app.pinchX_ <= laneX1 && app.pinchY_ >= origin.y && app.pinchY_ <= origin.y + avail.y) {
            const float ax = std::max(app.pinchX_, laneX0);
            double anchor = smpAt(ax);
            app.spp_ = std::clamp(app.spp_ / double(app.pinchZoom_), 0.05, sr * 4);
            app.viewStart_ = anchor - double(ax - laneX0) * app.spp_;
        }
        app.pinchZoom_ = 1.0f;
    }
    if (canvasHovered && io.MouseWheelH != 0.0f) app.viewStart_ -= double(io.MouseWheelH) * 80.0 * s * app.spp_;
    app.viewStart_ = std::max(0.0, app.viewStart_);

    float totalH = 0;
    const float takeLaneH = 26 * s;
    for (auto& t : P.tracks) {
        totalH += t.height * s;
        if (app.takeLanes_.count(t.id)) totalH += float(edit::trackTakeNumbers(t).size()) * takeLaneH;
    }
    app.scrollY_ = std::clamp(app.scrollY_, 0.0f, std::max(0.0f, totalH - (tracksY1 - tracksY0) + 40 * s));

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
    struct HitClip {
        std::string clipId, trackId;
        float x0, x1, y0, y1;
    };
    std::vector<HitClip> hits;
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
        const float h = t.height * s;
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
                    if (auto media = app.pool_.get(c.mediaId); media && !c.midi)
                        drawWaveform(dl, *media, c, cx0, cy0, cx1, cy1, cx0, app.spp_, app.viewStart_, laneX0, laneX0,
                                     laneX1, c.muted ? kTextOff : mix(t.color, 0xFFFFFF, 0.45f));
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
        const bool narrowHeader = laneX0 - origin.x < 190 * s;
        ImGui::PushFont(fonts().semibold);
        // El nombre no se monta sobre los botones A / M / S.
        dl->PushClipRect(ImVec2(origin.x, ry0), ImVec2(narrowHeader ? laneX0 - 4 * s : laneX0 - 114 * s, ry1), true);
        dl->AddText(ImVec2(origin.x + 12 * s, ry0 + 7 * s), col(t.mute ? kTextOff : kText), t.name.c_str());
        dl->PopClipRect();
        ImGui::PopFont();
        if (!narrowHeader)
            dl->AddText(ImVec2(origin.x + 12 * s, ry0 + 8 * s + ImGui::GetTextLineHeight()), col(kText2),
                        trackRoleName(t.role));
        dl->PopClipRect();
        // Botones M / S sobre la cabecera.
        const ImVec2 bsz(22 * s, 18 * s);
        ImVec2 bp = narrowHeader ? ImVec2(origin.x + 12 * s, ry0 + 12 * s + ImGui::GetTextLineHeight())
                                 : ImVec2(laneX0 - 4 * bsz.x - 22 * s, ry0 + 7 * s);
        if (bp.y >= tracksY0 && bp.y + bsz.y <= tracksY1 && bp.y + bsz.y <= ry1 - 10 * s) {
            ImGui::SetCursorScreenPos(bp);
            ImGui::PushID(t.id.c_str());
            const bool autoOn = app.autoLanes_.count(t.id) > 0;
            if (chipButton("A", autoOn || !t.volumeAuto.empty() || !t.paramAuto.empty(), autoOn ? kCyan : kTextOff, bsz,
                           "Automatizacion de volumen: mostrar/ocultar y editar")) {
                if (autoOn)
                    app.autoLanes_.erase(t.id);
                else
                    app.autoLanes_.insert(t.id);
            }
            ImGui::SameLine(0, 4 * s);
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
            ImGui::SameLine(0, 4 * s);
            if (chipButton("R", t.armed, kRed, bsz, "Armar para grabar (puedes armar varias: cada una graba su entrada)"))
                app.armTrack(t.id, !t.armed);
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
        // Los clips silenciados (tomas alternativas) debajo: el que suena queda encima y es el que se toca.
        std::vector<const Clip*> order;
        order.reserve(t.clips.size());
        for (const Clip& c : t.clips) order.push_back(&c);
        std::stable_partition(order.begin(), order.end(), [](const Clip* c) { return c->muted; });
        for (const Clip* cp : order) {
            const Clip& c = *cp;
            float cx0 = xOf(double(c.start)), cx1 = xOf(double(c.end()));
            if (cx1 < laneX0 || cx0 > laneX1) continue;
            cx1 = std::max(cx1, cx0 + 2.0f);
            const float cy0 = ry0 + 2 * s, cy1 = ry1 - 3 * s;
            hits.push_back({c.id, t.id, cx0, cx1, cy0, cy1});
            const bool csel = app.isClipSelected(c.id);
            auto media = c.midi ? nullptr : app.pool_.get(c.mediaId);
            const bool missing = !c.midi && (!media || media->missing);
            const bool loading = media && !media->missing && !media->buffer;
            unsigned base = missing ? kRed : t.color;
            unsigned bg = mix(kBg2, base, c.muted ? 0.08f : 0.20f);
            dl->AddRectFilled(ImVec2(cx0, cy0), ImVec2(cx1, cy1), col(bg), 3.0f);
            const float hh = 15 * s;
            dl->AddRectFilled(ImVec2(cx0, cy0), ImVec2(cx1, cy0 + hh), col(mix(kPanelHi, base, c.muted ? 0.2f : 0.55f)),
                              3.0f, ImDrawFlags_RoundCornersTop);
            dl->PushClipRect(ImVec2(std::max(cx0, laneX0), cy0), ImVec2(std::min(cx1, laneX1), cy1), true);
            std::string label = c.name;
            if (c.gainDb != 0) label += "  " + formatDb(c.gainDb) + " dB";
            if (c.muted) label += c.takeGroup.empty() ? "  (silenciado)" : "  (toma alternativa)";
            else if (!c.takeGroup.empty() && edit::takeAlternatives(P, c.id).size() > 1) label += "  [tomas]";
            dl->AddText(ImVec2(std::max(cx0, laneX0) + 5 * s, cy0 + 1 * s), col(kText, c.muted ? 0.5f : 0.95f),
                        label.c_str());
            if (c.midi) {
                // Vista de las notas: el rango de alturas del clip ocupa el alto disponible.
                const auto notes = midi::audibleNotes(c);
                if (notes.empty()) {
                    dl->AddText(ImVec2(std::max(cx0, laneX0) + 5 * s, cy0 + hh + 4 * s), col(kText2),
                                "Clip MIDI vacio: doble clic para abrir el piano roll");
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
                    const unsigned nc = c.muted ? kTextOff : mix(base, 0xFFFFFF, 0.35f);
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
                drawWaveform(dl, *media, c, cx0, cy0 + hh + 1, cx1, cy1 - 1, cx0, app.spp_, app.viewStart_, laneX0,
                             laneX0, laneX1, c.muted ? kTextOff : mix(base, 0xFFFFFF, 0.25f));
            }
            // Curvas de fundido.
            if (c.fadeIn > 0) {
                float fx = xOf(double(c.start + c.fadeIn));
                dl->AddLine(ImVec2(cx0, cy1), ImVec2(fx, cy0 + hh), col(kText, 0.7f), 1.2f);
            }
            if (c.fadeOut > 0) {
                float fx = xOf(double(c.end() - c.fadeOut));
                dl->AddLine(ImVec2(fx, cy0 + hh), ImVec2(cx1, cy1), col(kText, 0.7f), 1.2f);
            }
            dl->PopClipRect();
            if (c.midi) {  // sin fundidos
                dl->AddRect(ImVec2(cx0, cy0), ImVec2(cx1, cy1),
                            col(csel ? kText : mix(base, kBg, 0.2f), csel ? 1.0f : 0.8f), 3.0f, 0, csel ? 2.0f : 1.0f);
                continue;
            }
            // Asas de fundido.
            const float hs = 4 * s;
            float fiX = xOf(double(c.start + c.fadeIn)), foX = xOf(double(c.end() - c.fadeOut));
            dl->AddRectFilled(ImVec2(fiX - hs + (c.fadeIn ? 0 : hs), cy0 + 2 * s),
                              ImVec2(fiX + hs + (c.fadeIn ? 0 : hs), cy0 + 2 * s + 2 * hs), col(kText, 0.8f), 1.0f);
            dl->AddRectFilled(ImVec2(foX - hs - (c.fadeOut ? 0 : hs), cy0 + 2 * s),
                              ImVec2(foX + hs - (c.fadeOut ? 0 : hs), cy0 + 2 * s + 2 * hs), col(kText, 0.8f), 1.0f);
            dl->AddRect(ImVec2(cx0, cy0), ImVec2(cx1, cy1), col(csel ? kText : mix(base, kBg, 0.2f), csel ? 1.0f : 0.8f),
                        3.0f, 0, csel ? 2.0f : 1.0f);
        }
        // Grabacion en curso: zona roja desde el inicio de la toma hasta el cursor.
        if (app.isRecordingTrack(t.id)) {
            const int64_t rs = app.engine_.recordStartPosition();
            const int64_t cur = app.engine_.position();
            if (rs >= 0) {
                int64_t from = (app.rec_.loop && cur < rs) ? app.rec_.loopStart : rs;
                if (app.rec_.punch) from = std::max(from, app.rec_.punchIn);
                const int64_t to = app.rec_.punch ? std::min(cur, app.rec_.punchOut) : cur;
                const float rx0 = std::max(laneX0, xOf(double(from))), rx1 = std::min(laneX1, xOf(double(to)));
                if (rx1 > rx0) {
                    dl->AddRectFilled(ImVec2(rx0, ry0 + 2 * s), ImVec2(rx1, ry1 - 3 * s), col(kRed, 0.22f), 3.0f);
                    dl->AddRect(ImVec2(rx0, ry0 + 2 * s), ImVec2(rx1, ry1 - 3 * s), col(kRed, 0.8f), 3.0f);
                    dl->AddText(ImVec2(rx0 + 5 * s, ry0 + 3 * s), col(kText), "Grabando...");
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
                            (ti.label + ": toca o haz clic para anadir puntos (parametro: Inspector)").c_str());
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
                    dl->AddCircleFilled(ImVec2(x, yOf(a.db)), 4.5f * s, col(ac));
                    dl->AddCircle(ImVec2(x, yOf(a.db)), 4.5f * s, col(kBg), 0, 1.5f);
                }
                dl->AddText(ImVec2(laneX0 + 8 * s, ay1 - ImGui::GetTextLineHeight()), col(kText2),
                            (ti.label + " (automatizacion)").c_str());
            }
        }
        dl->PopClipRect();
        if (canvasHovered && mouse.y >= ry0 && mouse.y < ry1 && mouse.y >= tracksY0) hoverTrack = t.id;
    }

    // Estado vacio.
    if (P.tracks.empty()) {
        const char* msg = "Arrastra aqui archivos de audio o pulsa Importar";
        ImVec2 ts = ImGui::CalcTextSize(msg);
        dl->AddText(ImVec2(laneX0 + (laneW - ts.x) / 2, tracksY0 + 80 * s), col(kText2), msg);
    }

    // ---- Regla ----
    dl->AddRectFilled(ImVec2(origin.x, origin.y), ImVec2(laneX1, origin.y + rulerH), col(kPanel));
    dl->AddLine(ImVec2(origin.x, origin.y + rulerH - 1), ImVec2(laneX1, origin.y + rulerH - 1), col(kBorder));
    dl->PushClipRect(ImVec2(laneX0, origin.y), ImVec2(laneX1, origin.y + rulerH), true);
    if (P.loopEnd > P.loopStart) {
        float a = xOf(double(P.loopStart)), b = xOf(double(P.loopEnd));
        dl->AddRectFilled(ImVec2(a, origin.y + rulerH - 7 * s), ImVec2(b, origin.y + rulerH - 1),
                          col(kCyan, P.loopEnabled ? 0.8f : 0.3f), 2.0f);
    }
    if (P.punchOut > P.punchIn) {
        float a = xOf(double(P.punchIn)), b = xOf(double(P.punchOut));
        dl->AddRectFilled(ImVec2(a, origin.y + 1), ImVec2(b, origin.y + 6 * s), col(kRed, P.punchEnabled ? 0.85f : 0.3f),
                          2.0f);
    }
    {
        int64_t firstBar = int64_t(std::floor(app.viewStart_ / spBar));
        firstBar -= firstBar % barStep;
        ImGui::PushFont(fonts().mono);
        for (int64_t b = std::max<int64_t>(0, firstBar);; b += barStep) {
            float x = xOf(double(b) * spBar);
            if (x > laneX1) break;
            dl->AddLine(ImVec2(x, origin.y + rulerH * 0.45f), ImVec2(x, origin.y + rulerH - 1), col(kText2));
            char lbl[24];
            std::snprintf(lbl, sizeof lbl, "%lld", (long long)(b + 1));
            dl->AddText(ImVec2(x + 3 * s, origin.y + 2 * s), col(kText2), lbl);
        }
        ImGui::PopFont();
    }
    for (auto& mk : P.markers) {
        float x = xOf(double(mk.position));
        dl->AddTriangleFilled(ImVec2(x, origin.y + rulerH - 2), ImVec2(x, origin.y + 6 * s),
                              ImVec2(x + 8 * s, origin.y + 6 * s), col(kYellow));
        dl->AddText(ImVec2(x + 10 * s, origin.y + 12 * s), col(kYellow), mk.name.c_str());
    }
    dl->PopClipRect();
    // Cabecera de la regla: tiempo bajo el raton.
    dl->AddRectFilled(origin, ImVec2(laneX0, origin.y + rulerH), col(kPanel));
    if (canvasHovered && mouse.x > laneX0) {
        int64_t ms = std::max<int64_t>(0, int64_t(smpAt(mouse.x)));
        std::string tt = formatTime(double(ms) / sr) + "   " + app.formatBarsBeats(ms);
        ImGui::PushFont(fonts().mono);
        dl->AddText(ImVec2(origin.x + 10 * s, origin.y + 7 * s), col(kText2), tt.c_str());
        ImGui::PopFont();
    }

    // ---- Cursor de reproduccion ----
    {
        float px = xOf(double(playPos));
        if (px >= laneX0 && px <= laneX1) {
            dl->AddLine(ImVec2(px, origin.y), ImVec2(px, tracksY1), col(app.engine_.isPlaying() ? kGreen : kText), 1.5f);
            dl->AddTriangleFilled(ImVec2(px - 6 * s, origin.y), ImVec2(px + 6 * s, origin.y), ImVec2(px, origin.y + 9 * s),
                                  col(app.engine_.isPlaying() ? kGreen : kText));
        }
    }

    // ---- Barra de desplazamiento horizontal ----
    const double total = std::max<double>(double(P.contentEnd()) * 1.15, app.viewStart_ + laneW * app.spp_) + sr * 5;
    // Vista general (1.4): toda la cancion con los clips de cada pista, marcadores, bucle y cabezal; el
    // rectangulo es lo que se ve arriba. Arrastrar = desplazar; clic fuera del rectangulo = saltar ahi.
    const float sbY = tracksY1 + 2 * s;
    const float sbY1 = sbY + hbarH - 4 * s;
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
        for (const auto& mk : P.markers) {
            const float x = ovX(double(mk.position));
            dl->AddLine(ImVec2(x, sbY), ImVec2(x, sbY1), col(kYellow, 0.8f));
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
    dl->AddText(ImVec2(origin.x + 8 * s, sbY + (hbarH - 4 * s - ImGui::GetTextLineHeight()) / 2), col(kText2),
                "Vista general");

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
            float bestD = 9 * s;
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
        if (g_drag.kind == DragKind::None) {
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
    const HitClip* hc = (!autoLane && canvasHovered && mouse.x >= laneX0 && mouse.y >= tracksY0 && mouse.y < tracksY1)
                            ? clipUnderMouse()
                            : nullptr;
    const float edge = 6 * s;
    DragKind hoverKind = DragKind::None;
    if (hc) {
        const Clip* c = P.findClip(hc->clipId);
        float fiX = xOf(double(c->start + c->fadeIn)), foX = xOf(double(c->end() - c->fadeOut));
        bool inHeader = !c->midi && mouse.y < hc->y0 + 15 * s;
        if (inHeader && std::fabs(mouse.x - (c->fadeIn ? fiX : fiX + 4 * s)) < 7 * s)
            hoverKind = DragKind::FadeIn;
        else if (inHeader && std::fabs(mouse.x - (c->fadeOut ? foX : foX - 4 * s)) < 7 * s)
            hoverKind = DragKind::FadeOut;
        else if (mouse.x - hc->x0 < edge)
            hoverKind = DragKind::TrimL;
        else if (hc->x1 - mouse.x < edge)
            hoverKind = DragKind::TrimR;
        else
            hoverKind = DragKind::Move;
    }
    DragKind cursorKind = g_drag.kind != DragKind::None ? g_drag.kind : hoverKind;
    if (cursorKind == DragKind::TrimL || cursorKind == DragKind::TrimR || cursorKind == DragKind::FadeIn ||
        cursorKind == DragKind::FadeOut)
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    else if (cursorKind == DragKind::Move && g_drag.kind == DragKind::Move)
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);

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
        if (sbHover) {
            g_drag.kind = DragKind::HScroll;
            g_drag.viewStart0 = app.viewStart_;
            if (mouse.x < thumb0 || mouse.x > thumb1) {
                app.viewStart_ = std::max(0.0, double(mouse.x - laneX0) / laneW * total - laneW * app.spp_ / 2);
                g_drag.viewStart0 = app.viewStart_;
            }
        } else if (mouse.y < origin.y + rulerH && mouse.x >= laneX0) {
            if (io.KeyShift) {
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
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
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
                    app.beginEdit("Borrar punto de automatizacion");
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
            const bool additive = io.KeyCtrl || io.KeyShift;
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

    if (g_drag.kind != DragKind::None && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const float dx = mouse.x - g_drag.mouseX0;
        const int64_t dSmp = int64_t(std::llround(double(dx) * app.spp_));
        const bool movedEnough = std::fabs(dx) > 2 || std::fabs(mouse.y - g_drag.mouseY0) > 3;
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
                    app.history_.push(g_drag.before, g_drag.autoIndex == -2 ? "Punto de automatizacion" : "Mover punto de automatizacion");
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
                if (b != g_drag.loopAnchor) {
                    if (!g_drag.moved) {
                        app.history_.push(g_drag.before, "Region de loop");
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
                        app.history_.push(g_drag.before, "Region de pinchazo");
                        g_drag.moved = true;
                    }
                    P.punchIn = std::min(b, g_drag.loopAnchor);
                    P.punchOut = std::max(b, g_drag.loopAnchor);
                    P.punchEnabled = true;
                    app.endEdit();
                }
                break;
            }
            default: {
                if (!movedEnough && !g_drag.moved) break;
                Track* owner = nullptr;
                Clip* c = P.findClip(g_drag.clipId, &owner);
                if (!c) break;
                auto media = c->midi ? nullptr : app.pool_.get(c->mediaId);
                // Un clip MIDI se puede alargar sin limite (no tiene medio).
                const int64_t mediaFrames = c->midi ? INT64_MAX / 4
                                            : (media && media->buffer ? media->buffer->frames : c->offset + c->length);
                if (!g_drag.moved) {
                    const char* lbl = g_drag.kind == DragKind::Move    ? "Mover clip"
                                      : g_drag.kind == DragKind::TrimL ? "Recortar inicio"
                                      : g_drag.kind == DragKind::TrimR ? "Recortar final"
                                                                       : "Fundido";
                    app.history_.push(g_drag.before, lbl);
                    g_drag.moved = true;
                }
                // Siempre se parte del estado original del clip.
                Clip saved = g_drag.orig;
                if (g_drag.kind == DragKind::Move) {
                    // Todo el grupo se mueve lo mismo que el clip agarrado (con ajuste a la cuadricula).
                    const int64_t delta = app.snapPosition(saved.start + dSmp) - saved.start;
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
                } else if (g_drag.kind == DragKind::FadeIn) {
                    c->fadeIn = std::clamp<int64_t>(saved.fadeIn + dSmp, 0, c->length - c->fadeOut);
                } else if (g_drag.kind == DragKind::FadeOut) {
                    c->fadeOut = std::clamp<int64_t>(saved.fadeOut - dSmp, 0, c->length - c->fadeIn);
                }
                app.endEdit();
                break;
            }
        }
        if (g_drag.kind == DragKind::Move || g_drag.kind == DragKind::TrimL || g_drag.kind == DragKind::TrimR) {
            // Desplazamiento automatico al arrastrar cerca de los bordes.
            if (mouse.x > laneX1 - 20 * s) app.viewStart_ += 8 * s * app.spp_;
            if (mouse.x < laneX0 + 20 * s) app.viewStart_ = std::max(0.0, app.viewStart_ - 8 * s * app.spp_);
        }
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        const bool cancelled = app.cancelClick_;
        app.cancelClick_ = false;
        if (g_drag.collapseOnRelease && !g_drag.moved && !cancelled) {
            if (g_drag.kind == DragKind::Marquee)
                app.seek(app.snapPosition(int64_t(std::max(0.0, g_drag.marqueeSmp0))));
            else
                app.selectClip(g_drag.clipId, false);
        }
        if (g_drag.kind == DragKind::AutoPoint && g_drag.autoIndex == -2 && !g_drag.moved && !cancelled) {
            // Clic sin arrastrar: punto nuevo donde se pulso.
            Track* at = P.findTrack(g_drag.trackId);
            const AutoLane* al = nullptr;
            for (const AutoLane& l : autoLanes)
                if (at && l.trackId == at->id) al = &l;
            if (at && al) {
                app.beginEdit("Punto de automatizacion");
                edit::setLanePoint(*at, al->ti.target, app.snapPosition(int64_t(std::max(0.0, smpAt(g_drag.mouseX0)))),
                                   laneValue(*al, g_drag.mouseY0));
                app.endEdit();
            }
        }
        if (g_drag.kind == DragKind::Comp && !cancelled) {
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
                const int64_t at = int64_t(std::max(0.0, smpAt(g_drag.mouseX0)));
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
            app.beginEdit("Borrar punto de automatizacion");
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
    if (ImGui::BeginPopup("##autoctx")) {
        Track* at = P.findTrack(app.selectedTrack_);
        if (at) {
            AutoTargetInfo cur;
            if (!automationTargetInfo(*at, app.autoTargetOf(at->id), cur)) automationTargetInfo(*at, "", cur);
            ImGui::TextDisabled("%s de %s", cur.label.c_str(), at->name.c_str());
            ImGui::Separator();
            ImGui::TextDisabled("Clic: anadir o arrastrar puntos. Doble clic o clic derecho: borrar.");
            if (ImGui::BeginMenu("Parametro")) {
                // Con punto: ya tiene automatizacion.
                for (const AutoTargetInfo& ti : automationTargets(*at)) {
                    const auto* pts = automationPoints(*at, ti.target);
                    const bool has = pts && !pts->empty();
                    if (ImGui::MenuItem((ti.label + (has ? "  *" : "")).c_str(), nullptr, ti.target == cur.target))
                        app.autoTarget_[at->id] = ti.target;
                }
                ImGui::EndMenu();
            }
            const auto* cp = automationPoints(*at, cur.target);
            if (ImGui::MenuItem(("Borrar la automatizacion de " + cur.label).c_str(), nullptr, false, cp && !cp->empty())) {
                app.beginEdit("Borrar automatizacion");
                edit::clearLane(*at, cur.target);
                app.endEdit();
            }
            if (ImGui::MenuItem("Ocultar automatizacion")) app.autoLanes_.erase(at->id);
        }
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("##clipctx")) {
        Clip* c = P.findClip(app.selectedClip_);
        if (c) {
            const size_t nSel = app.selectedClipIds().size();
            if (nSel > 1)
                ImGui::TextDisabled("%zu clips seleccionados", nSel);
            else
                ImGui::TextDisabled("%s", c->name.c_str());
            ImGui::Separator();
            if (ImGui::MenuItem("Copiar", "Ctrl+C")) app.copySelection(false);
            if (ImGui::MenuItem("Cortar", "Ctrl+X")) app.copySelection(true);
            if (ImGui::MenuItem("Pegar en el cursor", "Ctrl+V", false, app.hasClipboard())) app.pasteClipboard();
            ImGui::Separator();
            if (ImGui::MenuItem("Dividir en el cursor", "S")) app.splitAtPlayhead();
            if (ImGui::MenuItem("Duplicar", "Ctrl+D")) app.duplicateSelection();
            if (ImGui::MenuItem(c->muted ? "Activar clip" : "Silenciar clip", "M")) {
                app.beginEdit("Silenciar clip");
                c->muted = !c->muted;
                app.endEdit();
            }
            if (ImGui::MenuItem("Ganancia a 0 dB", nullptr, false, c->gainDb != 0)) {
                app.beginEdit("Ganancia de clip");
                c->gainDb = 0;
                app.endEdit();
            }
            if (ImGui::MenuItem("Usar como region de loop")) {
                app.beginEdit("Region de loop");
                P.loopStart = c->start;
                P.loopEnd = c->end();
                P.loopEnabled = true;
                app.endEdit();
            }
            if (ImGui::MenuItem("Usar como region de pinchazo")) app.setPunchRange(c->start, c->end(), true);
            if (!c->takeGroup.empty()) {
                Track* ow = nullptr;
                P.findClip(c->id, &ow);
                if (ow) {
                    const bool on = app.takeLanes_.count(ow->id) > 0;
                    if (ImGui::MenuItem("Carriles de tomas (comping)", nullptr, on)) {
                        if (on)
                            app.takeLanes_.erase(ow->id);
                        else
                            app.takeLanes_.insert(ow->id);
                    }
                }
            }
            if (c->midi) {
                if (ImGui::MenuItem("Abrir piano roll")) app.pianoOpen(c->id);
                if (ImGui::MenuItem("Exportar como archivo .mid...")) app.exportMidi(c->id);
                ImGui::Separator();
                if (ImGui::MenuItem("Eliminar", "Supr")) app.deleteSelection();
                ImGui::EndPopup();
                goto afterClipCtx;
            }
            if (ImGui::MenuItem(c->tune.empty() ? "Afinar con SURGE TUNE" : "Editar afinacion (SURGE TUNE)"))
                app.tuneOpen(c->id);
            if (ImGui::MenuItem(c->restore.empty() ? "Restaurar audio (ruido, clics...)" : "Editar restauracion"))
                app.restoreOpen(c->id);
            if (ImGui::MenuItem("Separar pistas (voz, bateria, bajo...)")) app.stemsOpen(c->id);
            if (ImGui::MenuItem("Analizar nivel y sonoridad")) {
                std::string r;
                app.runCommand("audio.analyze", r);
                app.toast(r, kCyan, 10);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Eliminar", "Supr")) app.deleteSelection();
        }
        ImGui::EndPopup();
    }
afterClipCtx:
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
            if (ImGui::MenuItem("Pegar aqui en el cursor", "Ctrl+V", false, app.hasClipboard())) app.pasteClipboard();
            if (ImGui::MenuItem("Seleccionar todos los clips", "Ctrl+A")) app.selectAllClips();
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
                app.requestImportDialog();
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
    if (ImGui::BeginPopup("##rename")) {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        if (ImGui::InputText("##rn", g_renameBuf, sizeof g_renameBuf, ImGuiInputTextFlags_EnterReturnsTrue)) {
            if (Track* t = P.findTrack(g_renameTrack); t && g_renameBuf[0]) {
                app.beginEdit("Renombrar pista");
                t->name = g_renameBuf;
                app.endEdit();
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // Arrastrar desde el Navegador.
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy(ImVec2(1, 1));
    if (ImGui::BeginDragDropTargetCustom(ImRect(origin, ImVec2(laneX1, origin.y + avail.y)), ImGui::GetID("##pldrop"))) {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("SURGE_FILE")) {
            std::string path(static_cast<const char*>(pl->Data), size_t(pl->DataSize));
            int64_t at = app.snapPosition(int64_t(std::max(0.0, smpAt(std::max(mouse.x, laneX0)))));
            app.importFiles({path}, hoverTrack, at);
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::End();
}

}  // namespace surge
