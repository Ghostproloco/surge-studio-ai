# Normas de desarrollo de SURGE STUDIO AI

Para cualquier persona o agente que continúe el proyecto. Léelo antes de tocar el código.

## Principios no negociables
1. **Nada simulado.** Ningún botón decorativo, barra de progreso falsa, gráfico inventado ni
   resultado ficticio. Lo que no está hecho se muestra con `pendingBadge()` o desactivado con
   un texto que diga en qué fase llega.
2. **Las pruebas no se marcan como superadas si no se han ejecutado.** El informe de cada
   etapa dice qué se probó y qué no (p. ej. "no probado con interfaz de audio real").
3. **Nunca se modifica un archivo original** del usuario. Las ediciones son no destructivas;
   los procesados se escriben en `Audio/Edited`, `Audio/Converted`, etc.
4. **Hilo de audio sagrado:** en `AudioEngine::audioCallback` y `Renderer::render` no se
   reserva memoria, no se bloquean mutex, no se hace E/S ni se registran mensajes.
   La interfaz publica grafos inmutables (`RenderGraph`) mediante puntero atómico.
5. **Exportar = lo que se oye.** La exportación usa el mismo `Renderer` que la reproducción.
6. **Mediciones honestas:** "pico de muestra" no es "true peak"; la latencia sumando búferes
   es "estimada", no "medida de ida y vuelta".
7. **Privacidad:** sin telemetría por defecto, sin claves de API en el código, sin subir audio
   ni modelos a servidores. Los proveedores externos de IA, si llegan, serán opcionales y
   desactivados por defecto.
8. **Licencias:** solo dependencias gratuitas compatibles con uso comercial y cerrado.
   Toda dependencia nueva se añade a `LICENSES.md` y su licencia a `licenses/`.
   No se usa JUCE (AGPL/comercial). ASIO requiere aceptar la licencia del SDK de Steinberg.
9. **Material privado:** ninguna grabación, modelo o canción del usuario entra en el
   repositorio, en las pruebas ni en el instalador. Las pruebas usan señales sintéticas.
10. **Modelos de IA:** carga segura (sin `pickle` arbitrario, protección contra rutas
    `../` en ZIP). Solo voces propias o autorizadas.

## Estructura
- `engine/` motor: `audio/` (dispositivo, decodificación, búfer), `timeline/` (modelo de
  proyecto, edición, historial), `rendering/` (grafo y mezclador compartido).
- `dsp/` procesado y análisis (picos, sonoridad, latencia) y `dsp/effects/` (efectos SURGE).
- `services/` proyecto (E/S, carpetas), exportación, trabajos en segundo plano, ajustes,
  biblioteca, utilidades.
- `ui/` interfaz Dear ImGui (tema, componentes, Playlist, mezclador, Voice Lab, diálogos).
- `apps/desktop/` punto de entrada SDL2 + OpenGL.
- `ai/worker/` trabajador Python de Voice Lab (`voice_worker.py` + paquete `surge_voice`:
  HuBERT, RMVPE, sintetizador RVC, cadena de conversión, carga segura; desde la 0.6 también
  `dataset.py`, `train_model.py`, `trainer.py`, `mel.py` y `surgevoice.py`). Pruebas en
  `ai/worker/tests` (ver `docs/BUILD.md`). Se ejecuta siempre en proceso aparte con `python -I`.
- `services/voice/` lado C++ de Voice Lab: Python, instalación del motor, peticiones al trabajador
  (`voice_engine.*`) y carpetas/peticiones/eventos del entrenamiento (`voice_training.*`).
  La interfaz del entrenamiento está en `ui/voice_lab/voice_train_panel.cpp`.
- Fase 8: `dsp/restore/` (ruido, clics, zumbido, saturación), `services/restore/` y `ui/restore/`
  (restauración de clips, derivado como TUNE), `services/lyrics/` y `ui/lyrics/` (letras y apuntador),
  `ui/stems/` + `ai/worker/surge_voice/stems.py` y `surge_voice/demucs/` (separación de pistas; código MIT
  de Demucs). El modelo de separación NUNCA se sube al repositorio ni va en el paquete: se descarga en el
  equipo del usuario con huella fijada (`stems.MODELS` y `kStemsModelFile`/`kStemsModelBytes` deben coincidir;
  hay prueba). Su licencia no está clara: no quitar el aviso previo a la descarga.
- Fase 9: `dsp/instruments/` (SURGE Synth y Sampler; mismas descripciones de parámetros que los efectos),
  `engine/timeline/midi_edit.*` (edición pura de notas), `services/midi/smf.*` (lectura/escritura `.mid`),
  `ui/pianoroll/` (piano roll, pistas de instrumento, teclado del ordenador). Plugins VST3:
  `services/plugins/vst3_host.*` (carga propia de módulos; solo usa `third_party/vst3sdk/pluginterfaces`, MIT) y
  `plugin_fx.*` (el plugin como efecto de una cadena, `FxType::Plugin`), interfaz en `ui/mixer/plugin_ui.cpp`.
  Normas: la búsqueda de plugins NUNCA ejecuta código (solo lee carpetas y `moduleinfo.json`); un plugin se carga
  solo cuando el usuario lo añade o abre un proyecto que lo usa; no incluir plugins de terceros en el repositorio
  ni en el paquete. El plugin de prueba propio está en `tests/vst3_test_plugin/`.
- Fase 10 (v1.0): `services/mastering/` (análisis y plan de mastering) + `ui/mastering/`; limitador true peak
  `TpLimFx` en `dsp/effects/fx_processor.cpp`; `services/export/mp3_writer.*` (LAME cargado en tiempo de
  ejecución; **nunca enlazarlo**: es LGPL y debe poder sustituirse); `services/producer/` (intérprete de órdenes
  en español → plan de comandos, y mezcla automática) + `ui/producer/producer_panel.cpp`. Normas de SURGE
  PRODUCER: solo propone comandos que existen en la paleta (`commands_`), enseña el plan antes de ejecutar y el
  plan entero es un paso de deshacer (`editGroup_`). Si algún día se conecta un modelo de lenguaje externo, debe
  ser opcional, desactivado por defecto, con la clave de la persona (nunca en el código) y sin enviar audio.
  1.6: `services/producer/tool_api.*` (lista blanca tipada: añadir una herramienta = entrada en `buildCatalog()`
  que solo genere comandos de la paleta, con todos sus parámetros acotados) y `services/producer/local_llm.*`
  (cliente HTTP mínimo **solo loopback**; no quitar la doble comprobación de host ni añadir DNS, proxy o
  redirecciones). Los planes del modelo siempre se confirman. Esquemas con `nlohmann::ordered_json` (el orden de
  las claves importa). Ver `docs/PRODUCER_AI.md`.
  1.7: `services/compose/compose.*` (funciones puras y deterministas: acordes, disposición, bajo, batería y
  melodía; generador propio `Rng`, **nunca** distribuciones de `<random>`, que cambian entre compiladores) y
  `ui/compose/compose_panel.cpp`. SURGE Drums es `InstrumentType::Drums` en `dsp/instruments/instrument.*`
  (añadir un tipo = antes de `Count`; el formato guarda la clave, no el número). Ver `docs/COMPOSITION.md`.
  1.8: `services/smartedit/smart_edit.*` (silencios, respiraciones, transitorios, DTW + WSOLA, y operaciones
  sobre clips que solo dividen, quitan, mueven o cambian ganancia) y `ui/smartedit/smart_edit_panel.cpp`. Las
  acciones en segundo plano van por `smart_.queue` (un plan puede pedir varias seguidas). Ver `docs/SMART_EDIT.md`.
  1.4 (resto, 1.8.0-alpha.2): `dsp/analysis/live_loudness.*` (sonoridad y true peak en el hilo de audio; lo usa
  `Renderer` solo con `Meters`, la exportación mide aparte), `services/projects/templates.*` (plantillas y "hace
  cuánto"). El filtro K está en `loudness.h` (`KBiquad`, `kWeighting`): úsalo, no lo copies.
  1.9: `tools/bench/surge_bench.cpp` (medidas, ver `docs/PERFORMANCE.md`; antes de optimizar, mide; tras
  optimizar DSP, compara la salida con la anterior), `services/update/update_check.*` (aviso de versiones:
  desactivado por defecto, solo https://legendcourt.com, nunca descarga ni instala; ver `docs/UPDATES.md`).
  Instalador: `tools/installer/surge.nsi` (64 bits; al actualizar quita solo archivos del programa) +
  `tools/build_installer.sh`; `tools/test_installer.sh` lo prueba con Wine si Wine funciona. `surge_bench.exe`
  va en el zip de Medidas, nunca en el instalador.
  Instrumentales a petición: `services/beat/` (`beat.h` es lo único que usa la interfaz). Orden: `beat_parse`
  (frase → `BeatRequest`; `BeatRequest::touches` es el carácter de una sola parte y `spots`, quién suena en cada parte de la canción: `compose()` hace la de siempre y encima escribe solo eso. Un cambio de tono no
  rehace nada: `rekey()` mueve las notas que hay e `inKey()` la receta. `keepNotes()` conserva lo retocado a mano. `voiceHits()` y `voiceBeat()` dicen dónde se apoya una voz, `formForVoice()` cuánto dura su base y
  `fitToVoice()` ajusta la que ya hay. `Project::heardKey` y `heardBpm` son lo que puso una importación: mientras `key` y `bpm` sean esos, nadie los ha elegido. `soundsLikeVoice()`, en `services/vocal/`, reconoce
  una voz sola por cómo suena. Lo que no entiende lo devuelve, nunca lo calla; `isForBeat` dice si una frase del asistente es
  para ella), `beat_form` (partes), `beat_harmony`, `beat_drums`, `beat_bass`, `beat_melody`, `beat_arrange` (qué suena
  en cada parte), `beat_mix` (efectos, envíos y automatización) y `beat_project` (al `Project`, niveles medidos y
  master; sale lo mismo con cualquier número de hilos). Todo lo de un género está en la tabla de
  `beat_styles.cpp`: añadir uno = entrada en `Genre` antes de `Count`, su fila y sus patrones (`patternProblem()` los
  comprueba). Es determinista: usa `compose::Rng`, nunca `<random>`. La receta se guarda en `Project::beat` con
  claves de texto: no cambies `partKey`, `genreKey`, `moodKey` ni los nombres de `soundName`. Sin muestras, bucles ni
  modelos de terceros, y nunca la melodía de una canción que exista. Consola para oír y medir: `surge_beat`
  (`tools/beat/`). Pruebas: `test_instruments2`, `test_beat` y `test_beat_audio` (con `SURGE_PRUEBAS_LARGAS=1`
  mide el audio de los trece géneros).
- Desarrollo 2.0 (rama `development/surge-2.0`): `ui/shortcut_policy.h` (atajos frente a campos de texto),
  `services/diagnostics/` (informe sin datos privados y autopruebas), `services/util/gpu_detect.*` (DXGI/Linux),
  `services/voice/voice_compute.*` (dispositivo, precisión, VRAM, sabor CPU/CUDA del motor),
  `ui/app_diagnostics.cpp`; temas en `ui/theme/` (los colores `k*` son variables: no escribir colores fijos, usar
  las del tema o `mix`). Producción vocal (1.2): `services/vocal/` (análisis de la toma, plan de cadena por
  estilo y comprobación sobre la toma; `vocal_parts.*` dobles y armonías) + `ui/vocal/vocal_panel.cpp`. Grabación profesional (1.3): entrada multicanal
  en `engine/audio/audio_engine.*`, pinchazo y comping en `engine/timeline/project.*` (`punchSegments`,
  `addPunchTakes`, `compRange`, `trackInputRoute`), app en `ui/app_record.cpp` y carriles de tomas en
  `ui/timeline/playlist_view.cpp`. Mezcla (1.5): bus a bus (`Bus::outputBus`, `edit::setBusOutput`, `GBus::outBus`,
  `RenderGraph::busOrder`), sidechain (`Effect::sidechain`, `edit::setSidechain`, `FxContext::scL/scR`, buferes
  `scBuf_` del renderer), sobremuestreo de la saturación (`SatFx`, `kSatLatency`), preajustes en
  `services/projects/fx_presets.h` y automatización genérica (`ParamLane`, `automationTargets`, `edit::setLanePoint`,
  `Renderer::processFx`). Pruebas en `tests/unit/test_mix.cpp`. Progreso real: `SURGE_2_PROGRESS.md` (solo los estados permitidos, sin porcentajes).
  1.10: `dsp/util/resampler.*` (**único** conversor de frecuencia; no usar el de miniaudio, es lineal), `dsp/stretch/` y `services/stretch/` (estirar y cambiar de tono),
  `ui/media/derived_audio.*` (audio calculado: restaurado → estirado → afinado; un solo calculador y nombres por contenido), `engine/timeline/{clip_stretch,clip_grid,edit_time}.*`
  (edición pura del tiempo), `services/import/` + `ui/import/` (importar), `services/media/links.*` + `ui/links/` (enlaces), `services/voice/{voice_library,voice_auto}.*` (voces, permisos y
  entrenamiento guiado) y `ui/fx/` (luces y efectos: no dibujar brillos a mano, usar `fx::`). En el trabajador: `natural.py` (voz natural), `resample.py` (mismo conversor en Python), `auto*.py`,
  `clean.py`, `pick.py`, `links*.py`. Normas: una voz sin permiso completo (`VoiceRights::complete`) no se usa; los audios de un enlace llevan su declaración de derechos.
  Ver `docs/EDITING.md`, `docs/LINKS.md` y `docs/VOICE_LAB.md`.
  1.11: `services/beat/` y `ui/beat/` (instrumentales), `services/song/` y `ui/song/` (canciones desde la letra; `song_recorded.cpp` lleva la voz de la persona con la canción), `services/voice/voice_sing.*` y, en el trabajador, `guide.py`, `expression.py`,
  `singer.py` y `commands_sing.py` (cantar); `services/projects/{recovery,project_zip,project_shelf}.*` (copia automática y toma a medias, proyecto en un ZIP, lo que ocupa cada uno),
  `services/export/audio_sink.*` y `MixExport` (exportar por pasos), `services/util/failure.*` (un fallo contado en una frase) y la página `web/app.html`. Normas: un trabajo que pueda durar más de un
  segundo en la web va por `ui/heavy.*` (un trabajador aparte; el encargo y su respuesta, en `services/jobs/remote_*`) o a pasos con `JobManager::submitSteps`; lo que tenga que seguir con la ventana minimizada
  o escondida va en `App::backstage`, sin dibujar; lo que se esté tecleando se apunta con `App::typing` para que entre en la canción al guardar; todo `submit` que marque algo como «en marcha» lleva su función de fallo; los mensajes de error son frases enteras, sin jerga.
  Ver `docs/SONGS.md` y `docs/WEB.md`.
  1.12: `services/producer/language.*` y `lexicon.h` (el intérprete de SURGE PRODUCER; sustituye al de `producer.cpp`), `services/producer/mix_moves.*` (arreglos de mezcla sobre `Project`),
  `ui/producer/producer_commands.cpp` (sus órdenes de la paleta), `services/song/song_find.cpp` (de «el segundo verso» a sus líneas) y los bancos de frases `tests/data/producer_*.tsv`
  (prueba `producer_frases`); `services/producer/ear.*` y `ear_opinion.cpp` (escuchar la canción y decir qué falla) y `ui/producer/producer_listen.cpp`. Ver `docs/PRODUCER_AI.md`.
  Teléfono y tableta: `ui/mobile/`. `phone::touch()` (se usa con el dedo) y `phone::on()` (además, es un teléfono) deciden; sin dedo no cambia nada. `touch.*` entiende los dedos y `phone_layout.*` reparte la
  pantalla (los dos sin interfaz, con pruebas); `finger.*` lo convierte en ratón, desplazamiento o lienzo; `phone.*`, las piezas y los menús; `phone_shell.cpp` y `phone_mixer.cpp`, las pantallas. Normas: nada que
  solo se pueda con el botón derecho, el ratón encima, una tecla o doble clic; objetivos de 44 px (`ui::tap`); casillas, botones pequeños y nombres de campo con `ui::checkbox`, `ui::radio`, `ui::smallButton`,
  `ui::titled`; lo que se arrastra lo dice con `finger::item` o `finger::area`. Se prueba con `SURGE_PHONE=390x844` en el escritorio. Ver `docs/WEB.md`.
- `tests/unit/` pruebas (marco mínimo propio, sin dependencias).

## Flujo
- Compila y ejecuta `surge_tests` antes de cada commit; cero avisos del compilador.
- Para enseñar una ventana, `App::openWindow` (la pone delante) o `App::toggleWindow`. Las sueltas, con `ui::beginTool`: se cierran con Escape y no dejan pasar las letras a la canción.
  Un atajo que cambie la canción va detrás de `ui::songGetsKeys`. Si una orden funciona sin valor, lo dice su pista («..., opcional») o su nombre («(por defecto X)»).
- Para comprobar la interfaz: Xvfb + capturas (ver `tools/ui_smoke.sh`).
- Cada cambio visible: entrada en `CHANGELOG.md`. Estado y pendientes: `DEVELOPMENT_STATE.md`.
- Idioma de la interfaz: español por defecto; textos preparados para traducción al inglés.
- Autoría visible: SURGERAPS / RICJURAM STUDIOS. No añadir menciones a herramientas de asistencia en commits,
  textos ni interfaz.
