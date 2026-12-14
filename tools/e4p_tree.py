#!/usr/bin/env python3
"""Parse .e4p prototype files as a property tree and test the grammar on a whole folder.

Usage:
  python3 -I tools/e4p_tree.py <file.e4p>            print the tree
  python3 -I tools/e4p_tree.py --survey <dir>        parse every .e4p, report failures and attribute types

Working grammar (see docs/formats/e4p.md):
  file  := lstr path, groups
  groups:= u32 nGroups, { u32 count, node * count } * nGroups
  node  := lstr name, groups, u32 nAttrs, attr * nAttrs
  attr  := lstr name, u32 type, value(type)
  lstr  := u32 nChars, UTF-16LE chars
"""
import collections
import os
import struct
import sys


class ParseError(Exception):
    pass


class Reader:
    def __init__(self, data):
        self.d = data
        self.i = 0

    def u32(self):
        if self.i + 4 > len(self.d):
            raise ParseError(f"EOF at {self.i:#x}")
        v = struct.unpack_from("<I", self.d, self.i)[0]
        self.i += 4
        return v

    def lstr(self):
        n = self.u32()
        if n > 100000 or self.i + 2 * n > len(self.d):
            raise ParseError(f"bad string length {n} at {self.i - 4:#x}")
        s = self.d[self.i:self.i + 2 * n].decode("utf-16le")
        self.i += 2 * n
        return s


# type id -> reader. Extended as types are discovered; unknown types raise.
VALUE_READERS = {
    1: lambda r: struct.unpack("<i", struct.pack("<I", r.u32()))[0],  # int (likely)
    2: lambda r: struct.unpack("<f", struct.pack("<I", r.u32()))[0],  # float32 (likely)
    4: lambda r: r.lstr(),                                            # string (confirmed)
}

type_examples = collections.defaultdict(collections.Counter)


def read_groups(r, depth):
    groups = []
    for _ in range(r.u32()):
        count = r.u32()
        groups.append([read_node(r, depth + 1) for _ in range(count)])
    return groups


def read_node(r, depth=0):
    if depth > 64:
        raise ParseError("too deep")
    name = r.lstr()
    groups = read_groups(r, depth)
    attrs = []
    for _ in range(r.u32()):
        key = r.lstr()
        t = r.u32()
        if t not in VALUE_READERS:
            raise ParseError(f"unknown attr type {t} for '{key}' at {r.i - 4:#x}")
        v = VALUE_READERS[t](r)
        type_examples[t][key] += 1
        attrs.append((key, t, v))
    return {"name": name, "groups": groups, "attrs": attrs}


def parse(data):
    r = Reader(data)
    path = r.lstr()
    groups = read_groups(r, 0)
    if r.i != len(data):
        raise ParseError(f"{len(data) - r.i} trailing bytes at {r.i:#x}")
    return path, groups


def dump(node, indent=0):
    pad = "  " * indent
    print(f"{pad}<{node['name']}>")
    for k, t, v in node["attrs"]:
        print(f"{pad}  {k} [{t}] = {v!r}")
    for g in node["groups"]:
        for child in g:
            dump(child, indent + 1)


def main():
    a = sys.argv[1:]
    if len(a) == 2 and a[0] == "--survey":
        ok, fails = 0, []
        for dp, _, fs in os.walk(a[1]):
            for f in fs:
                if f.lower().endswith(".e4p"):
                    p = os.path.join(dp, f)
                    try:
                        parse(open(p, "rb").read())
                        ok += 1
                    except (ParseError, UnicodeDecodeError) as e:
                        fails.append((p, str(e)))
        print(f"parsed {ok}, failed {len(fails)}")
        reasons = collections.Counter(e.split(" at ")[0] for _, e in fails)
        for why, n in reasons.most_common(15):
            print(f"  {n:5d}  {why}")
        for t, c in sorted(type_examples.items()):
            print(f"type {t}: {sum(c.values())} uses, e.g. {[k for k, _ in c.most_common(8)]}")
    elif len(a) == 1:
        path, groups = parse(open(a[0], "rb").read())
        print("path:", path)
        for g in groups:
            for n in g:
                dump(n)
    else:
        print(__doc__)
        sys.exit(1)


if __name__ == "__main__":
    main()
