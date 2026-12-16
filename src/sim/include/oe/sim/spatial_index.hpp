#pragma once
// Where the objects are, for queries (`namespace OEQuery`, sim/queries.hpp; docs/sim.md
// "Spatial queries"): a sparse uniform grid over the ground, one per group of object kinds, so
// that a query for vehicles never walks persons.
//
// World keeps it: an entry per object slot, moved by World::set_position in O(1), so it is
// never stale. It holds only what positions and kinds give, so it is rebuilt from a world
// when needed and never saved or replicated. Hidden objects are in it; queries leave them out
// by their flags.
//
// The cell arithmetic here is also the fire module's (fire.cpp "Spread & spatial grid"),
// which keeps its own sorted list of fire sources: they are points inside objects, several to
// an object, and the order it visits them in is part of its results.

#include "oe/core/math.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace oe::sim {

// Cells further out than this are folded onto the last one (a script may put an object
// anywhere).
inline constexpr std::int32_t kMaxCellCoord = 1 << 20;

// The column or row of a coordinate.
inline std::int32_t cell_coord(float value, float cell) {
    const float c = std::floor(value / cell);
    if (!(c > static_cast<float>(-kMaxCellCoord))) { // also NaN
        return -kMaxCellCoord;
    }
    return c < static_cast<float>(kMaxCellCoord) ? static_cast<std::int32_t>(c) : kMaxCellCoord;
}

inline std::uint64_t cell_key(std::int32_t cx, std::int32_t cy) {
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(cx)) << 32) |
           static_cast<std::uint32_t>(cy);
}

inline std::int32_t cell_key_x(std::uint64_t key) {
    return static_cast<std::int32_t>(static_cast<std::uint32_t>(key >> 32));
}

inline std::int32_t cell_key_y(std::uint64_t key) {
    return static_cast<std::int32_t>(static_cast<std::uint32_t>(key));
}

// The groups the index keeps apart. Houses and open houses are one.
enum class SpatialGroup : std::uint8_t { Person, Vehicle, House, Object };
inline constexpr std::size_t kSpatialGroups = 4;

class SpatialIndex {
  public:
    static constexpr float kDefaultCell = 1024;
    // Cell sizes are kept within these.
    static constexpr float kMinCell = 256, kMaxCell = 8192;

    struct Entry {
        float x = 0, y = 0;
        std::uint32_t slot = 0;
    };

    float cell_size() const { return cell_; }
    std::size_t size() const { return refs_.size(); }
    // Refills the cells with another size (a world knows its map's size once it is loaded).
    void set_cell_size(float units);

    // The object in the new last slot (slot == size()). `reach` is how far from its position
    // the object extends on the ground.
    void add(std::uint32_t slot, SpatialGroup group, Vec3 position, float reach);
    void move(std::uint32_t slot, Vec3 position);
    // Drops a slot; the last slot takes its number, as in World.
    void remove(std::uint32_t slot);

    // The largest reach of any object ever in the group.
    float max_reach(SpatialGroup group) const { return max_reach_[static_cast<std::size_t>(group)]; }
    // Cells the group has ever used (empty ones stay).
    std::size_t cells(SpatialGroup group) const { return groups_[static_cast<std::size_t>(group)].size(); }

    // The entries of one cell of a group, or null.
    const std::vector<Entry>* cell(SpatialGroup group, std::int32_t cx, std::int32_t cy) const {
        const auto& map = groups_[static_cast<std::size_t>(group)];
        const auto it = map.find(cell_key(cx, cy));
        return it == map.end() ? nullptr : &it->second;
    }

    // Calls fn(entry) for every entry of the group in the cells that touch the box, in no
    // particular order. Entries outside the box are passed too: test them.
    template <class Fn>
    void for_box(SpatialGroup group, float x0, float y0, float x1, float y1, Fn&& fn) const {
        const auto& map = groups_[static_cast<std::size_t>(group)];
        const std::int32_t cx0 = cell_coord(x0, cell_), cx1 = cell_coord(x1, cell_);
        const std::int32_t cy0 = cell_coord(y0, cell_), cy1 = cell_coord(y1, cell_);
        if (cx1 < cx0 || cy1 < cy0 || map.empty()) {
            return;
        }
        const std::int64_t wanted = (std::int64_t{cx1} - cx0 + 1) * (std::int64_t{cy1} - cy0 + 1);
        if (wanted > static_cast<std::int64_t>(map.size())) { // a huge box: walk what there is
            for (const auto& [key, entries] : map) {
                const std::int32_t cx = cell_key_x(key), cy = cell_key_y(key);
                if (cx >= cx0 && cx <= cx1 && cy >= cy0 && cy <= cy1) {
                    for (const Entry& e : entries) {
                        fn(e);
                    }
                }
            }
            return;
        }
        for (std::int32_t cx = cx0; cx <= cx1; ++cx) {
            for (std::int32_t cy = cy0; cy <= cy1; ++cy) {
                if (const auto it = map.find(cell_key(cx, cy)); it != map.end()) {
                    for (const Entry& e : it->second) {
                        fn(e);
                    }
                }
            }
        }
    }

    // Every entry of the group.
    template <class Fn> void for_all(SpatialGroup group, Fn&& fn) const {
        for (const auto& [key, entries] : groups_[static_cast<std::size_t>(group)]) {
            for (const Entry& e : entries) {
                fn(e);
            }
        }
    }

  private:
    // Where a slot's entry is.
    struct Ref {
        std::uint64_t key = 0;
        std::uint32_t at = 0; // index in the cell
        SpatialGroup group = SpatialGroup::Object;
    };

    std::uint64_t key_of(float x, float y) const {
        return cell_key(cell_coord(x, cell_), cell_coord(y, cell_));
    }
    void insert(std::uint32_t slot, SpatialGroup group, float x, float y);
    void take_out(const Ref& ref);

    std::array<std::unordered_map<std::uint64_t, std::vector<Entry>>, kSpatialGroups> groups_;
    std::array<float, kSpatialGroups> max_reach_{};
    std::vector<Ref> refs_; // by slot
    float cell_ = kDefaultCell;
};

} // namespace oe::sim
