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

## Voice Lab (v0.5 y v0.6)
Código incluido en el programa (`ai_worker/`): implementación propia en Python/PyTorch de HuBERT,
RMVPE, el sintetizador RVC y su entrenamiento (codificador posterior, discriminadores, pérdidas),
el formato `.surgevoice` y un lector/escritor propio de safetensors. Sigue la arquitectura y la cadena de RVC para ser compatible con sus
modelos: avisos MIT en `licenses/RVC-MIT.txt`.

Se descargan **en el equipo del usuario, solo si acepta instalar el motor** (no van dentro del
instalador ni del repositorio):

| Componente | Versión | Origen | Licencia |
|---|---|---|---|
| PyTorch | 2.16.0 | PyPI | BSD-3-Clause |
| NumPy | 2.5.5 | PyPI | BSD-3-Clause |
| SciPy | 1.18.1 | PyPI | BSD-3-Clause |
| faiss-cpu | 1.16.1 | PyPI | MIT |
| Pesos HuBERT base (`hubert_base.pt`) | revisión `e6d0c1a` | Hugging Face `lj1995/VoiceConversionWebUI` | MIT |
| Pesos RMVPE (`rmvpe.pt`) | revisión `e6d0c1a` | Hugging Face `lj1995/VoiceConversionWebUI` | MIT |
| Preentrenados v2 con entonación (`f0G32k/40k/48k.pth`, `f0D32k/40k/48k.pth`), solo al entrenar a esa frecuencia | revisión `e6d0c1a` | Hugging Face `lj1995/VoiceConversionWebUI` (`pretrained_v2/`) | MIT |

Los modelos de voz (`.pth`, `.surgevoice`) los aporta o entrena la persona usuaria; el programa no incluye ninguno.
Los preentrenados se verifican por tamaño y SHA-256 fijados y se cargan con `weights_only=True`.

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

