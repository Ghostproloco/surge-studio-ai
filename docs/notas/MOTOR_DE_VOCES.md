# Una voz entrenada menos robótica: qué hay de verdad a 24 de diciembre de 2026

## Qué haría

No he encontrado ningún motor público que gane al RVC v2 en una prueba a ciegas con personas cantando. El más prometedor, HSVC v5, salió hace dos días y ataca justo lo que suena a robot, pero solo tiene medidas de sus autores. Por eso empezaría por arreglar lo que ya hay. Solo he leído: no he bajado ni escuchado ningún modelo.

1. **Primero, tres arreglos baratos que valen para cualquier tarjeta.**
   - Traer a SURGE los arreglos de calidad del RVC oficial de julio de 2026 y volver a entrenar. SURGE conserva los valores de 2023: corta el tono a cero en las consonantes sordas y, al entrenar, ignora el detalle más flojo de los agudos.
   - Dar al repaso con ACE-Step 30 segundos de la voz limpia de la persona como referencia de timbre. El trabajador ya lo admite (`like`), pero el repaso no lo manda.
   - Comparar a ciegas la voz guía de ahora con CHiAKi: 44,1 kHz, español, y su licencia deja usarla de guía y meterla en un programa.
2. **Segundo, entrenar HSVC v5 con los mismos audios y compararlo a ciegas con el RVC arreglado.** Según sus autores da 48 kHz, entrena en 13 minutos con 8 GB y falla menos palabras en español hablado: 15 de cada 100, frente a 21. A cambio, cantando se parece menos a la persona, y no afirman que sus pesos valgan para uso comercial. Si no convence, probaría Seed-VC de 44,1 kHz; que se pueda entrenar solo consta con 12 GB.
3. **Tercero, solo con 12-16 GB: ajustar ACE-Step (LoRA) con las canciones de la persona**, para que el repaso tire a su voz. No sustituye al motor de voz: en la única prueba con números que he encontrado, un medidor reconoció a la cantante en la mitad de las canciones.

**Descarto** YingMusic-SVC, Vevo2 y RIFT-SVC (pesos no comerciales); SoulX-Singer (lleva el sintetizador final de Vevo, que no es comercial); so-vits-svc (parado y con licencia AGPL); HQ-SVC y R2-SVC (no publican cómo entrenarlos), y el entrenador Side-Step (no comercial).

**Para separar voces** seguiría con los dos modelos de ahora y añadiría `karaoke_bs_roformer` para quitar los coros. El mejor en cifras, Leap Xe, no tiene licencia: hay que pedirla.

**Qué espero:** consonantes más claras y menos zumbido; el parecido está por ver. En dos pruebas pequeñas de otros equipos, arreglar solo la salida subió la naturalidad de 3,5 a 4,0 y de 3,8 a 4,1 sobre 5. No hay ninguna prueba en español, con trap ni con afinador.

## Tabla

De dónde sale cada dato: **L**, leído en la fuente. **B**, solo el extracto que da el buscador, porque la página no se abre desde aquí. **C**, comprobado por mí en el archivo o en el código. **O**, opinión. Las notas son sobre 5: naturalidad / parecido.

| Opción | Licencia: código / pesos | ¿Se entrena con una persona? | Tarjeta: entrenar / usar | Sale a · español | Pruebas | Qué haría |
|---|---|---|---|---|---|---|
| **Convertir la voz** | | | | | | |
| [RVC oficial, julio de 2026](https://github.com/RVC-Project/Retrieval-based-Voice-Conversion-WebUI/blob/main/docs/en/Changelog_EN.md) | MIT / MIT (L) | Sí; aconsejan 10 min o más (L) | La de ahora | 32, 40 o 48 kHz · 21,2 % de palabras mal (L) | 3,99 / 3,96, empatado con el mejor de esa prueba (B) | **Primero** |
| [HSVC v5](https://github.com/IAHispano/HSVC) | MIT / la ficha dice MIT, pero sus autores no afirman que valga para uso comercial (L) | Sí; lo probaron con 12 min (L) | 8 GB, 13 min / 1,6-1,9 GB (L) | 48 kHz · 15,0 % (L) | Ninguna con personas (L) | **Segundo** |
| [Seed-VC, modelo de canto](https://github.com/Plachtaa/seed-vc) | GPL-3.0 / GPL-3.0 (L) | Sí; desde una frase (L), mejor 10-30 min (O) | 12 GB; con 6-8 no consta / 2,3-4,7 GB (L) | 44,1 kHz · 13,2 % sin entrenar (L) | 3,85 / 3,74; so-vits, 3,57 / 3,15 (B) | Si HSVC no convence |
| [RVC con RefineGAN, de Applio](https://github.com/IAHispano/Applio) | MIT / MIT (L) | Sí, igual que RVC | Sin dato | 24 o 32 kHz (C) | Ninguna | Prueba suelta: evita una causa del zumbido (C) |
| [ShiroRVC](https://github.com/ShiromiyaG/ShiroRVC) | MIT / sin licencia (L) | Sí; aconseja 20 min limpios (L) | Sin dato / 2,0 GB (L) | 44,1 kHz · 18,4 % (L) | Ninguna | Esperar a que ponga licencia |
| [SoulX-Singer-SVC](https://github.com/Soul-AILab/SoulX-Singer) | Apache-2.0 / la ficha dice Apache-2.0, pero lleva el sintetizador de Vevo (C) | Solo con una copia de un tercero, experimental (L) | Sin dato / 4,2-4,5 GB (L) | 24 kHz · no hay cifras | Ninguna de la conversión | No distribuir |
| [YingMusic-SVC](https://github.com/GiantAILab/YingMusic-SVC) | «MIT» sin archivo, y sale de código GPL / CC BY-NC 4.0 (L) | No lo explica (L) | Sin dato / 2,2-2,3 GB (L) | 44,1 kHz · 12,2 % sin entrenar (L) | 4,37 / 3,15; Seed-VC, 3,98 / 3,09 (L) | Descartar |
| [Vevo 1.5 y Vevo2](https://huggingface.co/RMSnow/Vevo2) | MIT / CC BY-NC-ND 4.0 (L) | Sí, según un equipo del reto de 2025 (L) | Sin dato | 24 kHz · no (L) | Base del mejor en estilo del reto de 2025 (L) | Descartar |
| [DDSP-SVC 6.3](https://github.com/yxlllc/DDSP-SVC/tree/6.3) | MIT / base con licencia poco clara (L) | Sí; unos 1.000 trozos (L) | Pensado para una RTX 4060 (L) | 44,1 kHz · no hay cifras | Naturalidad 2,42 (B), 3,13 (L) y 3,83 (B) | Descartar |
| [so-vits-svc 4.1](https://github.com/svc-develop-team/so-vits-svc) | AGPL-3.0 (L) | Sí | Sin dato | 44,1 kHz · no hay cifras | Naturalidad 3,57 (B) y 3,67 (L) | Descartar |
| **Repasar con la IA de música** | | | | | | |
| [ACE-Step 1.5 con LoRA o LoKr](https://github.com/ace-step/ACE-Step-1.5/blob/main/docs/en/LoRA_Training_Tutorial.md) | MIT / la ficha dice MIT; aún falta el archivo (L) | Sí; 10-20 canciones (L) | 16 GB, o 12 GB con 8 canciones en una hora (L) / la de ahora | 48 kHz · sí (L) | Ninguna con personas; un medidor acertó la cantante en el 50 % (B) | **Tercero**, con 12-16 GB |
| **Voz guía** | | | | | | |
| [CHiAKi 1.8.3](https://huggingface.co/chiakic/chiaki-diffsinger) | Propia: deja incrustarla y usarla de guía, citándola (L) | No hace falta | Procesador; 451 MB (L) | 44,1 kHz · sí, pero va mejor en japonés, inglés y chino (L) | Ninguna | **Primero**: compararla |
| [Scylla's Band, la de ahora](https://huggingface.co/spybyscript/scyllasband) | Apache-2.0 (L) | No hace falta | Procesador | 24 kHz · sí (L) | Ninguna | Mantener hasta comparar |
| **Quitar lo robótico al final** | | | | | | |
| [Pupu-Vocoder](https://github.com/sizigi/AliasingFreeNeuralAudioSynthesis) | MIT / MIT (L) | Se puede afinar (L) | Sin dato / 61 MB el pequeño (L) | 44,1 kHz | 20 oyentes, canto real: 66-71 sobre 100; otros, 43-58; el original, 86-89 (L) | Prueba suelta: el paso también resta |
| [chiaki_vocoder](https://huggingface.co/chiakic/chiaki-vocoder) | Apache-2.0 / Apache-2.0 (L) | Se puede afinar (L) | Sin dato / 57 MB (L) | 44,1 kHz | Solo las de quien lo hizo (L) | Prueba suelta; flojea en voces graves |
| [Smule Renaissance Small](https://huggingface.co/smulelabs/Smule-Renaissance-Small) | MIT / MIT (L) | No hace falta | Muy ligero (L) | 48 kHz | 34 personas: el mejor de los abiertos con canto muy dañado (L) | Para tomas malas, no para esto |
| **Separar voces** | | | *Lo que ocupa* | | *SDR / bleedless / fullness; más es mejor* | |
| [Kim, el de ahora](https://huggingface.co/KimberleyJSN/melbandroformer) | MIT (L) | | 913 MB (L) | | 11,0 / 36,5 / 16,7 (B) | Mantener |
| [Leap Xe](https://huggingface.co/pcunwa/BS-Roformer-Leap) | Sin licencia; preguntada y sin respuesta (L) | | 268 MB (L) | | 11,8 / 38,1 / 18,1 (B) | Pedir permiso |
| [karaoke_bs_roformer](https://huggingface.co/anvuew/karaoke_bs_roformer) | GPL-3.0 (L) | | 204 MB (L) | | Voz principal frente a coros: 10,2 / 28,9 / 13,5 (B) | Añadir para los coros |
| [dereverb_mel_band_roformer, el de ahora](https://huggingface.co/anvuew/dereverb_mel_band_roformer) | GPL-3.0 (L) | | 913 MB (L) | | Quitar eco: SDR 19,2 en la prueba de su autor (L) | Mantener |
| [dereverb_bs_roformer](https://huggingface.co/anvuew/dereverb_bs_roformer) y [dereverb_room](https://huggingface.co/anvuew/dereverb_room) | GPL-3.0 (L) | | 204 y 118 MB (L) | | Quitar eco: SDR 22,5 y 13,7 en pruebas de su autor; no consta que sean la misma (L) | Probarlos contra el de ahora |

El tanto por ciento es de palabras mal entendidas en español hablado, no cantado. Lo midieron los autores de HSVC con [348 frases](https://github.com/IAHispano/HSVC/blob/main/paper/main.tex), 40 en el caso de Seed-VC, YingMusic-SVC y ShiroRVC. Su RVC era el v2 de Applio a 48 kHz.

---

# Detalle con fuentes

## 1. Conversión de voz cantada

### El reto de 2025

Fuente: [The Singing Voice Conversion Challenge 2025](https://arxiv.org/abs/2509.15629) (L, primera versión).

- Siete equipos y 26 sistemas, contando 2 de voz real y 6 de partida. Cantantes en inglés, audio a 24 kHz y 480 votos por sistema. **RVC no participó.**
- **Naturalidad:** los mejores rondan 3,7 y la voz real 3,9. Nadie llegó a sonar como una persona.
- **Estilo:** 70 % de acierto en los mejores, 90 % en la voz real.
- **Parecido:** cinco sistemas no se distinguen de la voz real. Los mejores son uno hecho sobre Seed-VC, con 10.000 horas de habla y 500 de canto, y todos los de un equipo que partió de Vevo 1.5.
- **Lo más difícil:** la voz con aire (37,3 % de acierto en el estilo), deslizar la nota (42,6 %) y el vibrato (43,9 %).
- El sistema S4 es de la misma familia que RVC y también quedó bien en naturalidad. Promedia lo que oye Whisper para quitar la técnica de la voz de origen y al final se afina con la cantante. Sus autores dicen que fue el más natural de todos, y que le ponen los agudos de más de 10 kHz desde otro modelo de 48 kHz ([artículo](https://arxiv.org/abs/2604.05526), B).
- S2Voice, que se presenta como ganador, sacó 3,30 y 3,75 de naturalidad según la tarea; la voz real, 3,90 y 4,10 ([artículo](https://arxiv.org/abs/2601.13629), B). No he encontrado su código.

Ideas que se pueden copiar sin cambiar de motor: afinar al final solo con la persona, y tomar los agudos de otra fuente.

### Todas las pruebas con personas que he encontrado

| Prueba | Quién escuchó | Naturalidad / parecido |
|---|---|---|
| [LHQ-SVC, 2024](https://arxiv.org/abs/2409.08583). Es la única con RVC cantando (texto L, tabla B) | No lo dice | RVC 3,99 / 3,96. SoVITS 5.0 3,95 / 4,15. SoVITS 4.0 3,12 / 3,47. LHQ-SVC 4,02 / 4,10 |
| [Poly-SVC, 2026](https://arxiv.org/abs/2605.12310) (B) | No lo he visto | Voz real 4,12. so-vits 3,57 / 3,15. DDSP-SVC 3,83 / 3,33. Seed-VC 3,85 / 3,74 |
| La misma, con coros sin quitar (B) | No lo he visto | so-vits 1,64 / 2,08. DDSP-SVC 2,98 / 2,82. Seed-VC 3,35 / 3,40 |
| [SongSVC, 2026](https://github.com/liumingda/SongSVC) (L) | 15 personas, 30 muestras | Naturalidad: ATR-SVC 3,99, SoVITS 3,67, DDSP-SVC 3,13. En parecido, SoVITS fue el mejor |
| [YingMusic-SVC, 2025](https://arxiv.org/abs/2512.04793) (L) | 10 personas, 20 muestras | YingMusic 4,37 / 3,15. Seed-VC 3,98 / 3,09 |
| [HQ-SVC, 2025](https://arxiv.org/abs/2511.08496) (L) | 12 personas | HQ-SVC 4,22 / 3,58. SaMoye 3,96 / 3,57 |
| [SYKI-SVC, 2025](https://arxiv.org/abs/2501.02953) (B) | Sin confirmar | DDSP-SVC 2,42. so-vits 3,67. SYKI-SVC 4,11 |

Casi todas las firman los autores del sistema que gana, y ninguna está en español. Un aviso útil para SURGE: al convertir una voz que aún lleva coros, so-vits, que es de la familia de RVC, se hunde. Supongo que entrenar con coros mezclados también perjudica, así que quitaría los coros en los dos casos.

### RVC oficial, julio de 2026

- El [registro de cambios](https://github.com/RVC-Project/Retrieval-based-Voice-Conversion-WebUI/blob/main/docs/en/Changelog_EN.md) del 18-7-2026 dice que la base no cambia, que se han arreglado varios problemas de calidad y que reentrenar «puede mejorar» el resultado (L). La licencia es [MIT](https://github.com/RVC-Project/Retrieval-based-Voice-Conversion-WebUI/blob/main/LICENSE).
- He comparado su código de 2023 con el de ahora, y SURGE sigue con lo de 2023 (C):
  - **Tono en las consonantes sordas.** Antes valía cero. Ahora se une en línea recta de vocal a vocal, al entrenar ([`extract_f0.py`](https://github.com/RVC-Project/Retrieval-based-Voice-Conversion-WebUI/blob/main/train/dataset/extract_f0.py), línea 102) y al convertir (`infer/vc/pipeline.py`, línea 126). En SURGE está en `dataset.py`, líneas 215-223.
  - **Detalle flojo del espectro.** El suelo pasa de 1e-5 a 2e-6, y la constante de la raíz, de 1e-6 a 2e-7. En SURGE están en `mel.py`, líneas 77 y 82.
- **Cuidado al traerlo:** `protect` se activa donde el tono vale cero. Con el tono unido deja de activarse, así que hay que guardar aparte qué trozos eran sordos.
- Es una idea mía, sin probar, que esto ayude con las «r» que hoy se pierden (`KNOWN_ISSUES.md`, 156).
- La base se entrenó con unas 50 horas de VCTK, y sus autores dicen que no da problemas de derechos ([README](https://github.com/RVC-Project/Retrieval-based-Voice-Conversion-WebUI/blob/main/docs/en/README.en.md), L). Es la base con los derechos más claros de toda la tabla.
- RVC v3 está anunciado. No ha salido.

### HSVC v5

Lo publica AI Hispano, el equipo de Applio. La primera base es del 28-11-2026 y la v5, del 22-12-2026. Fuentes: [página](https://github.com/IAHispano/HSVC), [informe técnico](https://github.com/IAHispano/HSVC/blob/main/paper/main.tex), [ficha de los pesos](https://huggingface.co/IAHispano/HSVC-Base-48k_v5_21M) y [datos con que se entrenó](https://huggingface.co/datasets/IAHispano/hsvc-48k-flac-756h) (todo L).

**Por qué interesa.** SURGE midió en RVC un zumbido metálico de tonos fijos (`docs/VOICE_LAB.md`). Sale de las capas con las que la red pasa de 100 pasos por segundo a miles de muestras, y [un artículo de 2025](https://arxiv.org/abs/2512.20211) lo explica igual (L). HSVC no usa esas capas: suma armónicos y los filtra.

**Comparación con RVC v2.** La hicieron sus autores con los mismos 12 minutos de una voz y una RTX 3060 Ti de 8 GB:

| Medida | RVC v2 | HSVC v4.1 | HSVC v5 |
|---|---|---|---|
| Entrenar | 44 min | 13 min | 13 min |
| Palabras mal, español hablado | 21,2 % | 17,9 % | 15,0 % |
| Cortes dentro de lo cantado | 0,62 % | 0,32 % | 0,25 % |
| Rejilla de tonos fijos | 5,3 dB | 2,9 dB | −1,8 dB |
| Parecido cantando, medidor 1 (WavLM) | 0,834 | 0,813 | 0,765-0,824 |
| Parecido cantando, medidor 2 (WeSpeaker) | 0,633 | 0,540 | 0,444-0,543 |

**En contra:**
- En las dos medidas de parecido gana RVC, y el parecido es lo que más importa aquí.
- El 15,0 % del español sale con el índice apagado. Con el índice al 75 % sube al 31,7 %, porque el suyo estaba en inglés.
- Esta comparación se hizo con una sola voz, de mujer y en inglés. Ellos mismos dicen que faltan las pruebas a ciegas con personas, y no he encontrado opiniones de nadie de fuera.
- **Licencia.** La ficha dice MIT. El informe dice que no afirman que los pesos valgan para uso comercial sin una revisión aparte, porque parte de los datos no lo permite (GTSinger, M4Singer, EARS, Expresso y RAVDESS).
- Es muy nuevo. La rama principal de Applio todavía no lo trae (C), aunque la ficha hable de integración.

**Si gana la comparación**, hay salida para la licencia: el programa que crea la base es público. Sus autores tardaron unas 43 horas con esa misma tarjeta y menos de 6 GB de memoria. Se podría repetir solo con los datos que permiten uso comercial. En su lista hay español de América (unas 35 horas, CC BY-SA) y mucha habla, pero de canto solo VocalSet (8,6 horas). Esa base cantaría peor; cuánto, no lo sé.

### Applio, ShiroRVC y otras bases para RVC

- **Applio.** Su página dice que habrá pocas novedades porque queda poco por mejorar ([README](https://github.com/IAHispano/Applio/blob/main/README.md), L). La licencia es MIT, con condiciones de uso aparte.
- **RefineGAN.** Applio lo ofrece como «calidad superior», sin prueba. Lo he mirado: sube la frecuencia con una interpolación simple y no con la capa que deja tonos fijos ([código](https://github.com/IAHispano/Applio/blob/main/rvc/lib/algorithm/generators/refinegan.py), C). Solo hay bases de 24 y 32 kHz, y la de 32 pide otro lector de sonidos, `spin-v2` ([pesos](https://huggingface.co/IAHispano/Applio/tree/main/Resources/refinegan), C).
- **MRF** está quitado del menú de Applio y no tiene base (C).
- **ShiroRVC** separa la red de la voz y el sintetizador, y parte de Applio. Los [pesos](https://huggingface.co/shiromiya/ShiroRVC-Resources) no llevan licencia (L). En la prueba de los autores de HSVC también se parece menos a la persona que RVC.
- **Otras bases.** Ninguna tiene pruebas a ciegas (L):
  - [KLM](https://huggingface.co/SeoulStreamingStation/RVC_KLM-X-10_Pretrained-Model) no es comercial.
  - [TITAN](https://huggingface.co/blaise-tk/TITAN) dice Apache-2.0, pero se hizo con 11 horas de habla en inglés de Expresso, que no es comercial.
  - [Ov2Super](https://huggingface.co/ORVC/Ov2Super) es MIT y no cuenta con qué datos se hizo.
  - [SingerPreTrained](https://huggingface.co/Sztef/SingerPreTrained) se hizo con canciones de artistas conocidos: no usarla.

### Seed-VC

- El modelo de canto es el v1 de 44,1 kHz, con 200 millones de parámetros, Whisper-small y BigVGAN v2. El v2 es de 22 kHz y para voz hablada ([página](https://github.com/Plachtaa/seed-vc), L). El proyecto está archivado desde noviembre de 2025 (B).
- Licencia [GPL-3.0](https://github.com/Plachtaa/seed-vc/blob/main/LICENSE) en el código y en los [pesos](https://huggingface.co/Plachta/Seed-VC) (L). SURGE ya usa así el quitarreverberación de anvuew: red escrita aquí y pesos que baja la persona.
- **Entrenar.** Desde una frase, con trozos de 1 a 30 segundos; 100 pasos son 2 minutos en una T4 de 16 GB (L). Un tercero lo afinó entero en Windows con una RTX 3060 de 12 GB, de uno en uno y unos 5.000 pasos ([copia](https://github.com/PashaHatsune/seed-vc-fine-tune), L). **Con 6-8 GB no he encontrado a nadie que lo haya hecho.**
- **Usar.** Entre 2,3 y 2,4 GB y 3,4 veces más rápido que el tiempo real en una RTX 3060 Ti ([medida de vc-benchmark](https://github.com/IAHispano/vc-benchmark/blob/main/BENCHMARK.md), L). [Otra medida](https://github.com/ACE-Music/ACE-Music-V1-Flash/blob/main/docs/AUDIOCPP.md), con otro programa, da 4,7 GB (L).
- **Frente a RVC v2 de 48 kHz,** según sus autores, con canto en chino y sin entrenar la voz: 19,7 % de caracteres mal frente a 28,5 %, parecido 0,74 frente a 0,73, y calidad de sonido 3,06 frente a 3,12 ([EVAL.md](https://github.com/Plachtaa/seed-vc/blob/main/EVAL.md), L). Son medidas automáticas.

### SoulX-Singer

- La conversión salió el 16-3-2026. Código y pesos se declaran [Apache-2.0](https://github.com/Soul-AILab/SoulX-Singer/blob/main/LICENSE) (L).
- **Problema:** he leído ocho piezas de su sintetizador final y son iguales, número a número, a las de [Vevo 1.5](https://huggingface.co/amphion/Vevo1.5) y [Vevo2](https://huggingface.co/RMSnow/Vevo2), que son CC BY-NC-ND 4.0 (C). También en el modelo rápido nuevo. La red principal, en cambio, no sale de Vevo. Se puede repetir con `inv_motor/tools/compara_pesos.py`, que lee solo unos trozos por la red.
- Sale a 24 kHz. Se entrenó con 42.000 horas en chino, inglés y cantonés ([artículo](https://arxiv.org/abs/2602.07803), L). Usa entre 4,2 y 4,5 GB ([ficha](https://huggingface.co/audio-cpp/SoulX-Singer-GGUF), L). Su página avisa de que puede fallar en canciones largas con muchos saltos.
- Solo una [copia de un tercero](https://github.com/ILG2021/SoulX-Singer) deja ajustarlo a una persona. Lo llama experimental y no da resultados (L).
- Cantando desde partitura, 24 oyentes le dieron 3,45 sobre 5 en conjunto; el mejor sacó 4,14, y sus pesos no se publican ([Mureka-Synth](https://arxiv.org/abs/2612.01613), L).

### Los demás

- **YingMusic-SVC:** pesos [CC BY-NC 4.0](https://huggingface.co/GiantAILab/YingMusic-SVC). El código dice MIT pero no trae el archivo, y viene de Seed-VC, que es GPL (L).
- **Vevo, Vevo 1.5 y Vevo2:** pesos no comerciales, 24 kHz, sin español (L).
- **HQ-SVC:** el [código](https://github.com/ShawnPi233/HQ-SVC) no trae licencia ni la parte de entrenar, e incluye un sintetizador no comercial. Solo mandarín (L).
- **R2-SVC:** no he encontrado código ni pesos. Sus autores lo ven a la altura de Seed-VC ([artículo](https://arxiv.org/abs/2510.20677), B).
- **TechSinger:** el modelo publicado solo canta en chino e inglés ([página](https://github.com/gwx314/TechSinger), L).
- **FreeSVC y RIFT-SVC:** pesos CC BY-NC-SA ([FreeSVC](https://github.com/freds0/free-svc), [RIFT-SVC](https://huggingface.co/Pur1zumu/RIFT-SVC-pretrained), L).
- **DDSP-SVC 6.3:** código [MIT](https://github.com/yxlllc/DDSP-SVC/blob/6.3/LICENSE), pero usa por defecto un sintetizador no comercial, y las pruebas con personas se contradicen (L).
- **so-vits-svc 4.1:** [AGPL-3.0](https://github.com/svc-develop-team/so-vits-svc/blob/4.1-Stable/LICENSE), archivado (L).
- **De 2026, sin nada que lo avale para SURGE:** [NICO_SVC](https://huggingface.co/0qwpifs/NICO_SVC) (sin pruebas), [VibE-SVC2](https://huggingface.co/Risim-hanse/VibESVC2) (24 kHz, control de vibrato) y LeapSVC (no publica pesos).

## 2. ACE-Step 1.5 ajustado con canciones de una persona

**Memoria de verdad**
- **Guía oficial:** 16 GB como mínimo, 20 o más recomendados y unos 17 al entrenar ([guía](https://github.com/ace-step/ACE-Step-1.5/blob/main/docs/en/LoRA_Training_Tutorial.md), L). Su portada dice «8 canciones, 1 hora en una 3090 (12 GB)» ([README](https://github.com/ace-step/ACE-Step-1.5), L).
- **Con ahorro:** la guía trae una opción que gasta menos memoria a cambio de tiempo (`gradient_checkpointing`), apagada de fábrica (L).
- **Side-Step** baja de 10 GB con un optimizador de 8 bits y rango 16 (L). No sirve aquí: su licencia es [CC BY-NC-SA 4.0](https://github.com/koda-dernet/Side-Step), pide permiso escrito para uso comercial y se cierra en marzo de 2027.
- **Entrenadores utilizables:** el oficial (MIT) y [DiffSynth-Studio](https://github.com/modelscope/DiffSynth-Studio) (Apache-2.0), que cubre todas las variantes (L).
- **Con 6-8 GB no he encontrado a nadie que lo haga con un entrenador de uso comercial.**

**Canciones y tiempo**
- **Guía oficial:** de 10 a 20 canciones, unas 800 vueltas; con 100, unas 500. LoKr baja «una hora a 5 minutos» (L).
- **Una prueba de un tercero** con 12 canciones tardó entre 25 y 49 minutos en una A10G de 24 GB. Con el ajuste normal el cambio se notaba poco, y con uno fuerte empeoraba la música ([diario](https://github.com/noo-bass/finetuning-ace-step1.5/blob/main/STATUS.md), L). Avisa de otra cosa: las descripciones automáticas de las canciones salían mal a menudo.

**¿Aprende la voz?** A medias.
- La única prueba con números usa 145 canciones enteras de una cantante. Un medidor la reconoce en el 50 % de canciones apartadas y en el 33-44 % de canciones nuevas; con grabaciones reales, en el 100 %. Son entre 5 y 9 trozos por caso, así que es orientativo ([ficha](https://huggingface.co/Reubencf/acestep15-lora-ado), ahora cerrada, B).
- Los mantenedores dicen que para clonar una voz tal cual conviene RVC o so-vits ([consulta 776](https://github.com/ace-step/ACE-Step-1.5/issues/776), B).
- Quien ajustó el modelo con siete grabaciones suyas dice que funciona entre 0,2 y 0,7 de fuerza, «como un filtro» ([ficha](https://huggingface.co/DisturbingTheField/ACE-Step-v1.5-raspy-vocal-and-instrumental-5-LoRAs), O).
- Hay varios ajustes públicos con una sola cantante de estudio, sin resultados ([ejemplo](https://huggingface.co/DanielMarius/dms-vocalset-f3-clean-single-singer-ace15-base-200e-20260806), L).

**Con repaint o cover**
- **Repaint** es lo que mejor guarda melodía y letra; ya lo habéis medido.
- **Cover** queda «entre versión y remezcla», según un mantenedor (B). La variante de DiffSynth que sigue la melodía solo clava el 47 % de los instantes a menos de medio semitono ([ficha](https://huggingface.co/DiffSynth-Studio/DiffSynth-Music), L).
- **Prueba gratis antes de entrenar nada.** El modelo aprendió a copiar timbres con trozos de voz sola de 30 segundos ([informe](https://arxiv.org/abs/2602.00744), apartado 2.3, L). El trabajador de SURGE ya acepta ese audio (`like`, en `surge_music/commands.py`), pero `song_polish.cpp` no lo manda; lo he mirado hoy en `flow/pulir` (C). El repaso ya rechaza versos porque «sonaba a otra voz»: con la referencia deberían ser menos, aunque está sin probar. Un usuario avisa de que el parecido no está garantizado ([debate 1366](https://github.com/ACE-Music/ACE-Step-1.5/discussions/1366), O).
- **Tres detalles.** El LoRA va atado a su variante: uno de la normal no vale en la grande ([ejemplo](https://huggingface.co/str8bored/JAY_1), L). No se carga con el modelo en 8 bits ([guía](https://github.com/ace-step/ACE-Step-1.5/blob/main/docs/en/GRADIO_GUIDE.md), L). Y en las variantes base y SFT hay que apagar la corrección `dcw` y dar 50 pasos: si no, la letra casi no se entiende ([ficha](https://huggingface.co/TTS-AGI/acestep-vocals-lora), L).

**Español**
- No hay cifra publicada de errores solo en español.
- Fallos avisados: palabras que se salta cuando la línea lleva demasiadas sílabas, y letras perdidas en cortes de línea en portugués ([391](https://github.com/ace-step/ACE-Step-1.5/issues/391) y [293](https://github.com/ace-step/ACE-Step-1.5/issues/293), B).
- **Una pista interesante:** alguien ajustó también la parte que lee la letra y, en finés cantado, los caracteres mal entendidos bajaron del 62,8 % al 4,4 % ([ficha](https://huggingface.co/henrituhola/super-studio-loras), medida suya, L). Esos pesos no son comerciales, pero la receta se podría repetir en español.

**Licencia.** La ficha dice MIT y un mantenedor confirmó el 9-11-2026 el uso comercial. Prometió añadir el archivo de licencia a los pesos, y hoy sigue sin estar ([hilo](https://huggingface.co/ACE-Step/Ace-Step1.5/discussions/27), L y C).

## 3. Voz guía en español

- **CHiAKi 1.8.3** ([ficha](https://huggingface.co/chiakic/chiaki-diffsinger), L). He leído sus condiciones enteras (7-12-2026). Permiten incrustarla en programas y distribuirla con ellos, y usar su audio como guía para RVC y vender el resultado.
  - **Obligan a:** citar «Guide Vocal: CHiAKi (DiffSinger)», enseñar la versión y las condiciones, no tocar los archivos del modelo y avisar por correo si el programa cobra.
  - **Prohíben:** venderla sola y sacar los pesos. Lo entrenado con su audio no puede ser comercial, así que no debe entrar en los datos de ninguna voz.
  - **Acentos:** su lista trae 44 sonidos de español, con la «z» de España, la «ll», la «ñ» y la «rr» (C). Creo que valdría para los dos acentos, pero no la he oído.
  - Es una voz de mujer. El español es uno de sus 13 idiomas y no de los fuertes.
  - Se puede probar sin tarjeta con su [versión de OpenUtau](https://github.com/chiakich/OpenUtau-chiaki), que funciona por órdenes.
- **Scylla's Band**, la de ahora: Apache-2.0, 24 kHz, 14 voces con español. Su ficha reconoce fallos sueltos de pronunciación y aspereza en saltos rápidos (L).
- **SoulX-Singer** y [VocalRender](https://huggingface.co/pymaster/VocalRender): sin español. Los pesos de VocalRender, además, no son comerciales (L).
- **Otros bancos de DiffSinger:** [TIGER](https://huggingface.co/Academiadeorgano/salmista-voces) es CC BY-NC-ND (L). [LIEE](https://github.com/julieraptor/DIFFSINGER-LIEE-Immortal-Idol) pide permiso para uso comercial y para cambiadores de voz (B).
- [**Humaneness Singing**](https://huggingface.co/laion/Humaneness-Voice-Large-1.7-Singing-Experimental), de LAION, sí canta en español, pero su ficha no asegura que siga una partitura (L).
- No he encontrado ninguna voz de hombre nativa en español, gratis y con permiso para distribuirla.

## 4. Quitar lo robótico después de convertir

**Prueba de que tocar la salida ayuda con canto** (las dos de sus autores, pequeñas y sin RVC):
- Volver a sintetizar la salida: de 3,52 a 4,01 ([equipo T02 del reto de 2023](https://arxiv.org/abs/2310.05118), B).
- Ponerle los agudos de la voz de origen por encima de 10 kHz: de 3,82 a 4,11 ([SYKI-SVC](https://arxiv.org/abs/2501.02953), B). En SURGE esos agudos serían los de la guía, y la de ahora llega solo hasta 12 kHz: es otra razón para probar una de 44,1 kHz.

**Sintetizadores con licencia utilizable**
- **Pupu-Vocoder** ([MIT](https://github.com/sizigi/AliasingFreeNeuralAudioSynthesis/blob/main/LICENSE), [pesos](https://huggingface.co/spellbrush/AliasingFreeNeuralAudioSynthesis), [artículo](https://arxiv.org/abs/2512.20211), L). Es el que tiene mejor prueba con canto: 20 oyentes, 4 muestras. Sus datos incluyen canto en español y rap. **Ojo:** esas notas son de volver a sintetizar canto real, y aun así baja de 86-89 a 66-71 sobre 100. Pasar por él también cuesta, así que solo compensa si lo que llega está peor.
- **chiaki_vocoder** (L): 14 millones de parámetros, se guía por el tono y sus datos tienen licencia limpia. Quien lo hizo avisa de que flojea en voces de hombre y en las respiraciones.
- **BigVGAN v2** ([MIT](https://github.com/NVIDIA/BigVGAN/blob/main/LICENSE)): en esa misma prueba quedó por debajo de Pupu.

**Lo que no usaría:** los sintetizadores de OpenVPI (no comerciales), y [Apollo](https://huggingface.co/JusperLee/Apollo) (CC BY-SA, hecho para daños de MP3 y sin prueba con personas). Smule Renaissance arregla ruido, eco y saturación en grabaciones malas. No he encontrado ninguna prueba con personas de un restaurador sobre voz ya convertida.

**Un dato que cambia la prioridad.** En esa prueba quitaron piezas de una en una con 20 oyentes, en una escala de −3 a 3 (L):
- Con la capa que deja tonos fijos, la misma que usa RVC, solo bajó 0,15.
- Con la función interna que usa RVC (`leaky_relu`), bajó 1,45.

O sea, lo que más se nota no es la rejilla que SURGE ya corrige, sino otro defecto: esa función crea armónicos tan agudos que no caben, y vuelven como ruido más grave. **Idea mía, sin probar:** calcular esas funciones al doble de frecuencia al generar la voz. No hay que bajar nada ni volver a entrenar, pero puede salir mal, porque la red aprendió con el defecto.

## 5. Separar voces

Las cifras son de la prueba pública de MVSEP. Más es mejor en las tres: SDR, «bleedless» (poca música colada) y «fullness» (voz con cuerpo, sin agujeros).

| Modelo | SDR | Bleedless | Fullness | Licencia | Fuente |
|---|---|---|---|---|---|
| Kim, el de ahora | 11,01 | 36,51 | 16,66 | MIT | [MVSEP](https://mvsep.com/en/algorithms) (B) |
| Leap Xe, junio de 2026 | 11,79 | 38,07 | 18,14 | Ninguna | [MVSEP](https://mvsep.com/quality_checker/entry/10846) (B) |
| Leap normal | 11,72 | 38,90 | 17,07 | Ninguna | [hilo de su página](https://huggingface.co/pcunwa/BS-Roformer-Leap/discussions/2) (L) |
| HyperACE v2 | 11,40 | 34,08 | 19,10 | Ninguna; parte de un modelo GPL | [su ficha](https://huggingface.co/pcunwa/BS-Roformer-HyperACE) (L) |
| Revive 2 | — | 40,07 | — | Ninguna | [guía de terceros](https://github.com/nomadkaraoke/python-audio-separator/blob/main/docs/deton24-model-mapping-and-ensemble-guide.md) (L) |
| BS_RoFormer_mag | — | 32,17 | 22,15 | GPL-3.0 | la misma guía (L) |

- **Los de ahora aguantan bien.** Kim es el que mejor licencia tiene de los buenos. Ya es [MIT](https://huggingface.co/KimberleyJSN/melbandroformer), y antes era GPL-3.0 (L).
- **Leap Xe** mejora las tres cifras y pesa menos de un tercio. La licencia se pidió el 4-11-2026 y nadie ha contestado ([hilo](https://huggingface.co/pcunwa/BS-Roformer-Leap/discussions/4), L). Su autor sí dio permiso a quien quería usar Revive 2 en un programa de pago ([hilo](https://huggingface.co/pcunwa/BS-Roformer-Revive/discussions/2), L), así que merece la pena preguntar.
- **Coros:** `karaoke_bs_roformer`, 10,23 dB en la voz principal ([prueba](https://mvsep.com/quality_checker/entry/9209), B). Los de becruily no son comerciales sin acuerdo ([hilo](https://huggingface.co/becruily/mel-band-roformer-karaoke/discussions/1), L).
- **Eco:** el de ahora quita además restos de música y coros abiertos a los lados por un fallo de su entrenamiento, según su autor. Aquí eso viene bien (L). `dereverb_room` saca 13,7 dB donde el modelo mono anterior sacaba 7,7, en la misma prueba (L). No hay ninguna que compare los tres.
- **Evitar:** Resurrection y BS-Roformer-SW, que salen de Logic Pro, de Apple, según quien publicó el primero ([hilo](https://huggingface.co/pcunwa/BS-Roformer-Resurrection/discussions/1), L).
- **Consejo de la comunidad (O):** hacer las menos pasadas posibles, porque cada una añade ruido.

## 6. Cómo haría las pruebas

1. Una sola voz con permiso escrito, los mismos audios limpios y la misma guía para todos.
2. Veinte trozos de 5 a 10 segundos, mitad cantados y mitad rapeados, al mismo volumen y en orden al azar.
3. Dos preguntas por separado: cuál suena más a persona y cuál se parece más. Se puede contestar «igual».
4. Cambiar solo si gana en una y no pierde en la otra. Quince de veinte a favor es un buen listón: por casualidad pasa una vez de cada cincuenta.

El orden sería: RVC de ahora contra RVC arreglado, el ganador contra HSVC v5, y el repaso con y sin la voz de referencia.

**Lo que habría que bajar** (nada de esto está bajado): HSVC v5, unos 485 MB con su lector de sonidos. CHiAKi, 451 MB. Pupu pequeño, 61 MB. `karaoke_bs_roformer`, 204 MB. Seed-VC, 821 MB más Whisper y BigVGAN. Los arreglos de RVC y la voz de referencia no necesitan nada.

## 7. Lo que no he podido comprobar

- **Cómo suena nada.** No he escuchado ni ejecutado ningún modelo.
- **arXiv, MVSEP y las páginas de GitHub no se abren desde aquí.** Los artículos los he leído en Hugging Face cuando estaban. Lo marcado con B es el extracto del buscador.
- **Memoria para entrenar con 6-8 GB:** solo consta para HSVC. No he encontrado datos de Seed-VC ni de ACE-Step.
- **Español cantado, trap, reguetón y voz con afinador:** no he encontrado ninguna prueba con personas.
- **Si los arreglos del RVC de 2026 se notan.** Sus autores no publican medidas.
- **El derecho a usar los pesos de HSVC en un programa que se distribuye.** Es una decisión legal, no técnica.

## 8. Lo que solo puede hacer la persona dueña

- Decir qué tarjeta NVIDIA tiene. De eso dependen el paso 3 y Seed-VC.
- Decidir si acepta la duda de licencia de HSVC o prefiere pagar el tiempo de una base propia.
- Escribir al autor de Leap Xe para pedir licencia, y a CHiAKi si el programa llega a cobrar.
- Escuchar las comparaciones y votar.

De la memoria del proyecto solo he usado dos datos: que la voz entrenada es la prioridad y que aún no se sabe qué tarjeta tiene.
