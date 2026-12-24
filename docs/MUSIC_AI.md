# IA de música

Una red neuronal que hace instrumentales con sonido de producción en el ordenador de la persona. De dos maneras, que se eligen en «Quién la hace»:

- **La IA** (desde la 1.17). La **inventa**: SURGE le da la forma (tempo, tono, acordes y dónde entra cada parte) y la melodía, el bajo, los instrumentos
  y el sonido los pone ella.
- **SURGE + IA** (desde la 1.14). SURGE la compone entera y la red la vuelve a **tocar**. Sus pistas se quedan debajo, calladas, con sus notas.
- Con **SURGE** no entra la red: sale al momento y cada nota se puede cambiar.

- Va **aparte de las voces**: otra carpeta, otro Python y otros archivos. Instalar o quitar una no toca la otra.
- **Nada sale del ordenador.** La red se baja una vez, de la página de sus autores; después funciona sin internet.
- Solo se instala si la persona pulsa «Instalar», después de leer qué se baja, cuánto ocupa y con qué licencia.
- En la versión web y en el móvil no está: pide varios gigas de memoria y, para ir rápida, una tarjeta NVIDIA.

## Qué red es

**ACE-Step 1.5**, licencia **MIT** (<https://huggingface.co/ACE-Music/Ace-Step1.5>). Sus autores dicen que se entrenó con música con licencia, de
dominio público y hecha por ordenador, y que lo que toca se puede vender. SURGE no ha comprobado esa afirmación por su cuenta.

| Red | Se baja | Tarjeta | Para qué |
|---|---|---|---|
| Normal (2.400 millones de parámetros) | 6,3 GB | 6 GB | La de siempre |
| Grande (4.200 millones) | 11,5 GB | 12 GB | Suena mejor |
| Planificador (1.700 millones) | 3,7 GB | 6 GB | Crear desde cero, sin base (en el motor; todavía sin botón) |

Con el PyTorch de NVIDIA hay que sumar unos 3 GB; con el del procesador, 0,4.

Todos los archivos están fijados a una revisión y a su huella SHA-256 (`ai/worker/surge_music/weights.py`). Son `safetensors` (solo números); el
único `.pt` se abre con `weights_only=True`. No se ejecuta código del modelo: las piezas de la red son las de la biblioteca `diffusers` y los pesos
se cargan en ellas. Los 43 paquetes de Python van también con su huella (`requirements-music.txt`, `--no-deps`); PyTorch, con versión fijada, como
en el motor de voz.

En Windows, si no hay un Python 3.12–3.14, SURGE trae el suyo: el paquete oficial de la Python Software Foundation en nuget.org (3.13.17, 15 MB, huella
SHA-256 fijada en `services/voice/own_python.cpp`). Va en la carpeta de datos de SURGE, no se registra en el sistema y se borra con el último motor que lo
use. PyTorch necesita además las librerías de Visual C++ de Microsoft, que no trae: se comprueba antes de bajar nada y, si faltan, se enlaza a su página.

## Cuando la inventa ella

Solo con texto, la red se va del tempo y del tono que se le piden, y en medio minuto mete una canción entera en miniatura. Por eso no parte de cero:

1. **El esqueleto** (`beat::skeleton`): de lo que compone SURGE se queda la batería y un colchón que toca el acorde de cada compás. Sin melodía, bajo,
   arpegios ni efectos. Si el estilo no lleva batería (un corrido), se le da entera: con el bajo y los acordes solos salía a 133,45 pidiendo 134, y con todo, a 134,03. El colchón lleva un sonido que se sostiene: en los estilos sin colchón propio (dembow) el acorde se oía solo en la mitad de
   los compases. Donde pasan más de 12 segundos sin un golpe (una balada tarda casi un minuto en meter la batería) el acorde se toca además en cada tiempo. Y si no se han pedido acordes («solo batería», «sin
   melodía»), no los lleva.
2. **La petición** (`music_prompt.cpp`, `story` y `shots`): un párrafo en inglés, como los que oyó al aprender. El tempo y el tono van en su sitio.
3. **Seis pasos.** Se parte del esqueleto con un 90 % de ruido. En los cuatro primeros la red lee además su partitura, y ahí quedan puestos el tempo, los
   acordes y las partes. En los dos últimos va sola, con la orden de inventar.
4. **Escucharla sin base** (`music_free.cpp`): su tempo exacto, cuánto se adelanta o se atrasa, si está en el tono, si se calla, qué acordes suenan. Con
   eso se ordenan las versiones.
5. **Cuadrarla**: se estira lo justo (menos de un 0,1 %) para que el primer compás empiece en la muestra cero y todo caiga en la rejilla. Tan poco se corrige como una cinta: el tono se mueve menos de cinco
   centésimas de semitono y el sonido no se toca.

| Pidiendo 140 BPM y fa# menor (trap, 27 s) | BPM | Deriva | Tono | Compases con su acorde | Agudos contra SURGE | Callada al final |
|---|---|---|---|---|---|---|
| Solo texto | 140,00 | 2 ms | otro | 7 % | −6,8 dB | 3,4 s |
| Esqueleto como audio | 139,99 | 1 ms | el pedido o su relativo | 40 % | −1,8 dB | 3,2 s |
| Su partitura en cuatro pasos | 140,01 | 2 ms | el pedido | 40 % | −3,3 dB | 2,0 s |
| **Las dos cosas** | 140,01 | 1 ms | el pedido o su relativo | 75 % | −0,8 dB | 0,8 s |

Una canción entera sale mejor que los trozos. Un reggaetón de 1:39 pedido a 92 en la menor:

| | BPM | Deriva | Compases con su acorde | La base entra | Callada por dentro / al final |
|---|---|---|---|---|---|
| Solo texto | 90,00 | 3 ms | 14 % | compás 9 | 3,5 s / 5,5 s |
| **Con el esqueleto** | 92,00 | 2 ms | 100 % | compás 5, donde se pidió | 0 / 0,8 s |
| SURGE | 92,00 | 2 ms | 100 % | compás 5 | 0 / 1,4 s |

Un trozo de cada género, a la primera (una sola semilla, unos 30 s):

| | BPM pedido → oído | Compases con su acorde |
|---|---|---|
| Trap | 140 → 140,01 | 75 % |
| Reguetón | 92 → 91,99 | 50 % |
| R&B | 80 → 80,00 | 60 % |
| Drill | 142 → 141,99 | 75 % |
| Boom bap | 90 → 90,00 | 92 % |
| Afrobeat | 104 → 104,00 | 92 % |
| House | 124 → 124,01 | 100 % |
| Balada | 72 → 72,00 | 100 % |
| Corrido tumbado, sin batería | 134 → 134,03 | 100 % |

Otra canción entera, un trap de 1:29 a 140 en fa# menor: 140,00 y el 100 % de los compases con su acorde. Donde no se le puede oír el pulso (ataques blandos: acordeón, metales, cuerdas), si cada acorde cae en su
compás de principio a fin se da por buena.

Los pasos llevan la corrección del programa oficial de la red (DCW, con su fuerza de fábrica): en el trap subió de 67 a 75 % los compases con su acorde, y en el reggaetón no cambió nada. Tocando sobre una base no se
usa, porque aquello se midió sin ella.

La red cambia a veces algún acorde. Por eso, en una canción con letra, donde la melodía de la voz está escrita sobre los de SURGE, se usa «SURGE + IA».

El tono lo dice el mismo detector que mira las canciones que se importan (`dsp/analysis/tempo_key.h`). Contar qué parte de las notas es de la escala, que es lo que se hacía al principio, daba «otro tono» a un trap que
estaba en el suyo: el ruido y los glides del 808 cuentan como notas de fuera.

Pero el detector también se confunde: con 60 instrumentales de SURGE, que están en su tono seguro, decía «otro» en 6 (de un corrido en re menor con «Rem Solm Rem La» oye re mayor; de los dos acordes de un dembow,
el otro). Por eso se miran además los acordes que se le dieron: si suenan en la mitad de los compases o más, está en su tono. Con los
acordes solos, de 6 falsos queda 1, y para ese se compara con lo que el detector oye en la de SURGE: si es lo mismo, van en el mismo.

## Quién manda en cada momento

- **La tarjeta es de una en una** (`beatui::ai::waitsFor`, `makeWay`). Mientras se canta, se convierte, se separan pistas o se entrena una voz, la IA espera en su cola. Si es la voz la que llega después, la IA para,
  suelta la tarjeta y vuelve a empezar detrás. Con el procesador solo espera al entrenamiento.
- **Lo pedido es para una canción** (`MusicAiUi::Ask::project`): al abrir otra, se olvida.
- **Un cambio a medias** (`beatui::ai::hers`, `forget`): si se pide algo mientras toca, se cancela lo que lleva y se pone con la nueva, con la misma manera.
- **No entra sola** si se está grabando, si se han cambiado notas mientras tocaba, si se ha puesto algo encima de la de SURGE o si ha salido en otro tono que lo grabado: avisa, y se pone con un botón.
- **El tono de la canción es el de la que suena** (`Project::beat.aiKey`): si una versión sale en otro, cambia con ella y vuelve al dejarla.

## Cuando toca la de SURGE, paso a paso

1. **La base.** Se mezcla la instrumental de SURGE tal como está en la canción, con lo que se haya retocado, y se pasa por su máster.
2. **La petición**, en inglés, que es como aprendió la red (`services/music_ai/music_prompt.cpp`): género, ambiente, instrumentos que suenan de
   verdad, partes, tempo, tono y compás.
3. **La partitura.** La red escucha la base y la resume en cinco códigos por segundo: qué nota, qué golpe, quién toca. Con ella delante no se pierde.
4. **Tocar.** Se le echa ruido a la base (65 %, 80 % o 90 %: «Fiel», «Equilibrada» y «Libre») y la red la vuelve a tocar en unos pocos pasos.
5. **Escuchar lo que ha hecho** (`services/music_ai/music_judge.cpp`): si va a tempo, si los golpes y los acordes son los de la base, si se calla, si
   suena apagada o satura. Se piden varias versiones y sale primero la que mejor la sigue. Mide fidelidad; si es bonita lo decide quien la oye.
6. **En la canción.** Se pone al nivel de la mezcla de SURGE y pasa por el mismo máster, así que comparar las dos es justo. Entra en su pista, y las
   de SURGE se callan. «SURGE | IA» cambia cuál suena, con deshacer.

Si después se cambia la instrumental («más triste»), suenan las notas nuevas y se avisa de que la versión de la IA es de la de antes; si era la suya la que sonaba, la vuelve a tocar. Al cambiar el tempo o el
tono, en cambio, su audio va detrás (`beat::moveAi`): se estira y sube o baja con todo lo demás, como mucho media octava, y sigue siendo la misma. De menor a mayor no puede ir.
También puede tocar **cada familia en su pista** (batería, bajo y música) y **rehacer solo una parte**: sigue los acordes de SURGE, oye lo de
alrededor para enlazar y deja lo demás intacto, muestra a muestra. Los **bucles** se le dan dos veces seguidas, y de las dos vueltas sale una que no
salta al repetirse.

## Medidas (sin tarjeta gráfica)

En 4 núcleos, sin GPU, con 34 segundos de trap a 140 BPM. «Acordes» y «golpes» es cuánto se parecen a los de la base (1 = iguales).

| Cómo | A tempo | Golpes | Acordes | Agudos |
|---|---|---|---|---|
| Fiel (65 %) | 1,00 | 0,93 | 0,95 | igual |
| Equilibrada (80 %) sin partitura | 1,00 | 0,80 | 0,74 | −1,2 dB |
| **Equilibrada (80 %) con partitura** | 1,00 | 0,82 | 0,92 | igual |
| Libre (90 %) con partitura | 0,92 | 0,64 | 0,82 | −1,9 dB |
| Equilibrada, red grande | 1,00 | 0,87 | 0,93 | igual |
| Equilibrada, una canción entera (2:34) | 1,00 | 0,90 | 0,96 | +0,4 dB |
| Equilibrada, balada de piano solo (44 s) | ritmo libre | 0,91 | 0,90 | igual |

Desde texto y sin base, la red se va del tempo pedido (pidiendo 92 BPM salió a 90,7 y a 94,5): por eso SURGE siempre le da una base o su esqueleto.

Tiempo por versión de 34 s: unos 3 minutos con la red normal y 5 con la grande; la canción de 2:34, 17 minutos con otros programas trabajando a la vez. Con una tarjeta tiene que ser cuestión de segundos, pero **no se
ha probado**. Memoria, sin tarjeta: hasta 9,6 GB al tocar con la red normal (3 son del archivo, que el sistema recupera si hacen falta); entre red y
red se devuelve toda. Desde la 1.17, sin tarjeta los pesos se quedan a 16 bits en el archivo y cada capa los pasa a 32 al usarlos: las cuentas son las
mismas, y la red grande pide menos de 1 GB en vez de unos 7. Lo que más pide es pasar el audio a la red y al revés (hasta 3,2 GB).

## Sin probar

- En un PC con tarjeta NVIDIA, y en un Windows de verdad.
- Que suene mejor que otros programas: hace falta que lo oiga gente, a ciegas.

## Archivos

- `ai/worker/music_worker.py` (proceso), `ai/worker/surge_music/`: `weights` (archivos y huellas), `engine` (etapas), `planner`, `commands`.
- `services/music_ai/`: `music_engine` (instalar y pedir), `music_prompt`, `music_judge` (contra la base) y `music_free` (sin base).
  `services/beat/`: `skeleton` en `beat_project.cpp`, y `beat_ai.cpp`, su sitio en el proyecto.
- `ui/beat/beat_ai_panel.cpp`: ventana «IA de música», fila de versiones de cada idea y «Tocada por la IA».
- Pruebas: `ai/worker/tests/test_music.py` (redes diminutas que hacen todo el recorrido), `tests/unit/test_music_ai.cpp` y `test_music_free.cpp`.
- Desde la consola: `surge_beat "trap a 140" base.wav --para-ia carpeta` prepara lo que se le da, y `--solo-plan --juzga archivo.wav` puntúa lo que devuelve.
