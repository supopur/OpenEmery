// Every prototype of the original game reads, and every binary one writes back
// byte for byte. Needs OE_GAME_DIR; skipped otherwise.

#include "oe/codec/legacy/e4p.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>

TEST_CASE("all base game prototypes read and round-trip" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    using namespace oe::codec::legacy;
    auto mount = oe::vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    REQUIRE(mount.ok());
    oe::vfs::Vfs vfs;
    vfs.add_mount("base", std::move(*mount));

    std::size_t binary = 0, xml = 0, failed = 0, mismatched = 0;
    for (const auto& rel : vfs.list()) {
        if (rel.size() < 4 || oe::vfs::fold_case(rel.substr(rel.size() - 4)) != ".e4p") {
            continue;
        }
        auto data = vfs.read(rel);
        REQUIRE(data.ok());
        E4pEncoding enc{};
        auto doc = read_e4p(*data, &enc);
        if (!doc) {
            ++failed;
            MESSAGE(rel << ": " << doc.error().message);
            continue;
        }
        if (enc == E4pEncoding::Xml) {
            ++xml;
            continue;
        }
        ++binary;
        auto written = write_e4p_binary(*doc);
        if (!written || *written != *data) {
            ++mismatched;
        }
    }
    CHECK(failed == 0);
    CHECK(mismatched == 0);
    CHECK(binary > 4000);
    CHECK(xml >= 2);
}
