# Hoja de ruta

| Versión | Contenido | Estado |
|---|---|---|
| **0.1** | Motor de audio, interfaz nativa, importación, reproducción, primera exportación verificada | **Hecha** (ver `DEVELOPMENT_STATE.md`) |
| 0.2 | Edición de clips avanzada (selección múltiple, copiar/pegar, crossfades, nudge, rejilla de tiempo), automatización básica de volumen, exportar FLAC | Hecho (21-12-2026) |
| 0.3 | Grabación: entrada de audio, armado, monitorización, tomas/comping, metrónomo, latencia de ida y vuelta medida | Hecho (21-12-2026). Pendiente de esta fase: ASIO, pinchazo automático (punch in/out con región), grabar varias pistas a la vez |
| 0.4 | Plugins SURGE: EQ paramétrico, compresor, de-esser, puerta, reverb, delay, saturación, limitador; inserciones y envíos, buses | Hecho (21-12-2026). Pendiente de esta fase: automatización de parámetros de efectos, sidechain, bus a bus, preajustes propios, sobremuestreo en saturación, limitador con anticipación y techo true peak |
| 0.5 | Voice Lab: conversión de voz local sobre clips | Hecho (21-12-2026), sin probar todavía con un modelo RVC real ni en Windows real. Pendiente de esta fase: GPU NVIDIA en Windows, conversión en tiempo real, `.onnx` |
| 0.6 | Voice Lab: dataset, entrenamiento local con pausa/reanudación y exportación `.surgevoice` | Hecho (21-12-2026), sin probar todavía con una voz real, en Windows real ni con GPU |
| 0.7 | SURGE TUNE: detección de tono y editor de afinación | Hecho |
| 0.8 | Separación de stems, restauración (ruido, clics), letras | Hecho (21-12-2026). Pendiente de esta fase: transcribir la letra con IA, separación en la web, restauración con IA |
| 0.9 | Piano roll, MIDI, sampler, alojamiento de VST3 | Hecho (21-12-2026). Pendiente de esta fase: ventana propia de los plugins, instrumentos VST3, aislar plugins en otro proceso, entrada MIDI por hardware, VST3 sin probar en Windows real ni con plugins comerciales |
| 1.0 | SURGE PRODUCER (asistente que ejecuta comandos internos), mastering, instalador firmado | Hecho (21-12-2026) salvo la **firma digital** del instalador (necesita un certificado de pago: decisión del propietario). Pendiente de esta fase: modelo de lenguaje externo opcional para SURGE PRODUCER, MP3 en la web, mezcla automática con EQ y compresión por pista según el análisis |
| 1.1–2.0 | Plan 2.0: ver `docs/SURGE_2_SPEC.md` y el progreso real en `SURGE_2_PROGRESS.md` (1.13.0-alpha.1 en la rama `development/surge-2.0`) | En desarrollo |
| 1.10 | Voces RVC naturales, entrenar una voz con un botón, audio desde enlaces, importar y editar, diseño nuevo | Hecho en desarrollo (22-12-2026), sin probar en Windows, con GPU ni con YouTube de verdad |
| 1.11 | Instrumentales a petición (cada instrumento en su pista), canciones cantadas desde la letra con una voz propia o con permiso, y versión web que no pierde trabajo | Hecho en desarrollo (22-12-2026), sin probar en Windows, con GPU ni en un teléfono, y sin que nadie lo haya escuchado |
| 1.12 | SURGE PRODUCER entiende lo que se dice en la calle, escucha la canción y arregla con un botón; mezcla automática que no estropea lo que estaba bien; la base, al tempo de tu voz | Hecho en desarrollo (23-12-2026), sin probar en Windows ni con personas que no lo conozcan |
| 1.13 | Pantalla propia para el teléfono y la tableta, hoja de compartir y MP3 en la web | Hecho en desarrollo (23-12-2026), probado en un teléfono emulado: sin probar en un iPhone ni en Safari |
| 1.14 | Que una canción con muchos audios quepa en un teléfono: menos memoria, y cada audio se trae cuando hace falta | Siguiente |
| 1.x | Lo pendiente de cada fase (ver `DEVELOPMENT_STATE.md`, "Pendiente"), pruebas en Windows real, con voces y canciones reales y en móviles reales | Siguiente |

Prioridad de plataformas: Windows 11 x64 primero; macOS y Linux mantienen compilación.
