// Apariencia y luces: temas con su miniatura, acento, modos de luz (dibujados con la luz de verdad), respuesta al
// clic, movimiento, contraste y tamano.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/fx/fx.h"
#include "ui/theme/theme.h"

namespace surge {
using namespace theme;
using namespace ui;

namespace {

void section(const char* title, const char* hint = nullptr) {
    ImGui::Spacing();
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted(title);
    ImGui::PopFont();
    if (!hint) return;
    ImGui::SameLine();
    ImGui::TextColored(vec(kText2), "%s", hint);
}

// Contorno de una opcion: el elegido lleva el acento y un halo.
void optionFrame(ImDrawList* dl, ImVec2 a, ImVec2 b, float s, bool selected, unsigned light) {
    if (selected && !fx::light().cfg.highContrast) {
        fx::additive(dl);
        fx::glow(dl, a, b, 9 * s, col(light, currentPalette().light ? 0.40f : 0.50f), 8 * s);
        fx::normal(dl);
    }
    dl->AddRect(a, b, selected ? col(light) : col(kBorder), 8 * s, 0, selected ? 2 * s : 1.0f);
}

// El programa en pequeno con los colores de ese tema.
bool themeCard(const Palette& p, bool selected, ImVec2 size, float s) {
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + size.x, a.y + size.y);
    const bool hit = ImGui::InvisibleButton(p.key, size);
    fx::tintItem(p.accent);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float r = 8 * s, bar = 12 * s, foot = 24 * s;
    dl->AddRectFilled(a, b, col(p.bg), r);
    dl->AddRectFilled(a, ImVec2(b.x, a.y + bar), col(p.panelHi), r, ImDrawFlags_RoundCornersTop);
    dl->AddCircleFilled(ImVec2(a.x + 9 * s, a.y + bar * 0.5f), 3 * s, col(p.accent));
    const unsigned c[3] = {p.accent, p.blue, p.green};
    const float from[3] = {0.02f, 0.22f, 0.08f}, to[3] = {0.66f, 0.98f, 0.52f};
    const float x0 = a.x + 26 * s, w = size.x - 34 * s, top = a.y + bar + 5 * s, row = (size.y - bar - foot - 8 * s) / 3;
    for (int i = 0; i < 3; ++i) {
        const float y = top + float(i) * row;
        dl->AddRectFilled(ImVec2(a.x + 7 * s, y), ImVec2(a.x + 20 * s, y + row - 3 * s), col(p.panelHi), 2 * s);
        dl->AddRectFilled(ImVec2(x0 + w * from[i], y), ImVec2(x0 + w * to[i], y + row - 3 * s), col(mix(p.bg, c[i], 0.75f)), 2 * s);
    }
    dl->AddRectFilled(ImVec2(a.x, b.y - foot), b, col(p.panel), r, ImDrawFlags_RoundCornersBottom);
    dl->AddText(ImVec2(std::floor(a.x + 9 * s), std::floor(b.y - foot * 0.5f - ImGui::GetFontSize() * 0.5f)), col(p.text), p.name);
    optionFrame(dl, a, b, s, selected, p.accent);
    return hit;
}

// Cada modo se dibuja con el motor de luz real: "Con la musica" solo se mueve si suena algo.
bool lightCard(fx::RgbMode mode, const char* name, bool selected, ImVec2 size, float s) {
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + size.x, a.y + size.y);
    const bool hit = ImGui::InvisibleButton(name, size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    fx::LightEngine L = fx::light();
    L.cfg.mode = mode;
    dl->AddRectFilled(a, b, col(kBg), 8 * s);
    const float x0 = a.x + 10 * s, x1 = b.x - 10 * s, base = a.y + size.y - 28 * s;
    const int n = 20;
    const float w = (x1 - x0) / float(n);
    for (int i = 0; i < n; ++i) {
        const float x = x0 + w * float(i), t = (float(i) + 0.5f) / float(n);
        if (mode == fx::RgbMode::Off) {
            dl->AddRectFilled(ImVec2(x, base - 2 * s), ImVec2(x + w, base), col(kTextOff));
            continue;
        }
        const unsigned c = L.colorAt(t);
        const float e = mode == fx::RgbMode::Music ? L.band(std::fabs(t * 2 - 1)) : 0.0f;
        const float h = (3 + 20 * e) * s;
        dl->AddRectFilled(ImVec2(x, base - h), ImVec2(x + w - (mode == fx::RgbMode::Music ? 1.0f : 0.0f), base), col(c));
        fx::additive(dl);
        fx::glowDot(dl, ImVec2(x + w * 0.5f, base - h), 11 * s, col(c, currentPalette().light ? 0.12f : 0.17f));
        fx::normal(dl);
    }
    const ImVec2 ts = ImGui::CalcTextSize(name);
    dl->AddText(ImVec2(std::floor((a.x + b.x - ts.x) * 0.5f), std::floor(b.y - 21 * s)), col(selected ? kText : kText2), name);
    optionFrame(dl, a, b, s, selected, mode == fx::RgbMode::Off || L.off() ? kVioletHi : L.colorAt(0.5f));
    return hit;
}

}  // namespace

void App::drawAppearance() {
    const float s = uiScale();
    if (!beginTool("Apariencia y luces###appearance", &showAppearance_, ImVec2(660 * s, 632 * s), Icon::Spark)) {
        ImGui::End();
        return;
    }
    const float gap = 10 * s, W = ImGui::GetContentRegionAvail().x;
    const int cols = W > 520 * s ? 3 : 2;

    section("Tema");
    const auto& all = palettes();
    for (int i = 0; i < int(all.size()); ++i) {
        if (i % cols) ImGui::SameLine(0, gap);
        const Palette& p = all[size_t(i)];
        if (themeCard(p, settings_.theme == p.key, ImVec2((W - gap * float(cols - 1)) / float(cols), 84 * s), s)) {
            settings_.theme = p.key;
            styleRebuild_ = true;
        }
    }

    section("Color de acento");
    for (const Accent& ac : accents()) {
        const float d = 28 * s;
        if (&ac != &accents().front()) ImGui::SameLine(0, gap);
        const unsigned c = ac.color ? ac.color : currentPalette().accent;
        const ImVec2 a = ImGui::GetCursorScreenPos(), m(a.x + d * 0.5f, a.y + d * 0.5f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, d * 0.5f);
        const bool hit = ImGui::InvisibleButton((std::string("##acc") + ac.key).c_str(), ImVec2(d, d));
        ImGui::PopStyleVar();
        fx::tintItem(c);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddCircleFilled(m, d * 0.36f, col(c));
        if (!ac.color) dl->AddCircleFilled(m, d * 0.14f, col(kPanel));  // "del tema": anillo
        if (settings_.accent == ac.key) dl->AddCircle(m, d * 0.5f - 1, col(kText), 0, 2 * s);
        if (hit) {
            settings_.accent = ac.key;
            styleRebuild_ = true;
        }
        ImGui::SetItemTooltip("%s", ac.name);
    }

    section("Luces RGB", currentPalette().light ? "más contenidas en el tema claro" : nullptr);
    const bool hc = fx::light().cfg.highContrast;
    ImGui::BeginDisabled(hc);
    static const char* kModes[5] = {"Apagadas", "Suaves", "Espectro", "Con la música", "Un color"};
    const int perRow = W > 520 * s ? 5 : 3;
    for (int i = 0; i < 5; ++i) {
        if (i % perRow) ImGui::SameLine(0, gap);
        if (lightCard(fx::RgbMode(i), kModes[i], settings_.rgbMode == i, ImVec2((W - gap * float(perRow - 1)) / float(perRow), 66 * s), s))
            settings_.rgbMode = i;
    }
    ImGui::SetNextItemWidth(settings_.rgbMode == 4 ? W * 0.5f : W);
    float pct = settings_.rgbIntensity * 100.0f;
    if (ui::sliderFloat("##intensidad", &pct, 0.0f, 100.0f, "Intensidad %.0f %%")) settings_.rgbIntensity = pct / 100.0f;
    if (settings_.rgbMode == 4) {
        ImGui::SameLine();
        const ImVec4 v = vec(settings_.rgbColor ? settings_.rgbColor : kViolet);
        float c3[3] = {v.x, v.y, v.z};
        if (ImGui::ColorEdit3("Color de la luz", c3, ImGuiColorEditFlags_NoInputs))
            settings_.rgbColor = (unsigned(c3[0] * 255 + 0.5f) << 16) | (unsigned(c3[1] * 255 + 0.5f) << 8) | unsigned(c3[2] * 255 + 0.5f);
    }
    ImGui::EndDisabled();
    if (hc) ImGui::TextColored(vec(kText2), "El tema de alto contraste usa contornos solidos en lugar de luces.");

    section("Al pulsar");
    static const char* kClicks[3] = {"Nada", "Discreto", "Completo"};
    const bool roomy = W > 520 * s;
    const ImVec2 cb(roomy ? 112 * s : (W - 2 * gap) / 3, 30 * s);
    for (int i = 0; i < 3; ++i) {
        if (i) ImGui::SameLine(0, gap);
        if (chipButton(kClicks[i], settings_.clickFx == i, kViolet, cb)) settings_.clickFx = i;
    }
    if (roomy) ImGui::SameLine(0, gap * 2);
    primaryButton("Pruébalo aquí", ImVec2(ImGui::GetContentRegionAvail().x, 30 * s));
    bool calm = reducedMotion();
    if (ImGui::Checkbox("Reducir movimiento y destellos", &calm)) settings_.reduceMotion = calm ? 1 : 0;
    if (settings_.reduceMotion < 0 && calm) {
        ImGui::SameLine();
        ImGui::TextColored(vec(kText2), "(lo pide tu sistema)");
    }
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextColored(vec(kText2), "Deja las luces quietas y quita ondas, chispas y ventanas animadas. En cualquier modo, la luz nunca da más de tres destellos por segundo.");
    ImGui::PopTextWrapPos();

    section("Lectura");
    const float half = (W - gap) * 0.5f;
    ImGui::SetNextItemWidth(half);
    float cp = settings_.contrast * 100.0f;
    if (ui::sliderFloat("##contraste", &cp, 0.0f, 100.0f, "Contraste %.0f %%")) {
        settings_.contrast = cp / 100.0f;
        styleRebuild_ = true;
    }
    ImGui::SameLine(0, gap);
    char sz[32];
    std::snprintf(sz, sizeof sz, "Tamaño %d %%", int(settings_.uiScale * 100 + 0.5f));
    ImGui::SetNextItemWidth(half);
    if (ImGui::BeginCombo("##tamano", sz)) {
        for (float sc : {0.85f, 1.0f, 1.15f, 1.25f, 1.5f, 1.75f, 2.0f}) {
            char lbl[16];
            std::snprintf(lbl, sizeof lbl, "%d %%", int(sc * 100 + 0.5f));
            if (ImGui::Selectable(lbl, std::fabs(settings_.uiScale - sc) < 0.01f)) {
                settings_.uiScale = sc;
                fontRebuild_ = true;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::End();
}

}  // namespace surge
