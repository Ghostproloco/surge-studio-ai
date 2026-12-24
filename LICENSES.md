# Inventario de licencias

Todas las dependencias incluidas en el programa permiten uso comercial y distribución en un programa de código cerrado.
Excepción a revisar: los pesos del modelo de separación HTDemucs, que no se incluyen y cuya licencia no está clara (ver "Separación de pistas").
Los textos completos están en `licenses/` y se copian junto al ejecutable.

| Componente | Versión | Uso | Licencia | Obligaciones |
|---|---|---|---|---|
| Dear ImGui (rama docking) | 1.91.9 | Interfaz | MIT | Conservar aviso de copyright. Parche propio al abrir y cerrar ventanas (ver abajo) |
| SDL2 | 2.30.11 | Ventana, entrada, OpenGL | zlib | Ninguna obligatoria (se agradece mención) |
| miniaudio | 0.11.26 | E/S de audio, decodificación WAV/FLAC/MP3 | Dominio público o MIT-0 (a elegir) | Parches propios en Web Audio y en la captura de PulseAudio, y MP3 leídos en coma flotante (ver abajo) |
| nlohmann/json | 3.11.3 | Proyecto y ajustes JSON | MIT | Conservar aviso |
| Inter | 4.1 | Tipografía de la interfaz | SIL OFL 1.1 | No vender la fuente por separado; conservar licencia |
| JetBrains Mono | 2.304 | Tipografía numérica | SIL OFL 1.1 | Igual que Inter |
| VST 3 SDK de Steinberg (solo `pluginterfaces`) | 3.8 (commit 3cdf9ca5) | Interfaces para alojar plugins VST3 | MIT | Conservar aviso (`licenses/VST3SDK-MIT.txt`). "VST" es marca de Steinberg: no se usa el logotipo |
| LAME | 3.100 | Codificador MP3 (v1.0), **biblioteca aparte cargada en tiempo de ejecución** | GNU LGPL 2.0 o posterior | No se enlaza ni se incluyen sus cabeceras; se distribuye `libmp3lame-0.dll` con su licencia (`licenses/LAME-LGPL.txt`) y su código fuente (`licenses/lame-3.100.tar.gz`); se puede sustituir la DLL. En la web es otro módulo (`lame.js` y `lame.wasm`), que va con su licencia y su código fuente en la misma carpeta. Único cambio: de compilación (`third_party/lame/README.md`) |
| NSIS | 3.09 | Generar el instalador de Windows (v1.0) | zlib/libpng (el código que queda en el instalador) | Ninguna obligatoria |
| mingw-w64 runtime (libgcc, libstdc++, winpthreads) | del compilador | Ejecutable Windows (enlazado estático) | GPL con excepción de runtime / MIT-ZPL | Sin obligaciones para el programa |

Los decodificadores de MP3 (dr_mp3) y FLAC (dr_flac) van incluidos en miniaudio bajo la misma
licencia. Las patentes de MP3 expiraron en 2017 (también para codificar con LAME).

SURGE PRODUCER (v1.0) y el mastering automático son código propio, sin modelos ni servicios externos.

## Descartados y por qué
- **JUCE**: AGPLv3 o licencia comercial de pago. No se usa.
- **ASIO SDK (Steinberg)**: gratuito pero con licencia propia que hay que aceptar y que no
  permite redistribuir el SDK. Pendiente de decisión del propietario; el soporte ASIO queda
  marcado como pendiente. WASAPI cubre la v0.1.
- **VST3 SDK completo** (`public.sdk`, VSTGUI, ejemplos): no hace falta. Se usan solo las interfaces (MIT, versión 3.8 comprobada en la 0.9); la carga de módulos y los objetos del anfitrión son propios. Los ejemplos de Steinberg (AGain, ADelay) solo se compilaron en el entorno de desarrollo para probar, no se incluyen.
- **FFmpeg dentro del programa**: LGPL/GPL según compilación; no se distribuye para no condicionar la distribución. Solo
  llega, dentro de PyAV, si la persona instala "Audio desde enlaces" en su equipo (ver esa sección).

## Voice Lab (v0.5 y v0.6)
Código incluido en el programa (`ai_worker/`): implementación propia en Python/PyTorch de HuBERT,
RMVPE, el sintetizador RVC y su entrenamiento (codificador posterior, discriminadores, pérdidas),
el formato `.surgevoice` y un lector/escritor propio de safetensors. Sigue la arquitectura y la cadena de RVC para ser compatible con sus
modelos: avisos MIT en `licenses/RVC-MIT.txt`.

Se descargan **en el equipo del usuario, solo si acepta instalar el motor** (no van dentro del
instalador ni del repositorio):

| Componente | Versión | Origen | Licencia |
|---|---|---|---|
| Python (solo en Windows y si no hay uno que sirva) | 3.13.17 | nuget.org, paquete `python` de la Python Software Foundation | PSF License 2 |
| PyTorch | 2.16.0 | PyPI | BSD-3-Clause |
| NumPy | 2.5.5 | PyPI | BSD-3-Clause |
| SciPy | 1.18.1 | PyPI | BSD-3-Clause |
| faiss-cpu | 1.16.1 | PyPI | MIT |
| einops | 0.8.1 | PyPI | MIT |
| Pesos HuBERT base (`hubert_base.pt`) | revisión `e6d0c1a` | Hugging Face `lj1995/VoiceConversionWebUI` | MIT |
| Pesos RMVPE (`rmvpe.pt`) | revisión `e6d0c1a` | Hugging Face `lj1995/VoiceConversionWebUI` | MIT |
| Preentrenados v2 con entonación (`f0G32k/40k/48k.pth`, `f0D32k/40k/48k.pth`), solo al entrenar a esa frecuencia | revisión `e6d0c1a` | Hugging Face `lj1995/VoiceConversionWebUI` (`pretrained_v2/`) | MIT |

Los modelos de voz (`.pth`, `.surgevoice`) los aporta o entrena la persona usuaria; el programa no incluye ninguno.
Los preentrenados se verifican por tamaño y SHA-256 fijados y se cargan con `weights_only=True`.

## Audio desde enlaces (v1.10)
Código propio en `ai_worker/surge_voice/links*.py`, `media.py` y `commands_links.py`. Los paquetes que usa **no van en el
programa, el instalador ni el repositorio**: se bajan de pypi.org al equipo de la persona, con su huella SHA-256 fijada en
`ai_worker/requirements-enlaces.txt`, solo si pulsa instalar.

| Paquete | Versión | Uso | Licencia |
|---|---|---|---|
| yt-dlp | 2026.12.12 | Bajar el audio de un enlace | Unlicense |
| yt-dlp-ejs | 0.9.0 | Guiones que pide YouTube | Unlicense, MIT e ISC |
| deno | 2.9.9 | Ejecutar esos guiones sin acceso a disco ni a red | MIT |
| PyAV (`av`) | 19.1.0 | Abrir audio y vídeo | BSD-3-Clause; **dentro lleva FFmpeg y otras bibliotecas LGPL y GPL (x264, x265)** |
| NumPy | 2.5.5 | Muestras de audio | BSD-3-Clause |
| certifi | 2026.11.20 | Certificados de Mozilla | MPL-2.0 |
| pycryptodomex | 3.24.2 | Descifrar el audio que las webs reparten en trozos cifrados (AES-128, no es DRM) | BSD-2-Clause y dominio público |

Por las piezas GPL, PyAV no se puede meter dentro del instalador sin revisarlo antes.

Las condiciones de YouTube no permiten bajar vídeos de otras personas sin su autorización ni con herramientas ajenas a la
web. La ventana lo dice, pide declarar de quién es cada audio y no tiene cuentas, cookies ni forma de saltarse vídeos
privados o de pago. Usarlo con YouTube o no es decisión de la empresa.

## Voz automática (v1.10)
Implementación propia, sin código ni modelos nuevos, a partir de la literatura publicada:
- Reducción de ruido: log-MMSE (Y. Ephraim y D. Malah, "Speech enhancement using a minimum mean-square error log-spectral
  amplitude estimator", IEEE TASSP 1985).
- Reducción de eco: predicción lineal con retardo, WPE (T. Nakatani y otros, "Speech dereverberation based on
  variance-normalized delayed linear prediction", IEEE TASLP 2010).
- Separar a las personas que hablan: tono y timbre medidos en la señal. No usa modelos de huella de voz.

## Canciones cantadas (v1.11)
Código propio en `ai_worker/surge_voice/guide.py`, `expression.py`, `singer.py` y `commands_sing.py`: lector de los pesos, reparto de los
sonidos, tono, fuerza y respiraciones calculadas. No lleva grabaciones de nadie. Los paquetes y la voz guía **no van en el programa, el
instalador ni el repositorio**: se bajan al equipo de la persona, solo si pulsa instalar, con su huella SHA-256 fijada en
`ai_worker/requirements-guia.txt` y en `guide.py`.

| Componente | Versión | Origen | Uso | Licencia |
|---|---|---|---|---|
| Scylla's Band v4 (red, voces y vocabularios) | revisión `cb0f338` | Hugging Face `spybyscript/scyllasband` | Cantar la letra antes de convertirla | Apache-2.0 |
| Vocos, dentro de lo anterior | — | el mismo | De la red al sonido | MIT, © 2023 Charactr Inc. |
| LiteRT (`ai-edge-litert`) | 2.2.0 | PyPI | Ejecutar los `.tflite` en la CPU | Apache-2.0 |
| backports-strenum | 1.2.8 | PyPI | Lo pide LiteRT | MIT |
| flatbuffers | 26.12.11 | PyPI | Leer los `.tflite` | Apache-2.0 |
| ml-dtypes | 0.7.0 | PyPI | Tipos de números | Apache-2.0 |
| protobuf | 7.37.1 | PyPI | Lo pide LiteRT | BSD-3-Clause |
| tqdm | 4.70.2 | PyPI | Lo pide LiteRT; no se usa | MPL-2.0 y MIT |
| colorama (solo Windows) | 0.4.6 | PyPI | Lo pide tqdm | BSD-3-Clause |
| typing-extensions | 4.16.0 | PyPI | Lo pide LiteRT | PSF-2.0 |
| NumPy | 2.5.5 | PyPI | La del motor de voz | BSD-3-Clause |

Ninguna de esas licencias impide vender las canciones ni obliga a nombrar a nadie en ellas. Si algún día la voz guía se reparte dentro del
instalador, van con ella su `LICENSE` y su `THIRD_PARTY_NOTICES.md`. Su autor dice que la entrenó «sobre todo con voz sintética»; no dice de quién
es el canto del que aprendió a cantar.

## IA de música (v1.14)
Código propio en `ai_worker/music_worker.py` y `ai_worker/surge_music/`. La red y los paquetes **no van en el programa, el instalador ni el
repositorio**: se bajan al equipo de la persona, solo si pulsa instalar, con su huella SHA-256 fijada en `ai_worker/surge_music/weights.py` y en
`ai_worker/requirements-music.txt`. Más en `docs/MUSIC_AI.md`.

| Componente | Versión | Origen | Uso | Licencia |
|---|---|---|---|---|
| ACE-Step 1.5 (redes normal, grande y planificador) | revisiones `19671f4`, `200ba99` y `4bf7b60` | Hugging Face `ACE-Music` | Tocar la instrumental | MIT |
| Qwen3-Embedding-0.6B, dentro de lo anterior | — | el mismo | Leer la petición | Apache-2.0 |
| PyTorch | 2.16.0 | PyPI, o `download.pytorch.org` con NVIDIA | Calcular | BSD-3-Clause; las bibliotecas de NVIDIA que trae, con su licencia |
| diffusers | 0.43.0 | PyPI | Las piezas de la red y su orden de trabajo | Apache-2.0 |
| huggingface-hub | 2.8.0 | PyPI | Lo piden los dos primeros; SURGE lo deja sin conexión | Apache-2.0 |
| safetensors | 0.8.0 | PyPI | Leer los pesos | Apache-2.0 |
| tokenizers | 0.23.3 | PyPI | Partir el texto | Apache-2.0 |
| transformers | 5.27.1 | PyPI | Leer la petición y el planificador | Apache-2.0 |

Los demás paquetes que piden esos, también de PyPI:
- Apache-2.0: hf-xet 1.8.2, importlib-metadata 10.2.0, kernels 0.19.3, lazy-importer 0.1.0, requests 2.34.2.
- Apache-2.0 AND CNRI-Python: regex 2026.11.19.
- Apache-2.0 OR BSD-2-Clause: packaging 26.4.
- BSD-2-Clause: pygments 2.21.1.
- BSD-3-Clause: click 8.5.1, colorama 0.4.6 (solo Windows), fsspec 2026.9.0, httpcore2 2.18.2, httpx2 2.18.2, idna 3.22.
- BSD-3-Clause AND 0BSD AND MIT AND Zlib AND CC0-1.0: numpy 2.5.5.
- ISC: shellingham 1.5.4.
- MIT: annotated-doc 0.0.7, annotated-types 0.8.0, anyio 4.16.0, charset-normalizer 3.5.3, filelock 4.7.0, h11 0.16.0, markdown-it-py 4.4.0, mdurl 0.1.2, pydantic 2.14.4, pydantic-core 2.50.5, pyyaml 6.0.5, rich 15.0.0, tomlkit 0.15.3, truststore 0.10.5, typer 0.29.5, typing-inspection 0.4.5, urllib3 2.8.1, zipp 4.1.2.
- MIT-CMU: pillow 13.0.0.
- MPL-2.0: certifi 2026.11.20.
- MPL-2.0 AND MIT: tqdm 4.70.2.
- PSF-2.0: typing-extensions 4.16.0.

Ninguna de esas licencias impide vender lo que se hace con ellas ni obliga a nombrar a nadie. Los autores de ACE-Step dicen que la entrenaron con
música con licencia, de dominio público y sintética, y que su uso comercial está permitido; SURGE no lo ha comprobado por su cuenta. Las tiendas y
distribuidoras (DistroKid, Spotify...) preguntan si una canción lleva IA: hay que decirlo, y la ventana lo recuerda.

## Separación de pistas (v0.8)
- **Código de Demucs 4.0.1** (Meta Platforms, Inc.), incluido reducido en `ai_worker/surge_voice/demucs/`:
  MIT, texto en `licenses/Demucs-MIT.txt` (y `LICENSE` en esa carpeta).
- **Pesos del modelo HTDemucs** (`htdemucs_955717e8-8726e21a.th`): **NO van en el programa ni en el
  repositorio**; se descargan en el equipo del usuario del servidor oficial `dl.fbaipublicfiles.com` cuando
  separa por primera vez y acepta el aviso. **Su licencia no está clara**: el README del repositorio mantenido
  de Demucs (github.com/adefossez/demucs) dice que el código es MIT pero que "la licencia de los pesos no está
  clara", porque MUSDB contiene datos solo utilizables para investigación (el modelo se entrenó con MUSDB HQ
  más 800 canciones adicionales). Por eso la app lo avisa antes de descargar y recomienda comprobar los
  derechos antes de publicar o vender música hecha con pistas separadas. Decisión pendiente del propietario:
  mantener la descarga opcional con aviso (actual) o buscar un modelo con licencia comercial clara.
- **Voz limpia para entrenar (1.15)**: dos redes Mel-Band RoFormer que **tampoco van en el programa ni en el repositorio**. Se bajan de Hugging Face, de
  la página de sus autores, a una revisión y con una huella SHA-256 fijadas (`ai/worker/surge_voice/roformer.py`), solo si la persona las elige después de leer
  qué son y cuánto ocupan:
  - `KimberleyJSN/melbandroformer` (revisión `ac9b061`), de Kimberley Jensen: separa la voz. Licencia **MIT**.
  - `anvuew/dereverb_mel_band_roformer` (revisión `cef05ad`), de anvuew: quita reverb, ecos y voces de los lados. Es un ajuste de la anterior. Licencia
    **GPL-3.0**: se puede usar para lo que sea; obliga a quien reparta esos pesos, y SURGE no los reparte.
  - La red está escrita aquí a partir del artículo de W.-T. Lu, J.-C. Wang y M. Won (2023) y de la disposición de capas de `lucidrains/BS-RoFormer` (**MIT**).
- Prueba de calidad: se usó habla de LibriSpeech (CC BY 4.0) descargada solo en el entorno de pruebas; no
  está en el repositorio ni en el programa.

## Restauración y letras (v0.8)
Implementación propia, sin código de terceros: sustracción espectral (S. Boll, "Suppression of acoustic noise
in speech using spectral subtraction", IEEE TASSP 1979), detección de clics por predicción lineal e
interpolación LSAR (S. Godsill y P. Rayner, "Digital Audio Restoration", Springer 1998), Levinson-Durbin,
filtros de muesca del "Audio EQ Cookbook" (R. Bristow-Johnson) y formato LRC (texto, sin licencia).

## Algoritmos de los efectos SURGE (v0.4)
Implementación propia, sin código de terceros. Se usan fórmulas y constantes publicadas:
- Coeficientes de los filtros biquad: "Audio EQ Cookbook" de Robert Bristow-Johnson (fórmulas de
  dominio público).
- Afinación de la reverb (longitudes de los filtros peine y pasatodo, separación estéreo y escalas):
  las de Freeverb, de Jezar at Dreampoint, publicado como dominio público.

## Algoritmos de SURGE TUNE (v0.7)
Implementación propia, sin código de terceros, a partir de la literatura publicada:
- Detección de tono: YIN (A. de Cheveigné y H. Kawahara, "YIN, a fundamental frequency estimator for
  speech and music", JASA 2002).
- Desplazamiento de tono: TD-PSOLA (E. Moulines y F. Charpentier, "Pitch-synchronous waveform processing
  techniques for text-to-speech synthesis using diphones", Speech Communication 1990).
- Estimación de la tonalidad: perfiles de C. Krumhansl y E. Kessler (1982), valores publicados.

## Contenido propio
Iconos vectoriales, tema visual y logotipo dibujados en código por el proyecto (sin recursos de terceros).

### Parche local de miniaudio (backend Web Audio)

`third_party/miniaudio/miniaudio.h` lleva un cambio marcado con `SURGE STUDIO PATCH`, solo en el
código JavaScript del backend Web Audio (versión web): en modo dúplex el nodo de audio se conecta a
la salida desde el principio (antes, sin permiso de micrófono no sonaba nada), el micrófono se pide
sin cancelación de eco, supresión de ruido ni control automático de ganancia, el estado del permiso
queda en `window.miniaudioCaptureState` y al cerrar el dispositivo se libera el micrófono. La
licencia de miniaudio permite modificarlo sin condiciones.

Desde la 1.3.0-alpha.1 hay un segundo cambio con la misma marca, en la captura de PulseAudio (Linux):
si se abre la entrada con tantos canales como tiene la fuente, se usa el mapa de canales de la propia
fuente. Antes se pedía el mapa AIFF y PulseAudio remezclaba por posiciones (con 4 entradas, la 2 traía
parte de la 1 y la 3 y la 4 se mezclaban): ahora cada entrada de la interfaz llega tal cual.

Desde la 1.13.0-alpha.1 se compila con `MA_DR_MP3_FLOAT_OUTPUT` (`engine/audio/miniaudio_impl.c`), una opción del propio
decodificador: los MP3 se leen en coma flotante en vez de redondeados a 16 bits, y lo que pasa del tope no se recorta. El
archivo de miniaudio no cambia por esto.

### Parche local de Dear ImGui (ventanas)

`third_party/imgui/imgui.cpp` lleva tres llamadas marcadas con `SURGE STUDIO PATCH` en `Begin` y `End`: avisan de cada
ventana que se abre y se cierra. Con ellas, en el teléfono los menús salen desde abajo, los globos no se salen de la
pantalla y las preguntas caben (`ui/mobile/phone.cpp`). En el ordenador no hacen nada.

Desde la 1.13.0-alpha.1 hay un cuarto cambio con la misma marca, en `Begin`: una zona con un campo en el que se está
escribiendo no se salta aunque haya quedado fuera de la vista. En un teléfono, al salir el teclado la ventana se encoge, y
sin esto el campo se perdía y el teclado se cerraba solo. La licencia MIT permite modificarlo conservando el aviso.
