# Contributing to OpenEmery

Thanks for wanting to help. Much of OpenEmery is written with AI agents, so written notes and
docs matter a lot here.

## Ways to help

- **Test it** with your game and your mods, and report what breaks.
- **Tell us how the original behaves.** "In the original, when you do X, Y happens" is
  very valuable, especially for things no script describes.
- **Write code**: engine, editor, missing script functions
  ([script roadmap](docs/script-roadmap.md)).
- **Improve docs**, or contribute your own CC0 sounds and assets to
  [`data/engine`](data/engine/README.md).

## Reporting a bug

[Open an issue](https://github.com/supopur/OpenEmery/issues) and include:

1. Your system (OS, GPU) and the commit you built.
2. The game version and mods, with their versions.
3. The exact command you ran and what happened.
4. For a unit or script that misbehaves, run with `--sim --log-stubs --log-orders` and
   attach `stub-log.txt` and the console output.

Do **not** attach game or mod files.

## Rules that are never broken

- **No original game data or mod files in the repo**, ever. Keep them in `reference/`, which
  git ignores.
- **Clean-room reimplementation, not a decompilation.** No decompiled or disassembled
  code from `Em4.exe` or the Vision engine. We assume and infer function behavior from
  observed behaviour, file formats, logs, and public SDK declarations; describing them
  in your own words is fine.

## Making a change

1. Set up your machine: [docs/building.md](docs/building.md).
2. For anything larger than a small fix, open or comment on an issue first, so two people do not
   do the same work.
3. Fork the repository and make a short-lived branch from `main`.
4. Keep the change focused, and update the docs in the same change. If you learned something
   about a file format or the original game, write it down in `docs/`.
5. Add tests for what you changed and run them
   ([how](docs/building.md#running-the-tests)).
6. Open a pull request that says what changed, why, and what you did not check.

## Working together

- `main` should always build. Changes go in through reviewed pull requests.
- Rebase on the current `main` before a pull request is merged.
- A choice others must follow (a dependency, a format, an architecture rule) gets an entry in the
  [decision log](docs/decisions.md). Entries are numbered: if someone else took your number
  first, renumber yours when you rebase.
- Continuous integration does not run on pull requests yet, so say what you ran.
- Report security problems privately: [SECURITY.md](SECURITY.md).
- Be respectful; criticise code and ideas, not people.

Your contribution is licensed under [GPL-3.0-or-later](LICENSE); assets in `data/engine`
must be CC0 or public domain.

## Code in short

- C++20, formatted by `.clang-format` (4 spaces, 110 columns). Warnings are errors.
- Types `PascalCase`, functions and variables `snake_case`, members `name_`, constants `kName`.
- Errors are returned as `oe::Result<T>`, not thrown.
- Strings are UTF-8. Legacy formats and encodings stay inside `src/codec/legacy/`.
- Changes to game state go through commands, because single-player is already a client and
  a server ([multiplayer.md](docs/multiplayer.md)).

The full conventions are in [AGENTS.md](AGENTS.md) and [architecture.md](docs/architecture.md).

## Using AI tools

Welcome. Point your agent at [AGENTS.md](AGENTS.md). You are still responsible for what you
send: the two rules above apply, and say what you actually tested.
