#!/usr/bin/env bash
# default.xbe -> C (port/src/recomp/gen). Needs game_files/default.xbe (your own disc, unpacked)
# and port/src/lib_names.json (made once by lib_names.py; addresses and names only).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
PORT="$ROOT/port"; TK="$ROOT/xboxrecomp"; GF="$TK/game_files"
[ -z "${RAW2_LIMITED:-}" ] && export RAW2_LIMITED=1 && exec bash "$PORT/tools/limit.sh" bash "$0" "$@"
# (a work tree builds its own translated code from here on)
if [ -d "$PORT/prebuilt" ]; then rm -rf "$PORT/prebuilt"; touch "$PORT/CMakeLists.txt"; fi
mkdir -p "$GF"; cp -f "$ROOT/game_files/default.xbe" "$GF/default.xbe"
cp -f "$PORT/src/lib_names.json" "$GF/lib_names.json"
cd "$TK"
# The analysis (finding functions, their bounds, how they are called) is kept while its inputs are the same:
# a change to the recompiler or to manual_functions.json alone then takes a minute, not ten.
KEY="$(cat "$GF/default.xbe" "$PORT/src/lib_names.json" "$PORT/src/lib_names_fixed.json" "$PORT/src/extra_seeds.json" \
    "$PORT/tools/func_bounds.py" "$PORT/tools/apply_fixed.py" tools/disasm/*.py tools/func_id/*.py tools/abi_analysis/*.py | sha256sum | cut -c1-16)"
if [ "$(cat "$GF/analysis.key" 2>/dev/null)" = "$KEY" ]; then echo "analysis: unchanged, kept"; else
rm -f "$GF/analysis.key"
python -m tools.xbe_parser "$GF/default.xbe" --json "$GF/default_analysis.json" > /dev/null
python "$PORT/tools/apply_fixed.py" "$GF" "$PORT/src/lib_names_fixed.json"
python -m tools.disasm "$GF/default.xbe" --force --seed-functions "$GF/map_seeds.json" > /dev/null
python - <<'PY'
import json
p = 'tools/disasm/output/functions.json'
f = [x for x in json.load(open(p)) if x['section'] != 'DOLBY']      # DSP microcode, not x86
json.dump(f, open(p, 'w'), indent=1)
PY
python tools/ghidra_naming/merge_names.py --names-json "$GF/map_cnames.json" --out "$GF/applied_names.json" --apply > /dev/null
python "$PORT/tools/func_bounds.py" "$GF/default.xbe" tools/disasm/output/functions.json "$GF/map_cnames.json" "$PORT/src/extra_seeds.json" | tail -2
python -m tools.func_id "$GF/default.xbe" > /dev/null
python -m tools.abi_analysis "$GF/default.xbe" > /dev/null
echo "$KEY" > "$GF/analysis.key"
fi
python -m tools.recomp "$GF/default.xbe" --all --split 250 --game-name "WWE RAW 2" \
    --gen-dir "$PORT/src/recomp/gen" --manual-functions "$PORT/src/manual_functions.json" 2>&1 | tee "$PORT/runs/recomp.log" | grep -E "functions \(|unresolved|unimplemented" || true
cp -f "$PORT/src/manual_functions.json" "$PORT/src/recomp/gen/manual_functions.applied.json"
ls "$PORT/src/recomp/gen" | wc -l; du -sh "$PORT/src/recomp/gen"
