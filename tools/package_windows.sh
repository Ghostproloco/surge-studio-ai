#!/usr/bin/env bash
# Crea la version portable para Windows x64 a partir de build/win.
# Uso: tools/package_windows.sh   (despues de: cmake --build --preset windows-release)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/win"
VERSION="$(sed -n 's/^ *VERSION \([0-9.]*\)$/\1/p' "$ROOT/CMakeLists.txt" | head -1)"
NAME="SurgeStudioAI-${VERSION}-Portable-x64"
OUT="$ROOT/dist/$NAME"
rm -rf "$OUT" "$ROOT/dist/$NAME.zip"
mkdir -p "$OUT"
cp "$BUILD/SurgeStudio.exe" "$BUILD/SDL2.dll" "$OUT/"
x86_64-w64-mingw32-strip "$OUT/SurgeStudio.exe"
cp -r "$BUILD/assets" "$OUT/assets"
cp -r "$BUILD/ai_worker" "$OUT/ai_worker"
cp -r "$ROOT/licenses" "$OUT/licenses"
cp "$ROOT/LICENSES.md" "$OUT/licenses/INVENTARIO.md"
cat > "$OUT/LEEME.txt" <<TXT
SURGE STUDIO AI ${VERSION} - version portable para Windows 10/11 x64

1. Descomprime esta carpeta donde quieras (por ejemplo en Documentos).
2. Abre SurgeStudio.exe.
   Windows SmartScreen puede avisar porque el ejecutable aun no esta firmado:
   "Mas informacion" > "Ejecutar de todas formas".
3. Requisitos: tarjeta grafica con OpenGL 3.3 y una salida de audio (WASAPI).

Los ajustes se guardan en %APPDATA%\\SURGERAPS\\SurgeStudioAI.
Los proyectos, por defecto, en Documentos\\SURGE STUDIO AI\\Proyectos.
No se envia ningun dato a internet.

Las funciones marcadas como PENDIENTE llegaran en proximas versiones.
TXT
( cd "$ROOT/dist" && rm -f "$NAME.zip" && zip -qr "$NAME.zip" "$NAME" )
( cd "$ROOT/dist" && sha256sum "$NAME.zip" > "$NAME.zip.sha256" )
ls -la "$ROOT/dist"
