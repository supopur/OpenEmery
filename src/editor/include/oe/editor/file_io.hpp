#pragma once
// Files as the editor writes them: nothing old is lost before the new is complete.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"

#include <cstdio>
#include <filesystem>
#include <optional>

namespace oe::editor {

// std::fopen for a path with any characters. `mode` as for fopen ("rb", "wb", "ab").
std::FILE* open_file(const std::filesystem::path& file, const char* mode);
// Flushes to the disk itself, not only to the system.
bool sync_file(std::FILE* file);
// An error if it cannot be read or is larger than `limit`.
Result<Bytes> read_file(const std::filesystem::path& file, std::size_t limit = std::size_t{1} << 30);
// Writes a temporary file beside `file`, syncs it and renames it over.
Result<void> write_file_atomic(const std::filesystem::path& file, ByteView data);

// write_file_atomic for a file read earlier as `base` (none: there was no file). If it has been
// changed since by something else, that version is first copied to `<file>.bak`; true then.
Result<bool> write_keeping_newer(const std::filesystem::path& file, const std::optional<Bytes>& base,
                                 ByteView data);

// A lock that the system drops when the process ends, however it ends: what tells a running editor
// from one that crashed.
class FileLock {
  public:
    FileLock() = default;
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
    ~FileLock() { unlock(); }

    bool try_lock(const std::filesystem::path& file); // false if another holds it
    void unlock();

  private:
    int fd_ = -1;
};

} // namespace oe::editor
