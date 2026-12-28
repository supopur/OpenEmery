<div align="center">

# OpenEmery

**A new, open-source engine for _Emergency 4_ / _911: First Responders_**

Your copy of the game. Your mods. A modern engine underneath.

![License: GPL-3.0-or-later](https://img.shields.io/badge/license-GPL--3.0--or--later-blue)
![Language: C++20](https://img.shields.io/badge/C%2B%2B-20-00599C)
![Platforms: Windows, Linux, macOS](https://img.shields.io/badge/platforms-Windows%20%7C%20Linux%20%7C%20macOS-555)
![Status: early development](https://img.shields.io/badge/status-early%20development-orange)

[What is it?](#what-is-it) · [Progress](#progress) · [Quick start](#quick-start) · [Contributing](CONTRIBUTING.md) · [Docs](#documentation)

</div>

---

## What is it?

Emergency 4 is a 2006 game about running fire, police, ambulance and rescue units. Its
modding community is still busy, but the engine is old: 32-bit, Windows only, and it runs
out of memory with big mods.

OpenEmery is a clean-room reimplementation (not a decompilation) that rebuilds that
engine from scratch, the way [OpenTTD](https://www.openttd.org/) and
[OpenMW](https://openmw.org/) did for their games. We infer and assume function
behaviour from observed gameplay, file formats, and public SDK declarations. **You bring
your own copy of the game**, this project contains none of its files.

What we are aiming for:

| | |
|---|---|
| **Your mods work** | Existing maps, models and C++ scripts, unchanged |
| **Runs everywhere** | Windows, Linux and macOS, 64-bit |
| **Fast and stable** | Multithreaded, modern GPU APIs, broken mod files never crash it |
| **Looks and sounds better** | New lighting and shadows, a physical fire simulation, weather |
| **Bigger multiplayer** | More than 4 players, flexible control of units |
| **Better tools** | A much better editor and a richer modding API |

Not planned: loading original save games, or playing online against the original game.

## Progress

> [!NOTE]
> OpenEmery is **not a finished game yet**. You can open the original maps, order units
> around, fight fires and treat casualties, but plenty is missing or rough. The 20 base
> campaign missions succeed in accelerated automated tests; they have not been played through.

<p align="center">
  <img src="docs/assets/progress.svg" alt="Progress: file formats, viewer, audio and script host are done; research, build system, gameplay, editor, mod support and Wegberg are nearly done; multiplayer and the modern API are in progress." width="800">
</p>

The details are in the [roadmap](docs/roadmap.md) and the
[script roadmap](docs/script-roadmap.md).

## Quick start

You need **Git**, **CMake 3.25+**, **Ninja**, a **C++20 compiler** and your own
**installed copy of the game**. Everything else is downloaded by the build if your system
does not have it.

```bash
git clone https://github.com/supopur/OpenEmery.git
```

```bash
cd OpenEmery
```

```bash
cmake --preset release
```

```bash
cmake --build --preset release
```

Launch OpenEmery with the path to your game folder, or omit the path to choose it in the menu.

```bash
./build/release/apps/oe-game/oe-game "/path/to/911 - First Responders"
```

In the [main menu](docs/game.md), choose **Modifications** to load a mod, then **Free Play**,
**Campaign** or **Multiplayer** for four-player [LAN](docs/multiplayer.md#lan-play) and
[internet play](docs/multiplayer.md#internet-play) (requires the optional `oe-online` helper).

**[Building and development setup](docs/building.md)** has the per-system install steps,
controls, mods, tests and fixes for common problems.

## Contributing

Help is welcome, and not only with C++: testing, bug reports with mods, notes on how the
original game behaves, sounds and docs all count.

**[Read CONTRIBUTING.md](CONTRIBUTING.md)**

## Documentation

| Read this | For |
|---|---|
| [Building and development setup](docs/building.md) | Compiling, running, testing |
| [Architecture](docs/architecture.md) | How the engine is put together |
| [Modding API](docs/modding/openemery-api.md) | What OpenEmery adds for modders |
| [Editor](docs/editor.md) | `oe-editor`, as it is today |
| [File formats](docs/formats/README.md) | The original game's files, documented |
| [Decision log](docs/decisions.md) | What was decided and why |
| [AGENTS.md](AGENTS.md) | The full map of the repo and its rules (written for AI agents, useful for people) |

## License

[GPL-3.0-or-later](LICENSE). The engine's own data in [`data/engine`](data/engine/README.md)
is CC0, except the Sofia Sans font (SIL Open Font License).

_Emergency 4_ and _911: First Responders_ are trademarks of their respective owners. This
project is not affiliated with them and contains none of their files.
