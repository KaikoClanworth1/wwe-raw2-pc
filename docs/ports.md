# Reports and suggestions: Kaiko's Ports

The player can send a report or an idea from the launcher to the owner's page, and read the answer there later. The server and its rules
belong to the SvR 2011 project (`port/docs/KAIKOS_PORTS.md` there). Our id is **`wwe-raw2`**, registered 16 December 2026; it is public, not a secret.

| File | What |
|---|---|
| `port/src/raw2_ports.c/.h` | sending, receipts, answers: plain C and Windows calls (WinHTTP, HTTPS) |
| `port/src/raw2_reportzip.c` | `raw2_reportzip_make_to_send`: the logs for sending |
| `port/src/raw2_ports_test.c`, `port/tools/ports_test.py` | the tests |

## Rules

- **Nothing is sent by itself**: only when the player presses the button, and the form says what goes. Never after a crash, never on a timer.
- Sent: the player's words, the contact if given, pictures the player chose; with the logs ticked: description of the PC, settings, the newest
  logs, crash texts, the recorded button presses of the last run, the list of the game's files (names and sizes).
- **Never sent**: minidumps and the pictures the port takes itself (both hold parts of the game), saves, the Windows user's and the PC's name
  (crossed out, `raw2_reportzip.c`), the names of chosen pictures. The folder the game is in does go along, in the log.
- The receipts (id and secret) are in `sent_reports.txt` in the game's folder. The secret is given once; without it the answer cannot be read.
  It must never get into a report zip, a log or a picture. Updates and Repair leave the file alone.
- A refusal's sentence (`error`) is shown as it is. No retry by itself.

## In the launcher

The pages Report a Problem, Suggest an Idea and My Reports: `port/launcher/raw2_launcher_ports.inc`, described in docs/launcher.md, "Reports". Their test starts a private server by itself:

    bash port/tools/build.sh raw2_launcher_test
    RAW2_PORTS_SERVER=<the server's code folder> python port/tools/ports_page_test.py        (a Python with aiohttp)

## Testing: never the live server

A hidden run (`RAW2_NO_WINDOW=1`) sends nothing unless `RAW2_PORTS_BASE` names a server on this PC; any address that does not begin with
`http://127.0.0.1:` is refused, in every build. Sending to the live server needs the owner's yes each time.

Start a private server (the guide, section 10) **on a free port of your own**: other chats use 8411 and others. Register `wwe-raw2` on it, then

    python port/tools/ports_test.py <raw2_ports_test.exe> http://127.0.0.1:<port>/svr <its data folder>      (RAW2_PORTS_SERVER=<the server's code folder>)

It allows five reports in ten minutes: start it again before each round.

## Checked (16 December 2026, private server)

32 checks: report with logs and picture, the same crash counted together, suggestion, the owner's question, answer, "fixed", forget; web addresses, too many
reports, large and wrong pictures; no server, a proxy's page, broken and very deep JSON, redirects; nothing sent elsewhere. A report made of a real
run's logs was searched for names, mail and network addresses: none.

Live server: one marked test report sent from the installed v0.1.0 launcher on 16 December 2026 with the owner's yes; taken and its state read back (20261216-211344-94e637).

The owner's question on it showed in My Reports, and an answer sent from there was taken.

Not checked: pictures and game logs on the live server, a slow or lost connection in the middle of sending, a proxy with a password.
