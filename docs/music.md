# Custom music (since 0.1.5)

A song in the `Music` folder beside the game, named after one of the game's tracks, plays in its place. Code: `port/src/raw2_music.c`.

## How

- The game's music is 90 files, `Sound\Bgm\<name>.wav` on the disc: Xbox ADPCM, 48 kHz stereo, each with a `smpl` chunk that loops the
  whole file. `Sound\BgmTable.csv` names them (`SID,FileName,Volume,note`; for the 61 entrances the note is the wrestler's name).
- At the start (`raw2_music_boot`, after `xbox_path_init`) the port reads that table from the player's disc, writes `Music\Tracks.txt`
  (the names, the wrestlers' from the table, the rest in our own words: `k_named`), and lays `Music\Converted` (hidden) over the game
  folder with `xbox_path_add_overlay`.
- A thread of its own, below normal priority, makes each song into `Converted\Sound\Bgm\<name>.wav`: Media Foundation's
  source reader decodes it to float at its own rate, a 32-tap windowed-sinc resampler makes 48 kHz, mono goes to both sides and more than
  two channels to the front pair, then **Xbox ADPCM** like the disc's (72-byte stereo blocks of 64 frames; the inverse of
  `raw2_audio.c`'s decoder, the best of the 16 codes for each sample), with `fact` and a `smpl` chunk like the disc's (one loop, 0 to
  the last frame). Not PCM: the game's music player makes its stream Xbox ADPCM whatever the file says (`RAW2_AUDIO_LOG=1`: "stream
  ...: tag 105"), so PCM played as noise; only the intro logos' sounds read the header. Menus' and the intro's songs first, then the
  entrances. `<name>.src` remembers what it was made from (size, time,
  name): an unchanged song is not made again. `<name>.bad` the same for a file that could not be read. A song deleted takes its copy
  with it at the next start.
- The cache drive: the game copies its menu tracks to Z: and plays them from there; the port answers the copy without making it
  (`raw2_movie.c`) and the path layer reads Z: from the game folder. That fallback looks in the overlays first now (`from_overlay` in
  `xboxrecomp/src/kernel/kernel_path.c`).
- A song not ready when the game opens its track (a first start with many songs): the game's own plays that once.

## Checked (23 Dec 2026, hidden, muted, the mix recorded with `RAW2_AUDIO_DUMP`)

| What | Seen |
|---|---|
| 61 entrance songs (MP3, 44.1 kHz, a tone of its own each) and a 20 s menu song | all 62 ready 8 s after the start (0.1 s a song); in a match the entrance tones on pitch, the wrestlers' in turn (Chavo Guerrero 576 Hz, Kurt Angle 732 Hz, Brock Lesnar 564 Hz) |
| A 10 s song for an entrance of 54 s | heard without a break all through it: the loop works. An entrance does not end with its song (one of 32 s with a 40 s song) |
| A converted file decoded again as the port does (`adpcm_check.py`, scratch) | 20.0 s, the loop over all of it, a quiet tone 20 to 37 dB over the coding's error: the disc's own format and quality |
| MP3 44.1 kHz stereo, FLAC 48 kHz mono, M4A (AAC) 32 kHz, WAV 22 kHz for the intro logos and the Exhibition menu (as PCM, before ADPCM) | each opened in place of the game's (`[PATH] from mod`), the tones at 440 / 660 / 880 Hz where the logos' music is; the 22 kHz WAV made 20.0 s at 48 kHz |
| WMA (wmav2, 44.1 kHz) for a logo, 0.1.5 build | played in its place |
| A second start | "4 as before", nothing made again; a song touched: made again (0.1 s) |
| A file Windows cannot read (`.ogg` without the codec, a junk file) | logged, not used, the game's own plays; not tried again while it is the same file |

## Not checked

The Exhibition and other menus' tracks in the game (the test's route went past them); the title screen and the main menu have
no track to replace: their sound is the intro movies' own (`int_han.xmv`, `int_tit.xmv`). On a busy hard disk the first start with
many songs may still be converting when the game opens a track: the game's own plays that once. 
Ogg Vorbis and Opus (need Windows' Web Media Extensions); a long song for an entrance with the game's own timing of entrances;
very loud modern masters next to the game's quieter music (no level matching is done).
