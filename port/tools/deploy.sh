#!/usr/bin/env bash
# Put the built game and the launcher into Game/ the way a player's install does it: through the launcher,
# from the owner's image in Iso/ (only what is missing is copied), with the disc's icon. Saves and settings
# there are never touched.   bash port/tools/deploy.sh [--movies]      (--movies: convert the movies as well)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd -W)"; G="${RAW2_DEPLOY_TO:-$ROOT/Game}"; R="$ROOT/port/build/release"
bash "$(dirname "$0")/release.sh"
ISO="${RAW2_ISO:-$(ls "$ROOT"/Iso/*.iso 2>/dev/null | head -1 || true)}"      # (either disc will do)
export RAW2_BUILD_AFFINITY="${RAW2_BUILD_AFFINITY:-F000}" RAW2_BUILD_JOBS="${RAW2_BUILD_JOBS:-4}"      # the game's code is built there, as on a player's PC: 3 minutes
r=0; RAW2_NO_WINDOW=1 "$R/WWE RAW 2 Launcher.exe" --install "$ISO" --to "$G" "$@" | tail -2 || r=$?
[ $r = 8 ] && echo "the game is running from $G: close it first"
[ $r = 0 ] || exit $r
python "$ROOT/port/icon/check_icon.py" "$G/WWE RAW 2.exe" | sed -n 1p
ls -la "$G"; echo "deployed $(date)"
