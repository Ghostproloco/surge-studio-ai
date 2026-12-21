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
tools/package_windows.sh   # dist/SurgeStudioAI-<versión>-Portable-x64.zip
```
SDL2 2.30.11 para mingw está en `third_party/sdl2/x86_64-w64-mingw32` (solo cabeceras,
bibliotecas de importación y `SDL2.dll`). El runtime de GCC se enlaza estático.

## Windows con Visual Studio 2022 (sin probar todavía)
Descargar `SDL2-devel-2.30.11-VC.zip` de las publicaciones oficiales de SDL, definir
`SDL2_DIR` y abrir la carpeta con CMake. El `CMakeLists.txt` usa `find_package(SDL2)` cuando
no es mingw. Pendiente de verificar.

## Prueba de la interfaz sin pantalla
`tools/ui_smoke.sh <carpeta>` arranca la app en Xvfb con audio sintético y guarda capturas.
