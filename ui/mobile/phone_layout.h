#pragma once
// El reparto de la pantalla del teléfono, con los huecos que pide el aparato (la muesca, la barra de inicio) y el teclado.
// Solo cuentas, sin pantalla: tiene pruebas.

namespace surge::phone {

struct Box {
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    float w() const { return x1 - x0; }
    float h() const { return y1 - y0; }
};

// Lo que no se puede usar de cada lado. 'keyboard': lo que tapa el teclado con su tira de botones, desde abajo (0: no está).
struct Insets {
    float top = 0, right = 0, bottom = 0, left = 0, keyboard = 0;
    bool operator==(const Insets&) const = default;
};

struct Layout {
    bool land = false;  // apaisado
    Box top;     // la canción, deshacer, guardar y sacarla; apaisado, también el transporte
    Box body;    // lo que se está haciendo
    Box notice;  // los avisos: con su sitio, para que no tapen ningún botón
    Box play;    // el transporte (apaisado, vacío)
    Box nav;     // lo principal, abajo; apaisado, a la izquierda
};

bool fits(float w, float h);  // esta pantalla es de teléfono (y no de tableta)
// 'bars': hay una canción abierta, y con ella el transporte y la barra de abajo. 'notice': lo que ocupan los avisos.
Layout layout(float w, float h, const Insets& in, float scale, bool bars = true, float notice = 0);

}  // namespace surge::phone
