# A sharper ground for a map

A legacy map's ground is its `.eft`: 16 × 16 tiles of 512 pixels (8192 × 8192 for the whole map),
BC1, no mip levels. OpenEmery lets a mod give a map a finer ground **without touching the `.e4m` or
the `.eft`**: put a *floor folder* beside the `.eft`, named like it with `.floor` for the extension.

```
Maps/map.e4m
Maps/map.eft            the legacy floor (the original game still uses it)
Maps/map.floor/         OpenEmery uses this instead
    floor.toml
    tile_000.dds ... tile_255.dds
```

## Making it

Paint or render one square picture of the whole map, **north up**, covering exactly the area the
`.eft` covers (the 16 × 16 chunks of the terrain), its side a multiple of 16 pixels. 16384 × 16384
gives tiles of 1024 pixels, twice the detail of the `.eft` on each axis. Then:

```bash
oe-tool floor-import --out "<mod>/Maps/map.floor" ground.jpg
```

The tool cuts the picture into the 256 tiles, encodes each as BC1 with its own mip levels and
writes the folder (about 180 MB for 16384²; the picture is not needed afterwards). Mip levels are
averaged in linear light; `--mip-filter srgb` averages the stored values instead, `--fast` encodes faster and a little worse. To check the orientation, compare with the
`.eft`: [oe-tool map-import](../formats/native-map.md), run before the folder exists, writes the
legacy floor's tiles as `floor/tile_NNN.dds`, and tile `k` of your folder must be the same place as
tile `k` there.

## What the game does with it

- The viewer and the editor load the folder instead of the `.eft` when it is there; the tiles go to
  the GPU compressed, as they are: 16384² takes about 170 MB of video memory (the same area as the
  `.eft` decoded takes about 360 MB).
- A folder that cannot be read (a tile missing, a damaged file) is a warning naming the file, and
  the `.eft` is used.
- A mod later in the load order replaces the folder as it replaces any file. Delete the folder to
  get the `.eft` back.

The format of the files is in [native-map.md](../formats/native-map.md) "Floor"; the decision in
[decisions.md](../decisions.md) D-127.

## Material layers

[Material maps](materials.md) add normal, height, roughness and response
data independently of the floor color tiles. The map can use a north-up
pair, per-chunk pairs, or details attached to individual paving textures.
