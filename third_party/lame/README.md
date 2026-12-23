# LAME 3.100 (codificador MP3)

- Licencia: GNU LGPL 2.0 o posterior (`licenses/LAME-LGPL.txt`).
- Uso: biblioteca dinamica **cargada en tiempo de ejecucion** (`services/export/mp3_writer.cpp`).
  El programa no se enlaza con ella ni incluye sus cabeceras: se puede sustituir
  `libmp3lame-0.dll` por otra version compatible sin recompilar SURGE STUDIO AI.
- Codigo fuente: `lame-3.100.tar.gz` de https://lame.sourceforge.io
  (SHA-256 `ddfe36cab873794038ae2c1210557ad34857a4b6bdc515785d1da9e175b1da1e`).
  `tools/build_lame.sh` lo descarga aqui (no se guarda en el repositorio) y el paquete
  de Windows lo incluye en `licenses/lame-3.100.tar.gz` para cumplir la LGPL.
- Unico cambio, solo de compilacion: en `include/libmp3lame.sym` se quitan
  `lame_init_old`, `hip_*` y `lame_decode*` (no existen sin decodificador y MinGW no enlaza).
- Opciones: `--enable-shared --disable-static --disable-frontend --disable-decoder`.
- En la web: `tools/build_lame.sh web` lo compila como otro módulo de WebAssembly (`lame.js` y `lame.wasm`). La página lo carga aparte del
  programa y se puede sustituir por otro con las mismas funciones. Se publica con su licencia y con `lame-3.100.tar.gz` al lado.
