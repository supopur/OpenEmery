#include "map_view.hpp"

#include "oe/roads/expand.hpp"

#include "oe/codec/legacy/asset_refs.hpp"
#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/editor/map_files.hpp"
#include "oe/render/ground_paint.hpp"
#include "oe/render/math.hpp"
#include "oe/server/map_source.hpp"
#include "oe/vfs/path.hpp"
#include "oe/render/terrain.hpp"
#include "oe/render/water.hpp"
#include "oe/render/texture_decode.hpp"

#include "imgui.h"

#include <algorithm>
#include <set>
#include <chrono>
#include <cmath>
#include <thread>
#include <utility>

namespace oe::editor_app {
namespace {

using editor::MapLayer;
using render::operator+;
using render::operator-;
using render::operator*;

// Half the size of what is picked in place of an object that fills no room.
constexpr float kMarker = 30;
// Up to this many dragged objects keep their shadows while they move.
constexpr std::size_t kFewDragged = 500;
// More selected than this, and the rest get one box around them all instead of one each.
constexpr std::size_t kBoxes = 400;

unsigned loader_threads() {
    return std::clamp(std::thread::hardware_concurrency(), 2u, 5u) - 1;
}

std::array<Vec3, 8> corners(const Aabb& box, const Mat4& world) {
    std::array<Vec3, 8> out;
    for (int i = 0; i < 8; ++i) {
        out[static_cast<std::size_t>(i)] =
            render::transform_point(world, {(i & 1) ? box.max.x : box.min.x, (i & 2) ? box.max.y : box.min.y,
                                            (i & 4) ? box.max.z : box.min.z});
    }
    return out;
}

Aabb empty_box() {
    return {{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
}

void merge(Aabb& into, Vec3 p) {
    into.min = {std::min(into.min.x, p.x), std::min(into.min.y, p.y), std::min(into.min.z, p.z)};
    into.max = {std::max(into.max.x, p.x), std::max(into.max.y, p.y), std::max(into.max.z, p.z)};
}

Aabb around(const Vec3* points, std::size_t count) {
    Aabb box = empty_box();
    for (std::size_t i = 0; i < count; ++i) {
        merge(box, points[i]);
    }
    return box;
}

Aabb marker_box(Vec3 p) {
    return {{p.x - kMarker, p.y - kMarker, p.z - kMarker}, {p.x + kMarker, p.y + kMarker, p.z + kMarker}};
}

ImU32 color_of(MapLayer layer) {
    switch (layer) {
    case MapLayer::Streets:
        return IM_COL32(120, 190, 255, 220);
    case MapLayer::Paths:
        return IM_COL32(120, 255, 160, 220);
    case MapLayer::Triggers:
        return IM_COL32(255, 160, 80, 220);
    case MapLayer::VirtualObjects:
        return IM_COL32(200, 150, 255, 190);
    case MapLayer::SpawnPoints:
    case MapLayer::EntryPoints:
        return IM_COL32(255, 230, 90, 230);
    case MapLayer::Cameras:
        return IM_COL32(150, 220, 255, 230);
    case MapLayer::WaitingPoints:
    case MapLayer::StoppingPoints:
        return IM_COL32(90, 230, 230, 220);
    case MapLayer::FireObjects:
        return IM_COL32(255, 90, 70, 230);
    case MapLayer::Sounds:
        return IM_COL32(230, 130, 200, 200);
    case MapLayer::Liquids:
        return IM_COL32(80, 130, 255, 200);
    default:
        return IM_COL32(210, 210, 210, 200);
    }
}

} // namespace

MapView::MapView(drivers::Renderer& renderer, const vfs::Vfs& files, std::filesystem::path spill,
                 const render::GraphicsSettings& graphics)
    : renderer_(renderer), files_(files), loader_(files, loader_threads()), assets_(renderer, loader_),
      spill_(std::move(spill)) {
    graphics_ = graphics;
    if (const auto folder = drivers::preferences_folder("materials")) {
        loader_.set_material_cache(std::filesystem::path(std::u8string(folder->begin(), folder->end())));
    }
    for (std::size_t i = 0; i < editor::kMapLayers; ++i) {
        shown_[i] = editor::is_object_layer(static_cast<MapLayer>(i));
    }
    // What the map draws itself.
    for (const MapLayer layer : {MapLayer::Liquids, MapLayer::DetailPolygons, MapLayer::Decals}) {
        shown_[static_cast<std::size_t>(layer)] = true;
    }
    viewer::ViewOptions defaults;
    defaults.shadows = graphics_.shadows.sun;
    defaults.water = graphics_.water.quality;
    scene_.apply_view_options(defaults);
}

Result<void> MapView::show_model(const std::string& path) {
    viewer::ViewOptions options;
    options.allow_empty_model = codec::legacy::asset_kind(path) == model::AssetKind::Prototype;
    options.shadows = graphics_.shadows.sun;
    options.water = graphics_.water.quality;
    options.time_of_day = 12 * 3600.0; // loads the game's daylight, so that night can be previewed
    if (auto r = viewer::load_model_view(loader_, assets_, renderer_, path, options, scene_); !r) {
        return r.error();
    }
    path_ = path;
    model_shapes_.clear();
    const auto shown = loader_.prototype(path);
    // load_model_view places the parts in order before the ground.
    for (const auto& part : shown->parts) {
        model_slots_.push_back(static_cast<render::InstanceSet::Id>(model_slots_.size()));
        if (part.initially_visible() && part.model->render.indices.size() >= 3) {
            model_shapes_.add_mesh({1}, part.model->render, part.transform);
        }
    }
    return {};
}

void MapView::preview_model(const viewer::Prototype& model, bool visible) {
    auto& instances = scene_.instances;
    model_shapes_.clear();
    Aabb bounds = empty_box();
    std::size_t i = 0;
    for (const auto& part : model.parts) {
        const auto& g = assets_.model(*part.model);
        const auto transform = part.transform * g.local;
        for (const Vec3 point : corners(g.bounds, transform))
            merge(bounds, point);
        if (i == model_slots_.size()) {
            model_slots_.push_back(instances.add(g.mesh, transform, g.bounds, g.bone_base,
                                                 render::Mobility::Dynamic, model.casts_shadow));
            instances.set_snow(model_slots_.back(), 0.0f);
        } else {
            const auto id = model_slots_[i];
            instances.replace_geometry(id, g.mesh, g.bounds, transform);
            instances.set_bone_base(id, g.bone_base);
            instances.set_casts_shadow(id, model.casts_shadow);
        }
        instances.set_visible(model_slots_[i], visible && part.initially_visible());
        if (visible && part.initially_visible() && part.model->render.indices.size() >= 3) {
            model_shapes_.add_mesh({1}, part.model->render, part.transform);
        }
        ++i;
    }
    if (bounds.min.x <= bounds.max.x)
        scene_.world_bounds = bounds;
    if (!model_slots_.empty()) {
        const auto* main = model.parts.empty() ? nullptr : model.parts.front().model.get();
        scene_.preview_animation(renderer_, assets_, main, model_slots_.front());
        if (main && main->skinned) {
            if (const auto source = main->source.lock()) {
                for (std::size_t k = 1; k < std::min(source->nodes.size(), model.parts.size()); ++k)
                    scene_.preview_animation(renderer_, assets_, main, model_slots_[k]);
            }
        }
    }
    for (; i < model_slots_.size(); ++i) {
        instances.set_visible(model_slots_[i], false);
    }
}

void MapView::pose_preview_door(const viewer::Prototype& model, std::size_t part, float openness,
                                bool opening) {
    if (part >= model.parts.size() || part >= model_slots_.size() || !model.parts[part].model ||
        model.parts[part].model->mesh.morph_animations.empty()) {
        return;
    }
    viewer::Scene::Part placed;
    placed.id = model_slots_[part];
    placed.model = model.parts[part].model.get();
    placed.morph_assets = &assets_;
    scene_.door_pose(renderer_, placed, openness, opening);
}

std::optional<Vec3> MapView::model_hit(Vec2 at, Vec2 size) const {
    const editor::Ray ray = editor::view_ray(view(size), at);
    const auto hits = model_shapes_.pick_ray(ray, {}, true);
    if (hits.empty()) {
        return std::nullopt;
    }
    return ray.origin + ray.direction * hits.front().distance;
}

Result<void> MapView::open_map(const std::string& path) {
    // Import the selected original even if a native conversion exists beside it.
    auto data = loader_.vfs().read(path);
    if (!data) {
        return data.error();
    }
    auto document = std::make_unique<editor::MapDocument>();
    if (auto result = document->read(*data); !result) {
        return result.error();
    }
    document_ = document.get();
    own_document_ = std::move(document);
    editor::CommandStack::Options history;
    history.spill_file = spill_;
    own_history_ = std::make_unique<editor::CommandStack>(*own_document_, std::move(history));
    history_ = own_history_.get();
    return show_map(path);
}

Result<void> MapView::open_native(const std::string& path, const std::filesystem::path& folder,
                                  std::optional<editor::OpenDocument::Options> options) {
    auto document = std::make_unique<editor::MapDocument>();
    editor::MapDocument* map = document.get();
    if (options) {
        options->store = editor::map_folder_store(folder);
        auto opened = editor::OpenDocument::open(std::move(document), folder / codec::native::kMapFile,
                                                 std::move(*options));
        if (!opened) {
            return opened.error();
        }
        file_ = std::move(*opened);
        path_ = path;
        return file_->recovery_available() ? Result<void>() : resume();
    } else {
        const auto files = editor::read_map_folder(folder);
        if (!files) {
            return files.error();
        }
        if (auto r = map->read(editor::pack_map_files(*files)); !r) {
            return r.error();
        }
        own_document_ = std::move(document);
        editor::CommandStack::Options history;
        history.spill_file = spill_;
        own_history_ = std::make_unique<editor::CommandStack>(*own_document_, std::move(history));
        history_ = own_history_.get();
    }
    document_ = map;
    return show_map(path);
}

Result<void> MapView::resume() {
    if (!waiting()) {
        return {};
    }
    document_ = static_cast<editor::MapDocument*>(&file_->document());
    history_ = &file_->history();
    return show_map(path_);
}

Result<void> MapView::save_as(const std::string& path, const std::filesystem::path& folder,
                              editor::OpenDocument::Options options) {
    if (file_ || !own_document_ || !document_) {
        return make_error("this map is saved already");
    }
    if (!document_->floor() && !document_->map().floor_texture.empty()) {
        // The native floor beside the .eft if there is one (D-127), else the .eft.
        if (auto floor = loader_.floor_texture(document_->map().floor_texture)) {
            document_->set_floor(std::move(*floor));
        } else if (loader_.read(document_->map().floor_texture)) {
            // Found but not readable: saving without it would lose the floor.
            return make_error(document_->map().floor_texture + ": cannot be read (see the warnings)");
        }
    }
    // It must be writable whole before anything is made.
    if (const auto files = codec::native::write_map(document_->native()); !files) {
        return files.error();
    }
    options.store = editor::map_folder_store(folder);
    auto adopted = editor::OpenDocument::adopt(own_document_, own_history_, folder / codec::native::kMapFile,
                                               std::move(options));
    if (!adopted) {
        return adopted.error();
    }
    file_ = std::move(*adopted);
    path_ = path;
    return {};
}

Result<void> MapView::show_map(const std::string& path) {
    auto stream = std::make_unique<viewer::MapStream>();
    viewer::ViewOptions options;
    options.simulated = true;
    options.shadows = graphics_.shadows.sun;
    options.water = graphics_.water.quality;
    options.editable_surfaces = true;
    const model::TerrainTexture* floor = document_->floor() ? &*document_->floor() : nullptr;
    if (auto r = stream->start(loader_, assets_, renderer_, document_->map(), path, options, scene_, floor);
        !r) {
        document_ = nullptr; // nothing of it is shown or edited
        history_ = nullptr;
        return r.error();
    }
    stream->track_all();
    stream_ = std::move(stream);
    path_ = path;
    stale_shapes_.clear();
    stale_.clear();
    overlay_.assign(document_->elements().size(), {});
    visuals_.assign(document_->elements().size(), {});
    heights_stale_ = false;
    if (auto r = renderer_.set_terrain_heights(render::build_height_texture(document_->map().terrain)); !r) {
        loader_.warn("terrain heights for water: " + r.error().message);
    }
    add_entity_shapes();
    // What reflective clothing and signs reflect (AlphaReflection).
    if (const auto t = loader_.texture("mod:Textures/alpha_spec.dds"); t && t->ok()) {
        const auto image = t->picture();
        if (auto handle = renderer_.create_texture(image, false)) {
            scene_.lighting.reflection_texture = *handle;
        }
    }
    return {};
}

// Everything but the placed objects, which get theirs as their models arrive.
void MapView::add_entity_shapes() {
    for (std::size_t i = 0; i < document_->elements().size(); ++i) {
        add_entity_shape(i);
        refresh_surface(i);
    }
}

// The outline, pick shape and prism of one entity, header element or the like, as the document has
// it now.
void MapView::add_entity_shape(std::size_t i) {
    const model::Map& map = document_->map();
    const editor::MapElement& e = document_->elements()[i];
    if (editor::is_object_layer(e.layer) || e.removed) {
        return;
    }
    Shape& shape = overlay_[i];
    const bool header = e.layer >= MapLayer::EntryPoints;
    const model::MapEntity* entity = header ? nullptr : &map.entities[e.index];
    if (header) {
        // A point, with a line one and a half metres long where it looks.
        constexpr float kArrow = 75;
        Vec3 look{};
        if (e.layer == MapLayer::EntryPoints && e.index < document_->header().entry_points.size()) {
            look = document_->header().entry_points[e.index].direction;
            const float n = std::sqrt(look.x * look.x + look.y * look.y + look.z * look.z);
            look = n > 1e-4f ? Vec3{look.x / n, look.y / n, look.z / n} : Vec3{};
        } else if (e.layer == MapLayer::Cameras) {
            const editor::HeaderState& h = document_->header();
            const model::MapCameraView* c = e.index < h.cameras.size() ? &h.cameras[e.index]
                                            : h.start                  ? &*h.start
                                                                        : nullptr;
            if (c) {
                look = model::camera_forward(c->yaw, c->pitch);
            }
        }
        shape.line = {e.position};
        if (look.x != 0 || look.y != 0 || look.z != 0) {
            shape.line.push_back({e.position.x + look.x * kArrow, e.position.y + look.y * kArrow,
                                  e.position.z + look.z * kArrow});
        }
        shapes_.add_line(e.id, shape.line, false);
        return;
    }
    using K = model::MapEntityKind;
    if (entity && entity->mesh && (entity->kind == K::Decal || entity->kind == K::DetailPolygon)) {
        // A decal's vertices are offsets from where it was placed.
        Vec3 at{};
        if (entity->kind == K::Decal && !entity->points.empty()) {
            at = entity->points[0];
        }
        auto& mesh = surface_meshes_[i];
        mesh = render::build_render_mesh(*entity->mesh);
        if (entity->kind == K::DetailPolygon && entity->area) {
            shape.line = entity->area->points; // its outline, for when it is selected or edited
            shape.closed = true;
        } else if (entity->kind == K::Decal) {
            shape.line = {e.position};
        }
        if (!mesh.indices.empty()) {
            shapes_.add_mesh(e.id, mesh, render::translation(at));
            shape.box = corners(mesh.bounds, render::translation(at));
            shape.has_box = true;
            return;
        }
    }
    if (entity && entity->area && entity->area->points.size() > 2) {
        shape.line = entity->area->points;
        shape.closed = true;
        shapes_.add_area(e.id, shape.line);
        if (entity->kind == K::Trigger || entity->kind == K::VirtualObject) {
            const float height = entity->extra.get_float("height").value_or(0);
            if (height > 0) {
                shape.top = shape.line;
                for (Vec3& p : shape.top) {
                    p.z += height;
                }
            }
        }
    } else if (entity && entity->points.size() > 1) {
        shape.line = entity->points;
        shape.closed = entity->kind == K::Path && entity->path_mode == 2;
        shapes_.add_line(e.id, shape.line, shape.closed);
    } else {
        shape.line = {e.position};
        shapes_.add_line(e.id, shape.line, false);
    }
}

// An entity was added, changed or removed: its shapes are made again.
void MapView::refresh_entity(std::size_t slot) {
    visual(slot); // room for a new one
    const editor::MapElement& e = document_->elements()[slot];
    shapes_.remove(e.id);
    shapes_.remove_lines(e.id);
    overlay_[slot] = {};
    add_entity_shape(slot);
    refresh_surface(slot);
}

void MapView::refresh_surface(std::size_t slot) {
    const auto& e = document_->elements()[slot];
    if (e.layer != MapLayer::Liquids && e.layer != MapLayer::DetailPolygons && e.layer != MapLayer::Decals) {
        return;
    }
    auto [it, fresh] = surfaces_.try_emplace(slot);
    auto& surface = it->second;
    if (!fresh) {
        surface.clear(renderer_, scene_.instances);
    }
    if (e.removed) {
        surface_meshes_.erase(slot);
        return;
    }
    const auto& map = document_->map();
    viewer::add_map_surfaces(loader_, assets_, renderer_, map, scene_.instances, scene_.notes, &surface,
                             &map.entities[e.index]);
    overlay_[slot].outline = surface.handles.empty();
    for (std::size_t i = 0; i < surface.handles.size(); ++i) {
        scene_.instances.set_visible(surface.slots[i], visible(e));
    }
}

MapView::Visual& MapView::visual(std::size_t slot) {
    if (slot >= visuals_.size()) {
        visuals_.resize(document_->elements().size());
        overlay_.resize(document_->elements().size());
    }
    return visuals_[slot];
}

bool MapView::visible(const editor::MapElement& e) const {
    return !e.removed && !e.hidden && shown(e.layer);
}

bool MapView::static_instance(const Visual& v, const viewer::Scene::Part& part) const {
    return !v.mover && !(v.prototype && v.prototype->movable) && !(part.model && part.model->skinned);
}

// Whether the object's part `i` is there: not a child the map leaves off or a burnt-only one.
bool MapView::part_drawn(const Visual& v, std::size_t i) {
    return i >= v.parts.size() || (v.parts[i].child_on && v.parts[i].burn_visible &&
           (!v.prototype || i >= v.prototype->parts.size() || v.prototype->parts[i].initially_visible()));
}

void MapView::show_parts(const Visual& v, bool visible) {
    for (std::size_t i = 0; i < v.parts.size(); ++i) {
        scene_.instances.set_visible(v.parts[i].id, visible && part_drawn(v, i));
    }
}

void MapView::set_local_box(std::size_t slot) {
    Visual& v = visuals_[slot];
    v.local = empty_box();
    if (v.prototype && v.prototype->status == assets::Prototype::Status::Ok) {
        for (std::size_t i = 0; i < v.prototype->parts.size(); ++i) {
            const auto& part = v.prototype->parts[i];
            if (part.model->render.indices.size() < 3 || !part_drawn(v, i)) {
                continue;
            }
            for (const Vec3& p : corners(part.model->render.bounds, part.transform)) {
                merge(v.local, p);
            }
        }
    }
    v.has_local = v.local.min.x <= v.local.max.x;
}

// Puts a live object's outline and pick shape where it is now.
void MapView::add_shapes(std::size_t slot) {
    const editor::MapElement& e = document_->elements()[slot];
    const Visual& v = visuals_[slot];
    Shape& shape = overlay_[slot];
    shape = {};
    if (!e.removed && !e.hidden) {
        if (v.prototype && v.has_local) {
            shape.box = corners(v.local, v.world);
        } else if (v.prototype) { // a broken prototype's placeholder
            shape.box = corners(document_->map().objects[e.index].bounds, Mat4{});
        } else {
            // Nothing to see: only the mark that is drawn (the stored bounds of an effect can cover
            // what stands there).
            shape.box = corners(marker_box(e.position), Mat4{});
            shape.line = {e.position};
        }
        shape.has_box = true;
    }
    if (!defer_shapes_) {
        add_pick_shapes(slot);
        return;
    }
    if (slot >= stale_.size()) {
        stale_.resize(visuals_.size());
    }
    shapes_wait_ = true;
    if (!stale_[slot]) {
        stale_[slot] = 1;
        stale_shapes_.push_back(static_cast<std::uint32_t>(slot));
    }
}

void MapView::add_pick_shapes(std::size_t slot) const {
    const editor::MapElement& e = document_->elements()[slot];
    const Visual& v = visuals_[slot];
    if (slot < stale_.size()) {
        stale_[slot] = 0;
    }
    shapes_.remove(e.id);
    if (e.removed || e.hidden) {
        return;
    }
    const model::MapObject& stored = document_->map().objects[e.index];
    if (v.prototype && v.has_local) {
        for (std::size_t i = 0; i < v.prototype->parts.size(); ++i) {
            const auto& part = v.prototype->parts[i];
            if (part.model->render.indices.size() >= 3 && part_drawn(v, i)) {
                shapes_.add_mesh(e.id, part.model->render, v.world * part.transform);
            }
        }
    } else {
        shapes_.add_box(e.id, v.prototype ? stored.bounds : marker_box(e.position));
    }
}

void MapView::flush_shapes(double budget_ms) const {
    const auto begin = std::chrono::steady_clock::now();
    for (std::size_t n = 1; !stale_shapes_.empty(); ++n) {
        const std::uint32_t slot = stale_shapes_.back();
        stale_shapes_.pop_back();
        if (stale_[slot]) {
            add_pick_shapes(slot);
        }
        if (n % 256 == 0 &&
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count() >
                budget_ms) {
            break;
        }
    }
}

// Instances and shapes of the objects that have arrived since the last call.
void MapView::add_placed() {
    const auto& placed = stream_->placed_objects();
    for (; placed_seen_ < placed.size(); ++placed_seen_) {
        const auto& object = placed[placed_seen_];
        const editor::MapElement* e = document_->object(object.index);
        if (!e) {
            continue;
        }
        const std::size_t slot = *document_->slot(e->id);
        Visual& v = visual(slot);
        v.parts = object.parts;
        v.mover = object.mover;
        v.world = object.world;
        v.source = document_->map().objects[object.index].prototype;
        v.children = document_->map().objects[object.index].children;
        v.path = viewer::asset_key(v.source);
        if (object.prototype) {
            auto& known = loaded_prototypes_[v.path];
            if (!known) {
                known = loader_.prototype(object.prototype->path); // cached: no loading
            }
            v.prototype = known;
        }
        set_local_box(slot);
        add_shapes(slot);
        if (v.prototype && (!v.prototype->lights.empty() || v.prototype->light_setup)) {
            v.lit = true;
            lit_.push_back(static_cast<std::uint32_t>(slot));
            ++lamp_revision_;
        }
        if (!shown(e->layer)) {
            for (const auto& part : v.parts) {
                scene_.instances.set_visible(part.id, false);
            }
        }
    }
}

void MapView::finish(Log& log) {
    complete_ = true;
    stream_->finish(scene_);
    // Room to grow: a paste must not have to move everything.
    const std::size_t room = document_->elements().size() + 4096;
    visuals_.reserve(room);
    overlay_.reserve(room);
    shapes_.reserve(2 * room);
    scene_.instances.reserve(scene_.instances.size() + 8192);
    map_day_seconds_ = scene_.day_seconds;
    // Objects whose prototype has no model (lights, sounds, markers): picked by where they are.
    std::size_t bare = 0;
    const auto& elements = document_->elements();
    for (std::size_t i = 0; i < elements.size(); ++i) {
        if (!editor::is_object_layer(elements[i].layer) || !visual(i).path.empty()) {
            continue;
        }
        const model::MapObject& stored = document_->map().objects[elements[i].index];
        Visual& v = visual(i);
        v.source = stored.prototype;
        v.path = viewer::asset_key(v.source);
        v.mover = stored.kind == model::MapObjectKind::Vehicle || stored.kind == model::MapObjectKind::Person;
        v.world = editor::object_matrix(*document_->placement(elements[i].id));
        add_shapes(i);
        ++bare;
    }
    log.add("map " + path_ + ": " + std::to_string(document_->live_count()) + " things, " +
            std::to_string(document_->map().objects.size()) + " objects (" + std::to_string(bare) +
            " without a model)");
}

void MapView::request(std::size_t slot, const std::string& path) {
    const std::string key = viewer::asset_key(path);
    if (const auto known = loaded_prototypes_.find(key); known != loaded_prototypes_.end()) {
        build(slot, known->second);
        return;
    }
    auto& list = waiting_[key];
    if (list.empty()) {
        loader_.request(path);
    }
    list.push_back(static_cast<std::uint32_t>(slot));
}

// Instances of an object that was not on the map when it was opened.
void MapView::build(std::size_t slot, std::shared_ptr<const viewer::Prototype> prototype) {
    Visual& v = visual(slot);
    if (v.prototype || !v.parts.empty() || !prototype || v.path != viewer::asset_key(prototype->path)) {
        return;
    }
    const editor::MapElement& e = document_->elements()[slot];
    const model::MapObject& stored = document_->map().objects[e.index];
    using Status = assets::Prototype::Status;
    if (prototype->status == Status::NoModel) {
        return; // stays a mark
    }
    v.prototype = std::move(prototype);
    if (const auto p = document_->placement(e.id)) {
        v.world = editor::object_matrix(*p);
    }
    if (v.prototype->status == Status::Ok) {
        v.children = stored.children;
        const auto hidden = viewer::children_left_off(*v.prototype, stored.kind, stored.children);
        scene_.place(assets_, *v.prototype, v.world, v.mover, &v.parts, &hidden);
    } else { // a box where the map says it is
        const viewer::GpuModel box = assets_.placeholder(stored.bounds);
        const auto id = scene_.instances.add(box.mesh, box.local, box.bounds, 0,
                                             v.mover ? render::Mobility::Dynamic : render::Mobility::Static);
        v.parts.push_back(
            {id, render::inverse_rigid(render::affine(stored.rotation, stored.position)) * box.local});
    }
    set_local_box(slot);
    show_parts(v, visible(e));
    add_shapes(slot);
    if ((!v.prototype->lights.empty() || v.prototype->light_setup) && !v.lit) {
        v.lit = true;
        lit_.push_back(static_cast<std::uint32_t>(slot));
    }
    if (v.lit) {
        ++lamp_revision_;
    }
}

void MapView::refresh(std::size_t slot) {
    const editor::MapElement& e = document_->elements()[slot];
    if (!editor::is_object_layer(e.layer)) {
        refresh_entity(slot);
        return;
    }
    Visual& v = visual(slot);
    const bool was_lit = v.lit;
    if (e.removed) {
        for (const auto& part : v.parts) {
            scene_.instances.set_visible(part.id, false);
        }
        shapes_.remove(e.id);
        overlay_[slot] = {};
        lamp_revision_ += was_lit;
        return;
    }
    const model::MapObject& stored = document_->map().objects[e.index];
    const Mat4 world = editor::object_matrix(*document_->placement(e.id));
    // (The key is made only when the name has changed: a drag comes here for every object.)
    const bool renamed = v.source != stored.prototype;
    if (renamed) {
        v.source = stored.prototype;
    }
    if (renamed && v.path != viewer::asset_key(v.source)) {
        for (const auto& part : v.parts) {
            scene_.instances.set_visible(part.id, false);
        }
        v.parts.clear();
        v.prototype.reset();
        v.has_local = false;
        v.source = stored.prototype;
        v.path = viewer::asset_key(v.source);
        v.mover = stored.kind == model::MapObjectKind::Vehicle || stored.kind == model::MapObjectKind::Person;
        v.world = world;
        request(slot, stored.prototype);
    }
    const bool turned = world.m != v.world.m;
    v.world = world;
    for (const auto& part : v.parts) {
        if (turned) {
            scene_.instances.set_transform(part.id, world * part.offset);
        }
    }
    if (v.prototype && v.prototype->status == assets::Prototype::Status::Ok && v.children != stored.children) {
        v.children = stored.children;
        const auto off = viewer::children_left_off(*v.prototype, stored.kind, stored.children);
        for (std::size_t i = 0; i < v.parts.size(); ++i) {
            v.parts[i].child_on = off.empty() || !off[i];
        }
        set_local_box(slot);
    }
    show_parts(v, visible(e));
    if (v.dragged) { // the pick shape follows when it is let go
        Shape& shape = overlay_[slot];
        if (shape.has_box) {
            if (v.prototype && v.has_local) {
                shape.box = corners(v.local, world);
            } else {
                shape.box = corners(v.prototype ? stored.bounds : marker_box(e.position), Mat4{});
            }
        }
        if (!shape.line.empty()) {
            shape.line = {e.position};
        }
        return;
    }
    add_shapes(slot);
    lamp_revision_ += was_lit;
}

// Shared borders and central-difference normals require a halo of one sample.
void MapView::refresh_ground(std::span<const std::uint32_t> samples, bool committed) {
    if (!scene_.terrain || samples.empty()) return;
    auto& field = *scene_.terrain;
    const model::GridSize grid = model::terrain_chunks(field);
    const auto w = (field.width - 1) / grid.x, h = (field.height - 1) / grid.y;
    if (!w || !h) return;
    std::vector<std::uint8_t> dirty(grid.count());
    for (auto index : samples) {
        if (index >= field.heights.size()) continue;
        if (committed) field.heights[index] = document_->map().terrain.heights[index];
        const auto x = index % field.width, y = index / field.width;
        for (auto j = (y > 1 ? y - 2 : 0) / h; j <= std::min(grid.y - 1, (y + 1) / h); ++j) {
            for (auto i = (x > 1 ? x - 2 : 0) / w; i <= std::min(grid.x - 1, (x + 1) / w); ++i) {
                dirty[std::size_t{grid.y - 1 - j} * grid.x + i] = 1;
            }
        }
    }
    if (auto chunks = render::build_terrain(field, grid, dirty)) {
        for (auto& [i, handle] : scene_.editable_ground) {
            if (!dirty[i]) continue;
            auto& chunk = (*chunks)[i];
            for (auto& v : chunk.vertices) {
                v.uv = {v.uv.x * scene_.ground_uv_scale + scene_.ground_uv_offset,
                        v.uv.y * scene_.ground_uv_scale + scene_.ground_uv_offset};
            }
            if (handle.own_mesh) {
                renderer_.update_vertices(handle.mesh, chunk.vertices);
                scene_.ray_models.update_vertices(handle.mesh, chunk.vertices);
            } else {
                chunk.materials = {handle.material};
                const auto mesh = renderer_.create_mesh(chunk, true);
                if (!mesh) {
                    loader_.warn("terrain chunk: " + mesh.error().message);
                    continue;
                }
                handle.mesh = *mesh;
                handle.own_mesh = true;
            }
            scene_.instances.replace_geometry(handle.instance, handle.mesh, chunk.bounds);
        }
    }
    // The water's height texture covers the whole map (slow on a large one): sync() makes it
    // again, and only for a map that has water.
    heights_stale_ = heights_stale_ || committed;

    // Paint lies on the ground: what is over the changed cells is draped anew.
    const auto& paint = document_->map().paint;
    if (paint.empty()) return;
    std::set<model::PaintChunk> over;
    const auto chunk = [&](float at) {
        return static_cast<std::int32_t>(std::floor(at / (model::kPaintSide * model::kPaintStep)));
    };
    for (const auto index : samples) {
        const float x = field.origin.x + field.spacing * static_cast<float>(index % field.width);
        const float y = field.origin.y + field.spacing * static_cast<float>(index / field.width);
        for (const float dy : {-field.spacing, field.spacing}) {
            for (const float dx : {-field.spacing, field.spacing}) over.insert({chunk(x + dx), chunk(y + dy)});
        }
    }
    show_paint(paint, std::vector(over.begin(), over.end()));
}

void MapView::show_paint(const model::GroundPaint& paint, std::span<const model::PaintChunk> chunks) {
    if (!scene_.terrain || chunks.empty()) return;
    if (!paint_surfaces_) paint_surfaces_.emplace(loader_, assets_, renderer_);
    paint_surfaces_->update(paint, *scene_.terrain, scene_.instances, chunks);
}

void MapView::refresh_paint(bool all) {
    auto chunks = document_->take_paint();
    const auto& paint = document_->map().paint;
    if (all || (!paint_surfaces_ && !paint.empty())) {
        for (const auto& c : render::painted_chunks(paint)) chunks.push_back(c);
    }
    std::sort(chunks.begin(), chunks.end());
    chunks.erase(std::unique(chunks.begin(), chunks.end()), chunks.end());
    show_paint(paint, chunks);
}

void MapView::sync() {
    if (!document_ || !loaded()) {
        return;
    }
    for (const std::string& model : document_->take_material_slot_changes()) {
        reload_models(model);
    }
    const auto heights = document_->take_heights();
    refresh_ground(heights, true);
    refresh_paint(false);
    refresh_roads(!heights.empty());
    document_->take_changes(changes_);
    defer_shapes_ = changes_.size() > kFewDragged;
    for (const std::uint32_t slot : changes_) {
        refresh(slot);
    }
    defer_shapes_ = false;
    if (heights_stale_ && document_->count(MapLayer::Liquids) > 0) {
        heights_stale_ = false;
        const auto texture = render::build_height_texture(document_->map().terrain);
        if (auto r = renderer_.set_terrain_heights(texture); !r) {
            loader_.warn(r.error().message);
        }
    }
}

roads::Ground MapView::road_ground() const { return roads::ground_of(document_->map().terrain); }

void MapView::refresh_roads(bool ground) {
    const bool first = !road_surfaces_;
    if (!first && !ground && roads_shown_ == document_->roads_revision()) {
        return;
    }
    const auto& map = document_->map();
    if (first) {
        road_surfaces_.emplace(loader_, assets_, renderer_);
    }
    roads_shown_ = document_->roads_revision();
    road_layout_ = roads::lay_out(map.roads, road_ground());
    road_surfaces_->update(map.roads, road_layout_, map.terrain, scene_.instances, first || ground);
}

void MapView::take_loaded() {
    loader_.take_finished(finished_);
    for (const auto& prototype : finished_) {
        const std::string key = viewer::asset_key(prototype->path);
        loaded_prototypes_[key] = prototype;
        if (const auto it = waiting_.find(key); it != waiting_.end()) {
            const std::vector<std::uint32_t> slots = std::move(it->second);
            waiting_.erase(it);
            for (const std::uint32_t slot : slots) {
                build(slot, prototype);
            }
        }
    }
    finished_.clear();
}

void MapView::pump(double budget_ms, Log& log) {
    loader_.tidy();
    if (stream_ && !complete_) {
        const bool done = stream_->pump(scene_, budget_ms);
        add_placed();
        if (done) {
            finish(log);
        }
    } else if (stream_) {
        take_loaded();
        sync();
        if (!std::exchange(shapes_wait_, false)) {
            flush_shapes(1.5);
        }
    }
    // What could not be loaded; the first few, so that a broken mod does not fill the log.
    if (loaded()) {
        const auto warnings = loader_.warnings();
        constexpr std::size_t kShown = 20;
        if (!warnings.empty() && warnings_logged_ == 0) {
            log.add(std::to_string(warnings.size()) +
                    (warnings.size() == 1 ? " file is" : " files are") + " missing or broken: View > Log");
        }
        for (; warnings_logged_ < std::min(warnings.size(), kShown); ++warnings_logged_) {
            log.note("warning: " + warnings[warnings_logged_]);
        }
        if (warnings.size() > kShown && warnings_logged_ == kShown) {
            log.note("warning: " + std::to_string(warnings.size() - kShown) + " more");
            ++warnings_logged_;
        }
    }
}

void MapView::set_shown(MapLayer layer, bool shown) {
    shown_[static_cast<std::size_t>(layer)] = shown;
    if (document_ && (layer == MapLayer::Liquids || layer == MapLayer::Decals ||
                      layer == MapLayer::DetailPolygons)) {
        for (const auto& [slot, surface] : surfaces_) {
            const auto& e = document_->elements()[slot];
            if (e.layer == layer) {
                for (std::size_t i = 0; i < surface.handles.size(); ++i) {
                    scene_.instances.set_visible(surface.slots[i], visible(e));
                }
            }
        }
        return;
    }
    if (!document_ || !editor::is_object_layer(layer)) {
        return;
    }
    const auto& elements = document_->elements();
    for (std::size_t i = 0; i < std::min(elements.size(), visuals_.size()); ++i) {
        if (elements[i].layer == layer) {
            show_parts(visuals_[i], visible(elements[i]));
        }
    }
    ++lamp_revision_;
}

editor::PickView MapView::view(Vec2 size) const {
    return {scene_.camera.view(), scene_.camera.projection(size.x / std::max(1.0f, size.y)), size};
}

std::vector<editor::PickShapes::Hit> MapView::pick(Vec2 at, Vec2 size) const {
    if (!document_) {
        return {};
    }
    const float reach = ImGui::GetFontSize() * 0.4f;
    flush_shapes();
    return shapes_.pick(view(size), at, reach, [this](editor::ElementId id) {
        const editor::MapElement* e = document_->find(id);
        return e && visible(*e) && !e->locked;
    });
}

std::optional<Aabb> MapView::local_box(editor::ElementId id) const {
    const auto slot = document_ ? document_->slot(id) : std::nullopt;
    if (!slot || *slot >= visuals_.size() || !visuals_[*slot].has_local) {
        return std::nullopt;
    }
    return visuals_[*slot].local;
}

std::optional<Aabb> MapView::world_box(editor::ElementId id) const {
    const editor::MapElement* e = document_ ? document_->find(id) : nullptr;
    if (!e) {
        return std::nullopt;
    }
    const std::size_t slot = *document_->slot(id);
    if (slot < overlay_.size()) {
        const Shape& shape = overlay_[slot];
        if (shape.has_box) {
            return around(shape.box.data(), shape.box.size());
        }
        if (!shape.line.empty()) {
            return around(shape.line.data(), shape.line.size());
        }
    }
    return Aabb{e->position, e->position};
}

std::optional<float> MapView::terrain_height(float x, float y) const {
    return scene_.terrain ? render::terrain_height(*scene_.terrain, x, y) : std::nullopt;
}

std::optional<Vec3> MapView::terrain_at(Vec2 at, Vec2 size) const {
    if (!document_ || !scene_.terrain) {
        return std::nullopt;
    }
    editor::Ray ray = editor::view_ray(view(size), at);
    if (scene_.camera.orthographic) { // as surface_at()
        using render::operator+;
        using render::operator*;
        const float skip =
            std::max(0.0f, render::length(render::operator-(scene_.camera.pivot, ray.origin)) - 1e5f);
        ray.origin = ray.origin + ray.direction * skip;
    }
    return editor::ray_terrain(*scene_.terrain, ray);
}

std::optional<Vec3> MapView::ground_along(Vec3 eye, Vec3 direction) const {
    if (!document_ || !scene_.terrain) {
        return std::nullopt;
    }
    if (const auto height = terrain_height(eye.x, eye.y); height && eye.z <= *height) {
        return std::nullopt;
    }
    return editor::ray_terrain(*scene_.terrain, {eye, direction});
}

std::optional<Vec3> MapView::surface_at(Vec2 at, Vec2 size, const Excluded& excluded) const {
    if (!document_) {
        return std::nullopt;
    }
    editor::Ray ray = editor::view_ray(view(size), at);
    if (scene_.camera.orthographic) { // the far eye: start the search near what is looked at
        using render::operator+;
        using render::operator*;
        const float skip =
            std::max(0.0f, render::length(render::operator-(scene_.camera.pivot, ray.origin)) - 1e5f);
        ray.origin = ray.origin + ray.direction * skip;
    }
    flush_shapes();
    std::optional<Vec3> ground;
    float ground_distance = 1e30f;
    if (scene_.terrain) {
        ground = editor::ray_terrain(*scene_.terrain, ray);
        if (ground) {
            ground_distance = render::length(*ground - ray.origin);
        }
    }
    const auto hits = shapes_.pick_ray(
        ray,
        [&](editor::ElementId id) {
            const editor::MapElement* e = document_->find(id);
            return e && visible(*e) && !excluded.contains(id.value);
        },
        true);
    if (!hits.empty() && hits.front().distance < ground_distance) {
        return ray.origin + ray.direction * hits.front().distance;
    }
    return ground;
}

std::optional<float> MapView::ground_height(Vec3 from, const Excluded& excluded) const {
    if (!document_) {
        return std::nullopt;
    }
    // From a little above, so that what it stands on is found, but not the roof over it.
    const editor::Ray ray{{from.x, from.y, from.z + 2 * editor::kUnitsPerMetre}, {0, 0, -1}};
    std::optional<float> height = terrain_height(from.x, from.y);
    flush_shapes();
    const auto hits = shapes_.pick_ray(
        ray,
        [&](editor::ElementId id) {
            const editor::MapElement* e = document_->find(id);
            return e && visible(*e) && !excluded.contains(id.value);
        },
        true);
    if (!hits.empty()) {
        const float z = ray.origin.z - hits.front().distance;
        height = height ? std::max(*height, z) : z;
    }
    return height;
}

void MapView::begin_drag(std::span<const editor::ElementId> ids) {
    end_drag();
    if (!document_) {
        return;
    }
    dragging_ = true;
    for (const editor::ElementId id : ids) {
        if (const auto slot = document_->slot(id); slot && *slot < visuals_.size()) {
            visuals_[*slot].dragged = true;
            dragged_.push_back(*slot);
        }
    }
    const bool few = dragged_.size() <= kFewDragged;
    for (const std::uint32_t slot : dragged_) {
        const Visual& v = visuals_[slot];
        for (const auto& part : v.parts) {
            if (!static_instance(v, part)) {
                continue;
            }
            if (few) {
                scene_.instances.set_mobility(part.id, render::Mobility::Dynamic);
            } else {
                scene_.instances.set_casts_shadow(part.id, false);
            }
        }
    }
}

void MapView::end_drag() {
    if (!dragging_) {
        return;
    }
    sync();
    dragging_ = false;
    defer_shapes_ = dragged_.size() > kFewDragged;
    for (const std::uint32_t slot : dragged_) {
        Visual& v = visuals_[slot];
        v.dragged = false;
        for (const auto& part : v.parts) {
            if (!static_instance(v, part)) {
                continue;
            }
            scene_.instances.set_mobility(part.id, render::Mobility::Static);
            scene_.instances.set_casts_shadow(part.id, !v.prototype || v.prototype->casts_shadow);
        }
        if (!document_->elements()[slot].removed) {
            add_shapes(slot);
        }
        lamp_revision_ += v.lit;
    }
    defer_shapes_ = false;
    dragged_.clear();
}

namespace {

// Where a ray meets a triangle, as a distance along it; `limit` if it does not before that.
float ray_hits(const editor::Ray& ray, const std::array<Vec3, 3>& t, float limit) {
    const Vec3 e1 = t[1] - t[0], e2 = t[2] - t[0];
    const auto cross = [](Vec3 a, Vec3 b) {
        return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    };
    const auto dot = [](Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
    const Vec3 p = cross(ray.direction, e2);
    const float det = dot(e1, p);
    if (std::abs(det) < 1e-9f) {
        return limit;
    }
    const Vec3 s = ray.origin - t[0];
    const float u = dot(s, p) / det;
    const Vec3 q = cross(s, e1);
    const float v = dot(ray.direction, q) / det;
    const float d = dot(e2, q) / det;
    return u >= 0 && v >= 0 && u + v <= 1 && d > 0 && d < limit ? d : limit;
}

constexpr std::size_t kMostLit = 4000; // triangles drawn over the picture

} // namespace

// Picking finds a surface by its outline only: here its inside counts. The last one drawn is on top.
std::optional<MaterialTarget> MapView::ground_target(Vec2 at, Vec2 size) const {
    const auto ground = terrain_at(at, size);
    if (!ground) {
        return std::nullopt;
    }
    const auto& elements = document_->elements();
    for (std::size_t e = elements.size(); e-- > 0;) {
        const editor::MapElement& element = elements[e];
        if (element.layer != MapLayer::DetailPolygons || element.removed || element.locked || !visible(element)) {
            continue;
        }
        const model::MapEntity* entity = document_->map_entity(element.id);
        if (!entity || !entity->area) {
            continue;
        }
        const auto& points = entity->area->points;
        bool inside = false;
        for (std::size_t i = 0, k = points.size() - 1; i < points.size(); k = i++) {
            const auto &a = points[i], &b = points[k];
            if ((a.y > ground->y) != (b.y > ground->y) &&
                ground->x < (b.x - a.x) * (ground->y - a.y) / (b.y - a.y) + a.x) {
                inside = !inside;
            }
        }
        if (inside) {
            MaterialTarget out;
            out.element = element.id;
            out.polygon = true;
            out.outline = points;
            return out;
        }
    }
    return std::nullopt;
}

std::optional<MaterialTarget> MapView::material_target(Vec2 at, Vec2 size) {
    MaterialTarget out;
    const viewer::Prototype* prototype = nullptr;
    std::shared_ptr<const viewer::Prototype> shown;
    Mat4 world;
    const Visual* held = nullptr;
    if (document_) {
        const auto hits = pick(at, size);
        const editor::MapElement* element = nullptr;
        for (const auto& hit : hits) {
            const editor::MapElement* e = document_->find(hit.id);
            if (e && (editor::is_object_layer(e->layer) || e->layer == MapLayer::DetailPolygons)) {
                element = e;
                break;
            }
        }
        if (!element) {
            return ground_target(at, size);
        }
        if (element->layer == MapLayer::DetailPolygons) {
            if (auto top = ground_target(at, size)) { // several may lie here
                return top;
            }
        }
        out.element = element->id;
        if (element->layer == MapLayer::DetailPolygons) {
            const model::MapEntity* entity = document_->map_entity(element->id);
            if (!entity || !entity->area) {
                return std::nullopt;
            }
            out.polygon = true;
            out.outline = entity->area->points;
            return out;
        }
        const std::size_t slot = *document_->slot(element->id);
        if (slot >= visuals_.size() || !visuals_[slot].prototype) {
            return std::nullopt;
        }
        held = &visuals_[slot];
        prototype = held->prototype.get();
        world = held->world;
    } else {
        if (path_.empty()) {
            return std::nullopt;
        }
        shown = loader_.prototype(path_);
        prototype = shown.get();
    }
    const editor::Ray ray = editor::view_ray(view(size), at);
    float nearest = 1e30f;
    const assets::PrototypePart* found = nullptr;
    std::uint32_t material = 0;
    const auto corner = [](const assets::PrototypePart& part, const Mat4& placed, std::uint32_t index) {
        return render::transform_point(placed, part.model->render.vertices[index].position);
    };
    for (std::size_t p = 0; p < prototype->parts.size(); ++p) {
        const assets::PrototypePart& part = prototype->parts[p];
        if (!part.model || !part.initially_visible() || (held && !part_drawn(*held, p))) {
            continue;
        }
        const render::RenderMesh& mesh = part.model->render;
        const Mat4 placed = world * part.transform;
        for (const render::Submesh& s : mesh.submeshes) {
            for (std::size_t i = s.first_index; i + 2 < std::min<std::size_t>(mesh.indices.size(), s.first_index + s.index_count); i += 3) {
                const std::uint32_t a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
                if (std::max({a, b, c}) >= mesh.vertices.size()) {
                    continue;
                }
                const float d = ray_hits(ray, {corner(part, placed, a), corner(part, placed, b), corner(part, placed, c)}, nearest);
                if (d < nearest) {
                    nearest = d;
                    found = &part;
                    material = part.model->source_slot(s.material);
                }
            }
        }
    }
    if (!found) {
        return ground_target(at, size); // beside the object's triangles
    }
    out.model = found->model->path;
    out.index = material;
    const auto original = loader_.model(out.model);
    if (original && material < original->mesh.materials.size()) {
        out.name = original->mesh.materials[material].name;
    }
    const render::RenderMesh& mesh = found->model->render;
    const Mat4 placed = world * found->transform;
    for (const render::Submesh& s : mesh.submeshes) {
        if (found->model->source_slot(s.material) != material) {
            continue;
        }
        for (std::size_t i = s.first_index; i + 2 < std::min<std::size_t>(mesh.indices.size(), s.first_index + s.index_count) && out.triangles.size() < kMostLit; i += 3) {
            const std::uint32_t a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
            if (std::max({a, b, c}) < mesh.vertices.size()) {
                out.triangles.push_back({corner(*found, placed, a), corner(*found, placed, b), corner(*found, placed, c)});
            }
        }
    }
    return out;
}

std::string MapView::shown_model() {
    if (document_ || path_.empty()) {
        return {};
    }
    const auto shown = loader_.prototype(path_);
    for (const assets::PrototypePart& part : shown->parts) {
        if (part.model) {
            return part.model->path;
        }
    }
    return {};
}

void MapView::reload_models(const std::string& model) {
    const std::string wanted = viewer::asset_key(model);
    reload_where([&](const assets::CpuModel& m) { return viewer::asset_key(m.path) == wanted; });
}

void MapView::reload_where(const std::function<bool(const assets::CpuModel&)>& which) {
    if (!document_) {
        return;
    }
    std::unordered_set<const viewer::Prototype*> gone;
    for (auto it = loaded_prototypes_.begin(); it != loaded_prototypes_.end();) {
        const auto& p = it->second;
        bool holds = false;
        if (p) {
            for (const assets::PrototypePart& part : p->parts) {
                if (part.model && which(*part.model)) {
                    loader_.invalidate_model(part.model->path);
                    holds = true;
                }
            }
        }
        if (!holds) {
            ++it;
            continue;
        }
        loader_.invalidate_prototype(p->path);
        asked_.erase(it->first);
        gone.insert(p.get());
        retired_.push_back(p);
        it = loaded_prototypes_.erase(it);
    }
    for (std::size_t slot = 0; slot < visuals_.size(); ++slot) {
        Visual& v = visuals_[slot];
        if (!v.prototype || !gone.contains(v.prototype.get())) {
            continue;
        }
        for (const auto& part : v.parts) {
            scene_.instances.set_visible(part.id, false);
        }
        v.parts.clear();
        v.prototype.reset();
        v.has_local = false;
        v.path.clear();
        v.source.clear();
        refresh(slot); // asks for it again
    }
}

void MapView::refresh_materials(const std::vector<std::string>& materials) {
    std::unordered_set<std::string> written;
    for (const std::string& path : materials) {
        loader_.invalidate_material(path);
        written.insert(viewer::asset_key(path));
    }
    if (!document_ || !loaded()) {
        return;
    }
    reload_where([&](const assets::CpuModel& m) {
        return std::any_of(m.surfaces.begin(), m.surfaces.end(), [&](const auto& s) {
            return s && written.contains(viewer::asset_key(s->path));
        });
    });
    const auto& elements = document_->elements();
    for (std::size_t i = 0; i < elements.size(); ++i) {
        if (elements[i].layer == MapLayer::DetailPolygons && !elements[i].removed) {
            refresh_surface(i);
        }
    }
    refresh_paint(true);
    refresh_roads(true); // they may wear one
    assets_.drop_replaced_materials();
}

std::shared_ptr<const viewer::Prototype> MapView::prototype(const std::string& path) {
    auto& known = loaded_prototypes_[viewer::asset_key(path)];
    if (!known) {
        known = loader_.prototype(path);
    }
    return known;
}

std::shared_ptr<const viewer::Prototype> MapView::prototype_ready(const std::string& path) {
    const std::string key = viewer::asset_key(path);
    if (const auto known = loaded_prototypes_.find(key); known != loaded_prototypes_.end()) {
        return known->second;
    }
    if (asked_.insert(key).second) {
        loader_.request(path);
    }
    return nullptr;
}

void MapView::place_extra(const viewer::Prototype& prototype, std::vector<viewer::Scene::Part>& parts) {
    scene_.place(assets_, prototype, Mat4{}, true, &parts);
}

std::vector<std::string> MapView::prototype_commands(const std::string& path) const {
    const auto doc = codec::legacy::read_prototype_tree(
        [this](const std::string& p) { return loader_.read(p); }, path);
    if (!doc) {
        return {};
    }
    return codec::legacy::unit_prototype(*doc).commands;
}

std::vector<MapView::OptionalPart> MapView::optional_parts(const std::string& path) {
    std::vector<OptionalPart> out;
    const auto p = prototype(path);
    if (p && p->movable && !p->vehicle && !p->squad_member) {
        return out;
    }
    const auto doc = codec::legacy::read_prototype_tree(
        [this](const std::string& file) { return loader_.read(file); }, path);
    const model::PropertyNode* root = doc ? doc->root.child("Prototype") : nullptr;
    if (!root) {
        return out;
    }
    for (const auto& list : root->children) {
        if (vfs::fold_case(list.name) != "children") {
            continue;
        }
        for (const auto& child : list.children) {
            const auto id = child.get_int("ID");
            const std::string file = child.name == "Child" ? child.get_string("Filename").value_or("") : "";
            if (file.empty() || !id || *id < 0 || child.get_int("Instantiate").value_or(1) != 0) {
                continue;
            }
            std::string name = child.get_string("Name").value_or("");
            if (name.empty() || vfs::fold_case(name) == "unnamed") {
                name = file.substr(file.find_last_of("/\\:") + 1);
                name = name.substr(0, name.rfind('.'));
            }
            out.push_back({static_cast<std::uint32_t>(*id), std::move(name)});
        }
    }
    return out;
}

bool MapView::show_ghost(const std::string& path) {
    const std::string key = path.empty() ? std::string() : viewer::asset_key(path);
    if (key != ghost_) {
        if (const auto now = ghosts_.find(ghost_); now != ghosts_.end()) {
            for (const auto& part : now->second) {
                scene_.instances.set_visible(part.id, false);
            }
        }
        ghost_ = key;
        if (!key.empty()) {
            auto [at, fresh] = ghosts_.try_emplace(key);
            if (fresh) {
                const auto p = prototype(path);
                if (p && p->status == assets::Prototype::Status::Ok) {
                    const auto kind = p->movable && !p->vehicle ? model::MapObjectKind::Person
                                                                : model::MapObjectKind::Object;
                    const auto hidden = viewer::children_left_off(*p, kind, {});
                    scene_.place(assets_, *p, Mat4{}, true, &at->second, &hidden);
                    for (auto& part : at->second) {
                        const auto i = static_cast<std::size_t>(&part - at->second.data());
                        if (i < p->parts.size() && !p->parts[i].initially_visible())
                            part.child_on = false;
                        scene_.instances.set_casts_shadow(part.id, false);
                    }
                }
            }
            for (const auto& part : at->second) {
                scene_.instances.set_visible(part.id, part.child_on && part.burn_visible);
            }
        }
    }
    const auto now = ghosts_.find(ghost_);
    return now != ghosts_.end() && !now->second.empty();
}

void MapView::move_ghost(const Mat4& world) {
    if (const auto now = ghosts_.find(ghost_); now != ghosts_.end()) {
        for (const auto& part : now->second) {
            scene_.instances.set_transform(part.id, world * part.offset);
        }
    }
}

render::FrameParams MapView::frame_params(const Environment& environment, float aspect, std::uint32_t height,
                                          double time, double dt, bool all) {
    aspect_ = aspect;
    scene_.sun_azimuth = environment.sun_azimuth;
    scene_.sun_elevation = environment.sun_elevation;
    if (document_) {
        scene_.day_seconds = environment.time_of_day.value_or(map_day_seconds_);
    } else {
        scene_.day_seconds = environment.time_of_day.value_or(12 * 3600.0);
    }
    scene_.time_s = time;
    render::FrameParams p = scene_.frame(aspect);
    const float rain = std::clamp(environment.rain, 0.0f, 1.0f);
    const render::LightSettings& light_settings = graphics_.lights;
    p.wetness = light_settings.wet_roads ? rain : 0.0f;
    // Rain alone brings a little mist.
    p.fog = light_settings.fog_light ? std::max(environment.fog, 0.35f * rain) : 0.0f;
    p.bloom_levels = light_settings.bloom_levels;
    p.fog_divide = light_settings.fog_divide;
    p.photographic = graphics_.style == render::SceneStyle::Photographic;
    scene_.look.apply(p, {scene_.day_seconds, rain}, p.photographic, graphics_.looks,
                      render::kLookPresetNames[static_cast<std::size_t>(graphics_.look_preset)],
                      graphics_.sky.quality, scene_.sun_cycle);
    // No distance fog in the editor: keep the whole map clear at any zoom distance.
    p.fog_start = 1e30f;
    p.fog_end = 2e30f;
    if (scene_.camera.orthographic) {
        // Light fog is measured from the eye, which the long lens puts far behind everything.
        p.fog = 0;
    }
    if (!document_ || !environment.lights) {
        return p;
    }
    p.bloom = light_settings.bloom;
    std::uint16_t groups = 0;
    bool enhanced = true;
    std::string forced = environment.headlights ? "head" : "";
    if (environment.blue_lights) {
        forced += forced.empty() ? "blue" : ",blue";
    }
    if (!forced.empty()) {
        std::vector<std::string> sidecar_groups; // the editor's preview has no group switches yet
        viewer::ViewLights::parse(forced, groups, enhanced, sidecar_groups);
    }
    lights_.forced_groups = groups;
    const bool night = scene_.night();
    lights_.begin(loader_, scene_.camera, aspect, height, time, dt, night);
    const auto& elements = document_->elements();
    for (const std::uint32_t slot : lit_) {
        const Visual& v = visuals_[slot];
        if (v.prototype && visible(elements[slot])) {
            lights_.add(*v.prototype, v.world, {}, !v.mover, false,
                        viewer::ViewLights::MeshInstances{scene_.instances, v.parts.empty() ? 0 : v.parts.front().id});
        }
    }
    lights_.end();
    p.object_lights = lights_.frame();
    // The fixed lamps, listed again when one of them was edited.
    if (lamp_collected_ != lamp_revision_) {
        lamp_collected_ = lamp_revision_;
        lamp_objects_.clear();
        for (const std::uint32_t slot : lit_) {
            const Visual& v = visuals_[slot];
            if (v.prototype && !v.mover && !v.prototype->movable && visible(elements[slot])) {
                lamp_objects_.push_back({v.prototype.get(), v.world});
            }
        }
    }
    p.lamps = lights_.lamps(loader_, lamp_objects_, this, lamp_collected_, scene_.instances, night, dt, all);
    p.hero = lights_.heroes(scene_.instances, {}, scene_.camera.pivot, dt, all);
    return p;
}

Result<model::Image> MapView::render_overview(std::uint32_t longest) {
    if (!document_) {
        return make_error("no map is open");
    }
    const model::Heightfield& t = document_->map().terrain;
    if (t.width < 2 || t.height < 2 || t.heights.empty()) {
        return make_error("the map has no terrain");
    }
    // The rectangle the game's minimap shows (sim.minimap_bounds): the playable boundary.
    const auto [x0, y0, x1, y1] = server::playable_bounds(document_->map());
    const auto [low, high] = std::minmax_element(t.heights.begin(), t.heights.end());
    const Aabb box{{x0, y0, *low}, {x1, y1, *high}};
    const float aspect = (x1 - x0) / std::max(1.0f, y1 - y0);
    const auto side = static_cast<float>(longest);
    const auto width = static_cast<std::uint32_t>(aspect >= 1 ? side : std::max(16.0f, side * aspect));
    const auto height = static_cast<std::uint32_t>(aspect >= 1 ? std::max(16.0f, side / aspect) : side);

    const render::Camera saved = scene_.camera;
    const float saved_aspect = aspect_;
    scene_.camera.set_orthographic(true);
    scene_.camera.look_along(0, 1.5707963f); // straight down, +Y up the picture
    scene_.camera.frame(box, aspect);
    // frame() leaves a margin; the picture shows the play area edge to edge. The view's half height is
    // distance * tan(fov / 2) in an orthographic view too, and the picture has the map's proportions.
    scene_.camera.distance = std::max(1.0f, 0.5f * (y1 - y0) / std::tan(scene_.camera.fov / 2));
    Environment noon;
    noon.time_of_day = 12 * 3600.0;
    noon.lights = false;
    const render::FrameParams params = frame_params(noon, aspect, height, 0, 0, false);
    // Hiding in the Outliner is for editing: the picture has everything on the map.
    set_all_visible(true);
    auto image = renderer_.draw_to_image(params, scene_.visible(aspect), width, height);
    set_all_visible(false);
    scene_.camera = saved;
    aspect_ = saved_aspect;
    return image;
}

// `all`: every element that is on the map; else what the layers and the elements' own flags show.
void MapView::set_all_visible(bool all) {
    const auto& elements = document_->elements();
    const auto on = [&](const editor::MapElement& e) { return all ? !e.removed : visible(e); };
    for (std::size_t i = 0; i < std::min(elements.size(), visuals_.size()); ++i) {
        show_parts(visuals_[i], on(elements[i]));
    }
    for (const auto& [slot, surface] : surfaces_) {
        for (std::size_t i = 0; i < surface.handles.size(); ++i) {
            scene_.instances.set_visible(surface.slots[i], on(elements[slot]));
        }
    }
}

std::size_t MapView::visible_surface_count() const {
    std::size_t count = 0;
    for (const auto& entry : surfaces_) {
        const auto& surface = entry.second;
        if (std::any_of(surface.slots.begin(), surface.slots.end(),
                        [&](auto id) { return scene_.instances.drawable(id).has_value(); })) {
            ++count;
        }
    }
    return count;
}

MapCheck MapView::check() {
    flush_shapes();
    MapCheck out;
    if (!document_) {
        return out;
    }
    out.elements = document_->live_count();
    for (std::size_t i = 0; i < editor::kMapLayers; ++i) {
        const auto layer = static_cast<MapLayer>(i);
        out.objects += editor::is_object_layer(layer) ? document_->count(layer) : 0;
    }
    const render::Camera before = scene_.camera;
    scene_.camera.set_orthographic(false);
    const Vec2 size{1280, 800};
    for (const editor::MapElement& e : document_->elements()) {
        if (e.removed || e.hidden) {
            continue;
        }
        const auto fail = [&](const char* why) {
            out.failures.push_back(std::string(editor::layer_name(e.layer)) + " '" + e.label + "' #" +
                                   std::to_string(e.legacy_id) + " (" + e.source + "): " + why);
        };
        const auto only = [&](editor::ElementId id) { return id == e.id; };
        const auto target = shapes_.target(e.id);
        if (!target) {
            fail("no shape");
            continue;
        }
        if (!target->on_screen_only) {
            const editor::Ray ray{target->point + target->normal * 2.0f, target->normal * -1.0f};
            if (shapes_.pick_ray(ray, only).empty()) {
                fail("a ray at it misses");
            }
            continue;
        }
        scene_.camera.pivot = target->point;
        scene_.camera.distance = 3000;
        const editor::PickView camera = view(size);
        const auto at = editor::project(camera, target->point);
        if (!at || shapes_.pick(camera, *at, 4, only).empty()) {
            fail("the pointer at it misses");
        }
    }
    scene_.camera = before;
    return out;
}

void MapView::frame_elements(std::span<const editor::ElementId> ids) {
    Aabb box = empty_box();
    for (const editor::ElementId id : ids) {
        if (const auto b = world_box(id)) {
            merge(box, b->min);
            merge(box, b->max);
        }
    }
    if (box.min.x > box.max.x) {
        return;
    }
    // Something small is seen with its surroundings.
    const Vec3 center = (box.min + box.max) * 0.5f;
    const float radius = std::max(150.0f, render::length(box.max - box.min) / 2);
    const Vec3 half{radius * 0.6f, radius * 0.6f, radius * 0.6f};
    merge(box, center - half);
    merge(box, center + half);
    frame_box(box);
}

void MapView::frame_box(const Aabb& box) {
    scene_.camera.frame(box, aspect_);
    scene_.camera.distance = std::clamp(scene_.camera.distance, scene_.zoom_min, scene_.zoom_max);
}

void MapView::look_from(Vec3 position, float yaw, float pitch) {
    constexpr float kRadians = 0.017453292519943295f;
    render::Camera& camera = scene_.camera;
    camera.orthographic = false;
    camera.from_axis = false;
    camera.look_along((90.0f - yaw) * kRadians, pitch * kRadians); // the camera's yaw is from north, towards east
    camera.pivot = position + camera.forward() * camera.eye_distance();
}

void MapView::frame_all() {
    frame_box(scene_.world_bounds); // the view keeps looking the way it does
}

void MapView::draw_overlay(ImDrawList& draw, Vec2 from, Vec2 size) const {
    if (!document_) {
        return;
    }
    const editor::PickView camera = view(size);
    const editor::Selection& selection = document_->selection();
    const float mark = ImGui::GetFontSize() * 0.25f;
    std::vector<std::pair<Vec2, Vec2>> segments;
    const auto point = [&](Vec2 p) { return ImVec2(from.x + p.x, from.y + p.y); };
    const auto lines = [&](const Shape& shape, ImU32 color, float width) {
        if (shape.line.size() == 1) {
            if (const auto p = editor::project(camera, shape.line[0]);
                p && p->x >= 0 && p->y >= 0 && p->x <= size.x && p->y <= size.y) {
                const ImVec2 c = point(*p);
                draw.AddQuad(ImVec2(c.x, c.y - mark), ImVec2(c.x + mark, c.y), ImVec2(c.x, c.y + mark),
                             ImVec2(c.x - mark, c.y), color, width);
            }
            return;
        }
        editor::screen_segments(camera, shape.line, shape.closed, segments);
        for (const auto& [a, b] : segments) {
            // Segments wholly off one side of the picture are left out: there are thousands.
            if ((a.x < 0 && b.x < 0) || (a.y < 0 && b.y < 0) || (a.x > size.x && b.x > size.x) ||
                (a.y > size.y && b.y > size.y)) {
                continue;
            }
            draw.AddLine(point(a), point(b), color, width);
        }
    };
    std::vector<Vec3> edge(2);
    const auto box = [&](const std::array<Vec3, 8>& corner, ImU32 color, float width) {
        constexpr int kEdges[12][2] = {{0, 1}, {1, 3}, {3, 2}, {2, 0}, {4, 5}, {5, 7},
                                       {7, 6}, {6, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
        for (const auto& k : kEdges) {
            edge[0] = corner[static_cast<std::size_t>(k[0])];
            edge[1] = corner[static_cast<std::size_t>(k[1])];
            editor::screen_segments(camera, edge, false, segments);
            for (const auto& [a, b] : segments) {
                draw.AddLine(point(a), point(b), color, width);
            }
        }
    };

    // The upper outline of an area with a height, and its corners joined.
    const auto prism = [&](const Shape& shape, ImU32 color, float width) {
        Shape top;
        top.line = shape.top;
        top.closed = true;
        lines(top, color, width);
        for (std::size_t i = 0; i < shape.line.size() && i < shape.top.size(); ++i) {
            edge[0] = shape.line[i];
            edge[1] = shape.top[i];
            editor::screen_segments(camera, edge, false, segments);
            for (const auto& [a, b] : segments) {
                draw.AddLine(point(a), point(b), color, width);
            }
        }
    };

    draw.PushClipRect(ImVec2(from.x, from.y), ImVec2(from.x + size.x, from.y + size.y), true);
    const auto& elements = document_->elements();
    for (std::size_t i = 0; i < std::min(elements.size(), overlay_.size()); ++i) {
        const MapLayer layer = elements[i].layer;
        const bool drawn_by_scene = layer == MapLayer::Decals || layer == MapLayer::DetailPolygons;
        if (visible(elements[i]) && (!drawn_by_scene || overlay_[i].outline) && !overlay_[i].line.empty()) {
            lines(overlay_[i], color_of(layer), 1.0f);
            if (!overlay_[i].top.empty()) {
                prism(overlay_[i], color_of(layer), 1.0f);
            }
        }
    }

    // The map's boundaries: the outer one in orange, the inner in teal.
    for (std::size_t b = 0; b < document_->map().boundaries.size() && b < 2; ++b) {
        Shape shape;
        shape.line = document_->map().boundaries[b].points;
        shape.closed = true;
        if (shape.line.size() >= 3) {
            lines(shape, b == 0 ? IM_COL32(255, 140, 40, 200) : IM_COL32(60, 200, 190, 200), 1.5f);
        }
    }

    // The selection, over everything: the box of what stands, the outline of the rest.
    const ImU32 selected = IM_COL32(255, 210, 40, 255), locked = IM_COL32(180, 160, 120, 255);
    Aabb all = empty_box();
    std::size_t drawn = 0;
    const auto one = [&](editor::ElementId id) {
        const auto slot = document_->slot(id);
        if (!slot || *slot >= overlay_.size() || elements[*slot].removed || elements[*slot].hidden) {
            return;
        }
        const Shape& shape = overlay_[*slot];
        const float width = id == selection.primary() ? 2.5f : 1.5f;
        const ImU32 color = elements[*slot].locked ? locked : selected;
        if (shape.has_box && !(shape.closed && shape.line.size() > 2)) { // a polygon has its outline
            box(shape.box, color, width);
        }
        if (!shape.line.empty()) {
            lines(shape, color, width + 0.5f);
            if (!shape.top.empty()) {
                prism(shape, color, width);
            }
        }
    };
    const bool many = selection.size() > kBoxes;
    if (many) {
        one(selection.primary());
    }
    for (const editor::ElementId id : selection.ids()) {
        if (!many) {
            one(id);
            continue;
        }
        if (drawn < kBoxes) {
            ++drawn;
            if (id != selection.primary()) {
                one(id);
            }
        }
        if (const auto slot = document_->slot(id);
            slot && *slot < overlay_.size() && overlay_[*slot].has_box) {
            merge(all, overlay_[*slot].box[0]);
            merge(all, overlay_[*slot].box[7]);
        }
    }
    if (many && all.min.x <= all.max.x) {
        box(corners(all, Mat4{}), selected, 2.0f);
    }
    draw.PopClipRect();
}

} // namespace oe::editor_app
