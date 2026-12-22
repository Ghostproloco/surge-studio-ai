# Composición (1.7)

SURGE crea acordes, bajo, batería y melodía con **reglas de armonía y ritmo**, no con un modelo entrenado. Todo
sale como notas MIDI en pistas de instrumento y se edita después en el piano roll. Nada se envía fuera del
ordenador.

## Dónde está

- Ventana **Composición** (menú Ventanas, `view.compose`).
- Comandos de la paleta (Ctrl+K): `compose.chords [progresión] [@ritmo]`, `compose.bass [estilo]`,
  `compose.drums [estilo]`, `compose.melody [pocas|normal|muchas|otra]`, `compose.all [estilo de batería]`,
  `track.create_drums`.
- SURGE PRODUCER: "haz una batería de reggaeton", "crea acordes I V vi IV", "pon unos acordes de pop en
  arpegio", "ponle una melodía tranquila", "compón una canción de trap". El modelo local usa las herramientas
  `compose_chords`, `compose_bass`, `compose_drums` y `compose_melody`.
- Código: `services/compose/compose.*` (motor, funciones puras) y `ui/compose/compose_panel.cpp` (ventana);
  SURGE Drums en `dsp/instruments/instrument.*`.

## Progresiones

- **Grados**: mayúscula = acorde mayor, minúscula = menor. `I V vi IV`, `i VI III VII`, `bVII`, `vii°`, `ii7`,
  `V7`, `Imaj7`, `iiø7`, `IV/I`. La fundamental sale de la escala de la tonalidad (en menor, de la menor natural).
- **Nombres**: `Am F C G`, `Lam Fa Do Sol`, `C/E`, `F#m7`, `Bbmaj7`, `Dsus4`, `Eadd9`, `Bm7b5`, `Cdim7`.
- Separadores: espacio, coma, guion o barra vertical. Como mucho 32 acordes.
- Preajustes: Pop, Urbano/reggaeton, Balada, Cadencia andaluza, Emotivo, Jazz (ii-V-I), en versión mayor y menor.
- En SURGE PRODUCER (que trabaja en minúsculas) los grados se leen con la calidad de la escala: "i v vi iv" en
  Do mayor es `I V vi IV`.

## Partes

| Parte | Sonido | Opciones | Reglas |
|---|---|---|---|
| Acordes | SURGE Synth "pad" | sostenidos, blancas, negras, corcheas, arpegio, tresillo 3+3+2 | 4 voces entre Re3 y Re5; se prueban todas las disposiciones y se elige la de menos movimiento respecto al acorde anterior (fundamental y tercera siempre; la quinta puede faltar; doblar la tercera cuesta más) |
| Bajo | SURGE Synth "bass" | fundamental, corcheas, octavas, tresillo | Do2 a Si2; con barra toca el bajo indicado |
| Batería | SURGE Drums | reggaeton, trap, boom bap, pop, house, rock; redobles, swing, humanizar, variación | Patrón de 16 semicorcheas por estilo; redoble en el último tiempo de cada 4 compases y platillo al empezar el siguiente (pop, rock, house); trap con redobles de charles según la variación |
| Melodía | SURGE Synth "lead" | cantidad de notas, registro, variación | Frases de 4 compases (el 3.º repite el ritmo y el dibujo del 1.º, transportado); notas del acorde en los tiempos fuertes y en las notas largas; notas de la escala por grados conjuntos entre medias; tras un salto, vuelta en sentido contrario; nunca más de una octava; termina en la tónica |

Con la misma variación (semilla) sale siempre lo mismo, en cualquier sistema: el generador es propio (xorshift)
y no usa las distribuciones de la biblioteca estándar, que cambian entre compiladores.

## SURGE Drums

Batería sintetizada (sin muestras) con el mapa General MIDI:

| Nota | Pieza | Nota | Pieza |
|---|---|---|---|
| 35, 36 | Bombo 2, Bombo | 42, 44, 46 | Charles cerrado, pedal, abierto |
| 37 | Aro | 41, 43, 45, 47, 48, 50 | Toms (de grave a agudo) |
| 38, 40 | Caja, Caja 2 | 49, 57, 55, 52 | Crash, Crash 2, Splash, China |
| 39 | Palmas | 51, 59, 53 | Ride, Ride 2, Campana del ride |
| 56 | Cencerro | | |

El bombo es un seno con caída de tono y clic; la caja, dos tonos más ruido filtrado; las palmas, tres golpes de
ruido y una cola; el charles y los platos, seis osciladores cuadrados inarmónicos filtrados. El charles cerrado o
el de pedal cortan al abierto en ~4 ms. Cada golpe suena entero aunque la nota MIDI sea corta. Notas fuera del
kit: silencio. MIDI: el canal 10 se importa a SURGE Drums y SURGE Drums se exporta por el canal 10.

## Medidas

- Centroide espectral de cada pieza (velocidad 110, ajustes por defecto): bombo 82 Hz, tom grave 246 Hz,
  palmas 2.330 Hz, caja 5.248 Hz, crash 10.095 Hz, charles 10.481 Hz.
- 10 s de batería con 16 voces sonando: ~290 ms de cálculo en Linux (34 veces más rápido que el tiempo real).
- App (Linux, pantalla virtual): 4 partes en La menor a 95 bpm, salida grabada con pico de −3,1 dBFS.

Lo que no hace y los fallos conocidos están en `KNOWN_ISSUES.md` (121 a 129).
