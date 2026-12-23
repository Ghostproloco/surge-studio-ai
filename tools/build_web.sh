#!/usr/bin/env bash
# Compila la version web (WebAssembly) y deja la carpeta lista para publicar en dist/web/.
#   dist/web/app/   -> index.html + obrero.js + surge.js + surge.wasm + surge.data, licencias.html + licencias/, el codificador MP3 (lame.js + lame.wasm, y su
#                      licencia; se compila aparte con tools/build_lame.sh web) y lo de la pantalla de inicio: app.webmanifest +
#                      icono-*.png (se dibujan con tools/make_icon.py --web web)
# Requisitos: emsdk activado (source <emsdk>/emsdk_env.sh).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
command -v emcmake >/dev/null || { echo "Falta emsdk: source <emsdk>/emsdk_env.sh"; exit 1; }
[ -f build/lame/web/lame.wasm ] || tools/build_lame.sh web
emcmake cmake -S . -B build/web -G Ninja -DCMAKE_BUILD_TYPE=Release -DSURGE_BUILD_TESTS=OFF >/dev/null
cmake --build build/web
VER="$(sed -n 's/^ *VERSION \([0-9.]*\)$/\1/p' CMakeLists.txt | head -1)"
STAMP="${VER}-$(date -u +%Y%m%d%H%M)"
OUT="dist/web/app"
rm -rf dist/web && mkdir -p "$OUT"
cp build/web/surge.wasm build/web/surge.data web/obrero.js web/app.webmanifest web/icono-*.png "$OUT/"
cp build/lame/web/lame.js build/lame/web/lame.wasm build/lame/web/LAME-COPYING.txt third_party/lame/lame-3.100.tar.gz "$OUT/"
# Las licencias de lo que se reparte, y una pagina que las ensena (la abre «Acerca de»).
mkdir -p "$OUT/licencias"
cp licenses/DearImGui-MIT.txt licenses/SDL2-zlib.txt licenses/miniaudio-MIT0-or-PD.txt licenses/nlohmann-json-MIT.txt licenses/Inter-OFL.txt licenses/JetBrainsMono-OFL.txt "$OUT/licencias/"
cp web/licencias.html "$OUT/"
# Quien vuelve a una pestana de la version de antes (Atras, o el navegador que la restaura) trae su pagina de la memoria y este archivo nuevo: juntos no
# arrancan. Se nota en la version que pide la pagina, y se recarga una vez.
{ printf "if (typeof window === 'object' && window.Module && Module.locateFile && Module.locateFile('') !== '?v=%s') { try { if (!(Date.now() - sessionStorage.getItem('surge-otra') < 30000)) { sessionStorage.setItem('surge-otra', Date.now()); location.reload(); } } catch (e) {} throw new Error('hay una version nueva del estudio. Recarga la pagina.'); }\n" "$STAMP"; cat build/web/surge.js; } > "$OUT/surge.js"
peso() { stat -c %s "$OUT/$1" 2>/dev/null || stat -f %z "$OUT/$1"; }
sed "s/__SURGE_VERSION__/${STAMP}/; s/__WASM_BYTES__/$(peso surge.wasm)/; s/__DATA_BYTES__/$(peso surge.data)/" web/app.html > "$OUT/index.html"
echo "Version web ${STAMP} en $OUT:"
ls -la "$OUT"
