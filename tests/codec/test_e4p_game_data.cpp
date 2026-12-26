// Every prototype of the original game reads, and every binary one writes back
// byte for byte. Needs OE_GAME_DIR; skipped otherwise.

#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/v3o.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>

TEST_CASE("all base game prototypes read and round-trip" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    using namespace oe::codec::legacy;
    auto root = std::filesystem::path(std::getenv("OE_GAME_DIR"));
    if (std::filesystem::is_directory(root / "Data")) root /= "Data";
    auto mount = oe::vfs::DirectoryMount::open(root);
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

TEST_CASE("base helicopter prototypes supply airframe shapes for spawned units" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto root = std::filesystem::path(std::getenv("OE_GAME_DIR"));
    if (std::filesystem::is_directory(root / "Data")) root /= "Data";
    auto mount = oe::vfs::DirectoryMount::open(root);
    REQUIRE(mount.ok());
    oe::vfs::Vfs vfs;
    vfs.add_mount("base", std::move(*mount));
    const auto read = [&](const std::string& path) -> std::optional<oe::Bytes> {
        auto data = vfs.read(path);
        if (!data) return std::nullopt;
        return std::move(*data);
    };
    for (const std::string path : {"Ambulance/rhc", "Police/phc", "TEC/fgr_t"}) {
        CAPTURE(path);
        auto data = oe::codec::legacy::prototype_data(read, "mod:Prototypes/Vehicles/" + path + ".e4p");
        REQUIRE(data.unit);
        CHECK(data.unit->flying());
        CHECK(data.unit->rotor_start_seconds == doctest::Approx(3).epsilon(0.01));
        // A body can keep animating after its attached blades have stopped.
        const auto stop = [&](const std::string& file) {
            const auto bytes = read(file);
            if (!bytes) return 0.0;
            const auto mesh = oe::codec::legacy::read_v3o(*bytes);
            if (!mesh) return 0.0;
            double ms = 0;
            for (const auto& clip : mesh->morph_animations) {
                if (clip.name == "stop") {
                    for (const auto& key : clip.keys) ms += key.duration_ms;
                }
            }
            return ms / 1000;
        };
        const double body = stop("mod:Models/Vehicles/" + path + ".V3O");
        const double rotor = stop("mod:Models/Objects/ObjectChildren/" + path.substr(path.find('/') + 1) +
                                  "_rotor.V3O");
        REQUIRE(body > 0);
        REQUIRE(rotor > 0);
        CHECK(data.unit->rotor_stop_seconds == doctest::Approx(std::max(body, rotor)));
        REQUIRE(data.airframe.size() == 1);
        CHECK(data.airframe.front().half.x > 200);
        CHECK(data.airframe.front().half.y < data.airframe.front().half.x);
    }
}

TEST_CASE("base game jump pad clips and clearance" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto root = std::filesystem::path(std::getenv("OE_GAME_DIR"));
    if (std::filesystem::is_directory(root / "Data")) root /= "Data";
    auto mount = oe::vfs::DirectoryMount::open(root);
    REQUIRE(mount.ok());
    oe::vfs::Vfs vfs;
    vfs.add_mount("base", std::move(*mount));
    const auto read = [&](const std::string& path) -> std::optional<oe::Bytes> {
        auto data = vfs.read(path);
        if (!data) return std::nullopt;
        return std::move(*data);
    };
    const auto profile = oe::codec::legacy::jump_pad_profile(
        read, "mod:Prototypes/Objects/Equipment/jumppad02.e4p", "mod:Prototypes/Objects/Equipment/jumppad01.e4p");
    CHECK_FALSE(profile.packed_model.empty());
    REQUIRE(profile.shapes.size() == 1);
    CHECK(profile.pad_height == doctest::Approx(137.102));
    CHECK(profile.inflate == doctest::Approx(1.333));
    CHECK(profile.pack == doctest::Approx(2.834));
    CHECK(profile.put_down == doctest::Approx(1.099));
    CHECK(profile.lift == doctest::Approx(0.7));
}
