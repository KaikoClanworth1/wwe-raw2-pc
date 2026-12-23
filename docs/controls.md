# Controls

The game's four Xbox pads, answered by the PC: controllers of any make (through SDL3), keyboard and mouse.
Nothing of the Xbox's USB is emulated.

| File (`port/src/`) | What |
|---|---|
| `raw2_input.h` | what other areas use |
| `raw2_input.c` | the pad the game reads, test scripts, recording and playback |
| `raw2_input_dev.c` | the controllers, which player has which, rumble |
| `raw2_input_bind.c` | bindings per player, choosing one, PC inputs to Xbox pad, the device a player is on |
| `raw2_input_glyphs.c` | the button pictures |
| `raw2_input_sdl.c`, `_xinput.c`, `_kbm.c` | the devices |
| `raw2_input_xapi.c` | the game's own calls (XGetDeviceChanges, XInputOpen, ...) |
| `raw2_input_test.c` | a self-test without the game |

## Plugging in and out

- A controller works whenever it is plugged in: at the start, in the menus, in a match. SDL runs on its own thread and looks
  four times a second.
- SDL is the one way in, also for Xbox pads, so none can appear twice. XInput is asked directly only without `SDL3.dll` or
  when the watch below gives up on SDL.
- **The watch:** once a second Windows' own list of game controllers is compared with SDL's (the list only, never input). If
  Windows has one and SDL shows none for three seconds, SDL is started again inside the game, which is what restarting the game
  did. Log: `Windows has a game controller that SDL does not show: SDL starts again`.
- Pulled out in a match: the game pauses and says "Please reconnect the controller to port N and press START to continue". This
  happens for player 1 too, although the keyboard keeps that port alive: the port goes empty for 0.15 s. Enter on the keyboard, or
  START on a controller that came back, goes on.
- Losing the window's focus disconnects nobody; controllers and keys are then simply not read.

**The fault players had** (no controller at the start: none later either). The old layer asked XInput alone for Xbox pads and
told SDL to leave them out, so a pad that XInput did not notice was never seen. With simulated pads the game's side and the
layer's logic took a late pad without trouble, so the fault lay in that one way of noticing. It could not be reproduced here:
that needs a real pad.

## Players and devices

`[controls] p1_device` .. `p4_device`: `auto` (default), `none`, `keyboard`, or a controller's id.

- `auto`: the lowest player without a controller gets the next one nobody has chosen. It keeps it, and gets it back after it
  was pulled out.
- The keyboard and mouse are player 1's, beside a controller, unless another player is given them. One player at a time.
- An id is make, model and a mark of the serial number or the USB socket: `054c:0ce6:1a2b3c4d`. XInput tells neither for Xbox
  pads, so two equal ones are `045e:0b12` and `045e:0b12#2`, **by the order they were plugged in**. A chosen controller that has
  moved to another socket is found by make and model.
- Old DirectInput pads and sticks come through SDL's DirectInput driver; no second driver was needed. One whose layout SDL does
  not know has numbered buttons (1-4 are A B X Y, 5 6 White and Black, 7 8 the triggers, 9 Back, 10 Start) and joins by
  itself only once a button is pressed, so a forgotten flight stick takes nobody's place. Wheels and throttles are left out.

## Keys and mouse

| Xbox | Keys | Mouse |   | Xbox | Keys | Mouse |
|---|---|---|---|---|---|---|
| A | K | right button | | Left stick | W A S D | |
| B | L, Space | | | D-pad | arrows | wheel (up, down) |
| X | J | left button | | Right stick | numpad 8 4 2 6 | |
| Y | I | middle button | | Left, right trigger | Q or left Shift, E | |
| Black, White | O, U | buttons 5, 4 | | Start, Back | Enter or Escape, Tab | |

In the menus, whatever is bound: **Enter, Space, left click = A; Escape, Backspace, right click = B; wheel = up and down**. At the
movies and the title they are START too. `keys_in_menus=0` turns this off. There is no pointer: the game's menus are lists moved
through with the D-pad, so wheel and click do the same job, and nothing in a match is aimed. The mouse is never captured.

## Button pictures

Wherever the game shows a button (menu bars, "TO PIN", "SPECIAL", "PRESS TO SKIP", "TO INTERFERE", help texts) it is the one
of the device in use: Xbox, PlayStation, Switch, numbered buttons, or the player's own keys and mouse buttons. They change within
a few frames of a touch on another device. In a match each wrestler's panel shows that player's device; elsewhere it is whoever
pressed something last.

The game has them on eight sheets (icons, four of the match display, menu pieces, main menu bar, title). The renderer asks
`raw2_input_glyph_texture` before a draw; a sheet is known by a checksum of 256 of its words. The answer is a copy made on the
player's PC, four times the size, with the buttons painted over by code, on a thread of its own. `RAW2_INPUT_OLD_PICTURES=1` shows
the originals. Text that is part of a tip's picture ("when you press X or A") stays as it is.

## Bindings

Per player, for keyboard, controller and unknown stick separately; only differences are saved:
`p1_keys = A=M+MouseRight, ...`, `p2_pad = A=B, B=A`, `p3_stick = ...`. An input that already did something changes places.
Rumble: `rumble` 0/1 for all, `p1_rumble` .. `p4_rumble` 0-100. `stick_zone`, `trigger_deadzone` in %. (`stick_deadzone` is 0.1.1's name: its 15 stands in every file it wrote and is ignored, another value is taken over.)

**The sticks' dead zone** is 40 %, the console's own, since 0.1.2; Options, Controls, STICK DEAD ZONE: 15 to 70 %. The game takes 40 % off each axis and
calls anything that is left a push. Up to 0.1.1 the zone was 15 %, stretched past the game's: a worn stick kept the wrestler moving (reported by the owner). Read in the
game's memory (pad 1 at 0x3A7D50: +0xF0 moving, +0xF4 x, +0xF8 y, +0xFC angle): a stick resting at 30 %: 0.1.1 moving, x 0.18; 0.1.2 not moving. Half a push:
0.1.1 x 0.41; 0.1.2 x 0.17, what the Xbox gives. The log says how far the sticks are off the middle 3 s after a controller came.
An unknown pad's axis that jumps to its end at its first report (a trigger, a throttle) is left out until it has been near the middle.
**Not tested:** a real worn controller.

For the menu, in `raw2_input.h`: `raw2_input_devices`, `_assign`, `_assigned`, `_action_*`, `_binding_text`, `_capture_*`, `_bindings_reset`.

## Testing without devices

`RAW2_PAD_SCRIPT=<file or text>`; times in seconds from the game's first pad read, or `f90` frames:

```
0 d1 plug=xbox        # a made-up controller: xbox, ps, switch, stick (unknown layout); d1 .. d8
9 d1 START
20 d1 LSR for 1       # goes through SDL, player and bindings as a real one does
30 d1 unplug
31 K:Enter            # a key, through the bindings
32 p2 A               # straight onto port 2, past all of it
```

In a hidden run (`RAW2_NO_WINDOW=1`) no real keyboard, mouse or controller is ever asked: SDL's real drivers are all off.
`RAW2_INPUT_LOG=1` logs every change of a pad, `RAW2_INPUT_PROBE=1` what the game says it is doing.

`bash port/tools/build.sh raw2_input_test && port/build/raw2_input_test.exe`: 29 checks (hot-plug, players, equal pads, bindings, kept after a restart, cost).

## Checked (16 Dec 2026, hidden runs, made-up controllers, frames looked at)

- Nothing plugged in at the start; a pad plugged in at the main menu works at once; pulled out and back in the menu and in a
  match; the game's "reconnect" message for ports 1 and 3, and going on with START.
- Four players: Player Settings shows 1P to 4P as controllers and takes each into a place; a Fatal 4 Way with the keyboard as 1P and an
  Xbox, a DualSense and a Switch pad as 2P to 4P; each moved its own wrestler; rumble went to the right pad alone.
- Pictures: menus, main menu bar, "PRESS .. TO SKIP", "Yes / No", "TO PIN" in player 3's own panel with the DualSense's triangle.
- An old stick with an unknown layout takes a place in the menus.
- Cost with four players: 27 to 39 microseconds of the game's thread a frame; 50 to 310 in all with SDL's own thread (two measurements, the
  second with the PC busy): under 2 % of one processor.

**Not tested:** any real controller, keyboard or mouse (so also: real hot-plug, the watch on Windows' list, the XInput way
without SDL, real DirectInput pads, rumble in the hand, how the mouse buttons feel); "X A SPECIAL" and "PRESS X TO INTERFERE" were only looked at
outside the game; the menu's Controls page is the menu area's.
