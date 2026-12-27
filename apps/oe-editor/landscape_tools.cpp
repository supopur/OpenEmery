#include "map_tools.hpp"
#include "ui_script.hpp"
#include "widgets.hpp"
#include "keymap.hpp"
#include "oe/codec/image/image.hpp"
#include "imgui.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <string_view>

namespace oe::editor_app {
namespace {
using K = model::MapEntityKind;
using editor::kUnitsPerMetre;
using editor::Sculpt;
constexpr auto kClamp = ImGuiSliderFlags_AlwaysClamp;
constexpr float kMinHeightMetres = editor::kMinUsualHeight / kUnitsPerMetre;
constexpr float kMaxHeightMetres = editor::kMaxUsualHeight / kUnitsPerMetre;
constexpr float kStopLineDepth = 20;   // along the street, world units
constexpr float kMastSetback = 35;     // of a signal mast beyond the kerb, world units
constexpr float kSteepGrade = 12;      // percent; steeper streets get a note
constexpr std::string_view kTextureFolder = "textures/", kDetailFolder = "textures/detailpoly/";

// Comparing paths without regard to ASCII case, without a copy: the pickers run every frame.
bool same_letter(char a, char b) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    return lower(a) == lower(b);
}
bool contains_ci(std::string_view text, std::string_view part) {
    return std::search(text.begin(), text.end(), part.begin(), part.end(), same_letter) != text.end() ||
           part.empty();
}
bool starts_with_ci(std::string_view text, std::string_view start) {
    return text.size() >= start.size() &&
           std::equal(start.begin(), start.end(), text.begin(), same_letter);
}
bool ends_with_ci(std::string_view text, std::string_view end) {
    return text.size() >= end.size() && starts_with_ci(text.substr(text.size() - end.size()), end);
}
// Whether `value` is editor::asset_vfs_path(asset).
bool names_asset(std::string_view value, const editor::Asset& asset) {
    constexpr std::string_view kBase = "base:";
    if (asset.mod) return value == asset.path;
    return value.starts_with(kBase) && value.substr(kBase.size()) == asset.path;
}

void distance_slider(const char* label, float& value, float lo, float hi, ImGuiSliderFlags flags = kClamp) {
    float metres = value / kUnitsPerMetre;
    if (ImGui::SliderFloat(prop(label), &metres, lo, hi, "%.2f m", flags)) value = metres * kUnitsPerMetre;
}
// Slides over the usual heights; mountains are typed (double-click).
void height_slider(const char* label, float& value) {
    distance_slider(label, value, kMinHeightMetres, kMaxHeightMetres, ImGuiSliderFlags_None);
    value = std::clamp(value, editor::kMinHeight, editor::kMaxHeight);
}

void picker(const editor::AssetIndex* assets, bool height, std::string& value, char (&filter)[96]) {
    if (!ImGui::BeginCombo(prop(height ? "PNG" : "Texture"), value.empty() ? "Choose..." : value.c_str())) return;
    ImGui::InputTextWithHint("##filter", "Search mounted textures", filter, sizeof filter);
    if (assets) {
        for (const auto& asset : assets->assets()) {
            if (asset.kind != model::AssetKind::Texture || !contains_ci(asset.path, filter)) continue;
            if (height ? !ends_with_ci(asset.path, ".png") : !starts_with_ci(asset.path, kTextureFolder)) {
                continue;
            }
            // A texture is named from its folder, a heightmap by its whole path.
            const std::size_t folder = height ? 0
                                       : starts_with_ci(asset.path, kDetailFolder) ? kDetailFolder.size()
                                                                                   : kTextureFolder.size();
            const auto name = std::string_view(asset.path).substr(folder);
            const bool chosen = height ? names_asset(value, asset) : name == value;
            if (ImGui::Selectable(asset.path.c_str(), chosen)) {
                value = height ? editor::asset_vfs_path(asset) : std::string(name);
            }
        }
    }
    ImGui::EndCombo();
}

void prototype_picker(const editor::AssetIndex* assets, bool vehicles, std::string& value, char (&filter)[96]) {
    if (!ImGui::BeginCombo(prop(vehicles ? "Traffic" : "Mast"), value.empty() ? "None" : value.c_str())) return;
    ImGui::InputTextWithHint("##find", "Filter prototypes", filter, sizeof filter);
    if (ImGui::Selectable("None", value.empty())) value.clear();
    if (assets) {
        for (const auto& asset : assets->assets()) {
            if (asset.kind != model::AssetKind::Prototype ||
                !starts_with_ci(asset.path, vehicles ? "prototypes/vehicles/" : "prototypes/objects/") ||
                !contains_ci(asset.path, filter)) continue;
            if (ImGui::Selectable(asset.path.c_str(), value == asset.path)) value = asset.path;
        }
    }
    ImGui::EndCombo();
}

template <std::size_t N> std::array<Vec3, N> circle(Vec3 at, float radius) {
    std::array<Vec3, N> points{};
    for (std::size_t i = 0; i < N; ++i) {
        const float a = 2 * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(N);
        points[i] = {at.x + radius * std::cos(a), at.y + radius * std::sin(a), at.z};
    }
    return points;
}
} // namespace

void MapTools::texture_picker(const editor::AssetIndex* assets) {
    picker(assets, false, texture_, texture_filter_);
    ImGui::SliderFloat(prop("Repeat"), &repeat_, 0.1f, 50, "%.1f", kClamp);
}

bool MapTools::terrain_panel(const editor::AssetIndex* assets) {
    if (!sculpting_) return false;
    const auto& f = edit_.document().map().terrain;
    ImGui::SeparatorText("Terrain");
    {
        char text[64];
        std::snprintf(text, sizeof text, "%u x %u, %.2f m apart", f.width, f.height, f.spacing / kUnitsPerMetre);
        prop_text("Samples", text);
        std::snprintf(text, sizeof text, "%.2f m", brush_at_ ? brush_at_->z / kUnitsPerMetre : 0.0f);
        prop_text("Elevation", brush_at_ ? text : "-");
    }
    ImGui::BeginDisabled(stroke_.has_value());
    int mode = painting_ ? 6 : static_cast<int>(brush_.mode);
    if (ImGui::Combo(prop("Brush"), &mode, "Raise\0Lower\0Smooth\0Level\0Noise\0Terrace\0Paint texture\0")) {
        painting_ = mode == 6;
        if (!painting_) brush_.mode = static_cast<Sculpt>(mode);
        else brush_.radius = std::clamp(brush_.radius, editor::kMinPaintRadius, editor::kMaxPaintRadius);
    }
    ui_mark("terrain.brush");
    distance_slider("Radius", brush_.radius,
                    (painting_ ? editor::kMinPaintRadius : editor::kMinSculptRadius) / kUnitsPerMetre,
                    (painting_ ? editor::kMaxPaintRadius : editor::kMaxSculptRadius) / kUnitsPerMetre);
    if (painting_) {
        texture_picker(assets);
        help("Pick a texture, then drag. A stroke becomes a detail polygon; "
             "leaving the ground starts another.");
        if (paint_.full()) ImGui::TextDisabled("Stroke full");
    } else {
        ImGui::SliderFloat(prop("Hardness"), &brush_.hardness, 0, 1, "%.2f", kClamp);
        ImGui::SliderFloat(prop("Strength"), &brush_.opacity, 0.01f, 1, "%.2f", kClamp);
        if (brush_.mode == Sculpt::Level) {
            height_slider("Target", brush_.level);
        } else if (brush_.mode != Sculpt::Smooth) {
            distance_slider("Step", brush_.amount, 0.01f, 10);
        }
        if (brush_.mode == Sculpt::Noise) ImGui::InputScalar(prop("Seed"), ImGuiDataType_U32, &brush_.seed);
        const bool mask = section("Limits", false);
        tip("Only ground within these elevations and slopes changes");
        if (mask) {
            height_slider("From", brush_.minimum);
            height_slider("To", brush_.maximum);
            ImGui::SliderFloat(prop("Max slope"), &brush_.max_slope, 0, 90, "%.1f deg", kClamp);
            if (wide_button("Reset limits")) {
                const editor::Brush fresh;
                brush_.minimum = fresh.minimum;
                brush_.maximum = fresh.maximum;
                brush_.max_slope = fresh.max_slope;
            }
        }
        help(platform_keys("Drag to sculpt. Shift smooths. Ctrl-click samples a level. [ and ] resize.").c_str());
    }
    if (section("Import heightmap", false)) {
        picker(assets, true, png_, png_filter_);
        ImGui::SliderFloat(prop("Black"), &low_, kMinHeightMetres, kMaxHeightMetres, "%.2f m");
        ImGui::SliderFloat(prop("White"), &high_, kMinHeightMetres, kMaxHeightMetres, "%.2f m");
        ImGui::Checkbox(prop("Top row is north"), &flip_);
        ImGui::BeginDisabled(png_.empty());
        if (wide_button("Replace heights")) {
            feedback_ = "Cannot read heightmap";
            if (auto bytes = view_.loader().read(png_)) {
                if (auto image = codec::image::read_gray_png(*bytes, 16)) {
                    auto changes = editor::heightmap_changes(f, *image, low_ * kUnitsPerMetre,
                                                           high_ * kUnitsPerMetre, flip_);
                    feedback_ = std::to_string(changes.size()) + " elevations changed";
                    editor::apply_heights(edit_, std::move(changes), "Import heightmap");
                    view_.sync();
                } else feedback_ = image.error().message;
            }
        }
        ImGui::EndDisabled();
        ImGui::TextWrapped("%s", feedback_.c_str());
    }
    if (wide_button("Done")) cancel();
    ImGui::EndDisabled();
    return true;
}

void MapTools::add_surface(std::vector<Vec3> outline) {
    const auto id = edit_.create_entity(K::DetailPolygon, std::move(outline), true, "Add surface");
    edit_.edit_entities({id}, [&](model::MapEntity& e) {
        e.extra.set("oe_follow_ground", std::int32_t{1});
        editor::find_field(e.kind, "texture")->set_text(e, texture_);
        editor::find_field(e.kind, "repeat")->set_number(e, repeat_);
    }, "Surface texture");
    view_.set_shown(editor::MapLayer::DetailPolygons, true);
}

void MapTools::finish_stroke(bool keep) {
    if (!stroke_) return;
    auto changes = stroke_->changes();
    stroke_.reset();
    previous_.reset();
    if (keep && stroke_revision_ == edit_.document().revision()) {
        if (painting_) {
            edit_.history().begin("Paint ground");
            for (const auto& piece : paint_.pieces()) {
                if (auto outline = editor::stroke_outline(piece, brush_.radius); !outline.empty()) {
                    add_surface(std::move(outline));
                }
            }
            edit_.history().end();
        } else {
            editor::apply_heights(edit_, std::move(changes), "Sculpt terrain");
        }
    } else {
        std::vector<std::uint32_t> indices;
        for (auto c : changes) indices.push_back(c.index);
        view_.refresh_ground(indices, true);
    }
    paint_.clear();
    view_.sync();
}

void MapTools::terrain_input(bool pressed, bool stop) {
    const auto& io = ImGui::GetIO();
    brush_at_ = hovered_ ? view_.terrain_at(mouse_, size_) : std::nullopt;
    if (stop || (stroke_ && stroke_revision_ != edit_.document().revision())) {
        finish_stroke(false);
        return;
    }
    if (pressed && !io.KeyAlt && brush_at_ && view_.loaded()) {
        owns_left_ = true;
        if (io.KeyCtrl) {
            painting_ = false;
            brush_.mode = Sculpt::Level;
            brush_.level = brush_at_->z;
            return;
        }
        if (painting_ && texture_.empty()) return;
        stroke_.emplace();
        stroke_revision_ = edit_.document().revision();
    }
    if (!stroke_) return;
    if (!io.MouseDown[0]) {
        finish_stroke(true);
        return;
    }
    if (!brush_at_) {
        previous_.reset();
        paint_.lift();
        return;
    }
    const auto at = *brush_at_;
    if (painting_) {
        paint_.add(at, brush_.radius);
        return;
    }
    if (previous_ && previous_->x == at.x && previous_->y == at.y) return;
    auto brush = brush_;
    if (io.KeyShift) brush.mode = Sculpt::Smooth;
    stroke_->sweep(edit_.document().map().terrain, previous_.value_or(at), at, brush);
    previous_ = at;
    std::vector<std::uint32_t> indices;
    for (auto c : stroke_->take_preview()) {
        view_.scene().terrain->heights[c.index] = c.after;
        indices.push_back(c.index);
    }
    view_.refresh_ground(indices, false);
}

bool MapTools::roadside_panel(editor::ElementId id, const editor::AssetIndex* assets, float length) {
    auto& doc = edit_.document();
    const auto& road = *doc.map_entity(id);
    section_preview_ = section("Roadside", false);
    if (!section_preview_) return false;
    float station = station_ * length / kUnitsPerMetre;
    if (ImGui::SliderFloat(prop("Along road"), &station, 0, length / kUnitsPerMetre, "%.2f m", kClamp) && length > 0)
        station_ = station * kUnitsPerMetre / length;
    ImGui::Checkbox(prop("Left side"), &left_side_);
    const auto section = editor::road_section(road, station_ * length);
    if (!section) {
        ImGui::TextDisabled("Choose a point on a non-empty segment.");
        return false;
    }
    const float side = left_side_ ? 1.f : -1.f;
    const float edge = side * section->half_width;
    const bool crossing = wide_button("Add crossing");
    ImGui::SeparatorText("Traffic lights");
    ImGui::InputInt(prop("Junction"), &junction_);
    junction_ = std::clamp(junction_, 1, 999999);
    ImGui::SliderInt(prop("Group"), &group_, 1, 16, "%d", kClamp);
    prototype_picker(assets, false, mast_, mast_filter_);
    if (!mast_.empty()) ImGui::SliderInt(prop("Green"), &green_, 3, 120, "%d s", kClamp);
    help("Place at least two groups with the same junction number. A mast is optional.");
    const bool signal = wide_button("Add stop line");
    ImGui::SeparatorText("Parking areas");
    ImGui::SliderInt(prop("Bays"), &spaces_, 1, 32, "%d", kClamp);
    ImGui::SliderFloat(prop("Bay width"), &bay_width_, 1.5f, 5, "%.1f m", kClamp);
    ImGui::SliderFloat(prop("Bay depth"), &bay_length_, 3, 15, "%.1f m", kClamp);
    const bool fits = (1 - station_) * length >= static_cast<float>(spaces_) * bay_width_ * kUnitsPerMetre;
    ImGui::BeginDisabled(!fits);
    const bool park = wide_button("Add bays");
    ImGui::EndDisabled();
    if (!fits) ImGui::TextDisabled("Move back or reduce the bay count.");
    if (!crossing && !signal && !park) return false;

    const auto source = road;
    edit_.history().begin(crossing ? "Pedestrian crossing" : signal ? "Traffic signal" : "Parking row");
    if (crossing) {
        const float span = section->half_width + verge_ * kUnitsPerMetre;
        edit_.create_entity(K::Path, {section->point(0, side * span), section->point(0, -side * span)},
                            true, "Crossing path");
        view_.set_shown(editor::MapLayer::Paths, true);
    } else if (signal) {
        const auto name = "traffic_" + std::to_string(junction_) + "_" + std::to_string(group_);
        const auto line = edit_.create_entity(K::VirtualObject, section->rectangle(kStopLineDepth, 0, edge),
                                              true, "Stop line");
        edit_.edit_entities({line}, [&](auto& e) { e.name = name; }, "Name stop line");
        if (!mast_.empty()) {
            auto pos = section->point(0, edge + side * kMastSetback);
            pos.z = view_.terrain_height(pos.x, pos.y).value_or(pos.z);
            const auto v = section->forward;
            auto mast = new_object(mast_, pos, std::atan2(v.y, v.x) + (left_side_ ? 0.f : std::numbers::pi_v<float>));
            mast.object.name = name + "_" + std::to_string(green_);
            edit_.place(std::move(mast), "Signal mast");
        }
    } else {
        for (int i = 0; i < spaces_; ++i) {
            const float distance = station_ * length + (static_cast<float>(i) + 0.5f) * bay_width_ * kUnitsPerMetre;
            const auto bay = editor::road_section(source, distance);
            if (!bay) continue;
            const float inner = side * bay->half_width;
            const auto area = edit_.create_entity(K::VirtualObject, bay->rectangle(bay_width_ * kUnitsPerMetre,
                inner, inner + side * bay_length_ * kUnitsPerMetre), true, "Parking bay");
            edit_.edit_entities({area}, [](auto& e) { e.name = "parking_" + std::to_string(e.id); }, "Name bay");
        }
    }
    if (!crossing) view_.set_shown(editor::MapLayer::VirtualObjects, true);
    doc.selection().set(id);
    edit_.history().end();
    return true;
}

bool MapTools::road_panel(editor::ElementId id, const editor::AssetIndex* assets) {
    auto& doc = edit_.document();
    const auto& road = *doc.map_entity(id);
    const auto& p = road.points;
    if (p.size() < 2 || doc.find(id)->locked) return false;
    if (!section("Road design")) return false;
    float length = 0, steepest = 0;
    int short_legs = 0;
    for (std::size_t i = 1; i < p.size(); ++i) {
        const float run = std::hypot(p[i].x - p[i - 1].x, p[i].y - p[i - 1].y);
        length += run;
        if (run < 1) ++short_legs;
        else steepest = std::max(steepest, 100 * std::abs(p[i].z - p[i - 1].z) / run);
    }
    ImGui::Text("%.1f m   |   Max grade %.1f%%", length / kUnitsPerMetre, steepest);
    if (short_legs) ImGui::TextColored({1, 0.6f, 0.2f, 1}, "%d near-zero segments", short_legs);
    if (steepest > kSteepGrade) ImGui::TextDisabled("Steep road. Check the elevation profile.");
    const auto height_at = [](void* points, int i) {
        const auto& vertices = *static_cast<const std::vector<Vec3>*>(points);
        return vertices[static_cast<std::size_t>(i)].z / kUnitsPerMetre;
    };
    ImGui::PlotLines("##profile", height_at, const_cast<std::vector<Vec3>*>(&p), static_cast<int>(p.size()),
                     0, "Elevation (m) by vertex", FLT_MAX, FLT_MAX, {0, 60});
    if (area_.has_vertices() && area_.vertices().size() == 1) {
        const auto i = area_.vertices().front();
        if (i + 1 < p.size() && i < road.widths.size()) {
            float metres = 4 * road.widths[i] / kUnitsPerMetre;
            const bool apply = ImGui::SliderFloat(prop("Outgoing width"), &metres, 1, 50, "%.2f m", kClamp);
            if (ImGui::IsItemActivated()) nudge_gesture_ = edit_.new_gesture();
            if (apply) edit_.edit_entities({id}, [&](auto& e) { e.widths[i] = metres * kUnitsPerMetre / 4; },
                                           "Segment width", nudge_gesture_);
            if (ImGui::IsItemDeactivated()) edit_.history().seal();
        }
    }
    if (section("Shape", true)) {
        ImGui::SliderFloat(prop("Spacing"), &spacing_, 0.5f, 30, "%.1f m", kClamp);
        using Shape = editor::RoadShape;
        const auto shape = [&](const char* label, Shape action) {
            edit_.edit_entities({id}, [&](auto& e) {
                if (!editor::shape_road(e, action, spacing_ * kUnitsPerMetre, doc.map().terrain))
                    log_.add("Cannot reshape road. Check length and the " +
                             std::to_string(editor::kMaxRoadPoints) + " point limit.");
            }, label);
            area_.clear_vertices();
        };
        switch (button_row({{"Round bends", "Turn corners into curves", "road.round"},
                            {"Subdivide", "More points along the road"},
                            {"Straighten", "One line from end to end"},
                            {"Drape", "Follow the ground"},
                            {"Even grade", "One slope from end to end"}})) {
        case 0: shape("Round bends", Shape::Round); break;
        case 1: shape("Subdivide", Shape::Subdivide); break;
        case 2: shape("Straighten", Shape::Straighten); break;
        case 3: shape("Drape", Shape::Drape); break;
        case 4: shape("Constant grade", Shape::Grade); break;
        default: break;
        }
        ImGui::SliderFloat(prop("Snap range"), &join_, 0.1f, 20, "%.1f m", kClamp);
        ImGui::SliderFloat(prop("Height limit"), &clearance_, 0, 5, "%.1f m", kClamp);
        if (wide_button("Connect ends")) {
            if (!edit_.edit_entities({id}, [&](auto& e) {
                editor::connect_ends(e, doc, id, join_ * kUnitsPerMetre, clearance_ * kUnitsPerMetre);
            }, "Connect street ends")) log_.add("No closer street within snap and height limits");
        }
    }
    if (roadside_panel(id, assets, length)) return true;
    if (section("Lanes and paths", false)) {
        ImGui::SliderInt(prop("Lanes per side"), &lanes_, 1, 4, "%d", kClamp);
        ImGui::SliderFloat(prop("Lane width"), &lane_width_, 2, 5, "%.2f m", kClamp);
        ImGui::Checkbox(prop("Opposing directions"), &reverse_lanes_);
        ImGui::Text("Full carriageway %.1f m", 2 * static_cast<float>(lanes_) * lane_width_);
        if (wide_button("Set width")) {
            edit_.edit_entities({id}, [&](auto& e) {
                e.widths.assign(e.points.size(), 0.5f * static_cast<float>(lanes_) * lane_width_ * kUnitsPerMetre);
            }, "Set carriageway width");
        }
        prototype_picker(assets, true, traffic_, traffic_filter_);
        if (!traffic_.empty()) ImGui::SliderFloat(prop("Interval"), &interval_, 2, 120, "%.0f s", kClamp);
        const float offset = verge_ * kUnitsPerMetre;
        const auto add_paths = [&](bool sidewalks) {
            const auto source = *doc.map_entity(id);
            edit_.history().begin(sidewalks ? "Sidewalks" : "Lane paths");
            for (int lane = 0; lane < (sidewalks ? 1 : lanes_); ++lane) {
                const float distance = (static_cast<float>(lane) + 0.5f) * lane_width_ * kUnitsPerMetre;
                for (float side : {-1.f, 1.f}) {
                    auto line = editor::parallel_line(source, sidewalks ? side : side * distance, sidewalks);
                    if (sidewalks) {
                        auto extra = editor::parallel_line(source, side * offset);
                        for (std::size_t i = 0; i < line.size(); ++i) {
                            line[i].x += extra[i].x - source.points[i].x;
                            line[i].y += extra[i].y - source.points[i].y;
                        }
                    }
                    if (side > 0 && reverse_lanes_) std::reverse(line.begin(), line.end());
                    const Vec3 start = line.front();
                    const auto path = edit_.create_entity(K::Path, std::move(line), sidewalks, "Add path");
                    if (!sidewalks && !traffic_.empty()) {
                        const auto name = doc.map_entity(path)->name;
                        const auto spawn = edit_.create_entity(K::SpawnPoint, {start}, false, "Add traffic");
                        const auto prototype = new_object(traffic_, start, 0).object.prototype;
                        edit_.edit_entities({spawn}, [&](auto& e) {
                            e.reference = name;
                            e.spawn.interval = interval_;
                            e.spawns = {{prototype, 1}};
                        }, "Link traffic");
                        view_.set_shown(editor::MapLayer::SpawnPoints, true);
                    }
                }
            }
            view_.set_shown(editor::MapLayer::Paths, true);
            doc.selection().set(id);
            edit_.history().end();
        };
        const bool lanes = wide_button("Create lane paths");
        ImGui::SliderFloat(prop("Verge"), &verge_, 0, 8, "%.1f m", kClamp);
        const bool walks = wide_button("Create sidewalk paths");
        help("Paths are independent copies. Choose traffic to add a spawn per lane.");
        if (lanes || walks) {
            add_paths(walks);
            return true;
        }
    }
    if (section("Ground", false)) {
        ImGui::SliderFloat(prop("Shoulder"), &shoulder_, 0, 10, "%.1f m", kClamp);
        ImGui::SliderFloat(prop("Feather"), &feather_, 0, 15, "%.1f m", kClamp);
        if (wide_button("Grade ground")) {
            editor::grade_road(edit_, road, shoulder_ * kUnitsPerMetre, feather_ * kUnitsPerMetre);
        }
        texture_picker(assets);
        ImGui::BeginDisabled(texture_.empty());
        const bool pave = wide_button("Pave");
        ImGui::EndDisabled();
        if (pave) {
            auto outline = editor::road_outline(road);
            if (outline.size() > editor::kMaxPaintCorners || editor::self_intersects(outline)) {
                log_.add("Paving needs a non-crossing outline with at most " +
                         std::to_string(editor::kMaxPaintCorners / 2) + " road points");
            } else {
                edit_.history().begin("Pave road");
                add_surface(std::move(outline));
                doc.selection().set(id);
                edit_.history().end();
            }
            return true;
        }
    }
    return false;
}

void MapTools::landscape_overlay(ImDrawList& draw, Vec2 from, const editor::PickView& view) {
    const auto line = [&](const auto& points, ImU32 color, bool close) {
        std::optional<Vec2> last;
        for (std::size_t i = 0; i < points.size() + (close && !points.empty() ? 1u : 0u); ++i) {
            auto v = points[i % points.size()];
            if (sculpting_) v.z = view_.terrain_height(v.x, v.y).value_or(v.z);
            const auto pixel = editor::project(view, v);
            if (pixel && last) draw.AddLine({from.x + last->x, from.y + last->y},
                                            {from.x + pixel->x, from.y + pixel->y}, color, 1.8f);
            last = pixel;
        }
    };
    if (sculpting_) {
        for (const auto& piece : paint_.pieces()) {
            for (const Vec3& stamp : piece) {
                line(circle<12>(stamp, brush_.radius), IM_COL32(110, 228, 166, 120), true);
            }
        }
        if (!brush_at_) return;
        line(circle<64>(*brush_at_, brush_.radius), IM_COL32(255, 213, 91, 255), true);
        if (!painting_) line(circle<48>(*brush_at_, brush_.radius * brush_.hardness),
                             IM_COL32(255, 255, 255, 190), true);
        return;
    }
    const auto& doc = edit_.document();
    const auto* road = doc.map_entity(doc.selection().primary());
    if (!road || road->kind != K::Street || !view_.shown(editor::MapLayer::Streets) ||
        doc.find(doc.selection().primary())->hidden) return;
    if (section_preview_) {
        float length = 0;
        for (std::size_t i = 1; i < road->points.size(); ++i) {
            const auto a = road->points[i - 1], b = road->points[i];
            length += std::hypot(a.x - b.x, a.y - b.y);
        }
        if (const auto section = editor::road_section(*road, station_ * length)) {
            const float edge = (left_side_ ? 1.f : -1.f) * section->half_width;
            line(section->rectangle(kStopLineDepth, 0, edge), IM_COL32(255, 104, 85, 255), true);
            for (int i = 0; i < spaces_; ++i) {
                const auto bay = editor::road_section(*road, station_ * length +
                    (static_cast<float>(i) + 0.5f) * bay_width_ * kUnitsPerMetre);
                if (!bay) break;
                const float side = left_side_ ? 1.f : -1.f;
                line(bay->rectangle(bay_width_ * kUnitsPerMetre, side * bay->half_width,
                     side * (bay->half_width + bay_length_ * kUnitsPerMetre)), IM_COL32(140, 180, 255, 180), true);
            }
        }
    }
    line(editor::road_outline(*road), IM_COL32(68, 224, 214, 230), true);
    for (int i = 0; i < lanes_; ++i) {
        const float distance = (static_cast<float>(i) + 0.5f) * lane_width_ * kUnitsPerMetre;
        for (float side : {-1.f, 1.f})
            line(editor::parallel_line(*road, distance * side), IM_COL32(255, 210, 80, 175), false);
    }
}
} // namespace oe::editor_app
