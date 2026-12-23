#!/usr/bin/env bash
# What a release on GitHub gets (docs/launcher.md, "A release"): dist/WWE-RAW-2-PC-v<version>-Windows-x64.zip and the
# same with .sha256, the checksum the launchers ask for; the version is the one in port/CMakeLists.txt. Searched for game material and
# private paths, and for the game's code in any form: it must not be in it (a failed check leaves no zip). It is NOT published by this script.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; R="$ROOT/port/build/release"; NAME="WWE RAW 2"
VER="$(sed -n 's/^set(RAW2_VERSION "\([0-9.]*\)").*/\1/p' "$ROOT/port/CMakeLists.txt")"
bash "$(dirname "$0")/release.sh"
mkdir -p "$ROOT/dist"; ZIP="$ROOT/dist/WWE-RAW-2-PC-v$VER-Windows-x64.zip"
python - "$(cygpath -m "$R")" "$(cygpath -m "$ZIP")" "$NAME" "$(cygpath -m "$ROOT")" "$VER" <<'EOF'
import hashlib, io, os, re, struct, sys, zipfile
src, zp, top, root, ver = sys.argv[1:]
for old in (zp, zp + ".sha256"):
    if os.path.exists(old): os.remove(old)
want = {"WWE RAW 2.exe", "WWE RAW 2 Launcher.exe", "SDL3.dll", "SDL3 license.txt", "Licenses.txt", "Read Me.txt", "recomplauncher.json"}
bad = []
have = sorted(os.path.relpath(os.path.join(w, f), src).replace(os.sep, "/") for w, _, fs in os.walk(src) for f in fs)
data = {f: open(os.path.join(src, f), "rb").read() for f in have}
if {f for f in have if "/" not in f} != want: bad.append("files: %s" % sorted({f for f in have if "/" not in f} ^ want))
# 0. no code of the game: its program asks for raw2_game.dll and is too small to have it; the kit is what kit.py puts in
kit = r"build/(kit\.txt|game_dll\.c|game_link\.def|raw2_game_tls\.h|exe\.lib|k32\.lib|include/\w+\.h|llvm/LICENSE\.TXT|llvm/bin/(clang|lld-link)\.exe|llvm/lib/clang/\d+/include/\w+\.h" \
      r"|translate/(translate\.py|map\.zip|python311\.zip|python311\._pth|\w+\.txt|python\.exe|[\w-]+\.(dll|pyd)|capstone/\w+\.(py|txt)|capstone/lib/capstone\.dll|tools/[\w/]+\.(py|txt)|templates/runtime/recomp_types\.h))"
for f in have:
    if "/" in f and not re.fullmatch(kit, f): bad.append(f + ": not a file of the kit")
    if re.search(r"recomp_\w*\d{4}|recomp_dispatch|recomp_funcs|raw2_game\.(dll|txt)$|\.obj$|\.pdb$|\.map$|\.xbe$", f): bad.append(f + ": the game's code, or what comes from it")
g = data.get("WWE RAW 2.exe", b"")
if len(g) > 8 << 20 or b"raw2_game.dll\0" not in g: bad.append("WWE RAW 2.exe: %d bytes: is the game's code in it?" % len(g))
if len(have) > 200 or max(map(len, have)) > 115: bad.append("%d files: the updaters out there take 200" % len(have))
# the parts that are other people's programs as they are: the same files as here, so not searched below
official = {}
for f in have:
    m = re.fullmatch(r"build/llvm/bin/(.*)", f)
    if m: official[f] = os.path.join(os.environ.get("RAW2_LLVM", r"C:\Program Files\LLVM"), "bin", m.group(1))
    m = re.fullmatch(r"build/translate/([\w-]+\.(?:exe|dll|pyd))", f)
    if m:
        py = os.environ.get("RAW2_PYTHON311", os.path.expandvars(r"%LOCALAPPDATA%\Programs\Python\Python311"))
        official[f] = next((x for x in (os.path.join(py, m.group(1)), os.path.join(py, "DLLs", m.group(1))) if os.path.exists(x)), "")
for f, o in official.items():
    if not o or open(o, "rb").read() != data[f]: bad.append(f + ": not the official file")
files, data = data, {f: d for f, d in data.items() if f not in official and not f.startswith("build/translate/python311.zip")}
for f in [f for f in data if f.endswith(".zip")]:
    with zipfile.ZipFile(io.BytesIO(data[f])) as z:
        for n in z.namelist():
            data[f + "/" + n] = z.read(n)
            if not n.endswith(".json"): bad.append(f + " holds " + n)
# 1. private paths and names (as text and as UTF-16)
home = os.path.expanduser("~")
private = {home, home.replace("\\", "/"), root.replace("/", "\\"), root, "Claude Projects", "Xbox Games Ports", "\\Users\\", "/Users/", "claudecache", ":\\Users"}
for f, d in data.items():
    if f.endswith("license.txt"): continue
    low = d.lower()
    for s in private:
        for e in ("latin-1", "utf-16le"):
            b = s.lower().encode(e, "replace")
            i = low.find(b)
            if i >= 0:
                a = max(0, i - 60)
                bad.append("%s: private text %r: %r" % (f, s, d[a:i + 90])); break
# 1b. the updater: both programs are of this version (a launcher refuses the update otherwise), none is a test build,
#     and nothing is in it that an update must not bring
if not re.fullmatch(r"\d+\.\d+\.\d+", ver): bad.append("the version must be three numbers: " + ver)
for f in ("WWE RAW 2.exe", "WWE RAW 2 Launcher.exe"):
    i = data.get(f, b"").find(struct.pack("<II", 0xFEEF04BD, 0x10000))
    v = struct.unpack_from("<II", data[f], i + 8) if i >= 0 else (0, 0)
    if "%d.%d.%d" % (v[0] >> 16, v[0] & 0xFFFF, v[1] >> 16) != ver: bad.append("%s is not version %s: build first" % (f, ver))
for f, d in data.items():
    for e in ("latin-1", "utf-16le"):
        if "RAW2_UPDATE_SERVER".encode(e) in d: bad.append(f + ": a test build of the updater")
    if f.lower().endswith((".ini", ".log")) or f.lower() == "sent_reports.txt": bad.append(f + ": the player's own kind of file")
# 2. the port's own drawn icon, not the one made from a disc
ico = open(os.path.join(root, "port/icon/raw2.ico"), "rb").read()
for k in range(struct.unpack_from("<H", ico, 4)[0]):
    n, o = struct.unpack_from("<II", ico, 6 + 16 * k + 8)
    for f in ("WWE RAW 2.exe", "WWE RAW 2 Launcher.exe"):
        if ico[o:o + n] not in data.get(f, b""): bad.append(f + ": not the port's own icon")
# 3. pieces of the disc's files: 64 bytes from many places in each of them, looked for in everything we ship
game = os.path.join(root, "game_files")
tried = 0
blob = b"\0".join(data.values())
index = set()                                   # every 16-byte block at any offset would be large: use 8-aligned starts
view = memoryview(blob)
for i in range(0, len(blob) - 16, 4): index.add(hash(view[i:i + 16].tobytes()))
for d, _, fs in os.walk(game):
    for f in fs:
        p = os.path.join(d, f); size = os.path.getsize(p)
        step = max(4096, size // 400)
        with open(p, "rb") as h:
            for o in range(0, size - 80, step):
                h.seek(o); c = h.read(80)
                if len(set(c)) < 24: continue   # empty or plain data
                tried += 1
                for s in range(0, 4):           # one of four neighbouring offsets is aligned with the index
                    if hash(c[s:s + 16]) in index and c[s:s + 64] in blob:
                        bad.append("%s at %#x is in the package" % (os.path.relpath(p, game), o)); break
if not tried: bad.append("no game_files/ here to compare with")
print("looked for %d pieces of the disc's files" % tried)
if bad:
    print("\n".join("NOT ALLOWED: " + b for b in bad[:40])); sys.exit(1)
with zipfile.ZipFile(zp, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for f in have: z.write(os.path.join(src, f), top + "/" + f)
sha = hashlib.sha256(open(zp, "rb").read()).hexdigest()
with open(zp + ".sha256", "w", newline="\n") as h: h.write("%s  %s\n" % (sha, os.path.basename(zp)))
print("made %s (%d MB) and .sha256: %s\nnot published. For a release: tag v%s, these two files, and its text's first lines are what players read" % (zp, os.path.getsize(zp) >> 20, sha, ver))
EOF
