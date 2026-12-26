// Every prototype of the original game reads, and every binary one writes back
// byte for byte. Needs OE_GAME_DIR; skipped otherwise.

#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/units.hpp"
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

TEST_CASE("base game jump pad clips and clearance" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto mount = oe::vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    REQUIRE(mount.ok());
    oe::vfs::Vfs vfs;
    vfs.add_mount("base", std::move(*mount));
    const auto read = [&](const std::string& path) -> std::optional<oe::Bytes> {
        auto data = vfs.read(path);
        if (!data) return std::nullopt;
        return std::move(*data);
    };
    const auto profile = oe::codec::legacy::jump_pad_profile(read, "mod:Prototypes/Objects/Equipment/jumppad02.e4p");
    CHECK_FALSE(profile.packed_model.empty());
    REQUIRE(profile.shapes.size() == 1);
    CHECK(profile.pad_height == doctest::Approx(137.102));
    CHECK(profile.inflate == doctest::Approx(1.333));
    CHECK(profile.pack == doctest::Approx(2.834));
    CHECK(profile.put_down == doctest::Approx(1.099));
    CHECK(profile.lift == doctest::Approx(0.7));
}
