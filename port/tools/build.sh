#!/usr/bin/env bash
# Configure (first time) and build Release on CPUs 12-15 at low priority: bash port/tools/build.sh [target]
set -uo pipefail
PORT="$(cd "$(dirname "$0")/.." && pwd)"; cd "$PORT"
LLVM="C:/Program Files/LLVM/bin"
# one build at a time across the main folder and every chat's work tree
R="$(cd .. && pwd)"; case "$(basename "$R")" in work_*) R="$(cd "$R/.." && pwd)";; esac; L="$R/port/.build.lock"
# ninja: RAW2_NINJA, else the path in port/tools/ninja.path of the main folder (not shared), else the one on PATH
NINJA="${RAW2_NINJA:-$(cat "$R/port/tools/ninja.path" 2>/dev/null | tr -d '\r\n')}"; NINJA="${NINJA:-$(command -v ninja)}"
[ -n "$NINJA" ] || { echo "build FAILED: no ninja (set RAW2_NINJA, or put ninja on PATH)"; exit 1; }
for i in $(seq 1 600); do
  mkdir "$L" 2>/dev/null && break
  [ -n "$(find "$L" -maxdepth 0 -mmin +40 2>/dev/null)" ] && rmdir "$L" 2>/dev/null
  [ "$i" = 600 ] && { echo "build FAILED: the build lock is held ($L)"; exit 1; }
  sleep 3
done
trap 'rmdir "$L" 2>/dev/null' EXIT
if [ ! -f build/build.ninja ]; then
  cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_MAKE_PROGRAM="$NINJA" \
    -DCMAKE_C_COMPILER="$LLVM/clang-cl.exe" -DCMAKE_CXX_COMPILER="$LLVM/clang-cl.exe" \
    -DCMAKE_LINKER="$LLVM/lld-link.exe" -DCMAKE_AR="$LLVM/llvm-lib.exe" -DCMAKE_RC_COMPILER="$LLVM/llvm-rc.exe" -DCMAKE_MT="$LLVM/llvm-mt.exe" \
    > runs/configure.log 2>&1 || { tail -30 runs/configure.log; exit 1; }
fi
if bash tools/limit.sh "$NINJA" -C build -j "${RAW2_JOBS:-4}" -k 0 ${1:-wwe_raw2} > runs/build.log 2>&1; then echo "build ok"; else
  echo "build FAILED"; grep -E "error|fatal|undefined" runs/build.log | sort | uniq -c | sort -rn | head -${RAW2_ERRS:-50}; exit 1; fi
