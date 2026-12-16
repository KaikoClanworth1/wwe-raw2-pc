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
> **There is no game in this repository.** You need your **own copy** of *WWE RAW 2* for the original Xbox, the **European (PAL)** release, as a disc image (`.iso`). The launcher installs the game from it.

> [!WARNING]
> **In development.** Version 0.1 isn't finished and there is **nothing to download yet**. What you read here is how the port works today, on the developer's PC.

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

*For when v0.1 is out: there is no download yet.*

1. **Download and unzip.** Put the folder anywhere you like.
2. **Open `WWE RAW 2 Launcher.exe`.** Press **CHOOSE** and pick your own disc image, then **CHANGE** if you want the game in another folder.
3. **Press INSTALL, then PLAY.**

<table>
  <tr>
    <td width="50%"><img src="docs/images/launcher-install.png" alt="The launcher: your disc image, where to put the game, INSTALL"></td>
    <td width="50%"><img src="docs/images/launcher-play.png" alt="The launcher after installing: PLAY, shortcut, logs, report, repair and the update check"></td>
  </tr>
</table>

Your disc image is only read, never changed. The launcher checks that it is the right disc and compares every file as it copies. You can stop and carry on later. To uninstall, delete the game's folder and the shortcut: nothing is written anywhere else.

**You need**

- Your own *WWE RAW 2* **Xbox** disc image, **European (PAL)** release. American and Japanese discs are not supported.
- Windows 10 (version 1903 or later) or Windows 11, 64-bit.
- A graphics card with Direct3D 11.
- 1.7 GB of free space.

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

**Built, but not tried with a real release yet: updates.** When a newer version is out, the launcher says so and shows an **UPDATE** button. Nothing is downloaded until you press it, and only the port's own program files are replaced: your saves, settings and the game's files stay. **Check for updates** looks at once, and you can untick **Look for updates when this opens**. So far this was only tested against a test server on the developer's PC. There is no release yet, so a real download from GitHub is still to be tried.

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

Each player's buttons and keys can be changed in **Options → Controls**. The F keys are fixed.

---

## Something wrong?

1. Make a report: **Options → Report a Problem** in the game, **F8** at any time, or **REPORT A PROBLEM** in the launcher (also when the game won't start).
2. You get **one zip file** with your description and the game's logs. The launcher shows you where it is.
3. Open an [issue](../../issues/new/choose) and attach that zip.

Nothing is sent by itself. The zip has no saves in it, and your Windows user name and PC name are taken out.

---

## Credits

- **KaikoClanworth**: project lead, direction and testing.
- **[Claude Code](https://claude.com/claude-code)** (Anthropic's AI coding assistant) wrote most of the port's code, tools and docs.
- **[xboxrecomp](https://github.com/sp00nznet/xboxrecomp)** by sp00nz: the recompiler and Xbox runtime the port is built on. Parts of it derive from **[xemu](https://github.com/xemu-project/xemu)**.
- **[SDL](https://github.com/libsdl-org/SDL)** for controllers.
- **Anchor Inc.** and **THQ** made and published the original game.

## Legal

This is an unofficial fan project, not affiliated with or endorsed by WWE, Anchor, THQ or Microsoft. *WWE RAW 2*, its logo and all related names, wrestlers and trademarks belong to their owners.

No disc image, game data or game code is in this repository, original or translated. The logo and pictures above identify the game and show the port running; what they show belongs to the game's owners and is not licensed here.

The port's own work is under the [MIT licence](LICENSE). The parts it is built on keep their own licences: xboxrecomp (MIT, with parts from xemu under LGPL-2.1-or-later) and SDL (zlib). Their texts are in [licenses](licenses).
