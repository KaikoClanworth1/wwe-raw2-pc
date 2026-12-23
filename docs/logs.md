# Logs, problems, crash and hang reports

Area: logs. Code: `port/src/raw2_log.c`, `raw2_trail.c`, `raw2_report.c`, `raw2_report_crash.c`, `raw2_report_stack.c`,
`raw2_reportzip.c/.h`, `raw2_mem.c`, `xboxrecomp/src/kernel/xbox_print.c/.h`. Tools: `port/tools/report_open.py`, `report_symbols.py`.
What was and was not tested is at the end.

## What the player has

Everything is in `Logs\` beside the game:

| File | What | Kept |
|---|---|---|
| `problems.txt` | only what went wrong, one line each with where in the game it was; the same again is counted | 256 KB, the newest half stays |
| `session_<date>.txt` | one run: PC, settings, what the player did, what the port did | 5 runs, 24 MB each at most |
| `crashes\crash_<date>.txt .dmp .png` | a crash: reason, stacks, state, minidump, last picture | 10, 3, 3 |
| `crashes\hang_<date>.txt` | a game that stood still: every thread | 6 |
| `input_<date>.rec` | the controller input of one run | 3 |
| `reports\RAW2 report <date>.zip` | a report to send | 10 |
| `running.txt` | there while the game runs; found at the next start, it says the last run was cut off, and what Windows wrote down since it began (`raw2_log_windows.c`: a crash past the port's handler with its module and code, closed as not responding, the graphics driver restarted, the PC off) | |

`raw2_log.txt`, `raw2_console.txt` and `xbox_kernel.log` are gone; a start deletes old ones.

- **F8** makes a report at any time, also of a game that stands still.
- **After a crash** a message says so, with one button that makes the report and opens its folder. It is shown by a second copy of the
  program (`--crashed`), so nothing depends on the crashed one.
- Settings, `[log]`: `level` 0 only problems, 1 normal, 2 with files, memory and the Xbox kernel's calls, 3 everything; `input` 0 no recording.

## For the other areas

- `raw2_log("area", "...")` as before. The same message (same format) more than 8 times in 10 s is counted, not written.
- `raw2_problem("kind", "...")`: something went wrong. Use it for what a player would notice or we must know. Numbers do not matter for
  "the same again".
- `raw2_trail("event", "...")`: something the player did or the game began; the last ones are in every report. Setting changes come by themselves.
- `raw2_report_save(category, details, zip_path, n)` in the game, `raw2_reportzip_make(folder, category, details, zip_path, n)` without it
  (the launcher: link `raw2_reportzip.c`, `user32`, `advapi32`).
- `fprintf(stderr, ...)` in any C file of the port or the runtime lands in the log (`xbox_print.h` is put in front of each by CMake). Lines that
  are problems are recognised by `k_rules` in `raw2_log.c`: add a rule when you add such a line.
- A `TerminateProcess` of your own: call `raw2_log_ended()` first. `ExitProcess` and `exit` need nothing.

## How it works

**The log** is a queue in memory. A thread of its own writes it to the file four times a second, at once for a problem; the game's thread
never waits for the disk. Input recording works the same way: written on the game's thread it once held a frame for 172 ms.

**Where in the game** (`raw2_trail.c`) is read from the game's memory once a frame; nothing of the game is hooked.

| Address | What |
|---|---|
| `271F84` | what runs: 1 match, 2 story scene, 3 season, 4 menus, 6 intro, 7 title screen |
| `39A198` | phase of the match: 1 loading, 6 versus screen, 8 / 9 / 12 entrances, 3 in the ring, 4 leaving |
| `3A986C` | the match clock, 60 a second (equal to the clock on screen) |
| `39D960` | the match as set up: byte 2 type, 3 participants (`Participation.csv`), 8 how many, `C` arena |
| `39D978` + 16 n | participant n: byte 0 pad (4: the PC plays), 1 who, 3 side |
| `2F0F78` + `9E4` n | name of superstar n, created ones too (`81 8F` is a space) |
| `39A22C` -> -> | menus: +0 mode, +4 screen, +1C the modes (44 each, name at +4), +2C the screens (4C each, name at +1C): the names of `Flow.csv` |
| `39ACF8` | season: +0 is 2 during its match or scene, +2 screen, +20 year, +21 month, +22 show, +24 match |
| `268628` + `80` n | the game's own name of season screen n (`SEASON_STAND_MAIN`) |
| `271B90`..`271C98` | the game's own names of match types, participants, time limits, arenas |

**A crash** is written by a thread that exists since the start. First the reason, registers and place (on disk at once), then state, stacks,
all threads, minidump, picture. Names need no symbol file: the dispatch table in the exe says which function of the game an address is
(`sub_0009BE90`); the port's own functions come out as `exe+0x1234` and are named here by `report_open.py`.

The game never goes on after a fault in its own code: a function that stopped half way may have left a broken list or a broken save in
memory. A call through a bad pointer is the one thing that is skipped (the stack is put right), and it is a problem line with the address
and who called.

**A hang** is 20 s without a new picture. Not counted: files being read (then only after two minutes, and it says so), a window being dragged,
a debugger, a PC that slept, movies, the first 90 s, and the game's own
message that loading or saving failed, which waits for a button without drawing (that is a problem line of its own, `save`). The report has each thread's stack, CPU time, whether it works or waits, for which lock,
object or file and since when, and who holds the lock.

**A hitch** is a frame over 50 ms and over 2.5 times the usual, outside of loading. The line says what it was spent on (textures, shaders, showing,
files) and, from a look at the game's thread 80 ms into the frame, where it was.

**Privacy.** The zip leaves out the Windows user name (after `\`, `/` or `=`, in text and in the minidump) and the PC's name. Saves are not
in it. Nothing is sent by the program.

## For us

```bash
python port/tools/report_open.py <report.zip>...        # summary, named stacks, files against the disc; several: equal faults grouped
python port/tools/report_open.py <report.zip> --full --play
python port/tools/report_symbols.py [exe map]           # for every exe that leaves this PC: keeps port/symbols/<build>.txt.gz
```

A test run writes to `port/runs/<name>.logs/`, with level 3, and everything also to `port/runs/<name>.err`.

| Switch | |
|---|---|
| `RAW2_LOG_LEVEL=1` | the log a player gets |
| `RAW2_TEST_FAULTS=<s>` | one of each problem, a frame apart |
| `RAW2_TEST_CRASH=<s>`, `RAW2_TEST_CRASH_KIND=read, stack, abort, helper`, `RAW2_TEST_CRASH_ZIP=1` | a crash, and its zip |
| `RAW2_TEST_HANG=<s>,wait` or `,spin`, `RAW2_HANG_SECS=<s>` | stands still for 30 s |
| `RAW2_TEST_REPORT_AT=<s>` | a report as with F8 |
| `RAW2_TEST_WIN=<s>` | each match ends after that many seconds on its clock, player 1 wins: tournaments and seasons in minutes |
| `RAW2_LOG_DIR=own` (run.sh) | logs beside the exe, as a player has them |
| `RAW2_DUMP_AT=<s>,<s>` | the game's 64 MB, to find things in |
| `RAW2_INPUT_PLAYBACK=<file.rec>` | a recorded input again |
| `RAW2_EXE=<exe>` | another exe for `run.sh` |

## What was tested (16 December 2026)

All runs were hidden, muted and scripted, on this PC, which was busy with other chats' work.

| What | How | Result |
|---|---|---|
| Each kind of problem | `RAW2_TEST_FAULTS` inside a match, then a report, read with `report_open.py` | all ten are in the zip, with match, wrestlers and clock |
| Crash: bad write in a match, stack overflow, `abort()`, another thread | `RAW2_TEST_CRASH` | report, names, picture and zip each time |
| Hang, waiting and working | `RAW2_TEST_HANG` | found, "not working" and "working hard"; "goes on" when it went on |
| The zip writer alone | a small program | other tools open it; all contents come back equal; the name is gone from text, `.ini` style values and the minidump |
| What the trail costs | measured by itself | 1.2 to 1.3 microseconds a frame, of about 5400 the game's thread works |
| Where in the game | pictures beside the trail | menus, match, entrances, clock, season month and show agree |
| Recorded input | played back | the same screens and match within 0.2 s |
| The message after a crash | drawn off the screen | looked at |

**Found with the logs, and fixed: saves were lost.** A start with a saved game often wrote a new, empty save over it (5 of 5 starts measured,
and 7 of 11 before that), or said that loading failed. Cause: `kernel_file.c` remembered a folder's listing by its Windows handle and did not
forget it when the folder was closed; the next folder with the same handle value then looked empty, so the game found no save. Now
`xbox_dir_forget` is called at each close: the save was loaded, and left unchanged, in all 15 starts that reached it (a sixteenth ended before). Any other Xbox port that
uses this `kernel_file.c` has the same fault: Buffy (TVS) and Chaos Bleeds do not forget the listing either (read there, not run).

Otherwise the modes showed no fault of the game: exhibition (normal, tag, fatal 4 way, battle royal, Hell in a Cell), King of the Ring, a
tournament and a Royal Rumble to their results, five shows of a season (RAW, SmackDown, Backlash, RAW, into SmackDown), a superstar edited
and saved in create mode, and that save loaded after a restart. Matches were ended after 8 s by `RAW2_TEST_WIN=8` (the game's own "match decided", player 1 the winner).

**Not tested**

- F8 and its message on the picture, the crash message on a real screen, and a real controller pulled out: hidden runs have no window and no pad.
- A graphics driver that really fails, a full disk, a slow disk, Wine. A dragged window, a sleeping PC and a debugger in the hang watch.
- Whether a fight played back goes blow by blow the same: the playback follows the clock, not the frames.
- A match that ends by itself after its full length, and longer seasons.
- A superstar in a new slot of create mode, and used in a match: the script had edited The Rock.
- The mode runs above were made before the fix of the saves; each began without a saved game.

## How the other ports do it

| | SvR 2011 | X-Men Destiny | Buffy (TVS) | Chaos Bleeds |
|---|---|---|---|---|
| Session log | parts of 5 MB, queue | spdlog | one file, written directly | stderr to a file |
| Problems log | no | yes, equal lines folded, with hitches | no | no |
| Crash report | text, then stack, then minidump | same code | text, trail, minidump | a few lines in the log |
| Hang | a pass stuck for 3 s, all threads | none | no frame for 20 s, all threads | no frame for 15 s |
| Where in the game | match black box | capture key | trail of events | level and players |
| Report zip | yes, also sent to a server | no | yes | a folder |
| User's name removed | Mod Maker only | no | no | no |

**What proved useful in players' reports**

- The reason and registers on disk *before* the slow stack and minidump: earlier crash files were missing or empty (SvR `crash_report.cpp`).
- The match black box and the dump of all threads of a stuck game (SvR `docs/FREEZE_SIGNATURES.md`).
- The problems log: "the file to ask players for" (guide, section 14). Its hitch lines found a cache written inside a frame.
- The PC's memory and disk load: a freeze report showed 93 % memory in use.
- An equal-fault signature, with a list of harmless lines: five reports were once all grouped under one harmless line.
- CPU time beside each thread's stack: "a stack can lie about a hang".

**What went wrong there**

- Log lines written and flushed on the game thread cost stalls of 0.4 to 1.1 s.
- A report arrived with a 5-line setup log only. The first facts must be in a file the report always carries (here `pc.txt`, `files.txt`).
- A loading PC was called a hang.
- The session file was missing from every report for two rounds. A test must open the zip and check each file.
- No port handles a debugger, a dragged window or a sleeping PC in its hang watch, or limits the crash files it keeps.

**What was missing here at the start**: a problems log, the trail (stubbed out), report zips, a hang report that knows about loading, and
logs kept for more than one earlier run. The runtime's lines went to a second file, and its kernel log to a third.

## A run that ends with no word of its own (v0.1.4)

- **The graphics device lost** (driver restarted, reset or hung): `gpu_d3d11.c` calls `gpu_on_device_lost`, and `raw2_report_crash.c` ends the game
  with a crash report that says so in plain words (and suggests a newer driver or a lower ANTI-ALIASING). Before, Present went on failing.
  Test: `RAW2_TEST_GPU_LOST=<n>` (the n-th present). Checked hidden: report, picture and dump written, problem line as above.
- **Cut off with nothing in the log** (a driver ending the process, a fail fast): the next start reads Windows' event logs since the run
  began. Test: `RAW2_TEST_CRASH=<s> RAW2_TEST_CRASH_KIND=fastfail`, started **from PowerShell**: Git Bash's error mode, which its children
  keep, stops Windows from writing the crash down (checked: then nothing is found). Checked: "Windows: the program crashed in wwe_raw2.exe
  (code 0xc0000409 ...)" at the next start.
- **Not checked:** a real driver reset (no forced TDR here), events 1002, 4101 and 41 (no such event on this PC in 30 days; the queries
  ran without error).
