"""Reports and suggestions against a private server on this PC; never the live one.

    python port/tools/ports_test.py <raw2_ports_test.exe> <base address, http://127.0.0.1:...> <the server's data folder>

Makes a folder with made-up logs (names, pictures and a dump in it), sends, and looks at what the server got.
The server allows five reports in ten minutes: start it fresh. docs/ports.md says how."""
import getpass, glob, io, os, shutil, socket, subprocess, sys, tempfile, threading, zipfile
from http.server import BaseHTTPRequestHandler, HTTPServer

exe, base, data = os.path.abspath(sys.argv[1]), sys.argv[2], sys.argv[3]
assert base.startswith("http://127.0.0.1:")
F = tempfile.mkdtemp(prefix="raw2ports")
USER, bad = os.environ.get("USERNAME") or getpass.getuser(), 0
PNG = b"\x89PNG\r\n\x1a\n" + b"x" * 300


def run(*a, to=base, env=None):
    e = {k: v for k, v in os.environ.items() if not k.startswith("RAW2_")}
    if to: e["RAW2_PORTS_BASE"] = to
    e.update(env or {"RAW2_NO_WINDOW": "1"})
    o = subprocess.run([exe, F, *a], capture_output=True, env=e, timeout=60).stdout.decode("utf-8", "replace").splitlines()
    k = ("ok", "status", "code", "error", "id", "seen", "lost")
    return dict(zip(k, o[-1][1:].split("|"))), o[:-1]


def check(what, good, show=""):
    global bad
    bad += not good
    print("ok  " if good else "BAD ", what, "" if good else show)


def put(name, d):
    p = os.path.join(F, name); os.makedirs(os.path.dirname(p), exist_ok=True)
    open(p, "wb").write(d if isinstance(d, bytes) else d.encode())
    return p


put(r"Logs\crashes\crash_20261216-140755.txt", "[CRASH] access violation (0xC0000005) at sub_0009BE90+0x15\nVersion: 0.1.0\nFile: C:\\Users\\%s\\x\n" % USER)
put(r"Logs\crashes\crash_20261216-140755.dmp", b"MDMP" + b"game memory" * 50)
put(r"Logs\crashes\crash_20261216-140755.png", PNG)
put(r"Logs\now\picture.png", PNG)
put(r"Logs\now\state.txt", "menu: MAIN MENU\n")
put(r"Logs\session_20261216-140000.txt", "start C:\\Users\\%s\\Games\n" % USER + "a line of the log\n" * 400000)
put(r"Logs\problems.txt", "==== a ====\n[1 f1] [save] PROBLEM: loading failed  | menu: MAIN MENU\n[2 f2] [hitch] PROBLEM: a frame took 90 ms\n")
put("raw2_settings.ini", "[display]\naa=4\n")
shot = put("my shot.png", PNG)

a, _ = run("send", "The game crashed", 'It closed. "Quotes", a \\ and a line\nbreak.', "a Discord name", shot)
check("a report with logs, contact and a picture", a["ok"] == "1" and a["id"] and a["lost"] == "0", a)
if a["ok"] != "1": sys.exit("stop: no private server of ours at " + base)
first = a["id"]
got = [p for p in glob.glob(os.path.join(data, "**", "*"), recursive=True) if first in p and os.path.isfile(p)]
zips = [p for p in got if p.endswith(".zip")]
check("the server kept it", bool(got), got)
if zips:
    z = zipfile.ZipFile(zips[0]); names = z.namelist()
    check("logs are whole", z.testzip() is None and any("session_" in n for n in names) and any("crash_" in n for n in names), names)
    check("no pictures of the game, no memory dump", not [n for n in names if n.endswith((".png", ".dmp"))], names)
    check("the player's Windows name is not in it", not [n for n in names if USER.lower().encode() in z.read(n).lower()])
else: check("the zip was found", False, got)
check("the zip made for sending is gone again", not glob.glob(os.path.join(F, "Logs", "reports", "sending*")))
js = "".join(open(p, encoding="utf-8").read() for p in got if p.endswith(".json"))
check("the texts arrived as written", '\\"Quotes\\", a \\\\ and a line\\nbreak.' in js and "a Discord name" in js, js[:800])
a, _ = run("send", "The game crashed", "Again the same.")
check("the same crash is counted with the first", a["ok"] == "1" and a["seen"] == "1", a)
a, _ = run("idea", "More arenas", "Please add one.")
check("a suggestion", a["ok"] == "1", a)
idea = a["id"]
a, l = run("list")
check("the list: three receipts, newest first", len(l) == 3 and l[0].startswith(idea + "|S|received|More arenas") and "We have it." in l[2], l)

sys.path.insert(0, os.environ.get("RAW2_PORTS_SERVER", ""))         # the owner's side, as reports.py does it
cli = [sys.executable, os.path.join(os.environ["RAW2_PORTS_SERVER"], "reports.py"), "--data", data, "--port", "wwe-raw2", "mark"]
m = subprocess.run(cli + [first, "--needs-info", 'Which "map"?'], capture_output=True, text=True)
a, l = run("list")
check("the owner's question is shown", any(first in x and 'We need more information: Which "map"?' in x for x in l), (l, m.stdout, m.stderr))
a, _ = run("reply", first, "The one with the cage.", shot)
check("an answer with a picture", a["ok"] == "1", a)
check("... is seen as sent", any(first in x and "Your answer was sent." in x for x in run("list")[1]))
subprocess.run(cli + [first, "--fixed", "The cage is back", "--version", "0.2.0"], capture_output=True)
check("fixed", any("Fixed in 0.2.0: The cage is back" in x for x in run("list")[1]), run("list")[1])
a, _ = run("reply", first, "Too late")
check("an answer nobody asked for is refused in words", a["ok"] == "0" and a["error"], a)
a, _ = run("idea", "Link", "See https://example.com/x")
check("a web address is refused in words", a["code"] == "bad_report" and a["error"], a)
a, _ = run("send-nologs", "Picture", "x", "", put("big.png", PNG + b"0" * (5 << 20)))
check("a picture over 5 MB stays here", a["status"] == "0" and "5 MB" in a["error"], a)
a, _ = run("send-nologs", "Picture", "x", "", put("no.png", "text"))
check("a file that is no picture stays here", a["status"] == "0" and a["code"] == "bad_picture", a)
check("no title, nothing sent", run("idea", " ", "x")[0]["code"] == "bad_report")
run("send-nologs", "Other", "four"); run("send-nologs", "Other", "five")
a, _ = run("send-nologs", "Other", "six")
check("the server's limit is told in words", a["status"] == "429" and a["error"], a)

s = socket.socket(); s.bind(("127.0.0.1", 0)); dead = s.getsockname()[1]; s.close()
a, _ = run("idea", "x", "y", to="http://127.0.0.1:%d/svr" % dead)
check("no server: offline, in words", a["code"] == "offline" and "internet" in a["error"], a)
for say, status, body in (("a proxy's page", 502, b"<html>no</html>"), ("a page instead of an answer", 200, b"<html>hi</html>"),
                          ("broken JSON", 200, b'{"ok": tr'), ("413 page", 413, b"<html>"), ("a redirect", 302, b""), ("very deep JSON", 200, b'{"a": ' + b"[" * 100000)):
    class H(BaseHTTPRequestHandler):
        def do_POST(self):
            self.rfile.read(int(self.headers["Content-Length"])); self.send_response(status)
            if status == 302: self.send_header("Location", "http://127.0.0.1:%d/" % dead)
            self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
        def log_message(self, *a): pass
    w = HTTPServer(("127.0.0.1", 0), H); threading.Thread(target=w.serve_forever, daemon=True).start()
    a, _ = run("idea", "x", "y", to="http://127.0.0.1:%d/svr" % w.server_port)
    check(say + ": refused in words", a["ok"] == "0" and a["error"], a); w.shutdown()
for t in ("https://sho-ti.me/svr", "http://127.0.0.1.example.com/svr", "http://localhost:1/svr"):
    a, _ = run("idea", "x", "y", to=t); check("a test address elsewhere is not used: " + t, a["code"] == "test", a)
check("a hidden run without a test address sends nothing", run("idea", "x", "y", to=None)[0]["code"] == "test")
check("forget one", run("forget", idea)[0]["ok"] == "1" and not any(idea in x for x in run("list")[1]))
shutil.rmtree(F)
print("all good" if not bad else "%d BAD" % bad)
sys.exit(bool(bad))
