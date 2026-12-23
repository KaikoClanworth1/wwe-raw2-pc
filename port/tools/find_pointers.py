"""Functions reached only through a pointer that the analysis did not find.

Looks at every constant the translated code uses as a value (mov / push / lea,
not a jump table) and every aligned dword of the data sections that points into
the code, and lists those that are not the start of a translated function.
Run after a regen:  python tools/find_pointers.py  (writes nothing)
"""
import bisect, glob, re, struct
d = open('../game_files/default.xbe', 'rb').read()
base = struct.unpack_from('<I', d, 0x104)[0]
n, sh = struct.unpack_from('<II', d, 0x11C)
secs = [struct.unpack_from('<IIIII', d, sh - base + i * 56) for i in range(n)]   # flags, va, vsize, raw, rsize
S = {int(m, 16) for m in re.findall(r'\{ 0x([0-9A-F]{8})u,', open('src/recomp/gen/recomp_dispatch.c').read())}
ext = {}
refs = {}
code = [s for s in secs if s[0] & 4]
def in_code(v): return any(s[1] <= v < s[1] + s[4] for s in code)
def byte(v):
    for s in secs:
        if s[1] <= v < s[1] + s[4]: return d[s[3] + v - s[1]]
    return 0
cur = 0
for f in sorted(glob.glob('src/recomp/gen/recomp_0*.c')):
    for l in open(f, encoding='utf-8', errors='replace'):
        m = re.match(r' \* Original: 0x([0-9A-F]+) - 0x([0-9A-F]+)', l)
        if m: cur = int(m.group(1), 16); ext[cur] = int(m.group(2), 16); continue
        if l.startswith('    ') and 'RECOMP_ABI_CALL' not in l and 'goto' not in l and 'PUSH32(esp, 0x' in l or ' = 0x' in l:
            for h in re.findall(r'0x([0-9A-Fa-f]{5,8})u?\b', l.split('/*')[0]):
                v = int(h, 16)
                if in_code(v) and v not in S and 'MEM' not in l.split('=')[-1]: refs.setdefault(v, set()).add(('code', cur))
for s in secs:
    if s[0] & 4: continue
    b = d[s[3]:s[3] + s[4]]
    for i in range(0, len(b) - 3, 4):
        v = struct.unpack_from('<I', b, i)[0]
        if in_code(v) and v not in S: refs.setdefault(v, set()).add(('data', s[1] + i))
lo = sorted(ext)
for v in sorted(refs):
    i = bisect.bisect_right(lo, v) - 1
    inside = i >= 0 and v < ext[lo[i]]
    p = byte(v - 1)
    if inside and p not in (0x90, 0xC3, 0xCC): continue
    print('%06X %-10s before %02X  %s' % (v, ('in %X' % lo[i]) if inside else 'gap', p, ' '.join('%s:%X' % r for r in sorted(refs[v])[:3])))
