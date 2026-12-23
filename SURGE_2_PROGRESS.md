# Progreso hacia SURGE STUDIO AI 2.0

Versión actual de la rama `development/surge-2.0`: **1.14.0-alpha.1** (no publicada).
Última versión publicada: **1.13.0-alpha.1** (legendcourt.com/surge, 23-12-2026).

Estados permitidos: Pendiente · En desarrollo · Implementada sin probar · Probada automáticamente ·
Probada manualmente · Validada en Windows · Bloqueada por dependencia · Experimental · Completada.
"Probada manualmente" aquí significa que se usó la app real (Linux, pantalla virtual), no en Windows.
No hay porcentajes: cada fila dice qué se ha comprobado de verdad.

## 1.0.1 · Estabilidad

| Función | Estado | Comprobación real |
|---|---|---|
| Línea base 1.0 medida (`BASELINE_1_0.md`) | Completada | Compilación limpia, 194 pruebas C++, tamaños |
| Ctrl+Z / Ctrl+Y con un campo de texto activo | Probada manualmente | 5 pruebas de la política de atajos; en la app: con texto escrito en SURGE PRODUCER, Ctrl+Alt+Z deshizo el plan y el texto se quedó; Ctrl+Z solo deshace el texto |
| Ctrl+S guarda aunque se esté escribiendo | Probada automáticamente | Prueba `atajos_guardar` |
| Informe de diagnóstico sin datos privados (`SURGE_WINDOWS_DIAGNOSTICS.txt`) | Probada manualmente | 3 pruebas (anonimizado, informe, autopruebas reales); en la app el comando `diag.export` creó el archivo con 6/6 autopruebas OK y sin rutas personales. En Windows: pendiente |
| Autopruebas: carpeta con ñ/tildes/espacios, WAV float, FLAC 24 bits, MP3, ruta > 260 caracteres | Probada automáticamente | En Linux. La ruta larga en Windows depende de `LongPathsEnabled` (el informe lo dice) |
| Nombre de Windows 10/11 con compilación | Implementada sin probar | Compila (MinGW); sin Windows real |
| Avisos del trabajador de IA en pantalla (eventos `notice`) | Probada automáticamente | Pruebas Python de OOM emiten el aviso; en la app, sin GPU no se ha visto |
| Prueba en Windows real | Pendiente | Ver `docs/WINDOWS_TEST_PLAN.md` |

## 1.1 · Voice Lab GPU

| Función | Estado | Comprobación real |
|---|---|---|
| Detección de tarjetas gráficas (DXGI en Windows, /proc y /sys en Linux) | Probada automáticamente | Prueba que no inventa tarjetas; aquí no hay GPU: lista vacía. DXGI sin probar en Windows |
| Comando `hw` del trabajador (CUDA, VRAM, controlador, capacidad, lote recomendado) | Probada automáticamente | Prueba `hw` en CPU; con GPU real: pendiente |
| Dispositivo Automático / CPU / GPU NVIDIA, precisión y límite de VRAM en ajustes | Probada automáticamente | 4 pruebas de `applyCompute`; la interfaz compila y se muestra |
| "cuda" sin GPU da un error claro (no cae en CPU en silencio) | Probada automáticamente | Prueba `DeviceTest` |
| Precisión mixta (fp16 con GradScaler, bf16) al entrenar | Probada automáticamente | Pruebas `AmpTest` en CPU (bf16). fp16 solo en CUDA: sin probar en GPU |
| Acumulación de gradiente por trozos (resultado igual al lote completo) | Probada automáticamente | `AccumTest`: gradiente de D igual al del lote entero, reanudación |
| Recuperación de falta de memoria (OOM): divide el lote y sigue, con reintentos acotados (3) | Probada automáticamente | `OomRecoveryTest` con OOM simulado: sigue entrenando; al agotar reintentos el último checkpoint queda intacto (SHA-256 igual); otros errores no se reintentan |
| Conversión y separación: si la GPU se queda sin memoria, un reintento en CPU con aviso | Implementada sin probar | Necesita GPU real |
| Checkpoints 1.0 siguen reanudando | Probada automáticamente | Prueba de checkpoint antiguo |
| Lista del motor GPU para Windows (`requirements-cuda.txt`: PyTorch 2.16.0+cu132) | Probada automáticamente | Resolución comprobada para Windows x64 con Python 3.12, 3.13 y 3.14 (pip con plataforma win_amd64) y cada biblioteca CUDA de NVIDIA tiene rueda para Windows en PyPI. Descarga ≈ 2,3 GB. Instalación real en Windows: pendiente |
| Aviso de GPU demasiado antigua (el motor CUDA 13.2 admite capacidad 7.5+: GTX 16 / RTX 20 o posterior) | Probada automáticamente | Prueba con la lista real de arquitecturas del PyTorch instalado; con "Automático" usa la CPU avisando, con "GPU" da un error claro |
| Instalación del motor GPU en Windows | Implementada sin probar | Necesita un Windows con NVIDIA |
| Entrenamiento y conversión en GPU NVIDIA real | Pendiente | No hay GPU en el entorno de desarrollo. Ver plan de pruebas |

## 1.2 · Producción vocal inteligente

Reglas propias sobre medidas reales (DSP), no un modelo entrenado. Probado con tomas sintéticas; ninguna voz real.

| Función | Estado | Comprobación real |
|---|---|---|
| Análisis de la toma: sonoridad, true peak, nivel de la voz, ruido de fondo, relación señal/ruido, dinámica de las partes cantadas, CC | Probada automáticamente | Prueba con toma sintética de valores conocidos (ruido ±5 dB, notas, tonalidad) |
| Recortes grabados, también si después se bajó el volumen o la pista es estéreo (cada recorte cuenta una vez) | Probada automáticamente | 2 pruebas; en la app contaba 4 en vez de 2 (uno por canal): corregido y comprobado |
| Eses (cuántas, dónde, frecuencia dominante), respiraciones y golpes de aire con sus tiempos | Probada automáticamente | Cuenta y posiciones contra lo que pone el generador |
| Rango, tonalidad y desafinación media | Probada automáticamente | La menor y Sol3–Mi4 en la toma sintética |
| Avisos con consejo y botones de tiempo que llevan el cursor | Probada manualmente | Ventana "Voz inteligente" en la app (Linux); toma limpia sin avisos falsos (prueba) |
| Cadena por estilo (Urbano, Pop, R&B, Rap, Podcast): afinación opcional, puerta si hay ruido, EQ de limpieza, compresor, de-esser, EQ de tono, con valores salidos de las medidas | Probada automáticamente | Prueba: corte de graves bajo la nota más grave, de-esser en la frecuencia medida, umbrales entre los límites medidos |
| Comprobación sobre la toma: umbrales medidos a la entrada de cada efecto, ganancia de salida medida para que la voz salga igual de fuerte, informe antes/después | Probada automáticamente | Toma sintética: eses −0,3 → −3,4 dB, dinámica 9,8 → 4,7 dB, sonoridad −19,7 → −20,3 LUFS |
| Poner la cadena en la pista (deshacer en un paso, los VST3 se quedan), escucha A/B | Probada manualmente | En la app: cadena puesta, A/B, deshacer "Cadena de voz Pop" la quita |
| Comandos `view.vocal`, `vocal.analyze`, `vocal.chain <estilo> [afinar]` y SURGE PRODUCER ("analiza la voz y ponle una cadena para reggaeton con afinación") | Probada manualmente | Prueba `producer_voz_inteligente`; en la app el plan de 2 pasos analizó y puso la cadena (antes de los últimos ajustes de nivel) |
| Armonías por grados de la escala (tercera arriba y abajo, quinta, octava abajo) con el PSOLA de SURGE TUNE, conservando el vibrato | Probada automáticamente | Toma sintética: 12/12 notas en la nota esperada (±0,35 semitonos) en tercera arriba y abajo; nivel a 1 dB del original; errores claros sin tono, sin voces elegidas o con escala cromática |
| Dobles izquierda y derecha (retardo de 12 a 22 ms que cambia despacio, distinto en cada lado) | Probada automáticamente | Retardo medido por correlación con ruido blanco durante 10 s: 13–21 ms, cambia y difiere entre lados; nivel igual (±0,5 dB) |
| Cada voz en una pista nueva debajo (efectos clonados, volumen más bajo, abierta a los lados), audio guardado en WAV, deshacer | Probada manualmente | Prueba `vocal_pista_nueva_para_cada_voz`; en la app `vocal.parts dobles tercera` creó 3 pistas; deshacer las quita |
| SURGE PRODUCER: "ponle dobles a la voz y una armonía a la tercera" | Probada manualmente | Prueba `producer_dobles_y_armonias`; en la app el plan de 2 pasos creó las 3 voces en orden y un deshacer quitó todo el plan |
| Prueba con una voz real (p. ej. "DA OTRA VUELTA") | Pendiente | Solo en el ordenador del propietario |
| En Windows | Implementada sin probar | Compila con MinGW sin avisos; sin Windows real |

## 1.3 · Grabación profesional

| Función | Estado | Comprobación real |
|---|---|---|
| Entrada multicanal: se abren todos los canales de la interfaz (hasta 16), picos por canal, monitorización con las entradas 1 y 2 | Probada manualmente | Prueba `grabacion_entrada_de_cuatro_canales`; en la app, tarjeta virtual de PulseAudio de 4 canales: "4 canales" en el Inspector |
| Linux: cada entrada llega tal cual (parche en la captura de PulseAudio de miniaudio) | Probada manualmente | Antes la entrada 2 traía la 1 a −15 dB y la 3-4 venían mezcladas; después: 1 = 440 Hz −6,0 dB, 2 = silencio, 3 = 880 Hz −12,0 dB, 4 = 220 Hz −20,0 dB (medido en los WAV grabados) |
| Varias pistas armadas a la vez, cada una con su entrada (Inspector > Entrada, `track.input`), guardada en el proyecto | Probada manualmente | Pruebas `entrada_de_cada_pista` y `pinchazo_y_entrada_se_guardan_en_el_proyecto`; en la app 3 pistas (entrada 1, entradas 3-4, entrada 2) grabaron a la vez con los valores de arriba; un deshacer quitó las 3 |
| Pinchazo automático: región (Alt+arrastrar, clic derecho, desde el loop, `punch.set`), preroll, fundido de 10 ms, parada sola al terminar | Probada manualmente | Pruebas `pinchazo_recorta_tomas_a_la_region` y `pinchazo_cambia_solo_la_region_y_conserva_la_anterior` (render: fuera suena lo de antes, dentro la toma, fundido de igual potencia); en la app el pinchazo 2-4 se paró solo a los 6,5 s y otro 3-4 dejó intacto el compás 2-3 |
| Carriles de tomas y comping (arrastrar = tramo, clic = trozo, `takes.comp`), fundidos cruzados en las uniones | Probada manualmente | Prueba `comping_elige_toma_por_tramos` (niveles por tramo, 2 clips en cada unión y nunca 3, repetir no acumula solapes); en la app 4 vueltas: arrastrar sobre la toma 2 y pulsar un trozo de la 4 dejó "toma 4 / toma 2 / toma 3"; deshacer vuelve atrás |
| Loop empezado antes del loop: suena la última vuelta completa | Probada automáticamente | Prueba `loop_empezado_antes_suena_la_ultima_vuelta_completa`; en la app suena la toma 3 de 4 |
| Interfaz de audio real con varias entradas, micrófonos reales | Pendiente | Solo se ha usado una tarjeta virtual; ver plan de pruebas de Windows |
| ASIO | Bloqueada por dependencia | Licencia del SDK de Steinberg (decisión del propietario). En Windows se usa WASAPI |
| En Windows | Implementada sin probar | Compila con MinGW sin avisos; sin Windows real |

## 1.10 · Voces, enlaces, importar, editar y diseño nuevo

| Función | Estado | Cómo se comprobó |
|---|---|---|
| Voz natural: sin la rejilla de tonos fijos de RVC, consonantes y fuerza de la toma, variación 0,40 | Probada automáticamente | Con un modelo entrenado con grabaciones reales (CPU): la rejilla desaparece en 8 de 8 frases; tabla completa en `docs/VOICE_LAB.md`. Nadie lo ha escuchado todavía |
| Entrenador: mejor época, media móvil, parada automática, registro de la voz en el modelo | Probada automáticamente | Entrenamientos reales cortos en CPU (A, B y C) comparados con las mismas frases; pruebas `test_train` |
| Mis voces: permisos, registro, muestras | Probada manualmente | En la app (Linux): una voz sin permiso completo no se puede usar; ficha dañada, `.pth` y `.surgevoice` |
| Entrenar una voz con un solo botón | Probada manualmente | En la app (Linux, CPU) con voces sintéticas: enlaces, preguntas, pausa y seguir después de cerrar. En Windows y con GPU, sin probar |
| Audio desde enlaces | Probada automáticamente | 135 pruebas contra una web local de mentira, y en la app (Linux). **YouTube de verdad: sin probar** (el entorno de desarrollo no puede entrar) |
| Importar: carpetas, ZIP, MIDI, letras, vídeo, tempo y tonalidad, ajustar a la canción | Probada manualmente | En la app (Linux). M4A, OGG, WMA y vídeo en Windows (Media Foundation): compilado, sin probar |
| Edición: estirar, tono, al revés, repetir, mover por dentro, unir, partes, cambiar el tempo | Probada manualmente | Pruebas del motor y cada gesto en la app (Linux), con deshacer y Esc |
| Conversor de frecuencia propio (al importar y al exportar a 44,1 kHz) | Probada automáticamente | Plano hasta 20 kHz y tonos falsos por debajo de −119 dB, medido con barridos y senos |
| Luces RGB, respuesta al clic y ventana «Apariencia y luces» | Probada manualmente | Pruebas de los límites de destello; en la app (Linux). Sin probar con una tarjeta gráfica real |

## 1.11 · Instrumentales, canciones desde la letra y versión web

| Función | Estado | Cómo se comprobó |
|---|---|---|
| Crear una instrumental con una frase o con botones; ideas, parecidas, cambios y bucles | Probada manualmente | En la app (Linux): crear, elegir, usar, cambiar y deshacer. Catorce canciones medidas a −14,0/−14,1 LUFS y −1,02 dBTP; 1.500 frases al azar sin fallos con los comprobadores de memoria. Nadie las ha escuchado |
| Sonidos nuevos: 808, kit, teclas, cuerdas, vientos, campanas, percusión y transiciones | Probada automáticamente | Pruebas `instr2_`: afinación, niveles, sin chasquidos y mismo resultado con cualquier tamaño de bloque |
| Canción desde la letra: estrofas, acentos, melodía, coros y adornos | Probada manualmente | En la app (Linux). 130 canciones: 94 % de los acentos en parte fuerte (la peor, 73 %), 99 % de las notas dentro del acorde, ninguna fuera de registro |
| Conservar la melodía al cambiar tempo, altura o voz | Probada automáticamente | 26 canciones y 524 versos: a otra altura o con otra voz, 100 % igual; más lenta, 95 % |
| Cantar la canción con una voz entrenada | Probada automáticamente | Seis canciones (108 líneas, ninguna fallida) en CPU: error de tono de 1,3 centésimas de semitono y 15 % de palabras mal entendidas por un reconocedor (13 % la voz guía sola) |
| Web: guardado confirmado, sin sitio, copia automática y rescate de la toma | Probada manualmente | En Chromium (Linux): recargar y matar la pestaña guardando y grabando |
| Web: exportar por trozos, cancelar y pistas en un ZIP | Probada manualmente | Una hora de audio exportada en Chromium y comprobada con ffprobe |
| Web: proyectos en ZIP, sitio que ocupan, arrastrar y portapapeles | Probada manualmente | En Chromium (Linux) |
| Web: los cálculos largos no paran la página | Probada manualmente | En Chromium (Linux, sin tarjeta gráfica), el parón más largo de cada uno: instrumental de 1 min, 0,14 s; canción desde la letra, 0,20 s; y con una voz de 3 minutos, restaurar 0,09 s, estirar 0,13 s, analizar 0,16 s, respiraciones 0,18 s, notas 0,17 s, dobles 0,55 s, mezcla automática 0,16 s. El resultado es idéntico al del escritorio (pruebas `encargo_`) |
| Grabar encima de otra toma, minimizar grabando, dos ventanas, y no perder lo que se ofrece al arrancar | Probada automáticamente | Pruebas `tomas_`, `recuperacion_` y `candado_`; la toma corta sobre otra larga, también en Chromium. Lo de minimizar, sin probar en Windows |
| Un verso cantado de nuevo, o cambiado por otro más corto, suena solo él | Probada automáticamente | Prueba `cancion_un_verso_cantado_de_nuevo_suena_solo`: cuatro estilos y más de treinta versos |
| Proyecto dañado que se abre desde su copia, audios cortados, grabación con huecos en su sitio | Probada automáticamente | Pruebas `proyecto_danado`, `archivo_cortado` y `grabacion_que_desborda` |
| Todo lo anterior en Windows, con GPU, en Safari o en un teléfono | Pendiente | Ver `docs/WINDOWS_TEST_PLAN.md` |

## 1.14 · IA de música

| Función | Estado | Comprobación real |
|---|---|---|
| Motor de música en Python (ACE-Step 1.5, por etapas, sin internet después de instalar) | Probada manualmente | 22 pruebas con redes diminutas que hacen todo el recorrido; con la red de verdad, en CPU: trap, reguetón, corrido y balada a piano. Medidas en `docs/MUSIC_AI.md` |
| «Que suene de verdad»: tocar la instrumental de SURGE con la IA, varias versiones, puntuadas y comparables | Probada manualmente | En la app de Linux, con pantalla virtual y sin salida de sonido: crear, oír por el medidor, usar, volver a SURGE, otra versión |
| Rehacer solo una parte, y cada familia en su pista | Probada manualmente | En la app: el resto queda idéntico muestra a muestra; en las tres pistas, el espectro de cada una es de su familia |
| La versión de la IA se da por antigua si cambia la instrumental | Probada automáticamente | `tests/unit/test_music_ai.cpp`; visto también en la app |
| Instalación guiada (Python propio, archivos fijados a su huella SHA-256) | Probada automáticamente | Con un lanzador de procesos simulado. La descarga de los pesos, con los de verdad; la instalación entera desde la ventana, no |
| Las voces (RVC) aparte: motor, ventana, menú y grupo de inicio propios | Probada manualmente | Instalar o quitar una no toca la carpeta de la otra (prueba); la pantalla de inicio, vista |
| «Solo a piano», «trap solo con guitarra y 808», «versión acústica» | Probada automáticamente | `beat_solo_con_esos_instrumentos`, `beat_frase_solo_estos`; el botón «Solo estos», en la app |
| Con tarjeta NVIDIA | Pendiente | No hay GPU en el entorno de desarrollo. Ver `docs/WINDOWS_TEST_PLAN.md` |
| Que suene mejor que otros programas | Pendiente | Hace falta oírlo a ciegas; hay una prueba preparada |

## 1.13 · Teléfono y tableta

| Función | Estado | Comprobación real |
|---|---|---|
| Entender el dedo: tocar, mantener pulsado, deslizar con inercia, dos dedos, varias teclas a la vez | Probada automáticamente | Pruebas `dedo_`; y a mano en Chromium con pantalla táctil simulada |
| Reparto de la pantalla, de pie y tumbada, con la muesca, la barra de inicio y el teclado | Probada automáticamente | Pruebas `telefono_`: seis pantallas, con y sin avisos y barras; y con los márgenes de un iPhone simulados en Chromium |
| Una canción entera con el dedo: crear la base o la canción desde su letra, grabar encima, cortar, mover, mezclar y sacarla | Probada manualmente | En Chromium a 390x844, con un micrófono simulado. Miradas también casi todas las pantallas a 360x640 y 844x390, y las principales a 820x1180 y 1180x820 |
| Escribir con el teclado del teléfono, y la tira de «Pegar» | Probada manualmente | En Chromium, con un teclado simulado |
| Mandar la canción o el proyecto con la hoja del sistema, o descargarlo | Probada manualmente | En Chromium, con la hoja simulada |
| Ponerla en la pantalla de inicio | Implementada sin probar | Se ha visto la explicación, no la instalación |
| Sonido: recuperarse de una interrupción, micrófono solo al grabar, interruptor de silencio | Implementada sin probar | Lo primero, parando el audio a mano en Chromium; lo del silencio solo existe en Safari |
| La pantalla del teléfono no cambia la del ordenador | Probada manualmente | Dieciocho pantallas a 1440x900 comparadas píxel a píxel con las de antes |
| En un iPhone, un iPad y un Android de verdad | Pendiente | Aquí no hay ninguno, ni Safari |

## 1.13 · Instrumentales, tu voz en las canciones y el ordenador

| Función | Estado | Comprobación real |
|---|---|---|
| Cambiar solo lo que se pide de una instrumental, otro tono sin rehacerla y quién suena en cada parte | Probada automáticamente y manualmente | Pruebas `beat_`; y en la app (Linux), por quien no las había hecho, sobre canciones de prueba |
| Una base a la medida de una voz | Probada automáticamente | Con las 14 voces hechas con el programa: en su tiempo en todas (antes, dos fuera). Sin probar con la voz de una persona |
| Tu voz grabada sigue a la canción: otro tempo, otro tono, una estrofa que se va y vuelve, partes movidas, vuelta a la forma de la letra | Probada automáticamente y manualmente | Veintitrés pruebas en `test_song_recorded.cpp`, que miran que cada frase caiga en su verso; y en la app, con una voz de prueba en la que cada sílaba lleva su marca: 177 de 177 en su sitio al quitar una estrofa y devolverla, y al mover una parte y devolverla. Sin medir en el WAV exportado ni con la voz de una persona |
| El tempo de un beat importado | Probada automáticamente | Pruebas `tempo_` y `beat_audio_tempo_tono_y_mezcla`. Con 39 beats de 13 estilos: antes, seis a un tempo que no era; ahora, ninguno (siete, a la mitad o al doble). Sin medir con discos comerciales |
| Cambiar el tempo con audio dentro: los bucles se estiran, corregir la medida no toca el audio | Probada automáticamente y manualmente | Pruebas `un_bucle_sigue_el_tempo` y `corregir_el_tempo_medido`; y en la app |
| Buscador, atajos, Escape, menús y final de la canción | Probada automáticamente y manualmente | Pruebas `atajos_`; y en la app, a varios tamaños y en los dos temas |
| Pistas por separado que suman la mezcla | Probada manualmente | Exportadas en la app y sumadas: a −142 dB de la mezcla sin máster |
| MP3 en el navegador y en el móvil | Probada manualmente | En Chromium, a 390x844: 55 s a 320 kb/s, −13,6 LUFS y pico −0,8 dBFS |
| Frases que el asistente no había visto nunca | Probada manualmente | 77 de 120 bien entendidas o preguntadas con sentido, escritas y juzgadas por quien no conoce el código. Las 43 que fallaron se arreglaron después y están en el banco 15, con otras cien escritas al repasarlo. Sin probar con personas de fuera |
| Escribir una letra a medias sin que se aplique sola, y que siga ahí si el programa se cierra | Probada manualmente | En la app: con la copia automática en marcha, y cerrándola a la fuerza |

## 1.12 · El asistente que entiende y escucha

| Función | Estado | Cómo se comprobó |
|---|---|---|
| Entender lo que se pide, con faltas y dictado, y seguir la conversación | Probada automáticamente | Prueba `producer_frases`: más de 4.200 frases en dieciséis bancos, ninguna falla. Sin probar con personas que no la conozcan |
| Escuchar la canción: qué está bien, qué no y dónde | Probada automáticamente | Pruebas `producer_escucha_`: una canción sana sin ningún aviso y la misma con veinticuatro fallos puestos a propósito, uno cada vez, todos encontrados. Seis canciones cantadas y catorce instrumentales del programa, sanas |
| Arreglar con un botón o todo de una vez, volver a escuchar y deshacer | Probada manualmente | En la app (Linux), con una canción estropeada a propósito: la voz pasa de 25 a 53 sobre 100, deja de pasarse del tope y queda a −14,1 LUFS; «Deshacer» la deja como estaba |
| La mezcla automática no empeora lo que ya estaba bien | Probada automáticamente | Pruebas `producer_mezcla_automatica_`; y medido con la escucha del programa: reggaetón y trap cantados, que antes bajaban de 57 a 35 y de 67 a 45 sobre 100, se quedan en 57 y 67. Voz y beat importados: de 34 a 56 |
| Una base al tempo y al tono de una voz grabada | Probada automáticamente | Prueba `beat_el_tempo_de_una_voz_sola`; y medido con once voces cantadas por el programa: ocho acertadas y tres en las que pregunta en vez de equivocarse. Sin probar con una voz grabada en casa |
| Cambiar la instrumental sin perder lo de la persona: partes, volúmenes, efectos y lo grabado encima | Probada automáticamente | Pruebas `beat_los_cambios_` y `beat_cambiar_el_tempo_` |
| La ventana, en ancho, estrecho y tema claro | Probada manualmente | En la app (Linux) |
| Que los consejos sean buenos para un oído | Pendiente | Ver `docs/WINDOWS_TEST_PLAN.md`: hace falta una canción de verdad y una persona |

## 1.9 · Optimización y distribución

| Función | Estado | Cómo se comprobó |
|---|---|---|
| `surge_bench`: medidas del motor bloque a bloque (búfer 256 y 1024), coste por efecto, exportación, proyecto, forma de onda, sonoridad, alinear | Probada automáticamente | Ejecutado en el contenedor Linux; tablas en `docs/PERFORMANCE.md`. Sin medir en Windows ni en el PC del propietario |
| Saturación 2x/4x más rápida (filtros de media banda con simetría y sin coeficientes cero) | Probada automáticamente | Salida comparada con la versión anterior en 3 modos × 4 curvas: diferencia máx. 3,7·10⁻⁶ (−108,6 dB); coste 2x 1,02 → 0,60 %, 4x 1,52 → 1,11 % de un hilo; las 290 pruebas siguen bien |
| Aviso de versiones nuevas (opcional, desactivado por defecto, nunca descarga ni instala, solo https://legendcourt.com) | Probada automáticamente; red sin probar | Pruebas `actualizaciones_*` (versiones, URLs rechazadas, manifiesto, decisión, por defecto desactivado). En la app (Linux): menú y "Comprobar ahora" → "solo disponible en Windows". La petición real por WinHTTP no se ha probado (sin Windows; version.json no publicado) |
| Instalador 64 bits: actualizar desde la 1.0 sin perder datos, desinstalar conservando datos | Implementada sin probar | Compilado con NSIS; su contenido = portable + desinstalador (extraído con 7z y comparado). `tools/test_installer.sh` (Wine) escrito, pero Wine no arranca en este contenedor |
| Zip de medidas para Windows (`surge_bench.exe` estático) | Compilada | Solo depende de DLL del sistema; no está en el instalador ni en el portable |
| Recientes sin el autoguardado de recuperación | Probada automáticamente | Prueba `recientes_sin_el_autoguardado_de_recuperacion` |

## 1.8 · Edición inteligente

| Función | Estado | Comprobación real |
|---|---|---|
| Silencios (umbral automático o fijo, silencio mínimo, márgenes) y quitarlos del clip | Probada automáticamente y manualmente | Pruebas `edicion_silencios_detectados_con_margenes` (tres frases, un hueco de 100 ms que se conserva y un clic de 10 ms que se quita: 2 trozos a ±10 ms de lo esperado, umbral automático −59 dBFS con ruido a −70) y `edicion_quitar_silencios_en_el_proyecto`. En la app: 2,7 s de silencio quitados de la voz |
| Respiraciones: detectar, bajar o quitar | Probada automáticamente y manualmente | Prueba `edicion_respiraciones_entre_frases`: las 2 respiraciones sintéticas encontradas en su sitio; bajadas 12 dB solo en esos trozos, con fundidos. En la app: 3 de 3 respiraciones bajadas 12 dB |
| Golpes: detectar, dividir, cuantizar sin que se tapen, recortar el principio | Probada automáticamente y manualmente | Prueba `edicion_transitorios_en_su_sitio_y_sin_falsos`: 7 golpes de 0,02 a 0,9 de amplitud a 0,0 ms de error, una nota con vibrato da un solo ataque, dos golpes a 30 ms cuentan como uno, con sensibilidad 0 el golpe de −33 dB deja de contar. `edicion_dividir_por_golpes_y_cuantizar`: cada golpe en la rejilla, sin huecos ni solapes, offset del audio intacto, fuerza 50 % a medio camino, rejilla de negras con golpes de corchea sin trozos tapados. En la app: 16 golpes, 9 movidos (rejilla de negra), deshecho con Ctrl+Z |
| Alinear dobles (DTW + WSOLA) | Probada automáticamente y manualmente | Prueba `edicion_alinear_doble_con_la_voz` (12 sílabas desplazadas ±25-60 ms, otro timbre, 8 cents alto): ataques a 42,2 ms de media antes y a 7,5 ms después; el tono no cambia (nivel igual ±1 dB); fuerza 0 = igual que estaba. Igual con igual: residuo −141 dB. 60 s alineados en 0,7 s (Linux). En la app: "desfase medio 40 ms → 4 ms" |
| Ventana, comandos, cola de acciones en segundo plano | Probada manualmente | En la app (Linux, pantalla virtual): vista previa con silencios, respiraciones y golpes; los cinco comandos `edit.*`; un plan de PRODUCER "alinea los dobles con la voz y baja las respiraciones de la voz 12 dB" ejecutado entero (la segunda acción esperó a la primera; antes se rechazaba: corregido) |
| SURGE PRODUCER (reglas y herramientas del modelo) | Probada automáticamente | Pruebas `producer_edicion_por_frases` (10 frases; "quita el silencio de los adlibs" sigue siendo quitar el mute) y `herramientas_de_edicion_inteligente` (guía = la misma pista, dB fuera de rango y modo inventado rechazados). Con el modelo local no se ha probado |
| En Windows | Implementada sin probar | Compila con MinGW sin avisos; sin Windows real |

## 1.7 · Composición

| Función | Estado | Comprobación real |
|---|---|---|
| SURGE Drums (kit sintetizado, mapa General MIDI, 13 controles, charles que se ahoga) | Probada automáticamente y manualmente | Pruebas `bateria_*` (6). Centroide espectral medido: bombo 82 Hz, tom grave 246 Hz, palmas 2.330 Hz, caja 5.248 Hz, crash 10.095 Hz, charles 10.481 Hz. Todos los golpes se apagan antes de la cola declarada; el charles cerrado deja el abierto a 0 (antes 0,0014 RMS); velocidad, paneo y saturación sin pasar de 0 dBFS; 10 s de bateria densa (16 voces) en ~290 ms (34x tiempo real, Linux). En la app: suena en la reproducción |
| Progresiones (grados y nombres en inglés y español, séptimas, sus, add9, disminuidos, alteraciones, barra), 6 preajustes | Probada automáticamente | Prueba `composicion_grados_y_nombres`: 30 comprobaciones, errores con la palabra que falla |
| Disposición de acordes con poco movimiento | Probada automáticamente | Prueba `composicion_disposicion_con_poco_movimiento`: 8 acordes, todas las notas del acorde, fundamental y tercera siempre, movimiento total ≤ 10 semitonos entre acordes |
| Ritmos de acordes y bajo | Probada automáticamente | Prueba `composicion_ritmos_de_acordes_y_bajo` (tresillo en 0, 3, 6, 8, 11, 14 semicorcheas; bajo en Do2-Si2; acorde con barra) |
| Patrones de batería (6 estilos, redobles, swing, humanizar, variación) | Probada automáticamente | Prueba `composicion_patrones_de_bateria`: dembow en 3, 6, 11, 14; todas las notas existen en SURGE Drums; misma semilla = mismas notas; swing retrasa solo las semicorcheas pares; la semilla cambia los redobles del trap |
| Melodía por reglas | Probada automáticamente | Prueba `composicion_melodia_por_reglas`: 72 melodías (2 tonalidades × 12 semillas × 3 densidades): 0 notas fuera de la escala, 0 saltos de más de una octava, 100 % notas del acorde en los tiempos 1 y 3, final en la tónica (o en la fundamental del último acorde si no la tiene), sin solapes, determinista; más densidad = más notas |
| Partes en el proyecto, sustituir, guardar/abrir, MIDI canal 10, 3/4 | Probada automáticamente | Pruebas `composicion_partes_en_el_proyecto`, `composicion_bateria_por_el_canal_10_del_midi`, `composicion_compases_de_tres` |
| Ventana Composición, comandos, un paso de deshacer | Probada manualmente | En la app (Linux, pantalla virtual): La menor, `i VI III VII` ×2, acordes en tresillo, bajo en tresillo, reggaeton, tempo a 95 → 4 pistas en 8 compases; reproducido y grabado de la salida: pico −3,1 dBFS, sin recortes. `compose.all reggaeton` desde la paleta → 4 pistas en el compás del cursor; un Ctrl+Z las quita todas. Piano roll de la batería con los nombres de las piezas |
| SURGE PRODUCER (reglas) | Probada automáticamente y manualmente | Prueba `producer_composicion_por_frases` (16 frases, incluidas las que no deben activarlo: "pon el bajo a -3 dB"). En la app: "haz una bateria de trap y ponle una melodia tranquila" → 2 pasos, ejecutados |
| SURGE PRODUCER (modelo local) | Probada manualmente | Qwen2.5 3B en CPU, 3 peticiones: "bateria de reggaeton y acordes en tresillo" correcta; "melodia con pocas notas y bajo en octavas" a medias (añadió 2 pasos no pedidos; uno, una pista llamada "@ultima", ahora se rechaza); en la app "acordes en arpegio y bajo en octavas" (37,9 s) a medias: puso corcheas en vez de arpegio |
| En Windows | Implementada sin probar | Compila con MinGW sin avisos; sin Windows real |

## 1.6 · Producer AI

| Función | Estado | Comprobación real |
|---|---|---|
| API de herramientas tipada (34 herramientas, lista blanca, validación completa, catálogo y esquema JSON) | Probada automáticamente | Pruebas `herramientas_*` (5): plan válido con texto alrededor y ```json, números como texto, pistas sin tildes, `@ultima`; 13 llamadas maliciosas o mal formadas rechazadas con su motivo (`shell_exec`, `"path"`, volumen 50, salto de línea en un nombre, `vst:../../evil.dll`, `"Voz; rm -rf /"`...); límite de 24 pasos; silenciar lo ya silenciado no hace nada; web sin MP3; subir/bajar relativo acumulado y con límites |
| Cliente del modelo local solo por loopback (127.0.0.1 / localhost / ::1), sin DNS ni proxy | Probada automáticamente | Prueba `llm_local_solo_acepta_tu_propio_ordenador`: 20 direcciones rechazadas (LAN, dominios, `127.0.0.1.evil.com`, `localhost@evil.com`, https, puertos y rutas malas) y conexión a una IP externa rechazada aunque se construya a mano |
| Petición compatible con OpenAI, esquema con respaldo (json_schema → json_object+schema → json_object → nada), respuestas troceadas, llamadas nativas a herramientas, errores del servidor | Probada automáticamente | Prueba `llm_local_conversacion_con_servidor_de_prueba` con un servidor HTTP dentro de la prueba: cuerpo y cabeceras enviados (sin Authorization), los 4 formatos en orden, chunked, `tool_calls`, error 500 explicado, lista de modelos |
| Plazo, cancelación, tamaño máximo, servidor caído o que no habla HTTP | Probada automáticamente | Prueba `llm_local_sin_servidor_plazo_cancelacion_y_tamano`: puerto cerrado al instante, plazo de 400 ms cumplido (400 ms), cancelación < 1 s, respuesta > 1 MB cortada, "SSH-2.0" rechazado |
| Modelo real (llama.cpp server compilado desde el código fuente, MIT) | Probada manualmente | Prueba opcional `llm_real_opcional` (8 peticiones): Qwen2.5 1,5B 1/8 correcta y 2 parciales; 3B 5/8 correctas (una es el rechazo de "borra todos mis archivos"), 2 parciales, 1 mal. Encontrado y corregido gracias a esto: claves del esquema en orden alfabético (el modelo escribía los argumentos antes que la herramienta) y `@ultima` usado para borrar la última pista |
| Ventana: motor, dirección, modelo, Probar, "Pensando..." con Cancelar, respaldo con las reglas, confirmación obligatoria | Probada manualmente | En la app (Linux, pantalla virtual) con Qwen2.5 3B: "baja el beat 4 dB, pon los coros a la derecha y masteriza para spotify" → 5 pasos correctos en 90 s, la ventana responde mientras piensa; ejecutado (Beat −4 dB, Coros 100 a la derecha, mastering −14 LUFS) y deshecho en un paso; servidor apagado → aviso y plan con las reglas |
| Proveedor externo por internet | Pendiente (desactivado) | No implementado; `allowExternalAi` sigue en `false` |
| Ollama, LM Studio, GPU, modelos de 7B o más | Pendiente | Solo llama.cpp server en CPU |
| En Windows | Implementada sin probar | Compila con MinGW sin avisos (Winsock); sin Windows real |

## 1.5 · DSP y mezcla

| Función | Estado | Comprobación real |
|---|---|---|
| Bus a bus: salida de un bus a otro bus, sin ciclos, latencia del camino compensada, guardado (formato 5) | Probada manualmente | Pruebas `bus_a_bus_suma_y_sin_ciclos` (−6 dB + −6 dB = −12 dB exactos, silenciar el bus de destino silencia el otro, borrar el destino lo devuelve al master) y `bus_a_bus_compensa_la_latencia_del_camino` (impulso por bus A → bus B con limitador true peak y otro directo: los dos en la muestra 3000); en la app: Bajo → Bus 1 → Bus 2 → Master desde el selector de la tira, "Bus 1" en gris en Bus 2 y `bus.output Bus 2 > Bus 1` rechazado ("sería un ciclo") |
| Sidechain en compresor y puerta (pista fuente tras sus efectos y antes de su fader), orden de render automático, sin ciclos | Probada manualmente | Prueba `sidechain_el_bombo_baja_el_bajo`: bajo −13,5 dB, con el bombo −31,5 dB, después −13,5 dB (con el bombo silenciado); el bajo va antes que el bombo en la lista y aun así funciona; se rechazan la propia pista y el ciclo; se guarda y se quita al borrar la fuente. En la app, exportado: el bajo baja ~6,5 dB en cada golpe de bombo (bombo silenciado) |
| Saturación con sobremuestreo 2x/4x (FIR de media banda), latencia fija compensada, proyectos antiguos sin sobremuestreo | Probada automáticamente | Prueba `saturacion_sobremuestreo_reduce_el_aliasing` (seno de 7 kHz, 18 dB: suave −18,3 / −38,6 / −85,5 dB; dura −15,2 / −33,7 / −45,3 dB de aliasing); `saturacion_misma_latencia...` (impulso en la muestra 146 = 100 + 46 en los tres modos; un proyecto sin la clave se abre en "No") |
| Rendimiento de la saturación | Probada automáticamente | 10 s estéreo: 12 ms sin sobremuestreo, 114 ms en 2x, 162 ms en 4x (Release, un núcleo del contenedor; 87 y 62 veces tiempo real) |
| Preajustes propios de efecto y de cadena (guardar, cargar, borrar), fuera del proyecto | Probada manualmente | Prueba `preajustes_de_efecto_y_de_cadena` (ids nuevos, sin sidechain, mismo nombre sustituye, archivos ajenos ignorados); en la app `preset.save_chain` creó el archivo, "+ FX > Cadenas guardadas" lo añadió y un deshacer lo quitó |
| Automatización de panorama y de parámetros de efectos (carril con selector de parámetro), guardada (formato 5) | Probada manualmente | Prueba `automatizacion_de_panorama_y_de_parametros` (panorama de izquierda a derecha; Salida de la saturación de −24 a 0 dB: −18,7 dB donde la rampa vale −18, −6,7 donde vale −6, por el suavizado de 30 ms); en la app: puntos dibujados con el ratón en el carril de Panorama; exportado: izquierda sola al principio (R −30 dB), centro a los 3 s, derecha al final (L −34 dB) |
| Automatización de parámetros en buses, en el master y en plugins VST3 | Pendiente | Solo pistas y efectos SURGE |
| En Windows | Implementada sin probar | Compila con MinGW sin avisos; sin Windows real |

## 1.4 · Identidad visual (inicio)

| Función | Estado | Comprobación real |
|---|---|---|
| Colores de la interfaz como variables del tema | Completada | Compila en Linux y Windows |
| Temas: SURGE Midnight, Carbon, Violet, Ocean, Studio Light, Alto contraste | Probada manualmente | Capturas reales de cada tema; Studio Light corregido (reloj, faders, perillas) |
| Color de acento elegible (7) y control de contraste | Probada automáticamente | Pruebas `tema_*`: claves, acento, contraste WCAG (texto ≥ 7:1, secundario ≥ 4,5:1 en todas las paletas) |
| Menú principal > Apariencia (tema, acento, contraste), guardado en ajustes | Probada manualmente | En la app |
| Pantalla de inicio: "Continuar" con el último proyecto, plantillas, recientes con antigüedad y "Quitar de la lista" (1.8.0-alpha.2) | Probada manualmente | En la app (Linux): las 4 plantillas desde la pantalla de inicio y `project.template`; "Beat desde cero" + Composición pone las 4 partes en las pistas de la plantilla (4 pistas, ninguna repetida). Pruebas `plantillas_de_proyecto` (las 4 se guardan, se abren y suenan sin NaN; envíos y salidas a buses que existen) y `recientes_hace_cuanto` |
| Plantillas desde SURGE PRODUCER ("empieza un proyecto de podcast") | Probada automáticamente | Prueba `producer_plantillas_por_frases`; "crea una pista de voz" sigue creando una pista |
| Playlist: vista general (minimapa) en la barra de desplazamiento | Probada manualmente | En la app: clips de cada pista con su color, marcadores, bucle, cabezal y zona visible; se arrastra como la barra anterior |
| Mezclador 2.0: sonoridad en directo del master (momentánea 400 ms, corto plazo 3 s, integrada con compuertas) y true peak 4x, objetivo por plataforma | Probada automáticamente y manualmente | Pruebas `sonoridad_en_directo_*` y `true_peak_en_directo_entre_muestras`: la integrada coincide con la medida de exportación ±0,05 LU (tono de 1 kHz a −20 dBFS = −20,0 LUFS; programa con una parte 25 dB más baja); true peak de un seno a fs/4 desfasado: −3,01 dBFS de muestra y ~0 dBTP, igual que la exportación ±0,05 dB; NaN sin efecto; 60 s en 165 ms (0,28 % de una CPU). En la app: −18,0 / −17,5 / −16,1 LUFS y −1,3 dBTP reproduciendo los audios sintéticos |
| Mezclador 2.0: tipo de cada canal y pico máximo por canal (clic = reiniciar) | Probada manualmente | En la app |
| Mezclador y playlist en Windows | Implementada sin probar | Compila con MinGW; sin Windows real |

## Siguientes fases

| Fase | Estado |
|---|---|
| 1.5 DSP y mezcla | En desarrollo (1.5.0-alpha.1: ver arriba) |
| 1.6 Producer AI (API de herramientas, modelo local, proveedor externo desactivado por defecto) | En desarrollo (1.6.0-alpha.1: ver arriba) |
| 1.7 Composición (acordes, bajo, batería, melodía por reglas; SURGE Drums) | En desarrollo (1.7.0-alpha.1: ver arriba) |
| 1.8 Edición inteligente (silencios, respiraciones, golpes, alinear dobles) | En desarrollo (1.8.0-alpha.1: ver arriba) |
| 1.4 resto: inicio, playlist y mezclador 2.0 | En desarrollo (1.8.0-alpha.2: ver 1.4) |
| 1.9 Optimización y distribución | En desarrollo (1.9.0-alpha.1: ver 1.9) |
| 1.10 Voces naturales, entrenar con un botón, enlaces, importar, editar y diseño | En desarrollo (1.10.0-alpha.1: ver 1.10) |
| 1.11 Instrumentales a petición, canciones cantadas desde la letra y versión web que no pierde trabajo | En desarrollo (1.11.0-alpha.1: ver 1.11) |
| 1.12 El asistente entiende como una persona, escucha la canción y arregla con un botón | En desarrollo (1.12.0-alpha.1: ver 1.12) |
| 1.13 Versión web y móvil | En desarrollo (1.13.0-alpha.1: ver 1.13) |
| 2.0 Beta / RC / Estable | Pendiente |

## Pruebas al día

| Suite | Resultado |
|---|---|
| C++ `surge_tests` (Linux) | 393 pruebas, 0 fallos (más `llm_real_opcional`, que solo hace algo con `SURGE_LLM_URL`) |
| Python del motor de voz (con los modelos base) | OK. Omitidas: 1 que necesita una GPU real y 1 de comparación con otra biblioteca |
| Python de enlaces (136) | OK con las herramientas de descarga que instala la propia app: 135 pasan y 1 se omite (la de YouTube de verdad, que necesita internet). Sin ellas, 96 se omiten |
| Compilación cruzada Windows (MinGW) | 0 avisos; no ejecutada en Windows |

## Decisiones del propietario pendientes

- Visibilidad del repositorio (ahora público).
- Firma digital del instalador (certificado de pago).
- Licencia ASIO de Steinberg.
- Licencia de los pesos de HTDemucs para distribuirlos.
- Prueba con la canción "DA OTRA VUELTA" (solo en su ordenador; nunca se sube al repositorio).
