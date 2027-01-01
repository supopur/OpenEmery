#include "oe/ui/hud_minimap.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace oe::ui {
namespace {

using render::UiRect;

constexpr std::uint32_t rgb(std::uint32_t r, std::uint32_t g, std::uint32_t b) {
    return r | g << 8 | b << 16 | 0xff000000u;
}
constexpr std::uint32_t kRim = 0xe0100c0cu, kInk = rgb(0xf3, 0xf1, 0xea);
constexpr std::uint32_t kColors[] = {rgb(0xd6, 0x3a, 0x2b), rgb(0x2f, 0x7f, 0xd8), rgb(0xf2, 0x8a, 0x1e),
                                     rgb(0x6a, 0x63, 0xd6)};

struct Look {
    float size; // CSS pixels, with the rim
    std::uint32_t color, core; // core 0: none
    RadarLayer layer;
};
Look look_of(RadarSymbol s) {
    const auto i = static_cast<std::size_t>(s);
    if (i < static_cast<std::size_t>(RadarSymbol::Fire)) { // vehicle and person of each service
        const bool person = i % 2 == 1;
        return {person ? 6.0f : 9.0f, kColors[i / 2], 0, person ? RadarLayer::People : RadarLayer::Vehicles};
    }
    switch (s) {
    case RadarSymbol::Fire:
        return {10, rgb(0xf7, 0xc6, 0x00), rgb(0xe0, 0x30, 0x10), RadarLayer::Fires};
    case RadarSymbol::Injured:
        return {9, kInk, rgb(0xd6, 0x3a, 0x2b), RadarLayer::Injured};
    case RadarSymbol::Gangster:
        return {8, rgb(0xe9, 0xf9, 0x15), rgb(0x14, 0x18, 0x1a), RadarLayer::People};
    default:
        return {12, rgb(0xf7, 0xc6, 0x00), rgb(0x14, 0x18, 0x1a), RadarLayer::Count}; // always shown
    }
}

UiRect at_least(UiRect r) {
    r.x1 = std::max(r.x1, r.x0 + 1e-3f);
    r.y1 = std::max(r.y1, r.y0 + 1e-3f);
    return r;
}
UiRect padded_world(const HudData& d) {
    return d.padded_x1 > d.padded_x0 && d.padded_y1 > d.padded_y0
               ? UiRect{d.padded_x0, d.padded_y0, d.padded_x1, d.padded_y1}
               : at_least({d.world_x0, d.world_y0, d.world_x1, d.world_y1});
}

} // namespace

bool draw_suspect_icon(render::UiDrawList& list, UiResources& resources, float x, float y, float scale,
                       const UiRect& clip) {
    static const std::string path = "base:UI/Game/radar/e3gui_radar_map_fleeing_nos3tc.tga";
    const auto* icon = resources.image(path);
    if (!icon || icon->width <= 0 || icon->height <= 0) return false;
    const float r = 4 * scale;
    list.quad({x - r, y - r, x + r, y + r}, {0, 0, 1, 1}, icon->texture, 0xffffffffu, clip);
    return true;
}

MapPicture map_picture(const HudData& data, const UiImage* picture) {
    MapPicture out{{0, 0, 1, 1}, at_least({data.world_x0, data.world_y0, data.world_x1, data.world_y1}), false};
    if (!picture || picture->width <= 0 || picture->height <= 0) {
        return out;
    }
    out.pixels = {0, 0, static_cast<float>(picture->width), static_cast<float>(picture->height)};
    if (picture->black_margins) {
        out.pixels = {0, 0, 210, 150};
        out.padded = true;
    } else if (picture->opaque_x1 > picture->opaque_x0 && picture->opaque_y1 > picture->opaque_y0) {
        out.pixels = {static_cast<float>(picture->opaque_x0), static_cast<float>(picture->opaque_y0),
                      static_cast<float>(picture->opaque_x1), static_cast<float>(picture->opaque_y1)};
        out.padded = picture->opaque_x1 - picture->opaque_x0 != picture->width ||
                     picture->opaque_y1 - picture->opaque_y0 != picture->height;
    }
    if (out.padded) {
        const UiRect shown = padded_world(data);
        const float scale = std::min(out.pixels.width() / shown.width(), out.pixels.height() / shown.height());
        // Some legacy pictures mark the terrain with solid alpha. Require agreement
        // with the aspect fit to within one DDS compression block on each side.
        const auto& inset = picture->map_inset;
        const float margin = (out.pixels.width() - shown.width() * scale) * 0.5f;
        if (!inset.empty() && std::abs(inset.x0 - margin) <= 4 &&
            std::abs(out.pixels.x1 - inset.x1 - margin) <= 4 &&
            std::abs(inset.height() - shown.height() * scale) <= 4) {
            const float units = shown.width() / inset.width();
            out.world = {shown.x0 - inset.x0 * units, shown.y0,
                         shown.x1 + (out.pixels.x1 - inset.x1) * units, shown.y1};
            return out;
        }
        const float x = (shown.x0 + shown.x1) * 0.5f, y = (shown.y0 + shown.y1) * 0.5f;
        const float w = out.pixels.width() / scale * 0.5f, h = out.pixels.height() / scale * 0.5f;
        out.world = {x - w, y - h, x + w, y + h};
    }
    return out;
}

void HudMinimap::place(const HudData& data, const UiImage* picture, float window_width, float scale, float room,
                       bool shown, bool buttons) {
    scale_ = std::max(scale, 1e-3f);
    shown_ = shown;
    buttons_ = buttons;
    const MapPicture whole = map_picture(data, picture);
    UiRect pixels = whole.pixels;
    world_ = whole.world;
    float shape = world_.width() / world_.height();
    uv_ = {0, 0, 1, 1};
    if (picture && picture->width > 0 && picture->height > 0) {
        if (whole.padded) { // without the margins
            const UiRect map = padded_world(data);
            const float sx = whole.pixels.width() / whole.world.width();
            const float sy = whole.pixels.height() / whole.world.height();
            pixels = {pixels.x0 + (map.x0 - world_.x0) * sx, pixels.y0 + (world_.y1 - map.y1) * sy,
                      pixels.x1 - (world_.x1 - map.x1) * sx, pixels.y1 - (map.y0 - world_.y0) * sy};
            world_ = map;
            shape = map.width() / map.height();
        } else if (picture->width != picture->height) {
            shape = pixels.width() / pixels.height();
        }
        const float w = static_cast<float>(picture->width), h = static_cast<float>(picture->height);
        uv_ = {pixels.x0 / w, pixels.y0 / h, pixels.x1 / w, pixels.y1 / h};
    }
    shape = std::clamp(shape, 0.2f, 6.0f);
    const float most = std::clamp(room - kRow - kTab - 3 * kGap, 80.0f, kMaxHeight);
    float w = std::min(kMaxMap, most * shape), h = w / shape;
    width_ = std::max(std::round(w), kMinMap); // the buttons need this much
    height_ = std::round(h);
    const float left = window_width - (width_ + 2 * kGap) * scale_;
    const float tall = height_ + 2 * kGap + (buttons_ ? kRow + kGap : 0);
    panel_ = shown_ && open_ ? UiRect{left, 0, window_width, tall * scale_} : UiRect{};
    if (panel_.empty()) {
        well_ = map_ = {};
        return;
    }
    well_ = {left + kGap * scale_, kGap * scale_, window_width - kGap * scale_, (kGap + height_) * scale_};
    const float inset = (width_ - w) * 0.5f * scale_;
    map_ = {well_.x0 + inset, well_.y0, well_.x1 - inset, well_.y1};
}

UiRect HudMinimap::marker(const HudData::Marker& m) const {
    const float fx = (m.x - world_.x0) / world_.width(), fy = (world_.y1 - m.y) / world_.height();
    if (map_.empty() || !(fx >= 0 && fx <= 1 && fy >= 0 && fy <= 1)) {
        return {};
    }
    const float half = (m.icon.empty() ? 5.0f : 9.0f) * scale_;
    const float x = map_.x0 + fx * map_.width(), y = map_.y0 + fy * map_.height();
    return {x - half, y - half, x + half, y + half};
}

bool HudMinimap::update(const HudInput& input, const HudData& data, HudEvents& out) {
    tip_.clear();
    if (panel_.empty() || !input.left_down) {
        dragging_ = false;
    }
    const float x = input.mouse_x, y = input.mouse_y;
    const bool over = panel_.contains(x, y);
    if (map_.contains(x, y)) {
        for (std::size_t i = data.markers.size(); i-- > 0;) { // the last one is on top
            if (!data.markers[i].tooltip.empty() && marker(data.markers[i]).contains(x, y)) {
                if (input.right_pressed && !data.radar_disabled) out.launch_area = data.markers[i].launch_area;
                tip_ = data.markers[i].tooltip;
                tip_y_ = y / scale_;
                break;
            }
        }
        dragging_ = dragging_ || (input.left_pressed && !data.radar_disabled);
    }
    if (dragging_ && !map_.empty()) {
        const float fx = std::clamp((x - map_.x0) / map_.width(), 0.0f, 1.0f);
        const float fy = std::clamp((y - map_.y0) / map_.height(), 0.0f, 1.0f);
        out.minimap_jump = {world_.x0 + fx * world_.width(), world_.y1 - fy * world_.height()};
    }
    // A right click on a camera's button forgets it: pages know no right click.
    if (over && buttons_ && input.right_pressed && y > well_.y1 && !data.radar_disabled) {
        const float cell = (width_ * scale_ + kGap * scale_) / 7;
        const int i = static_cast<int>((x - well_.x0) / cell);
        if (x >= well_.x0 && i < 3) {
            out.camera_delete = i + 1;
        }
    }
    return over || dragging_;
}

void HudMinimap::rows(PageRows& rows, const HudData& data) const {
    rows.add("", 30)
        .flag("map", shown_)
        .flag("map_open", open_)
        .flag("map_buttons", buttons_)
        .number("map_width", static_cast<std::int32_t>(width_))
        .number("map_height", static_cast<std::int32_t>(height_))
        .text("map_tip", tip_)
        .number("map_tip_y", static_cast<std::int32_t>(tip_y_));
    for (std::size_t i = 0; i < data.camera_slots.size(); ++i) {
        rows.add("map_cameras", static_cast<std::int32_t>(i + 1)).flag("saved", data.camera_slots[i]);
    }
    constexpr const char* kNames[] = {"Fires", "Injured", "People", "Vehicles"};
    constexpr const char* kIcons[] = {"fire.png", "hurt.png", "people.png", "truck.png"};
    for (std::size_t i = 0; i < layers_.size(); ++i) {
        rows.add("map_layers", static_cast<std::int32_t>(i))
            .text("name", kNames[i])
            .text("icon", kIcons[i])
            .flag("on", layers_[i]);
    }
}

bool HudMinimap::act(const std::string& name, std::span<const model::UiField> arguments, const HudData& data,
                     HudEvents& out) {
    if (!name.starts_with("map")) {
        return false;
    }
    if (name == "map_fold") {
        open_ = !open_;
        return true;
    }
    if (arguments.empty() || data.radar_disabled) {
        return true;
    }
    const model::UiField& a = arguments.front();
    const int i = a.type == model::UiValueType::Float ? static_cast<int>(a.number) : a.integer;
    if (name == "map_layer" && i >= 0 && static_cast<std::size_t>(i) < layers_.size()) {
        layers_[static_cast<std::size_t>(i)] = !layers_[static_cast<std::size_t>(i)];
    } else if (name == "map_camera" && i >= 1 && static_cast<std::size_t>(i) <= data.camera_slots.size()) {
        // An empty one keeps the camera, a kept one goes back to it.
        (data.camera_slots[static_cast<std::size_t>(i - 1)] ? out.camera_restore : out.camera_save) = i;
    }
    return true;
}

void HudMinimap::draw(render::UiDrawList& list, const HudData& data, UiResources& resources) const {
    if (panel_.empty()) {
        return;
    }
    list.quad(well_, {0, 0, 1, 1}, 0, rgb(0x14, 0x18, 0x1a), well_);
    if (const UiImage* picture = data.minimap_image.empty() ? nullptr : resources.image(data.minimap_image)) {
        list.quad(map_, uv_, picture->texture, 0xffffffffu, map_);
    }
    const auto at = [&](float x, float y) {
        return std::pair{map_.x0 + (x - world_.x0) / world_.width() * map_.width(),
                         map_.y0 + (world_.y1 - y) / world_.height() * map_.height()};
    };
    const auto square = [&](float x, float y, float size, std::uint32_t color) {
        const float half = size * 0.5f * scale_;
        list.quad({x - half, y - half, x + half, y + half}, {0, 0, 1, 1}, 0, color, map_);
    };
    // Where the camera looks: two lines that open to the front.
    const auto [cx, cy] = at(data.camera_x, data.camera_y);
    for (const float side : {-0.5f, 0.5f}) {
        const float a = data.camera_yaw + side, length = 34 * scale_;
        list.line(cx, cy, cx + std::sin(a) * length, cy - std::cos(a) * length, 2 * scale_, kInk, map_);
    }
    for (const HudData::Symbol& s : data.symbols) {
        const Look look = look_of(s.kind);
        if (look.layer != RadarLayer::Count && !layers_[static_cast<std::size_t>(look.layer)]) {
            continue;
        }
        const auto [x, y] = at(s.x, s.y);
        if (s.kind == RadarSymbol::Gangster && draw_suspect_icon(list, resources, x, y, scale_, map_)) continue;
        square(x, y, look.size, kRim);
        square(x, y, look.size - 2, look.color);
        if (look.core != 0) {
            square(x, y, (look.size - 2) * 0.5f, look.core);
        }
    }
    for (const HudData::Marker& m : data.markers) {
        const UiRect r = marker(m);
        if (r.empty()) {
            continue;
        }
        if (const UiImage* picture = m.icon.empty() ? nullptr : resources.image(m.icon)) {
            list.quad(r, {0, 0, 1, 1}, picture->texture, m.color != 0 ? m.color : 0xffffffffu, map_);
            continue;
        }
        const float x = (r.x0 + r.x1) * 0.5f, y = (r.y0 + r.y1) * 0.5f;
        square(x, y, 10, kRim);
        square(x, y, 8, m.color != 0 ? m.color : kInk);
    }
}

} // namespace oe::ui
