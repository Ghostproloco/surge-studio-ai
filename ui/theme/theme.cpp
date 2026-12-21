#include "ui/theme/theme.h"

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
    ImGui::StyleColorsDark(&st);
    st.WindowRounding = 4.0f;
    st.ChildRounding = 3.0f;
    st.FrameRounding = 3.0f;
    st.PopupRounding = 4.0f;
    st.GrabRounding = 2.0f;
    st.TabRounding = 3.0f;
    st.ScrollbarRounding = 3.0f;
    st.WindowBorderSize = 1.0f;
    st.FrameBorderSize = 1.0f;
    st.WindowPadding = ImVec2(8, 8);
    st.FramePadding = ImVec2(7, 4);
    st.ItemSpacing = ImVec2(6, 5);
    st.ItemInnerSpacing = ImVec2(5, 4);
    st.ScrollbarSize = 11.0f;
    st.GrabMinSize = 9.0f;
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
    c[ImGuiCol_TitleBg] = vec(kBg);
    c[ImGuiCol_TitleBgActive] = vec(kBg);
    c[ImGuiCol_TitleBgCollapsed] = vec(kBg);
    c[ImGuiCol_MenuBarBg] = vec(kBg);
    c[ImGuiCol_ScrollbarBg] = vec(kBg2, 0.0f);
    c[ImGuiCol_ScrollbarGrab] = vec(kBorder);
    c[ImGuiCol_ScrollbarGrabHovered] = vec(mix(kBorder, kText2, 0.3f));
    c[ImGuiCol_ScrollbarGrabActive] = vec(kViolet);
    c[ImGuiCol_CheckMark] = vec(kVioletHi);
    c[ImGuiCol_SliderGrab] = vec(kViolet);
    c[ImGuiCol_SliderGrabActive] = vec(kVioletHi);
    c[ImGuiCol_Button] = vec(mix(kPanelHi, kBorder, 0.7f));
    c[ImGuiCol_ButtonHovered] = vec(mix(kPanelHi, kViolet, 0.25f));
    c[ImGuiCol_ButtonActive] = vec(mix(kPanelHi, kViolet, 0.45f));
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
    c[ImGuiCol_ModalWindowDimBg] = vec(0x000000, 0.55f);

    st.ScaleAllSizes(scale);
    ImGui::GetStyle() = st;
}

}  // namespace surge::theme
