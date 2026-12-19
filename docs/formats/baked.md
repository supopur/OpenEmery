# Native bake containers, version 1

The runtime and editor share the native map and prototype readers. Version 1 stores
the source records in compressed, individually addressable blocks. It retains map
ids, the floor, editor metadata and unknown fields. A prototype is the complete
resolved definition with its inheritance link removed. Child references stay
references. Editing and rebaking a variant still uses its source and base.

The following fields are **confirmed** by the writer and reader in
`src/codec/src/native/baked.cpp`. Integers are unsigned little-endian 32-bit.

- Eight ASCII bytes `OEMAP001` or `OEPRO001`, then the number of entries.
- Each directory entry holds the byte length of its UTF-8 name, the name, the
  uncompressed length, the absolute offset and the compressed length.
- Entries are sorted by name and unique. Map names are relative native map file
  names. A prototype has one entry named `prototype`.
- Independent zlib streams follow in directory order without gaps or trailing
  bytes. Limits are 100,000 entries, 1,024 bytes per name, 256 MiB per file and
  1 GiB each for the container and the expanded total.

The reader checks the directory before inflating and validates the decoded records.
The current reader loads all blocks and parses TOML at load time. Precomputed
navigation, flat runtime arrays and on-demand chunk loading remain future work.
