# Movies

98 `.xmv` files (`GameData/Movie`, 266.6 MB): WMV2 video, 576x448, 512x512 or 256x256, 15 to 60 frames a second, no sound
except in `Bumpers/spe_hhh.xmv` (music is played by the game).

## Decision: the movies are not converted

Measured over all 98 files, against the originals (VMAF, SSIM, PSNR weighted by file size; "best" keeps the `.xmv` where the
new file is not smaller):

| Encoder | Size | Saved, best | VMAF | worst movie | SSIM | PSNR |
|---|---|---|---|---|---|---|
| the disc's `.xmv` | 266.6 MB | | (100) | | | |
| Windows' own H.264, quality 80 | 379.6 MB | 8 MB | 98.5 | 85.5 | 0.987 | 44.3 |
| Windows' own H.264, quality 70 | 311.6 MB | 24 MB | 98.0 | 83.8 | 0.984 | 42.9 |
| Windows' own H.264, quality 50 | 171.6 MB | 100 MB | 94.2 | 77.0 | 0.969 | 39.1 |
| Windows' own H.264, quality 35 | 113.7 MB | 153 MB | 88.1 | 70.9 | 0.953 | 36.7 |
| x264 slow, CRF 21 | 211.3 MB | 68 MB | 98.0 | 88.6 | 0.986 | 42.5 |
| x264 slow, CRF 24 | 155.0 MB | 113 MB | 96.6 | 83.7 | 0.980 | 40.4 |
| x265 medium, CRF 25 | 140.4 MB | 128 MB | 95.6 | 81.3 | 0.976 | 40.2 |
| NVENC H.264, CQ 30 (NVIDIA only) | 93.8 MB | 173 MB | 90.5 | 66.7 | 0.955 | 37.3 |

- The originals are small pictures full of noise, compressed once already. What can be had without shipping an encoder (Windows')
  is bigger at the quality of the originals; it only gets smaller by losing picture, a second time.
- x264 / x265 do better but are GPL, and the program would ship them. 68 to 113 MB of a 1548 MB game is 4 to 7 %.
- HEVC also needs a decoder many Windows PCs do not have (a paid Store extension).
- Conversion would not make playing cheaper either: see below, the originals already decode in about 1 ms, on another thread.

## What was done instead

**200 MB less, nothing lost.** The console copied movies, music and archives from the disc to its hard disk (`Z:`). Here that
was a second copy on the same disk: `XboxData/Cache`, 203 MB in the owner's install. `raw2_movie.c` answers the game's
`CopyFileA` without copying, and `Z:` reads fall through to `GameData`. Copies from older versions are deleted at the start
(only files that `GameData` has under the same path, as long or shorter: an interrupted copy). `RAW2_DISC_COPIES=1`: copy as before.

**Decoding off the game's thread.** The library's three calls (create, next frame, close) are answered by `raw2_movie.c`:

- A thread per movie decodes six frames ahead with the WMV decoder that is part of Windows (`wmvdecod.dll`, a DMO: nothing to ship;
  `raw2_movie_xmv.c` reads the container) and turns them into the renderer's BGRA (SSE2, 0.2 ms a frame).
- The game's thread takes the frame that is due. The texture is filled from it directly (`g_nv2a_movie_pixels`, `gpu_movie_texture` in
  `nv2a_pb_d3d11.inc`): no copy through the console's memory, no hash, no conversion there.
- When a frame is due is the library's own rule (the display's count of blanks, `movie_next`), loops included: a loop's first frame is due
  with the last frame of the pass before. The header's length is not the loop's length (title: 1.97 s, the header says 2.97).
- Not ready in time: the picture before stays a moment, the game never waits.
- The library's decoder took 1 MB and more of the game's 50 MB heap for each movie; this one takes none of it.

The game's own decoder still plays `spe_hhh.xmv` (it has sound) and everything on a Windows without the WMV decoder (the N editions without
the Media Feature Pack). `RAW2_MOVIES_GAME_DECODER=1`, or `[movies] game_decoder=1` in the settings file: always. The log says which
(`[movie] open ...`), and at the end of each movie how many frames were shown, skipped and late.

| Same build, same script, one minute each | the game's decoder | now |
|---|---|---|
| **Menu** (Quick Start, `men_exh` behind it): the game thread's own work | 11.2 to 11.4 ms a frame | 4.2 ms |
| frames over their step (1/60 s), in a minute | 646 to 702 | 0 |
| the whole program | 0.63 to 0.70 CPUs | 0.37 to 0.38 CPUs |
| **Start movies and title**: the game thread's own work | 9.03 ms | 1.37 ms |
| frames over their step, in a minute | 573 | 0 |
| the whole program | 0.57 CPUs | 0.17 CPUs |

(Hidden test runs on CPUs 8-15 with other chats' tests and builds going on; one run each. Absolute times are lower on a quiet PC.)

## Checked (16 Dec 2026, hidden runs, this PC)

- All 98 movies opened and decoded outside the game: 51,683 frames, none missing, each movie's count as ffmpeg has it; 0.95 ms a frame.
- In the game with both decoders at once, on the same reading of the clock (`RAW2_MOVIE_CHECK=1`): the six start movies agree in every one of 2,225
  shown frames, picture (to the last bit) and moment. Three arena screens: every picture the same, 7 of about 1,450 a blank earlier or later.
- The two full-screen loops (title, versus) differ in 26 of 967 and 11 of 438 frames, a small difference (mean square up to 189). Not traced to the end;
  the place to look is the loop's turn. Not visible in the pictures looked at.
- Looked at: start movies, title loop, Save & Load, player settings and season backgrounds (one looped over 200 s), the season's opening,
  versus screens, arena screens during two entrances.
- The game's decoder as fallback: by the switch. No copies: a new save folder stays without the 200 MB, the game reads all it needs.
- Deleting an older version's copies, in a made-up save folder: copies and an interrupted copy went, files `GameData` does not have stayed, `GameData` unchanged.

## Not tested

- A Windows without the WMV decoder (the same path as the switch, but never run on one), Windows 10, Wine.
- A season's ending, the credits, `spe_hhh.xmv` in the game. A loop's turn looked at frame by frame. A slow PC (two CPUs).
- On a real screen, by a person.
