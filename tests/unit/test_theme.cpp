// Temas 1.4: claves, acento y contraste legible (WCAG) en todas las paletas.
#include <cmath>

#include "test_framework.h"
#include "ui/theme/theme.h"

using namespace surge::theme;

namespace {
double lum(unsigned rgb) {
    auto ch = [](unsigned v) {
        double c = v / 255.0;
        return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * ch((rgb >> 16) & 0xFF) + 0.7152 * ch((rgb >> 8) & 0xFF) + 0.0722 * ch(rgb & 0xFF);
}
double ratio(unsigned a, unsigned b) {
    double x = lum(a), y = lum(b);
    return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
}
}  // namespace

TEST(tema_claves_y_respaldo) {
    CHECK(palettes().size() == 6);
    for (auto& p : palettes()) CHECK(setPalette(p.key, "", 0.0f) == p.key);
    CHECK(setPalette("no-existe", "", 0.0f) == "midnight");
    CHECK(kBg == 0x090B10);
    CHECK(!currentPalette().light);
    CHECK(setPalette("light", "", 0.0f) == "light");
    CHECK(currentPalette().light);
    setPalette("midnight", "", 0.0f);
}

TEST(tema_acento_elegido) {
    setPalette("midnight", "cyan", 0.0f);
    unsigned cyan = 0;
    for (auto& a : accents())
        if (std::string(a.key) == "cyan") cyan = a.color;
    CHECK(cyan != 0);
    CHECK(kViolet == cyan);
    setPalette("midnight", "", 0.0f);
    CHECK(kViolet == 0x8A63FF);
}

TEST(tema_contraste_legible_en_todas_las_paletas) {
    for (auto& p : palettes()) {
        setPalette(p.key, "", 0.0f);
        // Texto principal y secundario sobre fondo y paneles: AA (4.5:1).
        for (unsigned bg : {kBg, kBg2, kPanel, kPanelHi}) {
            CHECK(ratio(kText, bg) >= 7.0);
            CHECK(ratio(kText2, bg) >= 4.5);
        }
        // Reloj del transporte y texto sobre el acento.
        CHECK(ratio(kText, displayBg()) >= 7.0);
        CHECK(ratio(textOnAccent(), kViolet) >= 3.0);
        // El contraste extra nunca empeora el texto secundario.
        double base = ratio(kText2, kPanel);
        setPalette(p.key, "", 1.0f);
        CHECK(ratio(kText2, kPanel) >= base);
    }
    CHECK(ratio(0xFFFFFF, 0x000000) > 20.9);
    setPalette("midnight", "", 0.0f);
}
