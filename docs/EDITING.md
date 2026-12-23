# Editar e importar (1.10)

## Importar
Suelta en la ventana lo que tengas, o usa Importar (Ctrl+I): audios, una carpeta entera, un ZIP, MIDI, letras o un proyecto `.surge`.

| Formato | Cómo se abre |
|---|---|
| WAV, AIFF, FLAC, MP3 | Directamente |
| MID | Pistas de instrumento (en un proyecto vacío, también su tempo y su compás) |
| ZIP | Se mira dentro sin descomprimirlo todo; solo salen los archivos que importas |
| M4A, AAC, OGG, OPUS, WMA, MP4, MOV, MKV, WEBM | En Windows, con Media Foundation. Si no puede, con las herramientas de "Audio desde enlaces" (se instalan desde el mismo aviso). En la web los abre el navegador |

- **Un solo archivo** entra directo, en la pista y el sitio donde lo sueltas. Después se mide su tempo y su tonalidad. Si es lo primero de la
  canción, la canción coge su tempo (con un botón para deshacerlo). Ese tempo y ese tono los pone el programa: si después pides una base para tu voz, manda lo que se oye en
  ella. Si la canción ya va a otro, un aviso ofrece **ajustar el audio** o
  **poner la canción a su tempo**. Si el ritmo no se oye claro, lo dice y pregunta.
- **Varios archivos** abren la ventana **Importar**: lista con casilla, escucha, forma de onda, nombre de pista, tempo, tonalidad y tipo de
  pista, y cuatro decisiones: una pista por archivo o uno detrás de otro, desde el principio o desde el cursor, qué tempo manda y si lo
  melódico se lleva a la tonalidad de la canción. Todo se deshace con un Ctrl+Z.
- **Nombres**: de `01_MiCancion_Voz_140bpm.wav` y sus hermanos salen "Voz", "Bajo"..., con su tipo de pista y color. El tempo o la tonalidad
  escritos en el nombre mandan sobre lo medido (`Loop 95 BPM`, `F#m`, `La menor`; un número suelto como en `Beat 140` vale si coincide con
  lo que se oye).
- **Pistas de una misma canción** (duran lo mismo) comparten una sola medida, la más clara, y se mueven todas lo mismo: nunca se desfasan entre
  sí. Los **bucles sueltos** se ajustan cada uno con la suya.
- Los originales no se tocan. Lo que sale de un ZIP o de una conversión se guarda en `Audio/Importados` del proyecto (o en
  `Proyectos/Grabaciones/Importados` si aún no está guardado).
- Si un archivo cambia en el disco y se vuelve a importar, se lee otra vez.

Código: `services/import/import_plan` (qué hay, nombres), `import_place` (dónde y cómo queda), `convert_media` (Media Foundation),
`services/util/zip_reader` + `inflate` (propios), `ui/import/import_panel` (ventana y avisos).

### Conversión de frecuencia
Todo audio que no está a la frecuencia del proyecto se convierte con un filtro sinc de Kaiser propio (`dsp/util/resampler`). Medido con el
decodificador real, de 44,1 a 48 kHz: nivel plano (0,00 dB hasta 20 kHz), tonos falsos por debajo de −119 dB y sin retraso. El conversor
anterior (lineal) perdía 1,5 dB a 10 kHz, 3,4 dB a 15 kHz y 5 dB a 18 kHz, y añadía tonos falsos de hasta −12 dB. **Las canciones hechas con
versiones anteriores a partir de archivos de 44,1 kHz sonarán algo más abiertas al abrirlas**: ahora se oye lo que hay en el archivo.

## Clips
| Gesto | Qué hace |
|---|---|
| Arrastrar | Mover (también a otra pista). Con Alt en marcha, sin ajustar a la rejilla |
| Alt + arrastrar | Copiar |
| Arrastrar un borde | Recortar |
| Alt + borde, o el botón de estirar de la barra | Estirar: cambia la duración sin cortar y sin cambiar el tono |
| Tirar de la esquina superior derecha | Repetir el clip; se repite por compases, aunque el audio dure un poco más o menos |
| Ctrl + Alt + arrastrar | Mover el audio por dentro del clip |
| Esc durante el gesto | Dejarlo como estaba |

El Inspector y el clic derecho tienen además velocidad, tono, al revés, ajustar al tempo, normalizar, repetir y unir varios clips en uno.
En los clips MIDI, lo mismo se aplica a sus notas.

- **Velocidad y tono** (`dsp/stretch`): de 25 % a 400 % y ±24 semitonos, por separado. Tres modos: *Ritmo* (conserva los golpes), *Voz* (conserva
  el timbre al cambiar el tono) y *Cinta* (velocidad y tono van juntos). El audio nuevo se calcula en segundo plano y mientras se sigue oyendo el
  anterior; el original nunca cambia y se puede volver a él. Una canción de 3 minutos en estéreo tarda entre 2 y 4 s (CPU de 4 núcleos).
- **Ajustar al tempo**: mide el tempo (de las lecturas posibles se queda con las que tienen los golpes en su rejilla de semicorcheas) y el primer tiempo fuerte, estira el clip al tempo de la canción (contando el doble y la mitad como el mismo
  ritmo) y coloca ese primer tiempo en su compás.
- **Unir** crea un solo audio por pista con huecos, fundidos y ganancias incluidos (`Audio/Unidos`).

## Tempo de la canción
Clic derecho en el tempo de la barra superior: qué pasa al cambiarlo (mover los clips y estirar los audios que ya iban al tempo, que es lo normal; moverlos **y estirar
todo el audio**; o cambiar solo la cuadrícula), marcarlo con golpes y coger el tempo del clip elegido. De los audios que no se sabe si iban al tempo, un aviso ofrece «Estirar los audios», en el mismo
paso de deshacer. Si se pasa al doble o a la mitad, o el tempo lo había puesto el programa al oír un solo audio, se entiende que se está corrigiendo la medida: no se estira nada (si es el único audio, su primer golpe vuelve a caer en un compás), y un botón
lo hace si era lo que se quería (`edit::correctsTempo`).

## Partes
Doble clic en la banda "Partes" marca una parte (intro, verso, estribillo...). Se arrastran, se copian con Ctrl y se duplican **con todas sus pistas** (en una canción desde la letra, cada frase cantada o grabada se va entera con su
parte, aunque empiece antes del compás: `edit::beforeTimeEdit` y `edit::afterTimeEdit`);
el menú permite insertar compases, borrar y cerrar el hueco, repetir en bucle, seleccionar sus clips y cambiar el nombre.

## Comandos
`clip.stretch`, `clip.pitch`, `clip.reverse`, `clip.fit_tempo`, `clip.adopt_tempo`, `clip.repeat`, `clip.normalize`, `clip.consolidate`,
`section.create`, `section.duplicate`, `time.insert`, `time.delete`, `project.set_tempo`.

## Comprobado
- Pruebas automáticas: estirar y afinar (duración exacta, nivel, tono en centésimas, golpes), rejilla y repetición, insertar y borrar tiempo, unir,
  tempo y tonalidad con señales de tempo conocido, conversión de frecuencia, ZIP (758 archivos dañados a propósito sin un solo fallo de
  memoria), nombres, orden y colocación.
- En la aplicación (Linux): carpeta de seis pistas, ZIP, bucles a 90, 95 y 128 BPM llevados a 140, M4A, MIDI, archivos dañados, y todos los gestos
  de la tabla con su cancelación y su deshacer.

## Sin comprobar
- Windows real: Media Foundation compila y enlaza, pero no se ha ejecutado. Safari y iPhone reales.
- La escucha: las medidas son de señal; el resultado al oído hay que juzgarlo con canciones reales.
- Con un audio sin batería o de tempo variable, la medida del tempo puede no ser clara: entonces no se cambia nada solo.

## Límites
- No se siguen cambios de tempo dentro de una misma canción.
- Al añadir el primer efecto a una pista que mezcla clips mono y estéreo, los mono suben 3 dB (ver KNOWN_ISSUES).
