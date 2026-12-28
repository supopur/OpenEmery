// The profile files (oe/server/profile.hpp): only a temporary folder is written.
#include "oe/server/profile.hpp"
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

std::filesystem::path fresh_folder(const char* name) {
    const auto dir = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

} // namespace

TEST_CASE("server profile: values come back in the next game") {
    const auto dir = fresh_folder("oe_profile_store_test");
    std::vector<std::string> warnings;
    const server::ConfigLog log = [&](const std::string& text) { warnings.push_back(text); };
    {
        Simulation sim(SimSetup{});
        server::ProfileStore store;
        store.load(dir, sim, log);
        sim.execute(cmd::SetProfileData{"kh", "kh.score", data_int(7)});
        sim.execute(cmd::SetProfileData{"kh", "kh.f", data_float(2)});
        sim.execute(cmd::SetProfileData{"kh", "kh.b", data_bool(true)});
        sim.execute(cmd::SetProfileData{"kh", "kh.s", data_string("a \"b\"\n")});
        store.flush(sim, log);
    }
    CHECK(std::filesystem::exists(dir / "profile" / "kh.toml"));
    CHECK_FALSE(std::filesystem::exists(dir / "profile" / "kh.toml.new"));
    Simulation sim(SimSetup{});
    server::ProfileStore store;
    store.load(dir, sim, log);
    const DataOwner owner = sim.profile_owner("kh");
    DataValue v;
    REQUIRE(sim.world().data().get(owner, "kh.score", v));
    CHECK(v == data_int(7));
    REQUIRE(sim.world().data().get(owner, "kh.f", v));
    CHECK(v == data_float(2));
    REQUIRE(sim.world().data().get(owner, "kh.b", v));
    CHECK(v == data_bool(true));
    REQUIRE(sim.world().data().get(owner, "kh.s", v));
    CHECK(v == data_string("a \"b\"\n"));
    CHECK(warnings.empty());
    std::filesystem::remove_all(dir);
}

TEST_CASE("server profile: a broken file is set aside and no folder means no files") {
    const auto dir = fresh_folder("oe_profile_broken_test");
    std::filesystem::create_directories(dir / "profile");
    std::ofstream(dir / "profile" / "kh.toml") << "[values\nnot toml";
    std::vector<std::string> warnings;
    const server::ConfigLog log = [&](const std::string& text) { warnings.push_back(text); };
    Simulation sim(SimSetup{});
    server::ProfileStore store;
    store.load(dir, sim, log);
    CHECK(sim.profile_mod_count() == 0);
    CHECK(warnings.size() == 1);
    CHECK(std::filesystem::exists(dir / "profile" / "kh.toml.broken"));
    CHECK_FALSE(std::filesystem::exists(dir / "profile" / "kh.toml"));

    Simulation other(SimSetup{});
    server::ProfileStore nowhere;
    nowhere.load({}, other, log);
    other.execute(cmd::SetProfileData{"kh", "k", data_int(1)});
    nowhere.flush(other, log);
    CHECK_FALSE(std::filesystem::exists("profile"));
    std::filesystem::remove_all(dir);
}
