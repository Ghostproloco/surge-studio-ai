# Instrumentales y canciones desde la letra (1.11)

Las dos ventanas hacen lo mismo que haría una persona con el resto del programa: crean pistas, clips de notas, efectos y partes. Lo que sale es un
proyecto normal. Todo se calcula en el ordenador; no se envía nada.

## Crear una instrumental

Se abre desde el inicio, el menú (Ventanas), Ctrl+K («crear una instrumental», o `beat.create <frase>`) o pidiéndosela a SURGE PRODUCER.

1. Escribe cómo la quieres o pulsa los botones. Debajo sale lo que ha entendido, y lo que no.
2. «Crear» hace tres ideas. Se oyen sin tocar la canción; «Otra parecida» hace más de esa.
3. «Usar esta» la pone en la canción: una pista por instrumento, las partes en la regla, los efectos y el master.
4. En «Cambiar la que hay» se pide un cambio con palabras. Se rehace solo lo que cambia.

**Géneros**: trap, reggaetón, perreo, dembow, drill, boom bap, R&B, afrobeat, corrido, house, pop, lo-fi y balada. **Ambientes**: oscuro, triste, romántico, alegre, agresivo, tranquilo,
épico, de fiesta y de ensueño. Si se nombra a un artista se queda con el género y el ambiente, nunca con una canción suya.

**De dónde salen los sonidos y las melodías.** Los sonidos los sintetizan los instrumentos del programa (`dsp/instruments/`): no hay muestras grabadas. Las notas salen de reglas de armonía,
ritmo y forma escritas para cada género (`services/beat/`), no de un modelo entrenado con canciones. La misma frase con la misma semilla da siempre lo mismo.

**Derechos.** Al no haber muestras ni melodías de nadie, nadie más puede reclamarlas por esa vía. Quién es el autor lo decide la ley de cada país, y suele mirar lo que ha decidido una persona:
conviene elegir, cambiar y guardar el proyecto, que es la prueba de cómo se hizo.

## Canción desde la letra

Se abre desde el inicio, el menú o Ctrl+K (`song.open`). Necesita una letra tuya, o que puedas usar: SURGE no escribe letras.

1. Pega la letra o abre un `.txt` o `.lrc`. Reconoce estrofas, preestribillos, estribillos y puentes, y se pueden marcar a mano.
2. Di el estilo con la misma clase de frase que en las instrumentales.
3. Elige quién la canta: una voz entrenada en Voice Lab o «La canto yo», que deja la melodía en una pista para seguirla.
4. «Crear la canción» hace la música y la melodía, y la canta.

**Permiso.** Solo canta una voz con su ficha completa: que es tuya, o de alguien con el permiso por escrito guardado junto a ella (`docs/VOICE_LAB.md`).

**Al publicarla** hay que indicar que lleva una voz hecha con IA: las distribuidoras y las plataformas lo preguntan.

### Cómo se hace la melodía
Se separan las sílabas y los acentos de cada verso (español de América o de España), se reparten en el compás según el género y se dibuja la línea con las notas del acorde en los
tiempos fuertes. Los versos que riman o se repiten comparten dibujo, y lo más agudo se guarda para el estribillo. El registro se adapta a la voz elegida.

### Cómo se canta
Una voz guía sintética canta la partitura y la voz entrenada pone su timbre, su afinación y su manera de decir (`ai/worker/surge_voice/{guide,expression,singer,commands_sing}.py`). La guía y sus
herramientas se descargan la primera vez (148 MB) y se comprueban con su huella. Voz principal, coros, dobles y adornos salen en pistas distintas, ya colocadas en la mezcla.

### Retocar
- **Un verso**: oírlo, otra toma, otra melodía o cambiar su letra. Los que se repiten se cambian a la vez.
- **Todo**: «más lenta», «con piano», «sin coros», estrofas rapeadas, más o menos autotune, otra altura. Más lenta, otra voz u otra altura conservan la melodía.
- **Nota a nota**, en el piano roll. Lo cambiado a mano manda.
- Lo que ya no coincide con la melodía queda marcado como pendiente y se canta solo eso.
- **Tu propia música**: borra la instrumental e importa la tuya; no vuelve sola. La voz se pone midiendo lo que suena. Si tu base está muy fuerte, SURGE la baja para que la voz quepa por encima, y el
  máster da el volumen final.
- **Tu propia voz**: lo que grabes en la pista de la voz se respeta al volver a cantar la canción. Suena entre versos; encima de uno, se queda callado en su pista.

## Límites
Ver `KNOWN_ISSUES.md`, puntos 155 a 160.

## Para quien programe
- `services/beat/beat.h` y `services/song/song.h` son lo único que usan las ventanas (`ui/beat/`, `ui/song/`) y el asistente. Son funciones puras: ni interfaz ni hilos.
- `beat::BeatRequest` y `song::Song` guardan todo lo decidido; el proyecto lleva la receta (`Project::beat`, `Project::song`, formato 6) y de ella sale cualquier cambio.
- `SongInfo::media` apunta qué audios ha cantado el programa. Lo demás que haya en esas pistas es de la persona y no se borra ni se calla sin decirlo (`PlaceResult::tell`).
- Las mezclas para medir (`song::musicMix`, `song::songMix`) se montan en el hilo de la interfaz, porque pueden llevar complementos VST3; medirlas va en un hilo de trabajo.
- `song::landSung` coloca lo cantado aunque la canción haya cambiado mientras cantaba: lo que ya no case se queda pendiente.
- Herramientas de consola: `surge_beat` y `surge_song letra.txt "estilo" carpeta`.
- Cambiar una tabla de género cambia todas las canciones de ese género: `surge_tests beat_` y `surge_tests cancion_`.
