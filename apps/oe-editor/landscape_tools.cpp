#include "map_tools.hpp"
#include "ui_script.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/vfs/path.hpp"
#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::editor_app {
namespace {
using K = model::MapEntityKind;
using editor::kUnitsPerMetre;
using editor::Sculpt;
constexpr auto kClamp = ImGuiSliderFlags_AlwaysClamp;

void distance_slider(const char* label, float& value, float lo, float hi) {
    float metres = value / kUnitsPerMetre;
    if (ImGui::SliderFloat(label, &metres, lo, hi, "%.2f m", kClamp)) value = metres * kUnitsPerMetre;
}

void picker(const editor::AssetIndex* assets, bool height, std::string& value, char (&filter)[96]) {
    if (!ImGui::BeginCombo(height ? "PNG" : "Texture", value.empty() ? "Choose..." : value.c_str())) return;
    ImGui::InputTextWithHint("##filter", "Search mounted textures", filter, sizeof filter);
    if (assets) {
        const auto query = vfs::fold_case(filter);
        for (const auto& asset : assets->assets()) {
            if (asset.kind != model::AssetKind::Texture) continue;
            const auto key = vfs::fold_case(asset.path);
            if (key.find(query) == std::string::npos) continue;
            if (height ? !key.ends_with(".png") : !key.starts_with("textures/")) continue;
            const auto name = height ? editor::asset_vfs_path(asset) :
                asset.path.substr(key.starts_with("textures/detailpoly/") ? 20 : 9);
            if (ImGui::Selectable(asset.path.c_str(), name == value)) value = name;
        }
    }
    ImGui::EndCombo();
}

void prototype_picker(const editor::AssetIndex* assets, bool vehicles, std::string& value, char (&filter)[96]) {
    if (!ImGui::BeginCombo(vehicles ? "Traffic" : "Mast", value.empty() ? "None" : value.c_str())) return;
    ImGui::InputTextWithHint("##find", "Filter prototypes", filter, sizeof filter);
    if (ImGui::Selectable("None", value.empty())) value.clear();
    if (assets) {
        const auto query = vfs::fold_case(filter);
        for (const auto& asset : assets->assets()) {
            if (asset.kind != model::AssetKind::Prototype) continue;
            const auto path = vfs::fold_case(asset.path);
            if (!path.starts_with(vehicles ? "prototypes/vehicles/" : "prototypes/objects/") ||
                path.find(query) == std::string::npos) continue;
            if (ImGui::Selectable(asset.path.c_str(), value == asset.path)) value = asset.path;
        }
    }
    ImGui::EndCombo();
}

std::vector<Vec3> circle(Vec3 at, float radius, int count) {
    std::vector<Vec3> points;
    for (int i = 0; i < count; ++i) {
        const float a = 2 * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(count);
        points.push_back({at.x + radius * std::cos(a), at.y + radius * std::sin(a), at.z});
    }
    return points;
}
} // namespace

void MapTools::texture_picker(const editor::AssetIndex* assets) {
    picker(assets, false, texture_, texture_filter_);
    ImGui::SliderFloat("Repeat", &repeat_, 0.1f, 50, "%.1f", kClamp);
}

bool MapTools::terrain_panel(const editor::AssetIndex* assets) {
    if (!sculpting_) return false;
    const auto& f = edit_.document().map().terrain;
    ImGui::SeparatorText("Terrain");
    ImGui::TextDisabled("%u x %u samples   %.2f m spacing", f.width, f.height, f.spacing / kUnitsPerMetre);
    if (brush_at_) ImGui::Text("Elevation  %.2f m", brush_at_->z / kUnitsPerMetre);
    ImGui::BeginDisabled(stroke_.has_value());
    int mode = painting_ ? 6 : static_cast<int>(brush_.mode);
    if (ImGui::Combo("Brush", &mode, "Raise\0Lower\0Smooth\0Level\0Noise\0Terrace\0Paint texture\0")) {
        painting_ = mode == 6;
        if (!painting_) brush_.mode = static_cast<Sculpt>(mode);
        else brush_.radius = std::clamp(brush_.radius, 100.f, 750.f);
    }
    ui_mark("terrain.brush");
    distance_slider("Radius", brush_.radius, painting_ ? 2.f : 1.f, painting_ ? 15.f : 80.f);
    if (painting_) {
        if (stamps_.size() == 128) ImGui::TextWrapped("Stroke full. Release to start another.");
        texture_picker(assets);
        ImGui::TextWrapped("Drag to paint editable detail polygons. Pick a texture first.");
    } else {
        ImGui::SliderFloat("Hardness", &brush_.hardness, 0, 1, "%.2f", kClamp);
        ImGui::SliderFloat("Strength", &brush_.opacity, 0.01f, 1, "%.2f", kClamp);
        if (brush_.mode == Sculpt::Level) distance_slider("Target", brush_.level, -40.64f, 41.27f);
        else if (brush_.mode != Sculpt::Smooth) distance_slider("Step", brush_.amount, 0.01f, 10);
        if (brush_.mode == Sculpt::Noise) ImGui::InputScalar("Seed", ImGuiDataType_U32, &brush_.seed);
        if (ImGui::TreeNode("Elevation and slope mask")) {
            distance_slider("From", brush_.minimum, -40.64f, brush_.maximum / kUnitsPerMetre);
            distance_slider("To", brush_.maximum, brush_.minimum / kUnitsPerMetre, 41.27875f);
            ImGui::SliderFloat("Max slope", &brush_.max_slope, 0, 90, "%.1f deg", kClamp);
            if (ImGui::Button("Reset limits")) {
                brush_.minimum = -2032;
                brush_.maximum = 2063.9375f;
                brush_.max_slope = 90;
            }
            ImGui::TreePop();
        }
        ImGui::TextWrapped("Drag to sculpt. Shift smooths. Ctrl-click samples a level. [ and ] resize.");
    }
    if (ImGui::CollapsingHeader("Import heightmap")) {
        picker(assets, true, png_, png_filter_);
        ImGui::SliderFloat("Black", &low_, -40.64f, 41.27f, "%.2f m", kClamp);
        ImGui::SliderFloat("White", &high_, -40.64f, 41.27f, "%.2f m", kClamp);
        ImGui::Checkbox("Top row is north", &flip_);
        ImGui::BeginDisabled(png_.empty());
        if (ImGui::Button("Replace all elevations")) {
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
    if (ImGui::Button("Return to selection")) cancel();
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
            for (auto at : stamps_) add_surface(circle(at, brush_.radius, 12));
            edit_.history().end();
        } else {
            editor::apply_heights(edit_, std::move(changes), "Sculpt terrain");
        }
    } else {
        std::vector<std::uint32_t> indices;
        for (auto c : changes) indices.push_back(c.index);
        view_.refresh_ground(indices, true);
    }
    stamps_.clear();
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
        return;
    }
    const auto at = *brush_at_;
    if (painting_) {
        const auto start = previous_.value_or(at);
        const float distance = std::hypot(at.x - start.x, at.y - start.y);
        if (!previous_ || distance >= brush_.radius * 0.8f) {
            const int count = std::clamp(static_cast<int>(std::ceil(distance / (brush_.radius * 0.8f))), 1, 128);
            for (int i = 1; i <= count && stamps_.size() < 128; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(count);
                stamps_.push_back({std::lerp(start.x, at.x, t), std::lerp(start.y, at.y, t), at.z});
            }
            previous_ = at;
        }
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
    section_preview_ = ImGui::TreeNode("Crossings, signals and parking");
    if (!section_preview_) return false;
    float station = station_ * length / kUnitsPerMetre;
    if (ImGui::SliderFloat("Along road", &station, 0, length / kUnitsPerMetre, "%.2f m", kClamp) && length > 0)
        station_ = station * kUnitsPerMetre / length;
    ImGui::Checkbox("Left side", &left_side_);
    const auto section = editor::road_section(road, station_ * length);
    if (!section) {
        ImGui::TextDisabled("Choose a point on a non-empty segment.");
        ImGui::TreePop();
        return false;
    }
    const float side = left_side_ ? 1.f : -1.f;
    const float edge = side * section->half_width;
    const bool crossing = ImGui::Button("Add pedestrian crossing path");
    ImGui::SeparatorText("Traffic lights");
    ImGui::InputInt("Junction", &junction_);
    junction_ = std::clamp(junction_, 1, 999999);
    ImGui::SliderInt("Group", &group_, 1, 16, "%d", kClamp);
    prototype_picker(assets, false, mast_, mast_filter_);
    if (!mast_.empty()) ImGui::SliderInt("Green", &green_, 3, 120, "%d s", kClamp);
    ImGui::TextWrapped("Place at least two groups with the same junction number. A mast is optional.");
    const bool signal = ImGui::Button("Add stop line");
    ImGui::SeparatorText("Parking areas");
    ImGui::SliderInt("Bays", &spaces_, 1, 32, "%d", kClamp);
    ImGui::SliderFloat("Bay width", &bay_width_, 1.5f, 5, "%.1f m", kClamp);
    ImGui::SliderFloat("Bay depth", &bay_length_, 3, 15, "%.1f m", kClamp);
    const bool fits = (1 - station_) * length >= static_cast<float>(spaces_) * bay_width_ * kUnitsPerMetre;
    ImGui::BeginDisabled(!fits);
    const bool park = ImGui::Button("Add parking virtual objects");
    ImGui::EndDisabled();
    if (!fits) ImGui::TextDisabled("Move back or reduce the bay count.");
    ImGui::TreePop();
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
        const auto line = edit_.create_entity(K::VirtualObject, section->rectangle(20, 0, edge), true, "Stop line");
        edit_.edit_entities({line}, [&](auto& e) { e.name = name; }, "Name stop line");
        if (!mast_.empty()) {
            auto pos = section->point(0, edge + side * 35);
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
    ImGui::SeparatorText("Road design");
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
    if (steepest > 12) ImGui::TextDisabled("Steep road. Check the elevation profile.");
    std::vector<float> profile;
    for (auto v : p) profile.push_back(v.z / kUnitsPerMetre);
    ImGui::PlotLines("##profile", profile.data(), static_cast<int>(profile.size()), 0,
                     "Elevation (m) by vertex", FLT_MAX, FLT_MAX, {0, 60});
    if (area_.has_vertices() && area_.vertices().size() == 1) {
        const auto i = area_.vertices().front();
        if (i + 1 < p.size() && i < road.widths.size()) {
            float metres = 4 * road.widths[i] / kUnitsPerMetre;
            const bool apply = ImGui::SliderFloat("Outgoing width", &metres, 1, 50, "%.2f m", kClamp);
            if (ImGui::IsItemActivated()) nudge_gesture_ = edit_.new_gesture();
            if (apply) edit_.edit_entities({id}, [&](auto& e) { e.widths[i] = metres * kUnitsPerMetre / 4; },
                                           "Segment width", nudge_gesture_);
            if (ImGui::IsItemDeactivated()) edit_.history().seal();
        }
    }
    if (ImGui::TreeNodeEx("Alignment and junctions", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::SliderFloat("Spacing", &spacing_, 0.5f, 30, "%.1f m", kClamp);
        using Shape = editor::RoadShape;
        const auto shape = [&](const char* label, Shape action) {
            if (!ImGui::Button(label)) return;
            edit_.edit_entities({id}, [&](auto& e) {
                if (!editor::shape_road(e, action, spacing_ * kUnitsPerMetre, doc.map().terrain))
                    log_.add("Cannot reshape road. Check length and the 8192 point limit.");
            }, label);
            area_.clear_vertices();
        };
        shape("Round bends", Shape::Round);
        ui_mark("road.round");
        ImGui::SameLine();
        shape("Subdivide", Shape::Subdivide);
        shape("Straighten", Shape::Straighten);
        ImGui::SameLine();
        shape("Drape", Shape::Drape);
        shape("Constant grade", Shape::Grade);
        ImGui::SliderFloat("Snap range", &join_, 0.1f, 20, "%.1f m", kClamp);
        ImGui::SliderFloat("Height limit", &clearance_, 0, 5, "%.1f m", kClamp);
        if (ImGui::Button("Connect ends")) {
            if (!edit_.edit_entities({id}, [&](auto& e) {
                editor::connect_ends(e, doc, id, join_ * kUnitsPerMetre, clearance_ * kUnitsPerMetre);
            }, "Connect street ends")) log_.add("No closer street within snap and height limits");
        }
        ImGui::TreePop();
    }
    if (roadside_panel(id, assets, length)) return true;
    if (ImGui::TreeNode("Lanes and paths")) {
        ImGui::SliderInt("Lanes per side", &lanes_, 1, 4, "%d", kClamp);
        ImGui::SliderFloat("Lane width", &lane_width_, 2, 5, "%.2f m", kClamp);
        ImGui::Checkbox("Opposing directions", &reverse_lanes_);
        ImGui::Text("Full carriageway %.1f m", 2 * static_cast<float>(lanes_) * lane_width_);
        if (ImGui::Button("Set carriageway width")) {
            edit_.edit_entities({id}, [&](auto& e) {
                e.widths.assign(e.points.size(), 0.5f * static_cast<float>(lanes_) * lane_width_ * kUnitsPerMetre);
            }, "Set carriageway width");
        }
        prototype_picker(assets, true, traffic_, traffic_filter_);
        if (!traffic_.empty()) ImGui::SliderFloat("Interval", &interval_, 2, 120, "%.0f s", kClamp);
        const float offset = verge_ * kUnitsPerMetre;
        const auto add_paths = [&](bool sidewalks) {
            const auto source = *doc.map_entity(id);
            edit_.history().begin(sidewalks ? "Create sidewalk paths" : "Create lane paths");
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
        const bool lanes = ImGui::Button("Create lane paths");
        ImGui::SliderFloat("Verge", &verge_, 0, 8, "%.1f m", kClamp);
        const bool walks = ImGui::Button("Create sidewalk paths");
        ImGui::TextWrapped("Paths are independent copies. Choose traffic to add a spawn per lane.");
        ImGui::TreePop();
        if (lanes || walks) {
            add_paths(walks);
            return true;
        }
    }
    if (ImGui::TreeNode("Roadbed and paving")) {
        ImGui::SliderFloat("Shoulder", &shoulder_, 0, 10, "%.1f m", kClamp);
        ImGui::SliderFloat("Feather", &feather_, 0, 15, "%.1f m", kClamp);
        if (ImGui::Button("Grade terrain to street")) {
            editor::grade_road(edit_, road, shoulder_ * kUnitsPerMetre, feather_ * kUnitsPerMetre);
        }
        texture_picker(assets);
        ImGui::BeginDisabled(texture_.empty());
        const bool pave = ImGui::Button("Create paved surface");
        ImGui::EndDisabled();
        ImGui::TreePop();
        if (pave) {
            auto outline = editor::road_outline(road);
            if (outline.size() > 128 || editor::self_intersects(outline)) {
                log_.add("Paving needs a non-crossing outline with at most 64 road points");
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
    const auto line = [&](const std::vector<Vec3>& points, ImU32 color, bool close) {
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
        for (auto stamp : stamps_) line(circle(stamp, brush_.radius, 12), IM_COL32(110, 228, 166, 120), true);
        if (!brush_at_) return;
        line(circle(*brush_at_, brush_.radius, 64), IM_COL32(255, 213, 91, 255), true);
        if (!painting_) line(circle(*brush_at_, brush_.radius * brush_.hardness, 48),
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
            line(section->rectangle(20, 0, edge), IM_COL32(255, 104, 85, 255), true);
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
