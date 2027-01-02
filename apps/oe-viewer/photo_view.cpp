#include "photo_view.hpp"

#include "oe/codec/image/image.hpp"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <vector>

namespace oe::viewer {

using render::operator+;
using render::operator-;
using render::operator*;

namespace {

// The folder `OpenEmery` in the player's pictures: photo_<date>_<time>[_n].png
Result<std::string> save_picture(const model::Image& picture) {
    auto folder = drivers::pictures_folder();
    if (!folder) {
        return folder.error();
    }
    auto png = codec::image::write_png(picture);
    if (!png) {
        return png.error();
    }
    const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char stamp[32];
    std::strftime(stamp, sizeof stamp, "%Y-%m-%d_%H-%M-%S", &local);
    const std::string base = *folder + "photo_" + stamp;
    std::string name = base + ".png";
    const auto path = [](const std::string& utf8) {
        return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
    };
    std::error_code ec;
    for (int i = 2; std::filesystem::exists(path(name), ec); ++i) {
        name = base + "_" + std::to_string(i) + ".png";
    }
    std::ofstream out(path(name), std::ios::binary);
    out.write(reinterpret_cast<const char*>(png->data()), static_cast<std::streamsize>(png->size()));
    out.close();
    if (!out) {
        return make_error("cannot write " + name);
    }
    return name;
}

} // namespace

void PhotoView::enter(drivers::Renderer& gpu, AssetLoader& loader, Scene& scene, SimView& sim, float fog) {
    GameLink* game = sim.game();
    if (open() || !game) {
        return;
    }
    const auto latest = game->view().latest;
    if (!latest) {
        return;
    }
    PhotoStart start;
    start.camera = scene.camera;
    start.hour = static_cast<float>(scene.day_seconds / 3600.0);
    start.sun_azimuth = scene.sun_azimuth;
    start.sun_height = scene.sun_elevation;
    const auto& w = latest->weather_now;
    start.rain = w.rain;
    start.snow = w.snow;
    start.storm = w.storm;
    start.wind_x = w.wind_x;
    start.wind_y = w.wind_y;
    start.fog = std::max(fog, latest->weather.fog);
    start.look = scene.look.current();
    start.can_step = true;
    if (auto folder = drivers::preferences_folder("looks")) {
        start.presets_folder = *folder;
    }
    resume_ = !sim.lan() && !game->paused();
    if (resume_) {
        game->set_paused(true);
    }
    sim.hold(true);
    route_ = sim.route_shown();
    roads_ = sim.roads_shown();
    sim.show_route(false);
    sim.show_roads(scene, false);
    steps_due_ = 0;
    taking_ = false;
    view_.open(scene);
    mode_.enter(gpu, loader, start);
}

void PhotoView::leave(Scene& scene, SimView& sim) {
    if (!open()) {
        return;
    }
    mode_.leave();
    taking_ = false;
    view_.close(scene);
    sim.show_route(route_);
    sim.show_roads(scene, roads_);
    sim.hold(false);
    if (GameLink* game = sim.game(); game && resume_) {
        game->set_paused(false);
    }
    resume_ = false;
}

bool PhotoView::frame(const drivers::InputFrame& input, std::uint32_t width, std::uint32_t height, float dt,
                      Scene& scene, const MapStream& stream, SimView& sim) {
    taking_ = stepped_ = false;
    GameLink* game = sim.game();
    if (!game) {
        leave(scene, sim);
        return false;
    }
    PhotoScene ask;
    ask.distance = [&](float x, float y) -> std::optional<float> {
        const auto& cam = scene.camera;
        const auto& seen = mode_.picture();
        x -= seen.x0;
        y -= seen.y0;
        const auto pw = static_cast<std::uint32_t>(seen.width()), ph = static_cast<std::uint32_t>(seen.height());
        const Vec2 size{seen.width(), seen.height()};
        const Vec3 origin = cam.eye();
        const Vec3 direction = render::normalize(cam.point_at({x, y}, size, 1000) - origin);
        std::optional<float> nearest;
        if (const auto ground = game->ground_hit(origin, direction)) {
            nearest = cam.depth_of(*ground);
        }
        std::vector<MapStream::PickHit> hits;
        stream.pick_scenery(origin, direction, hits);
        for (const auto& hit : hits) {
            const float depth = cam.depth_of(origin + direction * hit.distance);
            if (depth > 0 && (!nearest || depth < *nearest)) {
                nearest = depth;
            }
        }
        // Units stand in front of what the scenery's rays find.
        if (const auto unit = sim.hovered(scene, stream, x, y, pw, ph); unit.id) {
            if (const auto* box = sim.pick_box(unit.id)) {
                const float depth = cam.depth_of(box->position);
                if (depth > 0 && (!nearest || depth < *nearest)) {
                    nearest = depth;
                }
            }
        }
        return nearest;
    };
    ask.unit_at = [&](float x, float y) -> std::optional<std::uint32_t> {
        const auto& seen = mode_.picture();
        const auto unit = sim.hovered(scene, stream, x - seen.x0, y - seen.y0,
                                      static_cast<std::uint32_t>(seen.width()),
                                      static_cast<std::uint32_t>(seen.height()));
        if (!unit.id || unit.scenery) {
            return {};
        }
        return unit.id.value;
    };
    ask.unit_position = [&](std::uint32_t id) -> std::optional<Vec3> {
        const auto* box = sim.pick_box(sim::ObjectId{id});
        return box ? std::optional<Vec3>(box->position) : std::nullopt;
    };
    const auto answer = mode_.frame(input, width, height, dt, ask);
    if (answer.close) {
        leave(scene, sim);
        return false;
    }
    if (answer.step) {
        // In a network game time went on by itself; alone the server makes a tick, which comes later.
        stepped_ = sim.step_held();
        if (!stepped_ && sim.lan()) {
            mode_.told("No newer moment yet");
        } else if (!stepped_) {
            game->step();
            ++steps_due_;
        }
    } else if (steps_due_ > 0 && sim.step_held()) {
        stepped_ = true;
        --steps_due_;
    }
    if (answer.take) {
        taking_ = true;
        width_ = answer.width;
        height_ = answer.height;
    }
    view_.set_taking(taking_);
    view_.show(mode_.shot(), mode_.overrides(), scene);
    return true;
}

render::FrameParams::Part PhotoView::part() const {
    const auto& r = mode_.picture();
    if (r.width() <= 0 || r.height() <= 0) {
        return {};
    }
    return {static_cast<std::uint32_t>(std::max(0.0f, r.x0)), static_cast<std::uint32_t>(std::max(0.0f, r.y0)),
            static_cast<std::uint32_t>(r.width()), static_cast<std::uint32_t>(r.height())};
}

void PhotoView::take(const Result<model::Image>& picture) {
    taking_ = false;
    if (!picture) {
        mode_.told("No picture: " + picture.error().message);
        return;
    }
    const auto saved = save_picture(*picture);
    mode_.told(saved ? "Saved" : saved.error().message);
}

} // namespace oe::viewer
