// The scripts of the base game load into the legacy host and their entry points run
// against the stub API. Needs OE_GAME_DIR (the game folder).

#include "oe/script/legacy_api_table.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>
#include <string>

using namespace oe::script;

namespace {

std::filesystem::path game_data()
{
    std::filesystem::path p = std::getenv("OE_GAME_DIR");
    return std::filesystem::is_directory(p / "Data") ? p / "Data" : p;
}

Value neutral(std::string_view type) { return ObjectRef{std::string(type), oe::legacy_api::neutral_object(type)}; }

} // namespace

TEST_CASE("base game: startup.script and every command script load and run" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr))
{
    auto mount = oe::vfs::DirectoryMount::open(game_data());
    REQUIRE(mount);
    oe::vfs::Vfs vfs;
    vfs.add_mount("base", std::move(*mount));
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;

    auto startup = host.load("Scripts/startup.script");
    REQUIRE(startup);
    auto on_load = host.call_function(*startup, "OnLoad");
    REQUIRE(on_load);
    CHECK(std::holds_alternative<bool>(*on_load));

    std::size_t commands = 0;
    for (const std::string& path : vfs.list()) {
        const std::string folded = oe::vfs::fold_case(path);
        if (folded.rfind("scripts/game/command/", 0) != 0 || !folded.ends_with(".script")) continue;
        CAPTURE(path);
        auto id = host.load(path);
        REQUIRE(id);
        for (const auto& obj : host.objects(*id)) {
            if (obj.base != "CommandScript") continue;
            ++commands;
            const Value caller[] = {neutral("GameObject")};
            const Value target[] = {neutral("GameObject"), neutral("Actor"), std::int64_t{0}};
            if (host.has_method(*id, obj.name, "CheckPossible")) CHECK(host.call_method(*id, obj.name, "CheckPossible", caller));
            if (host.has_method(*id, obj.name, "CheckTarget")) CHECK(host.call_method(*id, obj.name, "CheckTarget", target));
            if (host.has_method(*id, obj.name, "PushActions")) CHECK(host.call_method(*id, obj.name, "PushActions", target));
            if (host.has_method(*id, obj.name, "CheckGroupVisibility")) {
                CHECK(host.call_method(*id, obj.name, "CheckGroupVisibility", caller));
            }
        }
    }
    CHECK(commands >= 90);
}
