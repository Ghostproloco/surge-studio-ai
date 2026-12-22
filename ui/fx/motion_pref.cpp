// Preferencia de "menos movimiento" del sistema: se respeta mientras no se elija otra cosa en Apariencia y luces.
#include "ui/fx/fx.h"

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace surge::fx {

bool systemReducedMotion() {
#if defined(__EMSCRIPTEN__)
    return EM_ASM_INT({ return window.matchMedia && window.matchMedia('(prefers-reduced-motion: reduce)').matches ? 1 : 0; }) != 0;
#elif defined(_WIN32)
    BOOL animated = TRUE;  // Configuracion > Accesibilidad > Efectos visuales > Efectos de animacion
    return SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animated, 0) != 0 && animated == FALSE;
#else
    return false;
#endif
}

}  // namespace surge::fx
