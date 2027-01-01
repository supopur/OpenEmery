#pragma once
// The minimap of the new interface. The page (Hud/bar.html) draws the frame and the buttons; the map, its
// symbols and the camera are drawn here, into the opening the page leaves, so that hundreds of moving units
// cost no page elements. The panel takes the shape of the map.

#include "oe/ui/hud.hpp"
#include "oe/ui/page_rows.hpp"
#include "oe/ui/panel.hpp"

#include <array>
#include <span>
#include <string>

namespace oe::ui {

// The part of a map picture that shows something, and where that is in the world. Pictures with margins (the
// original's and its mods') are not stretched: one scale both ways, the shown part of the map in the middle.
// Others (our editor's) show just the playable rectangle. `y0` of `world` is its south, of `pixels` the top.
struct MapPicture {
    render::UiRect pixels, world;
    bool padded = false;
};
MapPicture map_picture(const HudData& data, const UiImage* picture);

// Shared by the new HUD and legacy radar dialogs without a working gangster style.
bool draw_suspect_icon(render::UiDrawList& list, UiResources& resources, float x, float y, float scale,
                       const render::UiRect& clip);

class HudMinimap {
  public:
    // CSS pixels, as minimap.css has them.
    static constexpr float kGap = 4, kRow = 30, kTab = 18, kMinMap = 232, kMaxMap = 324, kMaxHeight = 300;

    // Places the panel at the top right of the window. `picture`: of the map, or null. `scale`: screen pixels
    // per CSS pixel; `room`: the CSS pixels free above the bar.
    void place(const HudData& data, const UiImage* picture, float window_width, float scale, float room, bool shown,
               bool buttons);
    // Whether it has the pointer; then `out` may hold a place to look at or a camera to forget.
    bool update(const HudInput& input, const HudData& data, HudEvents& out);
    void rows(PageRows& rows, const HudData& data) const;
    // True if the action was its own. Names start with "map".
    bool act(const std::string& name, std::span<const model::UiField> arguments, const HudData& data, HudEvents& out);
    void draw(render::UiDrawList& list, const HudData& data, UiResources& resources) const;

    bool open() const { return open_; }
    void set_open(bool on) { open_ = on; }
    // On the screen; empty while there is none.
    const render::UiRect& panel() const { return panel_; }
    const render::UiRect& map() const { return map_; }

  private:
    render::UiRect marker(const HudData::Marker& m) const;

    render::UiRect panel_, map_, well_; // the map lies in the well
    render::UiRect uv_{0, 0, 1, 1}, world_{0, 0, 1, 1}; // of the picture and of the world, what the map shows
    float scale_ = 1, width_ = kMinMap, height_ = 0; // of the well, CSS pixels
    bool shown_ = false, open_ = true, buttons_ = true, dragging_ = false;
    std::array<bool, static_cast<std::size_t>(RadarLayer::Count)> layers_{true, true, true, true};
    std::string tip_;
    float tip_y_ = 0;
};

} // namespace oe::ui
