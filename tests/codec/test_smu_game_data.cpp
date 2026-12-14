// Every Smutpatch vertex file of the original game reads and writes back byte
// for byte. Needs OE_GAME_DIR; skipped otherwise.

#include "oe/codec/legacy/smu.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>

TEST_CASE("all base game .smu files read and round-trip" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    using namespace oe::codec::legacy;
    auto mount = oe::vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    REQUIRE(mount.ok());
    oe::vfs::Vfs vfs;
    vfs.add_mount("base", std::move(*mount));

    std::size_t files = 0, empty = 0, vertices = 0, failed = 0, mismatched = 0;
    for (const auto& rel : vfs.list()) {
        if (rel.size() < 4 || oe::vfs::fold_case(rel.substr(rel.size() - 4)) != ".smu") {
            continue;
        }
        auto data = vfs.read(rel);
        REQUIRE(data.ok());
        ++files;
        empty += data->empty() ? 1 : 0;
        auto mesh = read_smu(*data);
        if (!mesh) {
            ++failed;
            MESSAGE(rel << ": " << mesh.error().message);
            continue;
        }
        vertices += mesh->vertices.size();
        if (write_smu(*mesh) != *data) {
            ++mismatched;
            MESSAGE(rel << ": round trip differs");
        }
    }
    CHECK(failed == 0);
    CHECK(mismatched == 0);
    CHECK(files == 635);
    CHECK(empty == 454);
    CHECK(vertices == 28731);
}
