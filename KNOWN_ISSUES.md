# Problemas conocidos (v0.1)

1. **Sin probar en Windows real ni con tarjeta de sonido real.** Es la primera prueba que hay que hacer.
2. El ejecutable no está firmado: Windows SmartScreen avisará la primera vez.
3. El master no lleva limitador por defecto: si la suma pasa de 0 dBFS, el WAV PCM sale recortado.
   La app lo avisa en rojo en el informe de exportación. Solución: bajar el master, activar Normalizar
   o (desde la 0.4) poner un Limitador en el master.
4. Remuestreo al importar con el filtro lineal de miniaudio (orden 8): correcto para trabajar,
   no de calidad de masterización. Un original que ya llega a 0 dBFS puede superar ligeramente 0 dBFS tras remuestrear.
5. Guardar un proyecto sin título lo guarda como "Proyecto sin titulo" en la carpeta de proyectos
   (sin preguntar nombre). Usa "Guardar como..." para elegir nombre.
6. Si el sistema no tiene diálogo nativo (Linux sin zenity), se pide la ruta escrita o se usa el Navegador.
7. Textos de la interfaz sin tildes en algunos sitios (se completarán al pasar a archivos de traducción).
8. Las pistas por separado se exportan siempre con la duración completa del rango (alineadas), incluso si la pista es corta.
9. ASIO no disponible (licencia de Steinberg pendiente de decisión). WASAPI compartido sí.
10. Grabación, efectos, afinación, conversión y entrenamiento de voz: pendientes (aparecen marcados en la app).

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
27. La saturación no usa sobremuestreo: con mucha saturación y agudos fuertes aparece aliasing (armónicos que se reflejan por debajo de la frecuencia de Nyquist).
28. El limitador no tiene anticipación (0 muestras de latencia): garantiza el techo de **pico de muestra**, no de true peak, y con transitorios muy rápidos recorta de golpe (puede distorsionar un poco). Para entregar a plataformas, revisa el True Peak del informe de exportación.
29. La reverb es algorítmica (red de filtros peine y pasatodo con la afinación pública de Freeverb), con la entrada sumada a mono. No hay reverbs de convolución.
30. Los parámetros de los efectos no se pueden automatizar todavía; no hay sidechain; los buses salen siempre al master (sin bus a bus); no hay preajustes guardados por el usuario.
31. Las colas de reverb y delay se vacían al empezar a reproducir; si se salta a otra posición con la reproducción en marcha, la cola sigue sonando sobre la nueva posición.
32. Cambiar la sincronía del delay (o el tempo) cambia el tiempo de golpe: puede oírse un pequeño salto en los ecos.
33. Exportar pistas por separado: cada archivo lleva su pista con sus efectos y los retornos de los buses a los que envía; los buses no tienen archivo propio.
34. Un proyecto que usa efectos, envíos o buses se guarda en el formato 2: la versión 0.3 no lo abre (avisa de versión no compatible).
35. Rendimiento medido en el contenedor de desarrollo (Xeon 2,1 GHz, un núcleo): 32 pistas con 5 efectos cada una, 2 buses con reverb y delay y 3 efectos en el master = 17,5 % de un núcleo (5,7 veces tiempo real). En la web (WebAssembly, sin hilos) cuesta más; sin medir en móviles reales.
