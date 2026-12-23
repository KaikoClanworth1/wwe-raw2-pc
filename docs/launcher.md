# The launcher

`WWE RAW 2 Launcher.exe` (330 KB, Win32, C, static runtime, no framework). One window, four pages:

- **Install:** the disc image (button or drop), the folder, "create a desktop shortcut", "smaller movies" (only when the movies area's
  `raw2_movieconv.c` is in the build), INSTALL. Then the progress page with the file, the size, the time left and CANCEL.
- **Installed:** PLAY, Create desktop shortcut, Open log folder, Report a problem, Repair; "Check for updates", and UPDATE when there is one. The game's options are in the game.
- **Report a Problem, Suggest an Idea, My Reports:** sent to the owner's page, see "Reports" below. These pages have a short bar in place of the logo.

| File | What |
|---|---|
| `port/src/raw2_disc.c/.h` | the disc image: which game, its files, copy, check, repair. The game uses it too (`--install`) |
| `port/src/raw2_files.inc` | name, size and checksum of the disc's 219 files (`port/tools/make_files.sh` makes it) |
| `port/launcher/raw2_launcher.c`, `_draw.inc`, `_test.inc` | the window's work, its look, its tests |
| `port/launcher/raw2_launcher_update.inc`, `raw2_unzip.c/.h` | updates: look, download, put in place; the zip reader |
| `port/launcher/raw2_launcher_ports.inc` | the report pages; `port/src/raw2_ports.c` does the sending (docs/ports.md) |
| `port/tools/ports_page_test.py` | their tests, against a private server on this PC |
| `port/tools/update_test.py` | the updater's tests, against a server on this PC |
| `port/launcher/raw2_pics.c/.h` | logo, resampling, icon, PNG (docs/icon.md) |
| `port/tools/release.sh`, `deploy.sh`, `package.sh` | the files a player gets; into `Game/`; the zip |

## How it behaves

- The image is opened for reading only. It must be the European or the American disc (the code in `default.xbe`; a whole-disc dump or an xiso). **Every file is compared with its checksum while it is
  copied**, so a damaged image is named as such, with the file.
- A file is written as `.part` and renamed when whole; `default.xbe` is last. So a stopped install goes on where it was ("CONTINUE"; "Remove
  what was copied" deletes the disc's files and nothing else). Closing the window while it copies stops it the same way.
- Folder: `C:\Games\WWE RAW 2`, or the fixed drive with the most room when C: has less than 5 GB. A folder with other things in it gets `WWE RAW 2`
  inside. Windows' folders and Program Files are refused, too long names as well.
- An existing install: the button says UPDATE; only missing data and the program files are copied, no image is needed, saves (`XboxData`),
  settings and logs are not touched. A newer download whose launcher knows the old install offers that by itself.
- Repair reads all files (4 s from an SSD) and copies wrong or missing ones from the image it remembers (`raw2_launcher.ini`), else it asks for it.
  A movie is also in order when only its converted form is there (`Movie\x.<any other ending>`): the movies area's files must keep the name.
- The game started without data opens the launcher beside it. PLAY watches the first 4 seconds: a game that ends at once gets a sentence.
- What it did is in `Logs\install.txt` in the game's folder.

## Updates

Only the launcher uses the network; the game never does. **When it opens**, a thread asks GitHub for the list of releases of `KaikoClanworth1/wwe-raw2-pc`
(`UPD_REPO` in `raw2_launcher_update.inc`, fixed in the build). The window and PLAY do not wait for it. No connection, no release, or a private repository
(GitHub answers 404): nothing is shown. "Check for updates" asks at once and says what came out. The tick "Look for updates when this opens" is
`check_updates=0/1` in `raw2_launcher.ini`; `prereleases=1` there also takes pre-releases. Nothing is downloaded before the player presses UPDATE.

- **Which release:** the highest number (0.10.0 comes after 0.9.0), no draft, no pre-release, tag `vX.Y.Z`, with our zip in it.
- **Sent:** plain GETs with the User-Agent `WWE-RAW-2-Launcher`; no version, name, cookie or number of the PC. GitHub sees the internet address, as any site does.
- **Only HTTPS, only** `github.com`, `api.github.com` and `*.githubusercontent.com`, also after a redirect; the address is made from the repository and the
  version, never taken from the answer. Uses Windows' own WinHTTP and its proxy settings.
- **Before anything is replaced:** the size and SHA-256 are right; every name in the zip is a plain program file (nothing in `GameData`, `XboxData`, `Logs`, no
  `.ini` or `.log`, no `..`, drive or device name), else the whole zip is refused; both programs say they are that version; the new launcher starts on this PC; there is room; the game does not run.
- **In place:** everything happens in `raw2_update\` in the game's folder. Each old file moves to `old\`, the new one takes its place, the launcher last (a running
  program can be renamed). If one fails, all old ones go back. After a crash or power cut the next start does that, from `names.txt`. Then the new
  launcher starts, says so, and removes the folder.
- A copy made by RecompLauncher (`RECOMPLAUNCHER` was set at `--install`: `owner=` in the ini) is left to that program.
- An older download's launcher opens the newer one in the game's folder instead of offering to put the old version back.
- What it did is in `Logs\install.txt`, so it is in the reports.

**What the checksum is worth.** It shows that the download is complete and is the file that the release names: it catches a broken or changed download on the
way and a wrong upload. It does **not** show who made it: the zip and its checksum come from the same GitHub account, so whoever can publish
there can publish both. The programs are not signed, so nothing else would notice. What protects players from that is the owner's GitHub account (two-factor sign-in),
and HTTPS for the way. Real protection would be a signature made with a key that is not on GitHub.

### A release

The version is written once, `RAW2_VERSION` in `port/CMakeLists.txt` (three numbers, only ever up); the launcher, the log, the reports and the zip take it from
there. Change it, build, `bash port/tools/package.sh`: `dist/WWE-RAW-2-PC-v<version>-Windows-x64.zip` and the same name with `.sha256`. On GitHub: tag
`v<version>`, title `WWE RAW 2 PC Port v<version>`, both files unchanged. The launcher shows the first two lines or so of the release's text (headings left out):
begin with short points. Never replace the files of a release: make a new version. A new file to ship goes into `release.sh`, `package.sh` and `k_program`.

## Reports

- **Report a Problem:** a subject (needed), what happened (needed), what was done just before, how often, contact, up to five pictures (chosen or dropped; 5 MB each),
  "Send the logs" (ticked). SEND sends; SAVE AS A FILE makes the zip that the player sends by hand, as before (with the same words, without the chosen pictures).
- **Suggest an Idea:** title, text, contact, pictures; never logs.
- **My Reports:** the receipts of `sent_reports.txt` (the newest 100), asked for once when the page is opened. A row opens the whole text; a question there gets an answer box
  with up to three pictures; "Remove from list" asks once more, and only takes it off this list.
- The page says above SEND what goes. Nothing goes before it is pressed, and nothing is tried again by itself. While it sends, the window stays alive and the form is locked; closing the window then
  needs two tries, as the receipt would be lost.
- If it fails, the server's sentence is shown whole on a page of its own, with TRY AGAIN; everything the player wrote stays until it has arrived. Sent, but no receipt: that is said too.
- The receipt's secret is never drawn, printed or logged; `Logs\install.txt` only gets "report sent" or the reason's code. An update refuses a zip with a `sent_reports.txt`; Repair and "Remove what was
  copied" do not touch it.

## Without a window

`--install <iso> --to <folder> [--movies] [--shortcut]` (exit 0 done, 2 no disc image, 3 another game or release, 4 cannot write, 5 no room, 7 damaged,
8 the game runs, 10 no game program beside it), `--check <folder>`, `--capture <page> <png> [--scale 150]`, `--steps <file>`: see the top of
`raw2_launcher.c` and `raw2_launcher_test.inc`. Nothing is shown with these, nor with `RAW2_NO_WINDOW=1`; a test's shortcut goes to `RAW2_LAUNCHER_DESKTOP`.

## Checked (16 Dec 2026, hidden runs, this PC only)

- Full install from the owner's image into `Games Ł 日本é` and, from the unpacked zip, into an empty folder; every file right by checksum. The installed game
  started from there hidden and reached the main menu (before, the game could not start from a folder with such letters: fixed by the UTF-8 code page).
- Stopped at 30 % and gone on; a text file, an image cut short, another game's title, a changed `default.xbe`, one wrong byte in the middle of the image:
  each its sentence. No room: with a pretended full drive (`RAW2_LAUNCHER_ROOM`). Windows and Program Files refused.
- Existing install: missing file back, settings and saves untouched, a newer download offered as an update. Repair: a changed byte and a missing file found.
- PLAY (hidden), a game that ends at once, the shortcut (into a test folder), keyboard, log folder and report (Explorer's command only printed; the
  report then still with the logs area's file of 16 Dec), the movies option with a stand-in that only counts.
- Pictures of every page at 100, 150 and 250 %, some at 125 and 300 %. `deploy.sh` into a test folder. `package.sh`: passes, and refuses a piece of a disc file,
  an exe with the disc's icon, and a path of this PC (it found one, in `gpu_vulkan.c`).

**Updates** (`update_test.py`, hidden, made-up installs with the real launcher code, server on this PC): newer, same, older, 0.9 / 0.10, pre-release, draft, other
tags; offline, no release, 404, too many questions, broken answers; download cut short, longer, changed by one bit, wrong checksum in either place, none at all; one
checksum missing; 16 kinds of bad content and 3 kinds of bad zip; redirects allowed, refused and endless; cancelled, window closed; no room (pretended), before and after the download; the game running before
and started during it; a file held by another program, a failure and a sudden end at each of the six files, each time back to the old version; the launcher replacing itself and
starting; the old download's launcher; the tick; nothing installed yet. Saves, settings, logs and game files the same before and after each. The shipped launcher does not
know the switch for the test server. `package.sh`'s real zip (67 MB game program) as an update. The shipped launcher asking GitHub: 404, no update. Pictures at 100, 150 and 250 %.

**Reports** (`ports_page_test.py`, hidden, the owner's server code started on this PC with its own data; never the live one): report with and without logs, idea, pictures, texts with other letters and
line breaks as the server got them; same problem reported before; question, answer, fixed, removed; 120 receipts; a web address and too many reports refused; no server; TRY AGAIN with the same words; a lost
receipt; closing while it sends; wrong, large and too many pictures; the saved file; no secret in what is printed or logged, no save and no receipt in the zip. Pictures of every page at 100, 150 and 250 %.

## Not tested

Reports: the live server; the picture dialog and dropping pictures; the scroll bar and typing on a real screen; a connection that breaks in the middle.


Updates from GitHub itself: the repository is private and has no release, so the look over HTTPS ends in 404 and no real download was made. Starting the real game after an
update, a proxy, a virus scanner that holds a new file, a really full drive.


The window on a real screen: the two file dialogs, drag and drop, moving between displays, the taskbar's progress, the window after an install in
the background. A really full drive, a drive pulled out, a network folder. A second PC, Windows 10, SmartScreen or another virus scanner (the programs are not signed).
The Japanese disc, a full redump image. Screen readers cannot read the hand-drawn buttons.

Since 0.1.1 the zip holds no code of the game (docs/install-build.md); 0.1.0's did. `package.sh` publishes nothing.

**v0.1.0 package, 17 Dec 2026** (`dist/`, SHA-256 067bfc60..., published on GitHub): built from the 16 Dec 17:35 programs; none of 67,874 pieces of the disc's files in it. From the zip, by the
launcher's own buttons (hidden): install in 37 s, 0 files wrong, download folder moved away, PLAY, a tag match reached and played to the test's end, exit 0. `update_test.py`: all passed, with
this zip as the update. The first start compiles the shaders: pauses up to 1.9 s on the versus screen, once. `XboxData\Partition*.img` show as 4.9 GB but take 0.5 MB (sparse files).
`port/Licenses.txt` (made by `port/tools/licenses.py`) was added to the zip afterwards, the programs are the same ones. `k_program` has it too, but the launcher was not rebuilt: until the next build an install does not copy it.

**v0.1.0 is public since 17 Dec 2026** (the owner's yes): repository and release. Tried for real: download without being signed in (identical), "Check for updates" in `Game/`,
and a made-up 0.0.9 install that updated itself from GitHub (8 s; save, settings and receipts kept). Never replace its files: the next one is 0.1.1. For that one: rebuild the launcher (`Licenses.txt` in `k_program`).
Right after going public GitHub answered "Your repository is disabled" to git for a moment; it passed by itself. The tag v0.1.0 is on the page's commit before launch day: only GitHub's own "Source code" zips show it.

**v0.1.1 is public since 17 Dec 2026.** Tried for real: download without being signed in (identical); the published 0.1.0 updated itself from GitHub and built the game in 63 s (4 threads), save kept.
