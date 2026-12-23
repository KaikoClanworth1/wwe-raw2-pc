"""Function boundaries from the control flow (this game has no linker map to give them).

    python func_bounds.py <default.xbe> <functions.json> <map_cnames.json> <extra_seeds.json>

tools.disasm finds functions by pattern; without a map it starts some in the middle of others (the arm of
a switch looks like a prologue) and cuts the real function short there, so part of its cases end up as a
call to nothing. Here every function is walked from its start -- branches, jump tables -- and owns what it
reaches. A start is believed when something says so: a direct call, a pointer in the data or an immediate, a
library name. What is left between functions and decodes cleanly is kept as a function of its own. An
address others jump to inside a function becomes a second entry ("alias") that runs to that function's end.
functions.json is rewritten."""
import bisect, collections, json, struct, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lib_names import Xbe, MD

X = Xbe(sys.argv[1])
fpath = sys.argv[2]
old = json.load(open(fpath))
names = {int(k, 16): v for k, v in json.load(open(sys.argv[3])).items()}
CODE = [s for s in X.secs if s[0] in (".text", "D3D", "D3DX", "XGRPH", "DSOUND", "WMADEC", "XMV", "XPP")]
DATA = [s for s in X.secs if s[0] in (".rdata", ".data") or s in CODE[1:]]
BAD = {"in", "out", "insb", "insd", "outsb", "outsd", "aas", "aaa", "das", "daa", "aam", "aad", "lldt", "ltr", "verr", "verw", "arpl",
       "les", "lds", "bound", "into", "iretd", "hlt", "sldt", "salc", "retf", "lcall", "ljmp", "int1", "popal", "pushal", "xlatb",
       "loop", "loope", "loopne", "jecxz", "sti"}


def csec(v):
    for s in CODE:
        if s[1] <= v < s[1] + s[4]: return s
    return None


import pickle, hashlib
CACHE = os.environ.get('RAW2_DECODE_CACHE', os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "runs", "decode_%s.pickle" % hashlib.sha1(X.d).hexdigest()[:12]))      # ('': none, on a player's PC)
_ins = pickle.load(open(CACHE, "rb")) if os.path.exists(CACHE) else {}      # (our own file: decoded instructions, to save minutes)


def ins_at(a):
    """(size, kind, target, table, mnemonic) kind: 0 plain 1 ret 2 jmp 3 jcc 4 call 5 jmp table 6 jmp unknown 7 bad"""
    r = _ins.get(a)
    if r: return r
    for i in MD.disasm(X.read(a, 320), a, 24):
        m, k, t, tb = i.mnemonic, 0, None, None
        if m in ("ret", "retn"): k = 1
        elif m == "jmp" or m[0] == "j" or m == "call":
            o = i.operands[0]
            if o.type == 2:
                t = o.imm & 0xFFFFFFFF
                k = 2 if m == "jmp" else 4 if m == "call" else 3
                if not csec(t): k = 7
            elif m == "jmp":
                k = 6
                if o.type == 3 and o.mem.index and o.mem.scale == 4 and not o.mem.base:
                    k, tb = 5, o.mem.disp & 0xFFFFFFFF
        elif m in BAD: k = 7
        elif m == "int3": k = 7
        imm = None
        if k in (0,):
            for o in i.operands:
                if o.type == 2 and i.imm_size == 4 and csec(o.imm & 0xFFFFFFFF): imm = o.imm & 0xFFFFFFFF
        if i.address not in _ins: _ins[i.address] = (i.size, k, t, tb, imm)
    return _ins.get(a, (1, 7, None, None, None))


def aligned_entry(v):
    """could a pointer to v be a function? (16-aligned in the game's own code; anything in the libraries)"""
    s = csec(v)
    return s is not None


strong = set(names)
strong.add(0x0014BF5D)
for f in old:
    if f["detection_method"] in ("entry_point",): strong.add(int(f["start"], 16))
inner = set()                                   # pointers in data that may be mid-function (SEH handlers, EH funclets)
handlers = set()
for s in X.secs:
    if s[0] not in (".rdata", ".data"): continue
    b = X.d[s[3]: s[3] + s[4]]
    for o in range(0, len(b) - 3, 4):
        v = struct.unpack_from("<I", b, o)[0]
        if not csec(v): continue
        if v % 0x10000 == 0: continue                    # 0x20000, 0xC0000: round numbers, not functions
        if v % 16 == 0: strong.add(v)
        else:
            inner.add(v)
            # an __except / __finally entry of a scope table: { enclosing level, filter, handler }
            if s[0] == ".rdata" and any(o >= k and (struct.unpack_from("<I", b, o - k)[0] + 1) & 0xFFFFFFFF < 64 for k in (4, 8)):
                handlers.add(v)


def after_end(v):
    """is what comes before v the end of something else? The compiler pads functions with nop and loop heads
    with lea / mov edi,edi, so an aligned loop head whose address happens to be in the data is told apart."""
    if v in names: return True
    b = X.read(v - 8, 8)
    s = csec(v)
    if not s or v == s[1] or len(b) < 8: return True
    if b[7] in (0x90, 0xCC, 0xC3) or (b[5] == 0xC2 and b[7] == 0) or b[3] == 0xE9 or b[6] == 0xEB: return True
    if b[2] == 0xFF and b[3] == 0x25: return True
    if v % 4 == 0 and csec(struct.unpack("<I", b[4:])[0]) is not None: return True         # a jump table
    # a switch's byte table (case -> arm) after its jump table, with no padding behind it
    if v - 260 < s[1]: return False
    t = X.read(v - 260, 260)
    for k in range(256, 3, -1):
        arm = struct.unpack("<I", t[k - 4: k])[0]
        if v - 0x4000 < arm < v and len(t) - k >= 4 and max(t[k:]) < 32: return True
    return False


def plausible(v):
    if not after_end(v): return False
    n, a = 0, v
    while n < 12:
        size, k, *_ = ins_at(a)
        if k == 7: return False
        if k in (1, 2, 5, 6): return True
        a += size; n += 1
    return True


for s in CODE[1:]:                               # the libraries keep their tables of functions in their own sections
    b = X.d[s[3]: s[3] + s[4]]
    for o in range(0, len(b) - 3, 4):
        v = struct.unpack_from("<I", b, o)[0]
        if csec(v) is s and v not in strong: inner.add(v)         # (their switch tables too: only what no function covers counts)

strong = {v for v in strong if v in names or plausible(v)}


def walk(start, sl):
    """sl: sorted strong starts"""
    nxt = bisect.bisect_right(sl, start)
    lim = sl[nxt] if nxt < len(sl) else 1 << 32
    s = csec(start)
    lim = min(lim, s[1] + s[4])
    seen, work, hi = {}, [start], start
    tails, calls, imms, bad, tables, soft = set(), set(), set(), 0, [], set()
    while work:
        a = work.pop()
        while a not in seen:
            if a >= lim:
                tails.add(a)
                if X.read(a - 1, 1) not in (b"\x90", b"\xcc"): soft.add(a)      # (not past the padding after a call that never returns)
                break
            size, k, t, tb, imm = ins_at(a)
            if k == 7:
                bad += 1; break
            seen[a] = size
            hi = max(hi, a + size)
            if imm: imms.add(imm)
            if k == 4: calls.add(t)
            if k in (2, 3):
                if start <= t < lim: work.append(t)
                else:
                    tails.add(t)
                    if k == 3 and t > start: soft.add(t)
            if k == 5:
                e = tb
                while len(tables) < 100000:
                    v = struct.unpack("<I", X.read(e, 4).ljust(4, b"\0"))[0]
                    if not (start <= v < lim) or e in seen: break
                    work.append(v); e += 4
                tables.append((tb, e))
            if k in (1, 2, 5, 6): break
            a += size
    return hi, tails, calls, imms, bad, len(seen), tables, soft


info = {}
demoted = set()
for rnd in range(60):
    sl = sorted(strong)
    new = set()
    info2 = {}
    for i, v in enumerate(sl):
        lim = sl[i + 1] if i + 1 < len(sl) else 1 << 32
        c = info.get(v)
        if c and c[0] == lim: info2[v] = c; continue
        info2[v] = (lim,) + walk(v, sl)
    info = info2
    for v, r in info.items():
        for t in r[3]:
            if t not in strong and csec(t): new.add(t)
        for t in r[4]:
            if t % 16 and t not in inner and after_end(t): inner.add(t); fresh = True
            if t not in strong and t % 16 == 0 and t % 0x10000 and t not in demoted and plausible(t): new.add(t)
    if not new:
        # what is left between the functions
        cov = sorted([(v, r[1]) for v, r in info.items()] + [tb for r in info.values() for tb in r[7]])
        pos = None
        il = sorted(inner)
        for s in CODE:
            pos = s[1]
            for a, b in [c for c in cov if s[1] <= c[0] < s[1] + s[4]] + [(s[1] + s[4], 0)]:
                while pos < a:
                    size, k, t, tb, imm = ins_at(pos)
                    raw = X.read(pos, 8)
                    if raw[:1] in (b"\x90", b"\xcc") or raw[:2] in (b"\x8b\xff", b"\x8b\xc9", b"\x8b\xc0", b"\x8b\xdb", b"\x8b\xd2", b"\x8b\xe4", b"\x8d\x09", b"\x8d\x1b", b"\x8d\x49", b"\x8d\x64", b"\x8d\x5b", b"\x8d\x9b", b"\x8d\xa4", b"\x8d\x89", b"\x8d\x76", b"\x8d\xb6", b"\x8d\x7f", b"\x8d\xbf") and pos % 16:
                        pos += max(1, size); continue
                    if (pos % 16 == 0 and s[0] == ".text") or pos in inner:
                        hi, tails, calls, imms, bad, n, tbl, _ = walk(pos, sorted(strong | {a}) if a not in strong else sl)
                        if not bad and n >= 1 and hi <= a and after_end(pos) and not csec(struct.unpack("<I", X.read(pos, 4).ljust(4, b"\0"))[0]):
                            new.add(pos); pos = hi; continue
                    ni = bisect.bisect_right(il, pos)                       # on to the next aligned address or pointer target
                    pos = min(pos + 16 - pos % 16, il[ni] if ni < len(il) else 1 << 32)
                pos = max(pos, b)
        new -= strong | demoted
        if not new:
            # a start only a number vouched for, that the function before it runs or branches into: not a start
            called = set().union(*(r[3] for r in info.values()))
            down = set().union(*(r[8] for r in info.values())) & strong - called - set(names)
            if not down: break
            demoted |= down; strong -= down
            print("  %d starts were the middle of a function" % len(down), flush=True)
            continue
    strong |= new
    print("round %d: %d functions (+%d)" % (rnd, len(strong), len(new)), flush=True)

sl = sorted(strong)
ends = {v: info[v][1] for v in sl}
alias = {}


def owner(v):
    i = bisect.bisect_right(sl, v) - 1
    return sl[i] if i >= 0 and v < ends[sl[i]] else None


need = set(inner)
jumped = set()
for r in info.values(): jumped |= {t for t in r[2] if t not in strong}
need |= jumped
todo = sorted(need)
while todo:
    v = todo.pop()
    if v in strong or v in alias or not csec(v): continue
    if v in jumped or v in handlers or (owner(v) is None and plausible(v)):
        hi, tails, calls, *_ = walk(v, sl)          # what only this entry reaches jumps on too
        if hi <= v: continue
        o = owner(v)
        alias[v] = ends[o] if o is not None else hi
        for t in (tails | calls) - strong:
            if t not in alias: jumped.add(t); todo.append(t)
bad = [(hex(v), r[5]) for v, r in info.items() if r[5]]
calledby = collections.defaultdict(list)
for v, r in info.items():
    for t in r[3]: calledby[t].append("0x%08X" % v)
out = []
for v in sorted(set(sl) | set(alias)):
    e = ends.get(v) or alias[v]
    if e <= v: continue
    b = X.read(v, 3)
    r = info.get(v)
    out.append({"start": "0x%08X" % v, "end": "0x%08X" % e, "size": e - v, "name": names.get(v, "sub_%08X" % v), "section": csec(v)[0],
                "confidence": 0.95, "detection_method": "call_target" if v in strong else "tail_jump_alias",
                "num_instructions": r[6] if r else 0, "has_prologue": b == b"\x55\x8b\xec",
                "calls_to": ["0x%08X" % t for t in sorted(r[3])] if r else [], "called_by": calledby.get(v, [])})
json.dump(out, open(fpath, "w"), indent=1)
if os.path.isdir(os.path.dirname(CACHE)): pickle.dump(_ins, open(CACHE, "wb"), 4)
sz = sum(x["size"] for x in out)
print("functions %d (%d second entries), %d bytes of %d; %d walks met a byte that is not code" %
      (len(out), len(alias), sz, sum(s[4] for s in CODE), len(bad)))
print("not code:", bad[:20])
