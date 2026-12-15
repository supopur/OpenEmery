#!/usr/bin/env python3
"""Survey the particle emitters (`Emitters/*.xml`) and the fire data that uses them.

Usage:
  python3 -I tools/emitter_survey.py [NAME=]DATA_DIR [[NAME=]MOD_DIR ...] [options]

The first directory is the base game's `Data` folder; the others are mod folders laid
out like it (`Emitters/`, `Prototypes/`, `Maps/`, `Specs/`). A mod sees its own files
first, then the base game's, as through `mod:` paths in the game.

Options:
  --only SECTION[,SECTION]  print only these sections: counts, fields, enums, curves,
                            colors, textures, fire, pairs, prototypes, maps, materials
  --dump NAME               print one emitter's layers compactly (every corpus that has it)
  --png OUTDIR              write the top mip of every texture used by a fire-related
                            emitter as PNG into OUTDIR (for looking at them)

Reports, per corpus: every element and attribute of the emitter files with value ranges
and the distinct values of enum-like fields, the colour and size curves, texture
references and whether they resolve (case-insensitively), the DDS format, size and alpha
content of every used texture, the fire-related emitters and their layers, the a/b/c
variant families, particle prototypes (`isparticle = 1`), `FireChild` nodes in
prototypes, `.e4m` FireObjects and `Specs/materials.xml`.

Reads only; writes nothing into the given folders. See docs/formats/emitters.md.
"""
import collections
import os
import re
import struct
import sys
import xml.etree.ElementTree as ET
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import e4m_survey  # noqa: E402
import e4p_tree  # noqa: E402

CONTAINER_MAGIC = b"\xd3\xc0\x37\x13"

# Category by emitter name; first match wins. "firework" is checked before "fire".
CATEGORIES = [
    ("firework", re.compile(r"firework")),
    ("haze", re.compile(r"haze")),
    ("explosion", re.compile(r"explo|wheelburst")),
    ("extinguish", re.compile(r"water|extingu|foam|pump|steam|powder|hydrant|vollstrahl")),
    ("fire", re.compile(r"burn|fire|flame|molotov|gluehen|kaminbrand")),
    ("smoke", re.compile(r"smok|exhaust|rauch")),
    ("sparks", re.compile(r"spark|ember")),
]
FIRE_CATEGORIES = {"fire", "smoke", "explosion", "sparks", "haze"}


def category(name):
    n = name.lower()
    for cat, rx in CATEGORIES:
        if rx.search(n):
            return cat
    return "other"


# ---------------------------------------------------------------------------- files

def unwrap(raw):
    data, _ = e4m_survey.unwrap_container(raw)
    return data


class Corpus:
    def __init__(self, name, root, parent=None):
        self.name = name
        self.root = root
        self.parent = parent
        self.index = {}  # lower-case relative path with '/' -> real path
        for dp, dirs, files in os.walk(root):
            dirs.sort()
            for fn in sorted(files):
                full = os.path.join(dp, fn)
                rel = os.path.relpath(full, root).replace(os.sep, "/").lower()
                self.index[rel] = full

    def files(self, folder, ext):
        prefix = folder.lower().rstrip("/") + "/"
        return sorted((k, v) for k, v in self.index.items()
                      if k.startswith(prefix) and k.endswith(ext))

    def resolve(self, vpath):
        """Resolves a `mod:`/`base:`/bare path case-insensitively; returns (corpus, path) or None."""
        p = vpath.replace("\\", "/")
        for pre in ("mod:", "base:"):
            if p.lower().startswith(pre):
                p = p[len(pre):]
        p = p.lstrip("/").lower()
        c = self
        while c is not None:
            if p in c.index:
                return c, c.index[p]
            c = c.parent
        return None


def decode_text(raw):
    if raw[:2] == b"\xff\xfe":
        return raw[2:].decode("utf-16-le"), "utf-16le-bom"
    if raw[:2] == b"\xfe\xff":
        return raw[2:].decode("utf-16-be"), "utf-16be-bom"
    if raw[:3] == b"\xef\xbb\xbf":
        return raw[3:].decode("utf-8"), "utf-8-bom"
    if len(raw) > 1 and raw[1] == 0:
        return raw.decode("utf-16-le"), "utf-16le"
    try:
        return raw.decode("utf-8"), "utf-8"
    except UnicodeDecodeError:
        return raw.decode("latin-1"), "latin-1"


def parse_xml(raw):
    text, enc = decode_text(unwrap(raw))
    text = re.sub(r"^\s*<\?xml[^>]*\?>", "", text)
    return ET.fromstring(text), enc


# ---------------------------------------------------------------------------- emitters

def parse_emitter(raw):
    root, enc = parse_xml(raw)
    layers = []
    extra_root = [c.tag for c in root if c.tag != "layer"]
    for lay in root.iter("layer"):
        fields = collections.OrderedDict()
        order = []
        for el in lay:
            order.append(el.tag)
            if el.tag in fields:
                fields[el.tag + "#dup"] = dict(el.attrib)
            else:
                fields[el.tag] = dict(el.attrib)
        layers.append({"fields": fields, "order": order})
    return {"root": root.tag, "root_attrs": dict(root.attrib), "layers": layers,
            "encoding": enc, "extra_root": extra_root}


def fnum(s):
    try:
        return float(s)
    except (TypeError, ValueError):
        return None


def curve(fields, tag):
    c = fields.get(tag)
    if not c:
        return None
    n = int(fnum(c.get("numValues")) or 0)
    vals = [fnum(c.get(f"v{i}")) for i in range(n)]
    return {"n": n, "scale": fnum(c.get("scale")), "v": vals}


def layer_summary(L):
    f = L["fields"]

    def g(tag, attr, default=None):
        v = f.get(tag, {}).get(attr)
        return default if v is None else v

    def curve_mean(tag):
        c = curve(f, tag)
        if not c or not c["v"] or any(v is None for v in c["v"]):
            return None
        return sum(c["v"]) / len(c["v"]) * (c["scale"] or 0)

    rgb = [curve_mean(t) for t in ("colorRed", "colorGreen", "colorBlue")]
    alpha = curve(f, "colorAlpha")
    ns = curve(f, "newsize")
    return {
        "tex": g("TexName", "TexName", ""),
        "blend": g("blending", "mode"), "type": g("Type", "Type"), "shape": g("Shape", "Shape"),
        "align": g("alignment", "type"), "detail": g("detail", "value"), "haze": g("haze", "enabled"),
        "enabled": g("Enabled", "Enabled"), "coll": g("Collision", "Collision"),
        "br": fnum(g("birthrate", "value")), "max": fnum(g("maxparticles", "count")),
        "life": fnum(g("lifetime", "time")), "delay": fnum(g("delay", "time")),
        "fullinit": "fullinit" in f, "gz": fnum(g("gravity", "z")),
        "size_scale": ns["scale"] if ns else None,
        "size_curve": ns["v"] if ns else None,
        "rgb": rgb,
        "alpha_peak": (max(v for v in alpha["v"] if v is not None) * (alpha["scale"] or 0)
                       if alpha and alpha["v"] else None),
        "speed": fnum(g("speed", "start")),
    }


def load_emitters(corpus):
    out = {}
    errors = []
    for rel, full in corpus.files("emitters", ".xml"):
        if rel.count("/") != 1:  # only Emitters/<name>.xml is found by name
            continue
        name = os.path.splitext(os.path.basename(rel))[0]
        try:
            with open(full, "rb") as fh:
                e = parse_emitter(fh.read())
        except Exception as exc:  # noqa: BLE001 - research tool: report and go on
            errors.append((full, str(exc)))
            continue
        e["path"] = full
        e["file"] = os.path.basename(full)
        out[name] = e
    return out, errors


def emitter_lookup(corpus, emitters_by_corpus, name):
    c = corpus
    while c is not None:
        e = emitters_by_corpus[c.name].get(name.lower())
        if e is not None:
            return c, e
        c = c.parent
    return None, None


# ---------------------------------------------------------------------------- DDS

def _rgb565(c):
    r = (c >> 11) & 31
    g = (c >> 5) & 63
    b = c & 31
    return ((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2))


def _color_block(blk, four_color):
    c0, c1, idx = struct.unpack_from("<HHI", blk)
    p0, p1 = _rgb565(c0), _rgb565(c1)
    if four_color or c0 > c1:
        p2 = tuple((2 * a + b) // 3 for a, b in zip(p0, p1))
        p3 = tuple((a + 2 * b) // 3 for a, b in zip(p0, p1))
        pal = [p0 + (255,), p1 + (255,), p2 + (255,), p3 + (255,)]
    else:
        p2 = tuple((a + b) // 2 for a, b in zip(p0, p1))
        pal = [p0 + (255,), p1 + (255,), p2 + (255,), (0, 0, 0, 0)]
    return [pal[(idx >> (2 * i)) & 3] for i in range(16)]


def _dxt5_alpha(blk):
    a0, a1 = blk[0], blk[1]
    bits = int.from_bytes(blk[2:8], "little")
    if a0 > a1:
        pal = [a0, a1] + [((7 - i) * a0 + i * a1) // 7 for i in range(1, 7)]
    else:
        pal = [a0, a1] + [((5 - i) * a0 + i * a1) // 5 for i in range(1, 5)] + [0, 255]
    return [pal[(bits >> (3 * i)) & 7] for i in range(16)]


def _mask_shift(mask):
    if mask == 0:
        return 0, 0
    shift = (mask & -mask).bit_length() - 1
    return shift, (mask >> shift)


def read_dds(raw):
    """Returns header info and the top mip as a flat RGBA list (or None)."""
    data = unwrap(raw)
    if data[:4] != b"DDS ":
        return {"error": "not DDS"}, None
    h, w = struct.unpack_from("<II", data, 12)
    mips = struct.unpack_from("<I", data, 28)[0]
    pf_flags, fourcc, bits = struct.unpack_from("<I4sI", data, 80)
    masks = struct.unpack_from("<IIII", data, 92)
    info = {"w": w, "h": h, "mips": mips}
    body = data[128:]
    px = []
    if pf_flags & 4:  # FourCC
        fmt = fourcc.decode("latin-1")
        info["fmt"] = fmt
        bsz = 8 if fmt == "DXT1" else 16
        bw, bh = max(1, (w + 3) // 4), max(1, (h + 3) // 4)
        if fmt not in ("DXT1", "DXT3", "DXT5") or len(body) < bw * bh * bsz:
            return info, None
        px = [None] * (w * h)
        for by in range(bh):
            for bx in range(bw):
                blk = body[(by * bw + bx) * bsz:(by * bw + bx + 1) * bsz]
                if fmt == "DXT1":
                    cols = _color_block(blk, False)
                else:
                    cols = _color_block(blk[8:], True)
                    if fmt == "DXT3":
                        a64 = int.from_bytes(blk[:8], "little")
                        al = [((a64 >> (4 * i)) & 15) * 17 for i in range(16)]
                    else:
                        al = _dxt5_alpha(blk[:8])
                    cols = [c[:3] + (a,) for c, a in zip(cols, al)]
                for i in range(16):
                    x, y = bx * 4 + (i & 3), by * 4 + (i >> 2)
                    if x < w and y < h:
                        px[y * w + x] = cols[i]
    else:
        bpp = bits // 8
        has_alpha = bool(pf_flags & 1)
        info["fmt"] = f"RGB{bits}" + ("A" if has_alpha else "")
        if bpp not in (2, 3, 4) or len(body) < w * h * bpp:
            return info, None
        sh = [_mask_shift(m) for m in masks]
        for i in range(w * h):
            v = int.from_bytes(body[i * bpp:(i + 1) * bpp], "little")
            ch = []
            for k, (s, m) in enumerate(sh):
                if m == 0:
                    ch.append(255 if k == 3 else 0)
                else:
                    ch.append(((v >> s) & m) * 255 // m)
            if not has_alpha:
                ch[3] = 255
            px.append(tuple(ch))
    return info, px


def texture_stats(info, px):
    w, h = info["w"], info["h"]
    n = len(px)
    asum = sum(p[3] for p in px)
    wr = sum(p[0] * p[3] for p in px)
    wg = sum(p[1] * p[3] for p in px)
    wb = sum(p[2] * p[3] for p in px)
    s = {
        "alpha_mean": asum / n / 255,
        "alpha0": sum(1 for p in px if p[3] < 8) / n,
        "alpha1": sum(1 for p in px if p[3] > 247) / n,
        "rgb": (wr / asum, wg / asum, wb / asum) if asum else (0, 0, 0),
        "rgb_plain": tuple(sum(p[k] for p in px) / n for k in range(3)),
    }

    def line_alpha(coords):
        vals = [px[y * w + x][3] for x, y in coords]
        return sum(vals) / len(vals) / 255 if vals else 0

    border = [(x, 0) for x in range(w)] + [(x, h - 1) for x in range(w)] + \
             [(0, y) for y in range(h)] + [(w - 1, y) for y in range(h)]
    mid = [(x, h // 2) for x in range(w)] + [(x, h // 2 - 1) for x in range(w)] + \
          [(w // 2, y) for y in range(h)] + [(w // 2 - 1, y) for y in range(h)]
    s["border_alpha"] = line_alpha(border)
    s["mid_alpha"] = line_alpha(mid)
    return s


def write_png(path, w, h, px):
    rows = b"".join(b"\x00" + bytes(c for p in px[y * w:(y + 1) * w] for c in p) for y in range(h))

    def chunk(tag, body):
        return (struct.pack(">I", len(body)) + tag + body +
                struct.pack(">I", zlib.crc32(tag + body) & 0xFFFFFFFF))

    png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
           chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))
    with open(path, "wb") as fh:
        fh.write(png)


# ---------------------------------------------------------------------------- prototypes

def walk_nodes(node, path=""):
    p = f"{path}/{node['name']}"
    yield p, node
    for g in node["groups"]:
        for ch in g:
            yield from walk_nodes(ch, p)


def attrs(node):
    return {k: v for k, _, v in node["attrs"]}


def load_prototypes(corpus):
    protos = []
    skipped = 0
    for rel, full in corpus.files("prototypes", ".e4p"):
        with open(full, "rb") as fh:
            data = unwrap(fh.read())
        if data[:2] in (b"\xff\xfe", b"\xfe\xff") or data[:1] == b"<" and b"\x00" not in data[:8]:
            skipped += 1
            continue
        try:
            _, groups = e4p_tree.parse(data)
        except Exception:  # noqa: BLE001
            skipped += 1
            continue
        for g in groups:
            for n in g:
                protos.append((rel, n))
    return protos, skipped


# ---------------------------------------------------------------------------- maps

def fire_objects(data):
    """Finds FireObject actors (type 0x80) by their header and parses them."""
    found = []
    i = 0
    R = e4m_survey.Reader
    while True:
        i = data.find(b"\x80\x00\x00\x00", i + 1)
        if i < 0:
            break
        if i < 4 or struct.unpack_from("<I", data, i - 4)[0] not in (0x102, 0x103):
            continue
        r = R(data)
        r.p = i - 4
        try:
            r.u32()
            r.u32()
            aid = r.u32()
            name = r.lstr16()
            head = struct.unpack("<6fI5f", r.raw(48))
            mat = r.lstr8()
            x4 = r.raw(4)
            lists = []
            for _ in range(2):
                c = r.u32()
                if c > 256:
                    raise e4m_survey.ParseError("count")
                items = []
                for _ in range(c):
                    eff = r.lstr8()
                    items.append((eff, struct.unpack("<6f", r.raw(24))))
                lists.append(items)
        except Exception:  # noqa: BLE001
            continue
        if head[6] not in (0x103, 0x104, 0x105) or not mat.isprintable():
            continue
        found.append({"aid": aid, "name": name, "bbox": head[:6], "ver": head[6],
                      "center": head[7:10], "inner": head[10], "outer": head[11],
                      "mat": mat, "x4": x4, "small": lists[0], "large": lists[1]})
    return found


# ---------------------------------------------------------------------------- report

def fmt_range(vals):
    nums = [v for v in vals if v is not None]
    if not nums:
        return "-"
    lo, hi = min(nums), max(nums)
    return f"{lo:g}..{hi:g}" if lo != hi else f"{lo:g}"


def short_tex(t):
    return os.path.basename(t.replace("\\", "/")) if t else "-"


def section(title):
    print()
    print("=" * 78)
    print(title)
    print("=" * 78)


def main(argv):
    only = None
    dump = None
    png_dir = None
    dirs = []
    it = iter(argv)
    for a in it:
        if a == "--only":
            only = set(next(it).split(","))
        elif a == "--dump":
            dump = next(it).lower()
        elif a == "--png":
            png_dir = next(it)
        elif a.startswith("--"):
            print(__doc__)
            return 2
        else:
            dirs.append(a)
    if not dirs:
        print(__doc__)
        return 2

    corpora = []
    for a in dirs:
        name, _, d = a.partition("=") if "=" in a else (os.path.basename(a.rstrip("/")), "", a)
        if not os.path.isdir(d):
            print(f"not a directory: {d}", file=sys.stderr)
            return 2
        corpora.append(Corpus(name, d, corpora[0] if corpora else None))
    base = corpora[0]

    def want(s):
        return only is None or s in only

    emitters = {}
    for c in corpora:
        em, errs = load_emitters(c)
        emitters[c.name] = em
        for p, e in errs:
            print(f"PARSE ERROR {p}: {e}")

    if dump:
        for c in corpora:
            e = emitters[c.name].get(dump)
            if not e:
                continue
            print(f"--- {c.name}: {e['path']} ({e['encoding']}, {len(e['layers'])} layers)")
            for k, L in enumerate(e["layers"]):
                print(f"  layer {k}:")
                for tag, at in L["fields"].items():
                    print(f"    {tag}: " + " ".join(f"{a}={v}" for a, v in at.items()))
        return 0

    # ---- counts
    if want("counts"):
        section("Counts per corpus")
        base_names = set(emitters[base.name])
        for c in corpora:
            em = emitters[c.name]
            dds = c.files("emitters", ".dds")
            cats = collections.Counter(category(n) for n in em)
            fire = sum(1 for n in em if category(n) in FIRE_CATEGORIES)
            encs = collections.Counter(e["encoding"] for e in em.values())
            sub = collections.Counter(rel.split("/")[1] for rel, _ in c.files("emitters", ".xml")
                                      if rel.count("/") > 1)
            dsub = collections.Counter(rel.split("/")[1] for rel, _ in dds if rel.count("/") > 1)
            print(f"{c.name}: {len(em)} emitter XML in Emitters/, {len(dds)} DDS (with subfolders); "
                  f"encodings {dict(encs)}")
            if sub or dsub:
                print(f"  in subfolders (not counted above): XML {dict(sub)}, DDS {dict(dsub)}")
            print(f"  categories: {dict(sorted(cats.items()))}; fire-related (fire/smoke/explosion/"
                  f"sparks/haze): {fire}")
            if c is not base:
                same = [n for n in em if n in base_names]
                new = [n for n in em if n not in base_names]
                changed = []
                for n in same:
                    with open(em[n]["path"], "rb") as a, open(emitters[base.name][n]["path"], "rb") as b:
                        if a.read() != b.read():
                            changed.append(n)
                print(f"  same name as base: {len(same)} (content differs: {len(changed)}); new: {len(new)}")
                if changed:
                    print(f"    differing: {', '.join(sorted(changed))}")
                copies = [n for n in new if re.search(r" \(\d+\)$| - kopie$| - copy$", n)]
                new = [n for n in new if n not in copies]
                fire_new = sorted(n for n in new if category(n) in FIRE_CATEGORIES)
                print(f"  new: {len(new)} (+{len(copies)} copies named '<x> (2)' or '<x> - kopie'): "
                      f"{', '.join(sorted(new))}")
                print(f"  new fire-related ({len(fire_new)}): {', '.join(fire_new)}")
            lay = collections.Counter(len(e["layers"]) for e in em.values())
            print(f"  layers per effect: {dict(sorted(lay.items()))}")
            roots = collections.Counter((e["root"], tuple(sorted(e["root_attrs"].items()))) for e in em.values())
            print(f"  root elements: {dict(roots)}")
            extra = collections.Counter(t for e in em.values() for t in e["extra_root"])
            if extra:
                print(f"  non-layer root children: {dict(extra)}")

    all_layers = [(c.name, n, k, L) for c in corpora for n, e in emitters[c.name].items()
                  for k, L in enumerate(e["layers"])]

    # ---- fields
    if want("fields") or want("enums"):
        section("Elements and attributes (all corpora; numeric range, distinct count)")
        tag_count = collections.Counter()
        vals = collections.defaultdict(list)
        orders = collections.Counter()
        for cn, n, k, L in all_layers:
            orders[tuple(L["order"])] += 1
            for tag, at in L["fields"].items():
                tag_count[tag] += 1
                for a, v in at.items():
                    vals[(tag, a)].append(v)
        total = len(all_layers)
        print(f"layers: {total}; distinct element orders: {len(orders)}")
        for o, cnt in orders.most_common(4):
            print(f"  [{cnt}] {' '.join(o)}")
        for tag, cnt in sorted(tag_count.items(), key=lambda kv: -kv[1]):
            attrs_here = sorted(a for (t, a) in vals if t == tag)
            print(f"<{tag}> in {cnt}/{total} layers")
            for a in attrs_here:
                vs = vals[(tag, a)]
                nums = [fnum(v) for v in vs]
                d = collections.Counter(vs)
                if want("enums") and len(d) <= 12:
                    shown = ", ".join(f"{v}:{c}" for v, c in d.most_common())
                    print(f"    {a}: {len(d)} distinct: {shown}")
                else:
                    print(f"    {a}: range {fmt_range(nums)}, {len(d)} distinct")

    # ---- curves
    if want("curves"):
        section("Curves (colorRed/Green/Blue/Alpha, newsize, newspeed)")
        for tag in ("colorRed", "colorGreen", "colorBlue", "colorAlpha", "newsize", "newspeed"):
            ns = collections.Counter()
            scales = collections.Counter()
            on_grid = total_v = 0
            vmin, vmax = 9e9, -9e9
            first_last = collections.Counter()
            for _, _, _, L in all_layers:
                c = curve(L["fields"], tag)
                if not c:
                    continue
                ns[c["n"]] += 1
                scales[c["scale"]] += 1
                for v in c["v"]:
                    if v is None:
                        continue
                    total_v += 1
                    vmin, vmax = min(vmin, v), max(vmax, v)
                    if abs(v * 105 - round(v * 105)) < 2e-3 or abs(v * 255 - round(v * 255)) < 2e-3:
                        on_grid += 1
                if tag == "colorAlpha" and c["v"]:
                    first_last[(c["v"][0] == 0, c["v"][-1] == 0)] += 1
            print(f"{tag}: numValues {dict(sorted(ns.items()))}")
            print(f"    scale (top): {[(s, n) for s, n in scales.most_common(8)]}")
            print(f"    v range {vmin:g}..{vmax:g}; on k/105 or k/255 grid: {on_grid}/{total_v}")
            if first_last:
                print(f"    alpha (starts at 0, ends at 0): {dict(first_last)}")

    # ---- start/end colors
    if want("colors"):
        section("startcolor / endcolor combinations")
        combo = collections.Counter()
        for _, _, _, L in all_layers:
            s = L["fields"].get("startcolor", {})
            e = L["fields"].get("endcolor", {})
            combo[(tuple(s.get(k) for k in "rgba"), tuple(e.get(k) for k in "rgba"))] += 1
        for (s, e), cnt in combo.most_common(10):
            print(f"  [{cnt}] start {s} end {e}")
        print(f"  distinct combinations: {len(combo)}")
        print("Layers with and without colour curves, and whether startcolor/endcolor equal the")
        print("first/last curve point (r, g, b and a compared, rounded):")
        for c in corpora:
            kinds = collections.Counter()
            eq = collections.Counter()
            files_without = []
            for n, e in emitters[c.name].items():
                has = [("colorRed" in L["fields"]) for L in e["layers"]]
                kinds["layers with curves"] += sum(has)
                kinds["layers without"] += len(has) - sum(has)
                if not any(has):
                    files_without.append(n)
                for L in e["layers"]:
                    f = L["fields"]
                    if "colorRed" not in f:
                        continue
                    first, last = [], []
                    for tag in ("colorRed", "colorGreen", "colorBlue", "colorAlpha"):
                        cv = curve(f, tag)
                        first.append(round(cv["v"][0] * cv["scale"]))
                        last.append(round(cv["v"][-1] * cv["scale"]))
                    sc = [int(fnum(f["startcolor"].get(k)) or 0) for k in "rgba"]
                    ec = [int(fnum(f["endcolor"].get(k)) or 0) for k in "rgba"]
                    eq[(sc == first, ec == last)] += 1
            print(f"  {c.name}: {dict(kinds)}; files with no curves: {len(files_without)}; "
                  f"(start==first, end==last): {dict(eq)}")
            if c is base:
                print(f"    {', '.join(sorted(files_without))}")

    # ---- textures
    tex_cache = {}

    def tex_info(corpus, tname):
        res = corpus.resolve(tname)
        if res is None:
            return None, None
        key = res[1]
        if key not in tex_cache:
            with open(key, "rb") as fh:
                info, px = read_dds(fh.read())
            st = texture_stats(info, px) if px else None
            tex_cache[key] = (res[0].name, info, st, px,
                              os.path.relpath(key, res[0].root).replace(os.sep, "/"))
        return res, tex_cache[key]

    if want("textures") or png_dir:
        section("Texture references (TexName) and the textures")
        for c in corpora:
            refs = collections.Counter()
            users = collections.defaultdict(set)
            for n, e in emitters[c.name].items():
                for L in e["layers"]:
                    t = L["fields"].get("TexName", {}).get("TexName", "")
                    refs[t] += 1
                    users[t].add(n)
            prefixes = collections.Counter(t.split(":", 1)[0] + ":" if ":" in t else "<none>" for t in refs)
            missing = [t for t in refs if t and c.resolve(t) is None]
            exact = sum(1 for t in refs if t and c.resolve(t) and
                        os.path.basename(c.resolve(t)[1]) == os.path.basename(t))
            print(f"{c.name}: {len(refs)} distinct TexName in {sum(refs.values())} layers; prefixes "
                  f"{dict(prefixes)}; resolved {len(refs) - len(missing)}; exact-case filename {exact}")
            for t in sorted(missing):
                print(f"    MISSING {t!r} used by {', '.join(sorted(users[t]))}")
            from_base = sum(1 for t in refs if t and c.resolve(t) and c.resolve(t)[0] is not c)
            if c is not base:
                print(f"    resolved from base game: {from_base}")
        print()
        print("Textures used by fire-related emitters (top mip; alpha-weighted mean RGB):")
        print(f"  {'texture':28} {'from':8} {'fmt':6} {'size':9} {'mips':>4} {'a_mean':>6} "
              f"{'a=0':>5} {'a=1':>5} {'border':>6} {'mid':>5}  rgb   users")
        rows = {}
        for c in corpora:
            for n, e in emitters[c.name].items():
                if category(n) not in FIRE_CATEGORIES:
                    continue
                for L in e["layers"]:
                    t = L["fields"].get("TexName", {}).get("TexName", "")
                    if not t:
                        continue
                    res, ti = tex_info(c, t)
                    if res is None:
                        continue
                    key = res[1]
                    rows.setdefault(key, [ti, set()])[1].add(n)
        for key, (ti, us) in sorted(rows.items(), key=lambda kv: (kv[1][0][4].lower(), kv[1][0][0])):
            cname, info, st, px, rel = ti
            rel = rel[len("emitters/"):] if rel.lower().startswith("emitters/") else rel
            size = f"{info.get('w')}x{info.get('h')}"
            if st:
                rgb = "%3d,%3d,%3d" % tuple(round(v) for v in st["rgb"])
                print(f"  {rel:28} {cname[:8]:8} {info.get('fmt', '?'):6} {size:9} "
                      f"{info.get('mips'):>4} {st['alpha_mean']:6.2f} {st['alpha0']:5.2f} {st['alpha1']:5.2f} "
                      f"{st['border_alpha']:6.2f} {st['mid_alpha']:5.2f}  {rgb}  {len(us)}")
            else:
                print(f"  {rel:28} {cname[:8]:8} {info.get('fmt', '?'):6} {size:9} (not decoded)")
            if png_dir and px:
                os.makedirs(png_dir, exist_ok=True)
                write_png(os.path.join(png_dir, f"{cname}_{os.path.splitext(os.path.basename(key))[0]}.png"),
                          info["w"], info["h"], px)
        fmts = collections.Counter()
        for c in corpora:
            for rel, full in c.files("emitters", ".dds"):
                with open(full, "rb") as fh:
                    head = unwrap(fh.read())
                if len(head) < 128 or head[:4] != b"DDS ":
                    fmts[(c.name, "not-DDS", "-")] += 1
                    continue
                pf_flags, fourcc, bits = struct.unpack_from("<I4sI", head, 80)
                h, w = struct.unpack_from("<II", head, 12)
                f = fourcc.decode("latin-1") if pf_flags & 4 else f"RGB{bits}"
                fmts[(c.name, f, f"{w}x{h}")] += 1
        print()
        print("All DDS in Emitters/ by corpus, format and size:")
        for (cn, f, sz), cnt in sorted(fmts.items()):
            print(f"  {cn:10} {f:7} {sz:10} {cnt}")

    # ---- fire-related emitters
    if want("fire"):
        section("Fire-related emitters: one line per layer")
        print("  cols: tex blend type shape align detail haze | birthrate max life delay fullinit "
              "gravZ sizeScale(newsize) | mean RGB of curves, alpha peak")
        for c in corpora:
            em = emitters[c.name]
            for n in sorted(em):
                cat = category(n)
                if cat not in FIRE_CATEGORIES and cat != "extinguish":
                    continue
                if c is not base and n in emitters[base.name]:
                    with open(em[n]["path"], "rb") as a, open(emitters[base.name][n]["path"], "rb") as b:
                        if a.read() == b.read():
                            continue
                e = em[n]
                print(f"{c.name}/{e['file']} [{cat}] {len(e['layers'])} layers")
                for L in e["layers"]:
                    s = layer_summary(L)
                    rgb = ",".join("-" if v is None else f"{v:.0f}" for v in s["rgb"])
                    ap = "-" if s["alpha_peak"] is None else f"{s['alpha_peak']:.0f}"
                    print(f"    {short_tex(s['tex']):26} b{s['blend']} t{s['type']} s{s['shape']} "
                          f"a{s['align']} d{s['detail']} h{s['haze']} en{s['enabled']} c{s['coll']} | "
                          f"br {s['br']:g} max {s['max']:g} life {s['life']:g} delay {s['delay']:g} "
                          f"{'FI' if s['fullinit'] else '--'} gz {s['gz']:g} size {s['size_scale']} | "
                          f"rgb {rgb} a {ap}")

        section("Blend mode versus texture family and colour (all layers)")
        by = collections.Counter()
        dark = collections.Counter()
        for cn, n, k, L in all_layers:
            s = layer_summary(L)
            fam = re.sub(r"[_\d]+.*$", "", short_tex(s["tex"]).lower()) or "-"
            by[(fam, s["blend"])] += 1
            if None not in s["rgb"]:
                lum = sum(s["rgb"]) / 3
                dark[(s["blend"], "dark<100" if lum < 100 else "mid" if lum < 180 else "light>=180")] += 1
        fams = sorted({f for f, _ in by})
        for f in fams:
            print(f"  {f:18} " + "  ".join(f"blend {b}: {by[(f, b)]}" for b in ("0", "1", "2", "3") if by[(f, b)]))
        print(f"  mean curve colour by blend: {dict(sorted(dark.items()))}")

        section("Haze layers")
        for cn, n, k, L in all_layers:
            s = layer_summary(L)
            if s["haze"] not in (None, "0"):
                print(f"  {cn}/{n} layer {k}: tex {short_tex(s['tex'])} blend {s['blend']} max {s['max']:g} "
                      f"size {s['size_scale']} alpha peak {s['alpha_peak']}")

        section("Field values per category (all corpora)")
        percat = collections.defaultdict(lambda: collections.defaultdict(collections.Counter))
        for cn, n, k, L in all_layers:
            s = layer_summary(L)
            cat = category(n)
            for fld in ("blend", "type", "shape", "align", "detail", "coll", "haze", "enabled"):
                percat[cat][fld][s[fld]] += 1
            percat[cat]["fullinit"][s["fullinit"]] += 1
            percat[cat]["delay>0"][bool(s["delay"])] += 1
        for cat in sorted(percat):
            print(f"  {cat}: " + "; ".join(f"{fld} {dict(c)}" for fld, c in percat[cat].items()))

    # ---- a/b/c pairs
    if want("pairs"):
        section("a/b/c variant families")
        rx = re.compile(r"^(.*\d)([abc])$")
        agg = collections.Counter()
        for c in corpora:
            em = emitters[c.name]
            fams = collections.defaultdict(dict)
            for n in em:
                m = rx.match(n)
                if m:
                    fams[m.group(1)][m.group(2)] = em[n]
            for fam in sorted(fams):
                vs = fams[fam]
                if len(vs) < 2:
                    continue
                if c is not base and fam + "a" in emitters[base.name] and all(
                        open(vs[v]["path"], "rb").read() == open(emitters[base.name][fam + v]["path"], "rb").read()
                        for v in vs if fam + v in emitters[base.name]):
                    continue
                print(f"{c.name}/{fam}:")
                for v in sorted(vs):
                    ls = [layer_summary(L) for L in vs[v]["layers"]]
                    delays = [s["delay"] for s in ls]
                    fi = sum(s["fullinit"] for s in ls)
                    agg[(v, "layers")] += len(ls)
                    agg[(v, "files")] += 1
                    agg[(v, "layers_with_delay")] += sum(1 for d in delays if d)
                    agg[(v, "layers_fullinit")] += fi
                    agg[(v, "maxparticles")] += sum(s["max"] or 0 for s in ls)
                    texs = ",".join(short_tex(s["tex"]) for s in ls)
                    print(f"    {v}: {len(ls)} layers, delays {[f'{d:g}' for d in delays]}, fullinit {fi}, "
                          f"max {sum(s['max'] or 0 for s in ls):g}, br {sum(s['br'] or 0 for s in ls):g}, "
                          f"size scales {[s['size_scale'] for s in ls]}, tex {texs}")
        print("Totals per variant letter:")
        for v in "abc":
            if agg[(v, "files")]:
                print(f"  {v}: files {agg[(v, 'files')]}, layers {agg[(v, 'layers')]}, "
                      f"with delay>0 {agg[(v, 'layers_with_delay')]}, fullinit {agg[(v, 'layers_fullinit')]}, "
                      f"mean maxparticles/file {agg[(v, 'maxparticles')] / agg[(v, 'files')]:.1f}")

    # ---- prototypes
    if want("prototypes") or want("materials"):
        protos = {}
        for c in corpora:
            protos[c.name] = load_prototypes(c)

    materials = {}
    for c in corpora:
        res = c.resolve("Specs/materials.xml")
        names = {}
        if res and res[0] is c:
            try:
                with open(res[1], "rb") as fh:
                    root, _ = parse_xml(fh.read())
                for m in root.iter("material"):
                    names[m.get("name", "").lower()] = dict(m.attrib)
            except Exception as exc:  # noqa: BLE001
                print(f"materials.xml of {c.name}: {exc}")
        materials[c.name] = names

    def material_known(c, name):
        while c is not None:
            if name.lower() in materials[c.name]:
                return True
            c = c.parent
        return False

    if want("prototypes"):
        section("Prototypes: particle prototypes, FireChild nodes, burn-related attributes")
        for c in corpora:
            plist, skipped = protos[c.name]
            parts = [(rel, attrs(n)) for rel, n in plist if attrs(n).get("isparticle") == 1]
            unresolved = [(rel, a.get("ModelName")) for rel, a in parts
                          if emitter_lookup(c, emitters, a.get("ModelName", ""))[1] is None]
            name_eq = sum(1 for rel, a in parts
                          if os.path.splitext(os.path.basename(rel))[0].lower() == a.get("ModelName", "").lower())
            folders = collections.Counter(os.path.dirname(rel) for rel, _ in parts)
            print(f"{c.name}: {len(plist)} binary prototypes ({skipped} XML/other skipped); "
                  f"isparticle=1: {len(parts)} (file name == ModelName: {name_eq}); "
                  f"ModelName not an emitter: {len(unresolved)}")
            print(f"    particle prototype folders: {dict(folders.most_common(6))}")
            for rel, mn in unresolved[:12]:
                print(f"    unresolved ModelName {mn!r} in {rel}")
            ext = collections.Counter(os.path.splitext(a.get("ModelName", ""))[1].lower() or "<none>"
                                      for _, a in parts)
            print(f"    ModelName extensions: {dict(ext)}")
            # Other attributes of particle prototypes that vary
            var = collections.defaultdict(collections.Counter)
            for _, a in parts:
                for k, v in a.items():
                    if k not in ("Name", "ModelName"):
                        var[k][v] += 1
            print("    varying particle-prototype attributes: " +
                  "; ".join(f"{k} {dict(cnt.most_common(4))}" for k, cnt in var.items() if len(cnt) > 1))

            fc_attr = collections.Counter()
            fc_children = collections.Counter()
            sub_attr = collections.defaultdict(collections.Counter)
            vals = collections.defaultdict(collections.Counter)
            effects = collections.defaultdict(collections.Counter)
            eff_missing = collections.Counter()
            mat_missing = collections.Counter()
            n_fc = protos_with_fc = 0
            per_fc = collections.Counter()
            rot_nonzero = collections.Counter()
            fire_attr_keys = collections.Counter()
            burned_models = collections.Counter()
            child_burn = collections.Counter()
            particle_children = collections.Counter()
            for rel, root in plist:
                has = False
                ra = attrs(root)
                for k in ("HalfBurnedModelName", "FullBurnedModelName"):
                    if ra.get(k):
                        burned_models[k] += 1
                for path, node in walk_nodes(root):
                    na = attrs(node)
                    for k in na:
                        if re.search(r"burn|fire|smoke|explo|smut|flame", k, re.I):
                            fire_attr_keys[(path.rsplit("/", 1)[-1], k)] += 1
                    if node["name"] == "Child" and "BurnStatus" in na:
                        fn = str(na.get("Filename", ""))
                        isp = "/particles/" in fn.lower()
                        child_burn[(isp, na["BurnStatus"])] += 1
                        if isp:
                            particle_children[os.path.splitext(os.path.basename(fn))[0].lower()] += 1
                    if node["name"] != "FireChild":
                        continue
                    has = True
                    n_fc += 1
                    for k, v in na.items():
                        fc_attr[k] += 1
                        if k in ("Name", "Inhouse", "Unlink", "Material"):
                            vals[k][v] += 1
                    if na.get("Material") and not material_known(c, na["Material"]):
                        mat_missing[na["Material"]] += 1
                    kids = collections.Counter()
                    for g in node["groups"]:
                        for ch in g:
                            kids[ch["name"]] += 1
                            fc_children[ch["name"]] += 1
                            ca = attrs(ch)
                            for k in ca:
                                sub_attr[ch["name"]][k] += 1
                            if "Effect" in ca:
                                effects[ch["name"]][ca["Effect"].lower()] += 1
                                if emitter_lookup(c, emitters, ca["Effect"])[1] is None:
                                    eff_missing[ca["Effect"]] += 1
                                for k in ("RotX", "RotY", "RotZ"):
                                    if ca.get(k):
                                        rot_nonzero[k] += 1
                    per_fc[(kids.get("SmallFire", 0), kids.get("LargeFire", 0))] += 1
                protos_with_fc += has
            print(f"    FireChild: {n_fc} in {protos_with_fc} prototypes")
            print(f"      attributes: {dict(fc_attr)}")
            for k, cnt in vals.items():
                print(f"      {k}: {len(cnt)} distinct, top {cnt.most_common(8)}")
            print(f"      child nodes: {dict(fc_children)}")
            for ch, cnt in sub_attr.items():
                print(f"        <{ch}> attributes: {dict(cnt)}")
            print(f"      (SmallFire, LargeFire) per FireChild, top: {per_fc.most_common(8)}")
            print(f"      non-zero RotX/RotY/RotZ: {dict(rot_nonzero)}")
            for ch, cnt in effects.items():
                print(f"      <{ch}> effects ({sum(cnt.values())}, {len(cnt)} distinct): {cnt.most_common(40)}")
            print(f"      Effect not an emitter: {dict(eff_missing)}")
            print(f"      Material not in materials.xml: {dict(mat_missing.most_common(10))} "
                  f"({sum(mat_missing.values())} uses)")
            print(f"    HalfBurned/FullBurned model set: {dict(burned_models)}")
            print(f"    Child BurnStatus (is particle child, value): {dict(sorted(child_burn.items()))}")
            print(f"    particle children by name (top): {particle_children.most_common(25)}")
            print(f"    fire-related attribute keys (node, key): {dict(fire_attr_keys.most_common(30))}")

    # ---- maps
    if want("maps"):
        section(".e4m FireObjects")
        for c in corpora:
            total = 0
            effects = collections.defaultdict(collections.Counter)
            sec = collections.Counter()
            for rel, full in c.files("maps", ".e4m"):
                with open(full, "rb") as fh:
                    data = unwrap(fh.read())
                try:
                    expected = e4m_survey.parse_e4m(data)["actor_counts"].get(0x80, 0)
                except Exception as exc:  # noqa: BLE001
                    print(f"  {rel}: map parse failed ({exc})")
                    expected = None
                fos = fire_objects(data)
                if expected is not None and len(fos) != expected:
                    print(f"  {rel}: found {len(fos)} FireObjects, map parser counts {expected}")
                if not fos:
                    continue
                total += len(fos)
                print(f"  {c.name}/{rel}: {len(fos)}")
                for fo in fos:
                    bb = fo["bbox"]
                    half = tuple(round((bb[i + 3] - bb[i]) / 2, 1) for i in range(3))
                    centred = all(abs((bb[i] + bb[i + 3]) / 2 - fo["center"][i]) < 0.1 for i in range(3))
                    sec["bbox = centre +- inner radius"] += centred and all(
                        abs(h - fo["inner"]) < 0.1 for h in half)
                    print(f"    {fo['name']!r} mat {fo['mat']!r} known={material_known(c, fo['mat'])} "
                          f"ver {fo['ver']:#x} centre {tuple(round(v) for v in fo['center'])} half {half} "
                          f"inner {fo['inner']:.1f} outer {fo['outer']:.1f} x4 {fo['x4'].hex()}")
                    for lname in ("small", "large"):
                        for eff, six in fo[lname]:
                            effects[lname][eff.lower()] += 1
                            if any(six[3:]):
                                sec["rot non-zero"] += 1
                            ok = emitter_lookup(c, emitters, eff)[1] is not None
                            print(f"      {lname:5} {eff:22} pos {tuple(round(v, 1) for v in six[:3])} "
                                  f"rot {tuple(round(v, 1) for v in six[3:])}{'' if ok else '  (no emitter)'}")
            print(f"  {c.name}: {total} FireObjects; effects {dict((k, dict(v)) for k, v in effects.items())}; "
                  f"{dict(sec)}")

    # ---- materials
    if want("materials"):
        section("Specs/materials.xml")
        for c in corpora:
            m = materials[c.name]
            if not m:
                print(f"{c.name}: no own materials.xml")
                continue
            expl = sorted(v.get("name") for v in m.values() if v.get("explode") == "1")
            keys = collections.Counter(k for v in m.values() for k in v)
            print(f"{c.name}: {len(m)} materials; attributes {dict(keys)}")
            print(f"    explode=1 ({len(expl)}): {', '.join(expl)}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
