# `.pscript` — preprocessed script

A `.script` after the original engine's preprocessing, as the engine stores it. The
base game ships 21 (`Data/Scripts/Game/Mission/*.pscript`, next to the `.script` of
the same name); BFERF and Králové Hradiště ship one each. BFERF also ships 92 of its 95
**`.script`** files in this layout (with a `.script` name), so a loader must recognize
it by content, not by extension. The legacy host does
(`read_preprocessed_legacy_script` in `src/script`).

The file is usually wrapped in the [compressed container](container.md). The
description below is of the unwrapped bytes. Checked against all 21 base game files and
the BFERF scripts: **confirmed** unless marked otherwise.

## Layout

All integers little-endian.

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | **unknown**: differs in every file (a checksum or hash is likely) |
| 4 | 4 | length *a* |
| 8 | *a* | the original script's path and a hash, no terminator: `mod:Scripts/Game/Mission/1.script622f5` |
| 8+*a* | 4 | length *b* |
| 12+*a* | *b* | the namespace name: `_` + file stem + the same hash (`_1622f5`) |
| 12+*a*+*b* | 4 | length *c* |
| 16+*a*+*b* | *c* | the preprocessed source, to the end of the file |

The hash is hexadecimal, 5 or 6 digits in the files seen; how it is computed is
**unknown**. Paths start with `mod:` in the base game too.

### Short source length

The stored *c* can end inside the source. OpenEmery warns and reads through
EOF only when the declared part already opens the named namespace and the
extra text contains its matching close. The final `};` may be followed only
by whitespace. Braces in comments and literals do not count. The reader
rejects binary control bytes in this recovery path and never extends a
closed namespace or reads past EOF.

## The preprocessed source

This is how the original engine rewrites a script before CINT sees it. The legacy
host does the same rewrite itself for plain `.script` files (with its own namespace
name), see [engine.md](../legacy/engine.md#preprocessing).

```cpp
namespace _1622f5 { const int PROCESS_ID=238;
#line 1
class CLASS_VcmdTest :  public  CommandScript
{
public:
#line 2
	CLASS_VcmdTest()
 : CommandScript("CLASS_VcmdTest", "VcmdTest")	{
	...
};
CLASS_VcmdTest VcmdTest;
...
};
```

- The whole file is inside `namespace <name> { ... };`, which first defines
  `const int PROCESS_ID=<n>;`. The value differs between files; what it numbers is
  **likely** the order in which the engine loaded scripts (one process per script).
- `object Name : Base {` becomes `class CLASS_Name :  public  Base` and `{` and
  `public:` on new lines; `#line` directives put the following code back on the
  original line numbers.
- The constructor `Name()` is renamed `CLASS_Name()` and given the base initializer
  `: Base("CLASS_Name", "Name")`. The object's global instance `CLASS_Name Name;`
  follows the class.
- Text is the original's code page (Windows-1252 likely), CRLF line ends kept.
