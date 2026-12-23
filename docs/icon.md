# The icon

| | Where | What |
|---|---|---|
| **The disc's** (installed game and launcher, shortcut, launcher window) | made on the player's PC | 40 to 256 px: the game's RAW 2 logo on the red ball, as the Xbox dashboard showed it. 16 to 32 px: the logo's W alone on the ball, because the plate is a smudge there. |
| **Ours** (both programs as shipped) | `port/icon/raw2.ico`, drawn by `make_icon.py` | red ball, steel bar, a 2. Nothing from the game. |

**The source picture** is `Title0.dds` in `TexOther.fpk`: 512 x 256, DXT3, transparent, the title screen's
own logo. It is four times the size of the dashboard's picture (`$$XTIMAGE`, 128 px, no transparency), whose layout we follow; the ball is
our drawing. `$$XSIMAGE` (64 px) shows three wrestlers and is not used. An `.fpk` is a 32-byte head (+12 folders, +16 files, +20 bytes of
data), then the list (32 bytes a folder, 28 a file: name 20, offset 4, size 4), then the data.

**At install** (`port/launcher/raw2_pics.c`): the program is copied as `<name>.new`, its icon group 1 replaced there, and it takes its place;
if that fails the drawn icon stays and the install goes on. A launcher started in a folder where a new version was unpacked over the old one does
it again for the game. The game's window loads resource 1 of its exe. `port/icon/*.rc` also give both programs version information and
their manifests (UTF-8 for `char` file names, so that any folder name works; the launcher is per-monitor DPI aware).

**Look at it:** `python port/icon/check_icon.py <exe>` lists the sizes and compares with ours; `--sheet <out.png>` draws all of them on dark and light.

Checked: nine sizes in the installed exes, looked at on dark and light. Not seen: Explorer, the taskbar and the desktop on a real screen
(Explorer keeps old icons in its cache for a while). The launcher's own exe keeps the drawn icon when the download is unpacked in the game
folder itself, because a running program cannot be rewritten; its window shows the disc's.
