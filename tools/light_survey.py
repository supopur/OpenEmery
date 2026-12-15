#!/usr/bin/env python3
"""Survey the lights and reflective materials of Emergency 4 data and report them as Markdown.

Reads the <lights> blocks of prototypes (.e4p), what the maps (.e4m) place of them, and the
textures behind the prototypes' AlphaReflection flag.

Usage:
    python3 -I tools/light_survey.py [--out report.md] NAME=DIR [NAME=DIR ...]

DIR is a `Data` folder (base game) or a mod folder (each has `Prototypes/`, `Models/`, `Maps/`,
`Textures/`).
The first corpus is the base game: mods resolve missing child prototypes and textures
against it. Nothing is written into the corpora; the report goes to stdout or `--out`.

See docs/legacy/vehicle-lights.md for what the fields mean.
"""
import argparse
import collections
import math
import os
import posixpath
import struct
import sys
import zlib
import xml.etree.ElementTree as ElementTree

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import e4m_survey  # noqa: E402
import e4p_tree  # noqa: E402  (our own tools folder; -I drops it from sys.path)
import v3o_survey  # noqa: E402

# Names from the community Blender add-on's export enum (docs/legacy/vehicle-lights.md).
LIGHT_TYPES = {
    0: "standard", 1: "brake", 2: "blue", 3: "head", 4: "special",
    5: "traffic green", 6: "traffic yellow", 7: "traffic red",
    8: "blinker left", 9: "blinker right",
}
FIELDS = [
    "id", "radiate", "corona", "billboard", "offset", "flashfreq", "flashoffs", "coronasize",
    "color", "lightmap", "coronatex", "capintensity", "ilimit", "lighttype", "lightvis",
    "burnstatus", "brightlight", "darklight",
]
INT_FIELDS = {"id", "radiate", "corona", "billboard", "capintensity", "lighttype", "lightvis",
              "burnstatus", "brightlight", "darklight"}
FLOAT_FIELDS = {"flashfreq", "flashoffs", "coronasize", "ilimit"}
# Below this flashfreq the editor's "0.00" shows: the light does not visibly flash.
FLASHING = 0.001
BEACON_RADIUS = 14.0  # model units; fake rotating beacons sit within a lamp head


def parse_color(value):
    """Binary files store a signed int, the XML form 8 hex digits (ARGB)."""
    if isinstance(value, str):
        text = value.strip()
        try:
            return int(text, 16) & 0xFFFFFFFF if len(text) == 8 else int(text) & 0xFFFFFFFF
        except ValueError:
            return 0
    return value & 0xFFFFFFFF


def to_float(value, default=0.0):
    try:
        out = float(value)
    except (TypeError, ValueError):
        return default
    return out if math.isfinite(out) else default


class Node:
    """Common shape of the binary and XML forms: name, attributes, children."""

    def __init__(self, name, attrs, children):
        self.name = name
        self.attrs = attrs
        self.children = children

    def child(self, name):
        return next((c for c in self.children if c.name == name), None)

    def walk(self):
        yield self
        for c in self.children:
            yield from c.walk()


def from_binary(node):
    attrs = {key: value for key, _, value in node["attrs"]}
    return Node(node["name"], attrs, [from_binary(c) for g in node["groups"] for c in g])


def from_xml(element):
    return Node(element.tag, dict(element.attrib), [from_xml(c) for c in element])


def load_prototype(path):
    with open(path, "rb") as f:
        data = f.read()
    # Binary files have a zero byte near the start, text XML never does (docs/formats/e4p.md).
    if data[:2] == b"\xff\xfe" or b"\0" not in data[:8]:
        return from_xml(ElementTree.fromstring(data))
    _, groups = e4p_tree.parse(data)
    top = [from_binary(n) for g in groups for n in g]
    return next((n for n in top if n.name == "Prototype"), top[0] if top else Node("", {}, []))


def points_of(node):
    return [(to_float(p.attrs.get("x")), to_float(p.attrs.get("y")), to_float(p.attrs.get("z")))
            for p in node.children if p.name == "point"]


def light_of(node):
    light = {}
    for key in FIELDS:
        value = node.attrs.get(key)
        if value is None:
            light[key] = None
        elif key in INT_FIELDS:
            light[key] = int(to_float(value))
        elif key in FLOAT_FIELDS:
            light[key] = to_float(value)
        elif key == "color":
            light[key] = parse_color(value)
        else:
            light[key] = str(value)
    parts = [to_float(p) for p in (light["offset"] or "0,0,0").split(",")]
    light["pos"] = tuple((parts + [0.0, 0.0, 0.0])[:3])
    points = node.child("points")
    light["quad"] = points_of(points) if points else []
    polydata = node.child("polydata")
    light["polygons"] = []
    light["polygon_flag"] = None
    if polydata:
        light["polygon_flag"] = int(to_float(polydata.attrs.get("polygon")))
        for lit in polydata.children:
            if lit.name != "litpolygon":
                continue
            light["polygons"].append({
                "color": parse_color(lit.attrs.get("litpolycolor", -1)),
                "textured": int(to_float(lit.attrs.get("textured"))),
                "texture": str(lit.attrs.get("texture", "")),
                "points": points_of(lit),
            })
    return light


def rotation_of(text):
    values = [to_float(v) for v in str(text or "").split()]
    return values if len(values) == 9 else [1, 0, 0, 0, 1, 0, 0, 0, 1]


def index_files(root):
    """Lower-case relative path -> real path (the engine ignores case)."""
    index = {}
    for dirpath, _, files in os.walk(root):
        for name in files:
            full = os.path.join(dirpath, name)
            index[os.path.relpath(full, root).replace(os.sep, "/").lower()] = full
    return index


def virtual_path(reference):
    text = reference.replace("\\", "/")
    if ":" in text:
        text = text.split(":", 1)[1]
    return text.lstrip("./").lower()


class Corpus:
    def __init__(self, name, root, fallback=None):
        self.name = name
        self.root = root
        self.fallback = fallback
        self.files = index_files(root)
        self.prototypes = {}
        self.failures = []
        for rel, full in sorted(self.files.items()):
            if rel.startswith("prototypes/") and rel.endswith(".e4p"):
                try:
                    root_node = load_prototype(full)
                except (e4p_tree.ParseError, UnicodeDecodeError, ElementTree.ParseError,
                        OSError, IndexError) as error:
                    self.failures.append((rel, str(error)))
                    continue
                self.prototypes[rel] = self.read_prototype(rel, root_node)

    def read_prototype(self, rel, node):
        lights_node = node.child("lights")
        lights = [light_of(c) for c in lights_node.children if c.name == "light"] if lights_node else []
        children = []
        for sub in node.walk():
            filename = sub.attrs.get("Filename")
            if sub.name == "Child" and isinstance(filename, str) and filename.lower().endswith(".e4p"):
                pos = tuple(to_float(sub.attrs.get(k)) for k in ("PosX", "PosY", "PosZ"))
                children.append((virtual_path(filename), pos, rotation_of(sub.attrs.get("Rotation"))))
        return {"rel": rel, "lights": lights, "children": children,
                "model": str(node.attrs.get("ModelName") or ""),
                "reflection": int(to_float(node.attrs.get("Reflection"))),
                "alpha_reflection": int(to_float(node.attrs.get("AlphaReflection"))),
                "path": os.path.relpath(self.files[rel], self.root).replace(os.sep, "/")}

    def find(self, rel):
        if rel in self.prototypes:
            return self.prototypes[rel]
        return self.fallback.find(rel) if self.fallback else None

    def find_file(self, rel):
        if rel in self.files:
            return self.files[rel], self.name
        return self.fallback.find_file(rel) if self.fallback else (None, None)

    def assembled_lights(self, prototype, depth=0, seen=()):
        """Lights of a prototype and its attached children, corona positions in the root's space."""
        out = list(prototype["lights"])
        if depth >= 4:
            return out
        for rel, pos, r in prototype["children"]:
            child = self.find(rel)
            if not child or rel in seen:
                continue
            for light in self.assembled_lights(child, depth + 1, seen + (rel,)):
                x, y, z = light["pos"]
                moved = dict(light)
                moved["pos"] = (r[0] * x + r[1] * y + r[2] * z + pos[0],
                                r[3] * x + r[4] * y + r[5] * z + pos[1],
                                r[6] * x + r[7] * y + r[8] * z + pos[2])
                out.append(moved)
        return out

    def vehicles(self):
        attached = {rel for p in self.prototypes.values() for rel, _, _ in p["children"]}
        for rel, p in self.prototypes.items():
            if rel.startswith("prototypes/vehicles/") and rel not in attached:
                yield p, self.assembled_lights(p)


# ---------------------------------------------------------------------------- report helpers

def table(out, header, rows):
    out.append("| " + " | ".join(header) + " |")
    out.append("|" + "---|" * len(header))
    for row in rows:
        out.append("| " + " | ".join(str(c) for c in row) + " |")
    out.append("")


def number(value):
    if isinstance(value, float):
        if value != 0 and abs(value) < 0.001:
            return f"{value:.0e}"
        return f"{value:.3f}".rstrip("0").rstrip(".")
    return str(value)


def top(counter, count=8):
    items = counter.most_common(count)
    text = ", ".join(f"{number(v)} ×{n}" for v, n in items)
    rest = len(counter) - len(items)
    return text + (f", … (+{rest} values)" if rest > 0 else "")


def percentile(values, share):
    if not values:
        return 0
    ordered = sorted(values)
    return ordered[min(len(ordered) - 1, int(math.ceil(share * len(ordered))) - 1)]


def spread(values):
    if not values:
        return ["0", "–", "–", "–", "–", "–"]
    return [str(len(values))] + [number(percentile(values, s)) for s in (0.5, 0.75, 0.9, 0.99, 1.0)]


def is_flashing(light):
    return (light["flashfreq"] or 0.0) >= FLASHING


def type_name(value):
    return LIGHT_TYPES.get(value, f"type {value}")


def tga_info(path):
    """(width, height, bits per pixel) from a TGA header."""
    with open(path, "rb") as f:
        header = f.read(18)
    if len(header) < 18:
        return None
    width, height = struct.unpack_from("<HH", header, 12)
    return (width, height, header[16])


# ---------------------------------------------------------------------------- report sections

def report_overview(out, corpus):
    lights = [(p, light) for p in corpus.prototypes.values() for light in p["lights"]]
    with_lights = [p for p in corpus.prototypes.values() if p["lights"]]
    folders = collections.Counter(p["rel"].split("/")[1] for p in with_lights)
    out.append(f"- Prototypes read: {len(corpus.prototypes)}, failed to parse: {len(corpus.failures)}")
    out.append(f"- Prototypes with lights: {len(with_lights)} ({top(folders)})")
    out.append(f"- Lights in all prototype files: {len(lights)}")
    for rel, why in corpus.failures[:5]:
        out.append(f"  - failed: `{rel}`: {why[:100]}")
    out.append("")


def report_vehicles(out, corpus, vehicles):
    lit = [(p, ls) for p, ls in vehicles if ls]
    out.append(f"### Lights per vehicle\n\nVehicle prototypes (files under `Prototypes/Vehicles` that no "
               f"other prototype attaches), attached children included: {len(vehicles)}, "
               f"with lights: {len(lit)}.\n")
    rows = []
    kinds = [
        ("all lights", lambda x: True),
        ("coronas (`corona=1`)", lambda x: x["corona"] == 1),
        ("blue-light type", lambda x: x["lighttype"] == 2),
        ("blue-light coronas", lambda x: x["lighttype"] == 2 and x["corona"] == 1),
        ("flashing coronas", lambda x: x["corona"] == 1 and is_flashing(x)),
        ("with lit polygons", lambda x: bool(x["polygons"])),
        ("lit polygons", None),
        ("with radiation (`radiate=1`)", lambda x: x["radiate"] == 1),
        ("blue with radiation", lambda x: x["radiate"] == 1 and x["lighttype"] == 2),
    ]
    for label, keep in kinds:
        if keep is None:
            counts = [sum(len(x["polygons"]) for x in ls) for _, ls in lit]
        else:
            counts = [sum(1 for x in ls if keep(x)) for _, ls in lit]
        rows.append([label] + spread([c for c in counts if c > 0]))
    out.append("Counts are over the vehicles that have at least one of the row's lights.\n")
    table(out, ["Per vehicle", "vehicles", "median", "p75", "p90", "p99", "max"], rows)


def report_fields(out, lights):
    out.append("### Fields\n")
    rows = []
    for key in FIELDS:
        present = [x[key] for x in lights if x[key] is not None]
        counter = collections.Counter()
        for value in present:
            if key == "color":
                counter[f"#{value:08x}"] += 1
            else:
                counter[round(value, 4) if isinstance(value, float) and abs(value) >= 0.001
                        else value] += 1
        if key == "offset":
            xs = [x["pos"] for x in lights]
            extent = [f"x {number(min(p[0] for p in xs))}…{number(max(p[0] for p in xs))}",
                      f"y {number(min(p[1] for p in xs))}…{number(max(p[1] for p in xs))}",
                      f"z {number(min(p[2] for p in xs))}…{number(max(p[2] for p in xs))}"]
            rows.append([f"`{key}`", len(present), len(counter), "; ".join(extent), top(counter, 3)])
            continue
        numeric = [v for v in present if isinstance(v, (int, float)) and key != "color"]
        bounds = f"{number(min(numeric))} … {number(max(numeric))}" if numeric else "–"
        rows.append([f"`{key}`", len(present), len(counter), bounds, top(counter, 8)])
    table(out, ["Field", "present", "distinct", "range", "most common"], rows)


def report_types(out, lights):
    out.append("### Light types (`lighttype`)\n")
    by_type = collections.defaultdict(list)
    for x in lights:
        by_type[x["lighttype"]].append(x)
    rows = []
    for key in sorted(by_type, key=lambda v: -1 if v is None else v):
        group = by_type[key]
        flashing = [x for x in group if is_flashing(x)]
        rows.append([
            f"{key} {type_name(key)}", len(group),
            sum(1 for x in group if x["corona"] == 1),
            sum(1 for x in group if x["polygons"]),
            sum(1 for x in group if x["radiate"] == 1),
            len(flashing),
            top(collections.Counter((x["coronatex"] or "").lower() for x in group if x["corona"] == 1), 3),
        ])
    table(out, ["lighttype", "lights", "corona", "lit polygon", "radiate", "flashing",
                "corona textures"], rows)


def report_flash(out, lights, vehicles):
    out.append("### Flash fields\n")
    steady = [x for x in lights if not is_flashing(x)]
    flashing = [x for x in lights if is_flashing(x)]
    tiny = [x for x in steady if (x["flashfreq"] or 0) > 0]
    out.append(f"- Lights: {len(lights)}; flashing (`flashfreq` ≥ {FLASHING}): {len(flashing)}; "
               f"`flashfreq` = 0: {len(steady) - len(tiny)}; tiny non-zero `flashfreq`: {len(tiny)}.")
    out.append(f"- `flashfreq` of flashing lights: "
               f"{top(collections.Counter(round(x['flashfreq'], 3) for x in flashing), 14)}")
    out.append(f"- `flashfreq` tiny values: {top(collections.Counter(x['flashfreq'] for x in tiny), 4)}")
    out.append(f"- `flashoffs` of flashing lights: "
               f"{top(collections.Counter(round(x['flashoffs'], 3) for x in flashing), 20)}")
    out.append(f"- Flashing lights with `flashoffs` ≥ 1: {sum(1 for x in flashing if x['flashoffs'] >= 1)}, "
               f"≥ 2: {sum(1 for x in flashing if x['flashoffs'] >= 2)}, "
               f"< 0: {sum(1 for x in flashing if x['flashoffs'] < 0)}")
    out.append("")
    rows = []
    for label, group in (("flashing", flashing), ("steady", steady)):
        for cap in (0, 1):
            part = [x for x in group if x["capintensity"] == cap]
            rows.append([label, cap, len(part),
                         top(collections.Counter(round(x["ilimit"], 3) for x in part), 10)])
    table(out, ["lights", "`capintensity`", "count", "`ilimit` values"], rows)

    combos = collections.Counter(
        (x["lighttype"], round(x["flashfreq"], 2), x["capintensity"], round(x["ilimit"], 2))
        for x in flashing)
    out.append("Most common settings of flashing lights:\n")
    table(out, ["lighttype", "`flashfreq`", "`capintensity`", "`ilimit`", "lights"],
          [[type_name(t), number(f), c, number(i), n] for (t, f, c, i), n in combos.most_common(14)])

    patterns = collections.Counter()
    for _, ls in vehicles:
        groups = collections.defaultdict(set)
        for x in ls:
            if x["lighttype"] == 2 and is_flashing(x):
                groups[round(x["flashfreq"], 2)].add(round(x["flashoffs"], 3))
        for freq, offsets in groups.items():
            if len(offsets) > 1:
                patterns[(freq, tuple(sorted(offsets)))] += 1
    out.append("Offset patterns of blue lights (one vehicle, same `flashfreq`, counted per vehicle):\n")
    table(out, ["`flashfreq`", "offsets used together", "vehicles"],
          [[number(f), ", ".join(number(o) for o in offs), n] for (f, offs), n in patterns.most_common(16)])


def report_polygons(out, lights):
    out.append("### Lit polygons\n")
    lit = [x for x in lights if x["polygons"]]
    polys = [q for x in lit for q in x["polygons"]]
    out.append(f"- Lights with at least one lit polygon: {len(lit)} of {len(lights)}; "
               f"polygons: {len(polys)}.")
    out.append(f"- Without corona but with polygons (polygon is the only glow): "
               f"{sum(1 for x in lit if x['corona'] != 1)}.")
    out.append(f"- Polygons per light: {top(collections.Counter(len(x['polygons']) for x in lit), 8)}")
    out.append(f"- Points per polygon: {top(collections.Counter(len(q['points']) for q in polys), 8)}")
    out.append(f"- `textured`: {top(collections.Counter(q['textured'] for q in polys), 4)}")
    out.append(f"- `texture` when textured: "
               f"{top(collections.Counter(q['texture'].lower() for q in polys if q['textured']), 8)}")
    out.append(f"- `litpolycolor`: "
               f"{top(collections.Counter('#%08x' % q['color'] for q in polys), 8)}")
    flag = collections.Counter((x["polygon_flag"], bool(x["polygons"])) for x in lights)
    out.append(f"- `<polydata polygon=…>` against having polygons: "
               f"{', '.join(f'flag {k[0]} / {int(k[1])}: ×{n}' for k, n in flag.most_common())}")
    out.append("")


def quad_shape(quad):
    """Width/height extents on the ground plane, flatness and whether it is a rectangle."""
    xs, ys, zs = zip(*quad)
    flat = max(zs) - min(zs) < 0.5
    sides = [math.dist(quad[i][:2], quad[(i + 1) % 4][:2]) for i in range(4)]
    diagonals = [math.dist(quad[0][:2], quad[2][:2]), math.dist(quad[1][:2], quad[3][:2])]
    longest = max(sides + diagonals) or 1.0
    rectangle = (abs(sides[0] - sides[2]) < 0.02 * longest and abs(sides[1] - sides[3]) < 0.02 * longest
                 and abs(diagonals[0] - diagonals[1]) < 0.02 * longest)
    area = 0.0
    for i in range(4):
        x1, y1, _ = quad[i]
        x2, y2, _ = quad[(i + 1) % 4]
        area += x1 * y2 - x2 * y1
    return max(xs) - min(xs), max(ys) - min(ys), flat, rectangle, abs(area) / 2.0


def report_radiation(out, lights):
    out.append("### Radiation quads\n")
    radiating = [x for x in lights if x["radiate"] == 1 and len(x["quad"]) == 4]
    other = [x for x in lights if x["radiate"] != 1 and len(x["quad"]) == 4]
    default = [(-100.0, -100.0, 0.0), (100.0, -100.0, 0.0), (100.0, 100.0, 0.0), (-100.0, 100.0, 0.0)]
    out.append(f"- Lights with `radiate=1`: {len(radiating)} of {len(lights)}. "
               f"Every light stores 4 `<points>`; non-radiating ones with the default ±100 square: "
               f"{sum(1 for x in other if x['quad'] == default)} of {len(other)}.")
    if not radiating:
        out.append("")
        return
    shapes = [quad_shape(x["quad"]) for x in radiating]
    out.append(f"- Flat (all four z equal): {sum(1 for s in shapes if s[2])}; rectangles: "
               f"{sum(1 for s in shapes if s[3])}; the rest are stretched or sheared quads.")
    out.append(f"- z of the first point: "
               f"{top(collections.Counter(round(x['quad'][0][2]) for x in radiating), 8)}")
    out.append(f"- Texture (`lightmap`): "
               f"{top(collections.Counter((x['lightmap'] or '').lower() for x in radiating), 10)}")
    out.append("")
    rows = []
    by_type = collections.defaultdict(list)
    for x, s in zip(radiating, shapes):
        by_type[x["lighttype"]].append((x, s))
    for key in sorted(by_type, key=lambda v: -1 if v is None else v):
        group = by_type[key]
        longest = [max(s[0], s[1]) for _, s in group]
        areas = [s[4] / 1e6 for _, s in group]
        rows.append([type_name(key), len(group), sum(1 for x, _ in group if is_flashing(x)),
                     number(percentile(longest, 0.5)), number(percentile(longest, 0.9)),
                     number(max(longest)), number(percentile(areas, 0.5)), number(max(areas))])
    out.append("Sizes in model units (the longer ground extent; area in million units²):\n")
    table(out, ["lighttype", "lights", "flashing", "extent median", "extent p90", "extent max",
                "area median", "area max"], rows)


def report_textures(out, corpus, lights):
    out.append("### Textures\n")
    base_dir = "textures/coronas/"
    used = collections.Counter((x["coronatex"] or "").lower() for x in lights if x["corona"] == 1)
    rows = []
    for name, count in used.most_common():
        path, where = corpus.find_file(base_dir + name)
        info = tga_info(path) if path else None
        rows.append([f"`{name}`", count, where or "**missing**",
                     f"{info[0]}×{info[1]}×{info[2]}" if info else "–"])
    out.append(f"Corona textures used by lights with `corona=1`: {len(used)}.\n")
    table(out, ["texture", "lights", "found in", "size × bits"], rows)
    own = sorted(rel for rel in corpus.files if rel.startswith(base_dir) and rel.endswith(".tga"))
    base = corpus.fallback
    custom = [rel for rel in own if not base or rel not in base.files]
    overridden = [rel for rel in own if base and rel in base.files
                  and not same_content(corpus.files[rel], base.files[rel])]
    if base:
        out.append(f"- Own `Textures/Coronas` files: {len(own)}; not in the base game: {len(custom)}; "
                   f"same name as a base file with other content: {len(overridden)}.")
        used_custom = sorted(n for n in used if base_dir + n in custom)
        out.append(f"- Custom names actually used by lights: {len(used_custom)}"
                   + (f" ({', '.join(f'`{n}`' for n in used_custom[:20])})" if used_custom else ""))
        out.append("")
    for label, folder, names in (
        ("Radiation textures (`lightmap` of `radiate=1`)", "textures/lightmaps/",
         collections.Counter((x["lightmap"] or "").lower() for x in lights if x["radiate"] == 1)),
    ):
        missing = [n for n in names if not corpus.find_file(folder + n)[0]]
        out.append(f"- {label}: {len(names)} names, missing: "
                   f"{', '.join(f'`{n}` ×{names[n]}' for n in missing) or 'none'}.")
    out.append("")


def same_content(a, b):
    if os.path.getsize(a) != os.path.getsize(b):
        return False
    with open(a, "rb") as fa, open(b, "rb") as fb:
        return fa.read() == fb.read()


def beacon_clusters(lights):
    """Groups of flashing coronas close together: (distinct offsets, lights, centre)."""
    flashing = [x for x in lights if x["corona"] == 1 and is_flashing(x)]
    clusters = []
    for light in flashing:
        for cluster in clusters:
            if math.dist(cluster[0]["pos"], light["pos"]) <= BEACON_RADIUS:
                cluster.append(light)
                break
        else:
            clusters.append([light])
    return [(len({round(x["flashoffs"], 2) for x in c}), c) for c in clusters]


def report_candidates(out, corpus, vehicles):
    out.append("### Vehicles per technique\n")
    techniques = collections.defaultdict(list)
    for p, ls in vehicles:
        blue = [x for x in ls if x["lighttype"] == 2]
        if not blue:
            continue
        coronas = [x for x in blue if x["corona"] == 1]
        polys = sum(len(x["polygons"]) for x in blue)
        radiating = [x for x in blue if x["radiate"] == 1]
        clusters = beacon_clusters(blue)
        four = [c for n, c in clusters if n >= 4 and len(c) >= 4]
        offsets = sorted({round(x["flashoffs"], 2) for x in blue if is_flashing(x)})
        detail = (f"{len(blue)} blue lights, {len(coronas)} coronas, {polys} lit polygons, "
                  f"{len(radiating)} radiating, offsets {', '.join(number(o) for o in offsets) or '–'}")
        entry = (p["path"], detail)
        if len(blue) <= 3 and coronas and not radiating and not polys and not four:
            techniques["simple beacon (≤3 blue lights, corona only)"].append((len(blue), entry))
        if len(blue) <= 3 and coronas and radiating and not four:
            techniques["simple beacon with radiation"].append((len(blue), entry))
        if polys >= 8 and len(offsets) >= 2:
            techniques["light bar with lit polygons"].append((-polys, entry))
        if len(radiating) >= 2:
            techniques["several radiating blue lights"].append((-len(radiating), entry))
        if four:
            largest = max(len(c) for c in four)
            techniques[f"fake rotating beacon (≥4 flashing coronas within {BEACON_RADIUS:g} units, "
                       f"≥4 offsets)"].append((-largest * 100 - len(four), entry))
    for label in sorted(techniques):
        found = sorted(techniques[label], key=lambda item: (item[0], item[1][0].lower()))
        out.append(f"**{label}**: {len(found)} vehicles, for example:")
        for _, (path, detail) in found[:6]:
            out.append(f"- `{path}`: {detail}")
        out.append("")
    fake = collections.Counter()
    for _, ls in vehicles:
        for n, cluster in beacon_clusters(ls):
            if n >= 3:
                fake[(len(cluster), tuple(sorted(round(x["flashoffs"], 2) for x in cluster)))] += 1
    out.append("Flashing corona clusters with three or more offsets (lights per cluster, their offsets):\n")
    table(out, ["lights", "offsets", "clusters"],
          [[size, ", ".join(number(o) for o in offs), n] for (size, offs), n in fake.most_common(10)])


# ---------------------------------------------------------------------------- environment and maps

VIS_NAMES = {0: "always", 1: "night", 2: "random at night"}


def vis_name(value):
    return VIS_NAMES.get(value, f"lightvis {value}")


def folder_of(prototype):
    return prototype["rel"].split("/")[1]


def parts_of(light):
    """(coronas, radiating quads, lit polygons) one light draws."""
    return (int(light["corona"] == 1), int(light["radiate"] == 1), len(light["polygons"]))


def report_environment(out, corpus):
    out.append("### Environment lights\n")
    out.append("Prototypes outside `Prototypes/Vehicles` (houses, map objects, persons, mod folders), "
               "each file once, by `lightvis`.\n")
    groups = collections.defaultdict(lambda: [set(), 0, 0, 0, 0, 0])
    for p in corpus.prototypes.values():
        if folder_of(p) == "vehicles":
            continue
        for light in p["lights"]:
            row = groups[(folder_of(p), light["lightvis"] or 0)]
            coronas, quads, polys = parts_of(light)
            row[0].add(p["rel"])
            row[1] += 1
            row[2] += coronas
            row[3] += quads
            row[4] += polys
            row[5] += int(is_flashing(light))
    table(out, ["folder", "lightvis", "prototypes", "lights", "coronas", "radiation", "polygons", "flashing"],
          [[folder, vis_name(vis), len(row[0])] + row[1:] for (folder, vis), row in sorted(groups.items())])
    lamps = [p for p in corpus.prototypes.values() if folder_of(p) != "vehicles" and p["lights"]
             and all(x["lightvis"] == 1 and x["radiate"] == 1 and not is_flashing(x) for x in p["lights"])]
    out.append(f"Lamps in the narrow sense (every light steady, `lightvis=1`, radiating): {len(lamps)} "
               f"prototypes, {sum(1 for p in lamps if not any(x['corona'] == 1 for x in p['lights']))} "
               f"of them without any corona. For example: "
               + ", ".join(f"`{p['path']}`" for p in sorted(lamps, key=lambda p: p["rel"])[:5]) + ".\n")


def report_maps(out, corpus):
    out.append("### Lights placed on maps\n")
    out.append("Every light of every placed object (attached children included), if all of them were "
               "switched on. `Q` radiation quads, `C` coronas, `P` lit polygons. \"Id list\" counts "
               "placed objects with lights whose map record lists enabled light ids, against those "
               "whose list is empty.\n")
    cache = {}
    rows = []
    failures = []
    for rel, full in sorted(corpus.files.items()):
        if not (rel.startswith("maps/") and rel.endswith(".e4m")) or rel.endswith("autosave.e4m"):
            continue
        try:
            with open(full, "rb") as f:
                info = e4m_survey.parse_e4m(e4m_survey.unwrap_container(f.read())[0])
        except (e4m_survey.ParseError, struct.error, IndexError, UnicodeDecodeError, OSError) as error:
            failures.append((rel, str(error)))
            continue
        if "time_of_day" not in info:
            continue  # the old map version has no objects (docs/formats/e4m.md)
        totals = collections.defaultdict(lambda: [0, 0, 0])  # (vehicle, lightvis) -> C, Q, P
        flashing = 0
        listed = empty = 0
        for obj in info["objects"]:
            proto = virtual_path(obj["proto"])
            if proto not in cache:
                found = corpus.find(proto)
                cache[proto] = (folder_of(found) == "vehicles", corpus.assembled_lights(found)) if found else None
            entry = cache[proto]
            if not entry or not entry[1]:
                continue
            vehicle, lights = entry
            if obj["light_ids"]:
                listed += 1
            else:
                empty += 1
            for light in lights:
                row = totals[(vehicle, light["lightvis"] or 0)]
                for index, value in enumerate(parts_of(light)):
                    row[index] += value
                flashing += int(not vehicle and is_flashing(light))
        hours, minutes, _ = info["time_of_day"]
        cells = [f"`{corpus.files[rel][len(corpus.root) + 1:]}`", f"{hours:02d}:{minutes:02d}",
                 f"`{virtual_path(info['timegradient']).rsplit('/', 1)[-1]}`"]
        for vis in (0, 1, 2):
            coronas, quads, polys = totals[(False, vis)]
            cells.append(f"{quads} / {coronas} / {polys}")
        cells.append(flashing)
        cells.append(sum(totals[(True, v)][0] for v in (0, 1, 2)))
        cells.append(f"{listed} / {empty}")
        rows.append(cells)
    table(out, ["map", "start", "time gradient", "environment always Q/C/P", "environment night Q/C/P",
                "environment random Q/C/P", "environment flashing", "vehicle coronas", "id list / empty"],
          rows)
    for rel, why in failures:
        out.append(f"- failed: `{rel}`: {why[:100]}")


# ---------------------------------------------------------------------------- reflective materials

TEXTURE_EXTENSIONS = (".dds", ".png", ".tga", ".jpg", ".bmp")
MASK_LEVEL = 32  # alpha at or above this counts as reflective area
LIVERY_SAMPLE = 60  # decoding every livery PNG in Python would take too long


def find_texture(corpus, model_rel, reference):
    """The viewer's lookup order (docs/formats/v3o.md, "Texture paths")."""
    text = reference.replace("\\", "/").lower()
    folder = posixpath.dirname(model_rel)
    if ":" in text:
        candidates = [virtual_path(text)]
    else:
        name = posixpath.basename(text)
        candidates = [posixpath.normpath(posixpath.join(folder, text)), posixpath.join(folder, name),
                      "basedata/" + name]
    for candidate in candidates:
        stem = posixpath.splitext(candidate)[0]
        for path in [candidate] + [stem + ext for ext in TEXTURE_EXTENSIONS]:
            found = corpus.find_file(path)[0]
            if found:
                return found
    return None


def dds_alpha(data):
    """Histogram of the top mip level's alpha, or None without an alpha channel."""
    if len(data) < 128 or data[:4] != b"DDS ":
        return None
    height, width = struct.unpack_from("<II", data, 12)
    fourcc = data[84:88]
    histogram = [0] * 256
    if fourcc in (b"DXT2", b"DXT3", b"DXT4", b"DXT5"):
        blocks = ((width + 3) // 4) * ((height + 3) // 4)
        body = data[128:128 + blocks * 16]
        if fourcc in (b"DXT2", b"DXT3"):
            explicit = b"".join(body[i:i + 8] for i in range(0, len(body), 16))
            for byte, count in collections.Counter(explicit).items():
                histogram[(byte & 15) * 17] += count
                histogram[(byte >> 4) * 17] += count
        else:
            for i in range(0, len(body) - 15, 16):
                a0, a1 = body[i], body[i + 1]
                if a0 > a1:
                    palette = [a0, a1] + [((7 - k) * a0 + k * a1) // 7 for k in range(1, 7)]
                else:
                    palette = [a0, a1] + [((5 - k) * a0 + k * a1) // 5 for k in range(1, 5)] + [0, 255]
                bits = int.from_bytes(body[i + 2:i + 8], "little")
                for k in range(16):
                    histogram[palette[(bits >> (3 * k)) & 7]] += 1
        return histogram
    bit_count, alpha_mask = struct.unpack_from("<I", data, 88)[0], struct.unpack_from("<I", data, 104)[0]
    if fourcc == b"\0\0\0\0" and bit_count == 32 and alpha_mask == 0xFF000000:
        for value, count in collections.Counter(data[131:128 + width * height * 4:4]).items():
            histogram[value] += count
        return histogram
    return None


def png_alpha(data):
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        return None
    offset, header, compressed = 8, None, []
    while offset + 8 <= len(data):
        length, kind = struct.unpack_from(">I4s", data, offset)
        body = data[offset + 8:offset + 8 + length]
        if kind == b"IHDR":
            header = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            compressed.append(body)
        offset += 12 + length
    if not header or header[3] not in (4, 6) or header[2] != 8 or header[6]:
        return None  # no alpha channel (palette and 16-bit or interlaced files are not counted)
    width, height, lane = header[0], header[1], 4 if header[3] == 6 else 2
    raw = zlib.decompress(b"".join(compressed))
    stride = width * lane + 1
    histogram = [0] * 256
    previous = bytearray(width)
    for y in range(height):
        row = raw[y * stride:(y + 1) * stride]
        kind = row[0]
        line = bytearray(row[lane::lane])  # the alpha bytes; PNG filters each byte lane on its own
        left = corner = 0
        if kind:
            for x in range(width):
                up = previous[x]
                if kind == 1:
                    predicted = left
                elif kind == 2:
                    predicted = up
                elif kind == 3:
                    predicted = (left + up) // 2
                else:
                    p = left + up - corner
                    pa, pb, pc = abs(p - left), abs(p - up), abs(p - corner)
                    predicted = left if pa <= pb and pa <= pc else up if pb <= pc else corner
                left = line[x] = (line[x] + predicted) & 255
                corner = up
        for value, count in collections.Counter(line).items():
            histogram[value] += count
        previous = line
    return histogram


def tga_alpha(data):
    if len(data) < 18 or data[2] != 2 or data[16] != 32:
        return None
    width, height = struct.unpack_from("<HH", data, 12)
    start = 18 + data[0]
    histogram = [0] * 256
    for value, count in collections.Counter(data[start + 3:start + width * height * 4:4]).items():
        histogram[value] += count
    return histogram


def texture_alpha(path):
    """(format, "no alpha" | "constant alpha" | "varying alpha", share of texels >= MASK_LEVEL)."""
    with open(path, "rb") as f:
        data = f.read()
    ext = os.path.splitext(path)[1].lower()
    if data[:4] == b"DDS ":
        kind = "dds " + (data[84:88].rstrip(b"\0").decode("ascii", "replace") or "uncompressed")
        histogram = dds_alpha(data)
    elif data[:4] == b"\x89PNG":
        kind, histogram = "png", png_alpha(data)
    else:
        kind, histogram = ext[1:], tga_alpha(data) if ext == ".tga" else None
    total = sum(histogram) if histogram else 0
    if not total:
        return kind, "no alpha", 0.0
    if max(histogram) == total:
        return kind, "constant alpha", 0.0
    return kind, "varying alpha", sum(histogram[MASK_LEVEL:]) / total


def report_reflection(out, corpus, cache):
    out.append("### Reflective materials\n")
    flags = collections.defaultdict(lambda: [0, 0])
    for p in corpus.prototypes.values():
        flags[folder_of(p)][0] += p["alpha_reflection"] != 0
        flags[folder_of(p)][1] += p["reflection"] != 0
    table(out, ["folder", "`AlphaReflection=1`", "`Reflection=1`"],
          [[folder, a, r] for folder, (a, r) in sorted(flags.items()) if a or r]
          + [["total", sum(a for a, _ in flags.values()), sum(r for _, r in flags.values())]])
    models = sorted({virtual_path(p["model"]) for p in corpus.prototypes.values()
                     if p["alpha_reflection"] and p["model"]})
    textures = set()
    unread = unfound_models = unfound_textures = 0
    for model in models:
        path = corpus.find_file(model)[0]
        if not path:
            unfound_models += 1
            continue
        try:
            with open(path, "rb") as f:
                surfaces = v3o_survey.parse_v3o(f.read())["surfaces"]
        except (v3o_survey.ParseError, UnicodeDecodeError, OSError, IndexError, ValueError):
            unread += 1
            continue
        for surface in surfaces:
            if not surface["texture"]:
                continue
            found = find_texture(corpus, model, surface["texture"])
            if found:
                textures.add(found)
            else:
                unfound_textures += 1
    kinds = collections.Counter()
    shares = []
    for path in sorted(textures):
        if path not in cache:
            cache[path] = texture_alpha(path)
        kind, state, share = cache[path]
        kinds[(kind, state)] += 1
        if state == "varying alpha":
            shares.append(share)
    out.append(f"- Models of prototypes with `AlphaReflection=1`: {len(models)} "
               f"(file missing: {unfound_models}, not parsed by the survey: {unread}).")
    out.append(f"- Textures those models use: {len(textures)} (unresolved references: {unfound_textures}).")
    if shares:
        out.append(f"- Share of texels with alpha ≥ {MASK_LEVEL} in the {len(shares)} textures with a varying "
                   f"alpha: median {percentile(shares, 0.5):.0%}, 90th percentile {percentile(shares, 0.9):.0%}.")
    out.append("")
    table(out, ["format", "alpha", "textures"],
          [[kind, state, count] for (kind, state), count in sorted(kinds.items())])


def report_liveries(out, corpus, cache):
    """Do emergency vehicles' textures already carry a reflection mask in their alpha?"""
    textures = set()
    for p, lights in corpus.vehicles():
        if not any(x["lighttype"] == 2 for x in lights) or not p["model"]:
            continue
        model = virtual_path(p["model"])
        path = corpus.find_file(model)[0]
        if not path:
            continue
        try:
            with open(path, "rb") as f:
                surfaces = v3o_survey.parse_v3o(f.read())["surfaces"]
        except (v3o_survey.ParseError, UnicodeDecodeError, OSError, IndexError, ValueError):
            continue
        found = (find_texture(corpus, model, s["texture"]) for s in surfaces if s["texture"])
        textures.update(path for path in found if path)
    with_alpha = []
    for path in sorted(textures):
        with open(path, "rb") as f:
            head = f.read(128)
        if head[:4] == b"DDS ":
            alpha = head[84:88] in (b"DXT3", b"DXT5") or (
                head[84:88] == b"\0\0\0\0" and struct.unpack_from("<I", head, 88)[0] == 32)
        else:
            alpha = head[:4] == b"\x89PNG" and head[25] in (4, 6)
        if alpha:
            with_alpha.append(path)
    sample = with_alpha[::max(1, len(with_alpha) // LIVERY_SAMPLE)]
    shares = []
    for path in sample:
        if path not in cache:
            cache[path] = texture_alpha(path)
        kind, state, share = cache[path]
        if state != "no alpha":
            shares.append(share if state == "varying alpha" else 1.0)
    out.append(f"Textures of the vehicles with blue lights (attached children's models not followed): "
               f"{len(textures)}, with an alpha channel: {len(with_alpha)}.")
    if shares:
        out.append(f"In {len(shares)} of those (an even sample), the share of texels with alpha ≥ {MASK_LEVEL} "
                   f"has the median {percentile(shares, 0.5):.0%}: a livery mask would be a small share.")
    out.append("")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("corpora", nargs="+", metavar="NAME=DIR")
    parser.add_argument("--out", help="write the report here instead of stdout")
    args = parser.parse_args()

    corpora = []
    for item in args.corpora:
        name, _, root = item.partition("=")
        if not root or not os.path.isdir(root):
            parser.error(f"not NAME=DIR with an existing folder: {item}")
        corpora.append(Corpus(name, root, fallback=corpora[0] if corpora else None))

    out = [
        "# Survey of lights and reflective materials",
        "",
        "Generated by `python3 -I tools/light_survey.py` from the maintainer's copies of the base game",
        "and the target mods; do not edit by hand. What the fields mean:",
        "[vehicle-lights.md](vehicle-lights.md). Counts are lights in prototype files (each file once)",
        "unless a section says per vehicle. Mod corpora resolve missing children and textures against",
        "the first (base) corpus.",
        "",
    ]
    texture_cache = {}
    for corpus in corpora:
        lights = [x for p in corpus.prototypes.values() for x in p["lights"]]
        vehicles = list(corpus.vehicles())
        out.append(f"## {corpus.name}\n")
        report_overview(out, corpus)
        report_vehicles(out, corpus, vehicles)
        report_types(out, lights)
        report_fields(out, lights)
        report_flash(out, lights, vehicles)
        report_polygons(out, lights)
        report_radiation(out, lights)
        report_textures(out, corpus, lights)
        report_candidates(out, corpus, vehicles)
        report_environment(out, corpus)
        report_maps(out, corpus)
        report_reflection(out, corpus, texture_cache)
        report_liveries(out, corpus, texture_cache)

    text = "\n".join(out).rstrip() + "\n"
    if args.out:
        with open(args.out, "w", encoding="utf-8") as f:
            f.write(text)
    else:
        sys.stdout.write(text)


if __name__ == "__main__":
    main()
