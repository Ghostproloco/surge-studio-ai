# SURGE STUDIO AI

**Tu estudio. Tu voz. Tu sonido.**

Estación de trabajo de audio digital (DAW) nativa para producción vocal, de SURGERAPS.
Hecho por **RICJURAM STUDIOS**. Versión actual: **1.0.0**. Todo lo que aún no funciona aparece
en la aplicación marcado como **PENDIENTE**; no hay botones de adorno ni resultados simulados.

## Qué hace (v1.0)

- Motor de audio en tiempo real (sin bloqueos ni reservas de memoria en el hilo de audio).
- Importar WAV, FLAC y MP3 (botón, arrastrar y soltar, navegador interno, "Abrir con").
  Los originales nunca se modifican; al guardar se copian a `Audio/Originals` del proyecto.
- Playlist multipista con formas de onda reales, zoom hasta muestra, ajuste a cuadrícula,
  mover, recortar, dividir, duplicar, fundidos, bucle, marcadores.
- Edición en grupo (v0.2): selección múltiple (Ctrl/Mayús + clic, recuadro, Ctrl+A), mover,
  copiar/cortar/pegar y empujar con flechas; crossfades automáticos al solapar clips;
  automatización de volumen por pista.
- Grabación (v0.3): entrada de audio (dúplex), pista armada (botón R), medidor de entrada,
  monitorización por software, metrónomo con cuenta previa, tomas en WAV de 32 bits que se
  escriben al disco mientras se graba, una toma por vuelta en loop y elección de toma
  (comping por partes dividiendo). Latencia de ida y vuelta **medida** con ráfagas de ruido y
  compensada al colocar la toma (si no se ha medido, se dice y no se compensa).
- Mezclador: volumen, panorama, mute, solo, polaridad, medidores de pico con retención.
- Efectos SURGE (v0.4): EQ paramétrico, compresor, de-esser, puerta, reverb, delay, saturación y
  limitador propios, en inserciones de pista, bus y master (hasta 8 por cadena); buses con salida
  de pistas y envíos antes/después del fader; editor con medidor de reducción de ganancia y curva
  del EQ; cadena de voz básica en un clic. Mismo resultado en reproducción y exportación.
- Deshacer / rehacer (500 pasos), revisiones REVnn, autoguardado de recuperación.
- Exportación WAV 16/24 bits (dither TPDF) o 32 bits float, o FLAC 16/24 bits sin pérdida, mezcla o pistas por separado (sin el máster, para mezclarlas fuera),
  con verificación posterior (reabre el archivo y comprueba duración, canales, frecuencia y nivel)
  e informe de pico, True Peak (sobremuestreo 4x), LUFS integrados (BS.1770-4) y RMS.
- Paleta de comandos internos (Ctrl+K), los mismos que usa SURGE PRODUCER.
- Voice Lab (v0.5, escritorio): conversión de voz **local** de un clip con modelos RVC v1/v2 propios o
  autorizados. El motor (Python aislado + PyTorch) se instala desde el panel con confirmación; el
  resultado va a una pista nueva debajo de la original (que no se toca) con comparación A/B. Ningún
  audio sale del equipo. Sin probar todavía con un modelo RVC real (ver `KNOWN_ISSUES.md`).
- Voice Lab (v0.6, escritorio): **entrenamiento local** de modelos de voz propios o autorizados
  (declaración obligatoria): audio desde clips, pistas, archivos o carpetas; dataset con limpieza e
  informe de minutos útiles; entrenamiento con progreso real, pausa y reanudación; exportación a
  `.surgevoice` (y `.pth` + `.index`). En CPU es lento (horas). Sin probar todavía con una voz real.
- SURGE TUNE (v0.7, también en la web): efecto **Afinación automática** en tiempo real (tonalidad,
  escala, velocidad, cantidad; latencia compensada) y ventana **SURGE TUNE** para afinar nota a nota
  un clip de voz: ver la altura cantada, mover notas, llevarlas a la escala, aplanar el vibrato,
  detectar la tonalidad y comparar A/B. El original no se toca; el resultado se guarda en
  `Audio/Edited`. Probado con voces sintéticas, todavía no con voces reales.
- Restauración (v0.8, también en la web): ventana **Restaurar audio** para limpiar un clip: ruido de fondo
  (perfil automático o de un tramo), clics y chasquidos, zumbido de la red (50/60 Hz, con detección) y picos
  recortados por saturación. El original no se toca; A/B y deshacer; se guarda en `Audio/Edited`.
- Letras (v0.8, también en la web): escribir o importar `.lrc`/`.txt`, sincronizar verso a verso mientras suena
  la canción, exportar `.lrc`/`.txt` y **Apuntador** con la letra en grande para grabar.
- Separar pistas (v0.8, escritorio): voz, batería, bajo y otros (o voz y acompañamiento) con IA local
  (HTDemucs); cada parte va a una pista nueva. El modelo se baja la primera vez del servidor oficial, con su
  huella comprobada; la licencia de sus pesos no está clara (ver `LICENSES.md`).
- Instrumentos y MIDI (v0.9, también en la web): pistas de instrumento con **SURGE Synth** (sustractivo, 16 voces)
  o **Sampler** (una muestra por el teclado), clips MIDI, **piano roll** (dibujar, mover, alargar, cuantizar,
  copiar/pegar, transponer, velocidad), el teclado del ordenador como piano (también para grabar notas) e
  importar/exportar archivos `.mid`.
- Plugins VST3 (v0.9, escritorio): efectos VST3 en las inserciones de pista, bus y master, con editor genérico
  de parámetros, estado guardado en el proyecto, deshacer y latencia compensada. La búsqueda no ejecuta los
  plugins. Pendiente: su ventana propia, instrumentos VST3 y aislarlos en otro proceso.
- Mastering (v1.0, también en la web): **limitador true peak** (techo medido entre muestras, 2 ms de anticipación) y
  **mastering automático** para Streaming (−14 LUFS), Apple Music (−16), Fuerte (−9) o Podcast (−16) con techo
  −1 dBTP: EQ de subgraves y corrección tonal suave, compresor de pegamento y limitador; tabla antes/después y A/B.
- Exportar **MP3** (v1.0, escritorio): 320 kb/s, V0 o 192 kb/s con el codificador LAME (LGPL, biblioteca aparte),
  verificado tras escribir.
- **SURGE PRODUCER** (v1.0, también en la web): pídelo con palabras en español ("produce la canción", "sube la voz
  2 dB y ponle reverb", "masteriza para Spotify", "exporta en mp3"). Enseña el plan, lo ejecuta al confirmar con los
  comandos internos y se deshace de una vez. **Mezcla automática**: cadena de voz, bus de reverb y
  equilibrio medido para que la voz se entienda, sin tocar lo que ya estaba bien, y después mastering. Sin internet: intérprete propio, nada sale del equipo.
- Instalador de Windows (v1.0): por usuario, sin permisos de administrador, con desinstalador que no toca tus
  proyectos. Sin firma digital todavía.

## Versión web (navegador y móvil)

La misma aplicación compilada a WebAssembly: `legendcourt.com/surge/` (portada) y
`legendcourt.com/surge/app/` (la app). Guarda proyectos y audio en el navegador y no envía
nada a ningún servidor. Se compila con `tools/build_web.sh` (ver `docs/BUILD.md`).

## Compilar

Requisitos: CMake 3.20+, Ninja, compilador C++20.

```bash
# Linux (necesita libsdl2-dev, libgl1-mesa-dev, libasound2-dev)
cmake --preset linux-release
cmake --build --preset linux-release
./build/linux/surge_tests          # pruebas automatizadas
./build/linux/SurgeStudio

# Windows x64 desde Linux (mingw-w64; SDL2 incluido en third_party)
cmake --preset windows-release
cmake --build --preset windows-release
tools/build_lame.sh win            # codificador MP3 (LGPL), biblioteca aparte
tools/package_windows.sh           # crea dist/SurgeStudioAI-1.0.0-Portable-x64.zip
tools/build_installer.sh           # crea dist/SurgeStudioAI-1.0.0-Setup-x64.exe (necesita nsis)
```

En Windows con Visual Studio 2022 también se puede abrir la carpeta con CMake; hace falta
el paquete de desarrollo de SDL2 para MSVC (ver `docs/BUILD.md`).

## Documentación

- `DEVELOPMENT_STATE.md` – estado real: qué está hecho, comprobado y pendiente.
- `ROADMAP.md` – fases hasta la 1.0 y lo que queda.
- `CHANGELOG.md`, `KNOWN_ISSUES.md`.
- `docs/AUDIO_ENGINE.md` – diseño del motor; `docs/VOICE_LAB.md` – Voice Lab: estado, seguridad y plan.
- `LICENSES.md` – inventario de dependencias y licencias.
- `AGENTS.md` – normas para quien continúe el desarrollo.

## Privacidad

Funciona en local. No envía audio, grabaciones, modelos ni estadísticas a ningún servidor.
Lo único que se descarga de internet es el motor de voz, solo si se pide instalarlo, y el modelo de
separación de pistas la primera vez que se separa (la app dice antes qué baja y de dónde).
La telemetría está desactivada y no hay claves de API en el código. SURGE PRODUCER funciona sin
internet (no usa ningún servicio de inteligencia artificial externo).
