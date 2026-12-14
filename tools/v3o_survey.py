#!/usr/bin/env python3
"""Parse and survey Emergency 4 / Vision .v3o model files.

Usage:
  python3 -I tools/v3o_survey.py <file.v3o>                 dump one .v3o file in readable form
  python3 -I tools/v3o_survey.py --survey <dir> [--strict]  parse every .v3o in <dir> and report

Handles both plain text .v3o files and files wrapped in the 0x1337C0D3
compressed container (streaming zlib decompression up to declared size).

By default, --survey accepts engine-tolerated mod quirks (leading blank lines,
trailing empty commas on D/K, missing or typo'd [NUM*=...] / [VNUM] headers,
and duplicate CBOX) while reporting them as warnings. Pass --strict to treat
all such deviations as failures.
"""
import collections
import os
import re
import struct
import sys
import zlib

CONTAINER_MAGIC = b"\xd3\xc0\x37\x13"
CONTAINER_HEADER_SIZE = 20

HEADER_COUNT_KEYS = (
    "NUMSURFACES",
    "NUMVERTICES",
    "NUMBLENDVERTS",
    "NUMPOLYGONS",
    "NUMBONES",
    "NUMMUSCLEANIMS",
    "NUMMUSCLEFRAMES",
)

FLAG_HEADERS = {
    "[SKELETAL]",
    "[BLENDED]",
    "[MUSCLE]",
    "[MUSCLE_USE_NORMALS]",
    "[LEVEL_OF_DETAIL]",
}


class ParseError(Exception):
    pass


def unwrap_container(raw):
    """Return (payload_bytes, is_container, declared_size, short_payload)."""
    if raw.startswith(CONTAINER_MAGIC):
        if len(raw) < CONTAINER_HEADER_SIZE:
            raise ParseError("truncated container header")
        _, ver, size, _, _ = struct.unpack_from("<4sIIII", raw, 0)
        if ver != 1:
            raise ParseError(f"unsupported container version {ver}")
        d = zlib.decompressobj()
        try:
            out = d.decompress(raw[CONTAINER_HEADER_SIZE:])
        except zlib.error as e:
            raise ParseError(f"container zlib error: {e}")
        return out, True, size, len(out) != size
    return raw, False, len(raw), False


def detect_line_ending(data):
    has_crlf = b"\r\n" in data
    stripped = data.replace(b"\r\n", b"")
    has_lf = b"\n" in stripped
    has_cr = b"\r" in stripped
    if has_crlf and not has_lf and not has_cr:
        return "CRLF"
    if has_lf and not has_crlf and not has_cr:
        return "LF"
    if not has_crlf and not has_lf and not has_cr:
        return "NONE"
    return "MIXED"


def parse_int(s, ctx):
    try:
        return int(s)
    except ValueError:
        raise ParseError(f"expected int in {ctx}: {s!r}")


def parse_float(s, ctx):
    try:
        return float(s)
    except ValueError:
        raise ParseError(f"expected float in {ctx}: {s!r}")


def parse_v3o(raw, strict=False):
    payload, is_container, decl_size, short_payload = unwrap_container(raw)
    if short_payload:
        raise ParseError(
            f"short container payload ({len(payload)} of {decl_size} bytes)"
        )
    if payload.startswith(b"DDS ") or b"\x00" in payload[:1024]:
        raise ParseError("binary non-V3O file (e.g. DDS texture)")

    line_ending = detect_line_ending(payload)
    try:
        text = payload.decode("ascii")
        encoding = "ascii"
    except UnicodeDecodeError:
        text = payload.decode("latin1")
        encoding = "latin1"

    lines = text.splitlines()
    if not lines:
        raise ParseError("empty file")

    warnings = []
    pos = 0
    while pos < len(lines) and not lines[pos].strip():
        pos += 1
    if pos > 0:
        if strict:
            raise ParseError("leading blank line(s)")
        warnings.append("leading blank line(s)")
    if pos >= len(lines):
        raise ParseError("empty file")

    first = lines[pos].strip()
    variant = None
    vnum = None
    exporter = None

    if re.fullmatch(r"\[VNUM=\d+\.\d+\]", first):
        vnum = first[6:-1]
        variant = f"VNUM={vnum}"
        pos += 1
    elif first == "[v3o-Tool]":
        variant = "v3o-Tool"
        exporter = "v3o-Tool"
        pos += 1
    elif first.startswith("[Exporter=") and first.endswith("]"):
        exporter = first[10:-1]
        variant = f"Exporter={exporter}"
        pos += 1
    elif first.startswith("[(") and first.endswith("]"):
        if strict:
            raise ParseError(f"non-standard copyright header: {first[:40]!r}")
        warnings.append("non-standard copyright header")
        pos += 1
    elif first.startswith("[") and first.endswith("]"):
        if strict:
            raise ParseError(f"unknown bracket header: {first[:40]!r}")
        warnings.append("modder comment bracket line")
        pos += 1
    elif first.startswith(("SRF,", "D,", "P,", "BOX,")):
        if strict:
            raise ParseError("missing header before first record")
        warnings.append("missing header before first record")
        variant = "headerless"
    elif "VNUM=" in first:
        if strict:
            raise ParseError(f"malformed VNUM header: {first[:40]!r}")
        warnings.append(f"malformed VNUM header ({first[:20]!r})")
        m = re.search(r"VNUM=(\d+\.\d+)", first)
        if m:
            vnum = m.group(1)
            variant = f"VNUM={vnum}"
        pos += 1
    else:
        raise ParseError(f"invalid first line: {first[:40]!r}")

    options = []
    flags = set()
    counts = {}

    # Parse header lines until first record
    while pos < len(lines):
        s = lines[pos].strip()
        if not s:
            pos += 1
            continue
        if s.startswith("//"):
            options.append(s[2:].strip())
            if s.startswith("// Exporter:") and exporter is None:
                exporter = s.split(":", 1)[1].strip()
            pos += 1
            continue
        if s.startswith("[") and s.endswith("]"):
            if s in FLAG_HEADERS:
                flags.add(s)
            elif "=" in s:
                k, v = s[1:-1].split("=", 1)
                if k == "VNUM":
                    vnum = v
                elif k in HEADER_COUNT_KEYS:
                    counts[k] = parse_int(v, f"header {s}")
                else:
                    if strict:
                        raise ParseError(f"unknown header key {k!r}")
                    warnings.append(f"unknown/typo header key {k!r}")
            else:
                if strict:
                    raise ParseError(f"unknown bracket header {s!r}")
                warnings.append("modder comment bracket line")
            pos += 1
            continue
        break

    surfaces = []
    vertices = []
    blendverts = []
    polygons = []
    bones = []
    box = None
    sphere = None
    cbox = None
    frames = []  # list of (name, duration, [A records])

    cur_frame = None
    for idx in range(pos, len(lines)):
        s = lines[idx].strip()
        if not s or s.startswith("//"):
            continue
        parts = [p.strip() for p in s.split(",")]
        tag = parts[0]

        if tag == "SRF":
            if len(parts) != 19:
                raise ParseError(f"SRF field count {len(parts)} != 19 at line {idx + 1}")
            surfaces.append({
                "name": parts[1],
                "flags_3": parse_int(parts[3], "SRF[3]"),
                "texture": parts[5],
                "flags_6": parse_int(parts[6], "SRF[6]"),
                "alpha": parse_int(parts[7], "SRF[7]"),
                "tex2": parts[10],
                "f11": parse_int(parts[11], "SRF[11]"),
                "f12": parse_int(parts[12], "SRF[12]"),
                "rgb": (
                    parse_int(parts[14], "SRF[14]"),
                    parse_int(parts[15], "SRF[15]"),
                    parse_int(parts[16], "SRF[16]"),
                ),
            })
        elif tag == "D":
            if len(parts) == 14 and parts[13] == "" and not strict:
                parts.pop()
                if "trailing comma on D" not in warnings:
                    warnings.append("trailing comma on D")
            if len(parts) != 13:
                raise ParseError(f"D field count {len(parts)} != 13 at line {idx + 1}")
            vals = [parse_int(x, f"D line {idx + 1}") for x in parts[1:]]
            vertices.append(vals)
        elif tag == "BP":
            if len(parts) != 9:
                raise ParseError(f"BP field count {len(parts)} != 9 at line {idx + 1}")
            vals = [parse_int(x, f"BP line {idx + 1}") for x in parts[1:]]
            blendverts.append(vals)
        elif tag == "P":
            if len(parts) != 21:
                raise ParseError(f"P field count {len(parts)} != 21 at line {idx + 1}")
            vc = parse_int(parts[1], f"P[1] line {idx + 1}")
            if vc != 3:
                raise ParseError(f"P vertex count {vc} != 3 at line {idx + 1}")
            v_idx = [parse_int(parts[2 + j], f"P vidx line {idx + 1}") for j in range(vc)]
            s_idx = parse_int(parts[9], f"P sidx line {idx + 1}")
            polygons.append((v_idx, s_idx))
        elif tag == "K":
            if len(parts) < 36:
                raise ParseError(f"K field count {len(parts)} < 36 at line {idx + 1}")
            cnt = parse_int(parts[35], f"K count line {idx + 1}")
            if len(parts) == 37 + 2 * cnt and parts[-1] == "" and not strict:
                parts.pop()
                if "trailing comma on K" not in warnings:
                    warnings.append("trailing comma on K")
            if len(parts) != 36 + 2 * cnt:
                raise ParseError(
                    f"K field count {len(parts)} != {36 + 2 * cnt} at line {idx + 1}"
                )
            weights = []
            for j in range(cnt):
                vi = parse_int(parts[36 + 2 * j], f"K vidx line {idx + 1}")
                w = parse_int(parts[36 + 2 * j + 1], f"K weight line {idx + 1}")
                weights.append((vi, w))
            bones.append({
                "name": parts[1],
                "parent": parse_int(parts[2], "K parent"),
                "sibling": parse_int(parts[3], "K sibling"),
                "child": parse_int(parts[4], "K child"),
                "bbox": [parse_int(x, "K bbox") for x in parts[5:11]],
                "matrix": [parse_int(x, "K mat") for x in parts[11:27]],
                "extra": [parse_int(x, "K extra") for x in parts[27:35]],
                "weights": weights,
            })
        elif tag == "BOX":
            if len(parts) != 7:
                raise ParseError(f"BOX field count {len(parts)} != 7 at line {idx + 1}")
            if box is not None:
                raise ParseError(f"duplicate BOX at line {idx + 1}")
            box = [parse_int(x, f"BOX line {idx + 1}") for x in parts[1:]]
        elif tag == "N":
            if len(parts) != 5:
                raise ParseError(f"N field count {len(parts)} != 5 at line {idx + 1}")
            if sphere is not None:
                raise ParseError(f"duplicate N at line {idx + 1}")
            sphere = [parse_int(x, f"N line {idx + 1}") for x in parts[1:]]
        elif tag == "CBOX":
            if len(parts) != 7:
                raise ParseError(f"CBOX field count {len(parts)} != 7 at line {idx + 1}")
            if cbox is not None:
                if strict:
                    raise ParseError(f"duplicate CBOX at line {idx + 1}")
                warnings.append("duplicate CBOX")
            cbox = [parse_float(x, f"CBOX line {idx + 1}") for x in parts[1:]]
        elif tag == "M":
            if len(parts) != 3:
                raise ParseError(f"M field count {len(parts)} != 3 at line {idx + 1}")
            dur = parse_int(parts[2], f"M duration line {idx + 1}")
            cur_frame = (parts[1], dur, [])
            frames.append(cur_frame)
        elif tag == "A":
            if len(parts) != 8:
                raise ParseError(f"A field count {len(parts)} != 8 at line {idx + 1}")
            if cur_frame is None:
                raise ParseError(f"A record before any M record at line {idx + 1}")
            vals = [parse_int(x, f"A line {idx + 1}") for x in parts[1:]]
            cur_frame[2].append(vals)
        else:
            raise ParseError(f"unknown record tag {tag!r} at line {idx + 1}")

    # Cross-check declared header counts
    if counts:
        actual = {
            "NUMSURFACES": len(surfaces),
            "NUMVERTICES": len(vertices),
            "NUMBLENDVERTS": len(blendverts),
            "NUMPOLYGONS": len(polygons),
            "NUMBONES": len(bones),
            "NUMMUSCLEFRAMES": len(frames),
        }
        for k, act in actual.items():
            if k in counts and counts[k] != act:
                msg = f"header {k}={counts[k]} != actual {act}"
                if strict:
                    raise ParseError(msg)
                warnings.append(f"header {k} mismatch")
        if "NUMMUSCLEANIMS" in counts:
            prefixes = {re.sub(r"\d+$", "", f[0]) for f in frames}
            if counts["NUMMUSCLEANIMS"] != len(prefixes):
                msg = f"header NUMMUSCLEANIMS={counts['NUMMUSCLEANIMS']} != actual {len(prefixes)}"
                if strict:
                    raise ParseError(msg)
                warnings.append("header NUMMUSCLEANIMS mismatch")

    # Validate 1-based indices
    nv = len(vertices)
    ns = len(surfaces)
    nb = len(bones)
    for v_idx, s_idx in polygons:
        for vi in v_idx:
            if not (1 <= vi <= nv):
                raise ParseError(f"polygon vertex index {vi} out of range 1..{nv}")
        if not (1 <= s_idx <= ns):
            raise ParseError(f"polygon surface index {s_idx} out of range 1..{ns}")

    for bp in blendverts:
        if not (1 <= bp[6] <= nv):
            raise ParseError(f"BP vertex index {bp[6]} out of range 1..{nv}")
        if not (1 <= bp[7] <= nb):
            raise ParseError(f"BP bone index {bp[7]} out of range 1..{nb}")

    for _, _, a_list in frames:
        for a in a_list:
            if not (1 <= a[0] <= nv):
                raise ParseError(f"A vertex index {a[0]} out of range 1..{nv}")

    return {
        "container": is_container,
        "bytes": len(payload),
        "encoding": encoding,
        "line_ending": line_ending,
        "variant": variant,
        "vnum": vnum,
        "exporter": exporter,
        "flags": sorted(flags),
        "counts": counts,
        "options_count": len(options),
        "warnings": warnings,
        "surfaces": surfaces,
        "num_vertices": nv,
        "num_blendverts": len(blendverts),
        "num_polygons": len(polygons),
        "bones": bones,
        "box": box,
        "sphere": sphere,
        "cbox": cbox,
        "frames": frames,
    }


def dump_file(path):
    with open(path, "rb") as f:
        raw = f.read()
    m = parse_v3o(raw, strict=False)
    print(f"File: {path}")
    print(
        f"  container={m['container']} bytes={m['bytes']} "
        f"encoding={m['encoding']} line_ending={m['line_ending']}"
    )
    print(
        f"  variant={m['variant']} vnum={m['vnum']} exporter={m['exporter']} "
        f"flags={m['flags']}"
    )
    if m["warnings"]:
        print(f"  warnings={m['warnings']}")
    print(
        f"  surfaces={len(m['surfaces'])} vertices={m['num_vertices']} "
        f"blendverts={m['num_blendverts']} polygons={m['num_polygons']} "
        f"bones={len(m['bones'])} muscle_frames={len(m['frames'])}"
    )
    print(f"  BOX={m['box']}  N={m['sphere']}  CBOX={m['cbox']}")
    for i, s in enumerate(m["surfaces"], 1):
        print(
            f"  SRF[{i}]: name={s['name']!r} tex={s['texture']!r} "
            f"f6={s['flags_6']} alpha={s['alpha']} f11={s['f11']} "
            f"f12={s['f12']} rgb={s['rgb']}"
        )
    if m["bones"]:
        print(f"  Bones ({len(m['bones'])}):")
        for i, b in enumerate(m["bones"][:15], 1):
            print(
                f"    K[{i}]: {b['name']!r} parent={b['parent']} "
                f"sibling={b['sibling']} child={b['child']} "
                f"verts={len(b['weights'])}"
            )
        if len(m["bones"]) > 15:
            print(f"    ... ({len(m['bones']) - 15} more bones)")
    if m["frames"]:
        anims = collections.Counter(re.sub(r"\d+$", "", fn) for fn, _, _ in m["frames"])
        print(f"  Muscle animations: {dict(anims)}")
        for fn, dur, alist in m["frames"][:10]:
            print(f"    M {fn!r} dur={dur}ms verts={len(alist)}")
        if len(m["frames"]) > 10:
            print(f"    ... ({len(m['frames']) - 10} more frames)")


def normalize_reason(why):
    why = re.sub(r" at line \d+$", "", why)
    why = re.sub(r"\(\d+ of \d+ bytes\)", "(...)", why)
    return why


def survey_dir(root, strict=False):
    total = 0
    ok = 0
    clean = 0
    fails = []
    warn_counts = collections.Counter()
    stats = collections.Counter()
    variants = collections.Counter()
    line_endings = collections.Counter()
    encodings = collections.Counter()
    flags_cnt = collections.Counter()

    for dp, _, fs in os.walk(root):
        for fn in sorted(fs):
            if not fn.lower().endswith(".v3o"):
                continue
            total += 1
            p = os.path.join(dp, fn)
            rel = os.path.relpath(p, root)
            try:
                with open(p, "rb") as f:
                    m = parse_v3o(f.read(), strict=strict)
                ok += 1
                if not m["warnings"]:
                    clean += 1
                for w in set(m["warnings"]):
                    warn_counts[w] += 1
                stats["container" if m["container"] else "plain"] += 1
                variants[m["variant"]] += 1
                line_endings[m["line_ending"]] += 1
                encodings[m["encoding"]] += 1
                for fl in m["flags"]:
                    flags_cnt[fl] += 1
            except ParseError as e:
                fails.append((rel, str(e)))

    print(f"Survey: {root} (strict={strict})")
    print(f"  total={total} parsed_ok={ok} (clean={clean}, with_warnings={ok - clean}) failed={len(fails)}")
    print(f"  container/plain: {dict(stats)}")
    print(f"  variants: {dict(variants)}")
    print(f"  line_endings: {dict(line_endings)}")
    print(f"  encodings: {dict(encodings)}")
    print(f"  flags: {dict(flags_cnt)}")
    if warn_counts:
        print("  warnings (files affected):")
        for w, cnt in warn_counts.most_common():
            print(f"    {cnt:5d}  {w}")
    if fails:
        reasons = collections.Counter(normalize_reason(why) for _, why in fails)
        print("  failure reasons:")
        for why, cnt in reasons.most_common(25):
            ex = next(r for r, w in fails if normalize_reason(w) == why)
            print(f"    {cnt:5d}  {why}  (e.g. {ex})")


def main():
    args = sys.argv[1:]
    if len(args) in (2, 3) and args[0] == "--survey":
        strict = "--strict" in args[2:]
        if len(args) == 3 and not strict:
            print(__doc__)
            sys.exit(1)
        survey_dir(args[1], strict=strict)
    elif len(args) == 1 and not args[0].startswith("-"):
        dump_file(args[0])
    else:
        print(__doc__)
        sys.exit(1)


if __name__ == "__main__":
    main()
