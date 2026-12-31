#include "combat_view.hpp"

#include "oe/model/unit.hpp"
#include "oe/render/culling.hpp"
#include "oe/render/math.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace oe::viewer {

namespace {

using render::operator+;
using render::operator-;
using render::operator*;

constexpr float kHouseCell = 2000; // 40 m: the grid enclosure() counts houses in

std::int64_t cell_key(float x, float y) {
    const auto cx = static_cast<std::int64_t>(std::floor(x / kHouseCell));
    const auto cy = static_cast<std::int64_t>(std::floor(y / kHouseCell));
    return cx * 0x100000 + cy;
}

std::uint32_t hash32(std::uint64_t x) {
    return render::particle_hash(static_cast<std::uint32_t>(x) ^ static_cast<std::uint32_t>(x >> 32) * 0x9E3779B9u);
}

bool lying(const sim::ObjectState& s) {
    return (s.flags & (sim::kInjured | sim::kDead)) != 0;
}

bool out_of_sight(const sim::ObjectState& s) {
    return (s.flags & (sim::kHidden | sim::kInVehicle | sim::kInHouse)) != 0;
}

// Lying where the body is: not up again, carried, hidden or inside something.
bool lies_on_ground(const sim::ObjectState& s) {
    return lying(s) && !out_of_sight(s) && (s.flags & sim::kCarried) == 0;
}

audio::CombatSlot slot_of(render::HitSurface surface, bool stopped) {
    switch (surface) {
    case render::HitSurface::Flesh:
        return stopped ? audio::CombatSlot::Vest : audio::CombatSlot::Flesh;
    case render::HitSurface::Metal:
        return audio::CombatSlot::Metal;
    case render::HitSurface::Glass:
        return audio::CombatSlot::Glass;
    case render::HitSurface::Ground:
        return audio::CombatSlot::Ground;
    default:
        return audio::CombatSlot::Hard;
    }
}

} // namespace

void CombatView::reset() {
    effects_.reset();
    cues_.clear();
    showers_.clear();
    wounds_.clear();
    trails_.clear();
    last_seq_ = 0;
    seen_ = false;
    houses_of_.reset();
    houses_.clear();
    last_time_ = -1;
}

float CombatView::enclosure(const GameLink& link, Vec3 at) {
    const auto list = link.client().object_list();
    if (list != houses_of_) {
        houses_of_ = list;
        houses_.clear();
        if (list) {
            for (const net::WorldObject& o : *list) {
                if (o.kind == sim::ObjectKind::House || o.kind == sim::ObjectKind::OpenHouse) {
                    auto& n = houses_[cell_key(o.position.x, o.position.y)];
                    n = static_cast<std::uint16_t>(std::min(n + 1, 0xffff));
                }
            }
        }
    }
    // The houses in the cell and its eight neighbours (an 120 m square): a few make a street.
    int count = 0;
    for (int dx = -1; dx <= 1; ++dx) {
        for (int dy = -1; dy <= 1; ++dy) {
            const auto it = houses_.find(cell_key(at.x + static_cast<float>(dx) * kHouseCell,
                                                  at.y + static_cast<float>(dy) * kHouseCell));
            count += it != houses_.end() ? it->second : 0;
        }
    }
    return std::clamp(static_cast<float>(count) / 8.0f, 0.0f, 1.0f);
}

void CombatView::pool_under(const sim::ObjectState& person, float radius, double now) {
    if (settle_) { // born long ago, so it has its size
        effects_.pool(person.id.value, person.position, radius, now - effects_.settings().pool_seconds);
    }
    effects_.pool(person.id.value, person.position, radius, now);
}

void CombatView::shot(const sim::event::ShotFired& e, std::uint64_t seq, const sim::Snapshot& latest,
                      const GameLink& link, const std::unordered_map<std::uint32_t, Vec3>& hands, double now) {
    render::ShotEffect s;
    s.seed = hash32(seq);
    s.travel = std::clamp(e.travel, 0.0f, 2.0f);
    s.impact = e.impact;
    // The gun: the server says what was fired (pistols, a person's rifle or submachine gun, a
    // car's gun out of the window).
    const auto kind = static_cast<sim::WeaponKind>(e.weapon);
    const bool smg = kind == sim::WeaponKind::Smg || kind == sim::WeaponKind::CarRifle;
    const bool rifle = smg || kind == sim::WeaponKind::Rifle;
    s.weapon = rifle ? render::Weapon::Rifle : render::Weapon::Pistol;
    // The muzzle: a little in front of the hand that holds the gun, else where the shot started.
    s.muzzle = e.origin;
    if (const auto hand = hands.find(e.shooter.value); hand != hands.end()) {
        const Vec3 to = render::normalize(Vec3{e.impact.x - hand->second.x, e.impact.y - hand->second.y,
                                               e.impact.z - hand->second.z});
        s.muzzle = hand->second + to * (rifle ? 40.0f : 15.0f);
    }
    const Vec3 dir = render::normalize(s.impact - s.muzzle);
    const Vec3 flat = render::normalize(Vec3{dir.x, dir.y, 0});
    s.normal = Vec3{-flat.x, -flat.y, 0};

    const auto zone_bits = static_cast<std::uint8_t>(e.hit_zone & ~sim::kHitZoneStopped);
    s.zone = zone_bits <= 4 ? static_cast<render::HitZone>(zone_bits) : render::HitZone::None;
    s.stopped = (e.hit_zone & sim::kHitZoneStopped) != 0;
    const net::WorldObject* hit = e.hit ? link.client().object(e.hit) : nullptr;
    const sim::ObjectState* victim = e.hit ? latest.find(e.hit) : nullptr;
    if (hit && hit->kind == sim::ObjectKind::Person) {
        s.surface = render::HitSurface::Flesh;
        if (victim) {
            // At the wound's height on the side facing the shooter (the sim's point is on its circle).
            const float height = lying(*victim) ? 12.0f : render::hit_zone_height(s.zone);
            s.impact = Vec3{victim->position.x - flat.x * 8, victim->position.y - flat.y * 8,
                            victim->position.z + height};
            s.ground = victim->position.z;
        }
        if (!s.stopped) {
            wounds_[e.hit.value] = Wound{now, s.zone};
        }
    } else if (hit && hit->kind == sim::ObjectKind::Vehicle) {
        s.surface = render::HitSurface::Metal;
    } else if (hit) {
        s.surface = render::HitSurface::Hard; // houses, walls, objects
    } else {
        // Nothing in the way: it came down somewhere near the end of its range.
        s.surface = render::HitSurface::Ground;
        s.impact.z = link.ground_height(s.impact.x, s.impact.y);
        s.normal = {0, 0, 1};
    }
    if (s.surface != render::HitSurface::Flesh) {
        s.ground = link.ground_height(s.impact.x, s.impact.y);
    }
    effects_.shot(s, now);

    audio::CombatCue fire;
    fire.kind = audio::CombatCue::Kind::Shot;
    fire.position = s.muzzle;
    fire.rifle = rifle;
    fire.smg = smg; // a submachine gun or a gun out of a car's window: its own sound (CombatSlot::Smg)
    fire.enclosure = enclosure(link, s.muzzle);
    fire.seed = s.seed;
    cues_.push_back(fire);
    audio::CombatCue impact;
    impact.kind = audio::CombatCue::Kind::Impact;
    impact.position = s.impact;
    impact.impact = slot_of(s.surface, s.stopped);
    impact.delay = s.travel;
    impact.seed = s.seed ^ 0x1u;
    cues_.push_back(impact);
}

void CombatView::run_demo(const GameLink& link, double now) {
    const Vec3 c = demo_centre_;
    const auto ground = [&](float x, float y) { return Vec3{x, y, link.ground_height(x, y)}; };
    if (demo_next_ < 0) {
        // Pools: dried long ago, half grown, just begun; a trail of drops leading to the fresh one.
        effects_.pool(0xD0000001u, ground(c.x - 150, c.y + 120), 55, now - 400);
        effects_.pool(0xD0000002u, ground(c.x, c.y + 120), 50, now - 15);
        effects_.pool(0xD0000003u, ground(c.x + 150, c.y + 120), 45, now - 1);
        for (int i = 0; i < 12; ++i) {
            const float t = static_cast<float>(i);
            const Vec3 at = ground(c.x + 150 + t * 35, c.y + 140 + std::sin(t * 0.7f) * 25);
            effects_.drops(at, 6, 0xD100u + static_cast<std::uint32_t>(i), now - 60 + t * 4);
        }
        demo_next_ = now;
    }
    // The demo has no bodies: it keeps its pools itself.
    effects_.pool(0xD0000001u, ground(c.x - 150, c.y + 120), 55, now);
    effects_.pool(0xD0000002u, ground(c.x, c.y + 120), 50, now);
    effects_.pool(0xD0000003u, ground(c.x + 150, c.y + 120), 45, now);
    if (now < demo_next_) {
        return;
    }
    demo_next_ = now + 0.2;
    // In turn: a head, a torso, a vest, a car, a window, a wall, the ground; rifle every third shot.
    static constexpr render::HitSurface kSurfaces[] = {
        render::HitSurface::Flesh, render::HitSurface::Flesh, render::HitSurface::Flesh, render::HitSurface::Metal,
        render::HitSurface::Glass, render::HitSurface::Hard,  render::HitSurface::Ground};
    const auto k = static_cast<std::uint32_t>(demo_shots_++ % std::size(kSurfaces));
    render::ShotEffect s;
    s.seed = hash32(0xDE300000ull + demo_shots_);
    s.weapon = demo_shots_ % 3 == 0 ? render::Weapon::Rifle : render::Weapon::Pistol;
    s.surface = kSurfaces[k];
    const Vec3 from = ground(c.x - 500, c.y - 150);
    s.muzzle = from + Vec3{0, 0, 70};
    const Vec3 at = ground(c.x - 120 + static_cast<float>(k) * 45, c.y - 60);
    s.ground = at.z;
    s.zone = k == 0 ? render::HitZone::Head : render::HitZone::Torso;
    s.stopped = k == 2;
    s.impact = at + Vec3{0, 0, s.surface == render::HitSurface::Ground ? 0.0f
                                : s.surface == render::HitSurface::Flesh ? render::hit_zone_height(s.zone)
                                                                         : 60.0f};
    const Vec3 flat = render::normalize(Vec3{at.x - from.x, at.y - from.y, 0});
    s.normal = s.surface == render::HitSurface::Ground ? Vec3{0, 0, 1} : Vec3{-flat.x, -flat.y, 0};
    s.travel = render::length(s.impact - s.muzzle) / (s.weapon == render::Weapon::Rifle ? 45000.0f : 17000.0f);
    effects_.shot(s, now);
    audio::CombatCue fire;
    fire.kind = audio::CombatCue::Kind::Shot;
    fire.position = s.muzzle;
    fire.rifle = s.weapon == render::Weapon::Rifle;
    fire.enclosure = enclosure(link, s.muzzle);
    fire.seed = s.seed;
    cues_.push_back(fire);
    audio::CombatCue impact;
    impact.kind = audio::CombatCue::Kind::Impact;
    impact.position = s.impact;
    impact.impact = slot_of(s.surface, s.stopped);
    impact.delay = s.travel;
    impact.seed = s.seed ^ 1u;
    cues_.push_back(impact);
}

void CombatView::debris(const sim::event::VehicleDebris& e, std::uint64_t seq, const sim::Snapshot& latest,
                        const GameLink& link, double now) {
    // Two vehicles often throw at the one place they met: one shower for both.
    std::erase_if(showers_, [&](const Shower& s) { return std::abs(latest.time - s.time) > kShowerSeconds; });
    if (std::ranges::any_of(showers_,
                            [&](const Shower& s) { return render::length(e.point - s.point) <= kShowerReach; })) {
        return;
    }
    showers_.push_back({e.point, latest.time});
    render::ShotEffect s;
    s.surface = render::HitSurface::Crash;
    s.impact = e.point;
    s.normal = render::normalize(Vec3{e.out.x, e.out.y, 0});
    s.muzzle = e.point + s.normal * 100.0f;
    s.ground = link.ground_height(e.point.x, e.point.y);
    s.seed = hash32(seq);
    effects_.impact(s, now);
    audio::CombatCue glass;
    glass.kind = audio::CombatCue::Kind::Impact;
    glass.position = e.point;
    glass.impact = audio::CombatSlot::Glass;
    glass.delay = 0.06f;
    glass.seed = s.seed;
    cues_.push_back(glass);
}

void CombatView::update(const sim::Snapshot& latest, const GameLink& link,
                        const std::unordered_map<std::uint32_t, Vec3>& hands, const Scene& scene,
                        std::uint32_t width, std::uint32_t height) {
    cues_.clear();
    const auto steady = std::chrono::steady_clock::now().time_since_epoch();
    const double now = time_ ? *time_ : std::chrono::duration<double>(steady).count();
    // The first frame shows none of the events from before it (a map loading, a join).
    if (!seen_) {
        seen_ = true;
        for (const sim::NumberedEvent& e : latest.recent_combat_events) {
            last_seq_ = std::max(last_seq_, e.seq);
        }
    }
    std::uint64_t newest = last_seq_;
    for (const sim::NumberedEvent& n : latest.recent_combat_events) {
        if (n.seq <= last_seq_) {
            continue;
        }
        newest = std::max(newest, n.seq);
        if (const auto* e = std::get_if<sim::event::ShotFired>(&n.event)) {
            shot(*e, n.seq, latest, link, hands, now);
        } else if (const auto* thrown = std::get_if<sim::event::VehicleDebris>(&n.event)) {
            debris(*thrown, n.seq, latest, link, now);
        } else if (const auto* f = std::get_if<sim::event::FistHit>(&n.event)) {
            if (const sim::ObjectState* victim = latest.find(f->victim)) {
                audio::CombatCue blow;
                blow.kind = audio::CombatCue::Kind::Fist;
                blow.position = victim->position + Vec3{0, 0, 60};
                blow.key = f->attacker.value;
                blow.seed = hash32(n.seq);
                cues_.push_back(blow);
            }
        } else {
            // Fell from a shot: a pool where it lies, as big as the wound bleeds.
            sim::ObjectId who;
            bool by_shot = false;
            if (const auto* i = std::get_if<sim::event::PersonInjured>(&n.event)) {
                who = i->object;
                by_shot = i->reason == sim::InjuryReason::Shot;
            } else if (const auto* d = std::get_if<sim::event::PersonDied>(&n.event)) {
                who = d->object;
                by_shot = d->reason == sim::InjuryReason::Shot;
            }
            const auto wound = wounds_.find(who.value);
            by_shot = by_shot || (wound != wounds_.end() && now - wound->second.time < 30);
            const sim::ObjectState* person = latest.find(who);
            const bool puddle = std::ranges::any_of(
                latest.blood, [&](const sim::BloodState& b) { return b.id.value == who.value && b.puddle; });
            if (by_shot && puddle && person && lies_on_ground(*person)) {
                const render::HitZone zone = wound != wounds_.end() ? wound->second.zone : render::HitZone::Torso;
                const float radius = zone == render::HitZone::Head    ? 55.0f
                                     : zone == render::HitZone::Torso ? 50.0f
                                     : zone == render::HitZone::Legs  ? 38.0f
                                                                      : 32.0f;
                pool_under(*person, radius, now);
            }
        }
    }
    last_seq_ = newest;
    if (demo_) {
        run_demo(link, now);
    }

    // Bleeding persons leave drops where they go, more the faster they bleed. One with a blood puddle
    // keeps a pool only while lying there; once up or taken away, the pool ages and fades.
    for (const sim::BloodState& b : latest.blood) {
        const sim::ObjectState* person = latest.find(b.id);
        if (!person || out_of_sight(*person)) {
            continue;
        }
        if (b.puddle && lies_on_ground(*person)) {
            pool_under(*person, std::clamp(30.0f + b.bleeding * 4.0f, 30.0f, 70.0f), now);
        }
        if (b.bleeding <= 0 || lying(*person) || (person->flags & sim::kCarried) != 0) {
            continue;
        }
        const float density = std::clamp(b.bleeding / 5.0f, 0.2f, 3.0f);
        Trail& t = trails_[b.id.value];
        const Vec3 at = person->position;
        const float spacing = 60.0f / density;
        const Vec3 moved = at - t.last;
        if (!t.started || render::length(Vec3{moved.x, moved.y, 0}) > spacing ||
            (now >= t.next && render::length(Vec3{moved.x, moved.y, 0}) < 20)) {
            const std::uint32_t seed = hash32((static_cast<std::uint64_t>(b.id.value) << 20) ^
                                              static_cast<std::uint64_t>(now * 10));
            const float side = (static_cast<float>(seed & 0xff) / 255.0f - 0.5f) * 16.0f;
            effects_.drops(Vec3{at.x + side, at.y - side * 0.5f, at.z}, 4.0f + 2.0f * density, seed, now);
            t.last = at;
            t.started = true;
            t.next = now + 3.0 / density;
        }
    }
    settle_ = false;
    // Forget trails and wounds of those who stopped bleeding or are long healed.
    std::erase_if(trails_, [&](const auto& t) {
        return std::none_of(latest.blood.begin(), latest.blood.end(),
                            [&](const sim::BloodState& b) { return b.id.value == t.first && b.bleeding > 0; });
    });
    std::erase_if(wounds_, [&](const auto& w) { return now - w.second.time > 60; });

    // This frame's particles.
    const float aspect = height ? static_cast<float>(width) / static_cast<float>(height) : 1.0f;
    render::FireView view;
    view.eye = scene.camera.eye();
    view.focus = scene.camera.pivot;
    view.frustum = render::frustum_from(render::operator*(scene.camera.projection(aspect), scene.camera.view()));
    view.pixels_per_unit_at_1 = static_cast<float>(height) / (2 * std::tan(scene.camera.lens_fov() * 0.5f));
    const auto& st = effects_.stats();
    if (last_time_ < 0 || st.pools + st.drops + st.holes + st.bursts > 0 || !cues_.empty()) {
        effects_.set_sky(scene.frame(aspect)); // only while there is something to light
    }
    last_time_ = now;
    effects_.update(view, now);
}

void CombatView::apply(render::FrameParams& frame) {
    if (effects_.empty() && effects_.stats().lights == 0) {
        return;
    }
    effects_.compose(frame.particles, merged_);
    frame.particles = merged_.emitters.empty() ? frame.particles : &merged_;
    effects_.add_lights(frame);
}

std::string CombatView::status() const {
    const auto& s = effects_.stats();
    if (s.pools + s.drops + s.holes + s.bursts == 0) {
        return {};
    }
    char buf[160];
    std::snprintf(buf, sizeof buf, "combat: %u pools, %u drops, %u holes, %u effects, %u particles%s", s.pools,
                  s.drops, s.holes, s.bursts, s.particles, s.budget_limited ? " (budget)" : "");
    return buf;
}

} // namespace oe::viewer
