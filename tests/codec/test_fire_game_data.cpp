// Fire data of the original game and the test mods: every material of
// Specs/materials.xml reads with all its values, prototypes give their fire
// children, and maps their FireObjects. Needs OE_GAME_DIR; skipped otherwise. Mods
// are looked for in OE_MODS_DIR, or else in reference/mods next to the game, and
// skipped if missing.

#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/fire.hpp"
#include "oe/codec/legacy/particle.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>
#include <optional>

using namespace oe;

namespace {

std::filesystem::path game_data() {
    return std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data";
}

std::filesystem::path mods_dir() {
    if (const char* d = std::getenv("OE_MODS_DIR")) {
        return d;
    }
    return std::filesystem::path(std::getenv("OE_GAME_DIR")).parent_path().parent_path() / "mods";
}

std::optional<vfs::Vfs> mount(const std::filesystem::path& dir) {
    auto m = vfs::DirectoryMount::open(dir);
    if (!m.ok()) {
        return std::nullopt;
    }
    vfs::Vfs v;
    v.add_mount("base", std::move(*m));
    return v;
}

bool is_e4p(const std::string& rel) {
    return rel.size() > 4 && vfs::fold_case(rel.substr(rel.size() - 4)) == ".e4p";
}

struct Counts {
    std::size_t materials = 0, bad = 0, prototypes = 0, with_children = 0, children = 0, inside = 0,
                with_material = 0, unknown_material = 0;
};

Counts survey(const vfs::Vfs& v) {
    Counts c;
    auto xml = v.read("Specs/materials.xml");
    REQUIRE(xml.ok());
    auto mats = codec::legacy::read_fire_materials(*xml);
    REQUIRE(mats.ok());
    c.materials = mats->materials.materials.size();
    c.bad = mats->bad_values;
    for (const auto& rel : v.list()) {
        if (!is_e4p(rel)) {
            continue;
        }
        auto data = v.read(rel);
        REQUIRE(data.ok());
        auto doc = codec::legacy::read_e4p(*data);
        if (!doc.ok()) {
            continue; // counted by the e4p tests
        }
        ++c.prototypes;
        const auto f = codec::legacy::fire_prototype(*doc);
        c.with_children += f.children.empty() ? 0 : 1;
        c.children += f.children.size();
        c.with_material += f.material.empty() ? 0 : 1;
        for (const auto& ch : f.children) {
            c.inside += ch.inside ? 1 : 0;
            CHECK(ch.outer_radius >= ch.inner_radius);
            if (!ch.material.empty() && !mats->materials.find(ch.material)) {
                ++c.unknown_material;
            }
        }
    }
    MESSAGE("materials ", c.materials, ", prototypes ", c.prototypes, " (", c.with_material, " with a material, ",
            c.with_children, " with ", c.children, " fire children, ", c.inside, " inside; ", c.unknown_material,
            " children name a material materials.xml lacks)");
    return c;
}

} // namespace

TEST_CASE("fire data of the base game" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto v = mount(game_data());
    REQUIRE(v);
    const Counts c = survey(*v);
    CHECK(c.materials == 151);
    CHECK(c.bad == 0);
    CHECK(c.with_children == 625);
    CHECK(c.children == 1146);
    CHECK(c.inside == 72);

    // FireObjects of the maps: position inside the map, inner radius at most the outer.
    std::size_t fire_objects = 0, maps = 0, with_effects = 0;
    for (const auto& rel : v->list()) {
        if (rel.size() < 4 || vfs::fold_case(rel.substr(rel.size() - 4)) != ".e4m") {
            continue;
        }
        auto data = v->read(rel);
        REQUIRE(data.ok());
        auto map = codec::legacy::read_e4m(*data);
        REQUIRE(map.ok());
        ++maps;
        std::size_t records = 0;
        for (const auto& e : map->entities) {
            records += e.kind == model::MapEntityKind::FireObject ? 1 : 0;
        }
        const auto fires = codec::legacy::map_fire_objects(*map);
        CHECK_MESSAGE(fires.size() == records, rel);
        for (const auto& f : fires) {
            if (!f.effects.small.empty() || !f.effects.large.empty()) ++with_effects;
            CHECK(f.inner_radius > 0);
            CHECK(f.outer_radius >= f.inner_radius);
            CHECK_FALSE(f.material.empty());
        }
        fire_objects += fires.size();
    }
    MESSAGE(maps, " maps, ", fire_objects, " FireObjects");
    CHECK(fire_objects == 58);
    CHECK(with_effects == 19);

    // freeplay: the prototypes the map places carry fire children.
    auto data = v->read("Maps/freeplay.e4m");
    REQUIRE(data.ok());
    auto map = codec::legacy::read_e4m(*data);
    REQUIRE(map.ok());
    const auto protos = codec::legacy::fire_prototypes(
        [&](const std::string& p) -> std::optional<Bytes> {
            auto d = v->read(p);
            return d.ok() ? std::optional<Bytes>(std::move(*d)) : std::nullopt;
        },
        *map);
    std::size_t with_children = 0;
    for (const auto& [path, f] : protos) {
        with_children += f.children.empty() ? 0 : 1;
    }
    MESSAGE("freeplay: ", protos.size(), " prototypes, ", with_children, " with fire children");
    CHECK(with_children > 20);
}

TEST_CASE("fire data of the test mods" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    const struct {
        const char* folder;
        std::size_t materials;
    } mods[] = {{"BFERF v1.0.2", 152}, {"Kralovske Hradiste mod", 154}};
    for (const auto& m : mods) {
        auto v = mount(mods_dir() / m.folder);
        if (!v || !v->read("Specs/materials.xml").ok()) {
            MESSAGE(m.folder, " missing, skipped");
            continue;
        }
        CAPTURE(m.folder);
        const Counts c = survey(*v);
        CHECK(c.materials == m.materials);
        CHECK(c.bad == 0);
        CHECK(c.with_children > 300);
    }
}

TEST_CASE("fire particle layers skip disabled entries and sample scaled curves") {
    const std::string xml = R"(<effect>
      <layer><Enabled Enabled="0"/><TexName TexName="disabled"/><birthrate value="1"/>
        <maxparticles count="1"/><lifetime time="1"/></layer>
      <layer><TexName TexName="spark"/><birthrate value="4"/><maxparticles count="6"/>
        <lifetime time="1.4"/><Type Type="0"/><delay time="0.5"/><fullinit/>
        <newsize numValues="3" scale="20" v0="0" v1="1" v2="0.5"/>
        <startcolor a="255"/><endcolor a="0"/></layer></effect>)";
    const auto effect = codec::legacy::read_particle_effect(
        ByteView{reinterpret_cast<const std::uint8_t*>(xml.data()), xml.size()});
    REQUIRE(effect.ok());
    REQUIRE(effect->size() == 1);
    const auto& layer = effect->front();
    CHECK(layer.texture == "spark");
    CHECK_FALSE(layer.continuous);
    CHECK(layer.prewarm);
    CHECK(layer.delay == 0.5f);
    CHECK(layer.size.sample(0.75f) == 15);
    CHECK(layer.color[3].sample(0.5f) == 0.5f);
}

TEST_CASE("fire particles of the base game" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto v = mount(game_data());
    REQUIRE(v);
    for (const std::string name : {"burningobject03b", "useextinguish", "waterjet01", "watersplashes01",
                                   "watercloud01"}) {
        CAPTURE(name);
        const auto data = v->read("Emitters/" + name + ".xml");
        REQUIRE(data.ok());
        const auto effect = codec::legacy::read_particle_effect(*data);
        REQUIRE(effect.ok());
        REQUIRE_FALSE(effect->empty());
        if (name == "burningobject03b") {
            CHECK(effect->size() == 3);
            CHECK(effect->front().rate == 4);
            CHECK(effect->front().limit == 6);
            CHECK(effect->front().lifetime == doctest::Approx(1.4));
        }
    }
}

TEST_CASE("map fires resolve active child IDs per placement and ignore missing children") {
    model::Map map;
    model::MapObject object;
    object.prototype = "Shed";
    object.extra.properties.push_back({"lights", std::string("010000000000")});
    map.objects.push_back(object);
    object.extra.properties.front().value = std::string("030000000101010001000101");
    map.objects.push_back(object);
    model::FirePrototype shed;
    shed.children.resize(2);
    shed.children[0].id = 1;
    shed.children[1].id = 65537;
    const auto fires = codec::legacy::initial_fires(map, {{"shed", shed}});
    REQUIRE(fires.size() == 2);
    CHECK(fires[0].placement == 0);
    CHECK(fires[0].child == 0);
    CHECK_FALSE(fires[0].active);
    CHECK_FALSE(fires[0].burning);
    CHECK(fires[1].placement == 1);
    CHECK(fires[1].child == 1);
    CHECK(fires[1].active);
    CHECK(fires[1].burning);
}
