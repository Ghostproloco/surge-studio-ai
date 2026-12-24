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

Son dos redes. Una **compone**: lee lo que se pide y escribe la partitura entera, cinco códigos por segundo que dicen qué suena en cada momento. La otra la **toca**. Es como la usan sus autores.

1. **La petición** (`music_prompt.cpp`, `story` y `shots`): un párrafo en inglés, como los que oyó al aprender, y las partes. El tempo, el tono, el compás y lo que dura van en su sitio.
2. **Componerla** (`planner.py`). Los datos van escritos como los vio al aprender (YAML, con las líneas partidas en el mismo sitio). No es un detalle: con otro formato, pidiendo 92 salía a 95,1 y sin tempo constante;
   con el suyo, a 92,00. Las versiones se escriben de dos en dos.
3. **Tocarla**: ocho pasos desde ruido puro, con esa partitura en todos y la corrección del programa oficial (DCW, con su fuerza de fábrica).
   A los tres pasos se mira a qué tempo va (`rhythm.py`) y, si no es el pedido, **se le vuelve a dar la misma partitura con cada compás al paso que toca** y empieza de nuevo. Ver «Que vaya al tempo pedido».
4. **Escucharla** (`music_free.cpp`), que no hay una base con la que compararla: su tempo exacto, cuánto se adelanta o se atrasa, si está en el tono, si se calla, qué acordes suenan y si lleva melodía.
5. **Si ninguna vale**, y hay tarjeta, otra tanda a partir de la de SURGE (`looseOrder`): los mismos acordes y la misma melodía, con libertades. Esa sale siempre. Sin tarjeta no se repite sola, que son minutos: se dice,
   y se elige.
6. **Cuadrarla**: se estira hasta el tempo pedido (`square`) y se pone el primer compás en la muestra cero. Dónde empieza ese compás se busca a un pulso y medio del principio (`firstBar`), por los acordes, el bajo, el
   bombo y donde cambian las partes: de diez piezas suyas, nueve empiezan en el pulso más cercano y una, casi un pulso después. Si es menos de un 0,3 %, como una cinta: el tono se mueve menos de cinco centésimas de semitono y el sonido no se
   toca. De un bucle se piden tres vueltas y se coge la de en medio (`loopMiddle`).

Trozos de 27 segundos, dos semillas de cada uno, sin elegir:

| | BPM pedido → oído | Deriva | Tono | Melodía, contra la de SURGE | La copia | Se repite a los 4 compases | Puntos |
|---|---|---|---|---|---|---|---|
| Trap, fa# menor | 140 → 139,98 | 3 ms | el suyo | 0,69 | no | 0,82 | 96 |
| | 140 → 140,00 | 3 ms | el suyo | 1,51 | no | 0,55 | 98 |
| Reguetón, la menor | 92 → 92,00 | 3 ms | el suyo | 0,39, una guitarra grave | no | 0,52 | 85 |
| | 92 → 90,01, constante | 7 ms | el suyo | 0,60 | no | 0,30 | 75 |

Y dos canciones enteras, una de cada, a la primera:

| | BPM pedido → oído | Deriva | Tono | Melodía, contra la de SURGE | Callada | ¿Vale? |
|---|---|---|---|---|---|---|
| Trap de 1:29, fa# menor | 140 → 149,99, constante | 3 ms | el suyo | 1,21 | nada | no: va a otro tempo |
| Reguetón de 1:39, la menor | 92 → 89,99, constante | 5 ms | el suyo | 0,86 | 1 s | sí, 96 puntos |

El tempo es lo que peor lleva: cuando no lo clava, se va a uno redondo de ese género y se queda en él. Hasta un 6 % se cuadra estirando; más, no vale. Por eso se le piden dos versiones, y si ninguna sirve entra la red de
seguridad.

Los acordes son suyos, no los que escribe SURGE: se enseñan los que suenan (`harmonyOf`). Y las partes también: van en el orden pedido, pero cada una dura lo que ella quiere. Por eso, en una canción con letra, donde la
melodía de la voz está escrita sobre los acordes de SURGE, se usa «SURGE + IA».

La que compone son 3,7 GB más. Quien ya tuviera la IA instalada puede bajarla sola; mientras no la tiene, «La IA» hace su versión de la de SURGE.

### Que vaya al tempo pedido

La que compone acierta el género y el tono, pero el tempo lo pone a su manera: pidiendo 92 escribe casi siempre a 90, y pidiendo 142, a 140. La que toca, además, a veces se agarra a otro (la misma partitura de trap sale a
140 o a 150 según la semilla). Lo decide todo en los tres primeros pasos y después no se mueve, así que ahí se mira.

- **Leer el tempo sin sonido.** De los números de la red (25 por segundo) a cuánto sube el sonido cada 10 ms en cuatro zonas hay una cuenta lineal (`rhythm_table.py`, mínimos cuadrados sobre piezas propias). En piezas que no
  ha visto, el tempo sale a menos de 0,05 BPM del que se mide después en el audio. Pasarla a sonido para medirla costaría más que tocarla.
- **Releer.** Si va a 90 y se pidió 92, la partitura se lee un 2,2 % más deprisa y se vuelve a empezar. No se estira ningún sonido, porque todavía no lo hay: el tono y el timbre se quedan igual.
- **Con las partes en su sitio.** Se sabe también qué compases llevan batería y cuánto suenan. Con la forma de la canción (`form`), cada compás se lee del que le toca: la entrada son los de antes de la batería; el estribillo, los
  ocho con más fuerza, y siempre los mismos; el final, los últimos. Sin forma se repite o se quita una frase antes del final, para que ni falte ni sobre.
- **Dónde está el uno.** Se gira el dibujo de la batería hasta que casa con el de la mezcla de SURGE (`groove`). Acierta en 27 de 30 casos conocidos; los tres que falla son de un compás de tres.

Cuesta tres pasos más de los ocho en cada pieza que haya que releer.

### La red toca lo que oye en la partitura

Es lo que más costó ver. En la 1.17.0-alpha.1 la partitura no la escribía ella: se sacaba de lo que compone SURGE, quitándole la melodía para que pusiera la suya. Salía clavada al tempo y al tono, y el juez le ponía 95
puntos. Pero las canciones enteras no llevaban nada encima: la partitura decía «aquí suenan una batería y un colchón», y eso tocaba. Con trozos de 27 s de una semilla:

| Partitura | Trap: melodía | Trap: copia a SURGE | Reguetón: melodía | Reguetón: copia a SURGE |
|---|---|---|---|---|
| De la batería y los acordes de SURGE | 0,24, plana | no | 0,16, plana | no |
| De la de SURGE sin melodía | 0,35, plana | no | 0,35, plana | no |
| De la de SURGE entera | 1,46 | casi entera | 0,81 | a medias |
| **La escribe ella** | **0,69 y 1,51** | **no** | **0,39 y 0,60** | **no** |

### Cómo se oye si lleva melodía

Dos cuentas, las dos contra la de SURGE, que la lleva. Lo primero es quitar los golpes (la mediana en el tiempo y en las frecuencias separa una nota de un golpe).

- `movement`: cuánto cambian las notas de una corchea a la siguiente, dentro del compás. Un acorde sostenido no se mueve.
- `tuneByBar`: qué parte de lo que suena se mueve de do5 para arriba, compás a compás. Un arpegio o unos acordes a golpes se mueven tanto como una melodía, pero más abajo.

Es plana si se mueve menos de 0,6 de lo que se mueve la de SURGE, o si su melodía no llega a 0,4 de la suya (en la canción entera o en algún estribillo) y además se mueve menos que ella. En 45 piezas, las que no llevaban
melodía daban 0,35 o menos; las que sí, 0,50 o más, menos una guitarra que canta grave, que da 0,39 y se mueve más que la de SURGE. Los topes salen de esas mismas piezas.

### El tono

El tono lo dice el mismo detector que mira las canciones que se importan (`dsp/analysis/tempo_key.h`). Contar qué parte de las notas es de la escala, que es lo que se hacía al principio, daba «otro tono» a un trap que
estaba en el suyo: el ruido y los glides del 808 cuentan como notas de fuera.

Pero el detector también se confunde: con 60 instrumentales de SURGE, que están en su tono seguro, decía «otro» en 6 (de un corrido en re menor con «Rem Solm Rem La» oye re mayor; de los dos acordes de un dembow,
el otro). Por eso se miran además los acordes que se le dieron: si suenan en la mitad de los compases o más, está en su tono. Con los
acordes solos, de 6 falsos queda 1, y para ese se compara con lo que el detector oye en la de SURGE: si es lo mismo, van en el mismo.

Donde no se le puede oír el pulso (ataques blandos: acordeón, metales, cuerdas), si se parte de la de SURGE y cada acorde cae en su compás de principio a fin, se da por buena.

## Quién manda en cada momento

- **La tarjeta es de una en una** (`beatui::ai::waitsFor`, `makeWay`). Mientras se canta, se convierte, se separan pistas o se entrena una voz, la IA espera en su cola. Si es la voz la que llega después, la IA para,
  suelta la tarjeta y vuelve a empezar detrás. Con el procesador solo espera al entrenamiento.
- **Lo pedido es para una canción** (`MusicAiUi::Ask::project`): al abrir otra, se olvida.
- **Un cambio a medias** (`beatui::ai::hers`, `forget`): si se pide algo mientras toca, se cancela lo que lleva y se pone con la nueva, con la misma manera.
- **No entra sola** si no ha salido bien, si se está grabando, si se han cambiado notas mientras tocaba, si se ha puesto algo encima de la de SURGE o si ha salido en otro tono que lo grabado: avisa, y se pone con un botón.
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

## Cuando repasa la voz

«Que suene más natural (IA)», en «Canción desde la letra» (1.18). La red vuelve a cantar encima de lo que ya ha cantado la voz entrenada: misma melodía, misma letra y misma voz, sin lo que suena a robot. El servicio es
`services/song/song_polish.*`; el botón, la cola y el turno de la tarjeta, `ui/song/song_polish.cpp`.

1. **Lo que se le da.** La voz principal sola, a −18 LUFS, con sus versos seguidos; los silencios de más de cinco segundos se acortan en compases enteros. Con ella, la letra con sus partes y su idioma (`language`), una descripción
   en inglés de quien canta (hombre o mujer, por la altura a la que se le oye) y el tempo y el tono a los que está cantada. Es la red normal, sin el planificador, con un 65 % de ruido y siguiendo la partitura
   (`follow`). Con tarjeta se piden dos versiones; sin ella, una.
2. **Quién decide** (`polishJudge`). Cada verso se compara con el de antes, y el que falla se queda como estaba. Los topes:

   | | Vale si | Medido en voces de verdad |
   |---|---|---|
   | Lo canta | suena en el 80 % de lo que sonaba, y la red dice que lo ha cantado (`seen` de 0,3 o más, sumando los versos iguales) | canta en el 91-98 %; `seen`, 0,59-1 |
   | Melodía | el 80 % del rato a menos de medio semitono (hablando, a menos de uno) | 87-98 %; otra persona, 0-6 % |
   | A tiempo | menos de 40 ms | de −8 a +3 ms |
   | Voz | la forma del sonido se aparta menos de 5 dB en un verso, y menos de 4 en todos juntos | 2,3-4,0 dB; otra persona, 4,2-8,7; la guía, 9,3-12,1 |

   En un solo verso la forma del sonido baila; por eso el tope de todos juntos es más estricto y tumba la versión entera.
3. **Lo que se le hace.** Se calla donde la voz callaba (con 150 ms de margen), se pone cada verso al nivel que tenía y, si llevaba el **autotune marcado**, se le vuelve a poner: al cantarla otra vez se pierde. Se sabe por lo
   clavadas y lo quietas que están las notas, con la misma tabla que al aprender cómo canta una persona (`TUNED`, en `manner.py`).
4. **Cómo entra.** Lo repasado es otro audio **igual de largo que el cantado**, con cada verso en la misma muestra. Oír uno u otro es cambiar el audio de los clips y nada más, así que los dos van igual con los cortes, los
   cambios de tempo y de tono y las partes que se mueven, y se deshace como todo. `SongInfo::polish` guarda los dos y qué trozos están repasados; con eso se sabe qué versos son nuevos. Los dos van en la carpeta de la canción.
5. **El turno.** Se aparta si la voz necesita la tarjeta y sigue detrás; las instrumentales esperan a que acabe. Lo pedido es para una canción. Si mientras tanto se canta entera otra vez, se deja; si solo cambian unos versos, entran
   los que sigan siendo los que oyó.

Lo medido por una voz entrenada de prueba y otra, con dos canciones de 22 a 33 segundos y el procesador: un reconocedor de voz acierta 33,7 palabras de 35 donde antes 31,3; 23,8 de 27 donde antes 19,8, y 27 de 27 donde antes 24,2.
Un verso suelto se repasa solo, sin darle los de alrededor: con 20 segundos de contexto tardaba el triple y no salía mejor.

**Tarda**, sin tarjeta, unas cinco veces lo que dura lo que se repasa. Lo que tarda en cada ordenador se apunta (`polishPerSecond`) y con eso se dice antes de empezar.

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
- Que la voz repasada se siga reconociendo como la de esa persona: las medidas dicen que sí, pero lo decide quien la conoce. Tampoco se ha probado con rap hablado, con más voces ni con la red grande.

## Archivos

- `ai/worker/music_worker.py` (proceso), `ai/worker/surge_music/`: `weights` (archivos y huellas), `engine` (etapas), `planner`, `rhythm` (tempo y partes), `commands`.
- `services/music_ai/`: `music_engine` (instalar y pedir), `music_prompt`, `music_judge` (contra la base) y `music_free` (sin base).
  `services/beat/`: `skeleton` en `beat_project.cpp`, y `beat_ai.cpp`, su sitio en el proyecto.
- `ui/beat/beat_ai_panel.cpp`: ventana «IA de música», fila de versiones de cada idea y «Tocada por la IA».
- `services/song/song_polish.*` y `ui/song/song_polish.cpp`: repasar la voz. Pruebas en `tests/unit/test_song_polish.cpp`.
- Pruebas: `ai/worker/tests/test_music.py` (redes diminutas que hacen todo el recorrido), `tests/unit/test_music_ai.cpp` y `test_music_free.cpp`.
- Desde la consola: `surge_beat "trap a 140" base.wav --para-ia carpeta` prepara lo que se le da, y `--solo-plan --juzga archivo.wav` puntúa lo que devuelve.
