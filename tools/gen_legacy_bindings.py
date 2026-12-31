#!/usr/bin/env python3
"""Generate the bindings of the legacy (Emergency 4) script API.

Reads the API model `api/legacy/em4-script-api.json` (from the community SDK)
and `api/legacy/em4-script-api-extra.json` (names the scripts use that the SDK
lacks), takes enumerator values from `api/legacy/em4-enum-values.json` (read
from Em4.exe by tools/exe_enum_values.py), and writes into `src/script/generated/`:

- `legacy_api.hpp`        C++ declarations of every class, namespace, function,
                          enum and variable, in namespace `oe::legacy_api`. Free
                          of CINT; this is what the engine implements.
- `legacy_api_stubs.cpp`  A neutral definition of every function that has no
                          real implementation yet (nothing happens, the return
                          value is 0, false, "", nullptr or a default object).
- `legacy_api_table.cpp`  One entry per API function (scope, name, signature,
                          implemented or stub) and the per-function call counters.
- `legacy_api_dict.cpp`   The CINT dictionary: interface stubs and the setup
                          functions that register the API with the interpreter,
                          in the format CINT's own generator (makecint) writes.
                          Every interface stub counts the call, checks `this`
                          for null, and formats variadic arguments itself (D-009).
- `legacy_api_vm.cpp`     The same API as tables and call functions for the script engine
                          (src/script/src/vm.hpp, D-197).

Functions listed in `src/script/legacy_api_implemented.txt` (one key per line,
as `Scope::Name(param types)`; see the table for the exact keys) get no stub:
their definitions live in hand-written files under `src/script/src/api/`.

Usage: python3 -I tools/gen_legacy_bindings.py   (run from the repository root)
The output is committed, so building needs no Python.
"""

import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT = ROOT / "src/script/generated"
NS = "::oe::legacy_api"

# Values that the SDK names without giving them.
CONST_VALUES = {
    # RAND_MAX of the Microsoft C runtime the original was built with (likely: Math::rand
    # wraps the C rand(); scripts divide by RANDMAX to get [0, 1]).
    ("Math", "RANDMAX"): "32767",
}

PRIM = {
    "void": "y", "bool": "g", "char": "c", "unsigned char": "b", "short": "s",
    "unsigned short": "r", "int": "i", "unsigned int": "h", "long": "l",
    "unsigned long": "k", "float": "f", "double": "d",
}
REF_ACCESSOR = {
    "int": "G__Intref", "unsigned int": "G__UIntref", "float": "G__Floatref",
    "double": "G__Doubleref", "bool": "G__Boolref", "char": "G__Charref",
    "unsigned char": "G__UCharref", "short": "G__Shortref",
    "unsigned short": "G__UShortref", "long": "G__Longref", "unsigned long": "G__ULongref",
}
TAG_CHAR = {"class": 99, "struct": 115, "union": 117, "namespace": 110, "enum": 101}


def enum_cint_value(v):
    """CINT keeps enumerators in an int: wrap values beyond its range like a 32-bit int."""
    v = int(v)
    return v - (1 << 32) if v > 0x7FFFFFFF else v


def enum_cpp_value(v):
    """An enumerator's value as C++ source; INT_MIN cannot be written as one literal."""
    v = int(v)
    return "(-2147483647 - 1)" if v == -(1 << 31) else str(v)


def apply_enum_values(api, values):
    """Replace enumerator values by those of api/legacy/em4-enum-values.json (read from Em4.exe)."""
    left = dict(values)
    for s in api.scopes:
        for e in s["enums"]:
            e["values"] = [[n, left.pop(n, v)] for n, v in e["values"]]
    if left:
        raise SystemExit(f"em4-enum-values.json names unknown enumerators: {sorted(left)}")


def enum_underlying(e):
    return " : unsigned int" if any(int(v) > 0x7FFFFFFF for _, v in e["values"]) else ""


def cint_hash(name):
    return sum(name.encode())


class Type:
    """A parsed C++ type from the model: [const] base [*...] [&]."""

    def __init__(self, text):
        self.text = text
        t = text.strip()
        self.ref = t.endswith("&")
        t = t.rstrip("&").strip()
        self.ptr = 0
        while t.endswith("*"):
            self.ptr += 1
            t = t[:-1].strip()
        self.const = False
        if t.startswith("const "):
            self.const = True
            t = t[6:].strip()
        if t.startswith("class "):
            t = t[6:].strip()
        self.base = t

    def is_void(self):
        return self.base == "void" and self.ptr == 0 and not self.ref


class Api:
    def __init__(self, *sources):
        self.scopes = []  # dicts: kind, name, bases, functions, fields, enums, variables
        by_name = {}
        for src in sources:
            for s in src["scopes"]:
                kind = s["kind"]
                key = (s["name"],)
                if key in by_name:
                    dst = by_name[key]
                else:
                    dst = {"kind": kind, "name": s["name"], "bases": [], "functions": [],
                           "fields": [], "enums": [], "variables": [], "typedefs": []}
                    by_name[key] = dst
                    self.scopes.append(dst)
                for b in s.get("bases", []):
                    if b not in dst["bases"]:
                        dst["bases"].append(b)
                seen = {self.fkey(dst["name"], f) for f in dst["functions"]}
                for f in s.get("functions", []):
                    if self.fkey(dst["name"], f) not in seen:
                        dst["functions"].append(f)
                        seen.add(self.fkey(dst["name"], f))
                for fld in s.get("fields", []):
                    if fld not in dst["fields"]:
                        dst["fields"].append(fld)
                for e in s.get("enums", []):
                    known = next((x for x in dst["enums"] if x["name"] == e["name"]), None)
                    if known is None:
                        dst["enums"].append({"name": e["name"], "values": list(e["values"])})
                    else:
                        names = {n for n, _ in known["values"]}
                        known["values"] += [v for v in e["values"] if v[0] not in names]
                for t in s.get("typedefs", []):
                    if t["name"] not in {x["name"] for x in dst["typedefs"]}:
                        dst["typedefs"].append({"name": t["name"], "type": t["type"]})
                for v in s.get("variables", []):
                    if v not in dst["variables"]:
                        dst["variables"].append(v)
        self.dropped = []
        for s in self.scopes:
            s["functions"] = self.drop_subsumed(s)
        self.classes = {s["name"]: s for s in self.scopes if s["kind"] in ("class", "struct", "union")}
        self.namespaces = {s["name"]: s for s in self.scopes if s["kind"] == "namespace"}
        self.enums = {}  # enum name -> owning namespace ("" = global)
        for s in self.scopes:
            for e in s["enums"]:
                if e["name"] in self.enums:  # they are looked up by bare name
                    sys.exit(f"two enums are named {e['name']}: rename the one in api/openemery")
                self.enums[e["name"]] = s["name"] if s["kind"] == "namespace" else ""
        for name, s in self.classes.items():
            s["field_list"] = self.parse_fields(s["fields"])
        self.order = self.class_order()
        # Enumerators and constants -> namespace that holds them ("" = global).
        self.constant_scope = {}
        for s in self.scopes:
            scope = s["name"] if s["kind"] == "namespace" else ""
            for e in s["enums"]:
                for n, _ in e["values"]:
                    self.constant_scope[n] = scope
            for v in s["variables"]:
                self.constant_scope[v.split()[-1]] = scope

    def drop_subsumed(self, scope):
        """The SDK sometimes lists f(a, b) next to f(a, b, c = x): a call f(a, b) then has two
        equal matches, which CINT and C++ reject. Keep only the longer one; it covers both."""
        out = []
        fs = scope["functions"]
        for f in fs:
            types = [p["type"] for p in f["params"]]
            covered = False
            for g in fs:
                if g is f or g["name"] != f["name"] or bool(g.get("const")) != bool(f.get("const")):
                    continue
                gtypes = [p["type"] for p in g["params"]]
                if (len(gtypes) > len(types) and gtypes[:len(types)] == types
                        and all(p.get("default") is not None for p in g["params"][len(types):])):
                    covered = True
                    break
            if covered:
                self.dropped.append(self.fkey(scope["name"], f))
            else:
                out.append(f)
        return out

    @staticmethod
    def fkey(scope, f):
        params = ",".join(p["type"] for p in f["params"])
        return f"{scope}::{f['name']}({params}){' const' if f.get('const') else ''}"

    @staticmethod
    def parse_fields(fields):
        out = []
        for fld in fields:
            m = re.match(r"^(?:class\s+)?([\w ]+?)\s*(\**)\s*(\w+(?:\[\d+\])?)\s*((?:,\s*\**\s*\w+(?:\[\d+\])?\s*)*)$", fld)
            if not m:
                raise SystemExit(f"cannot parse field '{fld}'")
            base, ptr, first, rest = m.groups()
            for part in [first] + [x.strip() for x in rest.split(",") if x.strip()]:
                p2 = ptr
                while part.startswith("*"):
                    p2 += "*"
                    part = part[1:].strip()
                arr = re.match(r"^(\w+)\[(\d+)\]$", part)
                out.append({"type": Type(base.strip() + p2), "name": arr.group(1) if arr else part,
                            "array": int(arr.group(2)) if arr else 0})
        return out

    def class_order(self):
        """Classes ordered so that bases and by-value field types come first."""
        order, state = [], {}

        def visit(name):
            if state.get(name) == 2:
                return
            if state.get(name) == 1:
                raise SystemExit(f"cycle at {name}")
            state[name] = 1
            s = self.classes[name]
            deps = list(s["bases"]) + [f["type"].base for f in s["field_list"] if f["type"].ptr == 0]
            for d in deps:
                if d in self.classes:
                    visit(d)
            state[name] = 2
            order.append(name)

        for s in self.scopes:
            if s["kind"] in ("class", "struct", "union"):
                visit(s["name"])
        return order

    def ancestors(self, name):
        """[(ancestor, direct)] in depth-first order, each once."""
        out, seen = [], set()

        def walk(n, direct):
            for b in self.classes[n]["bases"]:
                if b not in seen:
                    seen.add(b)
                    out.append((b, direct))
                    walk(b, False)

        walk(name, True)
        return out

    def is_polymorphic(self, name):
        s = self.classes[name]
        if any("virtual" in f.get("qualifiers", []) for f in s["functions"]):
            return True
        return any(self.is_polymorphic(b) for b in s["bases"] if b in self.classes)

    # ---- type helpers ----
    def kind_of(self, t):
        if t.base in PRIM:
            return "prim"
        if t.base in self.enums:
            return "enum"
        if t.base in self.classes:
            return "class"
        raise SystemExit(f"unknown type '{t.text}'")

    def cxx_base(self, t, qualified):
        """The C++ spelling of the base type (qualified for code outside the namespace)."""
        k = self.kind_of(t)
        if k == "prim":
            return t.base
        if k == "enum":
            ns = self.enums[t.base]
            name = f"{ns}::{t.base}" if ns else t.base
            return f"{NS}::{name}" if qualified else name
        return f"{NS}::{t.base}" if qualified else t.base

    def cxx(self, t, qualified=False):
        s = ("const " if t.const else "") + self.cxx_base(t, qualified) + "*" * t.ptr
        return s + ("&" if t.ref else "")

    def tag_expr(self, t):
        k = self.kind_of(t)
        if k == "prim":
            return "-1"
        return f"G__get_linked_tagnum(&{self.ln(t.base)})"

    def ln(self, name):
        if name in self.enums and self.enums[name]:
            return f"G__LN_oe_{self.enums[name]}_{name}"
        return f"G__LN_oe_{name}"

    def tag_name(self, name):
        if name in self.enums and self.enums[name]:
            return f"{self.enums[name]}::{name}"
        return name

    def type_char(self, t):
        k = self.kind_of(t)
        c = PRIM[t.base] if k == "prim" else ("i" if k == "enum" else "u")
        if t.ptr:
            c = c.upper()
        return c

    def param_string(self, params):
        parts = []
        for p in params:
            t = Type(p["type"])
            k = self.kind_of(t)
            tag = "-" if k == "prim" else f"'{self.tag_name(t.base)}'"
            flags = (10 if t.const else 0) + (1 if t.ref else 0)
            default = "-"
            if p.get("default") is not None:
                default = "'" + re.sub(r"\s+", "", p["default"]) + "'"
            parts.append(f"{self.type_char(t)} {tag} - {flags} {default} -")
        return " ".join(parts)


# ---------------------------------------------------------------- C++ helpers

def neutral_return(api, t):
    """A statement that returns a neutral value of type t (stub bodies)."""
    if t.is_void():
        return ""
    k = api.kind_of(t)
    if t.ref:
        plain = api.cxx(Type(t.text.rstrip().rstrip("&").replace("const ", "", 1) if t.const else t.text.rstrip().rstrip("&")))
        init = "{}" if k == "class" else "{}"
        return f"static {plain} neutral{init};\n    return neutral;"
    if t.ptr:
        if t.base == "char" and t.ptr == 1 and t.const:
            return 'return "";'
        if k == "class" and t.ptr == 1:
            # A harmless object (IsValid() is false) rather than null: scripts copy what
            # they get (`Actor a; a = *list.GetActor(0)`), which needs an object.
            return f"static {api.cxx_base(t, False)} neutral;\n    return &neutral;"
        return "return nullptr;"
    if k == "class":
        return "return {};"
    if k == "enum":
        return f"return static_cast<{api.cxx_base(t, False)}>(0);"
    if t.base == "bool":
        return "return false;"
    if t.base in ("float", "double"):
        return "return 0;"
    return "return 0;"


def output_buffers(params):
    """(buffer, size) parameter index pairs: a `char*` followed by its size."""
    out = []
    for i, p in enumerate(params[:-1]):
        if p["type"].replace(" ", "") == "char*" and params[i + 1]["type"] in ("int", "unsigned int"):
            out.append((i, i + 1))
    return out


def decl_params(api, params, names=False, defaults=True):
    """names: True names every parameter a<i>; a set names only those indices."""
    out = []
    for i, p in enumerate(params):
        if p["type"] == "...":
            out.append("...")
            continue
        s = api.cxx(Type(p["type"]))
        if names is True or (names and i in names):
            s += f" a{i}"
        if defaults and p.get("default") is not None:
            d = p["default"]
            if d == "NULL":
                d = "nullptr"
            s += f" = {d}"
        out.append(s)
    return ", ".join(out)


def ret_decl(api, f, qualified=False):
    """Return type for C++. A const on a value of non-class type means nothing to C++ (it
    stays in the CINT dictionary)."""
    if not f["returns"]:
        return ""
    t = Type(f["returns"])
    if t.const and not t.ptr and not t.ref and api.kind_of(t) != "class":
        t = Type(f["returns"].replace("const ", "", 1))
    return api.cxx(t, qualified)


# ---------------------------------------------------------------- functions table

class Fn:
    """One API function with everything the generators need."""

    def __init__(self, api, scope, f, fid):
        self.scope = scope
        self.f = f
        self.id = fid
        self.name = f["name"]
        self.kind = scope["kind"]
        self.is_ctor = f["returns"] is None and not self.name.startswith("~")
        self.is_dtor = self.name.startswith("~")
        self.variadic = bool(f["params"]) and f["params"][-1]["type"] == "..."
        self.params = [p for p in f["params"] if p["type"] != "..."]
        self.const = bool(f.get("const"))
        self.virtual = "virtual" in f.get("qualifiers", [])
        self.ret = Type(f["returns"]) if f["returns"] else None
        self.is_copy = (self.is_ctor and len(self.params) == 1 and Type(self.params[0]["type"]).ref
                        and Type(self.params[0]["type"]).base == scope["name"])
        self.member = self.kind in ("class", "struct", "union")
        self.key = Api.fkey(scope["name"], f)
        prefix = f"{scope['name']}::" if scope["name"] else ""
        self.qualified = prefix + self.name
        params = decl_params(api, f["params"], defaults=False)
        r = (ret_decl(api, f) + " ") if f["returns"] else ""
        self.signature = f"{r}{self.qualified}({params}){' const' if self.const else ''}"


def collect(api, implemented):
    fns = []
    for s in api.scopes:
        for f in s["functions"]:
            fn = Fn(api, s, f, len(fns))
            # Copy constructors are defaulted in the header: there is nothing to implement.
            fn.implemented = fn.key in implemented or fn.is_copy
            fns.append(fn)
    return fns


# ---------------------------------------------------------------- header

def gen_header(api, fns):
    L = []
    w = L.append
    w("// Generated by tools/gen_legacy_bindings.py from api/legacy/em4-script-api.json and")
    w("// api/legacy/em4-script-api-extra.json. Do not edit: change the model or the generator.")
    w("//")
    w("// The Emergency 4 script API as C++ declarations. Scripts see these names without the")
    w("// oe::legacy_api namespace. Definitions: generated stubs (legacy_api_stubs.cpp) until a")
    w("// real implementation in src/script/src/api/ replaces them one by one.")
    w("#pragma once")
    w("")
    w("#include <cstdint>")
    w("")
    w("#if defined(__clang__) || defined(__GNUC__)")
    w("#pragma GCC diagnostic push")
    w('#pragma GCC diagnostic ignored "-Woverloaded-virtual"')
    w("#endif")
    w("")
    w("namespace oe::legacy_api {")
    w("")
    for name in api.order:
        w(f"{api.classes[name]['kind']} {name};")
    w("")
    # global enums
    for s in api.scopes:
        if s["kind"] == "global":
            for e in s["enums"]:
                vals = ", ".join(f"{n} = {enum_cpp_value(v)}" for n, v in e["values"])
                w(f"enum {e['name']}{enum_underlying(e)} {{ {vals} }};" if vals else f"enum {e['name']} : int {{}};")
    w("")
    # namespace enums first, so classes may use them
    for s in api.scopes:
        if s["kind"] == "namespace" and s["enums"]:
            w(f"namespace {s['name']} {{")
            for e in s["enums"]:
                vals = ", ".join(f"{n} = {enum_cpp_value(v)}" for n, v in e["values"])
                w(f"enum {e['name']}{enum_underlying(e)} {{ {vals} }};")
            w("}")
    w("")
    w("extern const Vector NULLVECTOR;")
    w("")
    by_scope = {}
    for fn in fns:
        by_scope.setdefault(id(fn.scope), []).append(fn)
    for name in api.order:
        s = api.classes[name]
        kw = {"class": "class", "struct": "struct", "union": "union"}[s["kind"]]
        bases = ", ".join(f"public {b}" for b in s["bases"])
        w(f"{kw} {name}{' : ' + bases if bases else ''} {{")
        w("public:")
        mine = by_scope.get(id(s), [])
        has_ctor = any(fn.is_ctor for fn in mine)
        has_default = any(fn.is_ctor and not fn.params for fn in mine)
        has_dtor = any(fn.is_dtor for fn in mine)
        if has_ctor and not has_default and s["kind"] != "union":
            w(f"    {name}(); // not part of the script API: needed for neutral return values")
        for fn in mine:
            if fn.is_copy:
                w(f"    {name}(const {name}&) = default;")
                w(f"    {name}& operator=(const {name}&) = default;")
            elif fn.is_ctor:
                w(f"    {name}({decl_params(api, fn.f['params'])});")
            elif fn.is_dtor:
                w(f"    {'virtual ' if (fn.virtual or api.is_polymorphic(name)) else ''}~{name}();")
            else:
                w(f"    {'virtual ' if fn.virtual else ''}{ret_decl(api, fn.f)} {fn.name}("
                  f"{decl_params(api, fn.f['params'])}){' const' if fn.const else ''};")
        if not has_dtor and api.is_polymorphic(name):
            w(f"    virtual ~{name}();")
        for fld in s["field_list"]:
            t = fld["type"]
            init = " = {}" if s["kind"] != "union" else ""
            if s["kind"] == "union" and fld is s["field_list"][0]:
                init = " = 0"
            arr = f"[{fld['array']}]" if fld["array"] else ""
            if fld["array"] and init:
                init = "{}"
                w(f"    {api.cxx(t)} {fld['name']}{arr}{init};")
            else:
                w(f"    {api.cxx(t)} {fld['name']}{arr}{init};")
        if name == "Actor":
            w("    std::uint32_t oe_id_ = 0;")
            w("    std::uint32_t oe_kind_ = 0; // engine handle kind (not exposed to scripts)")
        elif name in ("ActorList", "GameObjectList", "PersonList", "VehicleList",
                      "FireObjectList", "OpenHouseList", "PathList", "SpawnPointList"):
            w("    std::uint32_t oe_list_id_ = 0;")
            w("    std::uint32_t oe_list_gen_ = 0; // engine-only ring handle (not exposed to scripts)")
        w("};")
        w("")
    # namespaces and global functions
    for s in api.scopes:
        mine = by_scope.get(id(s), [])
        if s["kind"] == "namespace":
            w(f"namespace {s['name']} {{")
            for t in s["typedefs"]:
                w(f"using {t['name']} = ::oe::legacy_api::{t['type']};")
            for v in dict.fromkeys(s["variables"]):
                m = re.match(r"const\s+(\w+)\s+(\w+)$", v)
                val = CONST_VALUES[(s["name"], m.group(2))]
                w(f"inline constexpr {m.group(1)} {m.group(2)} = {val};")
            for fn in mine:
                w(f"{ret_decl(api, fn.f)} {fn.name}({decl_params(api, fn.f['params'])});")
            w("}")
            w("")
        elif s["kind"] == "global":
            for fn in mine:
                w(f"{ret_decl(api, fn.f)} {fn.name}({decl_params(api, fn.f['params'])});")
    w("")
    w("} // namespace oe::legacy_api")
    w("")
    w("#if defined(__clang__) || defined(__GNUC__)")
    w("#pragma GCC diagnostic pop")
    w("#endif")
    return "\n".join(L) + "\n"


# ---------------------------------------------------------------- stubs

def gen_stubs(api, fns):
    L = []
    w = L.append
    w("// Generated by tools/gen_legacy_bindings.py. Do not edit.")
    w("// Neutral definitions of every legacy API function without a real implementation:")
    w("// nothing happens and the result is 0, false, \"\", nullptr or a default object.")
    w("// Calls are counted by the CINT interface stubs (legacy_api_dict.cpp), not here.")
    w('#include "legacy_api.hpp"')
    w("")
    w("namespace oe::legacy_api {")
    w("")
    w("const Vector NULLVECTOR;")
    w("")
    for name in api.order:
        s = api.classes[name]
        mine = [fn for fn in fns if fn.scope is s]
        has_ctor = any(fn.is_ctor for fn in mine)
        has_default = any(fn.is_ctor and not fn.params for fn in mine)
        has_dtor = any(fn.is_dtor for fn in mine)
        if has_ctor and not has_default and s["kind"] != "union":
            w(f"{name}::{name}() = default;")
        if not has_dtor and api.is_polymorphic(name):
            w(f"{name}::~{name}() = default;")
    w("")
    for fn in fns:
        if fn.implemented:
            continue
        s = fn.scope
        params = decl_params(api, fn.f["params"], defaults=False)
        if fn.member:
            cls = s["name"]
            if fn.is_ctor:
                w(f"{cls}::{cls}({params}) {{}}")
                continue
            if fn.is_dtor:
                w(f"{cls}::~{cls}() = default;")
                continue
            body = neutral_return(api, fn.ret)
            w(f"{ret_decl(api, fn.f)} {cls}::{fn.name}({params}){' const' if fn.const else ''} {{{(' ' + body + ' ') if body and chr(10) not in body else ''}{chr(10) + '    ' + body + chr(10) if chr(10) in body else ''}}}")
        else:
            ns = f"{s['name']}::" if s["kind"] == "namespace" else ""
            body = neutral_return(api, fn.ret)
            out = output_buffers(fn.f["params"])
            if out:
                # Scripts read what the function wrote: leave an empty string, not old memory.
                params = decl_params(api, fn.f["params"], names={i for pair in out for i in pair}, defaults=False)
                fill = " ".join(f"if (a{b} != nullptr && a{n} > 0) a{b}[0] = 0;" for b, n in out)
                body = fill + ("\n    " + body if body else "")
            w(f"{ret_decl(api, fn.f)} {ns}{fn.name}({params}) {{{(' ' + body + ' ') if body and chr(10) not in body else ''}{chr(10) + '    ' + body + chr(10) if chr(10) in body else ''}}}")
    w("")
    w("} // namespace oe::legacy_api")
    return "\n".join(L) + "\n"


# ---------------------------------------------------------------- table

def c_str(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def gen_table(api, fns):
    L = []
    w = L.append
    w("// Generated by tools/gen_legacy_bindings.py. Do not edit.")
    w('#include "oe/script/legacy_api_table.hpp"')
    w("")
    w('#include "legacy_api.hpp"')
    w("")
    w("namespace oe::legacy_api {")
    w("")
    w(f"const std::size_t kFunctionCount = {len(fns)};")
    w("")
    w("const FunctionInfo kFunctions[] = {")
    for fn in fns:
        w(f"    {{{c_str(fn.scope['name'])}, {c_str(fn.name)}, {c_str(fn.signature)}, "
          f"{'true' if fn.implemented else 'false'}}},")
    w("};")
    w("")
    scopes = [s for s in api.scopes if s["name"]]
    w(f"const std::size_t kScopeCount = {len(scopes)};")
    w("const ScopeInfo kScopes[] = {")
    for s in scopes:
        base = s["bases"][0] if s["bases"] else ""
        w(f"    {{{c_str(s['name'])}, {c_str(s['kind'])}, {c_str(base)}}},")
    w("};")
    w("")
    consts = []
    for s in api.scopes:
        for e in s["enums"]:
            for n, _ in e["values"]:
                consts.append((s["name"] if s["kind"] == "namespace" else "", n))
        for v in dict.fromkeys(s["variables"]):
            consts.append((s["name"], v.split()[-1]))
    w(f"const std::size_t kConstantCount = {len(consts)};")
    w("const ConstantInfo kConstants[] = {")
    for sc, n in consts:
        w(f"    {{{c_str(sc)}, {c_str(n)}}},")
    w("};")
    w("")
    w(f"std::uint64_t g_call_counts[{len(fns)}] = {{}};")
    w("")
    w("void* neutral_object(std::string_view class_name)")
    w("{")
    for name in api.order:
        w(f"    if (class_name == {c_str(name)}) {{")
        w(f"        static {name} object;")
        w("        return &object;")
        w("    }")
    w("    return nullptr;")
    w("}")
    w("")
    w("} // namespace oe::legacy_api")
    return "\n".join(L) + "\n"


# ---------------------------------------------------------------- CINT dictionary

def arg_expr(api, p, i):
    t = Type(p["type"])
    k = api.kind_of(t)
    a = f"libp->para[{i}]"
    cx = api.cxx(t, qualified=True)
    if t.ref:
        if t.ptr:
            base = api.cxx(Type(t.text.rstrip().rstrip("&")), qualified=True)
            return f"({a}.ref ? *({base}*) {a}.ref : *({base}*) (void*) (&G__Mlong({a})))"
        if k == "class":
            return f"*({api.cxx_base(t, True)}*) {a}.ref"
        if k == "enum":
            return f"*({api.cxx_base(t, True)}*) G__Intref(&{a})"
        if t.base in ("long", "unsigned long"):
            # CINT's long is 64-bit on every 64-bit platform (G__long), the C++ long of the
            # API is 32-bit on Windows: pass a temporary and copy it back (see ref_fixups).
            return f"oe_ref{i}"
        return f"*({t.base}*) {REF_ACCESSOR[t.base]}(&{a})"
    if t.ptr:
        return f"({cx}) G__int({a})"
    if k == "class":
        return f"*(({api.cxx_base(t, True)}*) G__int({a}))"
    if t.base in ("float", "double"):
        return f"({t.base}) G__double({a})"
    if t.base == "bool":
        return f"(G__int({a}) != 0)"
    return f"({cx}) G__int({a})"


def ref_fixups(api, params):
    """Statements before and after a call for parameters passed through temporaries."""
    pre, post = [], []
    for i, p in enumerate(params):
        t = Type(p["type"])
        if t.ref and not t.ptr and t.base in ("long", "unsigned long"):
            acc = REF_ACCESSOR[t.base]
            pre.append(f"{t.base} oe_ref{i} = ({t.base}) *{acc}(&libp->para[{i}]);")
            post.append(f"*{acc}(&libp->para[{i}]) = oe_ref{i};")
    return pre, post


def default_expr(api, text):
    """A default argument of the model as a C++ expression valid outside the namespace."""
    if text == "NULL":
        return "nullptr"
    def qualify(m):
        word = m.group(0)
        if word in ("true", "false"):
            return word
        if word in api.constant_scope:
            scope = api.constant_scope[word]
            return f"{NS}::{scope + '::' if scope else ''}{word}"
        return word
    return re.sub(r"\b[A-Za-z_]\w*\b", qualify, text)


def result_code(api, t, call):
    """Statements that store the result of `call` into result7."""
    if t is None or t.is_void():
        return [f"{call};", "G__setnull(result7);"]
    k = api.kind_of(t)
    if t.ref:
        if k == "class" and not t.ptr:
            return ["{", f"    const {api.cxx_base(t, True)}& obj = {call};",
                    "    result7->ref = (G__long) (&obj);", "    result7->obj.i = (G__long) (&obj);", "}"]
        plain = api.cxx(Type(t.text.rstrip().rstrip("&")), qualified=True)
        if t.base in ("float", "double") and not t.ptr:
            return ["{", f"    const {t.base}& obj = {call};", "    result7->ref = (G__long) (&obj);",
                    "    result7->obj.d = (double) (obj);", "}"]
        return ["{", f"    {plain} const& obj = {call};", "    result7->ref = (G__long) (&obj);",
                f"    G__letint(result7, {ord(api.type_char(t))}, (G__long) obj);", "}"]
    if t.ptr:
        return [f"G__letint(result7, {ord(api.type_char(t))}, (G__long) ({call}));"]
    if k == "class":
        b = api.cxx_base(t, True)
        return ["{", f"    {b}* pobj = oe_pool_new<{b}>({call});", "    result7->obj.i = (G__long) ((void*) pobj);",
                "    result7->ref = result7->obj.i;", "    G__store_tempobject(*result7);", "}"]
    if t.base in ("float", "double"):
        return [f"G__letdouble(result7, {ord(PRIM[t.base])}, (double) ({call}));"]
    return [f"G__letint(result7, {ord(api.type_char(t))}, (G__long) ({call}));"]


def gen_dict(api, fns):
    L = []
    w = L.append
    w("// Generated by tools/gen_legacy_bindings.py. Do not edit.")
    w("// CINT dictionary of the legacy script API, in the format of CINT's own generator.")
    w("// Every interface stub counts its call, refuses a null `this`, and formats the")
    w("// arguments of variadic functions itself (CINT's stack-copy varargs is never used).")
    w('#include "cint_support.hpp"')
    w('#include "legacy_api.hpp"')
    w('#include "oe/script/legacy_api_table.hpp"')
    w('#include "oe/script/script_report.hpp"')
    w("")
    w("#include <cstdint>")
    w("#include <cstring>")
    w("#include <new>")
    w("#include <string>")
    w("#include <type_traits>")
    w("#include <utility>")
    w("")
    w("#if defined(__clang__) || defined(__GNUC__)")
    w('#pragma GCC diagnostic ignored "-Wunused-parameter"')
    w('#pragma GCC diagnostic ignored "-Wold-style-cast"')
    w('#pragma GCC diagnostic ignored "-Wcast-function-type"')
    w("#endif")
    w("#if defined(_MSC_VER)")
    w("#pragma warning(disable : 4100) // unreferenced parameter")
    w("#endif")
    w("")
    w("using oe::legacy_api::g_call_counts;")
    w("using oe::script::detail::null_object_error;")
    w("using oe::script::detail::null_source_error;")
    w("")
    w("// Null, or one of the small non-addresses CINT hands out for objects that were")
    w("// never constructed (a script uses a variable whose declaration did not run).")
    w("inline bool no_object(const void* p) { return reinterpret_cast<std::uintptr_t>(p) < 4096; }")
    w("inline bool no_object(G__long p) { return static_cast<std::uintptr_t>(p) < 4096; }")
    w("// Interpreted actor storage can contain stale bytes before construction. Compare")
    w("// the first word with a live handle of each permitted type before virtual dispatch.")
    w("template<class T> bool actor_table_matches(const void* storage) {")
    w("    static const T sample{};")
    w("    return std::memcmp(storage, static_cast<const void*>(&sample), sizeof(void*)) == 0;")
    w("}")
    w("")
    w("using oe::script::detail::format_cint_args;")
    w("")
    w("// Fixed-slot slab pool for single-object CINT temporaries and heap-allocated legacy API")
    w("// handles (Actor, GameObject, Person, Vehicle, Vector, *List, etc.). Eliminates malloc/free")
    w("// traffic on by-value API returns while falling back to standard new/delete on overflow")
    w("// or for pointers allocated outside the dictionary (e.g. C++ new SDialog()).")
    w("struct OeTempSlabPool {")
    w("    static constexpr std::size_t kSlotSize = 64;")
    w("    static constexpr std::size_t kSlotCount = 8192;")
    w("    alignas(16) unsigned char storage[kSlotCount * kSlotSize];")
    w("    void* free_head = nullptr;")
    w("    std::size_t bump = 0;")
    w("")
    w("    void* allocate() noexcept {")
    w("        if (free_head) {")
    w("            void* p = free_head;")
    w("            std::memcpy(&free_head, p, sizeof(void*));")
    w("            return p;")
    w("        }")
    w("        if (bump < kSlotCount) {")
    w("            void* p = storage + bump * kSlotSize;")
    w("            ++bump;")
    w("            return p;")
    w("        }")
    w("        return nullptr;")
    w("    }")
    w("")
    w("    bool owns(const void* p) const noexcept {")
    w("        const auto addr = reinterpret_cast<std::uintptr_t>(p);")
    w("        const auto base = reinterpret_cast<std::uintptr_t>(storage);")
    w("        return addr >= base && addr < base + sizeof(storage);")
    w("    }")
    w("")
    w("    void deallocate(void* p) noexcept {")
    w("        std::memcpy(p, &free_head, sizeof(void*));")
    w("        free_head = p;")
    w("    }")
    w("};")
    w("static OeTempSlabPool g_oe_temp_pool;")
    w("")
    w("template <class T, class... Args>")
    w("inline T* oe_pool_new(Args&&... args) {")
    w("    if constexpr (sizeof(T) <= OeTempSlabPool::kSlotSize && alignof(T) <= 16 &&")
    w("                  !std::is_same_v<T, ::oe::legacy_api::SDialog>) {")
    w("        if (void* mem = g_oe_temp_pool.allocate()) {")
    w("            return new (mem) T(std::forward<Args>(args)...);")
    w("        }")
    w("    }")
    w("    return new T(std::forward<Args>(args)...);")
    w("}")
    w("")
    w("template <class T>")
    w("inline void oe_pool_delete(T* p) {")
    w("    if (!p) return;")
    w("    if (g_oe_temp_pool.owns(p)) {")
    w("        p->~T();")
    w("        g_oe_temp_pool.deallocate(p);")
    w("        return;")
    w("    }")
    w("    delete p;")
    w("}")
    w("")
    w("#define OE_STUB_ARGS G__value* result7, G__CONST char* funcname, struct G__param* libp, int hash")
    w("")
    # linked taginfo
    tags = []
    for s in api.scopes:
        for e in s["enums"]:
            tags.append((e["name"], "enum"))
    for name in api.order:
        tags.append((name, api.classes[name]["kind"]))
    for s in api.scopes:
        if s["kind"] == "namespace":
            tags.append((s["name"], "namespace"))
    for name, kind in tags:
        tn = api.tag_name(name) if kind == "enum" else name
        w(f"static G__linked_taginfo {api.ln(name)} = {{ {c_str(tn)}, {TAG_CHAR[kind]}, -1 }};")
    w("")
    w("namespace {")
    w("")
    stub_names = {}
    overloads = {}
    for fn in fns:
        overloads[(id(fn.scope), fn.name)] = overloads.get((id(fn.scope), fn.name), 0) + 1

    def make_call(fn, target, n):
        """Call `fn` with its first n arguments. Overloaded names are called through a
        pointer of the exact type, with defaults filled in, so that C++ cannot find the
        call ambiguous."""
        args = [arg_expr(api, p, i) for i, p in enumerate(fn.params[:n])]
        if overloads[(id(fn.scope), fn.name)] == 1 or fn.variadic:
            return f"{target}({', '.join(args)})"
        args += [default_expr(api, p["default"]) for p in fn.params[n:]]
        ptypes = ", ".join(api.cxx(Type(p["type"]), qualified=True) for p in fn.params)
        rq = ret_decl(api, fn.f, qualified=True) or "void"
        if fn.member:
            cls = f"{NS}::{fn.scope['name']}"
            pm = f"static_cast<{rq} ({cls}::*)({ptypes}){' const' if fn.const else ''}>(&{cls}::{fn.name})"
            return f"(self->*{pm})({', '.join(args)})"
        return f"static_cast<{rq} (*)({ptypes})>(&{target})({', '.join(args)})"

    # interface stubs for API functions
    for fn in fns:
        sname = f"oe_stub_{fn.id}"
        stub_names[fn.id] = sname
        s = fn.scope
        w(f"int {sname}(OE_STUB_ARGS)")
        w("{")
        w(f"    ++g_call_counts[{fn.id}];")
        w(f"    oe::script::detail::ApiTimer api_timer({fn.id}, libp);")
        if fn.is_ctor:
            cls = f"{NS}::{s['name']}"
            w(f"    {cls}* p = nullptr;")
            w("    char* gvp = (char*) G__getgvp();")
            nreq = sum(1 for p in fn.params if p.get("default") is None)
            if not fn.params:
                w("    int n = G__getaryconstruct();")
                w("    if (n) {")
                w(f"        p = (gvp == (char*) G__PVOID || gvp == 0) ? new {cls}[n] : new ((void*) gvp) {cls}[n];")
                w("    } else {")
                w(f"        p = (gvp == (char*) G__PVOID || gvp == 0) ? oe_pool_new<{cls}>() : new ((void*) gvp) {cls};")
                w("    }")
            else:
                w("    switch (libp->paran) {")
                for n in range(len(fn.params), nreq - 1, -1):
                    args = ", ".join(arg_expr(api, p, i) for i, p in enumerate(fn.params[:n]))
                    w(f"    case {n}:")
                    w(f"        p = (gvp == (char*) G__PVOID || gvp == 0) ? oe_pool_new<{cls}>({args}) : new ((void*) gvp) {cls}({args});")
                    w("        break;")
                w("    }")
            w("    result7->obj.i = (G__long) p;")
            w("    result7->ref = (G__long) p;")
            w(f"    G__set_tagnum(result7, G__get_linked_tagnum(&{api.ln(s['name'])}));")
            w("    return 1;")
            w("}")
            w("")
            continue
        if fn.is_dtor:
            emit_dtor_body(w, f"{NS}::{s['name']}")
            w("}")
            w("")
            continue
        if fn.member:
            cls = f"{NS}::{s['name']}"
            cq = "const " if fn.const else ""
            w(f"    {cq}{cls}* self = ({cq}{cls}*) G__getstructoffset();")
            w(f"    if (no_object(self)) return null_object_error(result7, {c_str(fn.qualified)});")
            if fn.virtual and fn.name == "IsValid":
                # A base pointer can also refer to any of its concrete descendants.
                types = [s["name"]]
                for name in api.order:
                    if any(base in types for base in api.classes[name]["bases"]):
                        types.append(name)
                checks = [f"!actor_table_matches<{NS}::{name}>(self)" for name in types]
                w("    if (" + " &&\n        ".join(checks) + ") {")
                w("        G__letint(result7, 103, 0);")
                w("        return 1;")
                w("    }")
            target = f"self->{fn.name}"
        elif s["kind"] == "namespace":
            target = f"{NS}::{s['name']}::{fn.name}"
        else:
            target = f"{NS}::{fn.name}"
        nreq = sum(1 for p in fn.params if p.get("default") is None)
        if fn.variadic:
            fmt_index = len(fn.params) - 1
            fixed = [arg_expr(api, p, i) for i, p in enumerate(fn.params[:fmt_index])]
            w(f"    const std::string text = format_cint_args((const char*) G__int(libp->para[{fmt_index}]), libp, {fmt_index + 1});")
            call = f"{target}({', '.join(fixed + ['\"%s\"', 'text.c_str()'])})"
            for line in result_code(api, fn.ret, call):
                w("    " + line)
        elif nreq == len(fn.params):
            call = make_call(fn, target, len(fn.params))
            pre, post = ref_fixups(api, fn.params)
            for line in pre + result_code(api, fn.ret, call) + post:
                w("    " + line)
        else:
            w("    switch (libp->paran) {")
            for n in range(len(fn.params), nreq - 1, -1):
                call = make_call(fn, target, n)
                w(f"    case {n}: {{")
                pre, post = ref_fixups(api, fn.params[:n])
                for line in pre + result_code(api, fn.ret, call) + post:
                    w("        " + line)
                w("        break;")
                w("    }")
            w("    }")
        w("    return 1;")
        w("}")
        w("")
    # automatic members
    auto = {}
    for name in api.order:
        s = api.classes[name]
        mine = [fn for fn in fns if fn.scope is s]
        cls = f"{NS}::{name}"
        a = []
        has_ctor = any(fn.is_ctor for fn in mine)
        has_copy = any(fn.is_ctor and len(fn.params) == 1 and Type(fn.params[0]["type"]).base == name for fn in mine)
        if not has_ctor:
            sn = f"oe_auto_{name}_ctor"
            w(f"int {sn}(OE_STUB_ARGS)")
            w("{")
            w(f"    {cls}* p = nullptr;")
            w("    char* gvp = (char*) G__getgvp();")
            w("    int n = G__getaryconstruct();")
            w("    if (n) {")
            w(f"        p = (gvp == (char*) G__PVOID || gvp == 0) ? new {cls}[n] : new ((void*) gvp) {cls}[n];")
            w("    } else {")
            w(f"        p = (gvp == (char*) G__PVOID || gvp == 0) ? oe_pool_new<{cls}>() : new ((void*) gvp) {cls}();")
            w("    }")
            w("    result7->obj.i = (G__long) p;")
            w("    result7->ref = (G__long) p;")
            w(f"    G__set_tagnum(result7, G__get_linked_tagnum(&{api.ln(name)}));")
            w("    return 1;")
            w("}")
            w("")
            a.append(("ctor", sn))
        if not has_copy:
            sn = f"oe_auto_{name}_copy"
            w(f"int {sn}(OE_STUB_ARGS)")
            w("{")
            w(f"    void* tmp = (void*) G__int(libp->para[0]);")
            w(f"    if (no_object(tmp)) return null_source_error(result7, {c_str(name)});")
            w(f"    {cls}* p = oe_pool_new<{cls}>(*({cls}*) tmp);")
            w("    result7->obj.i = (G__long) p;")
            w("    result7->ref = (G__long) p;")
            w(f"    G__set_tagnum(result7, G__get_linked_tagnum(&{api.ln(name)}));")
            w("    return 1;")
            w("}")
            w("")
            a.append(("copy", sn))
        if not any(fn.is_dtor for fn in mine):
            sn = f"oe_auto_{name}_dtor"
            w(f"int {sn}(OE_STUB_ARGS)")
            w("{")
            emit_dtor_body(w, cls)
            w("}")
            w("")
            a.append(("dtor", sn))
        sn = f"oe_auto_{name}_assign"
        w(f"int {sn}(OE_STUB_ARGS)")
        w("{")
        w(f"    {cls}* dest = ({cls}*) G__getstructoffset();")
        w(f"    if (no_object(dest)) return null_object_error(result7, {c_str(name + '::operator=')});")
        w(f"    if (no_object(libp->para[0].ref)) return null_source_error(result7, {c_str(name)});")
        w(f"    *dest = *({cls}*) libp->para[0].ref;")
        w("    result7->ref = (G__long) dest;")
        w("    result7->obj.i = (G__long) dest;")
        w("    return 1;")
        w("}")
        w("")
        a.append(("assign", sn))
        auto[name] = a
    # setup: inheritance
    w("void setup_inheritance()")
    w("{")
    for name in api.order:
        anc = api.ancestors(name)
        if not anc:
            continue
        cls = f"{NS}::{name}"
        w(f"    if (G__getnumbaseclass(G__get_linked_tagnum(&{api.ln(name)})) == 0) {{")
        w(f"        {cls}* derived = ({cls}*) 0x1000;")
        for b, direct in anc:
            w(f"        G__inheritance_setup(G__get_linked_tagnum(&{api.ln(name)}), G__get_linked_tagnum(&{api.ln(b)}), "
              f"(G__long) static_cast<{NS}::{b}*>(derived) - (G__long) derived, 1, {1 if direct else 0});")
        w("    }")
    w("}")
    w("")
    # memvar per class
    for name in api.order:
        s = api.classes[name]
        cls = f"{NS}::{name}"
        w(f"void setup_memvar_{name}()")
        w("{")
        w(f"    G__tag_memvar_setup(G__get_linked_tagnum(&{api.ln(name)}));")
        if s["field_list"]:
            w(f"    {cls}* p = ({cls}*) 0x1000;")
        for fld in s["field_list"]:
            t = fld["type"]
            arr = f"[{fld['array']}]" if fld["array"] else ""
            w(f"    G__memvar_setup((void*) ((G__long) (&p->{fld['name']}) - (G__long) p), {ord(api.type_char(t))}, 0, "
              f"{1 if t.const else 0}, {api.tag_expr(t)}, -1, -1, 1, {c_str(fld['name'] + arr + '=')}, 0, (char*) NULL);")
        w("    G__tag_memvar_reset();")
        w("}")
        w("")
    # memvar per namespace (enum constants, variables)
    for s in api.scopes:
        if s["kind"] != "namespace":
            continue
        w(f"void setup_memvar_ns_{s['name']}()")
        w("{")
        w(f"    G__tag_memvar_setup(G__get_linked_tagnum(&{api.ln(s['name'])}));")
        for e in s["enums"]:
            for n, v in e["values"]:
                w(f"    G__memvar_setup((void*) G__PVOID, 105, 0, 1, G__get_linked_tagnum(&{api.ln(e['name'])}), -1, -2, 1, "
                  f"{c_str(f'{n}={enum_cint_value(v)}')}, 0, (char*) NULL);")
        for v in dict.fromkeys(s["variables"]):
            m = re.match(r"const\s+(\w+)\s+(\w+)$", v)
            t = Type(m.group(1))
            w(f"    G__memvar_setup((void*) (&{NS}::{s['name']}::{m.group(2)}), {ord(api.type_char(t))}, 0, 1, -1, -1, -1, 1, "
              f"{c_str(m.group(2) + '=')}, 0, (char*) NULL);")
        w("    G__tag_memvar_reset();")
        w("}")
        w("")
    # memfunc per class / namespace
    def memfunc_line(fn, sname, scope_name):
        if fn.is_ctor:
            rt, rtag, rref = 105, f"G__get_linked_tagnum(&{api.ln(scope_name)})", 0
        elif fn.is_dtor:
            rt, rtag, rref = 121, "-1", 0
        else:
            t = fn.ret
            rt = ord(api.type_char(t))
            rtag = api.tag_expr(t)
            rref = 1 if t.ref else 0
        isconst = (8 if fn.const else 0) + (1 if (fn.ret is not None and fn.ret.const) else 0)
        ansi = 8 if fn.variadic else 1
        name = fn.name
        virt = 1 if (fn.virtual or (fn.is_dtor and api.is_polymorphic(scope_name))) else 0
        return (f"    G__memfunc_setup({c_str(name)}, {cint_hash(name)}, {sname}, {rt}, {rtag}, -1, {rref}, "
                f"{len(fn.params)}, {ansi}, 1, {isconst}, {c_str(api.param_string(fn.params))}, (char*) NULL, (void*) NULL, {virt});")

    for name in api.order:
        s = api.classes[name]
        mine = [fn for fn in fns if fn.scope is s]
        w(f"void setup_memfunc_{name}()")
        w("{")
        w(f"    G__tag_memfunc_setup(G__get_linked_tagnum(&{api.ln(name)}));")
        for fn in mine:
            w(memfunc_line(fn, stub_names[fn.id], name))
        tag = f"G__get_linked_tagnum(&{api.ln(name)})"
        for kind, sn in auto[name]:
            if kind == "ctor":
                w(f"    G__memfunc_setup({c_str(name)}, {cint_hash(name)}, {sn}, 105, {tag}, -1, 0, 0, 1, 1, 0, \"\", (char*) NULL, (void*) NULL, 0);")
            elif kind == "copy":
                w(f"    G__memfunc_setup({c_str(name)}, {cint_hash(name)}, {sn}, 105, {tag}, -1, 0, 1, 1, 1, 0, \"u '{name}' - 11 - -\", (char*) NULL, (void*) NULL, 0);")
                if name == "Actor":
                    # Montana returns &local from Actor-valued helpers. Copy the handle
                    # before CINT destroys the local, as Person(const Actor*) does.
                    w(f'    G__memfunc_setup("Actor", {cint_hash(name)}, {sn}, 105, {tag}, -1, 0, 1, 1, 1, 0, "U \'Actor\' - 10 - -", (char*) NULL, (void*) NULL, 0);')
            elif kind == "dtor":
                virt = 1 if api.is_polymorphic(name) else 0
                w(f"    G__memfunc_setup({c_str('~' + name)}, {cint_hash('~' + name)}, {sn}, 121, -1, -1, 0, 0, 1, 1, 0, \"\", (char*) NULL, (void*) NULL, {virt});")
            else:
                w(f"    G__memfunc_setup(\"operator=\", {cint_hash('operator=')}, {sn}, 117, {tag}, -1, 1, 1, 1, 1, 0, \"u '{name}' - 11 - -\", (char*) NULL, (void*) NULL, 0);")
        w("    G__tag_memfunc_reset();")
        w("}")
        w("")
    for s in api.scopes:
        if s["kind"] != "namespace":
            continue
        mine = [fn for fn in fns if fn.scope is s]
        w(f"void setup_memfunc_ns_{s['name']}()")
        w("{")
        w(f"    G__tag_memfunc_setup(G__get_linked_tagnum(&{api.ln(s['name'])}));")
        for fn in mine:
            w(memfunc_line(fn, stub_names[fn.id], s["name"]))
        w("    G__tag_memfunc_reset();")
        w("}")
        w("")
    # globals
    w("void setup_global()")
    w("{")
    w("    G__resetplocal();")
    for s in api.scopes:
        if s["kind"] != "global":
            continue
        for e in s["enums"]:
            for n, v in e["values"]:
                w(f"    G__memvar_setup((void*) G__PVOID, 105, 0, 1, G__get_linked_tagnum(&{api.ln(e['name'])}), -1, -1, 1, "
                  f"{c_str(f'{n}={enum_cint_value(v)}')}, 0, (char*) NULL);")
        for v in dict.fromkeys(s["variables"]):
            m = re.match(r"const\s+(\w+)\s+(\w+)$", v)
            t = Type(m.group(1))
            w(f"    G__memvar_setup((void*) (&{NS}::{m.group(2)}), {ord(api.type_char(t))}, 0, 1, {api.tag_expr(t)}, -1, -1, 1, "
              f"{c_str(m.group(2) + '=')}, 0, (char*) NULL);")
    w("    G__resetglobalenv();")
    w("}")
    w("")
    w("void setup_func()")
    w("{")
    w("    G__lastifuncposition();")
    for fn in fns:
        if fn.scope["kind"] == "global":
            w(memfunc_line(fn, stub_names[fn.id], "").replace("    G__memfunc_setup", "    G__memfunc_setup", 1))
    w("    G__resetifuncposition();")
    w("}")
    w("")
    # tagtable
    w("void setup_tagtable()")
    w("{")
    def enum_tags(scope):
        for e in scope["enums"]:
            w(f"    G__tagtable_setup(G__get_linked_tagnum_fwd(&{api.ln(e['name'])}), sizeof(int), -1, 0, (char*) NULL, NULL, NULL);")

    for s in api.scopes:
        if s["kind"] != "namespace":
            enum_tags(s)
    for name in api.order:
        s = api.classes[name]
        mine = [fn for fn in fns if fn.scope is s]
        flags = 0
        if any(fn.is_ctor and not fn.params for fn in mine):
            flags |= 0x01
        if any(fn.is_ctor and len(fn.params) == 1 and Type(fn.params[0]["type"]).base == name for fn in mine):
            flags |= 0x02
        if any(fn.is_dtor for fn in mine) or api.is_polymorphic(name):
            flags |= 0x04
        if any(fn.is_ctor and fn.params and not (len(fn.params) == 1 and Type(fn.params[0]["type"]).base == name) for fn in mine):
            flags |= 0x80
        w(f"    G__tagtable_setup(G__get_linked_tagnum_fwd(&{api.ln(name)}), sizeof({NS}::{name}), -1, {flags * 0x100}, "
          f"(char*) NULL, setup_memvar_{name}, setup_memfunc_{name});")
    for s in api.scopes:
        if s["kind"] == "namespace":
            w(f"    G__tagtable_setup(G__get_linked_tagnum_fwd(&{api.ln(s['name'])}), 0, -1, 0, (char*) NULL, "
              f"setup_memvar_ns_{s['name']}, setup_memfunc_ns_{s['name']});")
    # CINT resolves the parent when creating a qualified enum tag.
    for s in api.scopes:
        if s["kind"] == "namespace":
            enum_tags(s)
    w("}")
    w("")
    w("void setup_typetable()")
    w("{")
    for sc in api.scopes:
        for t in sc["typedefs"]:
            parent = f"G__get_linked_tagnum(&{api.ln(sc['name'])})" if sc["kind"] == "namespace" else "-1"
            w(f"    G__search_typename2({c_str(t['name'])}, 117, G__get_linked_tagnum(&{api.ln(t['type'])}), 0, {parent});")
            w("    G__setnewtype(-1, NULL, 0);")
    w("}")
    w("")
    w("void reset_tagtable()")
    w("{")
    for name, kind in tags:
        w(f"    {api.ln(name)}.tagnum = -1;")
    w("}")
    w("")
    w("class SizeP2MemFunc {")
    w("public:")
    w("    SizeP2MemFunc() : p(&SizeP2MemFunc::size) {}")
    w("    std::size_t size() { return sizeof(p); }")
    w("private:")
    w("    std::size_t (SizeP2MemFunc::*p)();")
    w("};")
    w("")
    w("} // namespace")
    w("")
    w("namespace oe::script::detail {")
    w("")
    w("// Registers the legacy API with CINT. CINT calls it (through G__add_setup_func) while")
    w("// it initializes, and again after a reset.")
    w("void setup_legacy_api_dictionary()")
    w("{")
    w("    G__check_setup_version(30051515, \"setup_legacy_api_dictionary()\");")
    w("    G__add_compiledheader(\"oe_legacy_api.h\");")
    w("    reset_tagtable();")
    w("    setup_tagtable();")
    w("    setup_inheritance();")
    w("    setup_typetable();")
    w("    setup_global();")
    w("    setup_func();")
    w("    if (G__getsizep2memfunc() == 0) {")
    w("        SizeP2MemFunc a;")
    w("        G__setsizep2memfunc((int) a.size());")
    w("    }")
    w("}")
    w("")
    w("} // namespace oe::script::detail")
    return "\n".join(L) + "\n"


def emit_dtor_body(w, cls):
    w("    char* gvp = (char*) G__getgvp();")
    w("    G__long soff = G__getstructoffset();")
    w("    int n = G__getaryconstruct();")
    w("    if (!soff) return 1;")
    w("    if (n) {")
    w("        if (gvp == (char*) G__PVOID) {")
    w(f"            delete[] ({cls}*) soff;")
    w("        } else {")
    w("            G__setgvp((G__long) G__PVOID);")
    # Qualified: no virtual dispatch. CINT destroys an interpreted derived part itself.
    w(f"            for (int i = n - 1; i >= 0; --i) (({cls}*) (soff + (G__long) (sizeof({cls}) * i)))->{cls}::~{cls.split('::')[-1]}();")
    w("            G__setgvp((G__long) gvp);")
    w("        }")
    w("    } else {")
    w("        if (gvp == (char*) G__PVOID) {")
    w(f"            oe_pool_delete(({cls}*) soff);")
    w("        } else {")
    w("            G__setgvp((G__long) G__PVOID);")
    w(f"            (({cls}*) soff)->{cls}::~{cls.split('::')[-1]}();")
    w("            G__setgvp((G__long) gvp);")
    w("        }")
    w("    }")
    w("    G__setnull(result7);")
    w("    return 1;")


# ---------------------------------------------------------------- script engine

def vm_arg(api, p, i):
    """Parameter i as a C++ expression, read from the slots `a`."""
    t = Type(p["type"])
    k = api.kind_of(t)
    cx = api.cxx(t, qualified=True)
    if t.ref:
        if not t.ptr and t.base in ("long", "unsigned long"):
            return f"oe_ref{i}"
        return f"*static_cast<{api.cxx(Type(t.text.rstrip().rstrip('&')), qualified=True)}*>(a[{i}].p)"
    if t.ptr:
        return f"static_cast<{cx}>(a[{i}].p)"
    if k == "class":
        return f"*static_cast<const {api.cxx_base(t, True)}*>(a[{i}].p)"
    if t.base in ("float", "double"):
        return f"static_cast<{t.base}>(a[{i}].d)"
    if t.base == "bool":
        return f"a[{i}].i != 0"
    return f"static_cast<{api.cxx_base(t, True)}>(a[{i}].i)"


def vm_result(api, t, call):
    if t is None or t.is_void():
        return [f"{call};"]
    k = api.kind_of(t)
    if t.ref:
        return [f"r->p = const_cast<void*>(static_cast<const void*>(&{call}));"]
    if t.ptr:
        return [f"r->p = const_cast<void*>(static_cast<const void*>({call}));"]
    if k == "class":
        b = api.cxx_base(t, True)
        return [f"new (r->p) {b}({call});"]
    if t.base in ("float", "double"):
        return [f"r->d = static_cast<double>({call});"]
    if k == "enum":
        return [f"r->i = static_cast<int>({call});"]
    return [f"r->i = static_cast<std::int64_t>({call});"]


def vm_default(api, p):
    t = Type(p["type"])
    e = default_expr(api, p["default"])
    if t.ref and api.kind_of(t) == "class":
        return f"{{.p = address({e})}}"
    if t.ptr:
        return f"{{.p = address_value({e})}}"
    if t.base in ("float", "double"):
        return f"{{.d = static_cast<double>(static_cast<{t.base}>({e}))}}"
    if api.kind_of(t) == "enum" or t.base == "int":
        return f"{{.i = static_cast<int>({e})}}"
    return f"{{.i = static_cast<std::int64_t>(static_cast<{t.base}>({e}))}}"


def gen_vm(api, fns):
    L = []
    w = L.append
    w("// Generated by tools/gen_legacy_bindings.py. Do not edit.")
    w("// The legacy script API as tables for the script engine (src/vm_api.hpp).")
    w('#include "vm_api.hpp"')
    w("")
    w('#include "legacy_api.hpp"')
    w("")
    w("#include <cstddef>")
    w("#include <cstring>")
    w("#include <new>")
    w("")
    w("#if defined(__clang__) || defined(__GNUC__)")
    w("// Every compiler we support gives offsets of classes with a virtual destructor.")
    w('#pragma GCC diagnostic ignored "-Winvalid-offsetof"')
    w("#endif")
    w("")
    w("namespace oe::script::vm {")
    w("namespace {")
    w("")
    w("template <class T> void* address(const T& object) { return const_cast<T*>(&object); }")
    w("void* address_value(const void* p) { return const_cast<void*>(p); }")
    w("")
    w("// The first word of an object that was never constructed is not a table of its class.")
    w("template <class T> bool actor_table_matches(const void* storage)")
    w("{")
    w("    static const T sample{};")
    w("    return std::memcmp(storage, static_cast<const void*>(&sample), sizeof(void*)) == 0;")
    w("}")
    w("")
    w("template <class T> void construct(void* at) { new (at) T(); }")
    w("template <class T> void copy_construct(void* at, const void* from) { new (at) T(*static_cast<const T*>(from)); }")
    w("template <class T> void assign(void* to, const void* from) { *static_cast<T*>(to) = *static_cast<const T*>(from); }")
    w("")
    overloads = {}
    for fn in fns:
        overloads[(id(fn.scope), fn.name)] = overloads.get((id(fn.scope), fn.name), 0) + 1
    rows = []
    for fn in fns:
        if fn.is_dtor or fn.is_copy:
            continue
        s = fn.scope
        cls = f"{NS}::{s['name']}"
        params = fn.params
        args = [vm_arg(api, p, i) for i, p in enumerate(params)]
        body = []
        for i, p in enumerate(params):
            t = Type(p["type"])
            if t.ref and not t.ptr and t.base in ("long", "unsigned long"):
                body.append(f"auto oe_ref{i} = static_cast<{t.base}>(*static_cast<{'std::uint64_t' if t.base[0] == 'u' else 'std::int64_t'}*>(a[{i}].p));")
        post = []
        for i, p in enumerate(params):
            t = Type(p["type"])
            if t.ref and not t.ptr and not t.const and t.base in ("long", "unsigned long"):
                post.append(f"*static_cast<{'std::uint64_t' if t.base[0] == 'u' else 'std::int64_t'}*>(a[{i}].p) = oe_ref{i};")
        if fn.is_ctor:
            body.append(f"new (self) {cls}({', '.join(args)});")
        else:
            cq = "const " if fn.const else ""
            if fn.member:
                body.append(f"auto* o = static_cast<{cq}{cls}*>(self);")
                if fn.virtual and fn.name == "IsValid":
                    types = [s["name"]]
                    for name in api.order:
                        if any(base in types for base in api.classes[name]["bases"]):
                            types.append(name)
                    checks = " && ".join(f"!actor_table_matches<{NS}::{n}>(self)" for n in types)
                    body.append(f"if ({checks}) {{")
                    body.append("    r->i = 0;")
                    body.append("    return;")
                    body.append("}")
                target = f"o->{fn.name}"
            elif s["kind"] == "namespace":
                target = f"{NS}::{s['name']}::{fn.name}"
            else:
                target = f"{NS}::{fn.name}"
            if fn.variadic:
                # The engine has formatted the text already.
                args = args[:-1] + ['"%s"', args[-1]]
                call = f"{target}({', '.join(args)})"
            elif overloads[(id(s), fn.name)] == 1:
                call = f"{target}({', '.join(args)})"
            else:
                ptypes = ", ".join(api.cxx(Type(p["type"]), qualified=True) for p in params)
                rq = ret_decl(api, fn.f, qualified=True) or "void"
                if fn.member:
                    pm = f"static_cast<{rq} ({cls}::*)({ptypes}){' const' if fn.const else ''}>(&{cls}::{fn.name})"
                    call = f"(o->*{pm})({', '.join(args)})"
                else:
                    call = f"static_cast<{rq} (*)({ptypes})>(&{target})({', '.join(args)})"
            body += vm_result(api, fn.ret, call)
        body += post
        text = "\n".join(body)
        names = [n if re.search(rf"\b{n}\b", text) else f"/*{n}*/" for n in ("self", "a", "r")]
        w(f"void call_{fn.id}(void* {names[0]}, const Slot* {names[1]}, Slot* {names[2]})")
        w("{")
        for line in body:
            w("    " + line)
        w("}")
        if params:
            w(f"const ApiParam params_{fn.id}[] = {{")
            for p in params:
                has = p.get("default") is not None
                w(f"    {{{c_str(p['type'])}, {'true' if has else 'false'}, {vm_default(api, p) if has else '{.i = 0}'}}},")
            w("};")
        flags = ((1 if fn.member else 0) | (2 if fn.const else 0) | (4 if fn.virtual else 0)
                 | (8 if fn.variadic else 0) | (16 if fn.is_ctor else 0))
        nreq = sum(1 for p in params if p.get("default") is None)
        rows.append(f"    {{{fn.id}, {c_str(s['name'])}, {c_str(fn.name)}, {c_str(fn.f['returns'] or '')}, "
                    f"{f'params_{fn.id}' if params else 'nullptr'}, {len(params)}, {nreq}, {flags}, &call_{fn.id}}},")
    w("")
    w("} // namespace")
    w("")
    w("const ApiFunction kApiFunctions[] = {")
    L.extend(rows)
    w("};")
    w(f"const std::size_t kApiFunctionCount = {len(rows)};")
    w("")
    # Destructors that do something; the scripts' own objects stay with CINT.
    busy = {"SDialog", "GameDialog", "CommandScript", "MissionScript", "EditorScript"}
    w("const ApiClass kApiClasses[] = {")
    for name in api.order:
        s = api.classes[name]
        cls = f"{NS}::{name}"
        base = s["bases"][0] if s["bases"] else ""
        if name in busy:
            thunks = "nullptr, nullptr, nullptr"
        else:
            thunks = f"&construct<{cls}>, &copy_construct<{cls}>, &assign<{cls}>"
        w(f"    {{{c_str(name)}, {c_str(base)}, sizeof({cls}), alignof({cls}), "
          f"{'true' if api.is_polymorphic(name) else 'false'}, {'false' if name in busy else 'true'}, {thunks}}},")
    w("};")
    w(f"const std::size_t kApiClassCount = {len(api.order)};")
    w("")
    fields = [(n, f) for n in api.order for f in api.classes[n]["field_list"]]
    w("const ApiField kApiFields[] = {")
    for n, f in fields:
        w(f"    {{{c_str(n)}, {c_str(f['name'])}, {c_str(f['type'].text)}, offsetof({NS}::{n}, {f['name']}), {f['array']}}},")
    w("};")
    w(f"const std::size_t kApiFieldCount = {len(fields)};")
    w("")
    n = 0
    w("const ApiConstant kApiConstants[] = {")
    for s in api.scopes:
        scope = s["name"] if s["kind"] == "namespace" else ""
        q = f"{NS}::{scope}::" if scope else f"{NS}::"
        for e in s["enums"]:
            tn = f"{scope}::{e['name']}" if scope else e["name"]
            for name, _ in e["values"]:
                w(f"    {{{c_str(scope)}, {c_str(name)}, {c_str(tn)}, static_cast<int>({q}{name}), nullptr}},")
                n += 1
        for v in dict.fromkeys(s["variables"]):
            vt, name = v.rsplit(" ", 1)
            w(f"    {{{c_str(scope)}, {c_str(name)}, {c_str(vt)}, 0, &{q}{name}}},")
            n += 1
    w("};")
    w(f"const std::size_t kApiConstantCount = {n};")
    w("")
    n = 0
    w("const ApiTypeName kApiTypeNames[] = {")
    for s in api.scopes:
        scope = s["name"] if s["kind"] == "namespace" else ""
        for e in s["enums"]:
            w(f"    {{{c_str(scope)}, {c_str(e['name'])}, \"\"}},")
            n += 1
        for t in s["typedefs"]:
            w(f"    {{{c_str(scope)}, {c_str(t['name'])}, {c_str(t['type'])}}},")
            n += 1
    w("};")
    w(f"const std::size_t kApiTypeNameCount = {n};")
    w("")
    w("} // namespace oe::script::vm")
    return "\n".join(L) + "\n"


def main():
    sources = [
        json.loads((ROOT / "api/legacy/em4-script-api.json").read_text(encoding="utf-8")),
        json.loads((ROOT / "api/legacy/em4-script-api-extra.json").read_text(encoding="utf-8")),
    ]
    sources += [json.loads(p.read_text(encoding="utf-8")) for p in sorted((ROOT / "api/openemery").glob("*.json"))]
    impl_path = ROOT / "src/script/legacy_api_implemented.txt"
    implemented = set()
    if impl_path.exists():
        for line in impl_path.read_text(encoding="utf-8").splitlines():
            line = line.split("#", 1)[0].strip()
            if line:
                implemented.add(line)
    api = Api(*sources)
    enum_values = ROOT / "api/legacy/em4-enum-values.json"
    if enum_values.exists():
        apply_enum_values(api, json.loads(enum_values.read_text(encoding="utf-8"))["values"])
    fns = collect(api, implemented)
    unknown = implemented - {fn.key for fn in fns}
    if unknown:
        raise SystemExit(f"legacy_api_implemented.txt names unknown functions: {sorted(unknown)}")
    OUT.mkdir(parents=True, exist_ok=True)
    files = {
        "legacy_api.hpp": gen_header(api, fns),
        "legacy_api_stubs.cpp": gen_stubs(api, fns),
        "legacy_api_table.cpp": gen_table(api, fns),
        "legacy_api_dict.cpp": gen_dict(api, fns),
        "legacy_api_vm.cpp": gen_vm(api, fns),
    }
    for name, text in files.items():
        (OUT / name).write_text(text, encoding="utf-8", newline="\n")
    stubs = sum(1 for fn in fns if not fn.implemented)
    print(f"{len(fns)} functions in {len(api.scopes)} scopes ({len(fns) - stubs} implemented, {stubs} stubs)")
    for key in api.dropped:
        print(f"left out (a longer overload with defaults covers it): {key}")


if __name__ == "__main__":
    main()
