#include "light_tools.hpp"

#include "ui_script.hpp"

#include "oe/codec/native/lights.hpp"
#include "oe/render/beacons.hpp"
#include "oe/render/math.hpp"
#include "oe/vfs/path.hpp"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::editor_app {
namespace {

using render::operator+;
using render::operator-;
using render::operator*;

constexpr float kDegrees = std::numbers::pi_v<float> / 180;

ImU32 color_of(const std::optional<model::Color8>& c, int alpha = 255) {
    const model::Color8 v = c.value_or(model::Color8{40, 90, 255, 255});
    return IM_COL32(v.r, v.g, v.b, alpha);
}

bool inside(const std::filesystem::path& file, const std::filesystem::path& folder) {
    std::error_code error;
    const auto a = std::filesystem::weakly_canonical(file, error);
    const auto b = std::filesystem::weakly_canonical(folder, error);
    const auto relative = a.lexically_relative(b);
    return !relative.empty() && *relative.begin() != "..";
}

} // namespace

Result<std::unique_ptr<LightTools>> LightTools::open(MapView& view, const Setup& setup, Log& log) {
    const auto prototype = view.prototype(setup.prototype);
    if (!prototype || prototype->status != assets::Prototype::Status::Ok) {
        return make_error("the prototype has no model to put lights on");
    }
    std::unique_ptr<LightTools> t(new LightTools(view, log));
    t->prototype_ = prototype;
    for (const auto& set : prototype->lights) {
        for (model::Light lamp : set.lights) {
            lamp.position = render::transform_point(set.transform, lamp.position);
            for (model::LitPolygon& polygon : lamp.polygons) {
                for (Vec3& v : polygon.points) {
                    v = render::transform_point(set.transform, v);
                }
            }
            if (lamp.glow) {
                for (Vec3& v : lamp.glow->corners) {
                    v = render::transform_point(set.transform, v);
                }
            }
            t->lamps_.push_back(std::move(lamp));
        }
    }

    const std::string sidecar = editor::light_sidecar_path(setup.prototype);
    t->name_ = sidecar.substr(sidecar.find_last_of("/\\:") + 1);
    const editor::Project* project = setup.project;
    if (!project) {
        t->reason_ = "Open a mod to save lights: nothing is written into the game's folder.";
    } else if (project->read_only() && !project->legacy()) {
        t->reason_ = project->note();
    } else if (const std::string refusal = project->legacy()
                                               ? editor::legacy_write_refusal(project->folder(), setup.base,
                                                                              setup.writable_legacy_mods)
                                               : std::string();
               !refusal.empty()) {
        t->reason_ = refusal;
    } else {
        t->path_ = editor::file_in_folder(project->folder(), sidecar);
        t->legacy_mod_ = project->legacy();
        if (t->path_.empty() || (!setup.base.empty() && inside(t->path_, setup.base))) {
            t->path_.clear();
            t->reason_ = "Nothing is written into the game's folder.";
        }
    }

    auto document = std::make_unique<editor::LightDocument>();
    std::error_code error;
    const bool in_folder = !t->path_.empty() && std::filesystem::exists(t->path_, error);
    // A sidecar of the game's side (a mod below this one) is where the edits start.
    if (!in_folder && view.loader().vfs().exists(sidecar)) {
        if (const auto data = view.loader().read(sidecar)) {
            if (const auto r = document->read(*data); !r) {
                log.add(sidecar + ": " + r.error().message);
            }
        }
    }

    editor::OpenDocument::Options options;
    if (!t->path_.empty()) {
        if (!project->state_folder().empty()) {
            options.state_folder = project->state_folder();
        } else if (!setup.cache_root.empty()) {
            options.state_folder = setup.cache_root / "lights";
        }
        options.state_name = t->path_.lexically_relative(project->folder());
        if (options.state_folder.empty()) {
            t->path_.clear();
            t->reason_ = "There is no cache folder to keep recovery data in.";
        }
    }
    if (!t->path_.empty()) {
        auto opened = editor::OpenDocument::open(std::move(document), t->path_, options);
        if (!opened) {
            return opened.error();
        }
        t->file_ = std::move(*opened);
        t->document_ = static_cast<editor::LightDocument*>(&t->file_->document());
    } else {
        t->loose_ = std::move(document);
        t->loose_history_ =
            std::make_unique<editor::CommandStack>(*t->loose_, editor::CommandStack::Options{});
        t->document_ = t->loose_.get();
    }
    t->edit_ = std::make_unique<editor::LightEdit>(*t->document_, t->history());
    for (const std::string& warning : t->document_->warnings()) {
        log.add(t->name_ + ": " + warning + " (saving leaves it out)");
    }
    for (const model::LightGroupDef& g : t->setup().groups) {
        t->groups_on_.push_back(g.name);
    }
    return t;
}

bool LightTools::adds_to_legacy_mod() const {
    std::error_code error;
    return legacy_mod_ && !path_.empty() && !std::filesystem::exists(path_, error);
}

Result<void> LightTools::save() {
    if (!file_) {
        return make_error(reason_);
    }
    std::error_code error;
    std::filesystem::create_directories(path_.parent_path(), error);
    if (error) {
        return make_error("cannot create the folder: " + error.message());
    }
    return file_->save();
}

std::optional<std::size_t> LightTools::light_index(const std::string& id) const {
    for (std::size_t i = 0; i < setup().lights.size(); ++i) {
        if (setup().lights[i].id == id) {
            return i;
        }
    }
    return std::nullopt;
}

std::optional<std::size_t> LightTools::beacon_index(const std::string& id) const {
    for (std::size_t i = 0; i < setup().beacons.size(); ++i) {
        if (setup().beacons[i].id == id) {
            return i;
        }
    }
    return std::nullopt;
}

std::optional<std::size_t> LightTools::pattern_index(const std::string& id) const {
    for (std::size_t i = 0; i < setup().patterns.size(); ++i) {
        if (setup().patterns[i].id == id) {
            return i;
        }
    }
    return std::nullopt;
}

std::optional<std::size_t> LightTools::group_index(const std::string& name) const {
    for (std::size_t i = 0; i < setup().groups.size(); ++i) {
        if (setup().groups[i].name == name) {
            return i;
        }
    }
    return std::nullopt;
}

bool LightTools::taken(std::uint32_t lamp) const {
    return std::any_of(setup().lights.begin(), setup().lights.end(), [&](const model::SetupLight& l) {
        return std::find(l.legacy.begin(), l.legacy.end(), lamp) != l.legacy.end();
    });
}

std::optional<Vec3> LightTools::light_position(const model::SetupLight& light) const {
    if (light.position) {
        return light.position;
    }
    for (std::size_t i = 0; i < lamps_.size(); ++i) {
        if (std::find(light.legacy.begin(), light.legacy.end(), lamps_[i].id) != light.legacy.end()) {
            return editor::lamp_place(setup(), lamps_, i);
        }
    }
    return std::nullopt;
}

std::optional<std::size_t> LightTools::shown_light() const {
    return picked_.kind == Kind::Light || picked_.kind == Kind::Polygon || picked_.kind == Kind::Quad
               ? light_index(picked_.name)
               : std::nullopt;
}

namespace {

template <class Points> Vec3 middle(const Points& points) {
    Vec3 sum{};
    for (const Vec3& v : points) {
        sum = sum + v;
    }
    return points.size() == 0 ? sum : sum * (1.0f / static_cast<float>(points.size()));
}

// The point `point` of a shape, or all of it by its middle, to `position`.
template <class Points> void move_points(Points& points, int point, Vec3 position) {
    if (point >= 0 && static_cast<std::size_t>(point) < points.size()) {
        points[static_cast<std::size_t>(point)] = position;
        return;
    }
    const Vec3 by = position - middle(points);
    for (Vec3& v : points) {
        v = v + by;
    }
}

} // namespace

std::optional<Vec3> LightTools::pivot() const {
    const auto of_shape = [&](const auto& points) -> Vec3 {
        return picked_.point >= 0 && static_cast<std::size_t>(picked_.point) < points.size()
                   ? points[static_cast<std::size_t>(picked_.point)]
                   : middle(points);
    };
    if (picked_.kind == Kind::Light) {
        if (const auto i = light_index(picked_.name)) {
            return light_position(setup().lights[*i]);
        }
    } else if (picked_.kind == Kind::Beacon) {
        if (const auto i = beacon_index(picked_.name)) {
            return setup().beacons[*i].position;
        }
    } else if (picked_.kind == Kind::Lamp && picked_.at < lamps_.size()) {
        return editor::lamp_place(setup(), lamps_, picked_.at);
    } else if (const auto i = shown_light(); i && picked_.kind == Kind::Polygon) {
        if (picked_.at < setup().lights[*i].polygons.size()) {
            return of_shape(setup().lights[*i].polygons[picked_.at].points);
        }
    } else if (i && picked_.kind == Kind::Quad && setup().lights[*i].glow) {
        return of_shape(setup().lights[*i].glow->corners);
    }
    return std::nullopt;
}

void LightTools::set_position(Vec3 position, std::uint64_t gesture) {
    const auto round = [](float v) { return std::round(v * 10) / 10; };
    position = {round(position.x), round(position.y), round(position.z)};
    if (picked_.kind == Kind::Beacon) {
        if (const auto i = beacon_index(picked_.name)) {
            model::Beacon beacon = setup().beacons[*i];
            beacon.position = position;
            edit_->set_beacon(*i, std::move(beacon), gesture);
        }
    } else if (picked_.kind == Kind::Lamp && picked_.at < lamps_.size()) {
        const std::uint32_t id = lamps_[picked_.at].id;
        const auto index = editor::lamp_count(lamps_, id) > 1
                               ? std::optional(editor::lamp_instance(lamps_, picked_.at))
                               : std::nullopt;
        edit_->set_move(id, index, position, gesture);
    } else if (const auto i = shown_light()) {
        model::SetupLight light = setup().lights[*i];
        if (picked_.kind == Kind::Light) {
            light.position = position;
        } else if (picked_.kind == Kind::Polygon && picked_.at < light.polygons.size()) {
            move_points(light.polygons[picked_.at].points, picked_.point, position);
        } else if (picked_.kind == Kind::Quad && light.glow) {
            move_points(light.glow->corners, picked_.point, position);
        }
        edit_->set_light(*i, std::move(light), gesture);
    }
}

void LightTools::finish_polygon() {
    const auto i = light_index(points_light_);
    if (i && points_.size() >= 3) {
        model::LitPolygon polygon;
        polygon.points = points_;
        polygon.color = setup().lights[*i].color.value_or(model::Color8{40, 90, 255, 255});
        if (edit_->add_polygon(*i, std::move(polygon), lamps_)) {
            picked_ = {Kind::Polygon, points_light_, 0, setup().lights[*i].polygons.size() - 1};
        } else {
            log_.add("a light holds no more than 16 polygons");
        }
    } else if (!points_.empty()) {
        log_.add("a polygon needs at least 3 points");
    }
    points_.clear();
    placing_ = Placing::None;
}

void LightTools::add_quad(std::size_t i) {
    edit_->own_surfaces(i, lamps_);
    model::SetupLight light = setup().lights[i];
    if (!light.glow) {
        // A square on the ground under the light, out to its side of the vehicle.
        const Vec3 at = light_position(light).value_or(Vec3{});
        constexpr float kHalf = 1.5f * model::kUnitsPerMetre, kUp = 2;
        const Vec3 c{at.x, at.y + (at.y < 0 ? -kHalf : kHalf), kUp};
        model::GroundGlow glow;
        glow.corners = {Vec3{c.x + kHalf, c.y + kHalf, kUp}, Vec3{c.x + kHalf, c.y - kHalf, kUp},
                        Vec3{c.x - kHalf, c.y - kHalf, kUp}, Vec3{c.x - kHalf, c.y + kHalf, kUp}};
        glow.texture = "circle.tga"; // the base game's soft spot
        glow.color = light.color.value_or(model::Color8{40, 90, 255, 255});
        light.glow = std::move(glow);
        edit_->set_light(i, std::move(light));
    }
    picked_ = {Kind::Quad, setup().lights[i].id};
}

// The group new things go into: the first previewed one, else the first, else stage3.
std::string LightTools::free_group_name() const {
    for (const model::LightGroupDef& g : setup().groups) {
        if (std::find(groups_on_.begin(), groups_on_.end(), g.name) != groups_on_.end()) {
            return g.name;
        }
    }
    return setup().groups.empty() ? std::string("stage3") : setup().groups.front().name;
}

void LightTools::into_group(const std::string& group, const std::string& light) {
    auto i = group_index(group);
    if (!i) {
        i = edit_->add_group(group);
        if (!i) {
            return;
        }
    }
    model::LightGroupDef next = setup().groups[*i];
    next.lights.push_back(light);
    edit_->set_group(*i, std::move(next));
    if (std::find(groups_on_.begin(), groups_on_.end(), group) == groups_on_.end()) {
        groups_on_.push_back(group);
    }
}

void LightTools::add_light_at(Vec3 position) {
    const std::string group = free_group_name();
    history().seal();
    history().begin("Add light");
    model::SetupLight light;
    light.position = position;
    light.color = model::Color8{40, 90, 255, 255};
    const auto at = edit_->add_light(std::move(light));
    std::string id;
    if (at) {
        id = setup().lights[*at].id;
        into_group(group, id);
    }
    history().end();
    if (at) {
        select(Kind::Light, id);
    }
}

void LightTools::add_beacon_at(Vec3 position, const model::Beacon& preset) {
    model::Beacon beacon = preset;
    beacon.position = position;
    beacon.groups = {free_group_name()};
    const std::string group = beacon.groups.front();
    history().seal();
    history().begin("Add beacon");
    const auto at = edit_->add_beacon(std::move(beacon));
    history().end();
    if (at) {
        if (std::find(groups_on_.begin(), groups_on_.end(), group) == groups_on_.end()) {
            groups_on_.push_back(group);
        }
        select(Kind::Beacon, setup().beacons[*at].id);
    }
}

void LightTools::remove_picked() {
    switch (picked_.kind) {
    case Kind::Light:
        if (const auto i = light_index(picked_.name)) {
            edit_->remove_light(*i);
        }
        break;
    case Kind::Beacon:
        if (const auto i = beacon_index(picked_.name)) {
            edit_->remove_beacon(*i);
        }
        break;
    case Kind::Pattern:
        if (const auto i = pattern_index(picked_.name)) {
            edit_->remove_pattern(*i);
        }
        break;
    case Kind::Group:
        if (const auto i = group_index(picked_.name)) {
            edit_->remove_group(*i);
        }
        break;
    case Kind::Lamp: // back where the prototype has it
        edit_->remove_moves(picked_.lamp);
        return;
    case Kind::Polygon:
    case Kind::Quad:
        if (const auto i = shown_light()) {
            model::SetupLight light = setup().lights[*i];
            if (picked_.kind == Kind::Quad) {
                light.glow.reset();
            } else if (picked_.at < light.polygons.size()) {
                auto& points = light.polygons[picked_.at].points;
                // A corner of a polygon that stays one without it; else the polygon.
                if (picked_.point >= 0 && static_cast<std::size_t>(picked_.point) < points.size() &&
                    points.size() > 3) {
                    points.erase(points.begin() + picked_.point);
                } else {
                    light.polygons.erase(light.polygons.begin() + static_cast<std::ptrdiff_t>(picked_.at));
                }
            }
            edit_->set_light(*i, std::move(light));
            select(Kind::Light, picked_.name);
        }
        return;
    default:
        return;
    }
    picked_ = {};
}

void LightTools::mirror_picked() {
    if (picked_.kind == Kind::Light) {
        if (const auto i = light_index(picked_.name)) {
            if (const auto position = light_position(setup().lights[*i])) {
                if (const auto at = edit_->mirror_light(*i, *position)) {
                    select(Kind::Light, setup().lights[*at].id);
                }
            }
        }
    } else if (picked_.kind == Kind::Beacon) {
        if (const auto i = beacon_index(picked_.name)) {
            if (const auto at = edit_->mirror_beacon(*i)) {
                select(Kind::Beacon, setup().beacons[*at].id);
            }
        }
    }
}

void LightTools::take_over_lamp(std::uint32_t id) {
    std::vector<model::Light> one;
    for (const model::Light& lamp : lamps_) {
        if (lamp.id == id) {
            one.push_back(lamp);
        }
    }
    if (edit_->take_over(one) != 0) {
        for (const model::SetupLight& l : setup().lights) {
            if (std::find(l.legacy.begin(), l.legacy.end(), id) != l.legacy.end()) {
                select(Kind::Light, l.id);
                return;
            }
        }
    }
}

// --- Preview -----------------------------------------------------------------------------------

void LightTools::refresh_preview() {
    if (preview_[slot_] && preview_revision_ == document_->revision()) {
        return;
    }
    preview_revision_ = document_->revision();
    // What the viewer would read from the saved file.
    auto parsed = codec::native::read_light_setup(codec::native::write_light_setup(setup()));
    auto copy = std::make_shared<viewer::Prototype>(*prototype_);
    copy->light_setup.reset();
    if (parsed) {
        copy->light_setup = std::make_shared<const model::LightSetup>(std::move(parsed->setup));
    }
    slot_ ^= 1;
    preview_[slot_].emplace();
    preview_prototype_[slot_] = std::move(copy);
}

void LightTools::light(render::FrameParams& params, float aspect, std::uint32_t height, double time,
                       double dt) {
    refresh_preview();
    viewer::ViewLights& shown = *preview_[slot_];
    std::string forced;
    for (const auto& [on, name] : {std::pair{switch_blue_, "blue"},
                                   {head_, "head"},
                                   {brake_, "brake"},
                                   {special_, "special"},
                                   {left_, "left"},
                                   {right_, "right"}}) {
        if (on) {
            forced += forced.empty() ? name : std::string(",") + name;
        }
    }
    std::uint16_t groups = 0;
    bool enhanced = true;
    std::vector<std::string> unused;
    viewer::ViewLights::parse(forced, groups, enhanced, unused);
    shown.forced_groups = groups;
    shown.forced_names = groups_on_;
    shown.beacons = beacons_on_;
    viewer::Scene& scene = view_.scene();
    shown.begin(view_.loader(), scene.camera, aspect, height, time, dt, scene.night());
    shown.add(*preview_prototype_[slot_], Mat4{});
    shown.end();
    params.object_lights = shown.frame();
    if (params.object_lights) {
        params.vehicle_shadows = shown.vehicle_shadows(scene.instances, scene.camera.target, false);
    }
    params.bloom = 1;
}

// --- Viewport ----------------------------------------------------------------------------------

std::string LightTools::hint() const {
    if (placing_ == Placing::Light) {
        return "Click on the model to place a light (right click to stop)";
    }
    if (placing_ == Placing::Beacon) {
        return "Click on the model to place a beacon (right click to stop)";
    }
    if (placing_ == Placing::Polygon) {
        return "Click the polygon's corners on the model; Enter or right click finishes, Esc cancels";
    }
    return {};
}

void LightTools::viewport(Vec2 from, Vec2 size) {
    const ImGuiIO& io = ImGui::GetIO();
    size_ = size;
    mouse_ = {io.MousePos.x - from.x, io.MousePos.y - from.y};
    const bool hovered = ImGui::IsItemHovered();
    const bool pressed = ImGui::IsItemActivated() && ImGui::IsMouseDown(ImGuiMouseButton_Left);
    const bool released = ImGui::IsItemDeactivated() && io.MouseReleased[ImGuiMouseButton_Left];
    const bool clicked = released && io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] < 16;
    const bool right_clicked = ImGui::IsItemDeactivated() && io.MouseReleased[ImGuiMouseButton_Right] &&
                               io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Right] < 16;
    const bool owned = owns_left_;
    if (!io.MouseDown[ImGuiMouseButton_Left]) {
        owns_left_ = false;
    }
    const editor::PickView view = view_.view(size);
    if (placing_ == Placing::Polygon && !io.WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_Enter)) {
            finish_polygon();
        } else if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            points_.clear();
            placing_ = Placing::None;
        }
    }
    if (drag_) {
        if (io.MouseDown[ImGuiMouseButton_Left]) {
            editor::Snapping snapping;
            snapping.move = io.KeyCtrl ? 5.0f : 0.0f;
            set_position(drag_start_ + drag_->motion(view, mouse_, snapping).move, drag_gesture_);
        } else {
            drag_.reset();
            history().seal();
        }
        return;
    }
    if (placing_ != Placing::None) {
        if (right_clicked) {
            if (placing_ == Placing::Polygon) {
                finish_polygon();
            }
            placing_ = Placing::None;
        } else if (clicked) {
            if (const auto hit = view_.model_hit(mouse_, size)) {
                // A little out of the surface, towards the camera; a beacon stands on it.
                const editor::Ray ray = editor::view_ray(view, mouse_);
                if (placing_ == Placing::Light) {
                    add_light_at(*hit - ray.direction * 2.0f);
                } else if (placing_ == Placing::Beacon) {
                    add_beacon_at(*hit + Vec3{0, 0, 8}, beacon_presets()[preset_].beacon);
                } else {
                    points_.push_back(*hit - ray.direction * 1.0f);
                    if (points_.size() >= model::kMaxPolygonPoints) {
                        finish_polygon();
                    }
                    return;
                }
                if (!io.KeyShift) {
                    placing_ = Placing::None;
                }
            }
        }
        return;
    }

    hover_ = editor::Handle::None;
    const auto at = pivot();
    editor::Gizmo gizmo;
    if (at) {
        gizmo.pivot = *at;
        gizmo.size = editor::gizmo_size(view, *at, 70 * ImGui::GetFontSize() / 16);
        if (hovered) {
            hover_ =
                editor::pick_handle(view, gizmo, editor::Tool::Move, mouse_, 9 * ImGui::GetFontSize() / 16);
        }
    }
    if (pressed && !io.KeyAlt && hover_ != editor::Handle::None) {
        owns_left_ = true;
        drag_.emplace(view, gizmo, editor::Tool::Move, hover_, mouse_);
        drag_start_ = *at;
        history().seal();
        drag_gesture_ = edit_->new_gesture();
        return;
    }
    if (!clicked || owned || !handles_) {
        return;
    }
    // The dot nearest the pointer.
    float best = 10 * ImGui::GetFontSize() / 16;
    std::optional<Pick> found;
    const auto try_dot = [&](Vec3 position, Pick pick) {
        if (const auto p = editor::project(view, position)) {
            const float d = std::hypot(p->x - mouse_.x, p->y - mouse_.y);
            if (d < best) {
                best = d;
                found = std::move(pick);
            }
        }
    };
    // The corners and middles of the selected light's own shapes come first: they are small.
    if (const auto i = shown_light()) {
        const model::SetupLight& l = setup().lights[*i];
        for (std::size_t p = 0; p < l.polygons.size(); ++p) {
            const auto& points = l.polygons[p].points;
            for (std::size_t k = 0; k < points.size(); ++k) {
                try_dot(points[k], {Kind::Polygon, l.id, 0, p, static_cast<int>(k)});
            }
            try_dot(middle(points), {Kind::Polygon, l.id, 0, p, -1});
        }
        if (l.glow) {
            for (std::size_t k = 0; k < 4; ++k) {
                try_dot(l.glow->corners[k], {Kind::Quad, l.id, 0, 0, static_cast<int>(k)});
            }
            try_dot(middle(l.glow->corners), {Kind::Quad, l.id});
        }
    }
    for (std::size_t i = 0; i < lamps_.size(); ++i) {
        if (!taken(lamps_[i].id)) {
            try_dot(editor::lamp_place(setup(), lamps_, i), {Kind::Lamp, {}, lamps_[i].id, i});
        }
    }
    for (const model::SetupLight& l : setup().lights) {
        if (const auto p = light_position(l)) {
            try_dot(*p, {Kind::Light, l.id});
        }
    }
    for (const model::Beacon& b : setup().beacons) {
        try_dot(b.position, {Kind::Beacon, b.id});
    }
    picked_ = found.value_or(Pick{});
}

void LightTools::draw(ImDrawList& draw, Vec2 from, Vec2 size, double time) {
    size_ = size;
    const editor::PickView view = view_.view(size);
    const float r = ImGui::GetFontSize() * 0.22f;
    const auto point = [&](Vec2 p) { return ImVec2(from.x + p.x, from.y + p.y); };
    constexpr ImU32 kSelected = IM_COL32(255, 210, 40, 255), kEdge = IM_COL32(20, 20, 20, 200);
    draw.PushClipRect(ImVec2(from.x, from.y), ImVec2(from.x + size.x, from.y + size.y), true);
    std::vector<std::pair<Vec2, Vec2>> segments;
    const auto line = [&](Vec3 a, Vec3 b, ImU32 color, float width) {
        editor::screen_segments(view, {a, b}, false, segments);
        for (const auto& [p, q] : segments) {
            draw.AddLine(point(p), point(q), color, width);
        }
    };
    if (handles_) {
        const auto dot = [&](Vec3 at, ImU32 color, bool picked) {
            if (const auto p = editor::project(view, at)) {
                draw.AddCircleFilled(point(*p), r * 0.7f, picked ? kSelected : color);
                draw.AddCircle(point(*p), r * 0.7f + 1, kEdge);
            }
        };
        const auto outline = [&](const auto& points, ImU32 color, float width) {
            for (std::size_t k = 0; k < points.size(); ++k) {
                line(points[k], points[(k + 1) % points.size()], color, width);
            }
        };
        // The selected light's polygons and quad; faint where they are still its lamps' own.
        if (const auto i = shown_light()) {
            const model::SetupLight& l = setup().lights[*i];
            constexpr ImU32 kFaint = IM_COL32(200, 200, 200, 90), kShape = IM_COL32(240, 240, 240, 210);
            for (const model::Light& lamp : lamps_) {
                if (std::find(l.legacy.begin(), l.legacy.end(), lamp.id) == l.legacy.end()) {
                    continue;
                }
                for (const model::LitPolygon& polygon : lamp.polygons) {
                    if (l.polygons.empty()) {
                        outline(polygon.points, kFaint, 1.0f);
                    }
                }
                if (lamp.glow && !l.glow) {
                    outline(lamp.glow->corners, kFaint, 1.0f);
                }
            }
            const auto shape = [&](const auto& points, Kind kind, std::size_t at) {
                const bool picked = picked_.kind == kind && picked_.at == at;
                outline(points, picked ? kSelected : kShape, picked ? 2.0f : 1.0f);
                for (std::size_t k = 0; k < points.size(); ++k) {
                    dot(points[k], kShape, picked && picked_.point == static_cast<int>(k));
                }
                dot(middle(points), color_of(l.color), picked && picked_.point < 0);
            };
            for (std::size_t p = 0; p < l.polygons.size(); ++p) {
                shape(l.polygons[p].points, Kind::Polygon, p);
            }
            if (l.glow) {
                shape(l.glow->corners, Kind::Quad, 0);
            }
        }
        for (std::size_t i = 0; i < points_.size(); ++i) {
            if (i > 0) {
                line(points_[i - 1], points_[i], kSelected, 2.0f);
            }
            dot(points_[i], kSelected, true);
        }
        for (std::size_t i = 0; i < lamps_.size(); ++i) {
            const bool picked = picked_.kind == Kind::Lamp && picked_.at == i;
            const auto p = editor::project(view, editor::lamp_place(setup(), lamps_, i));
            // A lamp a light has taken over is shown only while it is the one being moved.
            if (p && (picked || !taken(lamps_[i].id))) {
                draw.AddCircle(point(*p), r, picked ? kSelected : IM_COL32(200, 200, 200, 170), 0,
                               picked ? 2.5f : 1.0f);
                ui_mark_at("lamp." + std::to_string(lamps_[i].id), from.x + p->x, from.y + p->y);
            }
        }
        for (const model::SetupLight& l : setup().lights) {
            const auto at = light_position(l);
            const auto p = at ? editor::project(view, *at) : std::nullopt;
            if (!p) {
                continue;
            }
            const bool picked = picked_.kind == Kind::Light && picked_.name == l.id;
            draw.AddCircleFilled(point(*p), r, color_of(l.color));
            draw.AddCircle(point(*p), r + 1, picked ? kSelected : kEdge, 0, picked ? 2.5f : 1.0f);
            if (l.direction) {
                const Vec3 d = *l.direction;
                const float length = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
                if (length > 0.01f) {
                    line(*at, *at + d * (40 / length), color_of(l.color), 1.5f);
                }
            }
            ui_mark_at("light." + l.id, from.x + p->x, from.y + p->y);
        }
        for (const model::Beacon& b : setup().beacons) {
            const auto p = editor::project(view, b.position);
            if (!p) {
                continue;
            }
            const bool picked = picked_.kind == Kind::Beacon && picked_.name == b.id;
            const ImVec2 c = point(*p);
            const float s = r * 1.5f;
            draw.AddQuadFilled(ImVec2(c.x, c.y - s), ImVec2(c.x + s, c.y), ImVec2(c.x, c.y + s),
                               ImVec2(c.x - s, c.y), color_of(b.color));
            draw.AddQuad(ImVec2(c.x, c.y - s), ImVec2(c.x + s, c.y), ImVec2(c.x, c.y + s),
                         ImVec2(c.x - s, c.y), picked ? kSelected : kEdge, picked ? 2.5f : 1.0f);
            // Where its beams point now, and the ends of a sweep.
            const auto toward = [&](float degrees, float length) {
                return b.position +
                       Vec3{std::cos(degrees * kDegrees) * length, std::sin(degrees * kDegrees) * length, 0};
            };
            const float angle = render::beacon_angle(b, {}, time);
            for (int beam = 0; beam < b.beams; ++beam) {
                line(b.position,
                     toward(angle + 360.0f * static_cast<float>(beam) / static_cast<float>(b.beams), 60),
                     color_of(b.color, 220), 2.0f);
            }
            if (picked && b.sweep) {
                line(b.position, toward((*b.sweep)[0], 80), IM_COL32(230, 230, 230, 140), 1.0f);
                line(b.position, toward((*b.sweep)[1], 80), IM_COL32(230, 230, 230, 140), 1.0f);
            }
            ui_mark_at("beacon." + b.id, c.x, c.y);
        }
    }

    // The move gizmo of the selected light or beacon.
    if (const auto at = pivot(); at && placing_ == Placing::None) {
        editor::Gizmo gizmo;
        gizmo.pivot = *at;
        gizmo.size = editor::gizmo_size(view, *at, 70 * ImGui::GetFontSize() / 16);
        const editor::Handle active = drag_ ? drag_->handle() : hover_;
        for (const editor::HandleShape& shape : editor::gizmo_shapes(gizmo, editor::Tool::Move)) {
            ImU32 color = IM_COL32(230, 230, 230, 255);
            switch (shape.handle) {
            case editor::Handle::X:
            case editor::Handle::YZ:
                color = IM_COL32(235, 70, 70, 255);
                break;
            case editor::Handle::Y:
            case editor::Handle::ZX:
                color = IM_COL32(80, 210, 90, 255);
                break;
            case editor::Handle::Z:
            case editor::Handle::XY:
                color = IM_COL32(80, 130, 255, 255);
                break;
            default:
                break;
            }
            if (shape.handle == active) {
                color = kSelected;
            }
            editor::screen_segments(view, shape.points, shape.closed, segments);
            for (const auto& [a, b] : segments) {
                draw.AddLine(point(a), point(b), color, shape.handle == active ? 4.0f : 2.5f);
            }
            if (!shape.closed && !shape.points.empty()) {
                if (const auto end = editor::project(view, shape.points.back())) {
                    draw.AddCircleFilled(point(*end), ImGui::GetFontSize() * 0.3f, color);
                }
            }
        }
    }
    draw.PopClipRect();
}

// --- Commands ----------------------------------------------------------------------------------

bool LightTools::run(Action action) {
    switch (action) {
    case Action::Undo:
        history().undo();
        return true;
    case Action::Redo:
        history().redo();
        return true;
    case Action::Delete:
        remove_picked();
        return true;
    case Action::Duplicate:
        mirror_picked();
        return true;
    case Action::FrameSelection:
        if (const auto at = pivot()) {
            view_.scene().camera.target = *at;
            view_.scene().camera.distance = std::max(view_.scene().zoom_min, 200.0f);
        } else {
            view_.frame_all();
        }
        return true;
    default:
        return false;
    }
}

} // namespace oe::editor_app
