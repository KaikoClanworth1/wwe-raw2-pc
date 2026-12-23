"""What a release needs so that no translated game code is in it (docs/install-build.md):

  python port/tools/gamedll/kit.py <folder> [--dll]        (after an up-to-date port/tools/build.sh)

  <folder>/WWE RAW 2.exe    the port's own code, linked without the game's: it loads raw2_game.dll (+ .map and .pdb, not shipped)
  <folder>/build/           what the launcher builds that DLL with: a Python with the translator, clang and lld-link (LLVM),
                            a few headers, lists of addresses and names
--dll: build the DLL here as well, from this PC's generated code, the way the launcher does (a quick trial).

The two sides find each other through ordinary DLL imports; the list of names comes from the object files. The game's
code gets its few C functions (sin, memcpy, ...) from the exe, so they are the very same ones as in the developer's build."""
import json, os, re, shutil, struct, subprocess, sys, zipfile, hashlib, concurrent.futures as cf
HERE = os.path.dirname(os.path.abspath(__file__)); PORT = os.path.dirname(os.path.dirname(HERE)); ROOT = os.path.dirname(PORT)
LLVM = os.environ.get('RAW2_LLVM', r'C:\Program Files\LLVM'); BIN = os.path.join(LLVM, 'bin') + os.sep
PYDIR = os.environ.get('RAW2_PYTHON311', os.path.expandvars(r'%LOCALAPPDATA%\Programs\Python\Python311'))
MAIN = os.path.dirname(ROOT) if os.path.basename(ROOT).startswith('work_') else ROOT
def _ninja():                                   # as build.sh: RAW2_NINJA, else port/tools/ninja.path (not shared), else PATH
    p = os.environ.get('RAW2_NINJA')
    if not p and os.path.isfile(os.path.join(MAIN, 'port', 'tools', 'ninja.path')):
        p = open(os.path.join(MAIN, 'port', 'tools', 'ninja.path'), encoding='utf-8').read().strip()
    return p or shutil.which('ninja') or sys.exit('no ninja: set RAW2_NINJA, or put ninja on PATH')
NINJA = _ninja()
B = os.path.join(PORT, 'build'); OUT = os.path.abspath(sys.argv[1]); W = os.path.join(B, 'gamedll'); KIT = os.path.join(OUT, 'build')
EXE, DLL = 'WWE RAW 2.exe', 'raw2_game.dll'
# the compiler's own: never taken from the exe.   Data: imported as such.
SKIP = {'__dyn_tls_on_demand_init', '__tls_guard', '_tls_index', '_dsign', '_fltused', '__chkstk'}
DATA = {'g_xbox_mem_offset', 'g_xbox_code_lo', 'g_xbox_code_hi', 'g_icall_count', 'g_icall_trace', 'g_icall_trace_idx'}
LIBC = {'sin', 'cos', 'atan2', 'exp2', 'log2', 'ldexp', 'calloc', 'memcpy', 'memset', '_setjmp'}             # what split.c has
CFLAGS = '-c -O2 -w -nostdlibinc -fwrapv -fno-strict-aliasing -msse4.1 -fno-math-errno'.split()      # as CMakeLists.txt, raw2_recomp


def run(*a, **k):
    r = subprocess.run(a, capture_output=True, text=True, errors='replace', **k)
    if r.returncode: sys.exit('%s ended with %d\n%s%s' % (os.path.basename(a[0]), r.returncode, r.stdout[-3000:], r.stderr[-3000:]))
    return r.stdout


def names(files, undefined):
    o = run(BIN + 'llvm-nm.exe', '--undefined-only' if undefined else '--defined-only', *([] if undefined else ['--extern-only']), *files)
    return {l.split()[-1] for l in o.splitlines() if len(l.split()) == (2 if undefined else 3)}


def put(path, text):
    with open(path, 'w', encoding='utf-8', newline='\n') as f: f.write(text)


def implib(name, dll, exports):
    d = os.path.join(W, name + '.def')
    put(d, 'LIBRARY "%s"\nEXPORTS\n' % dll + ''.join('    %s\n' % x for x in exports))
    run(BIN + 'llvm-dlltool.exe', '-m', 'i386:x86-64', '-d', d, '-l', os.path.join(W, name + '.lib'), '-D', dll)


os.makedirs(W, exist_ok=True); shutil.rmtree(KIT, ignore_errors=True); os.makedirs(os.path.join(KIT, 'include'))
pre = os.path.join(PORT, 'prebuilt', 'raw2_recomp.lib'); gamelib = pre if os.path.exists(pre) else os.path.join(B, 'raw2_recomp.lib')
# the normal link, taken apart
cmd = run(NINJA, '-C', B, '-t', 'commands', 'wwe_raw2.exe').strip().splitlines()[-1]
link = [a.strip('"') for a in re.findall(r'"[^"]*"|\S+', cmd.split(' -- ')[1].split(' && ')[0])][1:]
if len(link) == 1 and link[0].startswith('@'): sys.exit('a response file: not expected')
objs = [a for a in link if a.lower().endswith('.obj')]; ours = [os.path.join(B, o) for o in objs] + [os.path.join(B, 'xboxrecomp', 'src', 'kernel', 'xbox_kernel.lib')]
g_def, g_und, h_def, h_und = names([gamelib], 0), names([gamelib], 1), names(ours, 0), names(ours, 1)
from_exe = sorted(g_und - g_def - SKIP); from_dll = sorted(h_und & g_def)
tls = [n for n in from_exe if n.startswith('g_') and n not in DATA]
print('the port needs %d functions of the game, the game %d names of the port (%d registers)' % (len(from_dll), len(from_exe), len(tls)))

implib('raw2_game', DLL, from_dll)
unknown = [n for n in from_exe if n not in h_def and 'raw2_ds_' + n not in h_def and n not in LIBC and n not in tls]
if unknown: sys.exit('the game needs %s: nobody has it (a C function goes into split.c)' % unknown)
ex = ['raw2_split_keep DATA']
for n in sorted(set(from_exe) - set(tls) | DATA | LIBC):
    if n in DATA: ex.append(n + ' DATA')
    elif n in LIBC and n != '_setjmp': ex.append('raw2_c_' + n)
    elif n not in h_def and 'raw2_ds_' + n in h_def: ex.append('%s=raw2_ds_%s' % (n, n))        # Audio's hooks get their names by /alternatename
    else: ex.append(n)
put(os.path.join(W, 'exe.def'), 'LIBRARY "%s"\nEXPORTS\n' % EXE + ''.join('    %s\n' % x for x in ex))
run(BIN + 'clang-cl.exe', '/nologo', '/c', '/O2', os.path.join(HERE, 'split.c'), '/Fo' + os.path.join(W, 'split.obj'))
args = [a for a in link if not re.match(r'(?i)/(out|implib|pdb|map|version|pdbaltpath):', a) and 'raw2_recomp.lib' not in a and a.lower() != '/nologo']
exe = os.path.join(OUT, EXE)
put(os.path.join(W, 'exe.rsp'), '\n'.join('"%s"' % a for a in ['/nologo', '/out:' + exe, '/implib:' + os.path.join(W, 'exe_lld.lib'), '/def:' + os.path.join(W, 'exe.def'),
    '/pdb:' + exe[:-4] + '.pdb', '/map:' + exe[:-4] + '.map', '/pdbaltpath:%_PDB%', '/delayload:' + DLL, *args, os.path.join(W, 'split.obj'), os.path.join(W, 'raw2_game.lib'), 'delayimp.lib']))
run(BIN + 'lld-link.exe', '@' + os.path.join(W, 'exe.rsp'), cwd=B)
d = open(exe, 'rb').read(); stamp = struct.unpack_from('<I', d, struct.unpack_from('<I', d, 0x3C)[0] + 8)[0]
print('%s: %.1f MB, stamp %08X' % (EXE, len(d) / 1e6, stamp))

# every export must be the function of that name (see split.c: the linker once made its own of them)
mapped = {}
for l in open(exe[:-4] + '.map', errors='replace'):
    m = re.match(r'\s*[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})', l)
    if m: mapped.setdefault(m.group(1), int(m.group(2), 16) - 0x140000000)
table = dict(re.findall(r'Name: (\S+)\s+RVA: (0x[0-9A-F]+)', run(BIN + 'llvm-readobj.exe', '--coff-exports', exe)))
for x in ex:
    n, _, real = x.split()[0].partition('=')
    real = real or n
    if n not in table or mapped.get(real) != int(table[n], 16): sys.exit('the exe exports a wrong %s: %s, the function is at %s' % (n, table.get(n), mapped.get(real)))
implib('exe_names', EXE, [(x[7:] + '==' + x if x.startswith('raw2_c_') else x.split('=')[0]) for x in ex])          # (sin here is raw2_c_sin there)

# the kit
k = lambda *p: os.path.join(KIT, *p)
run(sys.executable, os.path.join(HERE, 'patch_header.py'), exe[:-4] + '.map', k('raw2_game_tls.h'))
implib('k32', 'KERNEL32.dll', ['GetModuleHandleW', 'ExitProcess'])
put(k('game_link.def'), 'LIBRARY %s\nEXPORTS\n    raw2_game_for DATA\n' % DLL + ''.join('    %s\n' % (n + ('=raw2_game_dispatch_init' if n == 'recomp_dispatch_init' else '')) for n in from_dll))
shutil.copyfile(os.path.join(W, 'exe_names.lib'), k('exe.lib')); shutil.copyfile(os.path.join(W, 'k32.lib'), k('k32.lib'))
shutil.copyfile(os.path.join(HERE, 'game_dll.c'), k('game_dll.c'))
for f in os.listdir(os.path.join(HERE, 'include')): shutil.copyfile(os.path.join(HERE, 'include', f), k('include', f))
# LLVM: the two programs and the compiler's own C headers
os.makedirs(k('llvm', 'bin'))
for f in ('clang.exe', 'lld-link.exe'): shutil.copy2(BIN + f, k('llvm', 'bin', f))
# only the headers the code really asks for (a download may hold 200 files: raw2_unzip.h of the launchers out there)
rd = run(BIN + 'clang.exe', '-print-resource-dir').strip(); hd = k('llvm', 'lib', 'clang', os.path.basename(rd), 'include'); os.makedirs(hd)
probe = os.path.join(W, 'probe.c'); put(probe, '#include <intrin.h>\n#include <xmmintrin.h>\n#include <stdint.h>\n#include <stddef.h>\n#include <math.h>\n#include <stdlib.h>\n#include <string.h>\n#include <setjmp.h>\n')
deps = run(BIN + 'clang.exe', '-M', '-nostdlibinc', '-msse4.1', '-I', k('include'), probe).replace('\\\n', ' ')
for f in sorted(set(re.findall(r'[\\/]include[\\/](\w+\.h)', deps))):
    if os.path.isfile(os.path.join(rd, 'include', f)) and not os.path.isfile(k('include', f)): shutil.copyfile(os.path.join(rd, 'include', f), os.path.join(hd, f))
lic = os.path.join(PORT, 'tools', 'gamedll', 'LLVM-LICENSE.TXT'); shutil.copyfile(lic, k('llvm', 'LICENSE.TXT'))
# Python: the official program as it is, with only the standard library's modules the translator uses, and capstone
t = k('translate'); os.makedirs(t)
for f in ('python.exe', 'python311.dll', 'vcruntime140.dll', 'LICENSE.txt'): shutil.copy2(os.path.join(PYDIR, f), os.path.join(t, f))
for f in ('_ctypes.pyd', 'libffi-8.dll', '_hashlib.pyd', 'libcrypto-1_1.dll', '_bz2.pyd', '_lzma.pyd'): shutil.copy2(os.path.join(PYDIR, 'DLLs', f), os.path.join(t, f))
put(os.path.join(t, 'python311._pth'), 'python311.zip\n.\n')          # nothing of another Python on the PC is looked at
NOT = {'test', 'tests', 'idlelib', 'tkinter', 'turtledemo', 'ensurepip', 'lib2to3', 'site-packages', '__pycache__', 'distutils', 'pydoc_data', 'sqlite3', 'asyncio', 'msilib', 'curses', 'dbm', 'wsgiref', 'xmlrpc', 'venv', 'unittest', 'multiprocessing'}
with zipfile.ZipFile(os.path.join(t, 'python311.zip'), 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    lib = os.path.join(PYDIR, 'Lib')
    for w, ds, fs in os.walk(lib):
        ds[:] = sorted(x for x in ds if x not in NOT)
        for f in sorted(fs):
            if f.endswith('.py'): z.writestr(zipfile.ZipInfo(os.path.relpath(os.path.join(w, f), lib).replace('\\', '/'), (2022, 10, 24, 0, 0, 0)), open(os.path.join(w, f), 'rb').read(), zipfile.ZIP_DEFLATED, 9)
cs = os.path.join(PYDIR, 'Lib', 'site-packages', 'capstone'); os.makedirs(os.path.join(t, 'capstone', 'lib'))
for f in os.listdir(cs):
    if f.endswith('.py'): shutil.copyfile(os.path.join(cs, f), os.path.join(t, 'capstone', f))
shutil.copyfile(os.path.join(cs, 'lib', 'capstone.dll'), os.path.join(t, 'capstone', 'lib', 'capstone.dll'))
for w, _, fs in os.walk(os.path.join(PYDIR, 'Lib', 'site-packages')):
    if 'capstone' in os.path.basename(w) and w.endswith('.dist-info') or 'dist-info' in w and 'capstone' in w:
        for f in fs:
            if 'licen' in f.lower(): shutil.copyfile(os.path.join(w, f), os.path.join(t, 'capstone', os.path.splitext(f)[0] + '.txt')); have_lic = 1
# the recompiler (as files: it reads its template beside itself) and the map of the program (translate.py says what is in it)
TK = os.path.join(ROOT, 'xboxrecomp')
for p in ('recomp', 'xbe_parser'):
    shutil.copytree(os.path.join(TK, 'tools', p), os.path.join(t, 'tools', p), ignore=shutil.ignore_patterns('output', '__pycache__', 'test*', '*.md', 'analyze*', 'icall_feedback.py'))
shutil.copyfile(os.path.join(TK, 'tools', '__init__.py'), os.path.join(t, 'tools', '__init__.py'))
shutil.copyfile(os.path.join(TK, 'LICENSE'), os.path.join(t, 'tools', 'LICENSE.txt'))
os.makedirs(os.path.join(t, 'templates', 'runtime')); shutil.copyfile(os.path.join(TK, 'templates', 'runtime', 'recomp_types.h'), os.path.join(t, 'templates', 'runtime', 'recomp_types.h'))
src = next((x for x in (ROOT, MAIN) if os.path.exists(os.path.join(x, 'xboxrecomp', 'tools', 'disasm', 'output', 'functions.json'))), None) or sys.exit('no analysis here: bash port/tools/regen.sh')
AN = {'functions.json': ('disasm', ('calls_to', 'called_by', 'confidence', 'detection_method')), 'labels.json': ('disasm', ('confidence', 'type', 'section')),
      'identified_functions.json': ('func_id', ('confidence', 'method')), 'abi_functions.json': ('abi_analysis', ('heuristic_notes', 'heuristic_confidence'))}


def zput(z, name, data): z.writestr(zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0)), data, zipfile.ZIP_DEFLATED, 9)        # (no times: the same content is the same file)


def found(folder, xbe):
    """more starts of functions, which the recompiler looks for anew each time: translate.py takes them from the map"""
    sys.path.insert(0, TK)
    from tools.recomp import config, translator as T
    real = T.FunctionTranslator.discover_static_indirect_targets; o = {}

    def look(self):
        before = dict(self.func_db); known = set(self.recovered_function_starts); real(self)
        if any(self.func_db.get(a) != b for a, b in before.items()): sys.exit('the recompiler changes known functions while it looks: the map cannot say that')
        o.update({a: self.func_db[a] if a not in before else None for a in (set(self.func_db) - set(before)) | (self.recovered_function_starts - known)})
    T.FunctionTranslator.discover_static_indirect_targets = look
    config.configure_from_xbe(xbe)
    T.BatchTranslator(xbe, *(os.path.join(folder, n) for n in AN))
    return json.dumps(o, sort_keys=True, separators=(',', ':'))


with zipfile.ZipFile(os.path.join(t, 'map.zip'), 'w') as z:
    slim = {}
    for f, (d, drop) in AN.items():
        slim[f] = json.dumps([{a: v for a, v in e.items() if a not in drop} for e in json.load(open(os.path.join(src, 'xboxrecomp', 'tools', d, 'output', f)))], separators=(',', ':')); zput(z, f, slim[f])
    import tempfile
    with tempfile.TemporaryDirectory() as tmp:
        for f in AN: open(os.path.join(tmp, f), 'w').write(slim[f])
        zput(z, 'found.json', found(tmp, os.path.join(ROOT, 'game_files', 'default.xbe')))
    zput(z, 'manual_functions.json', open(os.path.join(PORT, 'src', 'manual_functions.json'), 'rb').read())
shutil.copyfile(os.path.join(HERE, 'translate.py'), os.path.join(t, 'translate.py'))
# which translation this is: the same value means the same C code, so an update can keep the player's
h = hashlib.sha256()
for w, ds, fs in os.walk(t):
    ds.sort()
    for f in sorted(fs): h.update(os.path.relpath(os.path.join(w, f), t).encode()); h.update(open(os.path.join(w, f), 'rb').read())
ver = re.search(r'set\(RAW2_VERSION "([\d.]+)"', open(os.path.join(PORT, 'CMakeLists.txt'), encoding='utf-8').read()).group(1)
put(k('kit.txt'), 'version=%s\nfor=%08X\ntranslate=%s\n' % (ver, stamp, h.hexdigest()[:16]))
nf = sum(len(fs) for _, _, fs in os.walk(KIT)); long_ = max(len(os.path.relpath(os.path.join(w, f), OUT)) for w, _, fs in os.walk(KIT) for f in fs)
if nf > 185 or long_ > 110: sys.exit('the kit has %d files, the longest name %d: too much for the updaters out there' % (nf, long_))
print('kit: %d files, %.0f MB' % (nf, sum(os.path.getsize(os.path.join(w, f)) for w, _, fs in os.walk(KIT) for f in fs) / 1e6))

if '--dll' in sys.argv:
    sys.path.insert(0, HERE); import translate, time
    gen = os.path.join(W, 'gen'); obj = os.path.join(W, 'obj'); shutil.rmtree(gen, ignore_errors=True); os.makedirs(obj, exist_ok=True)
    src = os.path.join(PORT, 'src', 'recomp', 'gen')
    if not os.path.exists(os.path.join(src, 'recomp_types.h')): src = os.path.join(MAIN, 'port', 'src', 'recomp', 'gen')
    shutil.copytree(src, gen); translate.patch_for_dll(gen, k('raw2_game_tls.h'))
    files = sorted((f for f in os.listdir(gen) if f.endswith('.c')), key=lambda f: -os.path.getsize(os.path.join(gen, f)))
    inc = ['-I', k('include'), '-I', gen]; t0 = time.time()
    with cf.ThreadPoolExecutor(int(os.environ.get('RAW2_JOBS', '4'))) as p:
        list(p.map(lambda f: run(k('llvm', 'bin', 'clang.exe'), *CFLAGS, *inc, os.path.join(gen, f), '-o', os.path.join(obj, f + '.obj')), files))
    run(k('llvm', 'bin', 'clang.exe'), *CFLAGS, *inc, '-DRAW2_GAME_OWN_MEM_OFFSET', '-DRAW2_GAME_FOR=0x%08Xu' % stamp, k('game_dll.c'), '-o', os.path.join(obj, 'game_dll.obj'))
    run(k('llvm', 'bin', 'lld-link.exe'), '/nologo', '/dll', '/nodefaultlib', '/entry:DllMain', '/out:' + os.path.join(OUT, DLL), '/def:' + k('game_link.def'),
        '/implib:' + os.path.join(W, 'real.lib'), '/opt:ref', '/opt:icf', *[os.path.join(obj, f + '.obj') for f in files], os.path.join(obj, 'game_dll.obj'), k('exe.lib'), k('k32.lib'))
    print('%s: %.1f MB in %.0f s' % (DLL, os.path.getsize(os.path.join(OUT, DLL)) / 1e6, time.time() - t0))
