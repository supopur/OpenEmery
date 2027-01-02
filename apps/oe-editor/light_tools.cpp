#include "light_tools.hpp"

#include "ui_script.hpp"

#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/codec/native/lights.hpp"
#include "oe/codec/native/prototype.hpp"
#include "oe/editor/file_io.hpp"
#include "oe/render/beacons.hpp"
#include "oe/render/math.hpp"
#include "oe/vfs/path.hpp"

#include "imgui.h"
#include "imgui_internal.h" // the owner of a key

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iterator>
#include <numbers>
#include <utility>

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

} // namespace

Result<std::unique_ptr<LightTools>> LightTools::open(MapView& view, const Setup& setup, Log& log) {
    const auto prototype = view.prototype(setup.prototype);
    if (!prototype) {
        return make_error("missing prototype");
    }
    std::unique_ptr<LightTools> t(new LightTools(view, log));
    t->clip_ = setup.clip ? setup.clip : &t->own_clip_;
    t->workspace_ = setup.workspace;
    if (setup.workspace && setup.renderer) {
        t->liveries_ = std::make_unique<LiveryPicker>(*setup.renderer, view.loader(), *setup.workspace,
                                                      setup.scripted_file);
    }
    t->prototype_ = prototype;

    // The prototype as our own: a legacy one is converted whole, every lamp a light of its own.
    const codec::legacy::FileReader reader = [&view](const std::string& path) {
        return view.loader().read(path);
    };
    auto converted = codec::legacy::open_prototype(reader, setup.prototype);
    if (!converted) {
        return converted.error();
    }
    const std::string target = editor::prototype_file_path(setup.prototype);
    t->target_ = target;
    t->name_ = target.substr(target.find_last_of("/\\:") + 1);
    const editor::Project* project = setup.project;
    if (!project) {
        t->reason_ = "Open a mod to save: nothing is written into the game's folder.";
    } else if (project->read_only()) {
        t->reason_ = project->note();
    } else {
        t->path_ = editor::file_in_folder(project->folder(), target);
        t->legacy_mod_ = project->legacy();
        if (t->path_.empty()) {
            t->reason_ = "The prototype is not inside the mod's folder.";
        }
    }

    editor::PrototypeDocument::BaseLoader base = [reader](const std::string& extends) {
        return codec::legacy::prototype_table_of(reader, extends);
    };
    auto document = std::make_unique<editor::PrototypeDocument>(base);
    std::error_code error;
    const bool in_folder = !t->path_.empty() && std::filesystem::exists(t->path_, error);
    if (!in_folder) {
        document->assign(std::move(converted->definition), std::move(converted->base));
    }
    for (const std::string& warning : converted->warnings) {
        log.add(t->name_ + ": " + warning);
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
        t->document_ = static_cast<editor::PrototypeDocument*>(&t->file_->document());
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

Result<std::string> LightTools::create_variant(const std::string& name) {
    if (path_.empty()) {
        return make_error(reason_.empty() ? "There is nowhere to save it." : reason_);
    }
    if (dirty()) {
        return make_error("Save this prototype first: a variant reads its base from the file.");
    }
    std::string clean;
    for (const char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == ' ') {
            clean += c;
        } else {
            return make_error("A name has letters, digits, spaces, '_' and '-' only.");
        }
    }
    if (clean.empty() || clean.front() == ' ' || clean.back() == ' ') {
        return make_error("Give it a name.");
    }
    const std::string file_name = clean + std::string(codec::native::kPrototypeExtension);
    const std::filesystem::path file = path_.parent_path() / std::filesystem::path(std::u8string(
                                                                 file_name.begin(), file_name.end()));
    std::error_code error;
    if (std::filesystem::exists(file, error)) {
        return make_error(file_name + " exists already.");
    }
    if (!file_) { // the base is not on disk yet (a legacy prototype nobody saved): write it first
        return make_error("Save this prototype first: a variant reads its base from the file.");
    }
    if (!std::filesystem::exists(path_, error)) {
        if (auto saved = file_->save(); !saved) {
            return saved.error();
        }
    }
    codec::native::Table table;
    table.set("schema", std::int64_t{1});
    table.set("kind", "prototype");
    table.set("extends", target_);
    const std::string text = codec::native::write_prototype_table(table);
    if (auto written = editor::write_file_atomic(file, ByteView(reinterpret_cast<const std::uint8_t*>(text.data()),
                                                                text.size()));
        !written) {
        return written.error();
    }
    const std::string folder = target_.substr(0, target_.find_last_of('/') + 1);
    log_.add("created " + file_name + " (a variant of " + name_ + "); open it from the asset browser");
    return folder + file_name;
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
    return editor::light_place(setup(), lamps(), light);
}

// --- Selection ---------------------------------------------------------------------------------

bool LightTools::selected(const Pick& pick) const {
    return std::find(selection_.begin(), selection_.end(), pick) != selection_.end();
}

std::vector<std::size_t> LightTools::selected_lamps() const {
    std::vector<std::size_t> places;
    for (const Pick& p : selection_) {
        if (p.kind == Kind::Lamp && p.at < lamps().size()) {
            places.push_back(p.at);
        }
    }
    return places;
}

void LightTools::select_one(const Pick& pick) {
    leave_shapes();
    picked_ = pick;
    anchor_ = pick;
    selection_.clear();
    if (pick.kind == Kind::Light || pick.kind == Kind::Beacon || pick.kind == Kind::Lamp) {
        selection_.push_back(pick);
    }
}

void LightTools::select(Kind kind, const std::string& name) {
    select_one({kind, name});
    if (const auto p = kind == Kind::Pattern ? pattern_index(name) : std::nullopt) {
        for (const model::PatternRow& r : setup().patterns[*p].rows) {
            for (const std::string& id : r.lights) {
                if (!selected({Kind::Light, id})) {
                    selection_.push_back({Kind::Light, id});
                }
            }
        }
    }
    if (kind != Kind::Group) {
        return;
    }
    if (const auto g = group_index(name)) {
        for (const std::string& id : setup().groups[*g].lights) {
            selection_.push_back({Kind::Light, id});
        }
        for (const model::StepPattern& p : setup().patterns) {
            const auto& of_group = setup().groups[*g].patterns;
            if (std::find(of_group.begin(), of_group.end(), p.id) == of_group.end()) {
                continue;
            }
            for (const model::PatternRow& r : p.rows) {
                for (const std::string& id : r.lights) {
                    if (!selected({Kind::Light, id})) {
                        selection_.push_back({Kind::Light, id});
                    }
                }
            }
        }
        for (const model::Beacon& b : setup().beacons) {
            if (std::find(b.groups.begin(), b.groups.end(), name) != b.groups.end()) {
                selection_.push_back({Kind::Beacon, b.id});
            }
        }
    }
}

void LightTools::click(const Pick& pick, bool toggle, bool range) {
    if (range) {
        const auto from = std::find(rows_.begin(), rows_.end(), anchor_);
        const auto to = std::find(rows_.begin(), rows_.end(), pick);
        if (from != rows_.end() && to != rows_.end()) {
            if (!toggle) {
                selection_.clear();
            }
            for (auto it = std::min(from, to); it <= std::max(from, to); ++it) {
                if (!selected(*it)) {
                    selection_.push_back(*it);
                }
            }
            picked_ = pick;
            return;
        }
    }
    if (!toggle && !range) {
        select_one(pick);
        return;
    }
    if (selected(pick)) {
        std::erase(selection_, pick);
        picked_ = selection_.empty() ? Pick{} : selection_.back();
    } else {
        selection_.push_back(pick);
        picked_ = pick;
    }
    anchor_ = pick;
}

void LightTools::select_all() {
    std::vector<std::string> ids;
    for (const model::SetupLight& l : setup().lights) {
        ids.push_back(l.id);
    }
    for (const model::Beacon& b : setup().beacons) {
        ids.push_back(b.id);
    }
    if (!ids.empty()) {
        select_ids(ids);
        return;
    }
    // Nothing of its own yet: the prototype's lamps.
    selection_.clear();
    for (std::size_t i = 0; i < lamps().size(); ++i) {
        if (!taken(lamps()[i].id)) {
            selection_.push_back(lamp_pick(i));
        }
    }
    picked_ = selection_.empty() ? Pick{} : selection_.back();
}

void LightTools::select_ids(const std::vector<std::string>& ids) {
    selection_.clear();
    for (const std::string& id : ids) {
        if (light_index(id)) {
            selection_.push_back({Kind::Light, id});
        } else if (beacon_index(id)) {
            selection_.push_back({Kind::Beacon, id});
        }
    }
    picked_ = selection_.empty() ? Pick{} : selection_.back();
    anchor_ = picked_;
}

void LightTools::clear_selection() {
    leave_shapes();
    selection_.clear();
    picked_ = {};
    anchor_ = {};
    box_.reset();
}

void LightTools::prune_selection() {
    if (!selection_.empty() || !part_group_.empty() || placing()) marker_selected_ = false;
    std::erase_if(selection_, [&](const Pick& p) {
        return (p.kind == Kind::Light && !light_index(p.name)) ||
               (p.kind == Kind::Beacon && !beacon_index(p.name)) ||
               (p.kind == Kind::Lamp && p.at >= lamps().size());
    });
    const bool gone = (picked_.kind == Kind::Light && !light_index(picked_.name)) ||
                      (picked_.kind == Kind::Beacon && !beacon_index(picked_.name)) ||
                      (picked_.kind == Kind::Pattern && !pattern_index(picked_.name)) ||
                      (picked_.kind == Kind::Group && !group_index(picked_.name));
    if (gone) {
        picked_ = selection_.empty() ? Pick{} : selection_.back();
    }
    if (editing()) {
        if (!(shape_owner() == editing_)) { // removed, or something else was selected
            leave_shapes();
        } else {
            editor::prune_points(shapes(), points_on_);
        }
    }
}

std::vector<std::string> LightTools::selected_ids() const {
    std::vector<std::string> ids;
    for (const Pick& p : selection_) {
        if ((p.kind == Kind::Light && light_index(p.name)) ||
            (p.kind == Kind::Beacon && beacon_index(p.name))) {
            ids.push_back(p.name);
        }
    }
    return ids;
}

void LightTools::copy_selected(editor::LightClip& clip) {
    editor::LightClip copied = edit_->copy(selected_ids(), lamps());
    if (!copied.empty()) {
        copied.polygons = std::move(clip.polygons);
        clip = std::move(copied);
    }
}

void LightTools::paste(const editor::LightClip& clip, const char* label, bool in_place) {
    const std::size_t groups = setup().groups.size();
    const std::vector<std::string> made = edit_->paste(clip, label, in_place);
    for (std::size_t g = groups; g < setup().groups.size(); ++g) {
        groups_on_.push_back(setup().groups[g].name); // or the new ones stay dark
    }
    if (!made.empty()) {
        select_ids(made);
    }
}

std::optional<Vec3> LightTools::pivot() const {
    if (vehicle_) {
        return part_pivot();
    }
    if (editing()) {
        return editor::middle_of(shapes(), points_on_);
    }
    // The middle of what is selected.
    Vec3 sum{};
    float n = 0;
    const auto add = [&](std::optional<Vec3> place) {
        if (place) {
            sum = sum + *place;
            n += 1;
        }
    };
    for (const std::string& id : selected_ids()) {
        if (const auto i = light_index(id)) {
            add(light_position(setup().lights[*i]));
        } else if (const auto b = beacon_index(id)) {
            add(setup().beacons[*b].position);
        }
    }
    for (const std::size_t at : selected_lamps()) {
        add(editor::lamp_place(setup(), lamps(), at));
    }
    return n == 0 ? std::nullopt : std::optional<Vec3>(sum * (1 / n));
}

// --- Transforms --------------------------------------------------------------------------------

bool LightTools::begin_motion(std::uint64_t gesture) {
    axes_ = motion_axes();
    if (editing()) {
        if (points_on_.empty()) {
            return false;
        }
        start_shapes_ = shapes();
    } else {
        pose_ = edit_->pose(selected_ids(), selected_lamps());
        if (pose_.empty()) {
            return false;
        }
    }
    if (gesture == 0) {
        history().seal();
    }
    modal_steps_ = history().position();
    drag_gesture_ = gesture != 0 ? gesture : edit_->new_gesture();
    return true;
}

void LightTools::apply_motion(const editor::Motion& m, Vec3 pivot, const char* label) {
    const Mat3 turn = editor::rotation_about(m.axis, m.angle);
    const auto point = [&](Vec3 p) {
        if (m.none()) {
            return p;
        }
        Vec3 d = p - pivot;
        if (!(m.factors == Vec3{1, 1, 1})) { // along the axes it is held to
            Vec3 out{};
            const float factors[] = {m.factors.x, m.factors.y, m.factors.z};
            for (int a = 0; a < 3; ++a) {
                const Vec3 axis = editor::object_axis(axes_, a);
                out = out + axis * (render::dot(d, axis) * factors[a]);
            }
            d = out;
        }
        if (m.angle != 0) {
            d = editor::multiply(turn, d);
        }
        return pivot + d + m.move;
    };
    if (editing()) {
        editor::LightShapes next = start_shapes_;
        editor::move_points(next, points_on_, [&](Vec3 p) {
            const Vec3 to = point(p);
            const auto round = [](float v) { return std::round(v * 100) / 100; };
            return m.none() ? to : Vec3{round(to.x), round(to.y), round(to.z)};
        });
        set_shapes(next, label, drag_gesture_);
        return;
    }
    editor::LightMotion motion;
    motion.point = point;
    if (m.angle != 0) {
        motion.direction = [turn](Vec3 d) { return editor::multiply(turn, d); };
        if (std::abs(m.axis.z) > 0.99f) {
            motion.heading = m.angle / kDegrees * (m.axis.z < 0 ? -1.0f : 1.0f);
        }
    }
    edit_->transform(pose_, motion, origin_only_, label, drag_gesture_);
}

// From a field: what is selected, with its middle there.
void LightTools::set_position(Vec3 position, std::uint64_t gesture) {
    const auto at = pivot();
    if (!at || drag_ || modal_ || !begin_motion(gesture)) {
        return;
    }
    editor::Motion motion;
    motion.move = position - *at;
    apply_motion(motion, *at, editing() ? "Move corners" : "Move lights");
}

// The copies are selected; in their old place, or beside it.
bool LightTools::duplicate_selected(bool in_place) {
    const std::vector<std::size_t> from = selected_lamps();
    if (!selected_ids().empty()) {
        editor::LightClip copy;
        copy_selected(copy);
        paste(copy, "Duplicate lights", in_place);
        return true;
    }
    if (from.empty()) {
        return false;
    }
    const std::vector<std::size_t> made = edit_->duplicate_lamps(from);
    if (made.empty()) {
        return false;
    }
    if (!in_place) {
        editor::LightMotion aside;
        aside.point = [](Vec3 p) { return p - Vec3{model::kUnitsPerMetre / 2, 0, 0}; };
        edit_->transform(edit_->pose({}, made), aside, false, "Duplicate lamps");
    }
    selection_.clear();
    for (const std::size_t at : made) {
        selection_.push_back(lamp_pick(at));
    }
    picked_ = anchor_ = selection_.back();
    return true;
}

void LightTools::start_modal(editor::ModalKind kind, bool duplicate) {
    if (modal_ || drag_ || placing_ != Placing::None || box_) {
        return;
    }
    prune_selection();
    if (vehicle_) {
        if (!selected_part()) {
            return;
        }
        if (duplicate) {
            history().seal();
            history().begin("Duplicate attachment");
            vehicle_action(Action::Duplicate);
        }
        place_part_ = false;
    } else if (duplicate) {
        history().seal();
        history().begin("Duplicate");
        if (!duplicate_selected(true)) {
            history().end();
            return;
        }
    }
    const auto at = pivot();
    if (!at || (!vehicle_ && !begin_motion())) {
        if (duplicate) {
            history().end();
        }
        return;
    }
    duplicating_ = duplicate;
    if (vehicle_) {
        history().seal();
        modal_steps_ = history().position();
        drag_gesture_ = edit_->new_gesture();
        axes_ = part_local_ ? transform_axes(assets::child_rotation(*selected_part())) : Mat3{};
    }
    const bool hovered = mouse_.x >= 0 && mouse_.y >= 0 && mouse_.x < size_.x && mouse_.y < size_.y;
    modal_.emplace(kind, *at, axes_, vehicle_ || hovered ? mouse_ : Vec2{size_.x / 2, size_.y / 2});
    modal_->set_units_per_metre(model::kUnitsPerMetre);
    motion_ = {};
}

void LightTools::apply_modal(const editor::Motion& m) {
    if (vehicle_) {
        preview_part(m);
        return;
    }
    const bool corners = editing();
    apply_motion(m, modal_->pivot(),
                 modal_->kind() == editor::ModalKind::Grab     ? (corners ? "Move corners" : "Move lights")
                 : modal_->kind() == editor::ModalKind::Rotate ? (corners ? "Rotate corners" : "Rotate lights")
                                                               : (corners ? "Scale corners" : "Scale lights"));
}

void LightTools::end_modal(bool keep) {
    if (!modal_) {
        return;
    }
    if (vehicle_) {
        finish_part(keep);
        if (duplicating_) {
            history().end();
        }
    } else if (duplicating_ && editing() && (!keep || motion_.none())) { // no double corners stay behind
        history().abort();
        points_on_ = points_before_;
    } else if (duplicating_) {
        if (!keep) {
            apply_modal({}); // the copies back where they were made
        }
        history().end();
    } else if (history().position() > modal_steps_ && (!keep || motion_.none())) {
        history().seal();
        if (history().undo()) {
            history().discard_redo();
        }
    }
    duplicating_ = release_confirms_ = false;
    history().seal();
    modal_.reset();
    prune_selection();
}

void LightTools::finish_polygon() {
    const Pick owner = points_owner_;
    std::vector<Vec3> points = std::exchange(points_, {});
    placing_ = Placing::None;
    rect_from_.reset();
    if (points.size() < 3) {
        if (!points.empty()) {
            log_.add("a polygon needs at least 3 points");
        }
        return;
    }
    if (!(shape_owner() == owner)) {
        return; // it is gone
    }
    enter_shapes(owner);
    editor::LightShapes next = shapes();
    model::LitPolygon polygon;
    if (!next.polygons.empty()) { // like the one before it
        polygon = next.polygons.back();
    }
    const auto i = owner.kind == Kind::Light ? light_index(owner.name) : std::nullopt;
    if (next.polygons.empty() || (i && setup().lights[*i].color)) {
        const auto light = i ? setup().lights[*i].color : std::nullopt;
        const std::uint8_t opacity = next.polygons.empty() ? std::uint8_t{255} : polygon.color.a;
        polygon.color = light.value_or(model::Color8{40, 90, 255, 255});
        polygon.color.a = opacity;
    }
    polygon.points = std::move(points);
    const editor::ShapePoints made = editor::paste_polygons(next, {polygon});
    if (made.empty()) {
        log_.add("a light holds no more than 16 polygons");
    } else if (set_shapes(next, "Add polygon")) {
        points_on_ = made;
    }
}

void LightTools::add_glow(const Pick& owner) {
    enter_shapes(owner);
    if (!editing()) {
        return;
    }
    editor::LightShapes next = shapes();
    if (!next.glow) {
        // A square on the ground under the light, out to its side of the vehicle.
        const auto i = owner.kind == Kind::Light ? light_index(owner.name) : std::nullopt;
        const Vec3 at = i ? light_position(setup().lights[*i]).value_or(Vec3{})
                          : editor::lamp_place(setup(), lamps(), owner.at);
        constexpr float kHalf = 1.5f * model::kUnitsPerMetre, kUp = 2;
        const Vec3 c{at.x, at.y + (at.y < 0 ? -kHalf : kHalf), kUp};
        model::GroundGlow glow;
        glow.corners = {Vec3{c.x + kHalf, c.y + kHalf, kUp}, Vec3{c.x + kHalf, c.y - kHalf, kUp},
                        Vec3{c.x - kHalf, c.y - kHalf, kUp}, Vec3{c.x - kHalf, c.y + kHalf, kUp}};
        glow.texture = "circle.tga"; // the base game's soft spot
        glow.color = (i ? setup().lights[*i].color : std::nullopt).value_or(model::Color8{40, 90, 255, 255});
        next.glow = std::move(glow);
        set_shapes(next, "Add glow");
    }
    points_on_ = editor::points_of(shapes(), editor::kGlowShape);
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

void LightTools::add_lamp_at(Vec3 position, const model::Light& preset) {
    model::Light lamp = preset;
    lamp.position = position;
    const auto at = edit_->add_lamp(std::move(lamp), "Add " + std::string(lamp_presets()[lamp_preset_].name));
    if (!at) {
        return;
    }
    select_lamp(*at);
    switch (lamps()[*at].group) {
    case model::LightGroup::Head:
        head_ = true;
        break;
    case model::LightGroup::Brake:
        brake_ = true;
        break;
    case model::LightGroup::Blue:
        switch_blue_ = true;
        break;
    case model::LightGroup::Special:
        special_ = true;
        break;
    case model::LightGroup::BlinkerLeft:
        left_ = true;
        break;
    case model::LightGroup::BlinkerRight:
        right_ = true;
        break;
    case model::LightGroup::TrafficGreen:
        traffic_green_ = true;
        break;
    case model::LightGroup::TrafficYellow:
        traffic_yellow_ = true;
        break;
    case model::LightGroup::TrafficRed:
        traffic_red_ = true;
        break;
    case model::LightGroup::Standard:
        break;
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
    default: {
        // Lights, beacons and lamps: one step.
        const std::vector<std::string> ids = selected_ids();
        const std::vector<std::size_t> lamps = selected_lamps();
        if (ids.empty() && lamps.empty()) {
            return;
        }
        history().seal();
        history().begin(lamps.empty() ? "Delete lights" : "Delete lamps");
        edit_->remove(ids);
        edit_->remove_lamps(lamps);
        history().end();
        break;
    }
    }
    clear_selection();
}

void LightTools::mirror_picked() {
    const std::vector<std::string> ids = selected_ids();
    const std::vector<std::size_t> lamp_indices = selected_lamps();
    if (ids.empty() && lamp_indices.empty()) {
        return;
    }
    const bool both = !ids.empty() && !lamp_indices.empty();
    if (both) {
        history().seal();
        history().begin("Mirror");
    }
    const std::vector<std::string> made = edit_->mirror(ids, lamps());
    const std::vector<std::size_t> made_lamps = edit_->mirror_lamps(lamp_indices);
    if (both) {
        history().end();
    }
    if (!made.empty() || !made_lamps.empty()) {
        selection_.clear();
        for (const std::string& id : made) {
            selection_.push_back({light_index(id) ? Kind::Light : Kind::Beacon, id});
        }
        for (const std::size_t at : made_lamps) {
            selection_.push_back(lamp_pick(at));
        }
        picked_ = anchor_ = selection_.back();
    }
}

void LightTools::take_over_lamp(std::uint32_t id) {
    std::vector<model::Light> one;
    for (const model::Light& lamp : lamps()) {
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

// --- Groups and patterns -----------------------------------------------------------------------

std::vector<std::string> LightTools::pattern_lights() const {
    std::vector<std::string> ids;
    const auto add = [&](const std::string& id) {
        if (light_index(id) && std::find(ids.begin(), ids.end(), id) == ids.end()) {
            ids.push_back(id);
        }
    };
    for (const std::string& id : selected_ids()) {
        add(id);
    }
    if (!ids.empty() || !selected_lamps().empty()) {
        return ids;
    }
    // None selected: those of the group it goes into, else all.
    if (const auto g = group_index(new_pattern_group())) {
        for (const std::string& id : setup().groups[*g].lights) {
            add(id);
        }
    }
    if (ids.empty()) {
        std::for_each(setup().lights.begin(), setup().lights.end(), [&](const auto& l) { add(l.id); });
    }
    return ids;
}

std::string LightTools::new_pattern_group() const {
    return pattern_group_.empty() ? free_group_name() : pattern_group_ == "-" ? std::string() : pattern_group_;
}

void LightTools::add_pattern(editor::PatternPreset preset) {
    const std::string group = new_pattern_group();
    std::vector<std::string> ids = pattern_lights();
    history().seal();
    history().begin("New pattern");
    // Selected lamps become lights: only those can be in a pattern.
    std::vector<std::uint32_t> numbers;
    for (const std::size_t at : selected_lamps()) {
        numbers.push_back(lamps()[at].id);
    }
    if (!numbers.empty()) {
        const auto listed = [&](std::uint32_t id) {
            return std::find(numbers.begin(), numbers.end(), id) != numbers.end();
        };
        std::vector<model::Light> these;
        std::copy_if(lamps().begin(), lamps().end(), std::back_inserter(these),
                     [&](const model::Light& l) { return listed(l.id); });
        edit_->take_over(these);
        for (const model::SetupLight& l : setup().lights) {
            if (std::any_of(l.legacy.begin(), l.legacy.end(), listed) &&
                std::find(ids.begin(), ids.end(), l.id) == ids.end()) {
                ids.push_back(l.id);
            }
        }
    }
    const auto at = edit_->make_pattern(preset, ids, group);
    history().end();
    if (!at) {
        log_.add("no room for another pattern");
        return;
    }
    if (!group.empty() && std::find(groups_on_.begin(), groups_on_.end(), group) == groups_on_.end()) {
        groups_on_.push_back(group);
    }
    shown_pattern_ = setup().patterns[*at].id;
    select(Kind::Pattern, shown_pattern_);
}

void LightTools::add_group(const char* name) {
    if (const auto at = edit_->add_group(name, selected_ids())) {
        const std::string made = setup().groups[*at].name;
        groups_on_.push_back(made);
        select(Kind::Group, made);
    }
}

// --- Preview -----------------------------------------------------------------------------------

void LightTools::refresh_preview() {
    if (preview_ && preview_revision_ == document_->revision()) {
        return;
    }
    preview_revision_ = document_->revision();
    // What the viewer would read from the saved file.
    auto parsed = codec::native::read_light_setup(codec::native::write_light_setup(setup()));
    // Rebuild mounted setups too. Links may change without changing the property tree.
    if (vehicle_ || assembled_ || (prototype_->light_setup && !prototype_->light_setup->surfaces.empty())) {
        assemble(parsed ? std::move(parsed->setup) : model::LightSetup{});
    }
    for (const auto slot : view_.model_slots()) view_.scene().instances.set_mesh_light(slot, true, 0);
    auto copy = std::make_shared<viewer::Prototype>(assembled_ ? *assembled_ : *prototype_);
    if (!assembled_) copy->light_setup.reset();
    // The document's lamps are the prototype's own; those of its parts stay as they are.
    bool replaced = false;
    for (assets::PrototypeLights& set : copy->lights) {
        if (set.own) {
            set.lights = lamps();
            replaced = true;
        }
    }
    if (!replaced && !lamps().empty()) {
        copy->lights.insert(copy->lights.begin(), assets::PrototypeLights{lamps(), Mat4{}, true});
    }
    if (parsed && !assembled_) {
        copy->light_setup = std::make_shared<const model::LightSetup>(std::move(parsed->setup));
    }
    preview_.emplace();
    preview_prototype_ = std::move(copy);
}

void LightTools::light(render::FrameParams& params, float aspect, std::uint32_t height, double time,
                       double dt) {
    refresh_preview();
    viewer::ViewLights& shown = *preview_;
    std::string forced;
    for (const auto& [on, name] : {std::pair{switch_blue_, "blue"},
                                   {head_, "head"},
                                   {brake_, "brake"},
                                   {special_, "special"},
                                   {left_, "left"},
                                   {right_, "right"},
                                   {traffic_green_, "green"},
                                   {traffic_yellow_, "yellow"},
                                   {traffic_red_, "red"}}) {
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
    shown.add(*preview_prototype_, Mat4{}, {}, false, false,
              viewer::ViewLights::MeshInstances{scene.instances, 0, view_.model_slots()});
    shown.end();
    params.object_lights = shown.frame();
    if (params.object_lights) {
        params.vehicle_shadows = shown.vehicle_shadows(scene.instances, scene.camera.pivot, false);
    }
    params.bloom = 1;
}

// --- Viewport ----------------------------------------------------------------------------------

std::string LightTools::hint() const {
    if (modal_) {
        return modal_->status(motion_) + " · Enter: confirm · Esc: cancel";
    }
    if (placing_ == Placing::Fire) {
        return "Click the model to place the fire source · Right-click or Esc to cancel";
    }
    if (vehicle_) {
        if (place_part_) {
            return "Click the model to place · G move · R rotate · S scale · Right-click to stop";
        }
        return part_group_.empty() && !marker_selected_ ? "Select a part in the list or click its handle."
                                   : "Drag arrows · G move · R rotate · S scale · Shift+D duplicate";
    }
    if (placing_ == Placing::Light) {
        return "Click: light · Right: stop";
    }
    if (placing_ == Placing::Lamp) {
        return "Click: " + std::string(lamp_presets()[lamp_preset_].name) + " · Shift: keep placing · Right: stop";
    }
    if (placing_ == Placing::Beacon) {
        return "Click: beacon · Right: stop";
    }
    if (placing_ == Placing::Polygon) {
        return points_.empty() ? "Drag: rectangle · Click: corners" : "Click corners · Enter: done · Backspace: undo";
    }
    if (editing()) {
        return "Edit mode · " + std::to_string(points_on_.size()) + "/" +
               std::to_string(editor::all_points(shapes()).size()) + " corners · Tab: done";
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
    prune_selection();
    if (!vehicle_ && !io.WantTextInput) { // Tab is edit mode's, not the way to the next field
        ImGui::SetKeyOwner(ImGuiKey_Tab, ImGui::GetID("edit_mode"));
    }
    const auto snapping = io.KeyCtrl ? editor::Snapping{5, 0.0872665f, 0.1f} : editor::Snapping{};
    if (modal_) {
        ModalInput input = modal_input(*modal_);
        if (release_confirms_ && input == ModalInput::Running && !io.MouseDown[ImGuiMouseButton_Left]) {
            input = ModalInput::Confirm;
        }
        if (input == ModalInput::Cancel) {
            end_modal(false);
        } else {
            motion_ = modal_->motion(view, mouse_, snapping);
            apply_modal(motion_);
            if (input == ModalInput::Confirm) {
                end_modal(true);
            }
        }
        if (io.MouseDown[ImGuiMouseButton_Left]) {
            owns_left_ = true; // the confirming click selects nothing
        }
        return;
    }
    if (placing_ == Placing::Fire) {
        fire_hit_.reset();
        if (right_clicked || !show_model_ || !part_group_.empty() ||
            fire_placement_.revision != document_->revision()) {
            placing_ = Placing::None;
        } else if (hovered && !io.KeyAlt) {
            fire_hit_ = view_.model_hit(mouse_, size);
            if (clicked && fire_hit_) {
                fire_placement_.apply(*document_, history(), *fire_hit_);
                placing_ = Placing::None;
            }
        }
        return;
    }
    if (!vehicle_) {
        context_menu();
        shape_menu();
    }
    if (placing_ == Placing::Polygon && !io.WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) {
            finish_polygon();
        }
    }
    if (drag_) {
        if (vehicle_ && (ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsMouseClicked(1))) {
            finish_part(false);
            drag_.reset();
            return;
        }
        if (io.MouseDown[ImGuiMouseButton_Left]) {
            // Not before the pointer has moved: a light tap on a handle must not nudge anything.
            if (io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] >= 16) {
                const auto movement = drag_->motion(view, mouse_, snapping);
                if (vehicle_) {
                    preview_part(movement);
                } else {
                    apply_motion(movement, drag_start_, editing() ? "Move corners" : "Move lights");
                }
            }
        } else {
            if (vehicle_) {
                finish_part(true);
            }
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
        } else if (placing_ == Placing::Polygon) {
            place_polygon(view, pressed && !io.KeyAlt, clicked);
        } else if (clicked) {
            if (const auto hit = view_.model_hit(mouse_, size)) {
                // A little out of the surface, towards the camera; a beacon stands on it.
                const editor::Ray ray = editor::view_ray(view, mouse_);
                if (placing_ == Placing::Light) {
                    add_light_at(*hit - ray.direction * 2.0f);
                } else if (placing_ == Placing::Lamp) {
                    add_lamp_at(*hit - ray.direction * 2.0f, lamp_presets()[lamp_preset_].lamp);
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
    if (at && active_tool() != editor::Tool::Select) {
        gizmo = part_gizmo(view, *at);
        if (hovered && !place_part_ && (!vehicle_ || handles_)) {
            hover_ = editor::pick_handle(view, gizmo, active_tool(), mouse_, 14 * ImGui::GetFontSize() / 16);
            if (editing() && hover_ != editor::Handle::None) { // a corner is not hidden by the arrows over it
                const auto hit = editor::pick_shape(view, shapes(), mouse_, 9 * ImGui::GetFontSize() / 16);
                if (hit && hit->kind == editor::ShapeHit::Kind::Point) {
                    hover_ = editor::Handle::None;
                }
            }
        }
    }
    if (pressed && !io.KeyAlt && hover_ != editor::Handle::None) {
        if (vehicle_) {
            history().seal();
            drag_gesture_ = edit_->new_gesture();
        } else if (!begin_motion()) {
            return;
        }
        owns_left_ = true;
        drag_.emplace(view, gizmo, active_tool(), hover_, mouse_);
        drag_start_ = *at;
        return;
    }
    if (vehicle_) {
        vehicle_viewport(from, size);
        return;
    }
    if (editing()) {
        shape_viewport(view, hovered, pressed && !io.KeyAlt && handles_, right_clicked && handles_);
        return;
    }
    // Every dot that can be picked, with where it is.
    const auto dots = [&](const auto& each) {
        for (std::size_t i = 0; i < lamps().size(); ++i) {
            if (!taken(lamps()[i].id) ) {
                each(editor::lamp_place(setup(), lamps(), i), lamp_pick(i));
            }
        }
        for (const model::SetupLight& l : setup().lights) {
            if (const auto p = light_position(l)) {
                each(*p, Pick{Kind::Light, l.id});
            }
        }
        for (const model::Beacon& b : setup().beacons) {
            each(b.position, Pick{Kind::Beacon, b.id});
        }
    };
    const auto nearest = [&] {
        float best = 14 * ImGui::GetFontSize() / 16;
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
        dots(try_dot);
        return found;
    };

    if (right_clicked && handles_) {
        if (const auto found = nearest()) {
            if (!selected(*found)) {
                select_one(*found);
            }
            ImGui::OpenPopup("light_menu");
        }
    }
    // On the selected light's shapes: a click keeps it, a double click edits them.
    const auto over_shapes = [&] {
        const Pick owner = shape_owner();
        return owner.kind != Kind::None &&
               editor::pick_shape(view, shapes_of(owner), mouse_, 8 * ImGui::GetFontSize() / 16).has_value();
    };
    if (pressed && !io.KeyAlt && handles_ && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        const auto found = nearest();
        const Pick owner = shape_owner();
        if (owner.kind != Kind::None && (found ? *found == owner : over_shapes())) {
            owns_left_ = true;
            enter_shapes(owner);
            return;
        }
    }
    // A drag selects what its box holds; with Alt it turns the camera instead.
    if (pressed && !io.KeyAlt && handles_) {
        owns_left_ = true;
        box_ = mouse_;
        return;
    }
    if (!box_ || io.MouseDown[ImGuiMouseButton_Left]) {
        return;
    }
    const Vec2 began = *box_;
    box_.reset();
    const bool toggle = io.KeyCtrl, range = io.KeyShift;
    if (owned && (std::abs(mouse_.x - began.x) > 4 || std::abs(mouse_.y - began.y) > 4)) {
        if (!toggle && !range) {
            clear_selection();
        }
        dots([&](Vec3 position, const Pick& pick) {
            const auto p = editor::project(view, position);
            if (p && p->x >= std::min(began.x, mouse_.x) && p->x <= std::max(began.x, mouse_.x) &&
                p->y >= std::min(began.y, mouse_.y) && p->y <= std::max(began.y, mouse_.y) &&
                !selected(pick)) {
                selection_.push_back(pick);
            }
        });
        picked_ = selection_.empty() ? Pick{} : selection_.back();
        anchor_ = picked_;
        return;
    }
    if (const auto found = nearest()) {
        click(*found, toggle || range, false);
    } else if (!toggle && !range && !over_shapes()) {
        clear_selection();
    }
}

void LightTools::draw(ImDrawList& draw, Vec2 from, Vec2 size, double time) {
    if (vehicle_) {
        vehicle_draw(draw, from, size);
        return;
    }
    size_ = size;
    const editor::PickView view = view_.view(size);
    const float r = ImGui::GetFontSize() * 0.3f;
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
        draw_shapes(draw, from, view);
        for (std::size_t i = 0; i < lamps().size(); ++i) {
            const bool picked = selected(lamp_pick(i));
            const auto p = editor::project(view, editor::lamp_place(setup(), lamps(), i));
            // A lamp a light has taken over is shown only while it is the one being moved.
            if (p && (picked || (!editing() && !taken(lamps()[i].id)))) {
                draw.AddCircle(point(*p), r, picked ? kSelected : IM_COL32(200, 200, 200, 170), 0,
                               picked ? 2.5f : 1.0f);
                ui_mark_at("lamp." + std::to_string(lamps()[i].id), from.x + p->x, from.y + p->y);
            }
        }
        for (const model::SetupLight& l : setup().lights) {
            const auto at = light_position(l);
            const auto p = at ? editor::project(view, *at) : std::nullopt;
            if (!p) {
                continue;
            }
            const bool picked = selected({Kind::Light, l.id});
            if (editing() && !picked) {
                draw.AddCircleFilled(point(*p), r * 0.6f, color_of(l.color, 90)); // not to be clicked now
                continue;
            }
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
            if (!p || editing()) {
                continue;
            }
            const bool picked = selected({Kind::Beacon, b.id});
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

    if (box_ && (std::abs(mouse_.x - box_->x) > 4 || std::abs(mouse_.y - box_->y) > 4)) {
        const ImVec2 a(from.x + box_->x, from.y + box_->y), b(from.x + mouse_.x, from.y + mouse_.y);
        draw.AddRectFilled(a, b, IM_COL32(255, 210, 40, 30));
        draw.AddRect(a, b, kSelected);
    }

    draw_handles(draw, from, view);
    draw.PopClipRect();
}

void LightTools::draw_handles(ImDrawList& draw, Vec2 from, const editor::PickView& view) const {
    if (modal_) {
        draw_modal_axes(draw, from, view, *modal_);
    } else if (const auto at = pivot(); at && placing_ == Placing::None && !place_part_ &&
                                        active_tool() != editor::Tool::Select) {
        draw_transform_gizmo(draw, from, view, part_gizmo(view, *at), active_tool(),
                             drag_ ? drag_->handle() : hover_);
    }
}

// --- Commands ----------------------------------------------------------------------------------

bool LightTools::can(Action action) const {
    if (placing_ == Placing::Fire && action == Action::Deselect) return true;
    if (vehicle_) {
        return selected_part() && (action == Action::Delete || action == Action::Duplicate ||
                                   action == Action::Deselect || action == Action::DuplicateGrab ||
                                   action == Action::ModalGrab || action == Action::ModalRotate ||
                                   action == Action::ModalScale);
    }
    if (editing()) {
        return can_shape(action);
    }
    switch (action) {
    case Action::EditShapes:
        return shape_owner().kind != Kind::None;
    case Action::Extrude:
    case Action::Subdivide:
    case Action::Flatten:
    case Action::DropToSurface:
        return false;
    case Action::Delete:
        return picked_.kind != Kind::None;
    case Action::Duplicate:
    case Action::DuplicateGrab:
    case Action::Mirror:
        return !selected_ids().empty() || !selected_lamps().empty();
    case Action::Cut:
    case Action::Copy:
        return !selected_ids().empty();
    case Action::ModalGrab:
    case Action::ModalRotate:
    case Action::ModalScale:
        return pivot().has_value();
    case Action::Hide:
    case Action::UnhideAll:
        return false;
    case Action::Paste:
        return !clip_->empty();
    default:
        return true;
    }
}

bool LightTools::run(Action action) {
    if (placing_ == Placing::Fire && action == Action::Deselect) {
        placing_ = Placing::None;
        return true;
    }
    if (modal()) {
        return true;
    }
    if (vehicle_) {
        if (transform_action(action, part_tool_, part_local_)) {
            place_part_ = false;
            return true;
        }
        switch (action) {
        case Action::ModalGrab:
        case Action::ModalRotate:
        case Action::ModalScale:
        case Action::DuplicateGrab:
        case Action::Undo:
        case Action::Redo:
        case Action::FrameSelection:
            break;
        default:
            return vehicle_action(action);
        }
    }
    prune_selection();
    if (editing() && placing_ == Placing::None && shape_action(action)) {
        return true;
    }
    if (!vehicle_ && action != Action::LocalSpace) {
        bool unused = false;
        if (transform_action(action, light_tool_, unused)) {
            return true;
        }
    }
    switch (action) {
    case Action::EditShapes:
        if (const Pick owner = shape_owner(); !vehicle_ && placing_ == Placing::None && owner.kind != Kind::None) {
            enter_shapes(owner);
        }
        return true;
    case Action::ModalGrab:
        start_modal(editor::ModalKind::Grab, false);
        return true;
    case Action::ModalRotate:
        start_modal(editor::ModalKind::Rotate, false);
        return true;
    case Action::ModalScale:
        start_modal(editor::ModalKind::Scale, false);
        return true;
    case Action::DuplicateGrab:
        start_modal(editor::ModalKind::Grab, true);
        return true;
    case Action::Hide:
    case Action::UnhideAll:
        return false;
    case Action::Undo:
        history().undo();
        prune_selection();
        return true;
    case Action::Redo:
        history().redo();
        prune_selection();
        return true;
    case Action::Delete:
        if (placing_ == Placing::Polygon) { // Backspace takes the last corner back
            if (!points_.empty()) {
                points_.pop_back();
            }
            return true;
        }
        remove_picked();
        return true;
    case Action::Copy:
        copy_selected(*clip_);
        return true;
    case Action::Cut:
        if (const auto ids = selected_ids(); !ids.empty()) {
            copy_selected(*clip_);
            edit_->remove(ids);
            clear_selection();
        }
        return true;
    case Action::Paste:
        paste(*clip_, "Paste lights");
        return true;
    case Action::Duplicate: {
        history().seal();
        history().begin("Duplicate");
        duplicate_selected(true);
        history().end();
        return true;
    }
    case Action::Mirror:
        mirror_picked();
        return true;
    case Action::SelectAll:
        select_all();
        return true;
    case Action::Deselect:
        if (placing_ != Placing::None) {
            placing_ = Placing::None;
            points_.clear();
            rect_from_.reset();
        } else {
            clear_selection();
        }
        return true;
    case Action::FrameSelection:
        if (const auto at = pivot()) {
            view_.scene().camera.pivot = *at;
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
