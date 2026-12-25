# Mod shader pack (.oes)

OpenEmery's own format: one built shader stage of a mod, `OpenEmery/Shaders/<stage>.oes`, where
`<stage>` is an engine program such as `tonemap.frag`. Written by
`tools/compile_mod_shaders.py`, read by `drivers::parse_mod_shader`
([mod shaders](../modding/graphics.md)). All fields are confirmed; integers are little-endian.

| Offset | Type | Field |
|---|---|---|
| 0 | 4 bytes | `OES2` |
| 4 | u32 | mod interface version, `src/drivers/shaders/mod_interface.version` (`kModInterfaceVersion`) |
| 8 | u32 | samplers |
| 12 | u32 | storage buffers |
| 16 | u32 | uniform buffers |
| 20 | u32 | SPIR-V size in bytes |
| 24 | u32 | Metal source size in bytes |
| 28 | u32 | reserved, 0 |
| 32 | u64 | FNV-1a 64 of everything after the header |
| 40 | | SPIR-V 1.0, then the Metal Shading Language source (entry point `main0`) |

The file is at most 8 MB. The counts are the engine stage's own; `tonemap.frag` has one more
uniform buffer when the shader declares the `ModFrame` block. The loader refuses a pack whose
SPIR-V asks for a resource, layout, capability or extension that the engine's program of that
stage does not have, or does not write all of its outputs, and Metal source that binds beyond
the counts or has a writable buffer. Bump the interface version when an engine change makes
older packs wrong in a way these comparisons cannot see, such as a new meaning of a uniform.

The earlier `OES1` packs are refused: rebuild them.
