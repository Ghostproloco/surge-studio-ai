# SURGE STUDIO AI 2.0 · Especificación

Objetivo: convertir la 1.0 en un estudio de producción vocal completo para Windows 11, con IA local que use la GPU
NVIDIA cuando exista, sin perder ninguna función de la 1.0 y sin enviar audio fuera del ordenador por defecto.
El progreso real se lleva en `SURGE_2_PROGRESS.md`; las pruebas en Windows, en `docs/WINDOWS_TEST_PLAN.md`.

## Principios

1. **Nada se rompe**: cada versión pasa todas las pruebas de la anterior. Los proyectos 1.0 se abren igual.
2. **Local primero**: el audio y los modelos de voz nunca salen del equipo salvo que el usuario lo pida
   expresamente. Cualquier proveedor externo viene **desactivado**, con clave del propio usuario, y no recibe audio.
3. **Honestidad**: la interfaz y los informes distinguen lo medido de lo estimado (latencia, true peak, GPU).
4. **Recuperable**: ningún error de IA (falta de memoria, proceso caído) pierde el proyecto ni el último punto de
   control. Los reintentos son limitados y se avisa de cada uno.
5. **Sin ejecución arbitraria**: el asistente solo llama a comandos internos con lista blanca; nunca ejecuta
   órdenes de shell generadas por un modelo. Los modelos se cargan sin deserialización insegura.

## Versionado

`1.1.0-alpha.N` → … → `1.9.x` → `2.0.0-beta.N` → `2.0.0-rc.N` → `2.0.0`. La etiqueta está en
`SURGE_VERSION_LABEL` (CMakeLists.txt) y aparece en la app, en el .exe y en el nombre de los paquetes. El nombre
`SurgeStudioAI-2.0.0-*` solo se usa cuando se cumplen los criterios de estable (abajo).

## Fases

| Fase | Contenido |
|---|---|
| 1.0.1 Estabilidad | Línea base, atajos con campos de texto, informe de diagnóstico de Windows, recuperación de errores, plan de pruebas |
| 1.1 Voice Lab GPU | Detección de hardware (DXGI + CUDA), motor CPU o CUDA elegible, precisión mixta, acumulación de gradiente, OOM con reintento acotado, límite de VRAM, puntos de control compatibles |
| 1.2 Producción vocal | Análisis de la toma (tono, sibilancia, respiraciones, ruido), cadena vocal sugerida por estilo, doblajes y armonías automáticas |
| 1.3 Grabación pro | Pinchazo automático, grabar varias pistas, tomas por carril y comping mejorado, ASIO si hay licencia |
| 1.4 Identidad visual | Sistema de diseño (variables de tema), temas Midnight/Carbon/Violet/Ocean/Studio Light/Alto contraste, acento y contraste, nueva pantalla de inicio, playlist y mezclador |
| 1.5 DSP y mezcla | Automatización de parámetros, sidechain, bus a bus, sobremuestreo en saturación, preajustes del usuario |
| 1.6 Producer AI | API de herramientas tipada sobre los comandos internos, modelo de lenguaje local opcional, proveedor externo opcional desactivado |
| 1.7 Composición | Acordes, patrones de batería, generador de melodías por reglas |
| 1.8 Edición inteligente | Detección de silencios y respiraciones, alineación de dobles, recorte por transitorios |
| 1.9 Optimización y distribución | Rendimiento medido, instalador final, actualizaciones |

## Voice Lab GPU (1.1) · Diseño

- **Detección** en C++ (`services/util/gpu_detect.*`): DXGI cargado en tiempo de ejecución en Windows; /proc y /sys
  en Linux. Solo lista lo que el sistema informa.
- **Trabajador** (`ai/worker/voice_worker.py`): comando `hw` (CUDA disponible, nombre, VRAM, controlador por
  `nvidia-smi` con 5 s de límite, capacidad, lote recomendado). Pedir `cuda` sin GPU es un error claro.
- **Ajustes** (`services/voice/voice_compute.*`): dispositivo `auto|cpu|cuda`, precisión `auto|fp32|fp16|bf16`,
  VRAM máxima 10–100 %. Se aplican a convertir, preparar dataset, entrenar y separar.
- **Entrenamiento** (`surge_voice/trainer.py`): `Amp` (fp16 con GradScaler solo en CUDA; bf16; fp32), acumulación
  por trozos que reproduce el RNG para que el resultado sea igual al lote completo, recuperación de OOM que duplica
  la acumulación hasta 3 veces. El checkpoint guarda precisión, estado del escalador y acumulación.
- **Instalación**: dos sabores, CPU (`requirements.txt`) y CUDA (`requirements-cuda.txt`, Windows). El marcador de
  instalación guarda el sabor. La opción CUDA solo se ofrece si existe el archivo y hay una tarjeta NVIDIA.

## Diagnóstico (1.0.1)

`SURGE_WINDOWS_DIAGNOSTICS.txt` (Windows) o `SURGE_DIAGNOSTICS.txt`: programa, sistema, pantalla, GPUs, audio
(latencia estimada frente a medida), Voice Lab, codificadores y 6 autopruebas reales. Anonimiza la carpeta personal y
el nombre de usuario. No incluye audio, rutas de proyectos ni historial.

## Criterios para 2.0.0 estable

- Todas las pruebas automáticas en verde en Linux y compiladas para Windows sin avisos.
- `docs/WINDOWS_TEST_PLAN.md` completado en al menos un Windows 11 real, con GPU NVIDIA para Voice Lab.
- Prueba completa con una canción real (la del propietario, en su equipo).
- Sin problemas abiertos de pérdida de datos.
- Instalador probado (instalar, actualizar desde 1.0, desinstalar conservando datos).
