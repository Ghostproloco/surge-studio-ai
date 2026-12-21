# Estado del desarrollo

**Versión:** 0.1.0 · **Fecha:** 21-12-2026 · **Plataformas:** Windows 11 x64 (prioridad), Linux.

## Implementado en la v0.1
| Área | Detalle |
|---|---|
| Motor de audio | miniaudio (WASAPI/DirectSound/Pulse/ALSA, nulo si no hay salida); callback sin bloqueos; grafo inmutable publicado por puntero atómico; carga de CPU y sobrecargas reales |
| Importación | WAV/FLAC/MP3; botón, arrastrar y soltar (varios archivos conservan su orden), navegador interno, línea de comandos ("Abrir con"); decodificación en segundo plano con progreso real; rol de pista deducido del nombre |
| Playlist | Formas de onda reales (caché multinivel, zoom hasta muestra), regla de compases, rejilla, ajuste (Alt lo desactiva), mover entre pistas, recortar, dividir, duplicar, eliminar, fundidos con asas, bucle (Mayús+arrastrar en la regla), marcadores, seguir cursor, menús contextuales, renombrar |
| Mezclador | Volumen (fader dB), panorama, mute, solo, polaridad, medidores de pico con retención, master con RMS y saturación |
| Inspector | Propiedades de clip (posición, ganancia, fundidos, silencio, origen) y de pista (nombre, tipo, color, volumen, panorama, altura, estado) |
| Proyecto | Formato `.surge` (JSON v1) con carpetas estándar; rutas relativas y absolutas; escritura atómica; 20 copias de seguridad; copia de medios a `Audio/Originals`; revisiones REVnn; autoguardado de recuperación cada minuto y detección de cierre inesperado |
| Historial | Deshacer/rehacer (500 pasos) con nombres de acción, panel de historial |
| Exportación | WAV 16/24 (TPDF) y float 32; proyecto, bucle o clip; pistas por separado; normalización opcional; verificación tras escribir; pico, True Peak 4x, LUFS integrados, RMS; aviso de saturación real |
| Comandos | 27 comandos internos (`project.*`, `track.*`, `clip.*`, `transport.*`, `mixer.*`, `history.*`, `render.export`, `audio.analyze`) en la paleta Ctrl+K |
| Voice Lab | Diagnóstico real de Python/PyTorch/GPU sin red; biblioteca de modelos (solo lista) |
| Interfaz | Tema propio, 4 espacios de trabajo (Producción, Edición, Mezcla, Voice Lab) + guardar los propios, tamaño de interfaz 85–200 %, pantalla de inicio, primer arranque con aviso de privacidad, monitor del sistema con exportación de diagnóstico |

## Comprobado (con resultado real)
- `surge_tests` (Linux): **42 pruebas, 0 fallos** (renderizador, motor, WAV 16/24/float, LUFS de referencia -23, true peak, proyecto con rutas en español y espacios, proyecto movido, medio ausente, archivo corrupto, rotación de copias, consolidación, historial).
- Aplicación Linux bajo Xvfb (OpenGL por software llvmpipe, backend de audio nulo): primer arranque, importación de 4 archivos (WAV 44,1 kHz estéreo, WAV 48 kHz mono, FLAC, MP3 con "í" en el nombre), reproducción con medidores, dividir y mover con ajuste, comando `track.set_volume -3`, guardar (copia los 4 medios), reabrir, recuperación tras cierre forzado, exportación de mezcla y de pistas por separado con verificación, cambio de espacio de trabajo, diagnóstico de Voice Lab. Capturas en `docs/screenshots/` (generadas con audio sintético).
- Archivo exportado comprobado aparte con Python: 48 kHz, 24 bits, 2 canales, 1 024 000 muestras (21,333 s) — coincide con el proyecto.
- Compilación cruzada Windows x64 (mingw-w64 13, posix): `SurgeStudio.exe` y `surge_tests.exe` sin avisos; dependencias del .exe: solo DLL del sistema + `SDL2.dll` incluido.

- **Versión web** (Chromium sin pantalla, WebGL por software): carga en < 1 s en local; PC 1440×900: primer arranque, importar 3 WAV con el selector del navegador, reproducir con medidores, guardar, exportar (descarga comprobada con Python: 48 kHz, 24 bits, 2 canales, 1 024 000 muestras, pico −1,2 dBFS) y recargar la página conservando ajustes y proyecto reciente. Emulación de iPhone 13 (toques reales de Chromium): inicio en una columna, desplazamiento con un dedo, importar, distribución "Movil", reproducir, pellizco (zoom), desplazamiento con dos dedos y menú.
- Página pública `legendcourt.com/surge/` servida en local: abre la app en PC y móvil sin errores; el ZIP de Windows se descarga y su SHA-256 coincide.

## NO comprobado
- **Versión web en iPhone y Android reales** (Safari de iOS, Chrome de Android), teclado en pantalla y audio real del móvil.
- **No se ha ejecutado en Windows real** (ni el .exe ni `surge_tests.exe`; Wine no arranca en el contenedor de desarrollo).
- **Sin hardware de audio real**: no se ha escuchado el resultado ni medido la latencia; WASAPI sin probar.
- Diálogos nativos de abrir/guardar (Windows y zenity en Linux) sin probar; se probó el camino alternativo.
- Escalado HiDPI en Windows, monitores múltiples, rendimiento con GPU real.
- Proyectos grandes (más de ~10 pistas o audio de más de 10 minutos).

## Rendimiento medido (contenedor, CPU compartida, render por software)
- Exportación de 21,3 s estéreo con 4 pistas: 0,48 s incluyendo verificación y medición de sonoridad (≈ 44x tiempo real).
- Exportación por pistas: 0,85–1,3 s por pista con la interfaz en marcha.
- Memoria del proceso: ~164 MB con el proyecto de prueba (la mayor parte es el render OpenGL por software).
- Carga DSP en reproducción: 0 % mostrado (por debajo de la resolución del indicador).

## v0.2.0 (21-12-2026)
Hecho: selección múltiple (Ctrl/Mayús + clic, recuadro, Ctrl+A, Esc), mover en grupo, copiar/cortar/pegar,
empujar con flechas, borrar/dividir/duplicar/silenciar en grupo, menú "Edición de clips", pulsación larga
táctil = menú contextual, submenús desplegables en táctil/pantalla estrecha, exportar FLAC 16/24 bits, crossfades automáticos, automatización de volumen por pista.
Comprobado: 46 pruebas unitarias (4 nuevas de edición en grupo) sin fallos; en Linux (Xvfb) Ctrl+A, recuadro,
Ctrl+clic, mover en grupo un compás, flechas, copiar y pegar en el cursor; en la web con emulación de iPhone 13
la pulsación larga abre el menú del clip, Copiar, y Pegar desde el menú "Edición de clips".
FLAC: 5 pruebas (ida y vuelta bit a bit a 16/24 bits, valores extremos, mono, frecuencia sin código, bloque
corto, compresión, mismas muestras que el WAV); ffmpeg (decodificador independiente) valida CRC y el MD5 de
STREAMINFO; exportación real desde la app (3 pistas, 21,3 s, FLAC 24 bits: 2,56 MB frente a 6,1 MB en WAV), verificada.
Automatización: 3 pruebas (rampa en dB, silencio, mismo resultado por bloques de 97 muestras, orden y
límites de puntos, guardar/abrir); en Linux (Xvfb) añadir, arrastrar, borrar con doble clic y clic derecho,
deshacer; en la web con emulación de iPhone 13: botón A, añadir puntos tocando, borrar manteniendo el dedo,
pulsación larga en zona vacía abre el menú sin crear punto.
Web 0.2.0 en Chromium (PC 1440x900): importar 3 WAV, exportar FLAC 24 bits y descargarlo: mismo archivo
que en escritorio (2 560 180 bytes), ffmpeg valida CRC y MD5, pico −1,2 dBFS, media −14,2 dB.
Windows: compila (MinGW, sin avisos) y se empaqueta `SurgeStudioAI-0.2.0-Portable-x64.zip`
(SHA-256 93e8f508…4526); las pruebas del .exe NO se ejecutaron (Wine no arranca en el contenedor).
NO comprobado: móvil real, Windows real.

## Pendiente inmediato (v0.2)
Ver `ROADMAP.md`. Falta:
remuestreador de alta calidad, prueba en Windows real.
