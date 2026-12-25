#pragma once
// The look files of the mounted game and the current map (docs/modding/look.md): loaded, merged,
// reloaded while the program runs and applied to each frame.

#include "assets.hpp"
#include "oe/model/look.hpp"
#include "oe/render/look.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace oe::drivers {
class Renderer;
}
namespace oe::render {
struct FrameParams;
}

namespace oe::viewer {

class LookView {
  public:
    // `map_path`: the open map, for its own look; empty: none.
    void load(AssetLoader& loader, drivers::Renderer& renderer, const std::string& map_path);
    // Reads the files again.
    void reload();
    // A file of the author's, over everything (oe-viewer --look).
    void set_extra_file(std::filesystem::path file);

    // Changes the frame (render::apply_look). `photographic`: the scene style; `enabled`: the
    // player's setting. Looks for changed files once a second.
    void apply(render::FrameParams& frame, const render::LookMoment& moment, bool photographic, bool enabled);

    // What the last apply used, and the files and their warnings, for the F12 panel.
    const model::LookValues& current() const { return current_; }
    const std::string& current_lut() const { return current_lut_; }
    const std::vector<std::string>& files() const { return files_; }
    const std::vector<std::string>& warnings() const { return warnings_; }
    // Set: these values are shown instead of the files' (the panel's editing).
    std::optional<model::LookValues> edit;

  private:
    struct Source {
        std::string name; // for messages
        std::string text;
        bool operator==(const Source&) const = default;
    };
    std::vector<Source> read_sources();
    void compose(std::vector<Source> sources);
    std::uint32_t lut_texture(std::string_view path);

    AssetLoader* loader_ = nullptr;
    drivers::Renderer* renderer_ = nullptr;
    std::string map_look_; // virtual path, empty: no map
    std::filesystem::path extra_;
    std::vector<Source> sources_;
    model::Look classic_, photographic_;
    model::LookValues current_;
    std::string current_lut_;
    std::vector<std::string> files_, warnings_;
    struct Lut {
        std::string path;
        std::uint32_t texture = 0xffffffff;
    };
    std::vector<Lut> luts_;
    double checked_ = 0; // seconds of the steady clock
};

} // namespace oe::viewer
