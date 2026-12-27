# `.oemod`: a baked mod in one file (ours)

The whole mod folder as one file, mounted in its place (`vfs::open_mount`). Code:
`oe/vfs/pack.hpp` (`PackWriter`, `PackMount`). The mod's name for the engine is the file
name without `.oemod`. Version 1; all numbers are little-endian.

## Layout

Header, payloads, directory (last, so the writer streams the payloads).

Header, 56 bytes:

| Offset | Type | Field |
|---|---|---|
| 0 | 8 bytes | magic `OEMODPK` + 0x1A |
| 8 | u32 | version, 1 |
| 12 | u32 | flags, 0 |
| 16 | u64 | directory offset |
| 24 | u64 | directory size (the directory ends the file) |
| 32 | u64 | file size |
| 40 | u32 | number of files |
| 44 | u32 | CRC-32 of the directory |
| 48 | u32 | reserved, 0 |
| 52 | u32 | CRC-32 of header bytes 0..51 |

Directory:

- u32 count of meta entries, then each as u16 length + key, u32 length + value (UTF-8).
  Meant for: mod name, version, engine version, source fingerprint, overall content hash.
- one record per file, **sorted by folded key** (`fold_case(normalize(path))`), keys unique:
  u16 length + path (original case, normalized), u8 codec (0 store, 1 deflate: a zlib
  stream), u8 flags (0), u64 offset, u64 size, u64 stored size, 32 bytes content hash.

Payloads start at a multiple of 4096 for stored files of 64 KiB and more (usable straight
from the mapping), otherwise of 16. A file that deflate does not shrink is stored.

## Reading

The file is memory-mapped (positioned reads if that fails); opening reads the header and
directory only. It is refused when a checksum or the file size is wrong, a name is absolute,
has `..` or is not normalized, records are out of order, or a payload is out of range or
overlaps another. Limits: 512 MiB per file, 256 MiB of directory, 1 MiB per meta value.
Payloads have no checksum of their own (deflate streams carry zlib's). A pack must not be
changed in place while mounted; `PackWriter` writes a temporary file and renames it.

Stored (uncompressed) entries are used where they lie in the mapped file: `Vfs::share` hands out the
bytes with an owner that keeps the mapping alive, and `read_dds` with that owner does not copy
block-compressed levels.

## Stored levels of detail (`<model file>.oelod`)

`oe-tool mod-bake` writes, beside each static model, what `render::prepare_mesh` would compute at
every load: the welded and reordered mesh and its levels of detail. It is stored uncompressed and
has no content hash (it is not gameplay content). Code: `oe/render/model_prepare.hpp`; all numbers
little-endian (**confirmed** by the writer and reader).

- Magic `OELOD001`, u32 number of entries (at most 8). A model has a second entry when it looks
  different as a reflective model (AlphaReflection).
- Each entry: 16-byte hash of the inputs, u32 payload size, payload.
- Payload: u32 vertex, index, submesh, extra vertex and extra index counts, u8 contiguous, a u32
  submesh count for each of the 6 levels (0 or the mesh's), then the vertices (36 bytes each, as
  `render::Vertex`), indices (u32), submeshes (3 u32), extra vertices, extra indices, each level's
  submeshes and the 6 whole-level ranges.

The hash covers everything `prepare_mesh` reads: vertices, indices, submeshes, each material's alpha
mode and shading, whether levels are allowed, the level table and `render::kPrepareVersion`. **Raise
that constant when the ordering or simplification code or its constants change.** The loader uses an
entry only if the hash of what it built matches, and checks every size and index; otherwise it
computes as for a folder. Skinned and morph-animated models have none.

## Content hash

The per-file digest of the multiplayer content check (`net::content_digest`): SHA-256 of
u64 key length, folded key, u64 length, content, after unwrapping the
[container](container.md) and, for `.xml`, `.toml` and `.e4p` text, dropping the BOM,
trailing blanks, empty lines and line-end differences. All zero means absent; the check then
reads the file. A baked mod and its folder give the same fingerprint.

The stored digest is trusted. A player could edit it to get past the check, but they could
just as well edit the client: the check finds mismatched installs and is **not anti-cheat**.
