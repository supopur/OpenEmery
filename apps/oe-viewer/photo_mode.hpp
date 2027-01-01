#pragma once
// Photo mode (docs/studio-plan.md): a free camera with a real lens over the running game, its panel,
// and what the picture shows in place of the game's weather, light and time. It changes nothing in
// the game: the viewer reads shot() and overrides() and draws them.

#include "oe/drivers/renderer.hpp"
#include "oe/render/shot.hpp"
#include "oe/render/ui.hpp"
#include "oe/ui/modern/kit.hpp"
#include "ui_assets.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace oe::assets {
class AssetLoader;
}

namespace oe::viewer {

using assets::AssetLoader;

// What photo mode asks the viewer about the scene. Positions on screen are drawable pixels.
struct PhotoScene {
    std::function<std::optional<float>(float x, float y)> distance; // along the view to what is there
    std::function<std::optional<std::uint32_t>(float x, float y)> unit_at;
    std::function<std::optional<Vec3>(std::uint32_t unit)> unit_position;
};

struct PhotoStart {
    render::Camera camera;
    float hour = 12, sun_azimuth = 0, sun_height = 45;
    float rain = 0, snow = 0, storm = 0, fog = 0, wind_x = 0, wind_y = 0;
    model::LookValues look;
    bool can_step = false; // time can go on a tick at a time
    std::string presets_folder; // UTF-8, ending in a separator: the player's own look presets
};

class PhotoMode {
  public:
    struct Answer {
        bool close = false;
        bool step = false; // one tick on
        bool take = false; // a picture of width x height
        std::uint32_t width = 0, height = 0;
    };

    void enter(drivers::Renderer& renderer, AssetLoader& loader, const PhotoStart& start);
    void leave(); // gives back what it holds of the renderer; safe when closed
    bool open() const { return open_; }

    // Once a frame, before the scene is drawn: moves the camera, runs the panel.
    Answer frame(const drivers::InputFrame& input, std::uint32_t width, std::uint32_t height, float dt,
                 const PhotoScene& scene);
    // The last frame's panel, guides and bars; empty while the panel is hidden.
    const render::UiDrawList& list() const { return kit_.list(); }
    bool typing() const { return kit_.typing(); }
    // Where the preview lies, whole pixels of the window: beside the panel, in the shape of the photo.
    const ui::modern::UiRect& picture() const { return picture_; }

    const render::Shot& shot() const { return shot_; }
    const render::SceneOverrides& overrides() const { return overrides_; }
    void told(std::string message); // shown for a few seconds, e.g. where a picture was saved

  private:
    // The implementation's.
    struct Rows; // lines of the panel
    struct Lamp {
        bool spot = false, on = true;
        Vec3 position, direction{0, 0, -1};
        std::array<float, 3> colour{1, 1, 1};
        float strength = 3, range = 800, cone = 35; // cone: half angle, degrees
    };
    enum class Page : std::uint8_t { Camera, Lens, World, Light, Colour, Frame };
    enum class Pick : std::uint8_t { None, Focus, Unit };
    void fly(const drivers::InputFrame& input, float height, float dt, bool keys, bool pointer_on_panel);
    void look_by(float right, float down); // radians, as seen on screen
    void compose();                        // shot_ and overrides_ from the state
    void draw_overlay();
    float aspect(float width, float height) const; // the photo's, in a window of this size
    void draw_panel(Answer& answer);
    void camera_page(Rows& rows);
    void lens_page(Rows& rows);
    void world_page(Rows& rows);
    void light_page(Rows& rows);
    void colour_page(Rows& rows);
    void frame_page(Rows& rows);
    void find_presets();
    void save_preset();
    void load_preset(const std::string& name);
    void switch_orthographic(bool on);

    drivers::Renderer* gpu_ = nullptr;
    PhotoStart start_;
    ui::modern::UiRect picture_;
    render::Camera camera_; // without the roll
    float roll_ = 0;        // degrees
    Page page_ = Page::Camera;
    Pick pick_ = Pick::None;
    std::optional<std::uint32_t> locked_; // the unit the focus follows
    std::vector<Lamp> lamps_;
    std::size_t lamp_ = 0; // the one picked
    model::LookValues look_;
    std::vector<std::string> presets_; // names without ".toml"
    std::string preset_name_;
    std::string message_;
    float message_left_ = 0;
    double time_ = 0;
    int aspect_ = 0, size_ = 0; // segments of the Frame page
    bool thirds_ = false, centre_ = false, horizon_ = false;
    bool hidden_ = false;
    bool left_on_panel_ = false, right_on_panel_ = false; // where the drag began
    bool left_was_ = false, right_was_ = false;
    bool open_ = false;
    ui::modern::Kit kit_;
    UiAssets assets_;
    render::Shot shot_;
    render::SceneOverrides overrides_;
};

} // namespace oe::viewer
