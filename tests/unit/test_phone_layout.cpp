// El reparto de la pantalla del teléfono (ui/mobile/phone_layout.*).
#include "test_framework.h"
#include "ui/mobile/phone_layout.h"

using namespace surge::phone;

namespace {
bool inside(const Box& b, float w, float h, const Insets& in) {
    return b.x0 >= in.left && b.x1 <= w - in.right && b.y0 >= in.top && b.y1 <= h && b.w() >= 0 && b.h() >= 0;
}
bool apart(const Box& a, const Box& b) { return a.h() <= 0 || b.h() <= 0 || a.w() <= 0 || b.w() <= 0 || a.x1 <= b.x0 || b.x1 <= a.x0 || a.y1 <= b.y0 || b.y1 <= a.y0; }
}  // namespace

TEST(telefono_o_tableta) {
    CHECK(fits(390, 844));
    CHECK(fits(844, 390));
    CHECK(fits(360, 640));
    CHECK(!fits(820, 1180));
    CHECK(!fits(1180, 820));
    CHECK(!fits(744, 1133));  // el iPad más pequeño
}

TEST(telefono_nada_se_pisa_ni_se_sale) {
    const struct {
        float w, h;
        Insets in;
    } screens[] = {{390, 844, {47, 0, 34, 0, 0}}, {360, 640, {}}, {844, 390, {0, 47, 21, 47, 0}}, {390, 844, {47, 0, 34, 0, 380}}, {844, 390, {0, 47, 21, 47, 250}}, {320, 568, {20, 0, 0, 0, 0}}};
    for (const auto& s : screens)
        for (const float notice : {0.0f, 90.0f})
            for (const bool bars : {true, false}) {
                const Layout r = layout(s.w, s.h, s.in, 1, bars, notice);
                const Box all[] = {r.top, r.body, r.notice, r.play, r.nav};
                for (const Box& a : all) {
                    CHECK(inside(a, s.w, s.h, s.in));
                    for (const Box& b : all)
                        if (&a != &b) CHECK(apart(a, b));
                }
                CHECK(r.body.h() >= 40);
                if (s.in.keyboard > 0) CHECK(r.body.y1 <= s.h - s.in.keyboard);
                if (s.in.keyboard == 0 && bars) CHECK(r.nav.h() >= 44 && r.nav.w() >= 44);
                if (s.in.keyboard == 0 && !bars) CHECK(r.nav.h() <= 0 || r.nav.w() <= 0);
            }
}

TEST(telefono_deja_sitio_a_la_barra_de_inicio) {
    const Layout r = layout(390, 844, {47, 0, 34, 0, 0}, 1);
    CHECK(r.nav.y1 <= 844 - 34);
    CHECK(r.top.y0 >= 47);
    CHECK(r.play.y1 <= r.nav.y0);
    CHECK(r.body.h() > 540);
}
