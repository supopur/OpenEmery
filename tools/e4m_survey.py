#!/usr/bin/env python3
"""Survey and dump Emergency 4 map (.e4m), terrain texture (.eft), and map template (.lit, .v3d) files.

Usage:
    python3 -I tools/e4m_survey.py <file>
    python3 -I tools/e4m_survey.py --survey <dir> [<dir> ...]
"""

import argparse
from collections import Counter, defaultdict
import os
import struct
import sys
import zlib

CONTAINER_MAGIC = b"\xd3\xc0\x37\x13"

ACTOR_TYPE_NAMES = {
    0x2: "Object",
    0x4: "House",
    0x8: "Vehicle",
    0x10: "Person",
    0x20: "Liquid",
    0x40: "VirtualObject",
    0x80: "FireObject",
    0x100: "Path",
    0x200: "Section_0x200",
    0x400: "Section_0x400",
    0x800: "Trigger",
    0x1000: "StreetOrZone_0x1000",
    0x2000: "OpenHouse",
    0x4000: "SpawnPoint",
    0x8000: "DetailPolygon",
    0x10000: "WaitingPoint",
    0x20000: "Sound",
    0x40000: "Volume_0x40000",
    0x80000: "StoppingPoint",
    0x100000: "Decal",
}


class ParseError(Exception):
    """Raised when binary or text structure deviates from the expected format."""


class Reader:
    """Bounds-checked little-endian binary reader."""

    def __init__(self, data: bytes):
        self.d = data
        self.p = 0

    def rem(self) -> int:
        return len(self.d) - self.p

    def need(self, n: int) -> None:
        if self.p + n > len(self.d):
            raise ParseError(f"Unexpected EOF at {self.p:#x} (need {n} bytes, {self.rem()} left)")

    def raw(self, n: int) -> bytes:
        self.need(n)
        out = self.d[self.p : self.p + n]
        self.p += n
        return out

    def u8(self) -> int:
        self.need(1)
        v = self.d[self.p]
        self.p += 1
        return v

    def u16(self) -> int:
        self.need(2)
        v, = struct.unpack_from("<H", self.d, self.p)
        self.p += 2
        return v

    def u32(self) -> int:
        self.need(4)
        v, = struct.unpack_from("<I", self.d, self.p)
        self.p += 4
        return v

    def i32(self) -> int:
        self.need(4)
        v, = struct.unpack_from("<i", self.d, self.p)
        self.p += 4
        return v

    def f32(self) -> float:
        self.need(4)
        v, = struct.unpack_from("<f", self.d, self.p)
        self.p += 4
        return v

    def f32n(self, n: int) -> tuple[float, ...]:
        self.need(n * 4)
        vals = struct.unpack_from(f"<{n}f", self.d, self.p)
        self.p += n * 4
        return vals

    def lstr8(self) -> str:
        pos = self.p
        n = self.u32()
        if n > 100000 or self.p + n + 1 > len(self.d):
            raise ParseError(f"Invalid lstr8 length {n} at {pos:#x}")
        s = self.raw(n).decode("latin1")
        if self.u8() != 0:
            raise ParseError(f"Expected lstr8 null terminator at {self.p - 1:#x}")
        return s

    def lstr16(self) -> str:
        pos = self.p
        n = self.u32()
        if n > 100000 or self.p + n * 2 + 2 > len(self.d):
            raise ParseError(f"Invalid lstr16 length {n} at {pos:#x}")
        s = self.raw(n * 2).decode("utf-16-le")
        if self.u16() != 0:
            raise ParseError(f"Expected lstr16 null terminator at {self.p - 2:#x}")
        return s

    def poly(self, always_bbox: bool = False) -> tuple[int, int, int]:
        pos = self.p
        ver = self.u32()
        if ver not in (0x101, 0x102):
            raise ParseError(f"Unexpected poly version {ver:#x} at {pos:#x}")
        cnt = self.u32()
        if cnt > 100000:
            raise ParseError(f"Implausible poly point count {cnt} at {pos:#x}")
        pts = self.f32n(cnt * 3) if cnt else ()
        self.last_points = [pts[i:i + 3] for i in range(0, len(pts), 3)]
        flag = self.u8()
        self.last_tail = b""
        if flag != 0 or always_bbox:
            self.last_tail = self.raw(27)
        return ver, cnt, flag


def unwrap_container(raw: bytes) -> tuple[bytes, bool]:
    """Unwrap EM4 zlib container (D3 C0 37 13) if present."""
    if len(raw) >= 20 and raw[:4] == CONTAINER_MAGIC:
        declared_size, = struct.unpack_from("<I", raw, 8)
        dec = zlib.decompressobj()
        out = dec.decompress(raw[20:], max_length=declared_size)
        if len(out) < declared_size:
            out += dec.flush()
        return out[:declared_size], True
    return raw, False


def _read_actor_header(r: Reader, counts: Counter) -> tuple[int, int, int, str]:
    pos = r.p
    aver = r.u32()
    if aver not in (0x102, 0x103):
        raise ParseError(f"Unexpected actor version {aver:#x} at {pos:#x}")
    atype = r.u32()
    aid = r.u32()
    name = r.lstr16()
    counts[atype] += 1
    return aver, atype, aid, name


def parse_e4m(data: bytes) -> dict:
    """Parse an .e4m binary file completely to EOF and return structured metadata."""
    r = Reader(data)
    if r.raw(4) != b"EM3M":
        raise ParseError("Missing EM3M magic")
    v1 = r.u32()
    v2 = r.u32()
    if v2 == 0x105:
        v3 = r.u32()
        w = r.u32()
        h = r.u32()
        hbytes = r.raw(w * h * 2)
        hvals = struct.unpack_from(f"<{w * h}H", hbytes, 0)
        eft_path = r.lstr8()
        tail = r.raw(r.rem())
        if len(tail) != 52:
            raise ParseError(f"Unexpected v0x105 trailing size {len(tail)} (expected 52)")
        return {
            "kind": "e4m",
            "v1": v1,
            "v2": v2,
            "v3": v3,
            "size": (w, h),
            "height_min_max": (min(hvals), max(hvals)),
            "eft_path": eft_path,
            "actor_counts": {},
            "precache": [],
            "objects": [],
            "decals": [],
            "sounds": [],
            "detail_textures": [],
            "regions": [],
            "preset": None,
            "bytes_total": len(data),
        }

    if v2 not in (0x122, 0x123, 0x124):
        raise ParseError(f"Unsupported .e4m version v2={v2:#x}")
    hdr_byte = r.u8() if v2 >= 0x124 else None
    v3 = r.u32()
    w = r.u32()
    h = r.u32()
    if w == 0 or h == 0 or w > 4096 or h > 4096:
        raise ParseError(f"Implausible heightmap dimensions {w}x{h}")
    hbytes = r.raw(w * h * 2)
    hvals = struct.unpack_from(f"<{w * h}H", hbytes, 0)
    eft_path = r.lstr8()
    r.poly()
    r.poly()

    n_objs = r.u32()
    n_protos = r.u32()
    precache = [r.lstr16() for _ in range(n_protos)]

    actor_counts: Counter = Counter()
    objects = []
    for _ in range(n_objs):
        opos = r.p
        atype = r.u32()
        aver = r.u32()
        atype2 = r.u32()
        if atype != atype2 or atype not in (0x2, 0x4, 0x8, 0x10, 0x2000):
            raise ParseError(f"Unexpected placed object atype={atype:#x}/{atype2:#x} at {opos:#x}")
        aid = r.u32()
        name = r.lstr16()
        bbox = r.f32n(6)
        gover = r.u32()
        gflag = r.u32()
        category = r.lstr16()
        proto_path = r.lstr16()
        u_placed = r.u32()
        pos = r.f32n(3)
        rot = r.f32n(9)
        ua, ub = r.u32(), r.u32()
        n_child = r.u32()
        r.raw(4 * n_child)
        uc = r.u32()
        anim = r.lstr8()
        cmd_count_at = r.p  # where the count is stored (rename_commands.py --drop)
        n_cmds = r.u32()
        cmds, cmd_spans = [], []  # spans: where each name is stored (rename_commands.py)
        for _ in range(n_cmds):
            start = r.p
            cmds.append(r.lstr8())
            cmd_spans.append((start, r.p))
        r.i32()
        n_l1 = r.u32()
        r.raw(4 * n_l1)
        r.u32()
        n_l2 = r.u32()
        light_ids = [r.u32() for _ in range(n_l2)]
        r.u8()
        flags = r.u32()
        r.i32()
        r.u8()
        n_lights = r.u32()
        r.raw(6 * n_lights)
        r.u8()
        r.u8()
        tname = r.lstr16()
        sub_ver = r.u32()
        obj_path = ""
        sub = {}
        if atype in (0x2, 0x4, 0x2000):
            if sub_ver != 0x101:
                raise ParseError(f"Unexpected object sub_ver={sub_ver:#x} at {r.p - 4:#x}")
        elif atype == 0x8:
            if sub_ver != 0x108:
                raise ParseError(f"Unexpected vehicle sub_ver={sub_ver:#x} at {r.p - 4:#x}")
            veh_a = r.raw(10)
            obj_path = r.lstr16()
            veh_b = r.lstr16()
            veh_pair = r.lstr16()
            veh_c = r.raw(8)
            sub = {"a": veh_a, "b": veh_b, "pair": veh_pair, "c": veh_c}
        elif atype == 0x10:
            if sub_ver != 0x10C:
                raise ParseError(f"Unexpected person sub_ver={sub_ver:#x} at {r.p - 4:#x}")
            person_a = r.raw(120)
            obj_path = r.lstr16()
            person_s2 = r.lstr16()
            sub = {"a": person_a, "s2": person_s2}
            pver = r.u32()
            if pver != 0x101:
                raise ParseError(f"Unexpected person pver={pver:#x} at {r.p - 4:#x}")
            pmode = r.u32()
            if pmode in (1, 2, 5):
                r.raw(5)
                if r.u8() == 0:
                    r.lstr8()
                    r.raw(9)
                else:
                    r.raw(14)
            elif pmode == 3:
                r.raw(48)
            elif pmode == 4:
                r.raw(16)
            else:
                raise ParseError(f"Unexpected person pmode={pmode} at {r.p - 4:#x}")
        actor_counts[atype] += 1
        objects.append({
            "atype": atype,
            "aid": aid,
            "name": name,
            "category": category,
            "proto": proto_path,
            "pos": pos,
            "rot": rot,
            "cmds": cmds,
            "cmd_spans": cmd_spans,
            "cmd_count_at": cmd_count_at,
            "flags": flags,
            "bbox": bbox,
            "path": obj_path,
            "sub": sub,
            "light_ids": light_ids,
        })

    # 1. 0x20 Liquids
    liquids = []
    for _ in range(r.u32()):
        _, _, aid, name = _read_actor_header(r, actor_counts)
        head = r.raw(28)
        r.poly(always_bbox=True)
        points, tail = r.last_points, r.last_tail
        b12 = r.raw(12)
        ref = r.lstr8()
        b6 = r.raw(6)
        liquids.append({"id": aid, "name": name, "head": head, "points": points, "poly_tail": tail,
                        "b12": b12, "ref": ref, "b6": b6})

    # 2. 0x40 VirtualObjects
    for _ in range(r.u32()):
        _read_actor_header(r, actor_counts)
        r.raw(24)
        vover = r.u32()
        r.raw(4)
        r.lstr8()
        r.poly()
        if vover >= 0x104:
            r.raw(3)
            r.lstr8()
        else:
            r.raw(2)

    # 3. 0x100 Paths
    paths = []
    for _ in range(r.u32()):
        _, _, aid, name = _read_actor_header(r, actor_counts)
        head = r.raw(32)
        cnt = r.u32()
        pts = [r.f32n(3) for _ in range(cnt)]
        b28 = r.raw(28)
        pm = r.u32()
        seg = cnt if pm == 2 else max(0, cnt - 1)
        tail = r.raw(4 * (seg + 1) + 1)
        paths.append({"id": aid, "name": name, "head": head, "points": pts, "b28": b28, "pm": pm,
                      "tail": tail})

    # 4. 0x80 FireObjects
    for _ in range(r.u32()):
        _read_actor_header(r, actor_counts)
        r.raw(48)
        r.lstr8()
        r.raw(4)
        for _ in range(r.u32()):
            r.lstr8()
            r.raw(24)
        for _ in range(r.u32()):
            r.lstr8()
            r.raw(24)

    # 5. Reserved/empty 0x200 & 0x400 counts
    n200, n400 = r.u32(), r.u32()
    if n200 != 0 or n400 != 0:
        raise ParseError(f"Non-zero 0x200/0x400 count ({n200}, {n400}) at {r.p - 8:#x}")

    # 6. 0x800 Triggers
    for _ in range(r.u32()):
        _read_actor_header(r, actor_counts)
        r.raw(36)
        r.lstr16()
        r.poly()

    # 7. 0x1000 Street/Zone polygons
    streets = []
    for _ in range(r.u32()):
        _, _, aid, name = _read_actor_header(r, actor_counts)
        head = r.raw(32)
        cnt = r.u32()
        pts = [r.f32n(3) for _ in range(cnt)]
        b28 = r.raw(28)
        tail = r.raw(4 * max(1, cnt))
        streets.append({"id": aid, "name": name, "head": head, "points": pts, "b28": b28, "tail": tail})

    # 8. 0x4000 SpawnPoints
    spawn_points = []
    for _ in range(r.u32()):
        _, _, aid, name = _read_actor_header(r, actor_counts)
        b42 = r.raw(42)
        s1 = r.lstr16()
        s2 = r.lstr16()
        b16 = r.raw(16)
        choices = []
        for _ in range(r.u32()):
            choices.append((r.lstr16(), r.f32()))
        tail = r.raw(8)
        spawn_points.append({"id": aid, "name": name, "b42": b42, "str1": s1, "str2": s2, "b16": b16,
                             "choices": choices, "tail": tail})

    # 9. Time of day / entry points / timegradient
    time_of_day = (r.u32(), r.u32(), r.u32())  # hours, minutes, seconds
    nep = r.u32()
    r.raw(44 * nep + 23)
    timegradient = r.lstr8()

    # 10. 0x8000 DetailPolygons
    detail_textures = []
    detail_records = []
    for _ in range(r.u32()):
        _, _, aid, name = _read_actor_header(r, actor_counts)
        b28 = r.raw(28)
        r.poly()
        points = r.last_points
        b20 = r.raw(20)
        detail_textures.append(r.lstr8())
        b5 = r.raw(5)
        nv = r.u32()
        tris = r.raw(108 * nv)
        detail_records.append({"id": aid, "name": name, "b28": b28, "points": points, "b20": b20,
                               "tex": detail_textures[-1], "b5": b5, "tris": tris, "n": nv})

    # 11. 0x10000 WaitingPoints
    waiting_points = []
    for _ in range(r.u32()):
        _, _, aid, name = _read_actor_header(r, actor_counts)
        waiting_points.append({"id": aid, "name": name, "data": r.raw(77)})

    # 12. 0x20000 Sound emitters
    sounds = []
    for _ in range(r.u32()):
        _read_actor_header(r, actor_counts)
        r.raw(28)
        r.poly()
        sounds.append(r.lstr16())

    # 13. Camera bookmarks & unit/squad groups
    r.raw(24)
    for _ in range(r.u32()):
        r.lstr8()
        r.raw(24)
    for _ in range(r.u32()):
        r.lstr8()
        for _ in range(r.u32()):
            r.lstr16()

    preset = r.lstr8()

    # 14. 0x40000 (3 instances across base m08, m13, m14)
    for _ in range(r.u32()):
        sv = r.u32()
        if sv != 0x102:
            raise ParseError(f"Unexpected 0x40000 sub_ver={sv:#x} at {r.p - 4:#x}")
        _read_actor_header(r, actor_counts)
        r.raw(118)

    # 15. 0x80000 StoppingPoints (Bus stops / civil targets)
    for _ in range(r.u32()):
        _read_actor_header(r, actor_counts)
        r.raw(24)
        sv = r.u32()
        if sv != 0x102:
            raise ParseError(f"Unexpected 0x80000 sub_ver={sv:#x} at {r.p - 4:#x}")
        r.raw(60)
        r.poly()
        r.lstr16()
        r.raw(5)

    # 16. 4 floats + 3 paired-float lists + minimap label
    r.raw(16)
    c3 = r.u32()
    if c3 != 3:
        raise ParseError(f"Unexpected pair-list mode c3={c3} at {r.p - 4:#x}")
    for _ in range(c3):
        r.raw(8 * r.u32())
    minimap_label = r.lstr8()

    # 17. 0x100000 Decals
    decals = []
    decal_records = []
    for _ in range(r.u32()):
        _, _, aid, name = _read_actor_header(r, actor_counts)
        box = r.f32n(6)
        dver = r.u32()
        if dver != 0x102:
            raise ParseError(f"Unexpected decal ver={dver:#x} at {r.p - 4:#x}")
        decals.append(r.lstr16())
        placement = r.raw(24)
        nv, ni, _nt = r.u32(), r.u32(), r.u32()
        verts = r.raw(nv * 32)
        idx = r.raw(ni * 2)
        box2 = r.f32n(6)
        decal_records.append({"id": aid, "name": name, "bbox": box, "tex": decals[-1], "placement": placement,
                              "verts": verts, "indices": idx, "nv": nv, "ni": ni, "local_bbox": box2})

    # 18. Env/incident config (125B) + 256x256 uint8 grid (65536B)
    r.raw(125)
    cell_grid = r.raw(65536)

    # 19. Post-grid extra entries (present in m03, m04)
    for _ in range(r.u32()):
        r.lstr8()
        flag = r.u8()
        if flag == 0:
            r.raw(8)
        elif flag == 1:
            r.raw(76)
        else:
            raise ParseError(f"Unexpected post-grid entry flag={flag} at {r.p - 1:#x}")

    r.raw(20)
    regions = []
    if v2 >= 0x123:
        r.raw(24)
        for _ in range(r.u32()):
            rname = r.lstr8()
            rpos = r.f32n(3)
            rid = r.u32()
            regions.append((rname, rpos, rid))
    # The usual 16-byte trailer contains an empty mission condition list.
    r.raw(4)
    conditions = []
    for _ in range(r.u32()):
        version = r.u32()
        if version != 0x104:
            raise ParseError(f"Unexpected mission condition version {version:#x} at {r.p - 4:#x}")
        conditions.append({"name": r.lstr8(), "type": r.u32(), "label": r.lstr16(),
                           "parameters": r.raw(12), "message": r.lstr8(), "flag": r.u8()})
    r.raw(8)

    if r.rem() != 0:
        raise ParseError(f"Unconsumed {r.rem()} trailing bytes at {r.p:#x}")

    return {
        "kind": "e4m",
        "v1": v1,
        "v2": v2,
        "hdr_byte": hdr_byte,
        "v3": v3,
        "size": (w, h),
        "height_min_max": (min(hvals), max(hvals)),
        "eft_path": eft_path,
        "time_of_day": time_of_day,
        "timegradient": timegradient,
        "preset": preset,
        "precache": precache,
        "objects": objects,
        "actor_counts": dict(actor_counts),
        "detail_textures": detail_textures,
        "sounds": sounds,
        "decals": decals,
        "liquids": liquids,
        "decal_records": decal_records,
        "detail_records": detail_records,
        "heights": hvals,
        "regions": regions,
        "minimap_label": minimap_label,
        "mission_conditions": conditions,
        "paths": paths,
        "streets": streets,
        "spawn_points": spawn_points,
        "waiting_points": waiting_points,
        "cell_grid": cell_grid,
        "bytes_total": len(data),
    }


def parse_eft(data: bytes) -> dict:
    """Parse an .eft terrain texture tile container completely to EOF."""
    r = Reader(data)
    u0 = r.u32()
    ver = r.u32()
    w = r.u32()
    h = r.u32()
    if ver != 0x101:
        raise ParseError(f"Unexpected .eft version {ver:#x}")
    if not (1 <= w <= 64 and 1 <= h <= 64):
        raise ParseError(f"Implausible .eft tile grid {w}x{h}")
    tbl = struct.unpack_from("<256i", r.raw(1024), 0)
    tile_bytes = w * h * 131072
    r.raw(tile_bytes)
    if r.rem() != 0:
        raise ParseError(f"Unconsumed {r.rem()} trailing bytes in .eft at {r.p:#x}")
    return {
        "kind": "eft",
        "u0": u0,
        "ver": ver,
        "tiles": (w, h),
        "tile_count": w * h,
        "table_min_max": (min(tbl), max(tbl)),
        "table_nonzero": sum(1 for x in tbl if x != 0),
        "bytes_total": len(data),
    }


def parse_lit(data: bytes) -> dict:
    """Parse a Vision .lit (VLIT) lightmap index file completely to EOF."""
    r = Reader(data)
    if r.raw(4) != b"VLIT":
        raise ParseError("Missing VLIT magic")
    ver = r.u32()
    sub = r.u32()
    pad0 = r.u8()
    tag1 = r.raw(20)
    if not tag1.startswith(b"ELOM\x00"):
        raise ParseError(f"Unexpected VLIT inner tag {tag1[:8]!r}")
    data_off = r.u32()
    data_size = r.u32()
    tag2 = r.raw(8)
    if r.p != data_off:
        raise ParseError(f"VLIT data_off mismatch: got {r.p:#x}, expected {data_off:#x}")
    if r.p + data_size != len(data):
        raise ParseError(f"VLIT data_size mismatch: {data_off} + {data_size} != {len(data)}")
    n_pages = r.u32()
    page_w = r.u32()
    page_h = r.u32()
    n_recs = r.u32()
    unk1 = r.u32()
    unk2 = r.u32()
    r.raw(n_recs * 72)
    pages = []
    for _ in range(n_pages):
        raw_name = r.raw(1024)
        pages.append(raw_name.split(b"\x00", 1)[0].decode("latin1"))
    if r.rem() != 0:
        raise ParseError(f"Unconsumed {r.rem()} trailing bytes in .lit at {r.p:#x}")
    return {
        "kind": "lit",
        "ver": ver,
        "sub": sub,
        "pad0": pad0,
        "tag2": tag2.rstrip(b"\x00").decode("latin1"),
        "page_size": (page_w, page_h),
        "n_pages": n_pages,
        "n_recs": n_recs,
        "pages": pages,
        "bytes_total": len(data),
    }


def parse_v3d(data: bytes) -> dict:
    """Parse a Vision ASCII .v3d terrain template file completely across all lines."""
    text = data.decode("latin1")
    lines = text.splitlines()
    headers = {}
    records: Counter = Counter()
    refs = []
    for idx, raw_ln in enumerate(lines, 1):
        ln = raw_ln.strip()
        if not ln:
            continue
        if ln.startswith("[") and ln.endswith("]") and "=" in ln:
            k, v = ln[1:-1].split("=", 1)
            headers[k] = v
        else:
            parts = [p.strip() for p in ln.split(",")]
            tag = parts[0]
            records[tag] += 1
            if tag == "FXLIB" and len(parts) > 1:
                refs.append(("FXLIB", parts[1]))
            elif tag == "SRF" and len(parts) > 5 and parts[5]:
                refs.append(("SRF", parts[5]))
            elif tag == "HMAP" and len(parts) > 1:
                refs.append(("HMAP", parts[1]))
    if "VNUM" not in headers:
        raise ParseError("Missing [VNUM=...] header in .v3d")
    for key, tag in [("NUMVERTICES", "D"), ("NUMHEIGHTFIELDS", "HF"), ("NUMSURFACES", "SRF"), ("NUMHEIGHTMAPS", "HMAP")]:
        expected = int(headers.get(key, "0"))
        actual = records.get(tag, 0)
        if expected != actual:
            raise ParseError(f".v3d {key}={expected} != {actual} {tag} lines")
    return {
        "kind": "v3d",
        "vnum": headers["VNUM"],
        "headers": headers,
        "records": dict(records),
        "refs": refs,
        "bytes_total": len(data),
    }


PARSERS = {
    ".e4m": parse_e4m,
    ".eft": parse_eft,
    ".lit": parse_lit,
    ".v3d": parse_v3d,
}


def parse_file(path: str) -> tuple[dict, bool]:
    ext = os.path.splitext(path)[1].lower()
    if ext not in PARSERS:
        raise ParseError(f"Unsupported extension {ext!r}")
    with open(path, "rb") as f:
        raw = f.read()
    data, containerized = unwrap_container(raw)
    return PARSERS[ext](data), containerized


def dump_file(path: str) -> int:
    try:
        info, containerized = parse_file(path)
    except Exception as exc:
        print(f"ERROR {path}: {exc}", file=sys.stderr)
        return 1

    print(f"File: {path} ({info['bytes_total']} bytes, container={containerized})")
    kind = info["kind"]
    if kind == "e4m":
        print(f"Format: .e4m  v1={info['v1']:#x}  v2={info['v2']:#x}  v3={info['v3']:#x}")
        w, h = info["size"]
        lo, hi = info["height_min_max"]
        print(f"Heightmap: {w}x{h} uint16 (min={lo}, max={hi})")
        print(f"EFT path: {info['eft_path']!r}")
        if info["preset"] is not None:
            print(f"Preset: {info['preset']!r}  Timegradient: {info.get('timegradient')!r}")
        print(f"Precache prototypes: {len(info['precache'])}")
        for s in info["precache"][:5]:
            print(f"  {s}")
        print("Actor counts:")
        for atype, cnt in sorted(info["actor_counts"].items()):
            label = ACTOR_TYPE_NAMES.get(atype, f"{atype:#x}")
            print(f"  {atype:#08x} ({label}): {cnt}")
        if info["objects"]:
            print(f"Sample placed objects (showing first {min(5, len(info['objects']))} of {len(info['objects'])}):")
            for o in info["objects"][:5]:
                p = tuple(round(x, 2) for x in o["pos"])
                print(f"  aid={o['aid']} type={o['atype']:#x} name={o['name']!r} pos={p} proto={o['proto']!r}")
        if info["regions"]:
            print(f"Freeplay regions ({len(info['regions'])}):")
            for rname, rpos, rid in info["regions"]:
                p = tuple(round(x, 1) for x in rpos)
                print(f"  id={rid} name={rname!r} pos={p}")
    elif kind == "eft":
        print(f"Format: .eft  u0={info['u0']}  ver={info['ver']:#x}")
        w, h = info["tiles"]
        print(f"Tiles: {w}x{h} ({info['tile_count']} x 512x512 DXT1 = {info['tile_count'] * 131072} bytes)")
        print(f"Chunk index table (256 x i32): range={info['table_min_max']} nonzero={info['table_nonzero']}")
    elif kind == "lit":
        print(f"Format: .lit (VLIT)  ver={info['ver']}  sub={info['sub']}  tag2={info['tag2']!r}")
        print(f"Lightmap pages: {info['n_pages']} x {info['page_size'][0]}x{info['page_size'][1]}  records={info['n_recs']}")
        print(f"Pages: {info['pages']}")
    elif kind == "v3d":
        print(f"Format: .v3d (Vision ASCII)  VNUM={info['vnum']}")
        print(f"Record counts: {info['records']}")
        print(f"Asset refs: {info['refs']}")
    return 0


def survey_dirs(dirs: list[str]) -> int:
    total = 0
    ok = 0
    containers = 0
    by_ext_ok: Counter = Counter()
    by_ext_total: Counter = Counter()
    e4m_versions: Counter = Counter()
    actor_totals: Counter = Counter()
    proto_prefixes: Counter = Counter()
    failures: defaultdict[str, list[str]] = defaultdict(list)

    for root in dirs:
        if not os.path.isdir(root):
            print(f"WARNING: not a directory: {root}", file=sys.stderr)
            continue
        for dp, _, files in os.walk(root):
            for fn in sorted(files):
                ext = os.path.splitext(fn)[1].lower()
                if ext not in PARSERS:
                    continue
                path = os.path.join(dp, fn)
                total += 1
                by_ext_total[ext] += 1
                try:
                    info, containerized = parse_file(path)
                    ok += 1
                    by_ext_ok[ext] += 1
                    if containerized:
                        containers += 1
                    if info["kind"] == "e4m":
                        e4m_versions[(hex(info["v1"]), hex(info["v2"]))] += 1
                        for at, cnt in info["actor_counts"].items():
                            actor_totals[at] += cnt
                        for s in info["precache"]:
                            pref = s.split(":", 1)[0] + ":" if ":" in s else "<none>"
                            proto_prefixes[pref] += 1
                except Exception as exc:
                    failures[str(exc)].append(path)

    print(f"Surveyed: {ok}/{total} files parsed completely (containers={containers})")
    for ext in sorted(by_ext_total):
        print(f"  {ext}: {by_ext_ok[ext]}/{by_ext_total[ext]}")
    if e4m_versions:
        print(f".e4m versions (v1, v2): {dict(sorted(e4m_versions.items()))}")
    if proto_prefixes:
        print(f".e4m precache prefixes: {dict(proto_prefixes)}")
    if actor_totals:
        summary = {ACTOR_TYPE_NAMES.get(k, hex(k)): v for k, v in sorted(actor_totals.items())}
        print(f".e4m actor totals: {summary}")
    if failures:
        print(f"Failures ({sum(len(v) for v in failures.values())}):")
        for reason, paths in sorted(failures.items()):
            print(f"  [{len(paths)}] {reason}")
            for p in paths[:5]:
                print(f"      {p}")
        return 1
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Inspect or survey .e4m, .eft, .lit, .v3d map files.")
    ap.add_argument("--survey", nargs="+", metavar="DIR", help="Survey all map files in one or more directories")
    ap.add_argument("file", nargs="?", help="Single file to parse and dump")
    args = ap.parse_args()

    if args.survey:
        return survey_dirs(args.survey)
    if args.file:
        return dump_file(args.file)
    ap.print_help()
    return 2


if __name__ == "__main__":
    sys.exit(main())
