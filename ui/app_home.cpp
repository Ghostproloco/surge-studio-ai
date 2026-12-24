// Pantalla de inicio, asistente de primera ejecucion y dialogo de proyecto nuevo.
#include <algorithm>
#include <chrono>
#include <cstring>

#include "services/projects/project_io.h"
#include "services/projects/templates.h"
#include "services/util/sysinfo.h"
#include "ui/app.h"
#include "ui/beat/beat_ui.h"
#include "ui/components/widgets.h"
#include "ui/mobile/phone.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"
#include "ui/fx/fx.h"
#include "surge_version.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;

// Tarjeta de accion de la pantalla de inicio. 'pending' = funcion de una
// fase posterior: se muestra atenuada, no ejecuta nada y lo explica.
static bool actionCard(const char* id, Icon icon, const char* title, const char* subtitle, ImVec2 size, unsigned accent,
                       const char* pending = nullptr) {
    ImGui::PushID(id);
    ImVec2 p = ImGui::GetCursorScreenPos();
    bool pressed = ImGui::InvisibleButton("##card", size);
    bool hov = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    (void)hov;
    fx::tintItem(accent);
    const float u = ImGui::GetFontSize() / 15.0f, hv = pending ? 0.0f : fx::hoverOf(ImGui::GetItemID());
    const bool lt = currentPalette().light;
    p.y -= 2.0f * u * hv;  // se levanta 2 px y proyecta luz de su color
    const ImVec2 q(p.x + size.x, p.y + size.y);
    const float rr = 10 * u;
    if (hv > 0 && !fx::light().cfg.highContrast) {
        fx::additive(dl);
        fx::glow(dl, ImVec2(p.x + 4, p.y + 6 * u), ImVec2(q.x - 4, q.y), 20 * u, col(accent, (lt ? 0.30f : 0.34f) * hv), rr);
        fx::normal(dl);
    }
    const unsigned bg = pending ? kPanel : mix(kPanelHi, accent, 0.05f + 0.07f * hv);
    fx::gradientV(dl, p, q, mix(bg, 0xFFFFFF, lt ? 0.75f : 0.045f), mix(bg, kBg, lt ? 0.05f : 0.35f), rr);
    dl->AddRect(p, q, col(pending ? kBorder : mix(kBorder, accent, 0.15f + 0.75f * hv)), rr);
    const float pad = size.y * 0.2f;
    const float ic = size.y - pad * 2;
    const ImVec2 i0(p.x + pad, p.y + pad), i1(p.x + pad + ic, p.y + pad + ic);
    if (pending) {
        dl->AddRectFilled(i0, i1, col(kBorder, 0.5f), 8 * u);
    } else {
        fx::gradientV(dl, i0, i1, mix(accent, 0xFFFFFF, 0.16f), mix(accent, 0x000000, 0.22f), 8 * u);
        dl->AddRect(i0, i1, col(0xFFFFFF, 0.22f), 8 * u);
    }
    drawIcon(dl, icon, ImVec2(p.x + pad + ic / 2, p.y + pad + ic / 2), ic * (0.55f + 0.04f * hv), col(pending ? kTextOff : (fx::relativeLuminance(accent) > 0.36f ? 0x0B0D12 : 0xFFFFFF)));
    ImGui::PushFont(fonts().semibold);
    dl->AddText(ImVec2(p.x + pad * 2 + ic, p.y + pad), col(pending ? kTextOff : kText), title);
    ImGui::PopFont();
    dl->AddText(ImVec2(p.x + pad * 2 + ic, p.y + pad + ImGui::GetTextLineHeight() + 4), col(kText2), subtitle);
    if (pending) {
        ImVec2 ts = ImGui::CalcTextSize(pending);
        dl->AddText(ImVec2(p.x + size.x - ts.x - pad, p.y + pad), col(kYellow, 0.85f), pending);
    }
    ImGui::PopID();
    return pressed && !pending;
}

// Lo que hace una cancion desde cero: mas grande, con luz de colores y su dibujo a la derecha.
static bool heroCard(const char* id, Icon icon, const char* title, const char* text, ImVec2 size, unsigned from, unsigned to,
                     const std::function<void(ImDrawList*, ImVec2, ImVec2, float)>& art) {
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + size.x, a.y + size.y);
    const bool pressed = ImGui::InvisibleButton(id, size);
    fx::tintItem(from);
    const float u = ImGui::GetFontSize() / 15.0f, hv = fx::hoverOf(ImGui::GetItemID()), r = 13 * u, ic = size.y - 32 * u;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    fx::gradientV(dl, a, b, mix(kPanelHi, from, 0.24f + 0.10f * hv), mix(kPanel, to, 0.12f + 0.08f * hv), r);
    fx::rgbBorder(dl, a, b, r, 1.4f * u, 5 * u, (6 + 8 * hv) * u, 0.45f + 0.55f * hv);
    const ImVec2 i0(a.x + 16 * u, a.y + 16 * u), i1(i0.x + ic, i0.y + ic);
    fx::gradientV(dl, i0, i1, mix(from, 0xFFFFFF, 0.18f), mix(to, 0x000000, 0.10f), 11 * u);
    dl->AddRect(i0, i1, col(0xFFFFFF, 0.22f), 11 * u);
    drawIcon(dl, icon, ImVec2((i0.x + i1.x) * 0.5f, (i0.y + i1.y) * 0.5f), ic * (0.54f + 0.04f * hv), col(0xFFFFFF));
    ImFont* const tf = fonts().title;
    const float full = tf->FontSize * ImGui::GetIO().FontGlobalScale;  // en alta densidad, las letras se preparan al doble de grandes
    const float x = i1.x + 15 * u, room = b.x - 12 * u - x;
    float ts = size.x < 640 * u ? std::floor(full * 0.68f) : full;  // a media pantalla, sitio para el dibujo
    if (const float w = tf->CalcTextSizeA(ts, FLT_MAX, 0, title).x; w > room) ts = std::floor(ts * room / w);
    const float ty = a.y + (size.y - ts - ImGui::GetTextLineHeight() - 5 * u) * 0.5f;
    dl->PushClipRect(a, ImVec2(b.x - 10 * u, b.y), true);
    dl->AddText(tf, ts, ImVec2(x, ty), col(kText), title);
    dl->AddText(ImVec2(x, ty + ts + 5 * u), col(kText2), text);
    dl->PopClipRect();
    const float used = x + tf->CalcTextSizeA(ts, FLT_MAX, 0, title).x;
    const ImVec2 p(std::max(used, x + ImGui::CalcTextSize(text).x) + 26 * u, a.y + 18 * u), q(b.x - 20 * u, b.y - 18 * u);
    if (q.x - p.x > 90 * u) art(dl, p, q, hv);
    return pressed;
}

// Arreglo real del ultimo proyecto (pistas y clips del archivo .surge, sin cargar el audio).
struct ProjectGlimpse {
    std::string path;
    fs::file_time_type stamp{};
    struct Bar {
        int row;
        float x0, x1;  // 0..1 de la duracion
        unsigned color;
    };
    std::vector<Bar> bars;
    int rows = 0, tracks = 0;  // las dibujadas y las que tiene
    double seconds = 0, bpm = 0;
};
static const ProjectGlimpse& glimpseOf(const fs::path& file) {
    static ProjectGlimpse g;
    std::error_code ec;
    const auto stamp = fs::last_write_time(file, ec);
    if (g.path == pathToUtf8(file) && g.stamp == stamp) return g;
    g = {};
    g.path = pathToUtf8(file);
    g.stamp = stamp;
    Project p;
    std::vector<MediaRef> media;
    std::string err;
    if (!loadProjectFile(file, p, media, err)) return g;
    const double end = double(std::max<int64_t>(1, p.contentEnd()));
    g.seconds = double(p.contentEnd()) / p.sampleRate;
    g.bpm = p.bpm;
    g.tracks = int(p.tracks.size());
    for (const Track& t : p.tracks) {
        if (g.rows >= 12) break;  // en el dibujo no caben mas
        for (const Clip& c : t.clips)
            if (!c.muted && g.bars.size() < 400) g.bars.push_back({g.rows, float(double(c.start) / end), float(double(c.end()) / end), t.color});
        ++g.rows;
    }
    return g;
}

// "hace 2 horas", de cuando se guardo.
static std::string ageOf(const fs::path& p) {
    std::error_code ec;
    const auto t = fs::last_write_time(p, ec);
    if (ec) return {};
    const auto d = fs::file_time_type::clock::now() - t;
    return templates::relativeAge(int64_t(std::chrono::duration_cast<std::chrono::seconds>(d).count()));
}

// El dibujo de la cancion: sus pistas y clips de verdad, con el color de cada una.
static void drawGlimpse(ImDrawList* dl, const ProjectGlimpse& gl, ImVec2 a, ImVec2 b, float s) {
    const float rh = (b.y - a.y) / float(gl.rows);
    dl->AddRectFilled(ImVec2(a.x - 6 * s, a.y - 5 * s), ImVec2(b.x + 6 * s, b.y + 5 * s), col(kBg, currentPalette().light ? 0.45f : 0.55f), 6 * s);
    for (const auto& r : gl.bars)
        dl->AddRectFilled(ImVec2(a.x + (b.x - a.x) * r.x0, a.y + rh * float(r.row) + 0.5f),
                          ImVec2(std::max(a.x + (b.x - a.x) * r.x0 + 1.5f, a.x + (b.x - a.x) * r.x1 - 1), a.y + rh * float(r.row + 1) - 0.5f * s), col(r.color, 0.9f), std::min(2.0f * s, rh * 0.4f));
}
static std::string glimpseText(const ProjectGlimpse& gl) {
    char info[96];
    std::snprintf(info, sizeof info, "%d %s   %d:%02d   %.0f BPM", gl.tracks, gl.tracks == 1 ? "pista" : "pistas", int(gl.seconds) / 60, int(gl.seconds) % 60, gl.bpm);
    return info;
}

// Una pista de voz, armada y con el microfono abierto. Si no hay cancion, en una nueva.
bool App::voiceReady() {
    const bool fresh = !hasProject_;
    if (fresh) newUntitledProject();
    beginEdit("Nueva pista de voz");
    const std::string tid = edit::addTrack(project_, "Voz", TrackRole::LeadVocal).id;
    endEdit();
    if (fresh) dirty_ = false;  // proyecto recien creado sin contenido: no pedir guardar aun
    selectedTrack_ = revealTrack_ = tid;
    armTrack(tid, true);
    return ensureInput();
}

bool App::startFromTemplate(int k, std::string& error) {
    if (k < 0 || k >= int(templates::Kind::Count)) {
        error = "Esa plantilla no existe";
        return false;
    }
    if (hasProject_ && !project_.tracks.empty()) {
        error = "La plantilla se usa en un proyecto vacío: crea uno nuevo desde el menú y vuelve a pedirla";
        return false;
    }
    if (!hasProject_) newUntitledProject();
    const auto info = templates::info(templates::Kind(k));
    beginEdit(std::string("Plantilla: ") + info.name);
    const std::string sel = templates::apply(project_, templates::Kind(k));
    endEdit();
    if (!sel.empty()) selectedTrack_ = sel;
    selectedClip_.clear();
    switch (templates::Kind(k)) {
        case templates::Kind::BeatFromScratch:
            // Composicion pone cada parte en la pista de la plantilla con su nombre (no crea otras).
            for (int part = 0; part < int(compose::PartKind::Count); ++part)
                for (const Track& t : project_.tracks)
                    if (t.isInstrument() && t.name == compose::partKindName(compose::PartKind(part)))
                        compose_.trackId[part] = t.id;
            showCompose_ = true;
            toast("Plantilla lista. Composición: elige estilo y tonalidad y pulsa \"Crear las partes marcadas\"", kViolet, 8);
            break;
        case templates::Kind::VocalOverBeat:
            toast(phone::touch() ? "Plantilla lista. Mantén pulsada la pista «Beat» para importar en ella tu base. Para cantar, el botón rojo: graba en «Voz»." : "Plantilla lista. Arrastra el beat a su pista y graba la voz (pista Voz seleccionada)", kViolet, 8);
            break;
        case templates::Kind::StemsMix:
            toast(phone::touch() ? "Plantilla lista. Mantén pulsada cada pista para importar en ella la suya (voz, batería, bajo y otros)." : "Plantilla lista. Arrastra cada stem a su pista (voz, batería, bajo y otros)", kViolet, 8);
            break;
        default:
            toast("Plantilla lista. Arma la pista Voz 1 y graba (Ctrl+R)", kViolet, 8);
            break;
    }
    return true;
}

// Fondo: tres luces grandes que se desplazan muy despacio (una vuelta cada 20 s). Es decoracion, no un dato.
static void backdrop(ImDrawList* dl, ImVec2 wp, ImVec2 ws, float s) {
    const auto& L = fx::light();
    const float br = L.brightness(), w0 = std::max(ws.x, 900 * s);
    dl->AddRectFilledMultiColor(wp, ImVec2(wp.x + ws.x, wp.y + ws.y * 0.55f), col(mix(kBg, kViolet, 0.07f)), col(mix(kBg, kBlue, 0.05f)), col(kBg), col(kBg));
    if (br <= 0) return;
    fx::additive(dl);
    for (int k = 0; k < 3; ++k) {
        const float t = (L.drift() + float(k) / 3.0f) * 6.2831853f;
        const ImVec2 c(wp.x + ws.x * (0.20f + 0.30f * float(k)) + std::cos(t) * 90 * s, wp.y + 40 * s + std::sin(t) * 50 * s);
        fx::glowDot(dl, c, w0 * (0.30f + 0.05f * float(k)), col(L.colorAt(float(k) * 0.16f), (currentPalette().light ? 0.10f : 0.13f) * br));
    }
    fx::normal(dl);
}

// El nombre del programa con su luz: se tinen los vertices de las letras segun su posicion.
static void litTitle(float s) {
    const auto& L = fx::light();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::PushFont(fonts().title);
    const int v0 = dl->VtxBuffer.Size;
    const float tx = ImGui::GetCursorScreenPos().x;
    ImGui::TextUnformatted("SURGE STUDIO AI");
    if (!L.off())
        for (int i = v0; i < dl->VtxBuffer.Size; ++i) {
            ImDrawVert& v = dl->VtxBuffer[i];
            const unsigned c = mix(L.colorAt((v.pos.x - tx) / (900 * s)), currentPalette().light ? 0x000000 : 0xFFFFFF, currentPalette().light ? 0.25f : 0.45f);
            v.col = (col(c) & ~IM_COL32_A_MASK) | (v.col & IM_COL32_A_MASK);
        }
    ImGui::PopFont();
}

void App::drawHome() {
    const float s = uiScale();
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, vec(kBg));
    ImGui::Begin("##home", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    backdrop(dl, wp, ws, s);
    const bool narrow = ws.x < 700 * s;  // movil: una columna
    const float contentW = narrow ? ws.x - 28 * s : std::min(ws.x - 80 * s, 1080 * s);
    const float x0 = (ws.x - contentW) * 0.5f;

    ImGui::SetCursorPos(ImVec2(x0, (narrow ? 18 : 46) * s));
    litTitle(s);
    ImGui::SetCursorPosX(x0);
    ImGui::TextColored(vec(kVioletHi), "Tu estudio. Tu voz. Tu sonido.");
    ImGui::SetCursorPosX(x0);
    ImGui::PushTextWrapPos(x0 + contentW);
    ImGui::TextDisabled("Versión %s  -  RICJURAM STUDIOS. Lo que aún no está disponible aparece marcado como pendiente.",
                        SURGE_VERSION_STRING);
    if (platform::kIsWeb) {
        ImGui::SetCursorPosX(x0);
        ImGui::TextDisabled("Versión web: tus proyectos y audios se guardan solo en este navegador. Nada se sube a "
                            "ningún servidor.");
    }
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0, 18 * s));

    const float gap = 12 * s;
    const float colW = narrow ? contentW : (contentW - gap) / 2;
    const int cols = narrow ? 1 : contentW < 900 * s ? 2 : 3;
    const ImVec2 card((contentW - gap * float(cols - 1)) / float(cols), 62 * s);

    // Continuar con el ultimo proyecto (si sigue en el disco).
    if (!settings_.recentProjects.empty()) {
        const std::string& last = settings_.recentProjects.front();
        std::error_code ec;
        const fs::path lp = pathFromUtf8(last);
        if (fs::exists(lp, ec)) {
            ImGui::SetCursorPosX(x0);
            const ProjectGlimpse& gl = glimpseOf(lp);
            const ImVec2 c0 = ImGui::GetCursorScreenPos();
            const float ch = 84 * s;
            // A la derecha va el dibujo de la cancion.
            const float room = contentW * (gl.rows > 0 && !narrow ? 0.5f : 1.0f) - 104 * s;
            ImGui::PushFont(fonts().semibold);
            const std::string title = fitText(("Continuar con «" + pathToUtf8(lp.stem()) + "»").c_str(), room);
            ImGui::PopFont();
            const std::string sub = fitText(("Último proyecto, guardado " + ageOf(lp) + "  -  " + pathToUtf8(lp.parent_path().filename())).c_str(), room);
            if (actionCard("continue", Icon::Play, title.c_str(), sub.c_str(), ImVec2(contentW, ch), kGreen)) openProject(last);
            ImGui::SetItemTooltip("%s", last.c_str());
            if (gl.rows > 0 && !narrow) {
                // Mitad derecha: el arreglo de verdad, con el color de cada pista.
                const ImVec2 a(c0.x + contentW * 0.52f, c0.y + 12 * s), b(c0.x + contentW - 14 * s, c0.y + ch - 26 * s);
                drawGlimpse(dl, gl, a, b, s);
                const std::string info = glimpseText(gl);
                dl->AddText(ImVec2(b.x - ImGui::CalcTextSize(info.c_str()).x, b.y + 7 * s), col(kText2), info.c_str());
            }
            ImGui::Dummy(ImVec2(0, 2 * s));
        }
    }
    // Crear desde cero: una canción entera, o solo la música.
    const bool side = contentW > 820 * s;
    const ImVec2 hero(side ? (contentW - 12 * s) * 0.5f : contentW, 92 * s);
    ImGui::SetCursorPosX(x0);
    if (heroCard("##cancion", Icon::Mic, "Canción desde la letra", platform::kIsWeb ? "Tu letra y tu estilo, con su melodía" : "Tu letra, tu estilo y tu voz entrenada", hero, kPink, kViolet,
                 [&](ImDrawList* d, ImVec2 a, ImVec2 b, float hv) {
                     // Un verso: cada sílaba en su nota, y la luz que las va cantando.
                     constexpr float pitch[] = {3, 4, 5, 4, 2, 3, 6, 5, 4, 2, 1, 0}, length[] = {1, 1, 2, 1, 1, 1, 2, 1, 1, 1, 1, 3};
                     constexpr int n = IM_ARRAYSIZE(pitch);
                     float total = 0;
                     for (const float l : length) total += l;
                     const float w = std::min(b.x - a.x, 300 * s), left = b.x - w, u = w / total, rh = (b.y - a.y) / 7;
                     const double at = reducedMotion() ? -9.0 : std::fmod(ImGui::GetTime() * 5.0, double(total) + 3.0);
                     float x = left;
                     double t = 0;
                     for (int i = 0; i < n; ++i) {
                         const double since = at - t;
                         const float lit = since >= 0 && since < length[i] + 2 ? float(1.0 - since / (length[i] + 2)) : 0.0f;
                         const float y = b.y - (pitch[i] + 1) * rh;
                         const ImVec2 p(x, y), q(x + u * length[i] - 3 * s, y + rh * 0.86f);
                         const unsigned c = mix(kPink, kCyan, float(i) / float(n - 1));
                         d->AddRectFilled(p, q, col(mix(c, 0xFFFFFF, 0.5f * lit), 0.42f + 0.15f * hv + 0.4f * lit), 3 * s);
                         if (lit > 0.05f) {
                             fx::additive(d);
                             fx::glowDot(d, ImVec2((p.x + q.x) * 0.5f, (p.y + q.y) * 0.5f), 20 * s, col(c, 0.42f * lit));
                             fx::normal(d);
                         }
                         x += u * length[i];
                         t += length[i];
                     }
                 }))
        openSong();
    if (side) ImGui::SameLine(0, 12 * s);
    else ImGui::SetCursorPosX(x0);
    if (heroCard("##beat", Icon::Keys, "Crear una instrumental", side ? "Di cómo la quieres y óyela" : "Di cómo la quieres, óyela y métela por pistas", hero, kViolet, kPink,
                 [&](ImDrawList* d, ImVec2 a, ImVec2 b, float hv) {
                     // Un compás de trap: charles, caja y bombo, con una luz que lo recorre.
                     constexpr const char* rows[] = {"x.x.x.xxx.x.xxxx", "........X.......", "X.....x...X..x.."};
                     constexpr unsigned colors[] = {0x3FD2F2, 0xFF78C0, 0x8965FF};
                     const float w = std::min(b.x - a.x, 420 * s), x = b.x - w, cw = w / 16, rh = (b.y - a.y) / 3;
                     const double at = reducedMotion() ? -9.0 : std::fmod(ImGui::GetTime() * 7.0, 16.0);
                     for (int k = 0; k < 3; ++k)
                         for (int i = 0; i < 16; ++i) {
                             const float v = rows[k][i] == 'X' ? 1.0f : rows[k][i] == 'x' ? 0.62f : 0.0f;
                             const double since = at - i;
                             const float lit = v > 0 && since >= 0 && since < 3 ? float(1.0 - since / 3) : 0.0f;
                             const ImVec2 p(x + cw * float(i), a.y + rh * float(k)), q(p.x + cw - 3 * s, p.y + rh - 3 * s);
                             d->AddRectFilled(p, q, v > 0 ? col(mix(colors[k], 0xFFFFFF, 0.5f * lit), 0.30f + 0.35f * v + 0.15f * hv + 0.2f * lit) : col(kText, 0.045f), 3 * s);
                             if (lit > 0.05f) {
                                 fx::additive(d);
                                 fx::glowDot(d, ImVec2((p.x + q.x) * 0.5f, (p.y + q.y) * 0.5f), 20 * s, col(colors[k], 0.4f * lit));
                                 fx::normal(d);
                             }
                         }
                 }))
        openBeat();
    ImGui::Dummy(ImVec2(0, 4 * s));
    const float y0 = ImGui::GetCursorPosY();

    // Voice Lab al frente y la Playlist debajo, en la pestaña que toca.
    const auto voiceLab = [this](const char* tab) { openVoiceLab(tab); };
    struct Card {
        const char* id;
        Icon icon;
        const char *title, *text;
        unsigned color;
        bool pcOnly;
        std::function<void()> go;
        const char* group = nullptr;   // la primera de cada grupo dice cómo se llama
    };
    const Card cards[] = {
        {"new", Icon::Plus, "Nuevo proyecto", "Con su carpeta, listo para producir", kViolet, false, [this] { showNewProject_ = true; }, "Empezar"},
        {"open", Icon::Folder, "Abrir proyecto", platform::kIsWeb ? "Los guardados en este navegador" : "Abre un archivo .surge", kBlue, false, [this] { requestOpenProject(); }},
        {"import", Icon::Wave, "Importar audio", "Canciones, bucles, carpetas o ZIP", kGreen, false,
         [this] {
             newUntitledProject();
             requestImportDialog();
         }},
        {"train", Icon::Spark, "Entrenar una voz", "Con vídeos, archivos o grabaciones", kVioletHi, true, [voiceLab] { voiceLab("entrenar"); }, "Voces"},
        {"conv", Icon::Copy, "Cambiar la voz", "Tu toma con otra voz que puedas usar", 0xE36BD4, true, [voiceLab] { voiceLab("convertir"); }},
        {"rec", Icon::Mic, "Grabar mi voz", "Pista armada, metrónomo y tomas", kRed, false,
         [this] {
             if (!voiceReady()) return;
             showAudioSettings_ = true;
             toast(std::string("Pista «Voz» preparada. Mira que el nivel se mueva al hablar y pulsa el botón rojo (Ctrl+R).") +
                       (platform::kIsWeb ? " El navegador te pedirá permiso para el micrófono." : ""),
                   kGreen, 8);
         }},
        {"links", Icon::Download, "Audio desde enlaces", "Tus vídeos en WAV o MP3", kCyan, true,
         [this] {
             if (!hasProject_) newUntitledProject();
             showLinks_ = true;
         }, "Audio y mezcla"},
        {"split", Icon::Scissors, "Separar una canción", "Voz, batería, bajo y lo demás", kYellow, true,
         [this] {
             if (!hasProject_) newUntitledProject();
             requestImportDialog();
             toast("Importa la canción y después haz clic derecho en ella > Separar pistas.", kYellow, 10);
         }},
        {"auto", Icon::Mixer, "Producir automáticamente", "SURGE PRODUCER mezcla y masteriza", 0xF28C38, false,
         [this] {
             showProducer_ = true;
             producer_.focusInput = true;
             producerAsk("Mezcla y masteriza la canción");   // si no hay ninguna abierta, él mismo lo dice y ofrece por dónde empezar
         }},
    };
    // Las voces van en su sitio, aparte de la música.
    float y = y0;
    int at = 0;
    for (const Card& c : cards) {
        if (c.group) {
            if (at > 0) y += float((at + cols - 1) / cols) * (card.y + gap);
            ImGui::SetCursorPos(ImVec2(x0, y));
            ImGui::PushStyleColor(ImGuiCol_Text, vec(kText2));
            ImGui::TextUnformatted(c.group);
            ImGui::PopStyleColor();
            y = ImGui::GetCursorPosY();
            at = 0;
        }
        ImGui::SetCursorPos(ImVec2(x0 + float(at % cols) * (card.x + gap), y + float(at / cols) * (card.y + gap)));
        if (actionCard(c.id, c.icon, c.title, c.text, card, c.color, platform::kIsWeb && c.pcOnly ? "Solo en la app de PC" : nullptr)) c.go();
        ++at;
    }
    ImGui::SetCursorPos(ImVec2(x0, y + float((at + cols - 1) / cols) * (card.y + gap) + 4 * s));

    // Plantillas.
    {
        ImGui::SetCursorPosX(x0);
        ImGui::PushFont(fonts().semibold);
        ImGui::TextUnformatted("Empezar con una plantilla");
        ImGui::PopFont();
        ImGui::SameLine();
        ImGui::TextDisabled("pistas, cadenas de voz, buses y envíos ya preparados (sin audio)");
        const int tc = narrow || (phone::touch() && contentW < 900 * s) ? 2 : 4;  // en una tableta de pie, de dos en dos: si no, el texto se sale
        const float tw = (contentW - gap * float(tc - 1)) / float(tc);
        const float ty = ImGui::GetCursorPosY() + 4 * s;
        struct T {
            Icon icon;
            const char* sub;
            unsigned c;
        };
        const T looks[] = {{Icon::Mic, "Beat, voz, dobles, adlibs", kViolet},
                           {Icon::Keys, "Batería, bajo, acordes", kYellow},
                           {Icon::Mixer, "Voz, batería, bajo, otros", kCyan},
                           {Icon::Wave, "Dos voces y música", kGreen}};
        for (int i = 0; i < int(templates::Kind::Count); ++i) {
            const auto inf = templates::info(templates::Kind(i));
            ImGui::SetCursorPos(ImVec2(x0 + float(i % tc) * (tw + gap), ty + float(i / tc) * (54 * s + gap)));
            if (actionCard(inf.key, looks[i].icon, inf.name, looks[i].sub, ImVec2(tw, 54 * s), looks[i].c)) {
                leaveProject([this, i] {
                    if (hasProject_ && !project_.tracks.empty()) newUntitledProject();
                    std::string err;
                    if (!startFromTemplate(i, err)) toast(err, kRed, 8);
                });
            }
            ImGui::SetItemTooltip("%s", inf.description);
        }
        ImGui::SetCursorPos(ImVec2(x0, ty + float((int(templates::Kind::Count) + tc - 1) / tc) * (54 * s + gap) + 4 * s));
    }

    // Recientes + estado del sistema.
    const float y1 = ImGui::GetCursorPosY();
    ImGui::SetCursorPosX(x0);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, vec(kPanel, 0.72f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14 * s, 11 * s));
    ImGui::BeginChild("##recent", ImVec2(colW, 268 * s), ImGuiChildFlags_Borders);
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted("Proyectos recientes");
    ImGui::PopFont();
    ImGui::Separator();
    int shown = 0;
    std::string removeRecent, openRecent;
    for (auto& r : settings_.recentProjects) {
        std::error_code ec;
        fs::path p = pathFromUtf8(r);
        bool exists = fs::exists(p, ec);
        ImGui::PushID(r.c_str());
        const std::string name = pathToUtf8(p.stem()), folder = pathToUtf8(p.parent_path().filename()), age = exists ? ageOf(p) : "(no encontrado)";
        const float aw = ImGui::CalcTextSize(age.c_str()).x, room = ImGui::GetContentRegionAvail().x - aw - 16 * s;
        if (ImGui::Selectable((fitText(name.c_str(), room) + "###abrir").c_str(), false, exists ? 0 : ImGuiSelectableFlags_Disabled))
            openRecent = r;
        ImGui::SetItemTooltip("%s\nClic derecho: quitar de la lista (no borra nada)", r.c_str());
        if (ImGui::BeginPopupContextItem("recentctx")) {
            if (ImGui::MenuItem("Quitar de la lista")) removeRecent = r;
            ImGui::EndPopup();
        }
        if (folder != name && ImGui::CalcTextSize((name + folder).c_str()).x + 12 * s < room) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", folder.c_str());
        }
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - aw));
        ImGui::TextDisabled("%s", age.c_str());
        ImGui::PopID();
        ++shown;
    }
    if (!shown) ImGui::TextDisabled("Todavía no hay proyectos recientes.");
    if (!openRecent.empty()) openProject(openRecent);
    if (!removeRecent.empty()) {
        auto& rp = settings_.recentProjects;
        rp.erase(std::remove(rp.begin(), rp.end(), removeRecent), rp.end());
        std::string err;
        saveSettings(settings_, err);
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    if (narrow)
        ImGui::SetCursorPos(ImVec2(x0, y1 + 268 * s + gap));
    else
        ImGui::SetCursorPos(ImVec2(x0 + colW + gap, y1));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, vec(kPanel, 0.72f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14 * s, 11 * s));
    ImGui::BeginChild("##status", ImVec2(colW, 268 * s), ImGuiChildFlags_Borders);
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted("Estado del sistema");
    ImGui::PopFont();
    ImGui::Separator();
    auto st = engine_.stats();
    auto row = [&](const char* k, const std::string& v, unsigned c) {
        ImGui::TextDisabled("%s", k);
        ImGui::SameLine(140 * s);
        if (phone::touch()) ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(vec(c), "%s", v.c_str());
        if (phone::touch()) ImGui::PopTextWrapPos();
    };
    row("Motor de audio", st.running ? (st.nullBackend ? "Activo sin hardware (silencioso)" : "Activo - " + st.backend)
                                     : "Detenido",
        st.running ? (st.nullBackend ? kYellow : kGreen) : kRed);
    row("Salida", st.running ? deviceLabel(st.deviceName) : "-", kText);
    if (st.running) {
        char b[96];
        std::snprintf(b, sizeof b, "%d Hz, búfer %d (%.1f ms estimado)", st.sampleRate, st.bufferFrames,
                      st.reportedOutputLatencyMs);
        row("Formato", b, kText2);
    }
    if (st.inputRunning)
        row("Entrada", st.inputDeviceName, kGreen);
    else if (settings_.inputEnabled)
        row("Entrada", st.inputError.empty() ? "No disponible" : st.inputError, kYellow);
    else
        row("Entrada", "Desactivada (se activa al grabar)", kText2);
    row("GPU (interfaz)", glRenderer_.empty() ? "-" : glRenderer_, kText2);
    if (!platform::kIsWeb) {
        // Tarjetas que declara el sistema (DXGI en Windows). Para la IA cuenta lo que diga PyTorch (Voice Lab).
        if (!gpusListed_) {
            gpus_ = listGpuAdapters();
            gpusListed_ = true;
        }
        std::string g;
        for (auto& a : gpus_) {
            if (a.software) continue;
            if (!g.empty()) g += " + ";
            g += a.name;
            if (a.dedicatedVramBytes) g += " (" + formatBytes(a.dedicatedVramBytes) + ")";
        }
        bool nvidia = false;
        for (auto& a : gpus_) nvidia = nvidia || isNvidia(a);
        row("Tarjetas gráficas", g.empty() ? "Ninguna detectada: la IA usará la CPU" : g, nvidia ? kGreen : kText2);
        const SystemInfo si = querySystemInfo();
        row("CPU y RAM", std::to_string(si.cpuThreads) + " hilos, " + formatBytes(si.totalRamBytes), kText2);
        if (!platform::kIsWeb && !vl_.installRead) voiceRefreshInstall();
        row("Voces (RVC)", vl_.install.installed ? std::string(vl_.install.flavor != "cuda" ? "Motor instalado, con el procesador" : vl_.install.device == "cuda" ? "Motor instalado, con tarjeta NVIDIA" : "Motor para NVIDIA instalado, pero al ponerlo la tarjeta no respondía") : "Sin instalar: se hace en Voice Lab", kText2);
        if (beatui::ai::look(*this)) {
            const auto& ai = bt_->ai.state;
            row("IA de música", ai.installed ? ai.device == "cuda" ? "Instalada, con tarjeta NVIDIA" : "Instalada, con el procesador" : "Sin instalar: se hace en su ventana", kText2);
        }
    }
    {
        std::error_code ec;
        fs::path models = defaultDocumentsDirectory() / "Modelos de voz";
        int n = 0;
        for (auto& e : fs::directory_iterator(models, ec)) {
            auto ext = e.path().extension();
            if (ext == ".pth" || ext == ".onnx" || ext == ".surgevoice" || ext == ".safetensors") ++n;
        }
        if (!platform::kIsWeb) row("Modelos de voz", std::to_string(n) + " en " + pathToUtf8(models.filename()), kText2);
    }
    {
        fs::path probe = pathFromUtf8(settings_.projectsDir);
        std::error_code ec;
        while (!probe.empty() && !fs::exists(probe, ec)) probe = probe.parent_path();
        if (!platform::kIsWeb) row("Espacio libre", formatBytes(freeDiskBytes(probe.empty() ? fs::current_path(ec) : probe)), kText2);
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::SetCursorPosX(x0);
    ImGui::Dummy(ImVec2(0, 6 * s));
    ImGui::SetCursorPosX(x0);
    ImGui::PushTextWrapPos(x0 + contentW);
    if (narrow)
        ImGui::TextDisabled("Con dos dedos: desliza para moverte y pellizca para acercar la playlist.");
    else
        ImGui::TextDisabled("Arrastra aquí audios, vídeos, MIDI, carpetas o un ZIP para empezar una canción con ellos.   Ctrl+I: importar.   Ctrl+K: comandos.");
    if (platform::kIsWeb) {
        ImGui::SetCursorPosX(x0);
        ImGui::TextDisabled("La versión completa para Windows (con Voice Lab y más rendimiento) se descarga desde el "
                            "menú o en legendcourt.com/surge.");
    }
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0, 20 * s));
    ImGui::End();
    ImGui::PopStyleColor();
}

// La misma pantalla en el telefono: una columna y todo a un toque. La canción que se dejó a medias, primero.
void App::drawPhoneHome() {
    const auto& P = phone::state();
    const float s = uiScale(), gap = 10 * s;
    const phone::Box at{P.at.body.x0, P.at.top.y0, P.at.body.x1, P.at.body.y1};
    const ImVec2 screen = ImGui::GetMainViewport()->Size;
    backdrop(ImGui::GetBackgroundDrawList(), ImVec2(0, 0), screen, s);  // tambien detras de la muesca
    phone::beginBar("##inicio", at, kBg, true);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float W = ImGui::GetContentRegionAvail().x;
    const bool wide = W > 560 * s;
    std::function<void()> go;

    litTitle(s);
    ImGui::TextColored(vec(kVioletHi), "Tu estudio. Tu voz. Tu sonido.");
    ImGui::Dummy(ImVec2(0, 4 * s));

    std::error_code ec;
    std::vector<std::string> recent;
    for (const std::string& r : settings_.recentProjects)
        if (fs::exists(pathFromUtf8(r), ec)) recent.push_back(r);
    if (!recent.empty()) {
        const fs::path last = pathFromUtf8(recent.front());
        const ProjectGlimpse& gl = glimpseOf(last);
        const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + W, a.y + (gl.rows > 0 ? 138 : 74) * s), m(a.x + 36 * s, a.y + 37 * s);
        if (ImGui::InvisibleButton("##seguir", ImVec2(W, b.y - a.y))) go = [this, file = recent.front()] { openProject(file); };
        fx::tintItem(kGreen);
        const float pr = fx::pressOf(ImGui::GetItemID());
        fx::gradientV(dl, a, b, mix(kPanelHi, kGreen, 0.12f + 0.12f * pr), mix(kPanel, kCyan, 0.05f), 15 * s);
        dl->AddRect(a, b, col(mix(kBorder, kGreen, 0.45f)), 15 * s);
        fx::gradientV(dl, ImVec2(m.x - 21 * s, m.y - 21 * s), ImVec2(m.x + 21 * s, m.y + 21 * s), mix(kGreen, 0xFFFFFF, 0.16f), mix(kGreen, 0x000000, 0.12f), 21 * s);
        drawIcon(dl, Icon::Play, m, 20 * s, col(0x0B0D12));
        const float x = a.x + 68 * s, room = b.x - x - 14 * s;
        dl->AddText(ImVec2(x, a.y + 15 * s), col(kText2), fitText(("Seguir con esta, de " + ageOf(last)).c_str(), room).c_str());
        ImGui::PushFont(fonts().semibold);
        const float big = ImGui::GetFontSize() * 1.25f;
        dl->AddText(ImGui::GetFont(), big, ImVec2(x, a.y + 34 * s), col(kText), fitText(pathToUtf8(last.stem()).c_str(), room / 1.25f).c_str());
        ImGui::PopFont();
        if (gl.rows > 0) {
            drawGlimpse(dl, gl, ImVec2(a.x + 18 * s, a.y + 72 * s), ImVec2(b.x - 18 * s, b.y - 32 * s), s);
            dl->AddText(ImVec2(a.x + 14 * s, b.y - 23 * s), col(kText2), glimpseText(gl).c_str());
        }
        ImGui::Dummy(ImVec2(0, 2 * s));
    }

    const ImVec2 hero(wide ? (W - gap) * 0.5f : W, 84 * s), half((W - gap * (wide ? 3 : 1)) / (wide ? 4 : 2), 116 * s);
    const auto none = [](ImDrawList*, ImVec2, ImVec2, float) {};
    if (heroCard("##cancion", Icon::Mic, "Canción desde la letra", "Tu letra, con su música y su melodía", hero, kPink, kViolet, none)) go = [this] { openSong(); };
    if (wide) ImGui::SameLine(0, gap);
    if (heroCard("##beat", Icon::Keys, "Una instrumental", "Di cómo la quieres, óyela y elige", hero, kViolet, kBlue, none)) go = [this] { openBeat(); };
    if (phone::card("##voz", Icon::Record, kRed, "Grabar mi voz", "Con metrónomo y todas las tomas que quieras", half)) go = [this] {
        if (voiceReady()) toast("La pista «Voz» está lista. Pulsa el botón rojo cuando quieras empezar.", kGreen, 8);
    };
    ImGui::SameLine(0, gap);
    if (phone::card("##importar", Icon::Wave, kGreen, "Importar audio", "Canciones, bucles, vídeos o un ZIP", half)) go = [this] {
        newUntitledProject();
        requestImportDialog();
    };
    if (wide) ImGui::SameLine(0, gap);
    if (phone::card("##asistente", Icon::Spark, kVioletHi, "El asistente", "Pídeselo con tus palabras", half)) go = [this] {
        showProducer_ = true;
        producer_.focusInput = mayFocus();
    };
    ImGui::SameLine(0, gap);
    if (phone::card("##blanco", Icon::Plus, kBlue, "En blanco", "Una canción nueva, desde cero", half)) go = [this] { showNewProject_ = true; };

    if (recent.size() > 1) phone::heading("Tus canciones");
    std::string forget;
    for (size_t i = 1; i < std::min<size_t>(recent.size(), 6); ++i) {
        const fs::path f = pathFromUtf8(recent[i]);
        ImGui::PushID(recent[i].c_str());
        if (phone::row("##abrir", Icon::Playlist, kBlue, pathToUtf8(f.stem()).c_str(), ageOf(f).c_str(), 1)) go = [this, file = recent[i]] { openProject(file); };
        if (ImGui::BeginPopupContextItem("##quitar")) {
            if (ImGui::MenuItem("Quitar de esta lista (no la borra)")) forget = recent[i];
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    if (!recent.empty() && phone::row("##todas", Icon::Folder, kBlue, "Mis canciones", "Todas las guardadas aquí: abrir o borrar", 1)) go = [this] { requestOpenProject(); };
    if (recent.empty() && phone::row("##todas", Icon::Folder, kBlue, "Abrir una canción", "Las guardadas aquí, o un proyecto en ZIP", 1)) go = [this] { requestOpenProject(); };
    if (!forget.empty()) {
        std::erase(settings_.recentProjects, forget);
        std::string err;
        saveSettings(settings_, err);
    }

    phone::heading("Con las pistas ya preparadas");
    constexpr Icon icons[] = {Icon::Mic, Icon::Keys, Icon::Mixer, Icon::Wave};
    const unsigned colors[] = {kViolet, kYellow, kCyan, kGreen};
    for (int i = 0; i < int(templates::Kind::Count); ++i) {
        const auto inf = templates::info(templates::Kind(i));
        ImGui::PushID(i);
        if (phone::row("##plantilla", icons[i], colors[i], inf.name, inf.description, 0)) go = [this, i] {
            std::string err;
            if (!startFromTemplate(i, err)) toast(err, kRed, 8);
        };
        ImGui::PopID();
    }

    phone::heading("El programa");
    if (phone::row("##audio", Icon::Gear, kText2, "Sonido y micrófono", nullptr, 1)) showAudioSettings_ = true;
    if (phone::row("##luces", Icon::Spark, kPink, "Apariencia y luces", nullptr, 1)) showAppearance_ = true;
    if (phone::row("##acerca", Icon::Monitor, kText2, "Acerca de SURGE STUDIO AI", nullptr, 1)) showAbout_ = true;
    ImGui::Dummy(ImVec2(0, 4 * s));
    if (platform::kIsWeb) dimText("Tus canciones y tus audios se guardan solo aquí, en este teléfono: no se suben a ningún sitio.");
    dimText("Versión %s. RICJURAM STUDIOS.", SURGE_VERSION_STRING);
    ImGui::Dummy(ImVec2(0, P.in.bottom));
    ImGui::End();
    if (go) go();
}

void App::drawNewProjectDialog() {
    if (showNewProject_) {
        ImGui::OpenPopup("Nuevo proyecto");
        showNewProject_ = false;
        if (!newProjDir_[0]) std::snprintf(newProjDir_, sizeof newProjDir_, "%s", settings_.projectsDir.c_str());
        newProjRate_ = settings_.sampleRate == 44100 ? 0 : 1;
    }
    const float s = uiScale();
    ImGui::SetNextWindowSize(ImVec2(dialogWidth(560), 0));
    if (ImGui::BeginPopupModal("Nuevo proyecto", nullptr, ImGuiWindowFlags_NoResize)) {
        ImGui::TextUnformatted("Nombre");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::IsWindowAppearing() && mayFocus()) ImGui::SetKeyboardFocusHere();
        ImGui::InputText("##name", newProjName_, sizeof newProjName_);
        // En el navegador no hay carpetas que elegir: fuera de la suya no se guarda nada.
        if (platform::kIsWeb) {
            std::snprintf(newProjDir_, sizeof newProjDir_, "%s", settings_.projectsDir.c_str());
        } else {
            ImGui::TextUnformatted("Carpeta donde se creará");
            ImGui::SetNextItemWidth(-90 * s);
            ImGui::InputText("##dir", newProjDir_, sizeof newProjDir_);
            ImGui::SameLine();
            if (ImGui::Button("Elegir...", ImVec2(-1, 0))) {
                auto r = platform::pickFolder("Carpeta de proyectos", newProjDir_);
                if (r.accepted && !r.paths.empty()) std::snprintf(newProjDir_, sizeof newProjDir_, "%s", r.paths[0].c_str());
                if (!r.available) toast("No hay diálogo de carpetas en este sistema: escribe la ruta", kText2);
            }
        }
        ImGui::Spacing();
        const auto label = [this](const char* text) {
            if (phone::touch() && !narrowScreen()) ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(text);
            labelGap(200);
        };
        label("Frecuencia de muestreo");
        ui::radio("44,1 kHz", &newProjRate_, 0);
        ImGui::SameLine();
        ui::radio("48 kHz", &newProjRate_, 1);
        label("Tempo");
        ImGui::SetNextItemWidth((phone::touch() ? 210 : 120) * s);
        ImGui::InputFloat("BPM##bpm", &newProjBpm_, 1.0f, 10.0f, "%.2f");
        newProjBpm_ = std::clamp(newProjBpm_, 20.0f, 999.0f);
        label("Compás");
        ImGui::SetNextItemWidth(120 * s);
        ImGui::InputInt2("##ts", newProjTs_);
        newProjTs_[0] = std::clamp(newProjTs_[0], 1, 32);
        newProjTs_[1] = newProjTs_[1] == 8 ? 8 : (newProjTs_[1] == 2 ? 2 : (newProjTs_[1] == 16 ? 16 : 4));
        ImGui::Spacing();
        std::string safe = sanitizeFileName(newProjName_);
        const std::string made = std::string(newProjDir_) + "/" + safe + "/" + safe + ".surge";
        if (platform::kIsWeb) {
            ImGui::TextDisabled("Se guarda en este navegador.");
        } else {
            ImGui::TextDisabled("Se creará:");
            ImGui::SameLine();
            ImGui::TextDisabled("%s", fitPath(made, ImGui::GetContentRegionAvail().x).c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", made.c_str());
        }
        ImGui::Separator();
        bool ok = newProjName_[0] && newProjDir_[0];
        if (!ok) ImGui::BeginDisabled();
        if (primaryButton(phone::on() ? "Crearla" : "Crear proyecto", ImVec2(180 * s, 0)) ||
            (ok && ImGui::IsKeyPressed(ImGuiKey_Enter, false) && !ImGui::IsWindowAppearing() && !ImGui::IsItemActive())) {   // y no el Intro con el que se ha pedido
            const auto create = [this, name = std::string(newProjName_), dir = std::string(newProjDir_), rate = newProjRate_ == 0 ? 44100 : 48000, bpm = newProjBpm_, num = newProjTs_[0], den = newProjTs_[1]] {
                newProject(name, dir, rate, bpm, num, den);
                settings_.projectsDir = dir;
            };
            settle();
            if (dirty_ && hasProject_) saveThen(create);  // lo que no se pueda guardar se dice, y la cancion sigue abierta
            else create();
            ImGui::CloseCurrentPopup();
        }
        if (!ok) ImGui::EndDisabled();
        ImGui::SameLine();
        if (sideButton("Cancelar", 110 * s) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void App::drawFirstRun() {
    if (showFirstRun_) {
        ImGui::OpenPopup("Bienvenido a SURGE STUDIO AI");
        showFirstRun_ = false;
    }
    const float s = uiScale();
    ImGui::SetNextWindowSize(ImVec2(dialogWidth(620), 0));
    if (ImGui::BeginPopupModal("Bienvenido a SURGE STUDIO AI", nullptr, ImGuiWindowFlags_NoResize)) {
        ImGui::TextWrapped("Configuración inicial. Puedes cambiar todo después en el menú (icono de engranaje).");
        ImGui::Separator();
        ImGui::TextUnformatted("Idioma");
        labelGap(200);
        ImGui::TextUnformatted("Español");
        if (!narrowScreen()) ImGui::SameLine();
        ImGui::TextDisabled("(inglés: preparado, traducción pendiente)");

        if (!platform::kIsWeb) {  // en el navegador no hay carpetas ni dispositivos que elegir
        ImGui::TextUnformatted("Carpeta de proyectos");
        labelGap(200);
        static char dir[1024] = "";
        if (ImGui::IsWindowAppearing()) std::snprintf(dir, sizeof dir, "%s", settings_.projectsDir.c_str());
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputText("##pdir", dir, sizeof dir)) settings_.projectsDir = dir;

        ImGui::TextUnformatted("Salida de audio");
        labelGap(200);
        static std::vector<std::string> outs;
        if (ImGui::IsWindowAppearing()) outs = engine_.outputDevices();
        ImGui::SetNextItemWidth(-1);
        if (ui::beginCombo("##out", settings_.outputDevice.empty() ? "Predeterminada del sistema"
                                                                      : settings_.outputDevice.c_str())) {
            if (ImGui::Selectable("Predeterminada del sistema", settings_.outputDevice.empty()))
                settings_.outputDevice.clear();
            for (auto& o : outs)
                if (ImGui::Selectable(o.c_str(), o == settings_.outputDevice)) settings_.outputDevice = o;
            ImGui::EndCombo();
        }
        }
        ImGui::TextUnformatted("Frecuencia");
        labelGap(200);
        int r = settings_.sampleRate == 44100 ? 0 : 1;
        if (ui::radio("44,1 kHz", &r, 0)) settings_.sampleRate = 44100;
        ImGui::SameLine();
        if (ui::radio("48 kHz", &r, 1)) settings_.sampleRate = 48000;
        if (!platform::kIsWeb) {
        ImGui::TextUnformatted("Búfer");
        labelGap(200);
        ImGui::SetNextItemWidth(140 * s);
        if (ui::beginCombo("##buf", (std::to_string(settings_.bufferFrames) + " muestras").c_str())) {
            for (int b : bufferSizes())
                if (ImGui::Selectable((std::to_string(b) + " muestras").c_str(), b == settings_.bufferFrames))
                    settings_.bufferFrames = b;
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        helpMarker("Búfer pequeño = menos latencia pero más carga. 256 es un buen punto de partida.");
        }
        ImGui::Separator();
        ImGui::PushStyleColor(ImGuiCol_Text, vec(kText2));
        ImGui::TextWrapped(
            "Privacidad: SURGE STUDIO AI funciona en local. No envía audio, grabaciones, modelos de voz ni "
            "estadísticas a ningún servidor. La telemetría está desactivada. Los proveedores externos de IA solo se "
            "usarán si los activas expresamente en una versión futura.");
        ImGui::PopStyleColor();
        ImGui::Spacing();
        if (ImGui::Button("Empezar", ImVec2(150 * s, 0))) {
            settings_.firstRunDone = true;
            std::string err;
            if (!saveSettings(settings_, err)) toast(err, kRed);
            platform::persistStorage();
            applyAudioSettings();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

}  // namespace surge
