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
