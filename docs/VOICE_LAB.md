# SURGE VOICE LAB

## Estado en la v0.1 (real)
- Panel Voice Lab con **diagnóstico del entorno de IA**: ejecuta `ai_worker/probe.py` con
  `python -I` (modo aislado), sin red y sin descargas. Informa de la versión de Python,
  PyTorch, CUDA/MPS, GPU y VRAM, y paquetes de audio instalados. Si no hay Python, lo dice.
- **Biblioteca de modelos**: lista los archivos `.pth`, `.onnx`, `.safetensors`, `.index` y
  `.surgevoice` de `Documentos/SURGE STUDIO AI/Modelos de voz`. **No los carga.**
- Todo lo demás aparece como PENDIENTE.

## Plan
### Fase 5 – Conversión de voz
- Trabajador Python separado del proceso principal (un fallo de la IA no tumba la DAW),
  comunicación por JSON en stdin/stdout, progreso real y cancelación.
- Entorno aislado (venv) instalado bajo demanda en la carpeta de datos del usuario, con
  versiones fijadas. Nunca se instala nada sin confirmación.
- Arquitectura tipo RVC (extractor de contenido + F0 RMVPE/CREPE + índice opcional).
  Se elegirá una implementación con licencia compatible (MIT) y se documentará en `LICENSES.md`.
- Carga segura: `torch.load(weights_only=True)` o `safetensors`; se rechazan *pickles*
  arbitrarios; los ZIP se validan contra rutas `../` y enlaces.
- Conversión de un clip seleccionado → nuevo archivo en `Audio/Converted`, el clip original se
  conserva (versiones alternativas y comparación A/B).
- Parámetros: transposición, índice, protección de consonantes, mezcla de volumen.

### Fase 6 – Entrenamiento
- Dataset desde grabaciones del proyecto o carpetas: limpieza, recorte de silencios,
  normalización, segmentación, detección de clips saturados; informe de minutos útiles.
- Entrenamiento local con progreso real (época, pérdida), pausa/reanudación, puntos de control.
- Exportación a `.surgevoice` (contenedor con manifiesto JSON + pesos `safetensors`).

### Ética y permisos
Solo voces propias o con autorización expresa. El modelo guarda en su manifiesto quién lo creó
y una declaración de consentimiento. No se implementan funciones para suplantar identidades ni
evadir sistemas de verificación.
