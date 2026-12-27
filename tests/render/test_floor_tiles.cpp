// Floor tiles with a border from the neighbouring chunks.

#include "oe/render/floor_tiles.hpp"
#include "oe/render/texture_decode.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace {

using namespace oe;
using render::build_floor_tiles;
using render::kNoFloorTile;

// Any 8 bytes are a valid BC1 block, so noise exercises both colour modes and every index.
model::Texture noise_tile(std::uint32_t side, std::uint32_t seed) {
    model::Texture tile;
    tile.format = model::PixelFormat::Bc1;
    tile.width = tile.height = side;
    tile.data.edit().resize(model::texture_level_size(tile.format, side, side));
    std::uint32_t state = seed * 2654435761u + 1;
    for (auto& byte : tile.data.edit()) {
        state = state * 1664525u + 1013904223u;
        byte = static_cast<std::uint8_t>(state >> 24);
    }
    return tile;
}

std::vector<model::Texture> noise_tiles(std::uint32_t count, std::uint32_t side) {
    std::vector<model::Texture> tiles;
    for (std::uint32_t i = 0; i < count; ++i) {
        tiles.push_back(noise_tile(side, i));
    }
    return tiles;
}

std::array<std::uint8_t, 4> pixel(const model::Image& image, std::int64_t x, std::int64_t y) {
    const std::size_t at = (static_cast<std::size_t>(y) * image.width + static_cast<std::size_t>(x)) * 4;
    return {image.rgba[at], image.rgba[at + 1], image.rgba[at + 2], image.rgba[at + 3]};
}

// Every chunk has its own tile: a bordered tile is then a window into the whole floor's picture,
// clamped at the floor's outer edge.
void check_mosaic(std::uint32_t chunks_x, std::uint32_t chunks_y, std::uint32_t side) {
    const auto tiles = noise_tiles(chunks_x * chunks_y, side);
    std::vector<std::int32_t> chunks;
    std::vector<model::Image> sources;
    for (std::uint32_t i = 0; i < chunks_x * chunks_y; ++i) {
        chunks.push_back(static_cast<std::int32_t>(i));
        sources.push_back(render::decode_texture(tiles[i]));
    }
    const auto built = build_floor_tiles(tiles, chunks, chunks_x, chunks_y, 3);
    REQUIRE(built.ok());
    const std::int64_t n = side;
    for (std::uint32_t c = 0; c < chunks_x * chunks_y; ++c) {
        REQUIRE(built->chunk_tile[c] < built->tiles.size());
        const auto out = render::decode_texture(built->tiles[built->chunk_tile[c]]);
        REQUIRE(out.width == side + 8);
        std::uint32_t wrong = 0;
        for (std::int64_t y = 0; y < n + 8; ++y) {
            for (std::int64_t x = 0; x < n + 8; ++x) {
                const std::int64_t wx =
                    std::clamp<std::int64_t>((c % chunks_x) * n + x - 4, 0, chunks_x * n - 1);
                const std::int64_t wy =
                    std::clamp<std::int64_t>((c / chunks_x) * n + y - 4, 0, chunks_y * n - 1);
                const auto& source = sources[static_cast<std::size_t>((wy / n) * chunks_x + wx / n)];
                wrong += pixel(out, x, y) != pixel(source, wx % n, wy % n) ? 1u : 0u;
            }
        }
        CHECK(wrong == 0u);
    }
}

} // namespace

TEST_CASE("floor tiles: the border holds the neighbours' texels, the map's edge is repeated") {
    check_mosaic(3, 3, 8);
}

TEST_CASE("floor tiles: grids that are not square") {
    check_mosaic(4, 2, 12);
    check_mosaic(1, 3, 4);
}

TEST_CASE("floor tiles: uv transform, sizes and mip chain") {
    const auto tiles = noise_tiles(1, 12);
    const std::vector<std::int32_t> chunks{0};
    const auto built = build_floor_tiles(tiles, chunks, 1, 1, 1);
    REQUIRE(built.ok());
    REQUIRE(built->tiles.size() == 1u);
    CHECK(built->uv_offset == doctest::Approx(4.0 / 20.0));
    CHECK(built->uv_scale + built->uv_offset == doctest::Approx(16.0 / 20.0));
    const auto& tile = built->tiles[0];
    CHECK(tile.width == 20u);
    CHECK(tile.height == 20u);
    CHECK(tile.mip_levels == 5u); // 20, 10, 5, 2, 1
    std::size_t total = 0;
    for (std::uint32_t l = 0; l < tile.mip_levels; ++l) {
        total += model::texture_level_size(tile.format, std::max(1u, 20u >> l), std::max(1u, 20u >> l));
    }
    CHECK(tile.data.size() == total);
}

TEST_CASE("floor tiles: chunks with the same surroundings share a tile") {
    const auto tiles = noise_tiles(1, 8);
    const std::vector<std::int32_t> chunks(16, 0);
    const auto one = build_floor_tiles(tiles, chunks, 4, 4, 1);
    const auto many = build_floor_tiles(tiles, chunks, 4, 4, 8);
    REQUIRE(one.ok());
    REQUIRE(many.ok());
    CHECK(one->tiles.size() == 9u); // four corners, four sides, the inside
    CHECK(one->chunk_tile[5] == one->chunk_tile[10]);
    CHECK(one->chunk_tile[1] == one->chunk_tile[2]);
    CHECK(one->chunk_tile == many->chunk_tile);
    CHECK(one->tiles == many->tiles);
}

TEST_CASE("floor tiles: a chunk without a tile, and an index out of range") {
    const auto tiles = noise_tiles(1, 8);
    const std::vector<std::int32_t> chunks{0, 7, -1};
    const auto built = build_floor_tiles(tiles, chunks, 3, 1, 2);
    REQUIRE(built.ok());
    CHECK(built->chunk_tile[1] == kNoFloorTile);
    CHECK(built->chunk_tile[2] == kNoFloorTile);
    REQUIRE(built->chunk_tile[0] == 0u);
    const auto out = render::decode_texture(built->tiles[0]);
    const auto source = render::decode_texture(tiles[0]);
    for (std::int64_t y = 0; y < 8; ++y) { // the missing neighbour: the tile's own last column
        CHECK(pixel(out, 12, y + 4) == pixel(source, 7, y));
        CHECK(pixel(out, 15, y + 4) == pixel(source, 7, y));
    }
}

TEST_CASE("floor tiles: bad input is an error") {
    const std::vector<std::int32_t> chunks{0, 1};
    auto tiles = noise_tiles(2, 8);
    CHECK(build_floor_tiles(tiles, chunks, 2, 1, 1).ok());
    CHECK_FALSE(build_floor_tiles(tiles, chunks, 2, 2, 1).ok()); // too few entries

    auto cut = tiles;
    cut[1].data.edit().pop_back();
    CHECK_FALSE(build_floor_tiles(cut, chunks, 2, 1, 1).ok());

    auto other = tiles;
    other[1].format = model::PixelFormat::Rgba8;
    CHECK_FALSE(build_floor_tiles(other, chunks, 2, 1, 1).ok());

    auto mixed = tiles;
    mixed[1] = noise_tile(16, 1);
    CHECK_FALSE(build_floor_tiles(mixed, chunks, 2, 1, 1).ok());

    const std::vector<model::Texture> odd{noise_tile(6, 0), noise_tile(6, 1)};
    CHECK_FALSE(build_floor_tiles(odd, chunks, 2, 1, 1).ok());
}
