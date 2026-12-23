#!/usr/bin/env bash
# Run the dev build against the unpacked disc, muted and out of sight:
#   bash port/tools/run.sh <name> [seconds] [ENV=VAL ...]
# Writes runs/<name>.out and runs/<name>.err, then prints ICALL problems and a symbolized crash.
# The game stops itself after [seconds] (RAW2_EXIT_AFTER); the timeout is only a backstop,
# and a leftover game is stopped by its own PID, never by name.
PORT="$(cd "$(dirname "$0")/.." && pwd)"; RAW2_MAIN="$(cd "$PORT/.." && pwd)"; export RAW2_MAIN
NAME="${1:-run}"; SECS="${2:-60}"; shift 2 2>/dev/null
cd "$PORT"
mkdir -p runs
export RAW2_GAME_DIR="$(cd "$RAW2_MAIN/game_files" && pwd -W | tr '/' '\134')"
export RECOMP_WATCHDOG_SECS="${RECOMP_WATCHDOG_SECS:-600}"
# Test runs keep the runtime's line for every file opened and read and its kernel-call summary
# (off in a player's game: each line is a write the game waits for). RECOMP_FILE_LOG=0 for timing runs.
export RECOMP_FILE_LOG="${RECOMP_FILE_LOG:-1}"
for kv in "$@"; do export "$kv"; done
# Every run gets its own empty save folder (runs/<name>.save), so runs never share
# or pile up saved games (the game allows ten). RAW2_SAVE_DIR=<folder> keeps one instead.
OWN_SAVE=""
if [ -z "${RAW2_SAVE_DIR:-}" ] && [ -n "$NAME" ]; then
    OWN_SAVE="$PORT/runs/$NAME.save"
    rm -rf "$OWN_SAVE"; mkdir -p "$OWN_SAVE"
    export RAW2_SAVE_DIR="$(cd "$OWN_SAVE" && pwd -W | tr '/' '\')"
fi
export RAW2_NO_WINDOW=1          # hidden, never focused
export RAW2_MUTE=1               # test runs are silent
export RAW2_AFFINITY="${RAW2_AFFINITY:-FF00}"   # CPUs 8-15, below-normal priority
export RAW2_EXIT_AFTER="$SECS"
rm -rf "$PORT/runs/$NAME.logs"; mkdir -p "$PORT/runs/$NAME.logs"       # (RAW2_LOG_DIR=<folder> keeps one for several runs)
export RAW2_LOG_DIR="${RAW2_LOG_DIR:-$(cd "$PORT/runs/$NAME.logs" && pwd -W | tr '/' '\\')}"
[ "$RAW2_LOG_DIR" = own ] && unset RAW2_LOG_DIR                          # RAW2_LOG_DIR=own: Logs/ beside the exe, as a player has it
export RAW2_SHOT_DIR="${RAW2_SHOT_DIR:-runs\\shots_$NAME}"
rm -rf "$PORT/runs/shots_$NAME"
# At most 2 test games at once across every session: take one of two slots.
SLOT=""; SLOTS="$RAW2_MAIN/port"
case "$(basename "$RAW2_MAIN")" in work_*) SLOTS="$(cd "$RAW2_MAIN/.." && pwd)/port";; esac   # all chats share the two slots
for i in $(seq 1 360); do
    for n in 1 2; do
        L="$SLOTS/.game.slot$n"
        [ -n "$(find "$L" -maxdepth 0 -mmin +30 2>/dev/null)" ] && rmdir "$L" 2>/dev/null
        if mkdir "$L" 2>/dev/null; then SLOT="$L"; break 2; fi
    done
    sleep 5
done
[ -n "$SLOT" ] || { echo "no free test-game slot"; exit 1; }
trap 'rmdir "$SLOT" 2>/dev/null' EXIT
"${RAW2_EXE:-build/wwe_raw2.exe}" > "runs/$NAME.out" 2> "runs/$NAME.err" &
PID=$!
( sleep $((SECS + 15)); kill -9 $PID 2>/dev/null ) &
KILLER=$!
wait $PID; echo "exit=$?"
kill $KILLER 2>/dev/null
# (the game's copy of its disc files and the disk images are not worth keeping: saves and settings stay)
[ -n "$OWN_SAVE" ] && rm -rf "$OWN_SAVE/Cache" "$OWN_SAVE"/Partition*.img
grep -E "PROBLEM:|\[CRASH\]|\[HANG\]|WATCHDOG|Cannot open" "runs/$NAME.err" | cut -c1-400 | head -40
