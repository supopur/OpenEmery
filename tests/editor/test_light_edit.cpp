// The prototype document of the light editor: its commands, undo, the file round trip, lamps and
// properties as editable parts, variants, and where it is saved.

#include "oe/codec/native/lights.hpp"
#include "oe/codec/native/prototype.hpp"
#include "oe/editor/light_edit.hpp"
#include "oe/editor/project.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <random>

using namespace oe;
using editor::PrototypeDocument;
using editor::LightEdit;

namespace {

model::Light legacy_light(std::uint32_t id, model::LightGroup group, float y, float rate = 2) {
    model::Light l;
    l.id = id;
    l.group = group;
    l.position = {100, y, 150};
    l.flash.rate_hz = rate;
    l.flash.phase = y > 0 ? 0.0f : 0.5f;
    l.corona = model::Corona{"blue.tga", 30};
    return l;
}

std::string text_of(const PrototypeDocument& d) {
    const Bytes b = d.write();
    return {b.begin(), b.end()};
}

struct Fixture {
    PrototypeDocument d;
    editor::CommandStack history{d, {}};
    LightEdit edit{d, history};

    model::SetupLight at(const std::string& id, float y) {
        model::SetupLight l;
        l.id = id;
        l.position = Vec3{100, y, 150};
        return l;
    }
    // Two lamps in a wig-wag of two steps, switched by stage1; a beacon by stage3.
    void build() {
        REQUIRE(edit.add_light(at("left", 40)));
        REQUIRE(edit.add_light(at("right", -40)));
        REQUIRE(edit.add_pattern(2, 300));
        REQUIRE(edit.add_row(0, {{"left"}, model::WigWag::None, 1}));
        REQUIRE(edit.add_row(0, {{"right"}, model::WigWag::None, 2}));
        REQUIRE(edit.add_group("stage1"));
        model::LightGroupDef g = d.setup().groups[0];
        g.patterns = {"pattern"};
        REQUIRE(edit.set_group(0, g));
        model::Beacon b;
        b.id = "roof";
        b.position = {0, 0, 200};
        b.groups = {"stage3"};
        REQUIRE(edit.add_beacon(b));
    }
};

// What the reader keeps of the document's text is the document.
void check_round_trip(const PrototypeDocument& d) {
    const auto read = codec::native::read_prototype(text_of(d));
    REQUIRE(read);
    CHECK(codec::native::write_prototype(*read) == text_of(d));
}

} // namespace

TEST_CASE("editor lights: add, group, pattern and beacon, then undo and redo all of it") {
    Fixture f;
    const std::string empty = text_of(f.d);
    f.build();
    CHECK(f.d.setup().lights.size() == 2);
    CHECK(f.d.setup().groups.size() == 2); // the beacon's stage3 came with it
    CHECK(f.d.setup().groups[1].priority == 3);
    check_round_trip(f.d);
    const std::string built = text_of(f.d);
    while (f.history.can_undo()) {
        REQUIRE(f.history.undo());
    }
    CHECK(text_of(f.d) == empty);
    while (f.history.can_redo()) {
        REQUIRE(f.history.redo());
    }
    CHECK(text_of(f.d) == built);
    // The same from the written commands, as recovery reads them.
    PrototypeDocument other;
    editor::CommandStack history(other, {});
    Fixture g;
    std::vector<Bytes> written;
    g.history.set_listener([&](editor::Change change, std::uint64_t, const Bytes& command) {
        if (change == editor::Change::Apply) {
            written.push_back(command);
        }
    });
    g.build();
    for (const Bytes& bytes : written) {
        auto command = editor::CommandStack::read_command(bytes, other.commands());
        REQUIRE(command);
        history.push(std::move(command));
        history.seal();
    }
    CHECK(text_of(other) == built);
}

TEST_CASE("editor lights: a rename is carried to everything that names it, a removal takes it out") {
    Fixture f;
    f.build();
    REQUIRE(f.edit.set_mesh_light("bar/left #2", "left", 2));
    REQUIRE(f.edit.set_mesh_light("bar/left #2", "roof", 0));
    REQUIRE(f.d.setup().surfaces.size() == 1);
    CHECK(f.d.setup().surfaces[0].intensity == 0);
    REQUIRE(f.edit.set_mesh_light("bar/left #2", "", 0));
    CHECK(f.d.setup().surfaces.empty());
    REQUIRE(f.history.undo());
    REQUIRE(f.history.undo());
    REQUIRE(f.d.setup().surfaces.size() == 1);
    CHECK(f.d.setup().surfaces[0].intensity == 2);
    CHECK_FALSE(f.edit.set_mesh_light("lens", "missing", 1));
    CHECK_FALSE(f.edit.set_mesh_light("lens", "left", 21));
    model::SetupLight left = f.d.setup().lights[0];
    left.id = "front";
    REQUIRE(f.edit.set_light(0, left));
    CHECK(f.d.setup().surfaces[0].light == "front");
    CHECK(f.d.setup().patterns[0].rows[0].lights == std::vector<std::string>{"front"});
    model::LightGroupDef g = f.d.setup().groups[1];
    g.name = "alarm";
    REQUIRE(f.edit.set_group(1, g));
    CHECK(f.d.setup().beacons[0].groups == std::vector<std::string>{"alarm"});
    check_round_trip(f.d);
    // An id that is taken, by a light or a beacon, is refused.
    left.id = "right";
    CHECK_FALSE(f.edit.set_light(0, left));
    left.id = "roof";
    CHECK_FALSE(f.edit.set_light(0, left));

    REQUIRE(f.edit.remove_light(0));
    CHECK(f.d.setup().surfaces.empty());
    CHECK(f.d.setup().patterns[0].rows.size() == 1); // its row went with it
    REQUIRE(f.edit.remove_pattern(0));
    CHECK(f.d.setup().groups[0].patterns.empty());
    REQUIRE(f.edit.remove_group(1));
    CHECK(f.d.setup().beacons[0].groups.empty());
    check_round_trip(f.d);
}

TEST_CASE("editor lights: cells, step counts, and a drag that is one step") {
    Fixture f;
    f.build();
    REQUIRE(f.edit.set_cell(0, 0, 1, true));
    CHECK(f.d.setup().patterns[0].rows[0].on == 3);
    CHECK_FALSE(f.edit.set_cell(0, 0, 1, true)); // already on
    CHECK_FALSE(f.edit.set_cell(0, 0, 2, true)); // past the end
    REQUIRE(f.edit.set_steps(0, 64));
    REQUIRE(f.edit.set_cell(0, 0, 63, true));
    REQUIRE(f.edit.set_steps(0, 1));
    CHECK(f.d.setup().patterns[0].rows[0].on == 1);
    check_round_trip(f.d);

    const std::size_t steps = f.history.position();
    const auto gesture = f.edit.new_gesture();
    for (int i = 0; i < 50; ++i) {
        model::SetupLight l = f.d.setup().lights[0];
        l.position->x += 1;
        REQUIRE(f.edit.set_light(0, l, gesture));
    }
    CHECK(f.history.position() == steps + 1);
    REQUIRE(f.history.undo());
    CHECK(f.d.setup().lights[0].position->x == 100);
}

TEST_CASE("editor lights: take over legacy lamps, convert, and mirror") {
    const std::vector<model::Light> legacy = {
        legacy_light(1, model::LightGroup::Blue, 40), legacy_light(2, model::LightGroup::Blue, -40),
        legacy_light(3, model::LightGroup::Head, 30, 0), legacy_light(3, model::LightGroup::Head, -30, 0)};
    Fixture f;
    CHECK(f.edit.take_over(legacy) == 3); // one entry for the two lamps of id 3
    CHECK(f.edit.take_over(legacy) == 0);
    CHECK(f.d.setup().lights[2].id == "head_3");
    CHECK(editor::light_problems(f.d.setup(), legacy).size() == 3); // none is in a group

    REQUIRE(f.edit.convert(legacy));
    CHECK(f.d.setup().lights.size() == 2);
    REQUIRE(f.d.setup().groups.size() == 1);
    CHECK(f.d.setup().groups[0].name == "stage3");
    CHECK(f.d.setup().blue_switch == std::vector<std::string>{"stage3"});
    CHECK(editor::light_problems(f.d.setup(), legacy).empty());
    check_round_trip(f.d);
    const std::string converted = text_of(f.d);
    REQUIRE(f.history.undo());
    CHECK(f.d.setup().lights.size() == 3);
    REQUIRE(f.history.redo());
    CHECK(text_of(f.d) == converted);

    const auto copy = f.edit.mirror_light(0, {100, 40, 150});
    REQUIRE(copy);
    CHECK(f.d.setup().lights[*copy].position->y == -40);
    CHECK(f.d.setup().lights[*copy].legacy.empty());
    check_round_trip(f.d);

    model::Beacon b;
    b.id = "beacon_left";
    b.position = {0, 50, 200};
    b.angle = 30.0f;
    b.groups = {"stage3"};
    REQUIRE(f.edit.add_beacon(b));
    const auto other = f.edit.mirror_beacon(0);
    REQUIRE(other);
    CHECK(f.d.setup().beacons[*other].id == "beacon_right");
    CHECK(f.d.setup().beacons[*other].position.y == -50);
    CHECK(*f.d.setup().beacons[*other].angle == -30);
    CHECK(f.d.setup().beacons[*other].rpm == -b.rpm);
}

TEST_CASE("editor lights: random edits, undone and redone, give back the same text") {
    std::mt19937 random(7);
    const auto below = [&](std::size_t n) {
        return static_cast<std::size_t>(random() % std::max<std::size_t>(n, 1));
    };
    Fixture f;
    f.build();
    for (int i = 0; i < 400; ++i) {
        const model::LightSetup& s = f.d.setup();
        switch (below(12)) {
        case 0:
            (void)f.edit.add_light(f.at("lamp", static_cast<float>(below(100))));
            break;
        case 1:
            (void)f.edit.remove_light(below(s.lights.size()));
            break;
        case 2:
            (void)f.edit.add_pattern(static_cast<std::uint32_t>(1 + below(16)));
            break;
        case 3:
            if (!s.lights.empty()) {
                (void)f.edit.add_row(below(s.patterns.size()),
                                     {{s.lights[below(s.lights.size())].id}, model::WigWag::None, random()});
            }
            break;
        case 4:
            (void)f.edit.remove_pattern(below(s.patterns.size()));
            break;
        case 5:
            (void)f.edit.set_cell(below(s.patterns.size()), below(4), static_cast<std::uint32_t>(below(16)),
                                  below(2) == 0);
            break;
        case 6:
            (void)f.edit.add_group("g");
            break;
        case 7:
            if (!s.groups.empty() && !s.lights.empty()) {
                const std::size_t at = below(s.groups.size());
                model::LightGroupDef g = s.groups[at];
                g.lights.push_back(s.lights[below(s.lights.size())].id);
                (void)f.edit.set_group(at, g);
            }
            break;
        case 8:
            (void)f.edit.remove_group(below(s.groups.size()));
            break;
        case 9:
            (void)f.edit.mirror_light(below(s.lights.size()), {0, 10, 0});
            break;
        case 10:
            if (!s.lights.empty()) {
                const std::size_t at = below(s.lights.size());
                model::SetupLight l = s.lights[at];
                l.id = "n" + std::to_string(below(20));
                (void)f.edit.set_light(at, l);
            }
            break;
        default:
            (void)f.history.undo();
            break;
        }
    }
    check_round_trip(f.d);
    const std::string end = text_of(f.d);
    const std::size_t at = f.history.position();
    f.history.jump(0);
    f.history.jump(at);
    CHECK(text_of(f.d) == end);
}

TEST_CASE("editor lights: a wig-wag takes over the lamps of both sides in one step") {
    const std::vector<model::Light> legacy = {
        legacy_light(1, model::LightGroup::Head, 30, 0), legacy_light(2, model::LightGroup::Head, -30, 0),
        legacy_light(5, model::LightGroup::Brake, 30, 0), legacy_light(5, model::LightGroup::Brake, -30, 0)};
    Fixture f;
    REQUIRE(f.edit.add_pattern(8, 600));
    const std::size_t before = f.history.position();
    REQUIRE(f.edit.add_wigwag(0, legacy, false));
    CHECK(f.history.position() == before + 1);
    const model::StepPattern& p = f.d.setup().patterns[0];
    REQUIRE(p.rows.size() == 2);
    CHECK(p.rows[0].wigwag == model::WigWag::HeadLeft);
    CHECK(p.rows[0].lights == std::vector<std::string>{"head_1"});
    CHECK(p.rows[0].on == 0x0f);
    CHECK(p.rows[1].on == 0xf0);
    check_round_trip(f.d);
    CHECK_FALSE(f.edit.add_wigwag(0, legacy, true)); // one switch for both brake lamps
    REQUIRE(f.history.undo());
    CHECK(f.d.setup().lights.empty());
    CHECK(f.d.setup().patterns[0].rows.empty());
}

TEST_CASE("editor lights: a damaged command is refused and one that does not fit is left out") {
    Fixture f;
    Bytes written;
    f.history.set_listener([&](editor::Change, std::uint64_t, const Bytes& command) { written = command; });
    REQUIRE(f.edit.add_light(f.at("a", 1)));
    for (std::size_t n = 0; n < written.size(); ++n) {
        PrototypeDocument d;
        auto cut = editor::CommandStack::read_command(ByteView(written.data(), n), d.commands());
        CHECK_FALSE(cut);
    }
    std::mt19937 random(3);
    for (int i = 0; i < 2000; ++i) {
        Bytes damaged = written;
        damaged[random() % damaged.size()] = static_cast<std::uint8_t>(random());
        PrototypeDocument d;
        if (auto command = editor::CommandStack::read_command(damaged, d.commands())) {
            command->apply(d);
            command->revert(d);
        }
    }
}

TEST_CASE("editor lights: a sidecar goes beside the prototype, whatever the case of its path") {
    const auto root = std::filesystem::temp_directory_path() / "oe-editor-test-sidecar";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "Prototypes" / "Cars");
    std::ofstream(root / "Prototypes" / "Cars" / "Elw.e4p") << "x";
    CHECK(editor::file_in_folder(root, "mod:prototypes/cars/elw.oelights.toml") ==
          root / "Prototypes" / "Cars" / "elw.oelights.toml");
    CHECK(editor::file_in_folder(root, "mod:PROTOTYPES\\cars\\ELW.e4p") ==
          root / "Prototypes" / "Cars" / "Elw.e4p");
    CHECK(editor::file_in_folder(root, "Prototypes/New/a.toml") == root / "Prototypes" / "New" / "a.toml");
    CHECK(editor::file_in_folder(root, "../../x").parent_path() == root);
    CHECK(editor::file_in_folder(root, "mod:").empty());
    std::filesystem::remove_all(root);
}

TEST_CASE("editor lights: a moved corona is one step per drag and is taken back") {
    Fixture f;
    const std::vector<model::Light> lamps{legacy_light(3, model::LightGroup::Blue, 40),
                                          legacy_light(3, model::LightGroup::Blue, -40)};
    CHECK(editor::lamp_instance(lamps, 1) == 1);
    CHECK(editor::lamp_count(lamps, 3) == 2);
    const std::string empty = text_of(f.d);
    const auto drag = f.edit.new_gesture();
    REQUIRE(f.edit.set_move(3, 1, {1, 2, 3}, drag)); // adds the move
    REQUIRE(f.edit.set_move(3, 1, {4, 5, 6}, drag)); // the same drag moves it on
    f.history.seal();
    REQUIRE(f.d.setup().moves.size() == 1);
    CHECK(editor::lamp_place(f.d.setup(), lamps, 1).x == 4);
    CHECK(editor::lamp_place(f.d.setup(), lamps, 0).x == 100);
    check_round_trip(f.d);
    const std::string moved = text_of(f.d);
    REQUIRE(f.history.undo());
    CHECK(text_of(f.d) == empty);
    CHECK_FALSE(f.history.can_undo());
    REQUIRE(f.history.redo());
    CHECK(text_of(f.d) == moved);
    REQUIRE(f.edit.remove_moves(3));
    CHECK(f.d.setup().moves.empty());
    REQUIRE(f.history.undo());
    CHECK(text_of(f.d) == moved);
}

TEST_CASE("editor lights: a taken over lamp's polygons and quad are copied, edited, saved and mirrored") {
    Fixture f;
    model::Light lamp = legacy_light(5, model::LightGroup::Blue, 40);
    model::LitPolygon polygon;
    polygon.points = {{100, 40, 150}, {100, 50, 150}, {100, 50, 160}};
    polygon.color = {10, 20, 30, 40};
    polygon.blend = model::PolygonBlend::Glow;
    lamp.polygons = {polygon};
    lamp.glow = model::GroundGlow{{Vec3{0, 10, 0}, {0, 20, 0}, {5, 20, 0}, {5, 10, 0}}, "circle.tga", {}};
    const std::vector<model::Light> lamps{lamp};
    REQUIRE(f.edit.take_over(lamps) == 1);

    model::LitPolygon more;
    more.points = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}};
    REQUIRE(f.edit.add_polygon(0, more, lamps)); // the lamp's own stay beside it
    REQUIRE(f.d.setup().lights[0].polygons.size() == 2);
    CHECK(f.d.setup().lights[0].polygons[0].blend == model::PolygonBlend::Glow);
    REQUIRE(f.edit.own_surfaces(0, lamps));
    REQUIRE(f.d.setup().lights[0].glow);
    CHECK(f.d.setup().lights[0].polygons.size() == 2);
    check_round_trip(f.d);
    const std::string edited = text_of(f.d);
    REQUIRE(f.history.undo());
    REQUIRE(f.history.redo());
    CHECK(text_of(f.d) == edited);

    REQUIRE(f.edit.mirror_light(0, {100, 40, 150}));
    const model::SetupLight& copy = f.d.setup().lights[1];
    CHECK(copy.polygons[0].points[1].y == -50);
    REQUIRE(copy.glow);
    CHECK(copy.glow->corners[0].y == -20); // left and right changed places
    CHECK(copy.glow->corners[1].y == -10);
    check_round_trip(f.d);
}

TEST_CASE("editor lights: the blue switch follows the highest stage until it is chosen") {
    Fixture f;
    REQUIRE(f.edit.add_group("stage1"));
    CHECK(f.d.setup().blue_switch == std::vector<std::string>{"stage1"});
    REQUIRE(f.edit.add_group("stage3"));
    CHECK(f.d.setup().blue_switch == std::vector<std::string>{"stage3"});
    REQUIRE(f.edit.set_settings({false, {}, {}})); // chosen: nothing
    check_round_trip(f.d);
    REQUIRE(f.edit.add_group("stage2"));
    CHECK(f.d.setup().blue_switch.empty());
    REQUIRE(f.edit.set_settings({false, {"stage3"}, {}}));
    REQUIRE(f.edit.remove_group(1)); // stage3 goes: the switch moves down
    CHECK(f.d.setup().blue_switch == std::vector<std::string>{"stage2"});
}

TEST_CASE("editor lights: several lights change, join groups and rows, and go in one step each") {
    Fixture f;
    f.build();
    const std::vector<std::string> ids{"left", "right", "roof"};
    const std::string built = text_of(f.d);

    const auto colour = [&](std::uint8_t red, std::uint64_t gesture) {
        return f.edit.change(
            ids, [&](model::SetupLight& l) { l.color = model::Color8{red, 0, 0, 255}; },
            [&](model::Beacon& b) { b.color = {red, 0, 0, 255}; }, "Colour", gesture);
    };
    const std::uint64_t drag = f.edit.new_gesture();
    const std::size_t before = f.history.position();
    REQUIRE(colour(10, drag));
    REQUIRE(colour(20, drag));
    CHECK(f.history.position() == before + 1);
    CHECK(f.d.setup().lights[1].color->r == 20);
    CHECK(f.d.setup().beacons[0].color.r == 20);
    CHECK_FALSE(colour(20, 0)); // nothing to change
    check_round_trip(f.d);
    REQUIRE(f.history.undo());
    CHECK(text_of(f.d) == built);

    REQUIRE(f.edit.set_group_member(0, ids, true)); // stage1
    CHECK(f.d.setup().groups[0].lights.size() == 2);
    CHECK(f.d.setup().beacons[0].groups == std::vector<std::string>{"stage3", "stage1"});
    REQUIRE(f.edit.set_row_member(0, 0, ids, true)); // the beacon has no row
    CHECK(f.d.setup().patterns[0].rows[0].lights == std::vector<std::string>{"left", "right"});
    REQUIRE(f.edit.set_row_member(0, 1, ids, false));
    CHECK(f.d.setup().patterns[0].rows.size() == 1);
    check_round_trip(f.d);

    const std::string full = text_of(f.d);
    REQUIRE(f.edit.remove(ids));
    CHECK(f.d.setup().lights.empty());
    CHECK(f.d.setup().beacons.empty());
    CHECK(f.d.setup().patterns[0].rows.empty());
    REQUIRE(f.history.undo());
    CHECK(text_of(f.d) == full);
}

TEST_CASE("editor lights: copy, paste and mirror, here and on another vehicle") {
    Fixture f;
    f.build();
    REQUIRE(f.edit.set_group_member(0, std::vector<std::string>{"left"}, true));
    const std::vector<std::string> ids{"left", "roof"};
    const editor::LightClip clip = f.edit.copy(ids, {});
    REQUIRE(clip.lights.size() == 1);
    REQUIRE(clip.beacons.size() == 1);

    const std::string built = text_of(f.d);
    const auto made = f.edit.paste(clip, "Paste");
    REQUIRE(made.size() == 2);
    CHECK(f.d.setup().lights[2].position->x < 100); // beside, not on top of the original
    CHECK(f.d.setup().groups[0].lights == std::vector<std::string>{"left", made[0]});
    CHECK(f.d.setup().patterns[0].rows[0].lights == std::vector<std::string>{"left", made[0]});
    check_round_trip(f.d);
    REQUIRE(f.history.undo());
    CHECK(text_of(f.d) == built);

    Fixture other;
    REQUIRE(other.edit.paste(clip, "Paste").size() == 2);
    CHECK(other.d.setup().lights[0].id == "left");
    CHECK(other.d.setup().lights[0].position->x == 100);
    CHECK(other.d.setup().patterns[0].rows.size() == 1);
    CHECK(other.d.setup().groups.size() == 2); // stage1 with its pattern, the beacon's stage3
    CHECK(other.d.setup().blue_switch == std::vector<std::string>{"stage3"});
    check_round_trip(other.d);

    const auto mirrored = f.edit.mirror(ids, {});
    CHECK(mirrored.size() == 2);
    CHECK(f.d.setup().lights[2].position->y == -40);
    REQUIRE(f.history.undo());
    CHECK(text_of(f.d) == built);
}

TEST_CASE("editor lights: a copy of a taken over lamp looks like the lamp and takes over none") {
    Fixture f;
    const std::vector<model::Light> legacy{legacy_light(7, model::LightGroup::Special, 30)};
    REQUIRE(f.edit.take_over(legacy) == 1);
    const std::vector<std::string> ids{f.d.setup().lights[0].id};
    const editor::LightClip clip = f.edit.copy(ids, legacy);
    REQUIRE(clip.lights.size() == 1);
    CHECK(clip.lights[0].legacy.empty());
    CHECK(clip.lights[0].position->y == 30);
    CHECK(clip.lights[0].color->r == 255); // amber, not the default blue
    CHECK(clip.lights[0].flash->rate_hz == 2);
    CHECK(clip.lights[0].corona->texture == "blue.tga");
    REQUIRE(f.edit.paste(clip, "Paste").size() == 1);
    check_round_trip(f.d);
}

TEST_CASE("editor lights: legacy lamps hide and show in one step; taking over and converting skip them") {
    Fixture f;
    const std::vector<model::Light> lamps{legacy_light(3, model::LightGroup::Blue, 40),
                                          legacy_light(4, model::LightGroup::Blue, -40),
                                          legacy_light(5, model::LightGroup::Blue, 0)};
    const std::string empty = text_of(f.d);
    const std::uint32_t two[] = {4, 3};
    REQUIRE(f.edit.hide_lamps(two, true));
    CHECK(f.d.setup().hidden == std::vector<std::uint32_t>{3, 4});
    CHECK_FALSE(f.edit.hide_lamps(two, true)); // already hidden: no step
    check_round_trip(f.d);
    CHECK(f.edit.take_over(lamps) == 1);
    CHECK(f.d.setup().lights.back().legacy == std::vector<std::uint32_t>{5});
    REQUIRE(f.edit.convert(lamps));
    CHECK(f.d.setup().lights.size() == 1);
    CHECK(f.d.setup().hidden.size() == 2); // converting keeps what is hidden
    REQUIRE(f.history.undo());
    REQUIRE(f.history.undo());
    REQUIRE(f.history.undo());
    CHECK(text_of(f.d) == empty);
    REQUIRE(f.history.redo());
    REQUIRE(f.edit.hide_lamps(two, false));
    CHECK(f.d.setup().hidden.empty());
}

namespace {

// A prototype as a conversion makes it: a tree with a few properties, and three lamps.
model::PrototypeDefinition sample_prototype() {
    model::PrototypeDefinition def;
    model::PropertyNode proto;
    proto.name = "Prototype";
    proto.set("Name", std::string("Test car"));
    proto.set("Mass", 1200);
    proto.set("MaxSpeed", 55.5f);
    model::PropertyNode doors;
    doors.name = "Doors";
    doors.set("Count", 2);
    proto.children.push_back(doors);
    def.tree.root.children.push_back(proto);
    def.lamps = {legacy_light(3, model::LightGroup::Blue, 40), legacy_light(4, model::LightGroup::Blue, -40),
                 legacy_light(5, model::LightGroup::Head, 0)};
    model::LitPolygon polygon;
    polygon.points = {{99, 40, 150}, {101, 40, 150}, {100, 42, 150}};
    def.lamps[0].polygons.push_back(polygon);
    return def;
}

} // namespace

TEST_CASE("editor prototype: a converted lamp is deleted, moved and duplicated, each one step") {
    Fixture f;
    f.d.assign(sample_prototype());
    const std::string start = text_of(f.d);
    check_round_trip(f.d);

    const std::size_t first = 0;
    const std::size_t moved[] = {0, 1};
    REQUIRE(f.edit.change_lamps(moved, [](model::Light& l) { l.position.y += 10; }, "Move lamps"));
    CHECK(f.d.lamps()[0].position.y == doctest::Approx(50));
    CHECK(f.d.lamps()[1].position.y == doctest::Approx(-30));
    check_round_trip(f.d);

    REQUIRE(f.edit.remove_lamps(std::span(&first, 1)));
    CHECK(f.d.lamps().size() == 2);
    CHECK(f.d.lamps()[0].id == 4);
    check_round_trip(f.d);

    const std::size_t head = 1;
    const auto copies = f.edit.duplicate_lamps(std::span(&head, 1));
    REQUIRE(copies.size() == 1);
    CHECK(f.d.lamps().size() == 3);
    CHECK(f.d.lamps()[copies[0]].id != f.d.lamps()[head].id);
    check_round_trip(f.d);

    REQUIRE(f.history.undo());
    REQUIRE(f.history.undo());
    REQUIRE(f.history.undo());
    CHECK(text_of(f.d) == start);
    REQUIRE(f.history.redo());
    REQUIRE(f.history.redo());
    REQUIRE(f.history.redo());
    CHECK(f.d.lamps().size() == 3);
}

TEST_CASE("editor prototype: a light that stands for a lamp goes with it") {
    Fixture f;
    f.d.assign(sample_prototype());
    REQUIRE(f.edit.take_over(f.d.lamps()) > 0);
    const std::size_t lights = f.d.setup().lights.size();
    REQUIRE(lights > 0);
    const std::string taken = text_of(f.d);
    std::vector<std::size_t> all;
    for (std::size_t i = 0; i < f.d.lamps().size(); ++i) {
        all.push_back(i);
    }
    REQUIRE(f.edit.remove_lamps(all));
    CHECK(f.d.lamps().empty());
    CHECK(f.d.setup().lights.empty());
    REQUIRE(f.history.undo()); // one step
    CHECK(text_of(f.d) == taken);
}

TEST_CASE("editor prototype: properties change by type, one step each, and are saved") {
    Fixture f;
    f.d.assign(sample_prototype());
    const std::string start = text_of(f.d);
    // Prototype/Mass is the second property of the first node.
    REQUIRE(f.edit.set_property({0}, 1, 1500));
    CHECK(*f.d.definition().tree.root.children[0].get_int("Mass") == 1500);
    CHECK_FALSE(f.edit.set_property({0}, 1, std::string("heavy"))); // the type stays
    CHECK_FALSE(f.edit.set_property({0}, 99, 1));
    CHECK_FALSE(f.edit.set_property({7}, 0, 1));
    REQUIRE(f.edit.set_property({0, 0}, 0, 4)); // Doors/Count
    REQUIRE(f.edit.add_property({0}, "Colour", std::string("red")));
    REQUIRE(f.edit.remove_property({0}, 0)); // Name
    check_round_trip(f.d);
    REQUIRE(f.history.undo());
    REQUIRE(f.history.undo());
    REQUIRE(f.history.undo());
    REQUIRE(f.history.undo());
    CHECK(text_of(f.d) == start);
}

TEST_CASE("editor prototype: a variant is saved as what differs and follows its base") {
    namespace native = codec::native;
    model::PrototypeDefinition base = sample_prototype();
    base.origin = "legacy:base.e4p";
    const native::Table base_table = native::prototype_table(base);

    // A variant of it: the same prototype with another mass and one lamp fewer.
    model::PrototypeDefinition variant = base;
    variant.extends = "mod:Prototypes/base.oeproto.toml";
    PrototypeDocument::BaseLoader loader = [&](const std::string&) -> Result<native::Table> {
        return base_table;
    };
    PrototypeDocument d(loader);
    editor::CommandStack history(d, {});
    LightEdit edit(d, history);
    d.assign(variant, base_table);
    CHECK(d.own_properties().empty()); // nothing differs yet
    REQUIRE(edit.set_property({0}, 1, 1500));
    CHECK(d.own_properties() == std::vector<std::string>{"Prototype@0/Mass"});
    const std::size_t third = 2;
    REQUIRE(edit.remove_lamps(std::span(&third, 1)));

    const std::string saved = text_of(d);
    CHECK(saved.find("extends") != std::string::npos);
    CHECK(saved.find("Test car") == std::string::npos); // inherited values are not repeated
    CHECK(saved.find("1500") != std::string::npos);

    // Reading it back gives the same complete prototype.
    PrototypeDocument again(loader);
    REQUIRE(again.read(ByteView(reinterpret_cast<const std::uint8_t*>(saved.data()), saved.size())));
    CHECK(again.definition().tree == d.definition().tree);
    CHECK(again.lamps() == d.lamps());
    CHECK(text_of(again) == saved);

    // The base changes; the variant keeps its own mass and follows the rest.
    model::PrototypeDefinition changed = base;
    changed.tree.root.children[0].set("MaxSpeed", 70.0f);
    changed.tree.root.children[0].set("Mass", 900);
    const native::Table changed_table = native::prototype_table(changed);
    PrototypeDocument follow([&](const std::string&) -> Result<native::Table> { return changed_table; });
    REQUIRE(follow.read(ByteView(reinterpret_cast<const std::uint8_t*>(saved.data()), saved.size())));
    CHECK(*follow.definition().tree.root.children[0].get_float("MaxSpeed") == doctest::Approx(70));
    CHECK(*follow.definition().tree.root.children[0].get_int("Mass") == 1500);
    CHECK(follow.lamps().size() == 2);
}

TEST_CASE("editor prototype: a variant without its base is an error, not an empty prototype") {
    model::PrototypeDefinition variant = sample_prototype();
    variant.extends = "mod:x.oeproto.toml";
    const std::string text = codec::native::write_prototype(variant);
    PrototypeDocument none;
    CHECK_FALSE(none.read(ByteView(reinterpret_cast<const std::uint8_t*>(text.data()), text.size())));
}

namespace {

// A lamp of the prototype, with a polygon and a glow around it.
model::Light lit_lamp(std::uint32_t id, float y) {
    model::Light l = legacy_light(id, model::LightGroup::Blue, y);
    model::LitPolygon p;
    p.points = {{90, y, 140}, {110, y, 140}, {110, y, 160}};
    p.color = {0, 0, 255, 120};
    l.polygons = {p};
    model::GroundGlow g;
    g.corners = {Vec3{50, y, 2}, Vec3{150, y, 2}, Vec3{150, y + 100, 2}, Vec3{50, y + 100, 2}};
    l.glow = g;
    return l;
}

struct LampFixture : Fixture {
    LampFixture() {
        auto file = d.definition();
        file.lamps = {lit_lamp(1, 40), lit_lamp(2, -40)};
        d.assign(std::move(file));
    }
};

editor::LightMotion moved_by(Vec3 by) {
    editor::LightMotion m;
    m.point = [by](Vec3 p) { return Vec3{p.x + by.x, p.y + by.y, p.z + by.z}; };
    return m;
}

} // namespace

TEST_CASE("editor lights: a moved light takes its polygons and glow along, in one step") {
    Fixture f;
    model::SetupLight l = f.at("a", 40);
    l.polygons = lit_lamp(1, 40).polygons;
    l.glow = lit_lamp(1, 40).glow;
    REQUIRE(f.edit.add_light(l));
    const std::string before = text_of(f.d);
    const std::size_t steps = f.history.position();
    const std::vector<std::string> ids{"a"};
    const editor::LightPose pose = f.edit.pose(ids, {});
    const std::uint64_t gesture = f.edit.new_gesture();
    for (int i = 1; i <= 5; ++i) { // always from the start, not on top of the last frame
        REQUIRE(f.edit.transform(pose, moved_by({0, 0, 2.0f * static_cast<float>(i)}), false, "Move", gesture));
    }
    const model::SetupLight& now = f.d.setup().lights[0];
    CHECK(now.position == Vec3{100, 40, 160});
    CHECK(now.polygons[0].points[0] == Vec3{90, 40, 150});
    CHECK(now.glow->corners[0] == Vec3{50, 40, 12});
    CHECK(f.history.position() == steps + 1);
    REQUIRE(f.history.undo());
    CHECK(text_of(f.d) == before);

    REQUIRE(f.edit.transform(f.edit.pose(ids, {}), moved_by({5, 0, 0}), true, "Move origin"));
    CHECK(f.d.setup().lights[0].position == Vec3{105, 40, 150});
    CHECK(f.d.setup().lights[0].polygons == l.polygons);
}

TEST_CASE("editor lights: a light that stands for a lamp moves the lamp's shapes, and keeps them in copies") {
    LampFixture f;
    REQUIRE(f.edit.take_over(f.d.lamps()) == 2);
    const std::vector<std::string> ids{f.d.setup().lights[0].id};
    const auto before = f.edit.light_shapes(0);
    REQUIRE(before.polygons.size() == 1);
    REQUIRE(f.edit.transform(f.edit.pose(ids, {}), moved_by({10, 0, 0}), false, "Move"));
    CHECK(f.edit.light_shapes(0).polygons[0].points[0].x == before.polygons[0].points[0].x + 10);
    CHECK(f.edit.light_shapes(1).polygons[0].points[0].x == 90); // the other stays

    const auto made = f.edit.mirror(ids, f.d.lamps());
    REQUIRE(made.size() == 1);
    const auto mirrored = f.edit.light_shapes(f.d.setup().lights.size() - 1);
    REQUIRE(mirrored.polygons.size() == 1);
    CHECK(mirrored.polygons[0].points[0].y == -40);
    CHECK(mirrored.glow);
    const auto clip = f.edit.copy(ids, f.d.lamps());
    REQUIRE(clip.lights.size() == 1);
    CHECK(clip.lights[0].polygons.size() == 1);
    CHECK(clip.lights[0].glow);
}

TEST_CASE("editor lights: a lamp's polygons removed in edit mode do not come back") {
    LampFixture f;
    REQUIRE(f.edit.take_over(f.d.lamps()) == 2);
    const std::string before = text_of(f.d);
    editor::LightShapes shapes = f.edit.light_shapes(0);
    shapes.polygons.clear();
    REQUIRE(f.edit.set_light_shapes(0, shapes, "Delete"));
    CHECK(f.edit.light_shapes(0).polygons.empty());
    CHECK(f.edit.light_shapes(0).glow);
    REQUIRE(f.history.undo());
    CHECK(text_of(f.d) == before);
    REQUIRE(f.edit.set_lamp_shapes(1, {}, "Delete"));
    CHECK(f.d.lamps()[1].polygons.empty());
    CHECK_FALSE(f.d.lamps()[1].glow);
}

TEST_CASE("editor lights: a new pattern takes the lights and plays in the group, in one step") {
    for (std::size_t p = 0; p < editor::kPatternPresetCount; ++p) {
        CAPTURE(p);
        Fixture f;
        REQUIRE(f.edit.add_light(f.at("right", -40)));
        REQUIRE(f.edit.add_light(f.at("left", 40)));
        const std::string before = text_of(f.d);
        const std::vector<std::string> ids{"right", "left"};
        const auto at = f.edit.make_pattern(static_cast<editor::PatternPreset>(p), ids, "stage1");
        REQUIRE(at);
        const model::StepPattern& made = f.d.setup().patterns[*at];
        REQUIRE(f.d.setup().groups.size() == 1);
        CHECK(f.d.setup().groups[0].patterns == std::vector<std::string>{made.id});
        REQUIRE_FALSE(made.rows.empty());
        CHECK(made.rows[0].lights[0] == "left"); // left before right
        std::uint64_t on = 0;
        for (const model::PatternRow& r : made.rows) {
            on |= r.on;
            CHECK((r.on >> made.steps) == 0);
        }
        CHECK((on != 0) == (p != 0)); // only the blank one is dark
        check_round_trip(f.d);
        REQUIRE(f.history.undo());
        CHECK(text_of(f.d) == before);
    }
}

TEST_CASE("editor lights: a group with lights, a pattern's copy and its rows changed") {
    Fixture f;
    f.build();
    const std::vector<std::string> ids{"left", "roof"};
    const auto g = f.edit.add_group("extra", ids);
    REQUIRE(g);
    CHECK(f.d.setup().groups[*g].lights == std::vector<std::string>{"left"});
    CHECK(f.d.setup().beacons[0].groups.size() == 2);
    REQUIRE(f.history.undo());
    CHECK(f.d.setup().beacons[0].groups.size() == 1);

    const auto copy = f.edit.duplicate_pattern(0);
    REQUIRE(copy);
    CHECK(f.d.setup().patterns[*copy].id != f.d.setup().patterns[0].id);
    CHECK(f.d.setup().patterns[*copy].rows.size() == 2);
    using editor::RowChange;
    const auto on = [&](std::size_t r) { return f.d.setup().patterns[*copy].rows[r].on; };
    REQUIRE(f.edit.change_row(*copy, 0, RowChange::Invert));
    CHECK(on(0) == 2);
    REQUIRE(f.edit.change_row(*copy, 0, RowChange::Later)); // round the end
    CHECK(on(0) == 1);
    REQUIRE(f.edit.change_row(*copy, 0, RowChange::Fill));
    CHECK(on(0) == 3);
    CHECK_FALSE(f.edit.change_row(*copy, 0, RowChange::Up));
    CHECK(f.edit.change_row(*copy, 0, RowChange::Down) == std::optional<std::size_t>(1));
    CHECK(f.edit.change_row(*copy, 1, RowChange::Duplicate) == std::optional<std::size_t>(2));
    CHECK(f.d.setup().patterns[*copy].rows.size() == 3);
    CHECK(f.d.setup().patterns[0].rows.size() == 2);
}

TEST_CASE("editor lights: a light's colour is carried to its shapes that had the same one") {
    model::SetupLight l;
    l.color = model::Color8{0, 0, 255, 255};
    l.polygons.resize(2);
    l.polygons[0].color = {0, 0, 255, 120};
    l.polygons[1].color = {255, 255, 255, 200};
    editor::set_light_color(l, model::Color8{255, 0, 0, 255});
    CHECK(l.polygons[0].color == model::Color8{255, 0, 0, 120}); // the opacity stays
    CHECK(l.polygons[1].color == model::Color8{255, 255, 255, 200});
}

TEST_CASE("editor prototype: lamps are added, mirrored across y and undone") {
    Fixture f;
    model::Light head;
    head.group = model::LightGroup::Head;
    head.position = {120, 45, 30};
    head.corona = model::Corona{"__glow", 25};
    const auto head_at = f.edit.add_lamp(head, "Add Headlight");
    REQUIRE(head_at.has_value());
    CHECK(*head_at == 0);
    CHECK(f.d.lamps().size() == 1);
    CHECK(f.d.lamps()[0].group == model::LightGroup::Head);

    model::Light blinker;
    blinker.group = model::LightGroup::BlinkerLeft;
    blinker.position = {115, 52, 28};
    blinker.flash.rate_hz = 1.5f;
    const auto blinker_at = f.edit.add_lamp(blinker, "Add Left turn signal");
    REQUIRE(blinker_at.has_value());
    CHECK(f.d.lamps()[*blinker_at].id > f.d.lamps()[*head_at].id);

    const std::size_t indices[] = {*head_at, *blinker_at};
    const std::vector<std::size_t> mirrored = f.edit.mirror_lamps(indices);
    REQUIRE(mirrored.size() == 2);
    CHECK(f.d.lamps()[mirrored[0]].group == model::LightGroup::Head);
    CHECK(f.d.lamps()[mirrored[0]].position.y == doctest::Approx(-45));
    CHECK(f.d.lamps()[mirrored[1]].group == model::LightGroup::BlinkerRight);
    CHECK(f.d.lamps()[mirrored[1]].position.y == doctest::Approx(-52));

    CHECK(f.history.undo());
    CHECK(f.d.lamps().size() == 2);
    CHECK(f.history.redo());
    CHECK(f.d.lamps().size() == 4);
}
