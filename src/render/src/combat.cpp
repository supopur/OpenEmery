#include "oe/render/combat.hpp"

#include "oe/render/culling.hpp"
#include "oe/render/math.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <numbers>

namespace oe::render {

namespace {

constexpr float kGravity = -9.81f * 50; // world units (about 50 per metre) per second squared
constexpr float kTwoPi = 2 * std::numbers::pi_v<float>;

float bits(std::uint32_t u) {
    return std::bit_cast<float>(u);
}

void set4(float* d, float x, float y, float z, float w) {
    d[0] = x;
    d[1] = y;
    d[2] = z;
    d[3] = w;
}

void set4(float* d, Vec3 v, float w) {
    set4(d, v.x, v.y, v.z, w);
}

float hash01(std::uint32_t x) {
    return static_cast<float>(particle_hash(x) >> 8) * (1.0f / 16777216.0f);
}

float smooth01(float x) {
    const float t = std::clamp(x, 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

Vec3 blend(Vec3 a, Vec3 b, float t) {
    return a + (b - a) * t;
}

Vec3 unit_or(Vec3 v, Vec3 fallback) {
    const float l = length(v);
    return l > 1e-4f ? v * (1.0f / l) : fallback;
}

// Blood: bright dark red when fresh, brown-black when dry (linear albedo).
constexpr Vec3 kFreshBlood{0.30f, 0.014f, 0.011f};
constexpr Vec3 kDryBlood{0.075f, 0.018f, 0.013f};

std::uint32_t blocks_of(std::uint32_t count) {
    return (std::max<std::uint32_t>(count, 1) + kParticleBlock - 1) / kParticleBlock;
}

// Appends emitters [first, last) of `from` to `to`, giving them their own blocks.
void append(ParticleFrame& to, const ParticleFrame& from, std::size_t first, std::size_t last) {
    for (std::size_t i = first; i < last && i < from.emitters.size(); ++i) {
        ParticleEmitterGpu e = from.emitters[i];
        const auto count = static_cast<std::uint32_t>(std::max(e.shape[3], 1.0f));
        e.misc[2] = static_cast<float>(to.blocks.size());
        const auto index = static_cast<std::uint32_t>(to.emitters.size());
        to.emitters.push_back(e);
        to.blocks.insert(to.blocks.end(), blocks_of(count), index);
    }
    to.particles = static_cast<std::uint32_t>(to.blocks.size()) * kParticleBlock;
}

} // namespace

float hit_zone_height(HitZone zone) {
    switch (zone) {
    case HitZone::Head:
        return 82;
    case HitZone::Torso:
        return 62;
    case HitZone::Arms:
        return 58;
    case HitZone::Legs:
        return 30;
    case HitZone::None:
        break;
    }
    return 55;
}

CombatEffects::CombatEffects(CombatSettings settings) : settings_(settings) {}

void CombatEffects::reset() {
    pools_.clear();
    drops_.clear();
    holes_.clear();
    bursts_.clear();
    frame_.clear();
    light_count_ = 0;
    marks_in_frame_ = 0;
    stats_ = {};
}

void CombatEffects::set_sky(const FrameParams& frame) {
    frame_.ambient = frame.sky_ambient;
    for (std::uint32_t i = 0; i < frame.light_count && i < kMaxLights; ++i) {
        if (frame.lights[i].type == Light::Type::Directional) {
            frame_.sun_direction = normalize(frame.lights[i].direction);
            frame_.sun_color = frame.lights[i].color;
            break;
        }
    }
}

void CombatEffects::add(const ShotEffect& shot, double time, bool muzzle) {
    const Burst burst{shot, time, muzzle, false};
    if (bursts_.size() >= std::max<std::uint32_t>(settings_.max_bursts, 1)) {
        // The oldest gives way: a fight of many guns shows its newest shots.
        auto oldest = std::min_element(bursts_.begin(), bursts_.end(),
                                       [](const Burst& a, const Burst& b) { return a.start < b.start; });
        if (!oldest->impacted) {
            add_hole(oldest->shot, time); // its marks still land
        }
        *oldest = burst;
        return;
    }
    if (bursts_.capacity() == 0) {
        bursts_.reserve(settings_.max_bursts);
    }
    bursts_.push_back(burst);
}

void CombatEffects::shot(const ShotEffect& shot, double time) {
    add(shot, time, true);
}

void CombatEffects::impact(const ShotEffect& shot, double time) {
    add(shot, time, false);
}

CombatEffects::Mark& CombatEffects::place(std::vector<Mark>& marks, std::uint32_t limit) {
    for (Mark& m : marks) {
        if (!m.used) {
            m = Mark{};
            return m;
        }
    }
    // Room for a few more than the limit: those beyond it fade out instead of vanishing.
    const std::size_t slack = std::max<std::size_t>(4, limit / 8);
    if (marks.size() < std::size_t{limit} + slack) {
        if (marks.capacity() == 0) {
            marks.reserve(std::size_t{limit} + slack);
        }
        return marks.emplace_back();
    }
    // Full: the mark that has faded longest, else the oldest.
    Mark* pick = nullptr;
    for (Mark& m : marks) {
        if (m.fading >= 0 && (!pick || m.fading < pick->fading)) {
            pick = &m;
        }
    }
    for (Mark& m : marks) {
        if (!pick || (pick->fading < 0 && m.born < pick->born)) {
            pick = &m;
        }
    }
    *pick = Mark{};
    return *pick;
}

float CombatEffects::fade_duration(const Mark& m) const {
    // Old blood goes slowly, so that nobody sees it vanish.
    constexpr float kAgedFadeSeconds = 18;
    return std::max(m.aged ? kAgedFadeSeconds : settings_.fade_seconds, 0.01f);
}

void CombatEffects::age_marks(std::vector<Mark>& marks, std::uint32_t limit, double time) {
    std::size_t live = 0;
    for (Mark& m : marks) {
        const bool blood = m.kind == MarkKind::Pool || m.kind == MarkKind::Drops;
        if (m.used && blood && m.fading < 0 && time - m.kept >= settings_.blood_seconds) {
            m.fading = m.kept + settings_.blood_seconds;
            m.aged = true;
        }
        if (m.used && m.fading >= 0 && time - m.fading >= fade_duration(m)) {
            m.used = false; // faded away: the slot is free
        }
        live += m.used && m.fading < 0 ? 1 : 0;
    }
    // More than the limit (it was lowered, or new marks came): the oldest start to fade.
    while (live > limit) {
        Mark* oldest = nullptr;
        for (Mark& m : marks) {
            if (m.used && m.fading < 0 && (!oldest || m.born < oldest->born)) {
                oldest = &m;
            }
        }
        if (!oldest) {
            break;
        }
        oldest->fading = time;
        --live;
    }
}

void CombatEffects::pool(std::uint32_t key, Vec3 at, float radius, double time) {
    if (!settings_.blood || settings_.max_pools == 0) {
        return;
    }
    for (Mark& m : pools_) {
        if (!m.used || m.key != key) {
            continue;
        }
        const Vec3 d = at - m.position;
        const float reach = std::max(m.radius, 30.0f);
        if (d.x * d.x + d.y * d.y > reach * reach || std::abs(d.z) > reach) {
            continue; // an old pool of theirs elsewhere: it ages
        }
        m.radius = std::max(m.radius, radius);
        m.kept = time;
        if (m.aged) {
            m.aged = false;
            m.fading = -1;
        }
        return;
    }
    Mark& m = place(pools_, settings_.max_pools);
    m.used = true;
    m.kind = MarkKind::Pool;
    m.position = at;
    m.normal = {0, 0, 1};
    m.radius = std::max(radius, 5.0f);
    m.depth = std::max(8.0f, m.radius * 0.15f); // slopes and kerbs under it, not the body lying in it
    m.color = kFreshBlood;
    m.alpha = 0.96f;
    m.born = time;
    m.kept = time;
    m.key = key;
    m.seed = particle_hash(key ^ 0x9001u);
}

bool CombatEffects::has_pool(std::uint32_t key) const {
    return std::any_of(pools_.begin(), pools_.end(), [&](const Mark& m) { return m.used && m.key == key; });
}

void CombatEffects::drops(Vec3 at, float radius, std::uint32_t seed, double time) {
    if (!settings_.blood || settings_.max_drops == 0) {
        return;
    }
    Mark& m = place(drops_, settings_.max_drops);
    m.used = true;
    m.kind = MarkKind::Drops;
    m.position = at;
    m.normal = {0, 0, 1};
    m.radius = std::max(radius, 1.0f);
    m.depth = 6;
    m.color = kFreshBlood;
    m.alpha = 0.92f;
    m.born = time;
    m.kept = time;
    m.seed = particle_hash(seed ^ 0xd209u);
}

void CombatEffects::add_hole(const ShotEffect& s, double time) {
    if (s.surface == HitSurface::Flesh) {
        if (s.stopped || !settings_.blood) {
            return;
        }
        // What the bullet carried through lands behind the person, a step away.
        const Vec3 dir = unit_or(Vec3{s.impact.x - s.muzzle.x, s.impact.y - s.muzzle.y, 0}, {1, 0, 0});
        const float big = s.zone == HitZone::Head ? 1.3f : s.zone == HitZone::Torso ? 1.0f : 0.7f;
        const float step = 25 + 25 * hash01(s.seed ^ 0x11u);
        drops({s.impact.x + dir.x * step, s.impact.y + dir.y * step, s.ground}, 9 * big, s.seed, time);
        if (s.zone == HitZone::Head || s.zone == HitZone::Torso) {
            const float far = step + 30 + 30 * hash01(s.seed ^ 0x13u);
            drops({s.impact.x + dir.x * far, s.impact.y + dir.y * far, s.ground}, 6 * big, s.seed ^ 0x77u, time);
        }
        return;
    }
    if (!settings_.decals || settings_.max_holes == 0 || s.surface == HitSurface::None ||
        s.surface == HitSurface::Crash) {
        return;
    }
    Mark& m = place(holes_, settings_.max_holes);
    m.used = true;
    m.position = s.impact;
    m.normal = unit_or(s.normal, {0, 0, 1});
    m.born = time;
    m.seed = particle_hash(s.seed ^ 0x401eu);
    m.alpha = 0.95f;
    switch (s.surface) {
    case HitSurface::Glass:
        m.kind = MarkKind::Crack;
        m.radius = 16;
        m.color = {0.80f, 0.84f, 0.88f};
        m.alpha = 0.75f;
        break;
    case HitSurface::Metal:
        m.kind = MarkKind::Hole;
        m.radius = 3.5f;
        m.color = {0.42f, 0.42f, 0.44f};
        break;
    case HitSurface::Ground:
        m.kind = MarkKind::Hole;
        m.radius = 6;
        m.color = {0.22f, 0.19f, 0.15f};
        break;
    default:
        m.kind = MarkKind::Hole;
        m.radius = 4.5f;
        m.color = {0.48f, 0.45f, 0.40f};
        break;
    }
    // The impact on a wall or a car is where the simulation's circle was crossed, not the mesh:
    // the hole shows on whatever surface lies within a metre or so along the shot.
    m.depth = s.surface == HitSurface::Ground ? 8.0f : 60.0f;
}

CombatEffects::Pending& CombatEffects::push(ParticleKind kind, std::uint32_t seed, std::uint32_t count,
                                            float distance) {
    Pending& p = pending_.emplace_back();
    std::memset(&p.e, 0, sizeof p.e);
    p.e.misc[0] = static_cast<float>(kind);
    p.e.misc[1] = bits(seed);
    p.count = std::max<std::uint32_t>(count, 1);
    p.distance = distance;
    return p;
}

CombatEffects::Pending* CombatEffects::burst(ParticleKind kind, std::uint32_t seed, std::uint32_t count,
                                             float distance, float age, float spread, float lifetime) {
    if (age < 0 || age - spread >= lifetime) {
        return nullptr; // none born yet, or all dead
    }
    Pending& p = push(kind, seed, count, distance);
    p.e.misc[3] = bits(kFlagBurst);
    p.e.shape[2] = lifetime;
    p.e.timing[1] = age;
    p.e.timing[2] = spread / static_cast<float>(p.count);
    p.e.timing[3] = 1;
    return &p;
}

void CombatEffects::add_mark(const Mark& m, const FireView& view, double time) {
    const float distance = length(m.position - view.eye);
    if (m.kind != MarkKind::Pool && distance > settings_.drop_distance) {
        return;
    }
    if (!sphere_visible(view.frustum, m.position, std::max(m.radius, m.depth) * 1.5f)) {
        return;
    }
    const auto age = static_cast<float>(time - m.born);
    float size = m.radius;
    Vec3 color = m.color;
    float alpha = m.alpha;
    ParticleTexture layer = ParticleTexture::Hole;
    switch (m.kind) {
    case MarkKind::Pool:
        // The area grows about as the blood comes out, slower and slower.
        size *= 0.12f + 0.88f * std::sqrt(std::clamp(age / std::max(settings_.pool_seconds, 0.1f), 0.0f, 1.0f));
        layer = ParticleTexture::Pool;
        break;
    case MarkKind::Drops:
        layer = ParticleTexture::Drops;
        break;
    case MarkKind::Hole:
        layer = ParticleTexture::Hole;
        break;
    case MarkKind::Crack:
        layer = ParticleTexture::Crack;
        break;
    }
    if (m.kind == MarkKind::Pool || m.kind == MarkKind::Drops) {
        // Blood dries darker; drops (thin) dry faster than a pool.
        const float dry = m.kind == MarkKind::Pool ? settings_.dry_seconds : settings_.dry_seconds * 0.4f;
        color = blend(m.color, kDryBlood, smooth01(age / std::max(dry, 0.1f)));
    }
    if (m.fading >= 0) {
        alpha *= 1 - std::clamp(static_cast<float>(time - m.fading) / fade_duration(m), 0.0f, 1.0f);
    }
    if (alpha <= 0.005f) {
        return;
    }
    Pending& p = push(ParticleKind::Mark, m.seed, 1, distance);
    p.mark = true;
    set4(p.e.origin, m.position, 0);
    set4(p.e.velocity, m.normal, 0);
    set4(p.e.shape, size, m.depth, 1, 1);
    set4(p.e.color0, color, alpha);
    set4(p.e.color1, color, alpha);
    p.e.extra[0] = static_cast<float>(layer);
    p.e.extra[1] = hash01(m.seed) * kTwoPi; // rotation
    p.e.misc[3] = bits(kFlagBurst);
    p.e.timing[1] = 0.5f;
    p.e.timing[3] = 1;
}

void CombatEffects::add_burst(const Burst& b, const FireView& view, double time) {
    const ShotEffect& s = b.shot;
    const auto age = static_cast<float>(time - b.start);
    const Vec3 dir = unit_or(s.impact - s.muzzle, {1, 0, 0});
    const bool rifle = s.weapon == Weapon::Rifle;
    const std::uint32_t seed = particle_hash(s.seed ^ 0xc0b7u);

    if (b.muzzle && age < 2.0f && sphere_visible(view.frustum, s.muzzle, 150)) {
        const float d = length(s.muzzle - view.eye);
        // The flash: a bright ball and a short star of sparks out of the barrel.
        if (Pending* p = burst(ParticleKind::Glow, seed, 1, d, age, 0, 0.07f)) {
            set4(p->e.origin, s.muzzle + dir * 6, 0);
            set4(p->e.shape, rifle ? 38.0f : 28.0f, rifle ? 48.0f : 34.0f, 0.07f, 0);
            set4(p->e.color0, Vec3{1.0f, 0.72f, 0.38f} * (rifle ? 6.5f : 5.0f), 0);
            set4(p->e.color1, Vec3{}, 0);
        }
        if (Pending* p = burst(ParticleKind::Spark, seed ^ 1u, 8, d, age, 0.01f, 0.06f)) {
            set4(p->e.origin, s.muzzle + dir * 4, 0);
            set4(p->e.velocity, dir * (rifle ? 900.0f : 650.0f), 250);
            set4(p->e.shape, 5, 2, 0.06f, 0);
            set4(p->e.color0, Vec3{1.0f, 0.82f, 0.45f} * 12, 0);
            set4(p->e.color1, Vec3{1.0f, 0.40f, 0.10f} * 3, 0);
            p->e.extra[2] = 0.012f;
        }
        // A puff of powder smoke that drifts and thins.
        if (Pending* p = burst(ParticleKind::Smoke, seed ^ 2u, 4, d, age, 0.03f, 1.6f)) {
            set4(p->e.origin, s.muzzle + dir * 8, 2);
            set4(p->e.velocity, dir * 60 + Vec3{0, 0, 15}, 10);
            set4(p->e.accel, 0, 0, 12, 1.5f);
            set4(p->e.shape, 6, rifle ? 34.0f : 26.0f, 1.6f, 0);
            set4(p->e.color0, Vec3{0.55f, 0.55f, 0.56f}, rifle ? 0.28f : 0.2f);
            set4(p->e.color1, Vec3{0.62f, 0.62f, 0.63f}, 0);
            p->e.misc[3] = bits(kFlagBurst | kFlagTexB);
        }
        // A rifle's tracer: a faint streak along the shot, as long as the bullet takes.
        const float span = length(s.impact - s.muzzle);
        if (rifle && settings_.tracers && span > 100 && s.surface != HitSurface::None) {
            const float life = std::max(s.travel, 0.05f);
            const float speed = span / life;
            const float middle = length((s.muzzle + s.impact) * 0.5f - view.eye);
            if (Pending* p = burst(ParticleKind::Spark, seed ^ 3u, 1, middle, age, 0, life)) {
                set4(p->e.origin, s.muzzle + dir * 20, 0);
                set4(p->e.velocity, dir * speed, 0);
                set4(p->e.shape, 2.5f, 2.5f, life, 0);
                set4(p->e.color0, Vec3{1.0f, 0.86f, 0.62f} * 3.5f, 0);
                set4(p->e.color1, Vec3{1.0f, 0.70f, 0.45f} * 2.0f, 0);
                p->e.extra[2] = std::min(0.06f, 90.0f / speed); // about 90 units long
            }
        }
    }

    const float ia = age - (b.muzzle ? s.travel : 0.0f); // since the impact
    if (ia < 0 || s.surface == HitSurface::None || !sphere_visible(view.frustum, s.impact, 200)) {
        return;
    }
    const float d = length(s.impact - view.eye);
    const Vec3 n = unit_or(s.normal, {0, 0, 1});
    switch (s.surface) {
    case HitSurface::Flesh:
        if (!s.stopped && settings_.blood) {
            const bool head = s.zone == HitZone::Head;
            // A spurt of droplets out of the wound, along the shot, falling; and a fine red mist.
            if (Pending* p = burst(ParticleKind::Spray, seed ^ 4u, head ? 32 : 24, d, ia, 0.03f, 0.55f)) {
                set4(p->e.origin, s.impact, 2);
                set4(p->e.velocity, dir * 220 + Vec3{0, 0, 70}, 140);
                set4(p->e.accel, 0, 0, kGravity, 0.6f);
                set4(p->e.shape, 2.5f, 4.5f, 0.55f, 0);
                set4(p->e.color0, Vec3{0.30f, 0.012f, 0.010f}, 0.95f);
                set4(p->e.color1, Vec3{0.22f, 0.010f, 0.008f}, 0.85f);
                p->e.extra[2] = 0.015f;
            }
            if (Pending* p = burst(ParticleKind::Smoke, seed ^ 5u, 4, d, ia, 0.02f, 0.35f)) {
                set4(p->e.origin, s.impact, 3);
                set4(p->e.velocity, dir * 90, 40);
                set4(p->e.accel, 0, 0, 0, 3);
                set4(p->e.shape, 8, head ? 30.0f : 24.0f, 0.35f, 0);
                set4(p->e.color0, Vec3{0.35f, 0.02f, 0.02f}, 0.45f);
                set4(p->e.color1, Vec3{0.30f, 0.02f, 0.02f}, 0);
                p->e.misc[3] = bits(kFlagBurst | kFlagTexB);
            }
        } else if (Pending* p = burst(ParticleKind::Smoke, seed ^ 5u, 3, d, ia, 0.02f, 0.5f)) {
            // Stopped by a vest (or no blood wanted): a puff of fabric.
            set4(p->e.origin, s.impact, 3);
            set4(p->e.velocity, dir * -40.0f, 30);
            set4(p->e.accel, 0, 0, 0, 3);
            set4(p->e.shape, 6, 20, 0.5f, 0);
            set4(p->e.color0, Vec3{0.36f, 0.37f, 0.40f}, 0.3f);
            set4(p->e.color1, Vec3{0.40f, 0.41f, 0.44f}, 0);
            p->e.misc[3] = bits(kFlagBurst | kFlagTexB);
        }
        break;
    case HitSurface::Metal:
        if (Pending* p = burst(ParticleKind::Spark, seed ^ 6u, 16, d, ia, 0.02f, 0.4f)) {
            set4(p->e.origin, s.impact, 1);
            set4(p->e.velocity, n * 250 + Vec3{0, 0, 80}, 300);
            set4(p->e.accel, 0, 0, kGravity, 0.5f);
            set4(p->e.shape, 3, 1.5f, 0.4f, 0);
            set4(p->e.color0, Vec3{1.0f, 0.85f, 0.5f} * 14, 0);
            set4(p->e.color1, Vec3{1.0f, 0.35f, 0.08f} * 3, 0);
            p->e.extra[2] = 0.02f;
        }
        if (Pending* p = burst(ParticleKind::Smoke, seed ^ 7u, 2, d, ia, 0.02f, 0.6f)) {
            set4(p->e.origin, s.impact, 2);
            set4(p->e.velocity, n * 50, 20);
            set4(p->e.accel, 0, 0, 10, 2);
            set4(p->e.shape, 5, 16, 0.6f, 0);
            set4(p->e.color0, Vec3{0.45f, 0.45f, 0.46f}, 0.3f);
            set4(p->e.color1, Vec3{0.5f, 0.5f, 0.5f}, 0);
            p->e.misc[3] = bits(kFlagBurst | kFlagTexB);
        }
        break;
    case HitSurface::Glass:
        // Glittering splinters that fall; the crack stays as a mark.
        if (Pending* p = burst(ParticleKind::Debris, seed ^ 8u, 24, d, ia, 0.03f, 0.7f)) {
            set4(p->e.origin, s.impact, 4);
            set4(p->e.velocity, n * 120 - dir * 40, 160);
            set4(p->e.accel, 0, 0, kGravity, 0.2f);
            set4(p->e.shape, 1.8f, 1.8f, 0.7f, 0);
            set4(p->e.color0, Vec3{0.80f, 0.85f, 0.90f}, 0.85f);
            set4(p->e.color1, Vec3{0.80f, 0.85f, 0.90f}, 0.6f);
            p->e.extra[1] = 10;
        }
        if (Pending* p = burst(ParticleKind::Spark, seed ^ 9u, 6, d, ia, 0.05f, 0.25f)) {
            set4(p->e.origin, s.impact, 4);
            set4(p->e.velocity, n * 80, 120);
            set4(p->e.accel, 0, 0, kGravity, 0.2f);
            set4(p->e.shape, 2, 1, 0.25f, 0);
            set4(p->e.color0, Vec3{0.9f, 0.95f, 1.0f} * 4, 0);
            set4(p->e.color1, Vec3{0.9f, 0.95f, 1.0f}, 0);
        }
        break;
    case HitSurface::Hard:
    case HitSurface::Ground: {
        const bool ground = s.surface == HitSurface::Ground;
        const Vec3 dust = ground ? Vec3{0.42f, 0.36f, 0.28f} : Vec3{0.56f, 0.52f, 0.47f};
        if (Pending* p = burst(ParticleKind::Smoke, seed ^ 10u, 6, d, ia, 0.05f, ground ? 1.2f : 1.4f)) {
            set4(p->e.origin, s.impact, 3);
            set4(p->e.velocity, ground ? Vec3{0, 0, 120} - dir * 30 : n * 80 + Vec3{0, 0, 20}, 45);
            set4(p->e.accel, 0, 0, -10, 2);
            set4(p->e.shape, 6, ground ? 26.0f : 30.0f, ground ? 1.2f : 1.4f, 0);
            set4(p->e.color0, dust, 0.55f);
            set4(p->e.color1, dust * 1.1f, 0);
            p->e.misc[3] = bits(kFlagBurst | kFlagTexB);
        }
        if (Pending* p = burst(ParticleKind::Debris, seed ^ 11u, 8, d, ia, 0.02f, 0.6f)) {
            set4(p->e.origin, s.impact, 2);
            set4(p->e.velocity, (ground ? Vec3{0, 0, 1} : n) * 180 + Vec3{0, 0, 100}, 140);
            set4(p->e.accel, 0, 0, kGravity, 0.1f);
            set4(p->e.shape, 2.5f, 2.5f, 0.6f, 0);
            set4(p->e.color0, dust * 0.8f, 1);
            set4(p->e.color1, dust * 0.8f, 1);
            p->e.extra[1] = 8;
        }
        if (!ground) {
            if (Pending* p = burst(ParticleKind::Spark, seed ^ 12u, 4, d, ia, 0.01f, 0.15f)) {
                set4(p->e.origin, s.impact, 1);
                set4(p->e.velocity, n * 200, 200);
                set4(p->e.shape, 2, 1, 0.15f, 0);
                set4(p->e.color0, Vec3{1.0f, 0.8f, 0.5f} * 5, 0);
                set4(p->e.color1, Vec3{1.0f, 0.4f, 0.1f}, 0);
                p->e.extra[2] = 0.015f;
            }
        }
        break;
    }
    case HitSurface::Crash:
        // `n` points out of the struck side; most of it is squeezed out sideways and up.
        if (Pending* p = burst(ParticleKind::Spark, seed ^ 13u, 70, d, ia, 0.09f, 0.55f)) {
            set4(p->e.origin, s.impact, 14);
            set4(p->e.velocity, n * 90 + Vec3{0, 0, 150}, 420);
            set4(p->e.accel, 0, 0, kGravity, 0.4f);
            set4(p->e.shape, 2.6f, 1.2f, 0.55f, 0);
            set4(p->e.color0, Vec3{1.0f, 0.80f, 0.45f} * 12, 0);
            set4(p->e.color1, Vec3{1.0f, 0.32f, 0.06f} * 2, 0);
            p->e.extra[2] = 0.022f;
        }
        if (Pending* p = burst(ParticleKind::Debris, seed ^ 14u, 90, d, ia, 0.08f, 0.9f)) {
            set4(p->e.origin, s.impact, 16);
            set4(p->e.velocity, n * 60 + Vec3{0, 0, 140}, 260);
            set4(p->e.accel, 0, 0, kGravity, 0.2f);
            set4(p->e.shape, 1.3f, 1.3f, 0.9f, 0);
            set4(p->e.color0, Vec3{0.80f, 0.86f, 0.88f}, 0.9f);
            set4(p->e.color1, Vec3{0.80f, 0.86f, 0.88f}, 0.5f);
            p->e.extra[1] = 12;
        }
        if (Pending* p = burst(ParticleKind::Smoke, seed ^ 15u, 12, d, ia, 0.12f, 1.8f)) {
            set4(p->e.origin, s.impact, 18);
            set4(p->e.velocity, n * 30 + Vec3{0, 0, 26}, 60);
            set4(p->e.accel, 0, 0, 6, 2);
            set4(p->e.shape, 14, 58, 1.8f, 0);
            set4(p->e.color0, Vec3{0.50f, 0.48f, 0.45f}, 0.34f);
            set4(p->e.color1, Vec3{0.55f, 0.54f, 0.52f}, 0);
            p->e.misc[3] = bits(kFlagBurst | kFlagTexB);
        }
        break;
    case HitSurface::None:
        break;
    }
}

void CombatEffects::update(const FireView& view, double time) {
    frame_.clear();
    pending_.clear();
    light_count_ = 0;
    stats_ = {};
    frame_.time = static_cast<float>(std::fmod(time, 4096.0));

    // Impacts land: holes, cracks and the drops a wound throws behind it.
    for (Burst& b : bursts_) {
        if (!b.impacted && time >= b.start + (b.muzzle ? b.shot.travel : 0.0f)) {
            b.impacted = true;
            add_hole(b.shot, time);
        }
    }
    // A burst ends when its longest particles (powder smoke, 1.6 s) have died.
    std::erase_if(bursts_, [&](const Burst& b) { return b.impacted && time - b.start > b.shot.travel + 2.5; });

    age_marks(pools_, settings_.blood ? settings_.max_pools : 0, time);
    age_marks(drops_, settings_.blood ? settings_.max_drops : 0, time);
    age_marks(holes_, settings_.decals ? settings_.max_holes : 0, time);
    for (const auto* marks : {&pools_, &drops_, &holes_}) {
        for (const Mark& m : *marks) {
            if (m.used) {
                add_mark(m, view, time);
                stats_.pools += m.kind == MarkKind::Pool ? 1 : 0;
                stats_.drops += m.kind == MarkKind::Drops ? 1 : 0;
                stats_.holes += m.kind == MarkKind::Hole || m.kind == MarkKind::Crack ? 1 : 0;
            }
        }
    }
    for (const Burst& b : bursts_) {
        add_burst(b, view, time);
    }
    stats_.bursts = static_cast<std::uint32_t>(bursts_.size());

    // Muzzle lights: the brightest at the eye, for the frame's few light slots.
    lights_.clear();
    if (settings_.muzzle_lights) {
        constexpr float kFlash = 0.06f;
        for (const Burst& b : bursts_) {
            const auto age = static_cast<float>(time - b.start);
            if (!b.muzzle || age < 0 || age >= kFlash) {
                continue;
            }
            const float k = 1 - age / kFlash;
            const bool rifle = b.shot.weapon == Weapon::Rifle;
            MuzzleLight l;
            l.position = b.shot.muzzle + unit_or(b.shot.impact - b.shot.muzzle, {1, 0, 0}) * 10;
            l.color = Vec3{1.0f, 0.70f, 0.35f} * ((rifle ? 9.0f : 6.0f) * k);
            l.range = rifle ? 700.0f : 500.0f;
            l.score = k / std::max(length(l.position - view.eye), 100.0f);
            lights_.push_back(l);
        }
        std::sort(lights_.begin(), lights_.end(),
                  [](const MuzzleLight& a, const MuzzleLight& b) { return a.score > b.score; });
        light_count_ = static_cast<std::uint32_t>(
            std::min<std::size_t>({lights_.size(), chosen_.size(), settings_.max_lights}));
        std::copy_n(lights_.begin(), light_count_, chosen_.begin());
    }
    stats_.lights = light_count_;
    finish();
}

void CombatEffects::finish() {
    order_.resize(pending_.size());
    for (std::uint32_t i = 0; i < order_.size(); ++i) {
        order_[i] = i;
    }
    // Marks first (they lie on surfaces, under every particle), in the order they were made; then
    // the short effects from far to near.
    std::stable_sort(order_.begin(), order_.end(), [&](std::uint32_t a, std::uint32_t b) {
        const Pending &pa = pending_[a], &pb = pending_[b];
        if (pa.mark != pb.mark) {
            return pa.mark;
        }
        return !pa.mark && pa.distance > pb.distance;
    });
    // Budget for the short effects: the farthest go first.
    std::uint64_t blocks = 0;
    for (const Pending& p : pending_) {
        blocks += p.mark ? 0 : blocks_of(p.count);
    }
    const std::uint64_t budget = std::max<std::uint32_t>(settings_.budget, kParticleBlock) / kParticleBlock;
    for (std::uint32_t idx : order_) {
        if (blocks <= budget) {
            break;
        }
        Pending& p = pending_[idx];
        if (!p.mark && p.count > 0) {
            blocks -= blocks_of(p.count);
            p.count = 0;
            stats_.budget_limited = true;
        }
    }
    marks_in_frame_ = 0;
    for (std::uint32_t idx : order_) {
        Pending& p = pending_[idx];
        if (p.count == 0) {
            continue;
        }
        p.e.shape[3] = static_cast<float>(p.count);
        p.e.misc[2] = static_cast<float>(frame_.blocks.size());
        const auto emitter = static_cast<std::uint32_t>(frame_.emitters.size());
        frame_.emitters.push_back(p.e);
        frame_.blocks.insert(frame_.blocks.end(), blocks_of(p.count), emitter);
        marks_in_frame_ += p.mark ? 1 : 0;
    }
    frame_.particles = static_cast<std::uint32_t>(frame_.blocks.size()) * kParticleBlock;
    stats_.marks_drawn = marks_in_frame_;
    stats_.emitters = static_cast<std::uint32_t>(frame_.emitters.size());
    stats_.particles = frame_.particles;
}

void CombatEffects::compose(const ParticleFrame* fire, ParticleFrame& out) const {
    out.clear();
    const ParticleFrame& sky = fire ? *fire : frame_;
    out.sun_direction = sky.sun_direction;
    out.sun_color = sky.sun_color;
    out.ambient = sky.ambient;
    out.time = sky.time;
    out.library = sky.library;
    out.haze = fire && fire->haze;
    append(out, frame_, 0, marks_in_frame_);
    if (fire) {
        append(out, *fire, 0, fire->emitters.size());
    }
    append(out, frame_, marks_in_frame_, frame_.emitters.size());
}

void CombatEffects::add_lights(FrameParams& frame) const {
    for (std::uint32_t i = 0; i < light_count_ && frame.light_count < kMaxLights; ++i) {
        Light& l = frame.lights[frame.light_count++];
        l.type = Light::Type::Point;
        l.position = chosen_[i].position;
        l.color = chosen_[i].color;
        l.range = chosen_[i].range;
    }
}

} // namespace oe::render
