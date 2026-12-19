#include "oe/codec/native/baked.hpp"
#include "oe/server/map_source.hpp"

#include <doctest/doctest.h>

namespace {
using namespace oe;
namespace native = codec::native;

struct MapMount final : vfs::Mount {
    native::FileSet files;
    const std::string* find(std::string_view key) const override {
        const auto it = files.find(key);
        return it == files.end() ? nullptr : &it->first;
    }
    Result<Bytes> read_raw(std::string_view key) const override {
        const auto it = files.find(key);
        if (it == files.end()) {
            return make_error("missing");
        }
        return it->second;
    }
    void for_each(const std::function<void(const std::string&)>& fn) const override {
        for (const auto& entry : files) {
            fn(entry.first);
        }
    }
};

TEST_CASE("server reads the highest map layer as a unit and preserves native placements") {
    native::NativeMap map;
    map.map.terrain = {3, 3, 64, {}, std::vector<float>(9, 0)};
    auto& object = map.map.objects.emplace_back();
    object.id = 42;
    object.children = {3, 4};
    object.name = "base";
    map.objects.push_back({1, {2, 3, 4}});
    auto base = std::make_unique<MapMount>();
    auto files = native::write_map(map);
    REQUIRE(files.ok());
    auto baked = native::bake_map(*files);
    REQUIRE(baked.ok());
    base->files["maps/freeplay.oemap"] = *baked;
    vfs::Vfs vfs;
    vfs.add_mount("base", std::move(base));

    object.name = "mod";
    auto mod = std::make_unique<MapMount>();
    auto* mounted = mod.get();
    files = native::write_map(map);
    REQUIRE(files.ok());
    for (const auto& [key, data] : *files) {
        mod->files["maps/freeplay/" + key] = data;
    }
    vfs.add_mount("mod", std::move(mod));
    auto loaded = server::read_map(vfs, "mod:Maps/Freeplay.e4m");
    REQUIRE(loaded.ok());
    REQUIRE(loaded->objects.size() == 1);
    CHECK(loaded->objects[0].name == "mod");
    CHECK(loaded->objects[0].id == 42);
    CHECK(loaded->objects[0].children == object.children);
    CHECK(loaded->objects[0].rotation.m[2][2] == 4);
    auto original = server::read_map(vfs, "base:Maps/Freeplay.oemap");
    REQUIRE(original.ok());
    CHECK(original->objects[0].name == "base");
    mounted->files["maps/freeplay/.oesave"] = {};
    CHECK_FALSE(server::read_map(vfs, "Maps/freeplay/map.toml").ok());
    mounted->files["maps/freeplay.oemap"] = *baked;
    CHECK(server::read_map(vfs, "Maps/freeplay/map.toml").ok());
    mounted->files["maps/freeplay.oemap"].resize(8);
    CHECK_FALSE(server::read_map(vfs, "Maps/freeplay.oemap").ok());
}
} // namespace
