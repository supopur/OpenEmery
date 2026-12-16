#include "oe/sim/spatial_index.hpp"

#include <algorithm>
#include <utility>

namespace oe::sim {

void SpatialIndex::insert(std::uint32_t slot, SpatialGroup group, float x, float y) {
    Ref& ref = refs_[slot];
    ref.group = group;
    ref.key = key_of(x, y);
    std::vector<Entry>& entries = groups_[static_cast<std::size_t>(group)][ref.key];
    ref.at = static_cast<std::uint32_t>(entries.size());
    entries.push_back({x, y, slot});
}

void SpatialIndex::take_out(const Ref& ref) {
    std::vector<Entry>& entries = groups_[static_cast<std::size_t>(ref.group)][ref.key];
    if (ref.at + 1 != entries.size()) {
        entries[ref.at] = entries.back();
        refs_[entries[ref.at].slot].at = ref.at;
    }
    entries.pop_back();
}

void SpatialIndex::add(std::uint32_t slot, SpatialGroup group, Vec3 position, float reach) {
    if (slot != refs_.size()) {
        return;
    }
    refs_.emplace_back();
    float& max_reach = max_reach_[static_cast<std::size_t>(group)];
    max_reach = std::max(max_reach, reach);
    insert(slot, group, position.x, position.y);
}

void SpatialIndex::move(std::uint32_t slot, Vec3 position) {
    if (slot >= refs_.size()) {
        return;
    }
    const Ref ref = refs_[slot];
    if (key_of(position.x, position.y) == ref.key) {
        Entry& e = groups_[static_cast<std::size_t>(ref.group)][ref.key][ref.at];
        e.x = position.x;
        e.y = position.y;
        return;
    }
    take_out(ref);
    insert(slot, ref.group, position.x, position.y);
}

void SpatialIndex::remove(std::uint32_t slot) {
    if (slot >= refs_.size()) {
        return;
    }
    take_out(refs_[slot]);
    const auto last = static_cast<std::uint32_t>(refs_.size() - 1);
    if (slot != last) {
        const Ref moved = refs_[last];
        refs_[slot] = moved;
        groups_[static_cast<std::size_t>(moved.group)][moved.key][moved.at].slot = slot;
    }
    refs_.pop_back();
}

void SpatialIndex::set_cell_size(float units) {
    units = std::clamp(units, kMinCell, kMaxCell);
    if (units == cell_) {
        return;
    }
    std::vector<std::pair<SpatialGroup, Entry>> all(refs_.size());
    for (std::size_t slot = 0; slot < refs_.size(); ++slot) {
        const Ref& ref = refs_[slot];
        all[slot] = {ref.group, groups_[static_cast<std::size_t>(ref.group)][ref.key][ref.at]};
    }
    for (auto& map : groups_) {
        map.clear();
    }
    cell_ = units;
    for (std::size_t slot = 0; slot < all.size(); ++slot) {
        insert(static_cast<std::uint32_t>(slot), all[slot].first, all[slot].second.x, all[slot].second.y);
    }
}

} // namespace oe::sim
