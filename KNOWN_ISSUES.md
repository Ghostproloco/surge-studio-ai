# Problemas conocidos (v0.1)

1. **Sin probar en Windows real ni con tarjeta de sonido real.** Es la primera prueba que hay que hacer.
2. El ejecutable no está firmado: Windows SmartScreen avisará la primera vez.
3. No hay limitador en el master: si la suma pasa de 0 dBFS, el WAV PCM sale recortado.
   La app lo avisa en rojo en el informe de exportación. Solución: bajar el master o activar Normalizar.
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
