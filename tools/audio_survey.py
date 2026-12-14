#!/usr/bin/env python3
"""Survey the sound files of the game and mods, and every reference to a sound.

Usage:
  python3 -I tools/audio_survey.py NAME=DIR [NAME=DIR ...]

For each corpus (a game `Data` folder or a mod folder) it reports:
  - .wav files: format tag, channels, sample rate, bits, chunk layout, loop points
    (`smpl` chunk), damaged headers, files wrapped in the compressed container;
  - .ogg files: codec (Vorbis or Opus), channels, sample rate, duration;
  - references to sound files from prototypes (.e4p, with the attribute that holds
    them), maps (.e4m Sound entities), scripts (.script) and XML specs, and how many
    of them resolve to a file (case-insensitively, through `mod:` and bare names).

Reads only; writes nothing. See docs/formats/audio.md.
"""
import collections
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import e4p_tree  # noqa: E402

CONTAINER_MAGIC = b"\xd3\xc0\x37\x13"
SOUND_RE = re.compile(r"[^\"'<>|\r\n\t]*?\.(?:wav|ogg)\b", re.IGNORECASE)


def parse_wav(data):
    """Returns a dict describing the RIFF/WAVE file, or raises ValueError."""
    if len(data) < 12 or data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise ValueError("not RIFF/WAVE")
    riff_size = struct.unpack_from("<I", data, 4)[0]
    info = {"chunks": [], "riff_size_ok": riff_size + 8 == len(data), "loops": []}
    pos = 12
    while pos + 8 <= len(data):
        cid = data[pos:pos + 4]
        size = struct.unpack_from("<I", data, pos + 4)[0]
        body = data[pos + 8:pos + 8 + size]
        info["chunks"].append(cid.decode("latin-1"))
        if cid == b"fmt ":
            if size < 16:
                raise ValueError("short fmt chunk")
            tag, ch, rate, _bps, align, bits = struct.unpack_from("<HHIIHH", body)
            info.update(tag=tag, channels=ch, rate=rate, bits=bits, align=align)
        elif cid == b"data":
            info["data_size"] = size
            info["data_truncated"] = pos + 8 + size > len(data)
        elif cid == b"smpl" and size >= 36:
            n_loops = struct.unpack_from("<I", body, 28)[0]
            for i in range(n_loops):
                off = 36 + 24 * i
                if off + 24 <= len(body):
                    _id, typ, start, end, _frac, count = struct.unpack_from("<6I", body, off)
                    info["loops"].append((typ, start, end, count))
        pos += 8 + size + (size & 1)
    if "tag" not in info:
        raise ValueError("no fmt chunk")
    if "data_size" not in info:
        raise ValueError("no data chunk")
    if pos != len(data):
        info["trailing"] = len(data) - pos
    return info


def parse_ogg(data):
    """Codec, channels, rate and length in samples of an Ogg file."""
    if data[:4] != b"OggS":
        raise ValueError("not Ogg")
    seg_count = data[26]
    body = 27 + seg_count
    packet = data[body:body + sum(data[27:27 + seg_count])]
    if packet[:7] == b"\x01vorbis":
        ch = packet[11]
        rate = struct.unpack_from("<I", packet, 12)[0]
        codec = "vorbis"
    elif packet[:8] == b"OpusHead":
        ch = packet[9]
        rate = 48000
        codec = "opus"
    else:
        raise ValueError("unknown Ogg codec")
    last = data.rfind(b"OggS")
    granule = struct.unpack_from("<q", data, last + 6)[0] if last >= 0 else 0
    return {"codec": codec, "channels": ch, "rate": rate, "samples": granule}


def e4p_sound_attrs(data):
    """(node/attr key, value) pairs of string attributes naming a sound file."""
    out = []
    try:
        _, groups = e4p_tree.parse(data)
    except (e4p_tree.ParseError, UnicodeDecodeError):
        text = data.decode("utf-16le", errors="ignore") if data[:2] == b"\xff\xfe" else ""
        return [("xml", m.group(0)) for m in SOUND_RE.finditer(text)]

    def walk(node, path):
        here = f"{path}/{node['name']}"
        for key, t, v in node["attrs"]:
            if t == 4 and SOUND_RE.fullmatch(v.strip()):
                out.append((f"{node['name']}.{key}", v))
        for g in node["groups"]:
            for child in g:
                walk(child, here)

    for g in groups:
        for n in g:
            walk(n, "")
    return out


def decode_text(data):
    if data[:2] in (b"\xff\xfe", b"\xfe\xff"):
        return data.decode("utf-16", errors="replace")
    return data.decode("latin-1")


def e4m_sounds(data):
    """Sound file names in a map: lstr16 strings that end in .wav/.ogg."""
    names = []
    for m in re.finditer(rb"(?:[\x20-\x7e]\x00){3,}", data):
        s = m.group(0).decode("utf-16le")
        if SOUND_RE.fullmatch(s):
            names.append(s)
    return names


class Index:
    """Case-insensitive file index of one or more roots, by relative path and by name."""

    def __init__(self, roots):
        self.rel = set()
        self.names = collections.defaultdict(list)
        for root in roots:
            for dp, _, fs in os.walk(root):
                for f in fs:
                    rel = os.path.relpath(os.path.join(dp, f), root).replace(os.sep, "/").lower()
                    self.rel.add(rel)
                    self.names[f.lower()].append(rel)

    def resolve(self, ref):
        r = ref.strip().replace("\\", "/").lower()
        for prefix in ("mod:", "base:", "lang:", "data/", "./"):
            if r.startswith(prefix):
                r = r[len(prefix):]
        if r in self.rel:
            return "path"
        if r.split("/")[-1] in self.names:
            return "name"
        return None


def survey(name, root, fallback_roots):
    print(f"\n## {name}: {root}")
    wav_fmt = collections.Counter()
    ogg_fmt = collections.Counter()
    chunk_sets = collections.Counter()
    problems = []
    loops = []
    containers = 0
    wav_bytes = 0
    wav_seconds = 0.0
    refs = collections.defaultdict(list)  # kind -> [(file, key, ref)]
    for dp, _, fs in os.walk(root):
        for f in fs:
            p = os.path.join(dp, f)
            ext = f.lower().rsplit(".", 1)[-1]
            if ext not in ("wav", "ogg", "e4p", "e4m", "script", "xml"):
                continue
            data = open(p, "rb").read()
            rel = os.path.relpath(p, root)
            if data[:4] == CONTAINER_MAGIC:
                containers += 1
                continue
            if ext == "wav":
                try:
                    w = parse_wav(data)
                    wav_fmt[(w["tag"], w["channels"], w["rate"], w["bits"])] += 1
                    chunk_sets[" ".join(w["chunks"])] += 1
                    wav_bytes += w["data_size"]
                    if w["align"]:
                        wav_seconds += w["data_size"] / w["align"] / max(w["rate"], 1)
                    if w["loops"]:
                        loops.append((rel, w["loops"]))
                    if not w["riff_size_ok"] or w.get("data_truncated") or w.get("trailing"):
                        problems.append((rel, f"riff_size_ok={w['riff_size_ok']} "
                                         f"truncated={w.get('data_truncated')} trailing={w.get('trailing')}"))
                except (ValueError, struct.error) as e:
                    problems.append((rel, str(e)))
            elif ext == "ogg":
                try:
                    o = parse_ogg(data)
                    ogg_fmt[(o["codec"], o["channels"], o["rate"])] += 1
                except (ValueError, struct.error, IndexError) as e:
                    problems.append((rel, str(e)))
            elif ext == "e4p":
                for key, v in e4p_sound_attrs(data):
                    refs["e4p"].append((rel, key, v))
            elif ext == "e4m":
                for v in e4m_sounds(data):
                    refs["e4m"].append((rel, "Sound", v))
            elif ext == "script":
                text = decode_text(data)
                for m in re.finditer(r"\"([^\"\n]*\.(?:wav|ogg))\"", text, re.IGNORECASE):
                    refs["script"].append((rel, "literal", m.group(1)))
            elif ext == "xml":
                text = decode_text(data)
                for m in re.finditer(r"(\w+)\s*=\s*\"([^\"]*\.(?:wav|ogg))\"", text, re.IGNORECASE):
                    refs["xml"].append((rel, m.group(1), m.group(2)))

    print("\n### WAV formats (tag, channels, rate, bits): files")
    for k, n in wav_fmt.most_common():
        print(f"  {k}: {n}")
    print(f"  total PCM data {wav_bytes / 1e6:.1f} MB, {wav_seconds / 60:.1f} min")
    print("\n### WAV chunk layouts")
    for k, n in chunk_sets.most_common(10):
        print(f"  {k}: {n}")
    print(f"\n### WAV loop points (smpl): {len(loops)} files")
    for rel, lp in loops[:10]:
        print(f"  {rel}: {lp}")
    print("\n### Ogg formats (codec, channels, rate): files")
    for k, n in ogg_fmt.most_common():
        print(f"  {k}: {n}")
    print(f"\n### Container-wrapped sound/reference files: {containers}")
    print(f"\n### Damaged or odd files: {len(problems)}")
    for rel, why in problems[:25]:
        print(f"  {rel}: {why}")

    index = Index([root] + fallback_roots)
    print("\n### References")
    for kind, items in sorted(refs.items()):
        keys = collections.Counter(k for _, k, _ in items)
        resolved = collections.Counter(index.resolve(v) for _, _, v in items)
        distinct = {v.lower() for _, _, v in items}
        print(f"  {kind}: {len(items)} references, {len(distinct)} distinct; "
              f"resolved by path {resolved['path']}, by name only {resolved['name']}, "
              f"missing {resolved[None]}")
        print(f"    keys: {keys.most_common(12)}")
        prefixes = collections.Counter(
            v.split(":")[0] + ":" if ":" in v else ("dir/" if "/" in v or "\\" in v else "bare")
            for _, _, v in items)
        print(f"    forms: {prefixes.most_common()}")
        print(f"    examples: {[v for _, _, v in items[:4]]}")
        missing = sorted({v for _, _, v in items if index.resolve(v) is None})
        if missing:
            print(f"    missing e.g.: {missing[:8]}")


def main():
    args = sys.argv[1:]
    if not args:
        print(__doc__)
        sys.exit(1)
    corpora = [a.split("=", 1) for a in args]
    base_root = corpora[0][1]
    for name, root in corpora:
        survey(name, root, [] if root == base_root else [base_root])


if __name__ == "__main__":
    main()
