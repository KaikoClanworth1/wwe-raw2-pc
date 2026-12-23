"""The launcher's updater against a server on this PC; nothing is shown, nothing leaves the PC.

  bash port/tools/build.sh raw2_launcher_test;  bash port/tools/build.sh raw2_launcher
  python port/tools/update_test.py [part of a test's name ...]        RAW2_UPDATE_RUN=<folder>: where the installs are made

Made-up installs lie in port/runs/update/ (the "game" in them is the launcher itself under the game's name, the disc's
files are empty ones of the right size, all but the logo's). RAW2_UPDATE_SERVER works only in raw2_launcher_test.exe.
"""
import ctypes, hashlib, io, json, os, shutil, struct, subprocess, sys, threading, time, zipfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BUILD, RUN, GAME = (os.path.join(ROOT, *p) for p in (('port', 'build'), ('port', 'runs', 'update'), ('game_files',)))
RUN = os.environ.get('RAW2_UPDATE_RUN', RUN)           # (another, faster drive; one folder a run)
TEST, SHIP = os.path.join(BUILD, 'raw2_launcher_test.exe'), os.path.join(BUILD, 'WWE RAW 2 Launcher.exe')
G, L = 'WWE RAW 2.exe', 'WWE RAW 2 Launcher.exe'
k32 = ctypes.WinDLL('kernel32', use_last_error=True)
k32.CreateFileW.restype = ctypes.c_void_p
k32.CreateFileW.argtypes = [ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p]
k32.CloseHandle.argtypes = [ctypes.c_void_p]


def at_version(exe, v):
    """the same program with another version number"""
    d = bytearray(exe)
    i = d.find(struct.pack('<II', 0xFEEF04BD, 0x10000))
    a, b, c = map(int, v.split('.'))
    struct.pack_into('<IIII', d, i + 8, a << 16 | b, c << 16, a << 16 | b, c << 16)
    return bytes(d)


def version(path):
    d = open(path, 'rb').read()
    i = d.find(struct.pack('<II', 0xFEEF04BD, 0x10000))
    a, b = struct.unpack_from('<II', d, i + 8)
    return '%d.%d.%d' % (a >> 16, a & 65535, b >> 16)


test_exe = open(TEST, 'rb').read()


class Server(BaseHTTPRequestHandler):
    answers, seen, slow = {}, [], 0

    def do_GET(self):
        Server.seen.append((self.path, dict(self.headers)))
        a = Server.answers.get(self.path, (404, b'{"message":"Not Found"}'))
        code, body = a[0], a[1]
        self.send_response(code)
        if code in (301, 302): self.send_header('Location', body); body = b''
        self.send_header('Content-Length', str(a[2] if len(a) > 2 else len(body)))
        self.end_headers()
        try:
            for i in range(0, len(body), 65536):
                self.wfile.write(body[i:i + 65536])
                if Server.slow: time.sleep(Server.slow)
        except OSError: pass
        self.close_connection = True

    def log_message(self, *a): pass


srv = ThreadingHTTPServer(('127.0.0.1', 0), Server)
threading.Thread(target=srv.serve_forever, daemon=True).start()
URL = 'http://127.0.0.1:%d' % srv.server_port


def package(v, files=None, extra=None, top='WWE RAW 2/'):
    f = {G: at_version(test_exe, v), L: at_version(test_exe, v), 'SDL3.dll': b'new sdl ' + v.encode() * 5000, 'SDL3 license.txt': b'new licence',
         'Read Me.txt': b'new read me ' + v.encode(), 'Extra/new file.txt': b'a file the old version did not have'}
    f.update(files or {})
    b = io.BytesIO()
    with zipfile.ZipFile(b, 'w', zipfile.ZIP_DEFLATED) as z:
        for n, d in f.items(): z.writestr(top + n, d)
        for n, d in (extra or []): z.writestr(n, d)
    return b.getvalue()


def release(v, z=None, sha=None, digest=None, size=None, **more):
    """puts a release on the server and gives its entry in the list"""
    n = 'WWE-RAW-2-PC-v%s-Windows-x64.zip' % v
    z = package(v) if z is None else z
    real = hashlib.sha256(z).hexdigest()
    Server.answers['/download/v%s/%s' % (v, n)] = (200, z)
    if sha != '': Server.answers['/download/v%s/%s.sha256' % (v, n)] = (200, ('%s  %s\n' % (sha or real, n)).encode())
    a = {'name': n, 'size': len(z) if size is None else size, 'browser_download_url': 'https://evil.example/never-used.zip'}
    if digest != '': a['digest'] = 'sha256:' + (digest or real)
    r = {'tag_name': 'v' + v, 'draft': False, 'prerelease': False, 'assets': [{'name': n + '.sha256', 'size': 99}, a],
         'body': '## Version %s\r\n\r\n- **Sharper** pictures \u2014 "really"\r\n* Four `players` \ud83d\ude00\n\n- And a third line that is much too long for the two lines there are, '
                 'so that it must be cut off somewhere near its end and not run over the button' % v}
    r.update(more)
    return r


def listed(*r): Server.answers['/releases'] = (200, json.dumps(list(r)).encode())


def sparse(path, size):
    with open(path, 'wb') as f:
        import msvcrt
        n, h = ctypes.c_uint32(), ctypes.c_void_p(msvcrt.get_osfhandle(f.fileno()))
        k32.DeviceIoControl(h, 0x900C4, None, 0, None, 0, ctypes.byref(n), None)
        k32.SetFilePointerEx(h, ctypes.c_int64(size), None, 0)
        if not k32.SetEndOfFile(h): raise OSError('SetEndOfFile')             # (truncate() would write all the zeros)


def install(name, v='0.1.0', data=True):
    d = os.path.join(RUN, name)
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    put = lambda n, b: (os.makedirs(os.path.dirname(os.path.join(d, n)), exist_ok=True), open(os.path.join(d, n), 'wb').write(b))
    for n in (G, L): put(n, at_version(test_exe, v))
    put('SDL3.dll', b'old sdl'); put('Read Me.txt', b'old read me')
    if data:
        for w, _, fs in os.walk(GAME):
            for f in fs:
                p = os.path.join(w, f); r = os.path.relpath(p, GAME); t = os.path.join(d, 'GameData', r)
                os.makedirs(os.path.dirname(t), exist_ok=True)
                if r == 'TexOther.fpk': shutil.copyfile(p, t)
                else: sparse(t, os.path.getsize(p))
        put('XboxData/UDATA/save.dat', b'a season of work'); put('raw2_settings.ini', b'[display]\r\naa=4\r\n'); put('Logs/raw2_log.txt', b'a log'); put('sent_reports.txt', b'R1\tsecret\tR\tPicture\n')
        steps(d, 'show', RECOMPLAUNCHER='1')                                                # (its first start gives the game the disc's icon)
    return d


def tree(d, skip=('raw2_update', 'raw2_launcher.ini', 'Logs\\install.txt', 'GameData\\')):
    o = {}
    for w, _, fs in os.walk(d):
        for f in fs:
            r = os.path.relpath(os.path.join(w, f), d)
            if not r.startswith(skip): o[r] = hashlib.sha256(open(os.path.join(w, f), 'rb').read()).hexdigest()
    g = os.path.join(d, 'GameData')
    o['GameData'] = sorted((os.path.relpath(os.path.join(w, f), g), os.path.getsize(os.path.join(w, f)), os.path.getmtime(os.path.join(w, f))) for w, _, fs in os.walk(g) for f in fs)
    return o


def steps(d, text, exe=L, args=(), server=URL, **env):
    s = os.path.join(RUN, 'steps.txt')
    open(s, 'w', encoding='utf-8').write(text.replace(';', '\n'))
    e = dict(os.environ, RAW2_NO_WINDOW='1', **env)
    if server: e['RAW2_UPDATE_SERVER'] = server
    p = subprocess.run([os.path.join(d, exe), '--steps', s, *args], env=e, capture_output=True, timeout=180, creationflags=0x08000000 | 0x40)
    out = p.stdout.decode('utf-8', 'replace')
    if 'FAIL' in out or p.returncode not in (0, 99): raise AssertionError('exit %d\n%s' % (p.returncode, out))
    return out


def gone(d):
    for i in range(600):                        # (a busy disk: the new launcher may take a while to start)
        if not os.path.exists(os.path.join(d, 'raw2_update')): return
        time.sleep(0.1)
    raise AssertionError('raw2_update is still there: %s' % os.listdir(os.path.join(d, 'raw2_update')))


def ini(d, text): open(os.path.join(d, 'raw2_launcher.ini'), 'wb').write(('\ufeff[launcher]\r\n' + text).encode('utf-16le'))


def refused(d, says, **env):
    """UPDATE is pressed, the sentence comes, and everything is as it was"""
    a = tree(d)
    o = steps(d, 'waitlook;click update;wait;expect page main;show;expect text ' + says, **env)
    assert tree(d) == a, 'something was changed'
    gone(d)
    return o


def t_newer():
    d = install('Games \u0141 \u65e5\u672c\u00e9')
    listed(release('0.2.0'), release('0.1.0'))
    a = tree(d)
    for s in (100, 150, 250): steps(d, 'waitlook;expect update 0.2.0;expect version 0.1.0;expect button update on;capture %s' % os.path.join(RUN, 'newer_%d.png' % s), args=('--scale', str(s)))
    assert tree(d) == a, 'changed without a click'
    Server.seen.clear()
    Server.slow = 0.05
    o = steps(d, 'waitlook;click update;waitpct 20;capture %s;wait' % os.path.join(RUN, 'loading.png'))
    Server.slow = 0
    assert 'starting:' in o, o
    gone(d)
    b = tree(d)
    assert version(os.path.join(d, G)) == version(os.path.join(d, L)) == '0.2.0'
    assert open(os.path.join(d, 'Read Me.txt')).read() == 'new read me 0.2.0' and os.path.exists(os.path.join(d, 'Extra', 'new file.txt'))
    for k in ('GameData', 'XboxData\\UDATA\\save.dat', 'raw2_settings.ini', 'sent_reports.txt', 'Logs\\raw2_log.txt'): assert a[k] == b[k], k
    for x in (G, L): assert at_version(test_exe, '0.2.0') != open(os.path.join(d, x), 'rb').read(), 'no icon from the disc in ' + x
    for p, h in Server.seen:
        assert set(h) <= {'Connection', 'User-Agent', 'Host', 'Accept'} and h['User-Agent'] == 'WWE-RAW-2-Launcher', h
    print('      asked for:', [p for p, h in Server.seen], 'with', Server.seen[0][1])
    steps(d, 'expect text Updated to version 0.2.0;capture %s;waitlook;expect update none;expect version 0.2.0;click look;waitlook;expect text No newer version' % os.path.join(RUN, 'updated.png'), args=('--updated', '0'))


def t_look():
    d = install('look')
    listed(release('0.1.0')); steps(d, 'waitlook;expect update none;click look;waitlook;expect text No newer version;capture %s' % os.path.join(RUN, 'none.png'))
    listed(release('0.0.9')); steps(d, 'waitlook;expect update none')
    listed(release('0.0.9'), release('0.10.0'), release('0.9.0')); steps(d, 'waitlook;expect update 0.10.0')
    listed(release('0.10.0')); n = install('look9', '0.9.0'); steps(n, 'waitlook;expect update 0.10.0')
    listed(release('0.9.0')); n = install('look10', '0.10.0'); steps(n, 'waitlook;expect update none')
    listed(release('0.3.0', prerelease=True), release('0.4.0', draft=True), release('0.2.0')); steps(d, 'waitlook;expect update 0.2.0')
    ini(d, 'prereleases=1\r\n'); steps(d, 'waitlook;expect update 0.3.0'); os.remove(os.path.join(d, 'raw2_launcher.ini'))
    listed(release('0.2.0', assets=[]), release('0.3.0', tag_name='v0.3.0-beta'), release('0.4.0', tag_name='0.4')); steps(d, 'waitlook;expect update none')
    listed(); steps(d, 'waitlook;expect update none;click look;waitlook;expect text No newer version')
    Server.answers.pop('/releases'); steps(d, 'waitlook;expect update none;click look;waitlook;expect text No newer version')
    Server.answers['/releases'] = (403, b'{}'); steps(d, 'waitlook;expect update none;click look;waitlook;expect text in an hour')
    for junk in (b'', b'<html>', b'[' * 2000000, b'[{"tag_name":"v9.9.9","assets":[{"name":', b'{"message":"x"}', b'[null,1,"",{}]', b'[{"tag_name":"v9.9.9","assets":7}]', b'\xff\xfe"\\u12'):
        Server.answers['/releases'] = (200, junk); steps(d, 'waitlook;expect update none')
    Server.answers['/releases'] = (200, b'[' + b' ' * (5 << 20) + b']'); steps(d, 'waitlook;expect update none')


def t_offline():
    d = install('offline')
    t = time.time()
    o = steps(d, 'show;expect text ', server='http://127.0.0.1:9')
    print('      the window was ready after %.1f s, the look still running' % (time.time() - t))
    steps(d, 'waitlook;expect update none;expect button play on;show;click look;waitlook;expect text could not reach GitHub', server='http://127.0.0.1:9')


def t_setting():
    d = install('setting')
    listed(release('0.2.0'))
    steps(d, 'waitlook;expect update 0.2.0;click opt_updates')
    Server.seen.clear()
    steps(d, 'waitlook;sleep 300;expect update none')
    assert not Server.seen, 'it asked although it was told not to'
    steps(d, 'click look;waitlook;expect update 0.2.0;click opt_updates')
    steps(d, 'waitlook;expect update 0.2.0')
    Server.seen.clear()
    steps(d, 'sleep 300;expect update none;expect button look off', RECOMPLAUNCHER='1')
    assert not Server.seen


def t_broken():
    d = install('broken')
    z = package('0.2.0'); n = '/download/v0.2.0/WWE-RAW-2-PC-v0.2.0-Windows-x64.zip'
    wrong = '0' * 64
    r = release('0.2.0', z); listed(r); Server.answers[n] = (200, z[:len(z) // 2], len(z)); refused(d, 'broke off')
    Server.answers[n] = (200, z[:len(z) // 2]); refused(d, 'broke off')
    Server.answers[n] = (404, b''); refused(d, 'broke off')
    b = bytearray(z); b[len(z) // 2] ^= 1
    Server.answers[n] = (200, bytes(b)); refused(d, 'thrown away')
    Server.answers[n] = (200, z + b'more'); refused(d, 'thrown away')
    for kw in (dict(sha=wrong), dict(digest=wrong), dict(sha=wrong, digest=''), dict(sha='', digest=wrong), dict(sha=wrong, digest=wrong), dict(size=0), dict(size=5)):
        Server.answers.clear(); listed(release('0.2.0', z, **kw)); refused(d, 'thrown away')
    Server.answers.clear(); listed(release('0.2.0', z, sha='', digest='')); refused(d, 'thrown away')


def t_one_checksum():
    for i, kw in enumerate((dict(sha=''), dict(digest=''))):
        d = install('sum%d' % i); Server.answers.clear(); listed(release('0.2.0', **kw))
        steps(d, 'waitlook;click update;wait'); gone(d)
        assert version(os.path.join(d, G)) == '0.2.0'


def t_content():
    d = install('content')
    for what, kw in (('..', dict(extra=[('WWE RAW 2/../x.txt', b'x')])), ('above', dict(extra=[('../x.txt', b'x')])), ('drive', dict(extra=[('C:/x.txt', b'x')])),
                     ('root', dict(extra=[('/x.txt', b'x')])), ('data', dict(files={'GameData/default.xbe': b'x'})), ('saves', dict(files={'xboxdata/UDATA/save.dat': b'x'})),
                     ('settings', dict(files={'raw2_settings.ini': b'x'})), ('receipts', dict(files={'Sent_Reports.txt': b'x'})), ('logs', dict(files={'Logs/x.txt': b'x'})), ('stream', dict(files={'a.txt:b.txt': b'x'})),
                     ('device', dict(files={'con.txt': b'x'})), ('dot', dict(files={'GameData./x.txt': b'x'})), ('twice', dict(files={'sdl3.DLL': b'x'})),
                     ('own', dict(files={'raw2_update/names.txt': b'x'})), ('other top', dict(extra=[('Other/x.txt', b'x')])),
                     ('other version', dict(files={G: at_version(test_exe, '0.3.0')})), ('no game', dict(files={G: b'nothing'}))):
        Server.answers.clear(); listed(release('0.2.0', package('0.2.0', **kw)))
        refused(d, 'thrown away'); print('      refused:', what)
    Server.answers.clear(); listed(release('0.2.0', b'PK no zip at all' * 100)); refused(d, 'thrown away')
    z = bytearray(package('0.2.0')); i = z.rfind(b'PK\5\6'); z[i + 16:i + 20] = b'\xf0\xff\xff\xff'
    listed(release('0.2.0', bytes(z))); refused(d, 'thrown away')
    z = bytearray(package('0.2.0')); i = z.find(b'PK\1\2'); z[i + 42:i + 46] = b'\xf0\xff\xff\xff'
    listed(release('0.2.0', bytes(z))); refused(d, 'thrown away')
    b = bytearray(at_version(test_exe, '0.2.0')); b[b.find(b'PE\0\0') + 4] ^= 0x55         # a launcher for no known processor
    listed(release('0.2.0', package('0.2.0', files={L: bytes(b)}))); refused(d, 'does not start on this PC')
    assert not os.path.exists(os.path.join(RUN, 'x.txt'))


def t_redirect():
    d = install('redirect')
    listed(release('0.2.0')); n = '/download/v0.2.0/WWE-RAW-2-PC-v0.2.0-Windows-x64.zip'
    z = Server.answers[n]
    Server.answers[n] = (302, 'http://localhost:%d/elsewhere' % srv.server_port); Server.answers['/elsewhere'] = z     # another host's name
    Server.seen.clear(); refused(d, 'broke off'); assert '/elsewhere' not in [p for p, h in Server.seen]
    Server.answers[n] = (302, URL + n); refused(d, 'broke off')                                                        # round and round
    Server.answers[n] = (302, URL + '/elsewhere'); steps(d, 'waitlook;click update;wait'); gone(d)
    assert version(os.path.join(d, G)) == '0.2.0'


def t_cancel():
    d = install('cancel'); a = tree(d); listed(release('0.2.0')); Server.slow = 0.15
    steps(d, 'waitlook;click update;waitpct 20;click cancel;expect button cancel off;wait;expect page main;expect text was stopped'); gone(d); assert tree(d) == a
    steps(d, 'waitlook;click update;waitpct 20;close'); gone(d); assert tree(d) == a
    Server.slow = 0


def t_full():
    d = install('full'); listed(release('0.2.0')); o = refused(d, 'not enough room', RAW2_LAUNCHER_ROOM='10'); print('     ', [l for l in o.splitlines() if 'message' in l][0].strip()[:200])
    listed(release('0.2.0', package('0.2.0', files={'big.txt': bytes(90 << 20)}))); refused(d, 'not enough room', RAW2_LAUNCHER_ROOM='100')     # seen only when the zip is here


def t_running():
    d = install('running'); listed(release('0.2.0'))
    s = os.path.join(RUN, 'sleep.txt'); open(s, 'w').write('sleep 600000\n')
    p = subprocess.Popen([os.path.join(d, G), '--steps', s], env=dict(os.environ, RAW2_UPDATE_SERVER='http://127.0.0.1:9'), stdout=subprocess.DEVNULL, creationflags=0x08000000)
    try:
        time.sleep(1); a = tree(d)
        steps(d, 'waitlook;click update;expect page main;expect text The game is running;capture %s' % os.path.join(RUN, 'running.png'))
        assert tree(d) == a
    finally: p.kill(); p.wait()
    # started while the download runs: seen before anything is replaced
    Server.slow = 0.6
    t = threading.Timer(2.0, lambda: globals().__setitem__('late', subprocess.Popen([os.path.join(d, G), '--steps', s], env=dict(os.environ, RAW2_UPDATE_SERVER='http://127.0.0.1:9'), stdout=subprocess.DEVNULL, creationflags=0x08000000)))
    t.start()
    try: refused(d, 'The game is running')
    finally: t.join(); late.kill(); late.wait(); Server.slow = 0


def t_undo():
    d = install('undo'); listed(release('0.2.0')); a = tree(d)
    for i in range(1, 7): refused(d, 'old version is still there', RAW2_UPDATE_FAIL=str(i))
    h = k32.CreateFileW(os.path.join(d, 'SDL3.dll'), 0x80000000, 1, None, 3, 0, None)       # held by another program
    try: steps(d, 'waitlook;click update;wait;expect text old version is still there')
    finally: k32.CloseHandle(h)
    assert tree(d) == a
    for i in range(1, 7):                                                                    # the launcher dies in the middle
        steps(d, 'waitlook;click update;wait', RAW2_UPDATE_DIE=str(i))
        assert os.path.exists(os.path.join(d, 'raw2_update', 'names.txt'))
        if i > 2: assert tree(d) != a
        steps(d, 'expect version 0.1.0;expect page main'); gone(d); assert tree(d) == a, i
    steps(d, 'waitlook;click update;wait'); gone(d); assert version(os.path.join(d, L)) == '0.2.0'


def t_download_folder():
    """the launcher of the unpacked download, with the game somewhere else"""
    d = install('there'); o = install('unpacked', data=False); ini(o, 'game=%s\r\n' % d)
    st = os.stat(os.path.join(o, G)); ft = int(st.st_mtime_ns // 100 + 116444736000000000)
    ini(d, 'program=%d-%08x%08x\r\n' % (st.st_size, ft >> 32, ft & 0xFFFFFFFF))
    listed(release('0.2.0')); a = tree(o)
    steps(o, 'waitlook;expect page main;expect update 0.2.0;click update;wait'); gone(d)
    assert version(os.path.join(d, G)) == '0.2.0' and tree(o) == a
    out = steps(o, 'expect page never'); assert 'starting:' in out and 'there' in out and 'expect' not in out     # the old one hands over
    # nothing installed yet: the download itself is updated
    n = install('fresh', data=False); steps(n, 'waitlook;expect page install;expect update 0.2.0;capture %s;click update;wait' % os.path.join(RUN, 'fresh.png')); gone(n)
    assert version(os.path.join(n, G)) == version(os.path.join(n, L)) == '0.2.0'


def t_package():
    """the zip of package.sh as it is, only with a higher version number in its programs"""
    import glob
    zips = glob.glob(os.path.join(ROOT, 'dist', 'WWE-RAW-2-PC-v*-Windows-x64.zip'))
    if not zips: print('      left out: no package in dist/'); return
    b = io.BytesIO()
    with zipfile.ZipFile(max(zips, key=os.path.getmtime)) as i, zipfile.ZipFile(b, 'w', zipfile.ZIP_DEFLATED) as o:
        for n in i.namelist(): o.writestr(n, at_version(i.read(n), '9.0.0') if n.endswith('.exe') else i.read(n))
    d = install('package'); listed(release('9.0.0', b.getvalue())); Server.slow = 0.002
    t = time.time(); steps(d, 'waitlook;expect update 9.0.0;click update;waitpct 60;capture %s;wait' % os.path.join(RUN, 'package.png')); gone(d); Server.slow = 0
    print('      %d MB, %.1f s; the game program has %d MB' % (len(b.getvalue()) >> 20, time.time() - t, os.path.getsize(os.path.join(d, G)) >> 20))
    assert version(os.path.join(d, G)) == version(os.path.join(d, L)) == '9.0.0'
    steps(d, 'show;expect version 9.0.0', server=None, RECOMPLAUNCHER='1')


def t_shipped():
    """the launcher that ships does not know the test's switches"""
    b = open(SHIP, 'rb').read()
    for s in ('RAW2_UPDATE_SERVER', 'RAW2_UPDATE_FAIL', 'RAW2_UPDATE_DIE'): assert s.encode('utf-16le') not in b and s.encode() not in b, s
    d = install('shipped'); shutil.copyfile(SHIP, os.path.join(d, L)); ini(d, 'check_updates=0\r\n')
    listed(release('0.2.0')); Server.seen.clear()
    steps(d, 'sleep 300;expect update none;expect button play on'); assert not Server.seen


only, bad = sys.argv[1:], 0
os.makedirs(RUN, exist_ok=True)
for name, f in [(n, f) for n, f in list(globals().items()) if n.startswith('t_')]:
    if only and not any(o in name for o in only): continue
    Server.answers.clear(); Server.seen.clear(); Server.slow = 0
    t = time.time()
    try:
        f(); print('ok    %-18s %.1f s' % (name[2:], time.time() - t))
        for d in os.listdir(RUN):                                      # the pictures stay, and what failed
            if os.path.isdir(os.path.join(RUN, d)): shutil.rmtree(os.path.join(RUN, d), ignore_errors=True)
    except Exception as e: bad += 1; print('FAIL  %s: %s: %s' % (name[2:], type(e).__name__, e))
    sys.stdout.flush()
print('%d failed' % bad if bad else 'all passed')
sys.exit(bad != 0)
