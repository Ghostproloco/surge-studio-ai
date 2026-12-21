#!/usr/bin/env bash
# Prueba de humo de la interfaz en Linux sin pantalla (Xvfb), con HOME aislado.
# Genera audio sintetico, abre la app con esos archivos y guarda capturas.
# Requisitos: Xvfb, xdotool, ImageMagick (import), python3 con numpy.
# Uso: tools/ui_smoke.sh <carpeta-de-salida>
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${1:?carpeta de salida}"
mkdir -p "$OUT/home/.config/surge-studio-ai" "$OUT/audio"
echo '{"firstRunDone": true}' > "$OUT/home/.config/surge-studio-ai/settings.json"
python3 "$ROOT/tools/make_fixtures.py" "$OUT/audio"
Xvfb :97 -screen 0 1600x900x24 >/dev/null 2>&1 & XPID=$!
trap 'kill $APID $XPID 2>/dev/null || true' EXIT
sleep 1
export DISPLAY=:97 HOME="$OUT/home" XDG_CONFIG_HOME="$OUT/home/.config"
"$ROOT/build/linux/SurgeStudio" "$OUT"/audio/*.wav >"$OUT/app.log" 2>&1 & APID=$!
sleep 5
import -window root "$OUT/01_inicio.png"
xdotool key space; sleep 2
import -window root "$OUT/02_reproduciendo.png"
xdotool key space
echo "Capturas en $OUT"
