#!/usr/bin/env python3
"""Survey the fire-related sounds of the game and mods, and who refers to them.

Usage:
  python3 -I tools/fire_sound_survey.py [--exe Em4.exe] NAME=DIR [NAME=DIR ...]

The first corpus is the base game's `Data` folder; the others are mods. For every
sound file whose path matches a fire-related keyword (fire, flames, explosions,
collapses, glass, hoses, pumps, extinguishers, steam, alarms...) it prints:
  - category, format (rate, channels, bits), length;
  - loudness (RMS and peak, dBFS) and a loop check: the level of the first and last
    50 ms against the whole file, and the jump across the seam (last sample to first
    sample) against the file's typical sample-to-sample step;
  - for mod files, whether the base game has the same relative path (an override)
    and whether the bytes are identical;
  - every reference found: string literals in scripts (container-wrapped scripts are
    unwrapped), XML attributes, prototype (.e4p) and map (.e4m) strings, and with
    --exe the sound paths among the executable's ASCII and UTF-16 strings. Printf
    patterns (`%i`, `%s`, `%.2d`...) match any file they can expand to.

Reads only; writes nothing. See docs/formats/fire-sounds.md.
"""
import collections
import math
import os
import re
import struct
import sys
import zlib

CONTAINER_MAGIC = b"\xd3\xc0\x37\x13"

# Category -> regex over the lower-case relative path (voices are skipped).
CATEGORIES = [
    ("fire", r"/fire0\d|flame|burn|crackl|smoke"),
    ("explosion", r"expl|bomb|molotov|blast|gas_?bottle"),
    ("glass", r"glas"),
    ("collapse", r"breakdown|collaps|ceiling|crash|demolition|debris|doordown|treefall|"
                 r"bridge_warning|break0|bridgecrack|klonk"),
    ("hose/water", r"hose|extinguish0|watersplash|splash|cannon|nozzle|monitor|sprink"),
    ("pump", r"pump|/pumpen/|pressure\.wav$"),
    ("extinguisher", r"fireextinguisher|powder|co2|foam"),
    ("steam/gas", r"steam|hiss|dampf|tanker|oil_fountain|decontaminate"),
    ("alarm", r"bma_|rauchmelder|alarmstufe|feuer\.wav$"),
    ("electric", r"electricity"),
]
CATEGORY_RES = [(name, re.compile(rx)) for name, rx in CATEGORIES]


def category(rel):
    r = rel.lower()
    if "/voices/" in r:
        return None
    for name, rx in CATEGORY_RES:
        if rx.search(r):
            return name
    return None


def unwrap(data):
    """The payload of a compressed-container file, or the data unchanged."""
    if data[:4] != CONTAINER_MAGIC or len(data) < 20:
        return data
    size = struct.unpack_from("<I", data, 8)[0]
    try:
        return zlib.decompressobj().decompress(data[20:], size)
    except zlib.error:
        return b""


def read_wav(data):
    """(rate, channels, bits, mono float samples in -1..1) of a PCM WAV."""
    if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise ValueError("not RIFF/WAVE")
    pos, fmt, pcm = 12, None, None
    while pos + 8 <= len(data):
        cid = data[pos:pos + 4]
        size = struct.unpack_from("<I", data, pos + 4)[0]
        body = data[pos + 8:pos + 8 + size]
        if cid == b"fmt ":
            tag, ch, rate, _bps, align, bits = struct.unpack_from("<HHIIHH", body)
            if tag == 0xFFFE and len(body) >= 26:
                tag = struct.unpack_from("<H", body, 24)[0]
            fmt = (tag, ch, rate, align, bits)
        elif cid == b"data":
            pcm = body
        pos += 8 + size + (size & 1)
    if fmt is None or pcm is None:
        raise ValueError("no fmt or data chunk")
    tag, ch, rate, align, bits = fmt
    if tag != 1 or bits not in (8, 16) or ch not in (1, 2):
        raise ValueError(f"unsupported tag {tag} bits {bits} channels {ch}")
    frames = len(pcm) // align
    if bits == 16:
        vals = struct.unpack(f"<{frames * ch}h", pcm[:frames * align])
        scale = 32768.0
    else:
        vals = [b - 128 for b in pcm[:frames * align]]
        scale = 128.0
    if ch == 2:
        mono = [(vals[2 * i] + vals[2 * i + 1]) / (2 * scale) for i in range(frames)]
    else:
        mono = [v / scale for v in vals]
    return rate, ch, bits, mono


def ogg_info(data):
    """(rate, channels, seconds) of an Ogg Vorbis file."""
    if data[:4] != b"OggS":
        raise ValueError("not Ogg")
    seg_count = data[26]
    packet = data[27 + seg_count:27 + seg_count + sum(data[27:27 + seg_count])]
    if packet[:7] != b"\x01vorbis":
        raise ValueError("not Vorbis")
    ch = packet[11]
    rate = struct.unpack_from("<I", packet, 12)[0]
    last = data.rfind(b"OggS")
    granule = struct.unpack_from("<q", data, last + 6)[0]
    return rate, ch, granule / rate if rate else 0.0


def db(x):
    return 20 * math.log10(x) if x > 1e-9 else -180.0


def rms(xs):
    return math.sqrt(sum(v * v for v in xs) / len(xs)) if xs else 0.0


def analyse(mono, rate):
    """Loudness and loop-seam figures of a mono signal."""
    n = len(mono)
    w = max(1, min(n // 4, rate // 20))  # 50 ms, at most a quarter of the file
    total = rms(mono)
    head, tail = rms(mono[:w]), rms(mono[-w:])
    steps = sorted(abs(mono[i] - mono[i - 1]) for i in range(1, n, max(1, n // 20000)))
    typical = steps[len(steps) // 2] if steps else 0.0
    seam = abs(mono[0] - mono[-1]) if n else 0.0
    return {
        "rms_db": db(total),
        "peak_db": db(max((abs(v) for v in mono), default=0.0)),
        "head_db": db(head) - db(total),
        "tail_db": db(tail) - db(total),
        "seam_ratio": seam / typical if typical > 0 else (0.0 if seam == 0 else math.inf),
    }


def loop_verdict(a):
    """'yes' when the ends are at full level and the seam is no bigger than normal steps."""
    if a["head_db"] < -12 or a["tail_db"] < -12:
        return "no (fades)"
    if a["seam_ratio"] > 8:
        return "click?"
    return "yes"


def decode_text(data):
    if data[:2] in (b"\xff\xfe", b"\xfe\xff"):
        return data.decode("utf-16", errors="replace")
    return data.decode("latin-1")


EXT_RE = re.compile(r"\.(?:wav|ogg)\b", re.IGNORECASE)
PATH_CHARS = set("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_:/\\ %.-")


def sound_literals(text):
    """Sound paths in a text: each `.wav`/`.ogg` with the path characters before it.

    Anchored on the extension and scanned backwards (at most 260 characters), so long
    runs of path characters cost linear time (a plain regex backtracks quadratically).
    """
    for m in EXT_RE.finditer(text):
        start = m.start()
        while start > 0 and m.start() - start < 260 and text[start - 1] in PATH_CHARS:
            start -= 1
        s = text[start:m.end()].strip()
        if len(s) > 4:
            yield s


def strings_of(data):
    """ASCII and UTF-16LE strings of a binary file that mention .wav or .ogg."""
    if not re.search(rb"(?i)\.(?:w\x00?a\x00?v|o\x00?g\x00?g)", data):
        return []
    out = [m.group(0).decode("latin-1") for m in re.finditer(rb"[\x20-\x7e]{5,}", data)]
    out += [m.group(0).decode("utf-16le") for m in re.finditer(rb"(?:[\x20-\x7e]\x00){5,}", data)]
    return [s for s in out if EXT_RE.search(s)]


def references(name, root):
    """[(corpus, kind, file, sound string)] found in scripts, XML, prototypes and maps."""
    refs = []
    for dp, _, fs in os.walk(root):
        for f in fs:
            ext = f.lower().rsplit(".", 1)[-1]
            if ext not in ("script", "xml", "e4p", "e4m"):
                continue
            p = os.path.join(dp, f)
            rel = os.path.relpath(p, root).replace(os.sep, "/")
            data = unwrap(open(p, "rb").read())
            if ext in ("script", "xml"):
                texts = [decode_text(data)]
            else:
                texts = strings_of(data)
            for t in texts:
                for s in sound_literals(t):
                    refs.append((name, ext, rel, s))
    return refs


def ref_regex(ref):
    """A regex over lower-case relative paths that the reference can name."""
    r = ref.strip().replace("\\", "/").lower()
    r = re.sub(r"^(mod|base|lang):/?", "", r).lstrip("/")
    parts = re.split(r"(%[-0-9.]*[a-z])", r)
    rx = "".join("[^/]*" if p.startswith("%") else re.escape(p) for p in parts)
    if "/" not in r:  # bare name (map sounds, spec XML): any folder
        rx = "(?:.*/)?" + rx
    return re.compile(rx)


def main():
    args = sys.argv[1:]
    exe = None
    if args[:1] == ["--exe"] and len(args) > 1:
        exe, args = args[1], args[2:]
    if not args:
        print(__doc__)
        sys.exit(1)
    corpora = [a.split("=", 1) for a in args]
    base_name, base_root = corpora[0]

    base_files = {}
    for dp, _, fs in os.walk(base_root):
        for f in fs:
            rel = os.path.relpath(os.path.join(dp, f), base_root).replace(os.sep, "/")
            base_files[rel.lower()] = os.path.join(dp, f)

    refs = []
    for name, root in corpora:
        refs += references(name, root)
    if exe:
        data = open(exe, "rb").read()
        for s in strings_of(data):
            for lit in sound_literals(s):
                refs.append(("exe", "exe", os.path.basename(exe), lit))
    refs = list(dict.fromkeys(refs))
    regex_of = {s: ref_regex(s) for s in {r[3] for r in refs}}
    compiled = [(r, regex_of[r[3]]) for r in refs]

    for name, root in corpora:
        print(f"\n## {name}: {root}\n")
        print("| Category | Path | Format | Length | RMS/peak dBFS | head/tail dB | seam | Loop? "
              "| Override | Referenced by |")
        print("|---|---|---|---|---|---|---|---|---|---|")
        rows = []
        for dp, _, fs in os.walk(root):
            for f in fs:
                if f.lower().rsplit(".", 1)[-1] not in ("wav", "ogg"):
                    continue
                p = os.path.join(dp, f)
                rel = os.path.relpath(p, root).replace(os.sep, "/")
                cat = category(rel)
                if cat:
                    rows.append((cat, rel, p))
        order = {c: i for i, (c, _) in enumerate(CATEGORIES)}
        for cat, rel, p in sorted(rows, key=lambda r: (order[r[0]], r[1].lower())):
            data = unwrap(open(p, "rb").read())
            try:
                if rel.lower().endswith(".ogg"):
                    rate, ch, secs = ogg_info(data)
                    fmt, level, ends, seam, loop = f"Ogg {rate} Hz {ch} ch", "", "", "", "?"
                else:
                    rate, ch, bits, mono = read_wav(data)
                    secs = len(mono) / rate
                    a = analyse(mono, rate)
                    fmt = f"{rate} Hz {'stereo' if ch == 2 else 'mono'} {bits}-bit"
                    level = f"{a['rms_db']:.0f} / {a['peak_db']:.0f}"
                    ends = f"{a['head_db']:+.0f} / {a['tail_db']:+.0f}"
                    seam = f"{a['seam_ratio']:.1f}"
                    loop = loop_verdict(a)
            except (ValueError, struct.error) as e:
                fmt, secs, level, ends, seam, loop = f"error: {e}", 0.0, "", "", "", "?"
            override = ""
            if name != base_name:
                bp = base_files.get(rel.lower())
                if bp:
                    same = open(bp, "rb").read() == open(p, "rb").read()
                    override = "same as base" if same else "replaces base"
                else:
                    override = "new"
            users = collections.OrderedDict()
            for (corpus, kind, file, s), rx in compiled:
                # A mod sees its own files and the base game's; the executable sees all.
                visible = corpus in (name, "exe") or name == base_name
                if visible and rx.fullmatch(rel.lower()):
                    users[f"{corpus}:{kind}:{file}"] = None
            used = "; ".join(list(users)[:4]) + (f" (+{len(users) - 4})" if len(users) > 4 else "")
            print(f"| {cat} | {rel} | {fmt} | {secs:.2f} s | {level} | {ends} | {seam} | {loop} "
                  f"| {override} | {used or '—'} |")

    print("\n## Fire-related references that resolve to no file\n")
    rels = {}
    for cname, root in corpora:
        rels[cname] = set()
        for dp, _, fs in os.walk(root):
            for f in fs:
                rels[cname].add(os.path.relpath(os.path.join(dp, f), root).replace(os.sep, "/").lower())
    every = set().union(*rels.values())
    seen = set()
    for (corpus, kind, file, s), rx in compiled:
        if not category("/" + s.replace("\\", "/")) or (corpus, s.lower()) in seen:
            continue
        seen.add((corpus, s.lower()))
        pool = every if corpus == "exe" else rels[corpus] | rels[base_name]
        if not any(rx.fullmatch(r) for r in pool):
            print(f"- {s} ({corpus}:{kind}:{file})")

if __name__ == "__main__":
    main()
