# Estado del desarrollo

**Versión:** 1.0.0 publicada; en desarrollo 1.12.0-alpha.1 (rama `development/surge-2.0`, ver `SURGE_2_PROGRESS.md`) · **Fecha:** 22-12-2026 · **Plataformas:** Windows 11 x64 (prioridad), Linux.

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

## v0.3.0 (21-12-2026) — Grabación
Hecho: entrada dúplex con elección de dispositivo (escritorio) o micrófono del navegador (web, sin
cancelación de eco ni control automático de ganancia), pista armada (botón R, Inspector), medidor de
entrada, monitorización por software, metrónomo y cuenta previa (0/1/2 compases), grabación a WAV float 32
escrito mientras se graba, toma como clip con deshacer, una toma por vuelta en loop, elección de toma en el
Inspector y división de todas las tomas a la vez para combinar partes, medición de latencia de ida y vuelta
con ráfagas de ruido y compensación con la latencia medida (solo si coincide la configuración), tarjeta
"Grabar mi voz" en el inicio, menú Grabación y 4 comandos nuevos.
Comprobado:
- 69 pruebas unitarias, 0 fallos (13 nuevas: cola SPSC, captura completa desde la posición de inicio, nada
  sin reproducir, cuenta previa sin avance ni captura, metrónomo en cada tiempo y acento, monitorización y
  medidor de entrada, latencia con retardo simulado + ruido + polaridad invertida, sin señal = no medida,
  latencia a través del motor con bucle simulado, reparto de tomas sin/con loop, grupo de tomas y elección,
  WAV incremental legible antes de cerrar y exacto al cerrar, y una toma con metrónomo por un bucle de
  1501 muestras que cae en la muestra exacta de cada tiempo con bloques de 256, 333 y 1024). Guardar/abrir
  conserva el grupo y número de toma.
- Bucle real de audio (PulseAudio, sumidero nulo → monitor) fuera de la app: latencia 897 muestras
  (búfer 256) y 3585 (búfer 1024), idéntica en 3 mediciones; grabación con cuenta previa empieza en 0 sin
  pérdidas.
- App Linux (Xvfb + PulseAudio): tarjeta "Grabar mi voz", Audio y dispositivos con entrada "Monitor of
  Bucle", Medir latencia = 74,7 ms (3585 muestras, igual que fuera de la app), Ctrl+R con metrónomo y cuenta
  previa → clip "Voz - toma 1" con la latencia compensada; los clics quedan en los tiempos (en el archivo,
  a +131 muestras porque PulseAudio cambió su latencia durante la toma: ver arriba); loop de 4 compases
  durante ~33 s → 5 tomas (4 completas + 1 parcial), suena la última completa, elegir la toma 2 y deshacer.
- Web (Chromium, micrófono simulado): PC 1440×900 y emulación de iPhone 13: permiso "ok", medidor de
  entrada, grabar con el botón rojo (móvil) y con Ctrl+R (PC; no recarga la página), toma creada.
- Windows: compila sin avisos y se empaqueta `SurgeStudioAI-0.3.0-Portable-x64.zip`
  (SHA-256 77e7d459…2488). Las pruebas del .exe NO se ejecutaron (Wine no arranca en el contenedor).
NO comprobado: hardware real (micrófono, interfaz, WASAPI), Windows real, iPhone/Android reales, Safari.

## v0.4.0 (21-12-2026) — Efectos SURGE, inserciones, envíos y buses
Hecho: 8 efectos propios (EQ paramétrico, compresor, de-esser, puerta, reverb, delay, saturación, limitador
de pico de muestra), hasta 8 inserciones por pista, bus y master con orden, puenteo con fundido de 10 ms y
suavizado de parámetros (30 ms), envíos pre/post fader a buses (hasta 8 por pista, 32 buses), salida de
pista a bus, buses con reverb o delay en un paso, "Cadena de voz básica", editor de efectos con curva del EQ
y medidor de reducción de ganancia, guardado de proyecto formato 2 (formato 1 si no se usan efectos), cola
de efectos al exportar el proyecto completo y 5 comandos nuevos. Ver `docs/AUDIO_ENGINE.md`.
Comprobado:
- 98 pruebas unitarias, 0 fallos (29 nuevas: transparencia del EQ plano, pico de +6 dB a 1 kHz, paso alto
  −3 dB en el corte y < −45 dB a 50 Hz, compresor −17,5 dB ±0,7 con su reducción, de-esser 14 kHz −14 dB ±1
  y 200 Hz intacto, puerta, techo exacto del limitador, ecos del delay en la muestra exacta y sincronía a
  90 bpm, reverb con cola estéreo y pre-retardo, armónicos de la saturación sin DC, independencia del tamaño
  de bloque bit a bit en los 8 efectos y en la mezcla completa, envíos/buses/mute/salida/master, guardar y
  abrir).
- App Linux (Xvfb + PulseAudio): cadena de voz añadida desde "+ FX", bus con reverb y envío desde el
  Inspector; reproduciendo, el medidor del bus se mueve y el compresor muestra −8,7 dB de reducción;
  la curva del EQ sigue a los deslizadores; exportación con cola de reverb (21,333 s + 1,67 s, últimos
  0,2 s a −129 dB) y verificación correcta.
- Web (Chromium, micrófono simulado): PC 1440×900 (cadena de voz con Ctrl+K, bus con reverb, reducción de
  ganancia en vivo, sin errores en la página) y emulación de iPhone 13 (grabar una toma, "+ FX" → cadena de
  voz, abrir el editor; se corrigió que la ventana se salía de la pantalla).
- Windows: compila sin avisos y se empaqueta `SurgeStudioAI-0.4.0-Portable-x64.zip`
  (SHA-256 d2371db0…cae1). Las pruebas del .exe NO se ejecutaron (Wine no arranca en el contenedor).
Rendimiento: 32 pistas × 5 efectos + 2 buses + 3 en el master: 5,7 veces tiempo real en un núcleo
(17,5 % de un núcleo Xeon a 2,1 GHz).
NO comprobado: hardware real, Windows real, iPhone/Android reales, Safari, consumo de CPU en el móvil.

## v0.5.0 (21-12-2026) — Voice Lab: conversión de voz local
Hecho: trabajador Python en proceso aparte (`ai/worker`) con implementación propia de HuBERT, RMVPE y el
sintetizador RVC v1/v2; instalación del motor desde la app (venv aislado, versiones fijadas, solo binarios,
modelos base con SHA-256 fijado), carga segura de modelos, inspección de modelos e índices, conversión de un
clip con progreso y cancelación, pista nueva debajo con la misma configuración, original en silencio, A/B y
deshacer; 3 comandos nuevos. Detalle en `docs/VOICE_LAB.md`.
Comprobado:
- 106 pruebas C++, 0 fallos (8 nuevas de Voice Lab: versión de Python, búsqueda de Python, líneas del
  trabajador, ejecución con resultado/cancelación/fallo, instalación en 4 pasos con su marca, desinstalar solo
  su carpeta, petición e índices, pista convertida).
- 14 pruebas Python, 0 fallos (12 sin modelos base + 2 con ellos): atención relativa frente a una versión
  directa, fuente senoidal a 220 Hz, carga de 6 configuraciones de modelo, rechazo de archivos erróneos, un
  `.pth` y un pickle con código no se ejecutan, WAV, mezcla RMS, F0 a escala, duración exacta y resultado
  determinista, audio largo en dos trozos, mezcla con índice, RMVPE con vibrato, trabajador de punta a punta.
- HuBERT propio frente a `transformers`: 1,1e-5 / 1,2e-5 de diferencia máxima. RMVPE: 1,0–1,4 cents de error
  mediano con señales sintéticas.
- App Linux (Xvfb + PulseAudio): instalación real del motor desde el panel (1,5 min; 6 GB en Linux), elegir
  modelo (pesos aleatorios) e índice, casilla de permiso, convertir 21,3 s (34 s en CPU), pista nueva con la
  original en silencio, A/B, deshacer, cancelar a medias (sin restos ni proceso colgado), desinstalar (los
  modelos y conversiones se conservan).
- Web (Chromium, PC y emulación de iPhone 13): la tarjeta dice "Solo en la app de PC" y Voice Lab explica por
  qué; sin errores nuevos en la página.
- Windows: compila sin avisos y se empaqueta `SurgeStudioAI-0.5.0-Portable-x64.zip`
  (SHA-256 12802780…0726). El .exe NO se ejecutó (Wine no arranca en el contenedor).
Rendimiento: 20 s de voz con un modelo v2 40k de tamaño real: 16,3 s en 4 núcleos de CPU compartidos.
NO comprobado: **ningún modelo RVC real** (calidad sin comprobar), Windows real (`py -3.x`, instalación,
conversión), GPU, iPhone/Android reales.

## v0.6.0 (21-12-2026) — Voice Lab: dataset y entrenamiento
Hecho: pestaña "Entrenar" en Voice Lab con entrenamientos guardados en `Documentos/SURGE STUDIO AI/Entrenamientos
de voz/<nombre>` (copia de las fuentes, nunca se tocan los originales); declaración de permiso obligatoria al
crear; fuentes desde el clip o la pista seleccionados, archivos o carpeta; preparación del dataset (cortes en
silencios, trozos de 3–4 s, recorte de trozos saturados, normalización, separación entrenar/validar, informe de
minutos útiles y avisos); entrenamiento RVC v2 propio (generador + discriminador multiperiodo, mismas pérdidas
y optimizador que el procedimiento público, partiendo de los preentrenados con SHA-256 fijado) con progreso
real por paso, ETA, gráficas por paso y por época, validación (distancia mel) en cada época, pausa/reanudar
exacta desde punto de control, cierre de la app con entrenamiento en curso = pausa guardada; exportar a
`.surgevoice` (manifiesto + pesos safetensors + índice + declaración) y copia `.pth` + `.index`; los
`.surgevoice` se usan en Convertir con su índice incluido. Detalle en `docs/VOICE_LAB.md`.
Comprobado:
- 109 pruebas C++, 0 fallos (3 nuevas: eventos del trabajador, duraciones legibles, carpeta y peticiones de
  entrenamiento).
- 38 pruebas Python, 0 fallos y 0 omitidas con modelos base y preentrenados (24 nuevas: weight norm, mel,
  pérdidas, dataset con silencios/saturación/normalización, bucle de entrenamiento, pausa y reanudación
  idénticas bit a bit, índice, safetensors y `.surgevoice`, trabajador de punta a punta, preentrenados reales).
- Línea de comandos con los preentrenados 40k reales en CPU: dataset de 71,4 s → 64,7 s útiles (22 trozos);
  2 épocas con pausa y reanudación (~5 s por paso); validación 0,347 → 0,302; exportar (`.surgevoice` 65 MB,
  índice de 3 220 vectores) y convertir 32,5 s con el índice incluido.
- App Linux (Xvfb + PulseAudio): crear entrenamiento con declaración, añadir pista seleccionada y archivos,
  preparar dataset con progreso (28 trozos, aviso de menos de 10 minutos), entrenar 3 épocas con gráficas,
  pausar y reanudar, exportar, convertir un clip con el modelo exportado (pista nueva, A/B), salir con el
  entrenamiento en marcha (se pausa y guarda en 3–6 s) y al volver a abrir aparece "Reanudar" con 3 de 6
  épocas. Captura en `docs/screenshots/v0.6_voice_lab_entrenar.png` (datos sintéticos).
- Pantalla de inicio: "Entrenar mi voz" y "Convertir una voz" abren el espacio Voice Lab en su pestaña (antes
  Voice Lab podía quedar detrás de la Playlist).
- Web (Chromium): versión 0.6.0, la tarjeta de entrenamiento dice "Solo en la app de PC"; sin errores nuevos (los
  avisos de "AudioContext is closed" al pulsar Empezar ya salían en la 0.5, ver KNOWN_ISSUES 44).
- Windows: compila sin avisos y se empaqueta `SurgeStudioAI-0.6.0-Portable-x64.zip`
  (SHA-256 9e486a50…213b). El .exe NO se ejecutó (Wine no arranca en el contenedor).
Rendimiento: CPU compartida de 4 núcleos, lote 4: ~5 s por paso por línea de comandos, 16–21 s por paso dentro
de la app (la interfaz con render por software comparte la CPU). Punto de control: 1,3 GB.
NO comprobado: **calidad de una voz entrenada con datos reales** (solo voces sintéticas y pocas épocas), GPU
(CUDA), Windows real, preentrenados 32k/48k (no se descargaron en el contenedor; solo se usó el de 40k), diálogos nativos de abrir archivos/carpeta.

## v0.7.0 (21-12-2026) — SURGE TUNE: detección de tono y afinación
Hecho (todo en C++ propio, también en la web):
- Detección de tono YIN (65–1000 Hz, un análisis cada 5 ms) con limpieza de saltos de octava y huecos, división
  en notas (soporta vibrato y legato), escalas (cromática, mayor, menor natural y armónica, pentatónicas),
  nombres en español (Do, Re… / "La menor") y estimación de la tonalidad (perfiles de Krumhansl-Kessler).
- Desplazamiento de tono TD-PSOLA en tiempo real y sin conexión: conserva la duración y la voz (formantes) en
  saltos pequeños; las partes sin tono pasan intactas.
- Efecto de inserción **Afinación automática**: tonalidad, escala, velocidad de corrección (0–400 ms), cantidad y
  mezcla; muestra la nota que entra y la que sale durante la reproducción. Latencia fija de 36 ms a 48 kHz,
  **compensada** al reproducir y exportar (los clips de esa pista se leen por adelantado y la cadena se ceba al
  saltar); al puentearlo no se desalinea.
- Ventana **SURGE TUNE** (menú Ventanas, clic derecho en un clip > "Afinar con SURGE TUNE" o comando
  `view.tune`): rejilla de notas con las de la escala resaltadas, curva cantada (gris) y corregida (violeta),
  notas como bloques; arrastrar (ajusta a semitonos; con Alt, libre), doble clic = a la escala, flechas ±1
  semitono (Alt ±10 cents), "Notas a la escala", "Restablecer", Cantidad, Aplanar vibrato, Transición, detectar
  tonalidad, A/B con el original y "Quitar afinación". Todo se deshace. Sigue al clip elegido en la Playlist.
- El audio afinado es un derivado: se calcula en segundo plano a partir de los datos guardados en el clip (el
  original nunca se toca), se escribe en `Audio/Edited` al guardar y, si falta, se vuelve a calcular al abrir.
  Mientras se calcula una edición suena la versión anterior.
Comprobado:
- 128 pruebas C++, 0 fallos (19 nuevas: detección en senos y voces sintéticas de 70 a 932 Hz, silencio y ruido,
  notas con vibrato y legato, octavas, escalas y nombres, tonalidad, curva, PSOLA con latencia fija, exacto sin
  tono, transparente sin cambio, cambio de tono con duración, efecto en escala, velocidad y vibrato,
  compensación en la mezcla, coste; modelo del clip afinado, guardar/abrir, región alineada).
- Detección: error ≤ 3 cents (también a 44,1 y 96 kHz). PSOLA sin cambio: 144,7 dB de relación señal/error;
  cambios de tono exactos a 0,0 cents; nivel ±1,3 dB. Efecto: lleva la nota a la escala con 0,0 cents de error;
  vibrato de 28 cents → 7,6 (rápido) / 28,9 (lento). Compensación: error máximo 3e-8 con bloques de 1024 y 333;
  puenteado: 0.
- App Linux (Xvfb + PulseAudio) con una voz sintética desafinada (+40, +35, +25 y +31 cents): analizar, "Notas a
  la escala", arrastrar Mi4 a Fa4, deshacer y rehacer, A/B, quitar afinación, reproducir, guardar y volver a
  abrir sin el WAV afinado (se recalcula). El WAV guardado, medido aparte con un detector independiente:
  57,42→57,01, 60,33→60,04, 62,26→62,05 y 64,31→64,99 (la nota movida a Fa4). Efecto en la mezcla: muestra
  "Entra Do4 (+14 cents) -> sale Do4" al reproducir. Captura en `docs/screenshots/v0.7_surge_tune.png`.
- Web (Chromium, 1440×900): versión 0.7.0; importar la voz con el selector del navegador, clic derecho >
  "Afinar con SURGE TUNE", "Notas a la escala" → "Suena: afinado". Sin errores nuevos (siguen los 2 de
  "AudioContext is closed", KNOWN_ISSUES 44).
- Windows: compila sin avisos y se empaqueta `SurgeStudioAI-0.7.0-Portable-x64.zip`
  (SHA-256 9692d570…27b7). El .exe NO se ejecutó (Wine no arranca en el contenedor).
Rendimiento: analizar 20 s de voz, 0,10 s; afinar 20 s sin conexión, 0,03 s; efecto en tiempo real, 0,6 % de un
núcleo.
NO comprobado: **con una voz real grabada** (solo voces sintéticas), escuchado en altavoces, Windows real, web
en móvil real.

## v0.8.0 (21-12-2026) — Restauración, letras y separación de pistas
Hecho:
- **Restaurar audio** (C++ propio, también en la web): reducción de ruido (sustracción espectral; perfil
  automático o del tramo en bucle), quitar clics (predicción lineal + interpolación LSAR), quitar zumbido de
  50/60 Hz (detección y muescas sin desfase) y reparar saturación (polinomio local prudente). Ventana con
  informe, A/B, "Quitar restauración" y deshacer; los ajustes van en el clip y el audio restaurado es un
  derivado calculado en segundo plano (como TUNE), escrito en `Audio/Edited` al guardar. TUNE afina sobre lo
  restaurado; un clip afinado no deja cambiar su restauración (aviso en la ventana).
- **Letras** (también en la web): editor, importar `.lrc`/`.txt` (botón o arrastrar), sincronizar verso a verso
  con "Marcar" o Intro, saltar y ajustar tiempos, exportar `.lrc`/`.txt`; se guardan en el `.surge`.
  **Apuntador**: la letra en grande siguiendo la reproducción.
- **Separar pistas** (escritorio): comando `separate` del motor de IA con HTDemucs (código MIT incluido; pesos
  descargados del servidor oficial con huella fijada, carga sin código y aviso de licencia antes de bajar).
  4 pistas o voz + acompañamiento; cada parte va a una pista nueva con su tipo y color; el clip original se
  silencia; deshacer; progreso y cancelación.
Comprobado:
- **143 pruebas C++, 0 fallos** (15 nuevas): restauración (FFT, ruido 15,7 dB menos conservando la voz, clics
  20 de 20 con la peor reparación a 49,1 dB y nada tocado en señal limpia, zumbido 13,7 → 35,3 dB de relación,
  saturación con 440 tramos y 19,1 dB menos de error en una voz con formantes recortada al 130 %, coste); clip
  restaurado (A/B, quitar, con afinación, guardar/abrir, archivo entero estéreo con progreso y cancelación:
  fondo 18,1 dB más bajo); letras (LRC con varias marcas, BOM y CRLF, texto plano, línea actual, proyecto);
  separación (petición, lectura del resultado, colocación de pistas, modelo presente).
- **Python**: pruebas de separación con un HTDemucs diminuto en el formato oficial (carga segura igual que el
  original, huella o clase no permitida rechazadas sin ejecutar nada, troceado con solape, mono a 48 kHz,
  orden `separate` de punta a punta en 4 y 2 pistas, constantes iguales en C++ y Python) y **con el modelo
  oficial descargado** (huella 8726e21a…, que coincide con el nombre del archivo): habla real de LibriSpeech
  con bajo y batería sintéticos → voz 16,5 dB (−13,7 dB en la mezcla), bajo 28,4 dB, batería 26,4 dB, suma
  31,8 dB. Suite completa del trabajador: **45 pruebas, 0 fallos, ninguna saltada** (con los modelos base, el preentrenado de 40k y el modelo oficial de separación).
- App Linux (Xvfb): **Restaurar** una voz sintética sucia (ruido, 25 clics, zumbido 50 Hz): Detectar → 50 Hz;
  "25 clics reparados"; frente a la voz limpia la relación señal/ruido pasa de 14,6 a 27,4 dB, el fondo de
  −35,4 a −55,7 dBFS y el nivel de la voz cambia −0,22 dB; A/B, deshacer/rehacer, guardar (WAV en
  `Audio/Edited` y bloque `restore` en el `.surge`), reabrir sin el WAV (se recalcula), TUNE sobre lo restaurado
  y aviso al restaurar un clip afinado. **Letras**: escribir, sincronizar con Intro durante la reproducción
  (0,87/1,96/3,39/4,42 s), apuntador, exportar `.lrc`, guardar en el proyecto. **Separar pistas**: el motor
  antiguo se detecta como desactualizado y se actualiza desde Voice Lab (solo baja `einops`); aviso de licencia
  antes de la primera descarga; descarga real del modelo con progreso (huella correcta); 4 pistas creadas
  debajo (voz, batería, bajo, otros) con el original silenciado; deshacer y rehacer; segunda separación sin
  aviso y sin pisar archivos; el WAV temporal se borra. Capturas en `docs/screenshots/v0.8_restaurar.png`, `v0.8_apuntador.png` y `v0.8_separar_pistas.png`. Voz separada medida aparte: 14,5 dB (8,4 dB sin
  corregir el retraso de 1 muestra del remuestreo al importar 44,1→48 kHz, ver KNOWN_ISSUES 4).
- Web (Chromium, 1440×900): versión 0.8.0; Restaurar → "25 clics reparados" y "Suena: restaurado"; Letras:
  importar un `.lrc` (BOM, CRLF, doble marca) → 4 líneas, exportar `.lrc` y descargarlo (contenido correcto);
  Separar pistas muestra "Solo en la app de escritorio". Sin errores nuevos (siguen los 2 de "AudioContext is
  closed", KNOWN_ISSUES 44).
- Windows: compila sin avisos y se empaqueta `SurgeStudioAI-0.8.0-Portable-x64.zip` (SHA-256 3ddf72ed…77e3;
  sin modelos ni audio; incluye el código de Demucs y `licenses/Demucs-MIT.txt`). El empaquetado olvidaba la
  carpeta `demucs`: corregido, y el trabajador sacado del ZIP separó una canción de prueba en 2 pistas (con el
  Python de Linux). El .exe NO se ejecutó (Wine no arranca en el contenedor).
Rendimiento (CPU del contenedor, 4 núcleos): restaurar 60 s estéreo a 48 kHz con todo activado, 2,9 s (21×
tiempo real); solo ruido 1,5 s; clics 0,9 s; zumbido 0,4 s; saturación 0,02 s. Separar 60 s: 24,3 s (2,5×
tiempo real). Descarga del modelo: 84 MB una vez.
NO comprobado: grabaciones reales con ruido/clics/saturación, **canciones reales** para la separación (solo
habla real con instrumentos sintéticos), GPU, Windows real, móvil real, escuchado en altavoces.

## v0.9.0 (21-12-2026)
Hecho: pistas de instrumento (SURGE Synth sustractivo de 16 voces y Sampler), clips MIDI, piano roll (dibujar,
mover, alargar, borrar, recuadro, copiar/cortar/pegar, duplicar, transponer, velocidad, cuantizar), teclado del
ordenador como piano (con el transporte parado o en marcha, y grabar notas), importar/exportar `.mid`, y
alojamiento de **plugins VST3 de efecto** (búsqueda sin ejecutar código, aviso de confianza, editor genérico de
parámetros, estado en el proyecto con deshacer, latencia compensada, cola en la exportación, plugin ausente sin
romper el proyecto). Proyecto formato 3 cuando hay instrumentos o plugins. Arreglo: la tarjeta "Separar una
canción" de la pantalla de inicio seguía diciendo "pendiente" desde la 0.8.
Comprobado:
- **171 pruebas C++, 0 fallos** (28 nuevas): sintetizador (altura correcta y silencio tras soltar, mismo resultado
  con cualquier tamaño de bloque, saltos del cursor, velocidad, clip silenciado, muchas notas sin valores
  inválidos), sampler (altura desde la nota raíz, "sonar entera"), notas en vivo (también con el motor parado),
  cola del instrumento, edición y cuantización de notas, reglas de pistas de instrumento, proyecto con
  instrumentos (guardar/abrir), `.mid` (escribir y leer, estado en curso, velocidad 0, proyecto → `.mid` →
  proyecto igual, archivos dañados con error y sin fallo) y **VST3** con un plugin de prueba propio compilado en
  el proyecto (carga, audio con latencia y parámetros, estado ida y vuelta y estado corrupto rechazado, estado con
  el transporte parado, errores de carga sin cuelgues, búsqueda sin ejecutar código y `moduleinfo.json` JSON5, en
  la mezcla compensa la latencia también puenteado —cancelación por polaridad—, estado en el proyecto y deshacer,
  plugin ausente).
- **Plugins de otro fabricante** (ejemplos oficiales de Steinberg compilados del SDK 3.8 en el entorno de
  desarrollo, no incluidos): AGain Sample Accurate → misma energía que la entrada (12 000); ADelay → 2 parámetros,
  la mitad de la energía dentro de la ventana de 2 s por su retardo de 1 s (6 000), estado ida y vuelta.
- **AddressSanitizer + UndefinedBehaviorSanitizer** con detección de fugas sobre las 9 pruebas VST3 (incluidos los
  dos plugins de Steinberg): 0 errores, 0 fugas.
- App Linux (Xvfb, audio nulo): editor del instrumento (Synth y cambio a Sampler); muestra del Sampler cargada
  (tono sintético de 261,63 Hz) y exportación de un acorde con Do, Mi, Sol y Do5 en las frecuencias correctas;
  "Exportar como archivo .mid" desde el clip (21 notas, cabecera MThd válida); `midi.import` → pista nueva y
  piano roll abierto; doble clic en un carril vacío crea un clip y abre el piano roll. **VST3**: el menú lista
  ADelay, AGain y el plugin de prueba; añadir ADelay abre el editor genérico (Delay 1,0000 s, latencia 0,
  2→2 canales); mover Delay a 0,2423 s y guardar escribe el proyecto formato 3 con ruta, uid y estado; la
  exportación tiene el primer sonido a 0,2423 s; Ctrl+Z vuelve a 1,0000 s. Pantalla de inicio: "Separar una
  canción" crea el proyecto y pide la canción. Capturas: `docs/screenshots/v0.9_piano_roll.png`,
  `v0.9_plugin_vst3.png` y `v0.9_web_midi.png`.
- Web (Chromium, 1440×900): versión 0.9.0; nuevo proyecto, `midi.import` con el selector del navegador (21 notas en
  una pista de SURGE Synth), piano roll, exportar WAV y descargarlo: 48 kHz, 2 canales, 8,51 s (8 s + liberación),
  pico −5,4 dBFS, con Do4 (262 Hz) y Mi4 (330 Hz) al principio. Sin errores nuevos (siguen los 2 de "AudioContext
  is closed", KNOWN_ISSUES 44). VST3 queda fuera de la compilación web.
- Windows: compila sin avisos y se empaqueta `SurgeStudioAI-0.9.0-Portable-x64.zip` (SHA-256 4979a95c…789b; incluye
  `licenses/VST3SDK-MIT.txt`; sin plugins de nadie). El plugin de prueba para Windows exporta `GetPluginFactory`,
  `InitDll` y `ExitDll` (comprobado con objdump). El .exe NO se ejecutó (Wine no arranca en el contenedor).
Rendimiento: SURGE Synth con 16 voces, 10 s de audio en 0,17 s (61× tiempo real) en la CPU del contenedor.
NO comprobado: **VST3 en Windows real**, plugins comerciales (con su ventana propia, protección anticopia o
instaladores), teclado MIDI por hardware (no implementado), escuchar el resultado en altavoces, móvil real.

## v1.0.0 (21-12-2026) — Mastering, MP3, SURGE PRODUCER e instalador
Hecho:
- **Limitador true peak** (`FxType::TpLimiter`): mismo interpolador 4x que el medidor, 2 ms de anticipación,
  latencia compensada; cebado de las cadenas del master y de los buses al exportar (`prerollFrames`).
- **Mastering automático** (ventana Mastering y comandos `view.master`, `master.auto`, `master.remove`): análisis
  (LUFS, true peak, pendiente por octavas), EQ de subgraves y corrección tonal suave, compresor de pegamento y
  limitador con la ganancia buscada simulando la cadena; objetivos Streaming −14, Apple −16, Fuerte −9, Podcast
  −16 LUFS, techo −1 dBTP ajustable; tabla antes/después, notas, A/B, rehacer y quitar, con deshacer. Proyecto
  formato 4.
- **MP3** (escritorio): LAME 3.100 cargado en tiempo de ejecución (LGPL, sin enlazar), 320/192 kb/s CBR o V0,
  etiqueta Xing/LAME (duración exacta) e ID3v2; verificación tras escribir; `tools/build_lame.sh`.
- **SURGE PRODUCER**: intérprete local de órdenes en español → plan de comandos internos → confirmación →
  ejecución en cola (espera a mezcla, mastering y exportación) → un solo paso de deshacer. Explica lo que no
  entiende o no puede (sin proyecto, pista inexistente, MP3 en la web...). Comandos nuevos `track.select`,
  `track.send_reverb`, `render.run`, `producer.auto`, `view.producer` y formatos en `render.export`.
- **Mezcla automática** (`producer.auto`, tarjeta "Producir automáticamente"): papel deducido del nombre si falta,
  cadena de voz en voces sin efectos, bus de reverb con envíos, dobles y armonías abiertos, nivel por papel
  medido en LUFS; después mastering.
- **Instalador NSIS** en español por usuario (sin administrador), accesos directos, desinstalador que no borra
  datos de la persona; icono propio; versión 1.0.0 y "RICJURAM STUDIOS" en el .exe y la pantalla de inicio.
Comprobado:
- **194 pruebas C++, 0 fallos** (23 nuevas): limitador true peak (tono de 12 kHz → −1,020 dBTP con techo −1
  y una canción sintética → −1,018; el limitador normal deja +2,0 dBTP; igual con cualquier tamaño de bloque;
  transparente bajo el techo con retardo exacto de 107 muestras), mastering (los cuatro objetivos: −14,00 /
  −9,06 / −16,05 / −14,00 LUFS sin pasar el techo; ruido rosa sin corrección tonal y canción brillante corregida
  −2/+2 dB; silencio → error; **exportación desde el proyecto idéntica a la simulación**, diferencia máxima 0;
  guardar/abrir), MP3 con la biblioteca real (CBR 320: 144 000 de 144 000 muestras, desfase 0, SNR 73,4 dB;
  V0 a 44,1 kHz: SNR 60,1 dB; 96 kHz → 48 kHz; mono; exportación de un proyecto verificada; error claro en carpeta
  inexistente), SURGE PRODUCER (48 frases: volumen relativo/absoluto y varias pistas, efectos, reverb por envío,
  crear pistas con nombre y seguir con ellas, "bajo" instrumento frente a "bajar", master, exportar, tempo,
  tonalidad en solfeo y cifrado, transporte, mute ya aplicado, renombrar, producción completa y combinaciones,
  mensajes de lo que no puede) y mezcla automática (cadenas, bus, envíos, paneo, papel deducido; tras ajustar,
  voz − beat = +1,0 LU y armonías − beat = −6,0 LU medidos; ningún fader por encima de 0 dB; aplicar a un
  proyecto con una pista borrada).
- **ffmpeg** (decodificador independiente) lee los MP3 sin errores: título con "ñ", comentario, codificador
  "LAME3.100"; el MP3 masterizado mide −14,0 LUFS y −1,0 dBTP con `ebur128`.
- App Linux (Xvfb): `master.auto streaming` en un proyecto (−19,2 → −14,0 LUFS, −5,4 → −1,0 dBTP); exportar MP3
  desde el diálogo: "Verificado" con las 6 comprobaciones. **SURGE PRODUCER** con un beat y una voz sintéticos:
  "produce la cancion y exporta en mp3" → plan de 3 pasos → Ejecutar → cadena de voz, bus Reverb, envío,
  faders (−16,1 / 0,0 dB), mastering (−26,2 → −14,0 LUFS, −10,9 → −1,0 dBTP) y **después** el MP3 (−14,0 LUFS
  integrados, verificado), y un solo "Deshacer" vuelve al estado inicial. Capturas
  `docs/screenshots/v1.0_producer.png` y `v1.0_mastering_mp3.png`.
- Web (Chromium 1440×900): versión 1.0.0; importar dos WAV, SURGE PRODUCER avisa de que el MP3 es solo de PC y
  "produce la cancion" da el mismo resultado que el escritorio (−26,2 → −14,0 LUFS, −1,0 dBTP). Sin errores
  nuevos (siguen los 2 de "AudioContext is closed", KNOWN_ISSUES 44). Captura `v1.0_web_mastering.png`.
- Windows: compila sin avisos; `SurgeStudioAI-1.0.0-Portable-x64.zip` (SHA-256 ae466326…75fe4) con
  `libmp3lame-0.dll` (solo depende de KERNEL32 y msvcrt), su licencia y su código fuente; instalador
  `SurgeStudioAI-1.0.0-Setup-x64.exe` (SHA-256 4f12817b…e7c1a2, 4,5 MB): 7-Zip lista sus 49 archivos y el
  desinstalador; el .exe lleva icono y versión 1.0.0. **Ni el .exe ni el instalador se han ejecutado en
  Windows** (Wine no arranca en el contenedor).
Rendimiento (CPU del contenedor, 4 núcleos): plan de mastering de 12 s de audio ≈ 0,45 s; mezcla automática +
mastering + exportación MP3 de 13,7 s en la app: el MP3 se calcula, escribe y verifica en 0,96 s.
NO comprobado: instalador y MP3 en **Windows real**, escuchar los resultados en altavoces, mastering con canciones
reales (solo señales sintéticas), SURGE PRODUCER con personas reales escribiendo a su manera, móvil real. Las
pruebas del trabajador de Python no se han vuelto a ejecutar (no ha cambiado).

## Pendiente inmediato
Firma digital del instalador (certificado de pago: decisión del propietario). De la 1.0 queda: modelo de lenguaje
externo opcional en SURGE PRODUCER (desactivado por defecto, clave propia, sin audio; el modelo local ya está en la
1.6.0-alpha.1), MP3 en la web, mezcla
automática con EQ/compresión por pista según el análisis, probar el instalador en Windows real. Ver `ROADMAP.md`.
De la 0.9 queda: ventana propia de
los plugins, instrumentos VST3, aislar los plugins en otro proceso, automatización de parámetros de plugins,
entrada MIDI por hardware, cambios de tempo en `.mid`, mover las notas al cambiar el BPM, probar VST3 en Windows
real y con plugins comerciales. De la 0.8 queda: transcribir letras con
IA, tiempos por palabra, separación en la web, decidir sobre la licencia de los pesos de HTDemucs (o buscar un
modelo con licencia comercial clara), restauración con IA, probar con grabaciones y canciones reales. De la 0.7 queda: probar con voces reales, formantes
independientes del tono, editar la duración y el principio/fin de las notas, dividir y unir notas, voces
polifónicas, afinación al grabar (monitorización por efectos). De la 0.6 queda: entrenar en GPU, entrenamiento en la web, probar con
una voz real de 10–30 minutos. De la 0.5 queda: GPU NVIDIA en Windows, conversión en tiempo real, `.onnx`,
probar con un modelo RVC real. De la 0.4 quedaba: automatización de parámetros de efectos,
sidechain, bus a bus, preajustes propios y sobremuestreo en la saturación (hechos en la 1.5.0-alpha.1, en la rama
de desarrollo; falta automatizar buses, master y plugins), limitador con anticipación y techo true peak (hecho en
la 1.0). De la 0.3: ASIO, punch in/out con región, grabar
varias pistas a la vez. Además: remuestreador de alta calidad, prueba en Windows real.
