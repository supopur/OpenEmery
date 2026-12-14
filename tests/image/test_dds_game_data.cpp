// Every DDS texture of the original game reads; the pixel formats match the
// survey in docs/formats/dds.md. Needs OE_GAME_DIR; skipped otherwise.

#include "oe/codec/image/dds.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>
#include <map>

TEST_CASE("all base game DDS textures read" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto mount = oe::vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    REQUIRE(mount.ok());
    oe::vfs::Vfs vfs;
    vfs.add_mount("base", std::move(*mount));

    std::size_t files = 0;
    std::map<oe::model::PixelFormat, std::size_t> formats;
    for (const auto& rel : vfs.list()) {
        if (rel.size() < 4 || oe::vfs::fold_case(rel.substr(rel.size() - 4)) != ".dds") {
            continue;
        }
        auto data = vfs.read(rel);
        REQUIRE(data.ok());
        auto t = oe::codec::image::read_dds(*data);
        REQUIRE_MESSAGE(t.ok(), rel << ": " << (t.ok() ? "" : t.error().message));
        ++files;
        ++formats[t->format];
    }
    CHECK(files == 4669);
    CHECK(formats[oe::model::PixelFormat::Bc1] == 2030);
    CHECK(formats[oe::model::PixelFormat::Bc2] == 2232);
    CHECK(formats[oe::model::PixelFormat::Bc3] == 14);
    CHECK(formats[oe::model::PixelFormat::Rgba8] == 377 + 15 + 1);
}
