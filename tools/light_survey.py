#!/usr/bin/env python3
"""Survey the <lights> blocks of Emergency 4 prototypes (.e4p) and report them as Markdown.

Usage:
    python3 -I tools/light_survey.py [--out report.md] NAME=DIR [NAME=DIR ...]

DIR is a `Data` folder (base game) or a mod folder (each has `Prototypes/` and `Textures/`).
The first corpus is the base game: mods resolve missing child prototypes and textures
against it. Nothing is written into the corpora; the report goes to stdout or `--out`.

See docs/legacy/vehicle-lights.md for what the fields mean.
"""
import argparse
import collections
import math
import os
import struct
import sys
import xml.etree.ElementTree as ElementTree

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import e4p_tree  # noqa: E402  (our own tools folder; -I drops it from sys.path)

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
        "# Survey of prototype lights",
        "",
        "Generated by `python3 -I tools/light_survey.py` from the maintainer's copies of the base game",
        "and the target mods; do not edit by hand. What the fields mean:",
        "[vehicle-lights.md](vehicle-lights.md). Counts are lights in prototype files (each file once)",
        "unless a section says per vehicle. Mod corpora resolve missing children and textures against",
        "the first (base) corpus.",
        "",
    ]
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

    text = "\n".join(out).rstrip() + "\n"
    if args.out:
        with open(args.out, "w", encoding="utf-8") as f:
            f.write(text)
    else:
        sys.stdout.write(text)


if __name__ == "__main__":
    main()
