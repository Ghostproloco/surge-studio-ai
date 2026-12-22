# Rendimiento medido (1.9)

Medido con `surge_bench` (`tools/bench/surge_bench.cpp`), que usa solo audio sintetico generado por el propio
programa. Repetible: `./build/linux/surge_bench > medidas.md` (o `--quick`). En Windows: el zip
`SurgeStudioAI-<version>-Medidas-x64.zip` trae `surge_bench.exe` (no va en el instalador).

**Equipo de estas medidas:** contenedor Linux de desarrollo (CPU Xeon virtual a 2,3 GHz, 4 hilos, 15,7 GB).
**No es el PC del propietario ni Windows**: en un PC de escritorio moderno los numeros deberian ser mejores,
pero eso hay que medirlo alli (paso en docs/WINDOWS_TEST_PLAN.md). La latencia de ida y vuelta real con
una interfaz de audio NO se mide aqui: esto mide el coste del motor, no la latencia del driver.

Que se mide:
- **Motor en tiempo real:** el proyecto se procesa bloque a bloque como lo hace el hilo de audio (con medidores
  y sonoridad en directo). *Carga* = tiempo de proceso / duracion del audio. *Bloques tarde* = bloques que
  tardaron mas que su propia duracion (en una tarjeta real serian cortes).
- **Coste por efecto:** % de un hilo que usa una instancia estereo.
- **Exportar:** velocidad de `renderOffline` respecto al tiempo real.
- **Proyecto, forma de onda, sonoridad, alinear:** tiempos de las operaciones que se notan en la interfaz.

## Motor en tiempo real (bloque a bloque, con medidores)

| Escenario | Bufer | Carga media | Bloque medio | p99 | Maximo | Limite del bloque | Bloques tarde |
|---|---|---|---|---|---|---|---|
| Mezcla tipica: 16 pistas (4 voces con cadena vocal y envios), 2 buses, master con limitador | 256 | 3.6 % | 0.190 ms | 0.320 ms | 2.970 ms | 5.33 ms | 0 de 11250 |
| Mezcla tipica: 16 pistas (4 voces con cadena vocal y envios), 2 buses, master con limitador | 1024 | 4.7 % | 0.996 ms | 1.387 ms | 2.261 ms | 21.33 ms | 0 de 2813 |
| Grande: 48 pistas (12 voces), 8 saturaciones con sobremuestreo 4x, 2 buses | 256 | 13.9 % | 0.741 ms | 1.616 ms | 8.493 ms | 5.33 ms | 4 de 11250 |
| Grande: 48 pistas (12 voces), 8 saturaciones con sobremuestreo 4x, 2 buses | 1024 | 12.9 % | 2.760 ms | 4.395 ms | 19.821 ms | 21.33 ms | 0 de 2813 |
| Instrumentos: 8 pistas de audio + 8 de instrumento (Composicion: acordes, bajo, bateria, melodia) | 256 | 7.0 % | 0.371 ms | 0.562 ms | 2.433 ms | 5.33 ms | 0 de 11250 |
| Instrumentos: 8 pistas de audio + 8 de instrumento (Composicion: acordes, bajo, bateria, melodia) | 1024 | 6.9 % | 1.469 ms | 2.235 ms | 5.513 ms | 21.33 ms | 0 de 2813 |

## Coste de cada efecto (estereo, bloques de 256)

| Efecto | % de un hilo por instancia |
|---|---|
| EQ parametrico | 0.01 % |
| Compresor | 0.07 % |
| De-esser | 0.07 % |
| Puerta | 0.04 % |
| Reverb | 0.19 % |
| Delay | 0.07 % |
| Saturacion | 0.09 % |
| Saturacion 2x | 0.41 % |
| Saturacion 4x | 0.66 % |
| Limitador | 0.02 % |
| Limitador true peak | 0.27 % |
| Afinacion automatica | 0.61 % |

## Exportacion (render completo, sin medidores)

| Escenario | Duracion | Tiempo | Veces mas rapido que el tiempo real |
|---|---|---|---|
| Mezcla tipica | 180 s | 5.43 s | 33.1x |
| Grande | 180 s | 24.10 s | 7.5x |
| Instrumentos | 180 s | 13.09 s | 13.8x |

## Proyectos, formas de onda y medidores

| Operacion | Tiempo |
|---|---|
| Guardar (serializar) un proyecto de 48 pistas y 288 clips (179 KB) | 3.63 ms |
| Abrir (leer) ese proyecto, sin cargar audio | 4.37 ms |
| Forma de onda (cache de picos) de 10 min estereo | 100 ms |
| Dibujar 2000 columnas de esa forma de onda (toda la cancion) | 0.024 ms |
| Sonoridad y true peak en directo, 60 s estereo | 113 ms (0.19 % de un hilo) |
| Alinear un doble de 60 s (Edicion inteligente) | 707 ms |


## Cómo leerlo

- **Mezcla típica (16 pistas)**: 3,6 % de un hilo con búfer 256, el bloque más lento muy por debajo de su límite.
  Holgura de sobra.
- **Grande (48 pistas, 8 saturaciones 4x)**: 13,9 % de media y p99 de 1,6 ms frente a 5,33 ms de límite, pero
  **4 de 11 250 bloques llegaron tarde** con búfer 256 (máximo 8,5 ms). Con 1024 no hay ninguno. Los máximos son
  10 veces la media incluso en la mezcla típica, lo que apunta a pausas del sistema en esta CPU virtual
  compartida más que al motor; no está demostrado. En el PC del propietario hay que repetirlo. Para proyectos
  así de grandes, búfer 512 o más.
- **Exportar** va entre 7,5x (grande) y 33x (típica) más rápido que el tiempo real en un solo hilo.
- Guardar/abrir un proyecto grande y dibujar formas de onda no llegan a notarse (milisegundos).

## Optimización de la 1.9: saturación con sobremuestreo

Los filtros de media banda (interpolar y diezmar 2x) de la saturación calculaban todos sus coeficientes. En un
filtro de media banda la mitad son cero y el resto son simétricos; ahora solo se calculan los que no son cero,
sumando antes las muestras simétricas. Medido con `surge_bench --quick` en el mismo equipo, una ejecución
seguida de otra:

| | Antes | Después |
|---|---|---|
| Saturación 2x (% de un hilo por instancia) | 1,02 % | 0,60 % (−41 %) |
| Saturación 4x | 1,52 % | 1,11 % (−27 %) |
| Proyecto Grande, búfer 256: carga / p99 | 24,1 % / 1,694 ms | 20,6 % / 1,469 ms |
| Exportar el proyecto Grande | 4,2x | 5,1x |

Mismo sonido: la salida antes y después, con 0/2x/4x y las 4 curvas, difiere como mucho 3,7·10⁻⁶ (−108,6 dB),
que es redondeo de coma flotante. Lo que queda de coste es la `tanh` de cada muestra sobremuestreada; cambiarla
por una aproximación cambiaría el sonido, así que no se ha tocado.

(Las cifras de la tabla general, medidas aparte en una ejecución completa, salen algo más bajas que las de la
comparación: la CPU virtual varía de una ejecución a otra. Compara siempre dentro de la misma ejecución.)

## Pendiente

- Medir en Windows 11 en el PC del propietario (zip de Medidas) y con su interfaz de audio.
- La latencia de ida y vuelta real (entrada → salida) necesita un cable de bucle en la interfaz; no se puede
  medir aquí y no se presenta una suma teórica de búferes como medida.
