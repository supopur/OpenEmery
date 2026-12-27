#include "oe/render/daylight.hpp"
#include "oe/render/frame.hpp"
#include "oe/render/look.hpp"
#include "oe/render/sky.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

using namespace oe;
using model::LookParam;

namespace {
constexpr double kHour = 3600;

float luma(const Vec3& c) {
    return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
}

render::FrameParams frame_at_noon() {
    render::FrameParams frame;
    frame.projection.m[0][0] = frame.projection.m[1][1] = 1;
    frame.projection.m[3][3] = 0;
    return frame;
}

render::FrameParams sky_at(double hours, const model::LookValues& values = {}, float ambient = 0.3f) {
    render::FrameParams frame = frame_at_noon();
    frame.sky_ambient = {ambient, ambient, ambient};
    render::SkyInput input;
    input.seconds = hours * kHour;
    input.cycle = {20 * 3600.0f, 6 * 3600.0f};
    render::SkyCache cache;
    render::apply_sky(values, frame, input, cache);
    return frame;
}

void set(model::LookValues& values, LookParam p, float v) {
    values.at(p) = {v, v, v};
}
} // namespace

TEST_CASE("sky: the sun rises, stands highest between, sets and stays under at night") {
    const auto at = [](double h) { return render::sun_elevation(h * kHour, 6 * kHour, 20 * kHour, 50); };
    CHECK(at(6) == doctest::Approx(0).epsilon(0.01));
    CHECK(at(13) == doctest::Approx(50));
    CHECK(std::fabs(at(20)) < 0.01f);
    CHECK(at(1) == doctest::Approx(-40));
    CHECK(at(23) < -10);
    CHECK(at(5) < 0);
    CHECK(at(24 + 13) == doctest::Approx(50));
}

TEST_CASE("sky: a clear day is blue, its low sun red, and no direction is broken") {
    const Vec3 high{0, 0.6f, 0.8f}, low{0, 0.9995f, 0.03f};
    const Vec3 up = render::clear_sky({0, 0, 1}, high, 1);
    CHECK(up.z > 1.5f * up.x);
    const Vec3 noon = render::sun_transmittance(high, 1, 0), dusk = render::sun_transmittance(low, 1, 0);
    CHECK(noon.z > 0.5f * noon.x);
    CHECK(dusk.z < 0.2f * dusk.x);
    CHECK(luma(dusk) < luma(noon));
    for (int k = 0; k < 200; ++k) {
        const float a = static_cast<float>(k) * 0.7f, z = static_cast<float>(k % 21) / 10 - 1;
        const float r = std::sqrt(std::max(1 - z * z, 0.0f));
        const float el = static_cast<float>(k % 13) / 6 - 1;
        const Vec3 c = render::clear_sky({r * std::cos(a), r * std::sin(a), z},
                                         {std::sqrt(std::max(1 - el * el, 0.0f)), 0, el}, 3);
        CHECK(std::isfinite(luma(c)));
        CHECK(luma(c) >= 0);
    }
}

TEST_CASE("sky: it is as bright as the map's light, and every hour and weather is finite") {
    CHECK(sky_at(13).sky.strength == doctest::Approx(2 * sky_at(13, {}, 0.15f).sky.strength));
    for (double h = 0; h < 24; h += 0.25) {
        for (const float cover : {0.0f, 0.5f, 1.0f}) {
            model::LookValues values;
            set(values, LookParam::CloudCover, cover);
            const auto frame = sky_at(h, values);
            REQUIRE(frame.sky.enabled);
            for (const Vec4& v : frame.sky.block) {
                CHECK(std::isfinite(v.x + v.y + v.z + v.w));
            }
            CHECK(luma(frame.background) > 0);
            CHECK(luma(frame.background) < 1.5f);
        }
    }
}

TEST_CASE("sky: by default the light of the scene is left alone, `sky.light` colours it") {
    const auto plain = sky_at(13);
    CHECK(plain.sky_ambient.x == 0.3f);
    CHECK(plain.lights[0].color.x == render::FrameParams{}.lights[0].color.x);
    model::LookValues values;
    set(values, LookParam::SkyLight, 1);
    set(values, LookParam::CloudCover, 0);
    const auto coloured = sky_at(13, values);
    CHECK(coloured.sky_ambient.z > coloured.sky_ambient.x);
    CHECK(luma(coloured.sky_ambient) == doctest::Approx(0.3f).epsilon(0.02));
    set(values, LookParam::CloudCover, 1);
    const auto closed = sky_at(13, values);
    CHECK(luma(closed.lights[0].color) < 0.4f * luma(coloured.lights[0].color));
}

TEST_CASE("sky: it can be switched off by the player and by the look") {
    model::LookValues values;
    set(values, LookParam::Sky, 0);
    CHECK_FALSE(sky_at(13, values).sky.enabled);
    render::FrameParams frame = frame_at_noon();
    const Vec3 before = frame.background;
    render::SkyInput input;
    input.quality = render::SkyQuality::Off;
    render::SkyCache cache;
    render::apply_sky({}, frame, input, cache);
    CHECK_FALSE(frame.sky.enabled);
    CHECK(frame.background.x == before.x);
}

TEST_CASE("sky: fog weather keeps its colour") {
    render::FrameParams frame = frame_at_noon();
    frame.background = {0.5f, 0.4f, 0.3f};
    frame.fog_start = 0;
    frame.fog_end = 12000;
    render::SkyCache cache;
    render::apply_sky({}, frame, {}, cache);
    CHECK(frame.background.x == 0.5f);
    CHECK(frame.sky.block[14].z > 0.9f);
    CHECK(frame.sky.block[15].y * frame.sky.strength == doctest::Approx(0.4f));
}

TEST_CASE("sky: pictures glide through the day and weather lies over them") {
    model::Look look;
    look.sky_images = {{6 * kHour, "a.hdr"}, {18 * kHour, "b.hdr"}};
    look.weather_sky_images[0] = "rain.hdr";
    render::LookMoment moment;
    moment.seconds = 9 * kHour;
    auto mix = render::sky_images_at(look, moment);
    CHECK(mix.from == "a.hdr");
    CHECK(mix.to == "b.hdr");
    CHECK(mix.t == doctest::Approx(0.25f));
    moment.rain = 0.8f;
    mix = render::sky_images_at(look, moment);
    CHECK(mix.from == "a.hdr");
    CHECK(mix.to == "rain.hdr");
    CHECK(mix.t == doctest::Approx(0.8f));
}

TEST_CASE("sky: a picture is stored within its size, with its mean light from above") {
    model::FloatImage image{4, 2, std::vector<float>(24, 0.0f)};
    for (std::size_t i = 0; i < 12; ++i) {
        image.rgb[i] = 4.0f; // the upper half
    }
    Vec3 mean;
    const auto stored = render::encode_sky_image(image, mean);
    REQUIRE(stored.valid());
    CHECK(stored.width == 4);
    CHECK(mean.x == doctest::Approx(4));
    const float root =
        static_cast<float>(stored.rgba[0]) / 255 * static_cast<float>(stored.rgba[3]) / 255 * 8;
    CHECK(root * root == doctest::Approx(4).epsilon(0.03));
    // A small sun hardly changes how bright the picture counts.
    model::FloatImage sunny{64, 32, std::vector<float>(std::size_t{64} * 32 * 3, 0.5f)};
    for (std::size_t i = 0; i < 6; ++i) {
        sunny.rgb[(std::size_t{8} * 64 + 20) * 3 + i] = 50000.0f;
    }
    CHECK((render::encode_sky_image(sunny, mean), mean.x) == doctest::Approx(0.5).epsilon(0.05));
    image.rgb[0] = std::nanf("");
    image.rgb[1] = -5;
    CHECK(std::isfinite((render::encode_sky_image(image, mean), mean.x)));
    CHECK(render::encode_sky_image({}, mean).width == 0);
}

TEST_CASE("sky: the cloud noise is spread evenly") {
    const auto noise = render::make_cloud_noise();
    constexpr std::size_t kCount =
        std::size_t{render::kCloudNoiseSize} * render::kCloudNoiseSize * render::kCloudNoiseSize;
    REQUIRE(noise.size() == kCount * 2);
    std::size_t above = 0;
    for (std::size_t i = 0; i < kCount; ++i) {
        above += noise[i * 2] > 178 ? 1 : 0;
    }
    CHECK(static_cast<double>(above) / kCount == doctest::Approx(0.3).epsilon(0.03));
}

TEST_CASE("sky: sunrise and sunset follow a dim map's light too") {
    // Grey 50 at night, up to 150 at noon in even steps between 6 and 18 o'clock.
    model::Image gradient{1, 96, {}};
    for (int y = 0; y < 96; ++y) {
        const float h = (static_cast<float>(y) + 0.5f) / 4;
        const float up = std::max(1 - std::fabs(h - 12) / 6, 0.0f);
        const auto v = static_cast<std::uint8_t>(50 + 100 * up);
        gradient.rgba.insert(gradient.rgba.end(), {v, v, v, 255});
    }
    const auto cycle = render::sun_cycle(gradient);
    CHECK(cycle.night_to / 3600 == doctest::Approx(7.5).epsilon(0.03));
    CHECK(cycle.night_from / 3600 == doctest::Approx(16.5).epsilon(0.02));
    CHECK(render::sun_cycle({}).night_from == doctest::Approx(19.5 * 3600));
}
