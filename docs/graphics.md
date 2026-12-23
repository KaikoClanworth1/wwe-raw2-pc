# Graphics

How the picture is made, what the player can set, what was measured, and what nobody has seen yet.

## The way a frame goes

1. The game calls the Xbox Direct3D 8 library it was linked with. That library runs in its own no-hardware mode and only keeps state
   (`raw2_native_gpuwait.c`). Its draw calls are hooked (`raw2_native.c`) and drawn with Direct3D 11 (`xboxrecomp/src/kernel/nv2a_native.inc`,
   through the GPU layer `xboxrecomp/src/gpu`). No Xbox GPU is emulated.
2. The game draws its 3D picture into a 512x512 target of its own, makes the bloom from it, and lays it over the screen as one quad; the HUD comes after it,
   straight on the frame. Here that target has the frame's size (times the render scale), so a pixel of it is a pixel of the frame.
3. The frame goes through the game's gamma ramp (its fades are that ramp; console levels 15..239 are spread to 0..255, the player's brightness bends the curve),
   then the port's overlay is laid on, then it is shown.

Files: `raw2_native.c` targets, options, hooks; `raw2_native_lib.c` library functions done natively; `raw2_native_vis.c` visibility tests; `raw2_native_perf.c` the performance overlay; `raw2_native_overlay.c`
text and rectangles; `raw2_native_shot.c` pictures; `raw2_window.c` window and display; `raw2_frame.c` pacing and the log's numbers.

## Options (`raw2_settings.ini`, all applied live, between two frames)

| Key | Values | Default | What it does |
|---|---|---|---|
| `[display] aa` | 0, 1 FXAA, 2, 4, 8 MSAA | 4 | edges of the 3D picture. A card without that many samples gets the most it has |
| `render_scale` | 50..200 % | 100 | size of the 3D picture. Below 100 only in matches: the menus' text is drawn into the same target and stays sharp |
| `anisotropy` | 1..16 | 16 | textures at a slant (mat, ramp). Only depth-tested draws of mipmapped textures, so never the 2D art |
| `brightness` | 50..150 | 100 | bends the curve between black and white; both ends stay, so fades still end in black |
| `full_range`, `border` | 0 / 1 | 1, 0 | console levels spread to a monitor's; the television's border cropped |
| `width`, `height`, `mode`, `vsync`, `widescreen` | | desktop, 1, 1, 1 | as before, live |
| `[overlay] fps, frametime, cpu, gpu, memory, input` | 0 / 1 | 0 | what the performance overlay shows |
| `[overlay] corner`, `size` | 0..3, 1..3 | 0, 2 | where and how large. F3 goes round: off, frames per second, all |

A change makes the new textures first, copies the old picture over and then lets the old ones go, so nothing flashes and nothing is left behind.

**Anti-aliasing, how.** MSAA: the scene target and its depth are multisampled and resolved when the game samples the picture (once a frame, twice with an effect that
looks at it). Where the game cuts a shape out with an alpha test, the test is made at every sample (`SV_Coverage`, from the alpha's slope across the pixel), not with
alpha to coverage: most of this game's cut-outs are blended as well and would be thinned twice. FXAA: one pass over the finished 3D picture before bloom and HUD, in matches only.

**VSync.** The game is 60 steps a second, always. Where the display's rate is a multiple of that (59.94, 60, 120, 180, 240 Hz) each frame is shown for exactly 1, 2, 3 or 4
refreshes and the display keeps the time; the limiter alone left frames at one or three refreshes in turn whenever the two drifted onto each other. On 144 Hz frames
stand for two or three in turn: unavoidable without drawing frames in between. Below 59 Hz frames are shown whole but not waited for: waiting would slow the game. A display that
turns out slower than it said is asked again, then the limiter takes over. One frame at most waits behind the one on screen (three before: delay between hand and picture).

Judged with a made-up display (`RAW2_TEST_HZ`), frames that stood for the right number of refreshes, of about 900 each:
60 Hz 99.6 %, 59.94 Hz 100 %, 120 Hz 100 %, 240 Hz 99.9 %; 144 Hz two (60 %) and three (40 %) in turn. A 60 Hz display that said 120 was noticed after some 40 slow frames. With
the PC loaded by other work the same test was worse at every rate, with and without this.

## Faults found and fixed

| What was seen | Cause |
|---|---|
| The ring's mat turned from light to dark grey some 20 s into a match | room for 32 render targets; the game takes 128x128 snapshots by the dozen, and the oldest went: the spotlight on the mat, drawn once at the start. Room for 256 now, and they go when the game frees their memory |
| A black line left (4 pixels at 1440p) and top, the 3D picture a little blurred | the library adds 17/32 of a console pixel to the viewport; enlarged and applied twice. Left out |
| Textures decoded again and again in play (7 % of the frame) | two textures sharing a slot of the lookup table threw each other out every frame; a palettised texture drawn in two colours was remade for each draw |
| Lens flares through walls | visibility tests answered "always visible"; now real occlusion queries. The game takes "not yet" for an answer, so nothing waits (answers come one frame later) |
| The Options background movie black in every other picture, in some runs (found by the menu area) | a texture that had never changed was looked at whole in every 8th frame by the frame's number; a buffer used in every other frame could miss its turn for ever. Counted from its own last whole look now; vertex streams too |
| Both sides of every triangle drawn | the game's culling was ignored. No difference on a paused frame but the HUD's own blinking; the GPU has less to do |
| F3 froze the game for 0.3 s; a picture file held it for up to 1.4 s on a busy disk | asking Windows about memory and the GPU, and writing the picture, were done by the game's thread; both have their own now |
| Soft picture with Windows display scaling above 100 % | the program is DPI aware now (asked for by the launcher area; not seen on such a screen) |

## Cost

Measured hidden on the owner's PC (RTX 4080 Super, CPUs 8-15, other chats' builds and games running), four-man match, 2560x1440. Times are medians.

**The game thread, a frame**

| | before | now |
|---|---|---|
| its own work | 12.6 ms | 5.2 to 5.7 ms (two runs) |
| waiting (sampling profiler, share of the samples) | 25 % | 60 to 66 % |

About 1 ms of the first line is bookkeeping: the limiter's spinning used to be counted as work. What the rest came from, the largest first: textures that were
decoded again every frame; the library's calls that only filled a pushbuffer nobody reads (vertex constants, programs, pixel shaders, textures, streams); the game's own
16-bit indices and vertices used as they are; state set only when it changes; contents looked at in places and whole every 8th frame; D3DX matrix functions done natively.
`getenv` in per-draw code cost 2.8 % again after a merge (`raw2_input_glyphs.c`, fixed): read a switch once.

**Each option, GPU busy ms a frame** (the same paused picture; a 60 Hz frame has 16.7). The game thread's work is the same with all of them, 4.8 to 5.2 ms.

| Option | GPU ms | Option | GPU ms |
|---|---|---|---|
| aa off | 0.22 | 1280x720, aa 4 | 0.20 |
| aa 1 (FXAA) | 0.26 | 3840x2160, aa 4 | 0.58 |
| aa 2 | 0.28 | aa 4, render scale 50 | 0.22 |
| **aa 4** | 0.33 | aa 4, render scale 150 | 0.54 |
| aa 8 | 0.43 | aa 4, render scale 200 | 0.85 |
| anisotropy 1 to 16 | +0.01 | overlay, all of it | within the noise |

So MSAA 4x is the default: a tenth of a millisecond here. Only as arithmetic, not measured: a card twenty times slower would need about 7 ms with it and 4.5 without.
FXAA and a lower render scale are for cards below that.

**Memory**: 11 minutes, four rounds through every option (216 changes), in a running match, done twice (the second on the merged build): graphics memory is back at 433 MB at
the default settings after every round, the program at 670 to 690 MB. 8 samples at render scale 200 take 1.0 GB while they are on.

## Tools for tests

`RAW2_SET_SCRIPT="130 display.aa=4; 135 display.width=1920"` changes settings at those seconds. `display.test=1` there: the game's culling off, `2`: alpha test once a pixel.
`RAW2_GPU_TIMES=1` the GPU's time every 2 s. `RAW2_VIS_LOG=1` visibility tests. `RAW2_NATIVE_LOG=t150,t200` two frames draw by draw, with their render targets as pictures.
`BUFFY_TEX_VERIFY=1` logs every texture drawn with old contents. `RAW2_STATE_CENSUS=1` every state the game uses, what is not done marked `!!`. `RAW2_PROFILE=150-200` where the game thread is (set `_NT_SYMBOL_PATH` to `port/build`).
`RAW2_TEST_VSYNC=1` VSync in a hidden window too (its Present never waits). `RAW2_TEST_HZ=120/120,60/120` made-up displays, real/said rate, 15 s each, with the count of refreshes in the log.

"GPU ms" is the time the GPU was busy with this program as Windows counts it (`D3DKMTQueryStatistics`), a frame's share. The span between a frame's first and last
command is no measure here: the GPU waits inside it for the CPU.

## Scenes looked at

Frame by frame on contact sheets, parts of them enlarged: the logos and menus, Create a Superstar, the entrances of The Rock, The Undertaker, Kane (fire and explosion), Rob Van Dam (smoke,
sparks) and Goldust, matches of two and four men, street fight, TLC, cage, two matches one after the other, a season's menus. `RAW2_STATE_CENSUS` marked no state the renderer does not do.

## Not tested

- Replays and the backstage arenas: no test came to one (the arenas are not to choose on a fresh save).

- A real screen: every picture here is the renderer's own dump of a hidden window. VSync, tearing, input delay, display scaling and the three window modes were not seen.
- Other graphics cards. AMD and Intel may place samples and round depth differently. On a card without shader model 4.1 the test at each sample falls back to one a pixel by itself (never seen).
- FXAA is not worth much at 1440p in a still picture; nobody has judged it in motion.
- The performance overlay's F3 by a real key press (a test calls the same function: `RAW2_SET_SCRIPT="20 key.f3=1"`).
- Open: in the cage match a small grey thing hangs above the steps at the left, in the dark. It was there before this work; nobody could compare with a console.
