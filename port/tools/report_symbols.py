"""Keep the names of a build's functions, so that a player's crash report can be read later.

    python port/tools/report_symbols.py [exe]      (default: port/build/wwe_raw2.exe; its .map must be beside it)

Writes port/symbols/<build id>.txt.gz (in a work tree port/runs/symbols/): "rva name" of every function. (Most of the
game's are named by their address already; those we wrap, "..._orig", are not.) The build id is in every log, crash and report.
deploy.sh and package.sh must call it for each exe that leaves this PC.
"""
import gzip, os, re, struct, sys
HERE = os.path.dirname(os.path.abspath(__file__))
PORT = os.path.dirname(HERE)
ROOT = os.path.dirname(PORT)
SYMBOLS = os.path.join(PORT, 'runs' if os.path.basename(ROOT).startswith('work_') else '', 'symbols')    # (a work tree's builds are not for players)


def build_id(exe):
    b = open(exe, 'rb').read(4096)
    pe = struct.unpack_from('<I', b, 0x3C)[0]
    return '%08X%X' % (struct.unpack_from('<I', b, pe + 8)[0], struct.unpack_from('<I', b, pe + 24 + 56)[0])


def main():
    exe = sys.argv[1] if len(sys.argv) > 1 else os.path.join(PORT, 'build', 'wwe_raw2.exe')
    mp = sys.argv[2] if len(sys.argv) > 2 else os.path.join(PORT, 'build', 'wwe_raw2.map')
    base, out = 0x140000000, []
    for line in open(mp, errors='replace'):
        m = re.match(r'\s*Preferred load address is ([0-9a-fA-F]+)', line)
        if m: base = int(m.group(1), 16)
        m = re.match(r'\s*[0-9a-fA-F]{4}:[0-9a-fA-F]{8}\s+(\S+)\s+([0-9a-fA-F]{16})\s', line)
        if m:
            out.append((int(m.group(2), 16) - base, m.group(1)))
    out.sort()
    if len(out) < 100: sys.exit('no functions found in ' + mp)
    os.makedirs(SYMBOLS, exist_ok=True)
    p = os.path.join(SYMBOLS, build_id(exe) + '.txt.gz')
    with gzip.open(p, 'wt', encoding='utf-8') as f:
        for rva, name in out: f.write('%X %s\n' % (rva, name))
    print('%s: %d functions, %d KB' % (p, len(out), os.path.getsize(p) // 1024))


if __name__ == '__main__': main()
