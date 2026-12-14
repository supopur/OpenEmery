#!/usr/bin/env python3
"""Build a structured model of the Emergency 4 script API from SDK declaration pages.

Usage: python3 -I tools/sdk_extract.py <out.json> <src_dir> [<src_dir> ...]

Each <src_dir> holds either saved pages of the em-hub.de SDK lexicon (.html, one
per entry; declarations are read from the code boxes) or plain declaration files
(.script / .lib, e.g. the SDK bundled with the em4-vscode extension). Sources are
merged; duplicate functions (same scope, name and parameter types) are kept once.
The tool parses the C++ declarations and writes a JSON model:
scopes (class / struct / namespace / global), their functions (name, return
type, parameter types and defaults, qualifiers), fields, enums with resolved
values, typedefs and #defines. Comments, parameter names and formatting are
dropped: the output is a data model of the API, not a copy of the headers.
"""
import html.parser
import json
import os
import re
import sys


class CodeBoxes(html.parser.HTMLParser):
    def __init__(self):
        super().__init__()
        self.depth = 0
        self.cur = None
        self.blocks = []

    def handle_starttag(self, tag, attrs):
        cls = dict(attrs).get("class") or ""
        if self.cur is not None:
            self.depth += 1
        elif "codeBoxCode" in cls:
            self.cur, self.depth = [], 1

    def handle_endtag(self, tag):
        if self.cur is not None:
            self.depth -= 1
            if self.depth == 0:
                self.blocks.append("".join(self.cur))
                self.cur = None

    def handle_data(self, data):
        if self.cur is not None:
            self.cur.append(data)


TYPE_WORDS = {"const", "unsigned", "signed", "int", "char", "float", "double", "bool",
              "void", "long", "short", "struct", "class", "enum"}
QUALIFIERS = {"static", "virtual", "inline", "extern", "explicit"}


def strip_comments(code):
    code = re.sub(r"/\*.*?\*/", " ", code, flags=re.S)
    return re.sub(r"//[^\n]*", " ", code)


def split_top(s, sep=","):
    parts, depth, cur = [], 0, []
    for ch in s:
        if ch in "(<[":
            depth += 1
        elif ch in ")>]":
            depth -= 1
        if ch == sep and depth == 0:
            parts.append("".join(cur))
            cur = []
        else:
            cur.append(ch)
    if "".join(cur).strip():
        parts.append("".join(cur))
    return [p.strip() for p in parts if p.strip()]


def norm_type(t):
    t = re.sub(r"\s*([*&])\s*", r"\1 ", t)
    t = re.sub(r"\s+", " ", t).strip()
    return t.replace("* *", "**").rstrip()


def parse_param(p):
    default = None
    if "=" in p:
        p, default = p.split("=", 1)
        default = re.sub(r"\s+", " ", default.strip())
    p = p.strip()
    if p in ("", "void", "..."):
        return {"type": p or "void", "default": default} if p == "..." else None
    m = re.match(r"^(.*?)([A-Za-z_]\w*)\s*(\[[^\]]*\])?$", p)
    if m:
        head, last, arr = m.group(1), m.group(2), m.group(3) or ""
        head_tokens = re.findall(r"[A-Za-z_]\w*", head)
        # Drop a trailing parameter name; keep it if the whole thing is just a type.
        if head.strip() and (head_tokens or "*" in head or "&" in head) and last not in TYPE_WORDS \
                and not (len(head_tokens) == 1 and head_tokens[0] in ("const", "unsigned", "signed")
                         and "*" not in head and "&" not in head):
            return {"type": norm_type(head + arr.replace(arr, "[]" if arr else "")), "default": default}
    return {"type": norm_type(p), "default": default}


def parse_function(stmt):
    m = re.match(r"^(.*?)\b(operator\s*\S+?|~?[A-Za-z_]\w*)\s*\((.*)\)\s*(const)?\s*(=\s*0)?\s*$", stmt, re.S)
    if not m:
        return None
    head, name, params, is_const, pure = m.groups()
    if head.rstrip().endswith("~"):  # destructor: '~' lands in head because \b can't precede it
        head, name = head.rstrip()[:-1], "~" + name
    words = head.split()
    quals = [w for w in words if w in QUALIFIERS]
    ret = norm_type(" ".join(w for w in words if w not in QUALIFIERS))
    plist = [x for x in (parse_param(p) for p in split_top(params)) if x]
    fn = {"name": re.sub(r"\s+", "", name), "returns": ret or None, "params": plist}
    if quals:
        fn["qualifiers"] = quals
    if is_const:
        fn["const"] = True
    if pure:
        fn["pure_virtual"] = True
    return fn


def eval_enum_value(expr, known):
    e = expr.strip()
    for k, v in sorted(known.items(), key=lambda kv: -len(kv[0])):
        if isinstance(v, int):
            e = re.sub(rf"\b{re.escape(k)}\b", str(v), e)
    e = re.sub(r"(?<=\d)[uUlL]+\b", "", e)
    if re.fullmatch(r"[0-9xXa-fA-F\s()+\-*/|&<>~^]+", e):
        try:
            return int(eval(e, {"__builtins__": {}}, {}))  # only digits/operators reach here
        except Exception:
            pass
    return expr.strip()


class Model:
    def __init__(self):
        self.scopes = {}
        self.defines = {}

    def scope(self, kind, name, entry):
        key = f"{kind} {name}"
        s = self.scopes.setdefault(key, {"kind": kind, "name": name, "bases": [],
                                         "functions": [], "fields": [], "enums": [],
                                         "typedefs": [], "variables": [], "entries": []})
        if entry not in s["entries"]:
            s["entries"].append(entry)
        return s


def add_function(scope, fn):
    key = (fn["name"], tuple(p["type"] for p in fn["params"]))
    if all((f["name"], tuple(p["type"] for p in f["params"])) != key for f in scope["functions"]):
        scope["functions"].append(fn)


def parse_block(code, entry, model):
    for m in re.finditer(r"^\s*#\s*define\s+(\w+)\s+(.+?)\s*$", code, re.M):
        model.defines[m.group(1)] = {"value": m.group(2), "entry": entry}
    code = re.sub(r"^\s*#.*$", " ", code, flags=re.M)
    code = strip_comments(code)

    stack = [("global", "", None)]  # (kind, name, enum-state)
    buf = []
    enum_known = {}

    def cur_scope():
        for kind, name, _ in reversed(stack):
            if kind in ("class", "struct", "namespace"):
                return model.scope(kind, name, entry)
        return model.scope("global", "", entry)

    def flush_enum_items(text, enum):
        for item in split_top(text):
            if "=" in item:
                k, v = item.split("=", 1)
                k = k.strip()
                val = eval_enum_value(v, enum_known)
            else:
                k = item.strip()
                prev = enum["values"][-1][1] if enum["values"] else -1
                val = prev + 1 if isinstance(prev, int) else f"{prev} + 1"
            if re.fullmatch(r"[A-Za-z_]\w*", k):
                enum["values"].append([k, val])
                enum_known[k] = val

    def statement(stmt):
        stmt = re.sub(r"\s+", " ", stmt).strip()
        if not stmt or stmt in ("public:", "private:", "protected:"):
            return
        stmt = re.sub(r"^(public|private|protected)\s*:\s*", "", stmt)
        sc = cur_scope()
        if stmt.startswith("typedef "):
            sc["typedefs"].append(stmt[len("typedef "):])
            return
        if stmt.startswith("using "):
            sc["typedefs"].append(stmt)
            return
        if re.match(r"^(class|struct)\s+\w+$", stmt):
            return  # forward declaration
        if "(" in stmt:
            fn = parse_function(stmt)
            if fn:
                add_function(sc, fn)
                return
        words = stmt.split()
        if words and words[0] == "extern" or (sc["kind"] in ("global", "namespace") and "=" in stmt):
            sc["variables"].append(stmt.replace("extern ", ""))
            return
        sc["fields"].append(stmt)

    i = 0
    while i < len(code):
        ch = code[i]
        kind, name, enum = stack[-1]
        if ch == "{":
            head = re.sub(r"\s+", " ", "".join(buf)).strip()
            buf = []
            m = re.match(r"^(?:typedef\s+)?(class|struct|namespace|enum)\b\s*(\w*)\s*(?::\s*(.*))?$", head)
            if m:
                k, n, bases = m.groups()
                if k == "enum":
                    e = {"name": n or None, "values": []}
                    enums = cur_scope()["enums"]
                    if not (n and any(x["name"] == n for x in enums)):  # same enum on two pages
                        enums.append(e)
                    stack.append(("enum", n, e))
                else:
                    stack.append((k, n, None))
                    if bases:
                        sc = model.scope(k, n, entry)
                        for b in split_top(bases):
                            b = re.sub(r"^(public|private|protected)\s+", "", b).strip()
                            if b and b not in sc["bases"]:
                                sc["bases"].append(b)
            else:
                stack.append(("body", head, None))  # inline function body: skip
        elif ch == "}":
            if kind == "enum":
                flush_enum_items("".join(buf), enum)
            buf = []
            if len(stack) > 1:
                stack.pop()
            if kind == "body":
                fn = parse_function(name)
                if fn:
                    add_function(cur_scope(), fn)
            # swallow a trailing typedef name / semicolon after }
            m = re.match(r"\s*(\w*)\s*;", code[i + 1:])
            if m:
                i += m.end()
        elif ch == ";" and kind == "enum":
            buf.append(ch)
        elif ch == ";":
            if kind != "body":
                statement("".join(buf))
            buf = []
        else:
            buf.append(ch)
        i += 1


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        sys.exit(1)
    out, sources = sys.argv[1], sys.argv[2:]
    model = Model()
    for src, f in sorted((d, f) for d in sources for f in os.listdir(d)):
        path = os.path.join(src, f)
        if f.endswith(".html"):  # saved lexicon page: declarations are in code boxes
            entry = re.sub(r"^\d+-", "", f[:-5])
            p = CodeBoxes()
            p.feed(open(path, encoding="utf-8").read())
            blocks = p.blocks
        elif f.lower().endswith((".script", ".lib")):  # plain declaration file
            entry = os.path.splitext(f)[0].lower()
            raw = open(path, "rb").read()
            blocks = [raw.decode("utf-8-sig") if not raw.startswith(b"\xff\xfe") else raw.decode("utf-16")]
        else:
            continue
        for block in blocks:
            parse_block(block, entry, model)
    scopes = [s for s in model.scopes.values()
              if s["functions"] or s["fields"] or s["enums"] or s["variables"] or s["typedefs"] or s["bases"]]
    result = {
        "sources": [
            "em-hub.de lexicon, category SDK: https://em-hub.de/lexicon/lexicon/38-sdk/",
            "em4-vscode extension (GPL-3.0), sdk/: https://github.com/gustavo-bozzano/em4-vscode",
        ],
        "note": "Data model derived by tools/sdk_extract.py: names, types, defaults and values only.",
        "scopes": scopes,
        "defines": model.defines,
    }
    with open(out, "w", encoding="utf-8") as f:
        json.dump(result, f, indent=1, ensure_ascii=False)
    nfn = sum(len(s["functions"]) for s in scopes)
    nen = sum(len(e["values"]) for s in scopes for e in s["enums"])
    print(f"scopes {len(scopes)}, functions {nfn}, enum values {nen}, defines {len(model.defines)}")
    for s in sorted(scopes, key=lambda s: (s["kind"], s["name"])):
        print(f"  {s['kind']:9} {s['name'] or '(global)':24} fn={len(s['functions']):3} fields={len(s['fields']):2} "
              f"enums={len(s['enums'])} vals={sum(len(e['values']) for e in s['enums']):3} bases={s['bases']}")


if __name__ == "__main__":
    main()
