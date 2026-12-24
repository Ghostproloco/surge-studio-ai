# Instrumentales y canciones desde la letra (1.11)

Las dos ventanas hacen lo mismo que haría una persona con el resto del programa: crean pistas, clips de notas, efectos y partes. Lo que sale es un
proyecto normal. Todo se calcula en el ordenador; no se envía nada.

## Crear una instrumental

Se abre desde el inicio, el menú (Ventanas), Ctrl+K («crear una instrumental», o `beat.create <frase>`) o pidiéndosela a SURGE PRODUCER.

**Quién la hace** (en el PC). «La IA» la inventa a tu tempo, en tu tono y con tus partes; «SURGE + IA» toca con la red lo que compone SURGE; «SURGE» sale al momento y con cada nota a mano. Con una tarjeta NVIDIA
viene puesta la IA. La de SURGE se oye enseguida, y la otra sale después en la misma tarjeta. Lo que sigue vale para las tres. (`docs/MUSIC_AI.md`)

1. Escribe cómo la quieres o pulsa los botones. Debajo sale lo que ha entendido, y lo que no.
2. «Crear» hace tres ideas. Se oyen sin tocar la canción; «Otra parecida» hace más de esa.
3. «Usar esta» la pone en la canción: una pista por instrumento, las partes en la regla, los efectos y el master.
4. En «Cambiar la que hay» se pide un cambio con palabras. Se rehace solo lo que cambia. Se puede pedir para una sola parte («solo la batería, más agresiva») o para un trozo de la canción («sin batería en los
   versos»). Otro tono mueve las notas que hay. «Pídele un cambio», en una canción desde la letra, entiende lo mismo.

**Géneros**: trap, reggaetón, perreo, dembow, drill, boom bap, R&B, afrobeat, corrido, house, pop, lo-fi y balada. **Ambientes**: oscuro, triste, romántico, alegre, agresivo, tranquilo,
épico, de fiesta y de ensueño. Si se nombra a un artista se queda con el género y el ambiente, nunca con una canción suya.

**De dónde salen los sonidos y las melodías.** Los sonidos los sintetizan los instrumentos del programa (`dsp/instruments/`): no hay muestras grabadas. Las notas salen de reglas de armonía,
ritmo y forma escritas para cada género (`services/beat/`), no de un modelo entrenado con canciones. La misma frase con la misma semilla da siempre lo mismo. Esto es así con «SURGE»; las versiones de la IA sí salen de
una red entrenada con música, y al publicarlas hay que decirlo.

**Derechos.** Al no haber muestras ni melodías de nadie, nadie más puede reclamarlas por esa vía. Quién es el autor lo decide la ley de cada país, y suele mirar lo que ha decidido una persona:
conviene elegir, cambiar y guardar el proyecto, que es la prueba de cómo se hizo.

## Canción desde la letra

Se abre desde el inicio, el menú o Ctrl+K (`song.open`). Necesita una letra tuya, o que puedas usar: SURGE no escribe letras.

1. Pega la letra o abre un `.txt` o `.lrc`. Reconoce estrofas, preestribillos, estribillos y puentes, y se pueden marcar a mano.
2. Di el estilo con la misma clase de frase que en las instrumentales.
3. Elige quién la canta: una voz entrenada en Voice Lab o «La canto yo», que deja la melodía en una pista para seguirla. La de los coros va en otra, callada. Con «La canto yo» se elige si la voz es de mujer o de hombre, y dice si se llega.
4. «Crear la canción» hace la música y la melodía, y la canta.

**Permiso.** Solo canta una voz con su ficha completa: que es tuya, o de alguien con el permiso por escrito guardado junto a ella (`docs/VOICE_LAB.md`).

**Al publicarla** hay que indicar que lleva una voz hecha con IA: las distribuidoras y las plataformas lo preguntan.

### Cómo se hace la melodía
Se separan las sílabas y los acentos de cada verso (español de América o de España), se reparten en el compás según el género y se dibuja la línea con las notas del acorde en los
tiempos fuertes. Los versos que riman o se repiten comparten dibujo, y lo más agudo se guarda para el estribillo. El registro se adapta a la voz elegida.

### Cómo se canta
Una voz guía sintética canta la partitura y la voz entrenada pone su timbre, su afinación y su manera de decir (`ai/worker/surge_voice/{guide,expression,singer,commands_sing}.py`). La guía y sus
herramientas se descargan la primera vez (148 MB) y se comprueban con su huella. Voz principal, coros, dobles y adornos salen en pistas distintas, ya colocadas en la mezcla.

### La música, con la IA (1.17)
Si las instrumentales las hace la IA, al acabar la canción la red toca también su música, con las notas de SURGE: la melodía de la voz está escrita sobre esos acordes. Espera a que termine de cantar, porque las dos
redes a la vez no caben en la tarjeta. Se cambia, se quita o se pide otra en «La música, tocada por la IA».

### Que suene más natural (1.18)
Con la canción cantada, «Que suene más natural (IA)» pasa la voz principal por la IA de música, que la canta otra vez encima para quitarle lo que suena a robot: misma melodía, misma letra y misma voz. «Repasarla con la IA: Sí»,
en «Cómo canta», lo hace siempre que acaba de cantar.
- **La de antes se queda**: «Oír sin repasar» y «Oír repasada» cambian al momento, en el mismo punto y al mismo volumen, y se deshace como lo demás.
- **El verso que no mejora se queda como estaba.** En «Verso a verso» se ve cuáles están repasados, y al pasar por encima de uno que no, por qué.
- Si luego se canta otra vez un verso, «Repasar lo que falta» repasa solo ese. Si se canta entera, o con otra voz, lo repasado de antes se va.
- Coros, dobles y adornos no se tocan.
- Hace falta la IA de música, y basta con la red que toca, sin la que compone. Sin tarjeta NVIDIA tarda varios minutos: lo dice antes y se puede seguir trabajando. Cómo funciona, en `MUSIC_AI.md`.

### A su manera (1.16)
Al entrenar una voz se mide cómo canta esa persona (`ai/worker/surge_voice/manner.py`), en las mismas frases limpias con las que aprende: vibrato, paso de una nota a otra, cómo coge y suelta las notas, afinación,
fuerza de cada sílaba, respiraciones, velocidad, registro y los dibujos por los que suele moverse. Va con la voz, en el manifiesto (`manner`), y se dice en palabras. Son cuentas: no guarda ninguna melodía.
- **La melodía** se escribe donde canta cómoda, a su velocidad, y una de cada dos frases sube y baja por donde suelen ir las suyas (`flowFor` y `registerFor`).
- **Al cantar**, cada nota larga, cada paso y cada final toma como modelo uno suyo parecido (`expression.py`, `Manner`).
- Cuanto más se le ha oído, más manda. Con unos segundos casi no cambia nada, y sin medidas se canta como siempre, muestra a muestra.
- Lo pedido con palabras o botones manda sobre su manera. «Cómo canta», «Manera» la quita.
- Todas las voces de una línea copian el mismo caso, y cada una lo canta con su propio pulso y su propia afinación.
- Se apunta qué voces han cantado la canción a su manera (`sungOwn`): un verso suelto se canta como el resto de los suyos. «Cantarla a su manera» la canta entera.
- Al pasar la canción a otra voz se queda cómo se dice cada parte (`forVoice`), y solo cambian el registro y la velocidad.
- Las voces entrenadas antes de la 1.16 la aprenden con «Que cante a su manera», en su entrenamiento, o con «Mirar cómo canta», en la canción. No hace falta entrenar otra vez ni tener los audios originales.

### Retocar
- **Un verso**: oírlo, otra toma, otra melodía o cambiar su letra. Los que se repiten se cambian a la vez.
- **Todo**: «más lenta», «con piano», «sin coros», estrofas rapeadas, más o menos autotune, otra altura. Más lenta, otra voz u otra altura conservan la melodía. Si ya has grabado encima, pedir otro ambiente no mueve el tempo ni los acordes.
- **Nota a nota**, en el piano roll. Lo cambiado a mano manda.
- Lo que ya no coincide con la melodía queda marcado como pendiente y se canta solo eso.
- **Tu propia música**: borra la instrumental e importa la tuya; no vuelve sola. La voz se pone midiendo lo que suena. Si tu base está muy fuerte, SURGE la baja para que la voz quepa por encima, y el
  máster da el volumen final.
- **Otro tono**: «súbela un tono», «pásala a si mayor» o los botones de altura mueven las notas que hay, con lo que hayas retocado a mano y con las partes donde estén. Tu voz, si quieres, sube o baja con ellas.
- **Tu propia voz**: lo que grabes en la pista de la voz se respeta al volver a cantar la canción. Suena entre versos; encima de uno, se queda callado en su pista. Si la canción cambia de tempo o de forma, cada frase se
  estira y se va con su verso; lo que dices en la intro o al final se queda en la intro y en el final. Si cambia un verso grabado, se dice cuál hay que repetir. Con tu voz puesta, la melodía de guía se
  calla con un botón.
- **Lo que quitas no se pierde**: al quitar una parte, por la letra, en la regla o con el asistente, tu voz de esa parte (también las tomas calladas) queda en la pista «Versos quitados», callada. Si la parte vuelve con las
  mismas palabras, vuelve con su melodía y con tu voz. Si al mover una parte el final de una frase se monta con la siguiente, ese final se guarda ahí y vuelve cuando las separas.

## Límites
Ver `KNOWN_ISSUES.md`, puntos 155 a 160.

## Para quien programe
- `services/beat/beat.h` y `services/song/song.h` son lo único que usan las ventanas (`ui/beat/`, `ui/song/`) y el asistente. Son funciones puras: ni interfaz ni hilos.
- `beat::BeatRequest` y `song::Song` guardan todo lo decidido; el proyecto lleva la receta (`Project::beat`, `Project::song`, formato 6) y de ella sale cualquier cambio.
- `SongInfo::media` apunta qué audios ha cantado el programa. Lo demás que haya en esas pistas es de la persona y no se borra ni se calla sin decirlo (`PlaceResult::tell`).
- `song::putSong` mete la canción en el proyecto y lleva detrás la voz de la persona (`song_recorded.cpp`). `song::retime` cambia solo el tempo y `song::rekey` solo el tono, sin recomponer: `song::otherKey`
  dice qué parte de una petición es un cambio de tono, y deja lo demás para hacerlo sobre la canción ya movida (`PutOptions::key`). `song::ownVoice` dice qué versos tiene cantados. `song::cutByParts` y `song::joinByParts` la
  parten y la juntan al mover partes, y `song::keepCut` guarda la que se va al quitar una (`edit::beforeTimeDelete`). `SongInfo::choirId` y `asideId` son la melodía de los coros y «Versos quitados».
- `Song::gone`, `kept` y `cuts` van en la receta: la melodía de las estrofas que se quitaron, qué verso es cada trozo guardado (en muestras de su audio original, que no cambian al estirarlo) y lo recortado donde dos
  frases se montan. Con eso vuelve cada cosa a su sitio. `song::bareParts` (interno) son las partes sin letra: lo que se diga en ellas va con ellas.
- Las mezclas para medir (`song::musicMix`, `song::songMix`) se montan en el hilo de la interfaz, porque pueden llevar complementos VST3; medirlas va en un hilo de trabajo.
- `song::landSung` coloca lo cantado aunque la canción haya cambiado mientras cantaba: lo que ya no case se queda pendiente.
- Herramientas de consola: `surge_beat` y `surge_song letra.txt "estilo" carpeta`.
- Cambiar una tabla de género cambia todas las canciones de ese género: `surge_tests beat_` y `surge_tests cancion_`.
