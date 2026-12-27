#include "oe/render/floor_tiles.hpp"

#include "oe/codec/image/bc1.hpp"
#include "oe/render/texture_decode.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstring>
#include <thread>
#include <unordered_map>

namespace oe::render {
namespace {

constexpr std::uint32_t kMaxTileSide = 16384 - 2 * kFloorBorder;
constexpr std::size_t kBlockBytes = 8;

// Where one of the 3 x 3 regions of a bordered tile comes from: a source tile, and the chunk
// step (-1, 0 or 1 on each axis) that tile lies at. A step of 0 for a region outside the chunk
// means there is no neighbour there, and the edge texels are repeated.
struct Source {
    std::uint32_t tile = 0;
    int dx = 0;
    int dy = 0;

    bool operator==(const Source&) const = default;
};

using Key = std::array<Source, 9>; // row by row, from (-1, -1) to (1, 1)

struct KeyHash {
    std::size_t operator()(const Key& key) const noexcept {
        std::uint64_t hash = 14695981039346656037ull; // FNV-1a
        for (const Source& s : key) {
            const auto step = static_cast<std::uint64_t>((s.dy + 1) * 3 + (s.dx + 1));
            hash = (hash ^ (std::uint64_t{s.tile} * 9 + step)) * 1099511628211ull;
        }
        return static_cast<std::size_t>(hash);
    }
};

// One block coordinate of the output along one axis, taken from a source tile of `blocks` blocks
// that lies `step` chunks away. `texel` is -1 to copy the block's texels as they are, or the one
// texel (0 or 3) that all four of this axis repeat.
struct Axis {
    std::uint32_t block = 0;
    int texel = -1;
};

Axis axis_of(std::int64_t at, int step, std::int64_t blocks) {
    const std::int64_t local = at - step * blocks;
    if (local < 0) {
        return {0, 0};
    }
    if (local >= blocks) {
        return {static_cast<std::uint32_t>(blocks - 1), 3};
    }
    return {static_cast<std::uint32_t>(local), -1};
}

// Copies a BC1 block, repeating one column or row of texels where asked. Only the 2-bit indices
// move (one byte a row, texel x in bits 2x and 2x + 1), so the colours stay exactly as they were,
// in both the four and the three colour mode: nothing is decoded or encoded again.
void copy_block(const std::uint8_t* from, int texel_x, int texel_y, std::uint8_t* to) {
    std::memcpy(to, from, 4); // the two end colours
    for (int y = 0; y < 4; ++y) {
        unsigned row = from[4 + (texel_y < 0 ? y : texel_y)];
        if (texel_x >= 0) {
            row = ((row >> (2 * texel_x)) & 3u) * 0x55u;
        }
        to[4 + y] = static_cast<std::uint8_t>(row);
    }
}

Result<model::Texture> build_tile(std::span<const model::Texture> tiles, const Key& key, std::uint32_t side) {
    const std::int64_t blocks = side / 4;
    const std::uint32_t out_side = side + 2 * kFloorBorder;

    model::Texture out;
    out.format = model::PixelFormat::Bc1;
    out.width = out.height = out_side;
    std::vector<std::uint8_t>& blocks_out = out.data.edit();
    blocks_out.resize(model::texture_level_size(out.format, out_side, out_side));

    std::uint8_t* to = blocks_out.data();
    for (std::int64_t by = -1; by <= blocks; ++by) {
        const int region_y = by < 0 ? -1 : by >= blocks ? 1 : 0;
        for (std::int64_t bx = -1; bx <= blocks; ++bx) {
            const int region_x = bx < 0 ? -1 : bx >= blocks ? 1 : 0;
            const Source& source = key[static_cast<std::size_t>((region_y + 1) * 3 + (region_x + 1))];
            const Axis x = axis_of(bx, source.dx, blocks);
            const Axis y = axis_of(by, source.dy, blocks);
            const std::size_t at = std::size_t{y.block} * static_cast<std::size_t>(blocks) + x.block;
            copy_block(tiles[source.tile].data.data() + at * kBlockBytes, x.texel, y.texel, to);
            to += kBlockBytes;
        }
    }

    // The smaller levels are made from the bordered level 0.
    codec::image::Bc1Options options;
    options.high_quality = false;
    auto lower = codec::image::encode_bc1_lower_levels(decode_texture(out), options);
    if (!lower) {
        return lower.error();
    }
    blocks_out.insert(blocks_out.end(), lower->begin(), lower->end());
    out.mip_levels = static_cast<std::uint32_t>(std::bit_width(out_side));
    return out;
}

} // namespace

Result<FloorTileSet> build_floor_tiles(std::span<const model::Texture> tiles,
                                       std::span<const std::int32_t> chunk_tiles, std::uint32_t chunks_x,
                                       std::uint32_t chunks_y, unsigned threads) {
    if (std::uint64_t{chunks_x} * chunks_y != chunk_tiles.size()) {
        return make_error("floor tiles: one tile entry per chunk is needed");
    }
    std::uint32_t side = 0;
    for (const model::Texture& tile : tiles) {
        if (tile.format != model::PixelFormat::Bc1) {
            return make_error("floor tiles: a tile is not BC1");
        }
        if (side == 0) {
            side = tile.width;
        }
        if (tile.width != side || tile.height != side || side < 4 || side % 4 != 0 || side > kMaxTileSide) {
            return make_error("floor tiles: the tiles must be square, of one size and a multiple of 4");
        }
        if (tile.data.size() < model::texture_level_size(tile.format, side, side)) {
            return make_error("floor tiles: a tile's data is cut short");
        }
    }

    const auto tile_at = [&](std::int64_t column, std::int64_t row) -> std::int64_t {
        const auto t = chunk_tiles[static_cast<std::size_t>(row * chunks_x + column)];
        return t >= 0 && static_cast<std::uint64_t>(t) < tiles.size() ? t : -1;
    };

    FloorTileSet set;
    set.chunk_tile.assign(chunk_tiles.size(), kNoFloorTile);
    std::vector<Key> keys; // as set.tiles
    std::unordered_map<Key, std::uint32_t, KeyHash> known;
    for (std::int64_t row = 0; row < chunks_y; ++row) {
        for (std::int64_t column = 0; column < chunks_x; ++column) {
            const std::int64_t own = tile_at(column, row);
            if (own < 0) {
                continue;
            }
            Key key;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    // At the map's edge, stay on this axis: the neighbour along the edge goes on.
                    int step_x = column + dx >= 0 && column + dx < chunks_x ? dx : 0;
                    int step_y = row + dy >= 0 && row + dy < chunks_y ? dy : 0;
                    std::int64_t tile = tile_at(column + step_x, row + step_y);
                    if (tile < 0) {
                        tile = own;
                        step_x = step_y = 0;
                    }
                    key[static_cast<std::size_t>((dy + 1) * 3 + (dx + 1))] = {static_cast<std::uint32_t>(tile),
                                                                              step_x, step_y};
                }
            }
            const auto [found, added] = known.try_emplace(key, static_cast<std::uint32_t>(keys.size()));
            if (added) {
                keys.push_back(key);
            }
            set.chunk_tile[static_cast<std::size_t>(row * chunks_x + column)] = found->second;
        }
    }
    if (keys.empty()) {
        return set;
    }

    set.tiles.resize(keys.size());
    std::atomic<std::size_t> next{0};
    std::atomic<bool> failed{false};
    const auto work = [&]() noexcept {
        try {
            for (std::size_t i = next.fetch_add(1); i < keys.size() && !failed; i = next.fetch_add(1)) {
                auto tile = build_tile(tiles, keys[i], side);
                if (!tile) {
                    failed = true;
                    break;
                }
                set.tiles[i] = std::move(tile).value();
            }
        } catch (...) { // out of memory
            failed = true;
        }
    };
    {
        const unsigned wanted = threads != 0 ? threads : std::max(1u, std::thread::hardware_concurrency());
        const auto count = std::min<std::size_t>(wanted, keys.size());
        std::vector<std::jthread> pool;
        try {
            pool.reserve(count - 1);
            for (std::size_t w = 1; w < count; ++w) {
                pool.emplace_back(work);
            }
        } catch (...) {
            // No more threads to be had: those that started, and this one, do the work.
        }
        work();
    } // joins
    if (failed) {
        return make_error("floor tiles: could not build a tile");
    }

    const auto out_side = static_cast<float>(side + 2 * kFloorBorder);
    set.uv_scale = static_cast<float>(side) / out_side;
    set.uv_offset = static_cast<float>(kFloorBorder) / out_side;
    return set;
}

} // namespace oe::render
