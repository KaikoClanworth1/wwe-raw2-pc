"""The launcher's pages Report a Problem, Suggest an Idea and My Reports against a private server on this PC. Never the live one:
the launcher is hidden, and then raw2_ports.c sends only to http://127.0.0.1.

  bash port/tools/build.sh raw2_launcher_test
  (a Python with aiohttp)  RAW2_PORTS_SERVER=<the port/server folder of the SvR 2011 project> python port/tools/ports_page_test.py [part of a test's name ...]

The server is started here, on a free port and with a data folder of its own, for every test (it allows five reports in ten minutes).
The made-up installs and the pictures are in port/runs/ports/.
"""
import glob, io, json, os, shutil, socket, subprocess, sys, threading, time, urllib.request, zipfile
import re
VER = re.search(r'RAW2_VERSION "([\d.]+)"', open(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'CMakeLists.txt'), encoding='utf-8').read()).group(1)
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
RUN, EXE = os.path.join(ROOT, 'port', 'runs', 'ports'), os.path.join(ROOT, 'port', 'build', 'raw2_launcher_test.exe')
SRV, G, L = os.environ['RAW2_PORTS_SERVER'], 'WWE RAW 2.exe', 'WWE RAW 2 Launcher.exe'
sys.dont_write_bytecode = True
sys.path.insert(0, SRV)
PNG = b'\x89PNG\r\n\x1a\n' + b'x' * 300
server = base = None


def free_port():
    s = socket.socket(); s.bind(('127.0.0.1', 0)); p = s.getsockname()[1]; s.close(); return p


def start():
    global server, base, DATA
    import ports
    DATA = os.path.join(RUN, 'data%d' % int(time.time() * 1000)); os.makedirs(DATA)
    ports.PortList(DATA, lambda *a, **k: None).add({'id': 'wwe-raw2', 'name': 'WWE RAW 2 test', 'kind': 'port'}, 'test')
    p = free_port(); base = 'http://127.0.0.1:%d/svr' % p
    server = subprocess.Popen([sys.executable, '-B', os.path.join(SRV, 'server.py'), '--port', str(p), '--base', '/svr', '--data', DATA], cwd=DATA,
                              stdout=open(os.path.join(RUN, 'server.txt'), 'ab'), stderr=subprocess.STDOUT, creationflags=0x08000000)
    for i in range(300):
        try: socket.create_connection(('127.0.0.1', p), 0.5).close(); return
        except OSError: time.sleep(0.1)
    raise SystemExit('the private server does not start: port/runs/ports/server.txt')


def stop():
    server.kill(); server.wait()
    shutil.rmtree(DATA, ignore_errors=True)


def mark(rid, *a):
    r = subprocess.run([sys.executable, '-B', os.path.join(SRV, 'reports.py'), '--data', DATA, '--port', 'wwe-raw2', 'mark', rid, *a], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr


def put(d, n, b):
    p = os.path.join(d, n); os.makedirs(os.path.dirname(p), exist_ok=True); open(p, 'wb').write(b); return p


def install(name):
    d = os.path.join(RUN, name); shutil.rmtree(d, ignore_errors=True)
    put(d, 'GameData/default.xbe', b'x'); put(d, 'XboxData/UDATA/save.dat', b'a season of work'); put(d, 'raw2_settings.ini', b'[display]\r\naa=4\r\n')
    shutil.copyfile(EXE, os.path.join(d, G)); shutil.copyfile(EXE, os.path.join(d, L))
    put(d, 'Logs/session_20261216-140000.txt', b'a line of the log\n' * 200); put(d, 'Logs/problems.txt', b'==== a ====\n[1 f1] [save] PROBLEM: loading failed\n')
    return d


def steps(d, text, to=None, args=()):
    s = os.path.join(RUN, 'steps%d.txt' % os.getpid())
    open(s, 'w', encoding='utf-8').write(text.replace(';;', '\n'))
    e = {k: v for k, v in os.environ.items() if not k.startswith('RAW2_')}
    e.update(RAW2_NO_WINDOW='1', RECOMPLAUNCHER='1', RAW2_PORTS_BASE=to or base)          # (RECOMPLAUNCHER: no look for updates)
    p = subprocess.run([os.path.join(d, L), '--steps', s, *args], env=e, capture_output=True, timeout=240, creationflags=0x08000000)
    out = p.stdout.decode('utf-8', 'replace')
    if 'FAIL' in out or p.returncode: raise AssertionError('exit %d\n%s' % (p.returncode, out))
    for i, secret, *_ in receipts(d): assert secret not in out, 'a secret was printed'
    return out


def receipts(d):
    p = os.path.join(d, 'sent_reports.txt')
    return [l.split('\t') for l in open(p, encoding='utf-8').read().splitlines()] if os.path.exists(p) else []


def kept(rid):
    """what the server has of a report"""
    f = [p for p in glob.glob(os.path.join(DATA, '**', rid, '**', '*'), recursive=True) if os.path.isfile(p)]
    return json.load(open([p for p in f if p.endswith('report.json')][0], encoding='utf-8')), f


def three(name, text, d, to=None):
    """pictures at three sizes, after the same steps"""
    for s in (100, 150, 250): steps(d, text + ';;capture ' + os.path.join(RUN, '%s_%d.png' % (name, s)), to, ('--scale', str(s)))


REPORT = 'click report;;click cat1;;click often1;;type what The ropes flicker \u2014 "badly".|Then it stops.;;type before I opened Options.;;type contact someone on Discord'


def t_report():
    d = install('Games \u0141 \u65e5\u672c\u00e9')
    p = put(RUN, 'my holiday at home.png', PNG); q = put(RUN, 'second.jpg', b'\xff\xd8\xff' + b'y' * 500)
    three('report', REPORT + ';;picture %s;;picture %s' % (p, q), d)
    assert not receipts(d) and not glob.glob(os.path.join(DATA, '**', 'report.json'), recursive=True), 'something was sent without SEND'
    steps(d, 'click report;;expect button send off;;click cat1;;click send;;expect text Write what happened first;;expect page report')
    o = steps(d, REPORT + ';;picture %s;;picture %s;;click send;;expect button send off;;expect button back off;;capture %s;;waitnet;;expect page note;;expect note Your report was sent;;'
              'expect note My Reports;;capture %s;;click back;;expect page main;;click report;;expect what empty;;expect before empty;;expect contact someone on Discord;;expect button pic0 off'
              % (p, q, os.path.join(RUN, 'sending.png'), os.path.join(RUN, 'sent.png')))
    r, f = kept(receipts(d)[0][0])
    assert r['problem'] == 'Picture' and r['happens'] == 'Sometimes' and r['what'] == 'The ropes flicker \u2014 "badly".\nThen it stops.' and r['before'] == 'I opened Options.', r
    assert r['contact'] == 'someone on Discord' and r['version'] == VER and r['app'] == 'launcher', r
    assert not [x for x in f if 'holiday' in x] and 'holiday' not in json.dumps(r)
    z = [x for x in f if x.endswith('.zip')]; assert z, f
    n = zipfile.ZipFile(z[0]).namelist()
    assert any('session_' in x for x in n) and not [x for x in n if 'sent_reports' in x or 'save.dat' in x or 'XboxData' in x], n
    assert receipts(d)[0][1] not in open(os.path.join(d, 'Logs', 'install.txt'), encoding='utf-8').read()
    steps(d, REPORT + ';;click opt_logs;;capture %s;;click send;;waitnet;;expect note Your report was sent' % os.path.join(RUN, 'nologs.png'))
    r, f = kept(receipts(d)[1][0]); assert not [x for x in f if x.endswith('.zip')], f


def t_same():
    """a problem that others reported already"""
    d = install('same')
    for i in range(3): steps(d, 'click report;;click cat5;;type what again;;click send;;waitnet;;expect note Your report was sent' + (';;expect note One other report' if i == 1 else ';;expect note 2 other reports' if i == 2 else ''))


def t_idea():
    d = install('idea')
    p = put(RUN, 'second.jpg', b'\xff\xd8\xff' + b'y' * 500)
    three('idea', 'click idea;;type title More arenas;;type idea Let us choose the arena for every match.|Also the old ones.;;picture %s' % p, d)
    steps(d, 'click idea;;click send;;expect text a title first;;type title More arenas;;click send;;expect text Describe your idea;;type idea Let us choose.;;picture %s;;click send;;waitnet;;'
             'expect note Your idea was sent;;click reports;;expect page list;;waitnet;;expect button row0 on' % p)
    r, f = kept(receipts(d)[0][0]); assert r['kind'] == 'suggestion' and r['problem'] == 'More arenas' and not [x for x in f if x.endswith('.zip')], r


def t_answers():
    d = install('answers')
    three('empty', 'click reports;;expect page list;;expect button row0 off', d)
    for w in ('first', 'second'): steps(d, 'click report;;click cat%d;;type what %s;;click send;;waitnet;;expect note was sent' % (w == 'second', w))
    steps(d, 'click idea;;type title An idea with a very long title that goes on and on until it does not fit into the row of the list any more, and then some;;type idea x y;;click send;;waitnet;;expect note was sent')
    one, two, idea = [r[0] for r in receipts(d)]
    long = 'Which arena was it? ' + 'This is a long question with many words in it. ' * 18 + 'The end.'
    mark(one, '--needs-info', long); mark(two, '--fixed', 'The second one is <b>right</b> & good now.', '--version', '0.2.0')
    three('list', 'click reports;;waitnet;;expect button row2 on', d)
    three('asks', 'click reports;;waitnet;;click row2;;expect page one;;expect view Which arena;;expect view The end.;;type answer The one with the cage.', d)
    three('fixed', 'click reports;;waitnet;;click row1;;expect view Fixed in 0.2.0: The second one is <b>right</b> & good now.;;expect button reply off', d)
    p = put(RUN, 'second.jpg', b'\xff\xd8\xff' + b'y' * 500)
    steps(d, 'click reports;;waitnet;;click row2;;click reply;;expect text Write your answer;;type answer The one with the cage.;;picture %s;;click back;;click row1;;click back;;click row2;;expect answer empty;;'
             'type answer The one with the cage.;;picture %s;;click reply;;waitnet;;expect page note;;expect note Your answer was sent;;click back;;expect page list;;waitnet;;click row2;;expect view Your answer was sent.' % (p, p))
    assert any('cage' in open(x, encoding='utf-8', errors='replace').read() for x in kept(one)[1])
    steps(d, 'click reports;;waitnet;;click row2;;click forget;;expect page one;;capture %s;;click back;;click row2;;click forget;;click forget;;expect page list;;expect button row1 on;;expect button row2 off' % os.path.join(RUN, 'sure.png'))
    assert [r[0] for r in receipts(d)] == [two, idea]


def t_many():
    d = install('many')
    open(os.path.join(d, 'sent_reports.txt'), 'w', encoding='utf-8').write(''.join('R%03d\tsecret%03d\t%s\tNumber %d\n' % (i, i, 'RS'[i % 2], i) for i in range(1, 121)))
    steps(d, 'click reports;;waitnet;;expect button newer off;;click older;;click older;;expect button newer on;;capture %s;;click row0;;expect view deleted;;click back;;expect button newer on;;' % os.path.join(RUN, 'many.png')
          + 'click older;;' * 14 + 'expect button older off;;expect button row0 on')


def t_refused():
    d = install('refused')
    w = REPORT.replace('badly', 'see https://example.com/x')
    steps(d, w + ';;click send;;waitnet;;expect page note;;expect note was not sent;;show;;capture %s;;expect button again on;;click save;;expect text Nothing was sent;;click back;;expect page report;;expect what example.com;;expect before Options;;expect button send on'
          % os.path.join(RUN, 'refused.png'))
    assert not receipts(d)
    z = glob.glob(os.path.join(d, 'Logs', 'reports', '*.zip')); assert len(z) == 1
    t = b''.join(zipfile.ZipFile(z[0]).read(n) for n in zipfile.ZipFile(z[0]).namelist()).decode('utf-8', 'replace')
    assert 'Just before: I opened Options.' in t and 'How often: Sometimes' in t and 'Contact: someone on Discord' in t
    for i in range(5): steps(d, 'click report;;click cat7;;click opt_logs;;type what number %d;;click send;;waitnet;;expect note was sent' % i)
    steps(d, 'click report;;click cat7;;type what one more;;click send;;waitnet;;expect note was not sent;;show;;capture %s' % os.path.join(RUN, 'too_many.png'))
    steps(d, 'click report;;click cat1;;fill what 4000;;fill before 4000;;fill contact 200;;capture %s' % os.path.join(RUN, 'full.png'))


def t_offline():
    d = install('offline'); dead = 'http://127.0.0.1:%d/svr' % free_port()
    three('offline', REPORT + ';;click send;;waitnet;;expect note could not be reached', d, dead)
    put(d, 'sent_reports.txt', b'R1\tS3CRET\tR\tPicture\n')
    steps(d, 'click reports;;expect button row0 on;;waitnet;;expect text could not be reached;;capture %s;;click row0;;expect view Sent.' % os.path.join(RUN, 'list_offline.png'), dead)
    # it comes back: TRY AGAIN sends what is still there
    hits = []

    class H(BaseHTTPRequestHandler):
        def do_POST(self):
            hits.append(self.rfile.read(int(self.headers['Content-Length'])))
            if len(hits) == 3: time.sleep(3)
            b = [b'{"ok": false, "code": "x", "error": "%s"}' % (b'The server says a lot <i>of</i> words. ' * 10)[:380], b'{"ok": true, "id": "R77", "secret": "S77"}', b'{"ok": true, "id": "R78"}'][min(len(hits), 3) - 1]
            self.send_response(400 if len(hits) == 1 else 200); self.send_header('Content-Length', str(len(b))); self.end_headers(); self.wfile.write(b)

        def log_message(self, *a): pass
    s = ThreadingHTTPServer(('127.0.0.1', 0), H); threading.Thread(target=s.serve_forever, daemon=True).start()
    to = 'http://127.0.0.1:%d/svr' % s.server_port
    steps(d, REPORT + ';;click send;;waitnet;;expect note words.;;sleep 500;;capture %s;;click again;;waitnet;;expect note Your report was sent' % os.path.join(RUN, 'long_error.png'), to)
    assert len(hits) == 2 and hits[0].count(b'Then it stops') == hits[1].count(b'Then it stops') > 0, len(hits)         # no try of its own, and the same words
    steps(d, REPORT + ';;click opt_logs;;click send;;close;;expect text still being sent;;expect button send off;;waitnet;;expect note could not write down its receipt;;capture %s' % os.path.join(RUN, 'lost.png'), to)
    s.shutdown()


def t_pictures():
    d = install('pictures')
    f = [put(RUN, 'p/picture number %d.png' % i, PNG) for i in range(7)]
    big = put(RUN, 'p/big.png', PNG + bytes(5 << 20)); txt = put(RUN, 'p/a.txt', b'x'); fake = put(RUN, 'p/fake.png', b'no picture at all')
    steps(d, 'click report;;picture %s;;expect text larger than 5 MB;;picture %s;;expect text must be PNG;;picture %s;;expect text could not be read;;' % (big, txt, f[0] + 'x.png')
          + ';;'.join('picture ' + x for x in f[:5]) + ';;expect button addpic off;;picture %s;;expect text Five pictures;;click pic1;;expect button pic1 on;;expect button addpic on;;click cat0;;type what x;;capture %s' % (f[5], os.path.join(RUN, 'five.png')))
    steps(d, 'click report;;click cat0;;click opt_logs;;type what x;;picture %s;;click send;;waitnet;;expect note was not sent;;expect note PNG, JPEG or WebP' % fake)
    steps(d, 'click report;;key TAB;;key TAB;;key SPACE;;capture %s;;key ESC;;expect page main' % os.path.join(RUN, 'keys.png'))


only, bad = sys.argv[1:], 0
os.makedirs(RUN, exist_ok=True)
for name, f in [(n, f) for n, f in list(globals().items()) if n.startswith('t_')]:
    if only and not any(o in name for o in only): continue
    t = time.time(); start()
    try:
        f(); print('ok    %-10s %.1f s' % (name[2:], time.time() - t))
        for x in os.listdir(RUN):
            if os.path.isdir(os.path.join(RUN, x)) and not x.startswith('data'): shutil.rmtree(os.path.join(RUN, x), ignore_errors=True)
    except Exception as e: bad += 1; print('FAIL  %s: %s: %s' % (name[2:], type(e).__name__, e))
    finally: stop()
    sys.stdout.flush()
print('%d failed' % bad if bad else 'all passed')
sys.exit(bad != 0)
