#!/usr/bin/env python3
"""Read the values of the script API's enumerators from the original game's exe.

The community SDK (api/legacy/em4-script-api.json) declares most enums without
values, so tools/sdk_extract.py numbers them 0, 1, 2, ... The original engine's
CINT dictionary, compiled into Em4.exe, registers every enumerator with a
"NAME=value" string, and several enums there are bit flags (ActorType,
CommandRestriction, CommandPossibleExists): scripts combine them with `|`.

This tool scans the exe for such strings and writes the value of every
enumerator that the API model (SDK + api/legacy/em4-script-api-extra.json) knows
and whose value differs, to api/legacy/em4-enum-values.json.
tools/gen_legacy_bindings.py and tools/gen_api_doc.py apply that file.

Usage: python3 -I tools/exe_enum_values.py "<game dir>" [out.json]
It only reads the game folder.
"""

import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
MODEL_FILES = ["api/legacy/em4-script-api.json", "api/legacy/em4-script-api-extra.json"]
DEFAULT_OUT = ROOT / "api/legacy/em4-enum-values.json"


def model_enumerators():
    """Enumerator name -> (enum name, value) over the SDK model and the extras."""
    out = {}

    def walk(o):
        if isinstance(o, dict):
            if isinstance(o.get("values"), list) and "name" in o:
                for name, value in o["values"]:
                    out.setdefault(name, (o["name"], int(value)))
            for v in o.values():
                walk(v)
        elif isinstance(o, list):
            for v in o:
                walk(v)

    for f in MODEL_FILES:
        walk(json.loads((ROOT / f).read_text(encoding="utf-8")))
    return out


def exe_constants(exe_bytes):
    """Every NUL-terminated "NAME=integer" string of the exe; a name seen with two values is dropped."""
    found = {}
    clash = set()
    for m in re.finditer(rb"(?<=\x00)([A-Z][A-Z0-9_]*)=(-?[0-9]+)\x00", exe_bytes):
        name, value = m.group(1).decode("ascii"), int(m.group(2))
        if name in found and found[name] != value:
            clash.add(name)
        found[name] = value
    for name in clash:
        del found[name]
    return found, clash


def main():
    if len(sys.argv) not in (2, 3):
        raise SystemExit(__doc__)
    game = pathlib.Path(sys.argv[1])
    out_path = pathlib.Path(sys.argv[2]) if len(sys.argv) == 3 else DEFAULT_OUT
    exe = game / "Em4.exe"
    if not exe.is_file():
        raise SystemExit(f"no Em4.exe in {game}")
    constants, clash = exe_constants(exe.read_bytes())
    model = model_enumerators()
    values = {}
    for name, (enum, value) in sorted(model.items()):
        if name not in constants:
            continue
        exe_value = constants[name]
        if (exe_value - value) % (1 << 32) == 0:
            continue  # same bits (the model may spell 0x80000000 unsigned)
        values[name] = exe_value
    missing = sorted(n for n in model if n not in constants)
    doc = {
        "note": "Values of script API enumerators as the original engine registers them in its CINT "
                "dictionary (\"NAME=value\" strings in Em4.exe), where they differ from the API model "
                "(SDK + extras). Written by tools/exe_enum_values.py; applied by tools/gen_legacy_bindings.py "
                "and tools/gen_api_doc.py. Status: confirmed (read from the exe).",
        "values": values,
    }
    out_path.write_text(json.dumps(doc, indent=1) + "\n", encoding="utf-8", newline="\n")
    print(f"{len(constants)} constants in the exe, {len(model)} enumerators in the model, "
          f"{len(values)} values differ -> {out_path}")
    if missing:
        print(f"not in the exe: {', '.join(missing)}")
    if clash:
        print(f"ignored (two values in the exe): {', '.join(sorted(clash))}")


if __name__ == "__main__":
    main()
