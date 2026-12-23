// El dedo: tocar, desplazar con inercia, coger, mantener pulsado y acercar con dos dedos (ui/mobile/touch.*).
#include <algorithm>

#include "test_framework.h"
#include "ui/mobile/touch.h"

using namespace surge::touch;

namespace {
// Un dedo de mentira: mueve el reloj a 60 fotogramas por segundo y apunta todo lo que sale.
struct Hand {
    Fingers f;
    Under under = Under::Page;
    double t = 1;
    std::vector<Act> all;
    void frame(int n = 1) {
        for (int i = 0; i < n; ++i) {
            for (const Act& a : f.step(t, [&](float, float) { return under; })) all.push_back(a);
            t += 1.0 / 60;
        }
    }
    void slide(float x0, float y0, float x1, float y1, int frames) {
        f.down(1, x0, y0, t);
        frame();
        for (int i = 1; i <= frames; ++i) {
            f.move(1, x0 + (x1 - x0) * float(i) / float(frames), y0 + (y1 - y0) * float(i) / float(frames), t);
            frame();
        }
    }
    int count(Act::Kind k) const {
        return int(std::count_if(all.begin(), all.end(), [&](const Act& a) { return a.kind == k; }));
    }
    float sum(float Act::* what) const {
        float s = 0;
        for (const Act& a : all)
            if (a.kind == Act::Pan) s += a.*what;
        return s;
    }
};
}  // namespace

TEST(dedo_un_toque_pulsa_y_suelta) {
    Hand h;
    h.f.down(1, 50, 60, h.t);
    h.f.up(1, h.t + 0.05);  // los dos avisos, en el mismo fotograma
    h.frame(6);
    CHECK(h.all.size() == 4);
    CHECK(h.all[0].kind == Act::Point && h.all[1].kind == Act::Press && h.all[2].kind == Act::Release && h.all[3].kind == Act::Leave);
    CHECK_NEAR(h.all[1].x, 50, 0);
    CHECK(h.f.idle());
}

TEST(dedo_dos_toques_seguidos_son_dos_toques) {
    Hand h;
    for (int i = 0; i < 2; ++i) {
        h.f.down(1, 50, 60, h.t);
        h.f.up(1, h.t);
    }
    h.frame(6);
    CHECK(h.count(Act::Press) == 2 && h.count(Act::Release) == 2 && h.count(Act::Leave) == 1);
}

TEST(dedo_resbalar_un_poco_sigue_siendo_tocar) {
    Hand h;
    h.slide(50, 50, 56, 57, 5);
    h.f.up(1, h.t);
    h.frame(4);
    CHECK(h.count(Act::Press) == 1 && h.count(Act::Pan) == 0);
}

TEST(dedo_deslizar_desplaza_y_nunca_pulsa) {
    for (const Under u : {Under::Page, Under::Canvas}) {
        Hand h;
        h.under = u;
        h.slide(100, 400, 104, 200, 12);
        h.f.up(1, h.t);
        h.frame(120);
        CHECK(h.count(Act::Press) == 0 && h.count(Act::Release) == 0);
        CHECK(h.sum(&Act::dy) < -250);          // lo que se ha movido el dedo y lo que sigue solo
        CHECK_NEAR(h.sum(&Act::dx), 0, 1e-3);   // casi recto: no se va de lado
        CHECK(h.f.idle());
    }
}

TEST(dedo_quieto_antes_de_soltar_no_lanza_nada) {
    Hand h;
    h.slide(100, 400, 100, 300, 10);
    const float moved = h.sum(&Act::dy);
    h.frame(8);
    h.f.up(1, h.t);
    h.frame(60);
    CHECK_NEAR(h.sum(&Act::dy), moved, 1e-3);
}

TEST(dedo_que_para_lo_que_se_mueve_no_pulsa) {
    Hand h;
    h.slide(100, 400, 100, 200, 8);
    h.f.up(1, h.t);
    h.frame(5);
    h.f.down(2, 100, 300, h.t);
    h.frame();
    h.f.up(2, h.t);
    h.frame(30);
    CHECK(h.count(Act::Press) == 0);
    CHECK(h.f.idle());
}

TEST(dedo_deslizador_de_lado_es_suyo_y_de_arriba_abajo_desplaza) {
    Hand side;
    side.under = Under::SlideX;
    side.slide(100, 100, 160, 104, 10);
    side.f.up(1, side.t);
    side.frame(5);
    CHECK(side.count(Act::Press) == 1 && side.count(Act::Release) == 1 && side.count(Act::Pan) == 0);
    // Lo que resbala el dedo hasta que se decide no mueve el mando.
    float last = 0;
    for (const Act& a : side.all)
        if (a.kind == Act::Drag) last = a.x;
    CHECK(last > 140 && last < 151);
    Hand down;
    down.under = Under::SlideX;
    down.slide(100, 100, 104, 160, 10);
    CHECK(down.count(Act::Press) == 0 && down.sum(&Act::dy) > 40);
    Hand tap;  // tocarlo no lo cambia
    tap.under = Under::SlideX;
    tap.f.down(1, 100, 100, tap.t);
    tap.frame(3);
    tap.f.up(1, tap.t);
    tap.frame(3);
    CHECK(tap.count(Act::Press) == 0 && tap.count(Act::Tap) == 1);
}

TEST(dedo_un_tirador_se_coge_al_apoyarlo) {
    Hand h;
    h.under = Under::Grab;
    h.f.down(1, 20, 20, h.t);
    h.frame(2);
    CHECK(h.count(Act::Press) == 1);
    h.f.move(1, 24, 20, h.t);
    h.frame();
    CHECK(h.all.back().kind == Act::Drag && h.all.back().x == 24);
    h.f.up(1, h.t);
    h.frame();
    CHECK(h.count(Act::Release) == 1);
}

TEST(dedo_mantener_pulsado) {
    Hand page;  // en un botón: sus opciones, y no lo pulsa
    page.f.down(1, 10, 10, page.t);
    page.frame(40);
    CHECK(page.count(Act::Hold) == 1);
    page.f.up(1, page.t);
    page.frame(5);
    CHECK(page.count(Act::Press) == 0);
    Hand canvas;  // en la canción: se coge lo que hay y se lleva
    canvas.under = Under::Canvas;
    canvas.f.down(1, 10, 10, canvas.t);
    canvas.frame(20);
    CHECK(canvas.count(Act::Press) == 0);
    canvas.frame(20);
    CHECK(canvas.count(Act::Hold) == 1 && canvas.count(Act::Press) == 1);
    canvas.f.move(1, 90, 14, canvas.t);
    canvas.frame();
    CHECK(canvas.all.back().kind == Act::Drag && canvas.all.back().x == 90);
    canvas.f.up(1, canvas.t);
    canvas.frame(5);
    CHECK(canvas.count(Act::Release) == 1 && canvas.count(Act::Pan) == 0);
}

TEST(dedo_quieto_en_un_deslizador_lo_coge) {
    Hand h;  // apoya el dedo, piensa y luego lo mueve: sigue siendo un deslizador, y nada de menús
    h.under = Under::SlideX;
    h.f.down(1, 100, 50, h.t);
    h.frame(40);
    CHECK(h.count(Act::Press) == 1);
    h.f.move(1, 130, 50, h.t);
    h.frame();
    CHECK(h.all.back().kind == Act::Drag && h.all.back().x == 130);
    h.f.up(1, h.t);
    h.frame(5);
    CHECK(h.count(Act::Release) == 1 && h.count(Act::Tap) == 0);
}

TEST(dedo_acercar_con_dos) {
    Hand h;
    h.under = Under::Canvas;
    h.f.down(1, 100, 200, h.t);
    h.frame(2);
    h.f.down(2, 200, 200, h.t);
    h.frame();
    for (int i = 1; i <= 10; ++i) {
        h.f.move(1, 100 - 5 * float(i), 200, h.t);
        h.f.move(2, 200 + 5 * float(i), 200, h.t);
        h.frame();
    }
    float zoom = 1;
    for (const Act& a : h.all)
        if (a.kind == Act::Zoom) zoom *= a.dx;
    CHECK_NEAR(zoom, 2, 1e-3);
    CHECK_NEAR(h.sum(&Act::dx), 0, 1e-3);
    // Al levantar uno, el otro sigue desplazando y nada salta.
    h.all.clear();
    h.f.up(2, h.t);
    h.frame();
    h.f.move(1, 60, 200, h.t);
    h.frame();
    CHECK_NEAR(h.sum(&Act::dx), 10, 1e-3);
    h.f.up(1, h.t + 0.2);
    h.frame(20);
    CHECK(h.count(Act::Press) == 0 && h.f.idle());
}

TEST(dedo_un_segundo_dedo_no_suelta_lo_cogido) {
    Hand h;
    h.under = Under::Grab;
    h.f.down(1, 10, 10, h.t);
    h.frame(2);
    h.f.down(2, 200, 200, h.t);
    h.f.up(2, h.t);
    h.frame(3);
    CHECK(h.count(Act::Release) == 0);
    h.f.up(1, h.t);
    h.frame();
    CHECK(h.count(Act::Release) == 1);
}

TEST(dedo_que_se_queda_el_sistema_no_pulsa) {
    Hand h;
    h.f.down(1, 10, 10, h.t);
    h.frame(2);
    h.f.lost(h.t);
    h.f.up(1, h.t);
    h.frame(5);
    CHECK(h.count(Act::Press) == 0 && h.f.idle());
}

TEST(dedo_teclas_con_varios_a_la_vez) {
    Hand h;
    h.under = Under::Keys;
    h.f.down(1, 10, 10, h.t);
    h.frame(2);
    h.f.down(2, 50, 10, h.t);
    h.frame();
    CHECK(h.f.keys().size() == 2);
    h.f.move(2, 70, 10, h.t);
    h.frame();
    CHECK(h.f.keys()[1].x == 70);
    h.f.up(1, h.t);
    h.frame();
    CHECK(h.f.keys().size() == 1 && h.f.keys()[0].id == 2);
    h.f.up(2, h.t);
    h.frame(5);
    CHECK(h.f.keys().empty() && h.f.idle() && h.count(Act::Press) == 0);
}

TEST(dedo_en_una_regla_de_lado_se_recorre_y_quieto_marca) {
    Hand slide;
    slide.under = Under::Ruler;
    slide.slide(100, 20, 160, 22, 10);
    slide.f.up(1, slide.t);
    slide.frame(5);
    CHECK(slide.count(Act::Press) == 1 && slide.count(Act::Drag) > 0 && slide.count(Act::Hold) == 0 && slide.count(Act::Pan) == 0);
    Hand hold;
    hold.under = Under::Ruler;
    hold.f.down(1, 100, 20, hold.t);
    hold.frame(40);
    CHECK(hold.count(Act::Hold) == 1 && hold.count(Act::Press) == 1);  // y a partir de aquí, lo que se arrastra es un trozo
    Hand tap;
    tap.under = Under::Ruler;
    tap.f.down(1, 100, 20, tap.t);
    tap.f.up(1, tap.t);
    tap.frame(5);
    CHECK(tap.count(Act::Press) == 1 && tap.count(Act::Tap) == 0);
}
