#pragma once
// Hands out ranges of a buffer that many meshes share and takes them back.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace oe::render {

class RangeAllocator {
  public:
    RangeAllocator() = default;
    explicit RangeAllocator(std::uint32_t capacity) : capacity_(capacity) {
        if (capacity > 0) {
            free_.push_back({0, capacity});
        }
    }
    // The first gap with room; nothing if there is none. Taking 0 bytes gives 0.
    std::optional<std::uint32_t> take(std::uint32_t size);
    // Gives back exactly what take() gave.
    void give_back(std::uint32_t offset, std::uint32_t size);

    std::uint32_t capacity() const { return capacity_; }
    std::uint32_t used() const { return used_; }
    std::size_t gaps() const { return free_.size(); }

  private:
    struct Gap {
        std::uint32_t offset = 0, size = 0;
    };
    std::vector<Gap> free_; // by offset, never touching each other
    std::uint32_t capacity_ = 0, used_ = 0;
};

} // namespace oe::render
