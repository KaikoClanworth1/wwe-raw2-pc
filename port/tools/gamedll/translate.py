"""default.xbe -> the translated game code, on the player's PC (docs/install-build.md).

  python translate.py <default.xbe> <map.zip> <work folder> [--dll <raw2_game_tls.h>] [--jobs <n>]

  <map.zip>      where the functions begin and end, what they are called and how they take their arguments: addresses and
                 names only, no code and no data of the game. Made on the developer's PC by regen.sh's analysis, packed by
                 kit.py: the player does not have to wait for that analysis.
  <work>/gen     the translated code, byte for byte what regen.sh puts in port/src/recomp/gen
  --dll          also fit it to the game DLL: the thread-local registers are read in the exe at the places that header
                 names (patch_header.py), and the memory offset becomes the DLL's own copy

The functions are translated by several processes, every n-th function each; the recompiler itself is unchanged.
Progress on stdout: "PART <done>/<all>". Exit code 0 only when all of it worked; else the reason is in <work>/translate.log.
"""
import json, os, pickle, re, shutil, subprocess, sys, time, traceback, zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE if os.path.isdir(os.path.join(HERE, 'tools')) else os.path.normpath(os.path.join(HERE, '..', '..', '..', 'xboxrecomp'))]
MAP = ('functions.json', 'labels.json', 'identified_functions.json', 'abi_functions.json')


def patch_for_dll(gen, tls_header):
    """recomp_types.h for the game DLL"""
    shutil.copyfile(tls_header, os.path.join(gen, 'raw2_game_tls.h'))
    p = os.path.join(gen, 'recomp_types.h')
    s = open(p, encoding='utf-8', errors='surrogateescape').read()
    if 'raw2_game_tls.h' in s: return

    def sub(pattern, to, least, most=99):
        nonlocal s
        s, n = re.subn(pattern, to, s, flags=re.M)
        if not least <= n <= most: raise RuntimeError('recomp_types.h: %d places like %s' % (n, pattern))
    sub(r'^extern RECOMP_TLS ([^;]*;)', r'/* in the exe: \1 */', 10)
    sub(r'^extern ptrdiff_t g_xbox_mem_offset;', 'extern ptrdiff_t raw2_game_mem_offset;\n#define g_xbox_mem_offset raw2_game_mem_offset', 1, 1)
    sub(r'^extern (uint32_t g_xbox_code_(?:lo|hi);)', r'extern __declspec(dllimport) \1', 2, 2)
    sub(r'^extern volatile (uint\d+_t g_icall_)', r'extern __declspec(dllimport) volatile \1', 3, 3)
    sub(r'^#include <stddef.h>$', '#include <stddef.h>\n#include "raw2_game_tls.h"', 1, 1)
    open(p, 'w', encoding='utf-8', errors='surrogateescape', newline='\n').write(s)


def recompile(xbe, work, part=None, jobs=1, say=None):
    """The recompiler, as regen.sh calls it. part=(i, n): only translate every n-th function into <work>/part<i>."""
    from tools.recomp import __main__ as main, translator as T
    plain = T.BatchTranslator.translate_batch_split

    def found(self):                            # what discover_static_indirect_targets finds in 20 s, from the map
        for k, v in json.load(open(os.path.join(work, 'map', 'found.json'))).items():
            if v: self.func_db[int(k)] = v
            self.recovered_function_starts.add(int(k))
    T.FunctionTranslator.discover_static_indirect_targets = found

    def worker(self, funcs, output_dir, chunk_size=1000, manual=None, wrap=None, **k):
        f = self.translator; f.lifter.manual_functions = set(manual or ())
        out = {}
        todo = [x for x in funcs if x[0] not in f.owned_function_starts and (x[0] not in manual or x[0] in (wrap or ()))][part[0]::part[1]]
        for i, (addr, info) in enumerate(todo):
            out[addr] = f.translate_function(addr, info)
            if i % 50 == 49: print('PART 50', flush=True)
        with open(os.path.join(work, 'part%d.tmp' % part[0]), 'wb') as h: pickle.dump((out, f.lifter.referenced_calls, f.lifter.unimplemented), h, 4)
        os.replace(os.path.join(work, 'part%d.tmp' % part[0]), os.path.join(work, 'part%d' % part[0]))
        os._exit(0)

    def boss(self, funcs, output_dir, **k):
        f, done = self.translator, {}
        for i in range(jobs):
            p = os.path.join(work, 'part%d' % i)
            with open(p, 'rb') as h: out, calls, unimpl = pickle.load(h)          # (written by the processes started below)
            done.update(out); f.lifter.referenced_calls.update(calls)
            for m, a in unimpl.items(): f.lifter.unimplemented.setdefault(m, []).extend(a)
            os.remove(p)
        f.translate_function = lambda addr, info: done[addr]
        return plain(self, funcs, output_dir, **k)
    T.BatchTranslator.translate_batch_split = worker if part else boss
    m = lambda n: os.path.join(work, 'map', n)
    sys.argv = ['recomp', xbe, '--all', '--split', '250', '--game-name', 'WWE RAW 2', '--gen-dir', os.path.join(work, 'gen'), '-o', os.path.join(work, 'recomp_out'),
                '--functions', m(MAP[0]), '--labels', m(MAP[1]), '--identified', m(MAP[2]), '--abi', m(MAP[3]), '--skip-binary-check', '--manual-functions', m('manual_functions.json')]
    main.main()


def as_translated(xbe, work):
    """An untouched dump has 7D in the start's disc check where an xiso tool writes EB (raw2_disc.c, MEDIA_CHECK). The port
    was made and tested with EB: such a program is translated from a copy with that byte, so every player gets the same code."""
    b = bytearray(open(xbe, 'rb').read())
    if b[0x13F325:0x13F32D] != bytes.fromhex('e8cafdffff85c07d'): return xbe
    b[0x13F32C] = 0xEB
    p = os.path.join(work, 'default.xbe')
    with open(p, 'wb') as h: h.write(b)
    print('an untouched dump: the disc check as in an xiso', flush=True)
    return p


def main():
    a = sys.argv[1:]
    opt = {}
    for o in ('--dll', '--jobs', '--part'):
        if o in a: i = a.index(o); opt[o] = a[i + 1]; del a[i:i + 2]
    if len(a) != 3: sys.stderr.write(__doc__); return 2
    xbe, mapzip, work = (os.path.abspath(x) for x in a)
    if '--part' in opt:
        recompile(xbe, work, part=tuple(int(x) for x in opt['--part'].split('/')))
        return 1
    out, t0 = sys.stdout, time.time()
    gen = os.path.join(work, 'gen')
    for d in ('gen', 'map'): shutil.rmtree(os.path.join(work, d), ignore_errors=True); os.makedirs(os.path.join(work, d))     # (a stopped run leaves halves)
    with open(os.path.join(work, 'translate.log'), 'w', encoding='utf-8', errors='replace') as log:
        sys.stdout = sys.stderr = log
        try:
            with zipfile.ZipFile(mapzip) as z:
                for n in MAP + ('found.json', 'manual_functions.json'): open(os.path.join(work, 'map', n), 'wb').write(z.read(n))
            xbe = as_translated(xbe, work)
            total = len(json.load(open(os.path.join(work, 'map', MAP[0]))))
            jobs = max(1, int(opt.get('--jobs') or os.cpu_count() or 1))
            flags = [x for x, on in (('-I', sys.flags.isolated), ('-B', sys.flags.dont_write_bytecode)) if on]
            ps = [subprocess.Popen([sys.executable, *flags, os.path.abspath(__file__), xbe, mapzip, work, '--part', '%d/%d' % (i, jobs)], stdout=subprocess.PIPE,
                                   stderr=open(os.path.join(work, 'part%d.log' % i), 'wb'), creationflags=0x08000000 if os.name == 'nt' else 0) for i in range(jobs)]
            import threading
            n, lock = [0], threading.Lock()

            def follow(p):
                for l in p.stdout:
                    if l.startswith(b'PART '):
                        with lock: n[0] += 50; out.write('PART %d/%d\n' % (min(n[0], total), total)); out.flush()
            ts = [threading.Thread(target=follow, args=(p,)) for p in ps]
            for t in ts: t.start()
            for t in ts: t.join()
            bad = [i for i, p in enumerate(ps) if p.wait() or not os.path.exists(os.path.join(work, 'part%d' % i))]
            for i in bad: log.write('part %d ended with %s\n%s\n' % (i, ps[i].returncode, open(os.path.join(work, 'part%d.log' % i), errors='replace').read()[-3000:]))
            if bad: raise RuntimeError('%d of %d parts failed' % (len(bad), jobs))
            print('%.1f s: translated by %d processes' % (time.time() - t0, jobs), flush=True)
            recompile(xbe, work, jobs=jobs)
            shutil.copyfile(os.path.join(work, 'map', 'manual_functions.json'), os.path.join(gen, 'manual_functions.applied.json'))
            if '--dll' in opt: patch_for_dll(gen, opt['--dll'])
            c = len([f for f in os.listdir(gen) if f.endswith('.c')])
            if c < 10: raise RuntimeError('only %d C files were written' % c)
            print('%.1f s: %d C files' % (time.time() - t0, c))
            out.write('PART %d/%d\n' % (total, total)); out.flush()
            return 0
        except BaseException:
            traceback.print_exc(file=log)
            out.write('FAILED (see translate.log)\n'); out.flush()
            return 1


if __name__ == '__main__':
    sys.exit(main())
