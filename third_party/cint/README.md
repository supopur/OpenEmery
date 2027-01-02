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
7. **No interactive debugger** (`src/pause.cxx`): `G__pause` returns at once. Upstream
   drops into a prompt that reads stdin after some errors.
8. **Watchdog** (`src/loadfile.cxx`, `src/parse.cxx`, `src/bc_exec_asm.h`):
   `G__oe_set_loop_hook(hook)`. Every 1024 backward jumps of a loop (interpreted
   loops, and the bytecode jumps `JMP`, `CNDJMP`, `CMPJMP`, `INCJMP`) CINT asks the
   hook; when it says stop, CINT reports "script stopped by the watchdog" and leaves
   all functions as after an error.
9. **Error state** (`src/loadfile.cxx`): `G__oe_error_state()` and
   `G__oe_clear_error()` let the host see and reset an error after a call.
10. **Null objects** (`src/var.cxx`): assigning to or from a null object of class
    type (`G__letstruct`, `G__classassign`) is an error instead of a `memcpy` through
    the null pointer.
11. **Namespace variables seen from member functions** (`src/var.cxx`,
    `G__searchvariable`): a variable found in an enclosing namespace keeps an
    absolute address. Upstream kept the object's offset and read `object + address`
    (crash in mission 10: `for (i = 0; i < MAX_HINTS; ...)` in a constructor).
12. **Character arrays in a namespace** (`src/var.cxx`, `G__allocvariable`):
    `const char NAME[] = "...";` at namespace scope got no storage (a null array;
    bytecode that passed it to a function then read below its stack). Upstream
    treated namespace members like class members, whose address is an offset.
13. **Bytecode stack guard** (`src/bc_exec_asm.h`, `LD_FUNC`): a call whose
    arguments are missing from the stack is an error instead of a read below it.
14. **Zeroed runtime storage** (`src/malloc.cxx`): variables created while running
    get zeroed memory, as variables created while loading already did. Scripts print
    char buffers they never filled; garbage there read past the buffer.
15. **Arrays of compiled objects in a namespace** (`src/scrupto.cxx`,
    `G__free_struct_upto`): destroyed with one destructor call that knows the count
    (they were made by one `new[]`), as globals are; upstream deleted each element on
    its own. The element size of interpreted arrays is now that of their class.
16. **Declaration state after a failed load** (`src/loadfile.cxx`, `G__loadfile`): the
    scope being defined (`G__tagdefining`, `G__def_tagnum`, `G__def_struct_member`, the
    static/const flags, ...) is saved and restored, like the rest of the parser state
    already was. An error in the middle of a namespace left it set, and the next file's
    globals were declared in the failed file's scope (not found, or read as 0).
17. **Strings compare by text** (`src/opr.cxx`: `G__bstore`, `G__cmp` and the new
    `G__oe_string_operands` / `G__oe_string_equal`; `src/expr.cxx`: `G__btest`;
    `src/pcode.cxx`: `G__CMP2_equal`, `G__CMP2_notequal`). When both operands of `==`
    or `!=`, or a `switch` value and a `case` label, are non-null `char*` values (CINT
    type `'C'`, one level of pointer: string literals, `char` arrays and `char`
    pointers alike), they are compared with `strcmp`, in the interpreter and in
    bytecode. Everything else keeps comparing values, so a null `char*` equals only
    another null pointer (`name == NULL` is still a pointer test), and pointers to
    objects compare addresses. Upstream compared the addresses, so `switch (name) {
    case "x": … }` and `name == "x"` never matched a string the engine passed in. The
    original game's missions select every timer, trigger and action handler this way,
    many with `const char NAME[]` arrays as case labels, which no address can match;
    the original's interpreter therefore compared the text. Case matters, as in
    `strcmp` (**likely**: the missions spell each name the same way where they start a
    timer and where they test it). Test: `tests/script/scripts/string_compare.script`.
18. **Array declarations run twice** (`src/var.cxx`, `G__letvariable`). There is no block
    scope, so a `char s[] = "..."` in a loop, or in both arms of an `if`, declares the same
    variable again. Upstream read the empty `[]` as an index ("Array index out of range"),
    both interpreted and in loop bytecode; KH's call manager stopped there. The new string
    now replaces the old one, and a `[]` declaration is left out of bytecode. Test:
    `tests/script/test_legacy_host.cpp`.
19. **An arm that is only compiled** (`src/var.cxx`, `G__letvariable`): while a loop is
    compiled, the declaration in the `if` arm not taken no longer resets the object that
    the other arm constructed under the same name ("called on a null object"; KH's alarm
    system callouts). Same test.
20. **Temporaries behind `&&` and `||`** (`src/expr.cxx`, `G__OE_CHECK_BRANCH_TEMPS`): when
    the right side builds a temporary object, the statement is left out of bytecode. Upstream
    destroyed the temporary after the statement even when the right side had been skipped
    (a crash in KH's demonstration callouts). Test:
    `tests/script/test_police_game_data.cpp`, "KH: callouts from the debug panel spawn".
21. **A temporary assigned to a data member in a loop** (`src/var.cxx`, `G__letvariable`):
    `mPerson = Person(obj);` in loop bytecode resolved the member of `this` wrongly after
    building the temporary ("Person::operator= called on a null object": base missions 6, 8
    and the tutorial stopped in `Start`). Such a statement is left out of bytecode. The same for a
    local: `t = GameObject(list.GetObject(i));` in a loop left the function without its object, and
    the next call to a sibling method failed with "not defined in current scope" (AUBMP's
    firefighters could not get equipment). Test:
    `tests/script/test_legacy_host.cpp`.
22. **A conditional with `::` in a branch** (`src/fread.cxx`, `G__getstream`): `cond ? Ns::F(x) : y`
    was split at the first `:`, the one of the scope operator, and failed with "Symbol Ns is
    not defined in current scope" (and the statement did nothing). `::` is no longer an end mark.
    KH's water logic writes `obj.HasCommand("Pumpenstand") ? OEData::GetBool(&obj, "..") : true`;
    its pump never fed the hose. Test: `tests/script/test_legacy_host.cpp`, "a conditional with a
    scope operator".
23. **`Type name = expr;` in a loop body** (`src/decl.cxx`, `G__define_var`, the copy-constructor
    branch of a class object's declaration): the loop is no longer compiled to bytecode and runs
    interpreted (as README changes 18, 19, 20 and 21 do for their forms). Seen in KH's
    `FOXCallManager.script` and `FOXCMHelper::SpawnCall`: a member function ran `for (...) { Person p
    = Game::CreatePerson(...); ... }` and afterwards `ShowEvent(...)` failed with "not defined in
    current scope", or `this->...` with "Can't use 'this' pointer in static member func" (the
    interpreter's `G__tagnum` / `G__store_struct_offset` were left changed by the loop's bytecode),
    and in a small script the same loop crashed in `malloc` in `Game::CreatePerson` on a later call
    (heap corruption). Cause (**likely**, from reading the code; the declaration's bytecode is the
    temporary of the returned object, the copy constructor, `SETSTROS`/`POPSTROS` around the
    previous object's destructor, `REDECL`, and `SETTEMP`/`FREETEMP` for the temporaries it saw while
    compiling the first pass, which the bytecode pass does not create the same way): the interpreted
    path of the same declaration (`G__class_2nd_decl`: destroy the previous pass's object, keep the
    new one) is what ordinary code outside loops uses and is sound. An explicit constructor call
    (`Vector v = Vector(1, 2, 3);`) and a default constructor keep their bytecode. Tests:
    `tests/script/test_create_objects_bridge.cpp`, three "loop_scope" cases.
24. **Cross-script globals** (`src/var.cxx`, `G__searchvariable`): when an unqualified variable
    lookup (`!isdecl && !scope_op`) misses local, member, enclosing-namespace, and global scopes,
    it falls back to searching top-level namespaces (`G__struct.type[tag] == 'n'`,
    `parent_tagnum == -1`). Montana's `LASiren.script` references `USERDATA_DELETE`, which is
    defined at file scope in `Use.script` and `mt_missionscript.script`. Only `const` variables are
    found this way: with mutable ones, KH's vehicles all spawned at 0,0,0 (`wache`).
8. **String literals** (optional `G__CPPCONSTSTRING` path in `src/Api.cxx`, `G__saveconststring`): a hash set of C strings
   instead of building two `std::string`s and searching a `std::set` each time a
   literal is evaluated.
9. **Reading source** (`src/oe_source.cxx`, `src/common.h`, `inc/G__ci.h`).
   `G__oe_open_memory` borrows the host's immutable preprocessed bytes until
   close. For source input use `G__oe_getc/gets/getpos/setpos/seek/close` throughout
   the parser, including saved function positions, diagnostics and unloading.
   They dispatch ordinary streams (including macro files) to stdio. A source
   stream keeps its own bounded byte offset, copied into opaque `fpos_t` storage.
   CINT stores and compares real `FILE*` handles. Windows uses a read-only NUL
   handle for identity, Unix a memory stream. No source bytes go to disk.
   The last-stream cache relies on CINT running on one thread at a time.

- `disp.cxx`: added `G__oe_script_stack`, the names of the running script functions, for the
  call log (`oe-viewer --log-calls`).

- **Namespace globals inside a method call** (`src/var.cxx`, `G__searchvariable`): a namespace
  function called from a method still has the object as current, and a variable of its own
  namespace was addressed at object + address: a segfault (AUBMP's `lang.lib`).
25. **Array elements by declaration** (`src/var.cxx`, `G__letvariable`): `char* s[4];` followed
    by `const char s[0] = "a";` failed with "s[0] already declared as different type" and the whole
    script did not load (AUBMP's `FOXGSteuerung.script` and `ROBSound.script`). It sets the element.

26. **A local object named like a global** (`src/var.cxx`, `G__letvariable`): `const int MA` at
    file scope and `Person MA(x);` in a function failed with "MA already declared as different
    type" and the object was never made (AUBMP's `VehicleOut`: no machinist on its ladder trucks).

OpenEmery may change CINT wherever it helps (maintainer's decision); list the change here.

- In `src/opr.cxx`, integer compound assignments `%=` and `/=` report zero
  divisors like the ordinary arithmetic operators. The script probe calls
  Mission10.GetRandomValue with a neutral zero argument.

- **Direct initialization in a method's loop** (`src/decl.cxx`, `G__define_var`).
  Loop bytecode for a precompiled class declared with arguments, such as
  `Person member(crew.GetObject(i));`, could lose the enclosing object.
  Mission 18 injured people in a loop and then failed to record that
  it had checked the suspects. Interpret loops with this declaration
  inside member functions, as for the related case in change 23.
  Regression test in `tests/script/test_mission_bridge.cpp`, "mission state
  survives a loop constructing each person from a list".

- **Continue token lists with NULL** (`src/g__cfunc.c`). CINT can pass its
  `NULL` macro as a long. The `strtok` binding accepts integer zero of type
  int or long for continuation and rejects nonzero integers as addresses.
  Rosenburg uses this to dispatch multiple stations and support units.

- **Missing `;` after a constructor declaration** (`src/decl.cxx`, `G__define_var`).
  Mod scripts omit the semicolon after `Type name(args)` and the original runs
  them. When the next token is on a later line, whatever it is, the declaration
  ends and the statement reader starts at that token. A missing terminator on the
  same line still produces the usual diagnostic. Test:
  `tests/script/test_legacy_host.cpp`, "a line break can terminate a constructor
  declaration".

- **Interpret scripts with `#pragma compile`** (`src/common.h`). Leave
  `G__AUTOCOMPILE` disabled. Winterberg uses this directive and enabling it
  makes CINT write C++ files and invoke external build tools during loading.
  Test in `tests/script/test_legacy_host.cpp`, "legacy commands with pragma
  compile run in the interpreter".

- **Writable literal capacity** (`src/quote.cxx`, `src/scrupto.cxx`,
  `inc/G__ci.h`). The standalone build uses the literal list in `quote.cxx`.
  Track each literal's initial length until it is freed. The script host
  queries `G__oe_literal_capacity` to determine how many bytes it can write
  including the terminator, even after an earlier write shortened the text.
  The game query bridge test covers formatting, lookup and vehicle creation.

- **Empty arrays** (`src/decl.cxx`). 112 Venlo declares an unsized array of
  string pointers with an empty initializer. No storage has been allocated
  when the closing brace is read. Skip the implicit zero fill in that case.

- **Loop compilation and host calls** (`src/parse.cxx`, `src/CallFunc.cxx`,
  `src/var.cxx`). Skip standalone loop bodies when the first condition is
  false. Nested loops still need bytecode for later outer iterations. Restore
  compile-only mode on early exits and isolate interpreted calls from the
  host. Otherwise a later string callback can return the compiler's dummy
  address 1. Reject the unconstructed pointer sentinel before member access
  during execution. US Army's gate command uses a loop variable after an
  empty search. See the empty arrays and skipped loops test in
  `tests/script/test_legacy_host.cpp`.

- **Place of an error** (`src/error.cxx`). `G__printlinenum` writes
  ` FILE:<name> LINE:<n>` on Windows too, not Visual Studio's ` <name>(<n>)`:
  `LegacyScriptHost` reads the script and line from it.

- **Conditional locals in loops** (`src/error.cxx`). While generating loop
  bytecode CINT visits branches that the current iteration skips. If a
  name cannot be resolved there, abandon bytecode generation and continue
  interpreting. A later iteration that actually reads the missing name
  still reports an error. US Army's personnel purchase command exercises
  this with a zero recruit count. Covered by the taken-branch regression
  in `tests/script/test_legacy_host.cpp`.

- **One-past array access** (`src/var.cxx`, `src/expr.cxx`). The interpreter allowed a
  subscript equal to the element count for both retrieval and assignment.
  In EMERGENCY3_MOD mission 40 an eight-element array accepted index eight
  before reporting index nine. Keep the end address valid for `&a[n]`,
  reject loads and stores there, and retain the existing checks for larger
  indices. Covered by the legacy array bounds test in
  `tests/script/test_legacy_host.cpp`.

- **Uninitialized local string pointers** (`src/decl.cxx`). Brandweer
  Helmond's dispatch command declares a local `char *hint[];` and then
  assigns a string directly to it in a switch. Treat this bare declaration
  as a single pointer. The unsized array had no storage for the assignment
  and crashed the interpreter. Check the pending brace initializer flag
  before removing the brackets. By this point the parser has also routed
  initialized lists through the declaration path. Treating them as single
  pointers broke 112 Venlo's crew and spawn lists and passed a scalar to
  the array initializer. The local string tests in
  `tests/script/test_legacy_host.cpp` cover both forms.

- **Unmatched switch in a loop** (`src/parse.cxx`). During loop compilation
  a skipped assignment can leave a value in the statement parser's result
  at the closing brace. End the case search there. Treating the value as
  another label let the search consume code after the switch, including
  the rest of the vehicle search in Helmond. The loop switch test in
  `tests/script/test_legacy_host.cpp` checks both the unmatched iterations
  and a later match.

- **Static-style calls to interpreted class methods** (`src/func.cxx`,
  `src/scrupto.cxx`, `src/fproto.h`). Legacy mod scripts (such as BFE's
  `Wasserlogik.script` `Verwaltung::init()`) call non-static member functions
  of an interpreted helper class using `ClassName::method()` syntax without
  an instance. Upstream left `G__store_struct_offset` pointing at the caller's
  `this` pointer (e.g., an 8-byte `CommandScript` object), causing member
  writes in `Verwaltung::init()` (32 bytes) to overflow the heap allocation.
  When `G__scopeoperator` resolves `G__CLASSSCOPE` for an interpreted class
  that is neither the caller's class nor a public base class of it (except
  when both share a compiled `G__CPPLINK` base at offset 0 and the target
  class is no larger than the caller, as in `CommandScript` mixin helpers),
  `G__getfunction` now aborts any active bytecode compilation and binds
  `G__store_struct_offset` to a zero-initialized per-tag singleton buffer
  (`G__oe_class_singleton`), freed when `G__free_struct_upto` unloads the tag.
  Covered by `tests/script/test_legacy_host.cpp`.

## Speed changes

None of these may change what a script does. Test: `tests/script/test_cint_caches.cpp`.

27. **Reading from the memory cursor** (`src/oe_source.cxx`, `src/common.h`, `src/fread.cxx`,
    `src/parse.cxx`). `G__fgetc`, `G__fgetspace`, `G__fignorestream`, `G__fignoreline` and
    `G__skip_comment` read a script's bytes in place while nothing needs to see each
    character (no source display, end-of-line callback or breakpoint). A NUL, and in the
    skipping loops a byte that may lead a double byte character, goes to the ordinary loop.
    The `endmark` loops of `G__fgetstream` and its relatives stop at the first match.
28. **Hash index of function tables** (`src/ifunc.cxx`). `G__overload_match` takes the
    candidates of a name from an index for each scope, in the order of the table, so
    overloads are rated as before. A sole `f()` with no arguments skips the rating. With
    `G__MAXIFUNC` 1 every page holds one function, so the walk was as long as the scope.
    The index follows appended pages by itself. **Code that removes, renames or disables an
    entry, or frees a table, must call `G__oe_invalidate_ifunc_index()`.**
29. **Hash index of variables** (`src/var.cxx`, `G__searchvariable`) for the globals and the
    members of each class or namespace, and one of the constants of top-level namespaces
    (change 24). Code that frees or cuts such a chain must call
    `G__oe_invalidate_var_index()`; appended variables are picked up by themselves.
30. **Pools**: nodes of `G__funclist` (`src/ifunc.cxx`), pages of local variables
    (`src/var.cxx`, `src/scrupto.cxx`), temporary object list nodes (`src/parse.cxx`) and the
    instruction, stack and name buffers of an interpreted call (`src/ifunc.cxx`).
    `G__funclist` nodes are also freed when the conversion of arguments fails (they leaked),
    and a call with no arguments does not set up the conversion at all.
31. **String literals** (`src/quote.cxx`, the build without `G__CPPCONSTSTRING`): a hash
    table over the list of literals instead of a linear search, rebuilt after one is freed;
    short literals are unquoted on the stack.
32. **Smaller allocations** (`src/FastAllocString.cxx`, `inc/FastAllocString.h`,
    `src/scrupto.cxx`, `src/parse.cxx`, `src/ifunc.cxx`): a resize to the present capacity
    keeps the buffer, the larger buckets of the buffer pool hold more, destructor names are
    built on the stack, and the K&R parameter names are only made for a K&R function.
