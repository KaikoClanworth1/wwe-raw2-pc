# The menus

Files: `port/src/raw2_menu*.c`, `raw2_options.c/.h`, `raw2_settings.c/.h`.

## What is there

| Where | What |
|---|---|
| Main menu | **EXIT**, a thirteenth metal plate between SAVE & LOAD and QUICK START. A asks "Are you sure you want to exit the game?" in the game's own dialog; Yes is `raw2_quit()` |
| Main menu, bottom right | **By Kaiko Clanworth**, small, under the ACCEPT / BACK bar. No line of the menu: nothing selects it |
| OPTIONS | the game's GAME OPTIONS and SCREEN OPTIONS, then **GRAPHICS**, **OVERLAY**, **CONTROLS**, **REPORT A PROBLEM** |
| GRAPHICS | display mode, resolution, VSync, picture, anti-aliasing, render scale, texture filtering, brightness, TV border, colour range, blood, default settings |
| OVERLAY | FPS, frame time, CPU, GPU, memory, input, corner, size, default settings |
| CONTROLS | PLAYER 1 to 4: what each plays with; PLAYER 1 to 4 BUTTONS: that player's page of buttons (A: press a button / clear); default settings |
| REPORT A PROBLEM | kind of problem, details typed on the keyboard, SAVE REPORT, then where the report is |

Values are saved when they are chosen, on a thread of their own. Nothing in the game's own pages is changed.

## How the game's front end works

It is described by text tables in `Moni.fpk` and `Fool.fpk` (comma separated, Shift-JIS; a space is written `81 8F`):

- `Flow.csv`: the screens. Columns: mode, title shown, screen id, the function (or screen) it is.
- `Function.csv`: the lines of each screen. Column 1 id, 2 class, 4 movie, 5 music, 6 words, 10 where A goes, 11 help id, 13/14 what
  A and B do (`ACCEPT`, `BACK`), 20-22 a dialog on A (id of three letters, where Yes goes, where No goes; `MW_KEEP` stays).
- `H_messages.csv`, `H_messages_bg.csv`: the help lines (black letters, and white ones under them).
- `S_Messages.csv`: the dialogs. `YesNo|Center` has the two answers, `Normal|Center` none; `Type2` / `Type3` are fonts.

All go through one reader, `sub_00159840`. `raw2_menu_tables.c` puts our rows among the game's after it has read one, in memory:
from then on they are entries like any other, with the game's frames, letters, sounds, transitions and scrolling.

A screen is a C++ object of the class its first row names (names `sub_0010CDA0`, makers `sub_00113430`). Ours are `FIX_OptGame`, the
class of GAME OPTIONS. Its methods, and the offsets used, are at the top of `raw2_menu.c`; hooked are:

| Address | What |
|---|---|
| `100970` | the values beside the lines |
| `1016F0` | A on a line: opens the class's own list (`+1368`) or slider (`+1C2C`), a dialog, or goes on to another screen |
| `100B60` | a list or slider is open: what was chosen |
| `100AE0` | a dialog is open |
| `1016D0`, `101380`, `100B30` | each frame, opened, left |
| `101290`, `101450` | on to another screen and back (virtual only: `raw2_menu_lookup`, asked by `recomp_manual.c`) |
| `107600` | the answer to a dialog of a table row (EXIT) |
| `F9D50`, `F9E90` | the main menu is there: the pad scripts' mark `menu` |

Our screens are known by their help ids (`pgNNN`, `poNNN`, `pkNNN`, `prNNN`; at `+8C` of a line).

## The EXIT plate

The plates of the main menu are pictures (`Plate0000..0011`), picked through a table of twelve inside the drawing function
`sub_00174AD0`. While it runs, the texture calls (`sub_00178BA0`) are counted and the right one of thirteen is given. The thirteenth is
made on the player's PC when the menu is first drawn (`raw2_menu_plate.c`): the bare metal from all twelve, the letters from THEATER,
EXHIBITION and OPTIONS, colour and relief. No picture is shipped.

## The credit

`raw2_menu_credit.c`: a text object of the game's own (`sub_00141700`, `141A50`; font `Type3`), made when the main menu is first drawn and
drawn by the game's `sub_00143C10` each frame that the main menu is the page shown. The hook is the page's empty drawing method (`+58`),
known by its class (`249230`) and return address (`CD48C`) in `raw2_menu_lookup`, so no regen. `RAW2_MENU_CREDIT=x,y,w,h,space` tries another
place (0,0 is the middle, y upwards, one unit is about 1.06 pixels of 640x480); `RAW2_MENU_PC=0` leaves it out.

## Adding an option

One line in `raw2_options.c`: page, section and key of the setting, label, help, default, choices. The fonts have capitals, small letters,
digits and `. , ' " ! ? & + - = ( ) @ $ / % _`; no colon. Help longer than about 50 letters is squeezed by the game.

## Tests

`RAW2_PAD_SCRIPT` with `after menu` and frame counts (`f240 UP`); the mark is set each time the main menu comes up.
`RAW2_MENU_TYPE=<text>` types into DETAILS. `RAW2_MENU_PC=0` runs the game with its menus untouched.

## What was checked, and what was not (2026-12-16)

Hidden, muted runs, with the pictures looked at:

- EXIT: No brings the plates back, Yes ends the program (exit code 0).
- Every line of GRAPHICS and OVERLAY opened. Seen to take effect at once: FPS, frame time, overlay size, picture stretched, brightness.
- Settings kept after a restart: VSync, and each player's controller.
- CONTROLS with two made-up controllers (an Xbox Series X and a DualSense): chosen per player, kept, a button taken, the message about the
  button it changed places with, clear, default settings.
- REPORT A PROBLEM: kind, text, the zip made and its place shown.
- GAME OPTIONS and SCREEN OPTIONS still open, change and close. 4:3 at 640x480, and the 4:3 menus in a 1280x720 window.

**Not** checked: a real controller, a real keyboard (the text was put in by `RAW2_MENU_TYPE`, not typed), a visible window, the sounds by ear,
full screen and the larger resolutions from the page, and the picture quality of anti-aliasing, render scale and filtering in a match.
Not seen taking effect from the page: CPU, GPU, memory, input, corner, TV border, colour range.

The game has English tables only on this disc (`H_messages.csv` says "English Version"; no other language was found), so our texts are English.

The OPTIONS background movie was black on every other picture in many runs with the game's own decoder: the renderer's `tex_changed`
missed new movie frames and drew old ones. Fixed by the graphics area; with that decoder (`RAW2_MOVIES_GAME_DECODER=1`) a full run is now
clean and `BUFFY_TEX_VERIFY=1` logs no stale texture.

While DETAILS is written, letters are not buttons (`raw2_input_typing`): K and L did nothing, Enter closed it. A key named by a mark alone is shown
in words (`[` is LEFT BRACKET). The CONTROLS pages follow the device in use and controllers that come or go, four times a second.
