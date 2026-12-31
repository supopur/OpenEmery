#pragma once
// Pictures of assets for the asset browser, made when first shown and kept on disk. Textures are
// scaled down on a thread of their own; models and prototypes are loaded on the asset loader's
// threads and drawn here, a few a frame, with resources that are freed again.

#include "oe/assets/assets.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/editor/asset_index.hpp"
#include "oe/editor/thumbnail_cache.hpp"
#include "oe/vfs/vfs.hpp"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace oe::editor_app {

class Thumbnails {
  public:
    // `files` and `renderer` must outlive this.
    Thumbnails(drivers::Renderer& renderer, const vfs::Vfs& files, editor::ThumbnailCache cache);
    ~Thumbnails();
    Thumbnails(const Thumbnails&) = delete;
    Thumbnails& operator=(const Thumbnails&) = delete;

    // At the start of a frame, before any picture is shown: frees pictures not shown for long.
    void new_frame();
    // The picture of an asset as an ImTextureID, or 0 if it has none (yet: it is then made).
    std::uint64_t get(const editor::AssetIndex& index, std::size_t asset);
    // A material was written: its ball is made again, also the one kept on disk.
    void forget(const std::string& path);
    // Once a frame, after the get() calls: finishes what is ready, for about `budget_ms`.
    void update(double budget_ms);
    // Nothing that was asked for is still being made.
    bool idle() const { return busy_ == 0; }

  private:
    enum class State : std::uint8_t { Wanted, Working, Done };
    struct Entry {
        State state = State::Wanted;
        std::uint64_t image = 0; // 0 when done: it has no picture
        std::uint64_t used = 0;  // the frame it was last asked for
        std::filesystem::path file;
        model::AssetKind kind = model::AssetKind::Texture;
        std::int64_t modified = 0; // of a material: a newer file gives a new ball
    };
    struct Ready {
        std::string path; // with its device
        std::optional<model::Image> image;
    };

    void start(const std::string& path, Entry& entry);
    void finish(const std::string& path, const std::optional<model::Image>& image);
    std::optional<model::Image> draw(const assets::Prototype& prototype);
    void texture_worker();
    void material_worker(); // apart: a large material must not hold up the pictures

    drivers::Renderer& renderer_;
    const vfs::Vfs& files_;
    editor::ThumbnailCache cache_;
    std::unordered_map<std::string, Entry> entries_;
    std::vector<std::string> wanted_; // the latest last: what is on screen is made first
    std::uint64_t frame_ = 1;
    std::size_t busy_ = 0;

    std::unique_ptr<assets::AssetLoader> loader_; // replaced now and then: it keeps all it loads
    std::size_t loaded_ = 0;
    std::vector<std::shared_ptr<const assets::Prototype>> prototypes_;

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::string> textures_;
    std::deque<std::string> materials_;
    std::deque<Ready> ready_;
    bool stop_ = false;
    std::thread thread_, material_thread_;
};

} // namespace oe::editor_app
