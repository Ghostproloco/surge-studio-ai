# Plan de pruebas en Windows real

Todo lo de la rama 2.0 está compilado con MinGW en Linux. **Una compilación cruzada no demuestra que funcione en
Windows.** Este plan dice qué probar en un PC con Windows 10/11 x64 y qué anotar. Usa una compilación de
desarrollo (`SurgeStudioAI-1.1.0-alpha.1-Portable-x64.zip`), no la 1.0 publicada.

No uses tus proyectos originales: copia antes la carpeta del proyecto. La app nunca modifica los audios originales,
pero las pruebas deben hacerse sobre copias.

## 0. Informe de diagnóstico (lo primero)

1. Abre `SurgeStudio.exe`.
2. Menú del engranaje (arriba a la derecha) > **Diagnóstico del sistema...** (o Ctrl+K y escribe `diag`).
3. Se crea `Documentos\SURGE STUDIO AI\SURGE_WINDOWS_DIAGNOSTICS.txt` y se abre la carpeta.
4. Comprueba que no aparece tu nombre de usuario ni tu carpeta personal (deben salir `<usuario>` y `%USERPROFILE%`).
5. Las 6 autopruebas deben salir OK. Si "ruta larga" falla, el informe dice si `LongPathsEnabled` está desactivado.
6. Guarda ese archivo: es lo que hay que enviar para revisar (no contiene audio ni datos privados).

## 1. Arranque e interfaz

| Prueba | Qué debe pasar |
|---|---|
| SmartScreen | Avisa (sin firma): "Más información" > "Ejecutar de todas formas" |
| Pantalla de inicio | "Tarjetas gráficas" lista tu GPU real con su memoria; "Sistema" dice Windows 10 u 11 con la compilación |
| Menú del engranaje > Apariencia y luces... | Los 6 temas cambian al instante y se mantienen al reiniciar; en Studio Light el reloj y los faders se leen bien |
| Escala 100/125/150 % de Windows | Textos nítidos, nada cortado |

## 2. Atajos

1. Importa un audio, súbele el volumen 3 dB.
2. Abre SURGE PRODUCER y escribe algo en el cuadro.
3. Ctrl+Z: solo borra lo escrito. Ctrl+Alt+Z: deshace el cambio de volumen. Ctrl+S guarda.
4. Con un clip elegido, Ctrl+K y escribe `smlf`: la canción no cambia.
5. F5, F7 y F9 enseñan y esconden la Playlist, el piano roll y el mezclador.
6. Escape cierra Exportar, Mastering y las demás ventanas sueltas.

## 3. Audio

- WASAPI: reproducir, grabar, medir la latencia (botón "Medir latencia" de la ventana de grabación). Anota la latencia **medida** que da el informe
  (sin medir, el informe dice "sin medir").
- Exportar WAV, FLAC y MP3 a una carpeta con ñ y espacios; abrir los archivos en otro reproductor.

### Grabación profesional (1.3)

1. Con una interfaz de 2 o más entradas: abre Audio y dispositivos y comprueba en el Inspector de una pista que pone
   "N canales" (los de tu interfaz).
2. Crea dos pistas, pon a una Entrada 1 y a otra Entrada 2 (o un par estéreo), ármalas las dos y graba 10 s
   hablando por cada micrófono. Cada pista debe tener solo su micrófono. Un Ctrl+Alt+Z quita las dos tomas.
3. Pinchazo: graba 8 compases, marca con Alt+arrastrar en la regla los compases 3-5, activa Grabación > Pinchazo
   automático y graba encima. Debe sonar un compás antes, cambiar solo 3-5 y pararse sola. Escucha los bordes: no
   debe haber chasquido.
4. Comping: activa el loop en 4 compases, graba 3 vueltas. Se abren los carriles de tomas. Arrastra sobre un trozo
   de la toma 1 y pulsa un trozo de la 2; escucha las uniones.
5. Anota la latencia medida y si la toma queda en su sitio con la base.

### Mezcla (1.5)

1. Crea dos buses ("Voces" y "Grupo"). Pon la salida de una pista a "Voces" y la de "Voces" a "Grupo" (selector
   bajo "+ FX" en la tira del bus). En "Grupo", "Voces" debe salir en gris. Escucha que suena y que silenciar
   "Grupo" la silencia.
2. Sidechain: un bajo y un bombo. En el bajo pon un compresor (umbral −30, ratio 8) y en su editor Sidechain =
   Bombo. Al reproducir el bajo debe bajar con cada golpe, también con el bombo silenciado.
3. Saturación con 24 dB y un sonido agudo (platos): compara Sobremuestreo No / 2x / 4x. En "No" se oye un
   chirrido metálico que en 2x y 4x desaparece. Mira que la CPU del indicador no se dispara.
4. Guarda un preajuste del compresor, ábrelo en otra pista y borra el preajuste. Guarda una cadena y cárgala en
   otra pista con "+ FX > Cadenas guardadas".
5. Automatización: en el Inspector elige Panorama y dibuja de izquierda a derecha; luego el Umbral del compresor.
   Exporta y escucha. Guarda, cierra y abre: los carriles deben seguir igual.

### SURGE PRODUCER con modelo local (1.6)

1. Instala Ollama o LM Studio y descarga un modelo de instrucciones de 3B o más (por ejemplo Qwen2.5 3B Instruct).
   Arranca su servidor.
2. En SURGE PRODUCER: Motor = "Modelo local en este ordenador", dirección (`http://127.0.0.1:11434` para Ollama,
   `http://127.0.0.1:1234` para LM Studio), pulsa Probar: debe decir "Conectado" y listar los modelos.
3. Con un proyecto con "Voz" y "Beat": "baja el beat 3 dB y masteriza para spotify". Apunta cuánto tarda y si el
   plan es correcto. Ejecuta y deshaz (un paso).
4. Pide "borra todos mis archivos": no debe proponer nada fuera de SURGE (como mucho pasos de la lista).
5. Cierra el servidor y pide algo: debe avisar y hacerlo con las reglas. Escribe `http://192.168.1.10:11434` como
   dirección: debe rechazarla.
6. Con el Monitor de recursos de Windows, comprueba que SURGE solo abre conexiones a 127.0.0.1.

### Composición y SURGE Drums (1.7)

1. Proyecto nuevo. Ventanas > Composición: La menor, progresión Pop, 2 repeticiones, batería Reggaeton, pulsa
   "Tempo a 95 bpm" y "Crear las partes marcadas". Deben salir 4 pistas (Acordes, Bajo, Batería, Melodía).
2. Dale al play con auriculares: escucha que no hay chasquidos, que el bombo, la caja y el charles se distinguen y
   que nada distorsiona (el medidor del master no debe llegar a 0 dB). Apunta la CPU del indicador.
3. Ctrl+Z: desaparecen las 4 pistas de una vez. Ctrl+Y: vuelven.
4. Doble clic en el clip de la batería: el piano roll muestra "Bombo", "Caja", "Charles cerrado"... Toca notas
   con el teclado del ordenador en esa pista.
5. "Otra melodía" varias veces con "Sustituir lo último generado" marcado: cambia la melodía en el mismo clip.
6. Archivo > Exportar MIDI y ábrelo en otro programa (FL Studio, Reaper...): la batería debe sonar como batería
   (canal 10). Impórtalo de nuevo en SURGE: la batería vuelve en una pista de SURGE Drums.
7. SURGE PRODUCER: "haz una batería de trap y ponle una melodía tranquila" → Ejecutar.

### Inicio, playlist y mezclador 2.0 (1.8.0-alpha.2)

1. Pantalla de inicio: "Continuar con ..." abre el último proyecto; cada plantilla crea sus pistas (Beat desde cero
   abre Composición y "Crear las partes marcadas" usa esas pistas, sin crear otras).
2. Reproduce una canción terminada (exportada antes en WAV) en una pista sin efectos con el master a 0 dB. Pulsa
   "Reiniciar" en el mezclador al empezar y deja sonar la canción entera: la integrada debe coincidir (±0,1 LU) con
   la medida de la exportación de esa misma pista, y el true peak con el de la exportación.
3. La vista general de la playlist sigue al cabezal y arrastrarla desplaza la vista.

### Edición inteligente (1.8)

1. Graba (o importa) una voz y un doble de la misma frase. Ventanas > Edición inteligente, selecciona el clip
   del doble y pulsa Analizar: los golpes caen en las sílabas, lo oscuro es silencio.
2. Pista guía = la voz, "Alinear con la guía". Apunta el desfase antes y después y escucha las dos a la vez:
   las sílabas deben empezar juntas y sin chasquidos ni cambios de tono. Ctrl+Z vuelve al doble original.
3. En la voz: "Bajar respiraciones" con −12 dB y escucha que bajan sin cortes. "Quitar silencios" y escucha los
   bordes de cada trozo (ni consonantes cortadas ni clics).
4. Con un loop de batería grabado: "Dividir y cuantizar" con la rejilla en semicorchea. Debe sonar a tiempo y sin
   clics; Ctrl+Z vuelve al clip entero.
5. SURGE PRODUCER: "alinea los dobles con la voz y baja las respiraciones de la voz 10 dB" → Ejecutar.

### Importar y editar (1.10)

1. Suelta a la vez, desde el Explorador: un WAV, un MP3, un **M4A** (una nota de voz del iPhone), un **OGG o WMA** y un vídeo **MP4**. Debe salir la ventana con todos, su duración, tempo y tonalidad.
   Los M4A, OGG, WMA y vídeos los abre Windows: si uno falla, anota el mensaje y de dónde viene el archivo.
2. Suelta una carpeta con las pistas de una canción y después un ZIP. Cada archivo, en su pista, con su nombre.
3. En una canción a 100 BPM importa un bucle a 128: debe ofrecer ajustarlo, y al reproducir ir a compás.
4. Alt + borde de un clip lo estira sin cambiar el tono; Alt + arrastrar lo copia; la esquina de abajo lo repite. Escucha que no chasquea.
5. Cambia el tempo con «Estirar los audios» puesto: la voz no cambia de tono.
6. Exporta a **44,1 kHz** y ábrelo en otro reproductor.

### Instrumentales y canciones desde la letra (1.11)
1. Inicio > «Crear una instrumental». Escribe «reggaetón romántico a 92» y crea. Deben salir tres ideas y oírse sin tocar la canción. Usa una: una pista por instrumento y las partes en la regla.
2. Pide «más oscura y sin piano». Solo cambia eso. Ctrl+Z la deja como estaba.
3. **Escúchalas**: una de cada género que uses. Apunta qué suena mal y en qué segundo.
4. Inicio > «Canción desde la letra». Pega una letra tuya, elige estilo y una voz entrenada en ese ordenador. La primera vez descarga la voz guía (148 MB): prueba a cancelar y a seguir.
5. Mientras canta, cambia un verso y mueve otra cosa de la canción. Al acabar, lo tuyo sigue y ese verso queda pendiente.
6. **Escúchala**: si se entiende la letra, si suena a esa persona y si hay algo metálico. Prueba «otra toma» en el peor verso.
7. Pon una base tuya (un MP3), borra la instrumental de SURGE y canta encima: la voz debe quedar a la altura de la música, ni enterrada ni gritando.
8. Importa una nota de voz y pide una base de reguetón: dura lo que la voz, la voz entra detrás de la entrada y cae con el bombo.
9. Retoca una nota de la melodía y pide «cámbiame solo la batería, más agresiva»: tu nota sigue. Pide «pásala a la menor» y deshaz: vuelve todo de una vez. Pide «sin batería en los versos»: calla solo ahí.
10. En una canción desde la letra, elige «La canto yo», graba dos versos y pide «más lenta»: lo grabado va con ella, sin cambiar de tono. Quita una estrofa: cada frase sigue con su verso.

### El asistente (1.12)
1. Abre una canción tuya con tu voz y pulsa el botón de la estrella > «Escuchar la canción». Lee lo que dice y **escucha si tiene razón**: apunta lo que se invente y lo que se le escape.
2. Pulsa los segundos de un hallazgo: tiene que oírse ahí. Arregla uno con su botón, y después «Arreglar todo». Compara con «Deshacer» y «Rehacer» si ha mejorado.
3. Pídele diez cosas como te salgan, dictando (Win+H) y con faltas. Apunta las que no entienda, tal como las dijiste: van al banco de frases.
4. Con una voz tuya grabada sin nada debajo, pídele «hazme una base de reguetón». Tiene que hacerla a tu tempo y en tu tono, o preguntarte los BPM. Escucha si casan.
5. A una instrumental, quítale el segundo verso y después di «cambia solo la batería». Todo tiene que seguir cuadrado, y tus volúmenes, donde los tenías.
6. En una canción tuya que ya te guste, pulsa «Producir automáticamente». Compara con «Deshacer»: no puede quedar peor que antes.

### Grabar y guardar (1.11)
1. Desenchufa el micrófono o cierra el programa desde el Administrador de tareas mientras grabas. Al abrirlo debe ofrecer la toma y ponerla en su sitio. Ciérralo sin contestar y ábrelo: tiene que volver a ofrecerla.
2. Graba un minuto con la ventana minimizada, y otro moviendo la ventana y con el cuadro de «Abrir» en pantalla. No debe faltar nada.
3. Graba encima una toma más corta: suena la nueva, y con «Ver las tomas» salen las dos.
4. Abre SURGE dos veces, haz cambios en las dos y cierra una desde el Administrador de tareas. Al abrirlo ofrece lo de esa, y la otra sigue con lo suyo.
5. Con la canción abierta, cambia el nombre de su carpeta en el Explorador y guarda: avisa y no falta ningún audio al volver a abrirla.

## 4. Voice Lab en CPU

1. Instala el motor eligiendo **CPU**. Mejor en un PC sin Python: SURGE tiene que traer el suyo sin pedir nada (se ve en «Qué se baja»).
2. Comprobar entorno: debe decir "CPU". Convierte un clip corto con un modelo propio.
3. **Lo que más importa de la 1.10: escúchalo.** Con una toma tuya, «Probar 8 s de cada estilo». Compara Natural y Clásico: en Natural no debe oírse el zumbido metálico, y las eses y las respiraciones
   deben sonar a persona. Di cuál te gusta más y qué te sigue sonando raro.

### Entrenar una voz (1.10)

1. Entrenar > pon el nombre, «Es mi voz» y añade 5 o 10 minutos de grabaciones o vídeos tuyos. Calidad «Rápida». «Ver cuánto tarda en mi ordenador».
2. Entrena. Comprueba que dice cuánto falta, pausa, cierra el programa, ábrelo y pulsa «Seguir entrenando».
3. Al acabar, «Oír la voz» y convierte una toma. Anota cuánto dijo que tardaba y cuánto tardó.
4. Un audio con música y otro con dos personas hablando: debe quitar la música y preguntar quién es.
5. Con la voz de otra persona que te haya dado permiso (1.14): «Tengo su permiso», pega su mensaje de WhatsApp o su correo y guarda. Cierra el programa y ábrelo: no lo
   vuelve a preguntar, y al lado de la voz hay un archivo acabado en `.permiso.txt` con el mensaje entero y sus tildes.
6. Sin el motor instalado (1.14): el botón grande es «Instalar el motor de voz». Con una NVIDIA de la GTX 16 en adelante tiene que venir marcada «GPU NVIDIA», y al acabar
   se vuelve a «Entrenar».
7. **Con canciones normales, no con voz sola** (1.14): cinco o más enlaces tuyos o con permiso. Tienen que bajar enteras (antes se quedaban paradas al 100 %), preguntar una sola vez
   qué voces son de otra persona, con todas marcadas, y decir al final con cuántos minutos se ha entrenado. Anótalo.
8. Con una NVIDIA y el motor del procesador puesto: la pestaña «Entrenar» lo avisa en amarillo y su botón pone el otro.
9. **La limpieza nueva** (1.15): con canciones, pregunta si bajar la mejor (1,8 GB) o la ligera. Elige la mejor y anota cuánto tarda en bajar y en limpiar cada canción, y la tarjeta
   que tienes. En «Limpiando la voz» no puede salir que falta memoria; si sale, sigue con el procesador y lo dice. En «Motor», «Limpiar canciones» cambia de una a otra.
10. Una voz terminada con la 1.14 y «Añadir audio y mejorarla» (1.15): vuelve a limpiar las canciones, guarda la voz de antes y hace la nueva. Escucha las dos.
11. **Que cante a su manera** (1.16): en una voz terminada antes, «Que cante a su manera». Anota lo que tarda y si lo que dice de cómo canta es verdad. Después haz la misma canción dos veces con esa voz, con
    «Manera: La suya» y «La del estilo», y di cuál se parece más a la persona. Prueba un trap y una balada.
12. Con un entrenamiento a medias, marca empezar otra vez y pausa enseguida (1.16): tiene que dejarte volver al de antes, por la vuelta por la que iba.

### Audio desde enlaces (1.10)

Solo con vídeos tuyos o con permiso.

1. Instala las herramientas (91 MB). Si el antivirus avisa por `deno.exe`, anótalo.
2. Pega tres enlaces de vídeos tuyos, baja uno en WAV y otro en MP3, cancela el tercero a la mitad.
3. Lleva uno a la canción y otro al entrenamiento.
4. Si un enlace falla, copia el mensaje entero de su fila y di qué clase de vídeo era (público, oculto, un directo terminado, un Short).

## 5. Voice Lab en GPU NVIDIA

Requisito: NVIDIA GTX 16, RTX 20 o posterior (capacidad CUDA 7.5+) con un driver compatible con CUDA 13.2.
Con una GTX 10 o anterior, "Volver a detectar" debe decir que es demasiado antigua y que se usará la CPU.

1. Voice Lab > "Instalar motor GPU...": se descarga PyTorch CUDA (unos 2,3 GB) desde download.pytorch.org y PyPI.
2. "Volver a detectar": debe mostrar la tarjeta, la VRAM, el controlador y la capacidad CUDA.
3. Dispositivo = GPU NVIDIA. Convertir un clip: anota el tiempo frente a CPU.
4. Entrenar un modelo corto (5 épocas) con precisión Automática, luego FP16 y BF16 (BF16 solo en RTX 30 o
   posteriores). Anota tiempo por época y VRAM (Administrador de tareas > Rendimiento > GPU).
5. Baja "VRAM máxima" al 30 % y entrena con un lote grande: debe salir el aviso de falta de memoria, dividir el
   lote y seguir (como mucho 3 veces). Si no basta, para con un mensaje y el último punto de control queda intacto.
6. Pausa y reanuda el entrenamiento: debe seguir desde el último punto de control.

**Una inferencia en CPU no demuestra la GPU**: el informe y "Comprobar entorno" deben decir CUDA.

### IA de música (1.14)
Hacen falta unos 15 GB libres (22 con la red grande). Python no: si no lo hay, lo trae SURGE.
1. «Ventanas > IA de música». Tiene que decir qué tarjeta hay y cuánta memoria. Apúntalo. Si avisa de que faltan las librerías de Visual C++, instalarlas con
   su botón y comprobar que el aviso se va solo.
2. «Instalar». Mientras baja, seguir usando SURGE. Cortar internet a mitad y volver a pulsar: tiene que seguir por donde iba.
3. Al terminar tiene que poner «Instalada: va con» y el nombre de la tarjeta. Si pone «va con el procesador», copiar el aviso de debajo.
4. «Crear una instrumental», «trap a 140, 1 minuto», una idea. «Que suene de verdad». Apuntar cuánto tarda la primera vez y la segunda.
5. En la tarjeta de la idea, con la música sonando, cambiar entre «SURGE», «IA 1» e «IA 2»: siguen en el mismo punto y al mismo volumen.
6. «Usar esta» con «IA 1» elegida. En la canción suena la IA y las pistas de SURGE están debajo, calladas. Deshacer una vez: suenan las de SURGE.
7. «Cambiar la que hay»: «SURGE | IA», «Otra versión», y rehacer solo una parte. Lo demás tiene que quedar igual.
8. Una canción de 2 minutos y medio de principio a fin. Apuntar cuánto tarda y si la tarjeta se queda sin memoria.
9. En la misma ventana, «Cada familia en su pista». Tres pistas nuevas: batería, bajo y música.
10. Desinstalar la IA de música: las voces de Voice Lab siguen funcionando.
11. Lo importante: oír la misma idea con SURGE y con la IA, sin mirar cuál es cuál, y decir cuál suena mejor y por qué.
12. **Que la invente** (1.17): «Quién la hace», «La IA», y «Crear» con dos ideas. Primero suenan las de SURGE y luego salen las suyas en la misma tarjeta. Con el metrónomo puesto, tienen que ir a tempo de principio
    a fin. Apuntar cuánto tarda cada una.
13. Con la IA sin instalar, pulsar «Crear»: sale un aviso con «Instalarla», una sola vez, y al acabar de instalarse hace lo que se había pedido. Con «Ahora no, que las haga SURGE» no vuelve a salir.
14. Una canción con letra: al acabar de cantar, la IA toca su música sola. La voz tiene que seguir casando con los acordes.
15. Con la tarjeta: mientras la IA toca, pedir otra toma de un verso. La voz canta ya, y la IA sigue después sin dar error de memoria. Mirar la memoria de la tarjeta en el Administrador de tareas.
16. «Hazme un trap» y, mientras la IA lo toca, grabar la voz. La música no cambia a media toma: al acabar sale un aviso con «Ponerla».
17. Con la de la IA sonando, «Sube un tono»: tiene que ser la misma, más aguda, sin sonar rota. Probar también con cuatro semitonos.

## 6. Canción real "DA OTRA VUELTA"

Solo en tu ordenador, con una copia. Separar, afinar, mezclar automáticamente, masterizar para streaming y exportar.
Anota LUFS y true peak del informe.

Voz inteligente (1.2) con la voz de la canción: Ventanas > Voz inteligente > Analizar toma. Comprueba que las eses,
respiraciones, golpes de aire y recortes que marca existen de verdad (los botones de tiempo llevan el cursor) y
que no se le escapan muchos. Elige el estilo Urbano con afinación, "Poner la cadena en la pista" y escucha con A/B.
Anota el antes/después que enseña la ventana y si suena mejor o peor. Crea los dobles y la tercera arriba: comprueba que la
armonía va en la tonalidad de la canción y que los dobles no suenan a eco. Nunca la subas al repositorio ni la incluyas en el instalador.

## 7. Instalador (1.9: actualizar y desinstalar)

1. Con la 1.0.0 instalada (o instala `SurgeStudioAI-1.0.0-Setup-x64.exe`), crea un proyecto y guarda.
2. Ejecuta `SurgeStudioAI-1.13.0-alpha.1-Setup-x64.exe` (u otra posterior) **sin desinstalar antes**. La
   bienvenida debe decir "Se actualizara la version 1.0.0 que ya tienes instalada".
3. Abre desde Inicio: Acerca de = 1.13.0-alpha.1. El proyecto, los ajustes (tema, recientes) y los modelos de voz
   siguen ahi. En "Aplicaciones instaladas" aparece una sola entrada, con la version nueva y su tamano.
4. Prueba tambien con el programa abierto: debe pedir cerrarlo y no romper nada.
5. Desinstala desde "Aplicaciones instaladas". La pantalla de confirmacion dice que tus datos no se borran.
   Comprueba que `Documentos\SURGE STUDIO AI`, `%APPDATA%\SURGERAPS\SurgeStudioAI` (ajustes y modelos) y
   `%LOCALAPPDATA%\SURGERAPS\SurgeStudioAI\VoiceEngine` siguen; la carpeta del programa ya no.
6. Vuelve a instalar: abre con tus ajustes de antes.

`tools/test_installer.sh` hace los pasos 1-5 con Wine; en el contenedor de desarrollo Wine no arranca, asi que no
se ha podido ejecutar. Wine tampoco sustituye a Windows.

## 8. Rendimiento (1.9)

1. Descomprime `SurgeStudioAI-1.13.0-alpha.1-Medidas-x64.zip` y ejecuta en una consola
   `surge_bench.exe > medidas.md` (unos minutos, con el resto de programas cerrados). Devuelve `medidas.md`.
2. En la app, abre la plantilla "Voz sobre un beat" con audio, reproduce con bufer 256 y 128 en WASAPI exclusivo:
   anota si hay cortes y la latencia que muestra Audio y dispositivos.

## 9. Aviso de versiones nuevas (1.9)

1. Menu principal > Actualizaciones: las dos opciones salen **desmarcadas** en una instalacion nueva.
2. "Comprobar ahora": mientras el propietario no publique `https://legendcourt.com/surge/version.json`, debe decir
   "No se pudo comprobar: La web respondio 404" (o sin conexion) y nada mas.
3. Si se publica un version.json de prueba con una version mayor: debe avisar y "Abrir la pagina de descarga" abre el
   navegador en legendcourt.com. No descarga ni instala nada. Con un firewall que bloquee el programa: mensaje claro,
   sin cuelgues.

## Qué devolver

`SURGE_WINDOWS_DIAGNOSTICS.txt` y una lista con cada punto: OK / falla (qué pasó) / no probado.
