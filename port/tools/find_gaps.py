"""Code the disassembler left between the functions it found.

    python find_gaps.py <default.xbe> <functions.json> <extra_seeds.json> [recomp_stubs_unresolved.c]

A gap that (after its padding) starts with code which decodes cleanly to a return or a jump is a
function only reached through a pointer, or past a jump table: its start is added to extra_seeds.json
(addresses only). With the stubs file, call targets nothing was found at are added too."""
import json, os, re, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lib_names import Xbe, MD

X = Xbe(sys.argv[1])
F = sorted(json.load(open(sys.argv[2])), key=lambda x: int(x["start"], 16))
out = sys.argv[3]
seeds = set(json.load(open(out))) if os.path.exists(out) else set()
n0 = len(seeds)
TX = X.sec(".text")
LO, HI = TX[1], TX[1] + TX[4]
PAD = {"nop", "int3"}


def is_pad(i):
    if i.mnemonic in PAD: return True
    t = i.mnemonic + " " + i.op_str
    return t in ("mov edi, edi", "lea esp, [esp]", "lea ecx, [ecx]", "lea ebx, [ebx]", "mov eax, eax", "mov ebx, ebx",
                 "mov ecx, ecx", "mov edx, edx", "mov esi, esi", "lea edi, [edi]", "lea esi, [esi]", "lea eax, [eax]")


def clean(va, end):
    """bytes used by straight decoding from va up to an unconditional end; 0 if it is not code"""
    prev, jumps, n = va, va, 0
    for i in MD.disasm(X.read(va, min(end - va, 12000)), va):
        n += 1
        m = i.mnemonic
        if m in ("in", "out", "insb", "insd", "outsb", "outsd", "aas", "aaa", "das", "daa", "aam", "aad", "lldt", "ltr", "verr", "verw",
                 "arpl", "les", "lds", "bound", "into", "iretd", "hlt", "cli", "sti", "salc", "retf", "lcall", "ljmp", "int1", "popal", "pushal",
                 "enter", "xlatb", "loop", "loope", "loopne", "jecxz") or m.startswith("add") and i.op_str == "byte ptr [eax], al":
            return 0
        for o in i.operands:
            if o.type == 2 and (m == "call" or m[0] == "j"):
                t = o.imm & 0xFFFFFFFF
                s = X.sec_of(t)
                if not s or s[0] in (".rdata", ".data", "DOLBY"): return 0
                if m[0] == "j" and va <= t < end: jumps = max(jumps, t)
        prev = i.address + i.size
        if (m == "ret" or m == "jmp") and prev > jumps:
            return prev - va
    return 0


def table(va):
    v = struct.unpack("<I", X.read(va, 4).ljust(4, b"\0"))[0]
    return LO <= v < HI or v == 0


pos = LO
for f in F + [{"start": hex(HI), "end": hex(HI), "section": ".text"}]:
    if f["section"] != ".text": continue
    s, e = int(f["start"], 16), int(f["end"], 16)
    while pos < s:
        moved = False
        for i in MD.disasm(X.read(pos, min(32, s - pos)), pos):
            if not is_pad(i): break
            pos = i.address + i.size; moved = True
        if pos >= s: break
        if pos % 4 == 0 and table(pos): pos += 4; continue       # a jump table
        n = clean(pos, s)
        if n >= 1 and (pos % 16 == 0 or n > 8):
            seeds.add("0x%08X" % pos); pos += n
        elif not moved or n == 0:
            pos = (pos + 4) & ~3 if pos % 4 else pos + 4
    pos = max(pos, e)

if len(sys.argv) > 4:
    starts = [(int(f["start"], 16), int(f["end"], 16)) for f in F]
    for a in re.findall(r"^void sub_([0-9A-F]+)", open(sys.argv[4]).read(), re.M):
        v = int(a, 16)
        s = X.sec_of(v)
        if s and s[0] not in (".rdata", ".data", "DOLBY") and not any(x <= v < y for x, y in starts) and clean(v, s[1] + s[4]):
            seeds.add("0x%08X" % v)
json.dump(sorted(seeds), open(out, "w"), indent=0)
print("extra seeds: %d (%d new)" % (len(seeds), len(seeds) - n0))
