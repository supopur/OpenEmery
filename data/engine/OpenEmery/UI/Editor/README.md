# The editor's icons

One SVG per icon, read by `oe-editor` when it starts: change a file, start the editor again, and it shows. No
program holds a drawing of its own. Which button uses which file: `file_of` in `apps/oe-editor/widgets.cpp`
(general) and `apps/oe-editor/road_icons.cpp` (roads).

The style is the maintainer's. Their own drawings are `up_arrow`, `down_arrow`, `enviroment`, `magnet`, `move_tool`,
`road_tool`, `rotate_tool`, `ruler_tool`, `scale_tool` and `terrain_tool`; the others follow the rules read from them:

- **Canvas** 91.63 × 91.63. Shapes stay between about 9.9 and 81.7, centred on 45.81.
- **One stroke**: 5, no fill, cut (butt) ends, round or mitred corners. Weight 10 only for something solid: the magnet,
  tyres, the stripes of a crossing, the bar of a sign.
- **Solid** only for arrowheads, dots and small masses. Arrowheads are right-angled triangles, 24.3 wide and 12.15 long
  (21.26 and 10.63 where it is tight).
- **Angles** of 45° where a slope has no reason to be another.
- **Road markings** are dashed 6 and 4; kerbs are plain strokes. Every road icon uses these two.
- **One colour.** The editor takes only the shapes and paints them in its text colour, so signs differ by shape.
- A tool shows the thing or the movement, not a letter. Check it at 22 pixels before keeping it.

Illustrator's SVG export works as it is, `<style>` classes included. Text must be outlines: no fonts are loaded.
