# The game's code is built on the player's PC (since 0.1.1)

A download holds **no code of the game**, translated or not. `WWE RAW 2.exe` is the port's own program (4.4 MB). It loads `raw2_game.dll`, which
the launcher makes on the player's PC from the player's own `GameData\default.xbe`: translate to C, compile, link. After the way of Buffy TVS
(its `docs/install-build.md`), with differences below. In the developer's build (`port/build/wwe_raw2.exe`) the code is inside as before.

| File | What |
|---|---|
| `port/tools/gamedll/kit.py` | makes the exe without the game's code, and the folder `build` (the kit) |
| `port/tools/gamedll/translate.py` | default.xbe + `map.zip` -> C, with several processes |
| `port/tools/gamedll/game_dll.c`, `patch_header.py`, `split.c`, `include/` | the DLL's few own lines; the exe's thread-local registers for the DLL; the exe's side; small C headers |
| `port/src/raw2_gamecode.c` | loads the DLL, only when it was made for this very exe |
| `port/launcher/raw2_launcher_build.inc` | the launcher's step: progress, stop and go on, checks, messages |
| `port/release/recomplauncher.json` | RecompLauncher's Easy Setup: `--prepare`, `--play` |

## The kit (97 files, 206 MB; 60 MB zipped)

- `llvm/`: clang and lld-link as LLVM ships them, the compiler's own C headers that are really used, LLVM's licence.
- `translate/`: Python 3.11 as python.org ships it (no installer, no self-unpacking program: scanners like those less), capstone, the recompiler, and
  `map.zip`: where the functions begin and end, their names and how they take arguments. Addresses and names only. regen.sh's analysis makes it; the player
  does not have to wait for that (it is more than half of regen's time).
- `exe.lib`, `game_link.def`, `raw2_game_tls.h`: belong to exactly one exe. `kit.txt`: `for=` that exe's link time, which the DLL carries too.
- At most 200 files with names up to 119 letters: the updater of 0.1.0 takes no more. `kit.py` and `package.sh` stop above that.

## Things that are easy to get wrong

- **Never export C functions by their own name from the exe.** lld took `sin(float)` for `sin`, or tied the name to itself: the first use never ended. They
  are `raw2_c_sin` there and get their names back in the import library; `kit.py` compares every export's address with the link map.
- The DLL's C functions are the exe's own, so the numbers are the same as in the developer's build.
- The translated C must be byte for byte regen.sh's: `diff -rq` the work folder's `gen` (stop the build with `RAW2_BUILD_STOP_AFTER=1`) with `port/src/recomp/gen`.
- A release's crash report is read with `port/symbols/<id>.txt.gz`: `release.sh` writes it. Keep that folder. Only the id's first 8 digits count: the icon
  that is put in at the install changes the rest.

## Checked (17 Dec 2026, hidden, this PC only; compilers on 4 threads at idle priority)

- From the zip, the USA image, through the launcher's buttons: wrong file named; stopped while copying, reopened, CONTINUE; stopped while building, reopened: went on by itself.
  `--prepare` / `--play` as RecompLauncher calls them; again without the image: "Already built".
- Translating 31 s (4 processes), compiling about 70 to 100 s. The whole install 2 to 3 minutes; more when the PC is busy. Code identical to regen.sh's, from both discs.
- A 0.1.0 install (its own zip and updater) updated itself to this zip, then built the game: 1 min 45 s; save, settings, receipts kept.
- Repair: a changed byte in `raw2_game.dll` and a missing disc file were both put right.
- The same tag match: 3.5 to 3.8 ms of work a frame in the ring, the build with the code inside 4.8 to 5.5 (one or two runs each). The reason: that one asks for the
  thread's registers anew at every use (seven times the code).

**Not checked:** a PC without these tools installed, Windows 10, a virus scanner other than Defender, a PC with little memory, RecompLauncher itself, the American disc beyond one match.

## The two discs

The European and the American disc hold the same files, byte for byte (219 of them), but for `default.xbe`, which differs only in its header (region, signature,
dates, build path): **code and data are the same**. So one port plays both, saves included. `raw2_xbe_is_ours` (`raw2_disc.c`) compares only what the code is made of: everything after
the first 0x1000 bytes, the section table and the header fields the loader reads; the region comes from the certificate. A raw whole-disc dump
of an American disc had a header neither image here has (GitHub issue 1, 17 Dec 2026): checked with a 7.8 GB stand-in (the game at 0x18300000,
another signature, date and version): installed, built, the game started ("American"). Japanese: not known, never seen.
The player's raw dump was still refused by 0.1.3, as one byte of its code differs too (found 27 Dec 2026): file offset 0x13F32C, in `XapiInitProcess`'s
check for a real disc, is 7D (`jge`) on the pressed disc and EB (`jmp`) in an image made by an xiso tool such as extract-xiso. Both images here are of
the second kind: their `.text` does not match the SHA-1 in the program's own section table, and does with 7D. Both are accepted now; `translate.py`
translates from a copy with EB, so the code is the same for all. An image opened to all regions by a tool is named by its version (1 American, 2 European). Since 0.1.4 a refused RAW 2 disc says what differs, on the
screen and in `Logs\install.txt` when the folder is there (`raw2_xbe_why`: sizes, header fields, section names; nothing of the game).

## Saves from a console

The game signs its saves with the console's key, which this port does not have (Microsoft's, not on the disc). `raw2_save_sign.c` lets the
load's check pass when the signature is another machine's, and logs it once. Checked: a save with another signature showed the game's
"failed" message before, and loads now. A save made here is signed with another key, so it does not go back to an Xbox or xemu.
