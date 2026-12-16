#pragma once
// Thumbnails of assets on disk: one PNG per asset, named by a hash of the asset and of what it
// uses, so that a changed model or texture gives a new name.

#include "oe/editor/asset_index.hpp"
#include "oe/model/image.hpp"

#include <filesystem>
#include <optional>

namespace oe::editor {

inline constexpr std::uint32_t kThumbnailSize = 128;

// `image` scaled down into a square of `size`, keeping its shape; the rest is transparent.
model::Image fit_thumbnail(const model::Image& image, std::uint32_t size = kThumbnailSize);

class ThumbnailCache {
  public:
    ThumbnailCache() = default; // keeps nothing
    explicit ThumbnailCache(std::filesystem::path folder) : folder_(std::move(folder)) {}

    // Where the asset's picture is or would be; empty if nothing is kept.
    std::filesystem::path file_for(const AssetIndex& index, std::size_t asset) const;

  private:
    std::filesystem::path folder_;
};

std::optional<model::Image> load_thumbnail(const std::filesystem::path& file);
void store_thumbnail(const std::filesystem::path& file, const model::Image& image); // best effort

} // namespace oe::editor
