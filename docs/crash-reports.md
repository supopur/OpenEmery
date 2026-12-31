# Crash reports

When `oe-game` or `oe-editor` crashes, a window opens at once: **OpenEmery Bug Squasher**. It says what
happened, asks what the player was doing, restarts the program and, if the player presses **Send**, sends the report
to our own server ([below](#sending)). The report is also a text file. (D-190)
Players can also report a bug from inside the game ([below](#bug-reports)).
Errors in a mod's scripts, which the game survives, get a report of their own ([below](#script-errors)).

## How it works

| Part | What it does |
|---|---|
| `src/crash` (`oe::crash`) | in the game: writes what it is doing into the session record and catches the crash. In the window's program: reads the record, makes and saves the report |
| `apps/oe-bugsquasher` | the window; a program of its own, because a crashed program cannot be trusted to draw one |
| `src/render` `soft_ui.hpp` | draws the interface without a GPU: the graphics driver may be what crashed. Only macOS and Wayland need the GPU to bring the finished picture onto the screen |
| `src/drivers` `soft_window.hpp` | the window itself, clipboard, opening a folder, starting a program |

1. `crash::install` makes `crashes/session-<pid>.bin`, a fixed structure mapped into memory (`record.hpp`),
   and starts `oe-bugsquasher --watch <record>`. It sleeps until the game ends.
2. While the game runs, `crash::context("Map", ...)` and `crash::note(line)` write into the record. It is
   shared memory, so it survives the crash.
3. A crash writes the reason, the call stack and the running scripts. On macOS and Linux a signal handler
   does that inside the game; on Windows the watching program reads the stack from outside and also
   writes a minidump.
4. The watching program saves the report, then opens the window. A normal end removes the record.
5. If the window could not open, the next start of the program opens it for the record that was left.

The window stays on top until its first click or key: macOS does not let a program that just appeared
come to the front by itself.

`oe-game --render`, `--screenshot` and `--help` and a hidden editor report nothing.

## Script errors

When a script fails (a null object, an unknown function, a syntax error, a loop stopped by the watchdog),
the game goes on and collects the error (`oe/crash/script_errors.hpp`):

- file, line, message, the script functions running, and the code **10 lines above and below**, as the mod wrote it;
- the same error (file, line, message without its numbers) is kept once and counted, so one that comes on every tick costs one entry;
- at most 50 different errors a game are kept, the rest is only counted;
- calls of stubs, warnings and a script's own `System::Error` output are not errors.

For a watchdog stop, read the whole **Running** stack. The usual five-second wall-clock
budget starts at the host call (`LegacyScriptHost::Impl::invoke`). CINT checks the time
every 1,024 loop checks across the interpreter (`G__oe_check_loop`). The reported line
shows where CINT noticed the timeout. A short inner loop can appear there after a
caller has already spent most of its budget, including time inside engine functions.

The player sees one line, "This mod has script errors. Esc shows them.", and the Esc menu's **Show** opens
a page with every error and its code, for `oe-game`'s own menu (not `--legacy-ui`). The report is written at once for each new
error, with the mod, map and system like a crash report, and again with the final counts when the game ends.

The way there: `LegacyScriptHost::Options::on_error` -> `server/src/session.cpp` -> `crash::script_error`. The
collection belongs to the process that runs the server: guests of a multiplayer game do not see the host's.
`oe-viewer` writes no report; it has `--log-stubs`.

## Bug reports

**Report a bug** is in the Esc menu and above Credits in the main menu (`apps/oe-game/bug_page.cpp`, not with `--legacy-ui`). The page
has a text of up to 2000 bytes, the picture, which can be left out, and everything else that is sent, to read before
sending: mod, map, place of the camera, computer, last log lines and the errors in the mod's scripts.

- The picture is the game as the player saw it, HUD included, without the menu: the menu asks for it
  (`GameMenu::wants_picture`) and the viewer draws that one frame into a picture instead of the window. It is made
  smaller, to at most 1920 x 1200, and sent as JPEG. From the main menu there is none.
- In the editor it is **Help > Report a bug** (`apps/oe-editor/bug_dialog.cpp`): the same report with a picture of the whole
  editor window, the open mod and the open map or asset.
- In multiplayer the picture can show other players' names and chat.
- A text not sent yet stays while the program runs, also after closing the menu.
- Nothing is saved on the computer. If sending fails the page says why, and Send tries again.

## Sending

Reports go to `https://squasher.nazev.eu`, our own server (repository OpenEmery-Reports, whose `docs/protocol.md` has the
messages). **Nothing is sent without the player's consent:** the crash window, the bug report and the page of script errors have a **Send** button, and
the last has **Always send** (preference `send_script_errors`, off by default) for script errors only.

- `oe/crash/send.hpp`: `send(report)` for a crash, `send_script_errors()` for script errors, which a thread of their own sends, `send_bug(report)` for a bug report.
- A script error is sent once while the program runs, however often it happens, and at most ten are. After the server
  says "too many" (429) nothing more goes out until the next start. The server allows 30 reports an hour and five new
  errors of a mod a day from one address, so a badly broken mod is sent only in part.
- A report that did not get through is not tried again by itself. The player can press Send again.
- Sent are the text the player can read, the same facts as fields, the player's words, and `crashes/report-id.txt`: a random
  number made for reports, so that the server can count players. Minidumps never.
- macOS and Linux run the system's `curl` (`post_posix.cpp`), Windows uses WinHTTP (`post_windows.cpp`): both know the system's
  certificates and proxies. Redirects are not followed.
- `OE_REPORTS_URL=http://127.0.0.1:8444` sends to a server on this computer. Use it for tests: the default is the real one,
  also in developer builds.

## Files

In the preference folder of the program (`%APPDATA%\OpenEmery\oe-game`,
`~/Library/Application Support/OpenEmery/oe-game`, `~/.local/share/OpenEmery/oe-game`; the editor's is `oe-editor`):

| File | Content |
|---|---|
| `crashes/crash-<time>.txt` | a report; the last 20 are kept |
| `crashes/scripts-<time>.txt` | script errors of one game; the last 20 are kept |
| `crashes/report-id.txt` | the random number sent with reports |
| `crashes/crash-<time>.dmp` | Windows: the minidump of the same crash |
| `crashes/session-<pid>.bin` | the record of a running program, or of a crash whose window is open |
| `OpenEmery.log` | the game's log. On macOS and Linux only when it was not started from a terminal |
| `OpenEmery.1.log` ... `.5.log` | logs of the last starts, 1 is the newest |

A report holds the version and commit, time, reason, mod, map, graphics driver, system, processor, memory,
running script functions, call stack, last log lines and the player's own words. The home folder, user name,
computer name and IPv4 addresses are replaced (`crash::scrub`). **A minidump is not cleaned**: it holds
memory of the program and may contain names and paths, so it never leaves the computer by itself.

## In code

- State worth seeing in a report: `crash::context(key, value)`; an empty value removes it.
- A new thread that runs scripts or deep recursion: `crash::prepare_thread()` first, or a stack overflow
  on it is not caught on macOS and Linux.
- What runs inside the signal handler must not allocate or lock (`capture_posix.cpp`).
- Windows: an exception nobody caught on a `std::thread` ends in `abort()`, and `set_terminate` holds for one thread
  only, so the handler of `abort()` asks for the exception (`describe_abort`).
- The paths given to `oe-bugsquasher` are UTF-8, which on Windows needs the manifest ([architecture](architecture.md)).

## Symbols

A frame is `<module>+<offset>`, with a function name where the program still has one. The offset becomes a line only with
the symbols of that very build:

- `packaging/macos/dmg.py` puts them into `out/macos/<image name>-symbols`. **Keep that folder** with every image given to players.
- Tagged builds upload `symbols-Windows` and `symbols-Linux`. GitHub deletes artifacts after a while: download them for a release.
- Other Release builds: configure with `-DOE_RELEASE_SYMBOLS=ON`.

```bash
atos -o oe-game.dSYM/Contents/Resources/DWARF/oe-game -offset 0xab1d20
llvm-symbolizer --obj=oe-game.debug --relative-address 0xab1d20
```

## The window

It follows the installer, with which it shares `apps/soft_app`: the title on Front, the warning tape, the page on Panel, the main action in
yellow at the bottom right (`page.cpp`). Under the title is a joke, one of `kLines` at random (the
maintainer's choice, an exception to the design rule of no jokes in errors); the report has none. It is drawn with `oe::ui::modern::Kit`; fonts and icons are inside the program.
Esc goes back from the report and closes the window from the first page.

## Checking

`OE_CRASH_TEST=memory|stack|abort|exception|thread` crashes the game or editor in that way right after its
start (`thread` is a stack overflow on another thread):

```bash
OE_CRASH_TEST=memory ./build/check/apps/oe-game/oe-game
```

`oe-bugsquasher --screenshot out.png <record> [--details] [--large]` writes a page as a picture.
That skips the real window, so also look at one after changing `soft_window.cpp`. `oe-game --screenshot out.png --page script-errors "<game>"`
draws the page of script errors with two made-up ones, `--page bug-picture` the bug report with a made-up picture, `--page pause` the Esc menu. Tests: `oe_tests_crash`.

State on 2026-12-30: all five kinds, a normal end, the game and the editor were checked on macOS and, in Release,
on Windows 11, there also with a folder named in Czech, Send to a local server and Restart. Not checked on Windows:
sending over HTTPS to the real server, and the bug report's page. **The Linux code has not been compiled or run yet.**

## Limits

- A program that is killed (`SIGKILL`, Force Quit, out of memory on Linux) looks like a normal end on macOS and Linux and
  gives no report. Neither does one that hangs.
- The macOS call stack follows frame pointers; a library built without them shortens it.
- In a multiplayer game only the host can send script errors.
- `oe-viewer`, `oe-sim` and `oe-tool` do not use it.
