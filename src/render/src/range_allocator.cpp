#include "oe/render/range_allocator.hpp"

#include <algorithm>

namespace oe::render {

std::optional<std::uint32_t> RangeAllocator::take(std::uint32_t size) {
    if (size == 0) {
        return 0;
    }
    for (auto gap = free_.begin(); gap != free_.end(); ++gap) {
        if (gap->size < size) {
            continue;
        }
        const std::uint32_t at = gap->offset;
        gap->offset += size;
        gap->size -= size;
        if (gap->size == 0) {
            free_.erase(gap);
        }
        used_ += size;
        return at;
    }
    return std::nullopt;
}

void RangeAllocator::give_back(std::uint32_t offset, std::uint32_t size) {
    if (size == 0) {
        return;
    }
    used_ -= size;
    auto next = std::lower_bound(free_.begin(), free_.end(), offset,
                                 [](const Gap& gap, std::uint32_t at) { return gap.offset < at; });
    const bool joins_next = next != free_.end() && offset + size == next->offset;
    if (next != free_.begin()) {
        const auto before = next - 1;
        if (before->offset + before->size == offset) {
            before->size += size;
            if (joins_next) {
                before->size += next->size;
                free_.erase(next);
            }
            return;
        }
    }
    if (joins_next) {
        next->offset = offset;
        next->size += size;
    } else {
        free_.insert(next, {offset, size});
    }
}

} // namespace oe::render
