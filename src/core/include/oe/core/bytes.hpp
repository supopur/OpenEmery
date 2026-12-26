#pragma once
// Byte buffers and a bounds-checked little-endian reader for binary formats.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

namespace oe {

using Bytes = std::vector<std::uint8_t>;
using ByteView = std::span<const std::uint8_t>;

// Reads little-endian values from a byte view. Every read is bounds-checked and
// returns std::nullopt past the end, so a parser can never read out of range.
class ByteReader {
public:
    explicit ByteReader(ByteView data) : data_(data) {}

    std::size_t position() const noexcept { return pos_; }
    std::size_t size() const noexcept { return data_.size(); }
    std::size_t remaining() const noexcept { return data_.size() - pos_; }
    bool at_end() const noexcept { return pos_ == data_.size(); }

    bool seek(std::size_t pos) noexcept {
        if (pos > data_.size()) {
            return false;
        }
        pos_ = pos;
        return true;
    }

    bool skip(std::size_t count) noexcept {
        if (count > remaining()) {
            return false;
        }
        pos_ += count;
        return true;
    }

    std::optional<std::uint8_t> u8() noexcept {
        if (remaining() < 1) {
            return std::nullopt;
        }
        return data_[pos_++];
    }

    std::optional<std::uint16_t> u16() noexcept { return read_le<std::uint16_t>(); }
    std::optional<std::uint32_t> u32() noexcept { return read_le<std::uint32_t>(); }
    std::optional<std::uint64_t> u64() noexcept { return read_le<std::uint64_t>(); }

    std::optional<std::int32_t> i32() noexcept {
        auto v = u32();
        if (!v) {
            return std::nullopt;
        }
        return static_cast<std::int32_t>(*v);
    }

    std::optional<float> f32() noexcept {
        auto v = u32();
        if (!v) {
            return std::nullopt;
        }
        float f;
        std::memcpy(&f, &*v, sizeof f);
        return f;
    }

    // Returns a view of the next `count` bytes and advances, or nullopt if too short.
    std::optional<ByteView> bytes(std::size_t count) noexcept {
        if (remaining() < count) {
            return std::nullopt;
        }
        ByteView out = data_.subspan(pos_, count);
        pos_ += count;
        return out;
    }

private:
    template <class T> std::optional<T> read_le() noexcept {
        if (remaining() < sizeof(T)) {
            return std::nullopt;
        }
        T value = 0;
        for (std::size_t i = 0; i < sizeof(T); ++i) {
            value = static_cast<T>(value | (static_cast<T>(data_[pos_ + i]) << (8 * i)));
        }
        pos_ += sizeof(T);
        return value;
    }

    ByteView data_;
    std::size_t pos_ = 0;
};

} // namespace oe
