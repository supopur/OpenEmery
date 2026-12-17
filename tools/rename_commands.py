#!/usr/bin/env python3
"""Rename script commands in bulk across a mod folder.

Usage:
  python3 -I tools/rename_commands.py <mod dir> [--map old=new[,old=new...]]
          [--drop name[,name...]] [--dry-run] [--scripts] [--strings] [--backup <dir>]

Always renamed:
  prototypes  the <commands> list of .e4p and .e3p files (binary and XML form)
  maps        the commands assigned to objects in .e4m files
With --scripts:
  string literals naming a command in calls such as AssignCommand, HasCommand,
  Game::ExecuteCommand and PushActionExecuteCommand, also through a char constant of the
  same file (`const char ARREST[] = "Arrest"; ... AssignCommand(ARREST)`)
With --strings:
  values of the <vehicle>_ac_<n> and _rc_<n> strings (commands the mod's scripts assign and
  remove) and the button label keys in command.xml

--drop removes a command that no longer exists (its script is gone) from the command lists of
maps. The command lists of prototypes cannot be shortened by this tool: a prototype that holds a
dropped name makes the run refuse. Scripts and strings are never edited for a dropped name: its
uses are listed under "not changed" (calls to it must be removed by hand).

Whole names only, matched without case (as the engine looks commands up). Everything else
that equals an old name (other literals, script objects, other strings) is listed under
"not changed" and left alone; names built at run time (snprintf) cannot be found at all.

Without --dry-run every changed file is first copied to the backup folder (default:
<mod dir>/../.backups/<mod name>/rename-<time>/). Binary files keep every other byte. If any
file cannot be parsed, or a change cannot be written safely, nothing is written at all.
"""
import argparse
import collections
import datetime
import os
import re
import shutil
import struct
import sys
import xml.etree.ElementTree as ET

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import e4m_survey  # noqa: E402
import e4p_tree  # noqa: E402

# Script functions that take a command name, with the index of that argument.
CALLS = {
    "AssignCommand": 0,
    "RemoveCommand": 0,
    "HasCommand": 0,
    "EnableCommand": 0,
    "IsCommandEnabled": 0,
    "ExecuteCommand": 0,
    "PushActionExecuteCommand": 1,
    "SetCurrentCommand": 0,
    "IsCurrentCommand": 0,
    "BlinkPopupMenuCommand": 0,
}


DROP = ""  # the "new name" of a dropped command in the mapping


class Refuse(Exception):
    """A file that cannot be parsed or cannot be changed safely."""


class Result:
    """What one file needs: the new bytes (or None) and the lines to report."""

    def __init__(self, path, kind):
        self.path, self.kind = path, kind
        self.data = None
        self.changes = []  # (where, old as written, new)
        self.left = []  # (where, name as written, why not changed)
        self.warnings = []


# ---------------------------------------------------------------------------- text files


def decode_text(data):
    """(prefix bytes, codec, text) such that prefix + text.encode(codec) == data."""
    for bom, codec in ((b"\xff\xfe", "utf-16-le"), (b"\xfe\xff", "utf-16-be"), (b"\xef\xbb\xbf", "latin-1")):
        if data.startswith(bom):
            break
    else:
        bom, codec = b"", "latin-1"
    try:
        text = data[len(bom):].decode(codec)
    except UnicodeDecodeError as e:
        raise Refuse(f"cannot decode: {e}")
    if bom + text.encode(codec) != data:
        raise Refuse("text does not encode back to the same bytes")
    return bom, codec, text


def mentions(data, mapping):
    """True if any old name occurs anywhere in a text file (a cheap filter)."""
    if data[:2] in (b"\xff\xfe", b"\xfe\xff"):
        text = data.decode("utf-16", "replace")
    else:
        text = data.decode("latin-1")
    text = text.lower()
    return any(old in text for old in mapping)


def splice(text, edits):
    """Apply (start, end, replacement) edits; works on str and bytes."""
    out, last = [], 0
    for start, end, new in sorted(edits):
        out.append(text[last:start])
        out.append(new)
        last = end
    out.append(text[last:])
    return text[:0].join(out)


def blank(text, pattern):
    """text with every match replaced by spaces of the same length."""
    return re.sub(pattern, lambda m: re.sub(r"[^\n]", " ", m.group(0)), text, flags=re.S)


def line_of(text, pos):
    return text.count("\n", 0, pos) + 1


def check_duplicates(result, where, before, after):
    """Warn when a command list holds a name twice only because of the rename."""
    old = collections.Counter(n.lower() for n in before)
    new = collections.Counter(n.lower() for n in after)
    for name, count in new.items():
        if count > 1 and old[name] < count:
            result.warnings.append(f"{result.path}: {where}: '{name}' is now listed {count} times")


def rename_list(result, where, names, mapping):
    """The new names for a command list, recording the changes."""
    out = []
    for name in names:
        new = mapping.get(name.lower())
        if new is None or new == name:
            out.append(name)
        elif new == DROP:
            result.changes.append((where, str(name), "(removed)"))
        else:
            out.append(new)
            result.changes.append((where, str(name), new))
    check_duplicates(result, where, names, out)
    return out


# ---------------------------------------------------------------------------- prototypes


class _Str(str):
    span = (0, 0)


class _SpanReader(e4p_tree.Reader):
    """Remembers where each string was read from."""

    def lstr(self):
        start = self.i
        value = _Str(super().lstr())
        value.span = (start, self.i)
        return value


def parse_binary_prototype(data):
    """The command name strings of a binary prototype, each with its span."""
    r = _SpanReader(data)
    try:
        r.lstr()
        groups = e4p_tree.read_groups(r, 0)
    except (e4p_tree.ParseError, UnicodeDecodeError, RecursionError, struct.error) as e:
        raise Refuse(f"bad binary prototype: {e}")
    if r.i != len(data):
        raise Refuse(f"bad binary prototype: {len(data) - r.i} trailing bytes")

    def children(node):
        return [c for g in node["groups"] for c in g]

    names = []
    stack = [n for g in groups for n in g]
    while stack:
        node = stack.pop()
        if node["name"].lower() == "commands":
            for command in children(node):
                if command["name"].lower() != "command":
                    continue
                for key, kind, value in command["attrs"]:
                    if key.lower() == "name" and kind == 4:
                        names.append(value)
        else:
            stack.extend(children(node))
    return sorted(names, key=lambda n: n.span)


def binary_prototype(result, data, mapping):
    names = parse_binary_prototype(data)
    refuse_drop(names, mapping)
    new_names = rename_list(result, "commands", names, mapping)
    edits = []
    for old, new in zip(names, new_names):
        if str(old) != new:
            encoded = new.encode("utf-16-le")
            edits.append((old.span[0], old.span[1], struct.pack("<I", len(encoded) // 2) + encoded))
    if edits:
        out = splice(data, edits)
        if [str(n) for n in parse_binary_prototype(out)] != new_names:
            raise Refuse("rewritten prototype does not read back")
        return out
    return None


def xml_prototype(result, data, mapping):
    if not mentions(data, mapping):
        return None
    bom, codec, text = decode_text(data)
    try:
        root = ET.fromstring(re.sub(r"^\s*<\?xml.*?\?>", "", text, flags=re.S).strip())
    except (ET.ParseError, ValueError) as e:
        raise Refuse(f"bad XML prototype: {e}")
    expected = [
        value
        for node in root.iter()
        if node.tag.lower() == "commands"
        for command in node
        if command.tag.lower() == "command"
        for key, value in command.attrib.items()
        if key.lower() == "name"
    ]
    code = blank(text, r"<!--.*?-->")
    spans = []
    for block in re.finditer(r"(?i)<commands\b[^>]*?(?<!/)>(.*?)</commands\s*>", code, re.S):
        for m in re.finditer(r"""(?i)<command\b[^>]*?\sname\s*=\s*(["'])(.*?)\1""", block.group(1), re.S):
            spans.append((block.start(1) + m.start(2), block.start(1) + m.end(2)))
    names = [text[a:b] for a, b in spans]
    if names != expected:
        raise Refuse("XML prototype: the command list cannot be located reliably")
    refuse_drop(names, mapping)
    new_names = rename_list(result, "commands", names, mapping)
    edits = [(a, b, new) for (a, b), old, new in zip(spans, names, new_names) if old != new]
    return bom + splice(text, edits).encode(codec) if edits else None


def refuse_drop(names, mapping):
    for name in names:
        if mapping.get(name.lower()) == DROP:
            raise Refuse(f"the prototype lists '{name}', which --drop cannot remove from a prototype")


def prototype(result, raw, mapping):
    data, wrapped = unwrap(raw)
    if data[:2] in (b"\xff\xfe", b"\xfe\xff") or b"\0" not in data[:8]:
        out = xml_prototype(result, data, mapping)
    else:
        out = binary_prototype(result, data, mapping)
    return writable(out, wrapped)


def unwrap(raw):
    try:
        return e4m_survey.unwrap_container(raw)
    except Exception as e:  # zlib.error
        raise Refuse(f"bad compressed container: {e}")


def writable(out, wrapped):
    if out is not None and wrapped:
        raise Refuse("needs a change but is inside the compressed container, which is not written")
    return out


# ---------------------------------------------------------------------------- maps


def parse_map(data):
    try:
        return e4m_survey.parse_e4m(data)
    except (e4m_survey.ParseError, UnicodeDecodeError, struct.error) as e:
        raise Refuse(f"bad map: {e}")


def map_file(result, raw, mapping):
    data, wrapped = unwrap(raw)
    parsed = parse_map(data)
    edits, expected = [], []
    for obj in parsed.get("objects", []):
        where = f"object {obj['aid']} '{obj['name']}' ({obj['proto'].rsplit('/', 1)[-1]})"
        new_names = rename_list(result, where, obj["cmds"], mapping)
        expected.append(new_names)
        dropped = [(s, e) for (s, e), old in zip(obj["cmd_spans"], obj["cmds"]) if mapping.get(old.lower()) == DROP]
        kept = [(span, old) for span, old in zip(obj["cmd_spans"], obj["cmds"]) if mapping.get(old.lower()) != DROP]
        for ((start, end), old), new in zip(kept, new_names):
            if old != new:
                encoded = new.encode("latin-1")
                edits.append((start, end, struct.pack("<I", len(encoded)) + encoded + b"\0"))
        if dropped:
            for start, end in dropped:
                edits.append((start, end, b""))
            at = obj["cmd_count_at"]
            edits.append((at, at + 4, struct.pack("<I", len(new_names))))
    if not edits:
        return None
    out = splice(data, edits)
    if [o["cmds"] for o in parse_map(out)["objects"]] != expected:
        raise Refuse("rewritten map does not read back")
    return writable(out, wrapped)


# ---------------------------------------------------------------------------- scripts

TOKEN = re.compile(
    r"""(?P<comment>//[^\n]*|/\*.*?\*/)
      | (?P<string>"(?:\\.|[^"\\\n])*")
      | (?P<char>'(?:\\.|[^'\\\n])*')
      | (?P<bad>/\*|")
      | (?P<ident>[A-Za-z_]\w*)
      | (?P<punct>[()\[\]{},])
      | (?P<other>\d[\w.]*|/|[^\sA-Za-z_0-9"'/()\[\]{},]+)
    """,
    re.S | re.X,
)

DEFINITION = re.compile(r"\b(?:object\s+(\w+)\s*:|class\s+(\w+)\s*:\s*(?:public\s+)?CommandScript\b)")


def script_definitions(text):
    """(name, line) of every object (or CommandScript class) a script declares."""
    code = blank(text, r"""//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*\"""")
    return [(m.group(1) or m.group(2), line_of(code, m.start())) for m in DEFINITION.finditer(code)]


# `char NAME[] = ` or `char *NAME = ` just before a literal.
CONSTANT = re.compile(r"\bchar\b\s*\*?\s*(\w+)\s*(?:\[\s*\w*\s*\])?\s*=\s*$")


def script_literals(text):
    """(start, end, value, function) of every string literal. function is the command call the
    literal names a command for, directly or as a char constant of this file, or None."""
    stack, previous = [], None  # open brackets: [function name or None, argument index, bracket]
    literals, constants = [], {}

    def command_call():
        # Plain parentheses (grouping, casts) do not hide the call around them.
        for name, argument, bracket in reversed(stack):
            if name is None and bracket == "(":
                continue
            return name if CALLS.get(name) == argument else None
        return None

    for m in TOKEN.finditer(text):
        kind, token = m.lastgroup, m.group(0)
        if kind == "comment":
            continue
        if kind == "bad":
            raise Refuse(f"unterminated string or comment in line {line_of(text, m.start())}")
        if kind == "string":
            literals.append((m.start() + 1, m.end() - 1, token[1:-1], command_call()))
        elif kind == "ident":
            call = command_call()
            if call:
                constants.setdefault(token, call)
        elif kind == "punct":
            if token in "([{":
                stack.append([previous if token == "(" else None, 0, token])
            elif token == ",":
                if stack:
                    stack[-1][1] += 1
            elif stack:
                stack.pop()
        previous = token if kind == "ident" else None
    for start, end, value, call in literals:
        if call is None:
            constant = CONSTANT.search(text, max(0, start - 120), start - 1)
            if constant:
                call = constants.get(constant.group(1))
        yield start, end, value, call


def script_file(result, raw, mapping, edit):
    if not mentions(raw, mapping) and not mentions(unwrap(raw)[0], mapping):
        return None
    data, wrapped = unwrap(raw)
    bom, codec, text = decode_text(data)
    edits = []
    try:
        literals = list(script_literals(text))
    except Refuse as e:
        if edit:
            raise
        result.warnings.append(f"{result.path}: not scanned: {e}")
        return None
    for start, end, value, call in literals:
        new = mapping.get(value.lower())
        if new is None or new == value:
            continue
        where = f"line {line_of(text, start)}"
        if new == DROP:
            result.left.append((where, value, "dropped command: remove the use by hand"))
        elif call is None:
            result.left.append((where, value, "string outside a known command call"))
        elif not edit:
            result.left.append((where, value, f"{call}: rename with --scripts"))
        else:
            edits.append((start, end, new))
            result.changes.append((f"{where}, {call}", value, new))
    for name, line in script_definitions(text):
        if name.lower() in mapping and mapping[name.lower()] not in (name, DROP):
            result.left.append((f"line {line}", name, "script object declared under the old name"))
    if not edits:
        return None
    if re.search(rb"\bnamespace _", data[:4096]) or (codec == "latin-1" and b"\0" in data):
        raise Refuse("needs a change but the original engine already preprocessed it")
    return writable(bom + splice(text, edits).encode(codec), wrapped)


# ---------------------------------------------------------------------------- strings

STRING = re.compile(r"""<string\s+name\s*=\s*"(?P<key>[^"]*)"\s*(?<!/)>(?P<value>[^<]*)</string>""")
LIST_KEY = re.compile(r"(?i)_(ac|rc)_\d+$")


def strings_file(result, raw, mapping, edit):
    data, wrapped = unwrap(raw)
    if not mentions(data, mapping):
        return None
    bom, codec, text = decode_text(data)
    code = blank(text, r"<!--.*?-->")
    matches = list(STRING.finditer(code))
    keys = {m.group("key").lower() for m in matches}
    labels = os.path.basename(result.path).lower() == "command.xml"
    edits = []
    for m in matches:
        for group in ("key", "value"):
            found = m.group(group).strip()
            new = mapping.get(found.lower())
            if new is None or new == found:
                continue
            start = m.start(group) + m.group(group).index(found)
            where = f"line {line_of(text, start)} ('{m.group('key')}')"
            command_list = group == "value" and LIST_KEY.search(m.group("key"))
            label = group == "key" and labels
            if new == DROP:
                result.left.append((where, found, "dropped command: remove the string by hand"))
            elif not (command_list or label):
                result.left.append((where, found, f"string {group} that may not mean the command"))
            elif label and new.lower() in keys and new.lower() != found.lower():
                result.left.append((where, found, f"a label '{new}' already exists"))
            elif not edit:
                result.left.append((where, found, "rename with --strings"))
            else:
                edits.append((start, start + len(found), new))
                result.changes.append((where, found, new))
    return writable(bom + splice(text, edits).encode(codec), wrapped) if edits else None


# ---------------------------------------------------------------------------- the run


def parse_mapping(items, drops=()):
    mapping = {}
    for item in ",".join(drops).split(","):
        item = item.strip()
        if not item:
            continue
        if not re.fullmatch(r"[A-Za-z_]\w*", item, re.A):
            raise ValueError(f"--drop needs command names (letters, digits, _): '{item}'")
        if item.lower() in mapping:
            raise ValueError(f"--drop lists '{item}' twice")
        mapping[item.lower()] = DROP
    for item in ",".join(items).split(","):
        item = item.strip()
        if not item:
            continue
        old, sep, new = (part.strip() for part in item.partition("="))
        if not sep or not re.fullmatch(r"[A-Za-z_]\w*", old, re.A) or not re.fullmatch(r"[A-Za-z_]\w*", new, re.A):
            raise ValueError(f"--map needs old=new with command names (letters, digits, _): '{item}'")
        if old.lower() in mapping:
            raise ValueError(f"'{old}' is renamed or dropped twice")
        mapping[old.lower()] = new
    if not mapping:
        raise ValueError("--map and --drop are empty")
    return mapping


def mod_files(mod):
    for folder, dirs, files in os.walk(mod):
        dirs[:] = sorted(d for d in dirs if not d.startswith("."))
        for name in sorted(files):
            if not name.startswith("."):
                yield os.path.join(folder, name)


KINDS = {".e4p": "prototype", ".e3p": "prototype", ".e4m": "map", ".script": "script", ".xml": "strings"}


def scan(mod, mapping, scripts, strings):
    """Every file's Result, the errors, and the names the mod's scripts declare."""
    results, errors, defined = [], [], set()
    for path in mod_files(mod):
        kind = KINDS.get(os.path.splitext(path)[1].lower())
        # *.e4p.xml are community text exports of prototypes; the game does not read them.
        if kind is None or path.lower().endswith(".e4p.xml"):
            continue
        rel = os.path.relpath(path, mod).replace(os.sep, "/")
        result = Result(rel, kind)
        try:
            with open(path, "rb") as f:
                raw = f.read()
            if kind == "prototype":
                result.data = prototype(result, raw, mapping)
            elif kind == "map":
                result.data = map_file(result, raw, mapping)
            elif kind == "script":
                text = unwrap(raw)[0].decode("latin-1")
                defined.update(name.lower() for name, _ in script_definitions(text))
                result.data = script_file(result, raw, mapping, scripts)
            else:
                result.data = strings_file(result, raw, mapping, strings)
            if result.data is not None and os.path.islink(path):
                raise Refuse("needs a change but is a symbolic link")
        except (Refuse, OSError) as e:
            errors.append(f"{rel}: {e}")
            continue
        if result.changes or result.left or result.warnings:
            results.append(result)
    return results, errors, defined


def report(results, mapping, defined):
    for result in results:
        for where, old, new in result.changes:
            print(f"change   {result.path}: {where}: {old} -> {new}")
    for result in results:
        for where, name, why in result.left:
            print(f"left     {result.path}: {where}: {name} ({why})")
    for result in results:
        for warning in result.warnings:
            print(f"warning  {warning}")
    changed = collections.Counter(c[1].lower() for r in results for c in r.changes)
    left = collections.Counter(n.lower() for r in results for _, n, _ in r.left)
    for old, new in mapping.items():
        if not changed[old] and not left[old]:
            print(f"warning  '{old}' was found nowhere")
        if new != DROP and new.lower() not in defined:
            print(f"warning  no script object '{new}' in this mod (fine if the base game defines it)")
    print("\nsummary")
    for old, new in mapping.items():
        print(f"  {old} -> {new if new != DROP else '(dropped)'}: {changed[old]} changes, {left[old]} left")
    files = collections.Counter(r.kind for r in results if r.changes)
    changes = collections.Counter(r.kind for r in results for _ in r.changes)
    for kind in ("prototype", "map", "script", "strings"):
        print(f"  {kind:9s} {changes[kind]:6d} changes in {files[kind]} files")


def write(mod, results, backup):
    changed = [r for r in results if r.data is not None]
    for r in changed:
        target = os.path.join(backup, r.path)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        if os.path.exists(target):
            raise Refuse(f"backup file already exists: {target}")
        shutil.copy2(os.path.join(mod, r.path), target)
    for r in changed:
        path = os.path.join(mod, r.path)
        temp = path + ".rename-tmp"
        with open(temp, "xb") as f:
            f.write(r.data)
        shutil.copymode(path, temp)
        os.replace(temp, path)
    return len(changed)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("mod", help="mod folder")
    parser.add_argument("--map", action="append", default=[], metavar="old=new[,old=new]")
    parser.add_argument("--drop", action="append", default=[], metavar="name[,name]",
                        help="remove commands that no longer exist from the maps' command lists")
    parser.add_argument("--dry-run", action="store_true", help="report only, write nothing")
    parser.add_argument("--scripts", action="store_true", help="also rename in .script files")
    parser.add_argument("--strings", action="store_true", help="also rename in string tables")
    parser.add_argument("--backup", help="backup folder, outside the mod")
    args = parser.parse_args(argv)
    try:
        mapping = parse_mapping(args.map, args.drop)
    except ValueError as e:
        parser.error(str(e))
    mod = os.path.realpath(args.mod)
    if not os.path.isdir(mod):
        parser.error(f"not a folder: {args.mod}")
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S-%f")
    backup = os.path.realpath(
        args.backup or os.path.join(os.path.dirname(mod), ".backups", os.path.basename(mod), "rename-" + stamp))
    if os.path.commonpath([mod, backup]) == mod:
        parser.error("the backup folder must be outside the mod folder")

    results, errors, defined = scan(mod, mapping, args.scripts, args.strings)
    if errors:
        for error in errors:
            print(f"error    {error}", file=sys.stderr)
        print(f"refused: {len(errors)} files cannot be handled; nothing written", file=sys.stderr)
        return 2
    report(results, mapping, defined)
    if args.dry_run:
        print("\ndry run: nothing written")
        return 0
    try:
        count = write(mod, results, backup)
    except (Refuse, OSError) as e:
        print(f"error    writing: {e}\n         originals copied so far are in {backup}", file=sys.stderr)
        return 2
    print(f"\n{count} files written" + (f"; originals in {backup}" if count else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
