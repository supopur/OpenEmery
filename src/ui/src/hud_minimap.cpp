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
        return {8, kInk, rgb(0x14, 0x18, 0x1a), RadarLayer::People};
    default:
        return {12, rgb(0xf7, 0xc6, 0x00), rgb(0x14, 0x18, 0x1a), RadarLayer::Count}; // always shown
    }
}

float world_width(const HudData& d) { return std::max(d.world_x1 - d.world_x0, 1e-3f); }
float world_height(const HudData& d) { return std::max(d.world_y1 - d.world_y0, 1e-3f); }

} // namespace

void HudMinimap::place(const HudData& data, const UiImage* picture, float window_width, float scale, float room,
                       bool shown, bool buttons) {
    scale_ = std::max(scale, 1e-3f);
    shown_ = shown;
    buttons_ = buttons;
    // A square picture is stretched over the map, as the original's are; any other has the map's shape.
    float shape = world_width(data) / world_height(data);
    uv_ = {0, 0, 1, 1};
    if (picture && picture->width > 0 && picture->height > 0) {
        const float w = static_cast<float>(picture->width), h = static_cast<float>(picture->height);
        float x0 = 0, y0 = 0, x1 = w, y1 = h;
        if (picture->opaque_x1 > picture->opaque_x0 && picture->opaque_y1 > picture->opaque_y0) {
            x0 = static_cast<float>(picture->opaque_x0);
            y0 = static_cast<float>(picture->opaque_y0);
            x1 = static_cast<float>(picture->opaque_x1);
            y1 = static_cast<float>(picture->opaque_y1);
        }
        uv_ = {x0 / w, y0 / h, x1 / w, y1 / h};
        if (picture->width != picture->height) {
            shape = (x1 - x0) / (y1 - y0);
        }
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

UiRect HudMinimap::marker(const HudData& data, const HudData::Marker& m) const {
    const float fx = (m.x - data.world_x0) / world_width(data), fy = (data.world_y1 - m.y) / world_height(data);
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
            if (!data.markers[i].tooltip.empty() && marker(data, data.markers[i]).contains(x, y)) {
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
        out.minimap_jump = {data.world_x0 + fx * world_width(data), data.world_y1 - fy * world_height(data)};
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
        return std::pair{map_.x0 + (x - data.world_x0) / world_width(data) * map_.width(),
                         map_.y0 + (data.world_y1 - y) / world_height(data) * map_.height()};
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
        square(x, y, look.size, kRim);
        square(x, y, look.size - 2, look.color);
        if (look.core != 0) {
            square(x, y, (look.size - 2) * 0.5f, look.core);
        }
    }
    for (const HudData::Marker& m : data.markers) {
        const UiRect r = marker(data, m);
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
