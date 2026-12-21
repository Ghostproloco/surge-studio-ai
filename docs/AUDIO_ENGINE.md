# Motor de audio de SURGE STUDIO AI (v0.3)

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
- Master: volumen suavizado, protección contra NaN/Inf (se sustituyen por 0 y se cuentan).
  **No hay limitador**: si la mezcla supera 0 dBFS, el medidor se pone rojo y la exportación
  PCM lo avisa como saturación.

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
- Pistas por separado: se renderiza cada pista en solo, con el mismo master.

## Grabación (v0.3)
- **Dispositivo dúplex**: con la entrada activada (`AudioDeviceConfig::inputEnabled`) se abre un
  `ma_device_type_duplex` (captura f32 estéreo, misma frecuencia que la salida; una entrada mono
  llega duplicada). Si falla con la entrada elegida se prueba la predeterminada y, si tampoco, se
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

## Pendiente
ASIO, inserciones y envíos (fase 4), compensación de retardo de plugins, congelado de pistas,
remuestreo de alta calidad, pinchazo automático (punch in/out), grabar varias pistas a la vez.
