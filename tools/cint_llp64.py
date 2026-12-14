#!/usr/bin/env python3
"""Make CINT's sources pointer-safe on LLP64 (64-bit Windows).

CINT 5 keeps pointers in C `long` everywhere (G__value::obj.i, casts such as
`(long)ptr`, printf formats such as "%lx" that it parses back). On Windows x64
`long` is 32 bits, so every pointer would be truncated. This tool rewrites the
sources in place:

- every `long` / `long int` / `signed long` becomes `G__long`, and
  `unsigned long [int]` becomes `G__ulong` (`long long` and `long double` stay);
- printf/scanf integer conversions with the `l` length (`%ld`, `%08lx`, ...)
  inside string literals become `%" G__LFMT "d` (string concatenation);
- `strtol`, `strtoul`, `atol`, `labs`, `LONG_MAX`, `LONG_MIN` and `ULONG_MAX`
  become their `G__` counterparts.

`inc/G__long.h` defines G__long as `long` where `long` holds a pointer (macOS,
Linux) and as `long long` on 64-bit Windows, so on LP64 platforms the rewritten
code is the same program as before. The tool is idempotent.

Usage: python3 -I tools/cint_llp64.py third_party/cint
"""

import pathlib
import re
import sys

SKIP = {"G__long.h"}
SKIP_DIRS = {"config"}  # portable libc replacements with their own varargs parsing
RENAMES = {
    "strtol": "G__strtol",
    "strtoul": "G__strtoul",
    "atol": "G__atol",
    "labs": "G__labs",
    "LONG_MAX": "G__LONG_MAX",
    "LONG_MIN": "G__LONG_MIN",
    "ULONG_MAX": "G__ULONG_MAX",
}
TYPE_WORDS = {"signed", "unsigned", "long", "int", "short", "char", "double"}
FMT = re.compile(r"%([-+ #0]*[0-9*]*(?:\.[0-9*]+)?)l([diouxX])")
IDENT = re.compile(r"[A-Za-z_][A-Za-z_0-9]*")


def tokenize(src):
    """Yields (kind, text): ident, string, char, comment, space, other."""
    i, n = 0, len(src)
    while i < n:
        c = src[i]
        if c == "/" and src.startswith("//", i):
            j = src.find("\n", i)
            j = n if j < 0 else j
            yield "comment", src[i:j]
            i = j
        elif c == "/" and src.startswith("/*", i):
            j = src.find("*/", i + 2)
            j = n if j < 0 else j + 2
            yield "comment", src[i:j]
            i = j
        elif c == '"' or c == "'":
            j = i + 1
            while j < n and src[j] != c:
                if src[j] == "\\":
                    j += 1
                elif src[j] == "\n":
                    break
                j += 1
            j = min(j + 1, n)
            yield ("string" if c == '"' else "char"), src[i:j]
            i = j
        elif c.isspace():
            j = i
            while j < n and src[j].isspace():
                j += 1
            yield "space", src[i:j]
            i = j
        elif c.isalpha() or c == "_":
            m = IDENT.match(src, i)
            yield "ident", m.group(0)
            i = m.end()
        elif c.isdigit():
            j = i
            while j < n and (src[j].isalnum() or src[j] in "._"):
                j += 1
            yield "other", src[i:j]
            i = j
        else:
            yield "other", c
            i += 1


def rewrite_string(text):
    if "%" not in text or text.startswith("'"):
        return text
    return FMT.sub(lambda m: '%' + m.group(1) + '" G__LFMT "' + m.group(2), text)


def transform(src):
    toks = list(tokenize(src))
    out = []
    i = 0
    while i < len(toks):
        kind, text = toks[i]
        if kind == "ident" and text in TYPE_WORDS:
            # Collect a run of type words separated only by spaces.
            words, j, last = [], i, i
            while j < len(toks):
                k, t = toks[j]
                if k == "ident" and t in TYPE_WORDS:
                    words.append(t)
                    last = j
                    j += 1
                elif k == "space":
                    j += 1
                else:
                    break
            if words.count("long") == 1 and "double" not in words:
                out.append("G__ulong" if "unsigned" in words else "G__long")
                i = last + 1
                continue
            out.extend(t for _, t in toks[i : last + 1])
            i = last + 1
            continue
        if kind == "ident" and text in RENAMES:
            # Leave declarations of the C library itself and member names alone.
            prev = next((t for k, t in reversed(toks[:i]) if k != "space"), "")
            out.append(text if prev in (".", "->") else RENAMES[text])
        elif kind == "string":
            out.append(rewrite_string(text))
        else:
            out.append(text)
        i += 1
    return "".join(out)


def main():
    root = pathlib.Path(sys.argv[1])
    changed = 0
    for path in sorted(root.rglob("*")):
        if path.suffix not in (".c", ".cxx", ".h") or path.name in SKIP:
            continue
        if SKIP_DIRS & set(path.relative_to(root).parts[:-1]):
            continue
        raw = path.read_bytes()
        src = raw.decode("latin-1")
        new = transform(src)
        if new != src:
            path.write_bytes(new.encode("latin-1"))
            changed += 1
    print(f"rewrote {changed} files")


if __name__ == "__main__":
    main()
