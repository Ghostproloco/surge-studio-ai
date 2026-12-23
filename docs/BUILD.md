# Compilación

## Linux (Ubuntu 24.04)
```bash
sudo apt-get install -y build-essential cmake ninja-build libsdl2-dev libgl1-mesa-dev libasound2-dev
cmake --preset linux-release && cmake --build --preset linux-release
./build/linux/surge_tests
```

## Windows x64 desde Linux (compilación cruzada, la que se usa para publicar)
```bash
sudo apt-get install -y mingw-w64 cmake ninja-build zip
cmake --preset windows-release && cmake --build --preset windows-release
tools/build_lame.sh win    # build/lame/win/libmp3lame-0.dll (LAME 3.100, LGPL; descarga y comprueba el SHA-256)
tools/package_windows.sh   # dist/SurgeStudioAI-<versión>-Portable-x64.zip
sudo apt-get install -y nsis
tools/build_installer.sh   # dist/SurgeStudioAI-<versión>-Setup-x64.exe
```
SDL2 2.30.11 para mingw está en `third_party/sdl2/x86_64-w64-mingw32` (solo cabeceras,
bibliotecas de importación y `SDL2.dll`). El runtime de GCC se enlaza estático.
El icono (`apps/desktop/surge.ico`) se regenera con `python3 tools/make_icon.py` (necesita Pillow).

### MP3 (LAME)
El programa **no enlaza** LAME: lo carga al exportar (`services/export/mp3_writer.cpp`) desde
`SURGE_LAME_PATH`, la carpeta del ejecutable o las rutas del sistema. `tools/build_lame.sh` deja la
biblioteca en `build/lame/<win|linux>` con un único cambio de compilación documentado en
`third_party/lame/README.md`. El paquete de Windows lleva la DLL, la licencia y el código fuente.
Las pruebas MP3 (`surge_tests mp3`) usan `build/lame/linux/libmp3lame.so.0` (`tools/build_lame.sh linux`)
o `SURGE_LAME_PATH`; **si no la encuentran, fallan** en vez de darse por buenas.

### Instalador
`tools/installer/surge.nsi` (NSIS 3, en español): instalación por usuario en
`%LOCALAPPDATA%\Programs\SURGE STUDIO AI` sin permisos de administrador, accesos directos, desinstalador
en "Aplicaciones instaladas" (borra solo la carpeta del programa). Sin firma: hace falta un certificado
de firma de código (de pago) y `osslsigncode` o `signtool`.

## Windows con Visual Studio 2022 (sin probar todavía)
Descargar `SDL2-devel-2.30.11-VC.zip` de las publicaciones oficiales de SDL, definir
`SDL2_DIR` y abrir la carpeta con CMake. El `CMakeLists.txt` usa `find_package(SDL2)` cuando
no es mingw. Pendiente de verificar.

## Web (WebAssembly)
Necesita emsdk (probado con Emscripten 7.0.5):
```
source <emsdk>/emsdk_env.sh
tools/build_lame.sh web     # build/lame/web/: el codificador MP3, aparte (si falta, lo llama build_web.sh)
tools/build_web.sh          # deja dist/web/app/: index.html, surge.js, surge.wasm, surge.data, obrero.js, lame.js, lame.wasm (con su licencia y su código), app.webmanifest e icono-*.png
```
Si la red no deja descargar el port de SDL2, clona SDL `release-2.32.10` y usa
`EMCC_LOCAL_PORTS="sdl2=/ruta/a/SDL"`. La página `web/app.html` es la plantilla
(el script pone la versión en las URL para que el navegador no use una copia vieja).
No hace falta ninguna cabecera especial en el servidor (no usa hilos).

## Pruebas de plugins VST3
`surge_tests` compila y carga su propio plugin de prueba (`build/<x>/test_plugins/SurgeTestGain.vst3`).
Para probar además plugins de otros fabricantes, pasa sus carpetas `.vst3` separadas por `;`:
```bash
SURGE_VST3_EXTRA="/ruta/a/again-sample-accurate.vst3;/ruta/a/adelay.vst3" ./build/linux/surge_tests vst3
```
Sin la variable, la prueba `vst3_plugins_externos` dice que no probó ningún plugin externo.
Los ejemplos de Steinberg se compilan desde el SDK completo (https://github.com/steinbergmedia/vst3sdk) con
`-DSMTG_ENABLE_VSTGUI_SUPPORT=OFF -DSMTG_ENABLE_VST3_HOSTING_EXAMPLES=OFF`; no forman parte del proyecto.
Comprobación de memoria usada en la 0.9: compilar `surge_tests` con `-fsanitize=address,undefined` y ejecutar
`surge_tests vst3` con `ASAN_OPTIONS=detect_leaks=1`.

## Prueba de la interfaz sin pantalla
`tools/ui_smoke.sh <carpeta>` arranca la app en Xvfb con audio sintético y guarda capturas.

## Probar la grabación sin hardware (Linux)
PulseAudio con un sumidero nulo hace de "cable" entre la salida y la entrada:
```
pulseaudio -n -F pa.pa --exit-idle-time=-1 --daemonize=yes
# pa.pa:
#   load-module module-native-protocol-unix
#   load-module module-null-sink sink_name=loop
#   set-default-sink loop
#   set-default-source loop.monitor
```
Con eso la app abre entrada y salida reales (dúplex), "Medir latencia" mide el bucle y lo grabado
contiene lo que sonó. Si la app se arranca con otro `HOME`, pasa `PULSE_SERVER=unix:<socket>` y copia la
`cookie` de PulseAudio. Ojo: con la CPU saturada PulseAudio cambia su latencia y la medición se rechaza.
En la web, Chromium con `--use-fake-device-for-media-stream --use-fake-ui-for-media-stream` da un
micrófono simulado (pitidos) con permiso concedido.


## Pruebas del trabajador de voz (Python)
Necesitan un entorno con `ai/worker/requirements.txt` (Python 3.12–3.14):
```
python3 -m venv /tmp/vl && /tmp/vl/bin/pip install --only-binary=:all: -r ai/worker/requirements.txt
cd ai/worker && /tmp/vl/bin/python -m unittest discover -s tests -v
```
Hay 59 pruebas (`test_gpu.py`, desde 1.1.0-alpha.1, prueba la precisión mixta, la acumulación de
gradiente, la recuperación de falta de memoria con fallos simulados, el comando `hw` y el aviso de GPU demasiado antigua; su prueba de GPU
real solo corre si hay una GPU CUDA). Sin modelos base se saltan 4 (lo dicen); la del banco mel se salta si no está
`librosa` (no es dependencia del motor). Para todas, descarga los modelos base con el propio
trabajador y apunta `SURGE_VOICE_BASE` a esa carpeta; la prueba de los preentrenados de 40k los
busca en `$SURGE_VOICE_BASE/pretrained_v2/` (`f0G40k.pth`, `f0D40k.pth`; los descarga el propio
trabajador la primera vez que entrena a 40k):
```
echo '{"base_dir": "/tmp/vbase"}' > /tmp/req.json
/tmp/vl/bin/python -I voice_worker.py fetch-base /tmp/req.json
SURGE_VOICE_BASE=/tmp/vbase /tmp/vl/bin/python -m unittest discover -s tests -v
```

Separación de pistas (v0.8): las pruebas usan un HTDemucs diminuto creado al vuelo. La prueba con el
modelo oficial solo corre si `SURGE_STEMS_MODEL` apunta al archivo descargado
(`htdemucs_955717e8-8726e21a.th`, SHA-256 `8726e21a…faa8b4`); si además `SURGE_STEMS_SPEECH` apunta a
un WAV de habla real (por ejemplo LibriSpeech, CC BY 4.0; no va en el repositorio), comprueba también la voz:
```bash
SURGE_STEMS_MODEL=/ruta/htdemucs_955717e8-8726e21a.th SURGE_STEMS_SPEECH=/ruta/habla.wav \
  /tmp/vl/bin/python -m unittest tests.test_stems -v
```
Las pruebas usan solo señales y modelos sintéticos (pesos aleatorios o un modelo diminuto); ningún
audio ni modelo real. Tardan unos 4 minutos en 4 núcleos de CPU.
