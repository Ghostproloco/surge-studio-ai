# Inventario de licencias

Todas las dependencias permiten uso comercial y distribución en un programa de código cerrado.
Los textos completos están en `licenses/` y se copian junto al ejecutable.

| Componente | Versión | Uso | Licencia | Obligaciones |
|---|---|---|---|---|
| Dear ImGui (rama docking) | 1.91.9 | Interfaz | MIT | Conservar aviso de copyright |
| SDL2 | 2.30.11 | Ventana, entrada, OpenGL | zlib | Ninguna obligatoria (se agradece mención) |
| miniaudio | 0.11.26 | E/S de audio, decodificación WAV/FLAC/MP3 | Dominio público o MIT-0 (a elegir) | Parche propio en el backend Web Audio (ver abajo) |
| nlohmann/json | 3.11.3 | Proyecto y ajustes JSON | MIT | Conservar aviso |
| Inter | 4.1 | Tipografía de la interfaz | SIL OFL 1.1 | No vender la fuente por separado; conservar licencia |
| JetBrains Mono | 2.304 | Tipografía numérica | SIL OFL 1.1 | Igual que Inter |
| mingw-w64 runtime (libgcc, libstdc++, winpthreads) | del compilador | Ejecutable Windows (enlazado estático) | GPL con excepción de runtime / MIT-ZPL | Sin obligaciones para el programa |

Los decodificadores de MP3 (dr_mp3) y FLAC (dr_flac) van incluidos en miniaudio bajo la misma
licencia. Las patentes de MP3 expiraron en 2017.

## Descartados y por qué
- **JUCE**: AGPLv3 o licencia comercial de pago. No se usa.
- **ASIO SDK (Steinberg)**: gratuito pero con licencia propia que hay que aceptar y que no
  permite redistribuir el SDK. Pendiente de decisión del propietario; el soporte ASIO queda
  marcado como pendiente. WASAPI cubre la v0.1.
- **VST3 SDK**: disponible con licencia MIT desde 2025 (comprobar versión en la fase 9 antes de integrarlo).
- **FFmpeg**: LGPL/GPL según compilación; evitado de momento para no condicionar la distribución.

## Voice Lab (futuro)
Los paquetes de Python (PyTorch BSD-3, NumPy BSD-3, etc.) se instalarán en un entorno aislado
en el equipo del usuario, no se distribuyen dentro del instalador. Cada modelo base que se
utilice se añadirá aquí con su licencia antes de integrarlo.

## Algoritmos de los efectos SURGE (v0.4)
Implementación propia, sin código de terceros. Se usan fórmulas y constantes publicadas:
- Coeficientes de los filtros biquad: "Audio EQ Cookbook" de Robert Bristow-Johnson (fórmulas de
  dominio público).
- Afinación de la reverb (longitudes de los filtros peine y pasatodo, separación estéreo y escalas):
  las de Freeverb, de Jezar at Dreampoint, publicado como dominio público.

## Contenido propio
Iconos vectoriales, tema visual y logotipo dibujados en código por el proyecto (sin recursos de terceros).

### Parche local de miniaudio (backend Web Audio)

`third_party/miniaudio/miniaudio.h` lleva un cambio marcado con `SURGE STUDIO PATCH`, solo en el
código JavaScript del backend Web Audio (versión web): en modo dúplex el nodo de audio se conecta a
la salida desde el principio (antes, sin permiso de micrófono no sonaba nada), el micrófono se pide
sin cancelación de eco, supresión de ruido ni control automático de ganancia, el estado del permiso
queda en `window.miniaudioCaptureState` y al cerrar el dispositivo se libera el micrófono. La
licencia de miniaudio permite modificarlo sin condiciones.

