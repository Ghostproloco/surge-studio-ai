#!/usr/bin/env bash
# Crea el instalador de Windows (NSIS) a partir de la carpeta portable.
# Uso: tools/package_windows.sh && tools/build_installer.sh
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
NUMVERSION="$(sed -n 's/^ *VERSION \([0-9.]*\)$/\1/p' "$ROOT/CMakeLists.txt" | head -1)"
VERSION="$NUMVERSION"
LABEL="$(sed -n 's/^set(SURGE_VERSION_LABEL "\(.*\)")$/\1/p' "$ROOT/CMakeLists.txt" | head -1)"
[ -n "$LABEL" ] && VERSION="${VERSION}-${LABEL}"
SRC="$ROOT/dist/SurgeStudioAI-${VERSION}-Portable-x64"
OUT="$ROOT/dist/SurgeStudioAI-${VERSION}-Setup-x64.exe"
[ -d "$SRC" ] || { echo "Falta $SRC: ejecuta antes tools/package_windows.sh"; exit 1; }
command -v makensis >/dev/null || { echo "Falta makensis (paquete nsis)"; exit 1; }
rm -f "$OUT"
makensis -V2 -DVERSION="$VERSION" -DNUMVERSION="$NUMVERSION" -DSRCDIR="$SRC" -DOUTFILE="$OUT" -DICON="$ROOT/apps/desktop/surge.ico" \
    "$ROOT/tools/installer/surge.nsi"
( cd "$ROOT/dist" && sha256sum "$(basename "$OUT")" > "$(basename "$OUT").sha256" )
ls -la "$OUT"
