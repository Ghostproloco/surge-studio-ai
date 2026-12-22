# Audio desde enlaces (v1.10)

Pegar uno o varios enlaces, bajar su audio en WAV o MP3 y usarlo en la canción o para entrenar una voz. Solo en la app de escritorio. Pensado
para vídeos propios o con permiso de su dueño. Todo ocurre en el equipo: no se sube audio a ningún sitio.

## Qué hace la persona
1. **Audio desde enlaces**, en la pantalla de inicio o en el menú principal (o Ctrl+K y «enlaces»). La primera vez se instalan las herramientas: 91 MB de pypi.org, 242 MB en disco.
2. Pega los enlaces, juntos o de uno en uno. Una lista de reproducción enseña sus vídeos para marcar los que se quieren.
3. Dice **de quién es el audio**: suyo, con permiso por escrito o con licencia abierta. Sin eso no se baja nada, ni se visita la web.
4. Elige WAV o MP3 y, si quiere, la voz sola, la música sola o la voz sin ruido (con el separador del programa, en su ordenador).
5. Escucha cada uno y lo lleva a la canción o al entrenamiento de una voz.

Junto al audio quedan el archivo original y una ficha `.json` con de dónde salió, cuándo, la declaración de derechos y la huella del original.
**La declaración del audio no sustituye al permiso de la voz**: entrenar una voz pide el suyo aparte (`docs/VOICE_LAB.md`).

## Cómo está hecho
- `services/media/links.{h,cpp}`: la lista de enlaces, sus estados y lo que dice el trabajador. Sin interfaz; con pruebas.
- `ui/links/links_panel.cpp`: la ventana y las piezas que comparte con la de entrenar.
- `ai/worker/surge_voice/links*.py`, `media.py`, `commands_links.py`: órdenes `links-check`, `links-info`, `links-get`, `links-clean` y `media-decode`.
- Cada vídeo se baja en un **proceso aparte**: si la web se cuelga se corta en seco, y un archivo dañado no tumba la lista. Ese proceso no puede lanzar
  programas (salvo el motor de JavaScript del entorno) ni conectar con el equipo o la red de casa, y tiene un tope de memoria.
- **No se salta nada**: ni DRM, ni pago, ni socios, ni región, ni edad, ni privados. No usa cuentas ni cookies.
- Si se corta la conexión, sigue desde el mismo byte. Si la web cambió el archivo, baja la versión nueva entera.
- El WAV conserva la frecuencia del original. Siempre se dejan 200 MB libres en el disco.
- Paquetes y licencias: `LICENSES.md`. Versiones y huellas: `ai/worker/requirements-enlaces.txt`.

## Cuando YouTube cambia
Pasa cada pocas semanas. Si un enlace falla por eso, la ventana ofrece actualizar la herramienta (unos 3 MB), la prueba y, si algo no encaja, vuelve a la versión anterior.
Nunca se actualiza sola.

## Comprobado y sin comprobar
- 135 pruebas automáticas contra una web local de mentira que corta, miente, hincha páginas y cambia archivos a medias (Python 3.12, 3.13 y 3.14 en Linux).
- En la app (Linux): instalar las herramientas, pegar, bajar siete enlaces, cancelar uno, escuchar y llevar uno a la canción.
- **YouTube de verdad: sin probar.** Desde el entorno de desarrollo no se puede entrar. La prueba para el ordenador del propietario está en `docs/WINDOWS_TEST_PLAN.md`.
- **Windows: sin probar.** Solo se ha comprobado que existen los paquetes para Windows x64.

## Límites
- Las condiciones de YouTube no dejan bajar vídeos con otros programas sin autorización de YouTube y, si toca, del dueño. Usarlo con YouTube es decisión de la empresa. Los vídeos
  propios también se bajan desde YouTube Studio y se añaden como archivo.
- Un audio de 3 horas en estéreo son 4 GB de WAV: el tope de minutos se cambia en la ventana.
- Más de dos canales se mezclan a estéreo.
