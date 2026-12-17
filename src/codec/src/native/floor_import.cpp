#include "oe/codec/native/floor_import.hpp"

#include "oe/codec/image/dds.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace oe::codec::native {

Result<void> import_floor(const model::Image& picture, const FloorImportOptions& options, const FloorSink& sink) {
    if (!picture.valid() || picture.width != picture.height || picture.width % kFloorGrid != 0 ||
        picture.width / kFloorGrid < 4 || picture.width / kFloorGrid > 4096) {
        return make_error("the floor picture must be square, its side a multiple of 16 (4 to 4096 pixels a "
                          "tile); this one is " +
                          std::to_string(picture.width) + " x " + std::to_string(picture.height));
    }
    const std::uint32_t side = picture.width / kFloorGrid;

    // The tile grid: chunk i shows tile i.
    model::TerrainTexture shell;
    shell.tiles_x = shell.tiles_y = kFloorGrid;
    shell.tiles.resize(std::size_t{kFloorGrid} * kFloorGrid); // only the count goes into floor.toml
    for (std::size_t i = 0; i < shell.chunk_tiles.size(); ++i) {
        shell.chunk_tiles[i] = static_cast<std::int32_t>(i);
    }
    {
        // floor.toml through the same writer as a map's, without the tiles' pixels.
        auto head = write_floor_toml(shell);
        if (!head) {
            return head.error();
        }
        if (auto r = sink("floor.toml", std::move(*head)); !r) {
            return r;
        }
    }

    const std::size_t count = std::size_t{kFloorGrid} * kFloorGrid;
    std::atomic<std::size_t> next{0};
    std::mutex failure_mutex;
    std::string failure;
    std::atomic<bool> failed{false};
    const auto fail = [&](const std::string& why) {
        std::lock_guard lock(failure_mutex);
        if (failure.empty()) {
            failure = why;
        }
        failed = true;
    };

    const auto work = [&] {
        model::Image tile;
        tile.width = tile.height = side;
        tile.rgba.resize(std::size_t{side} * side * 4);
        for (;;) {
            const std::size_t k = next.fetch_add(1);
            if (k >= count || failed) {
                return;
            }
            const std::size_t row = k / kFloorGrid, column = k % kFloorGrid;
            for (std::uint32_t y = 0; y < side; ++y) {
                const std::uint8_t* from =
                    picture.rgba.data() + ((row * side + y) * picture.width + column * side) * 4;
                std::memcpy(tile.rgba.data() + std::size_t{y} * side * 4, from, std::size_t{side} * 4);
            }
            auto texture = image::encode_bc1(tile, options.encode);
            if (!texture) {
                fail("tile " + std::to_string(k) + ": " + texture.error().message);
                return;
            }
            auto dds = image::write_dds_bc1(*texture);
            if (!dds) {
                fail("tile " + std::to_string(k) + ": " + dds.error().message);
                return;
            }
            if (auto r = sink(floor_tile_name(k), std::move(*dds)); !r) {
                fail(floor_tile_name(k) + ": " + r.error().message);
                return;
            }
        }
    };

    const unsigned wanted = options.threads ? options.threads : std::max(1u, std::thread::hardware_concurrency());
    const unsigned threads = std::min<unsigned>(wanted, static_cast<unsigned>(count));
    {
        std::vector<std::thread> pool;
        for (unsigned t = 1; t < threads; ++t) {
            pool.emplace_back(work);
        }
        work(); // this thread too
        for (auto& thread : pool) {
            thread.join();
        }
    }
    if (failed) {
        return make_error(failure);
    }
    return {};
}

} // namespace oe::codec::native
