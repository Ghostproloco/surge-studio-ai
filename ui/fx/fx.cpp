#include "ui/fx/fx.h"

#include <chrono>
#include <string>
#include <unordered_map>
#include <vector>
#include <utility>

#include <SDL_opengl.h>

#include "imgui_internal.h"
#include "ui/fx/imgui_hooks.h"
#include "ui/mobile/finger.h"
#include "ui/theme/theme.h"

namespace surge::fx {

using namespace surge::theme;

namespace {

// Tiempos (segundos).
constexpr float kRipple = 0.42f, kHoverIn = 0.055f, kHoverOut = 0.11f, kPressIn = 0.035f, kPressOut = 0.09f;
constexpr float kOpenWindow = 0.17f, kOpenPopup = 0.11f, kOpenTip = 0.08f, kEdge = 0.10f;
constexpr size_t kMaxSparks = 96;

struct Anim {
    ImGuiID id = 0;
    ImGuiWindow* win = nullptr;
    ImDrawList* dl = nullptr;
    ImRect rect, clip;
    float hover = 0, press = 0, rounding = 3;
    double clickAt = -10;
    ImVec2 clickRel;
    unsigned color = 0;
    bool field = false, hoverIn = false, held = false, own = false, big = false;
    int frame = -1;
};
struct Spark {
    ImVec2 p, v;
    float t = 0, life = 0.5f, size = 1.5f;
    unsigned color = 0;
};
struct Open {
    double at = -10;
    int lastFrame = -1;
    float k = 1, dy = 0, alpha = 1;  // transformacion aplicada en este fotograma
};

struct State {
    LightEngine light;
    FxConfig cfg;
    Stats st;
    std::vector<Anim> anims;
    std::vector<Spark> sparks;
    std::unordered_map<ImGuiID, Open> open;
    std::vector<ImDrawList*> layers;
    size_t layersUsed = 0;
    float s = 1, dt = 0;
    int spriteId = -1;
    ImVec2 uvC, uvPx;
    bool nextField = false;
    ImGuiID pendingClick = 0, edgeId = 0;
    float edge = 0;
    double pendingAt = -10;
    ImVec2 pendingPos;
    unsigned rng = 0x2545F491;
    bool smooth = false;
    int vtxStart = 0;
    ImGuiID vtxId = 0;
};
State& S() {
    static State s;
    return s;
}

float rnd() {
    unsigned& x = S().rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return float(x & 0xFFFFFF) / float(0x1000000);
}

Anim* find(ImGuiID id) {
    for (Anim& a : S().anims)
        if (a.id == id) return &a;
    return nullptr;
}
Anim& obtain(ImGuiID id) {
    if (Anim* a = find(id)) return *a;
    S().anims.push_back({});
    S().anims.back().id = id;
    return S().anims.back();
}

ImU32 fade(unsigned rgb, float a) { return col(rgb, std::clamp(a, 0.0f, 1.0f)); }

void cbAdditive(const ImDrawList*, const ImDrawCmd*) { glBlendFunc(GL_SRC_ALPHA, GL_ONE); }

void quad(ImDrawList* dl, ImVec2 p0, ImVec2 p1, ImVec2 p2, ImVec2 p3, ImVec2 u0, ImVec2 u1, ImVec2 u2, ImVec2 u3, ImU32 c0, ImU32 c1,
          ImU32 c2, ImU32 c3) {
    dl->PrimReserve(6, 4);
    const ImDrawIdx b = ImDrawIdx(dl->_VtxCurrentIdx);
    for (int i : {0, 1, 2, 0, 2, 3}) dl->PrimWriteIdx(ImDrawIdx(b + i));
    dl->PrimWriteVtx(p0, u0, c0);
    dl->PrimWriteVtx(p1, u1, c1);
    dl->PrimWriteVtx(p2, u2, c2);
    dl->PrimWriteVtx(p3, u3, c3);
}
ImVec2 uv(float x, float y) {  // -1..1 respecto al centro de la campana
    const State& st = S();
    return ImVec2(st.uvC.x + x * st.uvPx.x, st.uvC.y + y * st.uvPx.y);
}

}  // namespace

LightEngine& light() { return S().light; }
FxConfig& config() { return S().cfg; }
const Stats& stats() { return S().st; }

// ---- Campana de luz de 64x64 dentro de la textura de letras: mismo sombreador, misma textura -------------
void addSprites(ImFontAtlas* atlas) { S().spriteId = atlas->AddCustomRectRegular(64, 64); }

void bakeSprites(ImFontAtlas* atlas) {
    State& st = S();
    if (st.spriteId < 0 || !atlas->TexPixelsAlpha8) return;
    const ImFontAtlasCustomRect* r = atlas->GetCustomRectByIndex(st.spriteId);
    const float k = 3.2f, e = std::exp(-k);
    for (int y = 0; y < r->Height; ++y)
        for (int x = 0; x < r->Width; ++x) {
            const float dx = (float(x) + 0.5f - 32.0f) / 31.0f, dy = (float(y) + 0.5f - 32.0f) / 31.0f;
            const float d2 = dx * dx + dy * dy;
            const float v = d2 >= 1 ? 0.0f : (std::exp(-k * d2) - e) / (1 - e);
            atlas->TexPixelsAlpha8[(r->Y + y) * atlas->TexWidth + r->X + x] = static_cast<unsigned char>(v * 255.0f + 0.5f);
        }
    ImVec2 a, b;
    atlas->CalcCustomRectUV(r, &a, &b);
    st.uvC = ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
    st.uvPx = ImVec2((b.x - a.x) * 0.5f * (31.0f / 32.0f), (b.y - a.y) * 0.5f * (31.0f / 32.0f));
}

void additive(ImDrawList* dl) {
    if (!currentPalette().light) dl->AddCallback(cbAdditive, nullptr);
}
void normal(ImDrawList* dl) {
    if (!currentPalette().light) dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
}

void glowDot(ImDrawList* dl, ImVec2 c, float r, ImU32 color) {
    quad(dl, ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y - r), ImVec2(c.x + r, c.y + r), ImVec2(c.x - r, c.y + r), uv(-1, -1), uv(1, -1),
         uv(1, 1), uv(-1, 1), color, color, color, color);
}

// Contorno de un rectangulo redondeado en el sentido del reloj: posicion, normal hacia fuera y distancia.
namespace {
struct Pt {
    ImVec2 p, n;
    float d;
};
std::vector<Pt>& outline(ImVec2 a, ImVec2 b, float r, float step) {  // step: distancia maxima entre puntos en los lados
    static std::vector<Pt> ps;
    ps.clear();
    float d = 0;
    auto side = [&](ImVec2 p, ImVec2 q, ImVec2 n) {
        const float len = std::fabs(q.x - p.x) + std::fabs(q.y - p.y);
        const int m = std::max(1, int(std::ceil(len / step)));
        for (int i = 0; i <= m; ++i) {
            const float t = float(i) / float(m);
            ps.push_back({ImVec2(p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t), n, d + len * t});
        }
        d += len;
    };
    auto corner = [&](ImVec2 c, float a0) {
        const int m = r > 1 ? 5 : 1;
        for (int i = 1; i < m; ++i) {
            const float t = a0 + 1.5707963f * float(i) / float(m);
            const ImVec2 n(std::cos(t), std::sin(t));
            ps.push_back({ImVec2(c.x + n.x * r, c.y + n.y * r), n, d + 1.5707963f * r * float(i) / float(m)});
        }
        d += 1.5707963f * r;
    };
    side(ImVec2(a.x + r, a.y), ImVec2(b.x - r, a.y), ImVec2(0, -1));
    corner(ImVec2(b.x - r, a.y + r), -1.5707963f);
    side(ImVec2(b.x, a.y + r), ImVec2(b.x, b.y - r), ImVec2(1, 0));
    corner(ImVec2(b.x - r, b.y - r), 0);
    side(ImVec2(b.x - r, b.y), ImVec2(a.x + r, b.y), ImVec2(0, 1));
    corner(ImVec2(a.x + r, b.y - r), 1.5707963f);
    side(ImVec2(a.x, b.y - r), ImVec2(a.x, a.y + r), ImVec2(-1, 0));
    corner(ImVec2(a.x + r, a.y + r), 3.1415927f);
    return ps;
}
void stitch(ImDrawList* dl, unsigned base, int n) {
    for (int i = 0; i < n; ++i) {
        const unsigned i0 = base + unsigned(i) * 2, i1 = base + unsigned((i + 1) % n) * 2;
        for (unsigned q : {i0, i1, i1 + 1, i0, i1 + 1, i0 + 1}) dl->PrimWriteIdx(ImDrawIdx(q));
    }
}
}  // namespace

void glow(ImDrawList* dl, ImVec2 a, ImVec2 b, float r, ImU32 c, float rounding) {
    const float w = b.x - a.x, h = b.y - a.y;
    if (w < 2 || h < 2) return;
    const std::vector<Pt>& ps = outline(a, b, std::min(rounding < 0 ? 6.0f * S().s : rounding, std::min(w, h) * 0.5f), 1e6f);
    const int n = int(ps.size());
    dl->PrimReserve(n * 6, n * 2);
    const unsigned base = dl->_VtxCurrentIdx;
    for (const Pt& p : ps) {
        dl->PrimWriteVtx(p.p, uv(0, 0), c);
        dl->PrimWriteVtx(ImVec2(p.p.x + p.n.x * r, p.p.y + p.n.y * r), uv(0, 1), c);
    }
    stitch(dl, base, n);
}

void gradientV(ImDrawList* dl, ImVec2 a, ImVec2 b, unsigned top, unsigned bottom, float rounding, float alpha) {
    // Rectangulo redondeado normal y, despues, color segun la altura de cada vertice (conserva el borde suave).
    const int v0 = dl->VtxBuffer.Size;
    dl->AddRectFilled(a, b, col(top, alpha), rounding);
    const float h = std::max(1.0f, b.y - a.y);
    for (int i = v0; i < dl->VtxBuffer.Size; ++i) {
        ImDrawVert& v = dl->VtxBuffer[i];
        const ImU32 al = v.col & IM_COL32_A_MASK;
        v.col = (col(mix(top, bottom, std::clamp((v.pos.y - a.y) / h, 0.0f, 1.0f))) & ~IM_COL32_A_MASK) | al;
    }
}

void rgbBorder(ImDrawList* dl, ImVec2 a, ImVec2 b, float r, float th, float gIn, float gOut, float alpha) {
    const float w = b.x - a.x, h = b.y - a.y;
    if (w < 4 || h < 4) return;
    r = std::min(r, std::min(w, h) * 0.5f);
    const float per = 2 * (w + h - 4 * r) + 6.2831853f * r;
    const float turns = std::clamp(per / (1800.0f * S().s), 0.5f, 3.0f);
    const std::vector<Pt>& ps = outline(a, b, r, per / (turns * 12.0f));  // doce tramos de color por vuelta
    const int n = int(ps.size());
    const ImVec2 wuv = ImGui::GetIO().Fonts->TexUvWhitePixel;
    // Una banda entre dos distancias al contorno, con alfa y uv en cada borde. Hacia dentro se recorta al
    // rectangulo interior: con esquinas pequenas las normales se cruzarian y dejarian un pliegue.
    auto at = [&](const Pt& p, float o) {
        ImVec2 v(p.p.x + p.n.x * o, p.p.y + p.n.y * o);
        if (o < -r) v = ImVec2(std::clamp(v.x, a.x - o, b.x + o), std::clamp(v.y, a.y - o, b.y + o));
        return v;
    };
    auto ring = [&](float o0, float o1, float a0, float a1, ImVec2 u0, ImVec2 u1) {
        dl->PrimReserve(n * 6, n * 2);
        const unsigned base = dl->_VtxCurrentIdx;
        for (const Pt& p : ps) {
            const unsigned c = S().light.colorAt(p.d / per * turns);
            dl->PrimWriteVtx(at(p, o0), u0, fade(c, a0));
            dl->PrimWriteVtx(at(p, o1), u1, fade(c, a1));
        }
        stitch(dl, base, n);
    };
    const float hf = th * 0.5f;
    if (gOut > 0) ring(0, gOut, alpha * 0.55f, alpha * 0.55f, uv(0, 0), uv(0, 1));
    if (gIn > 0) ring(0, -gIn, alpha * 0.40f, alpha * 0.40f, uv(0, 0), uv(0, 1));
    ring(-hf - 0.75f, -hf + 0.25f, 0, alpha, wuv, wuv);
    ring(-hf + 0.25f, hf - 0.25f, alpha, alpha, wuv, wuv);
    ring(hf - 0.25f, hf + 0.75f, alpha, 0, wuv, wuv);
}

void tintItem(unsigned color) {
    if (Anim* a = find(ImGui::GetItemID())) a->color = color;
}
void nextIsField() { S().nextField = true; }

float hoverOf(ImGuiID id) {
    const Anim* a = find(id);
    return a ? a->hover : 0.0f;
}
float pressOf(ImGuiID id) {
    const Anim* a = find(id);
    return a ? a->press : 0.0f;
}

void item(ImDrawList* dl, ImGuiID id, ImVec2 a, ImVec2 b, float rounding, unsigned color, bool hovered, bool clicked) {
    Anim* an = find(id);
    if (!an && !hovered && !clicked) return;
    if (!an) an = &obtain(id);
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    an->win = g.CurrentWindow;
    an->dl = dl;
    an->rect = ImRect(a, b);
    an->clip = ImRect(dl->GetClipRectMin(), dl->GetClipRectMax());
    an->frame = g.FrameCount;
    an->rounding = rounding;
    an->color = color;
    an->own = true;
    an->big = false;
    an->hoverIn = hovered && !(S().cfg.touch && !g.IO.MouseDown[0]);
    an->held = hovered && g.IO.MouseDown[0];
    if (clicked) {
        an->clickAt = g.Time;
        an->clickRel = ImVec2(g.IO.MousePos.x - a.x, g.IO.MousePos.y - a.y);
    }
}

namespace {

void burst(ImVec2 p, ImVec2 half, unsigned color, int n) {
    State& st = S();
    for (int i = 0; i < n && st.sparks.size() < kMaxSparks; ++i) {
        const float a = (float(i) + rnd() * 0.8f) / float(n) * 6.2831853f, sp = (90.0f + 150.0f * rnd()) * st.s;
        Spark k;
        k.p = ImVec2(p.x + std::cos(a) * std::min(half.x, 6 * st.s), p.y + std::sin(a) * std::min(half.y, 6 * st.s));
        k.v = ImVec2(std::cos(a) * sp, std::sin(a) * sp - 45 * st.s);
        k.life = 0.36f + 0.28f * rnd();
        k.size = (1.2f + 1.1f * rnd()) * st.s;
        k.color = st.light.off() ? color : st.light.colorAt(float(i) / float(n));
        st.sparks.push_back(k);
    }
}

void drawAnim(Anim& a, float dt, double now) {
    State& st = S();
    const bool lt = currentPalette().light, hc = st.light.cfg.highContrast, rm = st.light.cfg.reduceMotion;
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    a.hover = approach(a.hover, a.hoverIn ? 1.0f : 0.0f, dt, a.hoverIn ? kHoverIn : kHoverOut);
    a.press = approach(a.press, a.held ? 1.0f : 0.0f, dt, a.held ? kPressIn : kPressOut);
    if (!a.hoverIn && a.hover < 0.004f) a.hover = 0;
    if (!a.held && a.press < 0.004f) a.press = 0;
    if (a.frame != g.FrameCount || !a.win || !a.win->Active || a.big) return;
    ImDrawList* dl = a.dl;
    const ImVec2 lo = a.rect.Min, hi = a.rect.Max;
    const float w = hi.x - lo.x, h = hi.y - lo.y;
    const unsigned c = a.color ? a.color : (st.light.off() ? kVioletHi : st.light.colorAt((lo.x + lo.y) / (1400.0f * st.s)));
    const float t = float(now - a.clickAt);
    const bool rip = t >= 0 && t < kRipple && st.cfg.click > 0 && !a.field;
    auto clip = [&](const ImRect& r) { dl->PushClipRect(r.Min, r.Max, false); };
    ImRect in = a.rect;
    in.ClipWith(a.clip);
    if (in.GetWidth() < 2 || in.GetHeight() < 2) return;
    if (hc) {  // alto contraste: sin brillos, contorno solido
        clip(a.clip);
        if (a.hover > 0.5f) dl->AddRect(lo, hi, col(kText), a.rounding, 0, 1.0f);
        if (rip && t < 0.18f) dl->AddRect(lo, hi, col(kVioletHi), a.rounding, 0, 2.0f * st.s);
        dl->PopClipRect();
        return;
    }
    if (a.hover > 0) {
        clip(in);
        if (!rm && a.hoverIn && !a.field) {
            const float r = std::clamp(std::max(w, h) * 0.75f, 34.0f * st.s, 130.0f * st.s);
            glowDot(dl, g.IO.MousePos, r, fade(lt ? c : mix(c, 0xFFFFFF, 0.35f), (lt ? 0.16f : 0.15f) * a.hover));
        }
        dl->AddRect(lo, hi, fade(c, (lt ? 0.75f : 0.60f) * a.hover), a.rounding, 0, 1.0f);
        dl->PopClipRect();
    }
    if (a.field && g.ActiveId == a.id) {  // campo con el cursor dentro
        clip(a.clip);
        if (!rm) glow(dl, lo, hi, 7.0f * st.s, fade(c, lt ? 0.22f : 0.30f), a.rounding);
        dl->AddRect(lo, hi, fade(c, 0.95f), a.rounding, 0, 1.3f * st.s);
        dl->PopClipRect();
    }
    if (a.press > 0 && !a.field) {  // se hunde: sombra interior
        clip(in);
        dl->AddRectFilled(lo, hi, fade(0x000000, (lt ? 0.08f : 0.16f) * a.press), a.rounding);
        const float d = std::min(6.0f * st.s, h * 0.35f);
        const ImU32 k0 = fade(0x000000, (lt ? 0.14f : 0.32f) * a.press), k1 = fade(0x000000, 0);
        dl->AddRectFilledMultiColor(ImVec2(lo.x + 1, lo.y + 1), ImVec2(hi.x - 1, lo.y + d), k0, k0, k1, k1);
        dl->PopClipRect();
    }
    if (rip) {
        const float n = t / kRipple, e = easeOutCubic(n), out = std::pow(1 - n, 1.6f);
        const float soft = a.own ? 0.72f : 1.0f;  // clips y notas: superficie grande, luz mas contenida
        // Si el control se ve entero, el halo puede salir del recorte de su ventana (barras de botones pegadas al borde).
        ImRect room = a.clip;
        if (!a.own && a.clip.Contains(a.rect)) room.Expand(13.0f * st.s);
        clip(room);
        if (!rm) glow(dl, lo, hi, 13.0f * st.s, fade(c, (lt ? 0.42f : 0.62f) * soft * out), a.rounding);
        dl->AddRect(lo, hi, fade(lt ? c : mix(c, 0xFFFFFF, 0.25f), 0.95f * out), a.rounding, 0, 1.4f * st.s);
        dl->PopClipRect();
        if (!rm) {
            const ImVec2 p(lo.x + a.clickRel.x, lo.y + a.clickRel.y);
            const float dx = std::max(p.x - lo.x, hi.x - p.x), dy = std::max(p.y - lo.y, hi.y - p.y);
            const float R = std::min(std::sqrt(dx * dx + dy * dy) * 1.25f, 260.0f * st.s) * e + 4 * st.s;
            clip(in);
            glowDot(dl, p, R * 1.35f, fade(lt ? c : mix(c, 0xFFFFFF, 0.30f), (lt ? 0.34f : 0.42f) * soft * out));
            dl->AddCircle(p, R, fade(lt ? c : mix(c, 0xFFFFFF, 0.5f), 0.55f * out), 0, 1.5f * st.s);
            dl->PopClipRect();
        }
    }
}

void transform(ImGuiWindow* w, ImVec2 c, const Open& o, int depth = 0) {
    ImDrawList* dl = w->DrawList;
    for (ImDrawVert& v : dl->VtxBuffer) {
        v.pos.x = c.x + (v.pos.x - c.x) * o.k;
        v.pos.y = c.y + (v.pos.y - c.y) * o.k + o.dy;
        const ImU32 a = ImU32(float((v.col >> IM_COL32_A_SHIFT) & 0xFF) * o.alpha + 0.5f);
        v.col = (v.col & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
    }
    for (ImDrawCmd& cmd : dl->CmdBuffer) {
        const ImVec4 r = cmd.ClipRect;
        cmd.ClipRect = ImVec4(c.x + (r.x - c.x) * o.k, c.y + (r.y - c.y) * o.k + o.dy, c.x + (r.z - c.x) * o.k, c.y + (r.w - c.y) * o.k + o.dy);
    }
    if (depth < 6)
        for (ImGuiWindow* ch : w->DC.ChildWindows)
            if (ch->Active && !ch->Hidden) transform(ch, c, o, depth + 1);
}

bool isPopup(const ImGuiWindow* w) { return (w->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_Modal)) == ImGuiWindowFlags_Popup; }
bool isTip(const ImGuiWindow* w) { return (w->Flags & ImGuiWindowFlags_Tooltip) != 0; }
// Ventana suelta (herramienta, dialogo, menu, aviso): no lo son las barras, la pantalla de inicio ni el anfitrion.
bool isFloating(const ImGuiWindow* w) {
    if (!w->Active || w->Hidden || w->RootWindow != w || w->DockIsActive) return false;
    const ImVec2 v = ImGui::GetMainViewport()->Size;
    return isPopup(w) || isTip(w) || (w->Size.x < v.x * 0.92f && !(w->Flags & ImGuiWindowFlags_NoMove));  // las fijas son las franjas del telefono
}

ImDrawList* layer() {
    State& st = S();
    if (st.layersUsed == st.layers.size()) st.layers.push_back(IM_NEW(ImDrawList)(ImGui::GetDrawListSharedData()));
    ImDrawList* d = st.layers[st.layersUsed++];
    d->_ResetForNewFrame();
    d->PushTextureID(ImGui::GetIO().Fonts->TexID);
    d->PushClipRectFullScreen();
    return d;
}
void insertLayer(ImDrawData* dd, int at, ImDrawList* d) {
    d->_PopUnusedDrawCmd();
    if (d->CmdBuffer.Size == 0) return;
    dd->CmdLists.insert(dd->CmdLists.Data + at, d);
    dd->CmdListsCount = dd->CmdLists.Size;
    dd->TotalVtxCount += d->VtxBuffer.Size;
    dd->TotalIdxCount += d->IdxBuffer.Size;
    S().st.vtx += d->VtxBuffer.Size;
}
int listIndex(const ImDrawData* dd, const ImDrawList* d) {
    for (int i = 0; i < dd->CmdLists.Size; ++i)
        if (dd->CmdLists[i] == d) return i;
    return -1;
}
void collect(const ImGuiWindow* w, std::vector<const ImDrawList*>& out) {
    out.push_back(w->DrawList);
    for (const ImGuiWindow* ch : w->DC.ChildWindows) collect(ch, out);
}

}  // namespace

void beginFrame(const LightInput& in, float s) {
    State& st = S();
    st.s = s;
    st.light.cfg.lightTheme = currentPalette().light;
    st.light.cfg.highContrast = std::string(currentPalette().key) == "contrast";
    st.light.cfg.accent = kViolet;
    st.light.update(in);
    st.cfg.touch = ImGui::GetIO().MouseSource == ImGuiMouseSource_TouchScreen;
    st.st = {};
}

void endFrame() {
    State& st = S();
    ImGuiContext& g = *ImGui::GetCurrentContext();
    const auto t0 = std::chrono::steady_clock::now();
    const float dt = st.dt = std::min(g.IO.DeltaTime, 0.05f);
    const double now = g.Time;
    const bool rm = st.light.cfg.reduceMotion, hc = st.light.cfg.highContrast;
    st.smooth = false;

    // 1. Que hay bajo el puntero y que se acaba de pulsar.
    const ImGuiID hov = g.HoveredIdIsDisabled ? 0 : g.HoveredId;
    for (Anim& a : st.anims) {
        if (a.own) continue;
        a.hoverIn = a.id == hov && !g.DragDropActive && !(st.cfg.touch && !g.IO.MouseDown[0]);
        a.held = g.ActiveId == a.id && !a.field;
    }
    auto start = [&](ImGuiID id, ImVec2 pos, double at) {
        Anim* a = find(id);
        if (!a || a->frame != g.FrameCount) {  // con el dedo, el control se conoce en el fotograma siguiente
            st.pendingClick = id;
            st.pendingPos = pos;
            st.pendingAt = at;
            return;
        }
        st.pendingClick = 0;
        if (a->big) return;
        a->clickAt = at;
        a->clickRel = ImVec2(pos.x - a->rect.Min.x, pos.y - a->rect.Min.y);
        if (st.cfg.click >= 2 && !rm && !hc && !a->field && !(a->win->Flags & ImGuiWindowFlags_Popup))
            burst(pos, ImVec2(a->rect.GetWidth() * 0.5f, a->rect.GetHeight() * 0.5f), a->color ? a->color : kVioletHi, 12);
    };
    if (st.pendingClick && now - st.pendingAt < 0.2) start(st.pendingClick, st.pendingPos, st.pendingAt);
    if (g.IO.MouseClicked[0] && hov) start(hov, g.IO.MousePos, now);
    if (g.ActiveIdIsJustActivated && g.ActiveId && g.ActiveIdSource != ImGuiInputSource_Mouse)
        if (Anim* a = find(g.ActiveId)) start(a->id, a->rect.GetCenter(), now);

    // 2. Dibujo de cada control en la lista de su propia ventana (los menus siguen por encima).
    for (Anim& a : st.anims) {
        if (a.own && a.frame != g.FrameCount) a.hoverIn = a.held = false;
        if (a.own && a.clickAt == now && st.cfg.click >= 2 && !rm && !hc)
            burst(ImVec2(a.rect.Min.x + a.clickRel.x, a.rect.Min.y + a.clickRel.y), ImVec2(8, 8), a.color, 14);
        const int v0 = a.dl ? a.dl->VtxBuffer.Size : 0;
        drawAnim(a, dt, now);
        if (a.dl && a.frame == g.FrameCount) st.st.vtx += a.dl->VtxBuffer.Size - v0;
        const bool rip = now - a.clickAt < kRipple;
        const bool still = a.hoverIn && a.hover > 0.99f && a.press == 0 && !rip;
        if ((a.hover > 0 || a.press > 0 || rip) && !still) st.smooth = true;
        if (a.hover <= 0 && a.press <= 0 && !rip && a.id != hov) a.id = 0;
        a.own = false;
    }
    st.anims.erase(std::remove_if(st.anims.begin(), st.anims.end(), [](const Anim& a) { return a.id == 0; }), st.anims.end());

    // 3. Chispas, por encima de todo.
    if (!st.sparks.empty()) {
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        const int v0 = fg->VtxBuffer.Size;
        additive(fg);
        const float drag = std::exp(-3.2f * dt);
        for (Spark& k : st.sparks) {
            k.t += dt;
            k.v = ImVec2(k.v.x * drag, k.v.y * drag + 170.0f * st.s * dt);
            k.p = ImVec2(k.p.x + k.v.x * dt, k.p.y + k.v.y * dt);
            const float q = std::max(0.0f, 1 - k.t / k.life);
            glowDot(fg, k.p, k.size * 4.0f, fade(k.color, 0.50f * q));
            fg->AddLine(k.p, ImVec2(k.p.x - k.v.x * 0.026f, k.p.y - k.v.y * 0.026f),
                        fade(currentPalette().light ? k.color : mix(k.color, 0xFFFFFF, 0.45f), q), k.size);
        }
        normal(fg);
        st.sparks.erase(std::remove_if(st.sparks.begin(), st.sparks.end(), [](const Spark& k) { return k.t >= k.life; }), st.sparks.end());
        st.smooth = true;
        st.st.vtx += fg->VtxBuffer.Size - v0;
    }

    // 4. Apertura animada de ventanas, menus y avisos.
    for (ImGuiWindow* w : g.Windows) {
        if (!isFloating(w)) continue;
        Open& o = st.open[w->ID];
        if (o.lastFrame < g.FrameCount - 1) o.at = g.FrameCount < 5 ? -10 : now;
        o.lastFrame = g.FrameCount;
        o.k = 1, o.dy = 0, o.alpha = 1;
        const bool pop = isPopup(w), tip = isTip(w);
        const float dur = tip ? kOpenTip : pop ? kOpenPopup : kOpenWindow, t = float(now - o.at);
        if (t >= dur || !st.cfg.windows || hc) continue;
        st.smooth = true;
        const float e = easeOutCubic((t + dt) / dur);
        o.alpha = tip || rm ? e : pop ? 0.25f + 0.75f * e : 0.15f + 0.85f * e;
        if (!rm && !tip) (pop ? o.dy : o.k) = pop ? -6.0f * st.s * (1 - e) : 0.965f + 0.035f * e;
        transform(w, w->Rect().GetCenter(), o);
    }
    st.st.anims = int(st.anims.size());
    st.st.sparks = int(st.sparks.size());
    st.st.us += std::chrono::duration<float, std::micro>(std::chrono::steady_clock::now() - t0).count();
}

void decorate(ImDrawData* dd) {
    State& st = S();
    ImGuiContext& g = *ImGui::GetCurrentContext();
    const auto t0 = std::chrono::steady_clock::now();
    st.layersUsed = 0;
    const bool lt = currentPalette().light;
    if (!dd || !dd->Valid || st.light.cfg.highContrast) return;
    // Panel o ventana con el foco (los menus no lo cambian).
    ImGuiWindow* f = g.NavWindow ? g.NavWindow->RootWindow : nullptr;
    if (f && (f->DockIsActive || isFloating(f)) && !isPopup(f) && !isTip(f) && f->ID != st.edgeId) {  // las barras tampoco
        st.edgeId = f->ID;
        st.edge = 0;
    }
    if (st.edge < 0.99f) {
        st.edge = approach(st.edge, 1.0f, st.dt, kEdge);
        st.smooth = true;
    }
    static std::vector<const ImDrawList*> tree;
    for (ImGuiWindow* w : g.Windows) {
        if (isFloating(w)) {  // sombra debajo de la ventana
            const int at = listIndex(dd, w->DrawList);
            if (at < 0) continue;
            const Open& o = st.open[w->ID];
            const ImVec2 c = w->Rect().GetCenter();
            const float hx = w->Size.x * 0.5f * o.k, hy = w->Rect().GetHeight() * 0.5f * o.k;
            const bool pop = isPopup(w), tip = isTip(w);
            const float r = (tip ? 10.0f : pop ? 18.0f : 30.0f) * st.s, down = (tip ? 3.0f : pop ? 6.0f : 10.0f) * st.s;
            const float a = (lt ? (tip ? 0.12f : pop ? 0.17f : 0.24f) : (tip ? 0.35f : pop ? 0.45f : 0.60f)) * o.alpha;
            ImDrawList* d = layer();
            const ImVec2 s0(c.x - hx + 4, c.y - hy + down + o.dy), s1(c.x + hx - 4, c.y + hy + down * 0.6f + o.dy);
            const ImU32 sh = fade(lt ? 0x1B2340 : 0x000000, a);
            const float round = (tip ? 8.0f : 12.0f) * st.s;
            d->Flags &= ~ImDrawListFlags_AntiAliasedFill;  // el halo ya hace de borde: con los dos se veria una raya
            d->AddRectFilled(s0, s1, sh, round);
            glow(d, s0, s1, r, sh, round);
            insertLayer(dd, at, d);
        }
        const float br = st.light.brightness();
        if (w->ID != st.edgeId || br <= 0 || !w->Active || w->Hidden) continue;
        const bool docked = w->DockIsActive && w->DockNode;
        if (!docked && !isFloating(w)) continue;
        tree.clear();
        collect(w, tree);
        int at = -1;
        for (int i = 0; i < dd->CmdLists.Size; ++i)
            if (std::find(tree.begin(), tree.end(), dd->CmdLists[i]) != tree.end()) at = i;
        if (at < 0) continue;
        const ImRect r = docked ? w->DockNode->Rect() : w->Rect();
        const auto it = st.open.find(w->ID);
        const Open o = it == st.open.end() ? Open{} : it->second;
        const ImVec2 c = r.GetCenter(), hv(r.GetWidth() * 0.5f * o.k - 0.75f, r.GetHeight() * 0.5f * o.k - 0.75f);
        ImDrawList* d = layer();
        additive(d);
        rgbBorder(d, ImVec2(c.x - hv.x, c.y - hv.y), ImVec2(c.x + hv.x, c.y + hv.y), docked ? 3.0f * st.s : w->WindowRounding, 1.4f * st.s,
                  docked ? 9.0f * st.s : 0.0f, docked ? 0.0f : 11.0f * st.s, br * st.edge * o.alpha * (docked ? 0.80f : 0.95f));
        normal(d);
        insertLayer(dd, at + 1, d);
    }
    st.st.us += std::chrono::duration<float, std::micro>(std::chrono::steady_clock::now() - t0).count();
}

Need need() { return S().smooth ? Need::Smooth : S().light.moving() ? Need::Ambient : Need::Rest; }

// ---- Enganche ------------------------------------------------------------------------------------------------
static void hookItemAdd(ImGuiContext* ctx, ImGuiID id, const ImRect& bb, const ImGuiLastItemData* data) {
    State& st = S();
    const ImGuiContext& g = *ctx;
    ++st.st.items;
    ImGuiWindow* w = g.CurrentWindow;
    const bool field = std::exchange(st.nextField, false);
    st.vtxId = 0;
    if (!data || !w || id == w->ID || id == w->MoveId) return;  // ventanas, barras de titulo y barras de desplazamiento
    Anim* a = find(id);
    if (!a && id != g.HoveredIdPreviousFrame && id != g.ActiveId && id != st.pendingClick) return;
    if (data->ItemFlags & ImGuiItemFlags_Disabled) return;
    if (std::min(bb.GetWidth(), bb.GetHeight()) < 9.0f * st.s) return;                   // separadores
    if ((data->ItemFlags & ImGuiItemFlags_NoNav) && bb.GetWidth() < 22.0f * st.s) return;  // esquinas de tamano
    if (!a) a = &obtain(id);
    a->win = w;
    a->dl = w->DrawList;
    a->rect = bb;
    a->clip = w->ClipRect;
    a->frame = g.FrameCount;
    a->rounding = g.Style.FrameRounding;
    a->big = bb.GetHeight() > 72.0f * st.s;  // lienzos y faders: responden con su propio dibujo
    a->color = 0;
    a->field = field;
    st.vtxId = id;
    st.vtxStart = w->DrawList->VtxBuffer.Size;
}

static void hookItemInfo(ImGuiContext* ctx, ImGuiID id, ImGuiItemStatusFlags flags) {
    State& st = S();
    if (flags & ImGuiItemStatusFlags_Inputable) finger::field();
    if (st.vtxId != id) return;
    st.vtxId = 0;
    Anim* a = find(id);
    if (!a) return;
    a->field |= (flags & ImGuiItemStatusFlags_Inputable) != 0;
    if (a->press <= 0.01f || a->field || a->big || st.light.cfg.reduceMotion || st.light.cfg.highContrast) return;
    // Hundirse: se encogen los vertices que acaba de escribir el control (hasta un 3 %).
    ImDrawList* dl = ctx->CurrentWindow->DrawList;
    const ImVec2 c = a->rect.GetCenter();
    const float k = 1.0f - 0.03f * a->press;
    for (int i = st.vtxStart; i < dl->VtxBuffer.Size; ++i) {
        ImVec2& p = dl->VtxBuffer[i].pos;
        p.x = c.x + (p.x - c.x) * k;
        p.y = c.y + (p.y - c.y) * k + 0.6f * st.s * a->press;
    }
}

void install() {
    onItemAdd = hookItemAdd;
    onItemInfo = hookItemInfo;
    ImGui::GetCurrentContext()->TestEngineHookItems = true;
    S().anims.reserve(48);
    S().sparks.reserve(kMaxSparks);
}

}  // namespace surge::fx
