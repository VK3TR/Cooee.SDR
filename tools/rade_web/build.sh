#!/bin/sh
# Build web/rade.wasm: the FreeDV RADE v1/v2 receiver for the browser page.
#
# Needs Emscripten (emsdk; tested with emcc 7.0.5), cmake, git and network access (rade_c's
# build downloads the Opus 1.6.1 release and checks its SHA-256). Usage:
#   . ~/emsdk/emsdk_env.sh && tools/rade_web/build.sh [work-dir]
# rade_c is pinned below; a newer commit needs the web page tested again. web/rade.wasm is
# committed (GitHub Pages serves it beside index.html) with its notices in web/rade-LICENSES.txt:
# update that file too when the pinned versions change.
set -eu
RADE_URL=https://github.com/freedv/rade_c.git
RADE_COMMIT=e60b1b3
HERE=$(cd "$(dirname "$0")" && pwd)
TOP=$(cd "$HERE/../.." && pwd)
WORK=${1:-$TOP/build-rade}

command -v emcc >/dev/null || { echo "emcc not found: source emsdk_env.sh first" >&2; exit 1; }
mkdir -p "$WORK"
if [ ! -d "$WORK/rade_c/.git" ]; then
    git clone -q "$RADE_URL" "$WORK/rade_c"
fi
git -C "$WORK/rade_c" checkout -q "$RADE_COMMIT"

emcmake cmake -S "$WORK/rade_c" -B "$WORK/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS="-msimd128" >/dev/null
cmake --build "$WORK/build" -j"$(nproc 2>/dev/null || echo 4)" --target rade >/dev/null

OPUS=$WORK/build/build_opus-prefix/src/build_opus
# Include order as rade_c's rade_rx_wav (Opus's kiss_fft.h before rade_c's). Standalone
# module: only WASI stubs to supply (the page gives them). The heap grows as rade_open and
# FARGAN need (140-175 MB in use, measured in Node).
emcc -O3 -msimd128 -std=gnu11 \
    -I"$OPUS/dnn" -I"$OPUS/celt" -I"$OPUS/include" -I"$OPUS" -I"$WORK/rade_c/src" \
    "$HERE/rade_web.c" "$WORK/build/src/librade.a" "$OPUS/.libs/libopus.a" -lm \
    -sSTANDALONE_WASM=1 --no-entry -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=64MB \
    -sSTACK_SIZE=1MB -sFILESYSTEM=0 \
    -o "$TOP/web/rade.wasm"
ls -l "$TOP/web/rade.wasm"
