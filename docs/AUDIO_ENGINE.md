# Motor de audio de SURGE STUDIO AI (v1.0)

## Capas
1. **Dispositivo** (`engine/audio/audio_engine.*`): miniaudio. En Windows usa WASAPI (modo
   compartido) y, si falla, DirectSound; en Linux PulseAudio/ALSA/JACK. Si no hay salida
   disponible arranca el *backend* nulo: el motor sigue funcionando en tiempo real, sin
   sonido, y la interfaz lo indica ("modo silencioso"). Formato interno: float 32 estéreo.
2. **Grafo de render** (`engine/rendering/render_graph.*`): la interfaz construye a partir del
   `Project` un `RenderGraph` inmutable (pistas, clips, ganancias lineales, panoramas, solo
   resuelto) y lo publica con un puntero atómico y un número de generación. El hilo de audio
   confirma la generación que usa; la interfaz libera los grafos antiguos en `collectGarbage()`.
   Los búferes de audio se mantienen vivos con `shared_ptr` dentro del grafo (`keepAlive`).
3. **Renderer** (`engine/rendering/renderer.*`): mezcla bloques de hasta 2048 muestras.
   Es el mismo código para reproducción y para exportación offline.

## Garantías de tiempo real
En el *callback* no se reserva ni libera memoria, no se bloquean mutex, no hay E/S ni
registros. Toda la memoria (búferes de pista, estado de suavizado, medidores) se reserva al
crear el `Renderer` (máx. 256 pistas, `kMaxTracks`). El estado por pista vive en *slots*
estables (`TrackSlots`) para que el suavizado de ganancia y los medidores no salten al
reordenar pistas.

## Procesado por pista
- Clip: ganancia (dB), fundido de entrada/salida con curva de coseno alzado, silencio.
- Pista: volumen con suavizado de un polo (~5 ms) para evitar clics, polaridad, mute/solo.
- Panorama: ley de potencia constante (-3 dB al centro) para fuentes mono; balance para
  fuentes estéreo (no se mezcla un canal en el otro).
- Master: inserciones (si hay), volumen suavizado, protección contra NaN/Inf (se sustituyen por 0
  y se cuentan). Sin un Limitador en el master, si la mezcla supera 0 dBFS el medidor se pone rojo
  y la exportación PCM lo avisa como saturación.

## Transporte
- Reproducir/parar/localizar con rampas cortas (sin clics).
- Bucle exacto a muestra, también cuando el punto de bucle cae dentro de un bloque.
- Carga de CPU = tiempo del *callback* / tiempo disponible del bloque. Se cuentan sobrecargas (>90 %).
- La latencia "de salida" mostrada es **estimada** a partir del tamaño de búfer y la latencia
  que declara el sistema. La latencia de ida y vuelta **medida** es otra cosa: ver "Grabación".

## Medidores
- Pista y master: pico de muestra por canal (dBFS), retención 1,5 s, caída 26 dB/s.
- Master: RMS e indicador de saturación con contador.
- En la exportación: pico de muestra, **True Peak** (sobremuestreo 4x con sinc enventanado,
  aproximación a BS.1770-4 Anexo 2), **LUFS integrados** (BS.1770-4: ponderación K, bloques de
  400 ms con 75 % de solape, puertas -70 LUFS absoluta y -10 LU relativa) y RMS.

## Decodificación e importación
- WAV (PCM 8–32 bits y float), FLAC y MP3 con miniaudio, en un hilo de trabajo con progreso real.
- Se convierte a la frecuencia del proyecto con el remuestreador lineal de miniaudio con
  filtro paso bajo de orden 8. (Pendiente: remuestreador de mayor calidad para exportar a
  otra frecuencia.) El original queda intacto.
- Mono se mantiene mono; más de 2 canales se reduce a estéreo.
- Valores no finitos se sustituyen por 0.

## Crossfades automáticos
- `computeAutoCrossfades` (render_graph.cpp): para cada par de clips consecutivos de una pista con
  solape parcial, el anterior recibe un fundido de salida y el siguiente uno de entrada de la longitud
  del solape. Curva sen/cos (potencia constante); se multiplica con los fundidos manuales del clip.
- `Project::autoCrossfades` (por defecto activado, se guarda en el `.surge`).

## Automatización de volumen
- `Track::volumeAuto`: puntos (posición en muestras, dB de −60 a +6; −60 = silencio), ordenados.
- Interpolación lineal en dB entre puntos; antes del primero vale el primero y después del último, el último.
- Se aplica en el renderizador por muestra (búfer fijo, sin reservar memoria en el hilo de audio), después
  de sumar los clips de la pista y antes del fader/panorama. Lo mismo en tiempo real y en la exportación.

## Exportación
- WAV PCM 16/24 bits (dither TPDF opcional) o float 32. Escala simétrica 2^(N-1) con recorte
  en el máximo positivo.
- FLAC 16/24 bits (`services/export/flac_writer.cpp`), codificador propio sin dependencias:
  bloques de 4096 muestras, subtramas constante/literal/predictor fijo de orden 0–4, código Rice
  por particiones (orden 0–8, parámetros de 4 o 5 bits), estéreo independiente, izquierda/lateral,
  lateral/derecha o medio/lateral (el que menos ocupe), CRC-8 de cabecera, CRC-16 por trama y MD5 del
  audio en STREAMINFO. Usa el mismo cuantizador (`SampleQuantizer`) que el WAV: mismas muestras.
- Se escribe en `.part` y se renombra de forma atómica.
- Verificación: se vuelve a abrir el archivo y se comprueban duración, canales, frecuencia,
  que no esté vacío y que el pico coincida con lo renderizado (teniendo en cuenta el recorte).
- Pistas por separado: cada pista sola, con sus efectos, sus envíos y sus buses, sin los efectos ni el volumen del máster (una casilla lo lleva).
  Sumadas dan la mezcla sin máster: si un bus tiene un efecto que responde a lo que le llega (compresor, puerta, de-esser, saturación, limitador), la pista lleva la
  ganancia que le toca con la canción entera (`RenderGraph::whole`).
- **MP3** (v1.0, `services/export/mp3_writer.cpp`): LAME 3.100 cargado en tiempo de ejecución
  (`dlopen`/`LoadLibraryW`, y en la web otro módulo de WebAssembly; sin cabeceras ni enlace). CBR 320/192 o VBR V0 (`vbr_mtrh`), calidad 2, estéreo
  conjunto. Entrada en coma flotante recortada a ±1; trozos de 8192 muestras. Frecuencias de MP3: 32/44,1/48 kHz;
  las demás se convierten (familia de 44,1 → 44,1; resto → 48). Etiqueta ID3v2 (título en ISO-8859-1 y
  comentario) y **trama Xing/LAME** reescrita al final en su sitio (tras el ID3v2): guarda el retardo y el relleno
  del codificador, así el decodificador devuelve exactamente las muestras del proyecto (prueba: 144 000 de
  144 000, desfase 0, SNR 73 dB a 320 kb/s). Verificación con tolerancia: duración ±1 trama, canales,
  frecuencia y nivel medio (el pico se mueve al comprimir sin que se oiga: no sirve para saber si el archivo está bien).
  Si al releerlo el pico pasa de 0 dBFS y el de la mezcla no, se escribe otra vez más bajo (1.13).
- **Final de la canción** (1.13): se exporta hasta donde acaba el último clip y la cola de los efectos, pero lo que quede por
  debajo de −90 dBFS después del último clip se quita (`ExportRequest::music`). Con un rango o un clip elegidos a mano no se toca.
- **Cebado** (v1.0): si el master o un bus tienen latencia (limitador true peak), la exportación renderiza antes
  `RenderGraph::prerollFrames` (latencia del master + la mayor de los buses) y lo descarta, para que esas
  cadenas empiecen llenas: la primera muestra exportada es igual que en la simulación del mastering.
  Lo hace el propio `Renderer` en el primer bloque de línea temporal tras `reset()` (`cold_`), así que en directo
  pasa lo mismo que al exportar; la exportación solo lo hace por su cuenta si el cebado no cabe en `kMaxBlock`.

## Limitador true peak y mastering (v1.0)
- **Limitador true peak** (`FxType::TpLimiter`, `TpLimFx` en `dsp/effects/fx_processor.cpp`): estima el pico
  entre muestras con el mismo interpolador que el medidor (`truePeakCoeffs`: sinc con ventana de Blackman, 4
  fases, 24 coeficientes; `dsp/analysis/loudness.*`), así que lo que limita es lo que mide el informe. Por
  muestra: la ganancia necesaria es techo/pico (techo interno 0,02 dB por debajo); se toma el mínimo en una
  ventana deslizante de anticipación L = 2 ms (96 muestras a 48 kHz) con liberación exponencial y se suaviza con
  una media de L muestras (que nunca supera a la ganancia necesaria). Al final, recorte duro de seguridad en el
  techo. Latencia = 11 + L muestras (107 a 48 kHz), compensada como la de cualquier efecto. Resultado medido:
  tono de 12 kHz que pasa 3 dB del techo entre muestras → −1,020 dBTP con techo −1; el limitador normal deja
  +2,0 dBTP.
- **Mastering automático** (`services/mastering/mastering.*`, ventana en `ui/mastering/`): renderiza la mezcla
  sin el mastering anterior y con el fader del master a 0 dB; analiza LUFS integrados, true peak, PLR y energía
  por octavas (125 Hz–8 kHz). Cadena: EQ (paso alto 25 Hz y, si la pendiente se aleja más de 1 dB/oct de
  −3 dB/oct, estantes de como mucho ±2 dB que corrigen la mitad del exceso), compresor 1,5:1 (30/250 ms, rodilla
  6 dB, umbral = percentil 90 del RMS en bloques de 400 ms − 2 dB) y limitador true peak. La ganancia de
  entrada del limitador se busca simulando la cadena (método de la secante sobre los LUFS integrados, ≤ 8
  pasadas, ±0,1 LU). Las pruebas comprueban que lo exportado desde el proyecto es igual que la simulación (dif.
  máx. 0) y que todos los objetivos se alcanzan (−14,00 / −9,06 / −16,05 LUFS) sin pasar el techo.
- **Mezcla automática** (`services/producer/producer.*`, desde la 1.12 por grupos). La instrumental de SURGE y las voces que
  canta el programa son dos bloques: se miden enteros, con sus buses, y se mueven enteros. Lo suelto se mide pista a pista, con
  sus efectos y el fader a 0 dB. De cada cosa se miden los LUFS y, si hay voz y música, también dos zonas (0,7 a 2,8 kHz y 2,8
  a 11 kHz), que es donde están las palabras.
  - Música suelta: se compara con lo habitual en su papel (bombo −22, bajo −23...) y solo se mueve la que se aparta más de 5 dB.
  - Voz: `understood()` calcula lo que se entenderá con lo que va por delante en cada zona. Por debajo de 0,555 sube hasta
    0,60; por encima de 0,80 baja hasta 0,74; y nunca queda por detrás de la música.
  - Límites: ningún fader pasa de +6 dB y, sin un limitador en el master, la suma no pasa de −18 LUFS: si hace falta, baja todo
    lo mismo. Si nada se sale, no se toca nada y se dice.

## Mezcla (1.5)
- **Bus a bus** (`Bus::outputBus`, vacío = master): `edit::setBusOutput` rechaza el propio bus, buses que no
  existen y ciclos (sigue las salidas). En el grafo, `GBus::outBus` y `RenderGraph::busOrder` (de más profundo a
  menos: un bus se procesa después de todos los que le llegan). La latencia de un camino es la suma de las
  cadenas de los buses hasta el master: `readAhead` de cada pista = su cadena + camino de su bus + master, y el
  `prerollFrames` usa el camino más largo.
- **Sidechain** (`Effect::sidechain` = id de una pista; compresor y puerta): cada pista fuente deja en un bufer
  (`scBuf_`, hasta 16) su señal tras sus efectos y antes del fader (aunque esté silenciada) y se renderiza antes
  que quien la escucha (orden topológico en `buildRenderGraph`; los ciclos los impide `edit::setSidechain`).
  El detector usa `FxContext::scL/scR`, desplazado en cada sub-bloque.
- **Saturación con sobremuestreo** (`SatOs`: 0 = no, 1 = 2x, 2 = 4x): FIR de media banda de fase lineal
  (Kaiser; 79 coeficientes, −99 dB, y 27 para el paso de 4x, −92 dB), con la curva aplicada a 96 o 192 kHz.
  Latencia fija `kSatLatency` = 46 muestras en los tres modos (sin sobremuestreo, la entrada se retrasa lo mismo),
  así cambiar de modo no mueve el audio ni la compensación. La válvula filtra la continua a la frecuencia base.
  Un efecto guardado sin la clave `oversample` se abre en "No".
- **Automatización de parámetros** (`Track::paramAuto`, `ParamLane{target, points}`; target `pan` o
  `fx/<id>/<clave>`; los puntos llevan el valor en las unidades del parámetro). En el render, `GTrack::panAuto`
  se evalúa cada 32 muestras en el bucle del fader, y `GFx::autos` hace que `Renderer::processFx` procese el
  efecto en tramos de 32 muestras con el valor de cada tramo (posición = la del audio que entra a la cadena). Los
  tramos van al paso del control del propio efecto (`FxProcessor::untilControl()`), no al del bloque: el resultado
  no depende del tamaño de bloque. El corte de agudos del EQ es un filtro de estado variable (`MovingLowPass`, con
  la misma respuesta que el biquad): se puede automatizar deprisa sin chasquidos.
  El suavizado propio del efecto (30 ms) evita escalones. Al quitar un efecto se quita su automatización.
- **Preajustes** (`services/projects/fx_presets.h`): JSON `surge-preset` v1 en `<config>/Preajustes`, uno por
  archivo (`<tipo> - <nombre>.surgepreset` o `cadena - <nombre>.surgepreset`), escritura atómica. Al cargar se
  dan ids nuevos y se quita el sidechain.

## Grabación profesional (1.3)
- **Varias pistas a la vez**: se graban todas las pistas armadas. Cada una toma sus canales de la
  captura (`Track::inputChannel` / `inputStereo`, o el modo global de Ajustes con -1;
  `trackInputRoute` lo ajusta a los canales que hay). Un WAV por pista y un solo paso de deshacer.
- **Pinchazo automático** (`Project::punchEnabled`, `punchIn`, `punchOut`, guardados en el proyecto):
  la reproducción empieza `preRollBars` compases antes, la captura se recorta a la región con
  `edit::punchSegments` (10 ms más a cada lado para el fundido cruzado) y `edit::addPunchTakes` corta
  los clips que cruzan los bordes: fuera sigue sonando lo de antes y lo de dentro pasa a ser una toma
  anterior. Sin loop, la grabación se para sola un pulso después de `punchOut`.
- **Comping** (`edit::compRange`): en un tramo suena la toma elegida y el resto del grupo se silencia.
  Los clips del grupo se cortan en los bordes y la toma de la derecha de cada unión empieza 10 ms
  antes (fundido cruzado automático de igual potencia). Antes de cortar se quitan esos 10 ms de las
  uniones anteriores, así que repetir el comping en el mismo sitio no acumula solapes.

## Grabación (v0.3)
- **Dispositivo dúplex**: con la entrada activada (`AudioDeviceConfig::inputEnabled`) se abre un
  `ma_device_type_duplex` (captura f32 con **todos los canales del dispositivo**, hasta 16, misma
  frecuencia que la salida; desde la 1.3). `inputChannels()` dice cuántos llegan; la captura va
  intercalada con ese número de canales y hay un pico por canal (`takeInputPeaksAll`). La
  monitorización usa las entradas 1 y 2 (la 1 en los dos lados si es mono). Si falla con la entrada elegida se prueba la predeterminada y, si tampoco, se
  abre solo la salida y `AudioEngineStats::inputError` explica por qué. En duplex miniaudio entrega
  la entrada y pide la salida en el mismo *callback*, con la misma cuenta de muestras.
- **Captura sin bloqueos**: `SpscFloatRing` (un productor, un consumidor, potencia de 2,
  2^22 floats ≈ 43 s estéreo a 48 kHz). El hilo de audio escribe; la interfaz vacía la cola en
  cada fotograma (`drainCapture`) y escribe el WAV. Si la cola se llenase, se cuentan las muestras
  perdidas (`droppedCaptureFrames`) y se avisa; nunca se bloquea el *callback*.
- **Qué se graba**: con la grabación activada, la entrada de cada bloque que el transporte
  reproduce (no la cuenta previa). `recordStartPosition()` es la posición del transporte del
  primer bloque grabado. La muestra k de la captura corresponde a la posición
  `inicio + k − latencia` (`edit::recordSegments`), de modo que el clip se crea con
  `offset = latencia` y empieza en `inicio`. Con loop, cada vuelta es una toma.
- **Archivo**: `WavStreamWriter` escribe WAV float 32 a medida que llega (desde el hilo de interfaz,
  no desde el de audio) y reescribe la cabecera cada segundo de audio.
- **Metrónomo**: clic de 30 ms (seno con caída exponencial; 1760 Hz en el primer tiempo del compás,
  1100 Hz en el resto) generado en `start()`. Se suma a la salida después de las rampas del
  transporte. Rejilla desde la posición 0 del proyecto; tempo = ppm × (denominador / 4) y
  numerador tiempos por compás. No pasa por el renderizador: no se exporta ni se graba (salvo que
  vuelva por el aire o un cable, claro).
- **Cuenta previa**: `playWithCountIn(n)`: al arrancar suenan n muestras solo de metrónomo; el
  transporte no avanza ni se graba; después el proyecto arranca con su rampa de entrada.
- **Monitorización por software**: entrada × ganancia sumada a la salida (con la latencia del sistema).
- **Medición de latencia de ida y vuelta** (`dsp/analysis/latency.*`): 5 ráfagas de ruido blanco
  distintas de ~10 ms con ventana de Hann, separadas 0,5 s, a la salida (sustituyen a todo lo demás);
  la entrada se captura desde la misma muestra durante señal + 500 ms. Cada ráfaga se busca por
  correlación cruzada normalizada hasta 400 ms de retardo. Se da por **medida** solo si se encuentran
  las 5 con correlación ≥ 0,25 y los 5 retardos difieren ≤ 2 muestras; el valor es la mediana.
  También detecta polaridad invertida. Se guarda con la configuración con que se midió
  (`salida|entrada|frecuencia|búfer`) y solo se usa para compensar con esa misma configuración.
  Sin medida no se compensa (y se avisa); la estimación del sistema se muestra aparte como estimación.
- Comprobado con un bucle real salida→entrada (PulseAudio, sumidero nulo y su monitor): 897
  muestras con búfer de 256 y 3585 con búfer de 1024, idénticas en 3 mediciones seguidas. Con la
  CPU muy cargada el propio PulseAudio varía su latencia y la medición se rechaza como inestable.

## Efectos, inserciones, envíos y buses (v0.4)
- **Modelo** (`engine/timeline/project.h`): `Effect` (id, tipo, activo, 16 parámetros), `Track::inserts`,
  `Track::sends` (bus, nivel en dB, antes/después del fader), `Track::outputBus`, `Bus` (volumen,
  panorama, mute, inserciones) y `Project::masterInserts`. Máximo 8 efectos por cadena, 8 envíos por
  pista y 32 buses. Las tablas de parámetros (nombre, unidad, rango, escala, valor por defecto) están en
  `dsp/effects/fx_params.*`; el proyecto guarda los parámetros por clave, así que reordenar la tabla
  no rompe proyectos.
- **Procesadores** (`dsp/effects/fx_processor.*`): una clase por efecto. Toda la memoria (líneas de
  retardo de reverb y delay, hasta 4 s) se reserva en el constructor, en el hilo de interfaz.
  `process()` y `reset()` no reservan ni bloquean.
- **Estado entre grafos**: el `RenderGraph` lleva solo los parámetros y un puntero al procesador. Los
  procesadores viven en un `FxRegistry` (por id de efecto) que la interfaz reutiliza al construir cada
  grafo, así que mover un control no corta la cola de la reverb ni reinicia envolventes; el grafo los
  mantiene vivos (`keepAliveFx`) mientras el hilo de audio pueda usarlos. Cada exportación usa
  procesadores nuevos (estado limpio y ningún procesador compartido entre hilos).
- **Suavizado y determinismo**: los parámetros se suavizan con una constante de 30 ms (en escala
  logarítmica para frecuencias y tiempos) y los coeficientes se recalculan cada 32 muestras contadas
  desde el último `reset()`. Por eso el resultado es idéntico con cualquier tamaño de bloque
  (comprobado bit a bit con bloques de 7, 333, 1000 y 2048 muestras).
- **Activar/puentear**: fundido lineal de 10 ms entre la señal directa y la procesada. Al activar un
  efecto puenteado se vacía su estado. Las colas se vacían al empezar a reproducir (`Renderer::reset`
  incrementa una época que cada procesador compara).
- **Seguridad**: si la salida de una cadena contiene NaN o infinito, se vacían sus efectos y ese bloque
  sale en silencio (un valor inválido no puede quedarse circulando en una realimentación). Los
  números subnormales se ponen a cero en las realimentaciones.
- **Flujo de señal de una pista con efectos o envíos**: clips → suma estéreo antes del fader (las
  fuentes mono entran por los dos canales) → polaridad → inserciones → automatización, volumen y
  panorama (ley de potencia constante si todas las fuentes de la pista son mono; balance si hay alguna
  estéreo) → salida (master o bus). Envío antes del fader: tras las inserciones, sin fader ni
  automatización pero sí con mute/solo; después del fader: la señal de salida. Una pista sin efectos ni
  envíos usa exactamente el camino de la 0.3.
- **Buses**: se suman las pistas y envíos → inserciones del bus → volumen y balance → master. Las
  inserciones del master van antes del fader del master.
- **Algoritmos**: biquads del "Audio EQ Cookbook" (R. Bristow-Johnson) en doble precisión; corte de
  graves del EQ = Butterworth de 4.º orden (dos secciones). Compresor feed-forward con detector de
  pico (caída de 5 ms), curva de rodilla suave en dB y suavizado de ataque/liberación de la ganancia.
  De-esser: detector tras un paso alto de 2.º orden; en modo "solo agudos" aplica una estantería de
  agudos cuyo nivel sigue a la reducción (sin desfase entre bandas). Reverb con la afinación pública
  de Freeverb (8 filtros peine con amortiguación + 4 pasatodo por canal, escalados a la frecuencia
  del proyecto). Delay con interpolación lineal. Limitador: ganancia instantánea = techo / pico con
  recuperación exponencial; el techo es de pico de muestra.
- **Cola en la exportación**: `RenderGraph::tailFrames` estima la cola (reverb: tiempo hasta −60 dB
  del filtro peine más largo; delay: repeticiones hasta −60 dB) y "Proyecto completo" la añade al final.

## Tono y afinación: SURGE TUNE (v0.7)
Código en `dsp/pitch/` (análisis y PSOLA), `services/tune/` (región de un clip) y `ui/tune/` (ventana).
- **Detección** (`pitch::Detector`): YIN sobre la señal diezmada a ~11 kHz (paso alto y media de
  `round(sr/11025)` muestras), umbral 0,15, y refinado del periodo a la frecuencia completa con
  interpolación parabólica. Rango 65–1000 Hz; ventana ≈ 2 periodos máximos; un análisis cada 5 ms
  (240 muestras a 48 kHz). Sin tono si la claridad < 0,70 o el nivel RMS < 0,0018. Sin reservas de memoria en
  `detect()`.
- **Pista de tono** (`pitch::analyze` + `cleanTrack`): corrige saltos de octava contra la mediana de ±7
  análisis, rellena huecos de 1–2 análisis si la altura apenas cambia, quita islas de menos de 3 y aplica una
  mediana de 3.
- **Notas** (`segmentNotes`): curva mediana de 5 y media móvil de ±15 análisis; una nota termina cuando la media
  se aparta más de 0,6 semitonos de la mediana de la nota durante 3 análisis; el límite se lleva al mayor salto
  cercano. Notas de menos de 8 análisis se unen a la vecina más parecida. Así el vibrato no rompe la nota.
- **Tonalidad**: correlación del histograma de clases de altura (ponderado por duración) con los 24 perfiles
  de Krumhansl-Kessler; exige ≥ 100 análisis con tono y ≥ 3 clases.
- **Curva de corrección** (`correctionCurve`): desplazamiento por nota (objetivo − centro)·cantidad,
  interpolado entre notas y suavizado sin desfase con la constante de "Transición"; dentro de la nota resta
  aplanar·(altura − centro). Limitada a ±12 semitonos; 0 sin tono.
- **PSOLA** (`pitch::PsolaShifter`): latencia fija L = 2·periodo máximo + paso + 32 (1734 muestras, 36 ms a
  48 kHz). Marcas de análisis a un periodo; marcas de salida separadas por periodo/relación. Cada grano
  (ventana de Hann de semilongitud min(P entrada, P salida)) sale de la marca de entrada anterior a la de
  salida; normalización por la suma de ventanas (mínimo 0,5). En tramos sin tono las marcas de salida
  coinciden con las de entrada: reconstrucción exacta. Trabaja en pasos de ≤ 256 muestras, también en el
  mismo búfer.
- **Efecto Afinación automática** (`TuneFx`): detecta en mono cada 5 ms, elige la nota de la escala más
  cercana con histéresis de 0,15 semitonos, suaviza el desplazamiento con `1 − e^(−paso/(velocidad·sr))`
  y lo entrega al PSOLA. La mezcla usa la señal seca retrasada lo mismo que la húmeda.
- **Compensación de latencia**: `FxProcessor::latency()`; el grafo suma la latencia de las inserciones de cada
  pista (activas o no), la del bus de salida y la del master, y lee los clips de esa pista con ese adelanto
  (`readAhead`). Tras un salto o al empezar, la cadena se "ceba" con las L muestras anteriores. Un efecto con
  latencia siempre se procesa; puenteado, mezcla con su propia entrada retrasada. Comprobado: error ≤ 3e-8
  frente a la pista sin efecto.
- **Editor**: los datos (región del original, notas con centro y objetivo, tonalidad, cantidad, aplanado,
  transición) se guardan en el clip (`ClipTune`, clave `tune` del `.surge`). El audio afinado es un medio
  derivado con id `tune-<FNV-1a de los datos que cambian el sonido>`: deshacer vuelve a un id ya calculado y
  lo que falta se recalcula en segundo plano. Se escribe en float 32 en `Audio/Edited` al guardar.

## Restauración (v0.8)
Código en `dsp/restore/` (algoritmos, un canal en memoria), `services/restore/` (clip completo) y
`ui/restore/` (ventana). Implementación propia. Orden por canal: saturación → clics → zumbido → ruido.
- **Saturación** (`repairClipping`): tramos de ≥ 3 muestras seguidas del mismo signo pegadas al pico
  (|x| ≥ pico·(1−1e-5)). Cada tramo se rellena con un polinomio de grado 4 ajustado por mínimos cuadrados a
  K = max(5, 0,3·L) muestras buenas de cada lado (sin cruzar otros tramos recortados). Prudencia: magnitud =
  min(tope, nivel + 0,85·(ajuste − nivel)), tope = min(1,4·nivel, nivel + 1,5·pendiente del borde·L/4); solo
  se aplica si es mayor que el original y con su signo. Puede pasar de 1,0: el clip lleva su ganancia.
- **Clics** (`removeClicks`): predicción lineal (orden 24) por bloques de 2048 con media ventana de contexto.
  Nivel de detección = mínimo del residuo hacia delante y hacia atrás, cada uno dividido por su escala robusta
  (mediana), lo que localiza el núcleo del clic. Umbral 10/sensibilidad; 3 pasadas (la primera a 4× el umbral);
  dentro de cada bloque hasta 8 iteraciones, primero las zonas más fuertes (semilla ≥ 0,75·máximo), recalculando
  el modelo. Cada zona (±2 muestras, ≤ 2 ms) se rellena por interpolación LSAR con un modelo de orden 32
  estimado en las 1024 muestras anteriores.
- **Zumbido** (`detectHum`/`removeHum`): detección comparando la energía en 50/60 Hz y armónicos con su
  entorno (media de los armónicos 1–3 o la fundamental sola); eliminación con filtros de muesca de 4 Hz de
  ancho en la fundamental y hasta 8 armónicos, ida y vuelta (sin desfase).
- **Ruido** (`reduceNoise`): sustracción espectral de potencia con suelo (FFT de 2048 a 44,1/48 kHz, escalada
  con la frecuencia; salto N/4, ventana raíz de Hann en análisis y síntesis). Perfil por banda: media de un
  tramo elegido, o percentil 10 de toda la señal × 2,73 (media de un ruido de Rayleigh) en automático.
  Sobresustracción 2·sensibilidad; la ganancia baja de forma gradual (media con la anterior), se suaviza en
  frecuencia (1-2-1) y nunca baja de la reducción pedida (12 dB por defecto).
- **Clip**: los ajustes se guardan en el clip (`ClipRestore`, clave `restore` del `.surge`). El audio restaurado
  es un medio derivado con id `rest-<FNV-1a del original y los ajustes que cambian el sonido>`, calculado en
  segundo plano y escrito en float 32 en `Audio/Edited` al guardar. Si el clip además está afinado, TUNE
  trabaja sobre el restaurado (`tune.sourceMediaId` = id restaurado).
- Medido (60 s estéreo a 48 kHz, CPU del contenedor): todo junto 2,9 s (21× tiempo real); ruido 1,5 s; clics
  0,9 s; zumbido 0,4 s; saturación 0,02 s.

## Letras (v0.8)
`services/lyrics/`: lector de `.lrc` (BOM, CRLF, varias etiquetas `[mm:ss.xx]` por línea, `[offset:]`,
`[ti:]`/`[ar:]`; los corchetes que no son etiquetas quedan en el texto) y de texto plano; escritura `.lrc`
(`[mm:ss.cc]`) y `.txt`. Las líneas se guardan en el proyecto (`lyrics`: `[[muestra, texto], ...]`, −1 = sin
tiempo). El apuntador busca la línea actual con una búsqueda binaria sobre los tiempos.

## Instrumentos y MIDI (v0.9)
- **Modelo**: un `Clip` con `midi = true` lleva `notes` (`MidiNote`: inicio y duración en muestras relativos al
  origen del clip, altura, velocidad). Una pista tiene `kind` Audio o Instrument; la de instrumento guarda
  `instrument` (tipo SURGE Synth o Sampler, 16 parámetros por clave como los efectos y, en el Sampler, la ruta
  de la muestra). Las ediciones de notas son funciones puras en `engine/timeline/midi_edit.*` (añadir, mover,
  alargar, borrar, cuantizar a la rejilla de la línea temporal, ajustar el clip a sus notas).
- **Procesado** (`dsp/instruments/`): `InstrumentProcessor` vive en un registro por pista (como los efectos),
  así las voces siguen sonando entre grafos. 16 voces; si no hay una libre se usa la más silenciosa de las que se están soltando o, si no, la más antigua. SURGE Synth: 2 osciladores
  con antialias PolyBLEP, filtro de estado variable con envolvente, ADSR. Sampler: lectura con interpolación
  de Hermite (4 puntos) y paso `2^((nota − raíz + afinación)/12)` corregido por la frecuencia de la muestra. El grafo recibe las
  notas de la línea temporal ordenadas por inicio; el render es por eventos dentro del bloque, así el resultado
  no depende del tamaño de bloque (prueba con bloques distintos). Coste medido: 16 voces del Synth, 10 s de audio
  en 0,17 s (61× tiempo real).
- **SURGE 808, Kit, Keys, Piano, Cuerdas pulsadas, Conjuntos, Viento, Lead y Transiciones** (`inst_*.cpp`): cada uno
  es un `InstrumentEngine` (`inst_engine.h`) que `InstrumentProcessor` crea fuera del hilo de audio. Mandos descritos
  con `FxParamInfo` y preajustes con nombre (`instrumentPresets`). Control por voz cada 16 muestras contadas desde
  el inicio de la nota, así tampoco dependen del tamaño de bloque. Las piezas del Kit están en `kit_pieces.*`.
  Al saltar de sitio (`jumpEngine`) las notas que empezaron hace menos de 1024 muestras se tocan desde su principio:
  con buses de latencia, la primera nota de la canción no pierde el ataque.
- **En vivo**: las notas del teclado del ordenador y las que suenan al editar van al instrumento por una cola sin
  bloqueos (un productor, la interfaz; un consumidor, el hilo de audio), también con el transporte parado.
- **Cola**: el final de la exportación incluye la liberación de las notas (`instrumentTailSeconds`).
- **Archivos `.mid`** (`services/midi/smf.*`): lectura de formatos 0 y 1 (estado en curso, nota con velocidad 0
  = soltar, metaeventos y SysEx saltados, archivos dañados → error sin fallo) y escritura de formato 1 con 960
  pulsos por negra al tempo del proyecto.

## Plugins VST3 (v0.9)
- **Solo interfaces**: se usa `third_party/vst3sdk/pluginterfaces` (MIT). La carga del módulo es propia:
  `dlopen` + `ModuleEntry`/`ModuleExit` en Linux, `LoadLibraryW` + `InitDll`/`ExitDll` en Windows; el binario se
  busca en `Contents/<arquitectura>-linux/<nombre>.so` o `Contents/x86_64-win/<nombre>.vst3` (o el archivo
  `.vst3` suelto en Windows).
- **Búsqueda sin ejecutar código**: `scan()` recorre las carpetas estándar y las añadidas (Ajustes) y solo lista
  carpetas `.vst3`; los nombres de las clases salen de `Contents/Resources/moduleinfo.json` (JSON5: se quitan
  las comas finales). El código del plugin se ejecuta únicamente al añadirlo (tras un aviso) o al abrir un
  proyecto que lo usa.
- **Anfitrión**: objetos propios para `IHostApplication` (crea `IMessage`/`IAttributeList`), flujo en memoria
  para el estado, cambios de parámetros con memoria fija (256 colas), lista de eventos vacía y un
  `IComponentHandler` que pasa las ediciones del editor al audio por un anillo SPSC de 8192 cambios. Componente y
  controlador juntos o separados (conectados con `IConnectionPoint`).
- **Proceso**: tiempo real, 32 bits, bloque máximo 2048. Bus principal estéreo (o mono si el plugin no acepta
  estéreo); los buses auxiliares reciben silencio. `process()` del lado del audio no reserva memoria.
- **Estado**: bloque propio "SV3S" v2 = estado del componente + del controlador + valores de los parámetros del
  controlador. Los valores hacen falta porque con el transporte parado el procesador no recibe cambios y su
  estado se quedaría atrás; al aplicar el estado se reenvían al procesador. Se guarda en base64 dentro del
  efecto (`plugin`: formato, ruta, uid, nombre, fabricante, estado) y el proyecto pasa al formato 3.
- **En la mezcla**: un plugin es un efecto más (`FxType::Plugin`, `PluginFx`). El `FxRegistry` reutiliza la
  instancia si el plugin es el mismo y aplica el estado si cambió (deshacer, abrir). La latencia que declara se
  compensa como la de SURGE TUNE; al puentearlo se usa la entrada retrasada lo mismo, así no hay saltos. La cola
  de la exportación es la que declara el plugin (infinita = 30 s). Cada exportación carga su propia instancia.
- **Si falta**: el efecto deja pasar el audio sin procesar, conserva su estado guardado y muestra el error.

## Pendiente
Mastering con EQ dinámico o multibanda, ASIO, automatización en buses, master y plugins,
sidechain desde buses o entradas externas, compensación de latencia en envíos a buses y en la fuente del sidechain,
congelado de pistas, remuestreo de alta calidad.
VST3: ventana propia del plugin, instrumentos VST3 (eventos MIDI hacia el plugin), aislar los plugins en otro
proceso, automatización de sus parámetros. MIDI: entrada por hardware, cambios de tempo.
