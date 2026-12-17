// The native floor made from one big picture (D-127): which tile lands on which chunk, the mip
// chain of each tile, how close BC1 comes, and a legacy map finding the floor folder beside its
// .eft.

#include "oe/codec/image/dds.hpp"
#include "oe/codec/native/floor_import.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <optional>
#include <string>

namespace {

using namespace oe;
using codec::native::FileSet;
using codec::native::kFloorGrid;

constexpr std::uint32_t kTile = 16; // pixels; the whole picture is 256

// A picture of 16 x 16 tiles, each one colour that says where it is: red by column, green by row.
model::Image tile_coloured(std::uint32_t side) {
    model::Image image{side, side, std::vector<std::uint8_t>(std::size_t{side} * side * 4, 255)};
    const std::uint32_t tile = side / kFloorGrid;
    for (std::uint32_t y = 0; y < side; ++y) {
        for (std::uint32_t x = 0; x < side; ++x) {
            std::uint8_t* p = image.rgba.data() + (std::size_t{y} * side + x) * 4;
            p[0] = static_cast<std::uint8_t>(16 + (x / tile) * 14);
            p[1] = static_cast<std::uint8_t>(16 + (y / tile) * 14);
            p[2] = 100;
        }
    }
    return image;
}

Result<void> import_to_files(const model::Image& image, unsigned threads, FileSet& files) {
    std::mutex mutex;
    codec::native::FloorImportOptions options;
    options.threads = threads;
    const auto sink = [&](const std::string& name, Bytes data) -> Result<void> {
        std::lock_guard lock(mutex);
        files[name] = std::move(data);
        return {};
    };
    return codec::native::import_floor(image, options, sink);
}

std::function<std::optional<Bytes>(const std::string&)> reader_of(const FileSet& files, std::string prefix = {}) {
    return [&files, prefix = std::move(prefix)](const std::string& name) -> std::optional<Bytes> {
        const auto at = files.find(prefix + name);
        if (at == files.end()) {
            return std::nullopt;
        }
        return at->second;
    };
}

} // namespace

TEST_CASE("floor import: tile k of the picture is tile k, chunk k, north up") {
    const model::Image image = tile_coloured(kTile * kFloorGrid);
    FileSet files;
    const auto done = import_to_files(image, 3, files);
    REQUIRE(done.ok());
    CHECK(files.size() == 1 + 256);
    CHECK(files.contains("floor.toml"));
    CHECK(files.contains("tile_000.dds"));
    CHECK(files.contains("tile_255.dds"));

    const auto floor = codec::native::read_floor(reader_of(files));
    REQUIRE(floor.ok());
    CHECK(floor->tiles_x == 16);
    CHECK(floor->tiles_y == 16);
    REQUIRE(floor->tiles.size() == 256);
    for (std::size_t i = 0; i < 256; ++i) {
        CHECK(floor->chunk_tiles[i] == static_cast<std::int32_t>(i));
    }
    for (std::size_t k = 0; k < 256; ++k) {
        const model::Texture& tile = floor->tiles[k];
        REQUIRE(tile.format == model::PixelFormat::Bc1);
        REQUIRE(tile.width == kTile);
        REQUIRE(tile.height == kTile);
        CHECK(tile.mip_levels == 5); // 16, 8, 4, 2, 1
        const auto level = codec::image::decode_level(tile, kTile);
        REQUIRE(level.ok());
        // Chunk (column, row) with row 0 at the top of the picture, the +Y edge.
        const std::size_t column = k % 16, row = k / 16;
        const int want_r = static_cast<int>(16 + column * 14), want_g = static_cast<int>(16 + row * 14);
        const std::uint8_t* middle = level->rgba.data() + (std::size_t{kTile / 2} * kTile + kTile / 2) * 4;
        CHECK(std::abs(int{middle[0]} - want_r) <= 8);
        CHECK(std::abs(int{middle[1]} - want_g) <= 8);
        // The smallest level is the same colour.
        const auto top = codec::image::decode_level(tile, 1);
        REQUIRE(top.ok());
        CHECK(top->width == 1);
        CHECK(std::abs(int{top->rgba[0]} - want_r) <= 8);
        CHECK(std::abs(int{top->rgba[1]} - want_g) <= 8);
    }
}

TEST_CASE("floor import: BC1 holds a smooth picture within bounds, on any number of threads") {
    const std::uint32_t side = kTile * kFloorGrid;
    model::Image image{side, side, std::vector<std::uint8_t>(std::size_t{side} * side * 4, 255)};
    for (std::uint32_t y = 0; y < side; ++y) {
        for (std::uint32_t x = 0; x < side; ++x) {
            std::uint8_t* p = image.rgba.data() + (std::size_t{y} * side + x) * 4;
            p[0] = static_cast<std::uint8_t>(x);
            p[1] = static_cast<std::uint8_t>(y);
            p[2] = 128;
        }
    }
    FileSet one, many;
    REQUIRE(import_to_files(image, 1, one).ok());
    REQUIRE(import_to_files(image, 8, many).ok());
    CHECK(one == many); // the same bytes however the tiles are shared out

    const auto floor = codec::native::read_floor(reader_of(one));
    REQUIRE(floor.ok());
    long total = 0;
    int worst = 0;
    for (std::size_t k = 0; k < 256; ++k) {
        const auto level = codec::image::decode_level(floor->tiles[k], kTile);
        REQUIRE(level.ok());
        for (std::uint32_t y = 0; y < kTile; ++y) {
            for (std::uint32_t x = 0; x < kTile; ++x) {
                const auto px = static_cast<std::uint32_t>((k % 16) * kTile + x), py = static_cast<std::uint32_t>((k / 16) * kTile + y);
                const std::uint8_t* got = level->rgba.data() + (std::size_t{y} * kTile + x) * 4;
                const std::uint8_t* want = image.rgba.data() + (std::size_t{py} * side + px) * 4;
                for (int c = 0; c < 3; ++c) {
                    const int d = std::abs(int{got[c]} - int{want[c]});
                    total += d;
                    worst = std::max(worst, d);
                }
            }
        }
    }
    // 5-6-5 bits alone are 4, 2 and 4 off at worst; the encoder should stay near that.
    CHECK(static_cast<double>(total) / (256.0 * kTile * kTile * 3) <= 4.5);
    CHECK(worst <= 20);
}

TEST_CASE("floor import: a picture that does not fit, or a sink that fails, is an error") {
    const auto nothing = [](const std::string&, Bytes) -> Result<void> { return {}; };
    codec::native::FloorImportOptions options;
    CHECK_FALSE(codec::native::import_floor(model::Image{}, options, nothing).ok());
    CHECK_FALSE(codec::native::import_floor(tile_coloured(250), options, nothing).ok());   // not a multiple of 16
    CHECK_FALSE(codec::native::import_floor(tile_coloured(32), options, nothing).ok());    // 2-pixel tiles
    model::Image wide = tile_coloured(256);
    wide.width = 128;
    wide.rgba.resize(std::size_t{128} * 256 * 4);
    CHECK_FALSE(codec::native::import_floor(wide, options, nothing).ok());

    const auto refuses = [](const std::string& name, Bytes) -> Result<void> {
        return name == "tile_100.dds" ? Result<void>(make_error("disk full")) : Result<void>();
    };
    options.threads = 2;
    const auto failed = codec::native::import_floor(tile_coloured(256), options, refuses);
    REQUIRE_FALSE(failed.ok());
    CHECK(failed.error().message.find("disk full") != std::string::npos);
}

TEST_CASE("floor folder: written and read back, mips and all") {
    FileSet files;
    REQUIRE(import_to_files(tile_coloured(256), 2, files).ok());
    const auto floor = codec::native::read_floor(reader_of(files));
    REQUIRE(floor.ok());
    const auto again = codec::native::write_floor(*floor);
    REQUIRE(again.ok());
    CHECK(*again == files); // same bytes: the import and write_floor share one writer

    FileSet missing = files;
    missing.erase("tile_007.dds");
    const auto broken = codec::native::read_floor(reader_of(missing));
    REQUIRE_FALSE(broken.ok());
    CHECK(broken.error().message.find("tile_007.dds") != std::string::npos);
}

TEST_CASE("floor folder: named after the .eft") {
    CHECK(codec::native::native_floor_folder("mod:Maps/map.eft") == "mod:Maps/map.floor/");
    CHECK(codec::native::native_floor_folder("base:/maps/default/default.eft") == "base:/maps/default/default.floor/");
    CHECK(codec::native::native_floor_folder("Maps.v2\\map") == "Maps.v2\\map.floor/");
    CHECK(codec::native::floor_tile_name(7) == "tile_007.dds");
}

TEST_CASE("floor folder: a legacy map takes the one beside its .eft, and says when it is broken") {
    FileSet floor;
    REQUIRE(import_to_files(tile_coloured(256), 2, floor).ok());
    FileSet vfs; // what the mods hold, by path
    for (const auto& [name, data] : floor) {
        vfs["mod:Maps/map.floor/" + name] = data;
    }
    vfs["mod:Maps/map.eft"] = Bytes{1, 2, 3}; // the legacy floor: not looked at when the folder is there
    const auto read = [&](const std::string& path) { return reader_of(vfs)(path); };

    const auto found = codec::native::read_floor_beside("mod:Maps/map.eft", read);
    REQUIRE(found.ok());
    REQUIRE(found->has_value());
    CHECK((*found)->tiles.size() == 256);
    CHECK((*found)->tiles[0].mip_levels == 5);

    // No folder, no empty path: nothing, so that the caller reads the .eft.
    const auto none = codec::native::read_floor_beside("mod:Maps/other.eft", read);
    REQUIRE(none.ok());
    CHECK_FALSE(none->has_value());
    const auto empty = codec::native::read_floor_beside("", read);
    REQUIRE(empty.ok());
    CHECK_FALSE(empty->has_value());

    // A folder that is there but cut short is an error that names it.
    vfs.erase("mod:Maps/map.floor/tile_200.dds");
    const auto broken = codec::native::read_floor_beside("mod:Maps/map.eft", read);
    REQUIRE_FALSE(broken.ok());
    CHECK(broken.error().message.find("map.floor/") != std::string::npos);
    CHECK(broken.error().message.find("tile_200.dds") != std::string::npos);
}
