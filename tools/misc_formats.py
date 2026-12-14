#!/usr/bin/env python3
"""Inspect and survey miscellaneous binary and text formats from Emergency 4 / 911: First Responders.

Covers:
  smu   .smu precomputed Smutpatch vertex grids
  tex   .tex Vision raw textures
  font  .xff, .vfn, .def bitmap font formats
  vsf   .vsf Vision shader libraries

Usage:
  python3 -I tools/misc_formats.py smu  <file.smu | --survey DIR> [--limit N]
  python3 -I tools/misc_formats.py tex  <file.tex | --survey DIR>
  python3 -I tools/misc_formats.py font <file.{xff,vfn,def} | --survey DIR> [--char C]
  python3 -I tools/misc_formats.py vsf  <file.vsf | --survey DIR>
"""
import argparse
import collections
import math
import os
import re
import struct
import sys
import zlib

CONTAINER_MAGIC = b"\xd3\xc0\x37\x13"
CONTAINER_HEADER_SIZE = 20


class ParseError(Exception):
    pass


def unwrap_container(raw):
    """Unwrap the 0x1337C0D3 compressed container if present."""
    if raw.startswith(CONTAINER_MAGIC):
        if len(raw) < CONTAINER_HEADER_SIZE:
            raise ParseError("truncated container header")
        _, ver, size, _, _ = struct.unpack_from("<4sIIII", raw, 0)
        if ver != 1:
            raise ParseError(f"unsupported container version {ver}")
        try:
            out = zlib.decompressobj().decompress(raw[CONTAINER_HEADER_SIZE:])
        except zlib.error as exc:
            raise ParseError(f"container zlib error: {exc}") from exc
        if len(out) < size:
            raise ParseError(f"short container payload {len(out)} < {size}")
        return out[:size], True
    return raw, False


def iter_files(root, exts):
    for dp, _, fs in os.walk(root):
        for name in sorted(fs):
            if os.path.splitext(name)[1].lower() in exts:
                yield os.path.join(dp, name)


# ---------------------------------------------------------------------------
# .smu — Smutpatch vertex grid
# ---------------------------------------------------------------------------

SMU_RECORD_SIZE = 40


def parse_smu(data):
    """Parse a .smu file into a list of (pos, pad0, normal, pad1, uv) tuples."""
    if len(data) % SMU_RECORD_SIZE != 0:
        raise ParseError(f"size {len(data)} not divisible by {SMU_RECORD_SIZE}")
    records = []
    for off in range(0, len(data), SMU_RECORD_SIZE):
        vals = struct.unpack_from("<10f", data, off)
        pos = vals[0:3]
        pad0 = data[off + 12:off + 16]
        norm = vals[4:7]
        pad1 = data[off + 28:off + 32]
        uv = vals[8:10]
        if any(math.isnan(v) or math.isinf(v) for v in pos + norm):
            raise ParseError(f"NaN/Inf in position or normal at record {off // SMU_RECORD_SIZE}")
        if pad0 != b"\x00\x00\x00\x00" or pad1 != b"\x00\x00\x00\x00":
            raise ParseError(f"non-zero padding at record {off // SMU_RECORD_SIZE}")
        nlen = math.sqrt(norm[0] ** 2 + norm[1] ** 2 + norm[2] ** 2)
        if nlen != 0.0 and abs(nlen - 1.0) > 0.05:
            raise ParseError(f"non-unit non-zero normal ({nlen:.4f}) at record {off // SMU_RECORD_SIZE}")
        records.append((pos, norm, uv))
    return records


def cmd_smu(args):
    if args.survey:
        ok, fails = 0, []
        total_records = 0
        empty_files = 0
        zero_normals = 0
        for p in iter_files(args.survey, {".smu"}):
            try:
                raw, _ = unwrap_container(open(p, "rb").read())
                recs = parse_smu(raw)
                ok += 1
                if not recs:
                    empty_files += 1
                total_records += len(recs)
                zero_normals += sum(1 for _, n, _ in recs if n == (0.0, 0.0, 0.0))
            except ParseError as e:
                fails.append((p, str(e)))
        print(f"smu survey: parsed {ok}/{ok + len(fails)} files "
              f"(empty={empty_files}, records={total_records}, zero_normals={zero_normals})")
        report_failures(fails)
        return 1 if fails else 0

    raw, wrapped = unwrap_container(open(args.target, "rb").read())
    recs = parse_smu(raw)
    print(f"File: {args.target} ({len(raw)} bytes, containerized={wrapped})")
    print(f"Records: {len(recs)} ({SMU_RECORD_SIZE} bytes each)")
    if recs:
        valid = [r for r in recs if r[1] != (0.0, 0.0, 0.0)]
        print(f"Valid hits (unit normal): {len(valid)}, missed/zero normal: {len(recs) - len(valid)}")
        if valid:
            xs = [r[0][0] for r in valid]
            ys = [r[0][1] for r in valid]
            zs = [r[0][2] for r in valid]
            print(f"Position bounds: x=[{min(xs):.2f}, {max(xs):.2f}] "
                  f"y=[{min(ys):.2f}, {max(ys):.2f}] z=[{min(zs):.2f}, {max(zs):.2f}]")
        limit = args.limit if args.limit is not None else 12
        for idx, (pos, norm, uv) in enumerate(recs[:limit]):
            print(f"  [{idx:4d}] pos=({pos[0]:8.3f},{pos[1]:8.3f},{pos[2]:8.3f}) "
                  f"norm=({norm[0]:6.3f},{norm[1]:6.3f},{norm[2]:6.3f}) uv=({uv[0]:.4f},{uv[1]:.4f})")
        if len(recs) > limit:
            print(f"  ... ({len(recs) - limit} more)")
    return 0


# ---------------------------------------------------------------------------
# .tex — Vision Engine raw texture
# ---------------------------------------------------------------------------

TEX_HEADER_SIZE = 19


def parse_tex(data):
    """Parse a .tex file, returning header dict and pixel bytes."""
    if len(data) < TEX_HEADER_SIZE:
        raise ParseError(f"file too short ({len(data)} < {TEX_HEADER_SIZE})")
    w, h, flags, f6, f7, u8, u9, u10, bpp, u12, u16, magic = struct.unpack_from(
        "<HHHBBBBBBIB2s", data, 0
    )
    if magic != b"VT":
        raise ParseError(f"bad magic {magic!r} (expected b'VT')")
    if bpp not in (8, 16, 24, 32):
        raise ParseError(f"unexpected bpp {bpp}")
    expected_pix = w * h * (bpp // 8)
    actual_pix = len(data) - TEX_HEADER_SIZE
    if actual_pix != expected_pix:
        raise ParseError(f"pixel data size {actual_pix} != expected {expected_pix} ({w}x{h}x{bpp}bpp)")
    return {
        "width": w,
        "height": h,
        "flags": flags,
        "f6": f6,
        "f7": f7,
        "u8_10": (u8, u9, u10),
        "bpp": bpp,
        "u12": u12,
        "u16": u16,
        "magic": magic,
        "pixels": data[TEX_HEADER_SIZE:],
    }


def cmd_tex(args):
    if args.survey:
        ok, fails = 0, []
        formats = collections.Counter()
        for p in iter_files(args.survey, {".tex"}):
            try:
                raw, _ = unwrap_container(open(p, "rb").read())
                info = parse_tex(raw)
                ok += 1
                formats[(info["width"], info["height"], info["bpp"], info["flags"], info["f6"])] += 1
            except ParseError as e:
                fails.append((p, str(e)))
        print(f"tex survey: parsed {ok}/{ok + len(fails)} files")
        for fmt, cnt in formats.most_common():
            print(f"  {cnt:3d}  {fmt[0]}x{fmt[1]} {fmt[2]}bpp flags={fmt[3]} f6={fmt[4]}")
        report_failures(fails)
        return 1 if fails else 0

    raw, wrapped = unwrap_container(open(args.target, "rb").read())
    info = parse_tex(raw)
    print(f"File: {args.target} ({len(raw)} bytes, containerized={wrapped})")
    print(f"Dimensions: {info['width']} x {info['height']}, {info['bpp']} bpp")
    print(f"Header: flags={info['flags']} f6={info['f6']} f7={info['f7']} "
          f"u8_10={info['u8_10']} u12={info['u12']} u16={info['u16']} magic={info['magic']!r}")
    print(f"Pixel bytes: {len(info['pixels'])} (exact match)")
    return 0


# ---------------------------------------------------------------------------
# Fonts: .xff, .vfn, .def
# ---------------------------------------------------------------------------

XFF_TEX_WIDTH = 256
XFF_TEX_HEIGHT = 128
XFF_BPP = 4


def parse_xff(data):
    """Parse a .xff bitmap font file."""
    if len(data) < 19:
        raise ParseError("file too short for XFF header")
    magic, ver = struct.unpack_from("<4sI", data, 0)
    if magic != b"XFF\x00":
        raise ParseError(f"bad XFF magic {magic!r}")
    b8, b9, b10, tex_h, count = struct.unpack_from("<BBBII", data, 8)
    codes_end = 19 + count
    rects_end = codes_end + count * 16
    bmp_size = XFF_TEX_WIDTH * tex_h * XFF_BPP
    if len(data) < rects_end + bmp_size:
        raise ParseError(f"truncated XFF file ({len(data)} < {rects_end + bmp_size})")
    if len(data) > rects_end + bmp_size:
        raise ParseError(f"{len(data) - (rects_end + bmp_size)} trailing bytes")
    codes = list(data[19:codes_end])
    glyphs = []
    for i in range(count):
        x, y, w, h = struct.unpack_from("<4I", data, codes_end + i * 16)
        if x + w > XFF_TEX_WIDTH or y + h > tex_h:
            raise ParseError(f"glyph {i} rect ({x},{y},{w},{h}) exceeds {XFF_TEX_WIDTH}x{tex_h}")
        glyphs.append({"code": codes[i], "x": x, "y": y, "w": w, "h": h})
    return {
        "kind": "xff",
        "version": ver,
        "header_bytes": (b8, b9, b10),
        "tex_width": XFF_TEX_WIDTH,
        "tex_height": tex_h,
        "count": count,
        "glyphs": glyphs,
        "bitmap": data[rects_end:],
    }


def parse_vfn(data):
    """Parse a .vfn Vision bitmap font file."""
    if len(data) < 16 + 256 * 4:
        raise ParseError("file too short for VFNT header and offset table")
    magic, ver, u8, u12 = struct.unpack_from("<4sIII", data, 0)
    if magic != b"VFNT":
        raise ParseError(f"bad VFNT magic {magic!r}")
    offsets = struct.unpack_from("<256I", data, 16)
    nonzero_slots = [(i, o) for i, o in enumerate(offsets) if o != 0]
    pos = 16 + 256 * 4
    glyphs = []
    while pos < len(data):
        if pos + 16 > len(data):
            raise ParseError(f"truncated glyph header at {pos:#x}")
        w, h, code, y_off, src_x, src_y = struct.unpack_from("<HHHHII", data, pos)
        pix_bytes = w * h * 3
        if pos + 16 + pix_bytes > len(data):
            raise ParseError(f"truncated glyph pixels for {code:#x} at {pos:#x}")
        glyphs.append({
            "offset": pos,
            "code": code,
            "w": w,
            "h": h,
            "y_offset": y_off,
            "src_x": src_x,
            "src_y": src_y,
            "pixels": data[pos + 16:pos + 16 + pix_bytes],
        })
        pos += 16 + pix_bytes
    if pos != len(data):
        raise ParseError(f"{len(data) - pos} trailing bytes at {pos:#x}")
    return {
        "kind": "vfn",
        "version": ver,
        "reserved": (u8, u12),
        "offset_table_count": len(nonzero_slots),
        "glyphs": glyphs,
    }


def parse_def(data):
    """Parse a .def bitmap font atlas glyph table."""
    if len(data) % 10 != 0:
        raise ParseError(f"size {len(data)} not divisible by 10")
    glyphs = []
    for off in range(0, len(data), 10):
        code, x1, y1, x2, y2 = struct.unpack_from("<5H", data, off)
        if x1 > x2 or y1 > y2:
            raise ParseError(f"inverted rect ({x1},{y1})-({x2},{y2}) at record {off // 10}")
        glyphs.append({"code": code, "x1": x1, "y1": y1, "x2": x2, "y2": y2})
    return {"kind": "def", "glyphs": glyphs}


def parse_font_file(path, data):
    ext = os.path.splitext(path)[1].lower()
    if ext == ".xff" or data.startswith(b"XFF\x00"):
        return parse_xff(data)
    if ext == ".vfn" or data.startswith(b"VFNT"):
        return parse_vfn(data)
    if ext == ".def":
        return parse_def(data)
    raise ParseError(f"unrecognized font extension {ext}")


def cmd_font(args):
    if args.survey:
        by_ext = collections.defaultdict(lambda: [0, []])
        for p in iter_files(args.survey, {".xff", ".vfn", ".def"}):
            ext = os.path.splitext(p)[1].lower()
            try:
                raw, _ = unwrap_container(open(p, "rb").read())
                parse_font_file(p, raw)
                by_ext[ext][0] += 1
            except ParseError as e:
                by_ext[ext][1].append((p, str(e)))
        total_ok = sum(v[0] for v in by_ext.values())
        total_fail = sum(len(v[1]) for v in by_ext.values())
        print(f"font survey: parsed {total_ok}/{total_ok + total_fail} files")
        for ext in sorted(by_ext):
            ok, fails = by_ext[ext]
            print(f"  {ext}: parsed {ok}/{ok + len(fails)}")
            if fails:
                report_failures(fails)
        return 1 if total_fail else 0

    raw, wrapped = unwrap_container(open(args.target, "rb").read())
    res = parse_font_file(args.target, raw)
    print(f"File: {args.target} ({len(raw)} bytes, containerized={wrapped}, kind={res['kind']})")
    if res["kind"] == "xff":
        print(f"Version: {res['version']}, header_bytes={res['header_bytes']}, "
              f"atlas={res['tex_width']}x{res['tex_height']}x32bpp, glyphs={res['count']}")
        for g in res["glyphs"][:10]:
            ch = bytes([g["code"]]).decode("cp1252", errors="replace")
            print(f"  code={g['code']:#04x} ({ch!r}) rect=({g['x']},{g['y']},{g['w']},{g['h']})")
        if args.char:
            target_code = ord(args.char[0])
            match = [g for g in res["glyphs"] if g["code"] == target_code]
            if match:
                g = match[0]
                bmp = res["bitmap"]
                print(f"\nGlyph {args.char[0]!r} ({g['x']},{g['y']},{g['w']},{g['h']}):")
                for r in range(g["h"]):
                    off = (g["y"] + r) * res["tex_width"] * 4 + g["x"] * 4
                    row = [any(bmp[off + c * 4:off + (c + 1) * 4]) for c in range(g["w"])]
                    print("  " + "".join("#" if v else "." for v in row))
    elif res["kind"] == "vfn":
        print(f"Version: {res['version']}, reserved={res['reserved']}, "
              f"offset_table_slots={res['offset_table_count']}, glyphs={len(res['glyphs'])}")
        for g in res["glyphs"][:10]:
            ch = bytes([g["code"]]).decode("cp1252", errors="replace")
            print(f"  @{g['offset']:#06x} code={g['code']:#04x} ({ch!r}) "
                  f"{g['w']}x{g['h']} y_off={g['y_offset']} src=({g['src_x']},{g['src_y']})")
        if args.char:
            target_code = ord(args.char[0])
            match = [g for g in res["glyphs"] if g["code"] == target_code]
            if match:
                g = match[0]
                pix = g["pixels"]
                print(f"\nGlyph {args.char[0]!r} ({g['w']}x{g['h']}, y_off={g['y_offset']}):")
                for r in range(g["h"]):
                    row = [any(pix[(r * g["w"] + c) * 3:(r * g["w"] + c + 1) * 3]) for c in range(g["w"])]
                    print("  " + "".join("#" if v else "." for v in row))
    elif res["kind"] == "def":
        glyphs = res["glyphs"]
        mx = max((g["x2"] for g in glyphs), default=0)
        my = max((g["y2"] for g in glyphs), default=0)
        print(f"Glyphs: {len(glyphs)}, atlas bounds <= ({mx}, {my})")
        for g in glyphs[:10]:
            ch = chr(g["code"]) if g["code"] >= 32 else f"\\x{g['code']:02x}"
            print(f"  code={g['code']:4d} ({ch!r}) rect=({g['x1']},{g['y1']})-({g['x2']},{g['y2']}) "
                  f"size=({g['x2']-g['x1']}x{g['y2']-g['y1']})")
    return 0


# ---------------------------------------------------------------------------
# .vsf — Vision shader library
# ---------------------------------------------------------------------------


def parse_vsf(text):
    """Parse a .vsf Vision shader library, verifying complete brace-balanced structure."""
    headers = {}
    constants = []
    shaders = []
    effects = []
    lines = text.splitlines()
    i = 0
    n = len(lines)

    def strip_line_comment(s):
        idx = s.find("//")
        return s[:idx] if idx != -1 else s

    while i < n:
        raw = lines[i]
        s = strip_line_comment(raw).strip()
        i += 1
        if not s:
            continue
        if s.startswith("/*"):
            while i < n and "*/" not in s:
                s = lines[i]
                i += 1
            continue
        m_kv = re.match(r"^([A-Za-z_][A-Za-z0-9_]*)\s*=\s*(.+?);$", s)
        if m_kv:
            headers[m_kv.group(1)] = m_kv.group(2).strip()
            continue
        m_blk = re.match(r"^(CONSTANTS|SHADER|EFFECT)(?:\s+(.+?))?\s*\{$", s)
        if not m_blk:
            raise ParseError(f"unexpected top-level syntax at line {i}: {s!r}")
        kind = m_blk.group(1)
        name = (m_blk.group(2) or "").strip()
        start_line = i
        depth = strip_line_comment(raw).count("{") - strip_line_comment(raw).count("}")
        body_lines = []
        while depth > 0:
            if i >= n:
                raise ParseError(f"unclosed {kind} {name!r} starting at line {start_line}")
            cur = lines[i]
            i += 1
            code = strip_line_comment(cur)
            depth += code.count("{") - code.count("}")
            if depth > 0:
                body_lines.append(cur)
            elif depth < 0:
                raise ParseError(f"extra closing brace at line {i}")
        if kind == "CONSTANTS":
            for bl in body_lines:
                bs = strip_line_comment(bl).strip()
                if bs:
                    constants.append(bs)
        elif kind == "SHADER":
            stages = sum(1 for bl in body_lines if re.match(r"^\s*STAGE\b", bl))
            has_vp = any("vertexprogram" in bl or "vertexshader" in bl for bl in body_lines)
            has_fp = any("fragmentshader" in bl or "pixelshader" in bl for bl in body_lines)
            shaders.append({"name": name, "line": start_line, "stages": stages, "vp": has_vp, "fp": has_fp})
        elif kind == "EFFECT":
            fallbacks = []
            for bl in body_lines:
                fm = re.match(r"^\s*FALLBACK\(([^)]+)\)\s*=\s*\{([^}]*)\}\s*;?", bl)
                if fm:
                    fallbacks.append((fm.group(1).strip(), [x.strip() for x in fm.group(2).split(",") if x.strip()]))
            effects.append({"name": name, "line": start_line, "fallbacks": fallbacks})

    return {
        "headers": headers,
        "constants": constants,
        "shaders": shaders,
        "effects": effects,
    }


def cmd_vsf(args):
    if args.survey:
        ok, fails = 0, []
        for p in iter_files(args.survey, {".vsf"}):
            try:
                raw, _ = unwrap_container(open(p, "rb").read())
                res = parse_vsf(raw.decode("latin1"))
                ok += 1
                print(f"  OK {p}: headers={res['headers']} shaders={len(res['shaders'])} effects={len(res['effects'])}")
            except (ParseError, UnicodeDecodeError) as e:
                fails.append((p, str(e)))
        print(f"vsf survey: parsed {ok}/{ok + len(fails)} files")
        report_failures(fails)
        return 1 if fails else 0

    raw, wrapped = unwrap_container(open(args.target, "rb").read())
    res = parse_vsf(raw.decode("latin1"))
    print(f"File: {args.target} ({len(raw)} bytes, containerized={wrapped})")
    print(f"Headers: {res['headers']}")
    print(f"Constants: {len(res['constants'])}")
    for c in res["constants"]:
        print(f"  {c}")
    print(f"Shaders: {len(res['shaders'])}")
    for sh in res["shaders"][:15]:
        print(f"  line {sh['line']:5d}: {sh['name']} (stages={sh['stages']}, vp={sh['vp']}, fp={sh['fp']})")
    if len(res["shaders"]) > 15:
        print(f"  ... ({len(res['shaders']) - 15} more)")
    print(f"Effects: {len(res['effects'])}")
    for ef in res["effects"][:15]:
        fb_str = "; ".join(f"{cond}->[{','.join(slist)}]" for cond, slist in ef["fallbacks"])
        print(f"  line {ef['line']:5d}: {ef['name']}: {fb_str}")
    if len(res["effects"]) > 15:
        print(f"  ... ({len(res['effects']) - 15} more)")
    return 0


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------


def report_failures(fails):
    if not fails:
        return
    reasons = collections.Counter(err for _, err in fails)
    print(f"failures ({len(fails)}):")
    for why, cnt in reasons.most_common(15):
        print(f"  {cnt:5d}  {why}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="cmd", required=True)

    for name in ("smu", "tex", "font", "vsf"):
        p = sub.add_parser(name)
        p.add_argument("target", nargs="?", help="file to inspect")
        p.add_argument("--survey", metavar="DIR", help="recursively parse all matching files under DIR")
        if name == "smu":
            p.add_argument("--limit", type=int, default=None, help="max records to print")
        if name == "font":
            p.add_argument("--char", help="render ASCII glyph preview for a single character (.xff/.vfn)")

    args = parser.parse_args()
    if not args.survey and not args.target:
        parser.error("provide either a file path or --survey DIR")

    handlers = {"smu": cmd_smu, "tex": cmd_tex, "font": cmd_font, "vsf": cmd_vsf}
    sys.exit(handlers[args.cmd](args))


if __name__ == "__main__":
    main()
