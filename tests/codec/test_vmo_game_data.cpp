// Every skeletal animation of the original game reads and writes back byte for
// byte. Needs OE_GAME_DIR; skipped otherwise.

#include "oe/codec/legacy/vmo.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>

TEST_CASE("all base game animations read and round-trip" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    using namespace oe::codec::legacy;
    auto mount = oe::vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    REQUIRE(mount.ok());
    oe::vfs::Vfs vfs;
    vfs.add_mount("base", std::move(*mount));

    std::size_t read = 0, narrow = 0, failed = 0, mismatched = 0;
    for (const auto& rel : vfs.list()) {
        if (rel.size() < 4 || oe::vfs::fold_case(rel.substr(rel.size() - 4)) != ".vmo") {
            continue;
        }
        auto data = vfs.read(rel);
        REQUIRE(data.ok());
        VmoVariant variant{};
        auto set = read_vmo(*data, &variant);
        if (!set) {
            ++failed;
            MESSAGE(rel << ": " << set.error().message);
            continue;
        }
        ++read;
        narrow += variant == VmoVariant::Int16Bounds ? 1 : 0;
        auto written = write_vmo(*set, variant);
        if (!written || *written != *data) {
            ++mismatched;
            MESSAGE(rel << ": round trip differs");
        }
    }
    CHECK(failed == 0);
    CHECK(mismatched == 0);
    CHECK(read >= 170); // 911: First Responders has 170, 56 of them with 16-bit bounds
    CHECK(narrow > 0);
}
