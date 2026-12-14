# CINT 5.18 for OpenEmery

The C/C++ interpreter that the original game embeds to run `.script` files
(decisions D-004, D-009, D-015). Only `src/script` uses it; no other engine code
includes these headers.

- **Origin:** ROOT, branch `v5-34-00-patches`, commit
  `8943a403dfda3a5a46890c41757f4207526f7048`, folder `cint/cint`.
- **License:** MIT, Copyright (c) 2006 Masaharu Goto, see [COPYING](COPYING).
  Compatible with OpenEmery's GPL-3.0-or-later.
- **What was copied:** the interpreter library only: `inc/`, `src/` (without the
  generated `*_tmp.cxx` copies), the dictionaries `src/dict/Apiif`, `stdstrct`,
  `fakestrm` (no iostream binding: legacy scripts do not use iostreams), the
  portable `strlcpy`/`strlcat`/`snprintf`, `config/winnt.cxx`, `main/G__setup.c`.
  Not copied: build system, `cint`/`makecint` programs, runtime headers
  (`include/`, `lib/`, `stl/`), Reflex, other platforms' stream dictionaries,
  readline. The import commit holds these files unmodified, so `git diff` against
  it shows every OpenEmery change.

## Building

`CMakeLists.txt` builds the static library `oe::cint`: C as gnu89 and C++ as
gnu++98 (MSVC: its default C++ mode), CINT's own warnings off, and without the
sanitizers of the `asan` preset. `inc/configcint.h` replaces the file that
CINT's `configure` script writes. Macros: `G__SHAREDLIB G__ANSI G__ERRORCALLBACK
G__SIGNEDCHAR G__NEWSTDHEADER G__CINT_VER6 G__NATIVELONGLONG G__P2FCAST
G__STD_EXCEPTION G__HAVE_CONFIG G__NOMAKEINFO`, plus `G__64BIT`, and `G__OSFDLL`
(Unix) or `G__WIN32` (Windows), as configure sets them; `G__CINTBODY` only
while compiling the library itself. Code that includes CINT
headers needs the same macros: they are PUBLIC on the target.

## Changes for OpenEmery

1. **64-bit Windows (LLP64).** CINT keeps pointers in `long`, which has 32 bits on
   Windows x64. `tools/cint_llp64.py` rewrote every `long` of these sources to
   `G__long` (and `unsigned long` to `G__ulong`), printf/scanf `%l` conversions in
   string literals to `%" G__LFMT "`, and `strtol`, `strtoul`, `atol`, `labs`,
   `LONG_MAX`, `LONG_MIN`, `ULONG_MAX` to `G__` macros. `inc/G__long.h` (new)
   makes these `long` on LP64 platforms (macOS, Linux: no change from upstream)
   and `long long` on 64-bit Windows. Where CINT overloads both `long` and
   `long long` the second overload is skipped when they are one type
   (`G__LONG_IS_INT64`; `src/value.h`, `inc/CallFunc.h`, `src/CallFunc.cxx`,
   `src/dict/Apiif.cxx`). The script type `long` is therefore 64 bits on every
   64-bit platform. Define `OE_CINT_LLP64` to compile the Windows variant on any
   platform.
2. `inc/G__ci_fproto.h`: `register` removed from two parameters (C++17 rejects it
   in headers our C++20 code includes).
3. `src/dict/stdstr.h` copied from upstream `lib/stdstrct/` (needed by `stdstrct.cxx`).
4. **Source hook** (`src/loadfile.cxx`, `inc/G__ci.h`, `src/global.h`):
   `G__oe_set_source_hook(hook)`. `G__loadfile` asks the hook for a file's source
   before it looks at the disk, so the host can serve scripts from its virtual
   file system (inside compressed containers, with `mod:` paths).
5. **MSVC:** `G__CINTBODY` defined for the library (as upstream's build does);
   `src/g__cfunc.c` built with `/Od` (as upstream); `G__gets` uses `fgets`
   (`gets` is gone from the C runtime).
6. **Error callback** (`src/disp.cxx`, `G__fprinterr`): with a callback set,
   messages are formatted in memory (`vsnprintf`) instead of being measured by
   printing into `/dev/null` and re-reading a consumed `va_list`.
