#!/usr/bin/env bash
# What a player gets, from the last build, in port/build/release/ (deploy.sh and package.sh use it): the launcher, the game's
# program WITHOUT the game's code, and the folder "build" with which the launcher makes that code on the player's PC
# (gamedll/kit.py, docs/install-build.md). The .map and .pdb of exactly this program go to port/build/release_symbols/.
set -euo pipefail
PORT="$(cd "$(dirname "$0")/.." && pwd)"; B="$PORT/build"; R="$B/release"; Y="$B/release_symbols"
[ -f "$B/wwe_raw2.exe" ] && [ -f "$B/WWE RAW 2 Launcher.exe" ] || { echo "not built: bash port/tools/build.sh"; exit 1; }
# RAW2_SAME_RELEASE=1: the one that is there (package.sh after deploy.sh: what the owner tried is what goes out)
[ -n "${RAW2_SAME_RELEASE:-}" ] && [ -f "$R/build/kit.txt" ] && { rm -f "$R/raw2_launcher.ini"; echo "the release that is there:"; cat "$R/build/kit.txt"; exit 0; }
rm -rf "$R" "$Y"; mkdir -p "$R" "$Y"
bash "$PORT/tools/limit.sh" python "$PORT/tools/gamedll/kit.py" "$R"
mv "$R/WWE RAW 2.pdb" "$R/WWE RAW 2.map" "$Y/"
cp -p "$B/WWE RAW 2 Launcher.exe" "$PORT/redist/SDL3.dll" "$PORT/redist/SDL3 license.txt" "$PORT/Licenses.txt" "$PORT/Read Me.txt" "$PORT/release/recomplauncher.json" "$R/"
python "$PORT/tools/report_symbols.py" "$R/WWE RAW 2.exe" "$Y/WWE RAW 2.map"
