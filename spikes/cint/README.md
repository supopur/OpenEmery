# Spike: CINT on 64-bit Apple Silicon (2026-12-14)

Goal: prove that the original game's script interpreter, CINT, can run EM4-style
scripts inside a modern 64-bit host before we build on it (decision D-004).

**Result: works.** Tested on the reference laptop (arm64), macOS, Apple clang 21.

| Check | Result |
|---|---|
| CINT builds natively for arm64 | yes, with the patches below |
| EM4 dialect: script class deriving an engine class, file-scope globals, default args | yes |
| Non-static helper method called without an object (`KHHelper::Init(x)`) | yes: CINT allows it (mods depend on this) |
| Host embeds `libCint_static.a`, host code compiled as C++20 | yes |
| Compiled API classes bound through a generated dictionary | yes |
| Script object created by the host and viewed through its compiled base class | yes |
| Pre-resolved method call from C++ into the script (`G__CallFunc`) | yes, about 1.2 µs per call |
| Variadic engine functions (`System::Log(fmt, ...)`) | **CINT's generated stub fails on arm64**; our own stub works (below) |

## Building CINT

Source: ROOT's `v5-34-00-patches` branch, folder `cint/` (MIT license,
Copyright 2006 Masaharu Goto). Fetch only that folder:

```bash
git clone --depth 1 --filter=blob:none --sparse --branch v5-34-00-patches https://github.com/root-project/root.git root5
cd root5 && git sparse-checkout set cint && cd cint
CXXFLAGS="-std=gnu++98 -w -I/opt/homebrew/opt/readline/include" \
CFLAGS="-std=gnu89 -w -I/opt/homebrew/opt/readline/include" \
./configure --arch=macosx64 --readlinelib=/opt/homebrew/opt/readline/lib/libreadline.a
```

Then, before `make`:
1. `tool/rmkdepend/main.c`: remove the two `extern int fchmod();` lines (they
   clash with macOS headers under clang's C23 default).
2. `Makefile.conf`: set `G__CFG_STREAMDIR := libcxxstrm` (the script picks the
   GCC libstdc++ dictionary; macOS uses libc++).
3. `make -j10`. Building the optional `ipc.cintdll` fails; it is not needed.

For the engine we will instead build CINT from CMake as a third-party library,
compiled as gnu++98/gnu89, and without readline (only the interactive prompt uses it).

## Findings that shape the legacy script host

1. **`object` is not a CINT keyword.** `#define object class` does not work:
   CINT turns the macro into a typedef. And `object` members have no `public:`,
   yet the engine calls them, so `object` must behave like **`struct`**. The host
   rewrites a leading `object Name` to `struct Name` before giving the source to CINT.
   **Open:** confirm how the original treats `object` used elsewhere (e.g. as an identifier).
2. **CINT does not provide `snprintf`** (nor `StrCompare`, `StrFind`). The SDK
   lists them under Stdutil: the engine provides them, and so do we.
3. **Variadic functions need our own stubs.** CINT forwards `...` arguments by
   copying them onto the stack in a per-CPU layout (`G__va_arg_put`), which has
   no entry for arm64 macOS ("Variable argument is not supported for this
   platform"). We generate the bindings from `api/legacy/em4-script-api.json`
   anyway, so the generator emits, for variadic functions, a stub that formats
   the typed CINT argument list itself (`vafmt.h`, `FormatFromCintArgs`) and
   calls a non-variadic engine function. Only 5 SDK functions are variadic.
   This is also the portable design for Windows and Linux.
4. **Case-insensitive file systems bite.** On macOS, `#include "Api.h"` (CINT)
   picked up our own `api.h`. Name our headers so they cannot collide.

## Files

- `host.cxx` — embeds CINT, loads `cmd.script`, creates the script object,
  calls `CheckPossible`, times 100 000 pre-resolved calls.
- `spike_api.h/.cxx` — stub engine API (`GameObject`, `CommandScript`, `System::Log`, `StrCompare`).
- `vafmt.h` — printf-style formatting from CINT's typed argument list.
- `cmd.script` — EM4-style command script for the embedded host.
- `dialect.script` — interpreter-only dialect test as a mod would write it; CINT rejects
  it (`object`, `snprintf`). `dialect_pp.script` is the same after the host's rewrite
  (`object` → `struct`; `snprintf` → `sprintf` only because this test has no engine to
  provide it) and runs: `cint dialect_pp.script`.

The dictionary is generated with:
`cint -w1 -zSpikeApi -nSpikeApiDict.cxx -D__MAKECINT__ -DG__MAKECINT -c-1 -A spike_api.h`,
then the `System::Log` stub is replaced by a call through `FormatFromCintArgs`,
and the host must call `G__add_setup_func("SpikeApi", G__cpp_setup)` before `G__init_cint`.
