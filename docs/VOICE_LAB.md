# SURGE VOICE LAB

## Conversión (v0.5, real)

Conversión de voz **local** sobre un clip, con modelos tipo RVC (v1 y v2, con o sin
entonación, 32/40/48 kHz). Solo en escritorio; en la versión web el panel lo explica y no
ofrece la función.

### Qué hace la persona usuaria
1. **Instalar motor de voz** (una vez). La app busca Python 3.12, 3.13 o 3.14 en el equipo; si
   no lo encuentra, lo dice y enlaza a python.org. Antes de instalar muestra **qué se descarga,
   de dónde, cuánto ocupa y en qué carpeta**, y espera confirmación.
2. Entrenar un modelo en la pestaña **Entrenar** (v0.6, ver abajo) o copiar sus modelos
   (`.surgevoice`, o `.pth` con sus índices `.index`) en
   `Documentos/SURGE STUDIO AI/Modelos de voz`. La app los lista y, al elegir uno, lo inspecciona
   (versión, frecuencia, entonación, compatibilidad del índice). El índice se propone solo si su
   nombre contiene el del modelo (o si es el único).
3. Seleccionar un clip en la Playlist, ajustar parámetros, marcar **"Es mi voz o tengo permiso
   de su dueño para usarla"** (por modelo y por sesión) y pulsar **Convertir clip**.
4. Resultado: un WAV nuevo en `<proyecto>/Audio/Converted` (o `Proyectos/Conversiones` si el
   proyecto no está guardado) y **una pista nueva justo debajo** con el mismo inicio, ganancia,
   fundidos, efectos, envíos, salida y automatización de volumen que la original. La original
   **queda en silencio, no se borra ni se modifica**. Botón **A/B** para alternar cuál suena.
   Todo se puede deshacer (Ctrl+Z).

Parámetros: transposición (±24 semitonos), fuerza del índice, proteger consonantes (0,5 =
apagado), volumen del modelo (mezcla de envolvente RMS) y, si el archivo reserva varias voces,
id de voz (casi siempre 0).

### Arquitectura
- **Proceso aparte**: `ai_worker/voice_worker.py` se ejecuta como
  `<python del entorno> -I voice_worker.py <orden> <peticion.json>`. Escribe líneas JSON ASCII
  (`progress`, `result`, `error`). Un fallo de la IA no tumba la DAW. Cancelar mata el proceso;
  el archivo a medias no se usa y la petición temporal se borra.
- **Lado C++**: `services/voice/voice_engine.*` (búsqueda de Python, instalación en 4 pasos,
  ejecución del trabajador, peticiones, nombres) con el lanzador de procesos inyectado para poder
  probarlo sin Python; `ui/platform` → `runProcessStreaming` (Windows: `CreateProcessW` con
  `CREATE_NO_WINDOW`; POSIX: `posix_spawnp`), y `edit::addConvertedVoice` en el modelo del
  proyecto.
- **Carpeta del motor**: Windows `%LOCALAPPDATA%\SURGERAPS\SurgeStudioAI\VoiceEngine`;
  Linux `$XDG_DATA_HOME/surge-studio-ai/voice-engine` (o `~/.local/share/...`). Contiene `env/`
  (venv), `base/` (modelos base), `tmp/` y `engine.json`. "Desinstalar" solo borra una carpeta
  con ese nombre exacto; los modelos, proyectos y audios convertidos no se tocan.
- **Dependencias fijadas** (`ai/worker/requirements.txt`), instaladas con
  `pip --only-binary=:all:` (sin compilar código de terceros): torch 2.16.0, numpy 2.5.5,
  scipy 1.18.1, faiss-cpu 1.16.1. Si el archivo de requisitos cambia, el motor aparece como
  "necesita reparar".
- **Modelos base** (licencia MIT, repositorio `lj1995/VoiceConversionWebUI` de Hugging Face,
  revisión fijada `e6d0c1a17da07c33557852f9dfa2bd44cc75737d`), descargados con comprobación de
  tamaño y SHA-256:
  - `hubert_base.pt` — `f54b40fd2802423a5643779c4861af1e9ee9c1564dc9d32f54f20b5ffba7db96`
  - `rmvpe.pt` — `6d62215f4306e3ca278246188607209f09af3dc77ed4232efdd069798c4ec193`

### Carga segura
- Modelos del usuario (`.pth`): `torch.load(weights_only=True)`; se comprueban claves,
  versión y dimensiones antes de usarlos. Un `.pth` con código no se ejecuta (probado).
- HuBERT viene como *checkpoint* de fairseq (pickle con objetos). Solo se abre **después** de
  verificar su SHA-256 fijado, con un desempaquetador restringido (lista blanca de funciones de
  reconstrucción de tensores; cualquier otra cosa se sustituye por un objeto inerte, probado).
  Se guarda convertido a `hubert_base.tensors.pt` (solo tensores) y se borra el original.
- `rmvpe.pt`: `weights_only=True`.
- Índices `.index`: formato binario de faiss (no es pickle).

### Implementación propia (sin código de terceros de RVC en tiempo de ejecución)
- HuBERT base en PyTorch puro (sin fairseq). Comparado con la implementación independiente de
  `transformers`: diferencia máxima 1,1e-5 (capa 12) y 1,2e-5 (capa 9 + proyección).
- RMVPE (U-Net + BiGRU) y banco de filtros mel idéntico al de librosa. En una señal sintética
  con vibrato: error mediano de 1,0–1,4 cents a 110/196/440/880 Hz.
- Sintetizador RVC (codificador de texto con atención relativa, flujo, generador HiFi-GAN con
  fuente senoidal NSF). La normalización de pesos (g/v) se pliega al cargar.
- Cadena como RVC: filtro paso alto de 48 Hz, relleno de bordes, F0 por bloques de 32 s,
  mezcla con el índice (k=8, pesos 1/d²), protección de consonantes, cortes en zonas tranquilas
  para audios largos, mezcla de envolvente, remuestreo a la frecuencia del proyecto y duración
  exacta igual a la del clip. Semilla fija: el mismo clip da el mismo resultado.

### Verificado
- 14 pruebas Python (`ai/worker/tests`) y 8 pruebas C++ de Voice Lab, todas superadas.
- En la app (Linux): instalación real del motor desde el panel (venv + pip + descarga de
  modelos base, unos 1,5 min y 6 GB en Linux porque PyTorch trae CUDA), conversión de un clip de
  21,3 s con un modelo de **pesos aleatorios** (34 s en CPU de 4 núcleos), pista nueva debajo,
  original en silencio, A/B, deshacer, cancelar a medias (sin restos) y desinstalar.
- Velocidad del trabajador: 20 s de audio con un modelo v2 40k de tamaño real en 16,3 s (CPU).

### NO verificado
- **Ningún modelo RVC real**: no se ha probado con un modelo entrenado de verdad, así que la
  calidad del resultado con modelos reales no está comprobada.
- Windows real (la compilación cruzada se hace, pero el `.exe` no se ha ejecutado aquí), GPU.

### Pendiente
- GPU NVIDIA en Windows (hoy se instala PyTorch para CPU; en Linux PyTorch trae CUDA).
- Conversión en tiempo real mientras se graba.
- Formato `.onnx`.

## Entrenamiento (v0.6, real)

Pestaña **Entrenar** de Voice Lab (solo escritorio). Todo se hace en el equipo; nada se sube.

### Flujo
1. **Nuevo entrenamiento**: nombre, creador (opcional), frecuencia (40 kHz recomendado, 48 o
   32 kHz) y **declaración obligatoria**: "Es mi propia voz" o "Tengo autorización expresa de
   la persona dueña de la voz", más "Confirmo que lo anterior es cierto". La declaración (con
   fecha) se guarda en `entrenamiento.json` y dentro del modelo exportado.
2. **Audio de la voz**: "Añadir clip seleccionado", "Añadir pista seleccionada" (todos sus clips
   no silenciados), "Añadir archivos..." o "Añadir carpeta..." (WAV, FLAC, MP3, OGG... de forma
   recursiva). Se guarda una **copia** WAV en `fuentes/`; los originales no se tocan. "Quitar"
   solo borra esa copia.
3. **Preparar dataset** (proceso de Python, con progreso y cancelación). Informe: voz útil de
   cuánto audio, trozos para entrenar y validar, trozos saturados descartados, audios sin voz y
   audios ilegibles. Con menos de 1 minuto no deja entrenar; con menos de 10 avisa.
4. **Entrenar**: épocas, tamaño de lote y cada cuántas épocas se guarda. Progreso real: época
   x de N, paso, segundos por paso medidos, tiempo restante estimado (pasos que faltan × ritmo
   medido), las cinco pérdidas, gráfica de la pérdida mel por paso y por época y la distancia
   mel de validación por época. **Pausar** termina el paso en curso, guarda el punto de control
   y para; **Reanudar** sigue exactamente donde estaba; **Detener** mata el proceso (se pierde lo
   hecho desde el último punto de control, se pide confirmación); **Empezar de cero** borra el
   punto de control. Al cerrar la app con un entrenamiento en marcha se pausa y se guarda.
5. **Exportar modelo**: `.surgevoice` en `Modelos de voz` (nombre único) y además `.pth` +
   `added_IVF<n>_Flat_nprobe_1_<nombre>_v2.index` en `export/` para programas compatibles con
   RVC. El modelo exportado queda elegido en **Convertir**, que muestra creador, épocas y la
   declaración de permiso.

### Carpeta de cada entrenamiento
`Documentos/SURGE STUDIO AI/Entrenamientos de voz/<Nombre>/`: `entrenamiento.json` (datos,
fuentes, informe, parámetros, historial por época, exportaciones), `fuentes/`, `dataset/`
(`0_gt` a la frecuencia del modelo, `1_16k`, `2a_f0`, `2b_f0nsf`, `3_feature768`,
`dataset.json`), `checkpoints/latest.pt` (unos 1,3 GB: pesos de G y D en 32 bits más el
estado de AdamW, necesario para reanudar) y `export/`.

### Procedimiento (el de RVC v2, implementación propia)
- **Dataset** (`surge_voice/dataset.py`): mono, remuestreo, paso alto de 48 Hz (Butterworth
  de orden 5); cortes por silencio (RMS en ventanas de 20 ms, umbral −42 dBFS, huecos de
  ≥ 0,4 s, se dejan 0,2 s de margen, fragmentos con < 0,6 s de sonido fuera); trozos de 3,7 s
  con 0,3 s de solape; se descartan trozos con 5 o más ráfagas de 3 muestras a ≥ 0,99; cada
  trozo se normaliza como RVC (x/pico·0,675 + 0,25·x). F0 con RMVPE y rasgos de contenido con
  HuBERT capa 12. Uno de cada 20 trozos se reserva para validación (si hay 10 o más).
- **Modelo** (`train_model.py`): el sintetizador de inferencia más el codificador posterior
  (`enc_q`, 16 capas WaveNet), normalización de pesos con los nombres `weight_g`/`weight_v` de
  RVC, discriminador de escala y de periodos 2, 3, 5, 7, 11, 17, 23 y 37. Configuraciones
  v2 con entonación a 32, 40 y 48 kHz.
- **Bucle** (`trainer.py`): AdamW (lr 1e-4, betas 0,8/0,99, eps 1e-9), decaimiento
  exponencial 0,999875 por época, pérdida mel L1 ×45 + KL + coincidencia de rasgos ×2 +
  adversaria por mínimos cuadrados, trozos aleatorios de 32 tramas. Parte de los
  **preentrenados v2 con entonación** (`f0G/f0D` 32k/40k/48k) de `lj1995/VoiceConversionWebUI`
  (licencia MIT, revisión fijada), que se descargan **la primera vez que se entrena** a esa
  frecuencia (~215 MB) con tamaño y SHA-256 comprobados y se cargan con `weights_only=True`.
  El orden de los lotes depende de (semilla + época) y el estado aleatorio se guarda en el
  punto de control: **pausar y reanudar da exactamente el mismo modelo** que entrenar de corrido
  (probado bit a bit).
- **Validación**: la voz reservada se reconstruye desde su espectrograma (media del
  posterior) y se mide la distancia mel L1 media; menor es mejor.
- **Índice**: faiss IVF con n = min(16·√N, N/39) listas (plano si hay muy pocos vectores);
  con más de 200 000 vectores se resumen en 10 000 centros (k-means).

### Formato `.surgevoice` (versión 1)
ZIP sin compresión con exactamente `manifest.json`, `model.safetensors` y, opcional,
`model.index`. El manifiesto guarda `format`, `format_version`, nombre, creador, fecha (UTC),
versión de la app, declaración de permiso, configuración RVC (versión, entonación,
frecuencia, lista de configuración), datos del entrenamiento (épocas, pasos, lote, segundos
de dataset, trozos, última época) y el SHA-256 y tamaño de los otros archivos. Al abrirlo se
rechaza cualquier otro nombre (también rutas con `..`), duplicados, cifrado, tamaños
excesivos, huellas que no coinciden y pesos `safetensors` con desplazamientos solapados, con
huecos o fuera de rango. Los pesos se leen sin pickle (lector propio de safetensors).

### Verificado (v0.6)
- 38 pruebas Python (24 nuevas): normalización de pesos, exportación igual al modelo de
  inferencia, flujo directo/inverso, banco mel frente a librosa, pérdidas, cortes por
  silencio, trozos, saturación, normalización, informe del dataset, reparto de validación,
  **pausa/reanudación idéntica bit a bit**, la pérdida mel baja, índice plano/IVF,
  safetensors, `.surgevoice` (ida y vuelta y 8 manipulaciones rechazadas), trabajador
  `train`/`export`/`inspect`, y con los modelos base reales: dataset → entrenar → exportar →
  convertir con el `.surgevoice`. Los preentrenados de 40k cargan sin claves sobrantes ni
  faltantes (36 458 818 y 71 410 594 parámetros).
- Por línea de órdenes, con los preentrenados reales de 40k en CPU (4 núcleos): dataset de
  71 s de voz sintética (22 trozos), 2 épocas con una pausa a mitad y reanudación (~5 s por
  paso de 4 trozos), exportación (`.surgevoice` de 65 MB, `.pth` de 55 MB, índice IVF82) y
  conversión con el índice incluido.
- En la app (Linux): crear entrenamiento con declaración, añadir la pista de voz del
  proyecto, preparar dataset con progreso, entrenar con progreso y gráficas, pausar,
  reanudar, terminar y exportar.

### NO verificado (v0.6)
- **Con una voz real**: solo se ha entrenado con voces sintéticas y pocas épocas; la calidad
  de un modelo entrenado con grabaciones reales no está comprobada.
- Windows real y GPU (CUDA). En CPU es lento: con 10 minutos de voz y lote 4, unas 43
  pasadas por época a ~6 s cada una ≈ 4–5 min por época (100 épocas ≈ 7–8 h).
- Preentrenados de 32k y 48k: no se han descargado en el contenedor (solo se usó el de 40k).
- Diálogos nativos para añadir archivos o una carpeta (se probó copiando los WAV a mano).

## GPU NVIDIA (1.1.0-alpha.1, en desarrollo)
- **Detección**: la pantalla de inicio lista las tarjetas (DXGI en Windows). En Voice Lab, con el motor instalado,
  "Volver a detectar" pregunta al trabajador (`hw`): CUDA sí/no, nombre, VRAM, controlador (`nvidia-smi`), capacidad
  y lote recomendado según la VRAM (<4 GB → 2, <6 → 4, <8 → 6, <12 → 8, <16 → 12, más → 16).
- **Ajustes**: dispositivo Automático / CPU / GPU NVIDIA; precisión al entrenar Automática (en GPU, BF16 si la tarjeta lo admite y si no FP16;
  en CPU, FP32), FP32, FP16 (solo GPU), BF16; VRAM máxima (10–100 %, `set_per_process_memory_fraction`). Se aplican a
  convertir, preparar el dataset, entrenar y separar. Pedir GPU sin GPU da un error claro (no pasa a CPU a escondidas).
- **Falta de memoria (OOM)** al entrenar: se libera memoria, se duplica la acumulación de gradiente (mismo lote
  efectivo, trozos más pequeños) y se sigue, como mucho 3 veces, con un aviso en pantalla cada vez. Si no basta,
  se para con un mensaje y el último punto de control no se toca. Convertir y separar reintentan una vez en CPU.
- **Acumulación exacta**: los trozos repiten la misma semilla aleatoria que el lote completo, así que el resultado
  es el mismo (hay prueba que compara los gradientes).
- **Motor GPU en Windows**: segunda lista de dependencias `ai_worker/requirements-cuda.txt`: PyTorch
  `2.16.0+cu132` del índice oficial de PyTorch (`--extra-index-url`) y el resto igual que el motor de CPU. Las
  bibliotecas CUDA de NVIDIA (cuBLAS, cuDNN…) llegan como dependencias desde PyPI. Unos 2,3 GB de descarga.
  Admite capacidad CUDA 7.5 o superior (GTX 16 / RTX 20 y posteriores); con una tarjeta más antigua el trabajador
  lo detecta (`cuda_arch_supported` con la lista real de arquitecturas del PyTorch instalado): en Automático usa la
  CPU avisando y con "GPU NVIDIA" da un error claro. Comprobado que la lista se resuelve para Windows con Python
  3.12–3.14; **no instalado todavía en un Windows real**.
- **NO verificado**: nada de esto se ha ejecutado en una GPU real; ver `docs/WINDOWS_TEST_PLAN.md`, punto 5.

## Separación de pistas (v0.8, real)
Comando `separate` del trabajador (`ai_worker/surge_voice/stems.py`): modelo **HTDemucs** (Hybrid
Transformer Demucs v4) con el código MIT de Demucs 4.0.1 incluido en `surge_voice/demucs/` (reducido a lo
necesario para inferencia; `openunmix` y `julius` opcionales, no se usan).
- **Modelo**: `htdemucs_955717e8-8726e21a.th` (84 141 911 bytes, SHA-256
  `8726e21a993978c7ba086d3872e7608d7d5bfca646ca4aca459ffda844faa8b4`) de `dl.fbaipublicfiles.com`, servidor
  oficial de Demucs. Se baja la primera vez a `<motor>/stems/` tras un aviso con la licencia; se comprueban
  tamaño y huella antes de cargarlo.
- **Carga segura** (`safe_load.load_pinned_demucs`): huella fijada; el pickle se lee con un deserializador
  restringido que solo acepta la clase `demucs.htdemucs.HTDemucs` (por nombre; se asigna a la copia incluida),
  `fractions.Fraction` y tensores; los argumentos deben ser datos simples. Cualquier otra referencia (p. ej.
  `os.system`) se rechaza sin ejecutarse (hay prueba).
- **Proceso**: el clip (tramo exacto) se escribe en float 32; se pasa a estéreo, se normaliza
  (media/desviación de la mezcla), se remuestrea a 44,1 kHz y se trocea en segmentos del modelo (7,8 s) con
  25 % de solape y pesos triangulares; se deshace la normalización y se vuelve a la frecuencia del proyecto
  (mono si el clip era mono). Modo 2 pistas = voz y suma del resto.
- **Resultado**: `<clip> - Voz.wav`, `- Bateria.wav`, `- Bajo.wav`, `- Otros.wav` (o `- Acompanamiento.wav`)
  en `Audio/Stems` del proyecto (o `Proyectos/Pistas separadas` si no está guardado), sin pisar archivos.
- **Comprobado con el modelo oficial**: habla real (LibriSpeech, CC BY 4.0, solo para la prueba) con bajo y
  batería sintéticos, 10 s: voz −13,7 dB en la mezcla → 16,5 dB tras separar; bajo 28,4 dB; batería 26,4 dB;
  la suma de las partes reproduce la mezcla con 31,8 dB. Velocidad en CPU (4 núcleos): 2,5× tiempo real.
- **Licencia de los pesos**: no está clara (ver `LICENSES.md`); la app lo dice antes de descargar.

## Ética y permisos
Solo voces propias o con autorización expresa: la conversión exige marcar la casilla de
permiso para cada modelo y el entrenamiento exige una declaración que queda guardada dentro
del modelo exportado. No se implementan funciones para suplantar identidades ni evadir
sistemas de verificación. El audio y los modelos no salen del equipo.
