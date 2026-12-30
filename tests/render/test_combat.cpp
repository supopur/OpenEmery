// Combat effects (render/combat.hpp, docs/presentation.md "Combat"): marks, bursts, lights, budget.

#include "oe/render/combat.hpp"
#include "oe/render/instances.hpp"
#include "oe/render/math.hpp"

#include <doctest/doctest.h>

#include <cmath>

using namespace oe;
using render::CombatEffects;
using render::HitSurface;
using render::ParticleKind;
using render::ParticleTexture;

namespace {

render::FireView view_at(Vec3 eye, Vec3 target) {
    render::FireView v;
    v.eye = eye;
    v.focus = target;
    const Mat4 view = render::look_at(eye, target, {0, 0, 1});
    const Mat4 proj = render::perspective_reverse_z(0.9f, 16.0f / 9.0f, 10);
    v.frustum = render::frustum_from(render::operator*(proj, view));
    return v;
}

// Looks down at the origin from 20 m away.
const render::FireView kView = view_at({-800, 0, 800}, {0, 0, 0});

std::size_t count_kind(const render::ParticleFrame& f, ParticleKind k) {
    std::size_t n = 0;
    for (const auto& e : f.emitters) {
        n += e.misc[0] == static_cast<float>(k) ? 1 : 0;
    }
    return n;
}

std::size_t count_layer(const render::ParticleFrame& f, ParticleTexture t) {
    std::size_t n = 0;
    for (const auto& e : f.emitters) {
        n += e.misc[0] == static_cast<float>(ParticleKind::Mark) && e.extra[0] == static_cast<float>(t) ? 1 : 0;
    }
    return n;
}

const render::ParticleEmitterGpu* first_mark(const render::ParticleFrame& f, ParticleTexture t) {
    for (const auto& e : f.emitters) {
        if (e.misc[0] == static_cast<float>(ParticleKind::Mark) && e.extra[0] == static_cast<float>(t)) {
            return &e;
        }
    }
    return nullptr;
}

render::ShotEffect shot_at(HitSurface surface, Vec3 impact = {0, 0, 60}) {
    render::ShotEffect s;
    s.muzzle = {-400, 0, 70};
    s.impact = impact;
    s.normal = {-1, 0, 0};
    s.travel = 0.1f;
    s.surface = surface;
    s.zone = surface == HitSurface::Flesh ? render::HitZone::Torso : render::HitZone::None;
    s.seed = 7;
    return s;
}

// Every block of the frame names an emitter whose first block and count cover it.
void check_blocks(const render::ParticleFrame& f) {
    CHECK(f.particles == f.blocks.size() * render::kParticleBlock);
    for (std::size_t b = 0; b < f.blocks.size(); ++b) {
        REQUIRE(f.blocks[b] < f.emitters.size());
        const auto& e = f.emitters[f.blocks[b]];
        const auto first = static_cast<std::size_t>(e.misc[2]);
        const auto count = static_cast<std::size_t>(e.shape[3]);
        CHECK(b >= first);
        CHECK(b < first + (count + render::kParticleBlock - 1) / render::kParticleBlock);
    }
}

} // namespace

TEST_CASE("combat: a shot flashes at once and hits after its travel time") {
    CombatEffects fx;
    fx.shot(shot_at(HitSurface::Hard), 10.0);
    fx.update(kView, 10.01);
    CHECK(count_kind(fx.particles(), ParticleKind::Glow) == 1);    // the flash
    CHECK(count_kind(fx.particles(), ParticleKind::Debris) == 0);  // the bullet is still flying
    CHECK(fx.stats().lights == 1);
    CHECK(fx.stats().holes == 0);
    render::FrameParams frame;
    frame.light_count = 1;
    fx.add_lights(frame);
    CHECK(frame.light_count == 2);
    CHECK(frame.lights[1].type == render::Light::Type::Point);

    fx.update(kView, 10.15); // after the impact
    CHECK(count_kind(fx.particles(), ParticleKind::Glow) == 0); // the flash is over
    CHECK(fx.stats().lights == 0);
    CHECK(count_kind(fx.particles(), ParticleKind::Debris) == 1); // chips
    CHECK(count_layer(fx.particles(), ParticleTexture::Hole) == 1);
    CHECK(fx.stats().holes == 1);
    check_blocks(fx.particles());

    // Long after: the effects are gone, the hole stays.
    fx.update(kView, 30.0);
    CHECK(fx.stats().bursts == 0);
    CHECK(count_layer(fx.particles(), ParticleTexture::Hole) == 1);
    CHECK(fx.particles().emitters.size() == 1);
}

TEST_CASE("combat: a person hit bleeds, a vest-stopped hit does not") {
    CombatEffects fx;
    auto hit = shot_at(HitSurface::Flesh);
    hit.ground = 0;
    fx.shot(hit, 0.0);
    fx.update(kView, 0.2);
    CHECK(count_kind(fx.particles(), ParticleKind::Spray) == 1);              // the spurt
    CHECK(count_layer(fx.particles(), ParticleTexture::Drops) >= 1);          // drops behind
    CHECK(count_layer(fx.particles(), ParticleTexture::Hole) == 0);           // no hole in a person
    const auto* drop = first_mark(fx.particles(), ParticleTexture::Drops);
    REQUIRE(drop);
    CHECK(drop->origin[0] > 0); // behind the person, away from the shooter
    CHECK(drop->origin[2] == doctest::Approx(0));

    CombatEffects vest;
    auto stopped = hit;
    stopped.stopped = true;
    vest.shot(stopped, 0.0);
    vest.update(kView, 0.2);
    CHECK(count_kind(vest.particles(), ParticleKind::Spray) == 0);
    CHECK(count_layer(vest.particles(), ParticleTexture::Drops) == 0);
    CHECK(count_kind(vest.particles(), ParticleKind::Smoke) >= 1); // a puff of fabric

    CombatEffects no_blood;
    no_blood.settings().blood = false;
    no_blood.shot(hit, 0.0);
    no_blood.update(kView, 0.2);
    CHECK(count_kind(no_blood.particles(), ParticleKind::Spray) == 0);
    CHECK(no_blood.stats().drops == 0);
}

TEST_CASE("combat: a pool grows, darkens as it dries and stays one per person") {
    CombatEffects fx;
    fx.pool(42, {0, 0, 0}, 50, 0.0);
    fx.pool(42, {0, 0, 0}, 60, 1.0); // the same person: the same pool, a little larger
    CHECK(fx.has_pool(42));
    CHECK_FALSE(fx.has_pool(43));
    fx.update(kView, 1.0);
    CHECK(fx.stats().pools == 1);
    const auto* young = first_mark(fx.particles(), ParticleTexture::Pool);
    REQUIRE(young);
    const float young_size = young->shape[0];
    const float young_red = young->color0[0];
    CHECK(young_size < 30);

    fx.pool(42, {0, 0, 0}, 50, 300.0); // still lying in it
    fx.update(kView, 300.0);
    const auto* old = first_mark(fx.particles(), ParticleTexture::Pool);
    REQUIRE(old);
    CHECK(old->shape[0] == doctest::Approx(60));
    CHECK(old->shape[0] > young_size);
    CHECK(old->color0[0] < young_red * 0.5f); // dried dark
    CHECK(old->velocity[2] == doctest::Approx(1)); // lies flat
}

TEST_CASE("combat: blood nobody keeps fades slowly and goes") {
    CombatEffects fx;
    fx.pool(7, {0, 0, 0}, 50, 0.0);
    fx.drops({100, 0, 0}, 6, 1, 0.0);
    fx.update(kView, 119.0);
    CHECK(fx.stats().pools == 1);
    CHECK(fx.stats().drops == 1);
    const auto* fresh = first_mark(fx.particles(), ParticleTexture::Pool);
    REQUIRE(fresh);
    const float full = fresh->color0[3];
    fx.update(kView, 129.0); // half way through the slow fade
    const auto* fading = first_mark(fx.particles(), ParticleTexture::Pool);
    REQUIRE(fading);
    CHECK(fading->color0[3] > 0);
    CHECK(fading->color0[3] < full);
    fx.update(kView, 140.0);
    CHECK(fx.stats().pools == 0);
    CHECK(fx.stats().drops == 0);
    CHECK_FALSE(fx.has_pool(7));
}

TEST_CASE("combat: a kept pool stays and a person elsewhere starts a new one") {
    CombatEffects fx;
    for (int i = 0; i <= 30; ++i) {
        fx.pool(7, {0, 0, 0}, 50, i * 10.0);
        fx.update(kView, i * 10.0);
    }
    CHECK(fx.stats().pools == 1);
    fx.pool(7, {200, 0, 0}, 50, 310.0);
    fx.update(kView, 310.0);
    CHECK(fx.stats().pools == 2);
    fx.pool(7, {200, 0, 0}, 50, 450.0);
    fx.update(kView, 450.0);
    CHECK(fx.stats().pools == 1); // the one left behind has gone
}

TEST_CASE("combat: marks are bounded, the oldest fade out") {
    render::CombatSettings settings;
    settings.max_drops = 8;
    settings.fade_seconds = 2;
    CombatEffects fx(settings);
    for (std::uint32_t i = 0; i < 40; ++i) {
        fx.drops({static_cast<float>(i) * 10, 0, 0}, 6, i, static_cast<double>(i) * 0.1);
        fx.update(kView, static_cast<double>(i) * 0.1);
    }
    // At most the limit and its small slack are kept; those beyond the limit fade.
    CHECK(fx.stats().drops <= 8 + 4);
    CHECK(fx.stats().drops >= 8);
    fx.update(kView, 100.0);
    CHECK(fx.stats().drops == 8);
    // Lowering the limit fades the oldest out.
    fx.settings().max_drops = 2;
    fx.update(kView, 101.0);
    fx.update(kView, 104.0);
    CHECK(fx.stats().drops == 2);
}

TEST_CASE("combat: marks come before the fire's particles, short effects after") {
    CombatEffects fx;
    fx.pool(1, {0, 0, 0}, 40, 0.0);
    fx.shot(shot_at(HitSurface::Metal), 0.0);
    fx.update(kView, 0.15);

    render::FireEffects fire;
    model::FireFrame frame;
    model::FireEmitter f;
    f.id = 1;
    f.position = {100, 100, 0};
    f.radius = 60;
    f.intensity = 1;
    f.smoke = 0.7f;
    frame.emitters.push_back(f);
    fire.update(frame, kView, 5.0, 0.016f);
    REQUIRE_FALSE(fire.particles().emitters.empty());

    render::ParticleFrame out;
    fx.compose(&fire.particles(), out);
    CHECK(out.emitters.size() == fx.particles().emitters.size() + fire.particles().emitters.size());
    check_blocks(out);
    // The first emitter is the pool, the last ones the sparks of the impact.
    CHECK(out.emitters.front().misc[0] == static_cast<float>(ParticleKind::Mark));
    CHECK(out.emitters.back().misc[0] != static_cast<float>(ParticleKind::Mark));
    CHECK(count_kind(out, ParticleKind::Spark) >= 1);

    render::ParticleFrame alone;
    fx.compose(nullptr, alone);
    CHECK(alone.emitters.size() == fx.particles().emitters.size());
    check_blocks(alone);
}

TEST_CASE("combat: many shots stay within the particle budget and the burst limit") {
    render::CombatSettings settings;
    settings.budget = 512;
    settings.max_bursts = 16;
    CombatEffects fx(settings);
    for (std::uint32_t i = 0; i < 100; ++i) {
        auto s = shot_at(HitSurface::Hard, {static_cast<float>(i % 10) * 30, 0, 60});
        s.seed = i;
        s.weapon = render::Weapon::Rifle;
        fx.shot(s, 1.0);
    }
    fx.update(kView, 1.12);
    CHECK(fx.stats().bursts == 16);
    std::uint32_t short_particles = 0;
    for (const auto& e : fx.particles().emitters) {
        if (e.misc[0] != static_cast<float>(ParticleKind::Mark)) {
            short_particles += (static_cast<std::uint32_t>(e.shape[3]) + 15) / 16 * 16;
        }
    }
    CHECK(short_particles <= 512);
    CHECK(fx.stats().budget_limited);
    // The shots pushed out still left their holes.
    CHECK(fx.stats().holes >= 16);
    check_blocks(fx.particles());
}

TEST_CASE("combat: a rifle draws a tracer, a pistol none") {
    CombatEffects fx;
    auto s = shot_at(HitSurface::Hard);
    s.weapon = render::Weapon::Rifle;
    fx.shot(s, 0.0);
    fx.update(kView, 0.02);
    const std::size_t rifle_sparks = count_kind(fx.particles(), ParticleKind::Spark);

    CombatEffects pistol;
    pistol.shot(shot_at(HitSurface::Hard), 0.0);
    pistol.update(kView, 0.02);
    CHECK(rifle_sparks == count_kind(pistol.particles(), ParticleKind::Spark) + 1);

    fx.settings().tracers = false;
    fx.reset();
    fx.shot(s, 0.0);
    fx.update(kView, 0.02);
    CHECK(count_kind(fx.particles(), ParticleKind::Spark) ==
          count_kind(pistol.particles(), ParticleKind::Spark));
}

TEST_CASE("combat: the mark textures have a shape") {
    const auto layers = render::build_particle_textures(64);
    REQUIRE(layers.size() == render::kParticleTextureLayers);
    const auto alpha = [&](ParticleTexture t, std::size_t x, std::size_t y) {
        return layers[static_cast<std::size_t>(t)].rgba[(y * 64 + x) * 4 + 3];
    };
    for (const auto t :
         {ParticleTexture::Pool, ParticleTexture::Hole, ParticleTexture::Crack, ParticleTexture::Drops}) {
        CHECK(alpha(t, 32, 32) > 200); // covered in the middle
        CHECK(alpha(t, 0, 0) == 0);    // nothing in the corners
    }
}

TEST_CASE("combat: zone heights go from the legs to the head") {
    CHECK(render::hit_zone_height(render::HitZone::Legs) < render::hit_zone_height(render::HitZone::Torso));
    CHECK(render::hit_zone_height(render::HitZone::Torso) < render::hit_zone_height(render::HitZone::Head));
}
