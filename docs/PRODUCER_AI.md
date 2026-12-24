# SURGE PRODUCER, el asistente

Se le pide con palabras lo que se quiere («sube un poco la voz y ponle eco a los coros», «hazme un trap triste a 140», «otra toma del segundo verso»). Dice lo que
va a hacer y, con un toque, lo hace: siempre con órdenes que existen en la paleta (Ctrl+K) y en un solo paso de deshacer. Todo ocurre en el propio equipo, sin red.

## Cómo entiende (`services/producer/language.*`)

Un solo intérprete, de reglas propias, al instante (menos de 1 ms por frase):

| Archivo | Qué hace |
|---|---|
| `lexicon.h` | Las palabras: verbos con lo que significan, nombres de las cosas y lo que el dictado escribe de otra manera. Solo datos. |
| `language_words.cpp` | De letras a palabras: faltas («boz»), palabras pegadas («alavoz») o partidas («mas teriza»), verbos conjugados, números con letras. |
| `language_read.cpp` | Parte la petición en trozos de una idea, sabe de qué pistas y de cuánto se habla, sigue la conversación y prueba las reglas en orden. |
| `language_mix.cpp`, `language_voice.cpp`, `language_music.cpp`, `language_project.cpp`, `language_polish.cpp` | Las reglas, por temas. |
| `language_talk.cpp` | El hilo: cuando una frase solo se entiende con lo de antes («pero más alegre», «con batería otra vez», «y la voz también»), una queja o un porqué en vez de una orden. |
| `similar.cpp` | Cuando no lo entiende, lo más parecido que ya sabe hacer. |

- **Conversación** (`lang::Talk`): «un poco más», «te has pasado», «lo mismo en los coros», «no, tres», «sí, dale». Con una propuesta delante, la cambia; ya hecha, sigue desde ahí.
- **El porqué no es una orden**: «baja el piano, porque me tapa la voz» baja el piano y nada más.
- **Lo que se quitó vuelve igual que se fue** (`Reader::comesBack`): si estaba callado en una parte, suena otra vez ahí (`section.restore`); si estaba en silencio o con otra pista en solo, se quita eso.
- **Lo dudoso se pregunta.** Cada regla marca las palabras que ha tenido en cuenta. Si queda alguna sin explicar, o una se ha corregido por parecido y no porque suene igual,
  la propuesta se confirma siempre, también con «Preguntarme antes de cambiar nada» quitado, y se dice qué palabra ha sido.
- **Lo que falta se pregunta con botones**, y cada botón es otra petición de verdad.
- **Lo que no entiende se contesta con lo más parecido que sí sabe hacer** (`similar.*`): «esa guitarra me ta dando dolor de cabeza» ofrece bajarla o quitarle dureza. Compara la petición con unas dos mil
  frases de los bancos (`known_phrases.inc`, que escribe `tools/producer/make_known.py`): por palabras y por trozos de palabra, sin la pista ni la parte, que se ponen después. En cada botón va lo que haría en
  esa canción, y solo salen las que ahí se pueden hacer del todo. Si se parece poco, no se ofrece. En una propuesta con una palabra sin explicar, salen debajo: «Si no era eso, ¿era algo de esto?».
- **Una mezcla y algo más** («mézclala, con la voz bien delante»): primero la mezcla, después lo pedido, sumado a lo que ella deje, y el máster al final, con todo ya en su sitio (`Reader::afterMix`).
- **La melodía de guía** de una canción desde la letra tiene su propio nombre («la guía», «el sinte ese que suena a la vez que mi voz»): no se confunde con la voz ni con la melodía de la instrumental.
- Las letras y los enlaces no se parten: una letra abre «Canción desde la letra» con el estilo puesto (decir que es suya y crearla le toca a la persona); un enlace, «Audio desde enlaces».
- Lo que no se puede hacer se dice, con lo más parecido que sí.

Para que entienda una palabra nueva casi siempre basta con ponerla en su fila de `lexicon.h`. Para una forma nueva de pedir, una regla en su archivo. No se meten frases enteras en el código.

## Lo que hace

Órdenes de la paleta. Las de mezcla y partes están en `ui/producer/producer_commands.cpp` y sus cuentas, en `services/producer/mix_moves.*` (funciones puras sobre `Project`):
`fx.remove|bypass|nudge|set|copy`, `tone.shape|master`, `track.sidechain|instrument|nudge_volume|fill|select_clips`, `section.go|loop|gain|gain_all|solo|drop|restore|repeat|copy|halve|delete|ramp`,
`song.cut|fade_in|fade_out|trim_start|trim_end`, `song.again|melody|rewrite|polish`, `project.speed|transpose|save_as|untitled`, `clip.move`, `track.repair|tune_key`, `project.rename|open_recent|folder|where`, `mixer.reset`, `producer.undo_all`, `vocal.parts_in|parts_level` (las voces recién creadas, solo en unas partes o a otro volumen), `take.choose|delete` (qué toma suena), `record.span` (grabar
solo un trozo), `beat.fit_voice` (la base, lo que dura la voz), `voice.nudge` (la voz, una semicorchea antes o después), `producer.level|listen`, `view.theme|accent|size`.

La ventana es `ui/producer/producer_panel.cpp` y sale también en la pantalla de inicio. Lo que solo mira o abre algo se hace al momento; lo demás se enseña antes. Varias cosas van en un
paso de deshacer. Si se para a medias, lo que se calló para exportar vuelve a sonar.

## Escuchar la canción (`services/producer/ear.*`)

«Escuchar la canción» (el botón de arriba), «¿qué falla?», «¿por qué no se entiende la voz?», «¿satura?», «¿se oye bien en el móvil?». Contesta qué está bien, qué no, en qué segundo (al pulsarlo se
oye) y por qué importa, y cada cosa lleva el botón que la arregla. «Arreglar todo», o escribir «arréglalo», hace los arreglos en un paso de deshacer, la vuelve a escuchar y dice qué ha cambiado.

- **`ear.cpp`, las medidas.** Se oyen a la vez la mezcla como va a salir y la voz sola, y lo demás es la resta: así cuenta también lo que se aparta para dejarle sitio. El audio pasa por trozos y no
  se guarda; en el navegador va a pasos (`JobManager::submitSteps`). Los solos no cuentan. Las tomas de voz (hasta tres; las que canta el propio programa, no) se miran sin sus efectos con
  `vocal::analyze`.
- **Cuánto se entiende la voz**: índice de inteligibilidad por octavas (ANSI S3.5), de 0 a 100. Por debajo de 45 se avisa; el arreglo busca 54.
- **En un móvil** (`onPhone`): lo que se anula al sonar por un solo altavoz (cada 100 ms, lo que baja de los 3 dB que son normales en algo puesto a un lado o muy abierto; así se ve también un beat que se
  anula bajo la voz) y si el bajo llega por uno pequeño, que por debajo de 200 Hz no da casi nada. Un 808 limpio se queda 38 dB por debajo de lo demás y uno saturado, 19; el aviso sale por debajo de 24 y se
  arregla con saturación. Lo del bajo solo se dice si se pregunta por el móvil.
- **El ruido** se mide en los ratos en que la voz calla de verdad: seguidos, flojos y sin tono. Quien no deja huecos no recibe el aviso, porque lo más flojo es su propia voz.
- **Cuál suena más fuerte** (`producer.listen pistas`): mide cada pista sola, con sus efectos y su fader, y las ordena.
- **`ear_opinion.cpp`, las reglas.** Cada hallazgo es una frase, su porqué, dónde pasa y las órdenes de la paleta que lo arreglan. Lo que no puede arreglar el programa no lleva botón. Se avisa de: solos
  puestos, saturación, voz tapada o demasiado delante, voz sin tratar, golpes, ruido, eses, desafinación, autotune en otro tono, estribillo que no levanta, silencios, huecos, final cortado, graves y agudos,
  lo que se pierde en mono, la melodía de guía encima de la voz y el volumen para publicar.
- **Los umbrales** se eligieron con catorce instrumentales y seis canciones cantadas hechas con el programa, y con una canción sintética estropeada de veinticuatro maneras (`test_producer_ear.cpp`): encuentra
  cada fallo y en las sanas no avisa de nada. Son reglas, no un oído: no están contrastadas con discos comerciales ni con técnicos.
- Solo se puede arreglar lo último que ha escuchado, o la lista de antes si se deshace hasta ella. Si un arreglo se deshace, su hallazgo vuelve a salir pendiente.
- **`replies.*`, las respuestas cortas**: cuáles de la lista («lo primero», «lo del ruido», «todo menos masterizar») pedir que pare o que se calle mientras trabaja, y contestar a una pregunta con botones
  (`App::producerQuestion`, `replies::choice`): hasta que se contesta, la tarjeta dice que falta. Si en vez de contestar se pregunta si se va a perder lo grabado (`replies::fearsLoss`), se responde y la
  pregunta sigue en pie; pedir otra cosa la retira. Van antes que `language.*`.

## Los bancos de frases (`tests/data/producer_*.tsv`)

`surge_tests producer_frases` pasa todos los bancos y dice qué frases fallan, qué se esperaba y qué hace. Para mirar unas frases sin juzgarlas:
`SURGE_FRASES=mis_frases.tsv surge_tests producer_mirar`. El formato está al principio de `tests/unit/test_producer_language.cpp`. Toda frase que alguien haya dicho y no saliera bien va a un banco. Después de tocar un banco se vuelve a escribir la lista de frases conocidas: `python3 tools/producer/make_known.py`.

## Un modelo de lenguaje en tu ordenador (opcional)

Desactivado. Si la persona ya tiene un servidor de modelos en **su** ordenador (Ollama, llama.cpp server, LM Studio), en los ajustes de la ventana puede usarlo de ayuda: solo se le
pregunta lo que las reglas no entienden, y lo que proponga **se confirma siempre**. No existe en la web ni hay proveedores por internet (`allowExternalAi` sigue en `false`).

- **Solo tu ordenador** (`services/producer/local_llm.*`): la dirección tiene que ser `127.0.0.1`, `localhost` (sin DNS) o `[::1]`. Cualquier otra se rechaza antes de abrir un
  socket y se vuelve a comprobar al conectar. Sin proxy ni redirecciones. Respuesta de 1 MB y 120 s como mucho; se puede parar.
- **Qué recibe**: la lista de herramientas, el estado de la canción (nombres y ajustes de pistas, buses y partes) y la frase. **Nunca audio, rutas ni claves.**
- **Qué puede pedir** (`services/producer/tool_api.*`): una lista cerrada de herramientas con parámetros comprobados, que solo dan órdenes de la paleta. Se rechaza, y se dice por qué,
  una herramienta o un parámetro que no existe, un número fuera de rango, una pista que no está, un texto con caracteres de control (los saltos de línea solo valen en una letra) o
  `"@ultima"` sin haber creado antes una pista. Como mucho, 24 pasos.
- Cantar pasa por `song::makeSingJob`: sin el permiso completo de la voz no se canta, lo pida quien lo pida.
- `toolResponseSchema(ctx)` da el esquema de la respuesta con los nombres reales de pistas y buses: con llama.cpp, el modelo no puede escribir otros.

Medido con llama.cpp server en 4 núcleos y 8 peticiones (`llm_real_opcional`, con `SURGE_LLM_URL`), con el modelo decidiéndolo todo: uno de instrucciones de 3B acierta 5 de 8 (6–28 s); uno
de 1,5B, 1 de 8. Por eso primero van las reglas. No probado: GPU, Windows, ni modelos de 7B o más.
