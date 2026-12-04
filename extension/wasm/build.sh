#!/usr/bin/env bash
# Builds extension/aimon_core.wasm from tailmon_core.c with emscripten (CI: .github/workflows/extension.yml).
#   extension/wasm/build.sh [out.wasm]
# A standalone module with no JS glue: popup/pet.js instantiates it and gives every import a stub (the core does no
# I/O). Memory grows on demand (a species pack is 8-18 MB).
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$here/../.."
out="${1:-$here/../aimon_core.wasm}"
emcc -O2 -std=gnu11 -I"$root" \
  "$here/aimon_wasm.c" "$here/inflate.c" "$root/tailmon_core.c" \
  -sSTANDALONE_WASM=1 -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=64MB -sMAXIMUM_MEMORY=1GB -sSTACK_SIZE=1MB \
  -sERROR_ON_UNDEFINED_SYMBOLS=1 -Wl,--no-entry \
  -sEXPORTED_FUNCTIONS=_aw_alloc,_aw_free,_aw_open,_aw_close,_aw_step,_aw_paint,_aw_click,_aw_get \
  -o "$out"
ls -l "$out"
