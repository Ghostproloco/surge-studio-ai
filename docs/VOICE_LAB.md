# SURGE VOICE LAB

## Estado en la v0.5 (real)

Conversión de voz **local** sobre un clip, con modelos tipo RVC (v1 y v2, con o sin
entonación, 32/40/48 kHz). Solo en escritorio; en la versión web el panel lo explica y no
ofrece la función.

### Qué hace la persona usuaria
1. **Instalar motor de voz** (una vez). La app busca Python 3.12, 3.13 o 3.14 en el equipo; si
   no lo encuentra, lo dice y enlaza a python.org. Antes de instalar muestra **qué se descarga,
   de dónde, cuánto ocupa y en qué carpeta**, y espera confirmación.
2. Copiar sus modelos (`.pth`) y, si los tiene, sus índices (`.index`) en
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
- Formatos `.onnx` / `.surgevoice`.

## Fase 6 – Entrenamiento (siguiente)
- Dataset desde grabaciones del proyecto o carpetas: limpieza, recorte de silencios,
  normalización, segmentación, detección de clips saturados; informe de minutos útiles.
- Entrenamiento local con progreso real (época, pérdida), pausa/reanudación, puntos de control.
- Exportación a `.surgevoice` (contenedor con manifiesto JSON + pesos `safetensors`).

## Ética y permisos
Solo voces propias o con autorización expresa: la conversión exige marcar la casilla de
permiso para cada modelo. No se implementan funciones para suplantar identidades ni evadir
sistemas de verificación. El audio y los modelos no salen del equipo.
