# Decision log

Newest first. Each entry: decision, reason, rejected alternatives. Change a
decision by adding a new entry that supersedes the old one; don't edit history.

## D-008 — 2026-12-14 — No original save games, no network compatibility
The user decided: only maps and mods must load. Old saves and play against the
original game are out of scope. Frees the sim and net design entirely.

## D-007 — 2026-12-14 — Server-authoritative multiplayer with pluggable control policy
See [architecture.md](architecture.md#multiplayer). Rejected: deterministic
lockstep (interpreted scripts and float behavior across compilers make
bit-exactness unrealistic). The original "only the owner controls a unit" rule
is kept as the `legacy` policy, optional.

## D-006 — 2026-12-14 — Native formats: TOML, glTF, KTX2, Ogg
See [architecture.md](architecture.md#new-formats-native-codecs). XML is kept only
for reading and writing legacy files. Rejected: YAML (ambiguous typing,
whitespace-sensitive), JSON for hand-edited files (no comments), XML (verbose,
the original's UTF-16 XML is what we are leaving).

## D-005 — 2026-12-14 — UTF-8 everywhere internally
Legacy encodings (UTF-16LE XML, Windows code pages) are converted inside legacy
codecs only. Text rendering uses FreeType + HarfBuzz so all scripts render.

## D-004 — 2026-12-14 — Legacy scripts run on embedded CINT
The original `Em4.exe` embeds CINT (CERN ROOT's C/C++ interpreter) to run
`.script` files. Embedding CINT gives the same dialect and quirks. Rejected:
Cling/Clang JIT (stricter than CINT: rejects sloppy code mods rely on; large),
writing our own C++ interpreter (huge, never quite compatible).
**Open:** confirm CINT's license allows embedding in our license; confirm
which CINT version the game uses and that a 64-bit build behaves the same.

## D-003 — 2026-12-14 — License: GPL-3.0-or-later
Like OpenTTD, OpenMW and OpenRCT2: keeps forks open, standard for game
reimplementations. Mods are data and scripts interpreted by the engine and are
not affected by the engine's license. Rejected: MIT (allows closed commercial forks).
`LICENSE` holds the official GPLv3 text (added 2026-12-14).

## D-002 — 2026-12-14 — C++20, CMake, SDL3; GPU through SDL_GPU first
C++ because the mod API and CINT are C/C++. SDL3 for window, input and audio
devices. SDL_GPU uses Vulkan on Windows/Linux and Metal on macOS, so we get
Vulkan without maintaining MoltenVK. The `drivers` layer hides it, so a raw
Vulkan backend can replace it later if profiling shows a need.
Other libraries: Jolt (physics), miniaudio, pl_mpeg (original `.mpg` videos),
pugixml (legacy XML), Dear ImGui (editor, debug UI), zlib/miniz.
Rejected: Rust (FFI friction with a C++ script API), raw Vulkan from day one
(large up-front cost before anything is visible).

## D-001 — 2026-12-14 — Model / codec / driver architecture
Format-independent model types; codecs convert files; drivers wrap platforms.
Requested by the user because file formats, encodings and protocols will keep
coming up and must not leak into game logic. See [architecture.md](architecture.md).
