#!/usr/bin/env python3 -I
"""Writes the snowflake atlas of the falling snow (docs/presentation.md "Weather", D-124).

No third-party data: every flake is made here from random numbers (a fixed seed), as a six-fold
symmetric shape: a hexagonal core or plate, six arms that taper, side branches at 60 degrees (some
with branches of their own), and plates with hollow windows and spokes. Each flake is drawn from a
signed-distance description with a one-pixel soft edge, 2 x 2 supersampled, into one cell of an
atlas. The atlas is 8 x 8 cells of 32 x 32 pixels, one byte each (R8, 65,536 bytes); the shader
reads it with one texture fetch.

    python3 -I tools/gen_snowflakes.py            writes src/render/src/snowflake_atlas.cpp
    python3 -I tools/gen_snowflakes.py --png a.png   also writes a picture of the atlas (stdlib only)

The output depends on nothing but this file and Python's `random` module (Mersenne Twister, stable
across versions for `random()`); tests/render/test_snowflakes.cpp pins its checksum.
"""
import math
import pathlib
import random
import struct
import sys
import zlib

CELLS = 8
CELL = 32
SIZE = CELLS * CELL
RADIUS_PX = 14.0          # a flake's tip is this far from the cell's centre (2 pixels of margin)
PIXEL = 1.0 / RADIUS_PX   # a pixel in flake units (the tip is at 1)
SEED = 1224
OUT = pathlib.Path(__file__).resolve().parent.parent / "src" / "render" / "src" / "snowflake_atlas.cpp"

S30, C30 = math.sin(math.radians(30)), math.cos(math.radians(30))


def clamp01(x):
    return 0.0 if x < 0 else 1.0 if x > 1 else x


def coverage(distance, half_width):
    """1 inside a feature of this half width, 0 outside, a pixel wide soft edge."""
    return clamp01(0.5 + (half_width - distance) / PIXEL)


def segment(px, py, ax, ay, bx, by):
    """Distance from a point to a segment, and where along it (0..1) the nearest point is."""
    dx, dy = bx - ax, by - ay
    l2 = dx * dx + dy * dy
    t = 0.0 if l2 == 0 else clamp01(((px - ax) * dx + (py - ay) * dy) / l2)
    cx, cy = ax + dx * t, ay + dy * t
    return math.hypot(px - cx, py - cy), t


def hex_distance(r, a, apothem):
    """Signed distance to a hexagon (corners on the arms) of this apothem, for the folded angle a."""
    return r * math.cos(math.radians(30) - a) - apothem


class Flake:
    """One crystal. Everything is in units of the arm's full length (the tip is at 1)."""

    def __init__(self, rng, kind):
        self.kind = kind
        self.length = rng.uniform(0.78, 0.98)
        self.core = rng.uniform(0.08, 0.16)
        self.w0 = rng.uniform(0.04, 0.06)
        self.w1 = rng.uniform(0.035, 0.045)
        self.branches = []  # (distance along the arm, length, angle, half width, sub-branches)
        self.plate = 0.0
        self.windows = []   # (inner apothem, outer apothem): hollow rings of the plate
        self.spokes = True
        self.fill = 0.5
        if kind == "star":
            self.add_branches(rng, rng.randint(1, 3), 0.28, 0.5, 0.45, 0.0)
        elif kind == "dendrite":
            self.add_branches(rng, rng.randint(3, 5), 0.22, 0.8, 0.5, 0.0)
        elif kind == "fern":
            self.add_branches(rng, rng.randint(4, 6), 0.2, 0.85, 0.55, 0.7)
        elif kind == "plate":
            self.plate = rng.uniform(0.5, 0.78)
            self.core = rng.uniform(0.18, 0.3)
            n = rng.randint(1, 2)
            edges = sorted(rng.uniform(0.12, self.plate * 0.85) for _ in range(2 * n))
            self.windows = [(edges[2 * i], edges[2 * i + 1]) for i in range(n)]
            self.length = rng.uniform(self.plate + 0.04, min(self.plate + 0.2, 0.98))
            self.fill = rng.uniform(0.35, 0.6)
            if rng.random() < 0.5:
                self.add_branches(rng, rng.randint(1, 2), self.plate * 0.8, 0.95, 0.35, 0.0)
        elif kind == "sector":
            # A plate with a broad sector between each pair of arms, which end in branches.
            self.plate = rng.uniform(0.35, 0.5)
            self.core = rng.uniform(0.12, 0.2)
            self.add_branches(rng, rng.randint(2, 4), self.plate, 0.9, 0.5, 0.0)
            self.fill = 0.55
            self.w0 = rng.uniform(0.06, 0.08)

    def add_branches(self, rng, count, first, last, taper, sub):
        """`count` pairs of side branches from `first` to `last` of the arm, shorter towards the tip."""
        for k in range(count):
            f = first + (last - first) * (k / max(count - 1, 1) if count > 1 else 0.5)
            s = f * self.length
            room = (1.0 - f * taper) * rng.uniform(0.3, 0.42)
            angle = math.radians(60 + rng.uniform(-6, 6))
            hw = max(0.035, self.w0 * (1 - 0.35 * f) * rng.uniform(0.55, 0.8))
            subs = []
            if sub > 0 and room > 0.14 and rng.random() < sub:
                subs.append((rng.uniform(0.45, 0.75) * room, room * rng.uniform(0.3, 0.45)))
            self.branches.append((s, room, angle, hw, subs))

    def arm(self, x, y):
        """The value of one arm with its branches (symmetric about the x axis), at (x, y), y >= 0."""
        best = 0.0
        d, t = segment(x, y, 0.0, 0.0, self.length, 0.0)
        best = max(best, coverage(d, self.w0 + (self.w1 - self.w0) * t))
        for s, room, angle, hw, subs in self.branches:
            bx, by = s + math.cos(angle) * room, math.sin(angle) * room
            d, t = segment(x, y, s, 0.0, bx, by)
            best = max(best, coverage(d, hw * (1 - 0.5 * t)))
            for at, sub_len in subs:
                # A branch of the branch, back towards the arm's tip (60 degrees off the branch).
                sx, sy = s + math.cos(angle) * at, math.sin(angle) * at
                sa = angle - math.radians(60)
                d, t = segment(x, y, sx, sy, sx + math.cos(sa) * sub_len, sy + math.sin(sa) * sub_len)
                best = max(best, coverage(d, hw * 0.7 * (1 - 0.5 * t)))
        return best

    def value(self, px, py):
        """The flake at (px, py): 0..1."""
        r = math.hypot(px, py)
        if r > 1.0:
            return 0.0
        # Fold into the wedge between an arm (angle 0) and the middle of the gap to the next one (30).
        a = math.atan2(py, px) % math.radians(60)
        if a > math.radians(30):
            a = math.radians(60) - a
        x, y = r * math.cos(a), r * math.sin(a)
        mx, my = r * math.cos(math.radians(60) - a), r * math.sin(math.radians(60) - a)
        v = 0.0
        if self.spokes or not self.plate:
            v = max(self.arm(x, y), self.arm(mx, my))
        # The hexagonal core, and a plate with hollow windows.
        v = max(v, coverage(hex_distance(r, a, self.core * C30), 0.0))
        if self.plate:
            outer = hex_distance(r, a, self.plate * C30)
            body = coverage(outer, 0.0) * self.fill
            for inner_a, outer_a in self.windows:
                inside = hex_distance(r, a, outer_a * C30)
                hole = coverage(inside, 0.0) * coverage(-hex_distance(r, a, inner_a * C30), 0.0)
                body *= 1.0 - hole
            rim = coverage(abs(outer), 0.6 * PIXEL)
            v = max(v, body, rim)
        return v


def render(flake):
    cell = [[0.0] * CELL for _ in range(CELL)]
    offsets = (0.25, 0.75)
    centre = CELL / 2.0
    for yy in range(CELL):
        for xx in range(CELL):
            total = 0.0
            for oy in offsets:
                for ox in offsets:
                    px = (xx + ox - centre) / RADIUS_PX
                    py = (yy + oy - centre) / RADIUS_PX
                    total += flake.value(px, py)
            cell[yy][xx] = total / 4.0
    return cell


def build():
    rng = random.Random(SEED)
    kinds = ["dendrite", "fern", "star", "plate", "sector", "dendrite", "fern", "star"]
    atlas = bytearray(SIZE * SIZE)
    for i in range(CELLS * CELLS):
        flake = Flake(rng, kinds[(i * 5 + i // CELLS) % len(kinds)])
        cell = render(flake)
        cx, cy = (i % CELLS) * CELL, (i // CELLS) * CELL
        for yy in range(CELL):
            for xx in range(CELL):
                atlas[(cy + yy) * SIZE + cx + xx] = int(round(255 * clamp01(cell[yy][xx])))
    return bytes(atlas)


def fnv1a(data):
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def write_cpp(atlas):
    lines = []
    for i in range(0, len(atlas), 24):
        lines.append("    " + ", ".join(str(b) for b in atlas[i:i + 24]) + ",")
    text = f"""// Generated by tools/gen_snowflakes.py. Do not edit.
// Procedural six-fold snowflakes, made from random parameters (seed {SEED}); no third-party data.
// {CELLS} x {CELLS} flakes of {CELL} x {CELL} pixels, one byte (coverage) each, row by row.

#include "oe/render/snowflakes.hpp"

namespace oe::render {{

namespace {{

constexpr std::uint8_t kAtlas[{SIZE * SIZE}] = {{
{chr(10).join(lines)}
}};

}} // namespace

std::span<const std::uint8_t> snowflake_atlas() {{
    return kAtlas;
}}

std::uint32_t snowflake_atlas_checksum() {{
    return 0x{fnv1a(atlas):08x}u; // FNV-1a of the bytes above
}}

}} // namespace oe::render
"""
    OUT.write_text(text)
    print(f"wrote {OUT} ({len(atlas)} bytes, checksum {fnv1a(atlas):08x})")


def write_png(atlas, path):
    raw = b"".join(b"\x00" + atlas[y * SIZE:(y + 1) * SIZE] for y in range(SIZE))

    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        return c + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", SIZE, SIZE, 8, 0, 0, 0, 0)) +
           chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))
    pathlib.Path(path).write_bytes(png)
    print(f"wrote {path}")


def main(argv):
    atlas = build()
    write_cpp(atlas)
    if "--png" in argv:
        write_png(atlas, argv[argv.index("--png") + 1])
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
