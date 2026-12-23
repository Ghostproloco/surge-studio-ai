#include "ui/mobile/phone_layout.h"

#include <algorithm>

namespace surge::phone {

bool fits(float w, float h) { return std::min(w, h) < 600; }

Layout layout(float w, float h, const Insets& in, float s, bool bars, float notice) {
    Layout r;
    r.land = w > h;
    const float x1 = w - in.right, y0 = in.top;
    float x0 = in.left, y1 = h - in.bottom;
    if (in.keyboard > 0) {
        // Escribiendo, todo lo de abajo se quita: queda lo que se escribe, justo encima del teclado.
        y1 = h - in.keyboard;
        r.top = {x0, y0, x1, y0 + (r.land ? 0 : 46 * s)};  // apaisado no hay sitio ni para el título
        r.nav = r.play = {x0, h, x1, h};
    } else if (r.land) {
        const float rail = bars ? 66 * s : 0;
        r.nav = {x0, y0, x0 + rail, y1};
        r.play = {x1, y0, x1, y0};  // va arriba, con la canción
        x0 += rail;
        r.top = {x0, y0, x1, y0 + 48 * s};
        y1 = h - in.bottom * 0.6f;  // la barra de inicio es fina: basta con no pegarse a ella
    } else {
        const float nav = bars ? 54 * s : 0, play = bars ? (h < 700 ? 60 : 68) * s : 0;
        r.top = {x0, y0, x1, y0 + 50 * s};
        r.nav = {x0, y1 - nav, x1, y1};
        r.play = {x0, r.nav.y0 - play, x1, r.nav.y0};
        y1 = r.play.y0;
    }
    r.body = {x0, r.top.y1, x1, std::max(y1, r.top.y1 + 40 * s)};
    notice = std::min(notice, r.body.h() * 0.5f);
    r.notice = {r.body.x0, r.body.y1 - notice, r.body.x1, r.body.y1};
    r.body.y1 -= notice;
    return r;
}

}  // namespace surge::phone
