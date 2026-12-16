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
    for (const model::Light& lamp : lamps_) {
        if (std::find(light.legacy.begin(), light.legacy.end(), lamp.id) != light.legacy.end()) {
            return editor::lamp_position(lamp);
        }
    }
    return std::nullopt;
}

std::optional<Vec3> LightTools::pivot() const {
    if (picked_.kind == Kind::Light) {
        if (const auto i = light_index(picked_.name)) {
            return light_position(setup().lights[*i]);
        }
    } else if (picked_.kind == Kind::Beacon) {
        if (const auto i = beacon_index(picked_.name)) {
            return setup().beacons[*i].position;
        }
    }
    return std::nullopt;
}

void LightTools::set_position(Vec3 position, std::uint64_t gesture) {
    const auto round = [](float v) { return std::round(v * 10) / 10; };
    position = {round(position.x), round(position.y), round(position.z)};
    if (picked_.kind == Kind::Light) {
        if (const auto i = light_index(picked_.name)) {
            model::SetupLight light = setup().lights[*i];
            light.position = position;
            edit_->set_light(*i, std::move(light), gesture);
        }
    } else if (picked_.kind == Kind::Beacon) {
        if (const auto i = beacon_index(picked_.name)) {
            model::Beacon beacon = setup().beacons[*i];
            beacon.position = position;
            edit_->set_beacon(*i, std::move(beacon), gesture);
        }
    }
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
        // The legacy blue light switch turns the first standard group on.
        if (setup().blue_switch.empty() && group == "stage3") {
            edit_->set_settings({setup().sync, {group}});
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
    if (at && group == "stage3" && setup().blue_switch.empty()) {
        edit_->set_settings({setup().sync, {group}});
    }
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
            placing_ = Placing::None;
        } else if (clicked) {
            if (const auto hit = view_.model_hit(mouse_, size)) {
                // A little out of the surface, towards the camera; a beacon stands on it.
                const editor::Ray ray = editor::view_ray(view, mouse_);
                if (placing_ == Placing::Light) {
                    add_light_at(*hit - ray.direction * 2.0f);
                } else {
                    add_beacon_at(*hit + Vec3{0, 0, 8}, beacon_presets()[preset_].beacon);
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
    for (const model::Light& lamp : lamps_) {
        if (!taken(lamp.id)) {
            try_dot(editor::lamp_position(lamp), {Kind::Lamp, {}, lamp.id});
        }
    }
    for (const model::SetupLight& l : setup().lights) {
        if (const auto p = light_position(l)) {
            try_dot(*p, {Kind::Light, l.id, 0});
        }
    }
    for (const model::Beacon& b : setup().beacons) {
        try_dot(b.position, {Kind::Beacon, b.id, 0});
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
        for (const model::Light& lamp : lamps_) {
            const auto p = editor::project(view, editor::lamp_position(lamp));
            if (!p) {
                continue;
            }
            const bool picked = picked_.kind == Kind::Lamp && picked_.lamp == lamp.id;
            if (!taken(lamp.id)) {
                draw.AddCircle(point(*p), r, picked ? kSelected : IM_COL32(200, 200, 200, 170), 0,
                               picked ? 2.5f : 1.0f);
                ui_mark_at("lamp." + std::to_string(lamp.id), from.x + p->x, from.y + p->y);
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
