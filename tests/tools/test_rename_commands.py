#!/usr/bin/env python3
"""Self-test of tools/rename_commands.py on a small synthetic mod.

Run: python3 -I tests/tools/test_rename_commands.py
"""
import contextlib
import io
import os
import struct
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "tools"))
import rename_commands  # noqa: E402


def u32(*values):
    return struct.pack(f"<{len(values)}I", *values)


def f32(*values):
    return struct.pack(f"<{len(values)}f", *values)


def wide(s):
    """.e4p string: no terminator."""
    return u32(len(s)) + s.encode("utf-16-le")


def lstr16(s):
    return wide(s) + b"\0\0"


def lstr8(s):
    return u32(len(s)) + s.encode("latin-1") + b"\0"


def groups(*nodes):
    return u32(len(nodes)) + b"".join(u32(1) + n for n in nodes)


def node(name, children=(), attrs=()):
    out = wide(name) + groups(*children) + u32(len(attrs))
    for key, value in attrs:
        out += wide(key) + u32(4) + wide(value)
    return out


def e4p(commands):
    command_nodes = [node("command", attrs=[("name", c)]) for c in commands]
    # An attribute outside <commands> that equals a command name must stay.
    proto = node("Prototype", [node("commands", command_nodes)], [("Name", "EmptyCar")])
    return wide("mod:Prototypes/x.e4p") + groups(proto)


def xml(commands):
    body = "".join(f'\r\n      <command name="{c}" />' for c in commands)
    text = ('<Prototype Name="EmptyCar">\r\n    <!-- <command name="EmptyCar"/> -->\r\n'
            f"    <commands>{body}\r\n    </commands>\r\n    <commands />\r\n</Prototype>\r\n")
    return b"\xff\xfe" + text.encode("utf-16-le")


def e4m(commands, minimap_label="", conditions=()):
    empty_poly = u32(0x101, 0) + b"\0"
    out = b"EM3M" + u32(0x103, 0x124) + b"\0" + u32(9, 1, 1) + b"\0\0" + lstr8("mod:Maps/x.eft")
    out += empty_poly * 2 + u32(1, 0)
    out += u32(2, 0x103, 2, 7) + lstr16("Truck") + f32(*[0] * 6) + u32(0x118, 0)
    out += lstr16("Street") + lstr16("mod:Prototypes/x.e4p") + u32(0) + f32(*[0] * 12) + u32(1, 0, 0, 0)
    out += lstr8("none") + u32(len(commands)) + b"".join(lstr8(c) for c in commands)
    out += u32(0xFFFFFFFF, 0, 1, 0) + b"\0" + u32(0x80, 0xFFFFFFFF) + b"\0" + u32(0) + b"\0\0"
    out += lstr16("") + u32(0x101)
    out += u32(0, 0, 0, 0, 0, 0, 0, 0, 0)  # liquids .. spawn points, with the two reserved counts
    out += u32(12, 0, 0, 0) + bytes(23) + lstr8("t.tga")  # time, entry points
    out += u32(0, 0, 0) + bytes(24) + u32(0, 0) + lstr8("") + u32(0, 0)
    out += bytes(16) + u32(3, 0, 0, 0) + lstr8(minimap_label) + u32(0)
    out += bytes(125) + bytes(65536) + u32(0) + bytes(20) + bytes(24) + u32(0)
    out += u32(0, len(conditions)) + b"".join(conditions) + bytes(8)
    return out


def script(command, held="EmptyCar"):
    # `held` is the literal no command call takes: never renamed.
    return (f'// AssignCommand("EmptyCar") in a comment\r\n'
            f'object Other : CommandScript {{ void f(GameObject v) {{\r\n'
            f'  v.AssignCommand("{command}"); if (v.HasCommand("{command}")) v.RemoveCommand("{command}");\r\n'
            f'  v.PushActionExecuteCommand(ACTION_APPEND, "{command}", &v, 0, false);\r\n'
            f'  Game::ExecuteCommand("{command}", &v); v.SetAnimation("{held}"); }} }};\r\n'
            f'const char USED[] = "{command}"; const char UNUSED[] = "{held}";\r\n'
            f'void g(GameObject v, bool b) {{ v.AssignCommand(USED); v.SetIcon(UNUSED);\r\n'
            f'  v.AssignCommand(b ? ("{command}") : "Other"); }}\r\n'
            f'object EmptyCar : CommandScript {{ }};\r\n').encode("latin-1")


def strings(command):
    text = ('<strings>\r\n<string name="40_84_ac">1</string>\r\n'
            f'<string name="40_84_ac_0">{command}</string>\r\n'
            f'<string name="{command}">Vystoupit</string>\r\n'
            '<string name="hint">EmptyCar</string>\r\n</strings>\r\n')
    return b"\xff\xfe" + text.encode("utf-16-le")


def mod_files(command):
    return {
        "Prototypes/x.e4p": e4p(["GoHome", command]),
        "Prototypes/y.e3p": xml([command, "GoHome"]),
        "Maps/x.e4m": e4m([command, "GoHome"]),
        "Scripts/Game/Command/a.script": script(command),
        "Strings/command.xml": strings(command),
    }


class RenameCommands(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.mod = os.path.join(self.tmp.name, "mod")
        self.backup = os.path.join(self.tmp.name, "backup")
        for path, data in mod_files("EmptyCar").items():
            self.put(path, data)

    def tearDown(self):
        self.tmp.cleanup()

    def put(self, path, data):
        full = os.path.join(self.mod, path)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, "wb") as f:
            f.write(data)

    def get(self, path, root=None):
        with open(os.path.join(root or self.mod, path), "rb") as f:
            return f.read()

    def run_tool(self, *args, mapping="emptycar=OECoreLeaveVehicle"):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = rename_commands.main([self.mod, "--map", mapping, "--backup", self.backup, *args])
        return code, out.getvalue() + err.getvalue()

    def assert_files(self, expected):
        for path, data in expected.items():
            self.assertEqual(self.get(path), data, path)

    def test_rename_preserves_minimap_label_and_mission_conditions(self):
        condition = u32(0x104) + lstr8("EmptyCar") + u32(4) + lstr16("Target") + bytes(12) + lstr8("Msg") + b"\0"
        self.put("Maps/x.e4m", e4m(["EmptyCar"], "EmptyCar", [condition]))
        code, out = self.run_tool()
        self.assertEqual(code, 0, out)
        self.assertEqual(self.get("Maps/x.e4m"), e4m(["OECoreLeaveVehicle"], "EmptyCar", [condition]))

    def test_dry_run_writes_nothing(self):
        code, out = self.run_tool("--scripts", "--strings", "--dry-run")
        self.assertEqual(code, 0, out)
        self.assertIn("emptycar -> OECoreLeaveVehicle: 12 changes", out)
        self.assert_files(mod_files("EmptyCar"))
        self.assertFalse(os.path.exists(self.backup))

    def test_renames_everything_byte_exact_and_backs_up(self):
        code, out = self.run_tool("--scripts", "--strings")
        self.assertEqual(code, 0, out)
        self.assert_files(mod_files("OECoreLeaveVehicle"))
        for path, data in mod_files("EmptyCar").items():
            self.assertEqual(self.get(path, self.backup), data, path)
        self.assertIn("script object declared under the old name", out)
        code, out = self.run_tool("--scripts", "--strings")
        self.assertEqual(code, 0, out)
        self.assertIn("0 files written", out)

    def test_scripts_and_strings_are_opt_in(self):
        code, out = self.run_tool()
        self.assertEqual(code, 0, out)
        expected = mod_files("OECoreLeaveVehicle")
        expected["Scripts/Game/Command/a.script"] = script("EmptyCar")
        expected["Strings/command.xml"] = strings("EmptyCar")
        self.assert_files(expected)
        self.assertIn("rename with --scripts", out)
        self.assertIn("rename with --strings", out)

    def test_shorter_name_and_duplicate_warning(self):
        code, out = self.run_tool(mapping="EmptyCar=GoHome")
        self.assertEqual(code, 0, out)
        self.assertEqual(self.get("Prototypes/x.e4p"), e4p(["GoHome", "GoHome"]))
        self.assertIn("'gohome' is now listed 2 times", out)

    def test_refuses_and_writes_nothing(self):
        for path, data in (("Prototypes/broken.e4p", e4p(["EmptyCar"])[:-3]),
                           ("Maps/broken.e4m", e4m(["EmptyCar"]) + b"\0")):
            self.put(path, data)
            code, out = self.run_tool()
            self.assertEqual(code, 2, out)
            self.assertIn(path, out)
            self.assert_files(mod_files("EmptyCar"))
            self.assertFalse(os.path.exists(self.backup))
            os.remove(os.path.join(self.mod, path))

    def run_drop(self, *args, drop="EmptyCar"):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = rename_commands.main([self.mod, "--drop", drop, "--backup", self.backup, *args])
        return code, out.getvalue() + err.getvalue()

    def test_drop_refuses_a_prototype_that_lists_it(self):
        code, out = self.run_drop()
        self.assertEqual(code, 2, out)
        self.assertIn("--drop cannot remove", out)
        self.assert_files(mod_files("EmptyCar"))
        self.assertFalse(os.path.exists(self.backup))

    def test_drop_removes_it_from_maps_only(self):
        os.remove(os.path.join(self.mod, "Prototypes/x.e4p"))
        os.remove(os.path.join(self.mod, "Prototypes/y.e3p"))
        # a map whose only command goes, and one where it is in the middle
        self.put("Maps/only.e4m", e4m(["EmptyCar"]))
        self.put("Maps/middle.e4m", e4m(["GoHome", "emptycar", "Other"]))
        code, out = self.run_drop("--scripts", "--strings")
        self.assertEqual(code, 0, out)
        self.assertEqual(self.get("Maps/x.e4m"), e4m(["GoHome"]))
        self.assertEqual(self.get("Maps/only.e4m"), e4m([]))
        self.assertEqual(self.get("Maps/middle.e4m"), e4m(["GoHome", "Other"]))
        self.assertIn("emptycar -> (dropped): 3 changes", out)
        self.assertIn("dropped command: remove the use by hand", out)
        # scripts and strings are listed, never edited
        self.assertEqual(self.get("Scripts/Game/Command/a.script"), script("EmptyCar"))
        self.assertEqual(self.get("Strings/command.xml"), strings("EmptyCar"))
        self.assertEqual(self.get("Maps/x.e4m", self.backup), e4m(["EmptyCar", "GoHome"]))
        code, out = self.run_drop()
        self.assertEqual(code, 0, out)
        self.assertIn("0 files written", out)

    def test_drop_and_map_together(self):
        os.remove(os.path.join(self.mod, "Prototypes/x.e4p"))
        os.remove(os.path.join(self.mod, "Prototypes/y.e3p"))
        self.put("Maps/x.e4m", e4m(["GoHome", "Other", "EmptyCar"]))
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = rename_commands.main(
                [self.mod, "--map", "GoHome=Home", "--drop", "EmptyCar", "--backup", self.backup])
        self.assertEqual(code, 0, out.getvalue() + err.getvalue())
        self.assertEqual(self.get("Maps/x.e4m"), e4m(["Home", "Other"]))

    def test_a_name_cannot_be_renamed_and_dropped(self):
        with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
            rename_commands.main([self.mod, "--map", "EmptyCar=GoHome", "--drop", "emptycar"])


if __name__ == "__main__":
    unittest.main()
