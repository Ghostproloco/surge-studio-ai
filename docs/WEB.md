# La versión web por dentro (1.11)

El mismo programa compilado con Emscripten (`tools/build_web.sh` → `dist/web/app`). La página es `web/app.html`; el puente, las funciones `surge_web_*` de `apps/desktop/main.cpp` y
`ui/platform/file_dialogs.cpp`.

## Guardar
- La carpeta de la persona vive en memoria y se copia a la base de datos del navegador (IndexedDB). El programa pide guardar y recibe un número; el rótulo dice «guardado» cuando la página contesta
  con ese número, después de que el navegador lo confirme.
- Se apunta primero el audio, por tandas, y al final los proyectos y los ajustes todos juntos en una sola operación: o entran todos o ninguno. Los audios que sobran se borran después.
- Al esconder o cerrar la página va todo en una sola operación, audio incluido: es lo único que da tiempo a terminar.
- Los ajustes no se guardan al cerrar, porque no hay cierre: `App::settingsTick` los guarda al cambiar.
- La toma que se está grabando se guarda cada pocos segundos, y entera al esconder la pestaña.
- Sin sitio: aviso fijo con «Descargar el proyecto», «Volver a intentarlo» y «Hacer sitio».
- Un archivo ilegible se aparta y el resto se abre.
- Solo se abre en una pestaña a la vez, para que dos no se pisen.

## Cambiar de versión
- Lo guardado es de la dirección en la que está el editor: si cambia, las canciones no se ven. No se manda `Clear-Site-Data` ni se le dice a nadie que borre los datos del sitio.
- Todo se pide con la versión y la fecha de la compilación detrás (`?v=`). `tools/build_web.sh` pone las mismas al principio de `surge.js`: si la página que lo pide es de otra (una pestaña que el navegador
  saca de su memoria), se recarga una vez.
- Si un archivo no pesa lo que tiene que pesar, porque se estaban cambiando en ese momento, se pide otra vez sin mirar lo guardado.
- Con la 1.0 se podía guardar una canción en cualquier carpeta de la persona. `ProjectShelf::read` las busca en todas, y al abrir un `.surge` solo se quita si acaba de llegar de fuera (`platform::kArrivals`).
- Las licencias de lo que se reparte van en `licencias/`, y las enseña `licencias.html`.

## Recuperar
- `recovery::Desk` da a cada ventana su carpeta (`Recovery`, `Recovery-2`…), con un candado del sistema. Lo que quedó de un cierre malo se aparta al arrancar en `pendiente/` y de ahí no se mueve hasta que la persona
  conteste y lo recuperado tenga otra copia.
- `Recovery/autosave.surge` es la copia automática y `recovery.json` dice de qué proyecto sale. Solo se ofrece si es más nueva que el proyecto. Es igual en el PC.
- `Recovery/toma.json` se escribe al empezar a grabar: pistas, archivos, posición, bucle, pinchazo y latencia. Desaparece cuando la toma está en una copia o en el proyecto, y el navegador ha confirmado
  que su audio ha entrado.
- En un teléfono la copia se hace a los cuatro segundos del último cambio (veinte si está sonando), y no cada minuto: el sistema cierra la página sin avisar, aunque se esté mirando.
- El proyecto guarda lo que duraba cada audio. Si al abrirlo su archivo dura menos (no quedaba sitio), se dice cuánto falta.
- Las recetas de las instrumentales que se estaban haciendo van en `instrumental.json`: el sonido no se guarda, pero con la receta vuelve a salir igual.
- Si el programa falla dibujando, cierra ventanas y sigue; si no puede, hace la copia, para y muestra una pantalla con «Recargar» y, si la copia no se pudo hacer, «Descargar una copia».

## Memoria y trabajos largos
- Sin hilos: lo que se calcula en la página comparte hilo con el dibujo y con el sonido. Hay dos maneras de no pararla:
  - **A pasos** (`JobManager::submitSteps`): exportar, y medir o mezclar una canción. Cada fotograma hace un trozo; `App::sizeJobs` decide cuánto, menos si está sonando.
  - **En un trabajador aparte** (`ui/heavy.*`, `services/jobs/remote_work.*` y `remote_voice.*`, `web/obrero.js`): instrumentales, máster, tempo, restaurar, estirar, afinar, notas, respiraciones, análisis de
    voz y dobles. Es otra copia del programa sin pantalla: recibe un texto y un audio, devuelve lo mismo y se despide, con toda la memoria que haya gastado. Cancelar es despedirlo. El resultado es idéntico al
    del escritorio, muestra a muestra (`tests/unit/test_remote_work.cpp`). Si el navegador no deja crear uno, se hace en la página y espera, como antes.
  - Aún en la página de una vez: abrir un audio (medio segundo por cada tres minutos en el ordenador de pruebas; un MP3, uno), unir clips, alinear dobles y hacer el ZIP.
- Con trabajos o grabando, la página pide que la pantalla no se apague (`navigator.wakeLock`).
- El sonido va por `ScriptProcessor`, en este hilo: si dibujar tarda más que un búfer (43 ms con 2048 muestras), se nota. En Audio y dispositivos se puede subir a 4096.
- El tope son 2 GB. Antes de abrir un audio se comprueba si cabe y, si no, se dice. Exportar va por trozos y no guarda la mezcla.
- Los archivos que entran pasan por `.llegada/`, que no se guarda nunca.

## En el teléfono y en la tableta
- Se decide por el dedo (`pointer: coarse`), no por el navegador. Con menos de 600 px en el lado corto es un teléfono: una cosa a la vez, con la barra de abajo (de pie) o de la izquierda (tumbado). Si no, la
  interfaz normal con medidas de dedo. Con ratón no cambia nada.
- **El dedo** (`ui/mobile/touch.*` y `finger.*`): SDL ya no lo convierte en ratón. Un toque pulsa al levantar; deslizar desplaza lo de debajo, con inercia; en un lienzo (canción, piano roll, afinado) lo mueve, y
  dos dedos acercan. Solo se coge algo manteniéndolo pulsado, o al momento si es un deslizador o un asa. Mantener pulsado sin mover abre las opciones.
- **Dentro de la pulsación**: el teclado, el selector de archivos, el portapapeles, el sonido y la hoja de compartir solo se abren mientras dura el toque. Al levantar el dedo la página hace avanzar el programa
  sin esperar al fotograma siguiente (`surge_web_pump`), y lo que acaba más tarde (exportar) enseña un botón que lo hace.
- **Escribir**: el texto entra por un campo escondido. Lo que tapa el teclado se mide con `visualViewport`, la pantalla se encoge y el cuadro queda a la vista. La tira de encima es de la página.
- **Sacar la canción**: `navigator.share` con el archivo si `canShare` dice que sí; si no, o si falla, se descarga. Con el dedo propone MP3, que es para mandarla.
- **MP3**: LAME es otro módulo (`lame.js` y `lame.wasm`, 217 KB; `tools/build_lame.sh web`) con su propia memoria. La página lo baja cuatro segundos después de abrir el estudio
  (`surgeWeb.mp3`) y `services/export/mp3_writer.cpp` le pasa el audio a trozos. Así sigue siendo una biblioteca aparte que se puede cambiar por otra, como pide su licencia.
- **Pantalla de inicio**: `app.webmanifest` y los iconos (`tools/make_icon.py --web`). Se propone una sola vez, al guardar una canción, y está siempre en «Más». En el iPhone la app de la pantalla de
  inicio **no comparte lo guardado con Safari**: empieza vacía, y se avisa de sacar antes los proyectos.
- **Sonido**: `navigator.audioSession` en `playback` para que suene con el interruptor de silencio, y en `play-and-record` mientras se usa el micrófono, que con lo otro no se abre. Tras una llamada, el audio
  queda `interrupted` (solo en Safari): se reanuda al volver y al tocar la pantalla, y si en segundo y medio no revive se abre otra vez. El micrófono se suelta ocho segundos después de grabar (por si se repite la
  toma) y al reproducir. Si se corta sin que lo cierre el estudio (`ended` en su pista), la página lo dice con `surge_web_mic_lost`: la toma se cierra y la próxima vez se pide otra vez.
- `SURGE_PHONE=390x844 ./SurgeStudio` abre la versión de escritorio como un teléfono, con el ratón de dedo.

## Lo que no hay en la web
Voice Lab, enlaces, separar pistas, cantar con una voz entrenada y plugins VST3.

## Comprobado y sin comprobar
Probada en Chromium sobre Linux, también con su emulación de teléfono y de tableta (dedo, dos dedos, girar, y un teclado y una hoja de compartir simulados). **Sin probar en Safari, Firefox ni teléfonos de
verdad**: el interruptor de silencio, volver de una llamada, el teclado del iPhone, su hoja de compartir y la instalación en la pantalla de inicio siguen la documentación pública, y si algo no existe se sigue sin
ello.
