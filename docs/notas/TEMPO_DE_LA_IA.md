# Que lo que compone la IA vaya al tempo pedido, con cada parte en su sitio

24-12-2026. Todo medido con pesos de 8 bits y procesador. **Nadie lo ha oído.** Las carpetas son de `voz3/ia_canta/instrumental/`.

## En corto

No hay que tirar ni estirar nada. A los tres pasos de los ocho ya se sabe a qué tempo va la pieza, sin pasarla a sonido. Si no es el pedido, se le vuelve a dar **la misma partitura leída a otra velocidad** y empieza otra vez. En las 10 pruebas ha quedado a 0,03 BPM o menos de lo pedido.

Leyéndola además **por compases**, cada parte cae donde dice la canción y el final es el suyo. Esto último solo lo he probado en una canción y hasta el paso 3.

El cambio para el motor está hecho en `parche/ritmo118.diff`, con sus pruebas. **Falta oírlo**: ninguna pieza releída se ha terminado ni pasado a sonido.

## Qué pasa hoy

| partitura | pedido | tempo que sale | semillas de la red |
|---|---|---|---|
| trap entero | 140 | 140,0 en cuatro, **150,0** en dos | 6 |
| reguetón entero, 1 | 92 | **90,0** en todas | 6 |
| reguetón, 2 | 92 | **90,0** | 2 |
| reguetón, 3 | 92 | 91,9, poco claro | 2 |
| reguetón, 4 | 92 | 91,0 a 91,1, poco claro | 2 |
| reguetón, 5 | 92 | 92,5 | 2 |
| drill entero, 1 | 142 | **140,0** | 2 |
| drill, 2 | 142 | 141,1 | 2 |

- Hay dos fallos distintos. El que compone escribe a un tempo suyo, casi siempre redondo. Y la que toca, en el trap, a veces se agarra a otro con los mismos códigos.
- Se decide en los tres primeros pasos. En las tres piezas que tengo seguidas hasta el final, lo que se lee en el paso 3 es lo que sale.
- **Las partes tampoco caen en su sitio.** En el reguetón, la batería solo suena en 9 de los 16 compases del verso, el estribillo no suena más que el verso (0,2 dB) y no hay final. En el trap de 140, el primer estribillo empieza sin batería: suena en 5 de sus 8 compases.

## Qué meter en el motor, y en qué orden

**1. Leer el tempo a los tres pasos y releer la partitura.** Es lo seguro y arregla el tempo de todas. `compose` recibe `look`, que mira cada pieza y puede devolver otra partitura; la pieza empieza de nuevo con el mismo ruido. Lo hace `rhythm.Fit`.

| partitura | pedido | releída |
|---|---|---|
| reguetón escrito a 90 | 92 | 92,02 · 92,00 · 92,02 |
| reguetón escrito a 90 | 97 | 96,99 · 97,01 |
| trap, las dos semillas que se iban a 150 | 140 | 140,00 · 140,00 |
| trap escrito a 140 | 133 | 132,99 · 132,97 |
| reguetón, montado por compases | 92 | 92,00 |

**2. El final.** Al leer más deprisa falta música (de 90 a 92, unos 2 s de 99; de 90 a 97, unos 7), y al leer más despacio sobra. En vez de pedir un 8 % más de segundos, se cuadra por compases: si faltan, se repite una frase de antes de los cuatro últimos; si sobran, se quita de ahí. Siempre salen los compases justos, con su principio y su final. Hecho y probado con números inventados, no con música.

**3. Las partes en su sitio** (`form`). Cada compás de la canción se lee del que le toca:
- entrada: los de justo antes de que entre la batería;
- estribillo: los ocho con más fuerza, y siempre los mismos;
- verso: lo más largo que quede;
- final: los últimos.

En el reguetón entero, a los tres pasos: batería en 16 de 16 compases del verso, estribillo 2,9 dB por encima del verso, y los últimos compases bajando de 6 a 18 dB. **Lo activaría después de oír una.**

**4. Lo que tiene que cambiar en el programa (C++).**
- Mandar en `make` la forma, `"form": [[0,4],[1,16],[3,12],[5,6]]`, con los números de parte de SURGE.
- Mandar `"groove"`: la ruta de la mezcla de SURGE en WAV a 48 kHz, la misma que ya se usa para juzgar. Sirve para saber dónde está el uno.
- Leer `tempo` en cada archivo: `written` (a lo que iba), `bpm` (a lo que va), `clear`, `again` y `form`.
- `square` puede quedarse como red de seguridad: casi no tendrá nada que estirar.

## Dónde empieza el primer compás (parche aparte: `parche/uno118.diff`, solo C++)

Hoy, en lo que compone ella, `One::Start` toma el pulso más cercano al principio. Falla si la música entra más tarde: en el trap a 140 lo pone en −140 ms y está en +288, casi un pulso después.

**Las 10 piezas libres que hay** (compuestas sin la rejilla de SURGE). El uno de verdad lo he sacado mirando en cada una dónde cambia el acorde, el bombo y la palmada. En ms:

| pieza | de verdad | `Start` hoy | `Search` | `bars.py` | nueva |
|---|---|---|---|---|---|
| trap_p1_1 | +45 | +45 | **+473** | +47 | +45 |
| trap_p1_2 | 0 | 0 | 0 | +2 | 0 |
| trapl_p1_1 (150) | −82 | −82 | −82 | −82 | −82 |
| trapl_p1_1_s2 (el MP3 a 140) | +288 | **−140** | +288 | +287 | +288 |
| largo_p1_1 | −11 | −11 | −11 | 0 | −11 |
| regue_p1_1 | +6 | +6 | **+1962** | +3 | +6 |
| regue_p1_2 | +85 | +85 | **+2085** | +86 | +85 |
| regue_c_1 | +51 | +51 | +51 | +41 | +51 |
| trap_c_1 | −26 | −26 | **+1259** | −21 | −26 |
| trap_a1_1 | +13 | +13 | +13 | +31 | +13 |
| **aciertos** | | **9** | **6** | **10** | **10** |

Los otros dos MP3 de `entrega/v117b` son largo_p1_1 y trapl_p1_1: ahí `Start` acierta. Hay otra, largo_a_1, que no cuenta: empieza en +25 ms, pero hacia el compás 9 los acordes se corren un pulso.

**Piezas que siguen la rejilla de SURGE**, quitándoles a propósito el principio para que el uno caiga donde digo (el resultado de la nueva es el del C++):

| el uno queda a… | `Start` hoy | `Search` | `bars.py` | nueva |
|---|---|---|---|---|
| 0 pulsos | 62 | 53 | 54 | **62** |
| +0,67 (como el trap a 140) | 0 | 52 | 56 | **57** |
| −0,5 | 40 | 54 | 51 | **62** |
| +1 | 0 | 52 | 52 | **53** |

Son aciertos de 62 piezas de 13 géneros. He dejado fuera dos (regue_ba95_1 y regue_g2_1) que van ellas mismas corridas respecto a la rejilla, de 85 a 145 ms.

- **`Search` limitado a un pulso y medio** no basta: en trap_p1_1 seguiría eligiendo +473 ms, que está a 1,1 pulsos.
- **Fiarse de la partitura leída (`groove`)** tampoco: acierta en 5 de mis 7 piezas. En regue_p1_1 se va medio compás.
- **`bars.py` acierta en las 10**, pero no conviene llamarlo desde el motor de música: necesita SciPy, que no va en su instalación, y solo se da por seguro en 6 de las 10.
- **La regla nueva** usa las mismas pistas y pesos de `bars.py` (cambio de acorde y de bajo, bombo, caja, golpe y comienzo de cada parte) sobre lo que el programa ya oye. Busca a un pulso y medio del principio y cada pulso que se aleja cuesta. Si no se sostiene ninguna nota (batería sola), no se fía de los acordes.
- He ajustado yo tres cosas mirando estas mismas piezas: cuánto cuesta alejarse, el tope del bombo y lo de la batería sola. Con piezas nuevas puede fallar alguna más.
- **Pruebas**: las 10 de `test_music_free.cpp` pasan, compiladas aparte. Una es nueva: cuatro mezclas de SURGE con el principio quitado. No he compilado el programa entero ni Windows.
- `ritmo118.diff` y `uno118.diff` se aplican juntos sin chocar.

## Cuánto cuesta

Para 90-100 s de música, en segundos de un núcleo:

| | |
|---|---|
| componer | unos 95 |
| tocar, 8 pasos | de 160 a 235 |
| **3 pasos de más, si hay que releer** | **de 60 a 95** |
| pasar a sonido | unos 260 a 370 |
| leer tempo y partes | menos de 0,1, y 0,3 una vez para la mezcla de SURGE |

- Con `form` se relee siempre. Sin ella, solo las que no van al tempo.
- La tabla que lee los números ocupa 31 KB y va dentro de un `.py`: el instalador solo copia los `.py`.
- Son tiempos con la máquina cargada, por eso doy segundos de núcleo y no de reloj. Con el motor a 32 bits y con tarjeta no lo he medido.

## Qué puede salir mal

1. **Que el tempo cambie a mitad de canción.** Dos de las partituras de reguetón se leen con poca claridad (2,0 y 1,6). Puede que vayan a dos tempos: releer arregla la media, no el cambio. Está en la cola para verlo.
2. **Que no se oiga el pulso.** Por debajo de 2 de claridad no se toca nada y decide el juez, como hoy.
3. **El uno.** Se saca girando el dibujo de la batería hasta que casa con el de SURGE. Acierta en 27 de 30 casos conocidos, pero salen de solo 8 grabaciones y elegí los pesos con ellas; los tres fallos son de un compás de tres. Si falla, la pieza va a tempo pero corrida unas semicorcheas.
   - Lo remata el programa al escucharla acabada: ver «Dónde empieza el primer compás».
4. **Que se note la repetición.** Los estribillos son idénticos, y si hay poco escrito el verso da vueltas a ocho compases.
5. **Las uniones** entre trozos que no iban seguidos. La red los toca de una vez, así que no hay corte de audio, pero puede saltar la armonía. Sin oír.
6. **Los acordes siguen siendo suyos.** Esto no los cambia.
7. **Otros géneros.** La tabla está hecha con trap, reguetón, corrido y balada. En drill lee bien el tempo, pero no lo he contrastado con el audio.
8. **Sin batería** no hay de dónde sacar las partes: se deja en su orden y solo se cuadran el tempo y el final.

**Lo que no ha servido**: leer el tempo directamente de los códigos (todo trap parece ir a 150, por sus cinco códigos por segundo), pasar la partitura a sonido, y leer las notas de los números de la red (casi igual que al azar).

## Qué está probado

- Las 40 pruebas de `tests/test_music.py` pasan, con redes de juguete; 9 son nuevas. La primera vuelta encontró un fallo mío con peticiones de pocos segundos, ya arreglado. Después he retocado la entrada cuando hay menos compases de los pedidos, y ahí solo he vuelto a pasar las 7 de ritmo.
- `ritmo118.diff` se aplica limpio sobre instru117 y sobre los cinco árboles de `flow/`.
- El módulo da el mismo tempo que lo que he usado para medir (diferencia máxima de 0,016 BPM) en las 9 piezas guardadas.
- **No probado**: una pieza releída hasta el paso 8 y en sonido, que releer no mueva el tono ni quite melodía, el motor a 32 bits, tarjeta NVIDIA y Windows.

## Lo que falta, listo para lanzar

`./cola4.sh` pide turno, usa 2 hilos y unos 3 GB. Hace con las redes de verdad lo mismo que hará el motor:
1. reguetón, trap (la semilla de 150), drill, boom bap y las dos partituras de reguetón poco claras, hasta el paso 8;
2. pasa a sonido tres.

Después van el juez, `tuneByBar`, la comparación de notas (`compara_leidas.py`) y los finales. Son unos 2.900 s de núcleo: 25 minutos con dos núcleos libres, bastante más si la máquina sigue cargada.
