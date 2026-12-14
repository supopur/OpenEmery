#!/usr/bin/env python3
"""Parse, validate, and catalog Emergency 4 XML data files (Specs, Lang, Strings) and .key files.

Usage:
  python3 -I tools/specs_catalog.py <file.xml>
      Dump one XML file's encoding, container status, quirks, schema summary, and elements.

  python3 -I tools/specs_catalog.py --survey <dir>
      Walk <dir>, parse every .xml completely (consuming all bytes), report counts,
      encodings, TinyXML compatibility quirks, grouped failures, and any .key files.

  python3 -I tools/specs_catalog.py --catalog <base_data_dir> [--mod NAME=DIR ...] [--markdown [OUT_MD]]
      Build the full catalog of base Data/Specs and Data/Lang grouped by role,
      compare mod overrides/additions/new elements & attributes, and compare .key files.
      With --markdown, emits Markdown tables to stdout or writes them to OUT_MD.
"""
import collections
import os
import re
import struct
import sys
import xml.etree.ElementTree as ET
import zlib

CONTAINER_MAGIC = b"\xd3\xc0\x37\x13"
CONTAINER_HEADER_SIZE = 20

# One-line purposes for base Data/Specs and Data/Lang files (inferred from content and name).
FILE_ROLES = [
    ("Vehicles & Units", [
        "Specs/vehicles.xml",
        "Specs/freeplaybase.xml",
        "Specs/freeplaybase_d.xml",
        "Specs/freeplaybase_mp.xml",
        "Specs/portraits.xml",
        "Specs/protoprecache.xml",
        "Specs/transaid.xml",
    ]),
    ("Freeplay & Challenge Parameters", [
        "Specs/freeplayparameters.xml",
        "Specs/fp_params_endless.xml",
        "Specs/fp_params_endless_d.xml",
        "Specs/fp_params_endless_mp.xml",
        "Specs/fp_params_endless_2_mp.xml",
        "Specs/fp_params_endless_3_mp.xml",
        "Specs/fp_params_challenge.xml",
        "Specs/fp_params_challenge_d.xml",
        "Specs/fp_params_challenge_mp.xml",
        "Specs/fp_params_challenge_2_mp.xml",
        "Specs/fp_params_challenge_3_mp.xml",
    ]),
    ("Campaign & Missions", [
        "Specs/campaign.xml",
        "Specs/campaign_params.xml",
        "Specs/missioninfos.xml",
        "Specs/awards.xml",
    ]),
    ("World, Materials & Animation", [
        "Specs/materials.xml",
        "Specs/terrain.xml",
        "Specs/animationinfo.xml",
    ]),
    ("Input & Localization Manifest", [
        "Specs/keys.xml",
        "Specs/metastrings.xml",
    ]),
    ("Audio", [
        "Specs/audiocommands.xml",
        "Specs/audioscreams.xml",
    ]),
]

BASE_PURPOSES = {
    "Specs/animationinfo.xml": "Adult character skeletal animation playback mode (loop/once) and speed.",
    "Specs/audiocommands.xml": "Maps unit command names to command-acknowledgment .wav samples.",
    "Specs/audioscreams.xml": "Maps pedestrian/victim scream reasons to .wav audio samples.",
    "Specs/awards.xml": "Unlockable campaign awards, UI labels/icons, and mission efficiency thresholds.",
    "Specs/campaign.xml": "Campaign mission table: order, budget, map .e4m, script, intro .mpg, and flags.",
    "Specs/campaign_params.xml": "Per-mission campaign settings: start time, quests/tasks, event areas, events, weather.",
    "Specs/fp_params_challenge.xml": "Challenge mode parameters: economy, rating/abort thresholds, 31 events, cleanup, climate.",
    "Specs/fp_params_challenge_2_mp.xml": "2-player MP challenge overrides: budget, parking limit, and rating thresholds.",
    "Specs/fp_params_challenge_3_mp.xml": "3-player MP challenge overrides: budget, parking limit, and rating thresholds.",
    "Specs/fp_params_challenge_d.xml": "Deluxe challenge mode parameters: 44 events and hourly traffic/crime timezones.",
    "Specs/fp_params_challenge_mp.xml": "Multiplayer challenge mode parameters: budget, rating, 13 MP events, cleanup, climate.",
    "Specs/fp_params_endless.xml": "Endless freeplay parameters: economy, rating, 31 events, cleanup, climate.",
    "Specs/fp_params_endless_2_mp.xml": "2-player MP endless overrides: budget, parking limit, and rating thresholds.",
    "Specs/fp_params_endless_3_mp.xml": "3-player MP endless overrides: budget, parking limit, and rating thresholds.",
    "Specs/fp_params_endless_d.xml": "Deluxe endless freeplay parameters: 44 events and hourly traffic/crime timezones.",
    "Specs/fp_params_endless_mp.xml": "Multiplayer endless freeplay parameters: budget, rating, 13 MP events, cleanup, climate.",
    "Specs/freeplaybase.xml": "Standard freeplay starting vehicle fleet counts per prototype.",
    "Specs/freeplaybase_d.xml": "Deluxe freeplay starting vehicle fleet counts (enables RHF and Dekon-P).",
    "Specs/freeplaybase_mp.xml": "Multiplayer freeplay starting vehicle fleet counts.",
    "Specs/freeplayparameters.xml": "Master freeplay parameters: scoring, medals/stars, penalties, events, cleanup, timezones, climate.",
    "Specs/keys.xml": "Default mouse and keyboard input bindings (key to engine action).",
    "Specs/materials.xml": "Fire/combustion physics parameters per material (combustion, maxtemp, burntime, cooling, explosion).",
    "Specs/metastrings.xml": "Ordered manifest of string-table XML files loaded into the localization store.",
    "Specs/missioninfos.xml": "Campaign overview map hit-regions and marker coordinates per mission index.",
    "Specs/portraits.xml": "Maps vehicle/person prototypes to portrait text/unit IDs and optional big variant.",
    "Specs/protoprecache.xml": "Prototype paths (relative to Prototypes/) precached at startup.",
    "Specs/terrain.xml": "Terrain passability and speed multipliers per movement class.",
    "Specs/transaid.xml": "Per-mission vehicle and personnel quotas (count -1 disables) for missions 17-21.",
    "Specs/vehicles.xml": "Vehicle fleet catalog: groups, prototypes, crew, equipment, prices, unlocks, UI images.",
    "Lang/de/command.xml": "German UI labels for unit commands (shipped alongside US locale in 911:FR).",
    "Lang/us/command.xml": "English UI labels for unit commands.",
    "Lang/us/events.xml": "Freeplay event ticker/alert descriptions.",
    "Lang/us/fail.xml": "Mission failure reason messages.",
    "Lang/us/gui.xml": "In-game HUD tooltips, panel labels, and status strings.",
    "Lang/us/hints.xml": "In-mission gameplay hints and situation warnings.",
    "Lang/us/infotexts.xml": "Unit/vehicle/equipment display names, purposes, trivia, and tooltips.",
    "Lang/us/ingamehelp.xml": "Contextual in-game help popups per mission.",
    "Lang/us/mainmenu.xml": "Main menu, campaign, freeplay, multiplayer, and settings UI strings.",
    "Lang/us/mission.xml": "Campaign mission briefing texts.",
    "Lang/us/missiontips.xml": "Per-mission tactical tips.",
    "Lang/us/missiontitles.xml": "Campaign mission titles.",
    "Lang/us/objectives.xml": "Mission objective checklist texts.",
    "Lang/us/poi.xml": "Point-of-interest / equipment tutorial help texts.",
    "Lang/us/portraits.xml": "Unit portrait display names.",
    "Lang/us/quest.xml": "Between-mission campaign quest task prompts (with %d credit placeholders).",
    "Lang/us/score.xml": "Post-mission score screen and award headings.",
    "Lang/us/strings.xml": "Miscellaneous system, loading, multiplayer, and copy-protection strings.",
    "Lang/us/supervaward.xml": "Supervisor voiceover subtitles for unlocked awards.",
    "Lang/us/supervevents.xml": "Supervisor voiceover subtitles for freeplay event starts.",
    "Lang/us/superveventsobj.xml": "Supervisor voiceover subtitles for completed freeplay sub-objectives.",
    "Lang/us/supervfail.xml": "Supervisor voiceover subtitles for mission failures.",
    "Lang/us/supervobj.xml": "Supervisor voiceover subtitles for mid-mission objective updates.",
    "Lang/us/supervquest.xml": "Supervisor voiceover subtitles for campaign quest assignments.",
    "Lang/us/supervresult.xml": "Supervisor voiceover subtitles for mission completion ratings.",
    "Lang/us/supervtut.xml": "Supervisor voiceover subtitles for the tutorial.",
    "Lang/us/talk.xml": "Civilian and unit dialogue subtitles in missions.",
    "Lang/us/tutorial.xml": "Tutorial step-by-step instruction prompts.",
    "Lang/us/voices.xml": "Spoken unit/crowd callout subtitles (evacuate, resist).",
}


class ParseFailure(Exception):
    pass


def unwrap_container(raw: bytes):
    """Unwrap 0x1337C0D3 compressed container if present, returning (payload, wrapped)."""
    if not raw.startswith(CONTAINER_MAGIC):
        return raw, False
    if len(raw) < CONTAINER_HEADER_SIZE:
        raise ParseFailure("truncated container header")
    _, ver, size, _, _ = struct.unpack_from("<4sIIII", raw, 0)
    if ver != 1:
        raise ParseFailure(f"unsupported container version {ver}")
    d = zlib.decompressobj()
    try:
        out = d.decompress(raw[CONTAINER_HEADER_SIZE:])
    except zlib.error as e:
        raise ParseFailure(f"container zlib error: {e}") from e
    if len(out) != size:
        raise ParseFailure(f"container size {len(out)} != header {size}")
    return out, True


def decode_xml_bytes(data: bytes):
    """Detect encoding (BOM, BOM-less UTF-16, UTF-8, Windows-1252) and decode all bytes."""
    if data.startswith(b"\xff\xfe"):
        payload = data[2:]
        if len(payload) % 2 != 0:
            raise ParseFailure("odd byte length after UTF-16LE BOM")
        return "utf-16-le-bom", payload.decode("utf-16-le")
    if data.startswith(b"\xfe\xff"):
        payload = data[2:]
        if len(payload) % 2 != 0:
            raise ParseFailure("odd byte length after UTF-16BE BOM")
        return "utf-16-be-bom", payload.decode("utf-16-be")
    if data.startswith(b"\xef\xbb\xbf"):
        return "utf-8-bom", data[3:].decode("utf-8")
    if len(data) >= 2 and data[:2] == b"<\x00":
        if len(data) % 2 != 0:
            raise ParseFailure("odd byte length for BOM-less UTF-16LE")
        return "utf-16-le", data.decode("utf-16-le")
    if len(data) >= 2 and data[:2] == b"\x00<":
        if len(data) % 2 != 0:
            raise ParseFailure("odd byte length for BOM-less UTF-16BE")
        return "utf-16-be", data.decode("utf-16-be")
    if b"\x00" in data:
        raise ParseFailure("unexpected NUL bytes in 8-bit XML")
    try:
        return "utf-8", data.decode("utf-8")
    except UnicodeDecodeError:
        return "cp1252", data.decode("cp1252")


def sanitize_tinyxml(text: str):
    """Apply TinyXML-compatible normalization: non-nested <!--...--> comments and bare '&'."""
    quirks = []

    def strip_comment(m):
        if "--" in m.group(1):
            quirks.append("comment-double-hyphen")
        return ""

    cleaned = re.sub(r"<!--(.*?)-->", strip_comment, text, flags=re.DOTALL)
    bare_amp_re = re.compile(r"&(?!amp;|lt;|gt;|quot;|apos;|#\d+;|#x[0-9a-fA-F]+;)")
    if bare_amp_re.search(cleaned):
        quirks.append("bare-ampersand")
        cleaned = bare_amp_re.sub("&amp;", cleaned)
    # Deduplicate preserving order
    quirks = list(dict.fromkeys(quirks))
    return cleaned, quirks


def parse_xml_file(path: str):
    """Read, unwrap, decode, and parse an XML file completely."""
    with open(path, "rb") as f:
        raw = f.read()
    payload, wrapped = unwrap_container(raw)
    encoding, text = decode_xml_bytes(payload)
    eol = "CRLF" if "\r\n" in text else ("LF" if "\n" in text else "none")
    has_decl = text.lstrip().startswith("<?xml")
    strict = True
    quirks = []
    try:
        root = ET.fromstring(text)
    except ET.ParseError as strict_err:
        strict = False
        cleaned, quirks = sanitize_tinyxml(text)
        try:
            root = ET.fromstring(cleaned)
        except ET.ParseError as e:
            raise ParseFailure(f"xml parse error: {e} (strict: {strict_err})") from e
        if not quirks:
            quirks.append(f"strict-only-error:{strict_err}")
    return {
        "path": path,
        "size": len(raw),
        "payload_size": len(payload),
        "container": wrapped,
        "encoding": encoding,
        "eol": eol,
        "decl": has_decl,
        "strict": strict,
        "quirks": quirks,
        "root": root,
    }


def infer_value_type(values):
    """Infer value type from observed attribute or text strings."""
    non_empty = [v for v in values if v != ""]
    if not non_empty:
        return "empty"
    if all(re.fullmatch(r"-?\d+", v) for v in non_empty):
        if all(v in ("0", "1") for v in non_empty):
            return "int(0|1)"
        return "int"
    if all(re.fullmatch(r"-?(?:\d+\.\d*|\.\d+|\d+)(?:[eE][+-]?\d+)?", v) for v in non_empty):
        return "float"
    return "string"


def collect_schema(root):
    """Collect element inventory, distinct child kinds, attribute types, and example values."""
    elems = collections.OrderedDict()

    def walk(node):
        if node.tag not in elems:
            elems[node.tag] = {
                "count": 0,
                "children": collections.OrderedDict(),
                "attrs": collections.OrderedDict(),
                "texts": [],
            }
        info = elems[node.tag]
        info["count"] += 1
        for k, v in node.attrib.items():
            info["attrs"].setdefault(k, []).append(v)
        txt = (node.text or "").strip()
        if txt:
            info["texts"].append(txt)
        for ch in node:
            info["children"][ch.tag] = info["children"].get(ch.tag, 0) + 1
            walk(ch)

    walk(root)
    return elems


def truncate_example(s: str, limit: int = 44) -> str:
    s = s.replace("\r", "\\r").replace("\n", "\\n")
    if len(s) <= limit:
        return s
    return s[: limit - 3] + "..."


def read_key_info(path: str):
    with open(path, "rb") as f:
        data = f.read()
    info = {"path": path, "size": len(data), "hex": data.hex(" ")}
    if len(data) == 4:
        info["le_u32"] = struct.unpack("<I", data)[0]
        info["be_u32"] = struct.unpack(">I", data)[0]
    return info


def dump_single_file(path: str):
    res = parse_xml_file(path)
    root = res["root"]
    schema = collect_schema(root)
    print(f"File: {path}")
    print(f"  size={res['size']} bytes, payload={res['payload_size']} bytes, container={res['container']}")
    print(f"  encoding={res['encoding']}, eol={res['eol']}, xml_decl={res['decl']}, strict_xml={res['strict']}, quirks={res['quirks']}")
    print(f"  root=<{root.tag}>, distinct_elements={len(schema)}")
    print("Schema:")
    for tag, info in schema.items():
        children = ", ".join(f"{k}({v})" for k, v in info["children"].items()) or "-"
        attrs = []
        for ak, avals in info["attrs"].items():
            t = infer_value_type(avals)
            ex = truncate_example(avals[0])
            attrs.append(f"{ak}:{t}={ex!r}")
        txt = ""
        if info["texts"]:
            txt = f" text:{infer_value_type(info['texts'])}={truncate_example(info['texts'][0])!r}"
        print(f"  <{tag}> x{info['count']}  children=[{children}]  attrs=[{', '.join(attrs)}]{txt}")
    print("Preview (first 40 top-level children):")
    for idx, ch in enumerate(list(root)[:40]):
        txt = (ch.text or "").strip()
        txt_s = f" -> {truncate_example(txt, 60)!r}" if txt else ""
        sub = f" ({len(ch)} children)" if len(ch) else ""
        print(f"  [{idx}] <{ch.tag} {dict(ch.attrib)}>{sub}{txt_s}")


def survey_dir(root_dir: str):
    root_dir = os.path.abspath(root_dir)
    total = 0
    strict_ok = 0
    forgiving_ok = 0
    failures = []
    enc_counts = collections.Counter()
    eol_counts = collections.Counter()
    quirk_counts = collections.Counter()
    container_count = 0
    key_files = []

    for dp, _, fs in os.walk(root_dir):
        for fn in sorted(fs):
            p = os.path.join(dp, fn)
            low = fn.lower()
            if low.endswith(".key"):
                key_files.append(read_key_info(p))
                continue
            if not low.endswith(".xml"):
                continue
            total += 1
            try:
                res = parse_xml_file(p)
            except (ParseFailure, UnicodeDecodeError, OSError) as e:
                failures.append((os.path.relpath(p, root_dir), str(e)))
                continue
            if res["container"]:
                container_count += 1
            enc_counts[res["encoding"]] += 1
            eol_counts[res["eol"]] += 1
            if res["strict"]:
                strict_ok += 1
            else:
                forgiving_ok += 1
                for q in res["quirks"]:
                    quirk_counts[q] += 1

    print(f"Survey: {root_dir}")
    print(f"  XML total={total}, parsed_fully={strict_ok + forgiving_ok} (strict={strict_ok}, tinyxml_quirks={forgiving_ok}), failed={len(failures)}")
    print(f"  container_wrapped={container_count}")
    print(f"  encodings={dict(enc_counts)}")
    print(f"  eols={dict(eol_counts)}")
    if quirk_counts:
        print(f"  quirks={dict(quirk_counts)}")
    if failures:
        reasons = collections.Counter(err.split(":", 1)[0] for _, err in failures)
        print("  failures by reason:")
        for r, n in reasons.most_common():
            print(f"    {n:4d}  {r}")
        for rel, err in failures[:20]:
            print(f"    - {rel}: {err}")
    if key_files:
        print("  key files:")
        for kf in key_files:
            rel = os.path.relpath(kf["path"], root_dir)
            extra = f" LE={kf['le_u32']:#010x} BE={kf['be_u32']:#010x}" if "le_u32" in kf else ""
            print(f"    {rel}: {kf['size']} bytes, hex={kf['hex']}{extra}")


def list_xmls(root_dir: str, subdirs):
    out = {}
    for sd in subdirs:
        p = os.path.join(root_dir, sd)
        if not os.path.isdir(p):
            continue
        for dp, _, fs in os.walk(p):
            for fn in sorted(fs):
                if fn.lower().endswith(".xml"):
                    full = os.path.join(dp, fn)
                    rel = os.path.relpath(full, root_dir).replace("\\", "/")
                    out[rel] = full
    return dict(sorted(out.items()))


def build_catalog(base_data_dir: str, mod_specs):
    base_data_dir = os.path.abspath(base_data_dir)
    base_paths = list_xmls(base_data_dir, ["Specs", "Lang"])
    base_data = {}
    base_global_elems = set()
    base_global_attrs = collections.defaultdict(set)

    for rel, full in base_paths.items():
        res = parse_xml_file(full)
        schema = collect_schema(res["root"])
        res["schema"] = schema
        base_data[rel] = res
        for tag, info in schema.items():
            base_global_elems.add(tag)
            for ak in info["attrs"]:
                base_global_attrs[tag].add(ak)

    mods_report = []
    for mod_name, mod_dir in mod_specs:
        mod_dir = os.path.abspath(mod_dir)
        mpaths = list_xmls(mod_dir, ["Specs", "Lang", "Strings"])
        mdata = {}
        overrides = []
        added = []
        global_new_elems = collections.defaultdict(list)
        global_new_attrs = collections.defaultdict(list)
        per_file_new_elems = {}
        per_file_new_attrs = {}
        quirks_files = []
        non_utf16_files = []

        for rel, full in mpaths.items():
            res = parse_xml_file(full)
            schema = collect_schema(res["root"])
            res["schema"] = schema
            mdata[rel] = res
            if rel in base_data:
                overrides.append(rel)
                bs = base_data[rel]["schema"]
                extra_tags = sorted(set(schema.keys()) - set(bs.keys()))
                if extra_tags:
                    per_file_new_elems[rel] = extra_tags
                extra_attrs = []
                for t in schema:
                    if t in bs:
                        ea = sorted(set(schema[t]["attrs"].keys()) - set(bs[t]["attrs"].keys()))
                        if ea:
                            extra_attrs.append((t, ea))
                if extra_attrs:
                    per_file_new_attrs[rel] = extra_attrs
            else:
                added.append(rel)

            for tag, info in schema.items():
                if tag not in base_global_elems:
                    global_new_elems[tag].append(rel)
                for ak in info["attrs"]:
                    if ak not in base_global_attrs.get(tag, set()):
                        global_new_attrs[(tag, ak)].append(rel)

            if not res["strict"]:
                quirks_files.append((rel, res["quirks"]))
            if res["encoding"] != "utf-16-le-bom":
                non_utf16_files.append((rel, res["encoding"]))

        key_path = os.path.join(mod_dir, "e4mod.key")
        key_info = read_key_info(key_path) if os.path.isfile(key_path) else None
        mods_report.append({
            "name": mod_name,
            "dir": mod_dir,
            "files": mdata,
            "overrides": overrides,
            "added": added,
            "global_new_elems": dict(sorted(global_new_elems.items())),
            "global_new_attrs": dict(sorted(global_new_attrs.items())),
            "per_file_new_elems": per_file_new_elems,
            "per_file_new_attrs": per_file_new_attrs,
            "quirks_files": quirks_files,
            "non_utf16_files": non_utf16_files,
            "key_info": key_info,
        })

    xml_key_path = os.path.join(base_data_dir, "Specs", "xml.key")
    xml_key_info = read_key_info(xml_key_path) if os.path.isfile(xml_key_path) else None
    return base_data, mods_report, xml_key_info


def md_escape(s: str) -> str:
    return s.replace("|", "\\|").replace("\r", "\\r").replace("\n", "\\n")


def format_catalog_markdown(base_data, mods_report, xml_key_info) -> str:
    lines = []
    lines.append("## Base XML File Catalog (`Data/Specs/` and `Data/Lang/`)")
    lines.append("")
    seen_specs = set()
    for role, rels in FILE_ROLES:
        lines.append(f"### {role}")
        lines.append("")
        lines.append("| File | Purpose | Root | Distinct Child Kinds | Elements & Attributes (type = example) |")
        lines.append("|---|---|---|---|---|")
        for rel in rels:
            if rel not in base_data:
                continue
            seen_specs.add(rel)
            res = base_data[rel]
            root = res["root"]
            schema = res["schema"]
            purpose = BASE_PURPOSES.get(rel, "")
            child_kinds = ", ".join(f"`{k}`" for k in schema[root.tag]["children"]) or "—"
            elem_parts = []
            for tag, info in schema.items():
                attr_strs = []
                for ak, avals in info["attrs"].items():
                    t = infer_value_type(avals)
                    ex = truncate_example(avals[0], 32)
                    attr_strs.append(f"`{ak}`:{t}=`{md_escape(ex)}`")
                txt_str = ""
                if info["texts"]:
                    t = infer_value_type(info["texts"])
                    ex = truncate_example(info["texts"][0], 32)
                    txt_str = f" text:{t}=`{md_escape(ex)}`"
                elem_parts.append(f"`<{tag}>`(x{info['count']}) [{', '.join(attr_strs)}]{txt_str}")
            lines.append(
                f"| `{rel}` | {md_escape(purpose)} | `<{root.tag}>` | {child_kinds} | {'; '.join(elem_parts)} |"
            )
        lines.append("")

    # Any base Specs not in FILE_ROLES
    extra_specs = [r for r in sorted(base_data) if r.startswith("Specs/") and r not in seen_specs]
    if extra_specs:
        lines.append("### Other Specs")
        lines.append("")
        for rel in extra_specs:
            lines.append(f"- `{rel}` (root `<{base_data[rel]['root'].tag}>`)")
        lines.append("")

    # UI & Localization Strings (Lang/)
    lines.append("### Localization & UI Text (`Data/Lang/`)")
    lines.append("")
    lines.append("All 29 files share root `<strings>` with child `<string name=\"...\">text</string>` (`name`: string, text: string).")
    lines.append("")
    lines.append("| File | Purpose | Root | Child Kinds | Entries | Example (`name` = text) |")
    lines.append("|---|---|---|---|---:|---|")
    for rel in sorted(base_data):
        if not rel.startswith("Lang/"):
            continue
        res = base_data[rel]
        root = res["root"]
        schema = res["schema"]
        st = schema.get("string", {"count": 0, "attrs": {"name": []}, "texts": []})
        ex_name = st["attrs"].get("name", [""])[0]
        ex_val = truncate_example(st["texts"][0], 40) if st["texts"] else ""
        purpose = BASE_PURPOSES.get(rel, "Localized UI/gameplay strings.")
        lines.append(
            f"| `{rel}` | {md_escape(purpose)} | `<{root.tag}>` | `string` | {st['count']} | `{md_escape(ex_name)}` = `{md_escape(ex_val)}` |"
        )
    lines.append("")

    # Mods
    lines.append("## Mod Comparison (Overrides, Additions, and Quirks)")
    lines.append("")
    for m in mods_report:
        lines.append(f"### Mod: {m['name']}")
        lines.append("")
        lines.append(f"- Total XML files in `Specs/`, `Lang/`, `Strings/`: **{len(m['files'])}**")
        lines.append(f"- Overrides of base relative paths (**{len(m['overrides'])}**): " + ", ".join(f"`{r}`" for r in m["overrides"]))
        lines.append(f"- Added relative paths (**{len(m['added'])}**): " + ", ".join(f"`{r}`" for r in m["added"]))
        lines.append(f"- Globally mod-only element names (not in any base Specs/Lang XML): **{len(m['global_new_elems'])}**")
        lines.append(f"- Globally mod-only attribute names on existing elements: **{len(m['global_new_attrs'])}**")
        if m["per_file_new_elems"]:
            lines.append("- Overridden files importing tags from other base `fp_params_*` / `freeplayparameters.xml` variants:")
            for rel, tags in sorted(m["per_file_new_elems"].items()):
                lines.append(f"  - `{rel}` ({len(tags)} tags, e.g. {', '.join(f'`{t}`' for t in tags[:8])}{'...' if len(tags) > 8 else ''})")
        if m["non_utf16_files"]:
            lines.append("- Non-UTF-16LE-BOM files: " + ", ".join(f"`{r}` ({enc})" for r, enc in m["non_utf16_files"]))
        if m["quirks_files"]:
            lines.append("- TinyXML-quirk files: " + ", ".join(f"`{r}` ({', '.join(q)})" for r, q in m["quirks_files"]))
        lines.append("")

    # Key files
    lines.append("## `.key` Files (`xml.key` and `e4mod.key`)")
    lines.append("")
    lines.append("| Corpus | File | Size | Hex | LE u32 | BE u32 |")
    lines.append("|---|---|---:|---|---:|---:|")
    if xml_key_info:
        lines.append(f"| Base game | `Data/Specs/xml.key` | {xml_key_info['size']} | `{xml_key_info['hex']}` | `{xml_key_info['le_u32']:#010x}` | `{xml_key_info['be_u32']:#010x}` |")
    for m in mods_report:
        kf = m["key_info"]
        if kf:
            lines.append(f"| {m['name']} | `e4mod.key` | {kf['size']} | `{kf['hex']}` | `{kf['le_u32']:#010x}` | `{kf['be_u32']:#010x}` |")
        else:
            lines.append(f"| {m['name']} | `e4mod.key` | — | *(absent)* | — | — |")
    lines.append("")
    return "\n".join(lines)


def format_catalog_text(base_data, mods_report, xml_key_info) -> str:
    lines = []
    lines.append(f"Base XML files: {len(base_data)} (Specs: {sum(1 for k in base_data if k.startswith('Specs/'))}, Lang: {sum(1 for k in base_data if k.startswith('Lang/'))})")
    for role, rels in FILE_ROLES:
        lines.append(f"\n[{role}]")
        for rel in rels:
            if rel not in base_data:
                continue
            res = base_data[rel]
            root = res["root"]
            schema = res["schema"]
            child_kinds = ", ".join(schema[root.tag]["children"].keys()) or "-"
            lines.append(f"  {rel}  root=<{root.tag}>  children=[{child_kinds}]")
            lines.append(f"    purpose: {BASE_PURPOSES.get(rel, '')}")
            for tag, info in schema.items():
                attrs = []
                for ak, avals in info["attrs"].items():
                    attrs.append(f"{ak}:{infer_value_type(avals)}={truncate_example(avals[0], 32)!r}")
                txt = f" text:{infer_value_type(info['texts'])}={truncate_example(info['texts'][0], 32)!r}" if info["texts"] else ""
                lines.append(f"    <{tag}> x{info['count']} attrs=[{', '.join(attrs)}]{txt}")
    lines.append("\n[Localization & UI Text (Data/Lang/)]")
    for rel in sorted(base_data):
        if not rel.startswith("Lang/"):
            continue
        res = base_data[rel]
        st = res["schema"].get("string", {"count": 0, "attrs": {"name": []}, "texts": []})
        ex_name = st["attrs"].get("name", [""])[0]
        ex_val = truncate_example(st["texts"][0], 36) if st["texts"] else ""
        lines.append(f"  {rel:25s} root=<{res['root'].tag}> <string name=string> x{st['count']:3d}  e.g. {ex_name!r}={ex_val!r}  -- {BASE_PURPOSES.get(rel, '')}")

    for m in mods_report:
        lines.append(f"\n=== Mod: {m['name']} ({len(m['files'])} XMLs) ===")
        lines.append(f"  Overrides ({len(m['overrides'])}): {m['overrides']}")
        lines.append(f"  Added ({len(m['added'])}): {m['added']}")
        lines.append(f"  Globally mod-only elements: {len(m['global_new_elems'])} {list(m['global_new_elems'].keys())}")
        lines.append(f"  Globally mod-only attributes: {len(m['global_new_attrs'])} {list(m['global_new_attrs'].keys())}")
        if m["per_file_new_elems"]:
            lines.append(f"  Per-file tags imported from other base variants: { {k: len(v) for k, v in m['per_file_new_elems'].items()} }")
        if m["non_utf16_files"]:
            lines.append(f"  Non-UTF-16LE-BOM: {m['non_utf16_files']}")
        if m["quirks_files"]:
            lines.append(f"  TinyXML quirks: {m['quirks_files']}")

    lines.append("\n=== .key files ===")
    if xml_key_info:
        lines.append(f"  Base Data/Specs/xml.key: {xml_key_info['size']} bytes hex={xml_key_info['hex']} LE={xml_key_info['le_u32']:#010x}")
    for m in mods_report:
        kf = m["key_info"]
        if kf:
            lines.append(f"  {m['name']} e4mod.key: {kf['size']} bytes hex={kf['hex']} LE={kf['le_u32']:#010x}")
        else:
            lines.append(f"  {m['name']} e4mod.key: absent")
    return "\n".join(lines)


def main():
    args = sys.argv[1:]
    if not args or args[0] in ("-h", "--help"):
        print(__doc__)
        sys.exit(0 if args else 1)

    if args[0] == "--survey":
        if len(args) != 2:
            sys.exit("Usage: specs_catalog.py --survey <dir>")
        survey_dir(args[1])
        return

    if args[0] == "--catalog" or any(a in ("--mod", "--markdown") for a in args):
        idx = 1 if args[0] == "--catalog" else 0
        if idx >= len(args) or args[idx].startswith("--"):
            sys.exit("Usage: specs_catalog.py --catalog <base_data_dir> [--mod NAME=DIR ...] [--markdown [OUT_MD]]")
        base_dir = args[idx]
        i = idx + 1
        mods = []
        markdown_mode = False
        markdown_out = None
        while i < len(args):
            a = args[i]
            if a == "--mod":
                if i + 1 >= len(args) or "=" not in args[i + 1]:
                    sys.exit("--mod requires NAME=DIR")
                name, mdir = args[i + 1].split("=", 1)
                mods.append((name, mdir))
                i += 2
            elif a == "--markdown":
                markdown_mode = True
                if i + 1 < len(args) and not args[i + 1].startswith("--"):
                    markdown_out = args[i + 1]
                    i += 2
                else:
                    i += 1
            else:
                sys.exit(f"Unknown argument: {a}")
        base_data, mods_report, xml_key_info = build_catalog(base_dir, mods)
        out_text = (
            format_catalog_markdown(base_data, mods_report, xml_key_info)
            if markdown_mode
            else format_catalog_text(base_data, mods_report, xml_key_info)
        )
        if markdown_out:
            out_abs = os.path.abspath(markdown_out)
            ref_abs = os.path.abspath("reference")
            if out_abs == ref_abs or out_abs.startswith(ref_abs + os.sep):
                sys.exit("refusing to write into reference/")
            os.makedirs(os.path.dirname(out_abs) or ".", exist_ok=True)
            with open(out_abs, "w", encoding="utf-8") as f:
                f.write(out_text)
            print(f"Wrote Markdown catalog to {markdown_out}")
        else:
            print(out_text)
        return

    if len(args) != 1:
        print(__doc__)
        sys.exit(1)
    dump_single_file(args[0])


if __name__ == "__main__":
    main()
