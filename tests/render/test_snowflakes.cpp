// The procedural snowflake atlas (render/snowflakes, tools/gen_snowflakes.py): size, checksum,
// margins, the six-fold look, variety. Pure CPU.

#include "oe/render/snowflakes.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <cstdlib>
#include <set>
#include <vector>

using namespace oe::render;

namespace {

std::uint32_t fnv1a(std::span<const std::uint8_t> bytes) {
    std::uint32_t h = 2166136261u;
    for (const std::uint8_t b : bytes) {
        h = (h ^ b) * 16777619u;
    }
    return h;
}

constexpr std::uint32_t kCell = kSnowflakeCellPixels;
constexpr std::uint32_t kSize = kSnowflakeAtlasPixels;

std::uint8_t pixel(std::uint32_t flake, std::uint32_t x, std::uint32_t y) {
    const std::uint32_t cx = (flake % kSnowflakeCells) * kCell, cy = (flake / kSnowflakeCells) * kCell;
    return snowflake_atlas()[(cy + y) * kSize + cx + x];
}

} // namespace

TEST_CASE("snowflakes: the atlas is the size the shader reads, and small") {
    CHECK(kSnowflakeAtlasPixels == kSnowflakeCells * kSnowflakeCellPixels);
    CHECK(snowflake_atlas().size() == std::size_t{kSize} * kSize);
    CHECK(snowflake_atlas().size() <= 64 * 1024);
}

TEST_CASE("snowflakes: the checksum pins the generator's output") {
    CHECK(fnv1a(snowflake_atlas()) == snowflake_atlas_checksum());
    CHECK(snowflake_atlas_checksum() != 0);
}

TEST_CASE("snowflakes: every flake has something to show and a margin of nothing") {
    for (std::uint32_t f = 0; f < kSnowflakeCells * kSnowflakeCells; ++f) {
        std::uint32_t lit = 0, brightest = 0;
        for (std::uint32_t y = 0; y < kCell; ++y) {
            for (std::uint32_t x = 0; x < kCell; ++x) {
                const std::uint8_t v = pixel(f, x, y);
                lit += v > 32 ? 1 : 0;
                brightest = std::max<std::uint32_t>(brightest, v);
                if (x == 0 || y == 0 || x == kCell - 1 || y == kCell - 1) {
                    // The border: the linear filter must never reach the next cell's flake.
                    CHECK(v == 0);
                }
            }
        }
        INFO("flake " << f);
        CHECK(lit >= 30);               // not empty
        CHECK(lit <= kCell * kCell / 2); // not a filled disc
        CHECK(brightest >= 200);        // has a bright rib
    }
}

TEST_CASE("snowflakes: a flake turned half way round is itself (six-fold means three-fold twice)") {
    for (std::uint32_t f = 0; f < kSnowflakeCells * kSnowflakeCells; ++f) {
        for (std::uint32_t y = 0; y < kCell; ++y) {
            for (std::uint32_t x = 0; x < kCell; ++x) {
                const int a = pixel(f, x, y), b = pixel(f, kCell - 1 - x, kCell - 1 - y);
                INFO("flake " << f << " pixel " << x << "," << y);
                CHECK(std::abs(a - b) <= 6);
            }
        }
    }
}

TEST_CASE("snowflakes: the flakes differ from each other") {
    std::set<std::vector<std::uint8_t>> seen;
    for (std::uint32_t f = 0; f < kSnowflakeCells * kSnowflakeCells; ++f) {
        std::vector<std::uint8_t> cell;
        for (std::uint32_t y = 0; y < kCell; ++y) {
            for (std::uint32_t x = 0; x < kCell; ++x) {
                cell.push_back(pixel(f, x, y));
            }
        }
        seen.insert(cell);
    }
    CHECK(seen.size() == kSnowflakeCells * kSnowflakeCells);
}
