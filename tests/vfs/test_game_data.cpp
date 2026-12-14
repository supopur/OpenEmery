// Tests against the original game. Set OE_GAME_DIR to the game's install folder
// (the one containing Data/); the tests are skipped when it is not set.

#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>

namespace fs = std::filesystem;
using namespace oe::vfs;

TEST_CASE("original game data reads through the VFS" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    const fs::path data = fs::path(std::getenv("OE_GAME_DIR")) / "Data";
    auto mount = DirectoryMount::open(data);
    REQUIRE(mount.ok());
    CHECK((*mount)->stats().files > 1000);
    Vfs vfs;
    vfs.add_mount("base", std::move(*mount));

    std::size_t containers = 0, failures = 0;
    for (const auto& rel : vfs.list()) {
        ReadInfo info;
        if (!vfs.read(rel, &info).ok()) {
            ++failures;
        } else if (info.was_container) {
            ++containers;
        }
    }
    CHECK(failures == 0);
    CHECK(containers > 0);
}
