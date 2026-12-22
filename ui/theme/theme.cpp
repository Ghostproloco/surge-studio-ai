#include "ui/theme/theme.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>

namespace surge::theme {

ImU32 col(unsigned rgb, float alpha) {
    return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, int(alpha * 255.0f + 0.5f));
}

ImVec4 vec(unsigned rgb, float alpha) {
    return ImVec4(((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, alpha);
}

unsigned mix(unsigned a, unsigned b, float t) {
    auto ch = [&](int sh) {
        float x = float((a >> sh) & 0xFF), y = float((b >> sh) & 0xFF);
        return unsigned(x + (y - x) * t + 0.5f) & 0xFF;
    };
    return (ch(16) << 16) | (ch(8) << 8) | ch(0);
}

const std::vector<Palette>& palettes() {
    // key, nombre, claro, bg, bg2, panel, panelHi, border, borderHi, text, text2, textOff,
    // acento, acentoHi, azul, cian, verde, rojo, ambar, rosa
    static const std::vector<Palette> p = {
        {"midnight", "SURGE Midnight", false, 0x090B10, 0x10131A, 0x151923, 0x1B202C, 0x282F3E, 0x414B60, 0xF3F6FC,
         0xA3ACC0, 0x79849C, 0x8A63FF, 0xA78BFF, 0x3E94FF, 0x32D8E9, 0x34D995, 0xFF4664, 0xF5B950, 0xEA69B0},
        {"carbon", "SURGE Carbon", false, 0x0A0A0C, 0x121214, 0x18181B, 0x202024, 0x2E2E33, 0x4A4A52, 0xF4F4F6,
         0xA8A8B0, 0x7C7C86, 0x8A63FF, 0xA78BFF, 0x3E94FF, 0x32D8E9, 0x34D995, 0xFF4664, 0xF5B950, 0xEA69B0},
        {"violet", "SURGE Violet", false, 0x0C0915, 0x130F1F, 0x1A1529, 0x221B35, 0x342A4D, 0x51436F, 0xF5F2FD,
         0xB0A6C8, 0x857BA0, 0x9B70FF, 0xBA9CFF, 0x4C95FF, 0x3AD6EA, 0x34D995, 0xFF4F70, 0xF5B950, 0xEE72BC},
        {"ocean", "SURGE Ocean", false, 0x07101A, 0x0C1724, 0x112032, 0x16283D, 0x23384F, 0x37557A, 0xEFF6FC,
         0x9DB3C8, 0x70879E, 0x32D8E9, 0x7FE7F2, 0x3E94FF, 0x5FE3F0, 0x34D995, 0xFF4664, 0xF5B950, 0xEA69B0},
        {"light", "SURGE Studio Light", true, 0xE6E9F0, 0xF3F5F9, 0xFFFFFF, 0xE4E8F0, 0xC6CDDA, 0x8E98AD, 0x141821,
         0x465065, 0x687288, 0x6A45E8, 0x5333CC, 0x1F6FE0, 0x0B8FA3, 0x10955F, 0xD62845, 0xA86C12, 0xC23C8A},
        {"contrast", "Alto contraste", false, 0x000000, 0x000000, 0x0B0B0B, 0x1C1C1C, 0x9A9A9A, 0xFFFFFF, 0xFFFFFF,
         0xE6E6E6, 0xBDBDBD, 0xB49BFF, 0xD7CBFF, 0x6FB6FF, 0x5FF0FF, 0x4CFFA8, 0xFF6B85, 0xFFD166, 0xFF8BCB},
    };
    return p;
}

const std::vector<Accent>& accents() {
    static const std::vector<Accent> a = {
        {"", "Del tema", 0},          {"violet", "Violeta SURGE", 0x8A63FF}, {"cyan", "Cian", 0x32D8E9},
        {"blue", "Azul", 0x3E94FF},   {"green", "Verde", 0x34D995},          {"pink", "Rosa vocal", 0xEA69B0},
        {"amber", "Ámbar", 0xF5B950},
    };
    return a;
}

// Contraste entre dos colores, de 1 (iguales) a 21 (blanco y negro): la medida de WCAG.
static float contrastRatio(unsigned a, unsigned b) {
    const auto light = [](unsigned c) {
        const auto lin = [](unsigned v) {
            const float x = float(v & 0xFF) / 255.0f;
            return x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f);
        };
        return 0.2126f * lin(c >> 16) + 0.7152f * lin(c >> 8) + 0.0722f * lin(c);
    };
    const float x = light(a), y = light(b);
    return (std::max(x, y) + 0.05f) / (std::min(x, y) + 0.05f);
}

static const Palette* gCurrent = nullptr;

const Palette& currentPalette() { return gCurrent ? *gCurrent : palettes().front(); }

std::string setPalette(const std::string& key, const std::string& accentKey, float contrast) {
    const Palette* p = &palettes().front();
    for (auto& x : palettes())
        if (key == x.key) p = &x;
    gCurrent = p;
    const float c = contrast < 0 ? 0.0f : (contrast > 1 ? 1.0f : contrast);
    kBg = p->bg;
    kBg2 = p->bg2;
    kPanel = p->panel;
    kPanelHi = p->panelHi;
    kBorder = mix(p->border, p->borderHi, 0.6f * c);
    kBorderHi = mix(p->borderHi, p->text, 0.4f * c);
    kText = p->text;
    kText2 = mix(p->text2, p->text, 0.5f * c);
    kTextOff = mix(p->textOff, p->text2, 0.6f * c);
    kViolet = p->accent;
    kVioletHi = p->accentHi;
    for (auto& a : accents())
        if (!accentKey.empty() && accentKey == a.key && a.color) {
            kViolet = a.color;
            kVioletHi = p->light ? mix(a.color, 0x000000, 0.18f) : mix(a.color, 0xFFFFFF, 0.25f);
        }
    kBlue = p->blue;
    kCyan = p->cyan;
    kGreen = p->green;
    kRed = p->red;
    kYellow = p->yellow;
    kPink = p->pink;
    return p->key;
}

unsigned displayBg() { return currentPalette().light ? kPanel : mix(kBg, 0x000000, 0.35f); }
unsigned textOnAccent() { return currentPalette().light ? 0xFFFFFF : 0x0B0D12; }

Fonts& fonts() {
    static Fonts f;
    return f;
}

void loadFonts(const std::string& assetsDir, float scale) {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    static const ImWchar ranges[] = {
        0x0020, 0x00FF,  // Latin basico + Latin-1 (n, tildes, O con barra)
        0x0100, 0x017F,  // Latin extendido A
        0x2010, 0x2027,  // guiones, comillas, punto medio, puntos suspensivos
        0x20AC, 0x20AC,  // euro
        0x2190, 0x2193,  // flechas
        0x2212, 0x2212,  // signo menos
        0x221E, 0x221E,  // infinito
        0,
    };
    namespace fs = std::filesystem;
    const fs::path dir = fs::path(std::u8string(reinterpret_cast<const char8_t*>(assetsDir.c_str()))) / "fonts";
    auto load = [&](const char* file, float size) -> ImFont* {
        fs::path p = dir / file;
        std::error_code ec;
        if (!fs::exists(p, ec)) return nullptr;
        ImFontConfig cfg;
        cfg.OversampleH = cfg.OversampleV = scale >= 1.9f ? 1 : 2;  // en alta densidad no hace falta
        cfg.PixelSnapH = false;
        std::u8string u8 = p.u8string();
        return io.Fonts->AddFontFromFileTTF(reinterpret_cast<const char*>(u8.c_str()), size, &cfg, ranges);
    };
    Fonts& f = fonts();
    f.regular = load("Inter-Regular.ttf", 15.0f * scale);
    if (!f.regular) {
        ImFontConfig cfg;
        cfg.SizePixels = 13.0f * scale;
        f.regular = io.Fonts->AddFontDefault(&cfg);
    }
    f.semibold = load("Inter-SemiBold.ttf", 15.0f * scale);
    f.title = load("Inter-SemiBold.ttf", 40.0f * scale);
    f.mono = load("JetBrainsMono-Medium.ttf", 14.0f * scale);
    f.monoLarge = load("JetBrainsMono-Medium.ttf", 21.0f * scale);
    if (!f.semibold) f.semibold = f.regular;
    if (!f.title) f.title = f.regular;
    if (!f.mono) f.mono = f.regular;
    if (!f.monoLarge) f.monoLarge = f.regular;
    io.FontDefault = f.regular;
}

void applyStyle(float scale) {
    ImGuiStyle st;
    if (currentPalette().light)
        ImGui::StyleColorsLight(&st);
    else
        ImGui::StyleColorsDark(&st);
    st.WindowRounding = 10.0f;
    st.ChildRounding = 8.0f;
    st.FrameRounding = 6.0f;
    st.PopupRounding = 10.0f;
    st.GrabRounding = 3.0f;
    st.TabRounding = 6.0f;
    st.ScrollbarRounding = 6.0f;
    st.WindowBorderSize = 1.0f;
    st.FrameBorderSize = 1.0f;
    st.WindowPadding = ImVec2(8, 8);
    st.FramePadding = ImVec2(8, 4);
    st.ItemSpacing = ImVec2(6, 5);
    st.ItemInnerSpacing = ImVec2(5, 4);
    st.ScrollbarSize = 9.0f;
    st.GrabMinSize = 5.0f;
    st.TabBarBorderSize = 1.0f;
    st.DockingSeparatorSize = 2.0f;
    st.WindowMenuButtonPosition = ImGuiDir_None;

    ImVec4* c = st.Colors;
    c[ImGuiCol_Text] = vec(kText);
    c[ImGuiCol_TextDisabled] = vec(kTextOff);
    c[ImGuiCol_WindowBg] = vec(kBg2);
    c[ImGuiCol_ChildBg] = vec(kBg2, 0.0f);
    c[ImGuiCol_PopupBg] = vec(kPanel, 0.99f);
    c[ImGuiCol_Border] = vec(kBorder);
    c[ImGuiCol_BorderShadow] = vec(0, 0);
    c[ImGuiCol_FrameBg] = vec(kBg);
    c[ImGuiCol_FrameBgHovered] = vec(kPanelHi);
    c[ImGuiCol_FrameBgActive] = vec(mix(kPanelHi, kViolet, 0.18f));
    c[ImGuiCol_TitleBg] = vec(kPanel);
    c[ImGuiCol_TitleBgActive] = vec(kPanelHi);
    c[ImGuiCol_TitleBgCollapsed] = vec(kBg);
    c[ImGuiCol_MenuBarBg] = vec(kBg);
    c[ImGuiCol_ScrollbarBg] = vec(kBg2, 0.0f);
    c[ImGuiCol_ScrollbarGrab] = vec(kBorder);
    c[ImGuiCol_ScrollbarGrabHovered] = vec(mix(kBorder, kText2, 0.3f));
    c[ImGuiCol_ScrollbarGrabActive] = vec(kViolet);
    c[ImGuiCol_CheckMark] = vec(kVioletHi);
    c[ImGuiCol_SliderGrab] = vec(kVioletHi);
    c[ImGuiCol_SliderGrabActive] = vec(kVioletHi);
    // Con un borde muy claro (alto contraste) el boton salia gris medio y se leia peor que en los demas temas.
    const float lift = contrastRatio(kText2, mix(kPanelHi, kBorder, 0.7f)) < 5.0f ? 0.3f : 1.0f;
    c[ImGuiCol_Button] = vec(mix(kPanelHi, kBorder, 0.7f * lift));
    c[ImGuiCol_ButtonHovered] = vec(mix(kPanelHi, kBorder, 0.95f * lift));
    c[ImGuiCol_ButtonActive] = vec(mix(kPanelHi, kBorder, 0.45f * lift));
    c[ImGuiCol_Header] = vec(mix(kPanel, kViolet, 0.22f));
    c[ImGuiCol_HeaderHovered] = vec(mix(kPanel, kViolet, 0.32f));
    c[ImGuiCol_HeaderActive] = vec(mix(kPanel, kViolet, 0.45f));
    c[ImGuiCol_Separator] = vec(kBorder);
    c[ImGuiCol_SeparatorHovered] = vec(kViolet);
    c[ImGuiCol_SeparatorActive] = vec(kVioletHi);
    c[ImGuiCol_ResizeGrip] = vec(kBorder, 0.5f);
    c[ImGuiCol_ResizeGripHovered] = vec(kViolet, 0.7f);
    c[ImGuiCol_ResizeGripActive] = vec(kVioletHi);
    c[ImGuiCol_Tab] = vec(kBg);
    c[ImGuiCol_TabHovered] = vec(mix(kPanel, kViolet, 0.3f));
    c[ImGuiCol_TabSelected] = vec(kPanel);
    c[ImGuiCol_TabSelectedOverline] = vec(kViolet);
    c[ImGuiCol_TabDimmed] = vec(kBg);
    c[ImGuiCol_TabDimmedSelected] = vec(kBg2);
    c[ImGuiCol_TabDimmedSelectedOverline] = vec(kBorder);
    c[ImGuiCol_DockingPreview] = vec(kViolet, 0.5f);
    c[ImGuiCol_DockingEmptyBg] = vec(kBg);
    c[ImGuiCol_PlotLines] = vec(kCyan);
    c[ImGuiCol_PlotHistogram] = vec(kViolet);
    c[ImGuiCol_TableHeaderBg] = vec(kPanel);
    c[ImGuiCol_TableBorderStrong] = vec(kBorder);
    c[ImGuiCol_TableBorderLight] = vec(mix(kBorder, kBg2, 0.5f));
    c[ImGuiCol_TableRowBgAlt] = vec(kPanel, 0.35f);
    c[ImGuiCol_TextSelectedBg] = vec(kViolet, 0.35f);
    c[ImGuiCol_DragDropTarget] = vec(kCyan);
    c[ImGuiCol_NavCursor] = vec(kViolet);
    c[ImGuiCol_ModalWindowDimBg] = vec(0x000000, currentPalette().light ? 0.30f : 0.55f);
    if (currentPalette().light) {
        c[ImGuiCol_FrameBg] = vec(kPanelHi);
        c[ImGuiCol_FrameBgHovered] = vec(mix(kPanelHi, kViolet, 0.12f));
        c[ImGuiCol_Button] = vec(kPanelHi);
        c[ImGuiCol_ButtonHovered] = vec(mix(kPanelHi, kViolet, 0.18f));
        c[ImGuiCol_ButtonActive] = vec(mix(kPanelHi, kViolet, 0.32f));
        c[ImGuiCol_Header] = vec(mix(kPanel, kViolet, 0.14f));
        c[ImGuiCol_HeaderHovered] = vec(mix(kPanel, kViolet, 0.22f));
        c[ImGuiCol_HeaderActive] = vec(mix(kPanel, kViolet, 0.32f));
    }

    st.ScaleAllSizes(scale);
    ImGui::GetStyle() = st;
}

}  // namespace surge::theme
