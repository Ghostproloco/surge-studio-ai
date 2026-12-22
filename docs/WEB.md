# La versión web por dentro (1.11)

El mismo programa compilado con Emscripten (`tools/build_web.sh` → `dist/web/app`). La página es `web/app.html`; el puente, las funciones `surge_web_*` de `apps/desktop/main.cpp` y
`ui/platform/file_dialogs.cpp`.

## Guardar
- La carpeta de la persona vive en memoria y se copia a la base de datos del navegador (IndexedDB). El programa pide guardar y recibe un número; el rótulo dice «guardado» cuando la página contesta
  con ese número, después de que el navegador lo confirme.
- Se apunta primero el audio, por tandas, y al final los proyectos y los ajustes todos juntos en una sola operación: o entran todos o ninguno. Los audios que sobran se borran después.
- La toma que se está grabando se guarda cada pocos segundos, y entera al esconder la pestaña.
- Sin sitio: aviso fijo con «Descargar el proyecto», «Volver a intentarlo» y «Hacer sitio».
- Un archivo ilegible se aparta y el resto se abre.
- Solo se abre en una pestaña a la vez, para que dos no se pisen.

## Recuperar
- `Recovery/autosave.surge` es la copia automática y `recovery.json` dice de qué proyecto sale. Solo se ofrece si es más nueva que el proyecto. Es igual en el PC.
- `Recovery/toma.json` se escribe al empezar a grabar: pistas, archivos, posición, bucle, pinchazo y latencia. Desaparece cuando la toma está en una copia o en el proyecto.
- Si el programa falla dibujando, cierra ventanas y sigue; si no puede, hace la copia, para y muestra una pantalla con «Recargar» y, si la copia no se pudo hacer, «Descargar una copia».

## Memoria y trabajos largos
- Sin hilos: los trabajos corren en el mismo hilo que el dibujo. Los que se hacen con `JobManager::submitSteps` (exportar) dejan respirar a la página; los demás la paran mientras duran.
- El tope son 2 GB. Antes de abrir un audio se comprueba si cabe y, si no, se dice. Exportar va por trozos y no guarda la mezcla.
- Los archivos que entran pasan por `.llegada/`, que no se guarda nunca.

## Lo que no hay en la web
Voice Lab, enlaces, separar pistas, cantar con una voz entrenada, plugins VST3 y MP3.

## Comprobado y sin comprobar
Probada en Chromium sobre Linux. Sin probar en Safari, Firefox ni teléfonos de verdad.
