# Roads

For mod authors: what roads drawn in `oe-editor` ([editor.md](../editor.md#roads)) look like, and the names scripts and
map objects use for them.

## Surfaces

OpenEmery has no road textures of its own: every surface is a plain colour until a mod supplies a picture. Put it at
`Textures/Roads/<name>.dds`, `.png` or `.jpg`; the first of these that exists is taken.

| Name | Surface |
|---|---|
| `asphalt`, `asphalt_dark`, `concrete`, `cobble`, `gravel`, `dirt` | the roadway |
| `paving` | pavements |
| `kerb` | kerb stones |
| `grass` | verges and medians |
| `bus`, `bike` | bus and bike lanes |
| `marking` | lines, arrows and crossings |

A picture repeats every 4 m (`paving`: 2 m), so it must tile. It is lit and graded like the rest of the map: a picture that is already dark gets
very dark; an average brightness of 80 to 110 of 255 looks like ordinary asphalt. Normal, height and roughness maps work as for
every other texture ([materials.md](materials.md)), named after the picture: `Textures/Roads/asphalt.png.surface.png`.

Better than a picture is a material ([materials.md](materials.md)) with the surface's name, `Materials/Roads/asphalt.oemat.toml`: it is
used instead of the picture, and its size in metres says how often it repeats. Its break-up hides the repeats of long roads.

A road with the surface **Invisible** draws nothing and only carries traffic, for maps whose ground picture already shows it.

## Traffic lights

The rules of a junction with lights work without any object. To show them, place a traffic light from the asset browser and give it
the name the Junction rules table shows for that road (Advanced mode; the button beside it copies it): `traffic_<junction>_<group>_<seconds>`,
the names the original's maps use ([sim.md](../sim.md), "Traffic lights"). The junction number is the road node's `id`. On a map
that also has lights of its own, make sure its numbers differ.

## Parking

Every painted parking bay becomes a virtual object `parking_<number>`, at most 400 on a map. The numbers are given anew when
the map loads and can change when the roads do, so look for the prefix, not for one number. The engine puts no cars there.
