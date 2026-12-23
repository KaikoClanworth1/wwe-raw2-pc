"""Read a player's report.

    python port/tools/report_open.py <report.zip or folder> [...]     several: equal faults are grouped
    python port/tools/report_open.py                                  the newest one in Game/Logs/reports
    options: --full (whole crash and hang files), --play (how to play its input back)

Unpacks beside the zip (<name>/), names the addresses (the game's functions with the names we know, ours with
port/symbols/<build id>.txt.gz), compares the installed files with the disc's, and prints what matters first.
"""
import bisect, glob, gzip, hashlib, os, re, sys, zipfile
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
ROOT = os.path.dirname(os.path.dirname(HERE))
MAIN = os.path.dirname(ROOT) if os.path.basename(ROOT).startswith('work_') else ROOT
sys.stdout.reconfigure(encoding='utf-8', errors='replace')
try:
    import sym
except Exception as e:
    sym = None
_sym = {}


def symbols(build):
    if build not in _sym:
        # (the first 8 digits, the link time: the rest is the size in memory, and the disc's icon, put in at the install, changes that)
        p = [y for x in (os.path.join(MAIN, 'port', 'symbols'), os.path.join(ROOT, 'port', 'runs', 'symbols')) for y in glob.glob(os.path.join(x, build[:8] + '*.txt.gz'))]
        t = [l.split(' ', 1) for l in gzip.open(p[0], 'rt', encoding='utf-8')] if p else []
        _sym[build] = [(int(a, 16), n.strip()) for a, n in t]
    return _sym[build]


def named(text, build):
    """sub_0018E410+0x12 -> aulldiv_0018E410+0x12; exe+0x1234 -> raw2_present+0x14"""
    def game(m):
        if not sym: return m.group(0)
        va = int(m.group(1), 16)
        n = sym.sym(va).split('+')[0]
        return n if n not in ('?', m.group(0)) and not n.startswith('sub_') else m.group(0)
    def ours(m):
        t, rva = symbols(build), int(m.group(1), 16)
        i = bisect.bisect_right(t, (rva, '\uffff')) - 1
        return '%s+0x%X' % (t[i][1], rva - t[i][0]) if i >= 0 else m.group(0)
    return re.sub(r'\bexe\+0x([0-9A-F]+)', ours, re.sub(r'\bsub_([0-9A-F]{8})\b', game, text))


def read(d, name):
    p = os.path.join(d, name)
    return open(p, encoding='utf-8', errors='replace').read() if os.path.isfile(p) else ''


def unpack(p):
    if os.path.isdir(p): return p
    d = os.path.splitext(p)[0]
    with zipfile.ZipFile(p) as z:
        bad = z.testzip()
        if bad: print('!! damaged in the zip:', bad)
        for n in z.namelist():
            if n.startswith(('/', '\\')) or '..' in n or ':' in n: continue          # never outside the folder
            z.extract(n, d)
    return d


def signature(text, build):
    """a fault's name: what it is and the first functions of the game in it, without numbers that change"""
    first = text.split('\n', 1)[0]
    stack = text[text.find('\nStack') + 1:].split('\n\n')[0] if '\nStack' in text else text
    fns = []
    for m in re.finditer(r'#\d+\s+(\S+)', named(stack, build)):
        f = re.sub(r'\+0x[0-9A-Fa-f]+.*', '', m.group(1))
        if f not in fns: fns.append(f)
        if len(fns) == 4: break
    kind = re.sub(r'\(0x[0-9A-Fa-f]+\)| at .*|\d+(\.\d+)?', '', first).strip()
    return hashlib.sha1((kind + '|'.join(fns)).encode()).hexdigest()[:10], kind + '  ' + ' < '.join(fns)


def files_check(d):
    mine = {}
    for base, _, fs in os.walk(os.path.join(MAIN, 'game_files')):
        for f in fs:
            p = os.path.join(base, f)
            mine[os.path.relpath(p, os.path.join(MAIN, 'game_files')).replace('\\', '/').lower()] = os.path.getsize(p)
    theirs = {}
    for m in re.finditer(r'^(\d+) (.+)$', read(d, 'files.txt'), re.M): theirs[m.group(2).strip().lower()] = int(m.group(1))
    if not theirs: return 'no list of files in the report'
    miss = [f for f in mine if f not in theirs]
    size = [f for f in mine if f in theirs and theirs[f] != mine[f]]
    more = [f for f in theirs if f not in mine]
    out = '%d files; ' % len(theirs) + ('all of the disc are there with the right size' if not miss and not size else 'WRONG')
    for what, l in (('missing', miss), ('another size', size), ('not from the disc', more)):
        if l: out += '\n    %s (%d): %s' % (what, len(l), ', '.join(sorted(l)[:12]))
    return out


def show(p, full, play):
    d = unpack(p)
    print('=' * 100); print(p)
    rep, state, problems = read(d, 'report.txt'), read(d, 'state.txt'), read(d, 'problems.txt')
    sessions = sorted(glob.glob(os.path.join(d, 'session_*.txt')), reverse=True)
    log = open(sessions[0], encoding='utf-8', errors='replace').read() if sessions else ''
    b = re.search(r'Build: (\S+)', state) or re.search(r', build (\S+)', log)
    build = b.group(1) if b else '?'
    print(rep.strip()); print()
    v = re.search(r'Windows port (.*)', log)
    print('version:', v.group(1) if v else '?', '' if symbols(build) else '(no symbols kept for this build: our own functions stay exe+0x..)')
    print(read(d, 'pc.txt').strip())
    print('files:', files_check(d))
    for pic in ('picture.png', *sorted(os.path.relpath(x, d) for x in glob.glob(os.path.join(d, 'crashes', '*.png')))):
        if os.path.isfile(os.path.join(d, pic)): print('picture:', os.path.join(d, pic))
    if state: print('\nwhen the report was made:'); print(named(state, build)[:6000 if full else 2600])
    faults = []
    for c in sorted(glob.glob(os.path.join(d, 'crashes', '*.txt')), reverse=True):
        t = open(c, encoding='utf-8', errors='replace').read()
        cb = re.search(r'^Build: (\S+)', t, re.M); cb = cb.group(1) if cb else build
        s, what = signature(t, cb); faults.append((s, what))
        print('\n--- %s   fault %s' % (os.path.basename(c), s))
        n = named(t, cb)
        print(n if full else '\n'.join(n.split('\n')[:26]))
        if not full and '\nStack' in n: print(n[n.index('\nStack'):].split('\n\n')[0][:2500])
    if problems:
        parts = re.split(r'\n(?===== )', problems)
        print('\nproblems (the last runs):'); print(named('\n'.join(parts[-3:]), build)[-5000:])
        for m in re.finditer(r'\[(\w+)\] PROBLEM: (.*?)(?:  \| |$)', parts[-1], re.M):
            if m.group(1) in ('again', 'crash', 'hang'): continue
            t = m.group(2)
            if m.group(1) == 'call': t = re.sub(r', \d+ times?$', '', t)           # (here the addresses are the fault)
            else: t = re.sub(r'\d+(\.\d+)?', '#', re.sub(r'0x[0-9A-Fa-f]+', '#', t))
            k = m.group(1) + ': ' + t[:150]
            faults.append((hashlib.sha1(k.encode()).hexdigest()[:10], k))
    recs = sorted(glob.glob(os.path.join(d, 'input_*.rec')), reverse=True)
    if recs and play:
        print('\nthe same input again, hidden (start: the same save folder and settings as theirs):')
        print('  bash port/tools/run.sh replay <seconds> "RAW2_INPUT_PLAYBACK=%s" RAW2_SETTINGS_INI=%s' %
              (recs[0].replace('\\', '/'), os.path.join(d, 'settings.ini').replace('\\', '/')))
    elif recs: print('\ninput recorded:', ', '.join(os.path.basename(r) for r in recs), '(--play: how to play it)')
    return faults


def main():
    a = [x for x in sys.argv[1:] if not x.startswith('--')]
    if not a:
        a = sorted(glob.glob(os.path.join(MAIN, 'Game', 'Logs', 'reports', '*.zip')))[-1:]
        if not a: sys.exit(__doc__)
    groups = {}
    for p in a:
        for s, what in set(show(p, '--full' in sys.argv, '--play' in sys.argv)): groups.setdefault((s, what), []).append(os.path.basename(p))
    if len(a) > 1:
        print('\n' + '=' * 100 + '\nequal faults:')
        for (s, what), ps in sorted(groups.items(), key=lambda x: -len(x[1])): print('%3d  %s  %s' % (len(ps), s, what[:170]))


if __name__ == '__main__': main()
