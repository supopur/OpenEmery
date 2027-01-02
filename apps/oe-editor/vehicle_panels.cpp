#include "light_tools.hpp"
#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/codec/legacy/asset_refs.hpp"
#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/editor/vehicle_edit.hpp"
#include "oe/render/math.hpp"
#include "oe/vfs/path.hpp"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <set>

namespace oe::editor_app {
namespace {

using editor::VehicleEdit;
using model::PropertyNode;
using render::operator*;
constexpr const char* kGroups[] = {"Children", "Doors", "Wheels", "Superstructures", "Walls", "Ceiling"};

std::string prototype_key(std::string path) {
    path.erase(0, path.find(':') + 1);
    return vfs::fold_case(editor::prototype_file_path(vfs::normalize(path)));
}

// The prototypes a prototype file attaches.
std::vector<std::string> child_references(const vfs::Vfs& files, const std::string& path) {
    const auto reader = [&](const std::string& p) -> std::optional<Bytes> {
        auto d = files.read(p);
        return d ? std::optional<Bytes>(std::move(*d)) : std::nullopt;
    };
    std::vector<std::string> out;
    const auto doc = codec::legacy::read_prototype_tree(reader, path);
    if (const auto* proto = doc ? doc->root.child("Prototype") : nullptr) {
        for (const auto& list : proto->children) {
            for (const auto& c : list.children) {
                if (c.name != "Child") {
                    continue;
                }
                if (std::string ref = c.get_string("Filename").value_or(""); !ref.empty()) {
                    out.push_back(std::move(ref));
                }
            }
        }
    }
    return out;
}

// Returns true if `candidate` is `self_key` or directly/indirectly attaches a child reaching `self_key`.
// `cache` keeps each file's references: the panels ask every frame.
bool would_create_cycle(const vfs::Vfs& files, const std::string& candidate, const std::string& self_key,
                        std::map<std::string, std::vector<std::string>>& cache) {
    const std::string start = prototype_key(candidate);
    if (start == self_key) {
        return true;
    }
    std::set<std::string> visited{start};
    std::vector<std::string> stack{candidate};
    while (!stack.empty() && visited.size() < 256) {
        const std::string cur = std::move(stack.back());
        stack.pop_back();
        const auto [it, fresh] = cache.try_emplace(prototype_key(cur));
        if (fresh) {
            it->second = child_references(files, cur);
        }
        for (const std::string& ref : it->second) {
            const std::string k = prototype_key(ref);
            if (k == self_key) {
                return true;
            }
            if (visited.insert(k).second) {
                stack.push_back(ref);
            }
        }
    }
    return false;
}

Vec3 position_of(const PropertyNode& child) {
    return {child.get_float("PosX").value_or(0), child.get_float("PosY").value_or(0),
            child.get_float("PosZ").value_or(0)};
}

void move_to(PropertyNode& node, Vec3 point) {
    node.set("PosX", point.x);
    node.set("PosY", point.y);
    node.set("PosZ", point.z);
}

void set_rotation(PropertyNode& node, const Mat3& rotation) {
    std::string text;
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = 0; j < 3; ++j) {
            if (!text.empty()) {
                text += ' ';
            }
            text += model::to_string(rotation.m[i][j]);
        }
    }
    node.set("Rotation", std::move(text));
}

void rotate_by(PropertyNode& node, std::size_t axis, float degrees) {
    const auto turn = editor::rotation_about(editor::object_axis(Mat3{}, static_cast<int>(axis)),
                                             degrees * std::numbers::pi_v<float> / 180);
    set_rotation(node, editor::multiply(turn, assets::child_rotation(node)));
}

void set_scale(PropertyNode& node, Vec3 scale) {
    node.set("ScaleX", scale.x);
    node.set("ScaleY", scale.y);
    node.set("ScaleZ", scale.z);
}

template <class Fn> void each_part(const PropertyNode& root, Fn fn) {
    for (const auto* group : kGroups) {
        if (const auto* list = root.child(group)) {
            for (std::size_t i = 0; i < list->children.size(); ++i) {
                if (list->children[i].name == "Child") {
                    fn(group, i, list->children[i]);
                }
            }
        }
    }
}

} // namespace

void LightTools::vehicle_mode(bool enabled) {
    if (modal() || drag_) {
        return;
    }
    history().seal();
    clear_selection();
    placing_ = Placing::None;
    owns_left_ = place_part_ = false;
    vehicle_ = enabled;
    if (!enabled && (!show_model_ || hide_children_ || burn_preview_ != 0 || !motion_preview_.empty() || !door_phase_.empty())) {
        motion_preview_.clear();
        door_phase_.clear();
        door_goal_.clear();
        show_model_ = true;
        hide_children_ = false;
        burn_preview_ = 0;
        shown_tree_.reset();
        preview_revision_ = ~std::uint64_t{0};
    }
    if (enabled && !assembled_) {
        if (const auto* root = document_->definition().tree.root.child("Prototype")) {
            if (const auto* def = root->child("defanim")) {
                auto& scene = view_.scene();
                const auto initial = vfs::fold_case(def->get_string("name").value_or("none"));
                const auto clips = scene.clip_names();
                const auto current = std::find(clips.begin(), clips.end(), scene.clip_label());
                const auto next = std::find_if(clips.begin(), clips.end(), [&](const auto& clip) {
                    return vfs::fold_case(clip) == initial;
                });
                if (next != clips.end())
                    scene.next_clip(static_cast<int>(next - current));
            }
        }
        preview_revision_ = ~std::uint64_t{0};
    }
}

void LightTools::restore_model() {
    if (assembled_) {
        view_.preview_model(*prototype_);
    }
}

bool LightTools::sync_vehicle_slots(int seat_count, std::uint32_t equip_flags) {
    if (!document_) {
        return false;
    }
    VehicleEdit edit(*document_);
    PropertyNode* root = edit.root();
    if (!root) {
        return false;
    }
    if (seat_count > 0) {
        root->set("NumPassengers", seat_count);
    }
    if (equip_flags != 0) {
        const auto cur = static_cast<std::uint32_t>(root->get_int("Flags").value_or(0));
        root->set("Flags", static_cast<std::int32_t>(cur | equip_flags));
    }
    return edit.commit(*document_, history(), "Sync vehicle slots from markers");
}

namespace {

// A door's name may be empty or repeated; its ID is not.
std::string door_key(const PropertyNode& child) {
    return vfs::fold_case(child.get_string("Name").value_or("")) + "#" + std::to_string(child.get_int("ID").value_or(0));
}

} // namespace

void LightTools::assemble(model::LightSetup merged_setup) {
    const auto& tree = document_->definition().tree;
    const bool changed = !shown_tree_ || *shown_tree_ != tree;
    if (changed) shown_tree_ = tree;
    const auto* root = tree.root.child("Prototype");
    if (!root) {
        return;
    }
    auto preview = std::make_shared<viewer::Prototype>(*prototype_);
    preview->parts.clear();
    preview->lights.clear();
    preview->casts_shadow = root->get_int("CastShadow").value_or(1) != 0;
    const auto* key = burn_preview_ == 1   ? "HalfBurnedModelName"
                      : burn_preview_ == 2 ? "FullBurnedModelName"
                                           : "ModelName";
    auto body = root->get_string(key).value_or("");
    if (body.empty()) {
        body = root->get_string("ModelName").value_or("");
    }
    if (root->get_int("isparticle").value_or(0)) {
        body.clear();
    }
    model::MeshChildNames mesh_names(*root);
    if (!body.empty()) {
        auto model = view_.loader().model(body, root->get_int("AlphaReflection").value_or(0) != 0);
        if (model) {
            assets::append_model_parts(preview->parts, {std::move(model), Mat4{}}, mesh_names);
        }
    }
    const auto* selected = selected_part();
    bool has_merged_setup = !merged_setup.empty() || !merged_setup.patterns.empty() || merged_setup.sync ||
                            !merged_setup.blue_switch.empty();
    std::size_t child_ord = 0;
    struct DoorPose {
        std::size_t part;
        float phase;
        bool opening;
    };
    std::vector<DoorPose> posed; // doors whose model itself moves: after the parts are placed
    for (const auto& group : root->children) {
        if (hide_children_)
            break;
        for (const auto& child : group.children) {
            const auto file = child.name == "Child" ? child.get_string("Filename").value_or("") : "";
            if (file.empty() ||
                would_create_cycle(view_.loader().vfs(), file, prototype_key(target_), child_refs_)) {
                continue;
            }
            const std::size_t ord = child_ord++;
            const auto attached = view_.loader().prototype(file);
            if (!attached) {
                continue;
            }
            const auto& placed = moving_part_ && &child == selected ? *moving_part_ : child;
            auto local = assets::child_transform(placed);
            for (const auto& track : assets::child_tracks(placed)) {
                if (const auto it = motion_preview_.find(track.channel); it != motion_preview_.end())
                    local = track.sample(it->second) * local;
            }
            float open = 0;
            bool opening = false;
            if (vfs::fold_case(group.name) == "doors") {
                const std::string name = door_key(placed);
                if (const auto it = door_phase_.find(name); it != door_phase_.end()) {
                    open = it->second;
                    opening = door_goal_[name] >= open;
                }
            }
            if (open > 0) {
                const auto tracks = assets::child_tracks(placed);
                if (!tracks.empty()) {
                    for (const auto& track : tracks) {
                        local = track.sample(open) * local;
                    }
                } else if (std::none_of(attached->parts.begin(), attached->parts.end(), [](const auto& part) {
                               return part.model && !part.model->mesh.morph_animations.empty();
                           })) {
                    std::vector<assets::PrototypePart> leaf = attached->parts;
                    const Mat4 at = assets::child_transform(placed);
                    for (auto& part : leaf) part.transform = at * part.transform;
                    const float limit = assets::door_hinge_limit(placed, leaf, prototype_->movable);
                    if (const auto swing = assets::hinge_track(placed, limit)) {
                        local = swing->sample(open) * local;
                    }
                }
            }
            const auto first_part = preview->parts.size();
            const auto first_link = merged_setup.surfaces.size();
            const std::string att = vfs::fold_case(placed.get_string("Name").value_or(""));
            const auto prefix = model::MeshChildNames::prefix(child, ord);
            for (auto part : attached->parts) {
                // A direct child of the loaded prototype is now one level deeper. Keep
                // its default visibility and any light link authored there in the preview.
                for (auto& mount : part.mounts)
                    mount.name = prefix + mount.name;
                if (part.child >= 0 && !part.attachment.empty())
                    part.mounts.push_back({prefix + part.attachment, {}, 0, part.child_instantiated});
                part.attachment = att;
                part.transform = local * part.transform;
                auto& node = part.mesh_child;
                if (node.id) {
                    node.origin = render::transform_point(local, node.origin);
                }
                if (open > 0) {
                    posed.push_back({preview->parts.size(), open, opening});
                }
                preview->parts.push_back(std::move(part));
            }
            for (auto set : attached->lights) {
                set.transform = local * set.transform;
                set.own = false;
                preview->lights.push_back(std::move(set));
            }
            if (attached->light_setup) {
                const bool inst = placed.get_int("Instantiate").value_or(1) != 0;
                model::merge_child_light_setup(merged_setup, *attached->light_setup, local,
                                               "c" + std::to_string(ord), att, inst);
                has_merged_setup = true;
            }
            assets::scope_mesh_children(std::span(preview->parts).subspan(first_part), mesh_names, prefix,
                                        std::span(merged_setup.surfaces).subspan(first_link));
        }
    }
    if (has_merged_setup) {
        preview->light_setup = std::make_shared<const model::LightSetup>(std::move(merged_setup));
    } else {
        preview->light_setup.reset();
    }
    refresh_overlays();
    if (changed) view_.preview_model(*preview, show_model_);
    for (const DoorPose& door : posed) {
        view_.pose_preview_door(*preview, door.part, door.phase, door.opening);
    }
    assembled_ = std::move(preview);
}

std::vector<std::string> LightTools::door_names() const {
    std::vector<std::string> names;
    const auto* root = document_->definition().tree.root.child("Prototype");
    if (const auto* doors = root ? root->child("Doors") : nullptr) {
        for (const auto& child : doors->children) {
            if (child.name == "Child") {
                names.push_back(door_key(child));
            }
        }
    }
    return names;
}

bool LightTools::doors_open() const {
    const auto names = door_names();
    return !names.empty() && std::all_of(names.begin(), names.end(), [&](const std::string& name) {
        const auto it = door_goal_.find(name);
        return it != door_goal_.end() && it->second >= 1;
    });
}

void LightTools::set_doors(bool open) {
    for (const std::string& name : door_names()) {
        door_phase_.try_emplace(name, 0.0f);
        door_goal_[name] = open ? 1.0f : 0.0f;
    }
}

void LightTools::move_doors(double dt) {
    constexpr double kSeconds = 0.35;
    bool moved = false;
    for (auto& [name, phase] : door_phase_) {
        const float goal = door_goal_[name];
        if (phase == goal) {
            continue;
        }
        const auto step = static_cast<float>(std::clamp(dt, 0.0, 0.1) / kSeconds);
        phase = goal > phase ? std::min(goal, phase + step) : std::max(goal, phase - step);
        moved = true;
    }
    if (moved) {
        redraw_model();
    }
}

void LightTools::list_parts() {
    auto index = workspace_ ? workspace_->index : nullptr; // null until the first listing
    if (parts_listed_ && index == parts_index_) {
        return;
    }
    parts_listed_ = true;
    parts_index_ = std::move(index);
    const auto self = prototype_key(target_);
    std::vector<std::string> paths;
    const auto add = [&](const std::string& path) {
        if (prototype_key(path) != self) {
            paths.push_back(path);
        }
    };
    if (parts_index_) {
        for (const auto& asset : parts_index_->assets()) {
            if (asset.kind == model::AssetKind::Prototype) {
                add(asset.path);
            }
        }
    } else {
        for (const auto& path : view_.loader().vfs().list()) {
            if (codec::legacy::asset_kind(path) == model::AssetKind::Prototype) {
                add(path);
            }
        }
    }
    std::sort(paths.begin(), paths.end());
    parts_.set(std::move(paths));
}

std::string LightTools::choose_prototype() {
    const bool appearing = ImGui::IsWindowAppearing();
    if (appearing) {
        child_refs_.clear(); // files may have changed since
        loop_part_.clear();
        part_search_.fill(0);
        ImGui::SetKeyboardFocusHere();
    }
    list_parts();
    ImGui::SetNextItemWidth(400);
    ImGui::InputTextWithHint("##find", "Search prototypes", part_search_.data(), part_search_.size());
    ui_mark("vehicle.search");
    const auto& matches = parts_.matches(part_search_.data());
    std::string chosen;
    if (ImGui::BeginChild("results", {460, 300})) {
        ImGuiListClipper rows;
        rows.Begin(static_cast<int>(matches.size()));
        while (rows.Step()) {
            for (int i = rows.DisplayStart; i < rows.DisplayEnd; ++i) {
                const std::string& file = parts_.items()[matches[static_cast<std::size_t>(i)]];
                const bool loops = file == loop_part_;
                ImGui::PushID(i);
                ImGui::BeginDisabled(loops);
                // Only the clicked one is read, with what it attaches: reading all freezes the editor.
                if (ImGui::Selectable((loops ? file + "  (Would loop)" : file).c_str())) {
                    if (would_create_cycle(view_.loader().vfs(), file, prototype_key(target_), child_refs_)) {
                        loop_part_ = file;
                    } else {
                        chosen = "mod:" + file;
                    }
                }
                ImGui::EndDisabled();
                if (i == 0) {
                    ui_mark("vehicle.result");
                }
                ImGui::PopID();
            }
        }
        if (matches.empty()) {
            ImGui::TextDisabled("No matching prototypes");
        }
    }
    ImGui::EndChild();
    if (!chosen.empty()) {
        ImGui::CloseCurrentPopup();
    }
    return chosen;
}

void LightTools::vehicle_outliner(const std::function<void()>& marker_group) {
    const auto* root = document_->definition().tree.root.child("Prototype");
    if (!root) {
        return;
    }
    if (!selected_part()) {
        part_group_.clear();
        place_part_ = false;
    }
    const auto kind = editor::prototype_kind(*root, target_);
    if (ImGui::Selectable(editor::prototype_label(kind), part_group_.empty() && !marker_selected_)) {
        marker_selected_ = false;
        part_group_.clear();
        place_part_ = false;
    }
    ui_mark("vehicle.root");
    marker_group();
    const auto& parts = (assembled_ ? assembled_ : prototype_)->parts;
    if (std::ranges::any_of(parts, &assets::PrototypePart::own_mesh_child)) {
        const bool open = ImGui::TreeNodeEx("Mesh children", ImGuiTreeNodeFlags_DefaultOpen);
        ui_mark("vehicle.meshes");
        if (open) {
            for (const auto& part : parts) {
                const auto& node = part.mesh_child;
                if (!part.own_mesh_child())
                    continue;
                ImGui::PushID(node.id);
                bool enabled = node.enabled;
                const bool changed = ImGui::Checkbox("##enabled", &enabled);
                ui_mark("vehicle.mesh." + node.name);
                ImGui::SetItemTooltip("Initially visible");
                ImGui::SameLine();
                const float width = ImGui::GetContentRegionAvail().x;
                ImGui::BeginGroup();
                const auto at = ImGui::GetCursorScreenPos();
                ImGui::PushClipRect(at, {at.x + width * 0.42f, at.y + ImGui::GetFrameHeight()}, true);
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(node.name.c_str());
                ImGui::PopClipRect();
                ImGui::SetItemTooltip("%s", node.name.c_str());
                ImGui::EndGroup();
                ImGui::SameLine(ImGui::GetCursorPosX() + width * 0.42f + ImGui::GetFrameHeightWithSpacing());
                ImGui::SetNextItemWidth(width * 0.30f);
                mesh_light_picker(node.name);
                ImGui::PopID();
                if (changed) {
                    VehicleEdit edit(*document_);
                    auto* list = edit.list("MeshChildren", true);
                    auto it = std::ranges::find_if(list->children, [&](const auto& entry) {
                        return entry.name == "MeshChild" &&
                               vfs::fold_case(entry.get_string("Name").value_or("")) ==
                                   vfs::fold_case(node.name);
                    });
                    auto& entry = it == list->children.end() ? VehicleEdit::append(*list, "MeshChild") : *it;
                    entry.set("Name", node.name);
                    entry.set("Instantiate", enabled ? 1 : 0);
                    edit.commit(*document_, history(), "Change mesh visibility");
                    ImGui::TreePop();
                    return;
                }
            }
            ImGui::TreePop();
        }
    }
    for (const auto* group : kGroups) {
        const std::string_view name = group;
        if (!root->child(group) && name != "Children" &&
            !(kind == editor::PrototypeKind::Vehicle &&
              (name == "Doors" || name == "Wheels" || name == "Superstructures")) &&
            !(kind == editor::PrototypeKind::OpenHouse &&
              (name == "Walls" || name == "Ceiling" || name == "Doors"))) {
            continue;
        }
        ImGui::PushID(group);
        if (prototype_group(group, (std::string("vehicle.add.") + group).c_str())) ImGui::OpenPopup("attach");
        std::string file;
        if (ImGui::BeginPopup("attach")) {
            file = choose_prototype();
            ImGui::EndPopup();
        }
        if (!file.empty()) {
            hide_children_ = false;
            VehicleEdit edit(*document_);
            if (const auto index = edit.add(group, file)) {
                part_index_ = *index;
                part_group_ = group;
                place_part_ = true;
                edit.commit(*document_, history(), "Attach prototype");
            }
            ImGui::PopID();
            return;
        }
        if (const auto* list = root->child(group)) {
            for (std::size_t i = 0; i < list->children.size(); ++i) {
                const auto& part = list->children[i];
                if (part.name != "Child") {
                    continue;
                }
                std::string label = part.get_string("Name").value_or("");
                const auto path = part.get_string("Filename").value_or("");
                if (label.empty()) {
                    label = path.substr(path.find_last_of("/\\:") + 1);
                }
                ImGui::PushID(static_cast<int>(i));
                if (prototype_row(label.c_str(), part_group_ == group && part_index_ == i)) {
                    marker_selected_ = false;
                    part_group_ = group;
                    part_index_ = i;
                    place_part_ = false;
                }
                ui_mark(std::string("vehicle.") + group + "." + std::to_string(i));
                ImGui::SetItemTooltip("%s", path.c_str());
                ImGui::PopID();
            }
        }
        ImGui::PopID();
    }
}

const PropertyNode* LightTools::selected_part() const {
    const auto* root = document_->definition().tree.root.child("Prototype");
    const auto* list = root && !part_group_.empty() ? root->child(part_group_) : nullptr;
    if (!list || part_index_ >= list->children.size()) {
        return nullptr;
    }
    const auto& part = list->children[part_index_];
    return part.name == "Child" ? &part : nullptr;
}

editor::Gizmo LightTools::part_gizmo(const editor::PickView& view, Vec3 point) const {
    editor::Gizmo gizmo{point, {}, editor::gizmo_size(view, point, transform_pixels())};
    if (vehicle_ && (part_local_ || part_tool_ == editor::Tool::Scale)) {
        if (const auto* part = moving_part_ ? &*moving_part_ : selected_part()) {
            gizmo.axes = transform_axes(assets::child_rotation(*part));
        }
    } else if (!vehicle_) {
        gizmo.axes = motion_axes();
    }
    return gizmo;
}

std::optional<Vec3> LightTools::part_pivot() const {
    const auto* node = moving_part_ ? &*moving_part_ : selected_part();
    return node ? std::optional(position_of(*node)) : std::nullopt;
}

void LightTools::preview_part(const editor::Motion& motion) {
    const auto* original = selected_part();
    if (!original) {
        return;
    }
    // Always transform the starting pose, never the previous frame's result.
    const editor::Placement start{
        position_of(*original), assets::child_rotation(*original), assets::child_scale(*original), {}};
    const auto next = editor::moved(start, motion, start.position, nullptr);
    auto part = *original;
    if (next.position != start.position) {
        move_to(part, next.position);
    }
    if (next.rotation != start.rotation) {
        set_rotation(part, next.rotation);
    }
    if (next.scale != start.scale) {
        set_scale(part, next.scale);
    }
    if (!moving_part_ || *moving_part_ != part) {
        moving_part_ = std::move(part);
        shown_tree_.reset();
        preview_revision_ = ~std::uint64_t{0};
    }
}

void LightTools::finish_part(bool keep) {
    if (!moving_part_) {
        return;
    }
    if (keep) {
        VehicleEdit edit(*document_);
        if (auto* part = edit.part(part_group_, part_index_)) {
            *part = std::move(*moving_part_);
            edit.commit(*document_, history(), "Transform attachment");
        }
    }
    moving_part_.reset();
    shown_tree_.reset();
    preview_revision_ = ~std::uint64_t{0};
}

bool LightTools::vehicle_action(Action action) {
    if (!can(action)) {
        return false;
    }
    VehicleEdit edit(*document_);
    auto* part = edit.part(part_group_, part_index_);
    if (action == Action::Duplicate && part) {
        if (const auto next = edit.add(part_group_, {}, part)) {
            part_index_ = *next;
            edit.commit(*document_, history(), "Duplicate attachment");
            place_part_ = true;
        }
    } else {
        if (action == Action::Delete && edit.remove(part_group_, part_index_)) {
            edit.commit(*document_, history(), "Remove attachment");
        }
        part_group_.clear();
        place_part_ = false;
    }
    return true;
}
void LightTools::vehicle_draw(ImDrawList& draw, Vec2 from, Vec2 size) {
    const auto* root = document_->definition().tree.root.child("Prototype");
    if (!root) {
        return;
    }
    const auto view = view_.view(size);
    draw.PushClipRect({from.x, from.y}, {from.x + size.x, from.y + size.y}, true);
    label_positions_.clear();
    draw_overlays(draw, from, view);
    if (!hide_children_ && (handles_ || show_parts_)) {
        each_part(*root, [&](const char* group, std::size_t i, const PropertyNode& node) {
            const bool selected = group == part_group_ && part_index_ == i;
            const auto& placed = selected && moving_part_ ? *moving_part_ : node;
            const auto point = position_of(placed);
            const auto color = selected ? IM_COL32(255, 210, 40, 255) : IM_COL32(100, 220, 255, 255);
            if (show_parts_) {
                auto name = node.get_string("Name").value_or("");
                if (name.empty()) {
                    const auto file = node.get_string("Filename").value_or("");
                    name = file.substr(file.find_last_of("/\\:") + 1);
                }
                overlay_label(draw, from, view, point, name.empty() ? group : name, color);
            } else if (const auto p = editor::project(view, point)) {
                const ImVec2 center{from.x + p->x, from.y + p->y};
                draw.AddCircleFilled(center, selected ? 7.0f : 5.0f, IM_COL32(0, 0, 0, 190));
                draw.AddCircleFilled(center, selected ? 5.0f : 3.0f, color);
            }
        });
    }
    if (handles_) {
        draw_handles(draw, from, view);
    }
    draw.PopClipRect();
}

void LightTools::vehicle_viewport(Vec2 from, Vec2 size) {
    const auto& io = ImGui::GetIO();
    owns_left_ = false;
    if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        place_part_ = false;
    }
    if (!ImGui::IsItemHovered() || !ImGui::IsMouseClicked(ImGuiMouseButton_Left) || io.KeyAlt) {
        return;
    }
    const Vec2 mouse{io.MousePos.x - from.x, io.MousePos.y - from.y};
    if (place_part_) {
        VehicleEdit edit(*document_);
        if (auto* part = edit.part(part_group_, part_index_)) {
            if (const auto hit = view_.model_hit(mouse, size)) {
                move_to(*part, *hit);
                edit.commit(*document_, history(), "Place attachment");
                place_part_ = false;
            }
        }
        owns_left_ = true;
        return;
    }
    const auto* root = document_->definition().tree.root.child("Prototype");
    if (!root || !handles_) {
        return;
    }
    const auto view = view_.view(size);
    float best = 100;
    if (!hide_children_)
        each_part(*root, [&](const char* group, std::size_t i, const PropertyNode& node) {
            if (const auto p = editor::project(view, position_of(node))) {
                const float dx = mouse.x - p->x, dy = mouse.y - p->y;
                if (dx * dx + dy * dy < best) {
                    best = dx * dx + dy * dy;
                    part_group_ = group;
                    part_index_ = i;
                    owns_left_ = true;
                }
            }
        });
}

void LightTools::vehicle_root() {
    VehicleEdit edit(*document_);
    auto* root = edit.root();
    if (!root) {
        ImGui::TextDisabled("Missing prototype");
        return;
    }
    const auto kind = editor::prototype_kind(*root, target_);
    ImGui::SeparatorText(editor::prototype_label(kind));
    std::string name = root->get_string("Name").value_or("");
    if (text_field("Name", name)) {
        root->set("Name", name);
    }
    if (kind == editor::PrototypeKind::Vehicle) {
        const auto count = [&](const char* label, const char* key) {
            int n = root->get_int(key).value_or(0);
            if (ImGui::InputInt(prop(label), &n)) {
                root->set(key, std::max(n, 0));
            }
        };
        count("Passengers", "NumPassengers");
        count("Transports", "NumTransports");
        ImGui::SetItemTooltip("0: catalogue");
    }
    bool collision = root->get_int("Collision").value_or(1) != 0;
    if (ImGui::Checkbox(prop("Collision"), &collision)) {
        root->set("Collision", collision ? 1 : 0);
    }
    prototype_fields(edit, kind);
    const bool show_commands = ImGui::CollapsingHeader("Commands");
    ui_mark("vehicle.commands");
    if (show_commands) {
        std::string group = "commands";
        for (const auto& candidate : root->children) {
            if (vfs::fold_case(candidate.name) == "commands") {
                group = candidate.name;
                break;
            }
        }
        if (auto added = choose_command(); !added.empty()) {
            auto& commands = *edit.list(group, true);
            const auto key = vfs::fold_case(added);
            if (std::none_of(commands.children.begin(), commands.children.end(), [&](const auto& command) {
                    return vfs::fold_case(command.get_string("name").value_or("")) == key;
                })) {
                VehicleEdit::append(commands, "command").set("name", std::move(added));
            }
        }
        if (auto* commands = edit.list(group)) {
            auto& entries = commands->children;
            for (std::size_t i = 0; i < entries.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                const auto command = entries[i].get_string("name").value_or("(unknown)");
                const auto folded = vfs::fold_case(command);
                const bool missing =
                    std::none_of(command_choices_.begin(), command_choices_.end(),
                                 [&](const auto& candidate) { return vfs::fold_case(candidate) == folded; });
                ImGui::BeginDisabled(i == 0);
                const bool up = icon_button("up", Icon::Up);
                ImGui::EndDisabled();
                tip("Move earlier");
                ImGui::SameLine();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(command.c_str());
                if (missing) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("?");
                    ImGui::SetItemTooltip("Unknown command");
                }
                const bool remove = remove_button("Remove command");
                ImGui::PopID();
                if (remove) {
                    VehicleEdit::erase(*commands, i);
                    break;
                }
                if (up && i > 0) {
                    std::swap(entries[i], entries[i - 1]);
                    break;
                }
            }
        }
    }
    if (*root != *document_->definition().tree.root.child("Prototype")) {
        edit.commit(*document_, history(), "Edit prototype", field_gesture());
    }
    property_fields();
}

void LightTools::vehicle_inspector() {
    if (part_group_.empty()) {
        vehicle_root();
        return;
    }
    VehicleEdit edit(*document_);
    auto* node = edit.part(part_group_, part_index_);
    if (!node) {
        property_fields();
        return;
    }
    ImGui::SeparatorText(part_group_.c_str());
    const auto pressed = button_row({{"Duplicate", nullptr, "vehicle.duplicate"},
                                     {place_part_ ? "Cancel" : "Place", nullptr, "vehicle.place"},
                                     {"Replace", nullptr, "vehicle.replace"},
                                     {"Remove", nullptr, "vehicle.remove", true, true}});
    if (pressed == 0 || pressed == 3) {
        vehicle_action(pressed == 0 ? Action::Duplicate : Action::Delete);
        return;
    }
    if (pressed == 1) {
        place_part_ = !place_part_;
    }
    if (pressed == 2) {
        ImGui::OpenPopup("replace");
    }
    const auto file_path = node->get_string("Filename").value_or("");
    prop_text("Prototype", file_path.substr(file_path.find_last_of("/\\:") + 1).c_str());
    tip(file_path.c_str());
    const auto& files = view_.loader().vfs();
    if (prototype_key(file_path) == prototype_key(target_)) {
        ImGui::TextDisabled("This part references its own prototype.");
    } else if (would_create_cycle(files, file_path, prototype_key(target_), child_refs_)) {
        ImGui::TextDisabled("This part creates an indirect child cycle.");
    } else if (!files.exists(file_path) && !files.exists(editor::prototype_file_path(file_path))) {
        ImGui::TextDisabled("Missing prototype. Choose a replacement.");
    }
    if (ImGui::BeginPopup("replace")) {
        if (auto file = choose_prototype(); !file.empty()) {
            node->set("Filename", std::move(file));
        }
        ImGui::EndPopup();
    }
    std::string name = node->get_string("Name").value_or("");
    if (text_field("Name", name)) {
        node->set("Name", name);
    }
    if (moving_part_) {
        *node = *moving_part_;
    }
    const auto point = position_of(*node);
    constexpr float units = model::kUnitsPerMetre;
    float xyz[]{point.x / units, point.y / units, point.z / units};
    if (ImGui::DragFloat3(prop("Position"), xyz, 0.001f, 0, 0, "%.3f")) {
        move_to(*node, {xyz[0] * units, xyz[1] * units, xyz[2] * units});
    }
    ui_mark("vehicle.xyz");
    const auto scale = assets::child_scale(*node);
    float factors[]{scale.x, scale.y, scale.z};
    if (ImGui::DragFloat3(prop("Scale"), factors, 0.01f, 0.01f, 100, "%.3f", ImGuiSliderFlags_AlwaysClamp)) {
        set_scale(*node, {factors[0], factors[1], factors[2]});
    }
    // Turns by steps about the part's own axes: the file holds a matrix, which has no angles to show.
    ImGui::DragFloat(prop("Turn by"), &turn_degrees_, 0.25f, 0.01f, 180, "%.4g deg");
    const int turn = button_row({{"-X", nullptr}, {"+X", nullptr, "vehicle.rotate.X"},
                                 {"-Y", nullptr}, {"+Y", nullptr, "vehicle.rotate.Y"},
                                 {"-Z", nullptr}, {"+Z", nullptr, "vehicle.rotate.Z"}});
    if (turn >= 0) {
        rotate_by(*node, static_cast<std::size_t>(turn / 2), turn % 2 == 0 ? -turn_degrees_ : turn_degrees_);
    }
    if (wide_button("Reset rotation")) {
        node->set("Rotation", std::string("1 0 0 0 1 0 0 0 1"));
    }
    const auto flag = [](PropertyNode& n, const char* key, const char* label, int initial) {
        bool on = n.get_int(key).value_or(initial) != 0;
        if (ImGui::Checkbox(prop(label), &on)) {
            n.set(key, on ? 1 : 0);
        }
    };
    if (part_group_ == "Doors") { // the preview only: nothing of it is saved
        const std::string door = door_key(*node);
        float open = door_phase_.contains(door) ? door_phase_[door] : 0.0f;
        if (ImGui::SliderFloat(prop("Preview open"), &open, 0.0f, 1.0f, "%.2f")) {
            door_phase_[door] = door_goal_[door] = open;
            redraw_model();
        }
        ui_mark("vehicle.door_open");
    }
    if (part_group_ == "Children") {
        flag(*node, "Instantiate", "On at start", 1);
    }
    for (auto& detail : node->children) {
        if (detail.name == "Door") {
            int role = detail.get_int("ActionType").value_or(0);
            if (ImGui::Combo(prop("Door use"), &role, "Unspecified\0Equipment\0Passenger\0Special / loading\0")) {
                detail.set("ActionType", role);
            }
            flag(detail, "Entrance", "Entrance", 0);
            ui_mark("vehicle.entrance");
            float axis[3]{detail.get_float("AxisX").value_or(0.0f), detail.get_float("AxisY").value_or(0.0f),
                          detail.get_float("AxisZ").value_or(0.0f)};
            int preset = (axis[0] == 0.0f && axis[1] == 0.0f && axis[2] == 1.0f)   ? 0
                         : (axis[0] == 0.0f && axis[1] == 1.0f && axis[2] == 0.0f) ? 1
                         : (axis[0] == 1.0f && axis[1] == 0.0f && axis[2] == 0.0f) ? 2
                                                                                   : 3;
            if (ImGui::Combo(prop("Hinge axis"), &preset,
                             "Z (side door)\0Y (trunk / hatch)\0X (side / hood)\0Custom\0")) {
                if (preset == 0) {
                    axis[0] = 0.0f;
                    axis[1] = 0.0f;
                    axis[2] = 1.0f;
                } else if (preset == 1) {
                    axis[0] = 0.0f;
                    axis[1] = 1.0f;
                    axis[2] = 0.0f;
                } else if (preset == 2) {
                    axis[0] = 1.0f;
                    axis[1] = 0.0f;
                    axis[2] = 0.0f;
                }
                detail.set("AxisX", axis[0]);
                detail.set("AxisY", axis[1]);
                detail.set("AxisZ", axis[2]);
            }
            if (preset == 3 && ImGui::DragFloat3(prop("Axis"), axis, 0.05f, -1.0f, 1.0f, "%.2f")) {
                detail.set("AxisX", axis[0]);
                detail.set("AxisY", axis[1]);
                detail.set("AxisZ", axis[2]);
            }
            float angle = detail.get_float("OpenAngle").value_or(0.0f);
            if (ImGui::DragFloat(prop("Open angle"), &angle, 1.0f, -180.0f, 180.0f, "%.1f deg")) {
                detail.set("OpenAngle", angle);
            }
        } else if (detail.name == "VehicleWheel") {
            flag(detail, "Steering", "Steering flag", 0);
        }
    }
    const auto* group = document_->definition().tree.root.child("Prototype")->child(part_group_);
    if (!moving_part_ && *node != group->children[part_index_]) {
        edit.commit(*document_, history(), "Edit attachment", field_gesture());
    }
}

} // namespace oe::editor_app
