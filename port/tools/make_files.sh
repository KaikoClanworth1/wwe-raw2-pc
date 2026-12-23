#!/usr/bin/env bash
# port/src/raw2_files.inc: name, size and checksum of every file on the European disc, from the owner's image.
# Only needed again if the checksum in raw2_disc.c changes.   bash port/tools/make_files.sh <image.iso>
set -euo pipefail
PORT="$(cd "$(dirname "$0")/.." && pwd -W)"; mkdir -p "$PORT/build"
"/c/Program Files/LLVM/bin/clang-cl.exe" -nologo -O2 -MT -W0 -DRAW2_DISC_MAKE_LIST -D_CRT_SECURE_NO_WARNINGS "$PORT/src/raw2_disc.c" -o "$PORT/build/make_files.exe"
"$PORT/build/make_files.exe" "$1" | tr -d '\r' > "$PORT/src/raw2_files.inc.new"
mv "$PORT/src/raw2_files.inc.new" "$PORT/src/raw2_files.inc"; wc -l "$PORT/src/raw2_files.inc"
