#!/usr/bin/env python3
"""Survey the 0x1337C0D3 compressed container across a game or mod folder.

Usage: python3 -I tools/scan_container.py <game_or_mod_dir> [--dump OUT_DIR] [--limit N]

Reports, per extension: how many files use the container, the values seen in each
header field, and whether the zlib payload decompresses to the declared size.
With --dump, writes decompressed payloads to OUT_DIR (never into the game folder).
"""
import collections
import os
import struct
import sys
import zlib

MAGIC = b"\xd3\xc0\x37\x13"
HEADER_SIZE = 20


def main():
    args = sys.argv[1:]
    if not args:
        print(__doc__)
        sys.exit(1)
    root = os.path.abspath(args[0])
    dump = None
    limit = None
    if "--dump" in args:
        dump = os.path.abspath(args[args.index("--dump") + 1])
        if dump.startswith(root):
            sys.exit("refusing to write into the game folder")
        os.makedirs(dump, exist_ok=True)
    if "--limit" in args:
        limit = int(args[args.index("--limit") + 1])

    by_ext = collections.defaultdict(lambda: collections.Counter())
    fields = collections.defaultdict(lambda: [collections.Counter() for _ in range(5)])
    failures = []
    dumped = collections.Counter()

    for dirpath, _, files in os.walk(root):
        for name in files:
            path = os.path.join(dirpath, name)
            ext = os.path.splitext(name)[1].lower() or "(none)"
            with open(path, "rb") as f:
                data = f.read()
            if not data.startswith(MAGIC):
                by_ext[ext]["plain"] += 1
                continue
            by_ext[ext]["container"] += 1
            magic, ver, size, f3, f4 = struct.unpack_from("<4sIIII", data, 0)
            fc = fields[ext]
            fc[1][ver] += 1
            fc[3][f3] += 1
            fc[4][hex(f4)] += 1
            # Some streams are sync-flushed but never finished (no final block),
            # so decompress in streaming mode and trust the declared size.
            d = zlib.decompressobj()
            try:
                out = d.decompress(data[HEADER_SIZE:])
            except zlib.error as e:
                failures.append((path, f"zlib: {e}"))
                continue
            by_ext[ext]["finished" if d.eof else "unfinished"] += 1
            if d.unused_data:
                by_ext[ext]["trailing"] += 1
            if len(out) != size:
                failures.append((path, f"size {len(out)} != header {size}"))
            if dump and (limit is None or dumped[ext] < limit):
                rel = os.path.relpath(path, root)
                target = os.path.join(dump, rel + ".raw")
                os.makedirs(os.path.dirname(target), exist_ok=True)
                with open(target, "wb") as f:
                    f.write(out)
                dumped[ext] += 1

    for ext in sorted(by_ext):
        c = by_ext[ext]
        if not c["container"]:
            continue
        fc = fields[ext]
        print(f"{ext}: container={c['container']} plain={c['plain']} "
              f"finished={c['finished']} unfinished={c['unfinished']} trailing={c['trailing']}")
        print(f"  field1 (version?)  {dict(fc[1].most_common(5))}")
        print(f"  field3             {dict(fc[3].most_common(5))}")
        print(f"  field4             {dict(fc[4].most_common(5))}")
    plain_only = sorted(e for e, c in by_ext.items() if not c["container"])
    print("never containerized:", ", ".join(plain_only))
    print(f"failures: {len(failures)}")
    for p, why in failures[:20]:
        print("  ", p, why)


if __name__ == "__main__":
    main()
