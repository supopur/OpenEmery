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
