#include "oe/codec/legacy/particle.hpp"
#include "oe/vfs/vfs.hpp"
#include "oe/render/fire.hpp"
#include "oe/render/instances.hpp"
#include "oe/render/math.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <set>

using namespace oe;
using render::FireEffects;
using render::FireQuality;
using render::ParticleKind;
using render::operator-;

namespace {

render::FireView view_at(Vec3 eye, Vec3 target, float aspect = 16.0f / 9.0f) {
    render::FireView v;
    v.eye = eye;
    v.focus = target;
    const Mat4 view = render::look_at(eye, target, {0, 0, 1});
    const Mat4 proj = render::perspective_reverse_z(0.9f, aspect, 10);
    v.frustum = render::frustum_from(render::operator*(proj, view));
    v.pixels_per_unit_at_1 = 1440.0f / (2 * std::tan(0.45f));
    return v;
}

model::FireEmitter fire(std::uint32_t id, Vec3 p, float radius = 60, model::FireType type = model::FireType::Solid) {
    model::FireEmitter f;
    f.id = id;
    f.position = p;
    f.radius = radius;
    f.intensity = 1;
    f.smoke = 0.7f;
    f.type = type;
    return f;
}

model::AgentStream stream(std::uint32_t id, model::AgentKind kind, Vec3 nozzle, Vec3 target, bool hits_fire = true) {
    model::AgentStream s;
    s.id = id;
    s.kind = kind;
    s.nozzle = nozzle;
    s.target = target;
    s.hits_fire = hits_fire;
    return s;
}

std::size_t count_kind(const render::ParticleFrame& f, ParticleKind k) {
    std::size_t n = 0;
    for (const auto& e : f.emitters) {
        n += e.misc[0] == static_cast<float>(k) ? 1 : 0;
    }
    return n;
}

} // namespace

TEST_CASE("a fire in view gives smoke, flames, embers and a light; out of view nothing") {
    FireEffects fx;
    model::FireFrame frame;
    frame.emitters.push_back(fire(1, {0, 0, 0}));
    const auto view = view_at({0, -1500, 1200}, {0, 0, 0});
    fx.update(frame, view, 10.0, 1.0f / 60);
    const auto& p = fx.particles();
    CHECK(count_kind(p, ParticleKind::Smoke) == 1);
    CHECK(count_kind(p, ParticleKind::Flame) == 1);
    CHECK(count_kind(p, ParticleKind::Ember) == 1);
    CHECK(count_kind(p, ParticleKind::Glow) == 1);
    CHECK(count_kind(p, ParticleKind::Haze) == 1);
    CHECK(p.haze);
    CHECK(fx.lights().size() == 1);
    CHECK(p.particles == p.blocks.size() * render::kParticleBlock);
    // Every block names an emitter, and each emitter's blocks start at its first block.
    for (std::uint32_t e = 0; e < p.emitters.size(); ++e) {
        const auto first = static_cast<std::uint32_t>(p.emitters[e].misc[2]);
        REQUIRE(first < p.blocks.size());
        CHECK(p.blocks[first] == e);
        const auto n = static_cast<std::uint32_t>(p.emitters[e].shape[3]);
        CHECK(n >= 1);
        CHECK(first + (n + render::kParticleBlock - 1) / render::kParticleBlock <= p.blocks.size());
    }

    // Behind the camera.
    fx.update(frame, view_at({0, 6000, 1200}, {0, 9000, 1200}), 10.0, 1.0f / 60);
    CHECK(fx.particles().emitters.size() <= 1); // at most the scorch mark under it
    CHECK(count_kind(fx.particles(), ParticleKind::Flame) == 0);
}

TEST_CASE("fire quality: off draws nothing, low has no haze or glow and fewer lights") {
    model::FireFrame frame;
    for (std::uint32_t i = 0; i < 12; ++i) {
        frame.emitters.push_back(fire(i + 1, {static_cast<float>(i) * 900.0f - 5000, 0, 0}));
    }
    const auto view = view_at({0, -9000, 5000}, {0, 0, 0});
    FireEffects off({.quality = FireQuality::Off});
    off.update(frame, view, 1.0, 0.016f);
    CHECK(off.particles().particles == 0);
    CHECK(off.lights().empty());
    FireEffects low({.quality = FireQuality::Low});
    low.update(frame, view, 1.0, 0.016f);
    CHECK_FALSE(low.particles().haze);
    CHECK(count_kind(low.particles(), ParticleKind::Glow) == 0);
    CHECK(low.lights().size() <= low.settings().lights_low);
    FireEffects high;
    high.update(frame, view, 1.0, 0.016f);
    CHECK(high.lights().size() <= high.settings().lights_high);
    CHECK(high.lights().size() > low.lights().size());
}

TEST_CASE("the particle budget is never exceeded, and the farthest fires are coarsened first") {
    render::FireSettings s;
    s.budget_high = 1024;
    FireEffects fx(s);
    model::FireFrame frame;
    for (std::uint32_t i = 0; i < 12; ++i) {
        frame.emitters.push_back(fire(i + 1, {static_cast<float>(i % 4) * 500 + 2200, static_cast<float>(i / 4) * 1200, 0}, 150));
    }
    const auto view = view_at({3000, -800, 900}, {3000, 1500, 0});
    fx.update(frame, view, 100.0, 0.016f);
    CHECK(fx.stats().budget_limited);
    CHECK(fx.particles().particles <= s.budget_high);
    CHECK(fx.stats().wanted > s.budget_high);
    // The nearest flame emitter keeps more particles than the farthest one.
    float near_n = 0, far_n = 1e9f;
    for (const auto& e : fx.particles().emitters) {
        if (e.misc[0] == static_cast<float>(ParticleKind::Flame)) {
            far_n = std::min(far_n, e.shape[3]);
            near_n = std::max(near_n, e.shape[3]);
        }
    }
    CHECK(near_n > far_n);
}

TEST_CASE("emitters are ordered far to near; scorch marks come first") {
    FireEffects fx;
    model::FireFrame frame;
    frame.emitters.push_back(fire(1, {0, 0, 0}));
    frame.emitters.push_back(fire(2, {0, 3000, 0}));
    frame.emitters.push_back(fire(3, {0, 1500, 0}));
    const auto view = view_at({0, -1500, 1500}, {0, 1500, 0});
    for (int i = 0; i < 60; ++i) {
        fx.update(frame, view, 1.0 + i / 60.0, 1.0f / 2); // scorch builds up
    }
    const auto& e = fx.particles().emitters;
    REQUIRE(e.size() > 3);
    bool seen_other = false;
    float last = 1e30f;
    for (const auto& x : e) {
        if (x.misc[0] == static_cast<float>(ParticleKind::Scorch)) {
            CHECK_FALSE(seen_other);
            continue;
        }
        seen_other = true;
        const float d = render::length(Vec3{x.origin[0], x.origin[1], 0} - Vec3{0, -1500, 0});
        CHECK(d <= last + 600); // layers of one fire sit at slightly different heights
        last = std::min(last, d);
    }
}

TEST_CASE("continuous particles: newest first, ages spaced by the birth interval, stable over frames") {
    FireEffects fx;
    model::FireFrame frame;
    frame.emitters.push_back(fire(7, {0, 0, 0}));
    const auto view = view_at({0, -800, 600}, {0, 0, 0});
    fx.update(frame, view, 50.0, 0.016f);
    render::ParticleEmitterGpu flame{};
    for (const auto& e : fx.particles().emitters) {
        if (e.misc[0] == static_cast<float>(ParticleKind::Flame)) {
            flame = e;
        }
    }
    REQUIRE(flame.shape[3] >= 2);
    const auto a0 = render::continuous_particle(flame, 0);
    const auto a1 = render::continuous_particle(flame, 1);
    CHECK(a0.age >= 0);
    CHECK(a0.age <= flame.timing[2] + 1e-5f);
    CHECK(a1.age == doctest::Approx(a0.age + flame.timing[2]));
    const auto last = render::continuous_particle(flame, static_cast<std::uint32_t>(flame.shape[3]) - 1);
    CHECK(last.age <= flame.shape[2] + 1e-4f);
    // A little later the same particle (same birth number) is older by the time passed.
    fx.update(frame, view, 50.0 + flame.timing[2] * 0.5, 0.016f);
    render::ParticleEmitterGpu later{};
    for (const auto& e : fx.particles().emitters) {
        if (e.misc[0] == static_cast<float>(ParticleKind::Flame)) {
            later = e;
        }
    }
    bool found = false;
    for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(later.shape[3]); ++i) {
        const auto b = render::continuous_particle(later, i);
        if (b.birth == a1.birth) {
            CHECK(b.age == doctest::Approx(a1.age + flame.timing[2] * 0.5f).epsilon(0.01));
            found = true;
        }
    }
    CHECK(found);
}

TEST_CASE("a coarser level keeps every second particle of the finer one") {
    render::ParticleEmitterGpu fine{}, coarse{};
    // Fine: 16 particles over 1 s; coarse: 8 over 1 s, LOD shift 1. Time 10.3 s.
    const double t = 10.3;
    const double fb = t * 16, cb = t * 8;
    fine.timing[0] = std::bit_cast<float>(static_cast<std::uint32_t>(std::floor(fb)));
    fine.timing[1] = static_cast<float>(fb - std::floor(fb));
    fine.timing[2] = 1.0f / 16;
    coarse.timing[0] = std::bit_cast<float>(static_cast<std::uint32_t>(std::floor(cb)));
    coarse.timing[1] = static_cast<float>(cb - std::floor(cb));
    coarse.timing[2] = 1.0f / 8;
    coarse.extra[3] = 1;
    for (std::uint32_t i = 0; i < 8; ++i) {
        const auto c = render::continuous_particle(coarse, i);
        bool match = false;
        for (std::uint32_t j = 0; j < 16; ++j) {
            const auto f = render::continuous_particle(fine, j);
            if (f.birth == c.birth) {
                CHECK(f.age == doctest::Approx(c.age).epsilon(1e-3));
                match = true;
            }
        }
        CHECK(match);
    }
}

TEST_CASE("explosions burst, light the scene briefly and end") {
    FireEffects fx;
    model::FireFrame frame;
    frame.events.push_back({model::FireEventKind::Explosion, {0, 0, 0}, 150, model::FireType::Liquid});
    const auto view = view_at({0, -2000, 1500}, {0, 0, 0});
    fx.update(frame, view, 5.0, 0.016f);
    CHECK(fx.stats().bursts == 1);
    CHECK(count_kind(fx.particles(), ParticleKind::Spark) == 1);
    CHECK(count_kind(fx.particles(), ParticleKind::Debris) == 1);
    CHECK(fx.lights().size() == 1);
    frame.events.clear();
    fx.update(frame, view, 6.0, 0.016f);
    CHECK(fx.lights().empty()); // the flash is over
    fx.update(frame, view, 30.0, 0.016f);
    CHECK(fx.stats().bursts == 0);
    CHECK(fx.particles().emitters.empty());
}

TEST_CASE("nearby fires share a light; the light flickers around its level") {
    FireEffects fx;
    model::FireFrame frame;
    frame.emitters.push_back(fire(1, {0, 0, 0}));
    frame.emitters.push_back(fire(2, {150, 0, 0}));
    const auto view = view_at({0, -1500, 1200}, {0, 0, 0});
    float lo = 1e30f, hi = 0;
    for (int i = 0; i < 200; ++i) {
        fx.update(frame, view, i * 0.05, 0.05f);
        REQUIRE(fx.lights().size() == 1);
        lo = std::min(lo, fx.lights()[0].color.x);
        hi = std::max(hi, fx.lights()[0].color.x);
    }
    CHECK(hi > lo * 1.08f);
    render::FrameParams params;
    fx.add_lights(params);
    CHECK(params.light_count == 2); // the sun and one fire light
    CHECK(params.lights[1].type == render::Light::Type::Point);
}

TEST_CASE("scorch marks grow while fires burn and stay after they go out") {
    FireEffects fx;
    model::FireFrame frame;
    frame.emitters.push_back(fire(9, {0, 0, 0}));
    const auto view = view_at({0, -1500, 1200}, {0, 0, 0});
    float first = 0, later = 0;
    for (int i = 0; i < 100; ++i) {
        fx.update(frame, view, i * 0.5, 0.5f);
        for (const auto& e : fx.particles().emitters) {
            if (e.misc[0] == static_cast<float>(ParticleKind::Scorch)) {
                (i == 5 ? first : later) = e.color0[3];
            }
        }
    }
    CHECK(later > first);
    frame.emitters.clear();
    fx.update(frame, view, 60, 0.5f);
    CHECK(count_kind(fx.particles(), ParticleKind::Scorch) == 1);
}

TEST_CASE("no allocations once grown: the same frame twice keeps capacities") {
    FireEffects fx;
    model::FireFrame frame;
    for (std::uint32_t i = 0; i < 60; ++i) {
        frame.emitters.push_back(fire(i + 1, {static_cast<float>(i % 10) * 400, static_cast<float>(i / 10) * 400, 0}));
    }
    frame.streams.push_back(stream(1, model::AgentKind::Water, {0, -500, 100}, {0, 0, 0}));
    const auto view = view_at({2000, -2000, 2500}, {2000, 1000, 0});
    fx.update(frame, view, 1, 0.016f);
    const auto cap_e = fx.particles().emitters.capacity();
    const auto cap_b = fx.particles().blocks.capacity();
    for (int i = 0; i < 10; ++i) {
        fx.update(frame, view, 1 + i * 0.016, 0.016f);
    }
    CHECK(fx.particles().emitters.capacity() == cap_e);
    CHECK(fx.particles().blocks.capacity() == cap_b);
}

TEST_CASE("fire types look different: plastic smoke is darker than vegetation smoke") {
    const auto& plastic = render::default_fire_look(model::FireType::Plastic);
    const auto& veg = render::default_fire_look(model::FireType::Vegetation);
    const auto& gas = render::default_fire_look(model::FireType::Gas);
    const auto& elec = render::default_fire_look(model::FireType::Electrical);
    const auto& liquid = render::default_fire_look(model::FireType::Liquid);
    const auto& metal = render::default_fire_look(model::FireType::Metal);
    CHECK(plastic.smoke_color.x < veg.smoke_color.x * 0.5f);
    CHECK(gas.smoke_opacity < plastic.smoke_opacity);
    CHECK(gas.flame_base.z > 0);
    CHECK(gas.flame_spread < liquid.flame_spread);
    CHECK(elec.sparks > 0);
    CHECK(elec.spark_color.z > elec.spark_color.x);
    CHECK(metal.flame_absorption < plastic.flame_absorption);
}

TEST_CASE("particle textures are generated, deterministic and shaped") {
    const auto a = render::build_particle_textures(64);
    const auto b = render::build_particle_textures(64);
    REQUIRE(a.size() == render::kParticleTextureLayers);
    CHECK(a == b);
    for (const auto& img : a) {
        CHECK(img.valid());
    }
    auto channel = [&](render::ParticleTexture t, std::uint32_t x, std::uint32_t y, std::size_t ch) {
        return a[static_cast<std::size_t>(t)].rgba[(std::size_t{y} * 64 + x) * 4 + ch];
    };
    auto alpha = [&](render::ParticleTexture t, std::uint32_t x, std::uint32_t y) { return channel(t, x, y, 3); };
    CHECK(alpha(render::ParticleTexture::Dot, 32, 32) > 200);
    CHECK(alpha(render::ParticleTexture::Dot, 0, 0) == 0);
    CHECK(alpha(render::ParticleTexture::SmokeA, 0, 0) == 0);
    CHECK(alpha(render::ParticleTexture::SmokeA, 32, 32) > 100);
    CHECK(alpha(render::ParticleTexture::FlameA, 0, 0) == 0);
    CHECK(alpha(render::ParticleTexture::FlameA, 32, 63) == 0); // soft bottom fade at border
    CHECK(channel(render::ParticleTexture::FlameA, 32, 44, 0) > 100); // hot core temperature
    // Smoke normals (G, B) stay centered around 128 across the puff.
    int g_sum = 0;
    for (std::uint32_t y = 16; y < 48; ++y) {
        for (std::uint32_t x = 16; x < 48; ++x) {
            g_sum += channel(render::ParticleTexture::SmokeA, x, y, 1);
        }
    }
    const int g_avg = g_sum / (32 * 32);
    CHECK(g_avg > 100);
    CHECK(g_avg < 156);
}

TEST_CASE("flicker stays within its strength") {
    for (int i = 0; i < 1000; ++i) {
        const float f = render::fire_flicker(i * 0.037, 5, 0.3f);
        CHECK(f >= 0.7f - 1e-4f);
        CHECK(f <= 1.3f + 1e-4f);
    }
}

TEST_CASE("instances carry burn and heat, clamped") {
    render::InstanceSet set;
    const auto id = set.add(1, Mat4::identity(), {{-1, -1, -1}, {1, 1, 1}});
    set.set_burn(id, 1.5f, 0.25f);
    render::DrawList list;
    render::Frustum all{};
    for (auto& p : all.planes) {
        p = {0, 0, 0, 1};
    }
    set.cull(all, list);
    REQUIRE(list.instances.size() == 1);
    CHECK(list.instances[0].burn == 1.0f);
    CHECK(list.instances[0].heat == 0.25f);
}

TEST_CASE("agents look different: water is clear and streaky, powder a white cloud, foam settles") {
    const auto& water = render::default_agent_look(model::AgentKind::Water);
    const auto& foam = render::default_agent_look(model::AgentKind::Foam);
    const auto& powder = render::default_agent_look(model::AgentKind::Powder);
    const auto& co2 = render::default_agent_look(model::AgentKind::CO2);
    CHECK(water.stretch > 0);
    CHECK(powder.stretch == 0);
    CHECK(powder.cloud_opacity > water.cloud_opacity);
    CHECK(co2.cloud_lifetime < powder.cloud_lifetime);
    CHECK(foam.blanket > 0);
    CHECK(water.blanket == 0);
    CHECK(water.fire_cloud_size > water.cloud_size); // steam on fire

    // A spray scatters more and does not streak.
    FireEffects fx;
    model::FireFrame frame;
    frame.streams.push_back(stream(1, model::AgentKind::Water, {0, -800, 100}, {0, 0, 0}));
    const auto view = view_at({1500, -1500, 900}, {0, -400, 0});
    fx.update(frame, view, 1, 0.016f);
    float jet_scatter = 0, jet_stretch = 0;
    for (const auto& e : fx.particles().emitters) {
        if (e.misc[0] == static_cast<float>(ParticleKind::Spray)) {
            jet_scatter = e.velocity[3];
            jet_stretch = e.extra[2];
        }
    }
    frame.streams[0].spray = 1;
    fx.update(frame, view, 1.1, 0.016f);
    float spray_scatter = 0, spray_stretch = 1;
    for (const auto& e : fx.particles().emitters) {
        if (e.misc[0] == static_cast<float>(ParticleKind::Spray)) {
            spray_scatter = e.velocity[3];
            spray_stretch = e.extra[2];
        }
    }
    CHECK(jet_stretch > 0);
    CHECK(spray_stretch == 0);
    CHECK(spray_scatter > jet_scatter * 4);
}

TEST_CASE("foam lays a blanket that stays after the stream stops, then decays") {
    FireEffects fx;
    model::FireFrame frame;
    frame.streams.push_back(stream(1, model::AgentKind::Foam, {0, -800, 100}, {0, 0, 0}, false));
    const auto view = view_at({0, -2000, 1500}, {0, 0, 0});
    for (int i = 0; i < 20; ++i) {
        fx.update(frame, view, i * 0.5, 0.5f);
    }
    CHECK(fx.blankets() == 1);
    auto marks = [&] {
        std::size_t foam = 0;
        for (const auto& e : fx.particles().emitters) {
            foam += e.misc[0] == static_cast<float>(ParticleKind::Scorch) && e.color0[0] > 0.5f ? 1 : 0;
        }
        return foam;
    };
    CHECK(marks() == 1);
    frame.streams.clear();
    fx.update(frame, view, 11, 0.5f);
    CHECK(marks() == 1); // stays
    for (int i = 0; i < 300; ++i) {
        fx.update(frame, view, 12 + i, 1.0f);
    }
    CHECK(fx.blankets() == 0); // decayed after its life
    // Water lays none.
    frame.streams.push_back(stream(2, model::AgentKind::Water, {0, -800, 100}, {0, 0, 0}, false));
    fx.update(frame, view, 400, 0.5f);
    CHECK(fx.blankets() == 0);
}

TEST_CASE("reactions: a flare-up throws flames and lights the scene; an arc flashes blue") {
    FireEffects fx;
    model::FireFrame frame;
    frame.events.push_back({model::FireEventKind::FlareUp, {0, 0, 0}, 150, model::FireType::Liquid});
    const auto view = view_at({0, -2000, 1000}, {0, 0, 300});
    fx.update(frame, view, 1, 0.016f);
    CHECK(count_kind(fx.particles(), ParticleKind::Flame) >= 1);
    CHECK(count_kind(fx.particles(), ParticleKind::Smoke) >= 1);
    REQUIRE(fx.lights().size() >= 1);
    CHECK(fx.lights()[0].color.x >= fx.lights()[0].color.z); // orange
    FireEffects arc;
    frame.events = {{model::FireEventKind::Arc, {0, 0, 100}, 60, model::FireType::Electrical}};
    arc.update(frame, view, 1, 0.016f);
    CHECK(count_kind(arc.particles(), ParticleKind::Spark) == 1);
    CHECK(count_kind(arc.particles(), ParticleKind::Glow) == 1);
    REQUIRE(arc.lights().size() >= 1);
    CHECK(arc.lights()[0].color.z > arc.lights()[0].color.x); // blue-white
    frame.events.clear();
    arc.update(frame, view, 2, 0.016f);
    CHECK(arc.lights().empty()); // a short flash
}

TEST_CASE("rotor dust replaces only the previous burst from that helicopter") {
    FireEffects fx;
    model::FireFrame frame;
    const auto view = view_at({0, -1500, 1200}, {});
    model::FireEvent dust{model::FireEventKind::RotorDust, {}, 0};
    dust.source = 4;
    frame.events.push_back(dust);
    dust.source = 5;
    frame.events.push_back(dust);
    fx.update(frame, view, 0, 0.05f);
    CHECK(count_kind(fx.particles(), ParticleKind::Smoke) == 2);
    FireEffects off({.quality = FireQuality::Off});
    off.update(frame, view, 0, 0.05f);
    CHECK(count_kind(off.particles(), ParticleKind::Smoke) == 2);
    dust.position.x = 100;
    frame.events = {dust};
    fx.update(frame, view, 1, 0.05f);
    CHECK(count_kind(fx.particles(), ParticleKind::Smoke) == 2);
    frame.clear();
    fx.update(frame, view, 4, 0.05f);
    CHECK(fx.particles().emitters.empty());
}

TEST_CASE("base rotor dust plays the mounted layers once and respects delayed starts" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto root = std::filesystem::path(std::getenv("OE_GAME_DIR"));
    if (std::filesystem::is_directory(root / "Data")) root /= "Data";
    auto mount = vfs::DirectoryMount::open(root);
    REQUIRE(mount);
    vfs::Vfs fs;
    fs.add_mount("base", std::move(*mount));
    auto data = fs.read("mod:Emitters/helidust01.xml");
    REQUIRE(data);
    auto layers = codec::legacy::read_particle_effect(*data);
    REQUIRE(layers);
    auto lib = std::make_shared<render::ParticleLibrary>();
    for (auto& layer : *layers) {
        REQUIRE(fs.exists(layer.texture));
        lib->add("helidust01", layer, 0);
    }
    FireEffects fx;
    fx.set_library(lib);
    const auto view = view_at({0, -1500, 1200}, {});
    model::FireFrame frame;
    frame.events.push_back({model::FireEventKind::RotorDust, {100, 0, 0}});
    fx.update(frame, view, 0, 0.05f);
    CHECK(count_kind(fx.particles(), ParticleKind::Authored) == 1);
    frame.clear();
    fx.update(frame, view, 0.55, 0.05f);
    CHECK(count_kind(fx.particles(), ParticleKind::Authored) > 1);
    fx.update(frame, view, 13, 0.05f);
    CHECK(fx.particles().emitters.empty());
}

TEST_CASE("particle objects draw their effect, while fires keep their own look") {
    auto lib = std::make_shared<render::ParticleLibrary>();
    lib->fires = false;
    model::ParticleLayer layer;
    layer.rate = 4;
    layer.limit = 8;
    layer.lifetime = 1;
    layer.prewarm = true;
    layer.radius = {3000, 3000, 80};
    lib->add("contam3", layer, 3);
    lib->add("burningobject03b", layer, 3);
    FireEffects fx;
    fx.set_library(lib);
    const auto view = view_at({0, -1500, 1200}, {});
    const std::string name = "contam3", missing = "nothing";
    model::FireFrame frame;
    frame.authored.push_back({7, &name, {}, 0});
    frame.authored.push_back({8, &missing, {}, 0});
    fx.update(frame, view, 1, 0.05f);
    CHECK(count_kind(fx.particles(), ParticleKind::Authored) == 1);
    // Behind the camera, but it reaches into the picture.
    frame.authored = {{7, &name, {0, -3500, 0}, 0}};
    fx.update(frame, view, 1.1, 0.05f);
    CHECK(count_kind(fx.particles(), ParticleKind::Authored) == 1);
    // Also with fire effects switched off.
    fx.settings().quality = render::FireQuality::Off;
    fx.update(frame, view, 1.2, 0.05f);
    CHECK(count_kind(fx.particles(), ParticleKind::Authored) == 1);
    fx.settings().quality = render::FireQuality::High;
    frame.clear();
    frame.emitters.push_back(fire(1, {}));
    fx.update(frame, view, 2, 0.05f);
    CHECK(count_kind(fx.particles(), ParticleKind::Authored) == 0);
}

TEST_CASE("removing a fire emitter stops its smoke without silencing a chimney") {
    const auto view = view_at({0, -1500, 1200}, {});
    const std::string name = "smokingobj01"; // also the fallback for a fire with no flame
    for (bool authored : {false, true}) {
        CAPTURE(authored);
        auto lib = std::make_shared<render::ParticleLibrary>();
        lib->fires = authored;
        model::ParticleLayer layer;
        layer.rate = 4;
        layer.limit = 64;
        layer.lifetime = 15;
        layer.prewarm = true;
        lib->add(name, layer, 0);
        FireEffects fx;
        fx.set_library(lib);
        model::FireFrame frame;
        frame.authored.push_back({7, &name, {100, 0, 0}, 0});
        frame.emitters.push_back(fire(1, {}));
        frame.emitters.front().intensity = 0;
        fx.update(frame, view, 1, 0.05f);
        REQUIRE(count_kind(fx.particles(), ParticleKind::Authored) == (authored ? 2u : 1u));
        REQUIRE(count_kind(fx.particles(), ParticleKind::Smoke) == (authored ? 0u : 1u));

        frame.emitters.clear();
        fx.update(frame, view, 1.05, 0.05f);
        REQUIRE(fx.particles().emitters.size() == 1);
        CHECK(count_kind(fx.particles(), ParticleKind::Authored) == 1);
        CHECK(fx.particles().emitters.front().origin[0] == 100);
    }
}

TEST_CASE("an offscreen chimney stays active while its plume can drift into view") {
    auto lib = std::make_shared<render::ParticleLibrary>();
    model::ParticleLayer smoke;
    smoke.rate = 2;
    smoke.limit = 64;
    smoke.lifetime = 20;
    smoke.lifetime_variation = 5;
    smoke.prewarm = true;
    smoke.gravity = {10, 0, 0};
    smoke.size.values = {20, 100};
    smoke.color[3].values = {1, 1};
    const std::string name = "chimney";
    lib->add(name, smoke, 0);
    smoke.gravity.x = -10; // the other layer drifts away from the view
    lib->add(name, smoke, 1);
    FireEffects fx;
    fx.set_library(lib);
    render::FireView view{};
    view.frustum.planes[0] = {1, 0, 0, 0}; // only x >= 0 is in view
    model::FireFrame frame;
    // At 22 seconds the smoke has travelled 2420 units, past the edge of the view.
    frame.authored.push_back({1, &name, {-2300, 0, 0}, 0});
    fx.update(frame, view, 0, 0.05f);
    REQUIRE(count_kind(fx.particles(), ParticleKind::Authored) == 1);
    CHECK(fx.particles().emitters.front().light[3] == 0);
    frame.authored = {{1, &name, {-5000, 0, 0}, 0}};
    fx.update(frame, view, 0.1, 0.05f);
    CHECK(fx.particles().emitters.empty());
}

TEST_CASE("authored fire layers respect delay, lifetime and hose impact") {
    auto lib = std::make_shared<render::ParticleLibrary>();
    model::ParticleLayer layer;
    layer.rate = 4;
    layer.limit = 8;
    layer.lifetime = 1;
    layer.delay = 0.5f;
    layer.speed.values = {0, 100};
    layer.continuous = false;
    lib->add("flare", layer, 3);
    CHECK(lib->profiles.front().motion[15].y == doctest::Approx(50));
    layer.continuous = true;
    layer.delay = 0;
    layer.rate = 100; // recycling at this rate would leave the end of the jet empty
    for (auto name : {"waterjet01", "watersplashes01", "useextinguish", "watercloud01"})
        lib->add(name, layer, 4);
    FireEffects fx;
    fx.set_library(lib);
    model::FireFrame frame;
    frame.emitters.push_back(fire(1, {}));
    frame.emitters.back().effect = "flare";
    const auto view = view_at({0, -1500, 1200}, {});
    const auto layers = [&](double time) {
        fx.update(frame, view, time, 0.05f);
        return count_kind(fx.particles(), ParticleKind::Authored);
    };
    CHECK(layers(0) == 0);
    CHECK(layers(1) == 1);
    CHECK(layers(4) == 0);
    frame.streams.push_back(stream(2, model::AgentKind::Water, {200, 0, 100}, {}));
    CHECK(layers(5) == 2);
    const auto& emitters = fx.particles().emitters;
    const auto jet = std::find_if(emitters.begin(), emitters.end(), [](const auto& e) {
        return e.color0[0] == -200;
    });
    REQUIRE(jet != emitters.end());
    CHECK(jet->timing[2] * jet->shape[3] == doctest::Approx(jet->shape[2]));
    frame.streams.front().extinguisher = true;
    CHECK(layers(6) == 1);
    frame.events.push_back({model::FireEventKind::AirDrop, {}});
    CHECK(layers(7) == 2);
}

TEST_CASE("rotor dust follows snapshot time across a pause and fast forward") {
    FireEffects fx;
    model::FireFrame frame;
    const auto view = view_at({0, -1500, 1200}, {});
    frame.simulation_time = 40;
    frame.events.push_back({model::FireEventKind::RotorDust, {}, 0});
    fx.update(frame, view, 100, 0.05f);
    frame.events.clear();
    fx.update(frame, view, 120, 0.05f);
    CHECK(fx.stats().bursts == 1);
    CHECK(count_kind(fx.particles(), ParticleKind::Smoke) == 1);
    frame.simulation_time += model::kBurstLifetime;
    fx.update(frame, view, 120.05, 0.05f);
    CHECK(fx.stats().bursts == 0);
    CHECK(fx.particles().emitters.empty());
}

TEST_CASE("placed effects draw their particles and an exact light, and nothing when fire is off") {
    FireEffects fx;
    model::FireFrame frame;
    const auto view = view_at({0, -1500, 1200}, {});
    frame.placed.push_back({1, model::PlacedKind::Smoke, {0, 0, 0}, {}, false, 50, 1});
    frame.placed.push_back({2, model::PlacedKind::Sparks, {100, 0, 0}, {}, false, 50, 1});
    frame.placed.push_back({3, model::PlacedKind::Light, {0, 0, 100}, {0, 0, 1}, true, 400, 1});
    fx.update(frame, view, 10, 0.05f);
    CHECK(count_kind(fx.particles(), ParticleKind::Smoke) == 1);
    CHECK(count_kind(fx.particles(), ParticleKind::Spark) == 1);
    CHECK(count_kind(fx.particles(), ParticleKind::Glow) == 0);
    REQUIRE(fx.lights().size() == 1);
    CHECK(fx.lights()[0].color.x == 0);
    CHECK(fx.lights()[0].color.z > 0);
    fx.settings().quality = FireQuality::Off;
    fx.update(frame, view, 11, 0.05f);
    CHECK(fx.particles().emitters.empty());
    CHECK(fx.lights().empty());
}
