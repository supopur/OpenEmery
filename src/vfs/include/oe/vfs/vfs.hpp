#pragma once
// Virtual file system: an ordered stack of mounts (base game, then mods on top).
// Lookups are case-insensitive, accept '\' and '/', and resolve the "mod:" device
// through the whole stack. Reads unwrap the compressed container transparently,
// so format code always sees plain bytes.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/vfs/container.hpp"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oe::vfs {

struct IndexStats {
    std::size_t files = 0;
    std::size_t skipped_os_metadata = 0; // .DS_Store, AppleDouble "._*", Thumbs.db
    std::size_t case_collisions = 0;     // names equal except for case; the first one wins
};

// A source of files addressed by normalized relative paths.
// A file's bytes inside a mapped pack, valid as long as `owner` is held.
struct FileView {
    ByteView bytes;
    std::shared_ptr<const void> owner;
};

class Mount {
public:
    virtual ~Mount() = default;
    // `key` is fold_case(normalize(path)). Returns the stored (original-case) path if present.
    virtual const std::string* find(std::string_view key) const = 0;
    virtual Result<Bytes> read_raw(std::string_view key) const = 0;
    // read_raw that fails for files over `max_bytes`; mounts that know the size do not read them.
    virtual Result<Bytes> read_limited(std::string_view key, std::size_t max_bytes) const {
        Result<Bytes> data = read_raw(key);
        if (data && data->size() > max_bytes) {
            return make_error("file exceeds read limit");
        }
        return data;
    }
    // The stored bytes without a copy, from a mount that has them in memory anyway.
    virtual std::optional<FileView> share(std::string_view key) const {
        (void)key;
        return std::nullopt;
    }
    // Calls fn(original_case_path) for every file.
    virtual void for_each(const std::function<void(const std::string&)>& fn) const = 0;
    // The name of the folder or archive the files come from (UTF-8); empty if it has none.
    virtual std::string folder_name() const { return {}; }
};

// A directory on disk, indexed once at construction.
class DirectoryMount final : public Mount {
public:
    static Result<std::unique_ptr<DirectoryMount>> open(const std::filesystem::path& root);

    const std::string* find(std::string_view key) const override;
    Result<Bytes> read_raw(std::string_view key) const override;
    // Bounded read-ahead. Larger files are left to the foreground reader.
    Result<Bytes> read_limited(std::string_view key, std::size_t max_bytes) const override;
    void for_each(const std::function<void(const std::string&)>& fn) const override;

    const IndexStats& stats() const noexcept { return stats_; }
    const std::filesystem::path& root() const noexcept { return root_; }
    std::string folder_name() const override;

private:
    explicit DirectoryMount(std::filesystem::path root) : root_(std::move(root)) {}
    Result<void> index();

    std::filesystem::path root_;
    std::map<std::string, std::string, std::less<>> files_; // folded key -> original-case virtual path
    // Keep the exact disk spelling when NFC or archive repair changes a name.
    std::map<std::string, std::string, std::less<>> disk_paths_;
    IndexStats stats_;
};

// True for files that operating systems add and that are never game data:
// ".DS_Store", "Thumbs.db", "desktop.ini", and macOS AppleDouble files ("._name"
// whose content starts with 00 05 16 07). `head` is the first bytes of the file.
bool is_os_metadata(std::string_view filename, ByteView head);

struct ReadInfo {
    std::string mount_name;
    std::string stored_path;
    bool was_container = false;
    ContainerInfo container;
};

// One mount's copy of a file (Vfs::read_layers).
struct LayerFile {
    std::string mount_name;
    std::string folder; // Mount::folder_name
    Result<Bytes> data;
};

class Vfs {
public:
    // Mounts added later take priority (mount the base game first, then mods).
    void add_mount(std::string name, std::unique_ptr<Mount> mount);

    // Highest priority mount holding any candidate, for assets that span a folder.
    // Candidates are normalized, case-folded keys without devices.
    const Mount* find_mount(std::span<const std::string> keys, bool base_only) const;

    bool exists(std::string_view virtual_path) const;
    // Reads a file and unwraps the compressed container if present.
    Result<Bytes> read(std::string_view virtual_path, ReadInfo* info = nullptr) const;
    // Reads the stored bytes without unwrapping.
    Result<Bytes> read_raw(std::string_view virtual_path, ReadInfo* info = nullptr) const;

    // The file without a copy, if it lies ready in a mapped pack; else read() it.
    std::optional<FileView> share(std::string_view virtual_path) const;

    // Every mount that has the file (a path without a device), lowest priority first: for
    // files of which every mod has its own, not the top one.
    std::vector<LayerFile> read_layers(std::string_view path) const;

    // Content checks need every layer in mount order, including shadowed files.
    std::size_t mount_count() const { return mounts_.size(); }
    const Mount& mount(std::size_t index) const { return *mounts_.at(index).mount; }

    // Every visible file (top-most mount wins), as original-case relative paths.
    std::vector<std::string> list() const;

private:
    struct Entry {
        std::string name;
        std::unique_ptr<Mount> mount;
    };
    Result<std::string> resolve_key(std::string_view virtual_path, bool* base_only) const;
    std::vector<Entry> mounts_; // in priority order: last = highest
};

} // namespace oe::vfs
