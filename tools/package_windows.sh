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
# La copia de build/win solo se renueva al enlazar el programa: si lo unico que ha cambiado es Python, seria la de antes.
rm -rf "$BUILD/ai_worker"
cp -r "$ROOT/ai/worker" "$BUILD/ai_worker"
# Trabajador de voz: solo el codigo (sin pruebas ni caches de Python)
mkdir -p "$OUT/ai_worker"
cp "$BUILD/ai_worker/voice_worker.py" "$BUILD/ai_worker/requirements.txt" "$OUT/ai_worker/"
# Motor GPU (NVIDIA CUDA): lista aparte con las ruedas CUDA de PyTorch. Solo se descarga si se elige.
[ -f "$BUILD/ai_worker/requirements-cuda.txt" ] && cp "$BUILD/ai_worker/requirements-cuda.txt" "$OUT/ai_worker/"
# Audio desde enlaces: solo la lista con sus huellas. Los paquetes los baja la persona si lo pide: PyAV trae piezas GPL
# (x264, x265) y no puede ir dentro del programa (ver LICENSES.md).
cp "$BUILD/ai_worker/requirements-enlaces.txt" "$OUT/ai_worker/"
# Canciones cantadas: solo la lista con sus huellas. La voz guia y sus paquetes los baja la persona si pulsa instalar.
cp "$BUILD/ai_worker/requirements-guia.txt" "$OUT/ai_worker/"
# IA de musica: su programa y sus listas. La red (6 GB) y los paquetes los baja la persona si pulsa instalar.
cp "$BUILD/ai_worker/music_worker.py" "$BUILD/ai_worker/requirements-music.txt" "$BUILD/ai_worker/requirements-music-torch.txt" \
   "$BUILD/ai_worker/requirements-music-cuda.txt" "$OUT/ai_worker/"
mkdir -p "$OUT/ai_worker/surge_music"
cp "$BUILD"/ai_worker/surge_music/*.py "$OUT/ai_worker/surge_music/"
mkdir -p "$OUT/ai_worker/surge_voice"
cp "$BUILD"/ai_worker/surge_voice/*.py "$BUILD/ai_worker/surge_voice/sonidos.npz" "$OUT/ai_worker/surge_voice/"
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
No se envia tu audio ni ningun dato tuyo a internet. Solo se descarga algo si
instalas el motor de voz o las herramientas de "Audio desde enlaces" (lo pide
antes y dice que descarga y de donde), o si pegas un enlace para bajarlo. Para
eso hace falta Python 3.12, 3.13 o 3.14 de python.org.

Las funciones marcadas como PENDIENTE llegaran en proximas versiones.
TXT
( cd "$ROOT/dist" && rm -f "$NAME.zip" && zip -qr "$NAME.zip" "$NAME" )
( cd "$ROOT/dist" && sha256sum "$NAME.zip" > "$NAME.zip.sha256" )
# Herramienta de medida (1.9), en un zip aparte: NO va en el portable ni en el instalador.
if [ -f "$BUILD/surge_bench.exe" ]; then
    BENCH="SurgeStudioAI-${VERSION}-Medidas-x64"
    rm -rf "$ROOT/dist/$BENCH" "$ROOT/dist/$BENCH.zip"
    mkdir -p "$ROOT/dist/$BENCH"
    cp "$BUILD/surge_bench.exe" "$ROOT/dist/$BENCH/"
    x86_64-w64-mingw32-strip "$ROOT/dist/$BENCH/surge_bench.exe"
    cat > "$ROOT/dist/$BENCH/LEEME.txt" <<'TXT'
surge_bench: mide el rendimiento del motor de SURGE STUDIO AI en este ordenador.
Usa solo audio sintetico generado por el propio programa: no lee ni envia nada tuyo.

  surge_bench.exe > medidas.md          (completo, unos minutos)
  surge_bench.exe --quick > medidas.md  (rapido)

El resultado es una tabla en Markdown (carga del motor, bloques que llegan tarde,
exportacion, guardar/abrir proyectos...). Ver docs/PERFORMANCE.md.
TXT
    ( cd "$ROOT/dist" && zip -qr "$BENCH.zip" "$BENCH" && sha256sum "$BENCH.zip" > "$BENCH.zip.sha256" )
fi
ls -la "$ROOT/dist"
