#!/usr/bin/env python3
"""Clicks through oe-editor without a person: the mod dialogs, recent mods, recovery of unsaved
changes, the "Save changes?" question and, with a game folder, opening a map, picking and editing on it,
saving and recovering it, and editing prototypes and lights.

    python3 -I tools/editor_ui_test.py <oe-editor> [<game dir>]

Everything is written under a temporary folder; the game folder is only read. The system's folder
dialog cannot be driven: "Browse..." is given its answer by the script. Exit status 1 if a flow
fails. OE_UI_JOBS: how many groups of flows run at once (default 3)."""

import concurrent.futures
import os
import pathlib
import subprocess
import sys
import tempfile


def run(editor, root, name, script, *args):
    """One run of the editor with a script; its stderr, or None if it failed."""
    file = root / f"{name}.script"
    file.write_text("\n".join(script) + "\n", encoding="utf-8")
    command = [editor, "--hidden", "--config-dir", str(root / "config"), "--ui-script", str(file), *args]
    done = subprocess.run(command, capture_output=True, text=True, errors="replace", timeout=600)
    if done.returncode != 0:
        print(f"FAIL {name}: exit {done.returncode}")
        print("\n".join(done.stderr.splitlines()[-15:]))
        return None
    return done.stderr


class Flows:
    def __init__(self):
        self.failed = 0

    def check(self, name, ok):
        print(f"{'ok  ' if ok else 'FAIL'} {name}")
        self.failed += 0 if ok else 1


def mods(editor, root, flows):
    new = root / "newmod"
    out = run(editor, root, "new-mod", [
        "click menu.file", "click menu.new_mod", "wait dialog.folder",
        "click dialog.folder", f"type {new}", "click dialog.id", "type uitest",
        "click dialog.name", "type UI test", "click dialog.ok", "project newmod", "gone dialog.ok",
        "log map Maps/first/map.toml", "loaded", "edited no",
        "settled", "key shift+f9", "frames 6", "click properties.picture", "frames 6",
        "scroll properties.panel 0 -80", "frames 6", "click properties.picture.render", "frames 6", "scroll properties.panel 0 -80",
        "frames 5", "wait properties.picture.preview", "click properties.picture.sharpen",
        "click properties.picture.Brightness 0.1 0.5",
        "click properties.picture.Contrast 0.3 0.5", "click properties.picture.Colour 0.7 0.5",
        "click properties.picture.sharpen", "click properties.picture.use", "edited yes",
        "key ctrl+z", "edited no", "key shift+f9",
    ])
    flows.check("New mod, render and adjust its map picture, apply and undo",
                out is not None and (new / "mod.toml").is_file()
                and (new / "Maps" / "first" / "map.toml").is_file())

    out = run(editor, root, "bake", [
        "project none", "click menu.file", "click menu.recent", "click menu.recent.0",
        "project newmod", "click menu.file", "click menu.bake", "log Bake finished with 0 errors",
    ])
    flows.check("Bake saved project writes the first map and manifest",
                out is not None and (new / ".oe-bake" / "Maps" / "first.oemap").is_file()
                and (new / ".oe-bake" / "manifest.toml").is_file())

    out = run(editor, root, "recent-mods", [
        "project none", "click menu.file", "click menu.recent", "click menu.recent.0",
        "project newmod", "click menu.file", "click menu.close_mod", "project none",
    ])
    flows.check("Recent mods opens the last one, Close mod closes it", out is not None)

    out = run(editor, root, "open-mod", [
        "project none",
        # A folder that is not there: the dialog says so and stays.
        "click menu.file", "click menu.open_mod", "wait dialog.folder", "click dialog.folder",
        f"type {root / 'missing'}", "click dialog.ok", "frames 5", "wait dialog.ok", "project none",
        "click dialog.cancel", "gone dialog.ok",
        # The same through "Browse...".
        f"folder {new}", "click menu.file", "click menu.open_mod", "click dialog.browse",
        "click dialog.ok", "project newmod", "gone dialog.ok",
    ])
    flows.check("Open mod...: a wrong folder is refused, Cancel, Browse... and Open", out is not None)


def unsaved_changes(editor, root, flows):
    def left_behind(name):
        """A test document with changes that a run never saved."""
        file = root / name / "doc.toml"
        file.parent.mkdir()
        ok = run(editor, root, f"{name}-edit", ["frames 30"], "--test-document", str(file),
                 "--test-edits") is not None
        return ok, file

    def saved(file):
        return file.is_file() and b"Hydrant" in file.read_bytes()

    ok, file = left_behind("recover")
    out = run(editor, root, "recover", [
        "wait recovery.recover", "click recovery.recover", "gone recovery.recover",
        "click menu.file", "click action.Save", "log saved doc.toml",
    ], "--test-document", str(file))
    flows.check("Recover brings the changes back and Save writes them", ok and out is not None and saved(file))

    ok, file = left_behind("discard")
    out = run(editor, root, "discard", [
        "wait recovery.discard", "click recovery.discard", "gone recovery.discard",
        "log unsaved changes discarded", "frames 5",
    ], "--test-document", str(file))
    flows.check("Discard drops them", ok and out is not None and not saved(file)
                and any(root.joinpath("discard").rglob("*discarded*")))

    for button, kept in (("unsaved.save", True), ("unsaved.dont_save", False)):
        folder = root / button
        folder.mkdir()
        file = folder / "doc.toml"
        out = run(editor, root, button, [
            "frames 10", "click menu.file", "click action.Quit", "wait unsaved.cancel",
            "click unsaved.cancel", "gone unsaved.cancel", "click menu.file", "click action.Quit",
            f"wait {button}", f"click {button}",
            # The editor has quit by now: getting further would mean it had not.
            "frames 30", "wait no-such-widget",
        ], "--test-document", str(file), "--test-edits")
        flows.check(f"Save changes?: Cancel stays, then {button.split('.')[1]} quits",
                    out is not None and saved(file) == kept)


def asset_icons(editor, root, flows):
    def size():
        for line in (root / "config" / "preferences.ini").read_text(encoding="utf-8").splitlines():
            if line.startswith("asset_icon"):
                return float(line.split("=")[1])
        return 0

    out = run(editor, root, "icons-larger", ["frames 5", "click assets.search", "key ctrl+equal", "key ctrl+equal",
                                             "key ctrl+minus", "frames 3"],
              "--project", str(root / "newmod"))
    larger = size()
    out = out is not None and run(editor, root, "icons-normal", ["frames 5", "click assets.search", "key ctrl+0",
                                                                 "frames 3"], "--project", str(root / "newmod"))
    flows.check("Ctrl + and - resize the asset browser's icons, and the size is remembered",
                out is not None and 7 < larger < 7.5 and size() == 6)


def roads(editor, root, flows):
    """The road tools on a new mod's empty map, saved and opened again."""
    def run(*args):
        """Each run starts in the simple mode, which the editor would remember."""
        kept = root / "config" / "preferences.ini"
        lines = kept.read_text(encoding="utf-8").splitlines() if kept.is_file() else []
        kept.write_text("\n".join(x for x in lines if not x.startswith("roads_advanced")) + "\n", encoding="utf-8")
        return globals()["run"](*args)
    folder = root / "roadmod"
    script = [
        "click menu.file", "click menu.new_mod", "wait dialog.folder", "click dialog.folder",
        f"type {folder}", "click dialog.id", "type roadmod", "click dialog.name", "type Roads",
        "click dialog.ok", "project roadmod", "gone dialog.ok", "log map Maps/first/map.toml", "loaded",
        "edited no", "settled", "key 7", "frames 20",
        # A crossroads by itself; a roundabout on it; bulldoze; each undone in one step.
        "click tool.Road", "wait road.tool.draw", "click viewport 0.2 0.45", "click viewport 0.8 0.45", "roads 1",
        "key escape", "click viewport 0.4 0.15", "click viewport 0.4 0.75", "roads 4", "key escape",
        "click road.tool.roundabout", "click viewport 0.42 0.45", "roads 8", "key ctrl+z", "roads 4",
        "key ctrl+y", "roads 8", "key ctrl+z", "roads 4",
        "click road.tool.bulldoze", "click viewport 0.7 0.45", "roads 3", "key ctrl+z", "roads 4",
        # Lanes, a bridge over a road joins nothing, traffic, and every tool of the advanced mode.
        "click road.tool.draw", "click road.ahead.more", "click road.back.more", "click road.strip.verge",
        *["click road.lift.more"] * 5, "click viewport 0.65 0.2", "click viewport 0.65 0.75", "roads 5",
        "key escape", "click road.play", "frames 60", "click road.play",
        "click road.mode", "click road.tool.links", "click viewport 0.4 0.45", "click road.tool.sign",
        "click road.tool.junction", "click viewport 0.4 0.45", "frames 5", "click road.control",
        "click road.control.5", "frames 5", "key ctrl+s", "edited no",
    ]
    out = run(editor, root, "roads", script)
    file = folder / "Maps" / "first" / "network" / "roads.toml"
    text = file.read_text(encoding="utf-8") if file.is_file() else ""
    flows.check("Roads: crossroads, roundabout, bulldoze, bridge, traffic, signals, undo and save",
                out is not None and text.count("[[segment]]") == 5 and '"signals"' in text)
    out = run(editor, root, "roads-again", [
        "loaded", "settled", "roads 5", "edited no"], "--project", str(folder), "--map", "Maps/first/map.toml")
    flows.check("Roads: the saved map opens with the same roads", out is not None)
    # Close up a road starts from any lane of another one, not only from its middle line; a spline joins too.
    joined = root / "joinmod"
    out = run(editor, root, "roads-join", [
        "click menu.file", "click menu.new_mod", "wait dialog.folder", "click dialog.folder",
        f"type {joined}", "click dialog.id", "type joinmod", "click dialog.name", "type Join",
        "click dialog.ok", "project joinmod", "gone dialog.ok", "loaded", "settled", "key 7", "frames 20",
        "click tool.Road", "wait road.mode", "click road.mode", "click viewport 0.2 0.4", "click viewport 0.8 0.4",
        "roads 1", "key escape", "scroll viewport 0 12", "frames 20",
        "click viewport 0.5 0.1", "click viewport 0.5 0.3", "roads 3", "click viewport 0.65 0.45", "roads 4", "key ctrl+z", "roads 3",
    ])
    flows.check("Roads: close up, a road joins another from any of its lanes", out is not None)
    # On from a road's end with every snap off, with that road's lanes; and to an existing road's table and back.
    going = root / "goingmod"
    out = run(editor, root, "roads-continue", [
        "click menu.file", "click menu.new_mod", "wait dialog.folder", "click dialog.folder",
        f"type {going}", "click dialog.id", "type goingmod", "click dialog.name", "type Going",
        "click dialog.ok", "project goingmod", "gone dialog.ok", "loaded", "settled", "key 7", "frames 20",
        "click tool.Road", "wait road.mode", "click road.mode", "frames 3",
        "click road.snap.roads", "click road.snap.angle", "click road.snap.guides",
        "click road.lane.addright", "frames 3", "click viewport 0.3 0.3", "click viewport 0.45 0.3", "roads 1", "key escape",
        "click road.lane.remove.2", "frames 3", "click viewport 0.7 0.2", "click viewport 0.8 0.2", "roads 2", "key escape",
        "click viewport 0.45 0.3", "wait road.lane.pick.2", "click viewport 0.6 0.3", "roads 3", "key escape",
        "menu-click viewport 0.35 0.3", "wait road.remove", "click viewport 0.6 0.3", "wait road.node.continue",
        "click road.node.continue", "click viewport 0.75 0.4", "roads 4", "key escape", "key ctrl+s", "edited no",
    ])
    text = (going / "Maps" / "first" / "network" / "roads.toml")
    text = text.read_text(encoding="utf-8") if text.is_file() else ""
    # Four stretches, but the first, second and last one share their nodes: 4 + 2.
    flows.check("Roads: a road goes on from its end without snaps and with its lanes; right-click changes one",
                out is not None and text.count("[[node]]") == 6)
    # One lane out of a lane of a road and into another road's, with every snap off.
    merge = root / "mergemod"
    out = run(editor, root, "roads-lane", [
        "click menu.file", "click menu.new_mod", "wait dialog.folder", "click dialog.folder",
        f"type {merge}", "click dialog.id", "type mergemod", "click dialog.name", "type Merge",
        "click dialog.ok", "project mergemod", "gone dialog.ok", "loaded", "settled", "key 7", "frames 20",
        "click tool.Road", "wait road.mode", "click road.mode", "frames 3",
        "click road.lane.addright", "frames 3", "click viewport 0.3 0.2", "click viewport 0.8 0.2", "roads 1", "key escape",
        "click viewport 0.3 0.5", "click viewport 0.8 0.5", "roads 2", "key escape",
        "click road.tool.lane", "click viewport 0.35 0.23", "click viewport 0.5 0.35", "click viewport 0.65 0.51",
        "roads 6", "key ctrl+s", "edited no",
    ])
    text = merge / "Maps" / "first" / "network" / "roads.toml"
    text = text.read_text(encoding="utf-8") if text.is_file() else ""
    flows.check("Roads: a single lane goes from one road's lane to another's",
                out is not None and "lane_a" in text and "lane_b" in text and text.count(".link]]") >= 2)
    # The keyboard and the wheel instead of the buttons; Alt+wheel leaves the view alone.
    keyed = root / "keymod"
    out = run(editor, root, "roads-keys", [
        "click menu.file", "click menu.new_mod", "wait dialog.folder", "click dialog.folder",
        f"type {keyed}", "click dialog.id", "type keymod", "click dialog.name", "type Keys",
        "click dialog.ok", "project keymod", "gone dialog.ok", "loaded", "settled", "key 7", "frames 20",
        "key t", "wait road.tool.draw", "click viewport 0.2 0.45", "click viewport 0.8 0.45", "roads 1", "key escape",
        "click viewport 0.4 0.15", "click viewport 0.4 0.75", "roads 4", "key escape",
        "key r", "wait road.radius.auto", "camera remember", "scroll viewport 0 -3 alt", "camera still",
        "click viewport 0.4 0.45", "roads 8", "key ctrl+z", "roads 4",
        "key b", "range-click viewport 0.3 0.45", "roads 3", "key ctrl+z", "roads 4",
        "key v", "click viewport 0.7 0.45", "wait road.remove", "key up", "key right", "key right", "key a", "frames 3",
        "key x", "roads 3", "key ctrl+z", "roads 4",
        "key f1", "frames 5", "key f1", "key p", "frames 30", "key p",
        "key m", "wait road.tool.lane", "key k", "key m", "gone road.tool.lane", "key ctrl+s", "edited no",
    ])
    text = keyed / "Maps" / "first" / "network" / "roads.toml"
    text = text.read_text(encoding="utf-8") if text.is_file() else ""
    speeds = [line for line in text.splitlines() if line.startswith("speed")]
    flows.check("Roads: tools, lanes, speed and sizes by keys and Alt+wheel",
                out is not None and text.count("[[segment]]") == 4 and len(set(speeds)) == 2)
    # The advanced mode: a crossroads traced without a surface, lanes, a link, signals and a rule by table.
    out = run(editor, root, "roads-trace", [
        "loaded", "settled", "key 7", "frames 20", "click tool.Road", "wait road.mode", "click road.mode", "frames 3",
        "click road.lane.copy.1", "frames 3", "click road.lane.addright", "frames 3", "click road.lane.type.3", "frames 3", "key escape",
        "click road.lane.remove.3", "frames 3",
        "click viewport 0.75 0.2", "click viewport 0.75 0.45", "frames 5", # it ends on a road: finished
        "click road.tool.edit", "click viewport 0.75 0.3", "wait road.lane.pick.2", "click road.lane.back.1",
        "click road.lane.left.2", "edited yes",
        "click road.tool.links", "click viewport 0.4 0.45", "wait road.link.0.1", "click road.link.0.1", "frames 3",
        "click road.rules", "wait road.control", "frames 3", "click road.crossing.0", "frames 3",
        "click road.tool.sign", "click viewport 0.75 0.3", "wait road.sign.kind.0", "click road.sign.back.0",
        "key ctrl+s", "edited no",
    ], "--project", str(folder), "--map", "Maps/first/map.toml")
    text = file.read_text(encoding="utf-8") if file.is_file() else ""
    flows.check("Roads: advanced mode traces lanes without a surface; links, rules and signs by table",
                out is not None and '"hidden"' in text and ".link]]" in text and ".sign]]" in text)
    # A lane traced onto a road at a low angle merges; Escape stays in the tools; the mode is kept.
    traced = root / "slipmod"
    out = run(editor, root, "roads-slip", [
        "click menu.file", "click menu.new_mod", "wait dialog.folder", "click dialog.folder",
        f"type {traced}", "click dialog.id", "type slipmod", "click dialog.name", "type Slip",
        "click dialog.ok", "project slipmod", "gone dialog.ok", "loaded", "settled", "key 7", "frames 20",
        "click tool.Road", "wait road.mode", "click road.mode", "frames 3",
        "click road.lane.remove.0", "frames 3", "click road.lane.addright", "frames 3",
        "click viewport 0.2 0.2", "click viewport 0.8 0.2", "roads 1", "key escape", "key escape", "key escape",
        "wait road.lane.remove.1", "click road.lane.remove.1", "frames 3",
        "click viewport 0.25 0.35", "click viewport 0.6 0.21", "roads 3", "key ctrl+s", "edited no",
    ])
    text = traced / "Maps" / "first" / "network" / "roads.toml"
    text = text.read_text(encoding="utf-8") if text.is_file() else ""
    kept = (root / "config" / "preferences.ini").read_text(encoding="utf-8")
    flows.check("Roads: a traced lane merges into a lane, Escape stays in the tools, the mode is remembered",
                out is not None and "lane_b" in text and "roads_advanced = true" in kept)


def packing(editor, root, flows):
    mod = root / "newmod"
    out = run(editor, root, "pack", [
        "project newmod", "click menu.file", "click menu.pack", "wait pack.checked", "click pack.ok",
        "log Written", "click pack.cancel", "gone pack.ok",
    ], "--project", str(mod))
    packed = root / "newmod.oemod"
    flows.check("Pack mod writes one .oemod beside the mod",
                out is not None and packed.exists() and packed.stat().st_size > 0)


def maps(editor, root, flows, game):
    out = run(editor, root, "open-map", [
        "log assets:", "click menu.file", "click menu.open_map", "click menu.map.base:Maps/m01.e4m",
        "loaded", "log map base:Maps/m01.e4m",
    ], game)
    flows.check("File > Open map opens a map", out is not None)

    pick = [
        "log assets:", "wait assets.open_map", "click assets.open_map", "loaded",
        "log map base:Maps/m01.e4m",
        # Outliner to viewport: search, frame the first match, select another, then point at the
        # middle of the picture, where the framed one is.
        "click outliner.search", "type prototypes/vehicles", "wait outliner.row.1", "double-click outliner.row.1",
        "remember", "frames 10", "click outliner.row.2", "differs", "click viewport 0.5 0.5", "same",
        # Viewport to outliner: the row of what was pointed at is in view and marked.
        "wait outliner.selected",
        # A hidden layer is not picked.
        "click outliner.shown.Vehicles", "frames 5", "click viewport 0.5 0.5", "differs",
        "click outliner.shown.Vehicles",
    ]
    out = run(editor, root, "pick", pick, "--select-asset", "Maps/m01.e4m", game)
    flows.check("Open map from the asset browser; Outliner and viewport select both ways; layers",
                out is not None)


def editing(editor, root, flows, game):
    open_map = ["log assets:", "key space", "wait palette.query", "type open map base:maps/m01.e4m",
                "key enter", "loaded", "log map base:Maps/m01.e4m", "frames 5", "settled"]

    # Without the mouse: select, duplicate, move, turn, delete, undo all of it, redo, place.
    keyboard = open_map + [
        "edited no", "key rbracket", "remember", "key ctrl+d", "objects +1", "differs", "edited yes",
        "remember", "key right", "moved", "remember", "key lbracket", "key delete", "objects -1",
        "key ctrl+z", "objects 0", "key ctrl+z", "key ctrl+z", "key ctrl+z", "edited no", "key ctrl+y",
        "edited yes", "key ctrl+z",
        "key rbracket", "remember", "key ctrl+c", "key ctrl+v", "objects +1", "key ctrl+z", "objects 0",
        "key space", "wait palette.query", "type place prototypes/objects", "key enter", "frames 5",
        "key enter", "objects +1", "key escape", "key ctrl+z", "objects 0", "edited no",
    ]
    out = run(editor, root, "keyboard", keyboard, game)
    flows.check("Keyboard only: open a map, select, duplicate, nudge, delete, undo, paste, place",
                out is not None)

    # A drag of the gizmo is one step.
    drag = open_map + [
        "key rbracket", "key f", "frames 10", "key w", "wait gizmo.x", "remember", "drag gizmo.x 80 0",
        "moved", "edited yes", "key ctrl+z", "unmoved", "edited no", "key ctrl+y", "moved",
        "key e", "frames 3", "wait gizmo.z", "key w", "key h", "selected none",
        "key alt+h", "key ctrl+z", "key ctrl+z", "key ctrl+z", "edited no",
    ]
    out = run(editor, root, "drag", drag, game)
    flows.check("Gizmo drag moves and is undone in one step; hide and unhide", out is not None)

    # Blender's keys: grab along X by a typed amount, turn, scale, duplicate and grab, delete with
    # X and Backspace; each one step. Without following the ground, so that the numbers are exact.
    transforms = open_map + [
        "key rbracket", "key f", "key 7", "log view: top", "key b", "frames 20", "remember",
        "key g", "key x", "key 2", "key enter", "offset 100 0 0", "edited yes",
        "key ctrl+z", "unmoved", "edited no",
        "key g", "key y", "key minus", "key 1", "key escape", "unmoved", "edited no",
        "key r", "key 4", "key 5", "key enter", "edited yes", "key ctrl+z", "edited no",
        "key s", "key 2", "key enter", "edited yes", "key ctrl+z", "edited no",
        "key shift+d", "key x", "key 3", "key enter", "objects +1", "offset 150 0 0",
        "key ctrl+z", "objects 0", "edited no", "unmoved",
        "key x", "objects -1", "key ctrl+z", "objects 0",
        "key backspace", "objects -1", "key ctrl+z", "objects 0",
        "key ctrl+backspace", "objects -1", "key ctrl+z", "objects 0", "edited no",
        "wait inspector.position", "key n", "gone inspector.position", "key n", "wait inspector.position",
        "key alt+a", "selected none",
    ]
    out = run(editor, root, "transforms", transforms, game)
    flows.check("Transforms: G, R, S and Shift+D with axes and numbers; X, Backspace and Cmd+Backspace delete",
                out is not None)

    # Areas (phase 4): draw a trigger and a virtual object with clicks and Enter, change a field,
    # move the shape with G, delete a point, undo all of it.
    areas = open_map + [
        "key 7", "log view: top", "frames 10",
        "click tool.Add", "click tool.add.Trigger",
        "click viewport 0.4 0.4", "click viewport 0.6 0.4", "click viewport 0.6 0.6", "key enter",
        "selected Trigger", "edited yes", "wait inspector.field.height",
        "click inspector.field.target", "type engine_1", "key enter",
        "key g", "frames 3", "key escape", "selected Trigger",
        "click tool.Add", "click tool.add.Virtual object",
        "click viewport 0.2 0.2", "click viewport 0.3 0.2", "click viewport 0.3 0.3", "click viewport 0.2 0.3",
        "key enter", "selected Virtual",
        "key ctrl+z", "selected Trigger", "key ctrl+z", "key ctrl+z", "edited no",
    ]
    out = run(editor, root, "areas", areas, game)
    flows.check("Areas: draw a trigger and a virtual object, set a field, G and Escape, undo it all",
                out is not None)

    landscape = open_map + [
        "key 7", "log view: top", "frames 10",
        "click tool.Terrain", "wait terrain.brush", "key rbracket", "wait terrain.brush",
        "drag viewport 70 30", "edited yes", "key ctrl+z", "edited no",
        "key ctrl+y", "edited yes", "key ctrl+z", "edited no",
        "click tool.Add", "click tool.add.Street", "click viewport 0.4 0.4", "click viewport 0.6 0.4",
        "click viewport 0.6 0.6", "key enter", "selected Street", "edited yes",
        "click road.round", "key ctrl+z", "edited yes", "key ctrl+z", "edited no",
    ]
    out = run(editor, root, "landscape", landscape, "--size", "1280x1100", game)
    flows.check("Terrain stroke, redo, street creation and bend rounding", out is not None)

    # Check live meshes, including removal and restoration, without saving or reloading.
    surfaces = open_map + ["key kp_7", "log view: top", "frames 10", "remember any"]
    for kind in ("Liquid", "Detail polygon", "Decal"):
        surfaces += ["click tool.Add", f"click tool.add.{kind}", "click viewport 0.4 0.4"]
        if kind != "Decal":
            surfaces += ["click viewport 0.6 0.4", "click viewport 0.6 0.6", "key enter"]
        surfaces += ["surfaces +1", "key ctrl+z", "surfaces 0", "key ctrl+y", "surfaces +1",
                     "key ctrl+z", "surfaces 0", "edited no"]
    out = run(editor, root, "surfaces", surfaces, game)
    flows.check("Surfaces: liquid, detail polygon and decal redraw on edit, undo and redo", out is not None)

    # A touchpad: two fingers orbit, with Shift pan, with Ctrl zoom, pinch zooms; a wheel still zooms
    # and a list scrolls without moving the view. A tap on a handle nudges nothing; the two-finger
    # click has the menu.
    touchpad = open_map + [
        "key rbracket", "key f", "frames 10", "camera remember",
        "scroll viewport 0.6 -1.3", "camera orbited", "camera remember",
        "scroll viewport 1.5 0.8 shift", "camera panned", "camera remember",
        "scroll viewport 0 -1.7 ctrl", "camera zoomed", "camera remember",
        "pinch viewport 1.3", "camera zoomed", "frames 40", "camera remember",
        "scroll viewport 0 1", "camera zoomed", "camera remember",
        "scroll outliner.search 0 -3.5", "camera still",
        # The front view pans up and down with two fingers, and two fingers leave it.
        "key 1", "log view: front", "camera remember", "scroll viewport 0 1.5 shift", "camera lifted",
        "scroll viewport 1.5 0.5", "log view: perspective", "frames 40",
        "key f", "frames 10", "key w", "wait gizmo.x", "remember", "drag gizmo.x 2 1", "unmoved", "edited no",
        "menu-click viewport 0.5 0.5", "wait menu.duplicate", "click menu.duplicate", "key x", "key 1",
        "key enter", "objects +1", "key ctrl+z", "objects 0", "edited no",
    ]
    out = run(editor, root, "touchpad", touchpad, game)
    flows.check("Touchpad: orbit, pan, zoom, pinch; tap nudges nothing; context menu", out is not None)

    # A prototype opens on its own from an object of the map, and from the asset browser.
    out = run(editor, root, "edit-object", open_map + [
        "key rbracket", "wait inspector.edit", "click inspector.edit", "loaded", "gone tool.Measure",
    ], game)
    from_browser = run(editor, root, "edit-asset", [
        "log assets:", "wait assets.edit", "click assets.edit", "loaded", "wait tool.Lights",
    ], "--select-asset", "Prototypes/Vehicles/Ambulance/nef.e4p", game)
    flows.check("Edit opens a prototype from the map's Inspector and from the asset browser",
                out is not None and from_browser is not None)

    # The browser's Place button, the environment, and leaving an edited map.
    browser = [
        "log assets:", "wait assets.place", "key space", "wait palette.query",
        "type open map base:maps/m01.e4m", "key enter", "loaded", "frames 5", "remember any",
        "click assets.place", "frames 5", "click viewport 0.5 0.5", "objects +1", "edited yes",
        "click tool.Environment", "wait environment.Night", "click environment.Night",
        "click environment.rain", "click viewport 0.1 0.9", "settled",
        "click menu.file", "click menu.open_map", "click menu.map.base:Maps/m02.e4m", "wait map.keep",
        "click map.keep", "edited yes",
        "click menu.file", "click menu.open_map", "click menu.map.base:Maps/m02.e4m", "wait map.drop",
        "click map.drop", "loaded", "log map base:Maps/m02.e4m", "edited no",
    ]
    out = run(editor, root, "browser-place", browser, "--search", "hydrant01", "--kinds", "prototype",
              "--select-asset", "Prototypes/Objects/Street/hydrant01.e4p", game)
    flows.check("Place from the asset browser; environment preview; dropping an edited map asks",
                out is not None)

    # A mouse: the middle button orbits, pans and zooms; Alt stands in for it; a plain drag selects
    # with a box and leaves the view. Front and top views pan in the screen's plane. Home frames all,
    # and flying leaves or keeps where it got.
    out = run(editor, root, "navigate", open_map + [
        "key rbracket", "key period", "camera remember",
        "drag viewport 80 40 middle", "camera orbited", "camera remember",
        "drag viewport 60 40 middle shift", "camera panned", "camera remember",
        "drag viewport 0 -60 middle ctrl", "camera zoomed", "camera remember",
        "drag viewport 60 40 alt", "camera orbited", "camera remember",
        "drag viewport 40 40", "camera still",
        "key 1", "log view: front", "camera remember", "drag viewport 0 80 middle shift", "camera lifted",
        "key 7", "log view: top", "camera remember", "drag viewport 60 80 middle shift", "camera slid",
        "key home", "camera remember", "key shift+f", "log view: perspective", "frames 3", "key w",
        "frames 3", "key escape", "frames 3", "log view: orthographic", "camera still",
        "key shift+f", "frames 3", "drag viewport 60 20", "camera moved", "camera remember",
        "drag viewport 40 40", "camera still",
    ], game)
    flows.check("Mouse navigation: orbit, pan, zoom, front-view pan, box drag, fly and back",
                out is not None)

    # Blender-like views on a map: top with the number row and by the gizmo (orthographic, picking
    # works), an orbit goes back to perspective, 5 toggles.
    out = run(editor, root, "views", [
        "loaded", "settled", "click menu.file", "click menu.open_map", "click menu.map.base:Maps/m02.e4m",
        "loaded", "settled",
        "key 7", "log view: top", "frames 20", "click viewport 0.5 0.5", "wait outliner.selected",
        "key 1", "log view: front", "frames 20", "click nav.z", "log view: top", "frames 20",
        "click nav.z", "log view: bottom", "frames 20",
        "drag viewport 80 40 middle", "log view: perspective",
        "key 5", "log view: orthographic", "click nav.ortho", "log view: perspective",
        "key kp_3", "log view: right",
    ], game)
    flows.check("Views: number row and gizmo snap, ortho picking, orbiting returns to perspective",
                out is not None)


def saving(editor, root, flows, game):
    mod = root / "mapmod"
    native = mod / "Maps" / "m01" / "map.toml"
    out = run(editor, root, "map-mod", [
        "click menu.file", "click menu.new_mod", "wait dialog.folder",
        "click dialog.folder", f"type {mod}", "click dialog.id", "type maptest",
        "click dialog.ok", "project mapmod", "log map Maps/first/map.toml",
    ])
    flows.check("Maps: a mod project to save into", out is not None)

    def files():
        return {p.relative_to(mod): p.read_bytes() for p in (mod / "Maps" / "m01").rglob("*") if p.is_file()}

    # An original map saved into the mod keeps its history: undo dirties it, redo cleans it.
    out = run(editor, root, "map-import", [
        "log assets:", "click menu.file", "click menu.open_map", "click menu.map.base:Maps/m01.e4m",
        "loaded", "log map base:Maps/m01.e4m", "key rbracket", "remember", "key ctrl+d", "objects +1", "edited yes",
        "click menu.file", "click action.Save", "log saved as Maps/m01/map.toml", "edited no",
        "key ctrl+z", "edited yes", "key ctrl+y", "edited no",
    ], game, str(mod))
    flows.check("Maps: Save puts an original map into the mod as a native map",
                out is not None and native.is_file() and (native.parent / "floor" / "floor.toml").is_file())
    saved = files()

    reopen = ["log assets:", "click menu.file", "click menu.open_map", "click menu.map.Maps/m01/map.toml",
              "log map Maps/m01/map.toml"]
    out = run(editor, root, "map-unsaved", reopen + [
        "loaded", "edited no", "key rbracket", "remember", "key ctrl+d", "objects +1", "frames 5",
    ], game, str(mod))
    flows.check("Maps: the saved map opens again; a run that ends leaves its files alone",
                out is not None and files() == saved)

    out = run(editor, root, "map-recover", [
        "log assets:", "click menu.file", "click menu.open_map", "click menu.map.Maps/m01/map.toml",
        "wait recovery.recover", "click recovery.recover", "gone recovery.recover", "loaded", "edited yes",
        "click menu.file", "click action.Save", "log saved Maps/m01/map.toml", "edited no",
    ], game, str(mod))
    changed = [name for name, data in files().items() if saved.get(name) != data]
    flows.check("Maps: unsaved changes are offered again and Save writes them",
                out is not None and 1 <= len(changed) <= 2)
    saved = files()

    out = run(editor, root, "map-switch", reopen + [
        "loaded", "key rbracket", "remember", "key ctrl+d", "edited yes",
        "click menu.file", "click menu.open_map", "click menu.map.base:Maps/m02.e4m",
        "wait map.save", "click map.save", "log map base:Maps/m02.e4m", "loaded", "edited no",
    ], game, str(mod))
    flows.check("Maps: leaving an edited map asks, and Save saves it", out is not None and files() != saved)

    out = run(editor, root, "map-again", [
        "log assets:", "click menu.file", "click menu.open_map", "click menu.map.base:Maps/m01.e4m",
        "loaded", "log map base:Maps/m01.e4m", "key rbracket", "remember", "key ctrl+d",
        "click menu.file", "click action.Save", "log save: Maps/m01/ is there already", "edited yes",
    ], game, str(mod))
    flows.check("Maps: saving the original again does not overwrite the saved one", out is not None)


def renaming(editor, root, flows, game):
    mod = root / "renamemod"
    out = run(editor, root, "rename-mod", [
        "click menu.file", "click menu.new_mod", "wait dialog.folder",
        "click dialog.folder", f"type {mod}", "click dialog.id", "type renametest",
        "click dialog.ok", "project renamemod", "log map Maps/first/map.toml",
    ])
    flows.check("Rename: a mod project", out is not None)
    folder = mod / "Prototypes" / "Objects"
    folder.mkdir(parents=True, exist_ok=True)
    source = pathlib.Path(game) / "Data" / "Prototypes" / "Objects" / "Street" / "hydrant01.e4p"
    (folder / "oe_old.e4p").write_bytes(source.read_bytes())

    def chunks():
        return "".join(p.read_text(encoding="utf-8") for p in (mod / "Maps" / "first").rglob("chunk.toml"))

    out = run(editor, root, "rename", [
        "log assets:", "click menu.file", "click menu.open_map", "click menu.map.Maps/first/map.toml",
        "log map Maps/first/map.toml", "loaded", "wait assets.place", "remember any",
        "click assets.place", "frames 5", "click viewport 0.5 0.5", "objects +1",
        "wait assets.rename", "click assets.rename", "wait rename.name",
        "click rename.cancel", "gone rename.name",
        "click menu.file", "click action.Save", "log saved Maps/first/map.toml",
        "click assets.rename", "wait rename.name", "click rename.name", "key ctrl+a", "type oe_new",
        "click rename.ok", "log renamed Prototypes/Objects/oe_old.e4p to Prototypes/Objects/oe_new.e4p, 1 maps",
        "loaded", "edited no",
    ], "--select-asset", "Prototypes/Objects/oe_old.e4p", game, str(mod))
    flows.check("Rename in the asset browser moves the file and the saved map follows",
                out is not None and (folder / "oe_new.e4p").is_file() and not (folder / "oe_old.e4p").exists()
                and "oe_new.e4p" in chunks() and "oe_old.e4p" not in chunks())


def new_prototype(editor, root, flows, game):
    mod = root / "newproto_mod"
    out = run(editor, root, "newproto-mod", [
        "click menu.file", "click menu.new_mod", "wait dialog.folder", "click dialog.folder", f"type {mod}",
        "click dialog.id", "type newproto", "click dialog.ok", "project newproto_mod", "loaded",
    ], game)
    flows.check("New prototype: a mod project", out is not None)
    model = next(p for p in (pathlib.Path(game) / "Data" / "Models" / "Objects" / "Street").iterdir()
                 if p.name.lower() == "hydrant01.v3o")
    out = run(editor, root, "newproto", [
        "log assets:", "key ctrl+n", "wait new.name", "click new.query", "type hydrant01", "frames 5",
        f"click new.model.Models/Objects/Street/{model.name}", "click new.name", "type Red Pump",
        "frames 3", "click new.create", "gone new.create", "loaded", "wait tool.Vehicle",
    ], game, str(mod))
    made = mod / "Prototypes" / "Objects" / "Red_Pump.oeproto.toml"
    flows.check("New prototype from a model writes the file and opens it", out is not None and made.exists())


def vehicle_parts(editor, root, flows, game):
    mod = root / "partsmod"
    out = run(editor, root, "parts-project", [
        "click menu.file", "click menu.new_mod", "wait dialog.folder",
        "click dialog.folder", f"type {mod}", "click dialog.id", "type partsmod",
        "click dialog.ok", "project partsmod", "loaded", "settled",
    ])
    flows.check("Vehicle project", out is not None)
    vehicle = "Prototypes/Vehicles/Ambulance/nef.e4p"
    saved = mod / "Prototypes/Vehicles/Ambulance/nef.oeproto.toml"
    opening = ["loaded", "settled", "frames 8", "click tool.Vehicle", "frames 5"]
    save = ["click menu.file", "click action.Save", "log saved nef.oeproto.toml"]
    out = run(editor, root, "vehicle-parts", opening + [
        "click vehicle.commands", "click vehicle.command", "type TestLocker", "key enter",
        "click vehicle.add.Doors", "frames 4", "type nef_door", "frames 5", "click vehicle.result",
        "frames 4", "click vehicle.entrance", "click vehicle.duplicate", "click vehicle.rotate.Z",
        "click viewport 0.5 0.5", "key ctrl+z", "key ctrl+shift+z",
        "key s", "key y", "key 2", "key enter",
        "click tool.Lights", "wait lights.patterns", "click tool.Vehicle",
    ] + save, game, str(mod), vehicle)
    text = saved.read_text(encoding="utf-8") if saved.exists() else ""
    flows.check("Vehicle commands, attach and duplicate doors, place, undo, switch to lights, save",
                out is not None and "TestLocker" in text and text.lower().count("nef_door") >= 3
                and "ScaleY = 2" in text)
    out = run(editor, root, "vehicle-native", opening + [
        "click vehicle.Doors.2", "remember any", "key w", "wait gizmo.x",
        "drag gizmo.x 55 0", "moved", "key ctrl+z", "unmoved",
        "key g", "key x", "key 1", "key enter", "offset 65 0 0",
        "key g", "key y", "key 2", "key escape", "offset 65 0 0",
        "key ctrl+z", "unmoved", "key ctrl+shift+z", "offset 65 0 0", "key ctrl+z",
        "key r", "key z", "key 9", "key 0", "key enter", "key ctrl+z",
        "key s", "key 2", "key enter", "key ctrl+z",
        "key shift+d", "key z", "key 1", "key enter", "offset 0 0 65", "key ctrl+z",
        "click vehicle.Doors.2", "click vehicle.remove", "key ctrl+z",
    ] + save, game, str(mod), str(saved.relative_to(mod).as_posix()))
    flows.check("Native vehicle gizmo, G/R/S, duplicate, delete and undo",
                out is not None and saved.read_text(encoding="utf-8") == text)

    # The strip behind the name: imported, one of the engine's, undone, back to the service's.
    strip = root / "North shore.png"
    strip.write_bytes((pathlib.Path(__file__).parent.parent / "data/engine/OpenEmery/UI/Hud/livery_police.png")
                      .read_bytes())
    native = str(saved.relative_to(mod).as_posix())
    out = run(editor, root, "livery-import", opening + [
        f"folder {strip}", "click prototype.livery", "wait livery.import", "click livery.import", "gone livery.import",
    ] + save, game, str(mod), native)
    named = saved.read_text(encoding="utf-8")
    flows.check("Livery: an imported picture goes into the mod and is named by the vehicle",
                out is not None and 'OELivery = "OpenEmery/Liveries/North_shore.png"' in named
                and (mod / "OpenEmery/Liveries/North_shore.png").exists())
    out = run(editor, root, "livery-choose", opening + [
        "click prototype.livery", "wait livery.north_shore", "click livery.search", "type fire", "frames 3",
        "click livery.fire", "gone livery.search",
    ] + save, game, str(mod), native)
    flows.check("Livery: one of the engine's",
                out is not None and "UI/Hud/livery_fire.png" in saved.read_text(encoding="utf-8"))
    out = run(editor, root, "livery-default", opening + [
        "click prototype.livery", "wait livery.search", "key escape", "gone livery.search",
        "click prototype.livery", "wait livery.service default", "click livery.service default",
        "gone livery.search", "key ctrl+z", "frames 3", "key ctrl+shift+z", "frames 3",
    ] + save, game, str(mod), native)
    flows.check("Livery: back to the service's, undone and done again",
                out is not None and "OELivery" not in saved.read_text(encoding="utf-8"))


def prototype_types(editor, root, flows, game):
    mod = root / "partsmod"  # created by vehicle_parts
    opening = ["loaded", "settled", "frames 8", "click tool.Vehicle", "frames 5"]

    def choose(label, query):
        return [f"click prototype.select.{label}", "frames 4", f"type {query}", "frames 4",
                "click prototype.result", "frames 3"]

    def check(path, actions, expected, *options):
        name = path.split("/")[-1]
        saved = mod / "Prototypes" / (path + ".oeproto.toml")
        out = run(editor, root, name, opening + actions + [
            "click menu.file", "click action.Save", f"log saved {saved.name}",
        ], *options, game, str(mod), "Prototypes/" + path + ".e4p")
        text = saved.read_text(encoding="utf-8").lower() if saved.exists() else ""
        flows.check(f"Prototype {name}", out is not None and expected(text))

    check("Persons/Police/policeman_m",
          ["click prototype.vest 0.6 0.5", "click prototype.animations", "frames 3",
           "click prototype.play"] + choose("Preview", "arrest") +
          ["click prototype.default", "click prototype.add_clip"],
          lambda s: "oevest" in s and s.count('name = "arrest"') >= 2)
    check("Objects/Stones/boulder06",
          ["click prototype.flags", "frames 4", "click flags.2147483648", "click prototype.flags",
           "frames 4", "click properties.all", "frames 4", "click properties.prototype", "click property.CastShadow",
           "scroll sidebar.content 0 -200", "frames 6", "click property.TerrainClass",
           "frames 3", "click option.Truck", "click property.Flags", "frames 3", "click flags.4",
           "click viewport 0.1 0.3", "frames 4",
           "click preview.collisions", "click preview.handles", "click preview.model", "frames 3",
           "click preview.model", "scroll sidebar.content 0 200", "frames 6", "click prototype.physics",
           "click physics.add", "key ctrl+z",
           "key ctrl+shift+z"],
          lambda s: s.count('name = "rigidbody"') == 2 and "castshadow = 0" in s
          and "terrainclass = 2" in s and "flags = -2147483644" in s, "--size", "1920x1440")
    check("Houses/Dummy/m14_dummy",
          ["click prototype.fire", "click fire.add", "click preview.fire"] + choose("Material", "houselarge"),
          lambda s: 'name = "firechild"' in s and 'material = "houselarge"' in s)
    check("OpenHouses/ruin10/ruin10_floor",
          ["click preview.parts", "click vehicle.Walls.0", "click vehicle.duplicate", "key escape"],
          lambda s: s.count("ruin10_wall_floorpiece03.e4p") == 2)
    check("Objects/Particles/tuthousefire01", choose("Emitter", "smokegrenade"),
          lambda s: 'modelname = "smokegrenade"' in s)


def lights(editor, root, flows, game):
    mod = root / "lightsmod"
    out = run(editor, root, "lights-mod", [
        "click menu.file", "click menu.new_mod", "wait dialog.folder",
        "click dialog.folder", f"type {mod}", "click dialog.id", "type lightstest",
        "click dialog.ok", "project lightsmod",
    ])
    flows.check("Lights: a mod project to save into", out is not None)
    vehicle = "Prototypes/Vehicles/Ambulance/nef.e4p"
    saved = mod / "Prototypes" / "Vehicles" / "Ambulance" / "nef.oeproto.toml"
    opening = ["loaded", "wait tool.Lights", "click tool.Lights", "wait lights.patterns", "settled"]

    # Opening converts the vehicle: every lamp is a row of its own; three go with Backspace, one
    # step undone and redone, and the file written has three lamps fewer than the unchanged one.
    out = run(editor, root, "lights-converted", opening + [
        "click lights.search", "type lamp", "wait row.lamp.0",
        "click menu.file", "click action.Save", "log saved nef.oeproto.toml",
    ], game, str(mod), vehicle)
    whole = saved.read_text(encoding="utf-8") if saved.is_file() else ""
    lamps = whole.count("[[lamp]]")
    flows.check("Lights: opening converts the vehicle, saving writes every lamp",
                out is not None and lamps > 3 and "[[node]]" in whole and 'kind = "prototype"' in whole)
    out = run(editor, root, "lights-delete", opening + [
        "click lights.search", "type lamp", "wait row.lamp.0", "click row.lamp.0",
        "range-click row.lamp.2", "key backspace", "key ctrl+z", "key ctrl+shift+z",
        "click menu.file", "click action.Save", "log saved nef.oeproto.toml",
    ], game, str(mod), vehicle)
    text = saved.read_text(encoding="utf-8") if saved.is_file() else ""
    flows.check("Lights: delete three lamps with Backspace, undo, redo, save",
                out is not None and lamps > 3 and text.count("[[lamp]]") == lamps - 3)
    saved.unlink(missing_ok=True)  # the next flows start from the vehicle as it is

    # Convert the vehicle's own lights to patterns, add a beacon on the model, paint a step, save.
    out = run(editor, root, "lights-edit", opening + [
        "click lights.patterns", "frames 5", "click lights.add_beacon", "click viewport 0.5 0.5",
        "wait row.beacon.beacon", "click lights.add_pattern", "wait pattern.blank", "click pattern.blank", "wait sequencer.add_row",
        "click lights.add", "click viewport 0.5 0.55", "wait row.light.light",
        "click sequencer.add_row", "wait row_for.light", "click row_for.light", "wait sequencer.grid",
        "drag sequencer.grid 60 0", "click tool.Environment", "wait environment.Night",
        "click environment.Night", "click viewport 0.05 0.95", "settled",
        "click menu.file", "click action.Save", "log saved nef.oeproto.toml",
    ], game, str(mod), vehicle)
    text = saved.read_text(encoding="utf-8") if saved.is_file() else ""
    flows.check("Lights: patterns, add a beacon, a light and a pattern row, save the prototype",
                out is not None and all(part in text for part in (
                    "[[lights.beacon]]", "[[lights.pattern]]", "stage3", 'id = "light"')))

    # The same keys on lights: two grabbed along X by a number, turned, duplicated, hidden.
    out = run(editor, root, "lights-transforms", opening + [
        "wait row.light.blue_9", "click row.light.blue_9", "add-click row.light.blue_10", "remember any",
        "key g", "key x", "key 0", "key period", "key 2", "key enter", "offset 13 0 0",
        "key ctrl+z", "offset 0 0 0", "key s", "key 2", "key escape", "offset 0 0 0",
        "key r", "key z", "key 9", "key 0", "key enter", "offset 0 0 0", "key ctrl+z",
        "key shift+d", "key z", "key 1", "key enter", "offset 0 0 65", "key ctrl+z", "click row.light.blue_9",
        "add-click row.light.blue_10", "offset 0 0 0",
    ], game, str(mod), vehicle)
    flows.check("Lights: G, R, S and Shift+D on the selected lights", out is not None)

    # A taken over lamp: its corona moved, its glow opened in edit mode, a polygon of its own. A tall window,
    # so that the inspector shows the fields without scrolling.
    (root / "config" / "preferences.ini").write_text(
        "window_width = 1600\nwindow_height = 1800\nshow_history = false\n", encoding="utf-8")
    out = run(editor, root, "lights-shapes", opening + [
        "wait row.light.blue_9", "click row.light.blue_9", "wait light.quad", "click light.quad",
        "wait shapes.done", "key tab", "gone shapes.done", "wait light.add_polygon", "click light.add_polygon",
        "click viewport 0.5 0.5", "click viewport 0.53 0.5", "click viewport 0.52 0.54", "key enter",
        "wait light.polygon.0", "wait shapes.done", "click row.light.blue_9", "wait light.move_corona.0",
        "click light.move_corona.0", "wait lamp.position", "drag lamp.9 40 -40", "settled",
        "click menu.file", "click action.Save", "log saved nef.oeproto.toml",
    ], game, str(mod), vehicle)
    text = saved.read_text(encoding="utf-8") if saved.is_file() else ""
    flows.check("Lights: move a lamp's corona, open its glow, add a polygon, save them",
                out is not None and all(part in text for part in (
                    "[[lamp]]", "[[lights.light.polygon]]", "[lights.light.quad]")))

    # Edit mode on that polygon: all of it grabbed, an edge extruded and taken back, a corner deleted.
    out = run(editor, root, "lights-edit-mode", opening + [
        "wait row.light.blue_9", "click row.light.blue_9", "wait light.edit_shapes", "key tab", "wait shapes.done",
        "wait light.polygon.0", "click light.polygon.0", "wait corner.0.0", "remember any",
        "key g", "key z", "key 1", "key enter", "offset 0 0 65", "key ctrl+z", "offset 0 0 0",
        "click corner.0.0", "add-click corner.0.1", "wait shapes.extrude", "click shapes.extrude",
        "wait corner.0.4", "key escape", "gone corner.0.4", "click shapes.subdivide", "wait corner.0.3",
        "key ctrl+z", "gone corner.0.3", "key tab", "gone shapes.done", "wait light.id",
    ], game, str(mod), vehicle)
    flows.check("Lights: edit mode: grab, extrude and cancel, subdivide and undo, leave", out is not None)

    # Several at once: a range by Shift, deleted and brought back as one step; copy and paste;
    # one added with Ctrl and removed by its row's button.
    out = run(editor, root, "lights-several", opening + [
        "wait row.light.blue_9", "click row.light.blue_10", "range-click row.light.light",
        "wait selection.remove", "click selection.remove", "gone row.light.blue_10", "gone row.light.light",
        "key ctrl+z", "wait row.light.light", "click row.light.light", "key ctrl+c", "key ctrl+v",
        "wait row.light.light_2", "click row.light.light", "add-click row.light.light_2", "wait selection.remove",
        "click delete.row.light.light_2", "gone row.light.light_2", "wait row.light.light",
        "click tool.Lights", "wait unsaved.dont_save", "click unsaved.dont_save", "gone unsaved.dont_save",
    ], game, str(mod), vehicle)
    flows.check("Lights: select a range, delete and undo it, copy and paste, remove by the row's button",
                out is not None)

    # It comes back; a removal is undone, then dropped on closing.
    out = run(editor, root, "lights-again", opening + [
        "wait row.beacon.beacon", "click row.beacon.beacon", "key delete", "gone row.beacon.beacon",
        "key ctrl+z", "wait row.beacon.beacon", "key ctrl+y", "gone row.beacon.beacon",
        "click tool.Lights", "wait unsaved.cancel", "click unsaved.cancel", "gone unsaved.cancel",
        "click tool.Lights", "wait unsaved.dont_save", "click unsaved.dont_save", "gone unsaved.dont_save",
        "click tool.Lights", "wait row.beacon.beacon",
    ], game, str(mod), vehicle)
    flows.check("Lights: reopened; remove, undo, redo; \"Don't save\" keeps the file",
                out is not None and saved.is_file() and saved.read_text(encoding="utf-8") == text)

    # A legacy mod folder is written into too, after one question; its .e4p stays where it was and
    # nothing of the editor is left in it but the new file.
    legacy = root / "legacymod"
    (legacy / "Prototypes" / "Vehicles" / "Ambulance").mkdir(parents=True)
    (legacy / "E4MOD.info").write_text("<e4mod><mod name=\"Old\" author=\"a\" major=\"1\" minor=\"3\"/></e4mod>")
    converted = legacy / "Prototypes" / "Vehicles" / "Ambulance" / "nef.oeproto.toml"
    out = run(editor, root, "lights-legacy", opening + [
        "click lights.search", "type lamp", "wait row.lamp.0", "click row.lamp.0", "key backspace",
        "click menu.file", "click action.Save", "wait legacy.save", "click legacy.save",
        "log saved nef.oeproto.toml",
    ], game, str(legacy), vehicle)
    left = sorted(p.name for p in legacy.rglob("*") if p.is_file())
    flows.check("Lights: a legacy mod folder gets the converted prototype after a question, nothing else",
                out is not None and converted.is_file() and not (legacy / ".oe-editor").exists()
                and left == sorted(["E4MOD.info", "nef.oeproto.toml"]))


def bug_report(editor, root, flows):
    out = run(editor, root, "bug-report", [
        "click menu.help", "click menu.report_bug", "wait bug.note", "click bug.note", "type The road is gone",
        "click bug.attach", "click bug.cancel", "gone bug.note",
    ])
    flows.check("Report a bug opens with a picture and closes, nothing sent", out is not None)


def main():
    if len(sys.argv) not in (2, 3):
        print(__doc__, file=sys.stderr)
        return 2
    editor = str(pathlib.Path(sys.argv[1]).resolve())
    # Each group has a folder and settings of its own, so that groups can run side by side.
    groups = [[mods, unsaved_changes, asset_icons, packing, roads, bug_report]]
    options = []
    if len(sys.argv) == 3:
        options = [str(pathlib.Path(sys.argv[2]).resolve())]
        groups += [[maps, editing], [saving], [renaming, new_prototype], [vehicle_parts, prototype_types],
                   [lights]]
    basic = groups[0]

    def run_group(group):
        flows = Flows()
        with tempfile.TemporaryDirectory(prefix="oe-editor-ui-") as folder:
            root = pathlib.Path(folder).resolve()
            # Test number-row shortcuts on every platform, including PCs that default to the keypad.
            (root / "config").mkdir()
            (root / "config" / "preferences.ini").write_text("emulate_numpad = true\n", encoding="utf-8")
            for flow in group:
                flow(editor, root, flows, *([] if group is basic else options))
        return flows.failed

    jobs = int(os.environ.get("OE_UI_JOBS", "3"))
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, jobs)) as pool:
        failed = sum(pool.map(run_group, groups))
    print(f"{failed} flows failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
