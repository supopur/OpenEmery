#include "oe/model/unit.hpp"
#include "oe/render/person_pose.hpp"

#include <doctest/doctest.h>

#include <array>
#include <string_view>
#include <vector>

using namespace oe;
using namespace oe::render;

namespace {

std::vector<std::string_view> clips(const PersonPoseInput& in) {
    std::array<std::string_view, 4> out;
    const auto s = person_clips(in, out);
    return {s.begin(), s.end()};
}

} // namespace

TEST_CASE("person pose: the clip follows what the person does") {
    PersonPoseInput in;
    CHECK(clips(in).front() == "idle");
    in.speed = 110;
    CHECK(clips(in).front() == "walk");
    in.speed = 300;
    CHECK(clips(in).front() == "run");
    in.equipment = model::kEquipFireHose;
    CHECK(clips(in).front() == "runequipped");
    CHECK(clips(in).back() == "walk"); // a model without the equipped clips still walks
    in.speed = 0;
    CHECK(clips(in).front() == "idleequipped");
    in.activity = PersonActivity::Extinguish;
    CHECK(clips(in).front() == "usehose");
    in.equipment = model::kEquipFireExtinguisher;
    CHECK(clips(in).front() == "useextinguis");
    in.activity = PersonActivity::None;
    in.equipment = 0;
    in.scripted = "curse";
    CHECK(clips(in).front() == "curse");
    in.speed = 110; // moving wins over a scripted clip
    CHECK(clips(in).front() == "walk");

    PersonPoseInput hurt;
    hurt.injured = true;
    CHECK(clips(hurt).front() == "layingwounded01");
    hurt.carried = true;
    CHECK(clips(hurt).front() == "idleinjured02");
    hurt.dead = true;
    CHECK(clips(hurt).front() == "unconscious01");
    PersonPoseInput carrier;
    carrier.carrying = true;
    carrier.speed = 100;
    CHECK(clips(carrier).front() == "walkinjured");
}

TEST_CASE("person pose: equipment in the hand and clip rates") {
    CHECK(equipment_prototype(0, false).empty());
    CHECK(equipment_prototype(model::kEquipFireHose, false).ends_with("firehose01.e4p"));
    CHECK(equipment_prototype(model::kEquipFireHose, true).ends_with("firehose02.e4p"));
    CHECK(equipment_prototype(model::kEquipFireAxe, false).ends_with("fireaxe.e4p"));
    CHECK(person_clip_rate("walk", 110) == doctest::Approx(1));
    CHECK(person_clip_rate("walk", 0) == doctest::Approx(0.4f));
    CHECK(person_clip_rate("idle", 500) == 1);
}

TEST_CASE("person pose: a scripted one-shot clip plays once, a looping one until replaced") {
    ScriptedClip s;
    // KH's standpipe: putobj03_b (one-shot, 1 s) then nothing switches it back.
    CHECK(s.update("putobj03_b", false, 1000, 16) == "putobj03_b"); // just switched: from the start
    CHECK(s.update("putobj03_b", false, 1000, 500) == "putobj03_b");
    CHECK(s.update("putobj03_b", false, 1000, 499) == "putobj03_b");
    CHECK(s.update("putobj03_b", false, 1000, 1).empty()); // played once: idle again
    CHECK(s.update("putobj03_b", false, 1000, 5000).empty()); // and stays so
    // A new switch plays again.
    CHECK(s.update("putobj03", false, 1000, 16) == "putobj03");
    // Looping, or of unknown length: until something replaces it.
    CHECK(s.update("idleequipped2", true, 1000, 16) == "idleequipped2");
    CHECK(s.update("idleequipped2", true, 1000, 60000) == "idleequipped2");
    CHECK(s.update("kneeldown", false, 0, 16) == "kneeldown");
    CHECK(s.update("kneeldown", false, 0, 60000) == "kneeldown");
    CHECK(s.update("", true, 0, 16).empty());
}
