# Mod package (`.e4mod`, `E4MP`)

Archive format used by Emergency 4's `ModInstaller.exe` to distribute mods as a
single `.e4mod` file.

Surveyed against `NY Submod Extreme 1.0.e4mod` (673,776,880 bytes, 1,192
subdirectories, 9,206 files, 30,289 chunks). Every multi-byte integer is
little-endian.

## Header

| Offset | Size | Type | Field | Confidence |
|---|---|---|---|---|
| 0 | 4 | `char[4]` | Magic `"E4MP"` (`45 34 4D 50`) | confirmed |
| 4 | 5 | `u8[5]` | Header bytes (`00 01 01 00 00` in the surveyed file; meaning unknown, possibly version/flags) | unknown |
| 9 | … | `DirNode` | Root directory node (its `dir_name` is the mod's folder/display name, e.g. `"NY Submod Extrem 1.0"`) | confirmed |
| *end of tree* | 4 | `u32` | Tree terminator (`00 00 00 00`) immediately before the first file payload | likely |

## Strings (`lstr`)

Length-prefixed, NUL-terminated Windows-1252 (ANSI) strings:

| Field | Type | Meaning |
|---|---|---|
| `length` | `u32` | Byte count of `chars`, including the trailing `0x00` |
| `chars` | `u8[length]` | Windows-1252 bytes ending with `0x00` |

Observed non-ASCII Windows-1252 characters in paths include `0xDF` (`ß` in
`Wei\xdf`) and `0xFC` (`ü` in `T\xfcr.v3o`, `Gr\xfcn.jpg`). Our reader converts
all names to UTF-8 at the codec boundary.

## Directory tree (`DirNode`)

Directories are stored recursively in pre-order:

| Field | Type | Meaning |
|---|---|---|
| `dir_name` | `lstr` | Directory name (mod name for the root node) |
| `num_subdirs` | `u32` | Number of immediate child directories |
| `subdir_names` | `lstr[num_subdirs]` | Immediate child directory names in order |
| `num_files` | `u32` | Number of files in this directory |
| `files` | `FileEntry[num_files]` | File records (see below) |
| `subdirs` | `DirNode[num_subdirs]` | Recursive child directory nodes, matching `subdir_names` |

### `FileEntry`

| Field | Type | Meaning |
|---|---|---|
| `file_name` | `lstr` | File name |
| `offset` | `u32` | Absolute byte offset of the file's first chunk from the start of the `.e4mod` file |
| `size` | `u32` | Total uncompressed file size in bytes |

## File payloads (chunked zlib)

Each file at `offset` is stored as one or more contiguous chunks of at most
**65,535 bytes** (`0xFFFF`) of uncompressed data:

| Field | Type | Meaning |
|---|---|---|
| `compressed_size` | `u32` | Byte length of `payload` |
| `uncompressed_size` | `u32` | Decompressed byte length of this chunk (`<= 65535`) |
| `payload` | `u8[compressed_size]` | Standard zlib stream (`78 9C ...`) |

### Quirks

- **Zero-byte files.** A file with `size == 0` in its `FileEntry` still has one
  chunk at `offset` with `compressed_size = 8`, `uncompressed_size = 0`, and an
  empty zlib stream (`78 9C 03 00 00 00 00 01`).
- **Uncompressed fallback.** All 30,289 chunks in the surveyed `.e4mod` are
  zlib-compressed; if a chunk ever has `compressed_size == uncompressed_size`
  and `uncompressed_size > 0` without a `0x78` zlib header byte, our reader
  treats it as raw uncompressed bytes (**unknown** whether `ModInstaller.exe`
  can emit uncompressed chunks).
- **4 GiB limit.** `offset` and `size` are `u32`, limiting archives to 4 GiB.

## Limits of our reader

The archive's numbers are not trusted (`e4mod.hpp`): a chunk of at most 16 MiB on either side and
never past the file's declared size, a path of at most 4,096 bytes, 64 MiB of paths in all, 16 GiB
unpacked in all. Names of Windows devices (`CON`, `NUL`, `COM1`, ..., with any extension) are
refused like `..`. Extraction checks every path and the total before it writes anything.

## Implementation

- `install_e4mod` (the game's **Install mod** row) unpacks into `.installing` and moves the result
  into place, keeping a replaced mod in `.previous`.

- Codec: [src/codec/include/oe/codec/legacy/e4mod.hpp](../../src/codec/include/oe/codec/legacy/e4mod.hpp),
  [src/codec/src/legacy/e4mod.cpp](../../src/codec/src/legacy/e4mod.cpp)
- CLI: `oe-tool e4mod-extract [--list] [--no-subdir] [--out <dir>] <file.e4mod>`
  (extracts into `<dir>/<mod name>/` by default, or `<dir>/` with `--no-subdir`)
