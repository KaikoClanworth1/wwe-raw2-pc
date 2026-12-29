<p align="center">
  <img src="docs/images/logo.png" alt="WWE RAW 2" width="505">
</p>

<h1 align="center">WWE RAW 2 — PC Port</h1>

<p align="center">
  The 2003 Xbox game, running natively on Windows. Not an emulator.<br>
  <b>By KaikoClanworth</b>
</p>

<p align="center">
  <img src="docs/images/entrance.jpg" alt="The Rock on the turnbuckle during his entrance, camera flashes in the crowd" width="100%">
</p>

> [!IMPORTANT]
> **There is no game in this repository.** You need your **own copy** of *WWE RAW 2* for the original Xbox, the **American (NTSC)** or **European (PAL)** release, as a disc image (`.iso`: a whole-disc dump or an xiso). The launcher installs the game from it and builds it on your PC.

> [!TIP]
> **[Download the latest version](../../releases/latest)**. This is an early version: expect faults, and please report them.

---

## Pictures

<table>
  <tr>
    <td width="50%"><img src="docs/images/match.jpg" alt="Rob Van Dam against The Undertaker in the corner"><br><sub><b>A match</b>, in widescreen</sub></td>
    <td width="50%"><img src="docs/images/kane.jpg" alt="Kane's entrance"><br><sub><b>Kane's entrance</b>. The button prompt shows the key you use</sub></td>
  </tr>
  <tr>
    <td><img src="docs/images/versus.jpg" alt="The Rock versus The Undertaker"><br><sub><b>Before the bell</b></sub></td>
    <td><img src="docs/images/main-menu.jpg" alt="The main menu with the new Exit plate"><br><sub><b>The main menu</b>, with a new EXIT plate</sub></td>
  </tr>
  <tr>
    <td><img src="docs/images/controls.jpg" alt="The Controls page in Options, with an Xbox and a DualSense controller"><br><sub><b>Options → Controls</b>, for four players (simulated controllers)</sub></td>
    <td><img src="docs/images/report.jpg" alt="The Report a Problem page in Options"><br><sub><b>Options → Report a Problem</b>: saved on your PC, sent nowhere</sub></td>
  </tr>
</table>

All pictures are of this port running, taken by the game and the launcher themselves in test runs.

---

## Install in 3 steps

1. **[Download](../../releases/latest) and unzip.** Put the folder anywhere you like.
2. **Open `WWE RAW 2 Launcher.exe`.** Press **CHOOSE** and pick your own disc image, then **CHANGE** if you want the game in another folder.
3. **Press INSTALL, then PLAY.** The launcher copies the game from your disc and builds it for your PC, which takes a few minutes.

<table>
  <tr>
    <td width="50%"><img src="docs/images/launcher-install.png" alt="The launcher: your disc image, where to put the game, INSTALL"></td>
    <td width="50%"><img src="docs/images/launcher-play.png" alt="The launcher after installing: PLAY, shortcut, logs, report, repair and the update check"></td>
  </tr>
</table>

Your disc image is only read, never changed. The launcher checks that it is the right disc and compares every file as it copies. You can stop and carry on later. To uninstall, delete the game's folder and the shortcut: nothing is written anywhere else.

**You need**

- Your own *WWE RAW 2* **Xbox** disc image, **American (NTSC)** or **European (PAL)** release. Japanese discs are not supported.
- Windows 10 (version 1903 or later) or Windows 11, 64-bit.
- A graphics card with Direct3D 11.
- 2.1 GB of free space.

---

## What works today

- ✅ **The game starts and plays**: menus, entrances and matches, exhibition, King of the Ring, tournaments, Royal Rumble and season shows.
- ✅ **Sharp picture**: up to 4K, drawn through Direct3D 11, with anti-aliasing, render scale and texture filtering you can change while you play.
- ✅ **Widescreen** in entrances and matches. Menus and movies keep their 4:3 shape.
- ✅ **60 fps**, the speed the game was made for. An overlay can show frame rate, CPU, GPU and memory.
- ✅ **Sound**: music, crowd, effects and speech. The console's echo and reverb are not there yet.
- ✅ **Up to four players**, each with a controller or the keyboard. Xbox, PlayStation, Switch and older controllers can be plugged in at any time.
- ✅ **Every button can be changed**, for each player, and the button pictures in the game follow the device you use.
- ✅ **PC options in the game's own menu**: *Options → Graphics*, *Overlay*, *Controls* and *Report a Problem*, and *Exit* on the main menu.
- ✅ **A launcher** that installs, repairs and updates the game, and keeps your saves and settings.
- ✅ **Your own music**: put a song in the `Music` folder beside the game, named after the track it replaces (`em_rock.mp3` for The Rock's entrance), and it plays in its place. `Music\Tracks.txt` lists every name. MP3, M4A, WMA, FLAC and WAV.
- ✅ **Blood**: the blood system left unused in the game works again: OPTIONS > GRAPHICS > BLOOD. Off unless you turn it on, and on the mat only.
- ✅ **Saves from an Xbox or xemu** load: put each save's folder (the one holding `raw2user.xsv`) in `XboxData\HardDisk\UDATA\5451000d`. Saves made here don't go back to an Xbox or xemu.

**Updates.** When a newer version is out, the launcher says so and shows an **UPDATE** button. Nothing is downloaded until you press it, and only the port's own program files are replaced (then the launcher builds the game again): your saves, settings and the game's files stay. **Check for updates** looks at once, and you can untick **Look for updates when this opens**.

**Not tested yet.** Almost everything above was checked in automated test runs with a hidden window, the sound off and *simulated* controllers. Still to be tried: real controllers and rumble, play on a real screen, a whole season, a second PC, Windows 10, and AMD or Intel graphics cards.

---

## Controls

Controllers work as on the Xbox, with the buttons in the same places. Keyboard and mouse:

| Xbox pad | Keyboard | Mouse |
|---|---|---|
| **A** | K | Right button |
| **B** | L, Space | |
| **X** | J | Left button |
| **Y** | I | Middle button |
| **Black** / **White** | O / U | Button 5 / button 4 |
| **Left trigger** / **Right trigger** | Q or left Shift / E | |
| **Left stick** | W A S D | |
| **D-pad** | Arrow keys | Wheel (up, down) |
| **Right stick** | Numpad 8 4 2 6 | |
| **Start** / **Back** | Enter or Escape / Tab | |

In the menus, **Enter**, Space or left click accepts, and **Escape**, Backspace or right click goes back.

| Key | What it does |
|---|---|
| **F11** or **Alt+Enter** | Full screen / window |
| **F3** | Overlay: off, frame rate, everything |
| **F8** | Make a problem report |

Each player's buttons and keys can be changed in **Options → Controls**. The F keys are fixed. If a wrestler moves by himself, raise **Stick Dead Zone** there.

---

## Something wrong?

1. Open the launcher and press **REPORT A PROBLEM** (also when the game won't start). Say what happened and press **SEND**.
2. Look under **MY REPORTS** later: answers and questions appear there.

**SUGGEST AN IDEA** works the same way. Nothing is sent before you press SEND, and the form says what goes along. Your saves are never sent, and your Windows user name and PC name are taken out.

Would you rather do it by hand? **SAVE AS A FILE** in the launcher, **Options → Report a Problem** or **F8** in the game make one zip file that you can attach to an [issue](../../issues/new/choose).

---

## Support the project

The port is free and stays free, and supporting it unlocks nothing extra. If you'd like to help anyway:
[Patreon](https://www.patreon.com/c/KaikoClanworth) · [Ko-fi](https://ko-fi.com/kaikoclanworth) · [PayPal](https://www.paypal.com/donate/?hosted_button_id=MS4C2WC38N3W2)

---

## Source code

Everything the port is made of is in this repository: the port's own code (`port/`), the recompiler and Xbox runtime it is built with (`xboxrecomp/`, vendored from [xboxrecomp](https://github.com/sp00nznet/xboxrecomp) with our changes), and the notes on how it works (`docs/`). The game's code is not: like the launcher, the source turns **your own** copy of the game's program into C on your PC.

| Folder | What |
|---|---|
| `port/src/` | the port: graphics, sound, controls, menus, saves, logs and reports (`raw2_*.c`) |
| `port/launcher/` | the launcher: install from your disc image, update, play |
| `port/tools/` | translate, build, run, package |
| `xboxrecomp/` | the recompiler (Python) and the Xbox runtime (C): kernel, D3D8 on Direct3D 11, sound |
| `docs/` | how each part works and what was checked |

### Building it yourself

You need Windows 10 or 11 (x64), [LLVM](https://github.com/llvm/llvm-project/releases) (clang-cl, installed in `C:\Program Files\LLVM`), [CMake](https://cmake.org/download/), [Ninja](https://github.com/ninja-build/ninja/releases), [Python 3.11](https://www.python.org/downloads/) and Git Bash, and your own WWE RAW 2 disc (European or American).

1. Unpack your disc into `game_files/` with an xiso tool such as [extract-xiso](https://github.com/XboxDev/extract-xiso) (building needs only its `default.xbe`; `run.sh` needs all of it).
2. Translate it into C: `bash port/tools/regen.sh` (it goes to `port/src/recomp/gen/`, which git ignores; never share it).
3. Build: `RAW2_NINJA=<path to ninja.exe> bash port/tools/build.sh` (or put ninja on PATH).
4. For controllers other than Xbox ones, put the x64 `SDL3.dll` from [SDL's releases](https://github.com/libsdl-org/SDL/releases) in `port/redist/` before building.

`port/build/wwe_raw2.exe` is then the game. It reads the disc's files from a `GameData` folder beside it (`wwe_raw2.exe --install <your image.iso>` fills it), or from the folder `RAW2_GAME_DIR` names; `bash port/tools/run.sh <name> <seconds>` starts it that way against `game_files/`. The simplest way to play is still the [release](../../releases), which does all of this for you.

## Credits

- **KaikoClanworth**: project lead, direction and testing.
- **[Claude Code](https://claude.com/claude-code)** (Anthropic's AI coding assistant) wrote most of the port's code, tools and docs.
- **[xboxrecomp](https://github.com/sp00nznet/xboxrecomp)** by sp00nz: the recompiler and Xbox runtime the port is built on. Parts of it derive from **[xemu](https://github.com/xemu-project/xemu)**.
- **[SDL](https://github.com/libsdl-org/SDL)** for controllers.
- **Anchor Inc.** and **THQ** made and published the original game.

## Legal

This is an unofficial fan project, not affiliated with or endorsed by WWE, Anchor, THQ or Microsoft. *WWE RAW 2*, its logo and all related names, wrestlers and trademarks belong to their owners.

No disc image, game data or game code is in this repository, original or translated: the source code here is the port's own and the toolkit's. Since v0.1.1 the [releases](../../releases) hold none of it either: the launcher builds the game on your PC from your own disc image. The logo and pictures above identify the game and show the port running; what they show belongs to the game's owners and is not licensed here.

The port's own work is under the [MIT licence](LICENSE). The parts it is built on keep their own licences: xboxrecomp (MIT, with parts from xemu under LGPL-2.1-or-later) and SDL (zlib). Their texts are in [licenses](licenses). The download has a `Licenses.txt` with those of everything built into it.
