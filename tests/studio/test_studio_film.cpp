// Clips, transitions, the project file, undo and the cinematic camera.
#include "oe/studio/evaluate.hpp"
#include "oe/studio/file.hpp"
#include "oe/studio/history.hpp"
#include "oe/studio/picture_sum.hpp"

#include <doctest/doctest.h>

#include <cmath>

using namespace oe;
using namespace oe::studio;

namespace {

// A vehicle driving north at 10 m/s over a slope.
class Road final : public SceneQuery {
  public:
    float height(float x, float) const override { return x * 0.02f; }
    std::optional<UnitState> unit(std::uint32_t id, double t) const override {
        if (id != 7 || t > 100) return std::nullopt;
        return UnitState{{0, static_cast<float>(t) * 625, 0}, {}};
    }
};

Project two_clips() {
    Project p;
    p.map = "maps/a.e4m";
    for (int i = 0; i < 2; ++i) {
        Clip clip;
        clip.replay = "one.oereplay";
        clip.in = 10;
        clip.out = 14;
        CameraRig camera;
        camera.kind = CameraKind::Follow;
        camera.unit = 7;
        clip.cameras.push_back(camera);
        add_clip(p, clip);
    }
    p.clips[0].transition = {TransitionKind::Crossfade, 1};
    return p;
}

} // namespace

TEST_CASE("studio: clips overlap by their crossfade") {
    const Project p = two_clips();
    CHECK(clip_start(p, 1) == doctest::Approx(3));
    CHECK(film_duration(p) == doctest::Approx(7));
    const Road road;
    FilmFrame frame;
    evaluate(p, 2.5, road, frame);
    CHECK(frame.view.clip == 0);
    CHECK_FALSE(frame.next);
    evaluate(p, 3.5, road, frame);
    CHECK(frame.view.clip == 0);
    REQUIRE(frame.next);
    CHECK(frame.next->clip == 1);
    CHECK(frame.mix == doctest::Approx(0.5));
    CHECK(frame.next->replay_time == doctest::Approx(10.5));
    evaluate(p, 4.0, road, frame);
    CHECK(frame.view.clip == 1);
    CHECK_FALSE(frame.next);
    evaluate(p, 99, road, frame);
    CHECK(frame.view.replay_time == doctest::Approx(14));
}

TEST_CASE("studio: splitting a clip keeps what it shows") {
    Project p = two_clips();
    const std::uint32_t clip = p.clips[1].id;
    Key slow;
    slow.value = {0.5f, 0, 0, 0};
    REQUIRE(set_key(p, {clip, 0, 0, "speed"}, slow));
    const double whole = clip_duration(p.clips[1]);
    const double replay = replay_at(p.clips[1], 5);
    REQUIRE(split_clip(p, clip, 3) != 0u);
    CHECK(clip_duration(p.clips[1]) == doctest::Approx(3));
    CHECK(clip_duration(p.clips[2]) == doctest::Approx(whole - 3));
    CHECK(replay_at(p.clips[2], 2) == doctest::Approx(replay));
}

TEST_CASE("studio: a project file reads back the same") {
    Project p = two_clips();
    const std::uint32_t clip = p.clips[0].id;
    const std::uint32_t camera = p.clips[0].cameras[0].id;
    Key k;
    k.time = 1;
    k.value = {35, 0, 0, 0};
    k.ease = Ease::Bezier;
    k.out = {0.5f, 0.25f};
    REQUIRE(set_key(p, {clip, camera, 0, "lens.focal"}, k));
    REQUIRE(set_key(p, {clip, 0, 0, "world.hour"}, k));
    for (const char* id : {"world.wetness", "world.puddles"}) {
        Key start;
        start.ease = Ease::Linear;
        REQUIRE(set_key(p, {clip, 0, 0, id}, start));
        Key end;
        end.time = 2;
        end.value[0] = 1;
        REQUIRE(set_key(p, {clip, 0, 0, id}, end));
    }
    add_light(p, clip, {});
    Title title;
    title.text = "Fire \"one\"";
    add_title(p, title);
    Sound sound;
    sound.file = "music.ogg";
    add_sound(p, sound);
    const auto read = read_project(write_project(p));
    REQUIRE(read);
    CHECK(read->warnings.empty());
    CHECK(read->project == p);
    FilmFrame frame;
    evaluate(read->project, 1, Road{}, frame);
    CHECK(frame.view.overrides.wetness == 0.5f);
    CHECK(frame.view.overrides.puddles == false);
    CHECK_FALSE(frame.view.overrides.rain);
    evaluate(read->project, 2, Road{}, frame);
    CHECK(frame.view.overrides.puddles == true);
    evaluate(read->project, 4, Road{}, frame);
    CHECK_FALSE(frame.view.overrides.puddles.has_value());
    CHECK_FALSE(frame.view.overrides.wetness.has_value());
    CHECK_FALSE(read_project("format = 2"));
    const auto odd = read_project("format = 1\nstrange = nan\n[[clip]]\nin = nan\n");
    REQUIRE(odd);
    CHECK(odd->warnings.size() == 2);
}

TEST_CASE("studio: a merged drag is one undo step") {
    Project p = two_clips();
    const Project before = p;
    History history;
    const std::uint32_t clip = p.clips[0].id;
    for (int i = 1; i <= 5; ++i) {
        history.edit(p, "Trim", "trim", [clip, i](Project& x) { find_clip(x, clip)->out = 14 + i; });
    }
    history.seal();
    CHECK(history.undo(p));
    CHECK(p == before);
    CHECK_FALSE(history.can_undo());
    CHECK(history.redo(p));
    CHECK(p.clips[0].out == 19.0);
    CHECK_FALSE(history.edit(p, "Nothing", "", [](Project&) {}));
}

TEST_CASE("studio: the cinematic camera stays above the ground with the vehicle in frame") {
    const Road road;
    CinematicCamera camera(3);
    int previous = -1;
    std::uint32_t index = 0xffffffffu;
    VehicleState vehicle;
    vehicle.speed = 625;
    for (int i = 0; i < 3000; ++i) {
        vehicle.position.y += 62.5f;
        const CinematicPose& pose = camera.update(vehicle, 0.1f, road);
        CHECK(pose.eye.z >= road.height(pose.eye.x, pose.eye.y));
        const render::Quat q = aim_orientation(pose.eye, pose.aim);
        const Vec3 forward = render::rotate(q, {0, 0, -1});
        Vec3 to{vehicle.position.x - pose.eye.x, vehicle.position.y - pose.eye.y,
                vehicle.position.z + 60 - pose.eye.z};
        const float along = to.x * forward.x + to.y * forward.y + to.z * forward.z;
        const float distance = std::sqrt(to.x * to.x + to.y * to.y + to.z * to.z);
        // Within the half angle of a 16:9 picture.
        CHECK(std::acos(along / distance) < std::atan(1.78f * 12 / pose.focal_mm));
        if (camera.cut().index != index) {
            CHECK(static_cast<int>(camera.cut().shot) != previous);
            CHECK(camera.cut().duration >= 3.0f);
            CHECK(camera.cut().duration <= 6.0f);
            previous = static_cast<int>(camera.cut().shot);
            index = camera.cut().index;
        }
    }
}

TEST_CASE("studio: lightning and unit looks are saved, split and shown") {
    Project p = two_clips();
    const std::uint32_t id = p.clips[0].id;
    const std::uint32_t late = add_bolt(p, id, {3, {1, 2, 0}, 0});
    const std::uint32_t early = add_bolt(p, id, {1, {4, 5, 0}, 0});
    REQUIRE(late != 0);
    CHECK(late != early);
    CHECK(p.clips[0].bolts.front().seed == early);
    p.clips[0].units = {{7, true, UnitBlue::Recorded}, {9, false, UnitBlue::Off}};

    const auto read = read_project(write_project(p));
    REQUIRE(read);
    CHECK(read->warnings.empty());
    CHECK(read->project == p);

    ClipView view;
    evaluate_clip(p, 0, 1.25, 1.25, Road{}, view);
    REQUIRE(view.bolts.size() == 1);
    CHECK(view.bolts[0].seed == early);
    CHECK(view.bolts[0].time == doctest::Approx(0.25));
    CHECK(view.units == p.clips[0].units);

    REQUIRE(split_clip(p, id, 2) != 0);
    CHECK(p.clips[0].bolts.size() == 1);
    REQUIRE(p.clips[1].bolts.size() == 1);
    CHECK(p.clips[1].bolts[0].time == doctest::Approx(1));
    CHECK(p.clips[1].units == p.clips[0].units);
}

TEST_CASE("studio: many pictures of a frame are averaged in linear light") {
    PictureSum sum;
    const model::Image black{1, 1, {0, 0, 0, 255}}, white{1, 1, {255, 255, 255, 255}}, grey{1, 1, {90, 120, 30, 255}};
    CHECK(sum.add(black));
    CHECK(sum.add(white));
    CHECK_FALSE(sum.add({2, 1, std::vector<std::uint8_t>(8)}));
    CHECK(sum.take().rgba == std::vector<std::uint8_t>{188, 188, 188, 255}); // half the light
    for (int i = 0; i < 32; ++i) CHECK(sum.add(grey));
    CHECK(sum.take() == grey);
    CHECK(sum.count() == 0);
}
