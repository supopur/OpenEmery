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

struct E4modExtractOptions {
    bool overwrite = true;
    bool create_mod_subdir = true;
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

} // namespace oe::codec::legacy
