# Native bake containers, version 1

The runtime and editor share the native map and prototype readers. Version 1 stores
the source records in compressed, individually addressable blocks. It retains map
ids, the floor, editor metadata and unknown fields. A prototype is the complete
resolved definition with its inheritance link removed. Child references stay
references. Editing and rebaking a variant still uses its source and base.

The following fields are **confirmed** by the writer and reader in
`src/codec/src/native/baked.cpp`. Integers are unsigned little-endian 32-bit.

- Eight ASCII bytes `OEMAP001`, `OEPRO001` or `OEMSH001`, then the number of entries.
- Each directory entry holds the byte length of its UTF-8 name, the name, the
  uncompressed length, the absolute offset and the compressed length.
- Entries are sorted by name and unique. Map names are relative native map file
  names. A prototype has one entry named `prototype`. A mesh (`.oemesh`) has
  `mesh`, plus optional `animations` and `images`.
- Independent zlib streams follow in directory order without gaps or trailing
  bytes. Limits are 100,000 entries, 1,024 bytes per name, 256 MiB per file and
  1 GiB each for the container and the expanded total.

The reader checks the directory before inflating and validates the decoded records.
The current reader loads all blocks and parses TOML at load time. Precomputed
navigation, flat runtime arrays and on-demand chunk loading remain future work.

A mesh entry with scene nodes uses schema 3 (**confirmed** by the writer and reader).
After the metadata and the schema 2 morph animation list (possibly empty), a count
precedes the nodes in import order. Each stores the name, pivot and triangle count.
The ranges are consecutive and cover all triangles. Without nodes the writer keeps
schema 2 for morphs and schema 1 otherwise. Re-bake older models to expose their nodes.

## Baked files under legacy names

A `.oemod` ([../modding/packaging.md](../modding/packaging.md)) keeps the names maps and scripts
use. `read_e4m`, `read_v3o` and the prototype source reader accept the baked container by its
magic under the `.e4m`, `.v3o` and `.e4p` name (**confirmed** in the code). Such a map has no
floor inside (the `.eft` is read), and such a prototype behaves as a legacy one (its light
sidecar is read as usual). So mount order and overrides work as for the originals.

Beside a baked (or native) model a pack may hold `<model file>.oelod`, the finished levels of detail
([oemod.md](oemod.md)).

## Preprocessed scripts (`.script.oec`)

Beside a script, in a `.oemod`: the magic `OESCR001`; then, as little-endian 64-bit numbers and
length-prefixed strings, an FNV-1a hash and the size of the script it was made from, the hoisted
includes, the source after the namespace header, the script objects and the warnings
(`src/script/src/legacy_preprocess.cpp`, **confirmed**). The host fills in the namespace and
`PROCESS_ID` and uses the file only if the hash and size match the script it read. **Change the
magic whenever the preprocessor's output changes.** CINT has no portable compiled form, so it still
parses the source; going further would need saving CINT's own tables or another interpreter.

## Runtime selection

The viewer, server, ambient audio and `oe-sim` share the map reader. For a logical
map name the highest mount with a matching map wins. Within that mount prefer
`Maps/name.oemap`, then `Maps/name/map.toml`, then the original map. A source
folder supplies all its own chunks. An interrupted save or a broken winning
file is an error. `base:` restricts the search to the game. The editor opens the
specific source chosen for editing, even if a conversion exists alongside it.

Mount the bake folder last to use its outputs. The viewer takes the embedded
floor from the chosen map. Runtime placements fold the separate editor scale
into the transform columns. Map object ids and script names remain unchanged.

## Tables

Baked TOML entries are stored as a binary tree: the magic `\0OETBL01`, then the tree
(`write_table_binary`, `read_table_binary` in `src/codec/src/native/table_binary.cpp`). It is exact:
the tree read back equals the one written. `read_table` takes either form, so older files with TOML
text still load. Loading times: [performance.md](../performance.md) "Loading an unbaked mod folder".
