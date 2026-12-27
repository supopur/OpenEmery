#pragma once
// A whole mod in one file (`<name>.oemod`), mounted instead of the mod folder.
// Format: docs/formats/oemod.md.

#include "oe/vfs/vfs.hpp"

#include <array>
#include <cstdint>
#include <optional>

namespace oe::vfs {

enum class PackCodec : std::uint8_t { Store, Deflate };

using ContentHash = std::array<std::uint8_t, 32>;

struct PackEntryInfo {
    std::string path;         // original case, normalized
    std::uint64_t size = 0;   // bytes of the file
    std::uint64_t stored = 0; // bytes it takes in the pack
    PackCodec codec = PackCodec::Store;
    // Of the normalized content as the multiplayer check uses it; all zero when absent.
    ContentHash hash{};
};

// Writes a pack into a temporary file beside the target; finish() renames it over the target.
// A writer that is destroyed unfinished removes only its own temporary file.
class PackWriter {
public:
    static Result<PackWriter> create(const std::filesystem::path& file);

    PackWriter(PackWriter&&) noexcept;
    PackWriter& operator=(PackWriter&&) noexcept;
    ~PackWriter();

    // Deflate falls back to Store when it does not make the file smaller. Two paths that
    // differ only in case (or slashes) are an error.
    Result<void> add(std::string_view path, ByteView data, PackCodec codec, const ContentHash& hash = {});
    // Setting a key again replaces its value.
    void set_meta(std::string key, std::string value);
    Result<void> finish();

private:
    struct Impl;
    explicit PackWriter(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

// A pack mapped into memory. Opening parses the directory only. All reads are thread-safe.
class PackMount final : public Mount {
public:
    static Result<std::unique_ptr<PackMount>> open(const std::filesystem::path& file);
    ~PackMount() override;

    const std::string* find(std::string_view key) const override;
    Result<Bytes> read_raw(std::string_view key) const override;
    Result<Bytes> read_limited(std::string_view key, std::size_t max_bytes) const override;
    void for_each(const std::function<void(const std::string&)>& fn) const override;
    // The file name without ".oemod", as the mod folder would be named.
    std::string folder_name() const override;

    // The bytes of a Store entry inside the mapping, valid as long as the mount. Empty for
    // Deflate entries, unknown keys and when the file could not be mapped.
    std::optional<ByteView> view(std::string_view key) const;
    // As view(), but the bytes outlive the mount while the owner is held.
    std::optional<FileView> share(std::string_view key) const override;
    const PackEntryInfo* info(std::string_view key) const;
    const std::map<std::string, std::string, std::less<>>& meta() const;

private:
    struct Impl;
    explicit PackMount(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

// A directory gives a DirectoryMount, a file ending ".oemod" (any case) a PackMount.
Result<std::unique_ptr<Mount>> open_mount(const std::filesystem::path& folder_or_pack);

} // namespace oe::vfs
