"""lib_names.json + the hand-checked corrections (lib_names_fixed.json) -> names and seeds for the disassembler.
A name two functions claim stays with the corrected one; the other loses it.   python apply_fixed.py <dir> <fixed.json>"""
import json, sys
d, fixed = sys.argv[1], json.load(open(sys.argv[2]))
n = json.load(open(d + "/lib_names.json"))
taken = set(fixed.values())
out = {}
for k, v in n.items():
    if k in fixed:
        continue
    if v.rsplit("_", 1)[0] in taken:
        continue
    out[k] = v if not v[0].isdigit() else "n" + v          # a C name
for k, v in fixed.items():
    out[k] = "%s_%s" % (v, k[2:])
json.dump(out, open(d + "/map_cnames.json", "w"), indent=1, sort_keys=True)
import os
ex = os.path.join(os.path.dirname(sys.argv[2]), "extra_seeds.json")
more = json.load(open(ex)) if os.path.exists(ex) else []
json.dump([{"start": k} for k in sorted(set(out) | set(more))], open(d + "/map_seeds.json", "w"), indent=0)
print("library names:", len(out))
