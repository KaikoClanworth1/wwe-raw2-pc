"""Name Raw 2's Xbox library functions (D3D8, DSOUND, XMV, XAPI, CRT ...).

The Raw 2 disc has no linker map, but other XDK titles' discs do. The libraries
are the same source built a few months apart (XDK 4432 / 5233 / 5455), so most
functions are byte-identical once the addresses in them are masked out.

    python lib_names.py <raw2.xbe> <raw2 functions.json> <out_dir> <ref dir> [<ref dir> ...]

A ref dir is another port's xboxrecomp folder: game_files/default.xbe,
game_files/map_cnames.json and tools/disasm/output/functions.json. Nothing in
them is changed. Writes
    <out_dir>/lib_names.json  {"0x001A....": "D3DDevice_Swap_001A...."}
    <out_dir>/lib_seeds.json  [{"start": "0x..."}]  for tools.disasm --seed-functions
    <out_dir>/lib_report.txt  how each one was matched
"""
import bisect
import collections
import difflib
import json
import os
import re
import struct
import sys

import capstone

MD = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
MD.detail = True
LO, HI = 0x10000, 0x00800000
# library section name -> the same in the target
LIBSEC = {"D3D": "D3D", "D3DX": "D3DX", "XGRPH": "XGRPH", "DSOUND": "DSOUND", "WMADEC": "WMADEC",
          "WMADECXM": "WMADEC", "XMV": "XMV", "XPP": "XPP", ".text": ".text"}


class Xbe:
    def __init__(self, path):
        self.d = d = open(path, "rb").read()
        base = struct.unpack_from("<I", d, 0x104)[0]
        n, hdr = struct.unpack_from("<II", d, 0x11C)
        self.secs = []
        for i in range(n):
            _, va, vs, raw, rs, nm = struct.unpack_from("<6I", d, hdr - base + i * 56)
            name = d[nm - base: nm - base + 32].split(b"\0")[0].decode()
            self.secs.append((name, va, vs, raw, rs))

    def sec(self, name):
        return next((s for s in self.secs if s[0] == name), None)

    def sec_of(self, va):
        return next((s for s in self.secs if s[1] <= va < s[1] + s[2]), None)

    def read(self, va, n):
        s = self.sec_of(va)
        if not s:
            return b""
        o = va - s[1]
        return self.d[s[3] + o: s[3] + min(o + n, s[4])]


def analyse(x, start, end):
    """(masked pattern bytes + mask, tokens, [(offset, target)] of calls/jumps out)"""
    code = x.read(start, end - start)
    mask = bytearray(b"\1" * len(code))
    toks, refs, used = [], [], 0
    for ins in MD.disasm(code, start):
        o = ins.address - start
        used = o + ins.size
        parts = [ins.mnemonic]
        for op in ins.operands:
            if op.type == capstone.x86.X86_OP_IMM:
                v = op.imm & 0xFFFFFFFF
                if ins.group(capstone.CS_GRP_JUMP) or ins.group(capstone.CS_GRP_CALL):
                    if not (start <= v < end) and ins.imm_size == 4:
                        for k in range(ins.imm_offset, ins.imm_offset + 4):
                            mask[o + k] = 0
                        refs.append((o, v))
                        parts.append("T")
                    else:
                        parts.append("j%x" % ((v - start) & 0xFFFFFFFF))
                elif LO <= v < HI and ins.imm_size == 4:
                    for k in range(ins.imm_offset, ins.imm_offset + 4):
                        mask[o + k] = 0
                    parts.append("A")
                else:
                    parts.append("i%x" % v)
            elif op.type == capstone.x86.X86_OP_MEM:
                d = op.mem.disp & 0xFFFFFFFF
                t = "m%d,%d,%d" % (op.mem.base, op.mem.index, op.mem.scale)
                if LO <= d < HI and ins.disp_size == 4:
                    for k in range(ins.disp_offset, ins.disp_offset + 4):
                        mask[o + k] = 0
                    parts.append(t + "A")
                else:
                    parts.append(t + "d%x" % d)
            else:
                parts.append("r%d" % op.reg)
        toks.append(" ".join(parts))
    return code[:used], bytes(mask[:used]), toks, refs


def regex(code, mask):
    out = bytearray()
    for b, m in zip(code, mask):
        out += re.escape(bytes([b])) if m else b"."
    return re.compile(bytes(out), re.S)


def main():
    raw2, funcs, out_dir, refs = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4:]
    T = Xbe(raw2)
    tf = sorted((int(f["start"], 16), int(f["end"], 16)) for f in json.load(open(funcs)))
    tstarts = [a for a, _ in tf]
    tend = dict(tf)
    votes = collections.defaultdict(collections.Counter)      # target va -> name votes
    how = {}

    for ri, ref in enumerate(refs):
        R = Xbe(os.path.join(ref, "game_files", "default.xbe"))
        names = {int(k, 16): re.sub(r"_[0-9A-F]{8}$", "", v)
                 for k, v in json.load(open(os.path.join(ref, "game_files", "map_cnames.json"))).items()}
        order = sorted(names)
        rends = {int(f["start"], 16): int(f["end"], 16) for f in
                 json.load(open(os.path.join(ref, "tools", "disasm", "output", "functions.json")))}
        info, cand = {}, {}
        for i, va in enumerate(order):
            s = R.sec_of(va)
            if not s or s[0] not in LIBSEC:
                continue
            nxt = order[i + 1] if i + 1 < len(order) else va + 64
            end = min(rends.get(va, nxt), nxt, va + 6000)
            if end - va < 5:
                continue
            ts = T.sec(LIBSEC[s[0]])
            if not ts:
                continue
            a = analyse(R, va, end)
            info[va] = a
            if s[0] == ".text" and sum(a[1]) < 24:             # too small to be sure in game code
                continue
            blob = T.d[ts[3]: ts[3] + ts[4]]
            hits = [ts[1] + m.start() for m in regex(a[0], a[1]).finditer(blob)]
            if hits and len(hits) < 40:
                cand[va] = hits
        sure = {va: h[0] for va, h in cand.items() if len(h) == 1 and sum(info[va][1]) >= 10}
        # a call in a matched function goes to the same function in the other
        for _ in range(12):
            new = {}
            for va, t in sure.items():
                for off, tgt in info[va][3] if va in info else ():
                    if tgt in names and tgt not in sure:
                        b = T.read(t + off, 6)
                        if len(b) < 5:
                            continue
                        if b[0] in (0xE8, 0xE9):
                            d, n = struct.unpack("<i", b[1:5])[0], 5
                        elif b[0] == 0x0F and len(b) == 6:
                            d, n = struct.unpack("<i", b[2:6])[0], 6
                        else:
                            continue
                        new.setdefault(tgt, collections.Counter())[(t + off + n + d) & 0xFFFFFFFF] += 1
            add = {k: c.most_common(1)[0][0] for k, c in new.items() if T.sec_of(c.most_common(1)[0][0])}
            if not add:
                break
            sure.update(add)
        # what is left, in a library section: between two matched neighbours, by order and likeness
        for sec in ("D3D", "DSOUND", "XMV", "XPP", "XGRPH"):
            s = R.sec(sec)
            if not s:
                continue
            ro = [v for v in order if s[1] <= v < s[1] + s[2]]
            for i, va in enumerate(ro):
                if va in sure or va not in info or len(info[va][2]) < 4:
                    continue
                lo = next((sure[ro[k]] for k in range(i - 1, max(-1, i - 12), -1) if ro[k] in sure), None)
                hi = next((sure[ro[k]] for k in range(i + 1, min(len(ro), i + 12)) if ro[k] in sure), None)
                ts = T.sec(sec)
                inrange = lo and hi and lo < hi and ts[1] <= lo and hi < ts[1] + ts[2]
                best = (0.0, None)
                pool = [a for a in tstarts if (lo < a < hi if inrange else ts[1] <= a < ts[1] + ts[2])]
                for a in pool:
                    n = (tend[a] - a) / max(1, len(info[va][0]))
                    if not 0.5 < n < 2.0:
                        continue
                    tk = analyse(T, a, tend[a])[2]
                    r = difflib.SequenceMatcher(None, info[va][2], tk, autojunk=False).ratio()
                    if r > best[0]:
                        best = (r, a)
                if best[0] >= (0.70 if inrange else 0.88):
                    sure[va] = best[1]
                    how[best[1]] = "like %.2f" % best[0]
        for va, t in sure.items():
            votes[t][names[va]] += 1 + (ri == len(refs) - 1) * 0.5
            how.setdefault(t, "exact/call")
        print("%s: %d of %d library/CRT functions placed" % (os.path.basename(os.path.dirname(ref)), len(sure), len(info)))

    out = {}
    rep = []
    for t in sorted(votes):
        nm = votes[t].most_common(1)[0][0]
        s = T.sec_of(t)
        rep.append("%08X %-8s %-12s %s" % (t, s[0] if s else "?", how[t],
                                           " | ".join("%s:%g" % x for x in votes[t].most_common(4))))
        out["0x%08X" % t] = "%s_%08X" % (nm, t)
    json.dump(out, open(os.path.join(out_dir, "lib_names.json"), "w"), indent=1)
    json.dump([{"start": k} for k in out], open(os.path.join(out_dir, "lib_seeds.json"), "w"), indent=0)
    open(os.path.join(out_dir, "lib_report.txt"), "w").write("\n".join(rep))
    c = collections.Counter(T.sec_of(int(k, 16))[0] for k in out)
    print("named:", len(out), dict(c))


if __name__ == "__main__":
    main()
