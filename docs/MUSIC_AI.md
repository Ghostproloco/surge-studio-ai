# IA de música («Que suene de verdad»)

SURGE compone la instrumental con reglas propias (tempo, acordes, partes, melodía y mezcla). La IA de música la vuelve a **tocar** con sonido
de producción, en el ordenador de la persona. No sustituye a SURGE: sigue lo que ha compuesto y sus pistas se quedan debajo, calladas, con sus notas.

- Va **aparte de las voces**: otra carpeta, otro Python y otros archivos. Instalar o quitar una no toca la otra.
- **Nada sale del ordenador.** La red se baja una vez, de la página de sus autores; después funciona sin internet.
- Solo se instala si la persona pulsa «Instalar», después de leer qué se baja, cuánto ocupa y con qué licencia.
- En la versión web y en el móvil no está: pide varios gigas de memoria y, para ir rápida, una tarjeta NVIDIA.

## Qué red es

**ACE-Step 1.5**, licencia **MIT** (<https://huggingface.co/ACE-Music/Ace-Step1.5>). Sus autores dicen que se entrenó con música con licencia, de
dominio público y hecha por ordenador, y que lo que toca se puede vender. SURGE no ha comprobado esa afirmación por su cuenta.

| Red | Se baja | Tarjeta | Para qué |
|---|---|---|---|
| Normal (2.400 millones de parámetros) | 6,3 GB | 6 GB | La de siempre |
| Grande (4.200 millones) | 11,5 GB | 12 GB | Suena mejor |
| Planificador (1.700 millones) | 3,7 GB | 6 GB | Crear desde cero, sin base (en el motor; todavía sin botón) |

Con el PyTorch de NVIDIA hay que sumar unos 3 GB; con el del procesador, 0,4.

Todos los archivos están fijados a una revisión y a su huella SHA-256 (`ai/worker/surge_music/weights.py`). Son `safetensors` (solo números); el
único `.pt` se abre con `weights_only=True`. No se ejecuta código del modelo: las piezas de la red son las de la biblioteca `diffusers` y los pesos
se cargan en ellas. Los 43 paquetes de Python van también con su huella (`requirements-music.txt`, `--no-deps`); PyTorch, con versión fijada, como
en el motor de voz.

En Windows, si no hay un Python 3.12–3.14, SURGE trae el suyo: el paquete oficial de la Python Software Foundation en nuget.org (3.13.17, 15 MB, huella
SHA-256 fijada en `services/voice/own_python.cpp`). Va en la carpeta de datos de SURGE, no se registra en el sistema y se borra con el último motor que lo
use. PyTorch necesita además las librerías de Visual C++ de Microsoft, que no trae: se comprueba antes de bajar nada y, si faltan, se enlaza a su página.

## Qué hace, paso a paso

1. **La base.** Se mezcla la instrumental de SURGE tal como está en la canción, con lo que se haya retocado, y se pasa por su máster.
2. **La petición**, en inglés, que es como aprendió la red (`services/music_ai/music_prompt.cpp`): género, ambiente, instrumentos que suenan de
   verdad, partes, tempo, tono y compás.
3. **La partitura.** La red escucha la base y la resume en cinco códigos por segundo: qué nota, qué golpe, quién toca. Con ella delante no se pierde.
4. **Tocar.** Se le echa ruido a la base (65 %, 80 % o 90 %: «Fiel», «Equilibrada» y «Libre») y la red la vuelve a tocar en unos pocos pasos.
5. **Escuchar lo que ha hecho** (`services/music_ai/music_judge.cpp`): si va a tempo, si los golpes y los acordes son los de la base, si se calla, si
   suena apagada o satura. Se piden varias versiones y sale primero la que mejor la sigue. Mide fidelidad; si es bonita lo decide quien la oye.
6. **En la canción.** Se pone al nivel de la mezcla de SURGE y pasa por el mismo máster, así que comparar las dos es justo. Entra en su pista, y las
   de SURGE se callan. «SURGE | IA» cambia cuál suena, con deshacer.

Si después se cambia la instrumental («más triste», otro tono), suenan las notas nuevas y se avisa de que la versión de la IA es de la de antes.
También puede tocar **cada familia en su pista** (batería, bajo y música) y **rehacer solo una parte**: sigue los acordes de SURGE, oye lo de
alrededor para enlazar y deja lo demás intacto, muestra a muestra. Los **bucles** se le dan dos veces seguidas, y de las dos vueltas sale una que no
salta al repetirse.

## Medidas (sin tarjeta gráfica)

En 4 núcleos, sin GPU, con 34 segundos de trap a 140 BPM. «Acordes» y «golpes» es cuánto se parecen a los de la base (1 = iguales).

| Cómo | A tempo | Golpes | Acordes | Agudos |
|---|---|---|---|---|
| Fiel (65 %) | 1,00 | 0,93 | 0,95 | igual |
| Equilibrada (80 %) sin partitura | 1,00 | 0,80 | 0,74 | −1,2 dB |
| **Equilibrada (80 %) con partitura** | 1,00 | 0,82 | 0,92 | igual |
| Libre (90 %) con partitura | 0,92 | 0,64 | 0,82 | −1,9 dB |
| Equilibrada, red grande | 1,00 | 0,87 | 0,93 | igual |
| Equilibrada, una canción entera (2:34) | 1,00 | 0,90 | 0,96 | +0,4 dB |
| Equilibrada, balada de piano solo (44 s) | ritmo libre | 0,91 | 0,90 | igual |

Desde texto y sin base, la red se va del tempo pedido (pidiendo 92 BPM salió a 90,7 y a 94,5): por eso SURGE siempre le da una base.

Tiempo por versión de 34 s: unos 3 minutos con la red normal y 5 con la grande; la canción de 2:34, 17 minutos con otros programas trabajando a la vez. Con una tarjeta tiene que ser cuestión de segundos, pero **no se
ha probado**. Memoria, sin tarjeta: hasta 9,6 GB al tocar con la red normal (3 son del archivo, que el sistema recupera si hacen falta); entre red y
red se devuelve toda. En ordenadores con menos de 12 GB se usa una precisión que ocupa la mitad y va más lenta.

## Sin probar

- En un PC con tarjeta NVIDIA, y en un Windows de verdad.
- Que suene mejor que otros programas: hace falta que lo oiga gente, a ciegas.

## Archivos

- `ai/worker/music_worker.py` (proceso), `ai/worker/surge_music/`: `weights` (archivos y huellas), `engine` (etapas), `planner`, `commands`.
- `services/music_ai/`: `music_engine` (instalar y pedir), `music_prompt`, `music_judge`. `services/beat/beat_ai.cpp`: su sitio en el proyecto.
- `ui/beat/beat_ai_panel.cpp`: ventana «IA de música», fila de versiones de cada idea y «Tocada por la IA».
- Pruebas: `ai/worker/tests/test_music.py` (redes diminutas que hacen todo el recorrido) y `tests/unit/test_music_ai.cpp`.
- Desde la consola: `surge_beat "trap a 140" base.wav --para-ia carpeta` prepara lo que se le da, y `--solo-plan --juzga archivo.wav` puntúa lo que devuelve.
