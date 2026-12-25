#pragma once
// Legacy .e4mod (E4MP) mod package archive: read index, decompress entries, and
// extract to disk. See docs/formats/e4mod.md.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"

#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <string>
#include <vector>

namespace oe::codec::legacy {

struct E4modFileEntry {
    std::string path; // relative UTF-8 path with '/' separators
    std::uint32_t offset = 0;
    std::uint32_t size = 0; // uncompressed size in bytes
};

struct E4modPackage {
    std::string mod_name;
    std::vector<std::string> dirs; // relative UTF-8 directory paths with '/' separators
    std::vector<E4modFileEntry> files;
};

// Limits on what an archive's own numbers may ask for.
inline constexpr std::size_t kMaxE4modPath = 4096;                  // bytes of one path
inline constexpr std::size_t kMaxE4modPathBytes = 64u << 20;        // bytes of all paths together
inline constexpr std::uint32_t kMaxE4modChunk = 16u << 20;          // bytes of one chunk, either side
inline constexpr std::uint64_t kMaxE4modOutput = std::uint64_t{16} << 30;

struct E4modExtractOptions {
    bool overwrite = true;
    bool create_mod_subdir = true;
    std::uint64_t max_total_bytes = kMaxE4modOutput; // all files together, as the index declares them
};

struct E4modExtractStats {
    std::string mod_name;
    std::size_t dirs_created = 0;
    std::size_t files_written = 0;
    std::uint64_t bytes_written = 0;
};

// Reads the header and directory tree of an E4MP archive from a seekable stream.
Result<E4modPackage> read_e4mod_index(std::istream& in);

// Reads the header and directory tree from an in-memory buffer.
Result<E4modPackage> read_e4mod_index(ByteView data);

// Reads and decompresses one file entry from a seekable stream.
Result<Bytes> read_e4mod_file(std::istream& in, const E4modFileEntry& entry);

// Reads and decompresses one file entry from an in-memory buffer.
Result<Bytes> read_e4mod_file(ByteView data, const E4modFileEntry& entry);

// Extracts an .e4mod archive on disk into out_dir (or out_dir/<mod_name> when
// options.create_mod_subdir is true).
Result<E4modExtractStats> extract_e4mod(const std::filesystem::path& archive_path,
                                        const std::filesystem::path& out_dir,
                                        const E4modExtractOptions& options = {});

struct E4modInstall {
    std::string mod_name;
    std::filesystem::path folder;   // where the mod now is
    std::filesystem::path previous; // the copy it replaced, kept; empty if it is new
};

// Installs an archive as mods_folder/<mod name>. It is unpacked beside that first, so a damaged
// archive or a full disk leaves what was there untouched. A mod of the same name is moved to
// mods_folder/.previous/<mod name>, replacing an older one there.
Result<E4modInstall> install_e4mod(const std::filesystem::path& archive_path,
                                   const std::filesystem::path& mods_folder);

} // namespace oe::codec::legacy
