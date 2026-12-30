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

#include <algorithm>
#include <cctype>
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

std::optional<std::size_t> LightTools::shown_light() const {
    if (selection_.size() > 1) {
        return std::nullopt;
    }
    return picked_.kind == Kind::Light || picked_.kind == Kind::Polygon || picked_.kind == Kind::Quad
               ? light_index(picked_.name)
               : std::nullopt;
}

// --- Selection ---------------------------------------------------------------------------------

bool LightTools::selected(const Pick& pick) const {
    return std::find(selection_.begin(), selection_.end(), pick) != selection_.end();
}

std::vector<std::size_t> LightTools::selected_lamps() const {
    std::vector<std::size_t> places;
    for (const Pick& p : selection_) {
        if (p.kind == Kind::Lamp && p.at < lamps().size() && !taken(p.lamp)) {
            places.push_back(p.at);
        }
    }
    return places;
}

void LightTools::select_one(const Pick& pick) {
    picked_ = pick;
    anchor_ = pick;
    selection_.clear();
    if (pick.kind == Kind::Light || pick.kind == Kind::Beacon || pick.kind == Kind::Lamp) {
        selection_.push_back(pick);
    } else if (pick.kind == Kind::Polygon || pick.kind == Kind::Quad) {
        selection_.push_back({Kind::Light, pick.name});
    }
}

void LightTools::select(Kind kind, const std::string& name) {
    select_one({kind, name});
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
    if (vehicle_) {
        return part_pivot();
    }
    // Several: the middle of the lights and beacons among them.
    if (selection_.size() > 1) {
        Vec3 sum{};
        float n = 0;
        for (const std::string& id : selected_ids()) {
            std::optional<Vec3> place;
            if (const auto i = light_index(id)) {
                place = light_position(setup().lights[*i]);
            } else if (const auto b = beacon_index(id)) {
                place = setup().beacons[*b].position;
            }
            if (place) {
                sum = sum + *place;
                n += 1;
            }
        }
        return n == 0 ? std::nullopt : std::optional<Vec3>(sum * (1 / n));
    }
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
    } else if (picked_.kind == Kind::Lamp && picked_.at < lamps().size()) {
        return editor::lamp_place(setup(), lamps(), picked_.at);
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
    if (!drag_places_.empty()) { // several: each by as much as the middle moved
        const Vec3 by = position - drag_start_;
        const auto moved = [&](const std::string& id) {
            for (const auto& [name, place] : drag_places_) {
                if (name == id) {
                    const Vec3 p = place + by;
                    return std::optional<Vec3>(Vec3{round(p.x), round(p.y), round(p.z)});
                }
            }
            return std::optional<Vec3>();
        };
        edit_->change(
            selected_ids(),
            [&](model::SetupLight& l) {
                if (const auto p = moved(l.id)) {
                    l.position = p;
                }
            },
            [&](model::Beacon& b) {
                if (const auto p = moved(b.id)) {
                    b.position = *p;
                }
            },
            "Move lights", gesture);
    } else if (picked_.kind == Kind::Beacon) {
        if (const auto i = beacon_index(picked_.name)) {
            model::Beacon beacon = setup().beacons[*i];
            beacon.position = position;
            edit_->set_beacon(*i, std::move(beacon), gesture);
        }
    } else if (picked_.kind == Kind::Lamp && picked_.at < lamps().size()) {
        const std::size_t at = picked_.at;
        const Vec3 by = position - editor::lamp_place(setup(), lamps(), at);
        edit_->change_lamps(
            std::span(&at, 1),
            [&](model::Light& lamp) {
                lamp.position = lamp.position + by;
                for (model::LitPolygon& polygon : lamp.polygons) {
                    for (Vec3& v : polygon.points) {
                        v = v + by;
                    }
                }
                if (lamp.glow) {
                    for (Vec3& v : lamp.glow->corners) {
                        v = v + by;
                    }
                }
            },
            "Move lamp", gesture);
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
        editor::LightClip copy;
        copy_selected(copy);
        if (copy.empty()) {
            return;
        }
        history().seal();
        history().begin("Duplicate lights");
        paste(copy, "Duplicate lights", true);
    }
    const auto at = pivot();
    const bool shape = picked_.kind == Kind::Polygon || picked_.kind == Kind::Quad;
    const bool lamp = selected_ids().empty() && picked_.kind == Kind::Lamp && picked_.at < lamps().size();
    if (!at || (lamp && kind != editor::ModalKind::Grab)) {
        if (at) {
            log_.add("a lamp can be moved; use it in patterns to turn or scale it");
        }
        if (duplicate) {
            history().end();
        }
        return;
    }
    modal_lights_.clear();
    modal_beacons_.clear();
    if (shape) {
        if (const auto i = shown_light()) {
            modal_lights_.emplace_back(setup().lights[*i], *at);
        }
    } else {
        for (const std::string& id : selected_ids()) {
            if (const auto i = light_index(id)) {
                if (const auto p = light_position(setup().lights[*i])) {
                    modal_lights_.emplace_back(setup().lights[*i], *p);
                }
            } else if (const auto b = beacon_index(id)) {
                modal_beacons_.push_back(setup().beacons[*b]);
            }
        }
    }
    duplicating_ = duplicate;
    history().seal();
    modal_steps_ = history().position();
    drag_gesture_ = edit_->new_gesture();
    drag_places_.clear();
    const bool hovered = mouse_.x >= 0 && mouse_.y >= 0 && mouse_.x < size_.x && mouse_.y < size_.y;
    Mat3 axes;
    if (vehicle_ && part_local_) {
        axes = transform_axes(assets::child_rotation(*selected_part()));
    }
    modal_.emplace(kind, *at, axes, vehicle_ || hovered ? mouse_ : Vec2{size_.x / 2, size_.y / 2});
    if (vehicle_) {
        modal_->set_units_per_metre(model::kUnitsPerMetre);
    }
    motion_ = {};
}

void LightTools::apply_modal(const editor::Motion& m) {
    if (vehicle_) {
        preview_part(m);
        return;
    }
    constexpr float kPi = 3.14159265f;
    const Vec3 pivot = modal_->pivot();
    const Mat3 turn = editor::rotation_about(m.axis, m.angle);
    const auto point = [&](Vec3 p) {
        if (m.none()) {
            return p;
        }
        Vec3 d{(p.x - pivot.x) * m.factors.x, (p.y - pivot.y) * m.factors.y, (p.z - pivot.z) * m.factors.z};
        d = editor::multiply(turn, d);
        const auto round = [](float v) { return std::round(v * 10) / 10; };
        return Vec3{round(pivot.x + d.x + m.move.x), round(pivot.y + d.y + m.move.y),
                    round(pivot.z + d.z + m.move.z)};
    };
    if (picked_.kind == Kind::Polygon || picked_.kind == Kind::Quad) {
        const auto i = shown_light();
        if (!i || modal_lights_.empty()) {
            return;
        }
        model::SetupLight light = modal_lights_.front().first;
        const auto apply = [&](auto& points) {
            for (std::size_t k = 0; k < points.size(); ++k) {
                if (picked_.point < 0 || static_cast<std::size_t>(picked_.point) == k) {
                    // A single point has nothing to turn about but itself: it only moves.
                    points[k] = point(points[k]);
                }
            }
        };
        if (picked_.kind == Kind::Polygon && picked_.at < light.polygons.size()) {
            apply(light.polygons[picked_.at].points);
        } else if (picked_.kind == Kind::Quad && light.glow) {
            apply(light.glow->corners);
        }
        edit_->set_light(*i, std::move(light), drag_gesture_);
        return;
    }
    if (modal_lights_.empty() && modal_beacons_.empty()) { // a legacy lamp: a grab only
        if (!m.none() || history().position() > modal_steps_) {
            set_position(point(pivot), drag_gesture_);
        }
        return;
    }
    edit_->change(
        selected_ids(),
        [&](model::SetupLight& l) {
            for (const auto& [was, place] : modal_lights_) {
                if (was.id != l.id) {
                    continue;
                }
                l = was;
                if (const Vec3 to = point(place); !(to == place)) {
                    l.position = to;
                }
                if (m.angle != 0 && l.direction) {
                    l.direction = editor::multiply(turn, *l.direction);
                }
            }
        },
        [&](model::Beacon& b) {
            for (const model::Beacon& was : modal_beacons_) {
                if (was.id != b.id) {
                    continue;
                }
                b = was;
                b.position = point(was.position);
                // Its angles are from the front, about the vertical.
                if (m.angle != 0 && std::abs(m.axis.z) > 0.99f) {
                    const float degrees = m.angle * 180 / kPi * (m.axis.z < 0 ? -1.0f : 1.0f);
                    b.start += degrees;
                    if (b.angle) {
                        *b.angle += degrees;
                    }
                    if (b.sweep) {
                        (*b.sweep)[0] += degrees;
                        (*b.sweep)[1] += degrees;
                    }
                }
            }
        },
        modal_->kind() == editor::ModalKind::Grab     ? "Move lights"
        : modal_->kind() == editor::ModalKind::Rotate ? "Rotate lights"
                                                      : "Scale lights",
        drag_gesture_);
}

void LightTools::end_modal(bool keep) {
    if (!modal_) {
        return;
    }
    if (vehicle_) {
        finish_part(keep);
        if (duplicating_) {
            history().end();
            duplicating_ = false;
        }
    } else if (duplicating_) {
        if (!keep) {
            apply_modal({}); // the copies back where they were made
        }
        history().end();
        duplicating_ = false;
    } else if (history().position() > modal_steps_ && (!keep || motion_.none())) {
        history().seal();
        if (history().undo()) {
            history().discard_redo();
        }
    }
    history().seal();
    modal_.reset();
    modal_lights_.clear();
    modal_beacons_.clear();
    prune_selection();
}

void LightTools::finish_polygon() {
    const auto i = light_index(points_light_);
    if (i && points_.size() >= 3) {
        model::LitPolygon polygon;
        polygon.points = points_;
        polygon.color = setup().lights[*i].color.value_or(model::Color8{40, 90, 255, 255});
        if (edit_->add_polygon(*i, std::move(polygon), lamps())) {
            select_one({Kind::Polygon, points_light_, 0, setup().lights[*i].polygons.size() - 1});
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
    edit_->own_surfaces(i, lamps());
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
    select_one({Kind::Quad, setup().lights[i].id});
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
    const std::vector<std::string> made = edit_->mirror(selected_ids(), lamps());
    if (!made.empty()) {
        select_ids(made);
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

// --- Preview -----------------------------------------------------------------------------------

void LightTools::refresh_preview() {
    if (preview_ && preview_revision_ == document_->revision()) {
        return;
    }
    preview_revision_ = document_->revision();
    // What the viewer would read from the saved file.
    auto parsed = codec::native::read_light_setup(codec::native::write_light_setup(setup()));
    if ((vehicle_ || assembled_) && (!shown_tree_ || *shown_tree_ != document_->definition().tree)) {
        assemble();
    }
    auto copy = std::make_shared<viewer::Prototype>(assembled_ ? *assembled_ : *prototype_);
    copy->light_setup.reset();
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
    if (parsed) {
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
    shown.add(*preview_prototype_, Mat4{});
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
    if (placing_ == Placing::Beacon) {
        return "Click: beacon · Right: stop";
    }
    if (placing_ == Placing::Polygon) {
        return "Click corners · Enter: done";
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
    const auto snapping = io.KeyCtrl ? editor::Snapping{5, 0.0872665f, 0.1f} : editor::Snapping{};
    if (modal_) {
        const ModalInput input = modal_input(*modal_);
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
    }
    if (placing_ == Placing::Polygon && !io.WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_Enter)) {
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
                    set_position(drag_start_ + movement.move, drag_gesture_);
                }
            }
        } else {
            if (vehicle_) {
                finish_part(true);
            }
            drag_.reset();
            drag_places_.clear();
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
    if (at && active_tool() != editor::Tool::Select) {
        gizmo = part_gizmo(view, *at);
        if (hovered && !place_part_ && (!vehicle_ || handles_)) {
            hover_ = editor::pick_handle(view, gizmo, active_tool(), mouse_, 14 * ImGui::GetFontSize() / 16);
        }
    }
    if (pressed && !io.KeyAlt && hover_ != editor::Handle::None) {
        owns_left_ = true;
        drag_.emplace(view, gizmo, active_tool(), hover_, mouse_);
        drag_start_ = *at;
        drag_places_.clear();
        if (selection_.size() > 1) {
            for (const std::string& id : selected_ids()) {
                if (const auto i = light_index(id)) {
                    if (const auto p = light_position(setup().lights[*i])) {
                        drag_places_.emplace_back(id, *p);
                    }
                } else if (const auto b = beacon_index(id)) {
                    drag_places_.emplace_back(id, setup().beacons[*b].position);
                }
            }
        }
        history().seal();
        drag_gesture_ = edit_->new_gesture();
        return;
    }
    if (vehicle_) {
        vehicle_viewport(from, size);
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
    const auto nearest = [&](bool shapes) {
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
        // The corners and middles of the selected light's own shapes come first: they are small.
        if (const auto i = shown_light(); shapes && i) {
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
        dots(try_dot);
        return found;
    };

    if (right_clicked && handles_) {
        if (const auto found = nearest(false)) {
            if (!selected(*found)) {
                select_one(*found);
            }
            ImGui::OpenPopup("light_menu");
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
    if (const auto found = nearest(true)) {
        if (found->kind == Kind::Polygon || found->kind == Kind::Quad) {
            select_one(*found);
        } else {
            click(*found, toggle || range, false);
        }
    } else if (!toggle && !range) {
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
            for (const model::Light& lamp : lamps()) {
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
        for (std::size_t i = 0; i < lamps().size(); ++i) {
            const bool picked = selected(lamp_pick(i));
            const auto p = editor::project(view, editor::lamp_place(setup(), lamps(), i));
            // A lamp a light has taken over is shown only while it is the one being moved.
            if (p && (picked || (!taken(lamps()[i].id) ))) {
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
    switch (action) {
    case Action::Delete:
        return picked_.kind != Kind::None;
    case Action::Cut:
    case Action::Copy:
    case Action::Duplicate:
    case Action::DuplicateGrab:
    case Action::Mirror:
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
    switch (action) {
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
        editor::LightClip copy;
        copy_selected(copy);
        paste(copy, "Duplicate lights");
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
