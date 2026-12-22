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

## Recuperar
- `recovery::Desk` da a cada ventana su carpeta (`Recovery`, `Recovery-2`…), con un candado del sistema. Lo que quedó de un cierre malo se aparta al arrancar en `pendiente/` y de ahí no se mueve hasta que la persona
  conteste y lo recuperado tenga otra copia.
- `Recovery/autosave.surge` es la copia automática y `recovery.json` dice de qué proyecto sale. Solo se ofrece si es más nueva que el proyecto. Es igual en el PC.
- `Recovery/toma.json` se escribe al empezar a grabar: pistas, archivos, posición, bucle, pinchazo y latencia. Desaparece cuando la toma está en una copia o en el proyecto.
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

## Lo que no hay en la web
Voice Lab, enlaces, separar pistas, cantar con una voz entrenada, plugins VST3 y MP3.

## Comprobado y sin comprobar
Probada en Chromium sobre Linux. Sin probar en Safari, Firefox ni teléfonos de verdad.
