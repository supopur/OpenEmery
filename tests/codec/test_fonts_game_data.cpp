// Every bitmap font of the original game reads. Needs OE_GAME_DIR; skipped otherwise.

#include "oe/codec/legacy/fonts.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>
#include <string>
#include <utility>

TEST_CASE("all base game fonts read" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    using namespace oe::codec::legacy;
    auto mount = oe::vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    REQUIRE(mount.ok());
    oe::vfs::Vfs vfs;
    vfs.add_mount("base", std::move(*mount));

    std::size_t xff = 0, vfn = 0, def = 0, failed = 0;
    for (const auto& rel : vfs.list()) {
        const std::string folded = oe::vfs::fold_case(rel);
        const std::string ext = folded.size() >= 4 ? folded.substr(folded.size() - 4) : "";
        if (ext != ".xff" && ext != ".vfn" && ext != ".def") {
            continue;
        }
        auto data = vfs.read(rel);
        REQUIRE(data.ok());
        auto font = ext == ".xff" ? read_xff(*data) : ext == ".vfn" ? read_vfn(*data) : read_def(*data);
        if (!font) {
            ++failed;
            MESSAGE(rel << ": " << font.error().message);
            continue;
        }
        CHECK(!font->glyphs.empty());
        if (ext == ".def") {
            ++def;
            CHECK(!font->atlas.has_value());
            continue;
        }
        if (ext == ".xff") {
            ++xff;
        } else {
            ++vfn;
        }
        REQUIRE(font->atlas.has_value());
        CHECK(font->atlas->valid());
        for (const auto& g : font->glyphs) {
            CHECK(g.x + g.width <= font->atlas->width);
            CHECK(g.y + g.height <= font->atlas->height);
        }
    }
    CHECK(failed == 0);
    CHECK(xff == 4);
    CHECK(vfn == 1);
    CHECK(def == 22);

    // Spot checks against values documented in docs/formats/fonts.md.
    auto read = [&](const char* path) {
        auto data = vfs.read(path);
        REQUIRE(data.ok());
        return std::move(*data);
    };
    auto tahoma = read_xff(read("Fonts/Tahoma 11.xff"));
    REQUIRE(tahoma.ok());
    CHECK(tahoma->glyphs.size() == 191);
    CHECK(tahoma->atlas->width == 256);
    CHECK(tahoma->atlas->height == 128);
    CHECK(tahoma->find(U'\u20AC') != nullptr);
    CHECK(tahoma->find(U'\u00FF') != nullptr);

    auto vision = read_vfn(read("basedata/allyouneed.vfn"));
    REQUIRE(vision.ok());
    CHECK(vision->glyphs.size() == 104);
    REQUIRE(vision->find(U'g') != nullptr);
    CHECK(vision->find(U'g')->y_offset == 4);
    CHECK(vision->find(U'_')->y_offset == 12);

    auto ui = read_def(read("Fonts/default.def"));
    REQUIRE(ui.ok());
    CHECK(ui->glyphs.size() == 191);
    CHECK(ui->find(U'\u00FF') != nullptr);
}
