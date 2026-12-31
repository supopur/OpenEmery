# Mod shaders

A mod can replace the engine's vertex and fragment programs with its own GLSL. There is no
preset or manifest to select: the files are the mod. The player's graphics preferences stay their own.

## Build

You need `glslangValidator` and `spirv-cross` on PATH (the Vulkan SDK has both) and Python 3.
No source checkout is needed: the game ships the tools and the engine's sources in its
**Mod SDK** folder (in **Extras** on the macOS disk image), `modsdk` (Windows install folder, Linux archive). In a
checkout they are `tools/` and `src/drivers/shaders/`.

```sh
python3 -I tools/compile_mod_shaders.py "<mod>" --init                 # what can be copied
python3 -I tools/compile_mod_shaders.py "<mod>" --init tonemap.frag    # copy what you will change
python3 -I tools/compile_mod_shaders.py "<mod>"                        # build the .oes files
```

Sources are in `<mod>/OpenEmery/Shaders/`. Copy only the files you change: everything else is
read from the engine at each build, so engine fixes reach your mod. A copy starts with an
`// oe-base` line naming the engine's version of the file. Keep it. An unchanged copy builds
nothing, and a warning says when the engine's file has changed since you copied it. Shared
includes such as `lighting.glsl` can be overridden, and you can add your own. Every stage that
reads a changed include gets a new [pack](../formats/oes.md). The compute and ray query
programs cannot be replaced, so they keep the engine's includes.

Ship the `.oes` files. Rebuild them when a new engine refuses them.
Interface version 6 (2026-12-31) added the values of [editor materials](materials.md) to the material block of the mesh, water
and detail shaders, so packs built before it must be built again.

The [example](../../examples/photographic/OpenEmery/Shaders/tonemap.frag) has its own tone curve
and depth-dependent colour balance:

```sh
python3 -I tools/compile_mod_shaders.py examples/photographic
build/check/apps/oe-viewer/oe-viewer --mod-shaders "$GAME" "$MOD" examples/photographic mod:Maps/freeplay.e4m
```

## What a shader may do

Every `.vert` and `.frag` of the engine can be replaced. Its interface is the engine's: the same
input and output locations, the same bindings, and uniform and storage blocks with the same
member names, order, types and offsets. Resources you do not use may be left out. None can be
added, so there are no new textures and no per-material programs
([material maps](materials.md) supply per-material data). The compiler and the game both check
this. Keep vertex positions consistent with the depth and shadow passes.

The `Water` block in `water.frag` now ends with a [ripple grid](../presentation.md#water-ripples-and-wakes).
Read it only when `water_params.w` is set. In a wave record with negative
`shape.w`, check the water quality (`water_params.y`). On Low the record
describes a bow wave aligned with the hull. On High, `centre.xyz` is the
start of a wake segment, `shape.xy` the displacement to its end, `shape.z`
and `centre.w` the start and end ages in seconds, and `-shape.w` the half
beam in world units. The game also accepts shaders built
with the original three-vector block. Those shaders keep their own water effects.

`tonemap.frag` may also declare one block of the engine's own:

```glsl
layout(set = 3, binding = 1) uniform ModFrame {
    vec4 mod_time; // x: seconds since the start, y: wetness, z: overcast, w: 0
    vec4 mod_view; // xy: frame size in pixels, zw: 0
};
```

Other stages have no such block: several already use all four uniform buffers SDL_GPU allows.
The water's block already carries the time. There are no mod-defined parameters.

## Playing

A player needs both switches, in the game under **Settings > Graphics** or in the viewer's F12
Graphics panel:

1. **Appearance > Allow mod shaders** (off by default; `oe-viewer --mod-shaders` turns it on
   and trusts every mounted mod for that run);
2. **Trust** for each mod that ships shaders.

The editor runs what these settings allow.

- A mod's shaders are used together or not at all. If one file is bad, was built for another
  engine or fails in the driver, the engine's programs are used for all of that mod's stages.
- Two mods can replace different stages. When both replace one, the mod mounted later wins and
  the earlier one is not used at all; if the winner fails, the next one is used.
- Every refusal and its reason is shown in the game and written to the console, and listed in
  the F12 Graphics panel.
- **Reload** in that panel reads the files again. A mod author needs no restart.
- A marker is written while mod shaders run and removed after a few seconds of frames and on
  a clean exit. If the program died with it there, mod shaders stay off until you trust the mod
  again or press Reload.

## Limits of the checks

A shader is a program on the player's graphics card. The engine checks the resources and
layouts it asks for. It cannot tell whether a loop ever ends, so a hostile or broken shader can
still hang the graphics driver. On macOS the Metal source in the pack is what runs: it is
checked for the resources it binds, not proved to be the same program as the SPIR-V. Trust only
mods you would run a program from.
