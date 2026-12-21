#!/usr/bin/env bash
# Crea la version portable para Windows x64 a partir de build/win.
# Uso: tools/package_windows.sh   (despues de: cmake --build --preset windows-release)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build/win"
VERSION="$(sed -n 's/^ *VERSION \([0-9.]*\)$/\1/p' "$ROOT/CMakeLists.txt" | head -1)"
LABEL="$(sed -n 's/^set(SURGE_VERSION_LABEL "\(.*\)")$/\1/p' "$ROOT/CMakeLists.txt" | head -1)"
[ -n "$LABEL" ] && VERSION="${VERSION}-${LABEL}"
NAME="SurgeStudioAI-${VERSION}-Portable-x64"
OUT="$ROOT/dist/$NAME"
rm -rf "$OUT" "$ROOT/dist/$NAME.zip"
mkdir -p "$OUT"
cp "$BUILD/SurgeStudio.exe" "$BUILD/SDL2.dll" "$OUT/"
x86_64-w64-mingw32-strip "$OUT/SurgeStudio.exe"
cp -r "$BUILD/assets" "$OUT/assets"
# Trabajador de voz: solo el codigo (sin pruebas ni caches de Python)
mkdir -p "$OUT/ai_worker"
cp "$BUILD/ai_worker/voice_worker.py" "$BUILD/ai_worker/requirements.txt" "$OUT/ai_worker/"
# Motor GPU (NVIDIA CUDA): lista aparte con las ruedas CUDA de PyTorch. Solo se descarga si se elige.
[ -f "$BUILD/ai_worker/requirements-cuda.txt" ] && cp "$BUILD/ai_worker/requirements-cuda.txt" "$OUT/ai_worker/"
mkdir -p "$OUT/ai_worker/surge_voice"
cp "$BUILD"/ai_worker/surge_voice/*.py "$OUT/ai_worker/surge_voice/"
# Codigo de Demucs (MIT) para separar pistas, con su licencia. Sin pesos de modelos.
mkdir -p "$OUT/ai_worker/surge_voice/demucs"
cp "$BUILD"/ai_worker/surge_voice/demucs/*.py "$BUILD/ai_worker/surge_voice/demucs/LICENSE" "$OUT/ai_worker/surge_voice/demucs/"
# Codificador MP3 LAME (LGPL): DLL aparte, cargada en tiempo de ejecucion, con su codigo fuente.
LAME_DLL="$ROOT/build/lame/win/libmp3lame-0.dll"
if [ ! -f "$LAME_DLL" ]; then
    echo "Falta $LAME_DLL: ejecuta antes tools/build_lame.sh win"
    exit 1
fi
cp "$LAME_DLL" "$OUT/"
cp -r "$ROOT/licenses" "$OUT/licenses"
cp "$ROOT/third_party/lame/lame-3.100.tar.gz" "$ROOT/third_party/lame/README.md" "$OUT/licenses/"
mv "$OUT/licenses/README.md" "$OUT/licenses/LAME-LEEME.md"
cp "$ROOT/LICENSES.md" "$OUT/licenses/INVENTARIO.md"
cat > "$OUT/LEEME.txt" <<TXT
SURGE STUDIO AI ${VERSION} - RICJURAM STUDIOS - Windows 10/11 x64

1. Descomprime esta carpeta donde quieras (por ejemplo en Documentos).
2. Abre SurgeStudio.exe.
   Windows SmartScreen puede avisar porque el ejecutable aun no esta firmado:
   "Mas informacion" > "Ejecutar de todas formas".
3. Requisitos: tarjeta grafica con OpenGL 3.3 y una salida de audio (WASAPI).

Los ajustes se guardan en %APPDATA%\\SURGERAPS\\SurgeStudioAI.
Los proyectos, por defecto, en Documentos\\SURGE STUDIO AI\\Proyectos.
No se envia ningun dato a internet. Solo se descarga algo si instalas el motor
de voz desde Voice Lab (lo pide antes y dice que descarga y de donde). Para eso
hace falta Python 3.12, 3.13 o 3.14 de python.org.

Las funciones marcadas como PENDIENTE llegaran en proximas versiones.
TXT
( cd "$ROOT/dist" && rm -f "$NAME.zip" && zip -qr "$NAME.zip" "$NAME" )
( cd "$ROOT/dist" && sha256sum "$NAME.zip" > "$NAME.zip.sha256" )
ls -la "$ROOT/dist"
