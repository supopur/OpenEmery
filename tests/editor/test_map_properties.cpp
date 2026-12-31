// The map's properties (docs/editor-plan.md, phase 4, step 4): weather, boundaries, scoring table,
// mission conditions and the map picture: the history, the journal's binary form and the native map.

#include "oe/codec/native/map.hpp"
#include "oe/editor/map_commands.hpp"
#include "oe/editor/map_document.hpp"
#include "oe/editor/map_edit.hpp"
#include "oe/editor/map_picture.hpp"
#include "oe/editor/map_properties.hpp"
#include "oe/editor/serialize.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <string>

namespace {

using namespace oe;
using editor::MapDocument;
using editor::MapEdit;
using editor::MapSettings;

model::Heightfield flat(float size = 64) {
    model::Heightfield t;
    t.width = t.height = 33;
    t.spacing = size;
    t.origin = {-1024, -1024};
    t.heights.assign(33 * 33, 0);
    return t;
}

struct Fixture {
    MapDocument d;
    editor::CommandStack history;
    MapEdit edit;
    static model::Map base() {
        model::Map m;
        m.terrain = flat();
        return m;
    }
    Fixture() : history((d.set_map(base()), d), {}), edit(d, history) {}
};

MapSettings filled() {
    MapSettings s;
    s.time_gradient = "Textures/Timegradients/day.tga";
    s.start_time = 14.5 * 3600;
    s.environment.fog_intensity = 0.25f;
    s.environment.fog_colour = {0.5f, 0.6f, 0.7f};
    s.environment.rain = 0.5f;
    s.environment.snow = 0.125f;
    s.environment.storm_intensity = 0.75f;
    s.environment.bloom = true;
    s.environment.bloom_passes = 3;
    s.environment.object_shadow = 0.5f;
    s.environment.current_max = 4;
    s.environment.current_direction = {0, 1, 0};
    s.boundaries.push_back(editor::terrain_boundary(flat()));
    s.scoring.budget = 5000;
    s.scoring.rows = {{"Rescued", 100}, {"Burnt house", -250}};
    model::MapCondition win;
    win.counter = "dead_civilians";
    win.comparison = "==";
    win.value = 0;
    win.objective = true;
    win.text = "Nobody dies";
    model::MapCondition lose;
    lose.positive = false;
    lose.counter = "houses_burnt";
    lose.comparison = ">=";
    lose.value = 10;
    s.conditions = {win, lose};
    return s;
}

} // namespace

TEST_CASE("map properties: an edit is a step that undoes and redoes, and one gesture is one step") {
    Fixture f;
    const MapSettings before = f.d.settings();
    const MapSettings after = filled();
    CHECK(f.edit.edit_settings([&](MapSettings& s) { s = after; }, "Set"));
    CHECK(f.d.settings() == after);
    CHECK_FALSE(f.edit.edit_settings([&](MapSettings& s) { s = after; }, "Set again"));
    REQUIRE(f.history.undo());
    CHECK(f.d.settings() == before);
    REQUIRE(f.history.redo());
    CHECK(f.d.settings() == after);

    const std::uint64_t gesture = f.edit.new_gesture();
    for (int i = 1; i <= 5; ++i) {
        CHECK(f.edit.edit_settings([&](MapSettings& s) { s.scoring.budget = static_cast<float>(i); }, "Drag", gesture));
    }
    CHECK(f.d.settings().scoring.budget == 5);
    f.history.seal();
    REQUIRE(f.history.undo());
    CHECK(f.d.settings() == after); // not 4: all five were one step
}

TEST_CASE("map properties: the command is written and read back for the journal") {
    const MapSettings before, after = filled();
    const auto command = editor::set_settings(before, after, "Edit properties", 9);
    editor::ByteWriter written;
    command->write(written);
    const auto* loader = editor::map_commands().find(std::string(command->type()));
    REQUIRE(loader);
    ByteReader reader(written.data());
    const auto loaded = (*loader)(reader);
    REQUIRE(loaded);
    Fixture f;
    loaded->apply(f.d);
    CHECK(f.d.settings() == after);
    loaded->revert(f.d);
    CHECK(f.d.settings() == before);
    for (std::size_t n = 0; n + 1 < written.data().size(); n += 7) {
        ByteReader cut(ByteView(written.data().data(), n));
        CHECK_FALSE((*loader)(cut));
    }
}

TEST_CASE("map properties: weather, boundaries, scoring and conditions survive a native save") {
    Fixture f;
    const MapSettings s = filled();
    REQUIRE(f.edit.edit_settings([&](MapSettings& x) { x = s; }, "Set"));
    const auto files = codec::native::write_map(f.d.native());
    REQUIRE(files.ok());
    const auto read = codec::native::read_map(*files);
    REQUIRE(read.ok());
    MapDocument again;
    again.set_native(*read);
    CHECK(again.settings() == s);
    CHECK(again.settings().conditions.size() == 2);
    CHECK_FALSE(again.settings().conditions[1].positive);
    // Nothing set: nothing written for it, and nothing read.
    Fixture plain;
    const auto plain_files = codec::native::write_map(plain.d.native());
    REQUIRE(plain_files.ok());
    const auto plain_read = codec::native::read_map(*plain_files);
    REQUIRE(plain_read.ok());
    CHECK(plain_read->map.environment == model::MapEnvironment{});
    CHECK(plain_read->map.conditions.empty());
}

TEST_CASE("map properties: a hand-edited bad value is an error, not a silent change") {
    Fixture f;
    REQUIRE(f.edit.edit_settings([&](MapSettings& x) { x = filled(); }, "Set"));
    auto files = codec::native::write_map(f.d.native());
    REQUIRE(files.ok());
    auto& text = (*files)["map.toml"];
    std::string body(text.begin(), text.end());
    const auto at = body.find("[environment]");
    REQUIRE(at != std::string::npos);
    body.insert(at + std::string("[environment]\n").size(), "no_such_key = 1\n");
    text.assign(body.begin(), body.end());
    CHECK_FALSE(codec::native::read_map(*files).ok());
}

TEST_CASE("map properties: counters, comparisons and problems") {
    std::set<std::string> ids;
    for (const editor::ConditionCounter& c : editor::condition_counters()) {
        CHECK(ids.insert(c.id).second);
        CHECK(editor::find_counter(c.id) == &c);
        CHECK(std::string(c.label).size() > 2);
    }
    CHECK(editor::find_counter("houses_burnt"));
    CHECK(editor::find_counter("total_deaths_gangsters"));
    CHECK_FALSE(editor::find_counter("nothing"));
    CHECK(editor::compare("==", 3, 3));
    CHECK(editor::compare("!=", 3, 4));
    CHECK(editor::compare("<", 3, 4));
    CHECK(editor::compare("<=", 4, 4));
    CHECK(editor::compare(">", 5, 4));
    CHECK(editor::compare(">=", 4, 4));
    CHECK_FALSE(editor::compare(">=", 3, 4));
    CHECK_FALSE(editor::compare("approximately", 4, 4));

    CHECK(editor::settings_problems(filled()).empty());
    MapSettings bad = filled();
    bad.conditions[0].counter = "spaceships";
    bad.conditions[1].comparison = "~";
    bad.boundaries.push_back({{{0, 0, 0}, {10, 0, 0}}, std::nullopt, {}});
    bad.boundaries.push_back({});
    bad.scoring.budget = -1;
    CHECK(editor::settings_problems(bad).size() >= 5);
}

TEST_CASE("map properties: the outer boundary is the terrain, the inner one is pulled in") {
    const auto outer = editor::terrain_boundary(flat());
    REQUIRE(outer.points.size() == 4);
    CHECK(outer.points[0].x == doctest::Approx(-1024));
    CHECK(outer.points[2].x == doctest::Approx(-1024 + 32 * 64));
    CHECK(outer.points[2].y == doctest::Approx(-1024 + 32 * 64));

    const auto inner = editor::inset_polygon(outer, 100);
    REQUIRE(inner);
    REQUIRE(inner->points.size() == 4);
    CHECK(inner->points[0].x == doctest::Approx(-924));
    CHECK(inner->points[0].y == doctest::Approx(-924));
    CHECK(inner->points[2].x == doctest::Approx(-1024 + 32 * 64 - 100));
    // The orientation does not matter.
    auto turned = outer;
    std::reverse(turned.points.begin(), turned.points.end());
    const auto inner2 = editor::inset_polygon(turned, 100);
    REQUIRE(inner2);
    for (const Vec3& p : inner2->points) {
        CHECK(p.x > -1024 + 99);
        CHECK(p.y > -1024 + 99);
    }
    CHECK(editor::settings_problems([&] {
              MapSettings s;
              s.boundaries = {outer, *inner};
              return s;
          }()).empty());
    // Too far in: nothing is left.
    CHECK_FALSE(editor::inset_polygon(outer, 5000));
    // Not a polygon.
    CHECK_FALSE(editor::inset_polygon({{{0, 0, 0}, {1, 0, 0}}, std::nullopt, {}}, 1));
}

TEST_CASE("map properties: times of day") {
    CHECK(editor::time_text(14.5 * 3600) == "14:30");
    CHECK(editor::time_text(0) == "00:00");
    CHECK(editor::time_text(86399) == "00:00");
    double seconds = 0;
    CHECK(editor::parse_time("14:30", seconds));
    CHECK(seconds == doctest::Approx(14.5 * 3600));
    CHECK_FALSE(editor::parse_time("24:00", seconds));
    CHECK_FALSE(editor::parse_time("12:60", seconds));
    CHECK_FALSE(editor::parse_time("noon", seconds));
    CHECK_FALSE(editor::parse_time("12:30pm", seconds));
}

TEST_CASE("map picture: fitted to 210 x 150 on a black 256 x 256 canvas, top left") {
    std::uint32_t w = 0, h = 0;
    editor::picture_fit(2000, 1000, w, h);
    CHECK(w == 210);
    CHECK(h == 105);
    editor::picture_fit(1000, 2000, w, h);
    CHECK(h == 150);
    CHECK(w == 75);
    editor::picture_fit(1, 1, w, h);
    CHECK(w >= 1);
    CHECK(h >= 1);
    editor::picture_fit(0, 0, w, h);
    CHECK(w == 1);

    model::Image white;
    white.width = 420;
    white.height = 300;
    white.rgba.assign(420 * 300 * 4, 255);
    editor::PictureLook plain{0, 0, 0, false};
    const model::Image picture = editor::make_picture(white, plain);
    REQUIRE(editor::is_picture(picture));
    const auto at = [&](std::uint32_t x, std::uint32_t y) { return picture.rgba[(y * 256 + x) * 4]; };
    CHECK(at(0, 0) == 255);
    CHECK(at(209, 149) == 255);
    CHECK(at(210, 0) == 0); // the canvas to the right of the fitted picture
    CHECK(at(0, 150) == 0); // and below it
    CHECK(at(255, 255) == 0);
    CHECK(picture.rgba[3] == 255); // no transparency

    // Unusable sources give a black picture rather than an error.
    const model::Image black = editor::make_picture({});
    CHECK(editor::is_picture(black));
    CHECK(black.rgba[0] == 0);
}

TEST_CASE("map picture: the manual's touch-up and the saved files") {
    model::Image grey;
    grey.width = 210;
    grey.height = 150;
    grey.rgba.assign(210 * 150 * 4, 128);
    for (std::size_t i = 3; i < grey.rgba.size(); i += 4) {
        grey.rgba[i] = 255;
    }
    const model::Image lighter = editor::make_picture(grey); // +20 brightness, +20 contrast
    CHECK(lighter.rgba[(75 * 256 + 100) * 4] > 128);
    editor::PictureLook none{0, 0, 0, false};
    CHECK(editor::make_picture(grey, none).rgba[(75 * 256 + 100) * 4] == 128);
    // Less colour: a red source gets greyer.
    model::Image red = grey;
    for (std::size_t i = 0; i < red.rgba.size(); i += 4) {
        red.rgba[i] = 220;
        red.rgba[i + 1] = red.rgba[i + 2] = 40;
    }
    const model::Image duller = editor::make_picture(red, {0, 0, -60, false});
    const auto* p = &duller.rgba[(75 * 256 + 100) * 4];
    CHECK(p[0] - p[1] < 220 - 40);
    CHECK(p[0] > p[1]);

    const auto png = editor::picture_png(lighter);
    REQUIRE(png.ok());
    const auto dds = editor::picture_dds(lighter);
    REQUIRE(dds.ok());
    CHECK(dds->size() == 128 + 256 * 256 / 2); // header and 8 bytes for each 4 x 4 block, no mipmaps
    const auto full = editor::native_picture(grey, none);
    CHECK(full == grey);
    CHECK(editor::native_picture(grey).rgba.back() == 255);
    CHECK(editor::native_picture(grey).rgba[grey.rgba.size() - 2] > 128);
    CHECK(editor::picture_png(full).ok());
    CHECK(editor::picture_dds(full).ok());
    CHECK_FALSE(editor::picture_png({}).ok());
    CHECK_FALSE(editor::picture_dds({}).ok());
}

TEST_CASE("map picture: a step of the history, the journal and the native folder") {
    Fixture f;
    const model::Image picture = editor::make_picture([] {
        model::Image i;
        i.width = i.height = 64;
        i.rgba.assign(64 * 64 * 4, 200);
        return i;
    }());
    const auto png = editor::picture_png(picture);
    REQUIRE(png.ok());
    CHECK(f.edit.set_picture(*png, "Map picture"));
    CHECK_FALSE(f.edit.set_picture(*png, "Map picture"));
    CHECK(f.d.picture() == *png);
    REQUIRE(f.history.undo());
    CHECK(f.d.picture().empty());
    REQUIRE(f.history.redo());

    const auto files = codec::native::write_map(f.d.native());
    REQUIRE(files.ok());
    REQUIRE(files->contains("minimap.png"));
    CHECK(codec::native::is_map_file("minimap.png"));
    const auto read = codec::native::read_map(*files);
    REQUIRE(read.ok());
    CHECK(read->picture == *png);

    const auto command = editor::set_picture({}, *png, "Map picture");
    editor::ByteWriter written;
    command->write(written);
    const auto* loader = editor::map_commands().find(std::string(command->type()));
    REQUIRE(loader);
    ByteReader reader(written.data());
    REQUIRE((*loader)(reader));
    for (std::size_t n = 0; n + 1 < written.data().size(); n += 11) {
        ByteReader cut(ByteView(written.data().data(), n));
        CHECK_FALSE((*loader)(cut));
    }
}
