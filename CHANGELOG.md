# Cambios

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
