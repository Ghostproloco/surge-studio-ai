# Línea base de SURGE STUDIO AI 1.0.0

Medidas reales tomadas antes de empezar la 2.0, sobre el código de la etiqueta `v1.0.0` (commit 99e506f), en el
entorno de desarrollo Linux (4 hilos, 15,7 GB de RAM, **sin GPU**). Sirven para comparar cada versión nueva.
Ninguna medida se ha tomado en un ordenador Windows real.

## Compilación (Linux, Release, Ninja, 4 hilos)

| Medida | Valor |
|---|---|
| Compilación limpia completa | 67 s (con una instalación de pip en paralelo; la cifra real puede ser menor) |
| Pasos de compilación | 102 |
| Avisos del compilador | 0 |
| Binario `SurgeStudio` (Linux) | 5.426.768 bytes |
| Binario `surge_tests` | 3.676.376 bytes |

## Pruebas automáticas

| Suite | Resultado 1.0.0 |
|---|---|
| C++ (`surge_tests`) | 194 pruebas, 0 fallos, 8 s |
| Python (`ai/worker/tests`, unittest) | 45 pruebas (7 separación, 24 entrenamiento, 14 voz). Ejecutadas sobre el código de la rama 2.0 con el entrenador ya modificado: 45 OK, 6 omitidas (necesitan modelos base o GPU), 214 s |

La suite Python no se ejecutó sobre el código 1.0.0 intacto (el entorno se preparó después de cambiar el
entrenador). Que las 45 pruebas antiguas sigan pasando sobre el código nuevo demuestra que no hay regresión en lo que
cubren.

## Distribución 1.0.0 (compilación cruzada MinGW)

| Archivo | Tamaño |
|---|---|
| `SurgeStudioAI-1.0.0-Portable-x64.zip` | 5.631.203 bytes |
| `SurgeStudioAI-1.0.0-Setup-x64.exe` | 4.750.545 bytes |

Los dos están publicados en legendcourt.com/surge con su SHA-256 comprobado en producción.

## Lo que NO se pudo medir aquí

- Arranque, memoria y CPU en Windows 10/11 reales.
- Latencia de ida y vuelta medida con interfaz de audio (el contenedor no tiene audio).
- Rendimiento de Voice Lab en GPU (no hay GPU NVIDIA).
- Canción real "DA OTRA VUELTA" (los archivos solo están en el ordenador del propietario).

## Problemas conocidos al empezar la 2.0

- Ctrl+Z mientras se escribe en un campo de texto (p. ej. SURGE PRODUCER) no deshacía el proyecto ni lo indicaba.
  Corregido en 1.1.0-alpha.1 (ver `SURGE_2_PROGRESS.md`).
- Voice Lab solo usaba CPU de forma fiable; sin precisión mixta ni recuperación de falta de memoria de GPU.
- No había forma de generar un informe de diagnóstico para pruebas en Windows.
- Un solo tema visual oscuro con colores fijos en el código.
