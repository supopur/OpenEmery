#include "ray_view.hpp"

#include "scene.hpp"
#include "oe/drivers/ray_device.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace oe::viewer {
namespace {

using namespace render;
using Clock = std::chrono::steady_clock;

// The least time between two updates.
constexpr auto kGpuInterval = std::chrono::milliseconds(33);
constexpr auto kCpuInterval = std::chrono::milliseconds(100);

bool finite(Vec3 v) {
    return std::abs(v.x) < 1e9f && std::abs(v.y) < 1e9f && std::abs(v.z) < 1e9f;
}

float snow_at(const GroundWeatherFrame& ground, Vec3 p) {
    if (ground.snow_all >= 0) return ground.snow_all;
    if (!ground.snow || !(ground.cell > 0)) return 0;
    const float x = (p.x - ground.origin_x) / ground.cell, y = (p.y - ground.origin_y) / ground.cell;
    if (!(x >= 0 && y >= 0 && x < static_cast<float>(ground.width) && y < static_cast<float>(ground.height))) {
        return 0;
    }
    return static_cast<float>(
               ground.snow[static_cast<std::size_t>(y) * ground.width + static_cast<std::size_t>(x)]) /
           255;
}

} // namespace

void RayView::release(drivers::Renderer& gpu) {
    worker_.reset(); // joins: the device and its structures go with it
    if (width_) gpu.destroy_texture(texture_);
    width_ = height_ = 0;
    if (occlusion_on_) gpu.set_ray_occlusion({}, {}, 0, 0);
    occlusion_on_ = false;
    output_ = {};
    moved_.clear();
    terrain_.reset();
    terrain_source_ = nullptr;
    reason_.clear();
}

void RayView::gather(Scene& scene, drivers::Renderer& gpu, const RaySettings& settings,
                     const FrameParams& frame, bool complete, RayInput& input) {
    input.clear();
    input.settings = settings;
    input.view = frame.view;
    input.projection = frame.projection;
    input.eye = frame.eye;
    input.pivot = scene.camera.pivot;
    input.complete = complete;
    input.has_sun = false;
    input.sun = {0, 0, 1};
    input.direct = {};
    input.ambient = frame.sky_ambient;
    const std::uint32_t lights = std::min(frame.light_count, kMaxLights);
    for (std::uint32_t i = 0; i < lights; ++i) {
        const Light& light = frame.lights[i];
        if (light.type == Light::Type::Directional) {
            if (!input.has_sun) {
                input.has_sun = true;
                input.sun = normalize(light.direction * -1);
                input.direct = light.color;
            }
        } else {
            input.lights.push_back({light.position, light.color, light.range});
        }
    }
    input.daylight_on = frame.daylight_on && input.has_sun;
    input.daylight = frame.daylight;
    input.snow = snow_at(frame.ground, scene.camera.pivot);
    input.water_visible = frame.water_quality != 0;
    if (scene.terrain && !scene.terrain->heights.empty()) {
        if (terrain_source_ != scene.terrain->heights.data()) {
            terrain_source_ = scene.terrain->heights.data();
            terrain_ = std::make_shared<model::Heightfield>(*scene.terrain);
        }
        input.terrain = terrain_;
    }
    if (settings.emergency && frame.object_lights) {
        const LightFrame& objects = *frame.object_lights;
        for (const ShadowCandidate& lamp : objects.ray_candidates) {
            if (!finite(lamp.origin) || lamp.object >= objects.objects.size()) continue;
            input.lamps.push_back(
                {lamp.origin, lamp.id, vehicle_body(objects.objects[lamp.object].rows, lamp.body)});
        }
    }
    // Publish only the latest sampled pose when a ray frame is actually requested.
    for (const auto& entry : scene.pose_pool) {
        for (const auto& pose : entry.second) {
            if (!pose->ray_dirty || pose.use_count() == 1) continue;
            scene.ray_models.update_vertices(pose->mesh, pose->vertices);
            pose->ray_dirty = false;
        }
    }
    const auto bones = gpu.bone_rows();
    scene.instances.for_each_with_id(
        CullFilter{}, [&](InstanceSet::Id id, std::uint32_t mesh, const GpuInstance& instance, const Vec4&,
                          bool dynamic) {
            auto model = scene.ray_models.find(mesh);
            if (!model) return;
            RayInstanceInput out;
            std::copy_n(&instance.rows[0][0], 12, &out.rows[0][0]);
            out.id = id;
            out.dynamic = dynamic;
            out.burn = instance.burn;
            if (model->bones && instance.bone_base != kRigidVehicle) {
                const std::size_t first = std::size_t{instance.bone_base} * 12;
                const std::size_t count = std::size_t{model->bones} * 12;
                if (first <= bones.size() && count <= bones.size() - first) {
                    out.palette_first = static_cast<std::uint32_t>(input.palettes.size());
                    out.palette_floats = static_cast<std::uint32_t>(count);
                    input.palettes.insert(input.palettes.end(), bones.begin() + static_cast<std::ptrdiff_t>(first),
                                          bones.begin() + static_cast<std::ptrdiff_t>(first + count));
                }
            }
            out.model = std::move(model);
            input.instances.push_back(std::move(out));
        });
}

void RayView::present(drivers::Renderer& gpu, const Scene& scene, bool fresh) {
    if (fresh) {
        moved_.assign(output_.movers.size(), 0);
        if (output_.occlusion_changed) {
            gpu.set_ray_occlusion(output_.occlusion_cells, output_.occlusion_origin, output_.occlusion_step,
                                  output_.occlusion_side);
            occlusion_on_ = output_.occlusion_side != 0;
        }
        const RayStats& stats = output_.stats;
        if (stats.reason != reason_) {
            reason_ = stats.reason;
            if (!reason_.empty()) {
                notice_ = "Ray tracing on the CPU: " + reason_;
                std::fprintf(stderr, "%s\n", notice_->c_str());
            }
        }
    }
    if (output_.pixels.empty()) return;
    // What moved since it was traced takes its shadow and reflection with it.
    bool changed = false;
    for (std::size_t i = 0; i < output_.movers.size() && i < moved_.size(); ++i) {
        if (!moved_[i] && ray_mover_moved(output_.movers[i], scene.instances)) {
            moved_[i] = 1;
            changed = true;
        }
    }
    if (!fresh && !changed) return;
    if (std::find(moved_.begin(), moved_.end(), std::uint8_t{1}) != moved_.end()) {
        static_cast<void>(ray_drop_moved(output_, moved_));
    }
    const unsigned width = output_.stats.width, height = output_.stats.height;
    if (width != width_ || height != height_) {
        if (width_) gpu.destroy_texture(texture_);
        width_ = height_ = 0;
        auto texture = gpu.create_stream_texture(width, height * kRayPlanes);
        if (!texture) {
            output_.stats.reason = texture.error().message;
            return;
        }
        texture_ = *texture;
        width_ = width;
        height_ = height;
    }
    gpu.update_stream_texture(texture_, output_.pixels);
}

void RayView::update(Scene& scene, drivers::Renderer& gpu, const RaySettings& settings, FrameParams& frame,
                     bool synchronous) {
    const bool anything = settings.shadows || settings.reflections || settings.indirect || settings.emergency ||
                          settings.sky_occlusion;
    if (settings.mode == RayMode::Off || !anything || (!scene.terrain && !scene.preview_floor)) {
        release(gpu);
        return;
    }
    if (!finite(scene.camera.pivot) || !finite(frame.eye)) return;
    if (!worker_) {
        worker_ = std::make_unique<RayWorker>([adapter = gpu.adapter_name()](std::string& reason) {
            return drivers::make_ray_device(adapter, reason);
        });
    }
    if (!settings.sky_occlusion && occlusion_on_) {
        gpu.set_ray_occlusion({}, {}, 0, 0);
        occlusion_on_ = false;
    }
    bool fresh = worker_->take(output_, synchronous);
    const auto now = Clock::now();
    if (worker_->idle() && (synchronous || (!freeze && (now >= next_ || settings != output_.settings)))) {
        if (fresh) present(gpu, scene, true);
        gather(scene, gpu, settings, frame, synchronous, worker_->input());
        worker_->submit();
        next_ = now + (output_.stats.backend == RayBackendKind::Gpu ? kGpuInterval : kCpuInterval);
        fresh = worker_->take(output_, synchronous);
    }
    present(gpu, scene, fresh);
    if (!width_ || output_.pixels.empty() || settings != output_.settings) return;
    frame.ray_debug = static_cast<std::uint32_t>(debug);
    frame.ray_texture = texture_;
    frame.ray_projection = output_.projection;
    // Matched once per vehicle: their order changes as they pass the camera.
    if (frame.object_lights) {
        const auto captured =
            std::span<const RaySource>(output_.sources).first(std::min<std::size_t>(output_.stats.sources,
                                                                                    output_.sources.size()));
        const auto& candidates = frame.object_lights->ray_candidates;
        for (std::size_t i = 0; i < std::min(candidates.size(), frame.ray_links.size()); ++i) {
            const Vec2 link = ray_link(captured, {candidates[i].origin, candidates[i].id});
            frame.ray_links[i] = {link.x, link.y, 0, 0};
        }
    }
}

} // namespace oe::viewer
