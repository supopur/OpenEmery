#include "oe/model/unit.hpp"
#include "oe/render/math.hpp"
#include "oe/render/person_pose.hpp"

#include <doctest/doctest.h>

#include <array>
#include <map>
#include <string>
#include <string_view>
#include <vector>

using namespace oe;
using namespace oe::render;

namespace {

std::vector<std::string_view> clips(const PersonPoseInput& in) {
    std::array<std::string_view, kPersonClipChoices> out;
    const auto s = person_clips(in, out);
    return {s.begin(), s.end()};
}

// Clip lengths of adult_anim.vmo (ms) and whether they loop (Specs/animationinfo.xml).
class FakeClips final : public ClipSource {
public:
    FakeClips() {
        const std::pair<const char*, std::pair<double, bool>> all[] = {
            {"idle", {6699, true}}, {"walk", {999, true}}, {"run", {799, true}},
            {"idlegun", {6699, true}}, {"walkgun", {999, true}}, {"rungun", {799, true}},
            {"pistoltarget", {3999, true}}, {"pistolshoot", {499, false}}, {"idlerifle", {6699, true}},
            {"walkrifle", {999, true}}, {"targetrifle", {2666, true}}, {"shootrifle", {666, false}},
            {"kneelrifle", {1199, false}}, {"kneelrifleidle", {2666, true}}, {"standrifle", {1999, false}},
            {"becomeshot", {666, false}}, {"becomeunconsc", {2333, false}}, {"becomeunconsc2", {2333, false}},
            {"layingwounded01", {3333, true}}, {"unconscious01", {33, true}}, {"fistfight", {3999, true}},
            {"fistfightpol", {3999, true}}, {"fistfightend01", {2166, false}}, {"arrest", {999, true}},
            {"arrestidle", {6699, true}}, {"throwgrenade01", {1933, false}},
            {"throwgrenade02", {1700, false}}, {"stopperson", {3999, true}},
            {"stopvehicle", {3999, true}}, {"sendvehicle", {2999, true}}, {"kneeldown", {2333, false}},
            {"putobj03", {1000, false}}, {"useaxe", {1266, false}}, {"usescissors", {1499, true}},
        };
        for (const auto& [name, v] : all) {
            clips_[name] = v;
        }
    }
    double clip_length(std::string_view name) const override {
        const auto it = clips_.find(std::string(name));
        return it == clips_.end() ? -1 : it->second.first;
    }
    float clip_speed(std::string_view name) const override {
        return name == "usescissors" ? 0.5f : 1.0f;
    }
    bool clip_loops(std::string_view name) const override {
        const auto it = clips_.find(std::string(name));
        return it == clips_.end() || it->second.second;
    }

private:
    std::map<std::string, std::pair<double, bool>> clips_;
};

} // namespace

TEST_CASE("person pose: a script hand prop uses the equipped gait without native equipment") {
    PersonPoseInput in;
    in.hand_prop = true;
    CHECK(clips(in).front() == "idleequipped");
    in.scripted = "holdobj2";
    CHECK(clips(in).front() == "holdobj2");
    in.speed = 75;
    CHECK(clips(in).front() == "walkequipped");
    in.running = true;
    CHECK(clips(in).front() == "runequipped");
    in.hand_prop = false;
    CHECK(clips(in).front() == "run");
}

TEST_CASE("person pose: the clip follows what the person does") {
    PersonPoseInput in;
    CHECK(clips(in).front() == "idle");
    in.speed = 75;
    CHECK(clips(in).front() == "walk");
    in.speed = 300;
    in.running = true;
    CHECK(clips(in).front() == "run");
    in.equipment = model::kEquipFireHose;
    CHECK(clips(in).front() == "runequipped");
    CHECK(clips(in).back() == "walk"); // a model without the equipped clips still walks
    in.speed = 0;
    in.running = false;
    CHECK(clips(in).front() == "idleequipped");
    in.activity = PersonActivity::Extinguish;
    CHECK(clips(in).front() == "usehose");
    in.equipment = model::kEquipFireExtinguisher;
    CHECK(clips(in).front() == "useextinguis");
    in.activity = PersonActivity::None;
    in.equipment = 0;
    in.scripted = "curse";
    CHECK(clips(in).front() == "curse");
    in.speed = 75; // moving wins over a scripted clip
    CHECK(clips(in).front() == "walk");

    PersonPoseInput hurt;
    hurt.injured = true;
    CHECK(clips(hurt).front() == "layingwounded01");
    hurt.contaminated = true;
    CHECK(clips(hurt).front() == "layingcont");
    PersonPoseInput cougher;
    cougher.contaminated = cougher.coughing = true;
    CHECK(clips(cougher).front() == "cough");
    cougher.speed = 75; // only the sound while walking
    CHECK(clips(cougher).front() == "walk");
    hurt.carried = true;
    CHECK(clips(hurt).front() == "idleinjured02");
    hurt.dead = true;
    CHECK(clips(hurt).front() == "unconscious01");
    PersonPoseInput carrier;
    carrier.carrying = true;
    carrier.speed = 100;
    CHECK(clips(carrier).front() == "walkinjured");
    // The team with the casualty on its stretcher has no walkinjured: its own walk.
    CHECK(clips(carrier)[1] == "walk");
    PersonPoseInput on_stretcher;
    on_stretcher.injured = on_stretcher.carried = on_stretcher.stretcher = true;
    on_stretcher.speed = 100;
    CHECK(clips(on_stretcher).front() == "layingwounded02");
}

TEST_CASE("person pose: equipment in the hand") {
    CHECK(equipment_prototype(0, false).empty());
    CHECK(equipment_prototype(model::kEquipFireHose, false).ends_with("firehose01.e4p"));
    CHECK(equipment_prototype(model::kEquipFireHose, true).ends_with("firehose02.e4p"));
    CHECK(equipment_prototype(model::kEquipFireAxe, false).ends_with("fireaxe.e4p"));
}

TEST_CASE("person pose: a scripted one-shot clip holds its last frame until the person moves on") {
    ScriptedClip s;
    // BFERF's death check: kneeldown (one-shot, 2.33 s), a 5 s wait, then "standup".
    CHECK(s.update("kneeldown", false, 2333, 16) == "kneeldown"); // just switched: from the start
    CHECK(s.update("kneeldown", false, 2333, 2000) == "kneeldown");
    CHECK(s.update("kneeldown", false, 2333, 3000) == "kneeldown"); // past its end: holds
    CHECK(s.played_ms() > 2333);
    // "standup" is not among the base model's clips: the person's own (standing) clips again.
    CHECK(s.update("standup", false, 0, 16).empty());
    // Walking off ends a held one-shot clip for good, even once the person stands still again.
    CHECK(s.update("putobj03_b", false, 1000, 16) == "putobj03_b");
    CHECK(s.update("putobj03_b", false, 1000, 1500) == "putobj03_b");
    CHECK(s.update("putobj03_b", false, 1000, 16, 0, true).empty());
    CHECK(s.update("putobj03_b", false, 1000, 16).empty());
    // A looping clip plays whenever the person is idle, until something replaces it.
    CHECK(s.update("idleequipped2", true, 1000, 16) == "idleequipped2");
    CHECK(s.update("idleequipped2", true, 1000, 16, 0, true) == "idleequipped2");
    CHECK(s.update("idleequipped2", true, 1000, 60000) == "idleequipped2");
    CHECK(s.update("", true, 0, 16).empty());
}

TEST_CASE("person pose: weapons, aiming and kneeling riflemen") {
    PersonPoseInput in;
    in.equipment = model::kEquipPistol;
    CHECK(clips(in).front() == "idlegun");
    in.aim = true;
    CHECK(clips(in).front() == "pistoltarget");
    in.activity = PersonActivity::Shoot;
    CHECK(clips(in).front() == "pistoltarget");
    CHECK(person_upper_clip(in).empty()); // standing: the whole body aims
    in.speed = 75;
    CHECK(clips(in).front() == "walkgun");
    CHECK(person_upper_clip(in) == "pistoltarget"); // shooting while moving: layered
    in.speed = 300;
    in.running = true;
    CHECK(clips(in).front() == "rungun");
    CHECK(clips(in).back() == "walk"); // models without the gun clips still move

    PersonPoseInput rifle;
    rifle.equipment = model::kEquipRifle;
    CHECK(clips(rifle).front() == "idlerifle");
    CHECK_FALSE(person_kneels(rifle));
    rifle.kneel = true; // took aim (PrepareAim)
    CHECK(person_kneels(rifle));
    CHECK(clips(rifle).front() == "kneelrifleidle");
    rifle.activity = PersonActivity::Shoot;
    CHECK(clips(rifle).front() == "targetrifle");
    rifle.kneel = false; // a rifle shoots kneeling
    CHECK(person_kneels(rifle));
    rifle.speed = 75;
    CHECK_FALSE(person_kneels(rifle));
    CHECK(clips(rifle).front() == "walkrifle");
    rifle.aim = true;
    CHECK(person_upper_clip(rifle) == "targetrifle");

    // An MP5 or G36 aims and shoots standing: the aim over the standing rifle idle.
    PersonPoseInput light;
    light.equipment = model::kEquipRifle;
    light.light_gun = true;
    light.aim = true;
    light.activity = PersonActivity::Shoot;
    CHECK_FALSE(person_kneels(light));
    CHECK(clips(light).front() == "idlerifle");
    CHECK(person_upper_clip(light) == "targetrifle");
}

TEST_CASE("person pose: police orders, arrests, fights and crowds") {
    const auto first = [](PersonActivity a, std::uint32_t equipment = 0) {
        PersonPoseInput in;
        in.activity = a;
        in.equipment = equipment;
        return clips(in).front();
    };
    CHECK(first(PersonActivity::HaltPersons) == "stopperson");
    CHECK(first(PersonActivity::HaltVehicles) == "stopvehicle");
    CHECK(first(PersonActivity::SendVehicle) == "sendvehicle");
    CHECK(first(PersonActivity::SendPeople) == "sendperson");
    CHECK(first(PersonActivity::Talk) == "talkto");
    CHECK(first(PersonActivity::Negotiate) == "talkto");
    CHECK(first(PersonActivity::Negotiate, model::kEquipMegaphone) == "talkmegaphone");
    CHECK(first(PersonActivity::Throw) == "throwgrenade01");
    CHECK(first(PersonActivity::Arrest) == "fistfightend01"); // takes hold

    PersonPoseInput fighter;
    fighter.activity = PersonActivity::FistFight;
    fighter.variant = 1;
    CHECK(clips(fighter).front() == "fistfight01");
    fighter.variant = 2;
    CHECK(clips(fighter).front() == "fistfight02");
    fighter.police = true;
    CHECK(clips(fighter).front() == "fistfightpol");

    // The officer holds the arrested person in front: arrestidle standing, arrest (a walk) moving.
    PersonPoseInput officer;
    officer.leading = true;
    CHECK(clips(officer).front() == "arrestidle");
    officer.speed = 75;
    CHECK(clips(officer).front() == "arrest");
    // The held person walks and stands as itself, also with a weapon taken off it or not.
    PersonPoseInput held;
    held.led = true;
    held.equipment = model::kEquipPistol;
    CHECK(clips(held).front() == "idle");
    held.speed = 75;
    CHECK(clips(held).front() == "walk");

    PersonPoseInput civil;
    civil.hostage = true;
    CHECK(clips(civil).front() == "hostage_kneel");
    civil.scripted = "hostage_down"; // scripts move hostages
    CHECK(clips(civil).front() == "hostage_down");
    PersonPoseInput scared;
    scared.panic = true;
    CHECK(clips(scared).front() == "panic");
    scared.speed = 300;
    scared.running = true; // fleeing runs
    CHECK(clips(scared).front() == "run");
}

TEST_CASE("person pose: fist strikes are known for the fight clips") {
    CHECK(fist_strikes_ms("fistfight").size() == 3);
    CHECK(fist_strikes_ms("FistFightPol").size() == 3);
    CHECK(fist_strikes_ms("walk").empty());
}

TEST_CASE("person animator: a shot, a hit, going down") {
    const FakeClips lib;
    PersonAnimator a;
    PersonPoseInput in;
    in.equipment = model::kEquipPistol;
    in.aim = true;
    in.activity = PersonActivity::Shoot;
    PoseCounters c{5, 0, 2, 0}; // what happened before it was first drawn plays nothing
    PersonFrame f = a.update(in, c, 16, lib);
    CHECK(f.body.name == "pistoltarget");
    CHECK(f.fade_from.name.empty());
    CHECK(f.aim_upper);

    c.shots = 6; // a shot: pistolshoot once, from its start
    f = a.update(in, c, 16, lib);
    CHECK(f.body.name == "pistolshoot");
    CHECK(f.body.time_ms == doctest::Approx(0));
    CHECK(f.fade_from.name == "pistoltarget");
    CHECK(f.fade < 0.01f);
    f = a.update(in, c, 300, lib);
    CHECK(f.body.name == "pistolshoot");
    f = a.update(in, c, 300, lib); // 600 ms: played once, aiming again, faded in
    CHECK(f.body.name == "pistoltarget");
    CHECK(f.fade_from.name == "pistolshoot");
    f = a.update(in, c, 250, lib);
    CHECK(f.fade_from.name.empty());

    // Shooting while walking: the legs walk, the upper body shoots.
    in.speed = 75;
    c.shots = 7;
    f = a.update(in, c, 16, lib);
    CHECK(f.body.name == "walkgun");
    CHECK(f.upper.name == "pistolshoot");
    f = a.update(in, c, 600, lib);
    CHECK(f.upper.name == "pistoltarget");

    // A hit standing: becomeshot; going down: the fall, then lying.
    in.speed = 0;
    in.aim = false;
    in.activity = PersonActivity::None;
    c.hits = 3;
    f = a.update(in, c, 16, lib);
    CHECK(f.body.name == "becomeshot");
    in.injured = true;
    c.hits = 4;
    f = a.update(in, c, 16, lib);
    CHECK(f.body.name == "becomeunconsc"); // the variant of person 0 is even (odd: becomeunconsc2)
    f = a.update(in, c, 2400, lib);
    CHECK(f.body.name == "layingwounded01");
}

TEST_CASE("person animator: gait follows the movement decision and keeps clip time through acceleration") {
    FakeClips lib;
    PersonAnimator animator;
    PersonPoseInput in;
    in.speed = 150; // fast walking path
    CHECK(animator.update(in, {}, 0, lib).body.name == "walk");
    CHECK(animator.update(in, {}, 998, lib).body.time_ms == 998);
    CHECK(animator.update(in, {}, 1, lib).body.time_ms == 0);

    in.speed = 20;
    in.running = true;
    CHECK(animator.update(in, {}, 0, lib).body.name == "run");
    CHECK(animator.update(in, {}, 300, lib).body.time_ms == 300);
    in.speed = 200;
    CHECK(animator.update(in, {}, 498, lib).body.time_ms == 798);
    CHECK(animator.update(in, {}, 1, lib).body.time_ms == 0);

    animator.update(in, {}, 315, lib);
    in.running = false;
    CHECK(animator.update(in, {}, 0, lib).body.time_ms == 315);
    animator.update(in, {}, 600, lib);
    in.running = true;
    CHECK(animator.update(in, {}, 0, lib).body.time_ms == 116); // 915 ms wraps into the 799 ms run
    in.equipment = model::kEquipPistol;
    CHECK(animator.update(in, {}, 0, lib).body.time_ms == 116);
}

TEST_CASE("person animator: a signal replaces running and stale upper-body aim until cancelled") {
    const FakeClips lib;
    PersonAnimator animator;
    PersonPoseInput in;
    in.speed = 220;
    in.running = true;
    in.aim = true;
    in.equipment = model::kEquipPistol;
    PoseCounters counters;
    animator.update(in, counters, 0, lib);
    ++counters.shots;
    auto frame = animator.update(in, counters, 60, lib);
    CHECK(frame.body.name == "rungun");
    CHECK(frame.body.time_ms == doctest::Approx(60));
    CHECK(frame.upper.name == "pistolshoot");

    in.activity = PersonActivity::SendVehicle;
    frame = animator.update(in, counters, 16, lib);
    CHECK(frame.body.name == "sendvehicle");
    CHECK(frame.fade_from.name == "rungun");
    CHECK(frame.upper.name.empty());
    CHECK_FALSE(frame.aim_upper);
    frame = animator.update(in, counters, 125, lib);
    CHECK(frame.fade == doctest::Approx(0.5));
    frame = animator.update(in, counters, 0, lib); // paused
    CHECK(frame.body.time_ms == 125);
    CHECK(frame.fade == doctest::Approx(0.5));
    in.speed = 0;
    in.activity = PersonActivity::HaltPersons;
    CHECK(animator.update(in, counters, 16, lib).body.name == "stopperson");
    in.activity = PersonActivity::HaltVehicles;
    CHECK(animator.update(in, counters, 16, lib).body.name == "stopvehicle");
    in.activity = PersonActivity::None;
    in.aim = false;
    in.speed = 220;
    CHECK(animator.update(in, counters, 16, lib).body.name == "rungun");
    in.injured = true;
    in.activity = PersonActivity::SendVehicle;
    CHECK(animator.update(in, counters, 16, lib).body.name == "becomeunconsc");
}

TEST_CASE("person animator: action clips, playback speed, and restarting a held script pose") {
    const FakeClips lib;
    PersonAnimator animator;
    PersonPoseInput in;
    in.scripted = "kneeldown";
    animator.update(in, {}, 0, lib);
    CHECK(animator.update(in, {}, 3000, lib).body.time_ms == 2333);
    ++in.anim_serial;
    CHECK(animator.update(in, {}, 16, lib).body.time_ms == 0);
    in.activity = PersonActivity::UseEquipment;
    in.action_clip = "putobj03";
    in.equipment = model::kEquipJumppad;
    CHECK(animator.update(in, {}, 16, lib).body.name == "putobj03");
    in.action_clip = "usescissors";
    animator.update(in, {}, 16, lib);
    CHECK(animator.update(in, {}, 800, lib).body.time_ms == 400);
    ++in.anim_serial;
    CHECK(animator.update(in, {}, 16, lib).body.time_ms == 0);
    in.action_clip = {};
    in.equipment = model::kEquipFireAxe;
    CHECK(animator.update(in, {}, 16, lib).body.name == "useaxe");
    CHECK(animator.update(in, {}, 1500, lib).body.time_ms == 234);
    in.activity = PersonActivity::None;
    in.equipment = 0;
    CHECK(animator.update(in, {}, 16, lib).body.name == "idle"); // work ended the held pose
}

TEST_CASE("person animator: finishing a signal cannot restart a cancelled kneel") {
    const FakeClips lib;
    PersonAnimator animator;
    PersonPoseInput in;
    in.scripted = "kneeldown";
    CHECK(animator.update(in, {}, 16, lib).body.name == "kneeldown");
    in.scripted = {};
    in.activity = PersonActivity::HaltPersons;
    in.action_clip = "stopperson";
    ++in.anim_serial;
    CHECK(animator.update(in, {}, 16, lib).body.name == "stopperson");
    in.activity = PersonActivity::None;
    in.action_clip = {};
    in.scripted = "kneeldown"; // the snapshot exposes the recorded name again
    CHECK(animator.update(in, {}, 16, lib).body.name == "idle");
    ++in.anim_serial;
    CHECK(animator.update(in, {}, 16, lib).body.name == "kneeldown");
}

TEST_CASE("person animator: kneeling, throwing and fists in time with the blows") {
    const FakeClips lib;
    PersonAnimator a;
    PersonPoseInput in;
    in.equipment = model::kEquipRifle;
    PersonFrame f = a.update(in, {}, 16, lib);
    CHECK(f.body.name == "idlerifle");
    in.kneel = true;
    f = a.update(in, {}, 16, lib);
    CHECK(f.body.name == "kneelrifle"); // kneels down once
    f = a.update(in, {}, 1300, lib);
    CHECK(f.body.name == "kneelrifleidle");
    in.kneel = false;
    f = a.update(in, {}, 16, lib);
    CHECK(f.body.name == "standrifle");

    PersonAnimator t;
    PersonPoseInput thrower;
    thrower.activity = PersonActivity::Throw;
    PoseCounters c;
    f = t.update(thrower, c, 16, lib);
    CHECK(f.body.name == "throwgrenade01");
    f = t.update(thrower, c, kThrowWindupMs / 2, lib); // the wind-up lasts the sim's throw time
    CHECK(f.body.time_ms == doctest::Approx(1933.0 / 2).epsilon(0.05));
    c.throws = 1;
    thrower.activity = PersonActivity::None;
    f = t.update(thrower, c, 16, lib);
    CHECK(f.body.name == "throwgrenade02");

    PersonAnimator fist;
    PersonPoseInput fighter;
    fighter.activity = PersonActivity::FistFight;
    c = {};
    f = fist.update(fighter, c, 16, lib);
    CHECK(f.body.name == "fistfight");
    c.blows = 1; // the first blow: the clip goes to its first strike
    f = fist.update(fighter, c, 16, lib);
    CHECK(f.body.time_ms == doctest::Approx(666 - 60));
    f = fist.update(fighter, c, 800, lib);
    c.blows = 2; // the next: the next strike
    f = fist.update(fighter, c, 16, lib);
    CHECK(f.body.time_ms == doctest::Approx(1666 - 60));
    c.hits = 1; // hits taken while fighting do not flinch
    f = fist.update(fighter, c, 16, lib);
    CHECK(f.body.name == "fistfight");
}

TEST_CASE("person pose: a script setting the same clip again restarts it") {
    ScriptedClip s;
    CHECK(s.update("getblended", false, 5333, 16, 1) == "getblended");
    CHECK(s.update("getblended", false, 5333, 6000, 1) == "getblended"); // played once, held
    CHECK(s.played_ms() > 5333);
    CHECK(s.update("getblended", false, 5333, 16, 2) == "getblended"); // set again
    CHECK(s.played_ms() == 0);
}

TEST_CASE("person pose: hand attachment offset aligns Z-up props with hand_r") {
    auto apply = [](const Mat4& m, Vec3 v) -> Vec3 {
        return {
            m.m[0][0] * v.x + m.m[0][1] * v.y + m.m[0][2] * v.z,
            m.m[1][0] * v.x + m.m[1][1] * v.y + m.m[1][2] * v.z,
            m.m[2][0] * v.x + m.m[2][1] * v.y + m.m[2][2] * v.z,
        };
    };
    // Hanging arm / hose / flag: hand_r +X is down (0,0,-1), +Y is left (0,1,0), +Z is forward (1,0,0).
    Mat4 hanging;
    hanging.m[0][0] = 0;  hanging.m[0][1] = 0; hanging.m[0][2] = 1;
    hanging.m[1][0] = 0;  hanging.m[1][1] = 1; hanging.m[1][2] = 0;
    hanging.m[2][0] = -1; hanging.m[2][1] = 0; hanging.m[2][2] = 0;
    for (std::string_view clip : {"idleequipped", "WalkEquipped", "runequipped", "usehose", "waveflag"}) {
        const Mat4 m = hanging * hand_attachment_offset(clip);
        CHECK(apply(m, {1, 0, 0}) == Vec3{1, 0, 0}); // prop +X -> forward
        CHECK(apply(m, {0, 1, 0}) == Vec3{0, 1, 0}); // prop +Y -> left
        CHECK(apply(m, {0, 0, 1}) == Vec3{0, 0, 1}); // prop +Z -> up
    }
    // Forward arm with rolled wrist: hand_r +X is forward (1,0,0), +Y is up (0,0,1), +Z is right (0,-1,0).
    Mat4 rolled;
    rolled.m[0][0] = 1; rolled.m[0][1] = 0; rolled.m[0][2] = 0;
    rolled.m[1][0] = 0; rolled.m[1][1] = 0; rolled.m[1][2] = -1;
    rolled.m[2][0] = 0; rolled.m[2][1] = 1; rolled.m[2][2] = 0;
    for (std::string_view clip : {"useextinguis", "UseSaw", "usescissors"}) {
        const Mat4 m = rolled * hand_attachment_offset(clip);
        CHECK(apply(m, {1, 0, 0}) == Vec3{1, 0, 0});
        CHECK(apply(m, {0, 1, 0}) == Vec3{0, 1, 0});
        CHECK(apply(m, {0, 0, 1}) == Vec3{0, 0, 1});
    }
    // Carry by the front grip. When cutting the right hand moves to the rear grip.
    const Mat4 carried = hanging * hand_attachment_offset("idleequipped", model::kEquipChainsaw);
    CHECK(apply(carried, {-1, 0, -1}) == Vec3{1, 0, -1});
    const Mat4 cutting = rolled * hand_attachment_offset("UseSaw", model::kEquipChainsaw);
    CHECK(transform_point(cutting, {25, 0, 0}) == Vec3{0, 0, 0});
    CHECK(transform_point(cutting, {0, 0, 0}) == Vec3{0, 25, 0});
    CHECK(apply(cutting, {0, 0, -1}) == Vec3{1, 0, 0});
    // Guns, axe, megaphone and idleequipped2 keep raw hand_r (identity).
    for (std::string_view clip : {"pistoltarget", "targetrifle", "idlegun", "idlerifle", "useaxe", "idleequipped2", "talkmegaphone"}) {
        const Mat4 m = hand_attachment_offset(clip);
        CHECK(apply(m, {1, 0, 0}) == Vec3{1, 0, 0});
        CHECK(apply(m, {0, 1, 0}) == Vec3{0, 1, 0});
        CHECK(apply(m, {0, 0, 1}) == Vec3{0, 0, 1});
    }
    // Fire axe prefers the *equipped2 grip clips when standing or moving.
    PersonPoseInput axe;
    axe.equipment = model::kEquipFireAxe;
    CHECK(clips(axe).front() == "idleequipped2");
    axe.speed = 75;
    CHECK(clips(axe).front() == "walkequipped2");
    axe.speed = 300;
    axe.running = true;
    CHECK(clips(axe).front() == "runequipped2");
    PersonPoseInput tool;
    tool.speed = 75;
    tool.equipment = model::kEquipShears;
    CHECK(clips(tool).front() == "walkequipped3");
    tool.equipment = model::kEquipChainsaw;
    tool.running = true;
    CHECK(clips(tool).front() == "runequipped3");
    CHECK(clips(tool)[1] == "runequipped5");
    tool.equipment = model::kEquipFireExtinguisher;
    CHECK(clips(tool).front() == "runequipped2");

    // Stretcher team lifting, carrying, and unloading.
    PersonPoseInput stretcher;
    stretcher.activity = PersonActivity::Lift;
    CHECK(clips(stretcher).front() == "paramedicget");
    stretcher.activity = PersonActivity::Unload;
    stretcher.carrying = true;
    CHECK(clips(stretcher).front() == "paramedicput");
    stretcher.activity = PersonActivity::None;
    stretcher.speed = 250;
    stretcher.running = true;
    CHECK(clips(stretcher)[1] == "paramedicrun2");
}

TEST_CASE("person poses: divers swim, carry and surface, casualties use the water clips") {
    PersonPoseInput p;
    p.swimming = p.diver = true;
    CHECK(clips(p).front() == "swimidle");
    p.speed = 90;
    CHECK(clips(p).front() == "diverswim");
    p.carrying = true;
    CHECK(clips(p).front() == "swimperson");
    p.carrying = false;
    p.action_clip = "diverup";
    CHECK(clips(p).front() == "diverup");
    p.action_clip = {};
    p.injured = p.drowning = true;
    CHECK(clips(p).front() == "drown3");
    p.scripted = "drown2";
    CHECK(clips(p).front() == "drown2");
    p.swimming = false;
    CHECK(clips(p).front() == "layingwounded01");
}
