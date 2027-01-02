# oe-editor: how it is built, run and used

The editor of OpenEmery (milestone M8). What it is to become: [editor-plan.md](editor-plan.md)
(decision D-097). This file says what exists.

Status: **phase 0 is done** (window with dockable panels, camera, hotkeys, crash report, documents
with undo, save and recovery, mod projects, asset browser, view of legacy maps) and **phase 1 is built:
placing and editing objects on a map**. A map's placed objects can be selected, placed, moved,
turned, scaled, aligned, copied, grouped, hidden, locked, deleted and given values of their own, with
full undo, and **phase 2 is built: maps are saved as [native maps](formats/native-map.md)**, with
autosave and recovery. **Phase 3 has a first bake and runtime reader**. Streets,
areas, paths, points and map properties are editable (phase 4). [Terrain](#terrain) and [roads](#roads) have their first authoring tools (phases 9 and 11).
**Phase 8a is built: the light editor**
([Lights](#lights)), and **phase 5 is built in part: native prototypes** (D-116): opening a legacy prototype converts it whole
to [`.oeproto.toml`](formats/native-prototype.md), with a property inspector. Phases 6 and 7 have [prototype inspectors](#prototype-editing), animation preview and attachment tools. Earlier builds ran on
macOS and Windows. The current bake and surface changes were checked on Linux (Vulkan, GCC).
[What was checked where](#what-is-checked-and-what-is-not) lists the gaps.

## Build and run

The [Windows installer](game.md#windows-developer-preview) includes the editor by
default. Choose **OpenEmery Editor** from Start to browse the game selected in setup.

It is built with the viewer (`OE_BUILD_VIEWER`, needs SDL3); `-DOE_BUILD_EDITOR=OFF` skips it.

```bash
tools/heavy.sh cmake --build --preset dev --target oe-editor
```

```bash
./build/dev/apps/oe-editor/oe-editor --map Maps/freeplay.e4m "reference/game/911 - First Responders" "reference/mods/<mod>"
```

The arguments are `[<game dir> [mod dir...] [<path in vfs>]]`: the game's install or `Data` folder,
mod folders mounted over it (the last one is opened as the mod), and a model or a legacy or native (`.oeproto.toml`)
prototype for the viewport. The command-line game folder takes precedence. Without one,
the installed Windows editor uses setup's game folder if it is still valid. Otherwise
the asset browser shows the last remembered game, or nothing on the first start.

| Option | Effect |
|---|---|
| `--size <w>x<h>` | window size (default: as last closed, at first 1600x900) |
| `--config-dir <dir>` | keep layout, preferences and crash reports there instead of the user's folder |
| `--frames <n>` | quit after n frames |
| `--hidden` | no window; draws offscreen and remembers nothing unless `--config-dir` is given |
| `--screenshot <png>` | `--hidden`, then save the whole window after the frames (default 5) once the viewport's shadows are complete |
| `--project <dir>` | open this mod project or legacy mod folder |
| `--map <path>` | open this map (`Maps/freeplay.e4m`; `base:` in front means the game's own, not the mod's) |
| `--select <words>` | with `--map`: select the first thing the Outliner's search finds, and frame it |
| `--check-maps` | hidden: open every map of the mod and the game in turn, point at everything on it and report what cannot be picked (with `--map`, only that one); exit status 1 on a failure |
| `--benchmark <seconds>` | with `--map`: turn the camera around the loaded map without vsync, first as opened, then with the whole map in view; print frame times and quit |
| `--benchmark-edit` | with `--map`: without vsync, drag 1, 100, 1000 and all objects, build an edited scene, undo and redo all of it, the same at night; print each phase's frame times and what the edit itself took |
| `--ui-script <file>` | click and type as the file says (`apps/oe-editor/ui_script.hpp`), then quit |
| `--search <text>`, `--kinds <list>`, `--select-asset <path>` | start the asset browser with this search, these kinds (`prototype,model,texture,sound,map`) and this asset selected |
| `--test-document <file>` | open or start a test document (markers), to try editing, undo, save and recovery |
| `--test-edits` | with `--test-document`: make a few edits at the start (adds, a drag, a rename, a delete, one undo) |

Check without watching it: `oe-editor --screenshot out.png <game dir> <mod dir> <model>`. A hidden
run still needs a GPU and a desktop session (the window exists, it is only not shown).

## Window

- **Menu bar:** File (New mod, Open mod, Recent mods, Close mod, Open map, Close map, Save, Quit),
  Edit (Undo and Redo with the step's name; with a map or lights also Grab, Rotate, Scale, Cut,
  Copy, Paste, Duplicate, Delete, Select all, Hide and the rest; **Settings...** for UI scale,
  asset icon size, camera/input and tool grid defaults), View (Outliner, Properties, Asset browser, Log, Problems, Layers,
  Camera, Frame selection, Frame all, Reset layout), Help (Report a bug, [crash-reports.md](crash-reports.md#bug-reports); About). The open mod's name and the open document's
  name (with `*` when it has unsaved changes) are in the menu bar and the window title.
- **Mode tabs**, after the menus: **Map**, **Prototype**, **Lights**. The lit one is what is being
  edited; a click on another goes there (the last map or prototype if none is shown, asking about
  unsaved changes first), a click on the lit Prototype or Lights closes it. **Edit** in the asset
  browser or on a map object opens the prototype in Prototype mode.
- **Layouts.** Each mode (and the plain preview of a model) has its own docking, kept in
  `layout.ini`: the viewport, the Outliner over Properties on the right, and a strip below with the
  Asset browser and Log (and in Lights mode the Sequencer, in front). Drag a tab to move a panel;
  panels have no close buttons (View menu). Reset layout restores every mode's default.
- **Viewport:** the scene, drawn by the game's renderer. A settings row above it (on a map: axes,
  snap with its steps, follow terrain, grid, Environment) and a column of tool buttons on its left
  (Select, Move, Rotate, Scale; on a map also Measure and Add).
- **Outliner:** what is on the open map or in the prototype; an eye and a lock instead of ticks.
- **Properties:** one panel with a column of tabs: **Selection** (it comes to the front when
  something is selected), **Map** (map properties, only in Map mode) and **History** (every step,
  oldest first; "(saved)" marks what is on disk, a click goes there).
- **Asset browser:** below. **Log:** what the editor loaded and what went wrong (also on stderr).

**Viewport prompts.** What a tool wants next is written at the top of the picture, what just happened at the bottom. With nothing open, maps are opened from **File > Open map** (or the asset browser).

**What is remembered** (`preferences.ini`): the mod, map and prototype that were open, the camera of
the last 16 views, the tool, snap, grid and their steps, and the asset browser's mode, folder and
filters. A start with a window and no `--map` or model path opens the last one again. A hidden run
reopens nothing and leaves cameras alone; given `--config-dir` it keeps the tool and browser settings.

**Small screens.** The editor is used on a 13-inch laptop (checked at 1470×956): labels are one to
three words, explanations are in tooltips and "(?)" marks, rows wrap, names that do not fit end
in "..." and show in full in the tooltip (rule: [editor-plan.md](editor-plan.md) section 4).

Quitting (menu, Ctrl+Q or the window's close button) with unsaved changes asks to save them, drop
them or cancel.

## Maps

**File > New map...** creates a new flat native map (`Maps/<name>/map.toml`) in the open writable mod,
centred on the origin. The dialog (`apps/oe-editor/new_map_dialog.cpp`) offers:

- **Name**: a free one is filled in (`new_map`, `new_map_2`, ...).
- **Size**: Small (8 chunks a side), Usual (16, `655 x 655 m`), 2x, 4x and 8x the side (up to 128), or
  Custom. **Shape** (1:1, 4:3, 3:2, 16:9, 2:1, 3:1) keeps the area about the same, **Swap** turns it
  upright, and **Width** and **Depth** are set on their own in chunks (2048 units, 40.96 m).
- **Ground** height, **Start time**, and **Daylight**: the base game's time gradient, without which the
  time of day has no visible effect.

**File > Open map** lists every map of the mod (first) and the game; a double-click on a map in the
asset browser or its **Open map** button does the same. A legacy map is read into memory
(`editor::MapDocument`): it has no file of its own, and opening it writes nothing. It is loaded from
the open mod's files: opening another
mod loads the same map path again from those (or says it is not there). A map of the game is read as
`base:Maps/...`, so that a mod's file of the same name does not take its place; what the map refers
to is still looked up in the mod first, as the game does.

**Saving** (Ctrl+S, File > Save). A map is saved as a [native map](formats/native-map.md), a folder
`Maps/<name>/` whose `map.toml` is what the lists show (by the folder's name).

- A native map is saved in place; a save writes only the files that changed (a moved object: one
  chunk).
- A legacy map is saved **into the open mod** as `Maps/<its name>/`, and the view is that map from
  then on, with its history. A folder that is there is never overwritten (open its `map.toml`
  instead). Without a mod nothing can be saved. In a legacy mod the editor asks before it makes
  the folder.
- A native map of a mod below the open one, or of the game, can be edited but not saved.
- Opening another map or mod, closing or quitting with unsaved changes asks to **Save**, not to,
  or cancel.
- A native map that is open has the journal, autosave and lock of any document ("Documents, undo
  and recovery"): after a crash it offers to recover before it shows the map. A legacy map has none
  until it is saved.
- **New mod** makes and opens `Maps/first/`, a flat empty map of the usual size (32768 units each
  way, noon).

`oe-tool map-import` converts a legacy map on the command line. KH `freeplay` (9305 objects, 1463
other things; Release, reference laptop, 2026-12-17): 1597 files, 103 MB, written in 0.4 s, read in 0.3 s. The
viewer and server can read the source folder and [baked maps](formats/baked.md).

- **Outliner:** everything on the map in groups: Objects, Houses, Open houses, Vehicles, Persons,
  Streets, Paths, Triggers, Virtual objects, Spawn points, Waiting points, Stopping points, Fire
  objects, Sounds, Liquids, Volumes, Detail polygons, Decals, Entry points, Regions. A thing without
  a name goes by its prototype and map id. **Search** takes words that must all be in the name,
  prototype or `#id`. A click selects (Ctrl-click adds or removes), a double-click frames.
- **Picking:** a click in the viewport selects what is under the pointer, and the Outliner opens its
  group and scrolls to it (a search that would hide it is cleared). Another click at the same place
  selects the next thing under it, so everything can be reached. Lines and points are found first
  (within a few pixels), then meshes and boxes from the front, then areas. An object whose prototype
  has no model is picked at its mark.
- **Inspector:** below ("Editing").
- **Layers** (the eye of each Outliner group, or View > Layers) show or hide a kind, and only shown
  things are picked. Placed objects, liquids, decals and detail polygons are on at first.
  Each layer switches independently. Hiding a liquid also hides its water surface.

## Bake a project

Save changes first. **File > Bake saved project** reads the project on a worker and
opens **View > Problems** with errors, warnings and counts. Use the same operation
from the command line with the game’s Data folder and any lower mods in mount order.

```sh
oe-tool bake --base "/path/to/game/Data" --mod "/path/to/lower-mod" "/path/to/project"
```

The game and lower mods are optional. Only the project's native maps and native
prototypes are baked. The tool resolves inheritance, checks native child references
and cycles, looks for missing models and placed or spawned prototypes, and reports
map settings problems. A missing asset is a warning. A broken source, unresolved
base or child cycle is an error. This check does not inspect every model's textures
or traverse legacy-only child trees.

The output folder is `.oe-bake/`. Mount it above the source mod to use the
`.oemap`, resolved `.oeproto` and minimap `.dds` outputs. It is a cache, not a
standalone release. Files are replaced atomically one at a time. A failed bake can
leave a mix of old and new files. Fix the errors and bake again before using it.
The manifest records input and output fingerprints after success. The baker checks
the actual blocks against the saved inputs, reuses unchanged compressed blocks and
skips identical writes. It still validates all sources and rewrites a changed
container as a whole. It does not prune old outputs after a rename or removal.

## Pack mod

**File > Pack mod** bakes the open mod into one `.oemod` to play, or exports it as a folder without
unused files, on a worker, and lists what is not kept ([modding/packaging.md](modding/packaging.md)).

## Editing a map

Editing starts when the map has loaded. Every change is one step of the map's history (the History
panel, Ctrl+Z, Ctrl+Y); a drag, however long, is one step, and so is a held arrow key. Only placed
objects (objects, houses, open houses, vehicles, persons) can be changed. The row above the picture
holds the tools and their settings.

- **Selecting:** click (Ctrl adds or removes), drag a box (Ctrl adds to the selection),
  A or Ctrl+A all, Alt+A none, `[` `]` the previous or next object of the Outliner. A click on one
  of a group takes the whole group (Alt-click only the one, as does the Outliner).
- **Gizmos** (Q select only, W move, E rotate, Scale in the tool column): arrows and plane squares
  move, rings turn, the boxes at the ends scale one axis, dragging in the middle scales evenly.
  Several objects turn and scale about the primary one and are scaled evenly. **Comma** switches
  between the world's axes and the primary object's (scale is always along the object's own).
  Escape while dragging takes the drag back. A handle does not move until the pointer has, so a
  light tap changes nothing.
- **Right click** (two-finger click, or Control-click on a Mac) on an object: Grab, Rotate, Scale,
  Duplicate and grab, Hide, Delete, Edit prototype.
- **Snap** (Shift+Tab, off at first): moving lands on the grid (step 0.1 to 10 m; 50 game units are
  a metre), turning on the angle step, scaling on tenths; **Ctrl** while moving turns it round.
  **Grid** (Shift+G) draws it on the ground, or upright in a front or side view.
- **Follow ground** (B, on): a moved object stays as high above the terrain as it was. **Drop to
  surface** (Shift+S or End) puts the selection on what is under it: terrain or an object.
- **Measure** (M): click points on the surface; lengths in metres and their sum. Backspace takes the
  last back.
- **Placing:** drag a prototype from the asset browser into the viewport, or select it there and
  press its **Place** button or **P**. A stand-in follows the surface under the pointer; a click places and keeps
  placing (with Shift only this one), R turns it by the angle step, Enter places in the middle of the view, right click or
  Escape stops. A new object takes its kind, category and commands from the map's others of that
  prototype, else from the folder and the prototype; it is "Unnamed".
- **Cut, copy, paste, duplicate, delete:** the clipboard holds text, so it works between maps and two
  editors. Pasted objects get new ids. The name of one object is counted up (`Engine_2`,
  `Engine_3`); a name several share (KH's hydrants are all `water`) is kept. Groups and attached
  objects stay among the copies. Paste puts them at the pointer.
- **Groups** (Ctrl+G, Ctrl+Shift+G), **hide** (H; Alt+H shows all), **lock** (L). Hidden and locked
  are also the eye and lock of each Outliner row. A locked object cannot be picked in the viewport or changed.
  Legacy maps' own named groups are not these (they are shown in the Inspector's record).
- **Align** (Edit menu or search): west, middle or east along X, the same along Y and Z, to the
  primary object's box. **Distribute:** middles, or the gaps between, evenly; needs three.
- **Properties > Selection:** a row of buttons (Frame, Edit, Find, Place more), then sections with
  labels in one column and values in the other: **Transform** (position in metres, rotation in degrees,
  scale; several selected: their middle and "Turn by"), **Object** (name, category, animation, path),
  **Commands** (marked `*` when they differ from the prototype's, with Reset) and **Person** (health and
  life, read only). A change goes to everything selected; "mixed" means they differ. The whole record
  is under **Advanced**.
- **Environment** (button above the picture): time of day (maps with a time gradient), sun direction,
  rain (wet ground and mist; falling drops are not drawn), fog, the map's lamps and windows,
  headlights and blue lights of the vehicles. A preview only.

The scale of an object is kept by the editor and saved in a native map; the original's map format
has none.

Optional parts of an object (`Instantiate 0` entries of its `Children` list) show only if the map
switches them on, as in the game ([e4m.md](formats/e4m.md#object-children)). Hidden ones are not
outlined or picked. The placement preview and thumbnails show the object without them.
**Parts** in the Inspector switches them on or off with a checkbox each (all selected of one
prototype; persons only if they are squad members). Copies and duplicates keep the choice.

Limits: the Outliner groups by kind (not by map group or chunk); the selection is shown as boxes drawn
over everything (the first 400, then one box around all); changing a prototype of placed objects,
person traits, and objects carried by others are not edited; a moved person or vehicle does not take
what the map attached to it along.

## Terrain

Open a map and click the **Terrain** icon (two peaks) in the tool column. The brush appears in **Properties → Selection**.
Drag on the ground to preview a stroke, release to commit one undo step. Escape cancels a stroke,
or leaves terrain mode when idle. **[** and **]** resize the brush. The rings show radius and
the full-strength core. The outer band fades smoothly. A second pass in the same drag does
not accumulate height. Release and drag again to build up a hill.

- **Raise / Lower** change elevation by the step in metres. **Smooth** filters the surrounding
  nine samples. Hold Shift with a sculpt brush to smooth temporarily.
- **Level** blends towards a fixed height. Ctrl-click the terrain to sample a height and switch to
  Level. **Terrace** rounds to the nearest multiple of the step. **Noise** uses the seed and sample
  index, so the pattern stays in place as you move.
- **Elevation and slope mask** limits sculpting to a band of starting elevations and a maximum
  starting slope. Strength controls how far a stroke moves towards the result.
- **Paint** (also the **brush icon** below Terrain) paints with a material: choose it in the panel, drop a ball on the view, or
  click one of the balls already on this map. Radius, Hardness and Strength shape the stroke. Shift erases, **Erase** does so
  always, and Ctrl-click (Cmd on a Mac) picks the material under the pointer. Materials blend by weight on a grid of 0.5 m, so
  finer shapes need a polygon. A stroke is one undo step, and paint follows later height changes. Detail polygons with a
  picture or material of their own, and roads, lie on top of paint. With no tool active, a ball dropped on open ground starts this brush.
  Paint is saved in the native map only ([format](formats/native-map.md)); a map holds up to 64 painted materials.
- **Polygon** uses mounted textures. Search by path, choose a repeat value and drag. Release
  to make one detail polygon around the stroke (at most 128 corners; the middle of a loop is
  filled). Where the cursor leaves the ground the stroke ends, and coming back starts another
  polygon in the same undo step. Painted ground and paving are draped anew after later height
  changes. These overlays leave the floor tiles intact.

Whatever stands or lies on changed ground moves with it, in the same undo step: objects, streets,
paths, areas, points, entry points, decals and imported detail polygons (each vertex by what the
ground under it did). Water (liquids) and cameras stay where they are.

- **Import heightmap** reads a PNG from the mounted assets (for example place it under the mod's
  Textures folder before opening the project). Set the heights for black and white and choose
  which edge is north. **Replace heights** resamples the image bilinearly onto the existing
  grid as one undo step. The native range is −40.64 to +41.27875 m in steps of 1.25 mm.

The viewport updates the changed chunks and adjacent normals during a drag. On commit it refreshes
the water height texture. Terrain holes, blended terrain material layers and resizing the grid
are still planned.

## Roads

The **Road** icon in the tool column opens the road tools: a second column of icons, the options above the picture, and the
**Roads** panel with the presets. It stands in the asset browser's place, which comes back with any other tool. Native maps only; what is stored is described in
[formats/native-map.md](formats/native-map.md#roads), the reasons in D-173. Buttons carry pictograms, and a hint
of at most two words.

**Simple mode** is meant to be known already to anyone who has played Cities: Skylines.

- **Draw**: pick a road below, click (or drag) from point to point. Shapes: straight, curve (start, bend, end) and smooth
  (goes on in an arc). Crossing or meeting a road makes a junction with corners, crossings, lane arrows and right of way.
- **Presets** in five groups, and on every one **-** and **+** for the lanes ahead and back and the speed, switches for
  pavements, verge, parking, bike, bus and emergency lanes, shoulders and median, one way, and the surface.
- **Edit** moves nodes and bends roads. **Upgrade** paints the chosen road over others (Shift+click takes a road's style).
  **Bulldoze** removes. **Junctions** sets lights, main road, all-way stop, crossings. **Roundabout** goes onto the junction or
  road in its reach (Ctrl: exactly where clicked). **Auto** makes it as large as those roads need; a size you set (Alt+wheel, a drag
  or - and +) is used as it is, down to its lanes' half width plus 3 m, and what then has too little room is listed under **Problems**. **Road ends** says where traffic comes in, how
  often, and which vehicles and people.
- Snapping to roads, angles, lengths, guide lines and a grid; height with **Q** and **E** for bridges and ramps.

**Drawing over a bridge**: start on the approach at the level you want. At the default height, **Draw** and
**Trace** follow a visible deck near that level (within 0.5 m) when the ground drops by at least 4.5 m.
Between two level banks, a confirmed deck gets an editable node on the span. Starting on the lower road
keeps it below the bridge. A hollow in the terrain alone is not enough. Hold **Ctrl** to draw without
snapping or automatic height selection, or set the next point's height yourself (**H** for ground).
Existing nodes keep their heights. For sloping decks or missing surfaces, set the height by hand.

**Advanced mode** (the sliders icon) is for maps whose roads are already painted on the ground's picture. It traces them as
lanes and rules and has an interface of its own: no presets and no upgrade tool, tables in the **Roads** panel and
lines over it. A new road there is **Invisible**: it draws no surface and no markings, in the editor or the game, but carries
traffic like any other. Both modes change the same roads, so switching loses nothing; each keeps its own next road. The editor
remembers the mode.
The first row of a lane also moves, copies and removes it; the arrows beside its width set its way.

| Tool | Dock |
|---|---|
| **Trace** | the next road's lanes. **Spline**, the shape it starts with, runs one curve through the clicked points; drag at a point to pull its handle yourself. **Straight** makes corners. Click where a road ends to go on with its lanes, unless you changed the table first. One lane that meets a road at a low angle (some 35°) and runs its way merges into the lane under the pointer, or leaves it, as a **Single lane** does; steeper, or with more lanes, it makes a junction. Right-click a road or node to change it (**Lanes**) |
| **Roundabout** | the ring's lanes, made one way. Set its size to the painted one |
| **Single lane** | one lane from a lane to a lane, for slip roads, merges and turn lanes. Click a lane, at a road's open end or anywhere along it, then points on the way, then the target lane |
| **Lanes** | a column for each lane, from left to right along the road: type, width, way, turns, the line on its right, order. Above them speed, overtaking and surface. A click on a lane in the picture picks its column; Shift+click adds roads, and a change goes to all of them. **Smooth** makes one curve of the selected roads. For a node: position, height, corner radius, **Smooth** or **Corner**, and at a road's end **Continue** |
| **Junction rules** | who goes first, and a row for each road: right of way, crossing; with traffic lights phase, green time and lamp name |
| **Lane links** | lanes in down the side, lanes out along the top, a tick where one leads to the other. Amber rows are set by hand, **Automatic** gives a lane back to the junction. Clicking an incoming and an outgoing lane in the picture does the same |
| **Road rules** | speed limits, overtaking and no entry along a road, each from a distance to the next junction and for one way. A click at the roadside adds one. A rule is not an object: place the post from the asset browser |

**Junctions** make themselves: start or end a road anywhere on another one (any lane, not only its centre line), or draw across it.
Heights 4.5 m or more apart pass over each other. On a slope the snap compares height above the ground, so a ground road still
joins along a hill. A ramp is too steep when its lift changes and the road itself climbs too fast. A road that keeps one lift
may follow a hill, and a level deck is not a climb.
Roads that lie on each other but are not joined get a red **+** and are listed
under **Problems**: click the + with **Junction rules**, or drag the road's end onto the other road with **Lanes**. Without
**Road snap** a new road still joins the ends of others, but not their middle. Ctrl (Cmd on a Mac) draws without joining at the ends.

**Single lanes** hang on one lane of a road, not on its centre line. The road is neither cut open nor narrowed there, and the lane
leaves and arrives along the direction of the lane it hangs on, whatever the snaps say. It takes that lane's type and width and is driven
the way the two lanes are, so it can be drawn from either end. Lanes that face each other are refused. When the road is moved, widened or
gets another lane, the end goes with its lane. Traffic that joins gives way (**Junction rules** changes that); where a lane
leaves, traffic goes either way. Without a target, Enter, Escape or a right click ends it as an open lane. It makes no junction with what it passes over on the way:
traffic there does not look out for each other, so cross a road with **Trace**.

Lines are curves, not chains of straight pieces: they are divided as finely as the zoom needs and coarsely far away. Vehicles
follow the same curves in pieces that turn by at most a few degrees.

A two-way road is drawn along its centre line, the line between the directions. A wider or added lane moves only what
lies outside it, never the lanes of the other direction. A one-way road is drawn along its middle and widens to both sides.

The picture shows every lane's edges (blue outside, yellow between the directions), arrows, and the ways through junctions. Lane
numbers and the letters of a junction's roads (`A2`: road A, lane 2) are the same in the picture and the tables.

**Traffic preview** (the play icon) runs traffic on the roads while they are edited: cars, trucks, buses and emergency vehicles
with the models of the mounted game, people as marks. Without a game vehicles are boxes. It follows the same rules
as the simulation but is not it, and nothing of it is saved. **Properties → Map** has left-hand traffic, the preview's density,
the list of problems (click to go there) and **Convert streets**, which turns a legacy map's streets into roads without a
surface of their own, to go on with in the advanced mode. In the simple mode such **Invisible** roads are drawn as a blue
band with arrows while the road tools are open.

**T** opens the road tools from the keyboard. While they are open these keys are theirs, whatever they do elsewhere; the tool
buttons name them in their hints, and **F1** shows the list over the picture. One table in `apps/oe-editor/road_keys.cpp`.

| Keys | Action |
|---|---|
| D, V, B, J, R, O | draw or trace; edit or lanes; remove roads; junctions; roundabout; road ends |
| U | simple: upgrade |
| S, K, I | advanced: single lane; lane links; road rules |
| M; P; F1 | simple or advanced mode; traffic preview; key list |
| Up, Down or `]` `[` | what the tool is about: more or fewer lanes, a picked lane's width (advanced), the roundabout's size, a node's height, a junction's control |
| Shift+Up, Shift+Down | more, fewer oncoming lanes |
| Right, Left | speed up, down by 10 km/h |
| Shift+Right, Shift+Left | advanced: pick the next lane of the selected road |
| T, Shift+T | simple: next, previous preset |
| W; Y; Z | turn the direction; one way; next shape |
| G; H | all snaps off and on again; height back to 0 |
| Q, E or PageDown, PageUp | lower, raise |
| C or middle click | draw the road under the pointer next |
| Ctrl+C, Ctrl+V | copy a road's style; paste it on the selection or the road under the pointer |
| A or Ctrl+click | select the whole road, to the next junctions, past single lanes that only hang on it (simple: double-click too) |
| X, Delete | remove the selection, else what is under the pointer |
| Backspace | take the last point back; remove the selection |
| Enter, Escape or right click | finish the road; Escape then drops the selection, but never leaves the road tools: click the **Road** icon or another tool for that |
| Ctrl while drawing | no snapping |

| Wheel over the picture | Changes |
|---|---|
| Alt | the same as Up and Down |
| Alt+Shift; Alt+Ctrl | the speed; the height |

Shift+click with **Bulldoze** removes the whole road. Right-click with nothing selected opens the road or node there for changes.

### Streets of legacy maps

The original's streets, for legacy maps. Choose **Add → Street** or press **Shift+F7**, click the centreline points and press Enter. The Streets
layer turns on. Select a street for **Properties → Selection → Road design**. The turquoise outline
shows its width and gold lines preview the lane settings. The profile plots height by vertex.
The inspector reports length, maximum grade, steep sections and nearly coincident points.

- **Alignment and junctions** can round bends, subdivide to a maximum spacing, straighten in plan,
  drape vertices on the terrain, or give the street a constant grade between endpoint heights.
  Subdivide before draping to sample more of the terrain. Connect ends projects onto the closest
  other street within the horizontal and vertical limits. The simulation builds junctions at
  same-level crossings when it loads the map. Select a vertex to change the full width of its
  outgoing segment.
- **Lanes and paths** sets one to four lanes per side. Apply the carriageway width, then create
  parallel path entities. Choose opposing directions for two-way traffic. Select a vehicle
  prototype to also generate a linked spawn point per lane with the specified interval.
  Sidewalks follow the road edges plus the verge. Generated paths, spawns and paving are
  independent copies. Finish the alignment first.
- **Roadbed and paving** cuts or fills terrain to match the street profile, keeping a flat
  shoulder and feathering the outer bank. The street itself, and what already lies at its height
  within that strip (lane paths, say), stays where it is; the rest moves with the ground. Choose a
  texture and repeat to create a detail polygon along the street. Paving needs a non-crossing outline and at most 64 centreline points.
- **Crossings, signals and parking** uses distance along the street and a side relative to its
  direction. The red strip previews a stop line, blue outlines preview parking spaces. A crossing
  creates a pedestrian path. Parking creates named virtual objects for scripts, without assigning
  cars. Check bays for overlap on tight curves.
- To signal a junction, place a stop line on each incoming side. Use the same junction number
  and at least two different groups. Optionally select a mast prototype and its green time.
  Adjust the mast's orientation after placement if needed. The simulation uses the
  [traffic light naming convention](sim.md) and derives phases at load.

## Materials

Materials are `.oemat.toml` files (docs/formats/native-material.md), one of the asset browser's kinds.
Their tiles are balls, drawn on a worker.

- **Make:** "New material" (File menu, the browser's grid menu, or its button with the Materials
  filter alone), "Variant" of a material, "Make material" on a picture (nothing is copied), or
  "Import material..." / "Import folder..." for a zip, folder or pictures. The import card shows the
  recognised maps, which can be changed, the name and the size, and writes `Materials/<name>/`.
- **Edit:** double click opens a window with the ball, presets, and the groups Surface, Normal,
  Height, Coat, Emission, Mapping and Type. A row's round socket is hollow without a map and filled
  with one; it opens the picture picker ("Clear" removes it), and a picture can be dropped on the
  row. Single values offer the channel of a packed picture. Ctrl/Cmd+S, undo and redo act on the
  material while its window has the focus. The map and the shown model change on saving.
- **Surfaces:** a detail polygon's "Material" is a picker of materials and of the pictures under
  `Textures/`, as before; the paint brush has the same. With a material "Repeat" is "Scale", a
  multiplier of the material's size, and there is no blend mode.
- **Drag and drop** from the browser: onto a detail polygon or its "Material" field; onto a model, on
  the map or shown alone, which writes `<model>.materials.toml` into the mod. That changes every
  instance of the model. Each drop is one undo step. A picture can be dropped on polygons only.
  Where polygons overlap, the one made last takes the drop.
- The Materials filter lists all balls at once, without folders. A zip, folder or picture dropped onto the window from the system opens
  the import card (the first one, if several). Materials cannot be renamed in the editor.

## Position markers

On a map, choose **Add → Position marker** and click the terrain. Hold Shift to
place several. Escape or a right-click ends placement. For a vehicle, building
or other prototype, choose the **Prototype** tab and click **+** beside **Position
markers** in the Outliner. This adds a marker at the camera pivot. The group is
hidden in preview and light editing.

Click a dot or an Outliner row to edit it in the Inspector. Ctrl-click to toggle
more markers, or drag a selection box. A multi-selection transforms together.
The Inspector fields edit the primary marker. Double-click a row to center it.
The map Outliner uses the same layer visibility, per-row visibility and lock
checkboxes as Objects. In Edit prototype the marker group uses the same layout
as Children and Doors. Select a row to change **Visible** or **Locked** in the
Inspector. In either editor, L toggles locking, H hides the selection and Alt+H
unhides all. Locked markers remain selectable in the Outliner but cannot be
picked in the viewport, moved, edited or deleted. Visibility and lock flags
are saved with the marker and do not affect gameplay.

Use the Move, Rotate and Scale handles,
local axes, snapping or G/R/S with optional axis keys and numeric input.
Yaw controls the gameplay heading. Optional roll, tilt and scale adjust the
editor's marker axes. On prototypes the Inspector also offers a door selector.
Copies omit equipment keys already assigned in the destination.

**Ctrl+S** saves marker changes to a [companion file](modding/openemery-api.md#position-markers-and-animated-attachments).
Markers have their own undo and redo history while active. The editor prompts
before leaving with unsaved changes. Marker files do not use map autosave.
A marker file is read again when the view is opened again (unsaved markers stay). If it changed on
disk since it was read, saving keeps that version as `<file>.bak`. An empty or repeated marker name
stops only the marker file from being saved, not the map or prototype.

## Map areas, points and properties

The kinds below can be created, changed, deleted, saved and reopened.
The map history records these operations. Hidden and locked work as for objects; the Outliner has a section
for each kind with the same batch select, hide, lock and delete.

| Kind | Draw | Fields in the Inspector |
|---|---|---|
| Trigger | F3 | name, target, height, [trigger flags](sim.md#missions-and-triggers) |
| Virtual object | F5 | name, terrain type (`Specs/terrain.xml`), height |
| Liquid | F4 | effect (`Liquid0` to `Liquid8`, `River0`/`2`/`4`), level (flat at first; it keeps its level when moved) |
| Ambient sound | Shift+F5 | sound file |
| Detail polygon | Shift+F4 | texture, repeat, blend; the triangles are made from the outline |
| Decal | Add menu | texture, width, length, angle; one quad laid on the ground |
| Burning object | F6 | material, inner and outer radius |
| Path | F7 | name, how it is followed (forward, backward, loop, ping-pong) |
| Street | Shift+F7 | name, width, water |
| Spawn point | F9 | path, persons or vehicles, interval, variance, speed, most alive (**unknown** meaning), enabled, escape path, what it makes |
| Waiting point | Shift+F3 | type, size, direction, probability, duration, variance |
| Stopping point | Shift+F8 | name |
| Bridge point | Add menu | name (a volume called `bridge_install N`); a click on each bank. Written into the record's oriented box (formats/e4m.md), both banks at one height, unknown bytes kept |
| Entry, exit | Add menu | land, air or water; distance; direction |
| Camera, start camera | Add menu | name, position, yaw, pitch, roll; "From view" copies the viewport's camera |

Drawing is as in Blender: pick the kind (key, Add menu or Space), **click adds a point**, **Enter or
a click on the first point closes** the shape, Backspace takes the last point back, Escape stops.
Lines (paths, streets) end with Enter (a bridge point after its second bank); points, entries and
cameras take one click. Nothing is extruded: a trigger or virtual object has a height field instead.
A selected area or line shows its corners: a click picks one (Ctrl adds or removes), **Shift+click
on an edge adds a point** there, **G** moves the picked corners (the whole shape when none is
picked), **X** or **Backspace** deletes them (a shape keeps its minimum; below it the whole shape
goes). A point of a drawn shape lies on the surface under the pointer (Ctrl turns snapping round).
A shape with too few points stays open until it has enough.

Entries, exits and cameras are not entities in the file but records of the map's header; the editor
lists them like the rest (ids from a separate range) and writes them back as they were. The start
camera cannot be deleted.

Fields that need more than their name (hints in the editor are two words at most):

- *Trigger:* **Target** limits it to what has this name, empty takes anything. The bits of **Flags** are not
  all decoded; most maps have 48 or 12.
- *Virtual object:* the terrain type decides which units may enter and how fast.
- *Path:* forward and backward run once and delete the object at the end; loop and ping-pong run forever.
- *Street:* **Width** is the stored lane width; the engine takes twice it as the half width
  ([formats/e4m.md](formats/e4m.md)).
- *Spawn point:* typical speeds are 6 for cars and 1.7 to 2 for persons. **Variance** adds random seconds
  to the interval. **What it makes** lists prototypes with weights: `path.e4p=2; other.e4p=1`. One that is
  not enabled at start waits for a script.
- *Waiting point:* **Looks to** is in degrees from east, counter-clockwise, towards the water for a landing
  stage, whose size is about 6 m.
- *Liquid:* `Liquid0` to `Liquid8` are lakes and sea, `River0`/`2`/`4` flow. **Level** moves every point; for a
  sloping stream move the points one by one.
- *Detail polygon:* **Repeat** counts over 2048 units (about 41 m), usually 4 to 12. **Blend** is how it lies on
  the ground: *Blend* covers it with the texture as a picture, by its alpha (the `blend_*` textures);
  *Detail*, the usual one, darkens and lightens the ground, which stays visible; *Modulate* only darkens it.
- *Decal:* setting a size lays a new flat surface in place of the original's triangles. The angle of an
  original decal works only after its size was set once.
- *Entry, exit:* units arrive at an entry and leave at an exit, so a map needs both. **Distance** is
  how far in a unit drives from the edge (**likely**).
- Water street, variance, on the path, escape path, behaviour, probability, wait and the stop's type are
  saved by the editor only: the original's bytes for them are not decoded yet.

**Map properties** (Shift+F9, the Map tab of Properties): plain forms, as in the original.

- *Time and light:* the light texture (`Timegradient`), the start time.
- *Weather and shadows:* fog and its colour, rain, snow, storm and its speed and flashes, lightning,
  how dark object and terrain shadows are, bloom, the water's current. The original keeps these in
  a 125-byte block that is not decoded yet, so they are saved in the native map only and a legacy
  map starts with the defaults.
- *Boundaries:* the outer and the inner one, drawn in the viewport (orange, teal). **Fit to
  terrain** makes the outer the terrain's rectangle; **From outer** pulls the outer one in by the
  distance next to it (20 m at first) for the inner; points are edited as numbers and added or taken
  out. A problem (fewer than three points, an inner boundary that leaves the outer) is shown in the
  panel and does not stop saving.
- *Scoring table:* the budget and rows of a name and a number. The manual names the dialog but not
  its fields, so this is a guess at what it holds (**unknown**).
- *Mission conditions:* win or lose, a counter (persons, civilians, squad members, gangsters,
  animals, vehicles, houses, burning and burnt houses and objects, exploded vehicles, injured, dead
  and contaminated of each group, total deaths and injuries), a comparison (`==`, `!=`, `<`, `<=`,
  `>`, `>=`), a value, and whether it is shown as an objective with its text. The counter names are
  ours ([formats/native-map.md](formats/native-map.md)); the later node editor of missions reads
  them as they are.
- *Map picture* — Choose 256, 512, 1024 (default) or 2048 pixels for the longest edge.
  **Render** draws north up at noon without lamps, filling the image with the playable
  boundary (else the terrain), the rectangle the game's minimap shows, at its aspect ratio.
  Things hidden in the Outliner are in the picture. **Import** keeps the dimensions of your own image up to
  4096 pixels per side. Adjust brightness, contrast, colour and sharpening. The preview
  updates on the next frame so the renderer can finish drawing the previous texture.
  The image fits the panel while keeping its proportions. **Preview** opens a full-resolution
  PNG in the system image viewer with the current adjustments. It replaces
  `cache/minimap-preview.png` in the editor configuration folder without changing the map.
  **Use this picture** keeps it as one undo step. Saving writes `minimap.png` in the map
  folder. Baking writes `Maps/<map>.dds` at the same resolution (BC1, no mipmaps).
  Existing padded images keep their layout until you replace them.

The viewport rebuilds an edited liquid, decal or detail polygon immediately, including
on undo and redo. An incomplete surface can appear as an outline. The editor keeps each
surface separate for editing. The viewer batches them by texture, layer and cell.

Maps save to native files only. The fields marked "bytes follow the fields" patch the legacy
record in place and keep what they do not know. What the original's records hold that no field
shows (the trigger's flags, the virtual object's tail, the spawn point's unknown bytes) is kept
and shown under **Record**.

## New prototypes

**+ New prototype** in the asset browser, **File > New prototype** (Ctrl+N, also in the Space search),
**New here** in a folder, or right-click a prototype (**Copy as new**, **Variant**) or a model
(**New prototype**). One window:

| Part | Choices |
|---|---|
| Type | Object, Vehicle, Person, House, Open house |
| Start from | **Copy**: everything of an existing one, then on its own. **Variant**: `extends` it, only the changes are stored. **A model**: working defaults around a model, with a collision box of its size |
| Left | a searchable list with pictures: prototypes of the type (doors and wheels last, marked "part"), or models |
| Right | name, file name (made from the name), folder (pick or type one below `Prototypes/`), and for Copy and Variant another model |

**Import .glb** copies a model from the disk into the mod's `Models/` (only `.glb`: it holds its
textures). Without an open mod the window says so and offers **New mod** and **Open mod**.

**Create** writes `<folder>/<file>.oeproto.toml` into the mod, and the source's marker file beside it.
An existing prototype of that path, the game's too, is never replaced. The marker file is
`<file>.oemarkers.toml`, the one the `.e4p` name uses. The new prototype opens in
[prototype editing](#prototype-editing). Maps refer to it as `<folder>/<file>.e4p`, which the engine
reads from the native file.

Not covered: a vehicle or person "from a model" gets no wheels, doors, equipment or animations
(copy one that has them), and a new unit is not added to the mod's unit lists, so it cannot be
bought in the game until a modder lists it there.

## Prototype editing

Open a prototype from the browser and choose the **Prototype** tab. Select the first Outliner row
to edit the whole prototype. The **Lights** tab shares the same document, undo stack, recovery and
native save. The inspector recognises standard folders and also looks for person, vehicle,
open-house and particle data in custom folders. The Properties tree shows each key beside
its value, or above it when the Inspector is narrow. Known switches such as CastShadow
use checkboxes. **Terrain class** uses the same dropdown here and in **Placement and terrain**.
The terrain names for each burn state are separate pickers.

**Flags** groups all 24 known object flags under Interaction, Movement and recovery, and
Equipment. Click the enabled count in the Properties tree for the same checkboxes in a popup.
Unknown bits are displayed in hexadecimal and kept when a known flag changes.

The viewport's settings row has independent preview switches. **Collisions** draws numbered green
wireframes, including referenced person geometry. **Fire radii** shows source IDs and horizontal
rings at source height (orange inner, yellow outer). **Part names** labels attachment origins.
Turn off **Model** to isolate the overlays or **Handles** to hide the editing dots and gizmo.
These switches do not change the saved prototype. Switching to lights restores the model.

- **Persons** have role, service, gender, voice, animal role, vest and eight injury resistances.
  **Animations** lists compatible clips for the model. Search for a clip, pause, scrub, restart
  or change preview speed. **Set default** changes the starting clip. **Add clip settings** adds
  an entry for the current clip. Expand an entry to set its saved speed and Single, Looped or
  Looped ping-pong playback. The preview uses those settings. Removing an entry leaves the
  model and the separate default selection intact. This edits assignments, not keyframes.
- **Objects and houses** have use flags, placement, terrain and appearance settings. Equipment
  can also come from an object. Open houses add **Walls**, **Ceiling**, **Doors** and a jump pad
  target. Use the same placement and transform controls as for vehicle parts below.
- **Physics** edits rigid bodies, their shapes, offsets, rotation, dimensions, mass, density,
  friction, bounce, routing and startup flags. The shape switch here mirrors **Collisions** in the toolbar.
  Hide children to see the main model. Shape dimensions and offsets are in prototype metres,
  angles in degrees. Deleting a shape or body adjusts the remaining routing indices.
  Jointed bodies are protected against removal. A person can reference a separate physics
  prototype. Open that file to edit the bodies. The wireframe uses the picking geometry reader,
  including the current cylinder approximation for capsules. Physics settings are saved for
  authoring. [Live physics](sim.md) still uses script activation and simple boxes.
  Shape classes 3 and 4 are inferred (**likely**); both use a cylinder for picking.
- **Fire and damage** selects a material and damaged models, previews burn stages, and edits
  explosions, wrecks, fire sources, radii, burn marks and small and large effects.
  **Place new source on model** shows the mesh and fire radii for a surface pick. Expand an existing source for
  **Move on model** or **Duplicate on model**. Hover over the model to preview the
  flame and heat radii, then click to commit one undo step. Missing the model keeps
  placement active. Right-click or Esc cancels, as does editing the document before
  clicking. A copy gets a fresh ID and keeps the material, effects and other settings.
  Moving changes only the source position. **Add fire source** still starts at the
  model origin for numeric editing.
  **Particles** have an emitter picker. Particle effects have no live preview yet.
- Choose assets from the mounted game and mods. Type in a picker to narrow the results.
  Commands come from script declarations. A question mark flags an unrecognised name.
  All editors save to the active mod. Original files stay intact.

### Livery

Vehicles and squad persons have a **Livery**: the strip behind the unit's name in the game's
[new interface](presentation.md#new-interface), shown with that name as the game draws it. Click it to choose:

- **Service default** is the strip of the unit's service and writes nothing into the prototype.
- **Fire**, **Police**, **Ambulance** and **Technical** are the engine's strips, or the mod's files of the same path.
- Below them are the pictures in the mod's `OpenEmery/Liveries/`. **Import...** copies one there (PNG, JPEG, TGA,
  BMP or DDS, up to 16 MB) and chooses it.

A strip is drawn 51 high, at its own proportions, and cut off at the right; 424 x 51 show. 848 x 102 is a good size.
Transparent parts show the dark band. The name is dark on a light picture and white on a dark one.
The choice is the property `OELivery` ([e4p.md](formats/e4p.md)), undone and saved like the others.

## Vehicle editing

Open a vehicle prototype and choose the **Prototype** tab. Select **Vehicle** for name,
passenger and transport capacity, collision, locker equipment, livery and ordered script
commands. Choose **Add command** to search the list or press Enter for a custom name. The properties tree below
keeps less common fields available. The vehicle catalogue can supply missing capacity.

Use **+** beside Children, Doors, Wheels or Superstructures to search mounted prototypes.
Click a result to attach it. Click on the model to position it or right-click to stop
placing it. Select a row or blue handle to change its name, prototype, XYZ in metres
or rotation around the vehicle axes. The Inspector also offers door use and entrance,
wheel steering metadata and a child's initial map state. Steering animation still uses
axle positions. The **Lights** tab switches panels without closing the vehicle.

**Prototype → Mesh children** lists only the open prototype's own glTF or GLB nodes.
A mounted lightbar appears as one attachment. Open its prototype to edit the individual
meshes. **Link object** follows the same rule. The checkbox sets starting visibility. Leave it checked for
a lamp lens. Choose a light or beacon in **No light**, then drag **Glow** from 0 to 20.
Zero keeps the visibility switch and adds no emission. Pick **No light** to unlink.
In **Lights**, select a named light or beacon and use **Link object** to choose a mesh
or an entire named attachment. Select it again to unlink. The editor starts with all groups on.
Switch the group off in **Lights** to check the dark state. [Script calls](modding/openemery-api.md#oeunit-and-model-children) can move,
rotate and switch the meshes independently on each object.

For a selected attachment use the [map transform controls](#grab-rotate-scale).
**G** moves, **R** rotates and **S** scales. Follow with **X**, **Y** or **Z** and
a number, then Enter. For example **G Z 0.1 Enter** lifts the part by 10 cm.
Hold Ctrl to snap, or press Escape to cancel. **Shift+D** duplicates and grabs.
Use **Q** to select, **W** for arrows, **E** for rings or **Scale** for boxes.
**Comma** switches local axes. Each confirmed gesture is one undo step.
Vehicle distances use the same metre as the prototype Inspector (65 prototype
units). Map transforms retain their map scale (50 units per metre).

The preview shows child geometry, lamps and merged child light setups (with per-attachment
scoped IDs so attaching the same lightbar twice previews both patterns). In the simulation,
active children contribute their doors, equipment, sirens and commands to the parent vehicle;
disabling a child via `SetChildEnabled` stops its lights, door animations, siren and controls.
The picker lists every prototype but the vehicle itself. The one chosen is checked, and
shows **Would loop** if it would create an indirect cycle.
Open a mod project to save to native format.

In the **Position markers** section of a vehicle prototype, **+ Seat**, **+ Exit** and **+ Equip**
create named 3D markers at the viewport pivot; **Sync** copies the `Seat_*` count to
`NumPassengers` and matching equipment items to legacy vehicle `Flags`.

Attachment changes share the prototype undo stack and recovery journal with lights.
Adding a door, wheel, superstructure or ordinary child creates its list if needed.
Duplicating copies nested settings and unknown fields and allocates an unused ID.
Removing an attachment leaves neighbouring records such as fire sources intact.

**Model**, **Half burned** and **Burned** are a row with the model's picture; a click opens a searchable
list with pictures, the same rows as the New prototype window (`asset_rows.cpp`).

**Doors** (the shelf, while a vehicle has any) swings every door open or closed in the preview. A
selected door has a **Preview open** slider. A door with its own motion or morph clip plays that; a
plain hinge (`Door` with `Type` 0 and `AxisX`/`AxisY`/`AxisZ`) turns by its `OpenAngle`, a vehicle's
side door by at most 68 degrees, as in the game (docs/sim.md "Vehicle doors"). Nothing of it is saved.

## Lights

For a prototype shown in the viewport, choose the **Lights** tab. To show one on its own:
double-click it in the asset browser or press **Edit** there; for an object on the map, **Edit** in
the Inspector or **Edit prototype** in its right-click menu. **File > Open map** goes back (the map
is loaded again, after asking about unsaved changes).

**Opening a prototype converts it** (D-116). A legacy `.e4p` becomes a *native prototype*
([formats/native-prototype.md](formats/native-prototype.md)) in memory at once: every property of
the file, and every lamp of its `<lights>` with its corona, lit polygons, radiation quad, switch
group, schedule and flash, as editable **lamps**. Nothing is "legacy" afterwards: a lamp is moved,
duplicated, deleted or edited like a light, and there is no Convert, Take over or Hidden step. The
game's own `.oelights.toml` of an older light editor is read and applied (its `hide` and `move`
entries change the lamps). A prototype that already has a native file opens from that. A variant
(`extends`) opens complete and shows which values are its own.

**Saving** (Ctrl+S) writes `<name>.oeproto.toml` next to the `.e4p`, inside the open mod's folder,
also for a prototype that comes from the game or a mod below. The `.e4p` is never deleted. The game,
the viewer and the server then read the native file instead of the `.e4p`. In a **legacy mod
folder** the editor asks once, when the file is new ("converts it"); nothing else is written there.
Without a mod open nothing can be saved. A prototype that is converted but not changed is not
written until Save is pressed.

**The preview** is the viewer's own light code (`ViewLights`) fed with the lamps and the setup
saving would write, so it shows what `oe-viewer` shows from the file. Patterns always run. Above the
picture: the legacy switches (blue, head, brake, special, blinkers, and traffic green/yellow/red when the prototype has any), beacons on or off,
handles on or off; in the Outliner a checkbox per group switches it in the preview.
Environment sets the time of day (night), rain and fog.

Each rebuilt preview gets a new light library ID. The renderer uses it to reload the lamp records,
coronas and lightmaps even when two vehicles reuse the same memory and have the same library
version. The version tracks changes within one library.

| Panel | What it does |
|---|---|
| Outliner | **Patterns** (makes patterns from the blue and special lamps), a search box; collapsing sections Groups, Lights, Beacons (with presets), Patterns and Lamps (the prototype's lamps no light has taken over; double-click: use it in patterns). **Add** on a section's header (a light or beacon: then click on the model; a lamp: a menu of presets — headlight, brake light, left/right turn signal, blue, special, always/night/random night, traffic green/yellow/red — then click on the model, Shift-click to keep placing; a group or pattern: a menu, see below); **x** on a row removes it, a right click gives Edit shapes, Grab, Rotate, Add to group, New pattern, Duplicate, Mirror, Copy, Paste, Delete. A group's row says what is in it, a pattern's which groups play it |
| Inspector | the selected light (position, colour, range, intensity, shape, direction, cone, LED or halogen, flash, corona, groups, polygons and glow), lamp (switch group, schedule, position, flash, corona size and texture, polygons and glow, Delete, Duplicate, Use in patterns), beacon (colour, speed, beams, cone, range, shape, sweep, freeze angle, corona, groups, lamps it hides), pattern or group (name, priority, blue light switch, members); with nothing selected: sync, the blue light switch, what keeps lights dark, and the prototype's **Properties** as a tree (every property of the `.e4p`, editable; a variant marks each value `own` or `base`, with **Reset**) |
| Sequencer | the step grid of a pattern: the groups that play it, steps a minute, step count, rows of lights painted by dragging, **Head** and **Tail wig-wag**; the framed column is the step that is on now |
| Viewport | a dot per lamp and light, a diamond with its beam per beacon; click to select, drag the arrows or press G to move (Ctrl: in steps of 5 units), right click a dot for its menu, Tab for edit mode. The column on the left has Select, Move, Rotate, Scale, Edit shapes and Add polygon, in edit mode also Extrude and Subdivide |

**Lamps are the prototype's own.** Delete (or Backspace) on a lamp removes it from the prototype;
moving one moves its corona, lit polygons and glow together. Lamps with one number share a switch; a
duplicate gets a number no lamp has. **Use in patterns** makes a light that stands for the lamp (it looks the same)
so that groups and patterns can switch it; deleting that light does not bring the lamp back, and
deleting the lamp removes the light that stood for it. The lamps of doors, wheels and other
attached prototypes stay with their own prototypes: they are drawn, but edited by opening those.

**Several at once.** Ctrl-click (Cmd on macOS) adds or removes a light, beacon or lamp, in the
Outliner and the viewport; Shift-click takes a range of rows in the Outliner; dragging in the
viewport draws a box (Ctrl or Shift adds); clicking a group selects its lights and beacons; Ctrl+A
selects all, Alt+A or Esc none. The arrows, G, R and S move, turn and scale all of them about their
middle, and Delete, Duplicate, Mirror, Cut and Paste are one undo step each. The Inspector then shows
the shared fields (colour, range, intensity, shape, cone, source, rise, fall, groups, pattern rows):
a value they all have, or "mixed"; an edit sets it on all of them, as one step. The clipboard also
pastes into another vehicle opened later.

**Moving a light moves all of it**: its lit polygons, its glow and, where it stands for lamps, those
lamps with their coronas, by the arrows, G, R, S and the Position field, one or several at once.
**Origin only** above the picture moves just the place the light comes from; **Reset origin** in the
Inspector puts that of a light that stands for a lamp back on the lamp. A light's colour is carried to
its polygons and glow that had the same one; their opacity stays.

### Edit mode

**Tab**, a double click on the selected light or its shapes, **Edit shapes** or a click on a polygon in
the Inspector opens the polygons and the glow of one light or lamp for editing, with Blender's keys.
The other lights are dimmed and cannot be clicked meanwhile. A light that stands for a lamp shows the
lamp's shapes and gets them as its own with the first change; those removed there do not come back.

| Keys and pointer | What they do |
|---|---|
| click | selects a corner, an edge or, inside, the whole polygon; Shift or Ctrl adds and takes out |
| drag from empty space | selects the corners in a box; Shift adds, Ctrl takes out |
| drag a corner, an edge or a selected polygon | moves it at once, on the plane of its polygon (across the screen where that is seen from its edge); Esc takes it back. A corner under the pointer goes before the arrows |
| double click | on an edge: a new corner; inside: the whole polygon |
| A, Alt+A, L | all; none; the polygon under the pointer as well |
| G, R, S | move, turn, scale about the middle of the corners; X, Y, Z, Shift and numbers as everywhere |
| E | extrudes the selected corner or edge, on the plane of the polygon |
| X, Delete, Backspace | deletes the corners; a polygon left with fewer than three goes |
| Shift+D, Ctrl+D, Ctrl+Shift+D | duplicates and grabs; duplicates beside; mirrors to the other side of the vehicle, in the same light |
| Ctrl+C, X, V | copies polygons, also into another light or vehicle |
| Shift+S | puts the corners onto the model, as seen from here |
| , (comma) | the world's axes or the polygon's own (X along it, Y up it, Z out of it) |
| right click | the menu, also with **Subdivide** (a corner in the middle of each selected edge) and **Flatten** |
| Tab; Esc | leaves; Esc first clears the selection |

The Inspector shows the shapes, and for the selected corners their middle and how their polygons look
(opacity, blend, texture), set on all of them at once. A shape has the light's colour unless
**Own colour** is ticked.

**Add polygon**: drag on the model for a rectangle on that surface, or click corner after corner (a
click on the first one, Enter or a right click finishes, Backspace takes the last back, Esc cancels). The new one
looks like the light's last polygon. **Add glow** puts a square on the ground beside the light. The
glow always has four corners: it is moved and shaped, but not extruded or subdivided. A light holds
up to 16 polygons of up to 16 corners.

### Groups and patterns

A **pattern** says how lights flash: rows of lights against steps. A **group** is a stage that is
switched: it plays patterns and holds lights that are steady while it is on. A pattern that no group
plays stays dark; the Sequencer shows "No group" in orange then.

- **Add** in Groups, or **Add to group > New** in a light's menu, makes a group with the selected lights in it.
- **Add** in Patterns, **New** in the Sequencer and **New pattern** in a light's menu open the same menu: the
  group that will play it (made if it is missing; "None" is possible) and what it starts as.
  **Blank** has a dark row per light, **Flash** flashes them together, **Left / right**, **Double flash** and
  **Triple flash** let the left and right side take turns, **Chase** runs along them. It takes the
  selected lights (lamps are put to use first), without a selection those of the group, else all. All
  of it is one undo step.
- In the Sequencer a click on a row's name selects its lights, **...** or a right click opens what can be
  done with a row (invert, shift, fill, clear, duplicate, move, wig-wag, its lights), and **Add row** also takes
  the selected lights as one row or a row each.
- Clicking a group or pattern selects its lights.

### Rules

- A new light or beacon goes into a previewed group (`stage3` if there is none yet), so that it
  can be seen.
- **X**, Delete or Backspace removes the selection, **Shift+D** duplicates and grabs, **Ctrl+D**
  duplicates beside, **Ctrl+Shift+D** mirrors to the other side; the Edit menu has them too. Undo
  and redo are the prototype document's own.
- **G, R, S** work as on a map (below). Turning turns where a light points, and about the vertical
  also a beacon's angles. Typed amounts are metres (65 units, as in the Prototype tab).
- Renaming carries to everything that refers to the name; removing takes it out.
- The blue light switch follows the highest stage as stages are added. With no group ticked it
  turns nothing on, and the file says so.
- A wig-wag needs head (brake) lamps with their own light id on each side: lamps of one id
  share a switch.
- **Patterns** in the Outliner replaces the lights, patterns and groups with stage patterns made from the
  blue and special lamps. Beacons stay.
- A light in several groups that are on follows the one with the highest **Priority**. Deleting a group
  keeps its lights.
- **Synced** runs patterns from the world clock, so all synced vehicles flash together.
- A light's own **Flash** applies in a group that has no pattern row for it. **Full on** is full brightness
  above the cut-off.
- A beacon's speed is in turns a minute, negative is clockwise.

**Properties and variants.** The tree under "Properties" is the `.e4p`'s own (Doors, Seats, Fire,
Child nodes ...), a value per row (number, decimal or text), each change one undo step. For a
prototype that has `extends` the file keeps only what differs from its base; the label says whether
a value is `own` or comes from the `base` (and changes with it), and **Reset** gives the base's value
back. **Create variant** (above the tree, with a name; the prototype must be saved) writes a new
prototype next to this one that only `extends` it; open it from the asset browser. The asset browser's
right-click "Create variant" (editor-plan use case) is not there yet.

Recovery, autosave and "Save lights?" work as for other documents; the recovery data of a
legacy mod is under the editor's cache, never in the mod's folder. A newly written file is seen by
maps after the view changes (the editor then lists the mod's files again).

**Live reimport.** A changed `.glb`, `.gltf` or `.import.toml` of the shown prototype is loaded
again. It waits while the prototype has unsaved changes, the light editor's undo history starts over,
and a file that cannot be read leaves the old picture. A baked `.oemesh` is used instead of the glTF
file only if no mod above it has its own glTF file. Two files that bake to one `.oemesh` (`a.glb` and
`a.gltf`) are a bake error.

**glTF models.** A prototype's `ModelName` may be a `.glb` or `.gltf` (D-118): it is drawn like a
`.v3o`, with `<model>.import.toml` (`scale`, `up`) beside it if the defaults (50 units per metre,
Y up) do not fit. `oe-tool glb-export` writes a legacy static model as `.glb`, `oe-tool glb-check`
reports what a glTF file gives (counts, attachments, warnings). Skins and animations are not
imported yet.

Not there yet: **emissive surfaces** of glTF models (phase 8b). Pick polygon and quad textures
from Lightmaps and corona textures from Coronas. Lamps of attached prototypes and fields outside the
lights and the property tree (a `.v3o`) are not editable here.

## Viewport: navigation, views, transforms

The viewport behaves like **Blender's** (project decision, 2026-12-16 and 2026-12-17, D-107). The view
turns around a **pivot**, its middle, at a distance. There is no ground clamp: you can look from
below, and orbit on over the poles.

| Mouse | Action |
|---|---|
| Middle drag (or Alt + left drag) | orbit. Z stays up (turntable) |
| Shift + middle drag | pan: the view moves in the screen's plane, so a front view goes up and down, a top view over the ground |
| Ctrl or Cmd + middle drag | zoom (up: nearer) |
| Wheel | zoom |
| Left drag | select with a box |

| Touchpad | Action |
|---|---|
| Two fingers | orbit |
| Shift + two fingers | pan |
| Ctrl or Cmd + two fingers | zoom (fingers up: in) |
| Pinch | zoom (SDL 3.4 or newer) |
| Two-finger click, Control-click | the menu of what is under the pointer |

| Keys | Action |
|---|---|
| Period or F (numpad `.`) | frame the selection (nothing selected: everything) |
| Home | frame all |
| Shift+` or Shift+F | **fly**: the pointer looks, W A S D move, Q and E down and up, Shift faster, Alt slower, the wheel changes the speed. Click or Enter stays there; right click or Esc goes back |

**Zoom on a map goes on until the ground**, as in the game: each step first puts the pivot on the terrain
in the middle of the picture (`editor::pivot_on_ground`), which does not change what is seen, so a pivot left
in the air or under the ground by a pan does not stop it. Objects do not stop it either. With no ground
ahead (the sky, off the map, from below), in an orthographic view and for a prototype on its own, it goes
towards the pivot.

Nothing needs a middle button. Scrolling a list never moves the view. Panning keeps the grabbed
point under the pointer at the pivot's depth; speeds follow the distance, so they feel the same near
and far.

**View > Camera** has the preferences (`preferences.ini` keys in brackets):

| Entry | Effect |
|---|---|
| Trackball (`orbit_trackball`) | orbit freely instead of keeping Z up |
| Zoom to mouse (`zoom_to_pointer`) | zoom towards the pointer (the ground under it) instead of the middle |
| Orbit selection (`orbit_selection`) | orbit around the selected objects' middle |
| Auto depth (`auto_depth`) | orbit, pan and zoom about the surface under the pointer (maps; a prototype shown on its own has no surfaces to find yet) |
| Smooth views (`smooth_views`, on) | axis views and framing glide there in 0.2 s |
| Scrolling (`navigation`) | Automatic, Touchpad or Mouse: whose a scroll is. Automatic takes it for a touchpad's once it has a fraction of a notch or moves sideways, for the rest of that gesture, and otherwise for a wheel. It relies on how macOS reports scrolls; Windows is untried |

### Views

- The **gizmo** at the top right: a click on an axis looks along it (the same again: from the other
  side), a drag orbits. Under it **Zoom** and **Pan** (drag them), **Persp/Ortho** and **Frame**.
  Framing keeps the way the view looks.
- **Numpad:** 1 front, 3 right, 7 top (with Ctrl the opposite), 9 opposite, 5 perspective or
  orthographic, 4 6 8 2 orbit, `+` `-` zoom, `.` frame the selection. **View > Camera** has the
  views, and **Emulate numpad** (on at first on macOS) makes the number row work as the numpad.
- A view along an axis is **orthographic**, and orbiting out of it returns to perspective. A view
  made orthographic with 5 stays so. Switching keeps what is framed. Picking, gizmos, snapping and
  the light preview work in it. A vehicle's front is its own front; a map's front looks north.
- Orthographic is drawn as a very long lens (at most 0.7 degrees) from at least 1.2 km away: the
  renderer's lights, fog and culling keep one kind of matrix, and the trace of perspective is below a
  pixel. Fog is off in it.

### Grab, rotate, scale

**G**, **R** and **S** move, turn and scale the selection with the pointer. **X**, **Y** or **Z**
holds it to that axis (the same again frees it), with Shift to the plane without it. Typed digits,
`.` and `-` give the exact amount: metres, degrees or a factor. **Enter** or a click confirms,
**Esc** or a right click cancels, **Ctrl** snaps. Each is one undo step. **Shift+D** duplicates and
grabs, also one step; cancelled, the copies stay where they were made.

Seen from above, a free grab on a map stays on the ground and a free turn changes the heading; seen
from the side, both work across the screen.

## Hotkeys

One table in `apps/oe-editor/keymap.hpp`. On macOS, Ctrl is Cmd and Alt is Option, and menus and
tooltips say so. Keys without Ctrl do nothing while a text field is being typed into, and no hotkey
works while flying. The navigation and view keys are above.

| Keys | Action |
|---|---|
| Space | **search and run**: actions, maps, prototypes to place, objects to go to (Up, Down, Enter, Escape) |
| Ctrl+S | save |
| Ctrl+N | new prototype |
| Ctrl+Z; Ctrl+Y or Ctrl+Shift+Z | undo; redo |
| G, R, S | grab, rotate, scale (then X Y Z, digits, Enter, Escape) |
| Shift+D; Ctrl+D | duplicate and grab; duplicate beside |
| Ctrl+X, Ctrl+C, Ctrl+V | cut, copy, paste |
| X, Delete, Backspace or Cmd+Backspace | delete the selection (while measuring, Backspace takes a point back) |
| A or Ctrl+A; Alt+A | select all; deselect |
| H, Alt+H | hide, show hidden |
| N | the Properties panel: exact values |
| F3, F4, F5, F6, F7, F9 | draw a trigger, liquid, virtual object, burning object, path; place a spawn point |
| Shift+F3, F4, F5, F7, F8 | place a waiting point; draw a detail polygon, ambient sound, street, stopping point |
| Shift+F9 | the Map tab of Properties |
| Enter; Backspace | close the shape being drawn; take its last point back |
| Ctrl+Shift+D | light editor: mirror to the other side |
| Tab | light editor: [edit mode](#edit-mode), which has keys of its own |
| `[` `]` | previous, next object |
| Q W E | select, move, rotate tool |
| Comma; Shift+Tab; Shift+G; B | local or world axes; snap; grid; follow ground |
| M; P; Shift+S or End | measure; place the browser's prototype; drop to surface |
| T | road tools, which have [keys of their own](#roads) |
| L; Ctrl+G, Ctrl+Shift+G | lock; group, ungroup |
| Arrows; PageUp, PageDown | move by the grid step (Shift: ten steps) along the world axis nearest to the screen's; up, down (also G, Z) |
| Alt+arrows; Ctrl+arrows; Ctrl+PageUp, Ctrl+PageDown | orbit; pan; zoom |
| Period or F; Home | frame the selection (nothing selected: everything); frame all |
| Shift+` or Shift+F | fly |
| Escape | stop dragging, placing or measuring; else deselect |
| Enter; R while placing | place in the middle of the view; turn the stand-in |
| Ctrl+Shift+R | reset layout: every mode's default docking |
| Ctrl+Q | quit |

The keyboard alone is enough to open a map, find or step to objects, move, turn, scale, delete,
duplicate, paste, place and undo. Menus, the Inspector's fields and box selection need the mouse.

## Mod projects

A mod is a folder; the editor's `Project` is that folder with its open documents
(`oe::editor::Project`).

- **New mod** asks for an empty or new folder, id, name, version, author and description, and makes
  the folders and `mod.toml` ([formats/native-mod.md](formats/native-mod.md)).
- **Open mod** takes a native mod (it has `mod.toml`) or a **legacy mod folder** such as KH or BFERF
  (it has `e4mod.info` or the usual folders). A legacy mod can be written into (D-116): what the
  editor saves there is in our formats beside the original files, which are never deleted or
  changed, and it asks before it writes a new file. A mod written by a newer editor is read only.
- **Recent mods** keeps the last 8.
- Opening another mod asks about unsaved changes first, then replaces the whole workspace (file
  system, index, thumbnails).

The mod is mounted over the base game, as the game mounts it; mods under it (extra arguments) sit
between. A file of the mod hides the base game's file of the same path.

## Asset browser

Icon size: Ctrl + and Ctrl - (Cmd on a Mac) or Ctrl and the wheel over the browser; Ctrl 0 resets it. It is
remembered.

It lists the prototypes, models, textures, sounds and maps of the game and the mods, in two views
(remembered):

- **Folders** (default): a folder tree, the open folder's subfolders and files, and the way to it
  above them. The game's and the mods' folders of one name are one; what holds mod files is blue.
- **Search:** every word must be in the path, any case.

In both, kind ticks and "Mod and base / Mod only / Base only" narrow it. KH over the base game is
28,887 assets; a search takes a few milliseconds.

- **Thumbnails** for prototypes, models and textures, made only for what is on screen: textures are
  decoded on a worker thread; models load on worker threads and are drawn by the game's renderer, a
  few per frame. Sounds and maps have none yet.
- **Details** of the selected asset: path, origin, size, **Used by** (prototypes, maps and models that
  refer to it), **Uses**, and references that were not found. A click in a list selects that asset.
- **Rename** (a mod project's own prototype, model, texture or sound): the file gets a new name in
  its folder, a prototype's light and marker files with it, and the mod's native maps are rewritten to match.
  Files of the original formats that name it are counted in the dialog and not changed. What is open
  must be saved first. A native map is one asset; its files are not listed.

The index (`AssetIndex`, `AssetScan`) lists the folders first, so names appear in under a second,
then reads the prototypes, models and maps for their references on several threads. It is cached by
file size and time, so only changed files are read again. KH over the base game (2026-12-16, M-series
Mac, Debug): listed in 0.3 s, references read in about 13 s with a cold index and 1.7 s from the
cache; the cache is 4.2 MB. `oe-tool assets [--missing] <game dir> <mod dir>` reports the same.
Files changed while the mod is open are seen when it is opened again.

Where the caches are:

| What | Native mod | Legacy mod | Base game alone |
|---|---|---|---|
| `assets.bin`, `thumbnails/*.png` (128 px) | `<mod>/.oe-editor/cache/` | `<user folder>/cache/<hash of the path>/cache/` | `<user folder>/cache/base/` |

A thumbnail's file name is a hash of the asset and of what it uses (two steps: a prototype's model
and the model's textures), so a changed texture gives a new picture. Old files are not removed; the
folder can be deleted at any time.

## Documents, undo and recovery

Every change to a document is an editor command (`oe::editor::Command`, not a simulation command)
run by the document's `CommandStack`:

- Undo and redo are unlimited. A new step after an undo drops the redo steps.
- Steps of one continuous edit (a drag) merge until the widget is released. A transaction makes
  many commands one step.
- Memory for steps is capped (default 1 GB); the steps farthest from the current one go to
  `.oe-editor/undo/<name>.steps` and are read back when needed.
- Undo restores the selection the step had. Dirty means "not what was saved": undoing back to the
  saved step is clean again.

In `.oe-editor/recovery/<name>/`, a folder git ignores. For a document of a project it is the
project's `.oe-editor`, and `<name>` is the document's path in the mod; a lone document
(`--test-document`) has it beside its file:

| File | Content |
|---|---|
| `journal.bin` | the document as last saved, then every change since (including undo and redo); flushed at each change, synced to disk every 30 s |
| `autosave.bin` | the whole document, every 30 s while it changes; used if the journal cannot be replayed |
| `lock` | held while an editor has the document open; a second editor refuses it |
| `journal.broken`, `journal.discarded`, `file-before-recovery` | copies kept when a journal was unreadable or given up, or the file had changed since the journal was written |

After a crash (or a kill) the next start asks to **Recover** (replay the journal, which also brings
back undo and redo) or **Discard**. When the journal is missing, its header is damaged or its first
change was interrupted, the editor offers the last autosave if one exists. Recovering a snapshot
restores the document without undo history and starts a new journal. A failed recovery leaves the
prompt open and keeps the autosave until you explicitly discard it. If the file differs from the
autosave, it is copied to `file-before-recovery` first.

Saving is atomic (temporary file, sync, rename) and starts a new journal. A clean document leaves
no journal. A `--hidden` run keeps the journal of unsaved changes.

## What is remembered

In the user's preference folder (`SDL_GetPrefPath("OpenEmery", "oe-editor")`: on macOS
`~/Library/Application Support/OpenEmery/oe-editor/`, on Windows `%APPDATA%\OpenEmery\oe-editor\`,
on Linux `~/.local/share/OpenEmery/oe-editor/`):

| File | Content |
|---|---|
| `layout.ini` | Dear ImGui's window positions and docking; written every few seconds and at exit |
| `preferences.ini` | window size, UI scale (`ui_scale`, 0.5 to 3.0), which panels are shown, the game folder, recent mods, the last session (above); `key = value` lines (a `writable_legacy_mod` line of an older editor is ignored) |
| `cache/` | asset index and thumbnails of the base game and of legacy mods |
| `crashes/` | reports of crashes ([crash-reports.md](crash-reports.md)) |

A damaged preferences file gives defaults; delete `layout.ini` (or Reset layout) for the default
docking.

The graphics settings are not in this folder: `graphics.toml` is in the shared folder
`SDL_GetPrefPath("OpenEmery", "graphics")`, written by `oe-viewer`'s View/Graphics panel
(presentation.md "Graphics settings"). The editor reads it at start (MSAA samples, sun shadows,
water, bloom, fog light, wet roads of the viewport); a `--hidden` or `--config-dir` run reads none.

## Code

| Path | Content |
|---|---|
| `apps/oe-editor/main.cpp` | arguments, mounting, renderer, main loop |
| `apps/oe-editor/editor_app.{hpp,cpp}` | menu, mod dialogs, panels and workspace changes |
| `apps/oe-editor/settings_dialog.{hpp,cpp}` | Edit > Settings dialog (UI scale, camera & input, tools & grid) |
| `apps/oe-editor/editor_viewport.cpp` | viewport drawing, camera controls and flight |
| `apps/oe-editor/editor_reimport.cpp` | glTF change detection and model reloads between frames |
| `apps/oe-editor/editor_map_files.cpp` | map folders, save checks and asset renaming |
| `apps/oe-editor/shell.cpp` | the layout of each mode, the mode tabs, the Properties panel, what is restored at start |
| `apps/oe-editor/view_nav.{hpp,cpp}` | the navigation gizmo |
| `apps/oe-editor/map_panels.cpp` | the map's Outliner and Inspector, the Environment popup, the search |
| `apps/oe-editor/landscape_tools.cpp`, `src/editor/src/landscape.cpp` | terrain brushes, import, road alignment, lane and roadside tools |
| `apps/oe-editor/road_tools.{hpp,cpp}`, `road_draw.cpp`, `road_panel.cpp`, `road_icons.{hpp,cpp}`, `traffic_models.{hpp,cpp}` | the road tools: input, what they draw over the picture, their panels, pictograms, the preview's vehicles |
| `apps/oe-editor/icons.{hpp,cpp}` | draws the icons, which are SVG files in `data/engine/OpenEmery/UI/Editor` (style rules in its [README](../data/engine/OpenEmery/UI/Editor/README.md), D-191) |
| `src/roads/` (`oe::roads`) | roads without an interface: geometry, presets, edits, layout, surfaces, the traffic preview, `expand` (`tests/roads/`) |
| `apps/oe-editor/map_tools.{hpp,cpp}` | the tools on a map: selection, gizmos, placing, ruler, grid, what keys do |
| `apps/oe-editor/map_view.{hpp,cpp}` | what the viewport shows (a model or a map): loading, following the document's changes, pick shapes, layers, lights, the lines and marks over the picture |
| `apps/oe-editor/prototype_panels.cpp`, `vehicle_panels.cpp`, `src/editor/src/vehicle_edit.cpp` | Prototype forms, pickers, attachment transforms and structural edits |
| `apps/oe-editor/light_tools.{hpp,cpp}`, `light_shape_mode.cpp`, `light_panels.cpp`, `light_sequencer.cpp`, `light_widgets.hpp` | the prototype and light editor: the document, preview and handles; edit mode; its lists, fields, property tree and switches; the step sequencer |
| `apps/oe-editor/widgets.{hpp,cpp}` | what every panel is laid out with: `prop` (label and value columns), `section`, `button_row`, `wide_button`, `dialog_footer`, `search_combo`, `tip`; use these rather than placing buttons by hand |
| `apps/oe-editor/ui_script.{hpp,cpp}` | `--ui-script`; `tools/editor_ui_test.py` uses it |
| `apps/oe-editor/workspace.{hpp,cpp}` | what is open: file system, project, index, thumbnails |
| `apps/oe-editor/asset_browser.{hpp,cpp}` | the asset browser panel |
| `apps/oe-editor/new_prototype_dialog.{hpp,cpp}` | the "New prototype" window |
| `apps/oe-editor/thumbnails.{hpp,cpp}` | loading, drawing and keeping thumbnails |
| `apps/oe-editor/keymap.hpp` | the hotkey table |
| `src/editor/` (`oe::editor`) | logic without SDL, GPU or ImGui, unit-tested (`tests/editor/`): see below |
| `src/assets/` (`oe::assets`) | loading models, prototypes and textures and uploading them; shared with the viewer |
| `apps/oe-viewer/` (CMake target `oe_view`) | the `Scene` and the lights (`ViewLights`), shared with the viewer |
| `src/codec/src/legacy/asset_refs.cpp` | what a legacy file refers to, and `e4mod.info` |
| `src/codec/src/native/toml.cpp` | TOML read (toml++) and the canonical writer |
| `src/codec/src/gltf/gltf.cpp` | glTF import (cgltf, D-118) and `.glb` export; `import_settings.cpp` is `<model>.import.toml` |
| `src/codec/src/native/prototype.cpp` | native prototypes: the file, `extends` resolve and diff ([formats/native-prototype.md](formats/native-prototype.md)) |
| `src/codec/src/legacy/prototype_source.cpp` | where the engine reads a prototype from (the native file first), and the conversion of an `.e4p` |

In `src/editor` (headers in `include/oe/editor/`):

| Header | Content |
|---|---|
| `document.hpp` | `Document`, `Command`, `CommandRegistry` (reads commands back from a journal or the spill file) |
| `command_stack.hpp` | `CommandStack`: undo, redo, merging, transactions, memory cap, dirty parts |
| `selection.hpp` | `ElementId` (64 bit, 13 base32 characters) and `Selection` |
| `open_document.hpp` | `OpenDocument`: one document with its file, history, save and recovery |
| `journal.hpp`, `file_io.hpp`, `serialize.hpp` | the journal, atomic writes and the lock, byte writing |
| `test_document.hpp` | the test document and its commands: the example for a new document type |
| `preferences.hpp` | the preferences file |
| `viewport_controller.hpp`, `view_axes.hpp`, `navigation.hpp` | what mouse, touchpad and keys do to the camera (`render/camera.hpp`), transitions and fly navigation; the axis views; telling a touchpad from a wheel |
| `project.hpp` | `Project`: a mod folder, `mod.toml`, its documents |
| `map_document.hpp` | `MapDocument`: a map's elements, groups, search and properties; objects change only through commands |
| `map_commands.hpp` | the commands of a map (add, remove, place, flags, group, values) and their byte form |
| `map_edit.hpp` | `MapEdit`: what the user does, as steps (gestures, clipboard, align, groups) |
| `map_files.hpp` | a native map's folder: all-or-nothing save, read, the flat first map; the format is `codec/native/map.hpp` |
| `rename_asset.hpp` | renaming a mod's file and the references in its native maps |
| `light_shapes.hpp` | edit mode's operations on the corners of polygons and glow (extrude, subdivide, delete, mirror, flatten), and picking them |
| `prototype_document.hpp`, `light_edit.hpp` | `PrototypeDocument` (a native prototype: tree, lamps and light setup, its one command and byte form, a variant's base) and `LightEdit`: the editor's operations on lamps, lights and properties |
| `transform.hpp` | rotation, scale, snapping, align and distribute math |
| `gizmo.hpp` | the gizmos' handles, picking them and what a drag means |
| `pick.hpp` | `PickShapes`: what is under the pointer |
| `new_prototype.hpp` | making a prototype: defaults per kind, copy, variant, file names |
| `asset_folders.hpp` | the asset index as folders, for the browser |
| `asset_index.hpp` | `AssetIndex` (search, where used, cache) and `AssetScan` (on a thread) |
| `thumbnail_cache.hpp` | thumbnail files and their names |

Undo of a map stores old and new values only. An element keeps its place in the document when it is
removed (marked, not erased), so undo brings back the very same one. The view (`MapView::sync`)
re-places only what a command touched; while dragged, static objects are drawn as moving ones (or,
above 500, without shadows) so that the cached static shadows are not redone every frame. The pick shapes of a large move are made later
(`flush_shapes`): whatever reads them must flush first.

A new document type derives `Document`; each command derives `CommandOf<ItsDocument>`, stores only
old and new values, writes itself and is registered in `commands()`.

## What is checked and what is not

`python3 -I tools/editor_ui_test.py <oe-editor> "<game dir>"` clicks through the interface in groups that
run side by side (`OE_UI_JOBS`, default 3; about 45 s with a Release build).

Linux, GCC 14 and Vulkan (2026-12-19). The local `check` build needed warning exceptions
for existing GCC diagnostics. The repository warning policy is unchanged.
KH freeplay converted and rewrote identically. Source, baked and original maps produced
identical `oe-sim roads` reports. The original and baked Vulkan screenshots matched
byte for byte, including the same 35 placeholder boxes. The editor checked the converted
map with `--check-maps` and picked all 10,779 elements. A second bake reused all 1,597
blocks and wrote no outputs. These checks cover one map and camera, not all gameplay.

| What | How |
|---|---|
| Logic (`src/editor`) | unit tests (`ctest --preset check -L editor`) on macOS and Windows; under AddressSanitizer and UndefinedBehaviorSanitizer on macOS, with seeded damaged TOML, asset caches, mod descriptions and maps |
| Editing: undo and redo exact (also with steps on disk), command bytes and damaged ones, snapping, gizmo drags, align and distribute, copy and paste | `tests/editor/test_edit.cpp`, on Windows and macOS (2026-12-16) |
| Editing in the interface: keyboard only, a gizmo drag, placing, the environment, dropping an edited map | the same UI test, on Windows |
| Native maps: round trip of every base map and floor, one-chunk changes, bad files, save, journal and recovery, rename | `tests/codec/test_native_map.cpp`, `tests/editor/test_native_map.cpp`, macOS (2026-12-17); also run on Linux (2026-12-19), Windows outstanding |
| Prototype inspectors and lights | Linux (2026-12-19), `tests/editor/test_vehicle_edit.cpp` and the `vehicle_parts`, `prototype_types` and `lights` flows in `tools/editor_ui_test.py`. The latter open base assets and save in temporary mods, checking person clips, CastShadow, terrain class, combined flags, a second rigid body, house fire sources, duplicate walls, emitter selection, vehicle attachments and lamp edits. |
| Native prototypes: every `.e4p` of the base game, BFERF and KH converts to a native file and reads back the same tree, lamps and fire data; variants, own values, a changed base, bad files; lamps and properties as document commands | `tests/codec/test_native_prototype.cpp`, `tests/codec/test_native_prototype_game_data.cpp` (needs `OE_GAME_DIR`), `tests/editor/test_light_edit.cpp`, macOS (2026-12-17); also run on Linux (2026-12-19), Windows and ASan outstanding |
| glTF: a mesh written as `.glb` reads back the same, a `.gltf` with an external buffer, node transforms, attachment points, bad and cut off files | `tests/codec/test_gltf.cpp`, macOS (2026-12-17); no libFuzzer run or ASan run yet |
| Saving, recovery, New mod's map, rename in the interface | the UI test, on macOS (2026-12-17) |
| Views, G R S, touchpad scroll and pinch, Mac keys, the light editor's edits, opening a prototype from a map | the same UI test, on macOS (2026-12-16); scroll and pinch are sent by the script, not by a real touchpad, and it has not run on Windows since these were added |
| The camera and what drives it: pan in front, side and top views, the point under the pointer, zoom to it, axis views, framing, poles and zero distance | `tests/render/test_camera.cpp`, `tests/editor/test_viewport.cpp`; middle-button, Alt-drag, box-select and fly flows in the UI test; macOS (2026-12-17), not on Windows or Linux. A real middle button, pointer capture while flying and a real touchpad are untried by a script |
| Every map opens and everything on it can be picked | `oe-editor --check-maps <game> [mod]`: base (26), BFERF (4) and KH (3) maps, 2026-12-16, Windows (Release) and macOS (Debug): all opened, nothing unpickable |
| Mod dialogs, recent mods, recovery, "Save changes?", opening and picking on a map | `tools/heavy.sh python3 -I tools/editor_ui_test.py build/dev/apps/oe-editor/oe-editor "<game dir>"`, on Windows and macOS |
| Roads | `tests/roads/` (edits, every preset drawn, crossed and as a roundabout, traffic that never locks up), `tests/codec/test_native_roads.cpp`, `tests/editor/test_road_commands.cpp`, `tests/sim/test_road_rules.cpp`, and the `roads` flow of the UI test; macOS (2026-12-28), not on Windows or Linux |
| Terrain and streets | `tests/editor/test_landscape.cpp`, `tests/render/test_terrain.cpp`. Brush strokes, masks, height import, history, journal bytes, native saves, painted surfaces, road profiles, offsets, snapping and selective chunk rebuilds. The `landscape` flow in `tools/editor_ui_test.py` exercised a stroke, undo, redo, street creation and bend rounding on macOS with Metal |
| Map areas and properties: the kinds and their fields, polygon operations, history, journal bytes, native save; boundaries, conditions, scoring, picture | `tests/editor/test_entity_edit.cpp`, `tests/editor/test_map_properties.cpp`; every area of KH `freeplay` through the editor's own forms (needs `OE_GAME_DIR`); passed on Linux (2026-12-19) |
| Frame time (target: at most 10 ms) | KH `freeplay` turning, Release, `--benchmark 20`. Reference desktop (Windows), 1920x1080 window: mean 2.2 ms, 99th percentile 2.6 ms. Reference laptop (macOS), 2560x1440 pixels: mean 8.3 ms, 99th percentile 9.5 ms (looks held at 120 Hz by the system) |

Editing on KH `freeplay` (9305 placed objects), `--benchmark-edit`, Release, on the reference desktop (Windows),
1920x1080 window, 2026-12-16, three runs on an otherwise idle machine. The target is at most 10 ms a
frame and 2 ms for an edit. A drag's frames include the one that takes hold and the one that lets go.

| What | Mean frame | 99th percentile |
|---|---|---|
| Still or turning; 1 to 9305 selected | 2.7 to 3.1 ms | at most 5.3 ms |
| Dragging 1, 100 or 1000 objects | 2.7 to 3.1 ms | at most 4.7 ms |
| Dragging all 9305 | 6.8 to 8.0 ms | 8.8 to 9.7 ms |
| Building a scene (paste 100, move, turn, duplicate, scale, delete), 120 edits | 5.1 to 5.2 ms | at most 7.9 ms |
| Undoing, redoing all of it | 4.9 to 5.2 ms | at most 7.5 ms |
| Night, turning; dragging one | 4.0 ms, 3.7 to 3.9 ms | at most 5.9 ms, 5.5 ms |

One edit of 100 objects, main thread: move, turn and scale 0.2 ms, delete 0.05 ms, duplicate 1.2 ms
(worst 1.5), paste 1.4 ms (worst 1.7); about 0.75 ms of either of the last two is the viewport.
Taking hold of all 9305 takes 3.5 to 3.9 ms of its frame, letting go 1.2 to 1.6 ms. Undoing that drag
is one frame of 15 to 16 ms (the edit is 5 ms of it, the rest mostly the static shadows drawn again).

What keeps these: the document counts names as they change, so pasting does not look through the map;
it and the view reserve room to grow when a map is opened; after more than 500 objects have moved, the
view makes their pick shapes over the following frames (1.5 ms each), or at once when something picks.

Not checked: the **system's folder dialog**
("Browse...": the script gives it its answer) and the Windows editor with a person at it.

`toml++` 3.4 runs into its own asserts and "unreachable" branches on some bad input (an abort in a
debug build, undefined behaviour in a release one). `codec/native/toml.cpp` turns its asserts off
(its parser then reports the error) and refuses non-ASCII outside strings and comments, which valid
TOML never has, before the parser sees it.

Rules (from the plan): panels only call `oe::editor`; `oe::editor` never includes ImGui or SDL;
only `src/drivers` includes SDL, so the editor reads input through Dear ImGui and draws the scene
with `Renderer::draw_to_view`, which returns the picture as an `ImTextureID`.
