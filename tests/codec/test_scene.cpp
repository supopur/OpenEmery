// Joint scene files (OpenEmery/scenes.toml): a whole file, layering, bad input, limits.

#include "oe/codec/native/scene.hpp"
#include "oe/model/unit.hpp"

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <vector>

namespace {

using namespace oe;
using codec::native::read_scenes;
using codec::native::SceneFile;
using codec::native::SceneLayer;

SceneFile read(const std::string& text) {
    const std::vector<SceneLayer> layers{{"mod", text}};
    return read_scenes(layers);
}

// A scene with one role and one phase; `extra` lines go inside its table.
std::string scene(const std::string& name, const std::string& seconds = "2", const std::string& extra = {}) {
    return "[scene." + name + "]\nroles = [{ name = \"a\", at = [0, 0] }]\nphase = [{ seconds = " + seconds +
           " }]\n" + extra;
}

// Two scenes as a mod writes them, with comments, several lines and per-role clips.
constexpr const char* kTwoScenes = R"(# A door, then a roof.
[scene.door]
target = "vehicle"
roles = [
  { name = "cut", equipment = "shears", from = "door", at = [20, 40] },
  { name = "help", from = "door", at = [-80, 40] },
]
parts = [{ name = "door", part = "door" }]
phase = [
  { name = "cut", seconds = 10, clips = { cut = "usescissors", help = "useextinguis" } },
  { name = "fall", seconds = 0.8, clips = { all = "idle" }, move = { part = "door", fall = true } },
  { name = "out", seconds = 1.5, clips = { help = "getinjuredup", all = "idle" }, event = "person_out" },
]

[scene.roof]
target = "vehicle"
roles = [{ name = "cut", equipment = "shears", at = [50, 60] }, { name = "lift", at = [-70, 110] }]
parts = [{ name = "roof", part = "roof", height = 0.7 }]
phase = [
  { name = "round", seconds = 0.8, stand = { cut = [0, 112] } },
  { name = "carry", seconds = 2.5, clips = { all = "walkinjured" }, move = { part = "roof", to = [-160, 0, 16] } },
  { name = "lay", seconds = 1, clips = { all = "putheavyobj" }, move = { part = "roof", lay = true } },
]
)";

} // namespace

TEST_CASE("scene file: a whole file reads without warnings") {
    const SceneFile file = read(kTwoScenes);
    for (const std::string& warning : file.warnings) {
        MESSAGE(warning);
    }
    CHECK(file.warnings.empty());
    REQUIRE(file.scenes.size() == 2);

    const model::SceneDef& door = file.scenes[0];
    CHECK(door.name == "door");
    REQUIRE(door.roles.size() == 2);
    CHECK(door.roles[0].equipment == model::kEquipShears);
    CHECK(door.roles[0].from_door);
    CHECK(door.roles[1].equipment == 0);
    CHECK(door.roles[1].at == Vec3{-80, 40, 0});
    REQUIRE(door.parts.size() == 1);
    CHECK(door.parts[0].kind == model::ScenePart::Kind::Door);
    REQUIRE(door.phases.size() == 3);
    CHECK(door.phases[0].seconds == 10);
    CHECK(door.phases[0].part == -1);
    CHECK(door.phases[0].clips == std::vector<std::string>{"usescissors", "useextinguis"});
    CHECK(door.phases[0].event.empty());
    CHECK(door.phases[1].part == 0);
    CHECK(door.phases[1].fall);
    CHECK_FALSE(door.phases[1].has_to);
    CHECK(door.phases[2].event == "person_out");
    CHECK(door.phases[2].clips == std::vector<std::string>{"idle", "getinjuredup"});

    const model::SceneDef& roof = file.scenes[1];
    CHECK(roof.name == "roof");
    REQUIRE(roof.roles.size() == 2);
    CHECK_FALSE(roof.roles[1].from_door);
    REQUIRE(roof.phases.size() == 3);
    REQUIRE_FALSE(roof.phases[0].stand.empty());
    CHECK(roof.phases[0].stand[0] == std::optional<Vec3>{Vec3{0, 112, 0}});
    CHECK(roof.phases[1].has_to);
    CHECK(roof.phases[2].lay);
}

TEST_CASE("scene file: a later layer replaces a scene, a broken one does not") {
    const std::string low = scene("x") + scene("y");
    const std::string high = scene("x", "5");
    const std::string broken = "[scene.y]\nroles = []\n";
    const std::string not_toml = "[[[";
    const std::vector<SceneLayer> layers{{"low", low}, {"high", high}, {"broken", broken}, {"bad", not_toml}};
    const SceneFile file = read_scenes(layers);
    REQUIRE(file.scenes.size() == 2);
    CHECK(file.scenes[0].name == "x");
    CHECK(file.scenes[0].phases[0].seconds == 5);
    CHECK(file.scenes[1].name == "y");
    CHECK(file.scenes[1].phases[0].seconds == 2);
    CHECK_FALSE(file.warnings.empty());
    CHECK(read_scenes({}).scenes.empty());
}

TEST_CASE("scene file: numbers are clamped and must be finite") {
    CHECK(read(scene("x", "0")).scenes.at(0).phases[0].seconds == model::kMinSceneSeconds);
    CHECK(read(scene("x", "1e9")).scenes.at(0).phases[0].seconds == model::kMaxSceneSeconds);
    for (const char* bad : {"nan", "inf", "-inf", "\"long\""}) {
        const SceneFile file = read(scene("x", bad));
        CHECK(file.scenes.at(0).phases[0].seconds == 1);
        CHECK_FALSE(file.warnings.empty());
    }
    const SceneFile far = read("[scene.x]\nroles = [{ name = \"a\", at = [9999, -9999, nan] }]\n"
                               "phase = [{ seconds = 1 }]\n");
    CHECK(far.scenes.at(0).roles[0].at == Vec3{model::kMaxSceneOffset, -model::kMaxSceneOffset, 0});
}

TEST_CASE("scene file: fall, stand and event") {
    const std::string head = "[scene.x]\n"
                             "roles = [{ name = \"cut\", at = [0, 0] }, { name = \"help\", at = [1, 1] }]\n"
                             "parts = [{ name = \"d\", part = \"door\" }]\n";
    const SceneFile file = read(head + "phase = [{ seconds = 1, move = { part = \"d\", fall = true }, "
                                       "stand = { help = [5, 6] }, event = \"off\" }]\n");
    CHECK(file.warnings.empty());
    REQUIRE(file.scenes.size() == 1);
    const model::ScenePhase& phase = file.scenes[0].phases[0];
    CHECK(phase.fall);
    CHECK(phase.event == "off");
    REQUIRE(phase.stand.size() == 2);
    CHECK_FALSE(phase.stand[0]);
    CHECK(phase.stand[1] == Vec3{5, 6, 0});

    const SceneFile ignored = read(head + "phase = [{ seconds = 1, move = { part = \"d\", fall = true, "
                                          "to = [1, 1], lay = true } }]\n");
    CHECK_FALSE(ignored.warnings.empty());
    CHECK_FALSE(ignored.scenes.at(0).phases[0].has_to);
    CHECK_FALSE(ignored.scenes.at(0).phases[0].lay);

    for (const char* phases : {"phase = [{ seconds = 1, move = { part = \"d\", to = [1, 1] }, "
                               "stand = { help = [5, 6] } }]\n",
                               "phase = [{ seconds = 1, stand = { nobody = [5, 6] } }]\n",
                               "phase = [{ seconds = 1, stand = { all = [5, 6] } }]\n"}) {
        const SceneFile bad = read(head + phases);
        CHECK(bad.warnings.size() == 1);
        CHECK(bad.scenes.at(0).phases[0].stand.empty());
    }
    // An old "when" and an event that is no name are left out with a warning.
    const SceneFile old = read(scene("x", "1", "when = \"doors_free\"\n"));
    CHECK(old.scenes.size() == 1);
    CHECK(old.warnings.size() == 1);
    const SceneFile nameless = read("[scene.x]\nroles = [{ name = \"a\", at = [0, 0] }]\n"
                                    "phase = [{ seconds = 1, event = 3 }]\n");
    CHECK(nameless.scenes.at(0).phases[0].event.empty());
    CHECK(nameless.warnings.size() == 1);
}

TEST_CASE("scene file: lists over their limit are cut") {
    std::string roles, parts, phases;
    for (int i = 0; i < 20; ++i) {
        const std::string n = std::to_string(i);
        roles += "{ name = \"r" + n + "\", at = [0, 0] },\n";
        parts += "{ name = \"p" + n + "\", part = \"child:Roof\" },\n";
        phases += "{ seconds = 1 },\n";
    }
    const SceneFile file =
        read("[scene.x]\nroles = [\n" + roles + "]\nparts = [\n" + parts + "]\nphase = [\n" + phases + "]\n");
    REQUIRE(file.scenes.size() == 1);
    CHECK(file.scenes[0].roles.size() == model::kMaxSceneRoles);
    CHECK(file.scenes[0].parts.size() == model::kMaxSceneParts);
    CHECK(file.scenes[0].parts[0].child == "roof");
    CHECK(file.scenes[0].phases.size() == model::kMaxScenePhases);
    CHECK(file.warnings.size() == 3);
}

TEST_CASE("scene file: a bad role, part or move leaves the scene out") {
    const char* phase = "phase = [{ seconds = 1 }]\n";
    const char* role = "roles = [{ name = \"a\", at = [0, 0] }]\n";
    for (const std::string& roles :
         {std::string("roles = [{ name = \"all\", at = [0, 0] }]\n"),
          std::string("roles = [{ name = \"a\" }]\n"),
          std::string("roles = [{ name = \"a\", at = [0, 0], equipment = \"spoon\" }]\n"),
          std::string("roles = [{ name = \"a\", at = [0, 0] }, { name = \"a\", at = [1, 1] }]\n")}) {
        CHECK(read("[scene.x]\n" + roles + phase).scenes.empty());
    }
    CHECK(read(std::string("[scene.x]\n") + role + "parts = [{ name = \"p\", part = \"wing\" }]\n" + phase)
              .scenes.empty());
    CHECK(read(std::string("[scene.x]\n") + role + "phase = [{ seconds = 1, move = { part = \"none\" } }]\n")
              .scenes.empty());
    CHECK(read("scene = 3\n").scenes.empty());
    CHECK(read(std::string(300 * 1024, '#')).scenes.empty());
}

TEST_CASE("scene file: scenes on people, objects and houses, without parts or doors") {
    const SceneFile file = read(scene("a", "2", "on = \"person\"\n") + scene("b", "2", "on = \"object\"\n") +
                                scene("c", "2", "on = \"house\"\n") + scene("d"));
    CHECK(file.warnings.empty());
    REQUIRE(file.scenes.size() == 4);
    CHECK(file.scenes[0].on == model::SceneOn::Person);
    CHECK(file.scenes[1].on == model::SceneOn::Object);
    CHECK(file.scenes[2].on == model::SceneOn::House);
    CHECK(file.scenes[3].on == model::SceneOn::Vehicle);

    CHECK(read(scene("e", "2", "on = \"boat\"\n")).scenes.empty());
    CHECK(read(scene("f", "2", "on = \"person\"\ntarget = \"vehicle\"\n")).scenes.empty());
    CHECK(read(scene("g", "2", "on = \"house\"\nparts = [{ name = \"r\", part = \"roof\" }]\n")).scenes.empty());
    CHECK(read("[scene.h]\non = \"person\"\nroles = [{ name = \"a\", from = \"door\", at = [0, 0] }]\n"
               "phase = [{ seconds = 1 }]\n")
              .scenes.empty());
}
