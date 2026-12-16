#include "map_view.hpp"

#include "flat_map.hpp"

#include "oe/render/math.hpp"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <thread>

namespace oe::editor_app {
namespace {

using editor::MapLayer;
using render::operator+;
using render::operator-;
using render::operator*;

// Half the size of what is picked in place of an object that fills no room.
constexpr float kMarker = 30;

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

Aabb around(const Vec3* points, std::size_t count) {
    Aabb box{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
    for (std::size_t i = 0; i < count; ++i) {
        const Vec3& p = points[i];
        box.min = {std::min(box.min.x, p.x), std::min(box.min.y, p.y), std::min(box.min.z, p.z)};
        box.max = {std::max(box.max.x, p.x), std::max(box.max.y, p.y), std::max(box.max.z, p.z)};
    }
    return box;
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

MapView::MapView(drivers::Renderer& renderer, const vfs::Vfs& files)
    : renderer_(renderer), loader_(files, loader_threads()), assets_(renderer, loader_) {
    for (std::size_t i = 0; i < editor::kMapLayers; ++i) {
        shown_[i] = editor::is_object_layer(static_cast<MapLayer>(i));
    }
    // What the map draws itself.
    for (const MapLayer layer : {MapLayer::Liquids, MapLayer::DetailPolygons, MapLayer::Decals}) {
        shown_[static_cast<std::size_t>(layer)] = true;
    }
    scene_.apply_view_options(viewer::ViewOptions{});
}

Result<void> MapView::show_model(const std::string& path) {
    const viewer::ViewOptions options;
    if (auto r = viewer::load_model_view(loader_, assets_, renderer_, path, options, scene_); !r) {
        return r.error();
    }
    path_ = path;
    return {};
}

Result<void> MapView::open_map(const std::string& path) {
    auto map = viewer::read_map(loader_, path);
    if (!map) {
        return map.error();
    }
    auto document = std::make_unique<editor::MapDocument>();
    document->set_map(std::move(*map));
    auto stream = std::make_unique<viewer::MapStream>();
    const viewer::ViewOptions options;
    if (auto r = stream->start(loader_, assets_, renderer_, document->map(), path, options, scene_); !r) {
        return r.error();
    }
    stream->track_all();
    document_ = std::move(document);
    stream_ = std::move(stream);
    path_ = path;
    overlay_.assign(document_->elements().size(), {});
    add_entity_shapes();
    return {};
}

// Everything but the placed objects, which get theirs as their models arrive.
void MapView::add_entity_shapes() {
    const model::Map& map = document_->map();
    const auto& elements = document_->elements();
    for (std::size_t i = 0; i < elements.size(); ++i) {
        const editor::MapElement& e = elements[i];
        if (editor::is_object_layer(e.layer)) {
            continue;
        }
        Shape& shape = overlay_[i];
        const bool header = e.layer == MapLayer::EntryPoints || e.layer == MapLayer::Regions;
        const model::MapEntity* entity = header ? nullptr : &map.entities[e.index];
        using K = model::MapEntityKind;
        if (entity && entity->mesh && (entity->kind == K::Decal || entity->kind == K::DetailPolygon)) {
            // A decal's vertices are offsets from where it was placed.
            Vec3 at{};
            if (entity->kind == K::Decal && !entity->points.empty()) {
                at = entity->points[0];
            }
            auto& mesh = surface_meshes_.emplace_back(render::build_render_mesh(*entity->mesh));
            if (!mesh.indices.empty()) {
                shapes_.add_mesh(e.id, mesh, render::translation(at));
                shape.box = corners(mesh.bounds, render::translation(at));
                shape.has_box = true;
                continue;
            }
        }
        if (entity && entity->area && entity->area->points.size() > 2) {
            shape.line = entity->area->points;
            shape.closed = true;
            shapes_.add_area(e.id, shape.line);
        } else if (entity && entity->points.size() > 1) {
            shape.line = entity->points;
            shape.closed = entity->kind == K::Path && entity->path_mode == 2;
            shapes_.add_line(e.id, shape.line, shape.closed);
        } else {
            shape.line = {e.position};
            shapes_.add_line(e.id, shape.line, false);
        }
    }
}

// Shapes of the objects that have arrived since the last call.
void MapView::add_placed() {
    const auto& placed = stream_->placed_objects();
    for (; placed_seen_ < placed.size(); ++placed_seen_) {
        const auto& object = placed[placed_seen_];
        const editor::MapElement* e = document_->object(object.index);
        if (!e) {
            continue;
        }
        const auto at = static_cast<std::size_t>(e - document_->elements().data());
        const model::MapObject& stored = document_->map().objects[object.index];
        Aabb local{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
        const auto merge = [&](const Aabb& box) {
            local.min = {std::min(local.min.x, box.min.x), std::min(local.min.y, box.min.y),
                         std::min(local.min.z, box.min.z)};
            local.max = {std::max(local.max.x, box.max.x), std::max(local.max.y, box.max.y),
                         std::max(local.max.z, box.max.z)};
        };
        if (object.prototype && object.prototype->status == assets::Prototype::Status::Ok) {
            for (const auto& part : object.prototype->parts) {
                if (part.model->render.indices.size() < 3) {
                    continue;
                }
                shapes_.add_mesh(e->id, part.model->render, object.world * part.transform);
                const auto moved = corners(part.model->render.bounds, part.transform);
                merge(around(moved.data(), moved.size()));
            }
        }
        Shape& shape = overlay_[at];
        if (local.min.x <= local.max.x) {
            shape.box = corners(local, object.world);
            shape.has_box = true;
        } else { // a broken prototype's placeholder
            shape.box = corners(stored.bounds, Mat4{});
            shape.has_box = true;
            shapes_.add_box(e->id, stored.bounds);
        }
        if (!shown(e->layer)) {
            for (const auto& part : object.parts) {
                scene_.instances.set_visible(part.id, false);
            }
        }
    }
}

void MapView::finish(Log& log) {
    complete_ = true;
    stream_->finish(scene_);
    // Objects whose prototype has no model (lights, sounds, markers): picked by where they are.
    std::vector<bool> drawn(document_->map().objects.size(), false);
    for (const auto& object : stream_->placed_objects()) {
        drawn[object.index] = true;
    }
    std::size_t bare = 0;
    for (std::size_t i = 0; i < drawn.size(); ++i) {
        if (drawn[i]) {
            continue;
        }
        const editor::MapElement* e = document_->object(i);
        const auto at = static_cast<std::size_t>(e - document_->elements().data());
        // Only the mark that is drawn: the stored bounds of an effect can cover what stands there.
        const Vec3 p = e->position;
        const Aabb box{{p.x - kMarker, p.y - kMarker, p.z - kMarker},
                       {p.x + kMarker, p.y + kMarker, p.z + kMarker}};
        shapes_.add_box(e->id, box);
        overlay_[at].box = corners(box, Mat4{});
        overlay_[at].has_box = true;
        overlay_[at].line = {e->position}; // a mark, since there is nothing to see
        ++bare;
    }
    log.add("map " + path_ + ": " + std::to_string(document_->elements().size()) + " things, " +
            std::to_string(document_->map().objects.size()) + " objects (" + std::to_string(bare) +
            " without a model)");
}

void MapView::pump(double budget_ms, Log& log) {
    if (stream_ && !complete_) {
        const bool done = stream_->pump(scene_, budget_ms);
        add_placed();
        if (done) {
            finish(log);
        }
    }
    // What could not be loaded; the first few, so that a broken mod does not fill the log.
    if (loaded()) {
        const auto warnings = loader_.warnings();
        constexpr std::size_t kShown = 20;
        for (; warnings_logged_ < std::min(warnings.size(), kShown); ++warnings_logged_) {
            log.add("warning: " + warnings[warnings_logged_]);
        }
        if (warnings.size() > kShown && warnings_logged_ == kShown) {
            log.add("warning: " + std::to_string(warnings.size() - kShown) + " more");
            ++warnings_logged_;
        }
    }
}

void MapView::set_shown(MapLayer layer, bool shown) {
    // Decals and detail polygons are drawn together.
    if (layer == MapLayer::Decals || layer == MapLayer::DetailPolygons) {
        shown_[static_cast<std::size_t>(MapLayer::Decals)] = shown;
        shown_[static_cast<std::size_t>(MapLayer::DetailPolygons)] = shown;
        scene_.overlays = shown;
        return;
    }
    shown_[static_cast<std::size_t>(layer)] = shown;
    if (!stream_ || !editor::is_object_layer(layer)) {
        return;
    }
    for (const auto& object : stream_->placed_objects()) {
        const editor::MapElement* e = document_->object(object.index);
        if (e && e->layer == layer) {
            for (const auto& part : object.parts) {
                scene_.instances.set_visible(part.id, shown);
            }
        }
    }
}

editor::PickView MapView::view(Vec2 size) const {
    return {scene_.camera.view(), scene_.camera.projection(size.x / std::max(1.0f, size.y)), size};
}

std::vector<editor::PickShapes::Hit> MapView::pick(Vec2 at, Vec2 size) const {
    if (!document_) {
        return {};
    }
    const float reach = ImGui::GetFontSize() * 0.4f;
    return shapes_.pick(view(size), at, reach, [this](editor::ElementId id) {
        const editor::MapElement* e = document_->find(id);
        return e && shown(e->layer);
    });
}

MapCheck MapView::check() {
    MapCheck out;
    if (!document_) {
        return out;
    }
    out.elements = document_->elements().size();
    out.objects = document_->map().objects.size();
    const render::OrbitCamera before = scene_.camera;
    const Vec2 size{1280, 800};
    for (const editor::MapElement& e : document_->elements()) {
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
        scene_.camera.target = target->point;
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

void MapView::frame_element(editor::ElementId id) {
    const editor::MapElement* e = document_ ? document_->find(id) : nullptr;
    if (!e) {
        return;
    }
    const Shape& shape = overlay_[static_cast<std::size_t>(e - document_->elements().data())];
    Aabb box{e->position, e->position};
    if (shape.has_box) {
        box = around(shape.box.data(), shape.box.size());
    } else if (!shape.line.empty()) {
        box = around(shape.line.data(), shape.line.size());
    }
    scene_.camera.target = (box.min + box.max) * 0.5f;
    const float radius = std::max(150.0f, render::length(box.max - box.min) / 2);
    scene_.camera.distance =
        std::clamp(radius / std::sin(scene_.camera.vertical_fov * 0.5f), scene_.zoom_min, scene_.zoom_max);
}

void MapView::frame_all() {
    const Aabb& b = scene_.world_bounds;
    const Vec3 center = (b.min + b.max) * 0.5f;
    const float radius = std::max(1.0f, render::length(b.max - b.min) / 2);
    scene_.camera.frame(center, radius);
    scene_.camera.distance = std::clamp(scene_.camera.distance, scene_.zoom_min, scene_.zoom_max);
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

    draw.PushClipRect(ImVec2(from.x, from.y), ImVec2(from.x + size.x, from.y + size.y), true);
    const auto& elements = document_->elements();
    for (std::size_t i = 0; i < elements.size(); ++i) {
        const MapLayer layer = elements[i].layer;
        const bool drawn_by_scene = layer == MapLayer::Decals || layer == MapLayer::DetailPolygons;
        if (shown(layer) && !drawn_by_scene && !overlay_[i].line.empty()) {
            lines(overlay_[i], color_of(layer), 1.0f);
        }
    }

    // The selection, over everything: the box of what stands, the outline of the rest.
    const ImU32 selected = IM_COL32(255, 210, 40, 255);
    for (const editor::ElementId id : selection.ids()) {
        const editor::MapElement* e = document_->find(id);
        if (!e) {
            continue;
        }
        const Shape& shape = overlay_[static_cast<std::size_t>(e - elements.data())];
        const float width = id == selection.primary() ? 2.5f : 1.5f;
        if (shape.has_box) {
            std::vector<Vec3> edge(2);
            constexpr int kEdges[12][2] = {{0, 1}, {1, 3}, {3, 2}, {2, 0}, {4, 5}, {5, 7},
                                           {7, 6}, {6, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
            for (const auto& k : kEdges) {
                edge[0] = shape.box[static_cast<std::size_t>(k[0])];
                edge[1] = shape.box[static_cast<std::size_t>(k[1])];
                editor::screen_segments(camera, edge, false, segments);
                for (const auto& [a, b] : segments) {
                    draw.AddLine(point(a), point(b), selected, width);
                }
            }
        }
        if (!shape.line.empty()) {
            lines(shape, selected, width + 0.5f);
        }
    }
    draw.PopClipRect();
}

} // namespace oe::editor_app
