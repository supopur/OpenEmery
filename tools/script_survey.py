#!/usr/bin/env python3
"""Survey the legacy .script files of a game or mod: what docs/legacy/scripts.md counts.

Usage:
  python3 -I tools/script_survey.py calls     <game Data dir> [<mod dir>]
  python3 -I tools/script_survey.py commands  <game Data dir> [<mod dir>]
  python3 -I tools/script_survey.py callbacks <game Data dir> [<mod dir>]
  python3 -I tools/script_survey.py stubs     <game Data dir> [<mod dir>]
  python3 -I tools/script_survey.py mapcmds   <map.e4m>...

calls      per script: the legacy API functions it calls; '*' marks a function that is still a
           stub in our host (not in src/script/legacy_api_implemented.txt). 'A/B.F' = method F
           called through an object of class A or B (the scan cannot tell), '*.F' = many classes.
commands   per command object: the script that defines it and the prototypes whose <commands>
           list it (with a mod: the mod's prototypes and scripts; base ones not replaced count too).
callbacks  methods defined by CommandScript/MissionScript/EditorScript objects, with signatures.
stubs      stub functions ranked by the number of scripts that call them.
mapcmds    commands assigned to objects in .e4m maps.

Files in the EM4 container (mods) are unwrapped in memory. The scan works on
source text with regular expressions; counts are approximate. Nothing is written to disk.
"""
import collections
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))

BASES = ("CommandScript", "MissionScript", "EditorScript")


def read_api():
    scopes = {}
    for fn in ("api/legacy/em4-script-api.json", "api/legacy/em4-script-api-extra.json"):
        path = os.path.join(ROOT, fn)
        if not os.path.exists(path):
            continue
        data = json.load(open(path, encoding="utf-8"))
        for s in data.get("scopes", []) if isinstance(data, dict) else []:
            scopes.setdefault(s["name"], set()).update(f["name"] for f in s.get("functions", []))
    impl = set()
    for line in open(os.path.join(ROOT, "src/script/legacy_api_implemented.txt"), encoding="utf-8"):
        line = line.strip()
        if line and not line.startswith("#"):
            impl.add(line.split("(")[0].lstrip(":"))
    return scopes, impl


class Corpus:
    """The files of a game, or of a mod on top of a game (mod files replace base files by path)."""

    def __init__(self, base, mod=None):
        self.base, self.mod = base, mod
        self.files = {}  # lower-case relative path -> (root, relative path)
        for root in (base, mod):
            if not root:
                continue
            for dp, _, fs in os.walk(root):
                for f in fs:
                    rel = os.path.relpath(os.path.join(dp, f), root)
                    self.files[rel.replace("\\", "/").lower()] = (root, rel)

    def read(self, key):
        root, rel = self.files[key]
        import e4m_survey
        return e4m_survey.unwrap_container(open(os.path.join(root, rel), "rb").read())[0]

    def scripts(self):
        return sorted(k for k in self.files if k.endswith(".script"))

    def prototypes(self):
        return sorted(k for k in self.files if k.endswith(".e4p"))

    def script_text(self, key):
        data = self.read(key)
        i = data.find(b"namespace _")  # files the original already preprocessed
        if 0 < i < 4096:
            data = data[i:]
        text = data.replace(b"\0", b"").decode("latin-1")
        text = re.sub(r"//[^\n]*", "", text)
        return re.sub(r"/\*.*?\*/", "", text, flags=re.S)


def api_calls(text, scopes, impl):
    byname = collections.defaultdict(set)
    for s, fs in scopes.items():
        for f in fs:
            byname[f].add(s)
    text = re.sub(r'"(\\.|[^"\\])*"', '""', text)
    used = {}
    for m in re.finditer(r"\b([A-Za-z_]\w*)\s*::\s*([A-Za-z_]\w*)\s*\(", text):
        sc, fn = m.groups()
        if fn in scopes.get(sc, ()):
            used[f"{sc}::{fn}"] = [sc]
    for m in re.finditer(r"(?:\.|->)\s*([A-Za-z_]\w*)\s*\(", text):
        fn = m.group(1)
        if fn in byname:
            cands = sorted(byname[fn] - set(BASES)) or sorted(byname[fn])
            used[f"{'/'.join(cands) if len(cands) <= 3 else '*'}.{fn}"] = cands
    for m in re.finditer(r"(?<![\w.:>])([A-Z]\w*)\s*\(", text):
        fn = m.group(1)
        for b in BASES:
            if fn in scopes.get(b, ()) and fn != b:
                used[f"{b}::{fn}"] = [b]
    out = []
    for key, cands in sorted(used.items()):
        fn = re.split(r"::|\.", key)[-1]
        real = any(f"{c}::{fn}".lstrip(":") in impl for c in cands)
        out.append(key + ("" if real else "*"))
    return out


def objects(text):
    pat = r"\b(?:[Oo]bject|class)\s+(?:CLASS_)?(\w+)\s*:\s*(?:public\s+)?(CommandScript|MissionScript|EditorScript)\s*\{"
    for m in re.finditer(pat, text):
        i = j = m.end()
        depth = 1
        while j < len(text) and depth:
            depth += {"{": 1, "}": -1}.get(text[j], 0)
            j += 1
        yield m.group(1), m.group(2), text[i:j]


def methods(name, body):
    depth = 0
    for k, ch in enumerate(body):
        if ch == "{":
            if depth == 0:
                head = body[:k].split(";")[-1].split("}")[-1].strip()
                m = re.search(r"([\w:<>\*\s&]+?)\s*\b(\w+)\s*\(([^)]*)\)\s*(const)?\s*(:.*)?$", head, re.S)
                if m and m.group(2) not in (name, "CLASS_" + name, "if", "for", "while", "switch"):
                    params = [re.sub(r"\s*\b\w+(\s*=.*)?$", "", p.strip()).replace(" *", "*")
                              for p in m.group(3).split(",") if p.strip() and p.strip() != "void"]
                    yield f"{' '.join(m.group(1).split())} {m.group(2)}({','.join(params)})"
            depth += 1
        elif ch == "}":
            depth -= 1


def prototype_commands(corpus):
    import e4p_tree
    out = {}
    for key in corpus.prototypes():
        try:
            _, groups = e4p_tree.parse(corpus.read(key))
        except Exception:  # XML prototypes and unreadable files have no binary command list
            continue
        for node in (n for g in groups for n in g if n["name"] == "Prototype"):
            for c in (c for g in node["groups"] for c in g if c["name"] == "commands"):
                names = [v for g in c["groups"] for cc in g for k, _, v in cc["attrs"] if k == "name"]
                if names:
                    out[key] = names
    return out


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    mode = argv[1]
    if mode == "mapcmds":
        import e4m_survey
        for path in argv[2:]:
            data, _ = e4m_survey.parse_file(path)
            count, where = collections.Counter(), collections.defaultdict(set)
            for o in data.get("objects", []):
                for c in o["cmds"]:
                    count[c] += 1
                    where[c].add(o["name"] or os.path.basename(o["proto"]))
            print(f"== {path}: {sum(count.values())} command assignments")
            for c, n in count.most_common():
                print(f"  {n:4d} {c}  e.g. {', '.join(sorted(where[c])[:4])}")
        return 0
    if len(argv) < 3:
        print(__doc__)
        return 2
    corpus = Corpus(argv[2], argv[3] if len(argv) > 3 else None)
    scopes, impl = read_api()
    texts = {k: corpus.script_text(k) for k in corpus.scripts()}
    if mode == "calls":
        for k, t in texts.items():
            print(f"{k}: {' '.join(api_calls(t, scopes, impl))}")
    elif mode == "stubs":
        count = collections.Counter(f[:-1] for t in texts.values() for f in api_calls(t, scopes, impl) if f.endswith("*"))
        for f, n in count.most_common():
            print(f"{n}\t{f}")
    elif mode == "callbacks":
        sigs, where = collections.Counter(), collections.defaultdict(set)
        for k, t in texts.items():
            for name, base, body in objects(t):
                for sig in methods(name, body):
                    sigs[(base, sig)] += 1
                    where[(base, sig)].add(os.path.basename(k))
        for (base, sig), n in sorted(sigs.items(), key=lambda x: (x[0][0], -x[1])):
            print(f"{n}\t{base}: {sig}\t{', '.join(sorted(where[(base, sig)])[:4])}")
    elif mode == "commands":
        defined = {}
        for k, t in texts.items():
            for name, base, _ in objects(t):
                defined.setdefault(name.lower(), (name, k))
        listed = collections.defaultdict(set)
        for proto, names in prototype_commands(corpus).items():
            for n in names:
                listed[n.lower()].add(os.path.basename(proto)[:-4])
        for key in sorted(set(defined) | set(listed)):
            name, script = defined.get(key, (key, "-"))
            protos = sorted(listed.get(key, ()))
            print(f"{name}\t{script}\t{len(protos)}\t{', '.join(protos)}")
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
