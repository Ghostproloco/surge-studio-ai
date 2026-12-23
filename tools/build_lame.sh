#!/usr/bin/env bash
# Compila el codificador MP3 LAME 3.100 (LGPL 2.0) como biblioteca dinamica.
# SURGE STUDIO AI no la enlaza: la carga en tiempo de ejecucion (services/export/mp3_writer.cpp),
# asi que se puede sustituir por otra version compatible sin recompilar el programa.
#
# Uso: tools/build_lame.sh win     -> build/lame/win/libmp3lame-0.dll   (MinGW-w64, para el paquete de Windows)
#      tools/build_lame.sh linux   -> build/lame/linux/libmp3lame.so.0  (para las pruebas: SURGE_LAME_PATH=...)
#      tools/build_lame.sh web     -> build/lame/web/lame.js y lame.wasm (con emsdk activado). Es un modulo aparte del programa, con su
#                                     propia memoria: la pagina lo carga solo cuando se va a sacar un MP3, y se puede cambiar por otro.
#
# Unico cambio sobre el codigo original (solo de compilacion, no del codificador): en
# include/libmp3lame.sym se quitan las entradas lame_init_old, hip_* y lame_decode*, que no
# existen al compilar sin decodificador y hacen fallar el enlazado con MinGW.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TARGET="${1:-win}"
URL="https://downloads.sourceforge.net/project/lame/lame/3.100/lame-3.100.tar.gz"
SHA256="ddfe36cab873794038ae2c1210557ad34857a4b6bdc515785d1da9e175b1da1e"
TARBALL="$ROOT/third_party/lame/lame-3.100.tar.gz"
WORK="$ROOT/build/lame/src-$TARGET"
OUT="$ROOT/build/lame/$TARGET"

if [ ! -f "$TARBALL" ]; then
    echo "Descargando $URL"
    curl -fL --retry 3 -o "$TARBALL.part" "$URL"
    mv "$TARBALL.part" "$TARBALL"
fi
echo "$SHA256  $TARBALL" | sha256sum -c -

rm -rf "$WORK" "$OUT"
mkdir -p "$WORK" "$OUT"
tar -xzf "$TARBALL" -C "$WORK"
cd "$WORK/lame-3.100"
sed -i -e '/^lame_init_old$/d' -e '/^hip_/d' -e '/^lame_decode/d' include/libmp3lame.sym

COMMON=(--enable-shared --disable-static --disable-frontend --disable-decoder --disable-gtktest --disable-dependency-tracking)
# Lo que usa services/export/mp3_writer.cpp.
USED=lame_init,lame_set_in_samplerate,lame_set_out_samplerate,lame_set_num_channels,lame_set_mode,lame_set_brate,lame_set_VBR,lame_set_VBR_quality,lame_set_quality,lame_set_bWriteVbrTag,lame_init_params,lame_encode_buffer_ieee_float,lame_encode_flush,lame_get_lametag_frame,lame_close,get_lame_version,id3tag_init,id3tag_v2_only,id3tag_set_title,id3tag_set_comment,malloc,free
case "$TARGET" in
    win)
        ./configure --host=x86_64-w64-mingw32 --prefix="$WORK/inst" "${COMMON[@]}" > "$OUT/configure.log"
        make -j"$(nproc)" > "$OUT/make.log"
        make install > /dev/null
        cp "$WORK/inst/bin/libmp3lame-0.dll" "$OUT/"
        x86_64-w64-mingw32-strip "$OUT/libmp3lame-0.dll"
        ;;
    linux)
        ./configure --prefix="$WORK/inst" "${COMMON[@]}" > "$OUT/configure.log"
        make -j"$(nproc)" > "$OUT/make.log"
        make install > /dev/null
        cp -L "$WORK/inst/lib/libmp3lame.so.0" "$OUT/"
        ;;
    web)
        command -v emcc > /dev/null || { echo "Falta emsdk: source <emsdk>/emsdk_env.sh"; exit 1; }
        CFLAGS="-O3 -DNDEBUG" emconfigure ./configure --host=i686-unknown-linux-gnu --prefix="$WORK/inst" --enable-static --disable-shared --disable-frontend --disable-decoder --disable-gtktest --disable-dependency-tracking > "$OUT/configure.log" 2>&1
        emmake make -j"$(nproc)" > "$OUT/make.log" 2>&1
        emcc -O3 libmp3lame/.libs/libmp3lame.a -o "$OUT/lame.js" -sMODULARIZE=1 -sEXPORT_NAME=SurgeLame -sENVIRONMENT=web,worker,node -sFILESYSTEM=0 \
            -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=4MB -sSTACK_SIZE=1MB -sEXPORTED_FUNCTIONS="_${USED//,/,_}" -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAPF32
        ;;
    *) echo "Destino desconocido: $TARGET (win, linux o web)"; exit 1 ;;
esac
cp COPYING "$OUT/LAME-COPYING.txt"
ls -la "$OUT"
