#include "oe/codec/native/baked.hpp"
#include "oe/server/compat.hpp"
#include "oe/server/map_source.hpp"
#include "oe/server/server.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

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

void put_text(MapMount& mount, const std::string& path, std::string_view text) {
    mount.files[path] = Bytes(text.begin(), text.end());
}

TEST_CASE("server: every mod's compat rules lie over the built-in ones") {
    auto base = std::make_unique<MapMount>();
    put_text(*base, "openemery/compat.toml", R"(door_close_sound = "mod:low.wav"
[lists]
first = ["a"])");
    auto mod = std::make_unique<MapMount>();
    put_text(*mod, "openemery/compat.toml", R"(door_close_sound = "mod:high.wav"
[lists]
second = ["b"])");
    auto broken = std::make_unique<MapMount>();
    put_text(*broken, "openemery/compat.toml", "door_close_sound = ");
    vfs::Vfs mounted;
    mounted.add_mount("base", std::move(base));
    mounted.add_mount("mod", std::move(mod));
    mounted.add_mount("broken", std::move(broken));
    std::vector<std::string> log;
    const auto rules = server::load_compat(mounted, [&](const std::string& text) { log.push_back(text); });
    CHECK(rules.door_close_sound == "mod:high.wav");
    CHECK(rules.lists.at("first") == std::vector<std::string>{"a"});
    CHECK(rules.lists.at("second") == std::vector<std::string>{"b"});
    CHECK(rules.lists.contains("campaign_voice_banks"));
    CHECK_FALSE(rules.bridge_segment.empty());
    CHECK(log.size() == 1);
}

TEST_CASE("server: a collapse of the compat rules starts with its mission") {
    native::NativeMap map;
    map.map.terrain = {3, 3, 64, {}, std::vector<float>(9, 0)};
    const auto add = [&](std::uint32_t id, const char* name, const char* prototype, Vec3 at) {
        auto& object = map.map.objects.emplace_back();
        object.id = id;
        object.name = name;
        object.prototype = prototype;
        object.position = at;
        map.objects.push_back({id});
    };
    add(1, "drum", "mod:Prototypes/x/drum_01.e4p", {32, 32, 0});
    add(2, "Debris", "mod:Prototypes/x/falling_part.e4p", {64, 64, 500});
    add(3, "Debris", "mod:Prototypes/x/other.e4p", {96, 96, 500});
    auto files = native::write_map(map);
    REQUIRE(files);
    auto baked = native::bake_map(*files);
    REQUIRE(baked);
    auto base = std::make_unique<MapMount>();
    base->files["maps/home.oemap"] = *baked;
    put_text(*base, "specs/campaign.xml", R"(<campaign><mission name="Fall" map="Maps/home.oemap"
        script="mod:Scripts/Game/Mission/fall.script"/></campaign>)");
    put_text(*base, "scripts/game/mission/fall.script", R"(
        object Fall : MissionScript {
            void Start() {
                Mission::SetMoney(1);
            }
        };
    )");
    put_text(*base, "openemery/compat.toml", R"(
[[collapse]]
mission = "fall"
trigger = "drum"
trigger_prototype = "drum_"
debris = "Debris"
debris_prototype = "falling"
)");
    vfs::Vfs mounted;
    mounted.add_mount("base", std::move(base));
    server::ServerOptions options;
    options.map = "Maps/home.oemap";
    options.log = [](const std::string&) {};
    auto game = server::GameServer::create(mounted, options);
    REQUIRE(game);
    const auto& s = (*game)->simulation();
    std::size_t thrown = 0;
    for (std::uint32_t slot = 0; slot < s.world().size(); ++slot) {
        if (s.world().name(slot) != "Debris") continue;
        if (const auto* physics = s.physics().find(s.world().id(slot)); physics && physics->simulating) {
            CHECK(physics->frozen);
            CHECK(physics->contact_callback);
            ++thrown;
        }
    }
    CHECK(thrown == 1);
}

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

TEST_CASE("server: a campaign timer changes maps and returns without restarting the mission") {
    native::NativeMap map;
    map.map.terrain = {3, 3, 64, {}, std::vector<float>(9, 0)};
    auto files = native::write_map(map);
    REQUIRE(files);
    auto baked = native::bake_map(*files);
    REQUIRE(baked);
    auto base = std::make_unique<MapMount>();
    base->files["maps/home.oemap"] = *baked;
    base->files["maps/away.oemap"] = *baked;
    const auto put = [&](const char* path, std::string_view text) {
        base->files[path] = Bytes(text.begin(), text.end());
    };
    put("specs/campaign.xml", R"(<campaign><mission name="Travel" map="Maps/home.oemap"
        script="mod:Scripts/Game/Mission/travel.script"/></campaign>)");
    put("scripts/game/mission/travel.script", R"(
        int stage = 0;
        object Travel : MissionScript {
            void Start() {
                Mission::SetMoney(10);
                Mission::StartSingleTimer("travel", 0.1f);
            }
            void OnTimer(const char *name, float time) {
                if (stage == 0) {
                    if (Game::LoadMap("Maps/missing.oemap")) return;
                    if (Game::LoadMap("Specs/campaign.xml")) return;
                    if (!Game::LoadMap("mod:Maps/Away.e4m")) return;
                    if (Game::LoadMap("Maps/home.oemap")) return;
                } else if (stage == 1) {
                    if (!Game::LoadMap("Maps/home.oemap")) return;
                }
                stage++;
                Mission::SetMoney(10 + stage);
                if (stage < 3) Mission::StartSingleTimer("travel", 0.1f);
            }
        };
    )");
    vfs::Vfs mounted;
    mounted.add_mount("base", std::move(base));
    server::ServerOptions options;
    options.map = "Maps/home.oemap";
    options.random_seed = 7;
    SUBCASE("single player") {}
    SUBCASE("multiplayer rejects map changes") { options.multiplayer = true; }
    auto game = server::GameServer::create(mounted, options);
    REQUIRE(game);
    auto& server = **game;
    REQUIRE(server.simulation().money() == 10);
    for (int i = 0; i < 10; ++i) server.step();
    if (options.multiplayer) {
        CHECK_FALSE(server.map_change_pending());
        CHECK(server.simulation().money() == 10);
        return;
    }
    int stage = 0;
    std::uint32_t seed = options.random_seed;
    for (const auto* path : {"mod:Maps/Away.e4m", "Maps/home.oemap"}) {
        REQUIRE(server.map_change_pending());
        const auto tick = server.simulation().tick_count();
        server.step();
        auto next = server.advance_map();
        REQUIRE(next);
        CHECK(*next == path);
        CHECK(server.simulation().map_asset() == path);
        CHECK(server.simulation().tick_count() == tick);
        // Each map's random stream follows from the one before it, so the campaign repeats.
        seed = seed * 0x9E3779B1u + 1u;
        const std::string note = "random seed: " + std::to_string(seed) + " (OE_SEED repeats it)";
        CHECK(std::find(server.notes().begin(), server.notes().end(), note) != server.notes().end());
        ++stage;
        CHECK(server.simulation().money() == 10 + stage);
        for (int i = 0; i < 10; ++i) server.step();
    }
    CHECK_FALSE(server.map_change_pending());
    CHECK(server.simulation().money() == 13);
}

TEST_CASE("LAN game: free play selects the multiplayer startup script before any guest arrives") {
    native::NativeMap map;
    map.map.terrain = {3, 3, 64, {}, std::vector<float>(9, 0)};
    auto files = native::write_map(map);
    REQUIRE(files);
    auto baked = native::bake_map(*files);
    REQUIRE(baked);
    auto base = std::make_unique<MapMount>();
    base->files["maps/mp_freeplay.oemap"] = *baked;
    const auto script = [&](std::string name, int money) {
        const std::string source = "bool OnLoad() { if (Game::IsMultiplayer()) Mission::SetMoney(" +
                                   std::to_string(money) + "); return true; }";
        base->files["scripts/game/mission/" + name + ".script"] = Bytes(source.begin(), source.end());
    };
    server::ServerOptions options;
    options.map = "Maps/mp_freeplay.oemap";
    options.money = 1;
    options.multiplayer = true;
    script("fp_freeplay", 100);
    int expected = 100;
    SUBCASE("regular fallback") {}
    SUBCASE("multiplayer map uses the same free play mode under its original name") {
        base->files["maps/multiplayer.oemap"] = *baked;
        options.map = "Maps/multiplayer.oemap";
        script("mp_freeplay", 200);
        expected = 200;
    }
    SUBCASE("multiplayer") {
        script("mp_freeplay", 200);
        expected = 200;
    }
    SUBCASE("challenge") {
        options.challenge = true;
        script("mp_freeplay", 200);
        script("mp_challenge", 300);
        expected = 300;
    }
    vfs::Vfs mounted;
    mounted.add_mount("base", std::move(base));
    auto game = server::GameServer::create(mounted, options);
    REQUIRE(game);
    CHECK((*game)->simulation().is_freeplay());
    CHECK((*game)->simulation().money() == expected);
}
} // namespace
