# Compressed container (any file)

A 20-byte header followed by a zlib stream. In the base game it wraps every
`.v3o` (3670) and `.pscript` (21) and `Data/UpdateNotify` (empty payload).

**It is a filesystem-level feature, not part of any one format.** The BFERF mod
wraps `.dds` (23), `.png` (15), `.script` (92 of 95), `.pscript` (1) and `.v3o`
(78 of 2830), and leaves the other 2752 `.v3o` uncompressed. So the original
engine must check every file it opens for the magic and unwrap it
transparently (**likely**). Our VFS does the same: codecs never see the container.

| Offset | Size | Field | Value | Confidence |
|---|---|---|---|---|
| 0 | 4 | magic | `D3 C0 37 13` (= `0x1337C0D3` little-endian) | confirmed |
| 4 | u32 | version | always `1` | confirmed |
| 8 | u32 | uncompressed size | size of the decompressed payload | confirmed |
| 12 | u32 | unknown | always `0` | confirmed (value) |
| 16 | u32 | unknown | always `0xECC83F2C` | confirmed (value) |
| 20 | … | zlib stream (with zlib header, `78 9C` or `78 DA`) | | confirmed |

## Quirks a reader must handle

- **Unfinished streams.** 129 `.v3o` and all 21 `.pscript` streams are
  sync-flushed (`00 00 FF FF` markers) but have no final block, so strict
  zlib "decompress all" fails with "incomplete stream". Decompress in streaming
  mode and stop at the declared uncompressed size.
- **Short payloads.** 3 files decompress to fewer bytes than declared, with all
  input consumed: `ObjectChildren/fgr_t_rotor.V3O` (4193537 of 4301410),
  `ObjectChildren/phc_rotor.V3O` (979748 of 1017794), `Equipment/jumppad01.V3O`
  (394618 of 481453). Unknown whether the original engine reads them truncated
  or whether they are damaged. Our reader must accept them and warn.
  **Open:** check how the original game renders these three models.

## Payloads

- `.v3o`: Vision text model, see [v3o.md](v3o.md).
- `.pscript`: the script after the engine's preprocessing, see [pscript.md](pscript.md)
  (corrected 2026-12-14: it is not the plain `.script` source). 92 of BFERF's 95
  `.script` files hold the same layout.
