# Cambios

## 1.18.0-alpha.2 – 25-12-2026 (instalador de prueba)
- Al cantar con el ritmo de la persona, los acentos de las palabras caen en su sitio más a menudo.
- La IA de música ya no cambia de tono al cuadrar el tempo: si la diferencia es pequeña, lo cuadra el programa estirando, y solo vuelve a leer la partitura cuando es grande.

## 1.18.0-alpha.1 – 25-12-2026 (instalador de prueba)
La voz entrenada canta con el ritmo de su dueño y suena menos a robot.

### La voz
- **Copia su ritmo.** Al entrenar una voz con canciones, SURGE mira dónde mete esa persona cada sílaba en el compás, cuándo entra, dónde se apoya, si hace tresillos y dónde respira. Cuando le pasas una letra, la
  escribe con ese ritmo. En la ventana de la canción, la fila «Ritmo» deja elegir «El suyo» o «El del estilo». De sus frases se guarda solo el ritmo: ni notas ni palabras.
- **Las voces ya entrenadas lo pueden aprender** sin entrenarlas otra vez, con «Que copie también su ritmo», si siguen ahí los archivos con los que se entrenaron.
- **«Mis audios ya son la voz sola, sin instrumental».** Una casilla nueva al entrenar, para todos los audios o para uno. Con ella no se separa nada: tarda menos y la voz entra tal cual. Si se oye música debajo, avisa
  y no se entrena con ella. De una voz sola también se saca el ritmo.
- **«Que suene más natural (IA)».** Cuando la voz entrenada ha cantado, la IA de música la repasa: misma melodía, misma letra y misma voz, y se entiende mejor. Se guarda la de antes para comparar, y el verso que no
  queda bien se deja como estaba. Hace falta la IA de música instalada; sin tarjeta NVIDIA tarda varios minutos.
- **La voz sale de las canciones más limpia.** Se rellenan los agujeros que quedaban en los agudos al quitar la música, y para entrenar se eligen las frases que menos han sufrido.

### La IA que hace instrumentales
- **Sale al tempo que pides.** A los tres pasos mira a qué tempo va y, si no es el tuyo, vuelve a leer su partitura a la otra velocidad y empieza de nuevo.
- **El primer compás cae en su sitio.** En una de cada diez, la rejilla del programa quedaba corrida casi un tiempo.

## 1.17.0-alpha.2 – 24-12-2026 (instalador de prueba)
La IA compone, y lleva melodía.

- **La IA compone de verdad.** En la alpha.1, las canciones enteras que inventaba salían casi sin melodía: batería, bajo y acordes quietos. La red toca lo que lee en su partitura, y esa partitura no la escribía ella.
  Ahora sí: compone la canción entera (la melodía, los acordes, el gancho) y después la toca. En las pruebas, la melodía es suya y va en su tono. El tempo sale clavado o se cuadra después; si se va
  demasiado, esa versión no vale.
- **Es una pieza más que se baja: 3,7 GB.** Si ya tenías la IA instalada, «Bajarla» está al lado de «Quién la hace». Mientras no la tengas, la IA hace su versión de la de SURGE, con su melodía.
- **SURGE escucha si llevan melodía.** Una sin nada encima puede ir perfecta de tempo y de tono, y antes salía con 95 puntos. Ahora no vale.
- **Si la IA no saca una buena, no te quita la que tienes.** Con tarjeta lo intenta otra vez sola, a partir de la melodía de SURGE. Si tampoco sale, te lo dice, sigue sonando la de SURGE y eliges.
- Un bucle que compone ella es la vuelta de en medio de tres: enlaza sin que se note dónde.

## 1.17.0-alpha.1 – 24-12-2026 (instalador de prueba)
Las instrumentales las inventa la IA.

### IA de música
- **La IA inventa la instrumental.** Hasta ahora volvía a tocar lo que componía SURGE. Ahora SURGE solo le da la forma (el tempo, el tono, los acordes y dónde entra cada parte), y la melodía, el bajo, los
  instrumentos y el sonido los pone ella. Es lo que más suena a producción.
- **Lo eliges arriba, en «Quién la hace»**: «La IA», «SURGE + IA» (SURGE compone las notas y la IA las toca, como antes) o «SURGE» (al momento y con cada nota a mano). Con una tarjeta NVIDIA viene puesta la IA.
- **Va clavada.** Sin esa forma, la red se iba del tempo y del tono que le pedías. Con ella, en los nueve estilos probados (trap, reguetón, R&B, drill, boom bap, afrobeat, house, balada y corrido) el tempo salió a
  menos de 0,05 BPM del pedido. Después SURGE la escucha y la cuadra, para que empiece en el uno y puedas cantar encima.
- Primero suena la de SURGE, al momento; en cuanto la IA acaba, sale en la misma tarjeta para compararlas en el mismo punto de la canción.
- Si aún no está instalada, te lo ofrece una vez, sin quitarte el teclado; guarda lo que has pedido y lo hace al terminar de instalarse.
- **En una canción con letra, la IA también toca la música**, con las notas de SURGE, que son las de la melodía de la voz. En la ventana de la canción tienes «La música, tocada por la IA».
- **«Sube un tono» sube también la de la IA.** Es la misma, más arriba o más abajo. Antes se callaba y volvían los instrumentos de SURGE. De menor a mayor no puede ir: entonces la vuelve a tocar.
- **No te pisa.** Si cuando acaba estás grabando, o has cambiado notas mientras la tocaba, no cambia la música: te avisa y la pones tú. Y si le pides otra cosa mientras trabaja («más oscura»), deja la que hacía
  y se pone con la nueva.
- **La tarjeta, de una en una.** Si pides que cante la voz mientras la IA toca, la IA se aparta y sigue después. Antes las dos se ponían a la vez y podían quedarse sin memoria.
- «Que suene de verdad» toca la que tienes, con lo que hayas retocado; al lado, «Que invente otra» hace una nueva.
- Al asistente: «que la IA me invente un trap», «que la invente la IA», «vuelve a la de la IA», «vuelve a la de SURGE». Y si las hace la IA, «hazme un trap» también se la pide.
- «Crear» varias veces seguidas ya no se queda parado cuando hay seis ideas esperando a la IA: las nuevas van por delante.
- Un bucle muy corto (2 compases a más de 192) ya no da error con la IA.
- Al cerrar SURGE con la IA trabajando, pregunta antes.
- Sin tarjeta, la red grande pide 1 GB de memoria en vez de 7, y la normal, menos todavía, sin perder calidad.
- Las peticiones a la red van ahora en frases, como las que oyó al aprender, y no en una lista de palabras.

### La voz
- **Una voz entrenada canta canciones enteras, y ahora se ve.** Al acabar de entrenarla, el primer botón es «Que cante una canción»: abre «Canción desde la letra» con esa voz ya elegida. En la biblioteca, cada
  voz tiene «Que cante» y «Convertir».

## 1.16.0-alpha.1 – 24-12-2026 (instalador de prueba)
Canta como la persona.

### La voz
- **SURGE aprende cómo canta la persona de la voz.** Al entrenarla mira en sus frases el vibrato, cómo pasa de una nota a otra, cómo coge las notas y las suelta, lo afinada que va, la fuerza de cada sílaba, a
  qué velocidad canta o rapea y por dónde se mueve su voz. Lo guarda con ella y te lo cuenta en palabras. Son medidas: no guarda ninguna melodía suya.
- **Al hacerle una canción, la canta a su manera.** La melodía se escribe donde esa persona canta cómoda y a su velocidad, y cada nota larga, cada paso y cada final copian los suyos. Medido con cinco cantantes
  y canciones que no se habían usado: en trap mejora siempre, y con voces con vibrato su tono se queda a menos de la mitad de distancia del de verdad. En pop y balada, si canta recto, casi no se nota.
- Se elige en «Cómo canta», «Manera»: la suya o la del estilo. También con palabras: «a su manera», «sin su manera de cantar». Si eliges tú el autotune, manda lo que elijas, aunque en sus canciones ya se oyera uno.
- Los dobles y los coros cogen y sueltan las notas como la voz principal: van juntos, no cada uno por su lado.
- **Las voces que ya tenías también pueden aprenderlo**, sin entrenarlas otra vez ni tener los audios: abre su entrenamiento y pulsa «Que cante a su manera», o «Mirar cómo canta» en la canción.
- Una canción ya hecha conserva su melodía, y un verso que retoques se canta como los demás. Para que la cante entera con lo que la voz sabe ahora, «Cantarla a su manera».
- Al pasar una canción a otra voz, lo cantado sigue cantado y lo rapeado, rapeado: solo cambia de altura.
- Si pides empezar otra vez un entrenamiento y cambias de idea antes de que entrene, puedes volver al que estaba a medias.
- Arreglado: al cambiar de voz mientras se miraban unos enlaces pegados, podían acabar en la otra voz.
- Arreglado: «Las mismas notas, cantadas otra vez» volvía a poner los coros cuya pista habías borrado.

## 1.15.0-alpha.1 – 24-12-2026 (instalador de prueba)
La voz entrenada, mucho más limpia.

### La voz
- **Saca la voz de las canciones mucho más limpia.** Antes quitaba la música, pero dejaba dentro la reverb, los ecos, los dobles y los coros, y la voz entrenada los aprendía. Ahora se queda solo con la voz principal.
  Medido con canciones de voz conocida, el error baja casi a la mitad y no se pierden agudos. Son 1,8 GB que se bajan una vez, gratis; si prefieres no bajarlos, sigue la de siempre.
- Si ya tenías una voz terminada, al darle a «Añadir audio y mejorarla» se vuelve a limpiar con lo nuevo y se entrena otra vez. La de antes se guarda.
- **En un ordenador rápido la voz da más vueltas**, hasta dos veces y media las de antes, porque ahí son minutos. Para solo cuando deja de mejorar y se queda con la mejor, así que no se estropea por entrenar de más.
- **En canciones ya no se tiran las voces pequeñas.** Al decir «todas son suyas», las que no cabían en la lista se daban por otra persona: en una prueba se perdían tres cuartas partes de la voz.
- Un podcast con una música floja de fondo ya no se trata como canciones, con las voces de todos marcadas.
- De una canción con el máster muy fuerte se aprovecha mucha más voz: lo recortado suele ser el bombo.
- **Una voz a medias, o ya terminada, que se hizo con la limpieza de antes lo dice**, y eliges: acabarla como estaba o empezar otra vez con la nueva.
- «Prefiero empezar otra vez» ya no se olvida si pausas, cierras el programa o sale una pregunta por medio. Al seguir volvía la voz que habías descartado.
- **Quien quitas se queda quitado.** Lo que contestas sobre quién canta se recuerda por el sitio de la canción, aunque se limpie otra vez o añadas más. Antes podía volver a entrar una colaboración sin avisar.
- Una voz sola, sin música, pero con reverb o dobles también pasa por la limpieza nueva.
- Si la tarjeta se queda un momento sin memoria, se vuelve a ella en cuanto hay sitio. Con el procesador, si iba para más vueltas, lo dice y se pueden terminar luego con la tarjeta.
- El motor de voz se arregla solo si su Python se ha roto. «Instalar» y «Reparar» fallaban siempre.
- Si otro programa (el antivirus, OneDrive) tiene cogido un archivo del entrenamiento, se insiste y, si no hay forma, se dice. Antes podía empezar de cero o dejar fuera una canción sin avisar.
- Con «Rápida» ya no se para a preguntar cuando sobra voz, y si la tarjeta gráfica falla a mitad dice qué hacer.
- «Separar pistas» usa el separador nuevo para «Voz y acompañamiento», si ya lo tienes puesto.

### IA de música
- Al cambiar entre «SURGE» e «IA» la canción sigue en el mismo punto. Saltaba un poco, y más cuanto más avanzada iba.

## 1.14.1-alpha.1 – 24-12-2026 (instalador de prueba)
Entrenar una voz, sin sustos.

- **Un entrenamiento a medias no se tira nunca sin preguntar.** Si una canción no bajó la primera vez, o añadías otra, o subías la calidad, al darle a «Seguir entrenando» podía borrarse todo lo hecho y empezar de
  cero. Ahora sigue donde estaba y lo dice: lo nuevo entra después, con «Añadir audio y mejorarla». Si prefieres empezar otra vez con todo, hay una casilla. Vale también para los que dejaste a medias con la 1.14.0.
- **El motor de tu NVIDIA se pone solo**: se pausa el entrenamiento, se instala y sigue sin que tengas que volver. Antes se quedaba esperando un clic.
- **Si se para por un error, avisa** aunque estés en otra ventana, y el icono parpadea. Antes no se enteraba nadie.
- **Los enlaces que faltan no se olvidan**: si no se pueden bajar ahora, pregunta si poner las herramientas o seguir sin ellos. Los vídeos marcados de una lista cuentan sin tener que darle a «Añadir».
- **Actualizar la herramienta de descarga desde «Entrenar»**, cuando YouTube cambia y los vídeos dejan de bajar.
- Al añadir canciones a una voz ya entrenada, sus voces nuevas vienen marcadas: solo quitas las que no sean de esa persona. Y se puede volver atrás desde esa pregunta para cambiar los audios.
- «Seguir sin quitar la música» se recuerda, y lo que cambias con el entrenamiento en pausa se guarda al cerrar o al pasar a otra voz.
- Al acabar o preguntar, Voice Lab ya no se abre delante de lo que estés escribiendo.

## 1.14.0-alpha.1 – 24-12-2026 (desarrollo hacia la 2.0)
Tus instrumentales, con sonido de producción.

### IA de música («Que suene de verdad»)
- **La IA toca lo que compone SURGE.** En «Crear una instrumental», cada idea tiene el botón «Que suene de verdad»: una red neuronal la vuelve a tocar en tu PC, con el mismo tempo, los mismos acordes
  y las mismas partes. Hace dos versiones (o las que digas), las escucha y te enseña primero la que mejor sigue la base.
- **Compáralas sin trampas**: «SURGE», «IA 1», «IA 2»... cambian en el mismo punto de la canción, al mismo volumen y con el mismo máster.
- **Sigues mandando tú.** Al usarla entra en su pista y las de SURGE se quedan debajo, calladas, con sus notas. Puedes volver a ellas, pedir otra versión, que toque otra vez solo el estribillo, o cada familia
  (batería, bajo y música) en su pista. Si después cambias la instrumental, suenan las notas nuevas y te avisa de que la versión de la IA es de antes.
- **Fiel, equilibrada o libre**: cuánto se aleja de la base.
- **Se instala aparte de las voces**, solo si lo pides, desde «Ventanas > IA de música»: dice qué tarjeta tienes y si va a ir bien, cuánto se baja y con qué licencia. No sube nada a internet. Con una tarjeta
  NVIDIA de 6 GB o más va suelta; sin ella funciona, pero tarda minutos.
- El asistente lo entiende: «que suene de verdad», «tócala con la IA, más libre», «vuelve a la de SURGE».
- **El final se apaga solo**, como el de una canción, y si alguien canta encima la música de la IA también le hace sitio a la voz.
- Si publicas la canción, hay que decir que lleva IA. La ventana lo recuerda.

### Instrumentales
- **«Una balada solo a piano» es solo a piano.** También «trap solo con guitarra y 808», «a guitarra y voz», «puras guitarras» o «una balada acústica»: los que pidas y ninguno más, con un solo pianista que
  lleva los bajos con la izquierda. Antes salía la banda entera.
- **Y sobre la que ya tienes**: «hazla solo a piano», «versión acústica» o «quita todo menos el piano y el bajo» la dejan así, con la misma melodía y los mismos acordes.
- «Que empiece solo con piano» y «solo piano y luego entra la batería» lo hacen en la intro.

### El asistente
- **Contar no es pedir**: «he grabado la voz y suena apagada» ya no empieza a grabar encima.
- «Quiero repetir del 0:45 al 1:05» pregunta si es para grabarlo otra vez o para oírlo en bucle.
- «Déjame la mezcla de cero» limpia la mezcla en vez de ofrecer una canción nueva, y «mézclala, pero deja la voz como está» te dice que eso todavía no se puede en lugar de tocarla.
- «Sube la voz en el estribillo y ponle reverb»: avisa de que la reverb va en toda la canción. «El lado derecho» ya no se confunde con los derechos de autor.
- «Que suene solo la melodía» y «deja solo la batería y el bajo» son para oírlas así; no escriben otra instrumental.

### Proyectos
- **Un ZIP con varias canciones se abre entero**: cada una va a su carpeta en «Mis proyectos» y se abre la primera. Antes solo se podía con una.

### Instalar los motores en Windows
- **Ya no hace falta instalar Python**: si en tu PC no hay uno que sirva, SURGE trae el suyo (15 MB, el oficial) a su carpeta, sin tocar Windows. Vale para las voces, la IA de música y los enlaces.
- **Arreglado: en Windows, los audios de enlaces se quedaban parados al 100 %**. La canción bajaba entera y no pasaba de ahí; a los cuatro minutos decía «La web tarda demasiado en contestar». No era la web: un hilo que esperaba leyendo dejaba bloqueado al que tenía que abrirla.
- **Arreglado: en Windows no se podía guardar una voz con «ñ» o tildes en la ruta** (en su nombre o en el de tu usuario de Windows): entrenaba entera y fallaba al final.
- **Cada NVIDIA entrena con la precisión que mejor le va**: en las RTX 20 usaba una que la tarjeta solo imita, mucho más lenta; en las GTX 16, la que no da resultados rotos.
- **Dice lo que está haciendo de verdad**: con la canción ya bajada pone «Abriendo el audio», y no que la web no contesta.
- **El botón de instalar, donde hace falta**: en «Entrenar» y en «Convertir», si falta el motor de voz el botón grande es «Instalar el motor de voz», y al acabar vuelves a donde estabas. Antes solo ponía que faltaba.
- **Si tienes una NVIDIA que sirva, se elige sola**: venía marcado el procesador, que tarda horas en lo que la tarjeta hace en minutos.
- **Dice que las canciones normales valen**: la música se quita sola al entrenar, y ahora lo pone donde se añaden los audios.
- **Cerrar SURGE mientras bajan los vídeos ya no pierde lo rellenado**: el nombre, el permiso, los audios bajados y los enlaces que faltaban siguen ahí al volver.
- **Avisa antes de bajar gigas** si a tu Windows le faltan las librerías de Visual C++ de Microsoft, con el botón para ponerlas.
- **El entrenamiento va fuera de «Documentos»**: esa carpeta suele estar en OneDrive, que subía gigas a la nube y podía cortarlo. Los que ya tenías siguen saliendo en la lista. La voz terminada sí se guarda en Documentos.
- **Si vas con el procesador teniendo una NVIDIA, te lo dice donde se ve**, con el botón para poner su motor. Se pausa, se instala y sigue donde estaba.
- **La barra de la instalación se mueve de verdad** («Bajando 1.230 de 2.300 MB»), y si se corta, el motor que ya tenías sigue funcionando.
- **Avisa si tu NVIDIA no se puede usar por tener el controlador antiguo**. Antes pasaba al procesador sin decir nada.
- **Guardar insiste** si el antivirus u OneDrive tienen el archivo cogido un momento.

### Entrenar con canciones
- **Quita la música también cuando es casi todo batería.** En trap y reggaetón creía que aquello era ruido y no música: no la separaba, y la voz se entrenaba con el ritmo dentro. Ahora reconoce el pulso.
- **Ya no tira la voz buena.** Con canciones normales (música fuerte, reverb, dobles) dejaba fuera dos tercios de la voz, y la mitad de las canciones no daba nada. Ahora se aprovecha casi todo y va primero lo más limpio.
- **Pregunta una sola vez, y al final.** Una misma persona sale en varios grupos (más aguda, más grave, en otra canción): vienen todos marcados y solo quitas las colaboraciones. Antes la pregunta podía repetirse sin fin.
- **Lo que hay que preguntar, al principio**, contigo delante. Si te necesita después, sale un aviso con un botón que lleva allí, y el icono de SURGE parpadea en la barra de tareas.
- **Se puede cambiar de idea**: volver a elegir la voz, o quitar la música si dijiste que no.
- **En un PC con buena tarjeta la voz aprende lo mismo que en los demás**: antes daba menos pasos cuanta más memoria tenía.
- **Los enlaces que no bajaron siguen en la lista** y se vuelven a intentar al darle a seguir.
- **Avisa si conviertes una canción con música** en vez de la voz sola: así sale mal.

### Voces
- **El permiso de otra persona se puede pegar**: el mensaje o el correo donde te lo da, sin buscar un archivo; una captura o un PDF siguen valiendo. Sigue pidiendo su nombre y confirmar que es cierto, una sola vez por voz.
- **Suelta una voz entrenada (.pth) en cualquier parte de la ventana** y se guarda en «Mis voces» con su índice.

## 1.13.0-alpha.1 – 23-12-2026 (desarrollo hacia la 2.0)
SURGE en el teléfono, con una pantalla hecha para el dedo.

### Al venir de la versión 1.0
- **Todas las canciones siguen ahí**, también las que se guardaron en otra carpeta desde «Nuevo proyecto»: «Mis proyectos» enseña las de cualquier carpeta del navegador y dice en cuál está cada una, y sus
  audios no se ofrecen para borrar.
- **Una pestaña que se quedó abierta con la versión anterior se recarga sola** al volver a ella. Y quien entra justo mientras se cambian los archivos no se queda con el programa viejo.
- «Acerca de» tiene un botón con las licencias, y el programa de Windows lleva bien puesta su versión.

### En el teléfono y en la tableta (versión web)
- **Una pantalla hecha para el dedo**: una cosa a la vez, con una barra abajo (Pistas, Mezcla, Asistente, Crear y Más), botones grandes para oír y grabar, y cada herramienta a pantalla completa con
  su ✕. De pie y tumbado, sin que la tapen la muesca ni la barra del teléfono.
- **Nada se mueve sin querer**: deslizar recorre la canción, con inercia, y con dos dedos se acerca. Un toque elige; para mover un clip se mantiene pulsado, y el elegido saca sus asas para acortarlo.
- **Todo a la vista**: lo que eliges enseña sus botones (dividir, duplicar, copiar, afinar, borrar...), mantener pulsado abre las opciones, y los menús salen desde abajo con filas altas.
- **Mezclador en lista**, con volúmenes a todo lo ancho que van más finos si alejas el dedo. En el piano roll caben tres veces más notas, y hay teclado y batería para tocar con varios dedos.
- **Escribir**: el teclado no tapa el cuadro y encima lleva «Pegar», «Elegir todo», «Copiar todo» y «Listo». Hay un botón «Pegar» para la letra, y cada verso se cambia con su lápiz.
- **Mándala por WhatsApp, en MP3**: al sacar la canción o el proyecto sale la hoja de compartir del teléfono. Si no la tiene, se descarga.
- **Ponla en la pantalla de inicio** y se abre como una app. Lo explica una sola vez, al guardar una canción: en Safari, lo guardado se borra si pasas una semana sin entrar.
- **Sonido**: se recupera después de una llamada o de cambiar de app, la pantalla no se apaga mientras suena o graba, y al iPhone se le pide que suene aunque esté en silencio. La voz se graba tal cual; quitar
  el ruido y el eco al grabar es una opción.
- **Grabando no se pierde nada sin decirlo**: si se corta el micrófono (unos auriculares que se desconectan, una llamada), la toma se cierra, queda en su pista y te dice en qué segundo fue. Y si a una grabación
  le falta un trozo porque ya no quedaba sitio en el navegador, lo dice al abrir la canción.
- **La copia automática se hace a los pocos segundos de cada cambio**, por si el teléfono cierra la página. Las ideas de instrumental que tengas a medias también vuelven.
- **Deshacer, en cada herramienta** (piano roll, SURGE TUNE, efectos...). Y tumbado, los botones de oír, grabar y parar están siempre a la vista.
- «Navegador» enseña todas tus grabaciones y lo que has importado, con la canción de la que es cada uno.
- En una tableta, el programa de siempre con botones del tamaño de un dedo. En el ordenador no cambia nada.
- Con un teclado de verdad, Intro envía también lo segundo que le escribes al asistente. En el navegador de un ordenador, el cuadro se queda listo para seguir escribiendo.

### En el ordenador
- **El buscador (Ctrl+K) no deja escapar ni una letra**: antes, después de un Intro, lo que se escribía podía cortar o silenciar clips. Con Intro y sin valor se usa el de por defecto. También se abre mientras
  escribes en otro cuadro, y «abrir» o «ver» delante del nombre encuentra cualquier ventana.
- **Cambiar el tempo ya no descuadra los bucles**: se estiran solos. De los audios que no se sabe, un aviso ofrece «Estirar los audios».
- **El tempo de un beat importado sale bien también en trap y drill**: con los platos en 3-3-2 leía dos tercios (142 como 94) y a veces lo daba por seguro. Medido con 39 beats hechos con el programa, de 13
  estilos: antes fallaba en 6 y ahora en ninguno, salvo contarlo a la mitad o al doble. Con una voz sola sigue sin inventárselo: lo pregunta.
- **Corregir un tempo mal medido no toca el audio**: si el programa oyó 70 y tu beat va a 140, escribe 140 y suena igual que antes. Si lo que querías era otra velocidad, hay un botón.
- **Escribir, dar a Intro y seguir escribiendo** ya no corta ni silencia pistas, tampoco en el buscador del navegador de archivos.
- **La letra a medias no se aplica sola**: si la copia automática coincidía con que estabas cambiando la letra entera, o cerrabas el panel, la canción se rehacía con media frase. Ahora solo entra con
  «Aplicar», y si el programa se cierra, lo que llevabas escrito sigue ahí.
- **Escribiendo, nada te quita el sitio**: F5, F7 y F9 esperan, y al cerrar el buscador con Escape sigues en el mismo cuadro y en la misma letra.
- **El buscador entiende el valor escrito detrás**: «tema claro», «añadir efecto delay». Y «guardar como» guarda la canción con otro nombre.
- **Cambiar la tonalidad ofrece llevar la música**: «Pasar la música a La menor», y también el autotune. Con un audio importado, «Que el audio pase a Si menor».
- Escape en «Cambios sin guardar» es Cancelar.
- **Menú «Archivo»** con Nuevo, Abrir, Guardar, Importar y Exportar, y botones para la Playlist (F5), el piano roll (F7) y el mezclador (F9).
- **Escape cierra las ventanas sueltas**, y ya no borra la letra que estabas escribiendo.
- **Al acabar la canción, la reproducción para sola** cuando se apaga lo último, menos grabando o en bucle.
- En el piano roll, arrastrar en el carril de velocidad cambia todas las notas por las que pasas, y los nombres de la batería se leen con cualquier tema.
- El menú Ventanas trae delante la ventana que estaba tapada, en vez de cerrarla.
- Al importar, el tipo de pista se saca con palabras enteras: «Mi voz balada» es la voz principal y «Bajo la luna» no es un bajo.
- Textos y botones enteros en el Inspector y en Mastering, también al 150 %. Si las pestañas no caben, se quedan con su icono y su nombre sale al pasar por encima.

### Instrumentales
- **Cambia solo lo que pides**: «cámbiame solo la batería, la quiero más agresiva» cambia la batería y nada más. Lo demás sigue nota a nota, también lo que retocaste a mano, y te lo dice.
- **Otro tono sin volver a hacerla**: «pásala a la menor» mueve las mismas notas. Se quedan tus retoques, tus volúmenes y la automatización. Lo que hayas grabado encima no se toca, y hay un botón para moverlo
  también.
- **Quién suena en cada parte**: «sin batería en los versos», «el estribillo sin bajo», «solo piano en la intro». Al crearla, al cambiarla y en las canciones desde la letra.
- **Una base a la medida de tu voz**: busca en qué golpes se apoya, se llame como se llame el archivo, y dura lo que la voz, con una entrada corta y un final. Si no lo oye claro, lo dice y la mueves con «Una
  semicorchea antes» y «Una semicorchea después».
- **«Que dure lo que mi voz»**: acorta la base, o repite lo que falta, hasta donde llega la voz.
- Las partes que pones con el menú (Pre-estribillo, Drop, Instrumental...) cuentan también para la instrumental y conservan su nombre.
- Al cambiar un instrumento cambia el nombre de su pista, si se lo había puesto el programa. Después de «cambia la guitarra por un piano», «baja el piano» la encuentra.
- «Súbela dos semitonos» ya no cambia los efectos de las transiciones ni los golpes de batería.
- **«Con batería otra vez»** devuelve lo que se había callado en una parte, y nada más. Y «solo la batería, más agresiva» cambia la batería.
- **«Cambia todo menos la batería»**, «más alegre, menos el bajo»: lo que nombras se queda nota a nota y cambia lo demás. Antes le quitaba la batería.
- «Otra parecida» no cambia los nombres de tus partes.

### Canciones desde la letra, cantadas por ti
- **Tu voz va con la canción**: si cambias el tempo, lo que has grabado se estira con ella sin cambiar de tono. Si quitas o añades una estrofa, o vuelves a la forma de la letra, cada frase se va con su verso.
- **No se borra nada**: si quitas una parte (con el asistente, en la regla o en la letra), lo que cantabas ahí se queda callado en la pista «Versos quitados», con todas sus tomas. Si la vuelves a poner, vuelve
  con su melodía y con tu voz.
- **Otro tono sin volver a componerla**: se mueven las mismas notas, también las que pusiste a mano, y tu voz si quieres. Las partes que hayas repetido o movido se quedan donde están.
- Mover una parte y devolverla a su sitio ya no corta el final de la frase de al lado. Si dos frases se montan, te lo dice.
- Al volver a la forma de la letra se conserva cada estribillo que cantaste, y no una copia del primero. Lo que dices en la intro o al final se queda ahí.
- **Te dice qué versos hay que volver a grabar** y los marca en la lista, y la nota más alta que enseña es la que se canta de verdad. Si un cambio saca de tono lo grabado, pregunta antes: «Subir también mi voz», «La grabo otra vez» o «Dejarla como está».
- «Más triste», «más alegre» y parecidos ya no mueven el tempo ni los acordes de lo que ya has cantado.
- Al repetir, mover o quitar una parte, tu frase se va entera con ella, aunque empiece un poco antes del compás.
- **La melodía de guía**: al grabar o traer tu voz, un botón para callarla. Si sigue sonando encima, lo dicen «Escuchar la canción» y Exportar, con su arreglo.
- **Voz de mujer o de hombre** con un botón, y te dice si llegas a las notas. La más alta y la más grave se pueden oír.
- **Los coros, para que los cantes tú**: su melodía va en una pista aparte, callada. El autotune se pone en la pista de tu voz.
- Si has movido muchas líneas de sitio, un aviso y no veinte iguales.

### SURGE PRODUCER
- Lo que te pregunta sobre la canción se contesta en la conversación, con botones o escribiéndolo, y la tarjeta dice que falta contestar. Si antes de contestar preguntas «¿se va a perder lo que he grabado?»,
  te responde y la pregunta sigue ahí.
- **Sigue el hilo**: «pero más alegre», «ahora está muy dura», «y la voz también», «que vuelva a sonar», «no, esa no».
- **«¿Y si la lío?», «me da miedo que se borre»**: te dice qué pasa y no toca nada. Y «que caiga el beat en el segundo 30», «sube todo un tono, pero la voz no», «que en el estribillo haya más voces».
- **Lo que es una queja ya no lo hace al revés**: «la voz satura» pregunta si se rompe en la grabación, y la repara o la baja; antes le ponía más saturación. «Que la voz suene lejos» la aleja.
- «Quédate con la segunda toma», «mueve la voz medio segundo adelante», «que el beat se aparte cuando canto», «quiero sonar como Travis» (el estilo: su voz no se copia).
- **«Deshaz» dice qué ha deshecho**, y el botón «Deshacer» de la conversación no se lleva lo que hayas hecho tú después.
- «Escuchar la canción» lleva una sola barra de principio a fin.
- **Un estilo basta para pedir una instrumental**: «trap oscuro a 140 con campanas», «R&B sensual», «balada con piano a 70», desde la pantalla de inicio o con una canción abierta (entonces pregunta si la
  cambia o hace otra).
- **Entiende mucho mejor cómo se habla en la calle**, en España y en América: jerga, faltas, frases a medias y conversaciones. Contesta a «¿qué has cambiado?», «no entiendo» o «¿eso qué es?», y a sus propias
  preguntas escritas como salga («el segundo», «el que quieras»).
- **Dobles y coros solo en una parte**: «dóblame la voz en el estribillo». Y recién hechos, «más bajitos».
- **Graba solo un trozo**: «quiero repetir del 0:45 al 1:05». Empieza un poco antes y para solo.
- «Deshaz todo lo que has hecho», «déjame la mezcla de cero», «ponla a 98» (que suene de verdad a 98), «abre Verano triste», «¿dónde está la carpeta?».
- **Si no te entiende, te enseña lo más parecido que sabe hacer**, con botones que dicen qué va a pasar. Con una palabra que no conoce, propone lo que ha entendido y debajo otras cosas que podías querer decir.
- **«Mézclala, con la voz bien delante»**: primero mezcla, después sube la voz sobre lo que haya quedado y al final masteriza. Antes la subía desde donde estaba, y la mezcla no se notaba.
- «No, el último estribillo» o «no, en el puente» deshacen lo de antes y lo hacen en la otra parte.
- «Adelanta la voz una semicorchea», «retrásala 1/8», «medio tiempo antes».
- «Que no tenga intro», «sin final»: en una canción cantada se puede seguir cambiando después.
- «Quita la guía» o «el sinte ese que suena a la vez que mi voz» callan la melodía de guía, y no tu voz.
- «Llámala Vuelve», «¿se ha guardado?», «déjalo, que va muy lento».

### Exportar
- **La versión web también saca la canción en MP3**, a 320, a 192 y en V0. Y el asistente, cuando se le pide.
- **Pistas por separado para mezclarlas fuera**: salen sin el máster, y juntas suenan como tu mezcla. Con una casilla se pasan también por él.
- En todas partes, la ventana dice antes cuánto va a ocupar y para qué sirve cada formato. Y si cambias la canción después de exportarla, ya no enseña el «Verificado» de antes: te avisa.
- **El archivo acaba cuando se apaga lo último que suena**: ya no sobran diez segundos de silencio al final.
- Si al comprimirla en MP3 los picos se pasan del tope, la escribe otra vez un poco más baja, para que no suene rota.
- Los MP3 que importas entran con toda su calidad: antes se redondeaban a 16 bits y, si iban muy fuertes, se recortaban sus picos.

### Voz
- El autotune puesto a mano entra en el tono de la canción, y no siempre en La menor. Si no se sabe cuál es, corrige al semitono más cercano.
- Quitar silencios y respiraciones funciona también en una toma que ya has partido.
- El tono en el que cantas se reconoce mejor: ya no confunde La mayor con Mi mayor, que solo se distinguen en una nota.

## 1.12.0-alpha.1 – 23-12-2026 (desarrollo hacia la 2.0, no publicada)
El asistente entiende como una persona, escucha la canción y arregla lo que falla con un botón.

### SURGE PRODUCER
- **Pídeselo como te salga**: con faltas, sin tildes, dictado o con palabras pegadas. «Sube un poco la voz y ponle eco a los coros», «hazme un trap triste con guitarra», «otra toma del segundo verso»,
  «quita los primeros diez segundos». Todo en tu ordenador, sin internet.
- **Es una conversación**: «un poco más», «te has pasado», «lo mismo en los coros», «no, mejor baja el beat», «deshaz». Lo que no entiende lo pregunta con botones, y lo dudoso lo confirma antes.
- **Escuchar la canción**: la oye entera y te dice qué está bien y qué no, en qué segundo (se pulsa y se oye) y por qué importa. Si la voz se entiende, si se rompe, si el estribillo levanta, si hay ruido,
  si el autotune va en otro tono, si en un móvil se pierde algo o no se oye el 808, si le falta masterizar. También mide cuál es la pista que más suena.
- **Cada cosa se arregla con su botón, y «Arreglar todo» las arregla de una vez**: después la vuelve a escuchar y cuenta qué ha cambiado («la voz se entiende mejor: de 25 a 53 sobre 100»). Todo se deshace.
  También hablando: «arréglalo porfa», «arregla lo primero», «todo menos lo de masterizar».
- Mientras trabaja se para con cualquier manera de decirlo, y lo que toques tú en ese rato tiene su propio paso de deshacer.
- La ventana es nueva: cada propuesta es una tarjeta con lo que va a hacer, cómo va y su «Deshacer». Se abre también desde el inicio, y en estrecho cabe entera.
- También cambia el aspecto: «pon el tema oscuro», «las luces al ritmo de la música», «haz la letra más grande».
- Los acordes se pueden dictar con comas: «haz una progresión de Am, F, C y G».
- Órdenes nuevas, también en el buscador (Ctrl+K): limpiar lo grabado (ruido, clics, golpes rotos), poner el autotune en el tono de la canción, quitar o ajustar un efecto, dar brillo o cuerpo, apartar una
  pista de otra, subir o callar una parte, y cómo empieza y acaba la canción.

### Canciones cantadas
- **Sobre una base tuya muy fuerte, la voz ya no queda enterrada**: si no hay volumen que llegue, baja la música (y lo dice), y los dobles y coros siguen a su distancia de la voz.
- **«Sin coros» los calla del todo**, también si después cambias la letra o la cantas con la pista de la voz borrada. Al irse un eco ya no se lleva el «(dímelo)» del verso de al lado.
- **Lo que grabas tú en la pista de la voz no se borra** al volver a cantar la canción entera: suena si cae entre versos y queda callado, sin perderse, si lo tapa uno.
- Si borras la instrumental para cantar sobre otra música, no vuelve al cambiar la letra. Los dobles que borraste tampoco vuelven por repetir un verso.
- **Quitar la intro, repetir el estribillo o mover una parte ya no corta la primera sílaba** de la frase que entra antes de su compás: cada frase se va entera con su parte. Y si después cambias la canción o pides otra
  toma de un verso que ya no está, lo pregunta en vez de cantarlo encima de otro.
- Meter o quitar compases ya no hace que versos cantados salgan como pendientes. En canciones de antes, probar otra voz en un verso no da la canción entera por cantada con ella.
- La letra pegada con acordes en español («LAm  FA») se los salta. «Arreglar» un verso largo con «(x2)» repite las dos mitades.
- Lo que estás escribiendo en un verso o en «La letra entera» entra al guardar, y al cerrar pregunta.

### Mezcla automática e instrumentales
- **La mezcla automática ya no estropea lo que sonaba bien**: la instrumental y las voces cantadas de SURGE se mueven enteras, sin deshacer su equilibrio, y con una voz delante se asegura de que se entienda. Lo que ya
  estaba bien se queda igual, y lo dice. Tarda bastante menos.
- **Una base para tu voz va a su tempo y en su tono**: la escucha antes de hacerla. Si no está claro a qué tempo cantas, te lo pregunta con botones en vez de hacerla a 120. También en «Crear una instrumental».
- **«Súbela a 150» ya no cambia el orden de las partes**, y lo que tengas grabado encima va con la canción, sin cambiar de tono.
- **Si quitas, repites o mueves una parte, los cambios que pidas después van sobre lo que hay**: «cambia solo la batería» ya no vuelve con el verso que habías quitado.
- **Tus volúmenes, silencios y efectos se quedan** al pedir cambios de la instrumental. La pista que borras no vuelve si no la pides.
- «Sin piano, con guitarra» o «cambia el piano por una guitarra»: la guitarra toca lo mismo que tocaba el piano, y lo demás ni se mueve. «Un 808 más gordo» le da más cuerpo al que hay.
- «Reguetón perreo», «trap drill» o «trapsoul» son un solo estilo, y ya no avisa de que has pedido dos.
- Al importar un beat con varias tomas de voz, el tono y el tempo los pone el beat.

### Grabar
- La lista de tomas ya no enseña trozos de un instante como si fueran tomas.
- «Volver a intentarlo» de una toma que no cupo dice lo que dura, y no la mete en otra canción.

### Guardar, recuperar y exportar
- **Dos audios que se llaman igual ya no acaban en el mismo archivo** al guardar después de quitar el USB del que venían.
- **Si al guardar no se puede escribir un audio, la canción sigue «sin guardar»** y al salir pregunta. «Guardar como» en otra carpeta se lo lleva todo, y si falla no le cambia el nombre a la de antes.
- Un proyecto hecho con una versión más nueva del programa ya no se trata como dañado, ni se cambia por una copia vieja.
- Si el disco de la canción no está conectado al recuperarla, lo dice y espera. La toma que quedó a medias en él no se olvida.
- Al exportar pistas sueltas o un clip, avisa de los audios que faltan en lo que se exporta, y solo de esos.
- Las notas copiadas a una canción de otra frecuencia (44,1 y 48 kHz) caen en su compás.
- Con una pregunta delante, o escribiéndole al asistente cuando abre otra ventana, las teclas ya no tocan la canción de detrás. La copia interna de recuperación no sale en Recientes.
- Exportar justo después de cambiar una afinación o una limpieza espera a que esté hecha.
- **Si lo exportado se pasa del tope, lo dice claro: sonará roto.** Y el asistente ofrece arreglarlo y sacarlo otra vez. También avisa si has cambiado la mezcla después de masterizarla y ya no sale a su volumen.

### También
- **Las instrumentales con sub limpio (reggaetón romántico, trap melódico, R&B) se oyen también en un móvil**: el bajo lleva armónicos, con los mismos graves y el mismo volumen.
- Lo que limpias o afinas suena en cuanto está calculado, aunque cierres antes de que acabe o cortes el clip mientras tanto.
- La mezcla automática no pisa lo que cambies en una pista mientras mide: la deja como está y lo dice.
- Los avisos que salen con la ventana minimizada siguen ahí al volver. Cerrar desde la barra de tareas enseña la pregunta.
- «Quitar silencios», «Bajar respiraciones» y las demás no dejan un paso de deshacer si no había nada que hacer.
- Si limpiar, afinar o estirar un audio no se puede calcular, el aviso lleva «Volver a intentarlo».
- El autotune, sin la tonalidad puesta, corrige al semitono más cercano en vez de llevar la voz a La menor.
- Un golpe suelto en la voz («p», un clic) ya no impide que la música se aparte mientras se canta.
- En «Voz inteligente», cambiar dos opciones seguidas propone la cadena de las dos.

### Versión web
- **Publicar una versión nueva ya no rompe las páginas abiertas**: siguen con la suya hasta que se recargan.
- Si no hay memoria para un trabajo largo, falla ese trabajo y lo dice: el estudio sigue. Y se puede volver a pedir.
- Un trabajo que espera ya no hace cola detrás de una exportación, y se puede cancelar. Exportar con la pestaña escondida no corta la música.

## 1.11.0-alpha.1 – 22-12-2026 (desarrollo hacia la 2.0, no publicada)
Instrumentales a petición, canciones cantadas desde tu letra con una voz entrenada, y una versión web que ya no pierde trabajo.

### Crear una instrumental
- **Di cómo la quieres y la hace**: «trap oscuro a 140 con guitarra», «reggaetón romántico», «house alegre con piano de un minuto». Trece géneros (trap, reggaetón, perreo, dembow, drill, boom bap,
  R&B, afrobeat, corrido, house, pop, lo-fi y balada), ambiente, sonidos, duración, tempo y tono, escritos o con botones.
- **Cada instrumento sale en su propia pista**, con sus notas, sus efectos y la canción dividida en partes. Todo se edita como lo que hagas a mano.
- **Varias ideas para elegir**: se oyen antes de usar ninguna, y de una que guste se piden otras parecidas.
- **Se cambia hablando**: «más oscura», «sin batería», «con 808», «a 100 BPM». Solo cambia lo que toca, y se deshace en un paso.
- Sonidos nuevos hechos por el programa: 808, kit moderno, teclas, cuerdas pulsadas, vientos, campanas, cuerdas, percusión y transiciones. **Ni muestras ni melodías de nadie.**
- Sale ya mezclada, a −14 LUFS y sin pasar de −1 dBTP.

### Canción desde la letra
- **Pega tu letra, di el estilo y la canción se hace entera**: música, melodía con los acentos de las palabras en su sitio, y estrofas y estribillo reconocidos.
- **La canta una voz entrenada por ti** (o la melodía sola, para cantarla tú). Solo voces tuyas o con el permiso por escrito guardado. Cada voz, coro, doble y adorno va en su pista.
- **Verso a verso**: oír uno, otra toma, otra melodía o cambiar la letra de una línea. Lo demás no se mueve, y lo que quede por cantar se ve marcado.
- «Más lenta», otra voz u otra altura conservan la misma melodía. También se puede tocar nota a nota en el piano roll.
- La voz guía y sus herramientas (148 MB) se bajan la primera vez, solo si lo pides. Todo se hace en tu ordenador.
- Al publicar una canción así hay que indicar que lleva una voz hecha con IA.

### Versión web
- **Lo guardado está guardado de verdad**: «Guardado en este navegador» sale cuando el navegador lo confirma, no antes. Si no queda sitio lo dice y ofrece descargar el proyecto o hacer sitio.
- **Recuperar**: si la página se cierra o se queda sin memoria, al volver ofrece lo que quedó sin guardar. **También la toma que estuvieras grabando**, en su pista y en su sitio.
- **Exportar canciones largas**: una hora de audio, sin colgarse, con su barra y su «Cancelar». Las pistas sueltas bajan juntas en un ZIP.
- **Mis proyectos**: lo que ocupa cada uno, borrarlos sin llevarse el audio de otra canción, y descargar un proyecto entero con sus audios para abrirlo en otro sitio.
- **Arrastrar** archivos, carpetas y ZIP a su sitio exacto, y copiar y pegar texto con otros programas.
- **Sigue grabando con la pestaña escondida**. Si falla algo por dentro, lo explica, guarda y deja seguir.
- La grabación empieza sola al dar permiso al micrófono.
- **No se queda clavada**: crear una instrumental, masterizar, mezclar, restaurar, estirar, afinar o analizar una voz van por detrás. La barra avanza, se cancela al momento y se puede seguir
  oyendo música. En el móvil, la pantalla no se apaga mientras trabaja o graba.
- Los ajustes, el tema y las luces se recuerdan. El teclado del móvil, el dictado, las eñes y los emojis entran bien en la letra.

### Grabar y guardar
- **Grabar encima de otra toma**: suena solo la nueva, aunque sea más corta, y las de antes siguen en sus carriles para elegir.
- **Minimizar la ventana, moverla o abrir un cuadro de archivos ya no corta la grabación.** Si el disco se llena, la toma sigue en la memoria y se escribe al guardar o al hacer el ZIP.
- **Si no contestas a «Quedó algo sin guardar», lo vuelve a ofrecer** la próxima vez. Con dos ventanas abiertas, cada una tiene su copia.
- «Guardar como» pide el nombre y la carpeta; si allí no se puede, la canción se queda donde estaba. Si un audio ya no está en su sitio, se guarda otra vez con la canción.
- Copiar clips en una canción y pegarlos en otra se lleva sus audios.
- Al salir con una exportación, un ZIP o una canción a medio cantar, pregunta.

### También
- **El buscador (Ctrl+K) entiende las palabras de siempre**: «borrar», «cortar», «afinar», «reverb», «marcador». Admite decimales con coma y tonos como «si bemol menor».
- La barra espaciadora solo reproduce o para: ya no repite el último botón pulsado. Los botones de arriba no se mueven y el menú se ve en cualquier ancho.
- En el mezclador, «+ Envío» está a la vista. Más contraste en el tema de alto contraste y textos que ya no se cortan.
- Arreglado: Restaurar audio podía meter un golpe muy fuerte en una voz limpia.
- Arreglado: en Windows, una grabación o exportación en WAV de más de 2 GB se estropeaba.
- Exportar espera a que terminen de cargarse los audios, y si falta alguno lo dice por su nombre.
- Un proyecto dañado se abre desde su última copia de seguridad, sin tocar el archivo estropeado.
- Un audio cortado (una descarga a medias) entra con lo que hay y dice cuánto le falta.
- Si el ordenador va tan cargado que se pierde un trozo de grabación, lo demás sigue en su sitio y te avisa.
- Al cerrar o cambiar de canción mientras grabas, lo grabado entra antes en la canción.
- Arreglado: al exportar varias veces seguidas, la segunda podía empezar con el final de la reverberación de la primera.
- Arreglado: el medidor de sonoridad seguía contando la canción anterior al abrir otra.

## 1.10.0-alpha.1 – 22-12-2026 (desarrollo hacia la 2.0, no publicada)
Voces que no suenan a robot, entrenar una voz con un solo botón, audio desde enlaces, importar y editar mucho mejor, y diseño nuevo.

### Voces
- **Sin sonido metálico.** Los modelos RVC dejaban una rejilla de tonos fijos cada 100 Hz (el zumbido "de robot"), también con modelos hechos en otros programas.
  La voz convertida se ondula ahora un pelo antes de generarla y se deshace después: la rejilla desaparece y el timbre no cambia. No hay que volver a entrenar nada.
- **Más humana**: menos aleatoriedad en la síntesis, las eses y las respiraciones salen de tu propia toma, cada sílaba conserva su fuerza, la entonación se
  sigue mejor y el fondo entre frases queda limpio. Cuatro estilos (Natural, Rap, Canto y Clásico, que es el RVC de siempre) y "Probar 8 s de cada estilo".
- **Convertir va por partes**: la barra avanza de verdad, se cancela al momento y gasta menos memoria con tomas largas. El resultado es idéntico al de una sola vez.
- Convertir otra vez parte siempre de tu toma original, nunca de una voz ya convertida.
- **Tono automático**: compara el registro de tu toma con el de la voz del modelo y propone las octavas o semitonos que hacen falta.
- **Mis voces**: biblioteca con su registro, de quién es cada voz, el permiso guardado y un botón para oírla. Acepta `.surgevoice` y `.pth`.

### Entrenar una voz
- **Ventana nueva con un solo botón**: nombre, de quién es la voz, de dónde sale el audio (enlaces, archivos o clips) y calidad (Rápida, Buena o La mejor). El programa
  separa la voz de la música, quita el ruido y el eco, descarta lo que no es esa persona, elige las mejores frases, entrena y se para solo cuando ya no mejora.
- Dice **cuánto va a tardar** en tu ordenador (lo mide antes) y lo va corrigiendo. Se puede pausar, apagar el ordenador y seguir otro día.
- **Pregunta cuando hace falta**: si hay varias personas, si falta voz o si tiene que descargar el separador.
- Antes de empezar hay que decir de quién es la voz. Si no es tuya, se adjunta el permiso por escrito y se guarda junto a la voz.
- **Mejorar una voz ya hecha**: con más audio o más calidad se vuelve a entrenar, y la versión de antes no se borra (carpeta «anteriores»). Si el audio nuevo no aporta nada, la voz se queda como está y te dice por qué.
- El modelo que se queda es el mejor de todo el entrenamiento, no el último, y se puede oír cómo va sin esperar a que acabe.

### Audio desde enlaces
- **Pega uno o varios enlaces** y elige WAV o MP3, y si quieres la voz sola, la música sola o la voz sin ruido. Cada uno se escucha antes de usarlo en la canción o para entrenar.
- Con varios ya bajados, un botón los manda **todos a entrenar una voz** y otro los lleva a la canción.
- Solo para vídeos tuyos o con permiso de su dueño: hay que decirlo antes de bajar y queda apuntado con el archivo. Las herramientas se instalan aparte, la primera vez.

### Importar
- **Suelta lo que sea**: audios, carpetas, ZIP, MIDI, letras o vídeos. Con varios archivos sale una ventana con nombre, tipo, tempo y tonalidad de cada uno, y se colocan de una vez.
- La canción coge el tempo de lo primero que importas; lo demás se ajusta si quieres, y lo melódico se puede llevar a la tonalidad de la canción.
- Se abren también AIFF y, en Windows, M4A, OGG, WMA y vídeos.

### Edición
- **Estirar** un clip con Alt + borde sin cambiar el tono, **cambiar el tono** sin cambiar la duración, ponerlo **al revés**, **ajustarlo al tempo**, **repetirlo** tirando de
  su esquina, **mover el audio por dentro**, normalizar y **unir** varios clips. Todo se cancela con Esc y se deshace.
- **Cambiar el tempo** puede estirar también los audios. Se marca con golpes o se coge de un clip.
- **Partes** (intro, verso, estribillo...): se mueven, se copian y se duplican con todas sus pistas; insertar y borrar compases.
- **Buscador de comandos** (Ctrl+K): escribe lo que quieres hacer, con o sin tildes.
- **Exportar a 44,1 kHz** aunque la canción vaya a 48.

### Sonido
- **Conversor de frecuencia nuevo.** Todas las versiones anteriores apagaban un poco los agudos de los archivos de 44,1 kHz (−3,4 dB a 15 kHz) y añadían tonos falsos muy débiles pero
  medibles. Ahora el resultado es plano hasta 20 kHz y limpio. Las canciones ya hechas sonarán algo más abiertas al abrirlas.
- **Oír antes de usar**: se puede saltar a cualquier punto del audio, y al parar o cambiar no hay chasquidos.

### Diseño
- **Luces RGB** en toda la interfaz: borde del panel en el que trabajas, tira bajo la barra superior, faders, perillas, medidores, cursor de reproducción y pantalla de inicio. Cinco modos: apagadas, suaves (vecinas del acento), espectro (todos los colores), **con la música** y un color fijo, con intensidad regulable.
- **Con la música** las luces siguen el sonido de verdad: la tira de la barra superior es el espectro real de la salida (48 bandas de 40 Hz a 16 kHz, graves en el centro) y el golpe es la subida real de los graves. Si no suena nada, no se mueve.
- **Cada clic responde**: el control se hunde, sale una onda de luz desde el punto exacto y unas chispas. También al pulsar clips y notas, al abrir ventanas y menús, y al usar el teclado. Tres niveles: nada, discreto y completo.
- **Apariencia y luces** (menú principal, clic en el logotipo, `view.appearance` o `view.lights apagadas|suaves|espectro|musica|color`): los seis temas en miniatura, acento, modo de luz, intensidad, respuesta al clic, movimiento, contraste y tamaño.
- **Cuidado con la vista**: la luz nunca da más de tres destellos por segundo (lo comprueba una prueba con la peor música posible). "Reducir movimiento y destellos" deja las luces quietas; si el sistema ya lo pide, sale activado. El tema de alto contraste usa contornos sólidos en lugar de luces.
- **Pantalla de inicio**: "Continuar" enseña el arreglo real del último proyecto (pistas, clips, duración y tempo).
- **SURGE PRODUCER** como conversación, con ejemplos que se pulsan.
- **Mezclador y clips** con más volumen: faders con tapa, medidores con degradado por nivel, clips con cabecera y formas de onda más claras. Los tiradores de los fundidos ya no tapan el nombre del clip y se cogen justo donde se ven.
- Las ventanas de herramientas se abren centradas en la zona de trabajo y no una encima de otra; los desplegables recortan los textos largos con puntos suspensivos.
- **Recuerda la pantalla como la dejas**: qué ventanas tenías abiertas y dónde. Antes, al volver a abrir el programa, el mezclador podía quedar flotando y la Playlist escondida.
- Con el buscador se abre cualquier ventana también desde la pantalla de inicio, y al crear o abrir un proyecto la Playlist queda delante.
- **Arreglado: abrir una canción desde los recientes podía cerrar el programa** o desordenar la lista. Pasaba también en la 1.0.
- En reposo no gasta: sin música ni ratón la luz se para y la app vuelve a cuatro fotogramas por segundo. Mientras hay un trabajo largo en marcha también dibuja menos, para dejarle el ordenador.

## 1.9.0-alpha.1 – 22-12-2026 (desarrollo hacia la 2.0, no publicada)
Optimización medida, instalador final y aviso de versiones nuevas.
- **Medidas de rendimiento** con `surge_bench` (audio sintético): carga del motor bloque a bloque con búfer 256 y 1024 en tres proyectos (16 pistas, 48 pistas con saturaciones 4x, audio + instrumentos), coste de cada efecto, velocidad de exportación, guardar/abrir un proyecto de 48 pistas, forma de onda, sonoridad y alinear. Resultados en `docs/PERFORMANCE.md`. Para Windows, `surge_bench.exe` va en un zip aparte (`...-Medidas-x64.zip`), no en el instalador.
- **Saturación con sobremuestreo más rápida**: los filtros de media banda solo calculan los coeficientes que no son cero y aprovechan la simetría. 2x: −41 % de CPU; 4x: −27 %. El sonido es el mismo (diferencia máxima 3,7·10⁻⁶, −108 dB).
- **Aviso de versiones nuevas** (menú principal > Actualizaciones): desactivado por defecto. Si lo activas, una vez al día consulta un archivo pequeño en legendcourt.com (sin enviar datos tuyos) y te avisa; nunca descarga ni instala nada solo. "Comprobar ahora" e "Incluir versiones de prueba". Solo en Windows. Ver `docs/UPDATES.md`.
- **Instalador**: de 64 bits; al actualizar una versión anterior (desde la 1.0) quita los archivos del programa viejo antes de copiar los nuevos, dice qué versión va a actualizar y conserva siempre proyectos, ajustes, modelos de voz y motor de Voice Lab; la desinstalación lo dice antes de empezar. Tamaño y página en "Aplicaciones instaladas".
- Los proyectos recientes ya no muestran el autoguardado de recuperación.
- Captura: `docs/screenshots/actualizaciones-menu.png`.

## 1.8.0-alpha.2 – 22-12-2026 (desarrollo hacia la 2.0, no publicada)
Pantalla de inicio, playlist y mezclador 2.0 (resto de la fase 1.4).
- **Pantalla de inicio**: tarjeta "Continuar con ..." para el último proyecto, cuatro **plantillas** (Voz sobre un beat, Beat desde cero, Mezclar stems, Podcast o locución) con pistas, cadena vocal, buses de reverb/delay y envíos ya preparados, y recientes con "hace cuánto" y "Quitar de la lista" (clic derecho; no borra nada).
- Las plantillas también con el comando `project.template voz|beat|stems|podcast` y en SURGE PRODUCER ("empieza un proyecto de podcast"). "Beat desde cero" abre Composición, que pone cada parte en la pista de la plantilla.
- **Playlist**: la barra de desplazamiento horizontal es ahora una vista general de toda la canción (clips de cada pista, marcadores, bucle y cabezal). Se arrastra igual; clic fuera del recuadro = saltar ahí.
- **Mezclador 2.0**: sonoridad en directo del master según BS.1770 (momentánea, corto plazo e integrada desde "Reiniciar"), true peak con sobremuestreo 4x (el mismo filtro que la exportación y el limitador), pico de muestra máximo, barra con objetivo de plataforma (Spotify/YouTube −14, Apple −16, club −9, TV −23) y aviso si se pasa. Cada canal muestra su tipo y su pico máximo (clic = reiniciar).

## 1.8.0-alpha.1 – 22-12-2026 (desarrollo hacia la 2.0, no publicada)
Edición inteligente: silencios, respiraciones, golpes y dobles alineados.
- **Edición inteligente** (menú Ventanas o `view.smartedit`): trabaja con los clips de audio seleccionados, o con todos los de la pista seleccionada. "Analizar" dibuja el clip con los silencios en oscuro, las respiraciones en azul y los golpes como líneas.
- **Quitar silencios**: umbral automático (ruido de fondo + 10 dB) o fijo, silencio mínimo (los más cortos se quedan) y márgenes antes y después para no cortar consonantes ni colas. El clip se parte en trozos con fundidos de 5 ms. Comando `edit.strip_silence [dB]`.
- **Respiraciones**: las busca el detector de Voz inteligente y cada una pasa a ser un trozo de clip bajado los dB que digas (o quitado), con fundidos de 10 ms. Comando `edit.breaths -12` o `edit.breaths quitar`.
- **Golpes (transitorios)**: dividir en cada golpe (3 ms antes, para no cortar el ataque), dividir y cuantizar a la rejilla elegida con fuerza ajustable (sin que un golpe tape a otro si la rejilla es más gruesa) y recortar el principio hasta el primer golpe. Comandos `edit.split_transients [cuantizar]` y `edit.trim_start`.
- **Alinear dobles**: compara el doble con la pista guía cada 10 ms y lo mueve en el tiempo para que sus sílabas caigan con las de la guía, sin cambiar el tono. Crea un audio nuevo en `Audio/Alineados`; el original sigue en el disco y Ctrl+Z vuelve a él. Comando `edit.align Voz`.
- SURGE PRODUCER: "quita los silencios de la voz", "baja las respiraciones 8 dB", "divide el beat por golpes y cuantízalo", "alinea los coros con la voz principal". Herramientas nuevas para el modelo local: `edit_strip_silence`, `edit_breaths`, `edit_split_transients` y `edit_align`. Si un plan pide dos cosas que van en segundo plano (alinear y respiraciones), la segunda espera a la primera.

## 1.7.0-alpha.1 – 22-12-2026 (desarrollo hacia la 2.0, no publicada)
Composición: acordes, bajo, batería y melodía por reglas, y una batería sintetizada.
- **SURGE Drums**, instrumento nuevo (menú Archivo > Nueva pista de instrumento, piano roll o `track.create_drums`): batería sintetizada con el mapa General MIDI: bombo (36), caja (38), palmas (39), aro (37), charles cerrado, pedal y abierto (42, 44, 46), seis toms (41 a 50), crash, splash, china, ride y su campana, y cencerro. 13 controles: afinación, duración y pegada del bombo, tono y bordonera de la caja, duraciones de charles, toms y platos, saturación, volumen y sensibilidad a la velocidad. El charles cerrado corta al abierto. Cada golpe suena entero aunque la nota sea corta. No usa muestras.
- El piano roll muestra el nombre de cada pieza ("Bombo", "Caja", "Charles cerrado"...) en las pistas de SURGE Drums.
- MIDI: al importar, el canal 10 (percusión) va a una pista de SURGE Drums; al exportar, las pistas de SURGE Drums salen por el canal 10.
- **Composición** (menú Ventanas o `view.compose`): elige tonalidad y progresión (seis preajustes o escrita: `I V vi IV`, `i VI III VII`, `ii7 V7 Imaj7`, `Am F C G`, `Lam Fa Do Sol`, `C/E`, `F#m7`...), compases por acorde y repeticiones. Crea en el compás del cursor, cada una en su pista con un sonido de partida:
  - **Acordes** (Synth con sonido de pad): sostenidos, blancas, negras, corcheas, arpegio o tresillo 3+3+2. Las voces se mueven lo menos posible de un acorde al siguiente.
  - **Bajo** (Synth con sonido de bajo): fundamental, corcheas, octavas o tresillo.
  - **Batería** (SURGE Drums): reggaeton (dembow), trap (con redobles de charles que cambian con la variación), boom bap, pop, house o rock. Redobles cada 4 compases, swing, humanizar y botón para poner el tempo típico del estilo.
  - **Melodía** (Synth con sonido lead): frases de 4 compases que repiten el motivo, notas del acorde en los tiempos fuertes, de la escala entre medias, sin saltos de más de una octava y acabando en la tónica. Cantidad de notas, registro y "Otra melodía".
  - "Crear las partes marcadas" las pone todas a la vez; "Sustituir lo último generado" cambia las notas del último clip en vez de añadir otro. Cada acción se deshace con un Ctrl+Z.
- Comandos: `compose.chords`, `compose.bass`, `compose.drums`, `compose.melody` y `compose.all`.
- SURGE PRODUCER entiende "haz una batería de reggaeton", "crea acordes I V vi IV", "ponle una melodía tranquila", "compón una canción de trap"... El modelo local tiene cuatro herramientas nuevas (`compose_chords`, `compose_bass`, `compose_drums`, `compose_melody`) y `track_create_instrument` admite `drums`.
- Son reglas de armonía y ritmo, no un modelo entrenado: todo sale editable en el piano roll.

## 1.6.0-alpha.1 – 21-12-2026 (desarrollo hacia la 2.0, no publicada)
Producer AI: SURGE PRODUCER puede usar un modelo de lenguaje que tengas en tu propio ordenador.
- **Motor** en la ventana SURGE PRODUCER: "Reglas" (como hasta ahora, por defecto) o "Modelo local en este ordenador": un servidor de modelos tuyo (Ollama, llama.cpp server, LM Studio...) con la API compatible con OpenAI. Escribe la dirección (por ejemplo `http://127.0.0.1:11434`), pulsa **Probar** y elige el modelo.
- **Solo se conecta a tu ordenador** (127.0.0.1, localhost o [::1]); cualquier otra dirección se rechaza. Se envía tu frase y el estado del proyecto (nombres de pistas, volúmenes, panorama, tempo), **nunca audio** ni rutas de archivos.
- **Lista cerrada de herramientas**: el modelo solo puede elegir entre 34 acciones con parámetros comprobados (volumen entre −60 y +12 dB, pistas que existen, efectos de la lista...). Lo que no encaja se rechaza y se explica; nada de lo que escriba el modelo se ejecuta como orden del sistema. Con llama.cpp la respuesta se restringe a un esquema con los nombres reales de tus pistas.
- Los planes del modelo **siempre** piden confirmación y se deshacen de una vez. Si el modelo no contesta (servidor apagado, más de 120 s), se hace con las reglas y se dice por qué. Se puede cancelar mientras piensa.
- Herramienta nueva "subir/bajar X dB" relativa al volumen actual.
- Calidad medida con Qwen2.5 en CPU: 3B acierta 5 de 8 peticiones de prueba (y rechaza "borra mis archivos"); 1,5B no es fiable. Detalles en `docs/PRODUCER_AI.md`.
- El proveedor externo por internet sigue **desactivado** (no implementado).

## 1.5.0-alpha.1 – 21-12-2026 (desarrollo hacia la 2.0, no publicada)
Mezcla: bus a bus, sidechain, saturación sin aliasing, preajustes propios y automatización de cualquier parámetro.
- **Bus a bus**: un bus puede salir a otro bus (por ejemplo Voces y Coros a un bus "Grupo vocal") desde el selector de salida de su tira en el Mezclador o con `bus.output Coros > Voces`. Los buses que harían un ciclo salen en gris y el comando lo rechaza. La latencia de todo el camino se compensa. Al borrar un bus, los que salían a él vuelven al master. Comando nuevo `track.output Voces` (o `master`).
- **Sidechain** en el compresor y la puerta: en el editor del efecto, "Sidechain" elige la pista que manda (el bombo baja el bajo, la voz baja la base...). Cuenta su señal tras sus efectos y antes de su fader, así que aunque la silencies sigue mandando. Comando `fx.sidechain Bombo` (o `ninguna`).
- **Saturación con sobremuestreo** (parámetro nuevo "Sobremuestreo": No, 2x, 4x): con 18 dB de saturación el aliasing baja de −18 dB a −39 dB (2x) y −86 dB (4x) en la curva suave. Los efectos nuevos usan 2x. Los proyectos guardados antes se abren sin sobremuestreo para que suenen igual. La saturación tiene ahora una latencia fija de 46 muestras (compensada).
- **Preajustes propios**: botón "Preajustes" en el editor de efecto (guardar con nombre, cargar, borrar) y, en "+ FX", "Cadenas guardadas" y "Guardar esta cadena". Se guardan en este ordenador (carpeta de configuración, `Preajustes`), nunca en el proyecto. Comandos `preset.save_fx`, `preset.load_fx`, `preset.save_chain`, `preset.load_chain`.
- **Automatización de parámetros**: el carril de automatización de una pista ya no es solo el volumen. En el Inspector (o con clic derecho en el carril > Parámetro) eliges **Panorama** o cualquier parámetro continuo de los efectos SURGE de la pista (Umbral del compresor, frecuencia del EQ, Salida de la saturación...). Se dibuja y edita igual que el volumen. Comando `auto.target panorama`.
- Proyectos: formato 5 cuando se usa algo de lo anterior (los proyectos sin estas funciones se siguen guardando en el formato de antes).

## 1.3.0-alpha.1 – 21-12-2026 (desarrollo hacia la 2.0, no publicada)
Grabación profesional: pinchazo automático, varias pistas a la vez y comping por carriles.
- **Pinchazo automático**: marca la región con **Alt + arrastrar en la regla**, con "Usar como región de pinchazo" (clic derecho en un clip), con Grabación > "Región de pinchazo = región de loop" o con `punch.set 5-9` (compases). Al grabar, suena antes un compás de **preroll** (0, 1 o 2, en el menú Grabación) y solo se cambia lo que hay dentro de la región, con un fundido cruzado de 10 ms en cada borde; lo de fuera sigue sonando. Lo que había dentro se conserva como toma anterior. Sin loop, la grabación se para sola al terminar la región. La región se guarda en el proyecto. Comandos `punch.toggle`, `punch.from_loop` y `punch.set`.
- **Varias pistas a la vez**: se pueden armar varias pistas (botón R) y cada una graba su **entrada** (Inspector > Entrada: "Según Ajustes", Entrada 1, 2, 3... o un par estéreo como "Entradas 3-4"; comando `track.input 3`, `track.input 3-4` o `track.input auto`). Se abren todos los canales de la interfaz (hasta 16). Un archivo por pista y un solo paso de deshacer. El medidor de cada pista armada muestra el nivel de su entrada.
- **Carriles de tomas (comping)**: debajo de la pista, un carril por toma (se abren solos al grabar varias vueltas de loop; también desde el Inspector, el clic derecho en una toma o `takes.lanes`). Arrastra sobre un carril para que esa toma suene en ese tramo, o pulsa un trozo para elegirlo. Las uniones llevan un fundido cruzado de 10 ms. Comando `takes.comp 2 1.5-3` (toma 2 de 1,5 s a 3 s).
- Al grabar en loop empezando antes del loop, suena la **última vuelta completa** (antes ganaba la primera porque era más larga).
- Linux (PulseAudio): las interfaces de más de 2 entradas daban los canales mezclados; ahora llega cada entrada tal cual.
- ASIO: no incluido. Necesita el acuerdo de licencia del SDK de Steinberg, que decide el propietario; en Windows se sigue usando WASAPI.

## 1.2.0-alpha.2 – 21-12-2026 (desarrollo hacia la 2.0, no publicada)
Dobles y armonías automáticas: completa la fase 1.2.
- En **Voz inteligente**, sección "Dobles y armonías": doble izquierda y derecha, armonía a la tercera arriba o abajo, a la quinta y octava abajo. Cada voz va a una **pista nueva debajo** de la voz, con los mismos efectos, el volumen más bajo y abierta a los lados. El audio se guarda en WAV (carpeta `Audio/Voces` del proyecto). Se deshace en un paso.
- Las armonías siguen la **tonalidad** de la toma (detectada o elegida): cada nota sube o baja los grados de la escala que tocan (en La menor, la tercera de La es Do y la de Do es Mi). Se conservan el vibrato y la expresión.
- Los dobles son la misma toma con un retardo de 12 a 22 ms que cambia despacio (distinto en cada lado): imitan un segundo intento, no a otra persona cantando.
- Comando `vocal.parts <dobles|tercera|tercera-abajo|quinta|octava-abajo>`. SURGE PRODUCER: "ponle dobles a la voz y una armonía a la tercera".

## 1.2.0-alpha.1 – 21-12-2026 (desarrollo hacia la 2.0, no publicada)
Producción vocal inteligente: analizar una toma de voz y ponerle una cadena ajustada a lo medido.
- **Voz inteligente** (menú Ventanas, `view.vocal`): analiza la pista tal cual se grabó, sin sus efectos: sonoridad, true peak, nivel de la voz, ruido de fondo, dinámica, recortes, eses (cuántas y en qué frecuencia), respiraciones, golpes de aire ("p", "b"), rango, tonalidad, desafinación y balance por bandas. Cada problema trae un consejo y botones con sus tiempos que llevan el cursor allí.
- **Cadena por estilo** (Urbano, Pop, R&B, Rap, Podcast): afinación automática opcional en la tonalidad detectada, puerta suave si hay ruido, EQ de limpieza (corte de graves por debajo de tu nota más grave), compresor, de-esser en la frecuencia de tus eses y EQ de presencia y aire. Antes de ponerla se **comprueba sobre tu toma**: los umbrales se miden en lo que llega a cada efecto y la ganancia de salida se ajusta para que la voz salga igual de fuerte; se muestra el antes/después (sonoridad, dinámica, eses, true peak).
- "Poner la cadena en la pista" sustituye los efectos SURGE (los plugins VST3 se quedan) y se deshace en un paso; casilla A/B para escucharla sin la cadena.
- Comandos `vocal.analyze` y `vocal.chain <urbano|pop|rnb|rap|podcast> [afinar]`. SURGE PRODUCER los entiende: "analiza la voz", "ponle una cadena de voz para reggaeton con afinación".
- Son reglas propias sobre medidas, no un modelo entrenado. Probado con tomas sintéticas; todavía no con voces reales.

## 1.1.0-alpha.1 – 21-12-2026 (desarrollo hacia la 2.0, no publicada)
Primera versión de desarrollo de la 2.0: estabilidad, diagnóstico, Voice Lab preparado para GPU NVIDIA y temas.
- **Deshacer con un campo de texto activo**: Ctrl+Z sigue deshaciendo lo escrito en el campo, y **Ctrl+Alt+Z / Ctrl+Alt+Y** deshacen y rehacen el proyecto siempre, también mientras escribes (por ejemplo en SURGE PRODUCER). Ctrl+S guarda aunque estés escribiendo.
- **Diagnóstico del sistema** (menú principal o `diag.export`): crea `SURGE_WINDOWS_DIAGNOSTICS.txt` en Documentos\SURGE STUDIO AI con el programa, el sistema (Windows 10/11 con su compilación), la pantalla, las tarjetas gráficas, el audio (latencia estimada y, si la has medido, la medida), Voice Lab, los codificadores y 6 autopruebas reales (carpeta con ñ y espacios, WAV, FLAC, MP3, ruta de más de 260 caracteres). Tu nombre de usuario y tu carpeta personal se sustituyen por `<usuario>` y `%USERPROFILE%`.
- Pantalla de inicio: tarjetas gráficas detectadas, CPU y RAM y estado del motor de IA (CPU o GPU).
- **Voice Lab GPU**: detección de la tarjeta (nombre, VRAM, controlador, capacidad CUDA, lote recomendado); dispositivo Automático / CPU / GPU NVIDIA, precisión al entrenar (Automática, FP32, FP16, BF16) y VRAM máxima, para convertir, preparar el dataset, entrenar y separar pistas. Pedir GPU sin GPU da un error claro.
- Entrenamiento con **precisión mixta** y **acumulación de gradiente**. Si la GPU se queda sin memoria, el entrenamiento divide el lote y sigue (como mucho 3 veces, avisando); si no basta, para y el último punto de control queda intacto. Convertir y separar reintentan una vez en CPU, con aviso. Los puntos de control de la 1.0 siguen reanudando.
- Instalación del motor en dos versiones en Windows: CPU o **GPU NVIDIA** (PyTorch 2.16.0 con CUDA 13.2, unos 2,3 GB; GTX 16, RTX 20 o posterior). Si la tarjeta es demasiado antigua para ese motor, se avisa y se usa la CPU.
- **Temas**: SURGE Midnight (nuevo por defecto), Carbon, Violet, Ocean, Studio Light (claro) y Alto contraste; color de acento elegible y control de contraste (menú principal > Apariencia). Se guardan en los ajustes.
- La versión se muestra con su etiqueta de desarrollo (1.1.0-alpha.1) en la app, el .exe y los paquetes.

## 1.0.0 – 21-12-2026
Mastering automático con limitador true peak, exportar MP3, asistente SURGE PRODUCER, mezcla automática e instalador de Windows.
- **Limitador true peak** (efecto nuevo "Limitador true peak"): techo en dBTP medido con el mismo sobremuestreo 4x que el medidor, 2 ms de anticipación (latencia compensada), ganancia de entrada y liberación. Garantiza el techo también entre muestras (el limitador normal solo mira las muestras).
- **Mastering automático** (ventana Mastering, menú Ventanas o comandos `view.master`, `master.auto <streaming|apple|loud|podcast>` y `master.remove`): analiza la mezcla y pone al final del master un EQ (corte de subgraves y, si hace falta, una corrección tonal suave de como mucho 2 dB), un compresor de pegamento 1,5:1 y el limitador true peak, con la ganancia calculada para llegar a la sonoridad del objetivo: Streaming −14 LUFS, Apple Music −16, Fuerte −9, Podcast −16, techo −1 dBTP (ajustable). Tabla antes/después, notas de lo que ha hecho, escucha A/B sin mastering, "Volver a masterizar" y "Quitar mastering". Todo con deshacer. Lo exportado coincide con lo previsto.
- **Exportar MP3**: 320 kb/s CBR, V0 (VBR, ~245 kb/s) o 192 kb/s, con etiqueta del título y la etiqueta LAME (el reproductor quita el silencio del principio y del final: misma duración que el proyecto). Se verifica releyendo el archivo. Usa el codificador LAME 3.100 (LGPL) como biblioteca aparte. Solo en la app de PC.
- El diálogo de exportación indica si el mastering está activo y avisa si "Normalizar" lo cambiaría o si el techo es demasiado alto para MP3.
- **SURGE PRODUCER** (botón de la chispa arriba a la derecha, menú Ventanas o `view.producer`): escribe lo que quieres en español ("produce la canción", "sube la voz 2 dB y ponle reverb", "masteriza para Spotify", "crea una pista de voz llamada Coro", "panea el coro a la izquierda", "exporta en mp3"...). Te enseña el plan con los pasos y no hace nada hasta que pulsas Ejecutar; usa los mismos comandos que Ctrl+K, espera a que termine cada trabajo (mezcla, mastering) antes del siguiente y todo el plan se deshace de una vez. Si algo no se puede, lo dice. Funciona sin internet (intérprete propio, no un modelo de lenguaje). También en la web.
- **Mezcla automática** ("produce la canción", tarjeta "Producir automáticamente" o `producer.auto`): pone la cadena de voz en las voces que no tienen efectos, crea un bus de reverb con envíos desde las voces, abre a los lados los dobles y las armonías si hay varias, y ajusta el volumen de cada pista según su papel midiendo sus LUFS (voz 1 LU por encima del beat); después masteriza. Si una pista no tiene tipo, se deduce de su nombre.
- Comandos nuevos: `track.select`, `track.send_reverb`, `render.run` y `render.export <wav|wav16|wav32|flac|flac16|mp3|mp3v0|mp3192>`.
- **Instalador de Windows** (`SurgeStudioAI-1.0.0-Setup-x64.exe`): en español, por usuario (no pide administrador), accesos directos en Inicio y, si quieres, en el escritorio; desinstalador en "Aplicaciones instaladas" que no borra tus proyectos, grabaciones, modelos ni ajustes. Sigue habiendo versión portable (ZIP). Sin firma digital todavía.
- Icono propio del programa y del instalador; versión y "RICJURAM STUDIOS" en las propiedades del .exe y en la pantalla de inicio.
- Un proyecto con mastering o con un limitador true peak se guarda en el formato 4 (la 0.9 lo rechaza en vez de perder datos).

## 0.9.0 – 21-12-2026
Piano roll, MIDI, instrumentos (sintetizador y sampler) y plugins VST3.
- **Pistas de instrumento**: SURGE Synth (sustractivo, 16 voces: 2 osciladores sierra/cuadrada/triángulo/seno con desafinación, filtro paso bajo resonante con envolvente, envolvente ADSR, volumen y sensibilidad a la velocidad) y **Sampler** (una muestra repartida por el teclado desde su nota raíz, ADSR, afinación, "sonar entera"). Se crean desde el menú Pista, el botón + de la Playlist o los comandos `track.create_synth` y `track.create_sampler`. La muestra del Sampler se carga con un botón o arrastrando un audio sobre la pista.
- **Clips MIDI**: doble clic en el carril de una pista de instrumento crea un clip vacío; se mueven, recortan, dividen, duplican y silencian como los de audio. Las notas suenan igual en la reproducción y en la exportación.
- **Piano roll** (doble clic en un clip MIDI o `view.pianoroll`): dibujar notas en la rejilla (1/4 a 1/32, tresillos o libre), moverlas, alargarlas, borrarlas, seleccionar con recuadro, copiar/cortar/pegar en el cursor, duplicar (Ctrl+D), transponer con las flechas (Mayús = octava), cambiar la velocidad, cuantizar el inicio (Mayús+Q) o inicio y final, escuchar la nota al dibujarla. Todo se puede deshacer.
- **Teclado del ordenador como piano** (Z…M y Q…I, dos octavas, octava ajustable) con el transporte parado o en marcha; con "Grabar notas" lo tocado durante la reproducción se añade al clip.
- **Archivos MIDI**: importar `.mid` (formato 0 y 1; cada canal con notas va a una pista nueva de SURGE Synth) y exportar un clip o todo el proyecto a `.mid`. Comandos `midi.import` y `midi.export`.
- **Plugins VST3 (efectos)**: en el menú "+" de la cadena de efectos aparece "Plugin VST3" con los plugins de las carpetas estándar y de las que se añadan. La búsqueda **no ejecuta el plugin** (lee su `moduleinfo.json` si lo trae); se ejecuta solo al añadirlo, tras un aviso de confianza. Editor genérico con todos sus parámetros (buscador, clic derecho = valor por defecto), estado guardado en el proyecto, deshacer, latencia del plugin compensada y cola incluida al exportar. Si falta un plugin al abrir un proyecto, el audio pasa sin procesar y se avisa.
- **PENDIENTE** en esta versión: la ventana propia de cada plugin, plugins VST3 de instrumento, aislar los plugins en un proceso aparte, entrada MIDI por hardware.
- Un proyecto con pistas de instrumento o plugins se guarda en el formato 3 (la 0.8 lo rechaza en vez de perder datos). Los demás proyectos siguen en el formato 1 o 2.
- Pantalla de inicio: la tarjeta "Separar una canción" ya no dice "pendiente" (funciona desde la 0.8): crea el proyecto, pide la canción e indica cómo separarla. En la web dice "Solo en la app de PC".
- Web: piano roll, instrumentos, teclado e importar/exportar MIDI funcionan también en el navegador; los plugins VST3 son solo de la app de escritorio.

## 0.8.0 – 21-12-2026
Restauración de audio, letras y separación de pistas.
- Nueva ventana **Restaurar audio** (clic derecho en un clip, botón del Inspector, menú Ventanas o `view.restore`): reducir ruido de fondo (cantidad y sensibilidad; perfil automático o del tramo en bucle), quitar clics y chasquidos, quitar zumbido de 50/60 Hz (botón Detectar) y reparar saturación. Informe de lo reparado, A/B con el original y "Quitar restauración". Se puede deshacer.
- El original no se modifica: el audio restaurado se calcula en segundo plano y se guarda en `Audio/Edited` al guardar el proyecto; si falta al abrir, se recalcula. SURGE TUNE afina sobre el audio restaurado.
- Nueva ventana **Letras** (`view.lyrics`): escribir o pegar la letra, importar `.lrc`/`.txt` (también arrastrando el archivo), sincronizar con "Marcar verso" o Intro mientras suena, ajustar o saltar a cada tiempo, exportar `.lrc` y `.txt`. La letra se guarda en el proyecto.
- Nueva ventana **Apuntador** (`view.prompter`): la letra en grande (verso actual, anterior y dos siguientes) que avanza con la reproducción.
- Nueva ventana **Separar pistas** (escritorio; clic derecho en un clip o `view.stems`): 4 pistas (voz, batería, bajo, otros) o 2 (voz y acompañamiento) con el modelo HTDemucs en el motor de IA local. Cada parte va a una pista nueva debajo con su tipo y color; el clip original queda en silencio. Progreso y cancelación. La primera vez se descarga el modelo (84 MB) del servidor oficial tras avisar de su licencia.
- El motor de IA de Voice Lab añade el paquete `einops`: quien lo tenga instalado verá "hay que actualizarlo" (botón Actualizar en Voice Lab; solo baja lo que falta).

## 0.7.0 – 21-12-2026
SURGE TUNE: detección de tono, afinación automática y editor de afinación nota a nota.
- Nuevo efecto **Afinación automática** (inserción de pista): tonalidad y escala, velocidad de corrección (0 ms = salto inmediato, 50–200 ms más natural), cantidad y mezcla. Durante la reproducción muestra la nota que entra (con sus cents) y la que sale.
- Latencia del efecto (36 ms) compensada al reproducir y exportar: la pista sigue alineada con las demás, también al saltar con el cursor y al puentear el efecto.
- Nueva ventana **SURGE TUNE** (menú Ventanas, clic derecho en un clip > "Afinar con SURGE TUNE", comando `view.tune`): muestra la altura cantada y las notas detectadas sobre una rejilla con la escala resaltada. Arrastra notas (se ajustan a semitonos; con Alt, libres), doble clic para llevar una nota a la escala, flechas para subir o bajar, "Notas a la escala", "Restablecer", Cantidad, Aplanar vibrato y Transición. Botón Detectar para estimar la tonalidad. A/B con el original y "Quitar afinación". Todo se puede deshacer.
- El original no se modifica: el audio afinado se calcula en segundo plano y se guarda en `Audio/Edited` del proyecto al guardar. Si falta al abrir, se vuelve a calcular.
- Escalas: cromática, mayor, menor natural, menor armónica, pentatónica mayor y menor. Nombres de nota en español.

## 0.6.0 – 21-12-2026
Voice Lab: dataset y entrenamiento local de modelos de voz (escritorio).
- Pestaña **Entrenar** en Voice Lab. Cada entrenamiento tiene su carpeta en `Documentos/SURGE STUDIO AI/Entrenamientos de voz/<Nombre>` (fuentes, dataset, punto de control y exportaciones) y su `entrenamiento.json`.
- Crear un entrenamiento exige una declaración: "Es mi propia voz" o "Tengo autorización expresa de la persona dueña de la voz", y confirmarla. Se guarda con fecha y viaja dentro del modelo exportado.
- Audio de entrenamiento: clip seleccionado, todos los clips de la pista seleccionada, archivos o una carpeta entera. Se copian en WAV a la carpeta del entrenamiento; los originales no se tocan.
- Preparar dataset: paso alto de 48 Hz, cortes en los silencios, trozos de 3,7 s, descarte de trozos saturados, normalización, entonación (RMVPE) y contenido (HuBERT). Informe de voz útil, trozos para entrenar y validar, saturados, audios sin voz e ilegibles; aviso con menos de 10 minutos y bloqueo con menos de 1.
- Entrenar (procedimiento de RVC v2, implementación propia) partiendo de los modelos preentrenados de 32/40/48 kHz, que se descargan la primera vez con SHA-256 comprobado. Progreso real (época, paso, segundos por paso, tiempo restante, pérdidas), gráficas de pérdida y de validación, **pausar y reanudar** sin perder nada (mismo resultado que sin pausar), detener y empezar de cero. Al cerrar la app con un entrenamiento en marcha se pausa y se guarda.
- Exportar: archivo nuevo **`.surgevoice`** (manifiesto con creador, permiso y datos del entrenamiento + pesos safetensors + índice, con huellas SHA-256) en Modelos de voz, y `.pth` + `.index` compatibles con RVC en la carpeta del entrenamiento.
- Convertir acepta `.surgevoice` (índice incluido; muestra creador, épocas y declaración de permiso). Un `.surgevoice` manipulado o con archivos de más se rechaza.
- Web: Voice Lab indica que el entrenamiento es solo de la app de PC.
- Pantalla de inicio: "Entrenar mi voz" ya no está pendiente; abre Voice Lab en la pestaña Entrenar. Las tarjetas "Entrenar mi voz" y "Convertir una voz" cambian al espacio de trabajo Voice Lab (antes Voice Lab podía quedar detrás de la Playlist).

## 0.5.0 – 21-12-2026
Voice Lab: conversión de voz local sobre clips (escritorio).
- Motor de voz instalable desde el panel Voice Lab: busca Python 3.12–3.14, muestra antes qué descarga (PyTorch, NumPy, SciPy y faiss con versiones fijadas desde PyPI; modelos base HuBERT y RMVPE de Hugging Face, licencia MIT, con SHA-256 comprobado), cuánto ocupa y dónde, y pide confirmación. Instalación en 4 pasos con progreso y cancelación, en una carpeta propia (venv aislado; no toca el Python del sistema). Botones Reparar, Desinstalar y Abrir carpeta del motor.
- Biblioteca de modelos: los `.pth` de RVC (v1/v2, con o sin entonación, 32/40/48 kHz) de `Documentos/SURGE STUDIO AI/Modelos de voz` se inspeccionan al elegirlos (versión, frecuencia, entonación, índice compatible). Selector de índice `.index` con propuesta automática por nombre.
- Convertir clip: transposición, fuerza del índice, proteger consonantes, volumen del modelo e id de voz. Exige confirmar "Es mi voz o tengo permiso de su dueño para usarla". Progreso real por etapas y cancelación.
- El resultado va a un WAV nuevo (`Audio/Converted` del proyecto) en una pista nueva justo debajo, con la misma posición, ganancia, fundidos, efectos, envíos, salida y automatización de volumen. La original queda en silencio y no se modifica. Botón A/B para comparar. Deshacer/rehacer.
- La conversión corre en un proceso aparte (un fallo no cierra la DAW) y nunca envía audio fuera del equipo. Carga segura de modelos (`weights_only`; el checkpoint de HuBERT se abre con un desempaquetador restringido solo tras verificar su huella y se convierte a solo tensores).
- Implementación propia en PyTorch de HuBERT, RMVPE y el sintetizador RVC (sin fairseq ni código de terceros de RVC).
- Inicio: la tarjeta "Convertir una voz" abre Voice Lab. Comandos nuevos (Ctrl+K): view.voice_lab, voice.convert, voice.ab.
- Web: Voice Lab explica que la conversión es solo de escritorio.

## 0.4.0 – 21-12-2026
Efectos SURGE, inserciones, envíos y buses.
- Ocho efectos propios: EQ paramétrico (corte de graves de 24 dB/oct, estantería de graves, tres bandas con Q, estantería de agudos, corte de agudos de 12 dB/oct y salida), compresor (estéreo enlazado, rodilla suave, ataque/liberación, ganancia de salida, mezcla en paralelo), de-esser (detección por paso alto; reduce solo los agudos con una estantería dinámica o toda la señal; modo "escuchar sibilancia"), puerta de ruido (umbral, histéresis, ataque, mantener, liberación, atenuación), reverb (red de filtros peine y pasatodo con pre-retardo, anchura y filtros en la señal procesada), delay estéreo (tiempo libre o sincronizado al tempo, ping-pong, filtros en la realimentación), saturación (suave, cinta, válvula y dura) y limitador de pico de muestra sin latencia.
- Inserciones: hasta 8 efectos por pista, por bus y en el master, en el orden que se elija (subir/bajar), cada uno activable o puenteable con un fundido de 10 ms (sin clics).
- Buses: botón "+ Bus" del mezclador (vacío, con reverb o con delay). Una pista puede salir por un bus (selector "> Master" de la tira o "Salida" del Inspector) y enviar a varios buses con su nivel, antes o después del fader. Los buses tienen volumen, panorama, mute, efectos y medidor; clic derecho en el nombre para renombrar o quitar.
- Editor de efectos (ventana "Efecto"): todos los parámetros con su unidad, clic derecho para volver al valor por defecto, "Restablecer", mover en la cadena y quitar. Medidor de reducción de ganancia en vivo para compresor, de-esser, puerta y limitador (también como barrita roja en la lista). Curva de respuesta del EQ calculada con los mismos coeficientes que el procesado.
- "Cadena de voz básica" en el menú "+ FX" de una pista: EQ de limpieza, de-esser, compresor y EQ de presencia con ajustes de partida.
- Los parámetros se suavizan (sin escalones al mover un control) y el resultado no depende del tamaño de bloque: la exportación suena igual que la reproducción.
- Exportar el proyecto completo incluye la cola de reverb y delay tras el último clip (el diálogo dice cuántos segundos).
- Proyecto: efectos, envíos, salidas y buses se guardan en el `.surge` (formato 2). Un proyecto sin efectos ni buses se sigue guardando en el formato 1, que abre la 0.3. Deshacer/rehacer en todos los cambios.
- En pantallas estrechas (móvil) el editor de efectos se abre a todo el ancho; en pantallas táctiles, la pulsación larga hace de clic derecho.
- Comandos nuevos (Ctrl+K): fx.add, fx.vocal_chain, fx.master_limiter, bus.create, view.fx_editor. Menú Ver → Editor de efectos.

## 0.3.0 – 21-12-2026
Grabación.
- Entrada de audio: el dispositivo se abre en modo dúplex (salida y entrada a la vez); elección de entrada en escritorio, micrófono del sistema en la web (pide permiso). Si la entrada no se puede abrir, la salida sigue funcionando y se explica el motivo.
- Pista armada: botón "R" en la cabecera (una pista a la vez), casilla "Armada" en el Inspector, medidor de entrada en la cabecera de la pista armada y en Audio y dispositivos. Canales: mono (entrada 1), mono (entrada 2) o estéreo.
- Grabar: botón rojo de la barra superior, Ctrl+R o menú Grabación. Graba en la pista armada (o en la seleccionada, o crea una). Zona roja en directo mientras se graba. Al detener, la toma aparece como clip con deshacer ("Grabar toma").
- Las tomas se escriben al disco mientras se graba (WAV 32 bits flotante, cabecera actualizada cada segundo: si el programa se cierra de golpe, el archivo sigue siendo válido). Van a `Audio/Recordings` del proyecto, o a `Grabaciones` de la carpeta de proyectos si aún no se ha guardado. Deshacer no borra el archivo.
- Metrónomo (botón de la barra; clic derecho o mantener el dedo: volumen y cuenta previa) y cuenta previa de 0, 1 o 2 compases al grabar. El metrónomo no se graba ni se exporta.
- Monitorización por software de la entrada, con volumen.
- Medición de la latencia de ida y vuelta (Audio y dispositivos → Medir latencia): cinco ráfagas de ruido distintas, correlación cruzada normalizada y comprobación de que todas dan el mismo retardo (±2 muestras); si no, se rechaza la medida. Se guarda junto a la configuración con la que se midió y solo se usa con ella. Las tomas se colocan compensando la latencia medida; sin medida, no se compensa y se avisa. La estimación del sistema se muestra aparte, marcada como estimación.
- Grabación en loop: cada vuelta es una toma del mismo grupo; suena la última vuelta completa. Inspector: lista de tomas del tramo para elegir cuál suena. Dividir (S) corta todas las tomas a la vez, para combinar partes de varias tomas.
- Inicio: la tarjeta "Grabar mi voz" crea la pista "Voz" armada y abre la configuración de entrada.
- Web: el micrófono se pide sin cancelación de eco, supresión de ruido ni control automático de ganancia; el audio se oye aunque el permiso del micrófono tarde o se deniegue; al cerrar la entrada se libera el micrófono. El navegador avisa antes de salir si hay una grabación en curso.
- Comandos nuevos (Ctrl+K): record.toggle, record.arm, record.metronome, record.measure_latency.

## 0.2.0 – 21-12-2026
Edición avanzada de clips.
- Selección de varios clips: Ctrl/Mayús + clic añade o quita; arrastrar en una zona vacía dibuja un recuadro de selección; Ctrl+A selecciona todos; Esc quita la selección.
- Mover en grupo: al arrastrar un clip seleccionado se mueven todos, conservando la separación entre ellos y entre pistas (con ajuste a la rejilla).
- Copiar, cortar y pegar clips (Ctrl+C, Ctrl+X, Ctrl+V); se pega en el cursor, desde la pista seleccionada hacia abajo, creando pistas si hacen falta.
- Empujar la selección con las flechas (un paso de rejilla; con Mayús, un compás; sin ajuste, 10 ms).
- Eliminar, dividir, duplicar y silenciar actúan sobre todos los clips seleccionados.
- Menú "Edición de clips" en el menú principal (útil en móvil) y opciones de copiar/pegar en los menús contextuales.
- Táctil: mantener el dedo quieto abre el menú contextual (como el clic derecho).
- Táctil y pantallas estrechas: los submenús se despliegan dentro del menú (los flotantes no se abrían al tocar).
- El inspector indica cuántos clips hay seleccionados.
- Crossfades automáticos: donde dos clips de una pista se solapan en parte, el primero baja y el segundo sube con curva de potencia constante a lo largo del solape (se ve como una X). Se puede desactivar por proyecto (menú Edición de clips) y se guarda en el proyecto.
- Automatización de volumen por pista: botón "A" en la cabecera (o "Editar" en el inspector) muestra la línea de volumen sobre la pista; clic o toque para añadir puntos, arrastrar para moverlos (con ajuste a la rejilla), doble clic, clic derecho o mantener el dedo para borrarlos. Va de +6 dB a silencio, se interpola en dB, suena en la reproducción y en la exportación y se guarda en el proyecto. Deshacer/rehacer incluido.
- Cabeceras de pista estrechas (móvil): los botones A/M/S pasan a una segunda línea para no tapar el nombre.
- Exportar a FLAC (16 o 24 bits, sin pérdida) con un codificador propio sin dependencias: predictores fijos, código Rice por particiones, decorrelación estéreo, CRC por trama y MD5 del audio. Mismo dither que el WAV; se vuelve a abrir y se verifica como el WAV. En la web se descarga el .flac.

## 0.1.0-web – 21-12-2026
Versión para el navegador (ordenador y móvil) con el mismo código que la de escritorio.
- Compilación a WebAssembly (Emscripten + WebGL2 + Web Audio), sin hilos: importar y exportar se hacen por partes en el hilo principal.
- Proyectos, audio importado y ajustes guardados en el almacenamiento del navegador (IndexedDB). Nada se envía a ningún servidor.
- Importar con el selector del navegador o arrastrando archivos a la página; exportar descarga el WAV.
- Interfaz para pantallas estrechas: barra superior compacta (tempo, compás, ajuste y deshacer pasan al menú), espacio de trabajo "Movil" (playlist arriba, el resto en pestañas), inicio en una columna, diálogos a lo ancho.
- Gestos táctiles: deslizar con un dedo en listas, dos dedos para moverse por la playlist, pellizcar para hacer zoom.
- Texto nítido en pantallas de alta densidad.
- Escritorio: barra superior intermedia para ventanas de 1100–1640 px; la lista de proyectos recientes se guarda al guardar el proyecto.
- Menú: "Abrir proyecto" muestra la lista de proyectos cuando no hay diálogo de archivos; "Guardar como" pide el nombre.

## 0.1.0 – 21-12-2026
Primera versión ejecutable.
- Motor de audio en tiempo real con miniaudio y renderizador compartido con la exportación.
- Importación de WAV, FLAC y MP3 sin modificar los originales.
- Playlist multipista con formas de onda reales y edición básica (mover, recortar, dividir, duplicar, fundidos, bucle, marcadores).
- Mezclador con volumen, panorama, mute, solo, polaridad y medidores.
- Proyectos `.surge` con copias de seguridad, revisiones y recuperación tras cierre inesperado.
- Deshacer/rehacer de 500 pasos.
- Exportación WAV verificada con pico, True Peak, LUFS integrados y RMS; pistas por separado.
- Paleta de comandos internos (Ctrl+K).
- Voice Lab: diagnóstico del entorno de IA local y biblioteca de modelos.
- Versión portable para Windows x64.
