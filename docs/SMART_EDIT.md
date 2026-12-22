# Edición inteligente (1.8)

Herramientas de edición sobre clips de audio, sin modelos y sin red. Código en `services/smartedit/smart_edit.*`
(detección y operaciones sobre el proyecto) y `ui/smartedit/smart_edit_panel.cpp` (ventana, comandos y cola).

## Qué clips toca

Los clips de audio seleccionados; si no hay, todos los de la pista seleccionada. En las órdenes de SURGE
PRODUCER solo cuentan los seleccionados de la pista que nombra la orden. Los clips MIDI no se tocan, ni los
clips con varias tomas (dividirlos rompería el comping).

## Silencios

Nivel RMS en bloques de 10 ms. Umbral automático: ruido de fondo (percentil 10 de los bloques que no son silencio
digital) + 10 dB, y como mínimo el sonido fuerte (percentil 95) − 45 dB. Los silencios más cortos que el mínimo
(300 ms) se conservan; los trozos con sonido de menos de 40 ms aislados se quitan (clics). Se deja un margen
antes (30 ms) y después (80 ms). Cada trozo que queda es un clip con fundidos de 5 ms en los cortes.

## Respiraciones

El detector de Voz inteligente (1.2): tramos sin tono de 120 a 900 ms, por encima del ruido + 6 dB y por debajo de
la voz − 12 dB, que no son eses ni golpes de aire. Cada uno se convierte en un trozo de clip con su ganancia
(por defecto −10 dB) o se quita, con fundidos de 10 ms.

## Golpes (transitorios)

Energía en ventanas de 5 ms cada 2,5 ms; la fuerza de un ataque es la subida respecto a la energía de 7,5 a 15 ms
antes. Cuenta si sube más que el umbral (14 dB con sensibilidad 0, 4 dB con sensibilidad 1), es el máximo en
±10 ms, no es demasiado flojo (pico − 30 a − 55 dB según la sensibilidad) y está a más de la separación mínima
(70 ms) del anterior. La posición se afina a la primera muestra que supera el 25 % del salto entre el nivel previo
y el pico. Al dividir se corta 3 ms antes del golpe.

Cuantizar mueve cada trozo para que su golpe caiga en la rejilla elegida (fuerza 10-100 %). Si varios golpes
caerían en la misma línea, solo se mueve el más cercano; ninguno pasa por encima de otro. Después se quitan
solapes y se rellenan huecos alargando el trozo anterior si su audio lo permite.

## Alinear dobles

1. La guía es la pista elegida renderizada sola y sin efectos en el tramo del clip; el doble es el audio del clip.
2. Para cada 10 ms: energía en 20 bandas logarítmicas (100 Hz a 8 kHz) y la subida de energía, normalizadas por
   banda en cada audio (las diferencias de volumen y de ecualización no cuentan).
3. DTW con banda de ±"desfase máximo" (120 ms); los pasos que no avanzan en los dos audios cuestan más.
4. El camino se suaviza (±30 ms, sobre el desfase) y su pendiente se limita a 0,25-4.
5. El doble se reconstruye con WSOLA: granos de 20 ms cada 10 ms (Hann al 50 %), cada uno tomado donde dice el
   camino ± 5 ms, en el punto que mejor continúa el grano anterior. Si el camino no cambia, se copia la
   continuación exacta (igual con igual: residuo −141 dB). El tono no cambia.
6. El resultado (todos los canales del clip) se guarda en `Audio/Alineados`; el clip pasa a usarlo. El original
   sigue en el disco.

## Medidas (pruebas sintéticas, Linux)

| Prueba | Resultado |
|---|---|
| 7 golpes de 0,02 a 0,9 de amplitud | 0,0 ms de error máximo |
| Doble con sílabas desplazadas ±25-60 ms, otro timbre, 8 cents alto | ataques a 42,2 ms de media → 7,5 ms |
| Medida del propio DTW en el mismo caso | 40,6 ms → 4,4 ms |
| 60 s de voz y doble | 0,7 s de cálculo |
| En la app (10 s, 12 sílabas) | "desfase medio 40 ms → 4 ms" |

Los fallos conocidos están en `KNOWN_ISSUES.md` (130 a 135).
