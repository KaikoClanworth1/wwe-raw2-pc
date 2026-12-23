"""One copy of the project per chat, and the way back.   Run from anywhere:

  python port/tools/area.py new <area>     (main folder) make work_<area>/: sources, generated code and its
                                           built library; game_files is a junction to the main one (read only)
  python port/tools/area.py status         (work tree) what differs from the base
  python port/tools/area.py pull           (work tree) take in what others delivered since
  python port/tools/area.py deliver        (work tree) pull, then put this tree's changes into the main folder

pull and deliver merge file by file against the base kept in work_<area>/.base, under a lock. A file both
sides changed in the same lines is left in the work tree with conflict marks and nothing is delivered until
it is solved. Never copy files into the main folder by hand.
"""
import filecmp, json, os, shutil, subprocess, sys, time, threading
HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))
IS_WORK = os.path.basename(TREE).startswith('work_')
MAIN = os.path.dirname(TREE) if IS_WORK else TREE
BASE = os.path.join(TREE, '.base')
TOP = ('port', 'xboxrecomp', 'docs', 'CLAUDE.md', '.gitignore')
SKIP_DIRS = {'port/build', 'port/runs', 'port/src/recomp', 'port/prebuilt', 'port/redist', 'xboxrecomp/game_files', '__pycache__', 'output', '.git'}
SKIP_EXT = ('.exe', '.dll', '.pdb', '.obj', '.lib', '.xbe', '.pyc', '.xmv', '.fpk', '.iso')


def files(root):
    out = set()
    for t in TOP:
        p = os.path.join(root, t)
        if os.path.isfile(p): out.add(t)
        for d, dirs, fs in os.walk(p):
            rel = os.path.relpath(d, root).replace('\\', '/')
            dirs[:] = [x for x in dirs if x not in SKIP_DIRS and rel + '/' + x not in SKIP_DIRS]
            out.update(rel + '/' + f for f in fs if not f.lower().endswith(SKIP_EXT) and not f.startswith('.game.slot') and f != '.build.lock')
    return out


def same(a, b):
    ea, eb = os.path.isfile(a), os.path.isfile(b)
    return ea == eb and (not ea or filecmp.cmp(a, b, shallow=False))


def put(src, dst):
    if os.path.isfile(src):
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copy2(src, dst)
        os.utime(dst)                                   # (newer than what was built from it)
    elif os.path.isfile(dst):
        os.remove(dst)


class Lock:
    def __enter__(self):
        self.p = os.path.join(MAIN, '.area.lock')
        for i in range(3600):
            try:
                os.mkdir(self.p)
                self.done = threading.Event()
                threading.Thread(target=self.alive, daemon=True).start()
                return self
            except FileExistsError:
                if time.time() - os.path.getmtime(self.p) > 600: os.rmdir(self.p)
                time.sleep(1)
        sys.exit('the merge lock is held: ' + self.p)

    def alive(self):                                    # a slow disk is no abandoned lock: its time stays new while we work
        while not self.done.wait(20):
            try: os.utime(self.p)
            except OSError: return

    def __exit__(self, *a):
        self.done.set()
        try: os.rmdir(self.p)
        except FileNotFoundError: print('warning: another chat took the merge lock meanwhile: check what it delivered')


def merge_json(base, mine, theirs):
    """a table (manual_functions.json) or a list both sides may have added to; None: not mergeable"""
    b, m, t = (json.load(open(p, encoding='utf-8')) for p in (base, mine, theirs))
    if isinstance(b, dict) and isinstance(m, dict) and isinstance(t, dict):
        out = dict(t)
        for k in set(b) | set(m):
            if b.get(k) == m.get(k): continue
            if t.get(k) not in (b.get(k), m.get(k)): return None
            if k in m: out[k] = m[k]
            else: out.pop(k, None)
        return out
    if all(isinstance(x, list) for x in (b, m, t)):
        return [x for x in t if not (x in b and x not in m)] + [x for x in m if x not in b and x not in t]
    return None


def pull():
    bad, took = [], []
    for f in sorted(files(MAIN) | files(BASE) | files(TREE)):
        b, m, t = (os.path.join(r, f) for r in (BASE, TREE, MAIN))
        if same(b, t): continue                         # nobody delivered it
        if same(b, m) or same(m, t):
            put(t, m); put(t, b); took.append(f); continue
        if not (os.path.isfile(b) and os.path.isfile(m) and os.path.isfile(t)):
            bad.append(f + ' (added or removed on both sides: make yours equal to the main one or rename it)'); continue
        if f.endswith('.json'):
            r = merge_json(b, m, t)
            if r is None: bad.append(f + ' (the same entry changed on both sides)'); continue
            open(m, 'w', encoding='utf-8', newline='\n').write(json.dumps(r, indent=2 if isinstance(r, dict) else 0) + '\n')
        else:
            r = subprocess.run(['git', 'merge-file', '-L', 'yours', '-L', 'base', '-L', 'main', m, b, t])
            if r.returncode: bad.append(f)
            os.utime(m)
        put(t, b); took.append(f + ' (merged)')
    for f in took: print('took', f)
    return bad


def main():
    cmd = sys.argv[1] if len(sys.argv) > 1 else ''
    if cmd == 'new':
        if IS_WORK: sys.exit('run "new" from the main folder')
        tree = os.path.join(MAIN, 'work_' + sys.argv[2])
        if os.path.exists(tree): sys.exit(tree + ' exists')
        with Lock():
            for root in (tree, os.path.join(tree, '.base')):
                for f in files(MAIN): put(os.path.join(MAIN, f), os.path.join(root, f))
            shutil.copytree(os.path.join(MAIN, 'port/src/recomp'), os.path.join(tree, 'port/src/recomp'))
            shutil.copytree(os.path.join(MAIN, 'port/redist'), os.path.join(tree, 'port/redist'))
            shutil.copytree(os.path.join(MAIN, 'xboxrecomp/game_files'), os.path.join(tree, 'xboxrecomp/game_files'))
            for d, dirs, fs in os.walk(os.path.join(MAIN, 'xboxrecomp/tools')):
                if os.path.basename(d) == 'output':
                    shutil.copytree(d, os.path.join(tree, os.path.relpath(d, MAIN)), dirs_exist_ok=True)
            os.makedirs(os.path.join(tree, 'port/prebuilt')); os.makedirs(os.path.join(tree, 'port/runs'))
            shutil.copy2(os.path.join(MAIN, 'port/build/raw2_recomp.lib'), os.path.join(tree, 'port/prebuilt'))
            for f in os.listdir(os.path.join(MAIN, 'port/runs')):
                if f.startswith(('decode_', 'm_')) or f in ('match.txt', 'sheet.sh', 'ex.py', 'extest.sh'):
                    shutil.copy2(os.path.join(MAIN, 'port/runs', f), os.path.join(tree, 'port/runs', f))
        subprocess.check_call(['cmd', '/c', 'mklink', '/J', os.path.join(tree, 'game_files'), os.path.join(MAIN, 'game_files')])
        print('made', tree); return
    if not IS_WORK: sys.exit(__doc__)
    if cmd == 'status':
        for f in sorted(files(BASE) | files(TREE)):
            if not same(os.path.join(BASE, f), os.path.join(TREE, f)): print(f)
    elif cmd in ('pull', 'deliver'):
        with Lock():
            bad = pull()
            if bad: sys.exit('solve these, then run it again:\n  ' + '\n  '.join(bad))
            if cmd == 'deliver':
                for f in sorted(files(BASE) | files(TREE)):
                    m, b = os.path.join(TREE, f), os.path.join(BASE, f)
                    if same(m, b): continue
                    if os.path.isfile(m) and b'<<<<<<< yours' in open(m, 'rb').read(): sys.exit('conflict marks left in ' + f)
                    put(m, os.path.join(MAIN, f)); put(m, b); print('delivered', f)
        print('done')
    else: sys.exit(__doc__)


main()
