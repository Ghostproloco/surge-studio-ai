# Progreso hacia SURGE STUDIO AI 2.0

Versión actual de la rama `development/surge-2.0`: **1.1.0-alpha.1** (no publicada).
Última versión publicada: **1.0.0** (legendcourt.com/surge).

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

## 1.4 · Identidad visual (inicio)

| Función | Estado | Comprobación real |
|---|---|---|
| Colores de la interfaz como variables del tema | Completada | Compila en Linux y Windows |
| Temas: SURGE Midnight, Carbon, Violet, Ocean, Studio Light, Alto contraste | Probada manualmente | Capturas reales de cada tema; Studio Light corregido (reloj, faders, perillas) |
| Color de acento elegible (7) y control de contraste | Probada automáticamente | Pruebas `tema_*`: claves, acento, contraste WCAG (texto ≥ 7:1, secundario ≥ 4,5:1 en todas las paletas) |
| Menú principal > Apariencia (tema, acento, contraste), guardado en ajustes | Probada manualmente | En la app |
| Nueva pantalla de inicio, playlist y mezclador 2.0 | Pendiente | |

## Siguientes fases

| Fase | Estado |
|---|---|
| 1.2 Producción vocal inteligente | Pendiente |
| 1.3 Grabación profesional | Pendiente |
| 1.5 DSP y mezcla | Pendiente |
| 1.6 Producer AI (API de herramientas, modelo local, proveedor externo desactivado por defecto) | Pendiente |
| 1.7 Composición | Pendiente |
| 1.8 Edición inteligente | Pendiente |
| 1.9 Optimización y distribución | Pendiente |
| 2.0 Beta / RC / Estable | Pendiente |

## Pruebas al día

| Suite | Resultado |
|---|---|
| C++ `surge_tests` (Linux) | 210 pruebas, 0 fallos |
| Python `DeviceTest` tras el aviso de GPU antigua | 5/5 OK |
| Python completas (58 = 45 anteriores + 13 de `test_gpu.py`) | OK, 7 omitidas (modelos base, GPU real), 474 s |
| Compilación cruzada Windows (MinGW) | 0 avisos; no ejecutada en Windows |

## Decisiones del propietario pendientes

- Visibilidad del repositorio (ahora público).
- Firma digital del instalador (certificado de pago).
- Licencia ASIO de Steinberg.
- Licencia de los pesos de HTDemucs para distribuirlos.
- Prueba con la canción "DA OTRA VUELTA" (solo en su ordenador; nunca se sube al repositorio).
