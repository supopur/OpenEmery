#pragma once
// The look files of the mounted game and the current map (docs/modding/look.md): loaded, merged,
// reloaded while the program runs and applied to each frame.

#include "assets.hpp"
#include "oe/model/look.hpp"
#include "oe/render/look.hpp"
#include "oe/render/sky.hpp"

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
    // player's setting; `preset`: the player's colour preset (codec::native::look_preset_text), over
    // the mods' and map's files and shown even when those are off. Looks for changed files once a
    // second. `sky` and the map's `cycle`: the sky of the moment (render::apply_sky).
    void apply(render::FrameParams& frame, render::LookMoment moment, bool photographic, bool enabled,
               std::string_view preset, render::SkyQuality sky, const model::DayCycle& cycle);

    // What the last apply used, and the files and their warnings, for the F12 panel.
    const model::LookValues& current() const { return current_; }
    const std::string& current_lut() const { return current_lut_; }
    const std::string& current_sky() const { return current_sky_; }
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
    const render::SkyImage* sky_image(std::string_view path);
    void apply_look(render::FrameParams& frame, const model::Look& look, double seconds);

    AssetLoader* loader_ = nullptr;
    drivers::Renderer* renderer_ = nullptr;
    std::string map_look_; // virtual path, empty: no map
    std::filesystem::path extra_;
    std::string_view preset_; // the text of the player's preset
    bool enabled_ = true;
    std::vector<Source> sources_;
    model::Look classic_, photographic_;
    model::LookValues current_;
    std::string current_lut_, current_sky_;
    std::vector<std::string> files_, warnings_;
    struct Lut {
        std::string path;
        std::uint32_t texture = 0xffffffff;
    };
    std::vector<Lut> luts_;
    struct Sky {
        std::string path;
        render::SkyImage image;
    };
    std::vector<Sky> skies_;
    render::SkyCache sky_cache_;
    double checked_ = 0; // seconds of the steady clock
};

} // namespace oe::viewer
