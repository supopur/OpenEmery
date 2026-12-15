// Every map and floor texture of the original game reads and writes back byte
// for byte, and the totals match the Python survey (tools/e4m_survey.py).
// Needs OE_GAME_DIR; skipped otherwise.

#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <map>

namespace {

oe::vfs::Vfs base_game() {
    auto mount = oe::vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    REQUIRE(mount.ok());
    oe::vfs::Vfs vfs;
    vfs.add_mount("base", std::move(*mount));
    return vfs;
}

bool has_extension(const std::string& rel, const char* ext) {
    return rel.size() > 4 && oe::vfs::fold_case(rel.substr(rel.size() - 4)) == ext;
}

} // namespace

TEST_CASE("all base game maps read and round-trip" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    using namespace oe::codec::legacy;
    using oe::model::MapEntityKind;
    using oe::model::MapObjectKind;
    auto vfs = base_game();

    std::size_t maps = 0;
    std::map<MapObjectKind, std::size_t> objects;
    std::map<MapEntityKind, std::size_t> entities;
    for (const auto& rel : vfs.list()) {
        if (!has_extension(rel, ".e4m")) {
            continue;
        }
        auto data = vfs.read(rel);
        REQUIRE(data.ok());
        auto map = read_e4m(*data);
        REQUIRE_MESSAGE(map.ok(), rel << ": " << (map.ok() ? "" : map.error().message));
        ++maps;
        for (const auto& o : map->objects) {
            ++objects[o.kind];
        }
        for (const auto& e : map->entities) {
            ++entities[e.kind];
        }
        auto written = write_e4m(*map);
        REQUIRE(written.ok());
        CHECK_MESSAGE(*written == *data, rel << ": round trip differs");
    }
    CHECK(maps == 26);
    CHECK(objects[MapObjectKind::Object] == 62356);
    CHECK(objects[MapObjectKind::House] == 1311);
    CHECK(objects[MapObjectKind::Vehicle] == 2984);
    CHECK(objects[MapObjectKind::Person] == 3080);
    CHECK(objects[MapObjectKind::OpenHouse] == 81);
    CHECK(entities[MapEntityKind::Liquid] == 109);
    CHECK(entities[MapEntityKind::VirtualObject] == 981);
    CHECK(entities[MapEntityKind::Path] == 488);
    CHECK(entities[MapEntityKind::FireObject] == 58);
    CHECK(entities[MapEntityKind::Trigger] == 137);
    CHECK(entities[MapEntityKind::Street] == 335);
    CHECK(entities[MapEntityKind::SpawnPoint] == 172);
    CHECK(entities[MapEntityKind::DetailPolygon] == 356);
    CHECK(entities[MapEntityKind::WaitingPoint] == 370);
    CHECK(entities[MapEntityKind::Sound] == 225);
    CHECK(entities[MapEntityKind::Volume] == 3);
    CHECK(entities[MapEntityKind::StoppingPoint] == 23);
    CHECK(entities[MapEntityKind::Decal] == 6386);
}

// Objects stand on the terrain: where the ground around an object is level, the
// bottom of its bounds is near the terrain height (bounds of trees and kerbs reach
// a little into the ground). This pins down the height scale and the row order of
// the heightmap: in m05, 532 of 699 objects qualify; with rows in the other
// order, 30 of 466.
TEST_CASE("map objects stand on the terrain" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    using namespace oe::codec::legacy;
    auto vfs = base_game();
    auto data = vfs.read("Maps/m05.e4m");
    REQUIRE(data.ok());
    auto map = read_e4m(*data);
    REQUIRE(map.ok());
    const auto& t = map->terrain;
    CHECK(t.width == 513);
    CHECK(t.spacing == 64.0f);
    CHECK(t.origin.x == -16384.0f);

    std::size_t level = 0, on_ground = 0;
    for (const auto& o : map->objects) {
        if (o.kind != oe::model::MapObjectKind::Object) {
            continue;
        }
        const auto col = static_cast<long>(std::lround((o.position.x - t.origin.x) / t.spacing));
        const auto row = static_cast<long>(std::lround((o.position.y - t.origin.y) / t.spacing));
        if (col < 2 || row < 2 || col + 2 >= static_cast<long>(t.width) || row + 2 >= static_cast<long>(t.height)) {
            continue;
        }
        const float z = t.heights[static_cast<std::size_t>(row) * t.width + static_cast<std::size_t>(col)];
        bool flat = true;
        for (long dr = -2; dr <= 2; ++dr) {
            for (long dc = -2; dc <= 2; ++dc) {
                flat = flat && t.heights[static_cast<std::size_t>(row + dr) * t.width +
                                         static_cast<std::size_t>(col + dc)] == z;
            }
        }
        if (!flat || z == -782.0f) { // skip the default ground level, which proves nothing
            continue;
        }
        ++level;
        on_ground += std::fabs(o.bounds.min.z - z) <= 36.0f ? 1 : 0;
    }
    INFO(on_ground << " of " << level);
    CHECK(level > 300);
    CHECK(on_ground * 10 > level * 7);
}

TEST_CASE("all base game floor textures read and round-trip" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    using namespace oe::codec::legacy;
    auto vfs = base_game();
    std::size_t files = 0, tiles = 0;
    for (const auto& rel : vfs.list()) {
        if (!has_extension(rel, ".eft")) {
            continue;
        }
        auto data = vfs.read(rel);
        REQUIRE(data.ok());
        auto texture = read_eft(*data);
        REQUIRE_MESSAGE(texture.ok(), rel);
        ++files;
        tiles += texture->tiles.size();
        auto written = write_eft(*texture);
        REQUIRE(written.ok());
        CHECK(*written == *data);
    }
    CHECK(files == 25);
    CHECK(tiles > 0);
    MESSAGE(tiles << " floor texture tiles");
}

TEST_CASE("base game maps: person traits" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    using namespace oe::codec::legacy;
    auto vfs = base_game();
    std::size_t persons = 0, injured = 0, defaults = 0, drowning_reason = 0;
    for (const auto& rel : vfs.list()) {
        if (!has_extension(rel, ".e4m")) {
            continue;
        }
        auto data = vfs.read(rel);
        REQUIRE(data.ok());
        auto map = read_e4m(*data);
        REQUIRE(map.ok());
        for (const auto& o : map->objects) {
            const auto t = person_traits(o);
            CHECK(t.has_value() == (o.kind == oe::model::MapObjectKind::Person));
            if (!t) {
                continue;
            }
            ++persons;
            injured += t->injured;
            if (t->injured) {
                CHECK(t->health == 0); // the injured have no health left, only life
            }
            defaults += t->injured_life_drain == 2 && t->contamination_life_drain == 2 && t->medical_life_gain == 10;
            drowning_reason += !t->injured && t->injury_reason == 4;
            CHECK(t->life >= 0);
            CHECK(t->life <= 1000);
        }
    }
    // As tools/e4m_survey.py finds them (docs/formats/e4m.md, "Person traits").
    CHECK(persons == 3080);
    CHECK(injured == 280);
    CHECK(defaults == 2833);
    CHECK(drowning_reason == 9); // m20's drowning people (the script makes them ROLE_DROWNING)
}
