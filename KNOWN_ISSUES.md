# Problemas conocidos

## IA de música
- **Sin probar con tarjeta NVIDIA ni en un Windows de verdad.** Todo lo medido es en Linux y con el procesador.
- **La instalación entera en Windows, tampoco.** Con Wine se ha visto que el programa trae Python, lo comprueba y lo deja listo; lo siguiente (crear el entorno)
  no se puede probar ahí, porque a Wine le falta una función de Windows. Los paquetes de las tres versiones de Python existen para Windows con su huella.
- Las tarjetas NVIDIA anteriores a la GTX 16 y la RTX 20 no valen: va con el procesador, y lo dice antes de instalar.
- Nadie ha comparado a ciegas su sonido con el de SURGE solo ni con el de otros programas. La puntuación que se enseña es cuánto sigue a la base, no
  si suena bonita.
- Sin tarjeta tarda minutos: unos 3 por cada medio minuto de música y versión.
- Con «Libre» a veces se calla unos segundos o cambia un acorde: por eso se piden varias versiones y esas salen las últimas.
- Al cambiar el tono, el audio de la IA sube o baja con la canción. Es el mismo audio: cuanto más se mueve, más se le nota. De menor a mayor, o al revés, no puede ir: la vuelve a tocar, si es ella quien las hace,
  o suenan las pistas de SURGE. Las otras versiones que hubiera hecho («IA 2») son del tono de antes y dejan de salir en la lista: vuelven al deshacer.
- «Cada familia en su pista» se ha probado poco; tocándolo todo junto suena más a grupo.
- **Lo que inventa está medido, no escuchado**: tempo, tono, silencios, agudos y si lleva melodía, con el procesador y pocas piezas. Si gusta más que lo de SURGE lo tiene que decir quien lo oiga.
- **Lo que compone ella tiene sus propios acordes y sus propias partes.** Van en el orden que pides, pero cada una dura lo que ella quiere, y los nombres de las partes que enseña SURGE son los de la suya. Para poner encima
  una melodía hecha con los acordes de SURGE, usa «SURGE + IA».
- La que compone son 3,7 GB más. Sin tarjeta, pide 7 GB de memoria (o la mitad y más tiempo) y añade varios minutos por canción.
- **«Que suene más natural» está medido, no escuchado.** Con dos voces de prueba, la misma melodía, los mismos tiempos y las palabras más claras; que siga sonando a esa persona lo tiene que decir quien la conoce.
  Si no convence, «Oír sin repasar» vuelve a la de antes. Sin probar con rap hablado, con más voces ni con tarjeta NVIDIA.
- Repasar la voz sin tarjeta tarda unas cinco veces lo que dura lo cantado: tres minutos de canción, un cuarto de hora. Los coros, los dobles y los adornos no se repasan.

## Desde la 1.0

1. **Sin probar en Windows real ni con tarjeta de sonido real.** Es la primera prueba que hay que hacer.
2. El ejecutable y el instalador no están firmados: Windows SmartScreen avisará la primera vez.
3. El master no lleva limitador por defecto: si la suma pasa de 0 dBFS, el WAV PCM sale recortado (usa el mastering automático o el limitador true peak).
   La app lo avisa en rojo en el informe de exportación. Solución: bajar el master, activar Normalizar
   o (desde la 0.4) poner un Limitador en el master.
4. Resuelto en 1.10.0-alpha.1: el conversor de frecuencia al importar ya no pierde agudos ni añade tonos falsos (`docs/EDITING.md`).
   Un original que ya llega a 0 dBFS puede superar ligeramente 0 dBFS al convertirlo: es el pico real que ya tenía.
5. Guardar un proyecto sin título lo guarda como "Proyecto sin titulo" en la carpeta de proyectos
   (sin preguntar nombre). Usa "Guardar como..." para elegir nombre.
6. Si el sistema no tiene diálogo nativo (Linux sin zenity), se pide la ruta escrita o se usa el Navegador.
7. Textos de la interfaz sin tildes en algunos sitios (se completarán al pasar a archivos de traducción).
8. Las pistas por separado se exportan siempre con la duración completa del rango (alineadas), incluso si la pista es corta.
9. ASIO no disponible (licencia de Steinberg pendiente de decisión). WASAPI compartido sí.
10. Afinación: resuelto en la 0.7 (SURGE TUNE).

## Versión web (navegador y móvil)
11. **Sin probar en un iPhone ni en un Android reales.** Solo se probó en Chromium con emulación de iPhone 13 (toques y gestos simulados).
12. El teclado en pantalla del móvil (para escribir nombres) usa un campo oculto; no está probado en dispositivos reales.
13. El audio va por ScriptProcessorNode (obsoleto pero universal) con búfer de 2048 muestras (~43 ms a 48 kHz): más latencia que en Windows.
14. El primer dedo de un pellizco cuenta como toque antes de que llegue el segundo (puede mover el cursor de reproducción).
15. Todo se guarda en el navegador: si se borran los datos del sitio, se pierden los proyectos. El navegador puede limitar el espacio (sobre todo Safari en iPhone).
16. Voice Lab no funciona en el navegador (necesita Python/GPU locales): se indica en la propia app.
17. Web: importar dos veces el mismo archivo guarda otra copia en el navegador ("nombre (2).wav", "(3)"...). Ocupa espacio en el navegador; todavía no hay forma de borrar esas copias desde la app.

## Edición (v0.2 en desarrollo)
18. Un clip contenido entero dentro de otro en la misma pista suena encima sin fundido (el crossfade automático solo actúa en solapes parciales). La curva es siempre de potencia constante: con dos tomas casi idénticas sube ~3 dB en el centro del solape.
19. En el táctil, tras soltar el dedo el puntero se queda donde se tocó y puede dejar visible una ayuda emergente.
20. El FLAC propio comprime algo menos que el programa `flac` oficial (no usa LPC). Es FLAC estándar y sin pérdida.

## Grabación (v0.3)
21. Sin probar con hardware real (micrófono, interfaz de audio, WASAPI en Windows). Se comprobó con un bucle virtual de PulseAudio en Linux, con pruebas automáticas y con el micrófono simulado de Chromium.
22. La compensación de latencia es la **medida**; si cambia la latencia real (otro búfer, otro dispositivo, el sistema la reajusta) hay que volver a medir. Sin medir, la toma queda retrasada lo que tarde el sistema (y se avisa).
23. Web: la latencia es alta (ScriptProcessor de 2048 muestras, ~43 ms solo de salida); la monitorización por software en el navegador se oye con bastante retraso. No se puede elegir un micrófono concreto (usa el del sistema).
24. Grabar varias pistas a la vez y el pinchazo automático con región (punch in/out) todavía no existen; se puede empezar a grabar con la reproducción en marcha (pinchazo manual).
25. La toma se guarda también en memoria mientras se graba (≈ 11,5 MB por minuto en mono a 48 kHz).
26. Al deshacer una toma el archivo queda en la carpeta de grabaciones (a propósito: nunca se borran grabaciones); no hay todavía un gestor para limpiarlas.

## Efectos (v0.4)
27. Resuelto en 1.5.0-alpha.1: la saturación tiene sobremuestreo 2x/4x (los proyectos antiguos se abren sin él para sonar igual; actívalo en el efecto).
28. El limitador normal no tiene anticipación (0 muestras de latencia): garantiza el techo de **pico de muestra**, no de true peak, y con transitorios muy rápidos recorta de golpe (puede distorsionar un poco). Desde la 1.0, para entregar a plataformas usa el **Limitador true peak** o el mastering automático.
29. La reverb es algorítmica (red de filtros peine y pasatodo con la afinación pública de Freeverb), con la entrada sumada a mono. No hay reverbs de convolución.
30. Los parámetros de los efectos no se pueden automatizar todavía; no hay sidechain; los buses salen siempre al master (sin bus a bus); no hay preajustes guardados por el usuario.
31. Las colas de reverb y delay se vacían al empezar a reproducir; si se salta a otra posición con la reproducción en marcha, la cola sigue sonando sobre la nueva posición.
32. Cambiar la sincronía del delay (o el tempo) cambia el tiempo de golpe: puede oírse un pequeño salto en los ecos.
33. Exportar pistas por separado: cada archivo lleva su pista con sus efectos y los retornos de los buses a los que envía; los buses no tienen archivo propio. Salen sin el máster, con una casilla para llevarlo. Sumadas dan la mezcla, salvo si un bus lleva un plugin VST3, un autotune o un limitador true peak.
34. Un proyecto que usa efectos, envíos o buses se guarda en el formato 2: la versión 0.3 no lo abre (avisa de versión no compatible).
35. Rendimiento medido en el contenedor de desarrollo (Xeon 2,1 GHz, un núcleo): 32 pistas con 5 efectos cada una, 2 buses con reverb y delay y 3 efectos en el master = 17,5 % de un núcleo (5,7 veces tiempo real). En la web (WebAssembly, sin hilos) cuesta más; sin medir en móviles reales.

## Voice Lab (v0.5)
36. **Sin probar con un modelo RVC real.** La conversión se probó de principio a fin con un modelo de pesos aleatorios (la salida es ruido, como corresponde) y cada pieza por separado con pruebas (HuBERT frente a otra implementación, RMVPE con señales sintéticas). La calidad con modelos entrenados de verdad no está comprobada.
37. Sin probar en Windows real: la búsqueda de Python (`py -3.x`), la instalación y la conversión solo se han ejecutado en Linux.
38. En Windows se instala PyTorch para CPU (sin GPU NVIDIA). En una CPU de 4 núcleos, 20 s de voz tardan unos 16 s más la carga del modelo.
39. Resuelto en 1.14.0-alpha.1 para Windows: si no hay un Python que sirva, SURGE trae el suyo. En Linux hace falta 3.12, 3.13 o 3.14 del sistema.
40. En Linux el PyTorch de PyPI trae las bibliotecas de CUDA: la instalación ocupa unos 6 GB.
41. Modelos `.pth` de RVC v1/v2 y `.surgevoice` (desde la 0.6). `.onnx` todavía no.
42. La conversión trabaja sobre el clip entero; no hay conversión en tiempo real mientras se graba.
43. Resuelto en 1.10.0-alpha.1: el permiso de cada voz se guarda con ella y se pregunta una sola vez.
44. Web: al pulsar "Empezar" en el primer arranque, la consola del navegador muestra "AudioContext is closed" (se reabre el audio con la frecuencia elegida). Pasa desde la 0.4 (comprobado también en la 0.5 publicada y en la 0.6); el audio funciona después. Sin corregir.

## Entrenamiento de voz (v0.6)
45. **Sin probar con una voz real**: se entrenó solo con voces sintéticas y pocas épocas. Que el procedimiento es el de RVC v2 está comprobado pieza a pieza (los preentrenados cargan sin diferencias, la pérdida baja, la exportación funciona en la conversión), pero la calidad de un modelo entrenado con grabaciones reales no.
46. **En CPU es lento**: unos 5–6 s por paso de 4 trozos con 4 núcleos; con 10 minutos de voz, unas 4–5 min por época (100 épocas ≈ 7–8 h). En Windows todavía no se instala PyTorch con GPU NVIDIA. Se puede pausar y seguir otro día.
47. Sin probar en Windows real (rutas largas, antivirus, suspensión del equipo a mitad de entrenamiento).
48. El punto de control ocupa unos 1,3 GB por entrenamiento (pesos de 32 bits y estado del optimizador, necesarios para reanudar exactamente). Se borra con "Empezar de cero" o al volver a preparar el dataset; no hay todavía botón para borrar un entrenamiento entero (se puede borrar su carpeta).
49. "Detener" pierde lo entrenado desde el último punto de control (cada N épocas, ajustable); "Pausar" no pierde nada.
50. Para cambiar el tamaño de lote hay que empezar de cero (el punto de control guarda el orden de los lotes).
51. La primera vez que se entrena a una frecuencia se descargan unos 215 MB de modelos preentrenados (Hugging Face, licencia MIT); sin internet en ese momento no se puede empezar.
52. "Añadir archivos/carpeta" usa el diálogo del sistema; en Linux sin zenity no hay diálogo (se pueden copiar WAV a la carpeta `fuentes/` del entrenamiento, que la app lista).

## SURGE TUNE (v0.7)
50. **Sin probar con voces reales**: solo con voces sintéticas (armónicos, vibrato, legato). Respiraciones, consonantes sonoras, voz rota o mucha reverb pueden detectarse peor.
51. Solo voces solas (monofónicas). Un acorde, un coro o una mezcla no se afinan bien.
52. El efecto Afinación automática añade 36 ms (a 48 kHz) que se compensan en la reproducción y la exportación, pero **no al grabar**: la monitorización de la entrada no pasa por los efectos.
53. Compensación de latencia: solo en las inserciones de pista. Un envío a un bus que tenga el efecto no se compensa (el efecto es para pistas de voz).
54. Desplazamientos grandes (más de ~5 semitonos) cambian el timbre (efecto "ardilla" o voz grave): no hay corrección de formantes independiente.
55. El nivel puede variar hasta ±1,3 dB en notas desplazadas (comprobado con voces sintéticas).
56. El editor no cambia la duración ni el inicio o final de las notas, ni divide o une notas.
57. Cada edición guarda en memoria una versión afinada (se liberan las viejas a partir de 6 sin usar; deshacer hasta ellas las vuelve a calcular).

## Restauración, letras y separación (v0.8)
58. **Sin probar con grabaciones reales** de ruido, clics o saturación: solo con voces y ruidos sintéticos.
59. Reducción de ruido por sustracción espectral: con cantidades altas (más de ~15 dB) o sensibilidad alta puede dejar "ruido musical" (pitidos sueltos) y apagar consonantes. El perfil automático supone que hay partes sin voz; si todo el clip tiene voz, usa un tramo de ruido solo (bucle).
60. Reparar saturación es prudente: en voces sintéticas recortadas al 130 % baja el error 19 dB, y en promedio ~10 dB sobre 36 voces de prueba, pero en voces brillantes con recorte leve puede empeorar un poco (hasta 4 dB peor en el peor caso medido). Escúchalo con A/B antes de quedártelo.
61. Quitar clics deja pasar los "clics" de más de 2 ms (se tratan como ataques) y puede confundir golpes muy secos de percusión con clics: es para voces.
62. Un clip afinado con SURGE TUNE no deja cambiar su restauración: hay que quitar la afinación, restaurar y volver a afinar.
63. Letras: **transcripción automática PENDIENTE** (hay que escribirla o importarla). Los tiempos son por verso, no por palabra. Al exportar, el título `[ti:]` es el nombre del proyecto.
64. Separar pistas solo funciona en la app de escritorio y necesita el motor de IA de Voice Lab. En CPU tarda unos 0,4 s por segundo de audio (medido en 4 núcleos); sin probar con GPU.
65. **Licencia de los pesos de HTDemucs no clara**: el autor de Demucs indica que parte de los datos de entrenamiento (MUSDB) solo se podían usar para investigación. El programa no incluye el modelo; avisa antes de descargarlo. Antes de publicar o vender música con pistas separadas, comprueba los derechos.
66. Separación comprobada con habla real (LibriSpeech) mezclada con bajo y batería sintéticos, no con canciones reales; una voz sintética (tono fijo) la trata como instrumento ("otros").
67. Los archivos de las pistas separadas de un proyecto sin guardar van a `Proyectos/Pistas separadas`; al guardar el proyecto se copian como el resto del audio importado solo si está activado "Copiar audio importado al proyecto al guardar".

## Piano roll, MIDI, instrumentos y VST3 (v0.9)
68. Resuelto en 1.10.0-alpha.1: al cambiar el tempo, las notas y los clips se mueven con los compases (`docs/EDITING.md`).
69. Las notas tocadas con el teclado del ordenador mientras se graba quedan con un error de unos ±16 ms (un fotograma de la interfaz) más la latencia de salida, que no se compensa. Durante la cuenta previa las notas en vivo no suenan.
70. Importar `.mid`: los cambios de tempo del archivo se ignoran (se usa el tempo del proyecto); formato 2 no se admite; controladores (pedal, pitch bend, cambios de programa) se descartan.
71. **Entrada MIDI por hardware PENDIENTE** (teclados USB): solo teclado del ordenador y ratón.
72. **VST3: la ventana propia del plugin PENDIENTE**; se usa un editor genérico con todos sus parámetros. Plugins que solo se manejan desde su ventana (sin parámetros publicados) no se pueden ajustar.
73. **VST3 de instrumento PENDIENTE**: aparecen en la lista pero desactivados. Solo efectos.
74. **Los plugins se ejecutan dentro de la app**: un plugin defectuoso puede cerrar SURGE STUDIO AI (el autoguardado de recuperación sigue funcionando). Por eso se avisa antes de cargar uno y la búsqueda no los ejecuta.
75. **VST3 sin probar en Windows real** y sin probar con plugins comerciales: comprobado en Linux con el plugin de prueba propio y dos ejemplos de Steinberg (AGain y ADelay). En Windows solo se ha comprobado que compila y que el plugin de prueba exporta sus funciones.
76. Con el transporte parado, mover un parámetro de un plugin no se oye hasta reproducir (el plugin recibe los cambios al procesar). El valor sí se guarda.
77. El diálogo de exportación estima en 2 s la cola de un plugin; la exportación real usa la que el plugin declara (hasta 30 s).
78. La "Cadena de voz básica" aparece también en el menú "+ FX" de las pistas de instrumento.
79. En la web no hay plugins VST3 (no se pueden cargar bibliotecas nativas en el navegador).

## Mastering, MP3, SURGE PRODUCER e instalador (v1.0)
80. El mastering automático es una ayuda con reglas fijas (sonoridad, techo, pendiente tonal y compresión suave), no un ingeniero: no corrige una mezcla desequilibrada ni decide el carácter. Revisa siempre el resultado con A/B.
81. Con un limitador true peak en el master o en un bus, al empezar a reproducir o al saltar con el cursor los primeros ~2 ms salen en silencio (la anticipación se llena). La exportación no lo tiene (se ceba antes de empezar).
82. El MP3 sube algo los picos al codificar (en una prueba, −1,02 dBTP en la mezcla y −0,77 dBFS releído). Por eso el techo por defecto del mastering es −1 dBTP; con techos más altos el diálogo avisa. Desde la 1.13.0-alpha.1 el MP3 se vuelve a abrir al terminar y, si su pico pasa de 0 dBFS y el de la canción no, se escribe otra vez un poco más bajo: en ese caso queda unas décimas por debajo de lo que dice el volumen elegido.
83. MP3: en Linux usa la `libmp3lame` del sistema (paquete `libmp3lame0`). En la web (desde la 1.13.0-alpha.1) el codificador se baja al abrir el estudio: sin conexión en ese momento, no hay MP3 hasta que vuelva.
84. SURGE PRODUCER entiende con reglas propias (1.12): una petición muy rebuscada, o que mezcla muchas cosas en una frase larga, puede no entenderla; entonces lo dice y pregunta. Conectar un **modelo de lenguaje externo** (opcional, con clave propia y sin enviar audio) está **PENDIENTE**.
85. Resuelto en 1.1.0-alpha.1: Ctrl+Alt+Z deshace el proyecto también mientras escribes (Ctrl+Z sigue siendo del texto).
86. La mezcla automática solo ajusta volumen, panorama de dobles/armonías, cadena de voz y reverb; no toca el EQ ni la compresión de las pistas que ya tienen efectos. Ningún fader pasa de +6 dB: si una voz está grabada muy baja, baja la música, y el mastering pone el volumen final. Si dos pistas ya se tapan por su contenido (una guitarra en la zona de la voz), el volumen no siempre basta: la escucha lo avisa.
87. **Instalador sin firma digital**: Windows SmartScreen avisará ("Más información" > "Ejecutar de todas formas"). Firmarlo requiere un certificado de pago (decisión del propietario). El instalador no se ha probado en un Windows real (ver `DEVELOPMENT_STATE.md`).

## Desarrollo 2.0 (1.1.0-alpha.1)
88. **Voice Lab en GPU sin probar en una GPU real.** El entorno de desarrollo no tiene GPU: la precisión mixta, la acumulación y la recuperación de falta de memoria se han probado en CPU y con fallos de memoria simulados.
89. El motor GPU para Windows (PyTorch 2.16.0 con CUDA 13.2) solo admite tarjetas NVIDIA con capacidad CUDA 7.5 o superior (GTX 16xx, RTX 20xx y posteriores) y un driver compatible con CUDA 13.2; las GTX 10xx y anteriores deben usar la CPU (la app lo detecta y lo dice). Descarga unos 2,3 GB. Sin probar en Windows real.
90. La detección de tarjetas por DXGI y el nombre de Windows 10/11 solo están compilados, no ejecutados en Windows.
91. En Linux sin controlador NVIDIA propietario el nombre de la tarjeta puede salir como "AMD/Intel/NVIDIA (sin nombre)" y sin memoria.
92. Algunas ventanas secundarias todavía usan colores fijos de marca (naranja de SURGE PRODUCER en tarjetas, colores de pista): se leen en todos los temas pero no siguen el acento.

## Producción vocal inteligente (1.2.0-alpha.1)
93. El análisis de la voz y la cadena por estilo son **reglas propias sobre medidas** (DSP), no un modelo entrenado: no saben si la interpretación es buena ni qué sonido buscas. Escucha siempre con A/B.
94. Solo se ha probado con **tomas sintéticas** (notas, eses, respiraciones, golpes y recortes generados). Con voces reales los umbrales de eses, respiraciones y golpes de aire pueden fallar; falta probar con grabaciones reales (p. ej. "DA OTRA VUELTA", en el ordenador del propietario).
95. La dinámica medida solo cuenta las partes cantadas; si todas las frases tienen el mismo nivel el compresor apenas la cambia (e incluso puede subir un poco con la ganancia de salida).
96. Si la toma tiene recortes, la cadena puede dejar picos por encima de 0 dBTP en la pista (antes del fader). La mezcla interna no recorta y el mastering los baja al exportar; la ventana lo avisa. Lo correcto es regrabar o reparar el recorte.
97. Con "Sustituir los efectos de la pista" se quitan los efectos SURGE que tuviera la pista (se puede deshacer). Los plugins VST3 se quedan, pero la comprobación antes/después no los incluye.
98. Las armonías se calculan moviendo la misma toma (PSOLA): suenan a la misma persona y, con saltos grandes (quinta, octava), el timbre cambia algo. Las consonantes y las eses no cambian de tono. Solo se han probado con tomas sintéticas.
99. Los dobles son la misma toma con un retardo variable (ADT): engordan la voz pero no tienen las diferencias de una segunda toma cantada de verdad.
100. ASIO no está incluido (licencia del SDK de Steinberg, decisión del propietario). En Windows se graba con WASAPI en modo compartido: la latencia depende del sistema y hay que medirla.
101. La entrada de cada pista se elige por canales de la interfaz; no hay nombres de entrada del controlador ni rutas guardadas por interfaz. Si se cambia a una interfaz con menos canales, la pista graba el último canal que exista.
102. El pinchazo no cambia en mitad de la grabación: si se mueve la región mientras se graba, vale la de cuando se pulsó Grabar.
103. El comping corta en los puntos exactos que se arrastran (con el ajuste a la rejilla activo): no busca cruces por cero ni silencios. El fundido cruzado es fijo de 10 ms.
104. Las entradas de más de 2 canales solo se han probado con una tarjeta virtual de PulseAudio, no con una interfaz real ni en Windows.

## Mezcla (1.5.0-alpha.1)
105. La automatización de parámetros solo está en las **pistas** (volumen, panorama y efectos SURGE de la pista). Los buses, el master y los plugins VST3 no se automatizan todavía, ni los selectores (tipo de saturación, sobremuestreo).
106. Los parámetros automatizados se aplican cada 32 muestras y pasan por el suavizado del efecto (30 ms): un cambio brusco tarda unos 30 ms en llegar. El panorama sigue la curva con 5 ms de suavizado.
107. El sidechain escucha a **una pista** (no a un bus ni a una entrada externa). Si hay más de 16 pistas distintas haciendo de fuente, las demás se ignoran.
108. El sidechain no compensa la latencia de la pista fuente: si el bombo lleva efectos con latencia (afinación, limitador true peak, saturación), el compresor reacciona ese tiempo tarde.
109. La saturación añade 46 muestras de latencia (~1 ms a 48 kHz) en los tres modos: está compensada en la mezcla y al exportar, pero se nota al monitorizar en directo con ella puesta.
110. Con el recorte duro ("Dura") el sobremuestreo reduce el aliasing pero no lo quita del todo (−45 dB en 4x): la curva genera armónicos muy altos.
111. Los preajustes guardan solo parámetros. Un preajuste de un plugin VST3 solo se aplica al mismo plugin; si el plugin no está instalado, la cadena carga el efecto sin sonido (como al abrir un proyecto).
112. Los proyectos que usan bus a bus, sidechain o automatización de parámetros se guardan en el formato 5: las versiones anteriores a la 1.5 no los abren.

## Producer AI (1.6.0-alpha.1)
113. La calidad de los planes del modelo local depende del modelo: con Qwen2.5 1,5B acierta 1 de 8 peticiones de prueba; con 3B, 5 de 8 (y 2 a medias). Se equivoca de pista o añade pasos que no se pidieron. Por eso los planes del modelo siempre se confirman: revísalos antes de ejecutar.
114. En CPU un modelo de 3B tarda de 6 a 30 s por petición (90 s en la prueba con la interfaz compartiendo CPU). Con GPU debería ser mucho más rápido, pero no se ha probado.
115. Solo se ha probado con llama.cpp server. Ollama y LM Studio usan la misma API pero no se han probado; si su versión no admite el esquema de respuesta, se cae a JSON simple (menos restringido). El servidor de llama-cpp-python 0.3.38 se cae con el esquema (fallo suyo de la gramática): SURGE avisa de que el servidor ha cerrado la conexión.
116. El modelo ve el proyecto tal como estaba al preguntar; el plan se valida con el proyecto de cuando contesta. Si mientras piensa borras o renombras una pista, ese paso se rechaza.
117. El modelo no recuerda la conversación: cada petición va sola (no se envía el historial).
118. La lista de herramientas no cubre todos los comandos de la paleta (automatización, sidechain, preajustes, edición de clips, MIDI...): lo que no está, el modelo no lo puede hacer; el motor de reglas tampoco lo cubre todo.
119. El proveedor externo por internet (con clave propia) no existe: sigue desactivado y sin código.
120. En la versión web no hay modelo local.

## Composición (1.7.0-alpha.1)
121. Son reglas, no un modelo entrenado: no aprende de tu música ni imita a un artista. Las melodías son correctas (escala, acordes, frases) pero sencillas y no piensan en una letra.
122. SURGE Drums es síntesis (estilo caja de ritmos), no muestras: no suena a batería acústica. No hay volumen ni salida por pieza; para eso, pon cada pieza en su propia pista.
123. Los acordes van siempre a 4 voces y el registro de la disposición se limita a 3 octavas.
124. En compases que no son de 4/4 los patrones de batería y el tresillo se recortan al compás (no hay ritmos propios de 3/4 o 6/8).
125. "Sustituir lo último generado" solo recuerda lo creado en esta sesión de la ventana: al reabrir el proyecto añade otro clip.
126. Resuelto en 1.12.0-alpha.1: SURGE PRODUCER entiende una progresión escrita con comas ("I, V, vi, IV").
127. Con el modelo local, el de 3B acierta el tipo de parte pero se equivoca a menudo en el ritmo o añade pasos: revisa el plan antes de ejecutarlo.
128. Los nombres de los acordes en español usan siempre la misma grafía (Do#, Mib, Fa#, Lab, Sib) aunque la tonalidad pida otra (Re bemol en lugar de Do#).
129. Los proyectos que importaron percusión MIDI antes de la 1.7 la siguen teniendo en un SURGE Synth: cambia el instrumento a SURGE Drums en el Inspector.

## Edición inteligente (1.8.0-alpha.1)
130. Quitar silencios y respiraciones parte el clip en trozos (no hay ganancia dentro de un clip): muchos trozos en una toma larga. Se pueden unir otra vez con Ctrl+Z o consolidando la pista.
131. Las respiraciones se buscan con reglas (sin tono, 120-900 ms, entre el ruido y la voz). Una "s" larga o un susurro pueden contar como respiración y una respiración muy fuerte puede no contar: mira la vista previa antes.
132. Alinear crea un audio nuevo para todo el clip, aunque solo cambien unas sílabas. Corrige hasta el "desfase máximo" (120 ms por defecto); el error que queda está acotado a ~5 ms (tolerancia de WSOLA). Si el doble canta otra letra o notas muy distintas, el resultado puede ser peor: escúchalo y deshaz.
133. Los clips afinados (SURGE TUNE) o restaurados no se alinean: quita antes la afinación o la restauración. Los clips con varias tomas no se dividen (romperían el comping).
134. Las acciones en segundo plano (respiraciones, alinear) de un plan de SURGE PRODUCER se deshacen cada una por su lado, no con el resto del plan.
135. La cuantización de golpes mueve trozos de clip, no estira el audio: con un golpe muy lejos de la rejilla quedan huecos (se rellenan alargando el trozo anterior si su audio lo permite).

## Inicio, playlist y mezclador 2.0 (1.8.0-alpha.2)
136. La sonoridad en directo mide lo que sale del master antes del metrónomo y de la escucha de la entrada. La integrada empieza en "Reiniciar"; reproducir partes sueltas o repetir el bucle cuenta todo lo que suena. Para la medida final de la canción, la de la exportación.
137. La integrada en directo decide la compuerta relativa con una resolución de 0,05 LU (histograma sin memoria dinámica en el hilo de audio): puede diferir de la exportación en centésimas.
138. Las plantillas no traen audio ni muestras, solo la estructura. En un proyecto con pistas no se aplican (hay que crear uno nuevo).
139. En la pantalla de inicio, "hace cuánto" es la fecha de modificación del archivo .surge (guardar sin cambios también la actualiza).

## Optimización y distribución (1.9.0-alpha.1)
140. Las medidas de rendimiento (docs/PERFORMANCE.md) son de un contenedor Linux con CPU virtual, no de Windows ni del PC del propietario. `surge_bench.exe` está en un zip aparte para medir allí.
141. La saturación con sobremuestreo sigue siendo el efecto más caro (la `tanh` por muestra); no se ha cambiado la curva para no cambiar el sonido.
142. El instalador nuevo no se ha podido ejecutar: no hay Windows y Wine no arranca en el contenedor. Se ha comprobado que contiene exactamente lo mismo que el portable más el desinstalador, y la lógica de actualizar/desinstalar está en `tools/installer/surge.nsi` y `tools/test_installer.sh`, sin ejecutar.
143. El aviso de versiones nuevas solo funciona en Windows y solo consulta legendcourt.com. Mientras el propietario no publique `surge/version.json`, "Comprobar ahora" dirá que la web respondió 404.
144. El instalador sigue sin firma digital: SmartScreen avisará al descargarlo.

## Voces, importación y edición (1.10.0-alpha.1)
145. Nadie ha escuchado todavía las voces nuevas: las mejoras están medidas con señales propias (`docs/VOICE_LAB.md`), no con oídos.
146. El modo natural sube unos 2 cents el error de tono al cantar. El estilo «Clásico» sigue siendo el RVC de siempre.
147. Entrenar en CPU son horas. Los tiempos con una tarjeta NVIDIA no se han podido medir. El recorrido entero (canción con música, limpiar, elegir, entrenar, guardar y convertir) está probado con el Python de Windows en Wine y con el procesador; con una tarjeta de verdad, no.
148. Separar personas por el sonido de su voz falla con dos voces muy parecidas o con mucha música: por eso pregunta y deja escuchar muestras.
     Medido con señales de prueba: dos personas del mismo sexo se juntan sin avisar en el 5 % de los casos con audio limpio y el 12 % con ruido y otro vídeo; cuando hablan dos a la vez, se cuela cerca de la mitad de esas frases.
     En canciones no puede saber si dos grupos de frases son la misma persona en otro tono o una colaboración (medido con tres cantantes de un banco público: las distancias se solapan del todo). Vienen todos marcados y decide la persona, de oído.
     Pausar mientras se separa la música puede tardar unos 20 segundos (cancelar es inmediato). El tiempo que anuncia al principio se queda largo a propósito.
149. Audio desde enlaces: en un Windows real bajaba la canción entera y se quedaba parado al abrirla (arreglado en la 1.14; repetido y comprobado con el Python de Windows en Wine, contra un servidor propio). Falta confirmarlo en Windows real de principio a fin. YouTube cambia cada pocas semanas y puede dejar de funcionar hasta actualizar la herramienta (`docs/LINKS.md`).
150. M4A, OGG, WMA y vídeos se abren con lo que trae Windows; sin probar allí. En Linux hacen falta las herramientas de enlaces.
151. Al poner el primer efecto en una pista que mezcla clips mono y estéreo, los clips mono suben 3 dB: sin efectos cada clip usa su ley de panorama y con efectos la pista entera usa la de estéreo. Viene de la 1.0
     y no se ha cambiado para no alterar las canciones ya mezcladas.
152. El tempo de un audio se detecta bien si hay golpes claros. A veces lo cuenta a la mitad o al doble (una balada a 68, a 136): se corrige escribiendo el otro, y el audio no cambia. Con voz sola o ambientes puede no salir: entonces lo pregunta. El golpe en que se apoya una voz se busca aparte: con las 14 voces hechas con el programa acierta; con voces de personas no se ha probado. Con dos de ellas (un corrido) el tempo no sale, y lo pregunta.
153. Estirar mucho (más del doble o menos de la mitad) se nota. Para ritmos usa «Ritmo»; para voces, «Voz».
154. Una voz terminada se mejora volviendo a entrenar desde el principio, no desde la anterior. La anterior se guarda, pero no se aprovecha para ir más rápido.

## Instrumentales, canciones cantadas y web (1.11.0-alpha.1)
155. Nadie ha escuchado todavía las instrumentales ni las canciones cantadas: están medidas (volumen, choques, acentos, afinación, palabras que entiende un reconocedor), no oídas. Corrido y balada son las instrumentales
     más flojas; boom bap, las canciones más flojas (75 % de los acentos en parte fuerte, frente al 94 % de media).
156. La voz entrenada se entiende un poco peor que la voz guía: pierde de 2 a 5 palabras más de cada cien, casi siempre por una «r». Se avisa si la canción queda muy fuera de lo que practicó esa voz.
157. Cantar en la CPU tarda alrededor de 1,1 s por segundo de voz, o más si el ordenador está ocupado. Sin probar en Windows ni con tarjeta gráfica.
158. La letra la pone la persona: SURGE no escribe letras. Está pensado para español; una letra entera en inglés no se canta bien.
159. Una canción cantada a la que se le quitan, repiten o mueven partes con las herramientas de tiempo suena bien, pero no se puede cambiar (otro estilo, otra letra, otra voz) sin que vuelva a la forma de su letra: lo pregunta antes. Los versos que siguen en su sitio sí se pueden volver a cantar sueltos. Los puntos de automatización de volumen de las voces no se mueven con ellas.
160. Cambiar el tempo del proyecto estira las voces ya cantadas. Si suena raro, se pueden cantar otra vez a ese tempo. No hay cambios de tempo ni de tono a mitad de canción.
161. Al rehacer entera la música de una canción («más triste», otro estilo) se pierde el volumen dibujado en sus pistas, por ejemplo la batería callada en los versos. Al cambiar de tono o de tempo, no.
     Si una estrofa que se quitó vuelve con otros acordes u otros compases, no recupera su melodía; tu voz sigue guardada en «Versos quitados».
162. Versión web: el tope de memoria del navegador es de 2 GB. Una canción con unas dos horas de audio en total no cabe. En la web no hay plugins ni nada de lo que necesita el motor de voz: enlaces, entrenar, convertir y separar pistas.
163. Versión web: Safari puede borrar lo guardado si pasan siete días sin entrar, salvo que la app esté en la pantalla de inicio. Conviene descargar los proyectos. Sin probar en Safari, Firefox ni un móvil de verdad.
164. Versión web: un M4A dentro de un ZIP no se puede abrir; suelto, sí. Los audios que no son WAV, AIFF, FLAC o MP3 se guardan convertidos a WAV de 24 bits.
165. Versión web: en un móvil la memoria se acaba antes. Una canción con doce audios de tres minutos ocupa unos 1,4 GB (medido en Chromium emulando un iPhone; en uno de verdad, sin probar) y el teléfono puede cerrar la página. Desde la 1.13.0-alpha.1 avisa al pasar de unos 15 minutos de audio estéreo y guarda una copia a los cuatro segundos de cada cambio, así que al volver a entrar se recupera; que la canción ocupe menos queda para la 1.14.
166. Versión web: el sonido y el dibujo comparten hilo. En un equipo lento, o sin tarjeta gráfica, puede haber tirones al reproducir (en las pruebas, sin gráfica y con ocho pistas, un 14 % del tiempo). Subir el búfer a 4096 ayuda.
     Una canción de la 1.0 que mezcla frecuencias (un audio de 48 kHz en un proyecto de 44,1) suena algo más brillante desde la 1.13: el conversor de ahora no se come los agudos (+1,4 dB entre 8 y 16 kHz, medido).

## El asistente que escucha (1.12.0-alpha.1)
167. Lo que dice al escuchar una canción sale de medidas y reglas, no de un oído. Están probadas con canciones hechas con el programa y con fallos puestos a propósito, no con discos comerciales ni con técnicos: si algo te suena bien, hazte caso a ti.
168. Escuchar tarda: oye la canción entera, y las tomas de voz aparte. En el equipo de desarrollo (cuatro núcleos compartidos), una canción de 53 segundos con 16 pistas tardó unos 20. En la web, más, pero se puede seguir trabajando.
169. Si en un móvil se pierde parte de la música, avisa pero no dice qué pista es ni puede arreglarlo: casi siempre es un audio con los dos lados en contra.
170. Un hueco en silencio de más de dos segundos y medio se señala aunque esté puesto a propósito.

## Voces entrenadas (1.15.0-alpha.1)
171. La limpieza nueva de la voz (dos redes) no se ha probado con ninguna tarjeta gráfica ni en un Windows real: solo con el procesador de un Linux de cuatro núcleos, donde cada red tarda unas dos veces lo que dura el audio. En un ordenador sin tarjeta, una canción puede llevar más de diez minutos; la ligera sigue disponible.
172. La mejora de la limpieza está medida con seis canciones hechas a propósito (voz seca conocida, con reverb, eco, dobles, máster y compresión), no con discos comerciales. Dos voces principales cantando a la vez en el centro no las separa ninguna de las dos.
173. En canciones, los grupos de frases que no caben en la lista van con el que más se les parece. Si quitas una colaboración, alguna frase suelta suya puede quedarse dentro, o alguna tuya fuera.

## Cantar a su manera (1.16.0-alpha.1)
174. Cómo canta la persona está medido con cinco cantantes de escuela, en inglés e italiano, y con habla en español. Con cantantes de trap, reggaetón o rap de verdad, o con Auto-Tune puesto en las canciones, no se
     ha comprobado. Tampoco lo ha juzgado nadie de oído.
175. Copia la manera, no distingue a una persona de otra que cante parecido. Si canta recto, en pop y balada casi no se nota; en trap y reggaetón, sí.
176. Si las canciones con las que se entrenó llevan mucha reverb, los finales que caen y lo que tarda en coger las notas salen más flojos de lo que son.
177. El vibrato tiene un tope por género: el de quien canta baladas, en un trap va más recogido. No se copia desafinar mucho ni ir muy por detrás del pulso.
178. Con menos de un minuto cantado pesa más la manera del estilo que la suya. De quien solo rapea no se sabe cómo canta: se usan su altura, su velocidad y cómo mueve la voz al hablar.
179. Una canción hecha con la 1.16 y guardada después con una versión anterior pierde la manera de cantar de esa persona. Sus notas y lo cantado siguen ahí.

## Ritmo de la persona (1.18.0-alpha.2)
180. Quien entra con mucha carrerilla, o dice pocas sílabas con muchos huecos, se parece menos a sí mismo de lo que se busca: queda a 0,27 y 0,24 de su ritmo, y el objetivo de la prueba `ritmo_se_parece_mucho_mas_a_la_persona` es 0,25 y un 30 % menos que con el del estilo.
181. Con otra semilla, algunas voces repiten el mismo ritmo en más de un tercio de los versos (`ritmo_no_sale_siempre_la_misma_frase`).
182. El asistente no entiende todavía cuatro frases sobre el ritmo que llevan «copiar», como «no copies su ritmo» (`producer_frases`, `producer_ritmo.tsv`). Con «con su ritmo» y «con el ritmo del estilo», sí.
